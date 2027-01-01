use super::*;
use crate::persistence::CharacterStore;

struct DeferredFixture {
    store: Arc<SqliteCharacterStore>,
    mgr: ZoneManager,
    records: Vec<CharacterRecord>,
    receivers: Vec<mpsc::Receiver<ServerMessage>>,
}

impl DeferredFixture {
    async fn new(count: usize) -> Self {
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 12.0,
            },
            store.clone(),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let mut records = Vec::new();
        let mut receivers = Vec::new();
        for i in 0..count {
            let name = format!("Deferred{}", (b'A' + i as u8) as char);
            let mut rec = create_test_persisted_character(
                &store,
                &format!("deferred{}@test.invalid", i),
                &name,
                CharacterClass::Warrior,
            )
            .await;
            rec.zone_id = ZONE_3_ID;
            rec.pos_x = -33.0;
            rec.pos_z = -15.2;
            rec.gold = 5_000;
            rec.bag = vec![BagSlotEntry {
                slot: 0,
                item_id: "copper_dagger".to_string(),
                quantity: 1,
            }];
            let seq = store.next_save_seq(rec.id);
            store.save_seq(rec.clone(), seq).await.unwrap();
            let (tx, rx) = mpsc::channel(1024);
            mgr.handle_join(i as u64 + 1, name, rec.clone(), false, tx)
                .await;
            records.push(rec);
            receivers.push(rx);
        }
        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();
        let mut f = Self {
            store,
            mgr,
            records,
            receivers,
        };
        for rx in &mut f.receivers {
            drain(rx);
        }
        f.mgr.economy_worker.handle().set_commit_delay_ms(200);
        f
    }

    fn z(&mut self) -> &mut WorldState {
        self.mgr.zones.get_mut(&ZONE_3_ID).unwrap()
    }

    fn buy(&mut self, i: usize) {
        self.z().handle_vendor_buy(
            i as u64 + 1,
            1_000_200,
            "copper_dagger".into(),
            1,
            next_test_req_id(),
        );
        let cid = self.records[i].id;
        assert!(self.z().is_economy_in_flight(cid));
    }

    async fn settle(&mut self) -> Vec<ServerMessage> {
        let _ = self.mgr.economy_worker.handle().barrier().await;
        self.mgr.step_tick();
        tokio::time::sleep(std::time::Duration::from_millis(100)).await;
        self.mgr.step_tick();
        tokio::time::sleep(std::time::Duration::from_millis(50)).await;
        drain(&mut self.receivers[0])
    }

    fn memory(&mut self, i: usize) -> CharacterRecord {
        self.z().players[&(i as u64 + 1)].to_character_record(ZONE_3_ID)
    }

    async fn assert_db_matches(&mut self, i: usize) {
        for _ in 0..40 {
            let mem = self.memory(i);
            let db = reload(&self.store, &self.records[i]).await;
            if db.gold == mem.gold && db.bag == mem.bag && db.equipment == mem.equipment {
                return;
            }
            tokio::time::sleep(std::time::Duration::from_millis(25)).await;
        }
        let mem = self.memory(i);
        let db = reload(&self.store, &self.records[i]).await;
        assert_eq!(db.gold, mem.gold, "DB gold differs from memory");
        assert_eq!(db.bag, mem.bag, "DB bag differs from memory");
        assert_eq!(db.equipment, mem.equipment, "DB equipment differs from memory");
    }

    fn party_kill(&mut self) -> u32 {
        let a = self.records[0].clone();
        let b = self.records[1].clone();
        if self.mgr.parties.party_id_for(a.id).is_none() {
            let inv = self
                .mgr
                .parties
                .create_invite(a.id, a.name.clone(), b.id, 0)
                .unwrap();
            self.mgr
                .parties
                .respond_invite(b.id, inv.invite_id, true, true, 0)
                .unwrap();
        }
        let z = self.mgr.zones.get_mut(&ZONE_3_ID).unwrap();
        let position = z.players[&1].position;
        z.players.get_mut(&2).unwrap().position = position;
        let (gold, _) = roll_mob_loot(
            crate::protocol::ARCHETYPE_TIMBER_WOLF,
            z.players[&2].class_id,
            z.tick,
            777_001,
        )
        .unwrap();
        z.pending_npc_kills.push(NpcKillRecord {
            killer_entity_id: 2,
            npc_entity_id: 777_001,
            archetype: crate::protocol::ARCHETYPE_TIMBER_WOLF,
            position,
            xp_reward: 0,
        });
        z.drain_pending_kills(Some(&mut self.mgr.parties));
        (gold / 2).max(1)
    }
}

