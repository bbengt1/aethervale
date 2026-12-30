use super::*;
use crate::protocol::{NPC_COLLISION_RADIUS, RUN_SPEED, WALK_SPEED};
use serde_json::Value;

const GOLDEN: &str = include_str!("../../../protocol/terrain/collision_golden.json");

fn obb(id: &str, x: f64, z: f64, hw: f64, hd: f64, yaw: f64) -> ColliderDef {
    ColliderDef {
        id: id.into(),
        kind: "obb".into(),
        x,
        z,
        r: None,
        half_w: Some(hw),
        half_d: Some(hd),
        yaw_deg: Some(yaw),
        y_min: -0.5,
        y_max: 2.0,
        world_object_id: None,
        source: None,
        blocks_los: None,
    }
}

fn circle(id: &str, x: f64, z: f64, r: f64) -> ColliderDef {
    ColliderDef {
        kind: "circle".into(),
        r: Some(r),
        half_w: None,
        half_d: None,
        yaw_deg: None,
        ..obb(id, x, z, 1.0, 1.0, 0.0)
    }
}

fn nums(v: &Value) -> Vec<f64> {
    v.as_array()
        .unwrap()
        .iter()
        .map(|n| n.as_f64().unwrap())
        .collect()
}

#[test]
fn golden_cases_match() {
    let g: Value = serde_json::from_str(GOLDEN).unwrap();
    let k = &g["constants"];
    let c = |name: &str| k[name].as_f64().unwrap();
    assert_eq!(c("PLAYER_COLLISION_RADIUS"), PLAYER_COLLISION_RADIUS);
    assert_eq!(c("PLAYER_COLLISION_HEIGHT"), PLAYER_COLLISION_HEIGHT);
    assert_eq!(c("NPC_COLLISION_RADIUS"), NPC_COLLISION_RADIUS);
    assert_eq!(c("player_radius"), PLAYER_COLLISION_RADIUS);
    assert_eq!(c("player_height"), PLAYER_COLLISION_HEIGHT);
    assert_eq!(c("MAX_SUBSTEP"), MAX_SUBSTEP);
    assert_eq!(c("MAX_SLIDE_ITERATIONS"), MAX_SLIDE_ITERATIONS as f64);
    assert_eq!(c("CONTACT_EPS"), CONTACT_EPS);
    assert_eq!(c("PUSH_OUT_EPS"), PUSH_OUT_EPS);
    let tol = g["tolerance"].as_f64().unwrap();
    assert!(tol <= 0.001);
    let cases = g["cases"].as_array().unwrap();
    assert!(cases.len() >= 20);
    let mut failures = Vec::new();
    for case in cases {
        let name = case["name"].as_str().unwrap();
        // Zone cases are resolved on that zone's heightmap (#211); inline
        // synthetic cases stay on flat ground at `start.y`.
        let mut terrain: Option<&'static crate::terrain::HeightmapTerrain> = None;
        let mut world = if let Some(z) = case["zone"].as_u64() {
            terrain = Some(match z {
                1 => crate::terrain::HeightmapTerrain::zone_1(),
                2 => crate::terrain::HeightmapTerrain::zone_2(),
                3 => crate::terrain::HeightmapTerrain::zone_3(),
                other => panic!("{name}: no heightmap for zone {other}"),
            });
            CollisionWorld::for_zone(z as u32).unwrap()
        } else {
            let defs: Vec<ColliderDef> = serde_json::from_value(case["colliders"].clone()).unwrap();
            CollisionWorld::from_defs(&defs).unwrap()
        };
        if let Some(req) = case.get("close_request") {
            let door = req["door"].as_u64().unwrap();
            world.set_object_active(door, false);
            let occupied = req["occupants"].as_array().unwrap().iter().any(|o| {
                let o = nums(o);
                world.object_occupied(door, (o[0], o[2]), o[1], Body::PLAYER)
            });
            assert_eq!(
                !occupied,
                req["expected_closed"].as_bool().unwrap(),
                "{name}"
            );
            // `open_doors` mirrors the outcome for runners that only resolve moves.
            assert_eq!(case["open_doors"].is_array(), occupied, "{name}");
            world.set_object_active(door, !occupied);
        }
        if let Some(open) = case["open_doors"].as_array() {
            for id in open {
                world.set_object_active(id.as_u64().unwrap(), false);
            }
        }
        let s = nums(&case["start"]);
        let m = nums(&case["move"]);
        let e = nums(&case["expected"]);
        let speed = if case["run"].as_bool().unwrap() {
            RUN_SPEED
        } else {
            WALK_SPEED
        };
        let want = speed as f64 * case["dt"].as_f64().unwrap();
        assert!(
            (m[0].hypot(m[1]) - want).abs() < 1e-4,
            "{name}: move length"
        );
        let ground = |x: f64, z: f64| terrain.map_or(s[1], |t| t.height_at_f64(x, z));
        let sampler: Option<&dyn Fn(f64, f64) -> f64> = if terrain.is_some() {
            Some(&ground)
        } else {
            None
        };
        let out = world.resolve_on_ground((s[0], s[2]), s[1], (m[0], m[1]), Body::PLAYER, sampler);
        if let Some(pred) = case.get("client_predicted") {
            // The client still thought the gate was open; `expected` is the
            // server's result, which wins on reconciliation.
            for id in pred["open_doors"].as_array().unwrap() {
                world.set_object_active(id.as_u64().unwrap(), false);
            }
            let q =
                world.resolve_on_ground((s[0], s[2]), s[1], (m[0], m[1]), Body::PLAYER, sampler);
            let want = nums(&pred["position"]);
            assert!((q.0 - want[0]).hypot(q.1 - want[2]) <= tol, "{name}");
        }
        if (out.0 - e[0]).hypot(out.1 - e[2]) > tol || e[1] != s[1] {
            failures.push(format!(
                "{name}: got ({:.6}, {:.6}), want ({}, {})",
                out.0, out.1, e[0], e[2]
            ));
        }
    }
    assert!(failures.is_empty(), "{}", failures.join("\n"));
}

