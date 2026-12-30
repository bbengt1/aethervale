//! Walkable zone borders (ADR-0023 sections 8.1-8.3, #221).
//!
//! protocol/terrain/zone_links.json defines straight road corridors between
//! adjacent zones. Each corridor is 40 m long and 8 m wide; the first zone owns
//! 0 < u < 20 and the second owns 20 <= u < 40, where u is the distance from
//! the first endpoint. Core areas, including their edges, belong to their own
//! zone. Player centers stay at least 0.4 m inside the corridor sides.

use serde::Deserialize;
use std::sync::OnceLock;

pub const ZONE_LINKS_JSON: &str = include_str!("../../protocol/terrain/zone_links.json");
const ZONE_1_JSON: &str = include_str!("../../protocol/terrain/zone_1.json");
const ZONE_2_JSON: &str = include_str!("../../protocol/terrain/zone_2.json");
const ZONE_3_JSON: &str = include_str!("../../protocol/terrain/zone_3.json");

pub const CORRIDOR_LENGTH: f64 = 40.0;
pub const HANDOFF_U: f64 = 20.0;
/// Player capsule radius; centers stay this far inside corridor sides.
pub const SIDE_MARGIN: f64 = 0.4;
const CORE_MIN: f64 = -100.0;
const CORE_MAX: f64 = 100.0;
const EPS: f64 = 1e-6;

#[derive(Debug, Clone, Deserialize)]
struct LinksFile {
    version: u32,
    links_version: u32,
    links: Vec<LinkDef>,
}

#[derive(Debug, Clone, Deserialize)]
struct LinkDef {
    id: String,
    zone_ids: [u32; 2],
    start: [f64; 2],
    end: [f64; 2],
    width: f64,
}

#[derive(Debug, Clone, Deserialize)]
struct OriginOnly {
    world_origin: Option<[f64; 2]>,
}

/// A validated link with derived geometry.
#[derive(Debug, Clone)]
pub struct ZoneLink {
    pub id: String,
    pub zones: [u32; 2],
    pub start: [f64; 2],
    pub end: [f64; 2],
    pub width: f64,
    /// Unit direction from start to end (world).
    dir: [f64; 2],
    length: f64,
}

impl ZoneLink {
    /// Distance u along the link and lateral offset of a world point.
    pub fn project(&self, wx: f64, wz: f64) -> (f64, f64) {
        let dx = wx - self.start[0];
        let dz = wz - self.start[1];
        let u = dx * self.dir[0] + dz * self.dir[1];
        let lat = -dx * self.dir[1] + dz * self.dir[0];
        (u, lat)
    }

    pub fn length(&self) -> f64 {
        self.length
    }

    pub(crate) fn direction(&self) -> (f64, f64) {
        (self.dir[0], self.dir[1])
    }

    /// Owner of a point inside this corridor (excluding the mouths, which are
    /// core edges). None when the point is not inside the corridor.
    pub fn owner_at_world(&self, wx: f64, wz: f64) -> Option<u32> {
        let (u, lat) = self.project(wx, wz);
        if lat.abs() > self.width / 2.0 + EPS || u <= EPS || u >= self.length - EPS {
            return None;
        }
        Some(if u < HANDOFF_U {
            self.zones[0]
        } else {
            self.zones[1]
        })
    }
}

#[derive(Debug, Clone)]
pub struct ZoneLinks {
    pub links: Vec<ZoneLink>,
    origins: Vec<(u32, [f64; 2])>,
}

impl ZoneLinks {
    pub fn origin(&self, zone: u32) -> [f64; 2] {
        self.origins
            .iter()
            .find(|(z, _)| *z == zone)
            .map(|(_, o)| *o)
            .unwrap_or([0.0, 0.0])
    }

    pub fn to_world(&self, zone: u32, x: f64, z: f64) -> (f64, f64) {
        let o = self.origin(zone);
        (x + o[0], z + o[1])
    }

