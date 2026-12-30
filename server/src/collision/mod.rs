//! Static prop collision (ADR-0022, Milestone 19.1).
//!
//! Ground-plane circles and oriented boxes with a vertical band, loaded from
//! the `colliders` array of `protocol/terrain/zone_<n>.json`. The normative
//! rules live in `protocol/collision.md`; `protocol/terrain/collision_golden.json`
//! pins the expected results for the server and the client.

#[cfg(test)]
mod tests;

use crate::protocol::{PLAYER_COLLISION_HEIGHT, PLAYER_COLLISION_RADIUS};
use serde::Deserialize;
use std::collections::HashSet;

/// Supported `colliders_version`.
pub const COLLIDERS_VERSION: u32 = 1;
/// Longest substep (meters) resolved in one go.
pub const MAX_SUBSTEP: f64 = 0.25;
/// Maximum sweep-and-slide iterations per substep.
pub const MAX_SLIDE_ITERATIONS: usize = 3;
/// Uniform grid cell size (meters).
pub const GRID_CELL: f64 = 4.0;
/// A mover within this distance of a surface counts as touching it.
pub const CONTACT_EPS: f64 = 1e-4;
/// Penetration deeper than this triggers push-out.
pub const PUSH_OUT_EPS: f64 = 1e-3;
const MAX_PUSH_OUT_PASSES: usize = 4;
const MAX_SUBSTEPS: f64 = 4096.0;
const MAX_CANDIDATES: usize = 64;

const ZONE_1_JSON: &str = include_str!("../../../protocol/terrain/zone_1.json");
const ZONE_2_JSON: &str = include_str!("../../../protocol/terrain/zone_2.json");
const ZONE_3_JSON: &str = include_str!("../../../protocol/terrain/zone_3.json");

/// One entry of the `colliders` array as stored in JSON.
#[derive(Debug, Clone, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct ColliderDef {
    pub id: String,
    #[serde(rename = "type")]
    pub kind: String,
    pub x: f64,
    pub z: f64,
    pub r: Option<f64>,
    pub half_w: Option<f64>,
    pub half_d: Option<f64>,
    pub yaw_deg: Option<f64>,
    pub y_min: f64,
    pub y_max: f64,
    pub world_object_id: Option<u64>,
    pub source: Option<String>,
    /// Required on every collider in zone files. Synthetic movement-only tests may omit it.
    #[serde(default)]
    pub blocks_los: Option<bool>,
}

#[derive(Deserialize)]
struct ZoneColliders {
    colliders_version: Option<u32>,
    colliders: Option<Vec<ColliderDef>>,
    #[serde(default)]
    corridor_cleared_props: Vec<String>,
}

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Shape {
    Circle {
        r: f64,
    },
    Obb {
        half_w: f64,
        half_d: f64,
        cos: f64,
        sin: f64,
    },
}

#[derive(Debug, Clone)]
pub struct Collider {
    pub id: String,
    pub x: f64,
    pub z: f64,
    pub yaw: f64,
    pub shape: Shape,
    pub y_min: f64,
    pub y_max: f64,
    pub world_object_id: Option<u64>,
    pub source: Option<String>,
    pub blocks_los: bool,
    active: bool,
    min: (f64, f64),
    max: (f64, f64),
}

type V2 = (f64, f64);

#[inline]
fn dot(a: V2, b: V2) -> f64 {
    a.0 * b.0 + a.1 * b.1
}
#[inline]
fn len(a: V2) -> f64 {
    dot(a, a).sqrt()
}
#[inline]
fn add(a: V2, b: V2, k: f64) -> V2 {
    (a.0 + b.0 * k, a.1 + b.1 * k)
}

/// Entry fraction of the ray `p + t*d` into the circle at `c` with radius `r`.
fn ray_circle(p: V2, d: V2, c: V2, r: f64) -> Option<f64> {
    let m = (p.0 - c.0, p.1 - c.1);
    let b = dot(m, d);
    if b >= 0.0 {
        return None;
    }
    let a = dot(d, d);
    let k = dot(m, m) - r * r;
    let disc = b * b - a * k;
    if disc <= 0.0 {
        return None;
    }
    let t = ((-b - disc.sqrt()) / a).max(0.0);
    (t < 1.0).then_some(t)
}

