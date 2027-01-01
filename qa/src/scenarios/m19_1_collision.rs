//! Milestone 19.1 collision harness (ADR-0022): headless clients walk and run
//! into every collider of Zone 1, Zone 2 and Zone 3 (Kingsmarket) and check the server never lets a
//! player stand inside a grown shape or pass through to its far side.
//!
//! The server exposes no teleport, so clients walk between colliders along an
//! A* path planned on the collider data. Colliders are split into spatial
//! clusters, one headless client per cluster, and all three zones run at once.

use super::{m18_transfer_zone, unique_suffix};
use crate::client::HeadlessClient;
use crate::protocol::{ServerMessage, Vec3, ZONE_2_ID};
use crate::terrain::HeightmapTerrain;
use serde::Deserialize;
use std::cmp::Ordering;
use std::collections::{BTreeMap, BTreeSet, BinaryHeap};
use std::f64::consts::PI;
use std::time::{Duration, Instant};

const ZONE_1_JSON: &str = include_str!("../../../protocol/terrain/zone_1.json");
const ZONE_2_JSON: &str = include_str!("../../../protocol/terrain/zone_2.json");
const ZONE_3_JSON: &str = include_str!("../../../protocol/terrain/zone_3.json");

const ZONE_3_ID: u32 = 3;
/// Zone 1 portal to Kingsmarket (`portal_z1_to_z3`) and its position.
const PORTAL_Z1_TO_Z3: &str = "portal_z1_to_z3";
const ZONE_1_TO_Z3_PORTAL: (f64, f64) = (-61.0, -52.0);

const RADIUS: f64 = 0.4;
const HEIGHT: f64 = 1.8;
/// Penetration deeper than this (past the grown surface) fails.
const TOLERANCE: f64 = 0.001;
const PUSH_OUT_EPS: f64 = 0.001;
const WALK_STEP: f64 = 2.5 * 0.05;
const RUN_STEP: f64 = 7.0 * 0.05;
/// Clients per zone.
const CLIENTS_PER_ZONE: usize = 16;
/// Planning grid cell size (m).
const CELL: f64 = 0.25;
const GRID_MIN: f64 = -99.0;
const GRID_N: usize = 792;
/// Clearance kept between a planned path and a grown shape.
const PATH_CLEARANCE: f64 = 0.03;

#[derive(Deserialize)]
struct ZoneFile {
    colliders: Vec<ColliderDef>,
    #[serde(default)]
    corridor_cleared_props: Vec<String>,
}

#[derive(Deserialize, Clone, Debug)]
struct ColliderDef {
    id: String,
    #[serde(rename = "type")]
    kind: String,
    x: f64,
    z: f64,
    r: Option<f64>,
    half_w: Option<f64>,
    half_d: Option<f64>,
    yaw_deg: Option<f64>,
    y_min: f64,
    y_max: f64,
    world_object_id: Option<u64>,
    source: Option<String>,
}

#[derive(Clone, Debug)]
struct Col {
    id: String,
    x: f64,
    z: f64,
    r: f64,
    /// half_w, half_d, cos, sin
    obb: Option<(f64, f64, f64, f64)>,
    y_min: f64,
    y_max: f64,
}

impl Col {
    fn from_def(d: &ColliderDef) -> Self {
        let obb = if d.kind == "obb" {
            let (s, c) = d.yaw_deg.unwrap_or(0.0).to_radians().sin_cos();
            Some((d.half_w.unwrap_or(0.0), d.half_d.unwrap_or(0.0), c, s))
        } else {
            None
        };
        let _ = (d.world_object_id, &d.source);
        Col {
            id: d.id.clone(),
            x: d.x,
            z: d.z,
            r: d.r.unwrap_or(0.0),
            obb,
            y_min: d.y_min,
            y_max: d.y_max,
        }
    }

    fn in_band(&self, y: f64) -> bool {
        y < self.y_max && y + HEIGHT > self.y_min
    }

    /// Signed gap to the shape grown by `radius` (negative inside).
    fn gap(&self, px: f64, pz: f64, radius: f64) -> f64 {
        let (rx, rz) = (px - self.x, pz - self.z);
        match self.obb {
            None => (rx * rx + rz * rz).sqrt() - self.r - radius,
            Some((hw, hd, c, s)) => {
                let lx = rx * c - rz * s;
                let lz = rx * s + rz * c;
                let qx = lx - lx.clamp(-hw, hw);
                let qz = lz - lz.clamp(-hd, hd);
                let d = (qx * qx + qz * qz).sqrt();
                if d > 1e-12 {
                    d - radius
                } else {
                    let best = (hd + lz).min(hd - lz).min(hw + lx).min(hw - lx);
                    -best - radius
                }
            }
        }
    }

    /// Distance from the center to the grown boundary along unit direction `u`.
    fn extent(&self, ux: f64, uz: f64) -> f64 {
        match self.obb {
            None => self.r + RADIUS,
            Some((hw, hd, c, s)) => {
                let (lx, lz) = (ux * c - uz * s, ux * s + uz * c);
                // Ray from the center of a rounded rectangle: march outward.
                let mut t = 0.0;
                for _ in 0..64 {
                    let g = self.gap(self.x + ux * t, self.z + uz * t, RADIUS);
                    if g >= 0.0 {
                        break;
                    }
                    t += (-g).max(0.01);
                }
                let _ = (lx, lz, hw, hd);
                t
            }
        }
    }

    /// True when `p` lies beyond the grown shape on the side opposite `start`,
    /// i.e. the move from `start` to `p` went across the shape. Sliding along a
    /// long face past the shape's centre stays on the start side. For an OBB the
    /// side is the face the start is most outside of (normalised by half-size).
    fn on_far_side(&self, start: (f64, f64), p: (f64, f64)) -> bool {
        let local = |q: (f64, f64)| {
            let (rx, rz) = (q.0 - self.x, q.1 - self.z);
            match self.obb {
                None => (rx, rz),
                Some((_, _, c, s)) => (rx * c - rz * s, rx * s + rz * c),
            }
        };
        let (sx, sz) = local(start);
        let (px, pz) = local(p);
        match self.obb {
            None => sx * px + sz * pz < 0.0,
            Some((hw, hd, _, _)) => {
                if sx.abs() / hw.max(1e-9) > sz.abs() / hd.max(1e-9) {
                    sx * px < 0.0 && px.abs() > hw
                } else {
                    sz * pz < 0.0 && pz.abs() > hd
                }
            }
        }
    }