#[test]
fn loader_rejects_bad_data() {
    assert!(CollisionWorld::from_zone_json(r#"{"zone_id": 9}"#)
        .unwrap()
        .is_empty());
    let wrap =
        |v: u32, body: &str| format!(r#"{{"colliders_version": {v}, "colliders": [{body}]}}"#);
    let ok = r#"{"id":"a","type":"circle","x":0,"z":0,"r":1,"y_min":0,"y_max":1}"#;
    assert_eq!(
        CollisionWorld::from_zone_json(&wrap(1, ok))
            .unwrap()
            .colliders()
            .len(),
        1
    );
    assert!(CollisionWorld::from_zone_json(&wrap(2, ok)).is_err());
    assert!(CollisionWorld::from_zone_json(r#"{"colliders": []}"#).is_err());
    assert!(CollisionWorld::from_zone_json(&wrap(1, &format!("{ok},{ok}"))).is_err());
    for (from, to) in [
        (r#""r":1"#, r#""r":0"#),
        (r#""r":1"#, r#""r":1,"extra":2"#),
        (r#""r":1"#, r#""r":1,"half_w":1"#),
        (r#""circle""#, r#""obb""#),
        (r#""circle""#, r#""cone""#),
        (r#""y_max":1"#, r#""y_max":0"#),
    ] {
        let bad = ok.replace(from, to);
        assert!(
            CollisionWorld::from_zone_json(&wrap(1, &bad)).is_err(),
            "{bad}"
        );
    }
}

#[test]
fn yaw_follows_wire_convention() {
    // +90 degrees turns local +X onto world -Z.
    let c = Collider::from_def(&obb("a", 0.0, 0.0, 2.0, 0.1, 90.0)).unwrap();
    assert!(c.gap((0.0, -1.5), 0.1).0 < 0.0);
    assert!(c.gap((1.5, 0.0), 0.1).0 > 0.0);
    let c = Collider::from_def(&obb("a", 0.0, 0.0, 2.0, 0.1, 45.0)).unwrap();
    assert!(c.gap((1.0, -1.0), 0.1).0 < 0.0);
}

#[test]
fn sweeps_never_tunnel() {
    for yaw in [0.0, 17.0, 45.0, 80.0] {
        let w = CollisionWorld::from_defs(&[obb("thin", 0.0, 0.0, 5.0, 0.01, yaw)]).unwrap();
        let (s, c) = yaw.to_radians().sin_cos();
        let n = (s, c);
        for dist in [0.35, 1.05, 10.0, 100.0] {
            let p = (n.0 * 0.5, n.1 * 0.5);
            let out = w.resolve(p, 0.0, (-n.0 * dist, -n.1 * dist), Body::PLAYER);
            assert!(out.0 * n.0 + out.1 * n.1 > 0.4, "yaw {yaw} dist {dist}");
        }
    }
}

#[test]
fn grid_matches_linear_scan() {
    let defs: Vec<ColliderDef> = (0..100)
        .map(|i| {
            circle(
                &format!("c{i}"),
                (i % 10) as f64 * 3.0 - 15.0,
                (i / 10) as f64 * 3.0 - 15.0,
                0.5,
            )
        })
        .collect();
    let w = CollisionWorld::from_defs(&defs).unwrap();
    for i in 0..200 {
        let p = (
            (i as f64 * 0.37) % 34.0 - 17.0,
            (i as f64 * 1.91) % 34.0 - 17.0,
        );
        let linear = w
            .colliders()
            .iter()
            .find(|c| c.gap(p, 0.4).0 < -PUSH_OUT_EPS)
            .map(|c| &c.id);
        assert_eq!(w.overlapping(p, 0.0, Body::PLAYER).map(|c| &c.id), linear);
    }
    // More than MAX_CANDIDATES in range exercises the fallback path.
    let out = w.resolve((-15.0, 20.0), 0.0, (0.0, -40.0), Body::PLAYER);
    assert!((out.1 - 12.9).abs() < 1e-6, "{out:?}");
}

#[test]
fn random_walks_stay_outside_zone_colliders() {
    for zone in [1, 2] {
        let w = CollisionWorld::for_zone(zone).unwrap();
        assert!(!w.is_empty());
        let mut seed = 12345u64;
        let mut rnd = || {
            seed = seed
                .wrapping_mul(6364136223846793005)
                .wrapping_add(1442695040888963407);
            (seed >> 33) as f64 / (1u64 << 31) as f64
        };
        for c in w.colliders() {
            for _ in 0..40 {
                let a = rnd() * std::f64::consts::TAU;
                let mut p = (c.x + 3.0 * a.cos(), c.z + 3.0 * a.sin());
                p = w.push_out(p, 0.0, Body::PLAYER);
                let b = a + std::f64::consts::PI + (rnd() - 0.5);
                for _ in 0..20 {
                    p = w.resolve(p, 0.0, (0.35 * b.cos(), 0.35 * b.sin()), Body::PLAYER);
                    // Round-trip through f32 like the live simulation.
                    p = (p.0 as f32 as f64, p.1 as f32 as f64);
                    assert!(w.overlapping(p, 0.0, Body::PLAYER).is_none(), "{p:?}");
                }
            }
        }
    }
}

#[test]
fn segment_checks() {
    let w = CollisionWorld::from_defs(&[obb("a", 0.0, 0.0, 1.0, 0.1, 0.0)]).unwrap();
    assert!(w
        .segment_hit([0.0, 0.0, -5.0], [0.0, 0.0, 5.0], Body::NPC)
        .is_some());
    assert!(w
        .segment_hit([1.3, 0.0, -5.0], [1.3, 0.0, 5.0], Body::NPC)
        .is_some());
    assert!(w
        .segment_hit([1.5, 0.0, -5.0], [1.5, 0.0, 5.0], Body::NPC)
        .is_none());
    assert!(w
        .segment_hit([0.0, 5.0, -5.0], [0.0, 5.0, 5.0], Body::NPC)
        .is_none());
}

// ---- #211: height band checked at the sub-step destination ----

fn boulder_212() -> CollisionWorld {
    CollisionWorld::from_defs(&[ColliderDef {
        id: "z1_boulder_212".into(),
        kind: "circle".into(),
        x: -69.055,
        z: -40.246,
        r: Some(0.9771),
        half_w: None,
        half_d: None,
        yaw_deg: None,
        y_min: 2.574,
        y_max: 4.6164,
        world_object_id: None,
        source: Some("scenery:boulder".into()),
        blocks_los: None,
    }])
    .unwrap()
}

fn zone1_ground(x: f64, z: f64) -> f64 {
    crate::terrain::HeightmapTerrain::zone_1().height_at_f64(x, z)
}

fn gap_212(p: (f64, f64)) -> f64 {
    (p.0 + 69.055).hypot(p.1 + 40.246) - 0.9771 - PLAYER_COLLISION_RADIUS
}

#[test]
fn issue_211_boulder_212_downhill_step_is_blocked() {
    let w = boulder_212();
    // Issue #211, step 1: feet above y_max (4.6164), already 0.084 m inside.
    let p = (-70.0089, -41.1187);
    let y = 4.6279;
    assert!((zone1_ground(p.0, p.1) - y).abs() < 2e-4);
    assert!((gap_212(p) + 0.084).abs() < 1e-3, "{}", gap_212(p));
    let d = (-69.9166 + 70.0089, -41.0343 + 41.1187);
    // Old rule: band tested at the start height only, so no block; the next
    // position (-69.9166, y 4.5714, -41.0343) is 0.209 m inside.
    let old = w.resolve(p, y, d, Body::PLAYER);
    assert!((old.0 + 69.9166).abs() < 1e-9 && (old.1 + 41.0343).abs() < 1e-9);
    assert!((gap_212(old) + 0.209).abs() < 1e-3, "{}", gap_212(old));
    // New rule: the destination ground height 4.5714 is inside the band.
    let out = w.resolve_on_ground(p, y, d, Body::PLAYER, Some(&zone1_ground));
    // Already inside, so the hit at t = 0 settles back onto the surface.
    assert!(
        gap_212(out) >= -PUSH_OUT_EPS,
        "{out:?} gap {}",
        gap_212(out)
    );
    assert!(
        (out.0 + 70.071019).abs() < 1e-5 && (out.1 + 41.175575).abs() < 1e-5,
        "{out:?}"
    );
}

#[test]
fn issue_211_boulder_212_downhill_walk() {
    let w = boulder_212();
    let d: (f64, f64) = (-69.9166 + 70.0089, -41.0343 + 41.1187);
    let l = d.0.hypot(d.1);
    let dir = (d.0 / l, d.1 / l);
    let mut p = (-71.3, -42.3);
    for i in 0..24 {
        let y = zone1_ground(p.0, p.1);
        p = w.resolve_on_ground(
            p,
            y,
            (dir.0 * 0.125, dir.1 * 0.125),
            Body::PLAYER,
            Some(&zone1_ground),
        );
        p = (f64::from(p.0 as f32), f64::from(p.1 as f32));
        let y = zone1_ground(p.0, p.1);
        let in_band = y < 4.6164 && y + PLAYER_COLLISION_HEIGHT > 2.574;
        // While the feet are inside the band the player is never inside.
        assert!(
            !in_band || gap_212(p) >= -PUSH_OUT_EPS - 1e-6,
            "step {i}: {p:?} y {y} gap {}",
            gap_212(p)
        );
    }
}

#[test]
fn interaction_line_of_sight_reads_blocks_los() {
    let json = |flag: &str| {
        format!(
            r#"{{"colliders_version":1,"colliders":[{{"id":"x","type":"obb","x":0,"z":0,"half_w":1,"half_d":1,"yaw_deg":30,"y_min":0,"y_max":3{flag}}}]}}"#
        )
    };
    let a = [-3.0, 0.0, 0.0];
    let b = [3.0, 0.0, 0.0];
    let wall = CollisionWorld::from_zone_json(&json(r#","blocks_los":true"#)).unwrap();
    let prop = CollisionWorld::from_zone_json(&json(r#","blocks_los":false"#)).unwrap();
    assert!(wall.interaction_blocker(a, b, None).is_some());
    assert!(prop.interaction_blocker(a, b, None).is_none());
    assert!(CollisionWorld::from_embedded_json(&json("")).is_err());
    assert!(CollisionWorld::from_zone_json(&json(r#","blocks_los":"yes""#)).is_err());

    for zone in [1, 2, 3] {
        let world = CollisionWorld::for_zone(zone).unwrap();
        if zone < 3 {
            let blockers: Vec<&str> = world
                .colliders()
                .iter()
                .filter(|c| c.blocks_los)
                .map(|c| c.id.as_str())
                .collect();
            let expected = if zone == 1 {
                vec!["z1_sanctuary_gate_leaf", "z1_tent"]
            } else {
                vec!["z2_outpost_gate_leaf"]
            };
            assert_eq!(blockers, expected);
        } else {
            let get = |id: &str| world.colliders().iter().find(|c| c.id == id).unwrap();
            assert!(get("z3_bowyer_wall_north").blocks_los);
            assert!(!get("z3_blacksmith_counter").blocks_los);
            assert!(!get("z3_blacksmith_forge").blocks_los);
        }
    }
}

#[test]
fn interaction_line_of_sight_ignores_grazing_faces_and_corners() {
    let world = CollisionWorld::from_zone_json(
        r#"{"colliders_version":1,"colliders":[{"id":"wall","type":"obb","x":0,"z":0,"half_w":2,"half_d":0.5,"yaw_deg":0,"y_min":0,"y_max":3,"blocks_los":true}]}"#,
    )
    .unwrap();
    let cases = [
        ("long face", [-3.0, 0.0, 0.5], [3.0, 0.0, 0.5], false),
        (
            "opposite long face",
            [-3.0, 0.0, -0.5],
            [3.0, 0.0, -0.5],
            false,
        ),
        ("short face", [2.0, 0.0, -2.0], [2.0, 0.0, 2.0], false),
        ("corner", [1.0, 0.0, 1.5], [3.0, 0.0, -0.5], false),
        (
            "opposite corner",
            [-1.0, 0.0, -1.5],
            [-3.0, 0.0, 0.5],
            false,
        ),
        ("interior", [0.0, 0.0, -2.0], [0.0, 0.0, 2.0], true),
        (
            "interior near corner",
            [1.0, 0.0, 1.0],
            [3.0, 0.0, -1.0],
            true,
        ),
    ];
    for (name, a, b, blocked) in cases {
        assert_eq!(
            world.interaction_blocker(a, b, None).is_some(),
            blocked,
            "{name}"
        );
        assert_eq!(
            world.interaction_blocker(b, a, None).is_some(),
            blocked,
            "{name} reversed"
        );
    }
}

#[test]
fn corridor_cleared_props_are_dropped_by_id() {
    for zone in [1u32, 2] {
        let json = if zone == 1 {
            include_str!("../../../protocol/terrain/zone_1.json")
        } else {
            include_str!("../../../protocol/terrain/zone_2.json")
        };
        let doc: Value = serde_json::from_str(json).unwrap();
        let cleared = doc["corridor_cleared_props"].as_array().unwrap();
        assert!(!cleared.is_empty());
        let world = CollisionWorld::for_zone(zone).unwrap();
        assert_eq!(
            world.colliders().len(),
            doc["colliders"].as_array().unwrap().len() - cleared.len()
        );
        for id in cleared {
            assert!(!world
                .colliders()
                .iter()
                .any(|c| c.id == id.as_str().unwrap()));
        }
    }

    let body = r#"{"id":"a","type":"circle","x":0,"z":0,"r":1,"y_min":-1,"y_max":2},
                  {"id":"b","type":"circle","x":5,"z":0,"r":1,"y_min":-1,"y_max":2}"#;
    let w = CollisionWorld::from_zone_json(&format!(
        r#"{{"colliders_version":1,"corridor_cleared_props":["a"],"colliders":[{body}]}}"#
    ))
    .unwrap();
    assert_eq!(w.colliders().len(), 1);
    assert_eq!(w.colliders()[0].id, "b");
    assert!(CollisionWorld::from_zone_json(&format!(
        r#"{{"colliders_version":1,"corridor_cleared_props":["missing"],"colliders":[{body}]}}"#
    ))
    .is_err());
}