fn positive(id: &str, name: &str, v: Option<f64>) -> Result<f64, String> {
    match v {
        Some(v) if v.is_finite() && v > 0.0 => Ok(v),
        Some(v) => Err(format!("collider '{id}': {name} must be > 0, got {v}")),
        None => Err(format!("collider '{id}': missing {name}")),
    }
}

impl Collider {
    pub fn from_def(def: &ColliderDef) -> Result<Self, String> {
        let id = def.id.as_str();
        if id.is_empty() {
            return Err("collider with empty id".into());
        }
        if ![def.x, def.z, def.y_min, def.y_max]
            .iter()
            .all(|v| v.is_finite())
        {
            return Err(format!("collider '{id}': non-finite value"));
        }
        if def.y_min >= def.y_max {
            return Err(format!("collider '{id}': y_min must be < y_max"));
        }
        let (shape, yaw, ex, ez) = match def.kind.as_str() {
            "circle" => {
                if def.half_w.is_some() || def.half_d.is_some() || def.yaw_deg.is_some() {
                    return Err(format!("collider '{id}': circle takes only r"));
                }
                let r = positive(id, "r", def.r)?;
                (Shape::Circle { r }, 0.0, r, r)
            }
            "obb" => {
                if def.r.is_some() {
                    return Err(format!("collider '{id}': obb does not take r"));
                }
                let half_w = positive(id, "half_w", def.half_w)?;
                let half_d = positive(id, "half_d", def.half_d)?;
                let deg = def
                    .yaw_deg
                    .filter(|v| v.is_finite())
                    .ok_or_else(|| format!("collider '{id}': missing yaw_deg"))?;
                let yaw = deg.to_radians();
                let (sin, cos) = yaw.sin_cos();
                let ex = cos.abs() * half_w + sin.abs() * half_d;
                let ez = sin.abs() * half_w + cos.abs() * half_d;
                (
                    Shape::Obb {
                        half_w,
                        half_d,
                        cos,
                        sin,
                    },
                    yaw,
                    ex,
                    ez,
                )
            }
            other => return Err(format!("collider '{id}': unknown type '{other}'")),
        };
        Ok(Self {
            id: def.id.clone(),
            x: def.x,
            z: def.z,
            yaw,
            shape,
            y_min: def.y_min,
            y_max: def.y_max,
            world_object_id: def.world_object_id,
            source: def.source.clone(),
            blocks_los: def.blocks_los.unwrap_or(false),
            active: true,
            min: (def.x - ex, def.z - ez),
            max: (def.x + ex, def.z + ez),
        })
    }

    pub fn is_active(&self) -> bool {
        self.active
    }

    /// Strict overlap of the mover's body `[y, y + height]` with the band.
    #[inline]
    pub fn overlaps_band(&self, y: f64, height: f64) -> bool {
        y < self.y_max && y + height > self.y_min
    }

    /// Band test for one sub-step (#211): the collider blocks when the body
    /// overlaps its band at the sub-step's starting feet height `y0` or at
    /// the ground height `y1` of its intended destination.
    #[inline]
    pub fn blocks_in_substep(&self, y0: f64, y1: f64, height: f64) -> bool {
        self.overlaps_band(y0, height) || self.overlaps_band(y1, height)
    }

    #[inline]
    fn to_local(v: V2, cos: f64, sin: f64) -> V2 {
        (v.0 * cos - v.1 * sin, v.0 * sin + v.1 * cos)
    }

    #[inline]
    fn to_world(v: V2, cos: f64, sin: f64) -> V2 {
        (v.0 * cos + v.1 * sin, -v.0 * sin + v.1 * cos)
    }