    /// Half-width of the grown shape perpendicular to unit direction `u`.
    fn lateral_extent(&self, ux: f64, uz: f64) -> f64 {
        let (px, pz) = (-uz, ux);
        match self.obb {
            None => self.r + RADIUS,
            Some((hw, hd, c, s)) => {
                let lp = (px * c - pz * s, px * s + pz * c);
                hw * lp.0.abs() + hd * lp.1.abs() + RADIUS
            }
        }
    }
}

struct Zone {
    id: u32,
    cols: Vec<Col>,
    terrain: HeightmapTerrain,
    grid: Vec<bool>,
    /// First idle Hollow Ravager position observed by any client in this scenario.
    ravager_home: std::sync::OnceLock<(f64, f64)>,
}

impl Zone {
    fn observe_ravager_home(&self, entity_id: u64, position: Vec3, idle: bool) {
        if self.id != ZONE_2_ID || entity_id != RAVAGER_ENTITY_ID || !idle {
            return;
        }
        if self.ravager_home.set(xz(position)).is_ok()
            && std::env::var("QA_COLLISION_TRACE").is_ok()
        {
            eprintln!(
                "observed Ravager NPC {entity_id} home at ({:.2}, {:.2})",
                position.x, position.z
            );
        }
    }

    fn observe_ravager_snapshot(&self, n: &crate::protocol::EntitySnapshot) {
        // Another client may already have pulled the Ravager away, or it may be
        // walking home after a leash reset while still at full health.
        let idle =
            n.state == "alive" && n.target_id.is_none() && n.speed == 0.0 && n.hp == n.max_hp;
        self.observe_ravager_home(n.entity_id, n.position, idle);
    }

    /// Observed Ravager home, or the fallback and a warning flag if none was seen.
    fn ravager_home(&self) -> ((f64, f64), bool) {
        match self.ravager_home.get() {
            Some(&home) => (home, false),
            None => (RAVAGER_HOME_FALLBACK, true),
        }
    }

    fn load(id: u32) -> Result<Self, String> {
        let json = match id {
            1 => ZONE_1_JSON,
            2 => ZONE_2_JSON,
            3 => ZONE_3_JSON,
            _ => {
                return Err(format!(
                    "unknown zone id {id}: no collision data (known zones: 1, 2, 3)"
                ))
            }
        };
        let file: ZoneFile = serde_json::from_str(json).map_err(|e| e.to_string())?;
        let cols = file
            .colliders
            .iter()
            .filter(|c| !file.corridor_cleared_props.contains(&c.id))
            .map(Col::from_def)
            .collect();
        let terrain = match id {
            1 => HeightmapTerrain::zone_1(),
            2 => HeightmapTerrain::zone_2(),
            3 => HeightmapTerrain::zone_3(),
            _ => unreachable!("zone id {id} was rejected above"),
        };
        let mut z = Zone {
            id,
            cols,
            terrain,
            grid: Vec::new(),
            ravager_home: std::sync::OnceLock::new(),
        };
        z.build_grid();
        Ok(z)
    }

    fn height(&self, x: f64, z: f64) -> f64 {
        f64::from(self.terrain.height_at(x as f32, z as f32))
    }

    /// Deepest penetration into any grown shape whose band contains `y`.
    fn deepest(&self, x: f64, y: f64, z: f64) -> (f64, String) {
        let mut worst = (f64::NEG_INFINITY, String::new());
        for c in &self.cols {
            if !c.in_band(y) {
                continue;
            }
            let pen = -c.gap(x, z, RADIUS);
            if pen > worst.0 {
                worst = (pen, c.id.clone());
            }
        }
        worst
    }

    fn clear_for_path(&self, x: f64, z: f64) -> bool {
        if x.abs() > 97.0 || z.abs() > 97.0 {
            return false;
        }
        let y = self.height(x, z);
        self.cols
            .iter()
            .all(|c| !c.in_band(y) || c.gap(x, z, RADIUS) >= PATH_CLEARANCE)
    }

    fn build_grid(&mut self) {
        let mut g = vec![false; GRID_N * GRID_N];
        for iz in 0..GRID_N {
            for ix in 0..GRID_N {
                let x = GRID_MIN + (ix as f64 + 0.5) * CELL;
                let z = GRID_MIN + (iz as f64 + 0.5) * CELL;
                g[iz * GRID_N + ix] = !self.clear_for_path(x, z);
            }
        }
        self.grid = g;
    }

    fn cell_of(&self, x: f64, z: f64) -> (usize, usize) {
        let f = |v: f64| {
            (((v - GRID_MIN) / CELL).floor() as isize).clamp(0, GRID_N as isize - 1) as usize
        };
        (f(x), f(z))
    }

    fn cell_center(&self, ix: usize, iz: usize) -> (f64, f64) {
        (
            GRID_MIN + (ix as f64 + 0.5) * CELL,
            GRID_MIN + (iz as f64 + 0.5) * CELL,
        )
    }

    fn nearest_free(&self, x: f64, z: f64) -> Option<(usize, usize)> {
        let (cx, cz) = self.cell_of(x, z);
        for r in 0..20isize {
            let mut best: Option<(f64, (usize, usize))> = None;
            for dz in -r..=r {
                for dx in -r..=r {
                    if dx.abs() != r && dz.abs() != r {
                        continue;
                    }
                    let (ix, iz) = (cx as isize + dx, cz as isize + dz);
                    if ix < 0 || iz < 0 || ix >= GRID_N as isize || iz >= GRID_N as isize {
                        continue;
                    }
                    let (ix, iz) = (ix as usize, iz as usize);
                    if self.grid[iz * GRID_N + ix] {
                        continue;
                    }
                    let (px, pz) = self.cell_center(ix, iz);
                    let d = (px - x).hypot(pz - z);
                    if best.is_none_or(|(bd, _)| d < bd) {
                        best = Some((d, (ix, iz)));
                    }
                }
            }
            if let Some((_, c)) = best {
                return Some(c);
            }
        }
        None
    }

    fn los(&self, a: (f64, f64), b: (f64, f64)) -> bool {
        let d = (a.0 - b.0).hypot(a.1 - b.1);
        let n = (d / 0.2).ceil().max(1.0) as usize;
        (0..=n).all(|i| {
            let t = i as f64 / n as f64;
            self.clear_for_path(a.0 + (b.0 - a.0) * t, a.1 + (b.1 - a.1) * t)
        })
    }

