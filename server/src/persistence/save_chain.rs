//! Per-character in-memory versions and ordered writes.

use super::*;
use std::cell::RefCell;
use std::sync::Condvar;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(super) enum NodeState {
    Pending,
    Committed,
    /// Storage failed. The retained snapshot must commit before any later write.
    Retry,
    /// Cancelled or discarded. The version was not written.
    Discarded,
}

#[derive(Debug, Default)]
struct TicketInfo {
    cancelled: bool,
    recovery: Option<SaveTicket>,
    restored: Option<CharacterRecord>,
    completed: Option<NodeState>,
}

/// Identifies one allocation even when a rolled-back version is reused.
#[derive(Debug, Clone)]
pub struct SaveTicket {
    seq: i64,
    inner: Option<Arc<TicketInner>>,
}

#[derive(Debug)]
struct TicketInner {
    character_id: i64,
    info: Mutex<TicketInfo>,
}

impl SaveTicket {
    pub fn untracked(seq: i64) -> Self {
        Self { seq, inner: None }
    }

    fn new(character_id: i64, seq: i64) -> Self {
        Self {
            seq,
            inner: Some(Arc::new(TicketInner {
                character_id,
                info: Mutex::new(TicketInfo::default()),
            })),
        }
    }

    pub fn seq(&self) -> i64 {
        self.seq
    }

    pub fn character_id(&self) -> Option<i64> {
        self.inner.as_ref().map(|i| i.character_id)
    }

    pub(super) fn is_cancelled(&self) -> bool {
        self.inner
            .as_ref()
            .is_some_and(|i| i.info.lock().expect("save ticket mutex poisoned").cancelled)
    }

    fn same(&self, other: &Self) -> bool {
        match (&self.inner, &other.inner) {
            (Some(a), Some(b)) => Arc::ptr_eq(a, b),
            _ => false,
        }
    }

    fn direct_replacement(&self) -> Option<(SaveTicket, CharacterRecord)> {
        let inner = self.inner.as_ref()?;
        let info = inner.info.lock().expect("save ticket mutex poisoned");
        match (&info.recovery, &info.restored) {
            (Some(next), Some(record)) if info.cancelled => Some((next.clone(), record.clone())),
            _ => None,
        }
    }

    /// Follows replacements when the write, or its replacement, was dropped.
    pub fn replacement(&self) -> Option<(SaveTicket, CharacterRecord)> {
        let mut current = self.clone();
        let mut result = None;
        while let Some((next, record)) = current.direct_replacement() {
            current = next.clone();
            result = Some((next, record));
        }
        result
    }

    fn set_completed(&self, state: NodeState) {
        if let Some(inner) = &self.inner {
            inner
                .info
                .lock()
                .expect("save ticket mutex poisoned")
                .completed = Some(state);
        }
    }

    fn completed(&self) -> Option<NodeState> {
        self.inner
            .as_ref()
            .and_then(|i| i.info.lock().expect("save ticket mutex poisoned").completed)
    }
}

thread_local! {
    static ACTIVE: RefCell<Vec<SaveTicket>> = const { RefCell::new(Vec::new()) };
}

/// Binds one synchronous persistence operation to the allocations it captured.
pub(super) struct WriteContext {
    previous: Vec<SaveTicket>,
}

impl WriteContext {
    pub(super) fn enter(tickets: Vec<SaveTicket>) -> Self {
        let previous = ACTIVE.with(|a| a.replace(tickets));
        Self { previous }
    }
}

impl Drop for WriteContext {
    fn drop(&mut self) {
        let previous = std::mem::take(&mut self.previous);
        ACTIVE.with(|a| {
            a.replace(previous);
        });
    }
}

fn active_ticket(id: i64, seq: i64) -> Option<SaveTicket> {
    ACTIVE.with(|a| {
        a.borrow()
            .iter()
            .find(|t| t.seq == seq && t.character_id() == Some(id))
            .cloned()
    })
}