    /// Signed gap between a mover of radius `r` at `p` and this shape
    /// (negative when overlapping), with the outward normal.
    pub fn gap(&self, p: V2, r: f64) -> (f64, V2) {
        let rel = (p.0 - self.x, p.1 - self.z);
        match self.shape {
            Shape::Circle { r: cr } => {
                let d = len(rel);
                let n = if d > 1e-9 {
                    (rel.0 / d, rel.1 / d)
                } else {
                    (0.0, -1.0)
                };
                (d - cr - r, n)
            }
            Shape::Obb {
                half_w,
                half_d,
                cos,
                sin,
            } => {
                let l = Self::to_local(rel, cos, sin);
                let q = (
                    l.0 - l.0.clamp(-half_w, half_w),
                    l.1 - l.1.clamp(-half_d, half_d),
                );
                let d = len(q);
                let (gap, n) = if d > 1e-12 {
                    (d - r, (q.0 / d, q.1 / d))
                } else {
                    // Inside the box: nearest face; ties prefer the front (-Z).
                    let faces = [
                        (half_d + l.1, (0.0, -1.0)),
                        (half_d - l.1, (0.0, 1.0)),
                        (half_w + l.0, (-1.0, 0.0)),
                        (half_w - l.0, (1.0, 0.0)),
                    ];
                    let mut best = faces[0];
                    for f in &faces[1..] {
                        if f.0 < best.0 - 1e-9 {
                            best = *f;
                        }
                    }
                    (-best.0 - r, best.1)
                };
                (gap, Self::to_world(n, cos, sin))
            }
        }
    }

    /// Horizontal segment a-b crosses a collider marked blocks_los where it
    /// overlaps the standing bodies.
    fn blocks_line_of_sight(&self, a: [f64; 3], b: [f64; 3]) -> bool {
        if !self.blocks_los {
            return false;
        }
        let mut t0 = 0.0_f64;
        let mut t1 = 1.0_f64;
        let d = (b[0] - a[0], b[2] - a[2]);
        match self.shape {
            Shape::Circle { r } => {
                let m = (a[0] - self.x, a[2] - self.z);
                let aa = dot(d, d);
                if aa <= 1e-18 {
                    if dot(m, m) >= r * r {
                        return false;
                    }
                } else {
                    let bb = dot(m, d);
                    let cc = dot(m, m) - r * r;
                    let disc = bb * bb - aa * cc;
                    if disc <= 0.0 {
                        return false;
                    }
                    let s = disc.sqrt();
                    t0 = t0.max((-bb - s) / aa);
                    t1 = t1.min((-bb + s) / aa);
                    if t0 >= t1 {
                        return false;
                    }
                }
            }
            Shape::Obb {
                half_w,
                half_d,
                cos,
                sin,
            } => {
                let p = Self::to_local((a[0] - self.x, a[2] - self.z), cos, sin);
                let ld = Self::to_local(d, cos, sin);
                for (start, delta, half) in [(p.0, ld.0, half_w), (p.1, ld.1, half_d)] {
                    if delta.abs() <= 1e-18 {
                        if start.abs() >= half {
                            return false;
                        }
                    } else {
                        let u = (-half - start) / delta;
                        let v = (half - start) / delta;
                        t0 = t0.max(u.min(v));
                        t1 = t1.min(u.max(v));
                        if t0 >= t1 {
                            return false;
                        }
                    }
                }
            }
        }
        // Keep only the part where the collider overlaps the standing bodies.
        let dy = b[1] - a[1];
        let upper = self.y_max;
        let lower = self.y_min - PLAYER_COLLISION_HEIGHT;
        if dy.abs() <= 1e-18 {
            return a[1] < upper && a[1] > lower;
        }
        for (limit, keep_below) in [(upper, true), (lower, false)] {
            let t = (limit - a[1]) / dy;
            if (dy > 0.0) == keep_below {
                t1 = t1.min(t);
            } else {
                t0 = t0.max(t);
            }
        }
        t0 < t1
    }