    /// A* path of waypoints from `from` to `to`, string-pulled.
    fn plan(&self, from: (f64, f64), to: (f64, f64)) -> Option<Vec<(f64, f64)>> {
        let start = self.nearest_free(from.0, from.1)?;
        let goal = self.nearest_free(to.0, to.1)?;
        let idx = |c: (usize, usize)| c.1 * GRID_N + c.0;
        let mut gscore = vec![f64::INFINITY; GRID_N * GRID_N];
        let mut came = vec![usize::MAX; GRID_N * GRID_N];
        struct Node(f64, usize);
        impl PartialEq for Node {
            fn eq(&self, o: &Self) -> bool {
                self.0 == o.0
            }
        }
        impl Eq for Node {}
        impl Ord for Node {
            fn cmp(&self, o: &Self) -> Ordering {
                o.0.partial_cmp(&self.0).unwrap_or(Ordering::Equal)
            }
        }
        impl PartialOrd for Node {
            fn partial_cmp(&self, o: &Self) -> Option<Ordering> {
                Some(self.cmp(o))
            }
        }
        let h = |c: usize| {
            let (x, z) = ((c % GRID_N) as f64, (c / GRID_N) as f64);
            (x - goal.0 as f64).hypot(z - goal.1 as f64)
        };
        let mut open = BinaryHeap::new();
        gscore[idx(start)] = 0.0;
        open.push(Node(h(idx(start)), idx(start)));
        let mut found = start == goal;
        while let Some(Node(_, cur)) = open.pop() {
            if cur == idx(goal) {
                found = true;
                break;
            }
            let (cx, cz) = ((cur % GRID_N) as isize, (cur / GRID_N) as isize);
            for dz in -1..=1isize {
                for dx in -1..=1isize {
                    if dx == 0 && dz == 0 {
                        continue;
                    }
                    let (nx, nz) = (cx + dx, cz + dz);
                    if nx < 0 || nz < 0 || nx >= GRID_N as isize || nz >= GRID_N as isize {
                        continue;
                    }
                    let n = nz as usize * GRID_N + nx as usize;
                    if self.grid[n] {
                        continue;
                    }
                    if dx != 0
                        && dz != 0
                        && (self.grid[cz as usize * GRID_N + nx as usize]
                            || self.grid[nz as usize * GRID_N + cx as usize])
                    {
                        continue;
                    }
                    let step = if dx != 0 && dz != 0 {
                        std::f64::consts::SQRT_2
                    } else {
                        1.0
                    };
                    let g = gscore[cur] + step;
                    if g < gscore[n] {
                        gscore[n] = g;
                        came[n] = cur;
                        open.push(Node(g + h(n), n));
                    }
                }
            }
        }
        if !found {
            return None;
        }
        let mut cells = vec![idx(goal)];
        while *cells.last().unwrap() != idx(start) {
            let p = came[*cells.last().unwrap()];
            if p == usize::MAX {
                return None;
            }
            cells.push(p);
        }
        cells.reverse();
        let mut pts: Vec<(f64, f64)> = cells
            .iter()
            .map(|&c| self.cell_center(c % GRID_N, c / GRID_N))
            .collect();
        if self.los(*pts.last().unwrap(), to) {
            pts.push(to);
        }
        let mut out = Vec::new();
        let mut anchor = from;
        let mut i = 0;
        while i < pts.len() {
            let mut j = pts.len() - 1;
            while j > i && !self.los(anchor, pts[j]) {
                j -= 1;
            }
            out.push(pts[j]);
            anchor = pts[j];
            i = j + 1;
        }
        Some(out)
    }
}

#[derive(Clone, Copy, Debug)]
struct Me {
    pos: Vec3,
    dead: bool,
}

struct Bot {
    client: HeadlessClient,
    id: u64,
    me: Me,
    label: String,
    violations: Vec<String>,
    checks: usize,
    approached: BTreeSet<String>,
    skipped: Vec<String>,
    /// Hostile NPC ids seen in `Spawn` messages.
    hostile: BTreeSet<u64>,
    /// Hollow Ravager ids: too strong for a level 1 warrior to tank.
    bosses: BTreeSet<u64>,
    ravager_home_warned: bool,
    /// Latest snapshot entities (id, position, state).
    ents: Vec<(u64, Vec3, String)>,
    hp: u32,
    fights: usize,
    /// Set when `defend` moved the player since the last `step`.
    fought: bool,
    /// Collider currently being probed (for timing logs).
    timing_label: String,
    /// label -> (probe moves, max reply latency ms, sum reply latency ms)
    reply: BTreeMap<String, (u64, f64, f64)>,
}

impl Bot {
    async fn wait_seq(&mut self, seq: u32, zone: &Zone) -> Result<Vec<Me>, String> {
        self.wait_seq_timed(seq, zone).await.map(|(seen, _)| seen)
    }

    /// Like `wait_seq`, also returning when the ack (`last_processed_seq >= seq`) arrived.
    async fn wait_seq_timed(
        &mut self,
        seq: u32,
        zone: &Zone,
    ) -> Result<(Vec<Me>, Instant), String> {
        let deadline = Instant::now() + Duration::from_secs(5);
        let mut seen = Vec::new();
        loop {
            let left = deadline.saturating_duration_since(Instant::now());
            if left.is_zero() {
                return Err(format!("{}: timed out waiting for seq {seq}", self.label));
            }
            match self.client.recv(left).await? {
                None => return Err(format!("{}: connection closed", self.label)),
                Some(ServerMessage::WorldSnapshot {
                    last_processed_seq,
                    entities,
                    ..
                }) => {
                    if let Some(e) = entities.iter().find(|e| e.entity_id == self.id) {
                        let me = Me {
                            pos: e.position,
                            dead: e.state != "alive",
                        };
                        self.me = me;
                        self.hp = e.hp;
                        seen.push(me);
                        self.check_inside(zone, me);
                    }
                    if let Some(n) = entities.iter().find(|e| {
                        zone.id == ZONE_2_ID
                            && zone.ravager_home.get().is_none()
                            && e.entity_id == RAVAGER_ENTITY_ID
                    }) {
                        zone.observe_ravager_snapshot(n);
                    }
                    self.ents = entities
                        .iter()
                        .map(|e| (e.entity_id, e.position, e.state.clone()))
                        .collect();
                    if last_processed_seq >= seq || self.me.dead {
                        // A dying player drops queued inputs without acking them.
                        return Ok((seen, Instant::now()));
                    }
                }
                Some(ServerMessage::Spawn {
                    entity_id,
                    kind,
                    archetype,
                    ..
                }) if kind == "npc" => {
                    if is_hostile(&archetype) {
                        self.hostile.insert(entity_id);
                    }
                    if archetype == "hollow_ravager" {
                        // Spawn messages omit target and speed. Record the home
                        // from a world snapshot, which includes both.
                        self.bosses.insert(entity_id);
                    }
                }
                Some(_) => {}
            }
        }
    }

