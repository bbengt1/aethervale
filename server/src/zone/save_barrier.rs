//! Shared per-character barriers for final saves after leaving the world.
//!
//! A barrier remains only while a final save is pending or being retried after
//! a storage failure. A final save that loses its compare-and-swap is discarded,
//! leaving the stored state, and its barrier is released.

use super::{CharacterRecord, CharacterStore};
use crate::persistence::{PersistenceError, SaveTicket};
use std::collections::HashMap;
use std::sync::{Arc, Mutex};
use tokio::sync::watch;

struct Entry {
    record: CharacterRecord,
    generation: u64,
    done: Option<watch::Receiver<bool>>,
}

#[derive(Default)]
struct Inner {
    entries: HashMap<i64, Entry>,
    generation: u64,
}

#[derive(Clone, Default)]
pub(super) struct SaveBarriers {
    inner: Arc<Mutex<Inner>>,
}

struct Completion {
    barriers: SaveBarriers,
    character_id: i64,
    generation: u64,
    done: watch::Sender<bool>,
    finished: bool,
}

impl Drop for Completion {
    fn drop(&mut self) {
        {
            let mut inner = self
                .barriers
                .inner
                .lock()
                .expect("save barrier mutex poisoned");
            if let Some(entry) = inner.entries.get_mut(&self.character_id) {
                if entry.generation == self.generation {
                    if self.finished {
                        inner.entries.remove(&self.character_id);
                    } else {
                        entry.done = None;
                    }
                }
            }
        }
        let _ = self.done.send(true);
    }
}

/// Saves the final snapshot, or follows it to the restored save if an earlier
/// economy commit dropped it. The barrier remains held until that save finishes.
async fn save_final(
    store: &Arc<dyn CharacterStore>,
    record: CharacterRecord,
    ticket: SaveTicket,
) -> (Result<(), PersistenceError>, CharacterRecord) {
    let mut record = record;
    let mut result = match ticket.replacement() {
        Some(_) => Err(PersistenceError::DroppedSave {
            character_id: record.id,
            seq: ticket.seq(),
        }),
        None => store.save_tracked(record.clone(), ticket.clone()).await,
    };
    let mut current = ticket;
    while let Some((replacement, restored)) = current.replacement() {
        record = restored;
        result = store.finish_recovered_save(current.clone()).await;
        current = replacement;
    }
    (result, record)
}

pub(super) fn final_save_error_level(err: &PersistenceError) -> tracing::Level {
    match err {
        PersistenceError::StaleSave { .. } => tracing::Level::WARN,
        _ => tracing::Level::ERROR,
    }
}

/// Returns true when the final save is finished: committed, or discarded because
/// the stored character no longer matches its base.
pub(super) fn finish_final_save(character_id: i64, result: &Result<(), PersistenceError>) -> bool {
    match result {
        Ok(()) => true,
        Err(
            err @ PersistenceError::StaleSave {
                base_seq,
                stored_seq,
                ..
            },
        ) if final_save_error_level(err) == tracing::Level::WARN => {
            tracing::warn!(
                character_id,
                base_seq = ?base_seq,
                stored_seq = ?stored_seq,
                "discarding stale final save; stored state wins and save barrier is released"
            );
            true
        }
        Err(err) => {
            tracing::error!(
                character_id,
                error = %err,
                "final save failed; holding save barrier"
            );
            false
        }
    }
}