#[tokio::test]
async fn issue_253_qa_spawn_save_during_buy_persists_memory() {
    let mut f = DeferredFixture::new(1).await;
    f.buy(0);
    tokio::time::sleep(std::time::Duration::from_millis(50)).await;
    let cid = f.records[0].id;
    let snapshot = f.memory(0);
    f.z().spawn_save(snapshot);
    assert!(f.z().is_economy_in_flight(cid));
    assert!(f.z().players[&1].dirty.is_dirty());
    assert_eq!(f.memory(0).gold, 5_000);

    f.settle().await;
    assert!(!f.mgr.is_character_economy_in_flight(cid));
    let mem = f.memory(0);
    assert_eq!(mem.gold, 4_976);
    assert_eq!(
        mem.bag
            .iter()
            .filter(|b| b.item_id == "copper_dagger")
            .map(|b| b.quantity)
            .sum::<u32>(),
        2
    );
    f.assert_db_matches(0).await;
}

#[tokio::test]
async fn issue_253_equip_during_buy_returns_conflict_and_keeps_purchase() {
    let mut f = DeferredFixture::new(1).await;
    f.buy(0);
    tokio::time::sleep(std::time::Duration::from_millis(60)).await;
    let before = f.memory(0);
    f.z().handle_item_equip(1, 0);
    f.z().handle_item_unequip(1, "weapon".into());
    f.z().handle_item_use(1, 0);
    f.z().handle_item_drop(1, 0);
    f.z().handle_loot_pickup(1, 999);
    f.z().handle_craft_request(1, 999, "unknown".into());
    f.z().handle_quest_turn_in(1, 999, "unknown".into());
    let immediate = drain(&mut f.receivers[0]);
    let conflicts = immediate
        .iter()
        .filter(|m| {
            matches!(
                m,
                ServerMessage::Error {
                    code: ErrorCode::EconomyConflict,
                    ..
                }
            )
        })
        .count();
    assert_eq!(conflicts, 7, "{immediate:?}");
    let during = f.memory(0);
    assert_eq!(during.gold, before.gold);
    assert_eq!(during.bag, before.bag);
    assert_eq!(during.equipment, before.equipment);

    let msgs = f.settle().await;
    assert!(
        msgs.iter().any(|m| matches!(
            m,
            ServerMessage::EconomyResult { status, .. } if status == "ok"
        )),
        "{msgs:?}"
    );
    assert_eq!(f.memory(0).gold, 4_976);
    f.assert_db_matches(0).await;

    // The rejected action can be retried after the purchase is applied.
    f.z().handle_item_equip(1, 0);
    let after = f.memory(0);
    assert_ne!(after.equipment, before.equipment);
    f.assert_db_matches(0).await;
}

#[tokio::test]
async fn issue_253_equip_conflict_error_includes_command() {
    let mut f = DeferredFixture::new(1).await;
    f.buy(0);
    f.z().handle_item_equip(1, 0);
    let immediate = drain(&mut f.receivers[0]);
    let errors: Vec<serde_json::Value> = immediate
        .iter()
        .filter(|m| matches!(m, ServerMessage::Error { .. }))
        .map(|m| serde_json::to_value(m).unwrap())
        .collect();
    assert_eq!(errors.len(), 1, "{immediate:?}");
    assert_eq!(errors[0]["type"], "Error");
    assert_eq!(errors[0]["code"], "economy_conflict");
    assert_eq!(errors[0]["command"], "ItemEquip");
    assert!(errors[0].get("request_id").is_none(), "{}", errors[0]);

    for code in [ErrorCode::EconomyConflict, ErrorCode::EmptySlot] {
        let other =
            serde_json::to_value(ServerMessage::zone_error(code, "other error", 0)).unwrap();
        assert!(other.get("command").is_none(), "{other}");
    }
    let untouched = ServerMessage::zone_error(ErrorCode::EmptySlot, "empty", 0)
        .with_inventory_command("ItemEquip");
    assert!(serde_json::to_value(untouched)
        .unwrap()
        .get("command")
        .is_none());

    f.settle().await;
    f.assert_db_matches(0).await;
}