    fn threat(&self) -> Option<(u64, f64)> {
        let me = self.me.pos;
        self.ents
            .iter()
            .filter(|(id, _, st)| self.hostile.contains(id) && st == "alive")
            .map(|(id, p, _)| (*id, f64::from(me.planar_distance(p))))
            .filter(|(_, d)| *d < THREAT_RANGE)
            .min_by(|a, b| a.1.partial_cmp(&b.1).unwrap())
    }

    /// Kills the nearest hostile NPC in range with `heroic_strike` (and
    /// `second_wind` when hurt), so wildlife cannot kill the test client.
    async fn defend(&mut self, zone: &Zone) -> Result<(), String> {
        let mut guard = 0;
        while let Some((id, d)) = self.threat() {
            guard += 1;
            if guard > 1500 {
                return Err(format!("{}: could not defeat NPC {id}", self.label));
            }
            if self.me.dead {
                self.wait_alive(zone).await?;
                continue;
            }
            if self.bosses.contains(&id) {
                // Circle-strafe the Hollow Ravager (level 5, 24 damage, leash 25 m):
                // run sideways around it, staying just inside heroic_strike range
                // (3.5 m) and outside its melee range (3 m), without dragging it
                // past its leash (which would reset its health).
                let t = self.ents.iter().find(|e| e.0 == id).map(|e| e.1).unwrap();
                let me = xz(self.me.pos);
                let (home, fallback) = zone.ravager_home();
                if fallback && zone.id == ZONE_2_ID && !self.ravager_home_warned {
                    eprintln!(
                        "WARNING: {}: did not observe the spawn position of NPC {id}; using fallback Ravager home ({:.2}, {:.2})",
                        self.label, home.0, home.1
                    );
                    self.ravager_home_warned = true;
                }
                let (tx, tz) = (
                    (t.x as f64 - me.0) / d.max(0.01),
                    (t.z as f64 - me.1) / d.max(0.01),
                );
                // Tangent, flipped if strafing that way would leave the leash area.
                let mut tan = (-tz, tx);
                let ahead = (me.0 + tan.0 * 3.0, me.1 + tan.1 * 3.0);
                if dist(ahead, home) > 16.0 {
                    tan = (-tan.0, -tan.1);
                }
                // Backpedal is slower than the ravager, so open the gap by running
                // straight away, then strafe around it.
                let dir = if d < 3.3 {
                    (-tx, -tz)
                } else {
                    let radial = if d > 3.45 { 0.5 } else { 0.15 };
                    (tan.0 + tx * radial, tan.1 + tz * radial)
                };
                let dir = ravager_kite_direction(zone, home, me, dir);
                let yaw = yaw_to((0.0, 0.0), dir);
                let seq = self.client.send_move(1, 0, 0, yaw, true).await?;
                if self.hp < 70 {
                    self.client.use_ability("second_wind", None).await?;
                }
                if d <= 3.5 {
                    self.client.use_ability("heroic_strike", Some(id)).await?;
                }
                self.wait_seq(seq, zone).await?;
                self.fights += 1;
                self.fought = true;
                if guard % 20 == 0 && std::env::var("QA_COLLISION_TRACE").is_ok() {
                    eprintln!(
                        "{} kite npc {id} d={d:.2} hp={} pos=({:.2},{:.2}) guard={guard}",
                        self.label, self.hp, self.me.pos.x, self.me.pos.z
                    );
                }
                continue;
            }
            if d > 3.0 {
                let t = self.ents.iter().find(|e| e.0 == id).map(|e| e.1).unwrap();
                let yaw = yaw_to(xz(self.me.pos), xz(t));
                self.client.send_move(1, 0, 0, yaw, true).await?;
            } else {
                self.client.send_move(0, 0, 0, 0.0, false).await?;
            }
            if self.hp < 70 {
                self.client.use_ability("second_wind", None).await?;
            }
            self.client.use_ability("heroic_strike", Some(id)).await?;
            let seq = self.client.send_move(0, 0, 0, 0.0, false).await?;
            self.wait_seq(seq, zone).await?;
            self.fights += 1;
            self.fought = true;
            if guard % 20 == 0 && std::env::var("QA_COLLISION_TRACE").is_ok() {
                eprintln!(
                    "{} defend npc {id} d={d:.2} hp={} pos=({:.2},{:.2}) guard={guard}",
                    self.label, self.hp, self.me.pos.x, self.me.pos.z
                );
            }
        }
        Ok(())
    }

    async fn wait_alive(&mut self, zone: &Zone) -> Result<(), String> {
        for _ in 0..200 {
            if !self.me.dead {
                return Ok(());
            }
            let seq = self.client.send_move(0, 0, 0, 0.0, false).await?;
            self.wait_seq(seq, zone).await?;
            tokio::time::sleep(Duration::from_millis(50)).await;
        }
        Err(format!("{}: player stayed dead", self.label))
    }

    fn check_inside(&mut self, zone: &Zone, me: Me) {
        if me.dead {
            return;
        }
        self.checks += 1;
        let (pen, id) = zone.deepest(me.pos.x as f64, me.pos.y as f64, me.pos.z as f64);
        if pen > PUSH_OUT_EPS + TOLERANCE {
            let msg = format!(
                "{}: zone {} position ({:.4}, {:.4}, {:.4}) is {:.4} m inside grown collider '{id}'",
                self.label, zone.id, me.pos.x, me.pos.y, me.pos.z, pen
            );
            if self.violations.last() != Some(&msg) {
                self.violations.push(msg);
            }
        }
    }

    async fn refresh(&mut self, zone: &Zone) -> Result<(), String> {
        let seq = self.client.send_move(0, 0, 0, 0.0, false).await?;
        self.wait_seq(seq, zone).await?;
        Ok(())
    }

    async fn step(
        &mut self,
        yaw: f32,
        run: bool,
        burst: usize,
        zone: &Zone,
    ) -> Result<Vec<Me>, String> {
        if self.me.dead {
            self.wait_alive(zone).await?;
        }
        self.fought = false;
        self.defend(zone).await?;
        let mut seq = 0;
        let sent = Instant::now();
        for _ in 0..burst {
            seq = self.client.send_move(1, 0, 0, yaw, run).await?;
        }
        let (seen, acked) = self.wait_seq_timed(seq, zone).await?;
        let ms = acked.duration_since(sent).as_secs_f64() * 1000.0;
        let e = self
            .reply
            .entry(self.timing_label.clone())
            .or_insert((0, 0.0, 0.0));
        e.0 += 1;
        e.2 += ms;
        if ms > e.1 {
            e.1 = ms;
        }
        Ok(seen)
    }
}

