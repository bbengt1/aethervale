//! Shared, load-test-only diagnostics for every client used by the load bots.
use crate::protocol::ServerMessage;
use std::sync::{Arc, Mutex, MutexGuard};
use std::task::{Poll, Waker};
use std::time::Duration;

/// Upper bound for any single load-bot message wait (server trade idle timeout: 120 s).
pub(crate) const MAX_WAIT: Duration = Duration::from_secs(30);

struct InventoryFlight {
    kind: String,
    request_id: Option<String>,
    frame: Vec<u8>,
    conflict_seen: bool,
    retry_pending: bool,
}

#[derive(Default)]
struct State {
    inventory: Option<InventoryFlight>,
    step: String,
    command: Option<String>,
    last: Option<String>,
    last_event: Option<String>,
    fatal: Option<String>,
    waker: Option<Waker>,
}

pub(crate) struct LoadTrace {
    index: usize,
    state: Mutex<State>,
}

fn is_inventory_action(kind: &str) -> bool {
    matches!(
        kind,
        "LootPickup"
            | "ItemEquip"
            | "ItemUnequip"
            | "ItemUse"
            | "ItemDrop"
            | "WorldObjectInteract"
            | "CraftRequest"
            | "QuestTurnIn"
    )
}

/// Explicit list of contention errors the load bots may recover from.
pub(crate) fn expected_load_error(code: &str, message: &str) -> bool {
    matches!(code, "loot_not_found" | "object_unavailable")
        || (code == "invalid_target" && message == "target NPC is dead")
        || (code == "out_of_range" && message.starts_with("target is out of range"))
}

fn shorten(s: String) -> String {
    const LIMIT: usize = 600;
    if s.chars().count() <= LIMIT {
        s
    } else {
        let mut t: String = s.chars().take(LIMIT).collect();
        t.push_str("...");
        t
    }
}

fn summary(msg: &ServerMessage) -> String {
    match msg {
        ServerMessage::WorldSnapshot { server_tick, .. } => {
            format!("WorldSnapshot {{ server_tick: {server_tick} }}")
        }
        _ => shorten(format!("{msg:?}")),
    }
}

impl State {
    fn describe_step(&self) -> String {
        match &self.command {
            Some(c) if self.step != *c => format!("{} (last command: {c})", self.step),
            _ => self.step.clone(),
        }
    }

    fn describe_last(&self) -> String {
        match (&self.last, &self.last_event) {
            (Some(last), Some(event)) if last != event => {
                format!("{last}; last non-periodic event: {event}")
            }
            (Some(last), _) => last.clone(),
            _ => "none".into(),
        }
    }
}

impl LoadTrace {
    pub(crate) fn new(index: usize) -> Arc<Self> {
        Arc::new(Self {
            index,
            state: Mutex::new(State {
                step: "connecting".into(),
                ..State::default()
            }),
        })
    }