    pub fn to_local(&self, zone: u32, wx: f64, wz: f64) -> (f64, f64) {
        let o = self.origin(zone);
        (wx - o[0], wz - o[1])
    }

    pub fn link(&self, id: &str) -> Option<&ZoneLink> {
        self.links.iter().find(|l| l.id == id)
    }

    /// Links touching zone.
    pub fn links_for(&self, zone: u32) -> impl Iterator<Item = &ZoneLink> {
        self.links.iter().filter(move |l| l.zones.contains(&zone))
    }

    /// If a local position in zone lies in another zone's owned corridor
    /// area, returns that link and the destination zone.
    pub fn crossing(&self, zone: u32, x: f64, z: f64) -> Option<(&ZoneLink, u32)> {
        let (wx, wz) = self.to_world(zone, x, z);
        for link in self.links_for(zone) {
            if let Some(owner) = link.owner_at_world(wx, wz) {
                if owner != zone {
                    return Some((link, owner));
                }
            }
        }
        None
    }

    fn corridor_contains_local(&self, zone: u32, x: f64, z: f64, margin: f64) -> bool {
        let (wx, wz) = self.to_world(zone, x, z);
        self.links_for(zone).any(|link| {
            let (u, lat) = link.project(wx, wz);
            lat.abs() <= link.width / 2.0 - margin + EPS && u >= -EPS && u <= link.length + EPS
        })
    }

    /// Whether a saved local position is valid for zone: inside the core or
    /// inside a corridor attached to the zone.
    pub fn position_allowed(&self, zone: u32, x: f64, z: f64) -> bool {
        if !x.is_finite() || !z.is_finite() {
            return false;
        }
        let in_core = (CORE_MIN..=CORE_MAX).contains(&x) && (CORE_MIN..=CORE_MAX).contains(&z);
        in_core || self.corridor_contains_local(zone, x, z, 0.0)
    }

    fn walkable(&self, zone: u32, p: (f64, f64)) -> bool {
        let in_core = p.0 >= CORE_MIN - EPS
            && p.0 <= CORE_MAX + EPS
            && p.1 >= CORE_MIN - EPS
            && p.1 <= CORE_MAX + EPS;
        in_core || self.corridor_contains_local(zone, p.0, p.1, SIDE_MARGIN)
    }

    /// Constrains a player move from -> to (local coordinates) to the zone's
    /// core plus its corridors, keeping centers SIDE_MARGIN inside corridor
    /// sides and sliding along boundaries.
    pub fn constrain_move(&self, zone: u32, from: (f64, f64), to: (f64, f64)) -> (f64, f64) {
        if self.walkable(zone, to) {
            return to;
        }
        if !self.walkable(zone, from) {
            return self.clamp_saved(zone, to.0, to.1);
        }
        let dx = to.0 - from.0;
        let dz = to.1 - from.1;
        let dist = dx.hypot(dz);
        let steps = (dist / 0.25).ceil().max(1.0) as usize;
        let mut pos = from;
        for _ in 0..steps {
            let target = (pos.0 + dx / steps as f64, pos.1 + dz / steps as f64);
            if self.walkable(zone, target) {
                pos = target;
                continue;
            }
            let try_x = (target.0, pos.1);
            let try_z = (pos.0, target.1);
            let ok_x = self.walkable(zone, try_x);
            let ok_z = self.walkable(zone, try_z);
            pos = match (ok_x, ok_z) {
                (true, true) => {
                    if (try_x.0 - pos.0).abs() >= (try_z.1 - pos.1).abs() {
                        try_x
                    } else {
                        try_z
                    }
                }
                (true, false) => try_x,
                (false, true) => try_z,
                (false, false) => {
                    let mut best = pos;
                    for i in 1..=8 {
                        let t = f64::from(i) / 8.0;
                        let p = (
                            pos.0 + (target.0 - pos.0) * t,
                            pos.1 + (target.1 - pos.1) * t,
                        );
                        if self.walkable(zone, p) {
                            best = p;
                        } else {
                            break;
                        }
                    }
                    best
                }
            };
        }
        pos
    }