const THREAT_RANGE: f64 = 13.0;

fn is_hostile(archetype: &str) -> bool {
    matches!(
        archetype,
        "timber_wolf" | "wild_boar" | "ashen_stalker" | "mossback_golem" | "hollow_ravager"
    )
}

const RAVAGER_ENTITY_ID: u64 = 1_000_107;
/// Fallback used only when no idle Ravager position was observed.
const RAVAGER_HOME_FALLBACK: (f64, f64) = (0.0, -58.0);

/// Gradually steer every Hollow Ravager kiting move toward its home.
/// Retreating directly away from the Ravager otherwise drags it past its
/// 25 m leash, where it returns home and restores its health.
fn ravager_kite_direction(
    zone: &Zone,
    home: (f64, f64),
    me: (f64, f64),
    preferred: (f64, f64),
) -> (f64, f64) {
    const START: f64 = 6.0;
    let home_dist = dist(me, home);
    let len = preferred.0.hypot(preferred.1);
    if zone.id != ZONE_2_ID || home_dist <= START || len < 1e-9 {
        return preferred;
    }
    let weight = ((home_dist - START) / 10.0).min(1.6);
    let inward = ((home.0 - me.0) / home_dist, (home.1 - me.1) / home_dist);
    // Adding only an inward component leaves a straight outward retreat
    // pointing outward until the inward weight exceeds 1. Add a sideways
    // component so that outward retreats turn toward home earlier.
    let outward = (-(preferred.0 * inward.0 + preferred.1 * inward.1) / len).max(0.0);
    let tangent = (-inward.1, inward.0);
    let side = if preferred.0 * tangent.0 + preferred.1 * tangent.1 < 0.0 {
        -1.0
    } else {
        1.0
    };
    let sideways = side * outward * weight;
    let dir = (
        preferred.0 / len + inward.0 * weight + tangent.0 * sideways,
        preferred.1 / len + inward.1 * weight + tangent.1 * sideways,
    );
    if dir.0.hypot(dir.1) < 0.25 {
        // Avoid cancelling out when the preferred move points straight outward.
        return (-inward.1 + inward.0 * 0.5, inward.0 + inward.1 * 0.5);
    }
    dir
}

fn yaw_to(from: (f64, f64), to: (f64, f64)) -> f32 {
    let (dx, dz) = (to.0 - from.0, to.1 - from.1);
    (-dx).atan2(-dz) as f32
}

fn xz(p: Vec3) -> (f64, f64) {
    (p.x as f64, p.z as f64)
}

fn dist(a: (f64, f64), b: (f64, f64)) -> f64 {
    (a.0 - b.0).hypot(a.1 - b.1)
}

async fn travel(
    bot: &mut Bot,
    zone: &std::sync::Arc<Zone>,
    target: (f64, f64),
    stop: f64,
) -> Result<(), String> {
    let reach = stop.max(0.45);
    for attempt in 0..6 {
        if dist(xz(bot.me.pos), target) <= reach {
            return Ok(());
        }
        let from = xz(bot.me.pos);
        let plan_zone = std::sync::Arc::clone(zone);
        let path = tokio::task::spawn_blocking(move || plan_zone.plan(from, target))
            .await
            .map_err(|e| format!("{}: path planning task failed: {e}", bot.label))?
            .ok_or_else(|| {
                format!(
                    "{}: no path from ({:.2}, {:.2}) to {target:?}",
                    bot.label, bot.me.pos.x, bot.me.pos.z
                )
            })?;
        let mut replan = false;
        'path: for wp in path {
            let mut guard = 0;
            let mut stuck = 0;
            loop {
                let cur = xz(bot.me.pos);
                if dist(cur, target) <= reach {
                    return Ok(());
                }
                let d = dist(cur, wp);
                if d <= 0.3 {
                    break;
                }
                guard += 1;
                if guard > 300 {
                    replan = true;
                    break 'path;
                }
                let yaw = yaw_to(cur, wp);
                let run = d > 0.8;
                bot.step(yaw, run, 1, zone).await?;
                if bot.me.dead {
                    return Err(format!("{}: player died while travelling", bot.label));
                }
                if dist(xz(bot.me.pos), cur) < 0.02 {
                    stuck += 1;
                    if stuck >= 3 {
                        let side = if attempt % 2 == 0 { 1.0 } else { -1.0 };
                        for _ in 0..5 {
                            bot.step(yaw + side * 1.57, true, 1, zone).await?;
                        }
                        replan = true;
                        break 'path;
                    }
                } else {
                    stuck = 0;
                }
            }
        }
        if !replan && dist(xz(bot.me.pos), target) <= reach + 0.3 {
            return Ok(());
        }
    }
    let cur = xz(bot.me.pos);
    if dist(cur, target) <= reach + 0.3 {
        Ok(())
    } else {
        Err(format!(
            "{}: could not reach ({:.2}, {:.2}), ended at ({:.2}, {:.2})",
            bot.label, target.0, target.1, cur.0, cur.1
        ))
    }
}

#[derive(Clone, Copy, Debug)]
enum Mode {
    Walk,
    Run,
    RunBurst,
}

