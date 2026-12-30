use super::*;
use crate::persistence::SqliteCharacterStore;

fn world(zone_id: u32) -> WorldState {
    let store: Arc<dyn CharacterStore> = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
    let t: Arc<dyn TerrainSampler> = if zone_id == ZONE_2_ID {
        Arc::new(HeightmapTerrain::from_zone_2_spec())
    } else {
        Arc::new(HeightmapTerrain::from_zone_1_spec())
    };
    WorldState::new(zone_id, 1.0, store, t)
}

fn join(w: &mut WorldState, id: u64, x: f32, z: f32) -> mpsc::Receiver<ServerMessage> {
    let (tx, rx) = mpsc::channel(64);
    let mut rec = CharacterRecord::new_starter(
        id as i64,
        id as i64,
        format!("P{id}"),
        CharacterClass::Warrior,
        CharacterAppearance::default(),
    );
    rec.pos_x = x;
    rec.pos_z = z;
    w.handle_join(id, format!("P{id}"), rec, false, tx);
    rx
}

fn input(seq: u32, yaw: f32) -> MoveInputData {
    MoveInputData {
        seq,
        forward: 1,
        strafe: 0,
        turn: 0,
        yaw,
        run: true,
    }
}

fn walk(w: &mut WorldState, yaw: f32, n: u32) -> Vec3 {
    for _ in 0..n {
        let seq = w.players[&1].last_processed_seq + 1;
        w.handle_move_input(1, input(seq, yaw));
        w.step_tick();
    }
    w.players[&1].position
}

fn inside(w: &WorldState, p: Vec3) -> bool {
    w.collision
        .overlapping((p.x as f64, p.z as f64), p.y as f64, Body::PLAYER)
        .is_some()
}

fn object(w: &WorldState, kind: WorldObjectKind) -> WorldObject {
    w.world_objects
        .values()
        .find(|o| o.kind == kind)
        .unwrap()
        .clone()
}

#[tokio::test]
async fn gate_blocks_until_opened() {
    for z in [STARTER_ZONE_ID, ZONE_2_ID] {
        let mut w = world(z);
        let gate = object(&w, WorldObjectKind::Door);
        let _rx = join(&mut w, 1, 0.0, gate.position.z + 2.0);
        let p = walk(&mut w, 0.0, 20);
        assert!((p.z - (gate.position.z + 0.49)).abs() < 0.01, "{p:?}");
        assert!(w.players[&1].speed < 0.01);
        w.handle_world_object_interact(1, gate.object_id);
        let p = walk(&mut w, 0.0, 10);
        assert!(p.z < gate.position.z - 2.0, "{p:?}");

        // A gate never closes on anyone, manually or on its timer.
        w.players.get_mut(&1).unwrap().position = gate.position;
        w.handle_world_object_interact(1, gate.object_id);
        for _ in 0..10 {
            w.step_tick();
        }
        assert_eq!(w.world_objects[&gate.object_id].state, "open");
        assert_eq!(w.players[&1].position, gate.position);
        let p = walk(&mut w, 0.0, 4);
        assert!(p.z < gate.position.z - 1.0);
        assert_eq!(w.world_objects[&gate.object_id].state, "closed");
        let p = walk(&mut w, std::f32::consts::PI, 6);
        assert!(p.z < gate.position.z - 0.45, "{p:?}");
    }
}

#[tokio::test]
async fn seats_and_saved_positions_never_trap() {
    for z in [STARTER_ZONE_ID, ZONE_2_ID] {
        let mut w = world(z);
        let seat = object(&w, WorldObjectKind::Seat);
        let _rx = join(&mut w, 1, seat.position.x, seat.position.z);
        assert!(!inside(&w, w.players[&1].position), "saved position");

        w.handle_world_object_interact(1, seat.object_id);
        let mut idle = input(1, 0.0);
        idle.forward = 0;
        w.handle_move_input(1, idle);
        w.step_tick();
        assert_eq!(w.players[&1].position, seat.position, "stays seated");

        w.handle_world_object_interact(1, seat.object_id);
        assert!(!inside(&w, w.players[&1].position), "stood up");

        w.handle_world_object_interact(1, seat.object_id);
        let p = walk(&mut w, 0.0, 5);
        assert!(!inside(&w, p) && p.planar_distance(seat.position) > 1.5);
    }
}