    fn state(&self) -> MutexGuard<'_, State> {
        self.state.lock().unwrap_or_else(|e| e.into_inner())
    }

    pub(crate) fn step(&self, step: &str) {
        self.state().step = step.to_string();
    }

    pub(crate) fn sent(&self, frame: &[u8]) {
        let Some(value) = frame
            .get(4..)
            .and_then(|p| serde_json::from_slice::<serde_json::Value>(p).ok())
        else {
            return;
        };
        let Some(kind) = value.get("type").and_then(|v| v.as_str()) else {
            return;
        };
        if matches!(kind, "Ping" | "MoveInput") {
            return;
        }
        {
            let mut s = self.state();
            if is_inventory_action(kind) {
                let request_id = value
                    .get("request_id")
                    .and_then(|v| v.as_str())
                    .filter(|id| !id.is_empty())
                    .map(str::to_string);
                let is_retry = s.inventory.as_ref().is_some_and(|f| {
                    f.retry_pending
                        && f.kind == kind
                        && f.request_id == request_id
                        && f.frame == frame
                });
                if is_retry {
                    if let Some(f) = s.inventory.as_mut() {
                        f.retry_pending = false;
                    }
                } else {
                    s.inventory = Some(InventoryFlight {
                        kind: kind.to_string(),
                        request_id,
                        frame: frame.to_vec(),
                        conflict_seen: false,
                        retry_pending: false,
                    });
                }
            } else if kind != "ZoneTransferReady" {
                s.inventory = None;
            }
        }
        // Only log the command type and correlation fields, never credentials.
        let command = match value.get("request_id").and_then(|v| v.as_str()) {
            Some(id) => format!("{kind} {{ request_id: {id} }}"),
            None => kind.to_string(),
        };
        let mut s = self.state();
        s.step = format!("after sending {kind}");
        s.command = Some(command);
    }

    pub(crate) fn received(&self, msg: &ServerMessage) {
        let text = summary(msg);
        let mut s = self.state();
        if !matches!(
            msg,
            ServerMessage::WorldSnapshot { .. } | ServerMessage::Pong { .. }
        ) {
            s.last_event = Some(text.clone());
        }
        s.last = Some(text);
    }

    /// Allow one conflict only for the inventory action currently in flight.
    /// The ID is read from the wire, so this also works with #278's added fields.
    pub(crate) fn exempt_inventory_conflict(
        &self,
        code: &str,
        command: Option<&str>,
        request_id: Option<&str>,
    ) -> bool {
        if code != "economy_conflict" {
            return false;
        }
        let Some(id) = request_id.filter(|id| !id.is_empty()) else {
            return false;
        };
        let mut s = self.state();
        if s.fatal.is_some() {
            return false;
        }
        let Some(f) = s.inventory.as_mut() else {
            return false;
        };
        if f.conflict_seen
            || f.request_id.as_deref() != Some(id)
            || command.is_some_and(|c| c != f.kind)
        {
            return false;
        }
        f.conflict_seen = true;
        f.retry_pending = true;
        true
    }

    pub(crate) fn has_pending_retry(&self) -> bool {
        self.state()
            .inventory
            .as_ref()
            .is_some_and(|f| f.retry_pending)
    }

    pub(crate) fn pending_retry(&self) -> Option<Vec<u8>> {
        let s = self.state();
        s.inventory
            .as_ref()
            .filter(|f| f.retry_pending)
            .map(|f| f.frame.clone())
    }

    pub(crate) fn finish_inventory(&self) {
        let mut s = self.state();
        if !s.inventory.as_ref().is_some_and(|f| f.retry_pending) {
            s.inventory = None;
        }
    }

    /// Latch the first unexpected error. Later commands cannot clear it.
    pub(crate) fn unexpected(&self, code: &str, message: &str, request_id: Option<&str>) -> String {
        let mut s = self.state();
        let request = request_id
            .map(|id| format!(" (request_id: {id})"))
            .unwrap_or_default();
        let error = format!(
            "player {}: unexpected Error {code}: {message}{request}; step: {}",
            self.index + 1,
            s.describe_step()
        );
        if s.fatal.is_none() {
            s.fatal = Some(error.clone());
            eprintln!("{error}");
        }
        if let Some(w) = s.waker.take() {
            w.wake();
        }
        error
    }

    pub(crate) fn fatal(&self) -> Option<String> {
        self.state().fatal.clone()
    }

    pub(crate) async fn failed(&self) -> String {
        std::future::poll_fn(|cx| {
            let mut s = self.state();
            if let Some(e) = &s.fatal {
                Poll::Ready(e.clone())
            } else {
                s.waker = Some(cx.waker().clone());
                Poll::Pending
            }
        })
        .await
    }

    pub(crate) fn timeout(&self, what: &str, wait: Duration) -> String {
        let s = self.state();
        format!(
            "timed out after {wait:?} waiting for {what}; player {}; step: {}; last message received: {}",
            self.index + 1,
            s.describe_step(),
            s.describe_last()
        )
    }

    pub(crate) fn context(&self, error: String, what: &str) -> String {
        let s = self.state();
        format!(
            "player {}: {what}: {error}; step: {}; last message received: {}",
            self.index + 1,
            s.describe_step(),
            s.describe_last()
        )
    }
}