pub(super) fn consume_dropped(chains: &SharedChains, ticket: &SaveTicket) {
    if let Some(id) = ticket.character_id() {
        let mut c = chains.lock().expect("save chain mutex poisoned");
        if let Some(chain) = c.chars.get_mut(&id) {
            chain.dropped.retain(|d| !d.ticket.same(ticket));
        }
    }
}

pub(super) fn active_cancelled() -> Option<(i64, i64)> {
    ACTIVE.with(|a| {
        a.borrow()
            .iter()
            .find(|t| t.is_cancelled())
            .and_then(|t| t.character_id().map(|id| (id, t.seq)))
    })
}

pub(super) struct Node {
    pub base: i64,
    pub state: NodeState,
    pub attempts: usize,
    pub queued: Option<CharacterRecord>,
    pub retained: Option<CharacterRecord>,
    pub preflushed: bool,
    pub ticket: SaveTicket,
    pub snapshot: Option<CharacterRecord>,
    pub before: Option<CharacterRecord>,
}

impl Node {
    fn pending(id: i64, base: i64, seq: i64) -> Self {
        Self {
            base,
            state: NodeState::Pending,
            attempts: 1,
            queued: None,
            retained: None,
            preflushed: false,
            ticket: SaveTicket::new(id, seq),
            snapshot: None,
            before: None,
        }
    }
}

pub(super) struct DroppedWrite {
    seq: i64,
    record: Option<CharacterRecord>,
    ticket: SaveTicket,
}

#[derive(Default)]
pub(super) struct Chain {
    /// In-memory version of this character's latest snapshot.
    pub head: i64,
    pub nodes: BTreeMap<i64, Node>,
    pub initialization_failed: bool,
    pub(super) dropped: Vec<DroppedWrite>,
    pub restored_for_zone: Option<RestoreMemory>,
}

#[derive(Clone, Debug)]
pub struct RestoreMemory {
    pub restored: CharacterRecord,
    pub discarded: Vec<CharacterRecord>,
}

#[derive(Default)]
pub(super) struct SaveChains {
    pub economy_in_flight: BTreeMap<i64, usize>,
    pub chars: BTreeMap<i64, Chain>,
    pub changed: Arc<Condvar>,
}

impl SaveChains {
    pub fn allocate(&mut self, id: i64, branch_base: Option<i64>) -> i64 {
        let chain = self.chars.get_mut(&id).expect("initialized save chain");
        let base = branch_base.unwrap_or(chain.head);
        let seq = base + 1;
        match chain.nodes.get_mut(&seq) {
            Some(node)
                if branch_base.is_some()
                    && node.base == base
                    && node.state != NodeState::Discarded =>
            {
                node.attempts += 1;
            }
            _ => {
                chain.nodes.insert(seq, Node::pending(id, base, seq));
            }
        }
        if branch_base.is_none() || chain.head < seq {
            chain.head = seq;
        }
        seq
    }

    pub fn notify(&self) {
        self.changed.notify_all();
    }

    pub fn ticket(&self, id: i64, seq: i64) -> SaveTicket {
        self.chars
            .get(&id)
            .and_then(|c| c.nodes.get(&seq))
            .map(|n| n.ticket.clone())
            .unwrap_or_else(|| SaveTicket::untracked(seq))
    }

    /// Captures the allocation used by a caller of the numeric sequence API.
    pub fn capture(&mut self, id: i64, seq: i64, record: Option<&CharacterRecord>) -> SaveTicket {
        let Some(chain) = self.chars.get_mut(&id) else {
            return SaveTicket::untracked(seq);
        };

        let current = chain.nodes.get(&seq);
        let current_active = current.is_some_and(|n| {
            matches!(n.state, NodeState::Pending | NodeState::Retry) || n.preflushed
        });

        let matching = chain.dropped.iter().position(|d| {
            d.seq == seq
                && match (&d.record, record) {
                    (Some(old), Some(incoming)) => old == incoming,
                    _ => false,
                }
        });
        if let Some(index) = matching {
            // A new registered snapshot can legitimately equal an old dropped one.
            let replacement_matches = current.is_some_and(|n| {
                current_active && n.snapshot.as_ref().is_some_and(|s| Some(s) == record)
            });
            if !replacement_matches {
                return chain.dropped.remove(index).ticket;
            }
        }

        if !current_active {
            if let Some(index) = chain.dropped.iter().position(|d| d.seq == seq) {
                return chain.dropped.remove(index).ticket;
            }
        }
        chain
            .nodes
            .get(&seq)
            .map(|n| n.ticket.clone())
            .unwrap_or_else(|| SaveTicket::untracked(seq))
    }
}