    /// First contact of a mover sweeping from `p` along `d`: fraction in
    /// `[0, 1)` and the outward normal there.
    pub fn sweep(&self, p: V2, d: V2, r: f64) -> Option<(f64, V2)> {
        let (gap, n) = self.gap(p, r);
        if gap <= CONTACT_EPS {
            return (dot(d, n) < -1e-9).then_some((0.0, n));
        }
        let t = match self.shape {
            Shape::Circle { r: cr } => ray_circle(p, d, (self.x, self.z), cr + r)?,
            Shape::Obb {
                half_w,
                half_d,
                cos,
                sin,
            } => {
                let lp = Self::to_local((p.0 - self.x, p.1 - self.z), cos, sin);
                let ld = Self::to_local(d, cos, sin);
                let mut best = 1.0f64;
                // Faces.
                for s in [-1.0, 1.0] {
                    if ld.0 * s < 0.0 {
                        let t = (s * (half_w + r) - lp.0) / ld.0;
                        if (0.0..best).contains(&t) && (lp.1 + ld.1 * t).abs() <= half_d {
                            best = t;
                        }
                    }
                    if ld.1 * s < 0.0 {
                        let t = (s * (half_d + r) - lp.1) / ld.1;
                        if (0.0..best).contains(&t) && (lp.0 + ld.0 * t).abs() <= half_w {
                            best = t;
                        }
                    }
                }
                // Rounded corners.
                for sx in [-1.0, 1.0] {
                    for sz in [-1.0, 1.0] {
                        if let Some(t) = ray_circle(lp, ld, (sx * half_w, sz * half_d), r) {
                            best = best.min(t);
                        }
                    }
                }
                if best >= 1.0 {
                    return None;
                }
                best
            }
        };
        Some((t, self.gap(add(p, d, t), r).1))
    }
}

/// Fixed-size candidate list; falls back to every collider on overflow.
struct Candidates {
    buf: [u32; MAX_CANDIDATES],
    count: usize,
    all: bool,
}

impl Candidates {
    #[inline]
    fn get(&self, i: usize) -> usize {
        if self.all {
            i
        } else {
            self.buf[i] as usize
        }
    }
}

/// All colliders of one zone, bucketed in a uniform grid.
#[derive(Debug, Clone, Default)]
pub struct CollisionWorld {
    colliders: Vec<Collider>,
    origin: V2,
    cols: usize,
    rows: usize,
    cell_start: Vec<u32>,
    cell_items: Vec<u32>,
}

/// Mover body used for resolution.
#[derive(Debug, Clone, Copy)]
pub struct Body {
    pub radius: f64,
    pub height: f64,
}

impl Body {
    pub const PLAYER: Body = Body {
        radius: PLAYER_COLLISION_RADIUS,
        height: PLAYER_COLLISION_HEIGHT,
    };
    pub const NPC: Body = Body {
        radius: crate::protocol::NPC_COLLISION_RADIUS,
        height: PLAYER_COLLISION_HEIGHT,
    };
}

impl CollisionWorld {
    /// Parses the collider section of a zone file. A file without
    /// `colliders` yields an empty world.
    pub fn from_zone_json(json: &str) -> Result<Self, String> {
        let parsed: ZoneColliders =
            serde_json::from_str(json).map_err(|e| format!("invalid colliders: {e}"))?;
        match (parsed.colliders_version, parsed.colliders) {
            (None, None) if !parsed.corridor_cleared_props.is_empty() => {
                Err("corridor_cleared_props requires colliders".into())
            }
            (None, None) => Ok(Self::default()),
            (Some(COLLIDERS_VERSION), Some(mut defs)) => {
                // ADR-0023 section 8.2: drop exactly the props listed as cleared.
                let mut cleared = HashSet::new();
                for id in &parsed.corridor_cleared_props {
                    if !defs.iter().any(|d| &d.id == id) {
                        return Err(format!(
                            "corridor_cleared_props names unknown collider '{id}'"
                        ));
                    }
                    cleared.insert(id.as_str());
                }
                defs.retain(|d| !cleared.contains(d.id.as_str()));
                Self::from_defs(&defs)
            }
            (Some(v), _) if v != COLLIDERS_VERSION => {
                Err(format!("unsupported colliders_version {v}"))
            }
            _ => Err("colliders_version and colliders must appear together".into()),
        }
    }

