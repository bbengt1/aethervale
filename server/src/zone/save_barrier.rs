//! Shared per-character barriers for final saves after leaving the world.

use super::{CharacterRecord, CharacterStore};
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
    success: bool,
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
                    if self.success {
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

impl SaveBarriers {
    fn lock(&self) -> std::sync::MutexGuard<'_, Inner> {
        self.inner.lock().expect("save barrier mutex poisoned")
    }

    pub(super) fn contains_key(&self, id: &i64) -> bool {
        self.lock().entries.contains_key(id)
    }

    pub(super) fn insert(&mut self, id: i64, record: CharacterRecord) {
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

    /// Registers the barrier before spawning the save, so the caller can
    /// acknowledge registration in the same actor step that removed the player.
    pub(super) fn start(&self, store: &Arc<dyn CharacterStore>, record: CharacterRecord) {
        let id = record.id;
        let seq = store.next_save_seq(id);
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
            success: false,
        };
        let store = Arc::clone(store);
        tokio::spawn(async move {
            match store.save_seq(record, seq).await {
                Ok(()) => completion.success = true,
                Err(err) => {
                    tracing::error!(
                        character_id = id,
                        error = %err,
                        "final save failed on leave; holding save barrier"
                    );
                }
            }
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
        let seq = store.next_save_seq(id);
        match store.save_seq(record, seq).await {
            Ok(()) => {
                let mut inner = self.lock();
                if inner
                    .entries
                    .get(&id)
                    .is_some_and(|e| e.generation == generation)
                {
                    inner.entries.remove(&id);
                }
                Ok(())
            }
            Err(err) => {
                tracing::error!(character_id = id, error = %err, "save barrier retry failed");
                Err("pending final save could not be committed")
            }
        }
    }

    pub(super) async fn flush(&self, store: &Arc<dyn CharacterStore>) {
        let pending: Vec<(i64, Option<watch::Receiver<bool>>)> = self
            .lock()
            .entries
            .iter()
            .map(|(&id, e)| (id, e.done.clone()))
            .collect();
        for (_, done) in pending {
            if let Some(mut done) = done {
                let _ = done.wait_for(|finished| *finished).await;
            }
        }
        let remaining: Vec<(i64, CharacterRecord)> = {
            let mut inner = self.lock();
            inner
                .entries
                .drain()
                .map(|(id, e)| (id, e.record))
                .collect()
        };
        for (cid, rec) in remaining {
            let seq = store.next_save_seq(cid);
            if let Err(err) = store.save_seq(rec, seq).await {
                tracing::error!(
                    character_id = cid,
                    error = %err,
                    "failed to flush save barrier on shutdown"
                );
            }
        }
    }
}