pub(super) type SharedChains = Arc<Mutex<SaveChains>>;

#[derive(Clone, Copy, PartialEq, Eq)]
enum Finish {
    Commit,
    Discard,
    Retry,
}

/// Records completion and wakes writes waiting for this one.
pub(super) struct ChainGuard {
    chains: SharedChains,
    writes: Vec<(i64, i64, SaveTicket)>,
    done: bool,
    recover: bool,
    deferred_logs: Option<DeferredLogSink>,
}

impl ChainGuard {
    pub fn new(chains: &SharedChains, writes: Vec<(i64, i64)>) -> Self {
        let writes = {
            let c = chains.lock().expect("save chain mutex poisoned");
            writes
                .into_iter()
                .filter_map(|(id, seq)| {
                    let node = c.chars.get(&id).and_then(|c| c.nodes.get(&seq))?;
                    if !matches!(node.state, NodeState::Pending | NodeState::Retry) {
                        return None;
                    }
                    if let Some(active) = active_ticket(id, seq) {
                        if active.is_cancelled() || !active.same(&node.ticket) {
                            return None;
                        }
                    }
                    Some((id, seq, node.ticket.clone()))
                })
                .collect()
        };
        Self {
            chains: Arc::clone(chains),
            writes,
            done: false,
            recover: false,
            deferred_logs: None,
        }
    }

    /// Internal predecessor writes operate on the node currently in the chain.
    pub fn internal(chains: &SharedChains, id: i64, seq: i64) -> Self {
        let _context = WriteContext::enter(Vec::new());
        Self::new(chains, vec![(id, seq)])
    }

    pub fn economy(mut self, guard: &SqliteGuard<'_>) -> Self {
        self.recover = true;
        let logs = guard.log_sink();
        self.deferred_logs = Some(logs.clone());
        if let Ok(mut c) = self.chains.lock() {
            for (id, seq, ticket) in &self.writes {
                let Some(chain) = c.chars.get_mut(id) else {
                    continue;
                };
                if !chain.nodes.get(seq).is_some_and(|n| n.ticket.same(ticket)) {
                    continue;
                }
                let earlier = chain
                    .nodes
                    .range(..*seq)
                    .rev()
                    .find(|(_, n)| matches!(n.state, NodeState::Pending | NodeState::Retry))
                    .and_then(|(_, n)| {
                        n.retained
                            .clone()
                            .or_else(|| n.queued.clone())
                            .or_else(|| n.snapshot.clone())
                    });
                let before = earlier.or_else(|| match read_character_by_id(guard, &logs, *id) {
                    Ok(record) => record,
                    Err(err) => {
                        logs.push(DeferredSqliteLog::ReadPreCommitCharacterFailed {
                            character_id: *id,
                            error: err.to_string(),
                        });
                        None
                    }
                });
                if let Some(node) = chain.nodes.get_mut(seq) {
                    node.before = before;
                }
            }
        }
        self
    }

