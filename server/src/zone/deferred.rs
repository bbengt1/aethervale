//! Generation-based dirty tracking and work deferred by in-flight economy commits.
use super::*;

#[derive(Debug, Default)]
pub(super) struct DirtyState {
    generation: std::sync::atomic::AtomicU64,
    persisted: std::sync::atomic::AtomicU64,
    economy_snapshot: std::sync::atomic::AtomicU64,
}

impl DirtyState {
    fn get(v: &std::sync::atomic::AtomicU64) -> u64 {
        v.load(std::sync::atomic::Ordering::Relaxed)
    }
    fn set(v: &std::sync::atomic::AtomicU64, n: u64) {
        v.store(n, std::sync::atomic::Ordering::Relaxed);
    }
    pub(super) fn new(dirty: bool) -> Self {
        let state = Self::default();
        if dirty {
            state.mark();
        }
        state
    }
    pub(super) fn mark(&self) {
        self.generation
            .fetch_add(1, std::sync::atomic::Ordering::Relaxed);
    }
    pub(super) fn is_dirty(&self) -> bool {
        Self::get(&self.generation) != Self::get(&self.persisted)
    }
    pub(super) fn generation(&self) -> u64 {
        Self::get(&self.generation)
    }
    pub(super) fn clear_generation(&self, generation: u64) {
        if self.generation() == generation {
            Self::set(&self.persisted, generation);
        }
    }
    pub(super) fn clear(&self) {
        self.clear_generation(self.generation());
    }
    pub(super) fn capture_economy(&self) {
        Self::set(&self.economy_snapshot, self.generation());
    }
    pub(super) fn clear_economy(&self) {
        self.clear_generation(Self::get(&self.economy_snapshot));
    }
}

/// Server-initiated reward waiting for its character's economy commit.
#[derive(Debug, Clone)]
pub(super) enum ServerGrant {
    KillGold {
        gold: u32,
        source_key: String,
        position: Vec3,
    },
}

type OfflineUpdate = (i64, u32, Option<[Option<BagSlot>; BAG_CAPACITY]>);

fn grant_gold(current: u32, grants: &[ServerGrant]) -> (u32, Vec<(u32, String, Vec3)>) {
    let mut gold = current;
    let mut overflow = Vec::new();
    for grant in grants {
        match grant {
            ServerGrant::KillGold {
                gold: amount,
                source_key,
                position,
            } => {
                let take = (*amount).min(MAX_GOLD.saturating_sub(gold));
                gold += take;
                if *amount > take {
                    overflow.push((*amount - take, source_key.clone(), *position));
                }
            }
        }
    }
    (gold, overflow)
}

impl WorldState {
    pub(super) fn reject_inventory_action_if_economy_in_flight(
        &self,
        entity_id: u64,
        command: &'static str,
    ) -> bool {
        if let Some(player) = self.players.get(&entity_id) {
            if self.is_economy_in_flight(player.character_id) {
                let _ = player.outbound.try_send(
                    ServerMessage::zone_error(
                        ErrorCode::EconomyConflict,
                        "economy operation already in flight; retry the inventory action",
                        player.zone_epoch,
                    )
                    .with_request_id(self.inventory_error_request_id.clone())
                    .with_inventory_command(command),
                );
                return true;
            }
        }
        false
    }

    pub(super) fn defer_save(&self, character_id: i64) {
        self.deferred_economy_saves
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .insert(character_id);
        if let Some(player) = self
            .players
            .values()
            .find(|p| p.character_id == character_id)
        {
            player.dirty.mark();
        }
    }

    fn mail_grant_overflow(&mut self, cid: i64, owner: u64, overflow: Vec<(u32, String, Vec3)>) {
        for (gold, source_key, position) in overflow {
            let mail = crate::persistence::SystemMailInsert {
                recipient_id: cid,
                subject: "Excess Party Gold".to_string(),
                body:
                    "Your share of party loot exceeded the gold cap and was sent to your mailbox."
                        .to_string(),
                gold,
                items: Vec::new(),
                source_key,
                ledger_from: "source:loot".to_string(),
            };
            let commit = crate::persistence::EconomyCommit {
                actor_character_id: None,
                request_id: None,
                kind: "party_loot_gold".to_string(),
                payload: "{}".to_string(),
                result_json: "{\"status\":\"ok\"}".to_string(),
                now_unix: self.vendor_now_unix(),
                characters: Vec::new(),
                ledger: Vec::new(),
            };
            self.submit_economy_job(economy_worker::EconomyJob::PartyOverflow {
                zone_id: self.zone_id,
                npc_entity_id: 0,
                kill_pos: position,
                gold_total: gold,
                items: Vec::new(),
                owner_entity_id: owner,
                affected_cids: Vec::new(),
                updates: Vec::new(),
                mailed_members: vec![(owner, cid)],
                commit,
                system_mails: vec![mail],
                in_flight: None,
            });
        }
    }

