//! Zone-side glue for `/talk` (ADR-0021). Nothing here awaits the model, and
//! replies only ever become private chat text.

#[cfg(test)]
mod tests;

use super::{WorldState, ZoneCommand, ZonePlayer};
use crate::ai_npc::limits::RateLimiter;
use crate::ai_npc::prompt::{location_hint, time_phase, PlayerSnapshot};
use crate::ai_npc::{
    AiNpcHandle, FallbackReason, ReplySink, TalkReply, TalkRequest, HINT_TOO_FAR, HINT_USAGE,
    LYRA_ENTITY_ID, LYRA_NAME, NPC_CHANNEL, SYSTEM_CHANNEL, THINKING_LINE,
};
use crate::protocol::{zone_name, EntityState, ServerMessage, INTERACT_RANGE, ZONE_2_ID};
use std::collections::HashMap;
use std::sync::Arc;
use std::time::{Duration, Instant};
use tokio::sync::mpsc;

struct Pending {
    request_id: u64,
    started: Instant,
    thinking_sent: bool,
}

struct Session {
    id: u64,
    pending: Option<Pending>,
}

pub(super) struct AiTalkState {
    handle: AiNpcHandle,
    limiter: RateLimiter,
    sessions: HashMap<u64, Session>,
    next_id: u64,
    pub(super) world_time_hours: f32,
}

impl Default for AiTalkState {
    fn default() -> Self {
        Self::new(AiNpcHandle::default())
    }
}

impl AiTalkState {
    pub(super) fn new(handle: AiNpcHandle) -> Self {
        let c = handle.config();
        Self {
            limiter: RateLimiter::new(
                c.rate_limit_enabled,
                Duration::from_millis(c.rate_limit_interval_ms),
                c.rate_limit_per_minute,
            ),
            handle,
            sessions: HashMap::new(),
            next_id: 1,
            world_time_hours: crate::config::current_local_time_hours(),
        }
    }

    fn next_id(&mut self) -> u64 {
        self.next_id += 1;
        self.next_id
    }
}

/// Sink that returns replies through the zone command channel.
pub(super) fn ai_reply_sink(tx: mpsc::WeakSender<ZoneCommand>) -> ReplySink {
    Arc::new(move |reply| {
        let tx = tx.upgrade();
        Box::pin(async move {
            if let Some(tx) = tx {
                let _ = tx.send(ZoneCommand::AiNpcReply(reply)).await;
            }
        })
    })
}

fn send_private(p: &ZonePlayer, channel: &str, from: u64, name: &str, text: String, tick: u64) {
    let _ = p.outbound.try_send(ServerMessage::ChatBroadcast {
        channel: channel.to_string(),
        from_entity_id: from,
        from_name: name.to_string(),
        text,
        server_tick: tick,
    });
}

fn send_lyra(p: &ZonePlayer, text: String, tick: u64) {
    send_private(p, NPC_CHANNEL, LYRA_ENTITY_ID, LYRA_NAME, text, tick);
}

fn send_hint(p: &ZonePlayer, text: &str, tick: u64) {
    send_private(p, SYSTEM_CHANNEL, 0, "System", text.to_string(), tick);
}

impl WorldState {
    fn can_talk_to_lyra(&self, p: &ZonePlayer) -> bool {
        self.zone_id == ZONE_2_ID
            && p.state == EntityState::Alive
            && self
                .npcs
                .get(&LYRA_ENTITY_ID)
                .is_some_and(|n| p.position.planar_distance(n.position) <= INTERACT_RANGE)
    }