    fn finish(&mut self, finish: Finish, retain: Option<CharacterRecord>) {
        self.done = true;
        let mut dropped_logs = Vec::new();
        {
            let Ok(mut c) = self.chains.lock() else {
                return;
            };
            let mut retain = retain;
            for (id, seq, ticket) in self.writes.iter().rev() {
                let Some(chain) = c.chars.get_mut(id) else {
                    continue;
                };
                let Some(node) = chain.nodes.get_mut(seq) else {
                    continue;
                };
                if !node.ticket.same(ticket) || ticket.is_cancelled() {
                    continue;
                }
                node.queued = None;
                match finish {
                    Finish::Commit => {
                        node.state = NodeState::Committed;
                        node.retained = None;
                        node.attempts = 0;
                        ticket.set_completed(NodeState::Committed);
                    }
                    Finish::Retry => {
                        node.state = NodeState::Retry;
                        node.retained = retain.take();
                        ticket.set_completed(NodeState::Retry);
                    }
                    Finish::Discard => {
                        node.attempts = node.attempts.saturating_sub(1);
                        if node.attempts == 0 {
                            node.state = NodeState::Discarded;
                            node.retained = None;
                            ticket.set_completed(NodeState::Discarded);
                            let base = node.base;
                            let has_successors = chain.head > *seq;
                            if self.recover && has_successors {
                                chain.recover_from(*id, *seq, base, &mut dropped_logs);
                            } else if chain.head == *seq {
                                chain.head = base;
                                // Roll back over any immediately preceding discarded
                                // versions that themselves left no gap behind.
                                while let Some(prev) = chain.nodes.get(&chain.head) {
                                    if prev.state == NodeState::Discarded {
                                        let previous = prev.base;
                                        if previous >= chain.head {
                                            break;
                                        }
                                        chain.head = previous;
                                    } else {
                                        break;
                                    }
                                }
                            }
                        }
                    }
                }
                let chain = c.chars.get_mut(id).expect("existing chain");
                chain.prune();
            }
            c.notify();
        }
        if !dropped_logs.is_empty() {
            if let Some(sink) = &self.deferred_logs {
                sink.extend(dropped_logs);
            } else {
                let deferred = DeferredSqliteLogs::default();
                deferred.sink().extend(dropped_logs);
            }
        }
    }

    pub fn commit(mut self) {
        self.finish(Finish::Commit, None);
    }

    pub fn retry(mut self, record: CharacterRecord) {
        self.finish(Finish::Retry, Some(record));
    }
}

impl Drop for ChainGuard {
    fn drop(&mut self) {
        if !self.done {
            self.finish(Finish::Discard, None);
        }
    }
}

impl Chain {
    fn recover_from(&mut self, id: i64, seq: i64, base: i64, logs: &mut Vec<DeferredSqliteLog>) {
        let restored = self.nodes.get(&seq).and_then(|n| n.before.clone());
        let successor_keys: Vec<i64> = self.nodes.range((seq + 1)..).map(|(&key, _)| key).collect();

        let mut discarded = Vec::new();
        if let Some(node) = self.nodes.get(&seq) {
            if let Some(snapshot) = &node.snapshot {
                discarded.push(snapshot.clone());
            }
        }

        let recovery_ticket = restored.as_ref().map(|_| SaveTicket::new(id, base + 1));

        for key in successor_keys {
            let Some(node) = self.nodes.remove(&key) else {
                continue;
            };
            if !matches!(node.state, NodeState::Pending | NodeState::Retry) {
                continue;
            }
            logs.push(DeferredSqliteLog::DroppedChainedWrite {
                character_id: id,
                base_seq: node.base,
                save_seq: key,
                failed_base_seq: base,
            });
            let record = node
                .queued
                .clone()
                .or_else(|| node.retained.clone())
                .or_else(|| node.snapshot.clone());
            if let Some(record) = &record {
                discarded.push(record.clone());
            }
            if let Some(inner) = &node.ticket.inner {
                let mut info = inner.info.lock().expect("save ticket mutex poisoned");
                info.cancelled = true;
                info.recovery = recovery_ticket.clone();
                info.restored = restored.clone();
            }
            self.dropped.push(DroppedWrite {
                seq: key,
                record,
                ticket: node.ticket,
            });
        }
        // Bound tombstones for callers that never submit their dropped writes.
        if self.dropped.len() > 256 {
            let excess = self.dropped.len() - 256;
            self.dropped.drain(..excess);
        }

        self.head = base;
        if let (Some(record), Some(ticket)) = (restored, recovery_ticket) {
            let mut fresh = Node::pending(id, base, base + 1);
            fresh.ticket = ticket;
            fresh.queued = Some(record.clone());
            fresh.snapshot = Some(record.clone());
            self.nodes.insert(base + 1, fresh);
            self.head = base + 1;

            if let Some(previous) = self.restored_for_zone.take() {
                discarded.extend(previous.discarded);
            }
            self.restored_for_zone = Some(RestoreMemory {
                restored: record,
                discarded,
            });
        }
    }