#[tokio::test]
async fn issue_253_use_conflicts_echo_each_request_id() {
    let mut f = DeferredFixture::new(1).await;
    f.buy(0);
    for id in ["use-request-1", "use-request-2"] {
        let payload = serde_json::json!({
            "type": "ItemUse", "bag_slot": 0, "request_id": id
        });
        let decoded =
            crate::protocol::decode_client_payload(&serde_json::to_vec(&payload).unwrap()).unwrap();
        let request_id = crate::protocol::inventory_request_id(&decoded).unwrap();
        f.mgr
            .handle_command(ZoneCommand::WithInventoryRequestId {
                entity_id: 1,
                request_id,
                inner: Box::new(ZoneCommand::ItemUse {
                    entity_id: 1,
                    bag_slot: 0,
                }),
            })
            .await;
    }
    let errors: Vec<serde_json::Value> = drain(&mut f.receivers[0])
        .iter()
        .filter(|m| matches!(m, ServerMessage::Error { .. }))
        .map(|m| serde_json::to_value(m).unwrap())
        .collect();
    assert_eq!(errors.len(), 2, "{errors:?}");
    for (error, id) in errors.iter().zip(["use-request-1", "use-request-2"]) {
        assert_eq!(error["code"], "economy_conflict");
        assert_eq!(error["command"], "ItemUse");
        assert_eq!(error["request_id"], id);
    }

    f.mgr
        .handle_command(ZoneCommand::WithInventoryRequestId {
            entity_id: 1,
            request_id: "x".repeat(crate::protocol::MAX_REQUEST_ID_LEN + 1),
            inner: Box::new(ZoneCommand::ItemEquip {
                entity_id: 1,
                bag_slot: 0,
            }),
        })
        .await;
    let invalid = drain(&mut f.receivers[0]);
    assert!(
        invalid.iter().any(|m| matches!(
            m,
            ServerMessage::Error {
                code: ErrorCode::BadMessage,
                command: None,
                request_id: None,
                ..
            }
        )),
        "{invalid:?}"
    );

    f.settle().await;
    f.assert_db_matches(0).await;
}

#[tokio::test]
async fn issue_253_kill_gold_during_buy_is_queued_then_persisted() {
    let mut f = DeferredFixture::new(2).await;
    f.buy(0);
    let cid = f.records[0].id;
    let first = f.party_kill();
    let second = f.party_kill();
    assert!(f.z().is_economy_in_flight(cid));
    assert_eq!(f.memory(0).gold, 5_000);
    assert_eq!(f.z().queued_economy_grants[&cid].len(), 2);

    f.mgr.economy_worker.handle().barrier().await.unwrap();
    f.mgr.apply_economy_results();
    assert_eq!(f.memory(0).gold, 4_976 + first + second);
    assert!(!f.z().queued_economy_grants.contains_key(&cid));
    f.settle().await;
    f.assert_db_matches(0).await;
    assert_eq!(f.memory(1).gold, 5_000 + first + second);
    f.assert_db_matches(1).await;
}

#[tokio::test]
async fn issue_253_deferred_save_flushes_after_failed_commit() {
    let mut f = DeferredFixture::new(1).await;
    f.store.test_sql(
        "CREATE TRIGGER fail_deferred BEFORE INSERT ON economy_ledger
         BEGIN SELECT RAISE(ABORT, 'injected failure'); END;",
    );
    f.buy(0);
    f.z().players.get_mut(&1).unwrap().yaw = 0.5;
    f.z().players.get_mut(&1).unwrap().dirty.mark();
    let snapshot = f.memory(0);
    f.z().spawn_save(snapshot);

    let msgs = f.settle().await;
    assert!(
        msgs.iter().any(|m| matches!(
            m,
            ServerMessage::Error {
                code: ErrorCode::PersistenceFailed,
                ..
            }
        )),
        "{msgs:?}"
    );
    let db = reload(&f.store, &f.records[0]).await;
    assert_eq!(db.gold, 5_000);
    assert_eq!(db.bag, f.records[0].bag);
    assert_eq!(db.yaw, 0.5);
    f.assert_db_matches(0).await;
}