    /// Loads the embedded colliders for a zone (empty for unknown zones).
    pub fn for_zone(zone_id: u32) -> Result<Self, String> {
        let embedded = match zone_id {
            1 => Some(ZONE_1_JSON),
            2 => Some(ZONE_2_JSON),
            3 => Some(ZONE_3_JSON),
            _ => None,
        };
        match embedded {
            Some(json) => Self::from_embedded_json(json),
            None => Ok(Self::default()),
        }
        .map_err(|e| format!("zone {zone_id}: {e}"))
    }

    fn from_embedded_json(json: &str) -> Result<Self, String> {
        let parsed: ZoneColliders =
            serde_json::from_str(json).map_err(|e| format!("invalid colliders: {e}"))?;
        if let Some(defs) = &parsed.colliders {
            if let Some(c) = defs.iter().find(|c| c.blocks_los.is_none()) {
                return Err(format!("collider '{}': blocks_los must be a boolean", c.id));
            }
        }
        Self::from_zone_json(json)
    }

    pub fn from_defs(defs: &[ColliderDef]) -> Result<Self, String> {
        let mut ids = HashSet::new();
        let mut colliders = Vec::with_capacity(defs.len());
        for def in defs {
            if !ids.insert(def.id.as_str()) {
                return Err(format!("duplicate collider id '{}'", def.id));
            }
            colliders.push(Collider::from_def(def)?);
        }
        let mut world = Self {
            colliders,
            ..Self::default()
        };
        world.build_grid();
        Ok(world)
    }

    fn build_grid(&mut self) {
        if self.colliders.is_empty() {
            return;
        }
        let mut lo = (f64::MAX, f64::MAX);
        let mut hi = (f64::MIN, f64::MIN);
        for c in &self.colliders {
            lo = (lo.0.min(c.min.0), lo.1.min(c.min.1));
            hi = (hi.0.max(c.max.0), hi.1.max(c.max.1));
        }
        self.origin = lo;
        self.cols = ((hi.0 - lo.0) / GRID_CELL).floor() as usize + 1;
        self.rows = ((hi.1 - lo.1) / GRID_CELL).floor() as usize + 1;
        let mut cells: Vec<Vec<u32>> = vec![Vec::new(); self.cols * self.rows];
        for (i, c) in self.colliders.iter().enumerate() {
            let (x0, x1, z0, z1) = self.cell_range(c.min, c.max);
            for z in z0..=z1 {
                for x in x0..=x1 {
                    cells[z * self.cols + x].push(i as u32);
                }
            }
        }
        self.cell_start.push(0);
        for cell in cells {
            self.cell_items.extend(cell);
            self.cell_start.push(self.cell_items.len() as u32);
        }
    }

    fn cell_range(&self, lo: V2, hi: V2) -> (usize, usize, usize, usize) {
        let idx =
            |v: f64, o: f64, n: usize| (((v - o) / GRID_CELL).floor().max(0.0) as usize).min(n - 1);
        (
            idx(lo.0, self.origin.0, self.cols),
            idx(hi.0, self.origin.0, self.cols),
            idx(lo.1, self.origin.1, self.rows),
            idx(hi.1, self.origin.1, self.rows),
        )
    }

    pub fn colliders(&self) -> &[Collider] {
        &self.colliders
    }

    pub fn is_empty(&self) -> bool {
        self.colliders.is_empty()
    }

    /// Enables or disables every collider linked to `object_id`.
    pub fn set_object_active(&mut self, object_id: u64, active: bool) {
        for c in &mut self.colliders {
            if c.world_object_id == Some(object_id) {
                c.active = active;
            }
        }
    }