/// Clear approach directions: start outside every shape, and the straight
/// line to the target surface not crossing another shape.
fn approach_dirs(zone: &Zone, c: &Col, from: (f64, f64)) -> Vec<(f64, f64)> {
    let base = (from.1 - c.z).atan2(from.0 - c.x);
    let n = 24;
    let mut cands = Vec::new();
    for k in 0..n {
        let a = base + 2.0 * PI * k as f64 / n as f64;
        let (ux, uz) = (a.cos(), a.sin());
        let ext = c.extent(ux, uz);
        let d = ext + 0.8;
        let s = (c.x + ux * d, c.z + uz * d);
        if s.0.abs() > 96.5 || s.1.abs() > 96.5 {
            continue;
        }
        let y = zone.height(s.0, s.1);
        if !c.in_band(y) {
            continue;
        }
        if zone
            .cols
            .iter()
            .any(|o| o.in_band(y) && o.gap(s.0, s.1, RADIUS) < 0.15)
        {
            continue;
        }
        let mut blocked = false;
        let steps = 16;
        for i in 0..=steps {
            let t = i as f64 / steps as f64 * (1.0 - ext / d);
            let p = (s.0 + (c.x - s.0) * t, s.1 + (c.z - s.1) * t);
            let py = zone.height(p.0, p.1);
            if zone
                .cols
                .iter()
                .any(|o| o.id != c.id && o.in_band(py) && o.gap(p.0, p.1, RADIUS) < 0.05)
            {
                blocked = true;
                break;
            }
        }
        if !blocked {
            cands.push(a);
        }
    }
    let mut out: Vec<f64> = Vec::new();
    for sep in [PI / 2.5, PI / 3.5, PI / 6.0, 0.01] {
        out.clear();
        for &a in &cands {
            let ok = out.iter().all(|&b| {
                let mut dd = (a - b).abs() % (2.0 * PI);
                if dd > PI {
                    dd = 2.0 * PI - dd;
                }
                dd >= sep
            });
            if ok {
                out.push(a);
            }
        }
        if out.len() >= 4 {
            break;
        }
    }
    out.into_iter()
        .map(|a| {
            let (ux, uz) = (a.cos(), a.sin());
            let d = c.extent(ux, uz) + 0.8;
            (c.x + ux * d, c.z + uz * d)
        })
        .collect()
}

async fn approach(
    bot: &mut Bot,
    zone: &std::sync::Arc<Zone>,
    c: &Col,
    start: (f64, f64),
    mode: Mode,
) -> Result<(), String> {
    travel(bot, zone, start, 0.25).await?;
    let s0 = xz(bot.me.pos);
    let (dx, dz) = (c.x - s0.0, c.z - s0.1);
    let d0 = dx.hypot(dz);
    if d0 < 1e-6 {
        return Ok(());
    }
    let (ux, uz) = (dx / d0, dz / d0);
    let yaw = yaw_to(s0, (c.x, c.z));
    let (run, burst, step_len) = match mode {
        Mode::Walk => (false, 1, WALK_STEP),
        Mode::Run => (true, 1, RUN_STEP),
        Mode::RunBurst => (true, 3, RUN_STEP * 3.0),
    };
    let far = d0 + c.extent(ux, uz) + 0.3;
    let ticks = ((far / step_len).ceil() as usize + 1).min(60);
    let mut stalled = 0;
    let mut last = s0;
    let fights_at_start = bot.fights;
    for _ in 0..ticks {
        let seen = bot.step(yaw, run, burst, zone).await?;
        let now = xz(bot.me.pos);
        // Stop pushing once we are pressed against the shape and no longer advance.
        let advanced = (now.0 - last.0) * ux + (now.1 - last.1) * uz;
        last = now;
        let near = dist(now, (c.x, c.z)) <= c.extent(ux, uz) + 0.6;
        if bot.me.dead {
            return Err(format!("{}: player died during approach", bot.label));
        }
        for me in seen {
            if bot.fought || bot.fights != fights_at_start {
                // Combat movement is not an approach; inside checks still ran.
                continue;
            }
            let p = xz(me.pos);
            let proj = (p.0 - c.x) * ux + (p.1 - c.z) * uz;
            let lat = ((p.0 - c.x) * -uz + (p.1 - c.z) * ux).abs();
            if c.in_band(me.pos.y as f64)
                && proj > c.extent(ux, uz) - TOLERANCE
                && lat < c.lateral_extent(ux, uz) * 0.8
                && c.on_far_side(s0, p)
            {
                let msg = format!(
                    "{}: zone {} passed through '{}' ({mode:?}) from ({:.3}, {:.3}) to ({:.3}, {:.3})",
                    bot.label, zone.id, c.id, s0.0, s0.1, p.0, p.1
                );
                if !bot.violations.contains(&msg) {
                    bot.violations.push(msg);
                }
            }
        }
        if advanced < 0.02 && near {
            stalled += 1;
            if stalled >= 2 {
                break;
            }
        } else {
            stalled = 0;
        }
    }
    Ok(())
}

/// Use the Zone 1 -> Kingsmarket portal and wait for the transfer to Zone 3.
async fn transfer_to_zone_3(bot: &mut Bot) -> Result<(), String> {
    bot.client.use_portal(PORTAL_Z1_TO_Z3).await?;
    let mut last_error: Option<String> = None;
    let res = bot
        .client
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::ZoneTransfer { to_zone_id, .. } if to_zone_id == ZONE_3_ID => {
                Some(Ok::<(), String>(()))
            }
            ServerMessage::Error { code, message, .. } => {
                last_error = Some(format!("{code}: {message}"));
                None
            }
            _ => None,
        })
        .await;
    res.map(|_| ()).map_err(|e| {
        format!(
            "{}: ZoneTransfer to zone {ZONE_3_ID} failed: {e} (last error: {last_error:?})",
            bot.label
        )
    })
}

struct ClusterReport {
    label: String,
    total: usize,
    approached: usize,
    checks: usize,
    violations: Vec<String>,
    skipped: Vec<String>,
    travel_failures: Vec<String>,
}