    pub fn prune(&mut self) {
        if self.nodes.len() <= 256 {
            return;
        }
        let keep_from = *self
            .nodes
            .keys()
            .nth(self.nodes.len() - 128)
            .unwrap_or(&self.head);
        self.nodes.retain(|seq, n| {
            *seq >= keep_from || matches!(n.state, NodeState::Pending | NodeState::Retry)
        });
    }

    pub fn clear_session(&mut self, stored: i64) {
        self.nodes.clear();
        self.dropped.clear();
        self.head = stored;
        self.initialization_failed = false;
        self.restored_for_zone = None;
    }
}

/// Completes the fresh save that replaced a dropped write.
pub(super) fn complete_recovery(
    conn: &Arc<Mutex<Connection>>,
    chains: &SharedChains,
    ticket: &SaveTicket,
) -> Result<(), PersistenceError> {
    let (replacement, _) = ticket
        .replacement()
        .expect("cancelled save has a replacement");
    let id = replacement.character_id().expect("tracked recovery save");
    let seq = replacement.seq();

    match replacement.completed() {
        Some(NodeState::Committed) => return Ok(()),
        Some(NodeState::Discarded) => {
            return Err(PersistenceError::StaleSave {
                character_id: id,
                seq,
                base_seq: Some(seq - 1),
                stored_seq: None,
            })
        }
        _ => {}
    }

    let _context = WriteContext::enter(vec![replacement.clone()]);
    // Apply every queued predecessor and the replacement itself. Locking for
    // the following sequence flushes all queued writes before returning.
    let guard = lock_ordered_writes(conn, chains, &[(id, seq + 1)])?;

    match replacement.completed() {
        Some(NodeState::Committed) => Ok(()),
        Some(NodeState::Discarded) => Err(PersistenceError::StaleSave {
            character_id: id,
            seq,
            base_seq: Some(seq - 1),
            stored_seq: read_stored_save_seq(&guard, id).ok().flatten(),
        }),
        _ => Err(PersistenceError::Io(std::io::Error::other(
            "restored character save has not committed",
        ))),
    }
}

/// Marks economy commits as active until they return, including on failure.
/// Ordinary background saves and autosaves do not use this marker.
pub struct EconomyInFlight {
    chains: SharedChains,
    ids: Vec<i64>,
}

impl EconomyInFlight {
    /// Keeps the same characters marked in flight if the worker must recover a panicked job.
    pub(crate) fn duplicate_for_recovery(&self) -> Self {
        Self::new(&self.chains, self.ids.iter().copied())
    }

    pub(super) fn new(chains: &SharedChains, ids: impl IntoIterator<Item = i64>) -> Self {
        let ids: Vec<i64> = ids.into_iter().collect();
        {
            let mut c = chains.lock().expect("save chain mutex poisoned");
            for id in &ids {
                *c.economy_in_flight.entry(*id).or_default() += 1;
            }
        }
        Self {
            chains: Arc::clone(chains),
            ids,
        }
    }
}

impl Drop for EconomyInFlight {
    fn drop(&mut self) {
        let mut c = self
            .chains
            .lock()
            .unwrap_or_else(std::sync::PoisonError::into_inner);
        for id in &self.ids {
            if let Some(n) = c.economy_in_flight.get_mut(id) {
                *n -= 1;
                if *n == 0 {
                    c.economy_in_flight.remove(id);
                }
            }
        }
    }
}