#[tokio::test]
async fn issue_253_economy_apply_preserves_newer_dirty_generation() {
    let mut f = DeferredFixture::new(1).await;
    f.z().players.get_mut(&1).unwrap().dirty.clear();
    f.buy(0);
    f.z().players.get_mut(&1).unwrap().yaw = 0.25;
    f.z().players.get_mut(&1).unwrap().dirty.mark();
    f.mgr.economy_worker.handle().barrier().await.unwrap();
    f.mgr.apply_economy_results();
    assert!(f.z().players[&1].dirty.is_dirty());

    f.mgr.economy_worker.handle().set_commit_delay_ms(0);
    f.buy(0);
    f.mgr.economy_worker.handle().barrier().await.unwrap();
    f.mgr.apply_economy_results();
    assert!(!f.z().players[&1].dirty.is_dirty());
}

#[tokio::test]
async fn issue_253_shutdown_flushes_deferred_saves_and_grants() {
    let mut f = DeferredFixture::new(2).await;
    f.buy(0);
    let share = f.party_kill();
    f.z().players.get_mut(&1).unwrap().yaw = 0.75;
    let snapshot = f.memory(0);
    f.z().spawn_save(snapshot);
    f.mgr.flush_all_on_shutdown().await;
    let db = reload(&f.store, &f.records[0]).await;
    assert_eq!(db.gold, 4_976 + share);
    assert_eq!(db.yaw, 0.75);
    f.assert_db_matches(0).await;
    assert!(f.z().deferred_economy_saves.lock().unwrap().is_empty());
    assert!(f.z().queued_economy_grants.is_empty());
}

#[tokio::test]
async fn issue_253_logout_flushes_deferred_saves_and_grants() {
    let mut f = DeferredFixture::new(2).await;
    f.buy(0);
    let share = f.party_kill();
    f.z().players.get_mut(&1).unwrap().yaw = 0.75;
    let snapshot = f.memory(0);
    f.z().spawn_save(snapshot);
    let cid = f.records[0].id;
    f.mgr
        .handle_command(ZoneCommand::Leave {
            entity_id: 1,
            reason: DespawnReason::Disconnected,
            reply: None,
        })
        .await;
    assert!(f.mgr.pending_economy_leaves.contains_key(&cid));
    f.settle().await;
    f.mgr.save_barriers.flush(&f.mgr.store).await;
    let db = reload(&f.store, &f.records[0]).await;
    assert_eq!(db.gold, 4_976 + share);
    assert_eq!(db.yaw, 0.75);
    assert!(db.bag.iter().any(|b| b.item_id == "copper_dagger"));
}

#[tokio::test]
async fn issue_253_closed_worker_channel_fails_jobs_and_releases_waiters() {
    let mut f = DeferredFixture::new(3).await;

    f.mgr.economy_worker.close_for_test();
    for _ in 0..100 {
        if f.mgr.economy_worker.handle().has_failed() {
            break;
        }
        tokio::time::sleep(std::time::Duration::from_millis(5)).await;
    }
    assert!(f.mgr.economy_worker.handle().has_failed());

    // Submit after closure: each job must still produce a failure result.
    for i in 0..3 {
        f.buy(i);
    }
    let ids: Vec<i64> = f.records.iter().map(|r| r.id).collect();

    f.mgr
        .handle_command(ZoneCommand::Leave {
            entity_id: 2,
            reason: DespawnReason::Disconnected,
            reply: None,
        })
        .await;
    // Park portal and delete waiters exactly as the command handlers do.
    f.mgr
        .pending_portal_transfers
        .insert(ids[2], (3, "test-portal".to_string()));
    let (delete_tx, delete_rx) = oneshot::channel();
    f.mgr
        .pending_character_deletes
        .entry(ids[0])
        .or_default()
        .push((f.records[0].account_id, delete_tx));

    let mut messages = Vec::new();
    let mut portals = Vec::new();
    for _ in 0..100 {
        portals.extend(f.mgr.apply_economy_results());
        messages.extend(drain(&mut f.receivers[0]));
        if ids
            .iter()
            .all(|&cid| !f.mgr.is_character_economy_in_flight(cid))
        {
            break;
        }
        tokio::time::sleep(std::time::Duration::from_millis(10)).await;
    }
    portals.extend(f.mgr.apply_economy_results());
    messages.extend(drain(&mut f.receivers[0]));

    for &cid in &ids {
        assert!(!f.mgr.is_character_economy_in_flight(cid));
    }
    assert!(
        messages.iter().any(|m| matches!(
            m,
            ServerMessage::Error {
                code: ErrorCode::PersistenceFailed,
                ..
            }
        )),
        "{messages:?}"
    );
    assert!(f.mgr.pending_economy_leaves.is_empty());
    assert!(f.mgr.pending_portal_transfers.is_empty());
    assert!(f.mgr.pending_character_deletes.is_empty());
    assert_eq!(portals, vec![(3, "test-portal".to_string())]);
    tokio::time::timeout(std::time::Duration::from_secs(2), delete_rx)
        .await
        .expect("delete waiter released")
        .unwrap()
        .unwrap();
    assert_eq!(f.memory(2).gold, 5_000);

    let (join_tx, _join_rx) = mpsc::channel(16);
    let (reply_tx, reply_rx) = oneshot::channel();
    let mut newcomer = Box::new(f.records[1].clone());
    newcomer.id = ids[1];
    f.mgr
        .handle_command(ZoneCommand::Join {
            entity_id: 10,
            name: "Newcomer".into(),
            record: newcomer,
            is_new_character: false,
            outbound: join_tx,
            reply: reply_tx,
        })
        .await;
    assert_eq!(
        reply_rx.await.unwrap(),
        Err("persistence_failed: economy persistence worker stopped")
    );
}