async fn run_cluster(
    addr: String,
    zone_id: u32,
    cluster: Vec<usize>,
    worker: usize,
    zones: Zones,
) -> Result<ClusterReport, String> {
    let zone = zones.get(zone_id);
    let name = format!("M191C{zone_id}x{worker}n{}", unique_suffix());
    let (mut client, info) = HeadlessClient::connect_and_login(&addr, &name).await?;
    // Keep the connection alive through long synchronous path planning, which
    // can otherwise exceed the server's idle timeout near the long city walls.
    client.start_keepalive()?;
    let mut bot = Bot {
        client,
        id: info.entity_id,
        me: Me {
            pos: info.position,
            dead: false,
        },
        label: format!("z{zone_id}c{worker}"),
        violations: Vec::new(),
        checks: 0,
        approached: BTreeSet::new(),
        skipped: Vec::new(),
        hostile: BTreeSet::new(),
        bosses: BTreeSet::new(),
        ravager_home_warned: false,
        ents: Vec::new(),
        hp: 100,
        fights: 0,
        fought: false,
        timing_label: String::new(),
        reply: BTreeMap::new(),
    };
    let started_at = Instant::now();
    if zone_id == ZONE_2_ID {
        let z1 = zones.get(1);
        let _ = travel(&mut bot, &z1, (12.0, 0.0), 1.0).await;
        let mut nonce = 0u64;
        m18_transfer_zone(&mut bot.client, bot.id, ZONE_2_ID, &mut [], &mut nonce).await?;
    } else if zone_id == ZONE_3_ID {
        // Walk to the Zone 1 -> Kingsmarket portal on the Zone 1 plan, then use it.
        let z1 = zones.get(1);
        travel(&mut bot, &z1, ZONE_1_TO_Z3_PORTAL, 3.0)
            .await
            .map_err(|e| format!("{}: walking to {PORTAL_Z1_TO_Z3}: {e}", bot.label))?;
        transfer_to_zone_3(&mut bot).await?;
    }
    bot.refresh(&zone).await?;

    let mut todo = cluster.clone();
    let mut order = Vec::new();
    let mut cur = xz(bot.me.pos);
    while !todo.is_empty() {
        let k = (0..todo.len())
            .min_by(|&a, &b| {
                let da = dist((zone.cols[todo[a]].x, zone.cols[todo[a]].z), cur);
                let db = dist((zone.cols[todo[b]].x, zone.cols[todo[b]].z), cur);
                da.partial_cmp(&db).unwrap()
            })
            .unwrap();
        let i = todo.remove(k);
        cur = (zone.cols[i].x, zone.cols[i].z);
        order.push(i);
    }

    let mut travel_failures = Vec::new();
    for i in order {
        let c = zone.cols[i].clone();
        bot.timing_label = c.id.clone();
        bot.client.set_gap_label(&c.id);
        if std::env::var("QA_COLLISION_TRACE").is_ok() {
            eprintln!(
                "{} collider {} at ({:.2}, {:.2}) from ({:.2}, {:.2}) t={:.1?}",
                bot.label,
                c.id,
                c.x,
                c.z,
                bot.me.pos.x,
                bot.me.pos.z,
                started_at.elapsed()
            );
        }
        let from = xz(bot.me.pos);
        let dirs_zone = std::sync::Arc::clone(&zone);
        let dirs_col = c.clone();
        let dirs = tokio::task::spawn_blocking(move || approach_dirs(&dirs_zone, &dirs_col, from))
            .await
            .map_err(|e| format!("{}: approach planning task failed: {e}", bot.label))?;
        let mut done_dirs = 0;
        for (k, &start) in dirs.iter().enumerate().take(6) {
            let mut ok = true;
            for mode in [Mode::Walk, Mode::Run, Mode::RunBurst] {
                if let Err(e) = approach(&mut bot, &zone, &c, start, mode).await {
                    travel_failures.push(format!("{} dir {k} {mode:?}: {e}", c.id));
                    ok = false;
                    if bot.me.dead {
                        break;
                    }
                }
            }
            if ok {
                done_dirs += 1;
            }
            if done_dirs >= 4 && k >= 3 {
                break;
            }
        }
        if done_dirs >= 4 {
            bot.approached.insert(c.id.clone());
        } else {
            bot.skipped.push(format!(
                "{}: completed {done_dirs} of {} candidate directions",
                c.id,
                dirs.len()
            ));
        }
    }
    let (gaps, pings) = bot.client.gap_report();
    let gaps: BTreeMap<String, (f64, u64)> =
        gaps.into_iter().map(|(l, g, p)| (l, (g, p))).collect();
    let mut labels: BTreeSet<String> = gaps.keys().cloned().collect();
    labels.extend(bot.reply.keys().cloned());
    let (mut worst_gap, mut worst_reply) = ((0.0, String::new()), (0.0, String::new()));
    for l in labels.iter().filter(|l| !l.is_empty()) {
        let (gap, kp) = gaps.get(l).copied().unwrap_or((0.0, 0));
        let (n, mx, sum) = bot.reply.get(l).copied().unwrap_or((0, 0.0, 0.0));
        let mean = if n > 0 { sum / n as f64 } else { 0.0 };
        println!(
            "    timing {}: collider {l}: max send gap {gap:.3}s ({kp} keepalive pings), reply latency max {mx:.1} ms mean {mean:.1} ms over {n} probe moves",
            bot.label
        );
        if gap > worst_gap.0 {
            worst_gap = (gap, l.clone());
        }
        if mx > worst_reply.0 {
            worst_reply = (mx, l.clone());
        }
    }
    println!(
        "    timing {}: max send gap {:.3}s ({}), max reply latency {:.1} ms ({}), {pings} keepalive pings",
        bot.label, worst_gap.0, worst_gap.1, worst_reply.0, worst_reply.1
    );
    Ok(ClusterReport {
        label: bot.label,
        total: cluster.len(),
        approached: bot.approached.len(),
        checks: bot.checks,
        violations: bot.violations,
        skipped: bot.skipped,
        travel_failures,
    })
}

fn split(zone: &Zone, k: usize) -> Vec<Vec<usize>> {
    let mut idx: Vec<usize> = (0..zone.cols.len()).collect();
    idx.sort_by(|&a, &b| {
        let aa = zone.cols[a].z.atan2(zone.cols[a].x);
        let bb = zone.cols[b].z.atan2(zone.cols[b].x);
        aa.partial_cmp(&bb).unwrap()
    });
    let n = idx.len();
    let mut out = vec![Vec::new(); k];
    for (m, i) in idx.into_iter().enumerate() {
        out[(m * k / n).min(k - 1)].push(i);
    }
    out
}

/// Collision grids, built once per zone and shared by every client. Building
/// them before any client logs in keeps connected clients from stalling and
/// hitting the server's idle timeout.
#[derive(Clone)]
struct Zones([std::sync::Arc<Zone>; 3]);

impl Zones {
    fn get(&self, id: u32) -> std::sync::Arc<Zone> {
        match id {
            1 => self.0[0].clone(),
            2 => self.0[1].clone(),
            3 => self.0[2].clone(),
            _ => panic!("unknown zone id {id}: no collision grid (known zones: 1, 2, 3)"),
        }
    }
}

/// Run synchronous pathfinding without blocking other clients' async tasks.
fn blocking<T>(f: impl FnOnce() -> T) -> T {
    match tokio::runtime::Handle::try_current() {
        Ok(h) if h.runtime_flavor() == tokio::runtime::RuntimeFlavor::MultiThread => {
            tokio::task::block_in_place(f)
        }
        _ => f(),
    }
}