    /// Whether a mover at `p` overlaps any collider linked to `object_id`,
    /// active or not.
    pub fn object_occupied(&self, object_id: u64, p: V2, y: f64, body: Body) -> bool {
        self.colliders.iter().any(|c| {
            c.world_object_id == Some(object_id)
                && c.overlaps_band(y, body.height)
                && c.gap(p, body.radius).0 < -PUSH_OUT_EPS
        })
    }

    /// Active colliders whose bounds touch the box. With `destination_y`,
    /// those blocking a sub-step from feet height `y` to that destination
    /// ground height; otherwise those overlapping the band at `y`.
    fn query(
        &self,
        lo: V2,
        hi: V2,
        y: f64,
        destination_y: Option<f64>,
        band: bool,
        body: Body,
    ) -> Candidates {
        let mut out = Candidates {
            buf: [0; MAX_CANDIDATES],
            count: 0,
            all: false,
        };
        if self.colliders.is_empty()
            || hi.0 < self.origin.0
            || hi.1 < self.origin.1
            || lo.0 > self.origin.0 + self.cols as f64 * GRID_CELL
            || lo.1 > self.origin.1 + self.rows as f64 * GRID_CELL
        {
            return out;
        }
        let (x0, x1, z0, z1) = self.cell_range(lo, hi);
        for z in z0..=z1 {
            for x in x0..=x1 {
                let cell = z * self.cols + x;
                let range = self.cell_start[cell] as usize..self.cell_start[cell + 1] as usize;
                for &i in &self.cell_items[range] {
                    let c = &self.colliders[i as usize];
                    if !c.active
                        || (band && !Self::blocks(c, y, destination_y, body))
                        || c.max.0 < lo.0
                        || c.min.0 > hi.0
                        || c.max.1 < lo.1
                        || c.min.1 > hi.1
                        || out.buf[..out.count].contains(&i)
                    {
                        continue;
                    }
                    if out.count == MAX_CANDIDATES {
                        out.all = true;
                        out.count = self.colliders.len();
                        return out;
                    }
                    out.buf[out.count] = i;
                    out.count += 1;
                }
            }
        }
        out.buf[..out.count].sort_unstable();
        out
    }

    #[inline]
    fn blocks(c: &Collider, y: f64, destination_y: Option<f64>, body: Body) -> bool {
        match destination_y {
            Some(y1) => c.blocks_in_substep(y, y1, body.height),
            None => c.overlaps_band(y, body.height),
        }
    }

    #[inline]
    fn usable(&self, cands: &Candidates, k: usize, y: f64, body: Body) -> Option<&Collider> {
        self.usable_in_substep(cands, k, y, None, body)
    }

    #[inline]
    fn usable_in_substep(
        &self,
        cands: &Candidates,
        k: usize,
        y: f64,
        destination_y: Option<f64>,
        body: Body,
    ) -> Option<&Collider> {
        let c = &self.colliders[cands.get(k)];
        (!cands.all || (c.active && Self::blocks(c, y, destination_y, body))).then_some(c)
    }

    fn around(&self, p: V2, reach: f64, y: f64, body: Body) -> Candidates {
        let m = reach + body.radius + 0.01;
        self.query((p.0 - m, p.1 - m), (p.0 + m, p.1 + m), y, None, true, body)
    }

    fn around_in_substep(
        &self,
        p: V2,
        reach: f64,
        y0: f64,
        destination_y: Option<f64>,
        body: Body,
    ) -> Candidates {
        let m = reach + body.radius + 0.01;
        self.query(
            (p.0 - m, p.1 - m),
            (p.0 + m, p.1 + m),
            y0,
            destination_y,
            true,
            body,
        )
    }

    /// First active collider the mover overlaps by more than `PUSH_OUT_EPS`.
    pub fn overlapping(&self, p: V2, y: f64, body: Body) -> Option<&Collider> {
        let cands = self.around(p, 0.0, y, body);
        (0..cands.count)
            .filter_map(|k| self.usable(&cands, k, y, body))
            .find(|c| c.gap(p, body.radius).0 < -PUSH_OUT_EPS)
    }