impl SaveBarriers {
    fn lock(&self) -> std::sync::MutexGuard<'_, Inner> {
        self.inner.lock().expect("save barrier mutex poisoned")
    }

    pub(super) fn contains_key(&self, id: &i64) -> bool {
        self.lock().entries.contains_key(id)
    }

    pub(super) fn insert(&mut self, id: i64, record: CharacterRecord, err: &PersistenceError) {
        if matches!(err, PersistenceError::StaleSave { .. }) {
            self.remove(&id);
            return;
        }
        let mut inner = self.lock();
        inner.generation += 1;
        let generation = inner.generation;
        inner.entries.insert(
            id,
            Entry {
                record,
                generation,
                done: None,
            },
        );
    }

    pub(super) fn remove(&mut self, id: &i64) {
        self.lock().entries.remove(id);
    }

    fn remember(&self, id: i64, generation: u64, record: CharacterRecord) {
        let mut inner = self.lock();
        if let Some(entry) = inner.entries.get_mut(&id) {
            if entry.generation == generation {
                entry.record = record;
            }
        }
    }

    fn complete(&self, id: i64, generation: u64, finished: bool) {
        if finished {
            let mut inner = self.lock();
            if inner
                .entries
                .get(&id)
                .is_some_and(|e| e.generation == generation)
            {
                inner.entries.remove(&id);
            }
        }
    }

    pub(super) async fn save_on_leave(
        &mut self,
        store: &Arc<dyn CharacterStore>,
        record: CharacterRecord,
    ) -> Result<(), &'static str> {
        let ticket = store.allocate_tracked_save(record.id);
        let (result, record) = save_final(store, record, ticket).await;
        if finish_final_save(record.id, &result) {
            self.remove(&record.id);
            Ok(())
        } else {
            let err = result.expect_err("unfinished final save has an error");
            self.insert(record.id, record, &err);
            Err("final save failed; save barrier held")
        }
    }

    /// Reserves a save barrier for a departing player whose economy commit is
    /// still in flight. Relog attempts see `contains_key() == true` (returning
    /// `character_saving`), and `ensure_cleared` waits until the economy commit
    /// finishes and `start()` replaces this reservation with the final save.
    #[cfg(test)]
    pub(super) fn is_saving(&self, character_id: i64) -> bool {
        self.lock().entries.contains_key(&character_id)
    }

    pub(super) fn reserve_for_economy(&self, record: CharacterRecord) -> watch::Sender<bool> {
        let id = record.id;
        let (done, rx) = watch::channel(false);
        let mut inner = self.lock();
        inner.generation += 1;
        let generation = inner.generation;
        inner.entries.insert(
            id,
            Entry {
                record,
                generation,
                done: Some(rx),
            },
        );
        done
    }

    /// Registers the barrier before spawning the save, so the caller can
    /// acknowledge registration in the same actor step that removed the player.
    pub(super) fn start(&self, store: &Arc<dyn CharacterStore>, record: CharacterRecord) {
        let id = record.id;
        let ticket = store.allocate_tracked_save(id);
        let (done, rx) = watch::channel(false);
        let generation = {
            let mut inner = self.lock();
            inner.generation += 1;
            let generation = inner.generation;
            inner.entries.insert(
                id,
                Entry {
                    record: record.clone(),
                    generation,
                    done: Some(rx),
                },
            );
            generation
        };
        let mut completion = Completion {
            barriers: self.clone(),
            character_id: id,
            generation,
            done,
            finished: false,
        };
        let store = Arc::clone(store);
        tokio::spawn(async move {
            let original = record.clone();
            let recovered = ticket.clone();
            let (result, record) = save_final(&store, record, ticket).await;
            if record != original || recovered.replacement().is_some() {
                let mut inner = completion.barriers.lock();
                if let Some(entry) = inner.entries.get_mut(&id) {
                    if entry.generation == completion.generation {
                        entry.record = record;
                    }
                }
            }
            completion.finished = finish_final_save(id, &result);
            drop(completion);
        });
    }

    /// Returns immediately while the initial save is in flight. A previously
    /// failed save is retried before allowing the character to load.
    pub(super) async fn ensure_cleared(
        &self,
        store: &Arc<dyn CharacterStore>,
        id: i64,
    ) -> Result<(), &'static str> {
        let state = {
            let inner = self.lock();
            inner
                .entries
                .get(&id)
                .map(|e| (e.record.clone(), e.generation, e.done.is_some()))
        };
        let Some((record, generation, in_flight)) = state else {
            return Ok(());
        };
        if in_flight {
            return Err("character final save in flight");
        }
        let ticket = store.allocate_tracked_save(id);
        let (result, record) = save_final(store, record, ticket).await;
        self.remember(id, generation, record);
        let finished = finish_final_save(id, &result);
        self.complete(id, generation, finished);
        if finished {
            Ok(())
        } else {
            Err("pending final save could not be committed")
        }
    }

    pub(super) async fn flush(&self, store: &Arc<dyn CharacterStore>) {
        let pending: Vec<Option<watch::Receiver<bool>>> = self
            .lock()
            .entries
            .values()
            .map(|e| e.done.clone())
            .collect();
        for done in pending.into_iter().flatten() {
            let mut done = done;
            let _ = done.wait_for(|finished| *finished).await;
        }
        let remaining: Vec<(i64, CharacterRecord, u64)> = self
            .lock()
            .entries
            .iter()
            .map(|(&id, e)| (id, e.record.clone(), e.generation))
            .collect();
        for (cid, rec, generation) in remaining {
            let ticket = store.allocate_tracked_save(cid);
            let (result, record) = save_final(store, rec, ticket).await;
            self.remember(cid, generation, record);
            self.complete(cid, generation, finish_final_save(cid, &result));
        }
    }
}