pub async fn m19_1_collision(addr: &str) -> Result<(), String> {
    let started = Instant::now();
    let zones = Zones(blocking(|| -> Result<_, String> {
        Ok([
            std::sync::Arc::new(Zone::load(1)?),
            std::sync::Arc::new(Zone::load(2)?),
            std::sync::Arc::new(Zone::load(3)?),
        ])
    })?);
    let mut tasks = Vec::new();
    for zone_id in [1u32, 2u32, ZONE_3_ID] {
        let zone = zones.get(zone_id);
        for (w, cluster) in split(&zone, CLIENTS_PER_ZONE).into_iter().enumerate() {
            if cluster.is_empty() {
                continue;
            }
            let addr = addr.to_string();
            tasks.push(tokio::spawn(run_cluster(
                addr,
                zone_id,
                cluster,
                w,
                zones.clone(),
            )));
            tokio::time::sleep(Duration::from_millis(200)).await;
        }
    }
    let mut problems = Vec::new();
    for t in tasks {
        match t.await {
            Ok(Ok(r)) => {
                println!(
                    "    {}: {}/{} colliders approached from >=4 directions, {} positions checked",
                    r.label, r.approached, r.total, r.checks
                );
                problems.extend(r.violations);
                for s in r.skipped {
                    problems.push(format!("{}: incomplete: {s}", r.label));
                }
                for s in r.travel_failures {
                    problems.push(format!("{}: travel: {s}", r.label));
                }
            }
            Ok(Err(e)) => problems.push(e),
            Err(e) => problems.push(format!("task panicked: {e}")),
        }
    }
    println!("    collision suite took {:.1?}", started.elapsed());
    if problems.is_empty() {
        Ok(())
    } else {
        let n = problems.len();
        problems.truncate(400);
        Err(format!("{n} problems:\n{}", problems.join("\n")))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::Arc;

    fn zones() -> Zones {
        let zone = |id: u32| {
            Arc::new(Zone {
                id,
                cols: Vec::new(),
                terrain: HeightmapTerrain::zone_1(),
                grid: Vec::new(),
                ravager_home: std::sync::OnceLock::new(),
            })
        };
        Zones([zone(1), zone(2), zone(3)])
    }

    #[test]
    fn zones_get_returns_the_requested_zone() {
        let zones = zones();
        for id in 1..=3 {
            let zone = zones.get(id);
            assert_eq!(zone.id, id);
            assert!(Arc::ptr_eq(&zone, &zones.0[(id - 1) as usize]));
        }
    }

    #[test]
    #[should_panic(expected = "unknown zone id 4: no collision grid (known zones: 1, 2, 3)")]
    fn unknown_zone_id_panics() {
        let _ = zones().get(4);
    }

    #[test]
    fn unknown_zone_ids_do_not_fall_back_to_zone_1() {
        let zones = zones();
        for id in [0, 4, u32::MAX] {
            let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| zones.get(id)));
            let payload = match result {
                Ok(zone) => panic!("unknown zone {id} returned zone {}", zone.id),
                Err(payload) => payload,
            };
            let message = payload
                .downcast_ref::<String>()
                .expect("panic message should be a String");
            assert_eq!(
                message,
                &format!("unknown zone id {id}: no collision grid (known zones: 1, 2, 3)")
            );
            let err = Zone::load(id).err().expect("unknown zone must not load");
            assert_eq!(
                err,
                format!("unknown zone id {id}: no collision data (known zones: 1, 2, 3)")
            );
        }
    }

    #[test]
    fn ravager_kiting_steers_back_toward_home() {
        let zone = Zone {
            id: ZONE_2_ID,
            cols: Vec::new(),
            terrain: HeightmapTerrain::zone_1(),
            grid: Vec::new(),
            ravager_home: std::sync::OnceLock::new(),
        };
        assert_eq!(zone.ravager_home(), (RAVAGER_HOME_FALLBACK, true));

        // Use a spawn different from the fallback to verify the observed position is used.
        let home = (30.0, -20.0);
        let at = |x: f64, z: f64| Vec3 {
            x: x as f32,
            y: 0.0,
            z: z as f32,
        };
        zone.observe_ravager_home(RAVAGER_ENTITY_ID + 1, at(0.0, 0.0), true);
        zone.observe_ravager_home(RAVAGER_ENTITY_ID, at(5.0, 5.0), false);
        assert_eq!(zone.ravager_home(), (RAVAGER_HOME_FALLBACK, true));

        let mut snapshot = crate::protocol::EntitySnapshot {
            entity_id: RAVAGER_ENTITY_ID,
            position: at(5.0, 5.0),
            yaw: 0.0,
            speed: 7.0,
            hp: 290,
            max_hp: 290,
            resource: 0,
            max_resource: 0,
            state: "alive".into(),
            target_id: None,
            effects: Vec::new(),
            posture: String::new(),
            guild_name: None,
        };
        // A full-health Ravager walking home after a leash reset is not idle.
        zone.observe_ravager_snapshot(&snapshot);
        assert_eq!(zone.ravager_home(), (RAVAGER_HOME_FALLBACK, true));

        snapshot.speed = 0.0;
        snapshot.target_id = Some(1);
        zone.observe_ravager_snapshot(&snapshot);
        assert_eq!(zone.ravager_home(), (RAVAGER_HOME_FALLBACK, true));

        snapshot.target_id = None;
        snapshot.position = at(home.0, home.1);
        zone.observe_ravager_snapshot(&snapshot);
        assert_eq!(zone.ravager_home(), (home, false));
        // Later observations must not move the recorded home.
        zone.observe_ravager_home(RAVAGER_ENTITY_ID, at(0.0, -58.0), true);
        assert_eq!(zone.ravager_home(), (home, false));

        let (home, _) = zone.ravager_home();
        let center = (home.0 + 1.0, home.1 + 1.0);
        assert_eq!(
            ravager_kite_direction(&zone, home, center, (1.0, 0.0)),
            (1.0, 0.0)
        );

        // Direct retreat away from the Ravager, including straight outward.
        for offset in [(10.0, -6.0), (-12.0, -10.0), (0.0, 14.0), (18.0, 0.0)] {
            let me = (home.0 + offset.0, home.1 + offset.1);
            let r = dist(me, home);
            let outward = ((me.0 - home.0) / r, (me.1 - home.1) / r);
            for preferred in [outward, (-outward.1, outward.0)] {
                let dir = ravager_kite_direction(&zone, home, me, preferred);
                let len = dir.0.hypot(dir.1);
                assert!(len > 0.25);
                let end = (me.0 + dir.0 / len * 1.4, me.1 + dir.1 / len * 1.4);
                let original_end = (me.0 + preferred.0 * 1.4, me.1 + preferred.1 * 1.4);
                assert!(dist(end, home) < dist(original_end, home));
            }
        }
    }
}

#[path = "kingsmarket_reach.rs"]
pub mod kingsmarket_reach;