#[tokio::test]
async fn issue_253_worker_panic_returns_failure_for_current_and_queued_jobs() {
    let mut f = DeferredFixture::new(2).await;
    f.mgr.economy_worker.handle().panic_next_for_test();
    f.buy(0);
    f.buy(1);
    for i in 0..2 {
        let snapshot = f.memory(i);
        f.z().spawn_save(snapshot);
    }
    let ids = [f.records[0].id, f.records[1].id];
    f.settle().await;
    for cid in ids {
        assert!(!f.mgr.is_character_economy_in_flight(cid));
    }
    for i in 0..2 {
        assert_eq!(f.memory(i).gold, 5_000);
        f.assert_db_matches(i).await;
    }
}

#[tokio::test]
async fn issue_253_trade_accept_during_partner_buy_keeps_purchase_and_trade_consistent() {
    fn daggers(bag: &[BagSlotEntry]) -> u32 {
        bag.iter()
            .filter(|b| b.item_id == "copper_dagger")
            .map(|b| b.quantity)
            .sum()
    }

    fn assert_state(
        msgs: &[ServerMessage],
        recipient: usize,
        trade_id: u64,
        revision: u64,
    ) {
        let states: Vec<_> = msgs
            .iter()
            .filter(|m| matches!(m, ServerMessage::TradeState { .. }))
            .collect();
        assert_eq!(states.len(), 1, "player {recipient}: {msgs:?}");
        match states[0] {
            ServerMessage::TradeState {
                trade_id: id,
                revision: rev,
                partner_entity_id,
                partner_name,
                self_items,
                self_gold,
                self_confirmed,
                partner_items,
                partner_gold,
                partner_confirmed,
                ..
            } => {
                let partner = 1 - recipient;
                assert_eq!(*id, trade_id);
                assert_eq!(*rev, revision);
                assert_eq!(*partner_entity_id, partner as u64 + 1);
                assert_eq!(*partner_name, format!("Deferred{}", (b'A' + partner as u8) as char));
                assert!(self_items.is_empty() && partner_items.is_empty());
                assert_eq!((*self_gold, *partner_gold), (0, 0));
                assert!(!self_confirmed && !partner_confirmed);
            }
            _ => unreachable!(),
        }
        assert!(
            !msgs.iter().any(|m| matches!(
                m,
                ServerMessage::Error { .. } | ServerMessage::TradeClosed { .. }
            )),
            "player {recipient}: {msgs:?}"
        );
    }

    let mut f = DeferredFixture::new(2).await;
    let cid_a = f.records[0].id;
    let initial_equipment = [f.memory(0).equipment, f.memory(1).equipment];

    f.z().handle_trade_request(1, 2);
    assert_eq!(f.z().active_trades.len(), 1);
    let trade_id = *f.z().active_trades.keys().next().unwrap();
    assert!(drain(&mut f.receivers[0]).is_empty());
    let invited = drain(&mut f.receivers[1]);
    assert_eq!(invited.len(), 1, "{invited:?}");
    assert!(matches!(
        &invited[0],
        ServerMessage::TradeInvited { trade_id: id, from_entity_id: 1, .. } if *id == trade_id
    ));

    let buy_id = next_test_req_id();
    f.z()
        .handle_vendor_buy(1, 1_000_200, "copper_dagger".into(), 1, buy_id.clone());
    assert!(f.z().is_economy_in_flight(cid_a));
    f.z().flush_asset_notifications();
    tokio::time::sleep(std::time::Duration::from_millis(50)).await;

    f.z().handle_trade_respond(2, trade_id, true);
    f.z().flush_asset_notifications();
    assert!(f.z().is_economy_in_flight(cid_a));
    for i in 0..2 {
        let msgs = drain(&mut f.receivers[i]);
        assert_state(&msgs, i, trade_id, 1);
        assert!(!msgs
            .iter()
            .any(|m| matches!(m, ServerMessage::EconomyResult { .. })));
        assert_eq!(f.memory(i).gold, 5_000);
        assert_eq!(daggers(&f.memory(i).bag), 1);
    }

    // The purchase is applied on a later tick and invalidates revision 1.
    let applied_a = f.settle().await;
    let applied = [applied_a, drain(&mut f.receivers[1])];
    assert!(!f.mgr.is_character_economy_in_flight(cid_a));
    for (i, msgs) in applied.iter().enumerate() {
        assert_state(msgs, i, trade_id, 2);
    }
    let bought: Vec<_> = applied[0]
        .iter()
        .filter(|m| matches!(m, ServerMessage::EconomyResult { .. }))
        .cloned()
        .collect();
    assert_eq!(
        bought,
        vec![ServerMessage::EconomyResult {
            request_id: buy_id,
            status: "ok".into(),
        }]
    );
    assert!(!applied[1]
        .iter()
        .any(|m| matches!(m, ServerMessage::EconomyResult { .. })));
    let buy_sync: Vec<_> = applied[0]
        .iter()
        .filter_map(|m| match m {
            ServerMessage::InventorySync { gold, bag, .. } => Some((*gold, daggers(bag))),
            _ => None,
        })
        .collect();
    assert_eq!(buy_sync, vec![(4_976, 2)]);

    for i in 0..2 {
        f.assert_db_matches(i).await;
        let db = reload(&f.store, &f.records[i]).await;
        assert_eq!(db.gold, if i == 0 { 4_976 } else { 5_000 });
        assert_eq!(daggers(&db.bag), if i == 0 { 2 } else { 1 });
    }

    // A confirmation of the pre-purchase revision is rejected.
    f.z()
        .handle_trade_confirm(2, trade_id, 1, "stale-trade-b".into());
    let stale = drain(&mut f.receivers[1]);
    assert_eq!(stale.len(), 1, "{stale:?}");
    assert!(matches!(
        &stale[0],
        ServerMessage::Error {
            code: ErrorCode::StaleState,
            request_id: Some(id),
            ..
        } if id == "stale-trade-b"
    ));
    assert!(drain(&mut f.receivers[0]).is_empty());
    assert!(f.z().active_trades[&trade_id].confirm_b.is_none());

    // A gives B the purchased dagger and 100 gold; B gives A 40 gold.
    let dagger = EconomyItemEntry {
        item_id: "copper_dagger".into(),
        quantity: 1,
    };
    f.z()
        .handle_trade_set_offer(1, trade_id, vec![dagger.clone()], 100);
    f.z().handle_trade_set_offer(2, trade_id, vec![], 40);
    let revision = f.z().active_trades[&trade_id].revision;
    assert_eq!(revision, 4);
    f.z()
        .handle_trade_confirm(1, trade_id, revision, "trade-confirm-a".into());

    for (i, rx) in f.receivers.iter_mut().enumerate() {
        let msgs = drain(rx);
        let revisions: Vec<_> = msgs
            .iter()
            .filter_map(|m| match m {
                ServerMessage::TradeState { revision, .. } => Some(*revision),
                _ => None,
            })
            .collect();
        assert_eq!(revisions, vec![3, 4, 4], "player {i}: {msgs:?}");
        assert!(!msgs.iter().any(|m| matches!(
            m,
            ServerMessage::Error { .. } | ServerMessage::TradeClosed { .. }
        )));
        match msgs
            .iter()
            .rev()
            .find(|m| matches!(m, ServerMessage::TradeState { .. }))
            .unwrap()
        {
            ServerMessage::TradeState {
                self_items,
                self_gold,
                self_confirmed,
                partner_items,
                partner_gold,
                partner_confirmed,
                ..
            } => {
                if i == 0 {
                    assert_eq!(*self_items, vec![dagger.clone()]);
                    assert_eq!(*self_gold, 100);
                    assert!(*self_confirmed);
                    assert!(partner_items.is_empty());
                    assert_eq!(*partner_gold, 40);
                    assert!(!*partner_confirmed);
                } else {
                    assert!(self_items.is_empty());
                    assert_eq!(*self_gold, 40);
                    assert!(!*self_confirmed);
                    assert_eq!(*partner_items, vec![dagger.clone()]);
                    assert_eq!(*partner_gold, 100);
                    assert!(*partner_confirmed);
                }
            }
            _ => unreachable!(),
        }
    }

    f.z()
        .handle_trade_confirm(2, trade_id, revision, "trade-confirm-b".into());
    assert!(f.z().active_trades[&trade_id].committing);
    let settled_a = f.settle().await;
    let settled = [settled_a, drain(&mut f.receivers[1])];
    assert!(f.z().active_trades.is_empty());

    let expected = [(4_976 - 100 + 40, 1_u32), (5_000 + 100 - 40, 2_u32)];
    let confirm_ids = ["trade-confirm-a", "trade-confirm-b"];
    let mut persisted = Vec::new();
    for i in 0..2 {
        let (gold, count) = expected[i];
        assert!(!f.mgr.is_character_economy_in_flight(f.records[i].id));
        let msgs = &settled[i];
        assert!(
            !msgs
                .iter()
                .any(|m| matches!(m, ServerMessage::Error { .. } | ServerMessage::TradeState { .. })),
            "player {i}: {msgs:?}"
        );
        let results: Vec<_> = msgs
            .iter()
            .filter(|m| matches!(m, ServerMessage::EconomyResult { .. }))
            .cloned()
            .collect();
        assert_eq!(
            results,
            vec![ServerMessage::EconomyResult {
                request_id: confirm_ids[i].into(),
                status: "ok".into(),
            }]
        );
        let closed: Vec<_> = msgs
            .iter()
            .filter_map(|m| match m {
                ServerMessage::TradeClosed {
                    trade_id,
                    result,
                    reason,
                    ..
                } => Some((*trade_id, result.as_str(), reason.as_deref())),
                _ => None,
            })
            .collect();
        assert_eq!(closed, vec![(trade_id, "completed", None)]);
        let sync: Vec<_> = msgs
            .iter()
            .filter_map(|m| match m {
                ServerMessage::InventorySync { gold, bag, .. } => Some((*gold, daggers(bag))),
                _ => None,
            })
            .collect();
        assert_eq!(sync, vec![(gold, count)], "player {i}: {msgs:?}");

        f.assert_db_matches(i).await;
        let db = reload(&f.store, &f.records[i]).await;
        assert_eq!(db.gold, gold);
        assert_eq!(daggers(&db.bag), count);
        assert_eq!(
            db.bag.iter().map(|b| b.quantity).sum::<u32>(),
            count,
            "unexpected items in player {i}'s bag"
        );
        assert_eq!(db.equipment, initial_equipment[i]);
        assert_eq!(f.memory(i).gold, gold);
        assert_eq!(f.memory(i).bag, db.bag);
        persisted.push(db);
    }
    // Only the vendor purchase removes gold; the trade transfers it.
    assert_eq!(persisted[0].gold + persisted[1].gold, 10_000 - 24);
    // Two initial daggers plus the one purchased dagger.
    assert_eq!(daggers(&persisted[0].bag) + daggers(&persisted[1].bag), 3);

    let extra_a = f.settle().await;
    let extra = [extra_a, drain(&mut f.receivers[1])];
    for i in 0..2 {
        assert!(!extra[i].iter().any(|m| matches!(
            m,
            ServerMessage::Error { .. }
                | ServerMessage::TradeState { .. }
                | ServerMessage::TradeClosed { .. }
                | ServerMessage::EconomyResult { .. }
        )));
        let db = reload(&f.store, &f.records[i]).await;
        assert_eq!(db.gold, persisted[i].gold);
        assert_eq!(db.bag, persisted[i].bag);
        assert_eq!(f.memory(i).gold, persisted[i].gold);
        assert_eq!(f.memory(i).bag, persisted[i].bag);
    }
}
