use super::tests::create_test_persisted_character;
use super::*;
use crate::persistence::SqliteStore;

struct Fixture {
    world: WorldState,
    store: Arc<SqliteStore>,
    records: Vec<CharacterRecord>,
    rx: Vec<mpsc::Receiver<ServerMessage>>,
    trade_id: u64,
}

impl Fixture {
    async fn new() -> Self {
        let store = Arc::new(SqliteStore::open(":memory:").unwrap());
        let mut world = WorldState::new(1, 1.0, store.clone(), Arc::new(FlatTerrain));
        world.npcs.clear();
        let mut records = Vec::new();
        let mut rx = Vec::new();
        for (i, name) in ["RevisionA", "RevisionB"].iter().enumerate() {
            let mut rec = create_test_persisted_character(
                &store,
                &format!("revision{i}@test.invalid"),
                name,
                CharacterClass::Warrior,
            )
            .await;
            rec.zone_id = 1;
            rec.pos_x = i as f32;
            rec.pos_z = 0.0;
            rec.gold = 100;
            rec.bag = vec![BagSlotEntry {
                slot: 0,
                item_id: "wolf_pelt".into(),
                quantity: 1,
            }];
            let seq = store.next_save_seq(rec.id);
            store.save_seq(rec.clone(), seq).await.unwrap();
            let (tx, mut receiver) = mpsc::channel(1024);
            world.handle_join(i as u64 + 1, (*name).into(), rec.clone(), false, tx);
            while receiver.try_recv().is_ok() {}
            records.push(rec);
            rx.push(receiver);
        }
        world.handle_trade_request(1, 2);
        let trade_id = *world.active_trades.keys().next().unwrap();
        world.handle_trade_respond(2, trade_id, true);
        world.handle_trade_set_offer(1, trade_id, vec![], 10);
        assert_eq!(world.active_trades[&trade_id].revision, 2);
        world.handle_trade_confirm(1, trade_id, 2, "revision-a".into());
        assert!(world.active_trades[&trade_id].confirm_a.is_some());
        let mut f = Self {
            world,
            store,
            records,
            rx,
            trade_id,
        };
        f.clear_messages();
        f
    }

    fn clear_messages(&mut self) {
        for rx in &mut self.rx {
            while rx.try_recv().is_ok() {}
        }
    }

    fn settle_directly(&mut self) {
        let t = self.world.active_trades.get_mut(&self.trade_id).unwrap();
        t.confirm_b = Some(trade::TradeConfirmation {
            request_id: "revision-b".into(),
            payload: "{\"kind\":\"trade_confirm\"}".into(),
            revision: 2,
            asset_revs: (
                self.world.players[&1].assets.asset_rev(),
                self.world.players[&2].assets.asset_rev(),
            ),
        });
        self.world
            .settle_trade(self.trade_id, 2, "revision-b".into());
    }

    async fn assert_reset(&mut self) {
        let t = self
            .world
            .active_trades
            .get(&self.trade_id)
            .expect("trade remains open");
        assert_eq!(t.revision, 3);
        assert!(t.confirm_a.is_none());
        assert!(t.confirm_b.is_none());
        for rx in &mut self.rx {
            let mut reset = false;
            while let Ok(m) = rx.try_recv() {
                match m {
                    ServerMessage::TradeState {
                        revision: 3,
                        self_confirmed: false,
                        partner_confirmed: false,
                        ..
                    } => reset = true,
                    ServerMessage::TradeClosed { result, .. } => {
                        panic!("trade unexpectedly closed: {result}")
                    }
                    _ => {}
                }
            }
            assert!(reset, "both players must receive the reset TradeState");
        }
        let b = self
            .store
            .load_owned_character(self.records[1].account_id, self.records[1].id)
            .await
            .unwrap()
            .unwrap();
        assert_eq!(b.gold, 100);
    }

    async fn assert_settled(&self) {
        assert!(!self.world.active_trades.contains_key(&self.trade_id));
        let b = self
            .store
            .load_owned_character(self.records[1].account_id, self.records[1].id)
            .await
            .unwrap()
            .unwrap();
        assert_eq!(b.gold, 110);
    }
}