    /// Applies queued server grants in order and writes fresh snapshots.
    /// Called after the economy result is applied and its in-flight guard is dropped,
    /// whether the commit succeeded or failed.
    pub(super) fn flush_deferred_economy_saves(&mut self) -> Vec<OfflineUpdate> {
        let mut candidates: std::collections::BTreeSet<i64> = self
            .deferred_economy_saves
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .clone();
        candidates.extend(self.queued_economy_grants.keys().copied());
        candidates.extend(self.departed_economy_records.keys().copied());
        let mut offline = Vec::new();

        for cid in candidates {
            if self.is_economy_in_flight(cid) {
                continue;
            }
            let deferred = self
                .deferred_economy_saves
                .lock()
                .unwrap_or_else(|p| p.into_inner())
                .remove(&cid);
            let grants = self.queued_economy_grants.remove(&cid).unwrap_or_default();
            let departed = self.departed_economy_records.remove(&cid);
            let entity = self
                .players
                .iter()
                .find(|(_, p)| p.character_id == cid)
                .map(|(&eid, _)| eid);

            if let Some(eid) = entity {
                let mut overflow = Vec::new();
                {
                    let player = self.players.get_mut(&eid).expect("player exists");
                    if !grants.is_empty() {
                        let (gold, excess) = grant_gold(player.assets.gold(), &grants);
                        player.assets.set_gold(gold);
                        player.dirty.mark();
                        player.send_inventory_sync();
                        overflow = excess;
                    }
                }
                if !grants.is_empty() {
                    self.on_player_assets_changed(eid);
                }
                if deferred || !grants.is_empty() {
                    let player = self.players.get_mut(&eid).expect("player exists");
                    let mut record = player.to_character_record(self.zone_id);
                    if self.pending_border_crossings.contains(&eid) {
                        if let Some(source) = player.border_source_pos {
                            record.pos_x = source.x;
                            record.pos_y = source.y;
                            record.pos_z = source.z;
                        }
                    }
                    let generation = player.dirty.generation();
                    player.dirty.clear_generation(generation);
                    self.spawn_save(record);
                }
                self.mail_grant_overflow(cid, eid, overflow);
            } else if let Some(mut record) = departed {
                if deferred || !grants.is_empty() {
                    let (gold, excess) = grant_gold(record.gold, &grants);
                    record.gold = gold;
                    if self.economy_departures_managed {
                        // Merge into the manager's pending final save.
                        offline.push((cid, record.gold, Some(deferred_entries_to_bag(&record))));
                        self.completed_departed_economy_records
                            .insert(cid, record.clone());
                    }
                    self.spawn_save(record);
                    self.mail_grant_overflow(cid, 0, excess);
                }
            }
        }
        offline
    }

    pub(super) fn apply_economy_result_with_deferred(
        &mut self,
        res: economy_worker::EconomyJobResult,
    ) -> (
        Vec<OfflineUpdate>,
        Vec<(i64, crate::persistence::MailCounts, bool)>,
    ) {
        let (mut offline_updates, notices) = self.apply_economy_result_inner(res);
        for (cid, gold, bag) in &offline_updates {
            if let Some(record) = self.departed_economy_records.get_mut(cid) {
                record.gold = *gold;
                if let Some(bag) = bag {
                    record.bag = bag
                        .iter()
                        .enumerate()
                        .filter_map(|(i, slot)| {
                            slot.as_ref().map(|s| BagSlotEntry {
                                slot: i as u8,
                                item_id: s.item_id.clone(),
                                quantity: s.quantity,
                            })
                        })
                        .collect();
                }
            }
        }
        let _ = self.flush_deferred_economy_saves();
        for (_, record) in std::mem::take(&mut self.completed_departed_economy_records) {
            let bag = deferred_entries_to_bag(&record);
            offline_updates.push((record.id, record.gold, Some(bag)));
        }
        (offline_updates, notices)
    }
}

fn deferred_entries_to_bag(record: &CharacterRecord) -> [Option<BagSlot>; BAG_CAPACITY] {
    let mut bag: [Option<BagSlot>; BAG_CAPACITY] = std::array::from_fn(|_| None);
    for entry in &record.bag {
        let idx = entry.slot as usize;
        if idx < BAG_CAPACITY {
            bag[idx] = Some(BagSlot {
                item_id: entry.item_id.clone(),
                quantity: entry.quantity,
            });
        }
    }
    bag
}