    /// Clamps a saved position into the zone's walkable area.
    pub fn clamp_saved(&self, zone: u32, x: f64, z: f64) -> (f64, f64) {
        if !x.is_finite() || !z.is_finite() {
            return (0.0, 0.0);
        }
        if self.position_allowed(zone, x, z) {
            (x, z)
        } else {
            (x.clamp(CORE_MIN, CORE_MAX), z.clamp(CORE_MIN, CORE_MAX))
        }
    }
}

fn parse_origin(json: &str, zone: u32) -> Result<(u32, [f64; 2]), String> {
    let o: OriginOnly = serde_json::from_str(json).map_err(|e| format!("zone {zone}: {e}"))?;
    let origin = o
        .world_origin
        .ok_or_else(|| format!("zone {zone} has no world_origin"))?;
    Ok((zone, origin))
}

/// Parses and validates link data. Any error must prevent server startup.
pub fn parse_zone_links(json: &str) -> Result<ZoneLinks, String> {
    let file: LinksFile =
        serde_json::from_str(json).map_err(|e| format!("zone_links.json: {e}"))?;
    if file.version != 1 {
        return Err(format!(
            "zone_links.json: unsupported version {}",
            file.version
        ));
    }
    if file.links_version != 1 {
        return Err(format!(
            "zone_links.json: unsupported links_version {}",
            file.links_version
        ));
    }
    let origins = vec![
        parse_origin(ZONE_1_JSON, 1)?,
        parse_origin(ZONE_2_JSON, 2)?,
        parse_origin(ZONE_3_JSON, 3)?,
    ];
    let mut links: Vec<ZoneLink> = Vec::new();
    for def in file.links {
        let known = |z: u32| origins.iter().any(|(o, _)| *o == z);
        if !known(def.zone_ids[0]) || !known(def.zone_ids[1]) || def.zone_ids[0] == def.zone_ids[1]
        {
            return Err(format!("link {} has invalid zone ids", def.id));
        }
        if !(def.width.is_finite() && def.width > 2.0 * SIDE_MARGIN) {
            return Err(format!("link {} has invalid width {}", def.id, def.width));
        }
        let dx = def.end[0] - def.start[0];
        let dz = def.end[1] - def.start[1];
        let length = dx.hypot(dz);
        if !length.is_finite() || (length - CORRIDOR_LENGTH).abs() > 1e-3 {
            return Err(format!("link {} length {length} is not 40 m", def.id));
        }
        if links.iter().any(|l| l.id == def.id) {
            return Err(format!("duplicate link id {}", def.id));
        }
        links.push(ZoneLink {
            id: def.id,
            zones: def.zone_ids,
            start: def.start,
            end: def.end,
            width: def.width,
            dir: [dx / length, dz / length],
            length,
        });
    }
    for (i, a) in links.iter().enumerate() {
        for b in links.iter().skip(i + 1) {
            if corridors_overlap(a, b) {
                return Err(format!("links {} and {} overlap", a.id, b.id));
            }
        }
    }
    Ok(ZoneLinks { links, origins })
}

fn corridors_overlap(a: &ZoneLink, b: &ZoneLink) -> bool {
    let steps = 80;
    for i in 0..=steps {
        let u = b.length * f64::from(i) / f64::from(steps);
        for lat in [-b.width / 2.0 + 0.01, 0.0, b.width / 2.0 - 0.01] {
            let wx = b.start[0] + b.dir[0] * u - b.dir[1] * lat;
            let wz = b.start[1] + b.dir[1] * u + b.dir[0] * lat;
            let (ua, la) = a.project(wx, wz);
            if ua > 0.01 && ua < a.length - 0.01 && la.abs() < a.width / 2.0 - 0.01 {
                return true;
            }
        }
    }
    false
}