#[tokio::test]
async fn loot_pickup_and_settlement_in_same_tick_do_not_settle() {
    for flush_ui in [false, true] {
        let mut f = Fixture::new().await;
        let tick = f.world.tick;
        let position = f.world.players[&1].position;
        f.world.loot_drops.insert(
            2_000_001,
            WorldLoot {
                loot_id: 2_000_001,
                owner_entity_id: 1,
                position,
                gold: 5,
                items: vec![],
                exclusive_until_tick: 0,
                expires_at_tick: tick + 100,
            },
        );
        f.world.handle_loot_pickup(1, 2_000_001);
        assert_eq!(f.world.players[&1].assets.gold(), 105);
        if flush_ui {
            f.world.flush_asset_notifications();
            f.world
                .handle_trade_confirm(2, f.trade_id, 2, "revision-b".into());
        } else {
            f.settle_directly();
        }
        assert_eq!(f.world.tick, tick);
        f.assert_reset().await;
        assert_eq!(f.world.players[&1].assets.gold(), 105);
    }
}

#[tokio::test]
async fn asset_revision_without_ui_hook_prevents_settlement() {
    for side in [1u64, 2] {
        for kind in 0..4 {
            let mut f = Fixture::new().await;
            let assets = &mut f.world.players.get_mut(&side).unwrap().assets;
            let before = assets.asset_rev();
            match kind {
                0 => assets.set_gold(101),
                1 => assets.set_bag_slot(
                    0,
                    Some(BagSlot {
                        item_id: "wolf_pelt".into(),
                        quantity: 2,
                    }),
                ),
                2 => {
                    let mut eq = assets.equipment().clone();
                    eq.chest = Some("wolfhide_jerkin".into());
                    assets.set_equipment(eq);
                }
                _ => {
                    // Changing an asset and changing it back is still a change.
                    assets.set_gold(101);
                    assets.set_gold(100);
                }
            }
            assert!(assets.asset_rev() > before);
            f.settle_directly();
            f.assert_reset().await;
        }
    }
}

#[tokio::test]
async fn autosave_between_confirmation_and_settlement_keeps_trade() {
    let mut f = Fixture::new().await;
    let before: Vec<_> = f
        .records
        .iter()
        .map(|r| f.store.current_save_seq(r.id).unwrap())
        .collect();
    let revs: Vec<_> = (1..=2)
        .map(|id| f.world.players[&id].assets.asset_rev())
        .collect();
    for p in f.world.players.values_mut() {
        p.dirty.mark();
    }
    f.world.tick = AUTOSAVE_INTERVAL_TICKS - 1;
    f.world.step_tick();
    for (i, r) in f.records.iter().enumerate() {
        let deadline = tokio::time::Instant::now() + Duration::from_secs(5);
        loop {
            let seq = f.store.current_save_seq(r.id).unwrap();
            if seq > before[i] && !f.world.players[&(i as u64 + 1)].dirty.is_dirty() {
                break;
            }
            assert!(
                tokio::time::Instant::now() < deadline,
                "autosave did not run"
            );
            tokio::time::sleep(Duration::from_millis(5)).await;
        }
        assert_eq!(f.world.players[&(i as u64 + 1)].assets.asset_rev(), revs[i]);
    }
    // Let the background writes finish.
    tokio::time::sleep(Duration::from_millis(50)).await;
    let t = &f.world.active_trades[&f.trade_id];
    assert_eq!(t.revision, 2);
    assert!(t.confirm_a.is_some());
    f.world
        .handle_trade_confirm(2, f.trade_id, 2, "revision-b".into());
    f.assert_settled().await;
}

#[tokio::test]
async fn in_flight_economy_commit_on_either_side_prevents_settlement() {
    for side in 0..2 {
        let mut f = Fixture::new().await;
        let id = f.records[side].id;
        let guard = f.store.test_economy_in_flight(id);
        assert!(f.store.economy_in_flight(id));
        f.world
            .handle_trade_confirm(2, f.trade_id, 2, "revision-b".into());
        f.assert_reset().await;
        drop(guard);
        assert!(!f.store.economy_in_flight(id));

        f.world
            .handle_trade_confirm(1, f.trade_id, 3, "revision-a2".into());
        f.world
            .handle_trade_confirm(2, f.trade_id, 3, "revision-b2".into());
        f.assert_settled().await;
    }
}