    pub(super) fn handle_talk(&mut self, entity_id: u64, question: &str) {
        let Some(p) = self.players.get(&entity_id) else {
            return;
        };
        let tick = self.tick;
        if !self.can_talk_to_lyra(p) {
            send_hint(p, HINT_TOO_FAR, tick);
            return;
        }
        if question.is_empty() || question.chars().any(char::is_control) {
            send_hint(p, HINT_USAGE, tick);
            return;
        }

        let st = &mut self.ai_talk;
        let request_id = st.next_id();
        let session = match st.sessions.get(&entity_id) {
            Some(s) => s.id,
            None => {
                let id = st.next_id();
                st.sessions.insert(entity_id, Session { id, pending: None });
                id
            }
        };
        let req = TalkRequest {
            request_id,
            session,
            entity_id,
            account_id: p.account_id,
            character_id: p.character_id,
            question: question.to_string(),
            player: PlayerSnapshot {
                name: p.name.clone(),
                class_name: p.class_id.as_str(),
                level: p.level,
                quests: PlayerSnapshot::lyra_quests(&p.quests),
                zone_name: zone_name(self.zone_id).unwrap_or("Ashenwood Hollow"),
                location: location_hint(p.position.x, p.position.z),
                time_of_day: time_phase(st.world_time_hours),
            },
            fallback_seed: request_id + tick,
        };

        let now = Instant::now();
        let cfg = st.handle.config();
        let in_flight = st
            .sessions
            .get(&entity_id)
            .is_some_and(|s| s.pending.is_some());
        let blocked = if req.question.chars().count() > cfg.max_input_chars {
            Some(FallbackReason::InputTooLong)
        } else if in_flight && cfg.rate_limit_enabled {
            Some(FallbackReason::InFlight)
        } else if let Some(r) = st.handle.unavailable() {
            Some(r)
        } else if !st.limiter.check_and_record(req.character_id, now) {
            Some(FallbackReason::RateLimited)
        } else {
            None
        };

        let outcome = match blocked {
            Some(r) => Err(r),
            None => st.handle.submit(req.clone()),
        };
        match outcome {
            Ok(()) => {
                if let Some(s) = st.sessions.get_mut(&entity_id) {
                    s.pending = Some(Pending {
                        request_id,
                        started: now,
                        thinking_sent: false,
                    });
                }
            }
            Err(reason) => {
                let line = st.handle.immediate_fallback(&req, reason);
                send_lyra(p, line, tick);
            }
        }
    }

    pub(super) fn handle_ai_reply(&mut self, reply: TalkReply) {
        let Some(s) = self.ai_talk.sessions.get_mut(&reply.entity_id) else {
            return;
        };
        if s.id != reply.session {
            return;
        }
        if s.pending
            .as_ref()
            .is_some_and(|pd| pd.request_id == reply.request_id)
        {
            s.pending = None;
        }
        // Walk-away rule: if the player is out of range before the text goes
        // out, the whole reply is dropped. In 21D, voice must only be queued
        // after this point, and leaving range later drops only queued voice.
        // TODO(21D): the TTS budget runs from sending this text until the first
        // audio chunk is ready. After that, if the next chunk is not ready within
        // NPC_VOICE_STALL_SECS (1.0) of the previous one, stop the utterance
        // without a final chunk. The text stays.
        if let Some(p) = self.players.get(&reply.entity_id) {
            if self.can_talk_to_lyra(p) {
                send_lyra(p, reply.text, self.tick);
            }
        }
    }

    pub(super) fn forget_ai_talk(&mut self, entity_id: u64) {
        if let Some(s) = self.ai_talk.sessions.remove(&entity_id) {
            self.ai_talk.handle.forget(s.id);
        }
    }

    /// Emits the "thinking" line and guards against a lost reply.
    pub(super) fn step_ai_talk(&mut self) {
        if self.ai_talk.sessions.is_empty() {
            return;
        }
        let cfg = self.ai_talk.handle.config();
        let delay = Duration::from_millis(cfg.thinking_delay_ms);
        let hard = Duration::from_millis(cfg.timeout_ms + 2000);
        let now = Instant::now();
        let mut due = Vec::new();
        for (eid, s) in self.ai_talk.sessions.iter_mut() {
            let Some(pd) = s.pending.as_mut() else {
                continue;
            };
            let waited = now.saturating_duration_since(pd.started);
            if waited >= hard {
                s.pending = None;
            } else if !delay.is_zero() && !pd.thinking_sent && waited >= delay {
                pd.thinking_sent = true;
                due.push(*eid);
            }
        }
        for eid in due {
            if let Some(p) = self.players.get(&eid) {
                if self.can_talk_to_lyra(p) {
                    send_lyra(p, THINKING_LINE.to_string(), self.tick);
                }
            }
        }
    }
}
