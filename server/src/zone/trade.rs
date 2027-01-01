//! Direct player-to-player trade state machine and atomic two-character swap
//! (ADR-0023 §4, M20.2 #218).

use std::collections::HashSet;

use crate::items::lookup_item;
use crate::persistence::{
    EconomyCharacterWrite, EconomyCommit, EconomyCommitOutcome, EconomyExtraOperation,
    EconomyLedgerEntry,
};
use crate::protocol::{
    is_valid_request_id, EconomyItemEntry, EntityState, ErrorCode, ServerMessage, INTERACT_RANGE,
    MAX_ECONOMY_ITEM_QUANTITY, MAX_GOLD, MAX_TRADE_ITEMS, TRADE_INACTIVITY_TIMEOUT_TICKS,
    TRADE_INVITE_TIMEOUT_TICKS,
};

use super::economy_worker::EconomyJob;
use super::WorldState;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) enum TradePhase {
    Invited,
    Open,
}

#[derive(Debug, Clone, Default)]
pub(super) struct TradeOffer {
    pub items: Vec<EconomyItemEntry>,
    pub gold: u32,
}

impl TradeOffer {
    pub fn is_empty(&self) -> bool {
        self.items.is_empty() && self.gold == 0
    }
}

#[derive(Debug, Clone)]
pub(super) struct TradeConfirmation {
    pub request_id: String,
    pub payload: String,
    pub revision: u64,
    /// In-memory asset revisions of both participants when this side confirmed.
    pub asset_revs: (u64, u64),
}

#[derive(Debug, Clone)]
pub(super) struct ActiveTrade {
    pub trade_id: u64,
    pub player_a: u64,
    pub player_b: u64,
    pub phase: TradePhase,
    pub revision: u64,
    pub offer_a: TradeOffer,
    pub offer_b: TradeOffer,
    pub confirm_a: Option<TradeConfirmation>,
    pub confirm_b: Option<TradeConfirmation>,
    pub last_activity_tick: u64,
    pub committing: bool,
}

impl ActiveTrade {
    fn involves(&self, entity_id: u64) -> bool {
        self.player_a == entity_id || self.player_b == entity_id
    }
}

fn trade_confirm_payload(trade_id: u64, revision: u64) -> String {
    format!("{{\"kind\":\"trade_confirm\",\"trade_id\":{trade_id},\"revision\":{revision}}}")
}

impl WorldState {
    fn player_in_any_trade(&self, entity_id: u64) -> bool {
        self.active_trades.values().any(|t| t.involves(entity_id))
    }

    fn send_trade_error(
        &self,
        entity_id: u64,
        code: ErrorCode,
        message: impl Into<String>,
        request_id: Option<String>,
    ) {
        if let Some(p) = self.players.get(&entity_id) {
            let _ = p.outbound.try_send(
                ServerMessage::zone_error(code, message, p.zone_epoch).with_request_id(request_id),
            );
        }
    }

    fn send_trade_state_to_both(&self, trade: &ActiveTrade) {
        let (Some(pa), Some(pb)) = (
            self.players.get(&trade.player_a),
            self.players.get(&trade.player_b),
        ) else {
            return;
        };
        let msg_a = ServerMessage::TradeState {
            zone_epoch: pa.zone_epoch,
            trade_id: trade.trade_id,
            revision: trade.revision,
            partner_entity_id: pb.entity_id,
            partner_name: pb.name.clone(),
            self_items: trade.offer_a.items.clone(),
            self_gold: trade.offer_a.gold,
            self_confirmed: trade.confirm_a.is_some(),
            partner_items: trade.offer_b.items.clone(),
            partner_gold: trade.offer_b.gold,
            partner_confirmed: trade.confirm_b.is_some(),
        };
        let msg_b = ServerMessage::TradeState {
            zone_epoch: pb.zone_epoch,
            trade_id: trade.trade_id,
            revision: trade.revision,
            partner_entity_id: pa.entity_id,
            partner_name: pa.name.clone(),
            self_items: trade.offer_b.items.clone(),
            self_gold: trade.offer_b.gold,
            self_confirmed: trade.confirm_b.is_some(),
            partner_items: trade.offer_a.items.clone(),
            partner_gold: trade.offer_a.gold,
            partner_confirmed: trade.confirm_a.is_some(),
        };
        let _ = pa.outbound.try_send(msg_a);
        let _ = pb.outbound.try_send(msg_b);
    }

    fn close_trade_with(&mut self, trade_id: u64, result: &str, reason: Option<&str>) {
        let Some(trade) = self.active_trades.remove(&trade_id) else {
            return;
        };
        for eid in [trade.player_a, trade.player_b] {
            if let Some(p) = self.players.get(&eid) {
                let _ = p.outbound.try_send(ServerMessage::TradeClosed {
                    zone_epoch: p.zone_epoch,
                    trade_id,
                    result: result.to_string(),
                    reason: reason.map(str::to_string),
                });
            }
        }
    }

