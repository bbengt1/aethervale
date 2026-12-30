//! QA driver: resolves randomized collision cases with the server collision
//! module (`server/src/collision/mod.rs`).
//!
//! Usage: `collision_fuzz CASES.json OUT.json`
//!
//! Input: `{"cases": [{"colliders": [...], "open_doors": [id, ...],
//! "start": [x, y, z], "move": [dx, dz], "body": "player"|"npc"}, ...]}`.
//! Output: `{"results": [[x, z], ...]}` in the same order.

use aethervale_server::collision::{Body, ColliderDef, CollisionWorld};
use serde::Deserialize;

#[derive(Deserialize)]
struct Case {
    colliders: Vec<ColliderDef>,
    #[serde(default)]
    open_doors: Vec<u64>,
    start: [f64; 3],
    #[serde(rename = "move")]
    delta: [f64; 2],
    #[serde(default)]
    body: Option<String>,
}

#[derive(Deserialize)]
struct Cases {
    cases: Vec<Case>,
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() != 3 {
        eprintln!("usage: collision_fuzz CASES.json OUT.json");
        std::process::exit(2);
    }
    let text = std::fs::read_to_string(&args[1]).expect("read cases");
    let cases: Cases = serde_json::from_str(&text).expect("parse cases");
    let mut out = String::from("{\"results\":[");
    for (i, case) in cases.cases.iter().enumerate() {
        let mut world = CollisionWorld::from_defs(&case.colliders).expect("colliders");
        for id in &case.open_doors {
            world.set_object_active(*id, false);
        }
        let body = match case.body.as_deref() {
            Some("npc") => Body::NPC,
            _ => Body::PLAYER,
        };
        let r = world.resolve(
            (case.start[0], case.start[2]),
            case.start[1],
            (case.delta[0], case.delta[1]),
            body,
        );
        if i > 0 {
            out.push(',');
        }
        out.push_str(&format!("[{:?},{:?}]", r.0, r.1));
    }
    out.push_str("]}\n");
    std::fs::write(&args[2], out).expect("write output");
}
