//! Per-character in-memory versions and ordered writes.

use super::*;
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

pub(super) struct Node {
    pub base: i64,
    pub state: NodeState,
    pub attempts: usize,
    pub queued: Option<CharacterRecord>,
    pub retained: Option<CharacterRecord>,
    pub preflushed: bool,
}

#[derive(Default)]
pub(super) struct Chain {
    /// In-memory version of this character's latest snapshot.
    pub head: i64,
    pub nodes: BTreeMap<i64, Node>,
    pub initialization_failed: bool,
}

#[derive(Default)]
pub(super) struct SaveChains {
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
                chain.nodes.insert(
                    seq,
                    Node {
                        base,
                        state: NodeState::Pending,
                        attempts: 1,
                        queued: None,
                        retained: None,
                        preflushed: false,
                    },
                );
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
    writes: Vec<(i64, i64)>,
    done: bool,
}

impl ChainGuard {
    pub fn new(chains: &SharedChains, writes: Vec<(i64, i64)>) -> Self {
        let writes = {
            let c = chains.lock().expect("save chain mutex poisoned");
            writes
                .into_iter()
                .filter(|(id, seq)| {
                    c.chars
                        .get(id)
                        .and_then(|c| c.nodes.get(seq))
                        .is_some_and(|n| matches!(n.state, NodeState::Pending | NodeState::Retry))
                })
                .collect()
        };
        Self {
            chains: Arc::clone(chains),
            writes,
            done: false,
        }
    }

    fn finish(&mut self, finish: Finish, retain: Option<CharacterRecord>) {
        self.done = true;
        let Ok(mut c) = self.chains.lock() else {
            return;
        };
        let mut retain = retain;
        for (id, seq) in self.writes.iter().rev() {
            let Some(chain) = c.chars.get_mut(id) else {
                continue;
            };
            let Some(node) = chain.nodes.get_mut(seq) else {
                continue;
            };
            node.queued = None;
            match finish {
                Finish::Commit => {
                    node.state = NodeState::Committed;
                    node.retained = None;
                    node.attempts = 0;
                }
                Finish::Retry => {
                    node.state = NodeState::Retry;
                    node.retained = retain.take();
                }
                Finish::Discard => {
                    node.attempts = node.attempts.saturating_sub(1);
                    if node.attempts == 0 {
                        node.state = NodeState::Discarded;
                        node.retained = None;
                        let base = node.base;
                        if chain.head == *seq {
                            chain.head = base;
                            // Roll back over any immediately preceding discarded
                            // versions that themselves left no gap behind.
                            while let Some(prev) = chain.nodes.get(&chain.head) {
                                if prev.state == NodeState::Discarded {
                                    let previous = prev.base;
                                    let stored_successor = chain.head;
                                    if previous >= stored_successor {
                                        break;
                                    }
                                    // A discarded predecessor may have been
                                    // discarded for CAS reasons. Rolling back to
                                    // the original memory version is still safe.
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
}