#[tokio::test]
async fn patrols_complete_loops_clear_of_props() {
    for (z, id) in [
        (STARTER_ZONE_ID, NPC_ENTITY_ID_BASE + 8),
        (ZONE_2_ID, NPC_ENTITY_ID_BASE + 108),
    ] {
        let mut w = world(z);
        let mut seen = [false; 4];
        for _ in 0..2400 {
            w.step_tick();
            for n in w.npcs.values() {
                assert!(!inside(&w, n.position), "{} at {:?}", n.name, n.position);
            }
            seen[w.npcs[&id].patrol_index] = true;
        }
        assert!(seen.iter().all(|&s| s));
    }
}

#[tokio::test]
async fn chase_is_blocked_and_leash_recovers() {
    let mut w = world(STARTER_ZONE_ID);
    let wolf = NPC_ENTITY_ID_BASE + 1;
    let _rx = join(&mut w, 1, 0.0, -18.0);
    let n = w.npcs.get_mut(&wolf).unwrap();
    n.home_position = Vec3::new(0.0, 0.0, -4.0);
    n.position = Vec3::new(0.0, 0.0, -12.0);
    n.ai = NpcAiState::Chasing;
    n.target_id = Some(1);
    for _ in 0..60 {
        w.step_tick();
    }
    assert!(w.npcs[&wolf].position.z > -14.0, "chased through the gate");

    let n = w.npcs.get_mut(&wolf).unwrap();
    n.home_position = Vec3::new(0.0, 0.0, -20.0);
    n.ai = NpcAiState::Leashing;
    n.target_id = None;
    for _ in 0..200 {
        w.step_tick();
        if w.npcs[&wolf].ai == NpcAiState::Idle {
            break;
        }
    }
    assert_eq!(w.npcs[&wolf].position, Vec3::new(0.0, 0.0, -20.0));
}

/// Cost of 50 players moving through the hub for one tick. The budget is
/// 0.2 ms (ADR-0022 §4.7); the assertion is loose so loaded CI stays stable.
#[test]
fn collision_cost_for_fifty_players() {
    let c = CollisionWorld::for_zone(STARTER_ZONE_ID).unwrap();
    let t = HeightmapTerrain::zone_1();
    let starts: Vec<(Vec3, f32)> = (0..50)
        .map(|i| {
            let k = &c.colliders()[i % c.colliders().len()];
            let a = i as f32 * 2.4;
            let p = Vec3::new(k.x as f32 + 1.3 * a.cos(), 0.0, k.z as f32 + 1.3 * a.sin());
            (
                p,
                yaw_towards(p, Vec3::new(k.x as f32 + 0.3, 0.0, k.z as f32)),
            )
        })
        .collect();
    let run = |collide: bool| {
        let mut best = f64::MAX;
        for _ in 0..5 {
            let begin = std::time::Instant::now();
            for _ in 0..200 {
                for &(s, y) in &starts {
                    let (mut p, mut yaw, mut speed) = (s, 0.0, 0.0);
                    let i = input(1, y);
                    if collide {
                        step_movement_with_collision(&mut p, &mut yaw, &mut speed, &i, t, &c);
                    } else {
                        step_movement_on_terrain(&mut p, &mut yaw, &mut speed, &i, t);
                    }
                    std::hint::black_box(p);
                }
            }
            best = best.min(begin.elapsed().as_secs_f64() * 1000.0 / 200.0);
        }
        best
    };
    let (before, after) = (run(false), run(true));
    println!("50 players: {before:.4} ms -> {after:.4} ms per tick");
    assert!(after - before < 5.0);
}