    /// Cancels any pending invitation or open trade involving `entity_id`
    /// (called on disconnect, character switch, and zone transfer).
    pub(super) fn cancel_trades_for_player(&mut self, entity_id: u64, reason: &str) {
        let ids: Vec<u64> = self
            .active_trades
            .iter()
            .filter(|(_, t)| t.involves(entity_id) && !t.committing)
            .map(|(&id, _)| id)
            .collect();
        for id in ids {
            self.close_trade_with(id, "cancelled", Some(reason));
        }
    }

    /// Sends UI invalidations for every live asset change not already reported
    /// by an existing hook. Called after each zone command and tick.
    pub(super) fn flush_asset_notifications(&mut self) {
        let changed: Vec<u64> = self
            .players
            .iter()
            .filter(|(_, p)| p.assets.has_unnotified_change())
            .map(|(&id, _)| id)
            .collect();
        for id in changed {
            self.on_player_assets_changed(id);
        }
    }

    /// Called after any external inventory or gold change to `entity_id` (ADR-0023 §4 item 4).
    /// If `entity_id` has an open trade:
    /// - If offered assets are no longer available, cancels the trade.
    /// - Otherwise increments `revision`, clears both confirmations, and resyncs `TradeState`.
    pub(super) fn on_player_assets_changed(&mut self, entity_id: u64) {
        if let Some(player) = self.players.get_mut(&entity_id) {
            player.assets.mark_notified();
        }
        let trade_id = self
            .active_trades
            .iter()
            .find(|(_, t)| t.phase == TradePhase::Open && !t.committing && t.involves(entity_id))
            .map(|(&id, _)| id);
        let Some(trade_id) = trade_id else {
            return;
        };
        let Some(player) = self.players.get(&entity_id) else {
            self.close_trade_with(trade_id, "cancelled", Some("disconnect"));
            return;
        };
        let missing_reason: Option<&'static str> = {
            let trade = &self.active_trades[&trade_id];
            let offer = if trade.player_a == entity_id {
                &trade.offer_a
            } else {
                &trade.offer_b
            };
            if player.assets.gold() < offer.gold {
                Some("insufficient_gold")
            } else if offer
                .items
                .iter()
                .any(|entry| player.count_item(&entry.item_id) < entry.quantity)
            {
                Some("insufficient_items")
            } else {
                None
            }
        };
        if let Some(reason) = missing_reason {
            self.close_trade_with(trade_id, "cancelled", Some(reason));
            return;
        }
        let snapshot = {
            let trade = self.active_trades.get_mut(&trade_id).expect("trade exists");
            trade.revision = trade.revision.saturating_add(1);
            trade.confirm_a = None;
            trade.confirm_b = None;
            trade.last_activity_tick = self.tick;
            trade.clone()
        };
        self.send_trade_state_to_both(&snapshot);
    }

    /// Periodic per-tick trade maintenance: expires invitations (30 s) and idle open trades (120 s),
    /// and cancels trades if either player dies, enters combat, or moves > 5.0 m apart.
    pub(super) fn tick_trades(&mut self) {
        if self.active_trades.is_empty() {
            return;
        }
        let tick = self.tick;
        let mut to_close: Vec<(u64, &'static str, Option<&'static str>)> = Vec::new();
        for (&trade_id, trade) in &self.active_trades {
            if trade.committing {
                continue;
            }
            let (Some(pa), Some(pb)) = (
                self.players.get(&trade.player_a),
                self.players.get(&trade.player_b),
            ) else {
                to_close.push((trade_id, "cancelled", Some("disconnect")));
                continue;
            };
            if pa.state != EntityState::Alive || pb.state != EntityState::Alive {
                to_close.push((trade_id, "cancelled", Some("dead")));
                continue;
            }
            if pa.is_in_combat(tick) || pb.is_in_combat(tick) {
                to_close.push((trade_id, "cancelled", Some("in_combat")));
                continue;
            }
            if pa.position.planar_distance(pb.position) > INTERACT_RANGE {
                to_close.push((trade_id, "cancelled", Some("out_of_range")));
                continue;
            }
            let elapsed = tick.saturating_sub(trade.last_activity_tick);
            match trade.phase {
                TradePhase::Invited if elapsed >= TRADE_INVITE_TIMEOUT_TICKS => {
                    to_close.push((trade_id, "expired", None));
                }
                TradePhase::Open if elapsed >= TRADE_INACTIVITY_TIMEOUT_TICKS => {
                    to_close.push((trade_id, "cancelled", Some("timeout")));
                }
                _ => {}
            }
        }
        for (trade_id, result, reason) in to_close {
            self.close_trade_with(trade_id, result, reason);
        }
    }

    pub(super) fn handle_trade_request(&mut self, entity_id: u64, target_entity_id: u64) {
        if target_entity_id == entity_id {
            self.send_trade_error(
                entity_id,
                ErrorCode::InvalidTarget,
                "cannot trade with yourself",
                None,
            );
            return;
        }
        let Some(caller) = self.players.get(&entity_id) else {
            return;
        };
        if caller.state != EntityState::Alive {
            self.send_trade_error(
                entity_id,
                ErrorCode::CasterDead,
                "cannot trade while dead",
                None,
            );
            return;
        }
        if caller.is_in_combat(self.tick) {
            self.send_trade_error(
                entity_id,
                ErrorCode::InCombat,
                "cannot trade while in combat",
                None,
            );
            return;
        }
        if self.player_in_any_trade(entity_id) {
            self.send_trade_error(
                entity_id,
                ErrorCode::TradeBusy,
                "already in a trade or invitation",
                None,
            );
            return;
        }
        let Some(target) = self.players.get(&target_entity_id) else {
            self.send_trade_error(
                entity_id,
                ErrorCode::InvalidTarget,
                "trade target not found in this zone",
                None,
            );
            return;
        };
        if target.state != EntityState::Alive {
            self.send_trade_error(
                entity_id,
                ErrorCode::InvalidTarget,
                "trade target is dead",
                None,
            );
            return;
        }
        if target.is_in_combat(self.tick) {
            self.send_trade_error(
                entity_id,
                ErrorCode::InCombat,
                "trade target is in combat",
                None,
            );
            return;
        }
        if self.player_in_any_trade(target_entity_id) {
            self.send_trade_error(
                entity_id,
                ErrorCode::TradeBusy,
                "trade target is already busy with another trade",
                None,
            );
            return;
        }
        let dist = caller.position.planar_distance(target.position);
        if dist > INTERACT_RANGE {
            self.send_trade_error(
                entity_id,
                ErrorCode::OutOfRange,
                format!("trade target is too far away ({dist:.2}m > {INTERACT_RANGE:.1}m)"),
                None,
            );
            return;
        }

        let trade_id = self.next_trade_id;
        self.next_trade_id = self.next_trade_id.saturating_add(1);
        let caller_name = caller.name.clone();
        let target_epoch = target.zone_epoch;
        let target_out = target.outbound.clone();

        self.active_trades.insert(
            trade_id,
            ActiveTrade {
                trade_id,
                player_a: entity_id,
                player_b: target_entity_id,
                phase: TradePhase::Invited,
                revision: 0,
                offer_a: TradeOffer::default(),
                offer_b: TradeOffer::default(),
                confirm_a: None,
                confirm_b: None,
                last_activity_tick: self.tick,
                committing: false,
            },
        );

        let _ = target_out.try_send(ServerMessage::TradeInvited {
            zone_epoch: target_epoch,
            trade_id,
            from_entity_id: entity_id,
            from_name: caller_name,
            expires_in_ms: TRADE_INVITE_TIMEOUT_TICKS * crate::protocol::TICK_INTERVAL_MS,
        });
    }

    pub(super) fn handle_trade_respond(&mut self, entity_id: u64, trade_id: u64, accept: bool) {
        let Some(trade) = self.active_trades.get(&trade_id) else {
            self.send_trade_error(
                entity_id,
                ErrorCode::TradeNotFound,
                "trade invitation not found",
                None,
            );
            return;
        };
        if trade.phase != TradePhase::Invited || trade.player_b != entity_id {
            self.send_trade_error(
                entity_id,
                ErrorCode::TradeNotFound,
                "trade invitation not found",
                None,
            );
            return;
        }
        if !accept {
            self.close_trade_with(trade_id, "declined", None);
            return;
        }

        let player_a = trade.player_a;
        let (Some(pa), Some(pb)) = (self.players.get(&player_a), self.players.get(&entity_id))
        else {
            self.close_trade_with(trade_id, "cancelled", Some("disconnect"));
            return;
        };
        if pa.state != EntityState::Alive || pb.state != EntityState::Alive {
            self.send_trade_error(entity_id, ErrorCode::Dead, "cannot trade while dead", None);
            self.close_trade_with(trade_id, "cancelled", Some("dead"));
            return;
        }
        if pa.is_in_combat(self.tick) || pb.is_in_combat(self.tick) {
            self.send_trade_error(
                entity_id,
                ErrorCode::InCombat,
                "cannot trade while in combat",
                None,
            );
            self.close_trade_with(trade_id, "cancelled", Some("in_combat"));
            return;
        }
        if pa.position.planar_distance(pb.position) > INTERACT_RANGE {
            self.send_trade_error(
                entity_id,
                ErrorCode::OutOfRange,
                "trade partner is out of range",
                None,
            );
            self.close_trade_with(trade_id, "cancelled", Some("out_of_range"));
            return;
        }

        // Assets changed before the trade opened are part of its initial state.
        for id in [trade.player_a, trade.player_b] {
            if let Some(p) = self.players.get_mut(&id) {
                p.assets.mark_notified();
            }
        }
        let snapshot = {
            let t = self.active_trades.get_mut(&trade_id).expect("trade exists");
            t.phase = TradePhase::Open;
            t.revision = 1;
            t.last_activity_tick = self.tick;
            t.clone()
        };
        self.send_trade_state_to_both(&snapshot);
    }

    pub(super) fn handle_trade_set_offer(
        &mut self,
        entity_id: u64,
        trade_id: u64,
        items: Vec<EconomyItemEntry>,
        gold: u32,
    ) {
        let Some(trade) = self.active_trades.get(&trade_id) else {
            self.send_trade_error(entity_id, ErrorCode::TradeNotFound, "trade not found", None);
            return;
        };
        if trade.committing {
            self.send_trade_error(
                entity_id,
                ErrorCode::EconomyConflict,
                "trade commit is already in flight",
                None,
            );
            return;
        }
        if trade.phase != TradePhase::Open || !trade.involves(entity_id) {
            self.send_trade_error(entity_id, ErrorCode::TradeNotFound, "trade not found", None);
            return;
        }
        if items.len() > MAX_TRADE_ITEMS {
            self.send_trade_error(
                entity_id,
                ErrorCode::BadMessage,
                format!("at most {MAX_TRADE_ITEMS} item entries allowed in trade"),
                None,
            );
            return;
        }
        if gold > MAX_GOLD {
            self.send_trade_error(
                entity_id,
                ErrorCode::BadMessage,
                format!("offered gold must be 0..={MAX_GOLD}"),
                None,
            );
            return;
        }
        let mut seen = HashSet::with_capacity(items.len());
        for entry in &items {
            if entry.quantity == 0 || entry.quantity > MAX_ECONOMY_ITEM_QUANTITY {
                self.send_trade_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    format!("item quantity must be 1..={MAX_ECONOMY_ITEM_QUANTITY}"),
                    None,
                );
                return;
            }
            if !seen.insert(entry.item_id.as_str()) {
                self.send_trade_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    format!("duplicate item_id '{}' in trade offer", entry.item_id),
                    None,
                );
                return;
            }
            let Some(def) = lookup_item(&entry.item_id) else {
                self.send_trade_error(
                    entity_id,
                    ErrorCode::UnknownItem,
                    format!("unknown item '{}'", entry.item_id),
                    None,
                );
                return;
            };
            if !def.tradable {
                self.send_trade_error(
                    entity_id,
                    ErrorCode::ItemNotTradable,
                    format!("item '{}' is not tradable", entry.item_id),
                    None,
                );
                return;
            }
        }

        let Some(player) = self.players.get(&entity_id) else {
            return;
        };
        if player.assets.gold() < gold {
            self.send_trade_error(
                entity_id,
                ErrorCode::InsufficientGold,
                format!("need {gold} gold, have {}", player.assets.gold()),
                None,
            );
            return;
        }
        for entry in &items {
            if player.count_item(&entry.item_id) < entry.quantity {
                self.send_trade_error(
                    entity_id,
                    ErrorCode::InsufficientItems,
                    format!("insufficient '{}' in bag", entry.item_id),
                    None,
                );
                return;
            }
        }

        let snapshot = {
            let t = self.active_trades.get_mut(&trade_id).expect("trade exists");
            let offer = TradeOffer { items, gold };
            if t.player_a == entity_id {
                t.offer_a = offer;
            } else {
                t.offer_b = offer;
            }
            t.revision = t.revision.saturating_add(1);
            t.confirm_a = None;
            t.confirm_b = None;
            t.last_activity_tick = self.tick;
            t.clone()
        };
        self.send_trade_state_to_both(&snapshot);
    }

    pub(super) fn handle_trade_cancel(&mut self, entity_id: u64, trade_id: u64) {
        let Some(trade) = self.active_trades.get(&trade_id) else {
            self.send_trade_error(entity_id, ErrorCode::TradeNotFound, "trade not found", None);
            return;
        };
        if !trade.involves(entity_id) {
            self.send_trade_error(entity_id, ErrorCode::TradeNotFound, "trade not found", None);
            return;
        }
        if trade.committing {
            self.send_trade_error(
                entity_id,
                ErrorCode::EconomyConflict,
                "trade commit is already in flight",
                None,
            );
            return;
        }
        self.close_trade_with(trade_id, "cancelled", Some("cancelled"));
    }

    pub(super) fn handle_trade_confirm(
        &mut self,
        entity_id: u64,
        trade_id: u64,
        revision: u64,
        request_id: String,
    ) {
        self.restore_discarded_economy_memory();
        if !is_valid_request_id(&request_id) {
            self.send_trade_error(
                entity_id,
                ErrorCode::BadMessage,
                "request_id must be 1..=64 non-control ASCII characters",
                Some(request_id),
            );
            return;
        }

        let payload = trade_confirm_payload(trade_id, revision);
        let Some(char_id) = self.players.get(&entity_id).map(|p| p.character_id) else {
            return;
        };

        let Some(trade) = self.active_trades.get(&trade_id) else {
            self.submit_economy_job(EconomyJob::IdempotencyFallback {
                zone_id: self.zone_id,
                entity_id,
                character_id: char_id,
                request_id,
                payload,
                fallback_code: ErrorCode::TradeNotFound,
                fallback_message: "trade not found".to_string(),
            });
            return;
        };
        if trade.committing {
            self.send_trade_error(
                entity_id,
                ErrorCode::EconomyConflict,
                "trade commit is already in flight",
                Some(request_id),
            );
            return;
        }
        if trade.phase != TradePhase::Open || !trade.involves(entity_id) {
            self.send_trade_error(
                entity_id,
                ErrorCode::TradeNotFound,
                "trade not found",
                Some(request_id),
            );
            return;
        }
        if revision != trade.revision {
            self.send_trade_error(
                entity_id,
                ErrorCode::StaleState,
                format!(
                    "stale trade revision {revision} (current {})",
                    trade.revision
                ),
                Some(request_id),
            );
            return;
        }
        if trade.offer_a.is_empty() && trade.offer_b.is_empty() {
            self.send_trade_error(
                entity_id,
                ErrorCode::BadMessage,
                "cannot confirm two empty offers",
                Some(request_id),
            );
            return;
        }

        // If an earlier confirmation no longer matches the live assets, reset
        // before recording another one, even when the same side confirms again.
        self.restore_discarded_economy_memory();
        if self.reset_trade_if_assets_changed(trade_id) {
            self.send_trade_error(
                entity_id,
                ErrorCode::StaleState,
                "trade assets changed; confirm the updated trade",
                Some(request_id),
            );
            return;
        }
        let trade = &self.active_trades[&trade_id];
        let (Some(pa), Some(pb)) = (
            self.players.get(&trade.player_a),
            self.players.get(&trade.player_b),
        ) else {
            self.send_trade_error(
                entity_id,
                ErrorCode::TradeNotFound,
                "trade partner disconnected",
                Some(request_id),
            );
            self.close_trade_with(trade_id, "cancelled", Some("disconnect"));
            return;
        };
        let asset_revs = (pa.assets.asset_rev(), pb.assets.asset_rev());

        // Record this participant's confirmation.
        let both_confirmed = {
            let t = self.active_trades.get_mut(&trade_id).expect("trade exists");
            let conf = TradeConfirmation {
                request_id: request_id.clone(),
                payload: payload.clone(),
                revision,
                asset_revs,
            };
            if t.player_a == entity_id {
                t.confirm_a = Some(conf);
            } else {
                t.confirm_b = Some(conf);
            }
            t.last_activity_tick = self.tick;
            t.confirm_a.is_some() && t.confirm_b.is_some()
        };

        if !both_confirmed {
            let snapshot = self.active_trades[&trade_id].clone();
            self.send_trade_state_to_both(&snapshot);
            return;
        }

        // Both confirmed the same revision — settle atomically!
        self.settle_trade(trade_id, entity_id, request_id);
        self.restore_discarded_economy_memory();
    }

    fn reset_trade_confirmations(&mut self, trade_id: u64) {
        let Some(t) = self.active_trades.get_mut(&trade_id) else {
            return;
        };
        t.revision = t.revision.saturating_add(1);
        t.confirm_a = None;
        t.confirm_b = None;
        t.last_activity_tick = self.tick;
        let snapshot = t.clone();
        for id in [snapshot.player_a, snapshot.player_b] {
            if let Some(p) = self.players.get_mut(&id) {
                p.assets.mark_notified();
            }
        }
        self.send_trade_state_to_both(&snapshot);
    }

    fn reset_trade_if_assets_changed(&mut self, trade_id: u64) -> bool {
        let Some(t) = self.active_trades.get(&trade_id) else {
            return false;
        };
        let (Some(pa), Some(pb)) = (self.players.get(&t.player_a), self.players.get(&t.player_b))
        else {
            return false;
        };
        let current = (pa.assets.asset_rev(), pb.assets.asset_rev());
        let changed = [&t.confirm_a, &t.confirm_b]
            .into_iter()
            .flatten()
            .any(|c| c.asset_revs != current || c.revision != t.revision);
        if changed {
            self.reset_trade_confirmations(trade_id);
        }
        changed
    }

    pub(super) fn settle_trade(
        &mut self,
        trade_id: u64,
        settling_eid: u64,
        settling_req_id: String,
    ) {
        let Some(trade) = self.active_trades.get(&trade_id).cloned() else {
            return;
        };
        let (Some(pa), Some(pb)) = (
            self.players.get(&trade.player_a),
            self.players.get(&trade.player_b),
        ) else {
            self.send_trade_error(
                settling_eid,
                ErrorCode::TradeNotFound,
                "trade partner disconnected",
                Some(settling_req_id),
            );
            self.close_trade_with(trade_id, "failed", Some("disconnect"));
            return;
        };

        let in_flight = self.is_economy_in_flight(pa.character_id)
            || self.is_economy_in_flight(pb.character_id);
        let current = (pa.assets.asset_rev(), pb.assets.asset_rev());
        let changed = [&trade.confirm_a, &trade.confirm_b]
            .into_iter()
            .flatten()
            .any(|c| c.asset_revs != current || c.revision != trade.revision);
        if in_flight || changed {
            self.reset_trade_confirmations(trade_id);
            self.send_trade_error(
                settling_eid,
                ErrorCode::StaleState,
                if in_flight {
                    "an economy commit is in progress; confirm the updated trade"
                } else {
                    "trade assets changed; confirm the updated trade"
                },
                Some(settling_req_id),
            );
            return;
        }

        // Recheck live preconditions (ADR-0023 §4 item 5).
        if pa.state != EntityState::Alive || pb.state != EntityState::Alive {
            self.send_trade_error(
                settling_eid,
                ErrorCode::Dead,
                "cannot settle trade while dead",
                Some(settling_req_id),
            );
            self.close_trade_with(trade_id, "failed", Some("dead"));
            return;
        }
        if pa.is_in_combat(self.tick) || pb.is_in_combat(self.tick) {
            self.send_trade_error(
                settling_eid,
                ErrorCode::InCombat,
                "cannot settle trade while in combat",
                Some(settling_req_id),
            );
            self.close_trade_with(trade_id, "failed", Some("in_combat"));
            return;
        }
        if pa.position.planar_distance(pb.position) > INTERACT_RANGE {
            self.send_trade_error(
                settling_eid,
                ErrorCode::OutOfRange,
                "trade partners moved out of range",
                Some(settling_req_id),
            );
            self.close_trade_with(trade_id, "failed", Some("out_of_range"));
            return;
        }

        // Compute proposed gold and bags on copies.
        let mut next_a = pa.clone_trade_state();
        let mut next_b = pb.clone_trade_state();

        if next_a.gold < trade.offer_a.gold || next_b.gold < trade.offer_b.gold {
            self.send_trade_error(
                settling_eid,
                ErrorCode::InsufficientGold,
                "offered gold no longer available",
                Some(settling_req_id),
            );
            self.close_trade_with(trade_id, "failed", Some("insufficient_gold"));
            return;
        }

        for entry in &trade.offer_a.items {
            if !next_a.try_remove_item(&entry.item_id, entry.quantity) {
                self.send_trade_error(
                    settling_eid,
                    ErrorCode::InsufficientItems,
                    format!("offered item '{}' no longer available", entry.item_id),
                    Some(settling_req_id),
                );
                self.close_trade_with(trade_id, "failed", Some("insufficient_items"));
                return;
            }
        }
        for entry in &trade.offer_b.items {
            if !next_b.try_remove_item(&entry.item_id, entry.quantity) {
                self.send_trade_error(
                    settling_eid,
                    ErrorCode::InsufficientItems,
                    format!("offered item '{}' no longer available", entry.item_id),
                    Some(settling_req_id),
                );
                self.close_trade_with(trade_id, "failed", Some("insufficient_items"));
                return;
            }
        }

        // Add incoming items after removing outgoing items (ADR-0023 §4 item 5).
        for entry in &trade.offer_b.items {
            if next_a.try_add_item(&entry.item_id, entry.quantity) != 0 {
                self.send_trade_error(
                    settling_eid,
                    ErrorCode::InventoryFull,
                    "not enough bag space to complete trade",
                    Some(settling_req_id),
                );
                self.close_trade_with(trade_id, "failed", Some("inventory_full"));
                return;
            }
        }
        for entry in &trade.offer_a.items {
            if next_b.try_add_item(&entry.item_id, entry.quantity) != 0 {
                self.send_trade_error(
                    settling_eid,
                    ErrorCode::InventoryFull,
                    "not enough bag space to complete trade",
                    Some(settling_req_id),
                );
                self.close_trade_with(trade_id, "failed", Some("inventory_full"));
                return;
            }
        }

        // Checked gold math: gold - outgoing + incoming <= MAX_GOLD.
        let a_final_gold = next_a
            .gold
            .checked_sub(trade.offer_a.gold)
            .and_then(|g| g.checked_add(trade.offer_b.gold))
            .filter(|&g| g <= MAX_GOLD);
        let b_final_gold = next_b
            .gold
            .checked_sub(trade.offer_b.gold)
            .and_then(|g| g.checked_add(trade.offer_a.gold))
            .filter(|&g| g <= MAX_GOLD);
        let (Some(a_final_gold), Some(b_final_gold)) = (a_final_gold, b_final_gold) else {
            self.send_trade_error(
                settling_eid,
                ErrorCode::GoldCap,
                format!("trade would exceed the gold cap of {MAX_GOLD}"),
                Some(settling_req_id),
            );
            self.close_trade_with(trade_id, "failed", Some("gold_cap"));
            return;
        };
        next_a.gold = a_final_gold;
        next_b.gold = b_final_gold;

        let rec_a = next_a.to_record_like(pa, self.zone_id);
        let rec_b = next_b.to_record_like(pb, self.zone_id);
        let cid_a = rec_a.id;
        let cid_b = rec_b.id;

        // Allocate save_seq in deterministic ascending character_id order.
        let mut records = [rec_a, rec_b];
        records.sort_by_key(|r| r.id);
        let char_writes: Vec<EconomyCharacterWrite> = records
            .into_iter()
            .map(|rec| {
                let seq = self.store.next_save_seq(rec.id);
                let base_seq = self.store.allocated_save_base(rec.id, seq).unwrap_or(-1);
                EconomyCharacterWrite {
                    record: rec,
                    seq,
                    base_seq,
                    vendor_stock: None,
                }
            })
            .collect();

        // Build conservation ledger.
        let loc_a = format!("character:{cid_a}");
        let loc_b = format!("character:{cid_b}");
        let mut ledger = Vec::new();
        if trade.offer_a.gold > 0 {
            ledger.push(EconomyLedgerEntry {
                from_location: loc_a.clone(),
                to_location: loc_b.clone(),
                asset: "gold".to_string(),
                quantity: trade.offer_a.gold,
            });
        }
        if trade.offer_b.gold > 0 {
            ledger.push(EconomyLedgerEntry {
                from_location: loc_b.clone(),
                to_location: loc_a.clone(),
                asset: "gold".to_string(),
                quantity: trade.offer_b.gold,
            });
        }
        for entry in &trade.offer_a.items {
            ledger.push(EconomyLedgerEntry {
                from_location: loc_a.clone(),
                to_location: loc_b.clone(),
                asset: format!("item:{}", entry.item_id),
                quantity: entry.quantity,
            });
        }
        for entry in &trade.offer_b.items {
            ledger.push(EconomyLedgerEntry {
                from_location: loc_b.clone(),
                to_location: loc_a.clone(),
                asset: format!("item:{}", entry.item_id),
                quantity: entry.quantity,
            });
        }

        let conf_a = trade.confirm_a.expect("confirmed a");
        let conf_b = trade.confirm_b.expect("confirmed b");
        let (primary_cid, primary_conf, extra_cid, extra_conf) = if settling_eid == trade.player_a {
            (cid_a, conf_a.clone(), cid_b, conf_b.clone())
        } else {
            (cid_b, conf_b.clone(), cid_a, conf_a.clone())
        };

        let commit = EconomyCommit {
            actor_character_id: Some(primary_cid),
            request_id: Some(primary_conf.request_id.clone()),
            kind: "trade_confirm".to_string(),
            payload: primary_conf.payload,
            result_json: "{\"status\":\"ok\"}".to_string(),
            now_unix: self.vendor_now_unix(),
            characters: char_writes,
            ledger,
        };
        let extra = EconomyExtraOperation {
            actor_character_id: extra_cid,
            request_id: extra_conf.request_id,
            kind: "trade_confirm".to_string(),
            payload: extra_conf.payload,
            result_json: "{\"status\":\"ok\"}".to_string(),
        };

        if let Some(active) = self.active_trades.get_mut(&trade_id) {
            active.committing = true;
        }
        let in_flight = self.mark_economy_in_flight(&[cid_a, cid_b]);
        self.submit_economy_job(EconomyJob::TradeSettle {
            zone_id: self.zone_id,
            trade_id,
            player_a: trade.player_a,
            player_b: trade.player_b,
            cid_a,
            cid_b,
            conf_a_req_id: conf_a.request_id,
            conf_b_req_id: conf_b.request_id,
            settling_eid,
            settling_req_id,
            next_a_gold: next_a.gold,
            next_a_bag: next_a.bag,
            next_b_gold: next_b.gold,
            next_b_bag: next_b.bag,
            commit,
            extra,
            in_flight,
        });
    }

    #[allow(clippy::too_many_arguments)]
    pub(super) fn apply_trade_settle_result(
        &mut self,
        trade_id: u64,
        player_a: u64,
        player_b: u64,
        cid_a: i64,
        cid_b: i64,
        conf_a_req_id: String,
        conf_b_req_id: String,
        settling_eid: u64,
        settling_req_id: String,
        next_a_gold: u32,
        next_a_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        next_b_gold: u32,
        next_b_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        outcome: Result<EconomyCommitOutcome, crate::persistence::PersistenceError>,
    ) -> Vec<(i64, u32, [Option<super::BagSlot>; super::BAG_CAPACITY])> {
        let mut committed_updates = Vec::new();
        match outcome {
            Ok(EconomyCommitOutcome::Committed { .. }) => {
                self.active_trades.remove(&trade_id);
                if let Some(pa) = self.players.get_mut(&player_a) {
                    pa.assets.set_gold(next_a_gold);
                    pa.assets.set_bag(next_a_bag.clone());
                    pa.dirty.clear_economy();
                    let _ = pa.outbound.try_send(ServerMessage::EconomyResult {
                        request_id: conf_a_req_id,
                        status: "ok".to_string(),
                    });
                    let _ = pa.outbound.try_send(ServerMessage::TradeClosed {
                        zone_epoch: pa.zone_epoch,
                        trade_id,
                        result: "completed".to_string(),
                        reason: None,
                    });
                    pa.send_inventory_sync();
                } else {
                    committed_updates.push((cid_a, next_a_gold, next_a_bag));
                }
                if let Some(pb) = self.players.get_mut(&player_b) {
                    pb.assets.set_gold(next_b_gold);
                    pb.assets.set_bag(next_b_bag.clone());
                    pb.dirty.clear_economy();
                    let _ = pb.outbound.try_send(ServerMessage::EconomyResult {
                        request_id: conf_b_req_id,
                        status: "ok".to_string(),
                    });
                    let _ = pb.outbound.try_send(ServerMessage::TradeClosed {
                        zone_epoch: pb.zone_epoch,
                        trade_id,
                        result: "completed".to_string(),
                        reason: None,
                    });
                    pb.send_inventory_sync();
                } else {
                    committed_updates.push((cid_b, next_b_gold, next_b_bag));
                }
            }
            Ok(EconomyCommitOutcome::StaleSave) => {
                self.restore_discarded_economy_memory();
                self.send_trade_error(
                    settling_eid,
                    ErrorCode::EconomyConflict,
                    "trade conflicted with a concurrent character change; please retry",
                    Some(settling_req_id),
                );
                self.close_trade_with(trade_id, "failed", Some("economy_conflict"));
            }
            Ok(EconomyCommitOutcome::GoldCap) => {
                self.restore_discarded_economy_memory();
                self.send_trade_error(
                    settling_eid,
                    ErrorCode::GoldCap,
                    format!("trade would exceed the gold cap of {MAX_GOLD}"),
                    Some(settling_req_id),
                );
                self.close_trade_with(trade_id, "failed", Some("gold_cap"));
            }
            Ok(EconomyCommitOutcome::ConflictingRequestId) => {
                self.restore_discarded_economy_memory();
                self.send_trade_error(
                    settling_eid,
                    ErrorCode::BadMessage,
                    "request_id reused with different payload",
                    Some(settling_req_id),
                );
                self.close_trade_with(trade_id, "failed", Some("bad_message"));
            }
            Ok(EconomyCommitOutcome::Replayed { .. }) => {
                self.active_trades.remove(&trade_id);
                if let Some(p) = self.players.get(&settling_eid) {
                    let _ = p.outbound.try_send(ServerMessage::EconomyResult {
                        request_id: settling_req_id,
                        status: "ok".to_string(),
                    });
                    p.send_inventory_sync();
                }
            }
            Err(err) => {
                tracing::error!(trade_id, error = %err, "two-character trade commit failed");
                self.restore_discarded_economy_memory();
                self.send_trade_error(
                    settling_eid,
                    ErrorCode::PersistenceFailed,
                    "trade could not be saved",
                    Some(settling_req_id),
                );
                self.close_trade_with(trade_id, "failed", Some("persistence_failed"));
            }
        }
        self.clear_economy_in_flight(&[cid_a, cid_b]);
        committed_updates
    }
}