static LINKS: OnceLock<ZoneLinks> = OnceLock::new();

/// Embedded, validated links.
pub fn zone_links() -> &'static ZoneLinks {
    LINKS.get_or_init(|| parse_zone_links(ZONE_LINKS_JSON).expect("zone_links.json must be valid"))
}

/// Startup validation: invalid link data prevents server startup.
pub fn validate_zone_links() -> Result<(), String> {
    let links = parse_zone_links(ZONE_LINKS_JSON)?;
    let _ = LINKS.set(links);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn embedded_links_are_valid() {
        let l = parse_zone_links(ZONE_LINKS_JSON).unwrap();
        assert_eq!(l.links.len(), 3);
        assert_eq!(l.origin(2), [240.0, 0.0]);
        assert_eq!(l.origin(3), [120.0, -240.0]);
    }

    #[test]
    fn ownership_splits_at_midpoint() {
        let l = zone_links();
        let link = l.link("z1_z2").unwrap();
        assert_eq!(link.owner_at_world(110.0, 0.0), Some(1));
        assert_eq!(link.owner_at_world(120.0, 0.0), Some(2));
        assert_eq!(link.owner_at_world(130.0, 0.0), Some(2));
        assert_eq!(link.owner_at_world(100.0, 0.0), None);
        assert!(l.crossing(1, 115.0, 0.0).is_none());
        assert_eq!(l.crossing(1, 121.0, 0.0).map(|c| c.1), Some(2));
        assert_eq!(l.crossing(2, -125.0, 0.0).map(|c| c.1), Some(1));
        // City road: zone 1 local (35, -115) world (35, -115), zone 1 half.
        assert!(l.crossing(1, 35.0, -115.0).is_none());
        assert_eq!(l.crossing(1, 35.0, -121.0).map(|c| c.1), Some(3));
        // Zone 3 local for world (35, -115): (-85, 125).
        assert_eq!(l.crossing(3, -85.0, 125.0).map(|c| c.1), Some(1));
        assert!(l.crossing(3, -85.0, 115.0).is_none());
    }

    #[test]
    fn corridor_sides_block_and_slide() {
        let l = zone_links();
        let p = l.constrain_move(1, (101.0, 0.0), (101.3, 0.0));
        assert!((p.0 - 101.3).abs() < 1e-9);
        let p = l.constrain_move(1, (105.0, 3.0), (105.0, 5.0));
        assert!(p.1 <= 3.6 + 1e-9, "{p:?}");
        let p = l.constrain_move(1, (99.0, 20.0), (100.5, 20.0));
        assert!(p.0 <= 100.0 + 1e-9, "{p:?}");
        // Entering the corridor mouth from the core is allowed.
        let p = l.constrain_move(1, (99.8, 0.0), (100.2, 0.0));
        assert!((p.0 - 100.2).abs() < 1e-9, "{p:?}");
    }

    #[test]
    fn saved_corridor_positions_survive_clamp() {
        let l = zone_links();
        assert_eq!(l.clamp_saved(2, -110.0, 1.0), (-110.0, 1.0));
        assert_eq!(l.clamp_saved(3, -85.0, 110.0), (-85.0, 110.0));
        assert_eq!(l.clamp_saved(1, 150.0, 50.0), (100.0, 50.0));
    }

    #[test]
    fn invalid_links_are_rejected() {
        let bad = r#"{"version":1,"links_version":2,"links":[]}"#;
        assert!(parse_zone_links(bad).is_err());
        let bad = r#"{"version":2,"links_version":1,"links":[]}"#;
        assert!(parse_zone_links(bad).is_err());
        let bad = r#"{"links_version":1,"links":[]}"#;
        assert!(parse_zone_links(bad).is_err());
        let bad = r#"{"version":1,"links_version":1,"links":[{"id":"a","zone_ids":[1,2],"start":[100,0],"end":[130,0],"width":8}]}"#;
        assert!(parse_zone_links(bad).is_err());
    }
}