    /// First collider (active or not) crossed by the straight segment a-b.
    /// The band is tested at both ends and at the closest approach.
    pub fn segment_hit(&self, a: [f64; 3], b: [f64; 3], body: Body) -> Option<&Collider> {
        let pa = (a[0], a[2]);
        let d = (b[0] - a[0], b[2] - a[2]);
        let r = body.radius - PUSH_OUT_EPS;
        self.colliders.iter().find(|c| {
            let t = if c.gap(pa, r).0 <= CONTACT_EPS {
                0.0
            } else if let Some((t, _)) = c.sweep(pa, d, r) {
                t
            } else if c.gap((b[0], b[2]), r).0 < 0.0 {
                1.0
            } else {
                return false;
            };
            let dd = dot(d, d);
            let tc = if dd > 0.0 {
                (dot((c.x - pa.0, c.z - pa.1), d) / dd).clamp(0.0, 1.0)
            } else {
                0.0
            };
            [t, tc]
                .iter()
                .any(|&k| c.overlaps_band(a[1] + (b[1] - a[1]) * k, body.height))
        })
    }

    /// First active collider blocking the line of sight between two interacting
    /// parties. Uses the grid, so the cost is bounded by the nearby colliders.
    /// Only colliders whose blocks_los field is true are considered,
    /// excluding the collider of the object being used.
    pub fn interaction_blocker(
        &self,
        a: [f64; 3],
        b: [f64; 3],
        ignore_object: Option<u64>,
    ) -> Option<&Collider> {
        let cands = self.query(
            (a[0].min(b[0]), a[2].min(b[2])),
            (a[0].max(b[0]), a[2].max(b[2])),
            a[1],
            None,
            false,
            Body::PLAYER,
        );
        (0..cands.count)
            .map(|k| &self.colliders[cands.get(k)])
            .filter(|c| {
                c.active
                    && c.blocks_los
                    && (ignore_object.is_none() || c.world_object_id != ignore_object)
            })
            .find(|c| c.blocks_line_of_sight(a, b))
    }

    /// Moves a mover that starts inside a shape out along the shortest way.
    pub fn push_out(&self, mut p: V2, y: f64, body: Body) -> V2 {
        for _ in 0..MAX_PUSH_OUT_PASSES {
            let cands = self.around(p, 0.0, y, body);
            let mut moved = false;
            for k in 0..cands.count {
                if let Some(c) = self.usable(&cands, k, y, body) {
                    let (gap, n) = c.gap(p, body.radius);
                    if gap < -PUSH_OUT_EPS {
                        p = add(p, n, -gap);
                        moved = true;
                    }
                }
            }
            if !moved {
                break;
            }
        }
        p
    }

    /// Resolves a move from `p` by `d` on flat ground at height `y`.
    /// Returns `p + d` unchanged when nothing is in the way.
    pub fn resolve(&self, p: V2, y: f64, d: V2, body: Body) -> V2 {
        self.resolve_on_ground(p, y, d, body, None)
    }

    /// Resolves a move from `p` by `d` (#211). `ground`, when given, is the
    /// terrain height at a point; `y` is the feet height at the start `p`.
    ///
    /// For each sub-step, a collider blocks when the body overlaps its band
    /// at the sub-step's starting feet height `y0` or at the ground height
    /// `y1` of the sub-step's intended end before sliding. The first sub-step
    /// starts at `y`; each later sub-step starts at the terrain height where
    /// the previous one ended. Without `ground` the height is fixed at `y`,
    /// as before. Mirrors `FCollisionWorld::ResolveOnTerrain` in the client.
    pub fn resolve_on_ground(
        &self,
        p: V2,
        y: f64,
        d: V2,
        body: Body,
        ground: Option<&dyn Fn(f64, f64) -> f64>,
    ) -> V2 {
        let dist = len(d);
        if self.colliders.is_empty() || dist <= 0.0 {
            return add(p, d, 1.0);
        }
        let m = body.radius + 0.01;
        let lo = (p.0.min(p.0 + d.0) - m, p.1.min(p.1 + d.1) - m);
        let hi = (p.0.max(p.0 + d.0) + m, p.1.max(p.1 + d.1) + m);
        // With terrain, a collider clear at the initial height may still
        // block a later sub-step.
        if ground.is_none() && self.query(lo, hi, y, None, true, body).count == 0 {
            return add(p, d, 1.0);
        }

        let steps = (dist / MAX_SUBSTEP - 1e-6).ceil().clamp(1.0, MAX_SUBSTEPS);
        let sub = (d.0 / steps, d.1 / steps);
        let sub_len = dist / steps;
        let mut pos = p;
        let mut touched = false;
        let mut y0 = y;
        for _ in 0..steps as usize {
            // Fix both heights before any push-out. Push-out, cancellation
            // and sliding all use these same heights for this sub-step.
            let destination = add(pos, sub, 1.0);
            let destination_y = ground.map(|g| g(destination.0, destination.1));
            let blocks = |c: &Collider| {
                c.active
                    && (c.overlaps_band(y0, body.height)
                        || destination_y.is_some_and(|y1| c.overlaps_band(y1, body.height)))
            };

            // At most one push per sub-step: the first overlapping collider
            // in file order.
            let mut cancelled = false;
            for (i, collider) in self.colliders.iter().enumerate() {
                if !blocks(collider) {
                    continue;
                }
                let (gap, normal) = collider.gap(pos, body.radius);
                if gap >= -PUSH_OUT_EPS {
                    continue;
                }
                // `gap` gives the shortest horizontal way out of the grown shape.
                let pushed = add(pos, normal, -gap);
                touched = true;
                for (j, other) in self.colliders.iter().enumerate() {
                    if j == i || !blocks(other) {
                        continue;
                    }
                    if other.gap(pushed, body.radius).0 < -PUSH_OUT_EPS {
                        cancelled = true;
                        break;
                    }
                }
                if !cancelled {
                    pos = pushed;
                }
                break;
            }
            if cancelled {
                // Cancel the whole sub-step; the next sub-step starts here again.
                if let Some(g) = ground {
                    y0 = g(pos.0, pos.1);
                }
                continue;
            }
            let cands = self.around_in_substep(pos, sub_len, y0, destination_y, body);
            let mut rem = sub;
            let mut prev: Option<V2> = None;
            for _ in 0..MAX_SLIDE_ITERATIONS {
                if cands.count == 0 {
                    pos = add(pos, rem, 1.0);
                    break;
                }
                let mut hit: Option<(f64, V2, &Collider)> = None;
                for k in 0..cands.count {
                    let Some(c) = self.usable_in_substep(&cands, k, y0, destination_y, body) else {
                        continue;
                    };
                    if let Some((t, n)) = c.sweep(pos, rem, body.radius) {
                        if hit.is_none_or(|(bt, _, _)| t < bt) {
                            hit = Some((t, n, c));
                        }
                    }
                }
                let Some((t, n, c)) = hit else {
                    pos = add(pos, rem, 1.0);
                    break;
                };
                touched = true;
                pos = add(pos, rem, t);
                // Settle exactly on the surface.
                let gap = c.gap(pos, body.radius).0;
                if gap < 0.0 {
                    pos = add(pos, n, -gap);
                }
                rem = (rem.0 * (1.0 - t), rem.1 * (1.0 - t));
                let into = dot(rem, n);
                if into < 0.0 {
                    rem = add(rem, n, -into);
                }
                if prev.is_some_and(|q| dot(rem, q) < -1e-9) || len(rem) < 1e-9 {
                    break;
                }
                prev = Some(n);
            }
            // The next sub-step starts where this one actually ended.
            if let Some(g) = ground {
                y0 = g(pos.0, pos.1);
            }
        }
        if touched {
            pos
        } else {
            add(p, d, 1.0)
        }
    }
}
