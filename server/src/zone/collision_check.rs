//! Startup validation of zone colliders against spawns, NPCs and patrols (ADR-0022).

use super::*;
use crate::collision::{Body, CollisionWorld, Shape};

fn p3(v: Vec3) -> [f64; 3] {
    [v.x as f64, v.y as f64, v.z as f64]
}

/// Loads and validates the colliders of both zones. `start_server` refuses
/// to boot when this fails.
pub fn validate_all_zones() -> Result<(), String> {
    let mut errors = Vec::new();
    let zones: [(u32, &dyn TerrainSampler); 3] = [
        (STARTER_ZONE_ID, HeightmapTerrain::zone_1()),
        (ZONE_2_ID, HeightmapTerrain::zone_2()),
        (ZONE_3_ID, HeightmapTerrain::zone_3()),
    ];
    for (zone_id, terrain) in zones {
        let world = CollisionWorld::for_zone(zone_id)?;
        let npcs = build_zone_npcs(zone_id, 1.0, terrain);
        let objects = build_zone_world_objects(zone_id, terrain);
        errors.extend(validate_zone(zone_id, &world, &npcs, &objects, terrain));
    }
    if errors.is_empty() {
        Ok(())
    } else {
        for e in &errors {
            tracing::error!("{e}");
        }
        Err(format!(
            "collision validation failed: {}",
            errors.join("; ")
        ))
    }
}

pub(super) fn validate_zone(
    zone_id: u32,
    world: &CollisionWorld,
    npcs: &BTreeMap<u64, ZoneNpc>,
    objects: &BTreeMap<u64, WorldObject>,
    terrain: &dyn TerrainSampler,
) -> Vec<String> {
    let mut errors = Vec::new();
    let at = |x: f32, z: f32| Vec3::new(x, terrain.height_at(x, z), z);
    let mut point = |what: String, v: Vec3, body: Body| {
        let [x, y, z] = p3(v);
        if let Some(c) = world.overlapping((x, z), y, body) {
            errors.push(format!(
                "zone {zone_id}: {what} at ({x:.2}, {z:.2}) is inside collider '{}'",
                c.id
            ));
        }
    };
    // The whole spawn disc, which also covers the respawn point at the origin.
    let disc = Body {
        // New characters only ever spawn in Zone 1.
        radius: Body::PLAYER.radius
            + if zone_id == STARTER_ZONE_ID {
                SPAWN_OFFSET_MAX_RADIUS as f64
            } else {
                0.0
            },
        ..Body::PLAYER
    };
    let (sx, sz) = if zone_id == ZONE_3_ID {
        ZONE_3_PLAYER_SPAWN
    } else {
        (0.0, 0.0)
    };
    point("spawn/respawn area".into(), at(sx, sz), disc);
    for p in PORTALS {
        if p.from_zone_id == zone_id {
            point(
                format!("portal {}", p.portal_id),
                at(p.portal_x, p.portal_z),
                Body::PLAYER,
            );
        }
        if p.to_zone_id == zone_id {
            point(
                format!("arrival of portal {}", p.portal_id),
                at(p.arrival_x, p.arrival_z),
                Body::PLAYER,
            );
        }
    }
    for n in npcs.values() {
        point(
            format!("NPC {} ({})", n.name, n.entity_id),
            n.home_position,
            Body::NPC,
        );
    }

    for n in npcs.values() {
        let wps = &n.patrol_waypoints;
        if wps.is_empty() {
            continue;
        }
        let mut segs = vec![(n.home_position, wps[0])];
        for i in 0..wps.len() {
            segs.push((wps[i], wps[(i + 1) % wps.len()]));
        }
        for (a, b) in segs {
            if let Some(c) = world.segment_hit(p3(a), p3(b), Body::NPC) {
                errors.push(format!(
                    "zone {zone_id}: NPC {} ({}) patrol segment ({:.2}, {:.2}) -> ({:.2}, {:.2}) crosses collider '{}'",
                    n.name, n.entity_id, a.x, a.z, b.x, b.z, c.id
                ));
            }
        }
    }

    // Drift between the generated colliders and the server's world objects.
    for c in world.colliders() {
        let source = c.source.as_deref().unwrap_or("");
        if c.world_object_id.is_none() && source.starts_with("scenery:") {
            continue;
        }
        // Temporary exemption for Zone 3 (Kingsmarket) only: it has no server world
        // objects yet, and protocol/terrain/zone_3.json is kept as specified.
        // Remove this once Kingsmarket buildings and the gate land:
        // https://github.com/bbengt1/aethervale/issues/205
        if zone_id == ZONE_3_ID && c.world_object_id.is_none() {
            continue;
        }
        // Unlinked parts (gate posts and fences) belong to the one object of that template.
        let oid = c.world_object_id.unwrap_or_else(|| {
            objects
                .values()
                .find(|o| o.template_id == source)
                .map_or(0, |o| o.object_id)
        });
        let Some(o) = objects.get(&oid) else {
            errors.push(format!(
                "zone {zone_id}: collider '{}' links unknown world object {oid}",
                c.id
            ));
            continue;
        };
        let [x, y, z] = p3(o.position);
        let yaw_ok = matches!(c.shape, Shape::Circle { .. }) || (c.yaw - o.yaw as f64).abs() < 1e-4;
        let (lx, lz) = match c.id.as_str() {
            id if id.ends_with("_post_left") => (-1.1, 0.0),
            id if id.ends_with("_post_right") => (1.1, 0.0),
            id if id.ends_with("_fence_left") => (-1.945, 0.0),
            id if id.ends_with("_fence_right") => (1.945, 0.0),
            id if id.ends_with("_hearth") => (-0.24, 0.14),
            id if id.ends_with("_anvil") => (0.85, -0.18),
            _ => (0.0, 0.0),
        };
        let (s, k) = (o.yaw as f64).sin_cos();
        let (ex, ez) = (x + lx * k + lz * s, z - lx * s + lz * k);
        if c.source.as_deref() != Some(o.template_id)
            || (c.x - ex).hypot(c.z - ez) > 0.01
            || !yaw_ok
            || !(c.y_min < y && y < c.y_max)
        {
            errors.push(format!(
                "zone {zone_id}: collider '{}' drifted from world object {oid}",
                c.id
            ));
        }
    }
    for o in objects.values() {
        if o.kind != WorldObjectKind::HarvestNode
            && !world
                .colliders()
                .iter()
                .any(|c| c.world_object_id == Some(o.object_id))
        {
            errors.push(format!(
                "zone {zone_id}: world object {} ({}) has no collider",
                o.object_id, o.template_id
            ));
        }
    }
    errors
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn unlinked_world_object_exemption_is_zone_3_only() {
        let t = HeightmapTerrain::zone_3();
        let world = CollisionWorld::for_zone(ZONE_3_ID).unwrap();
        let npcs = BTreeMap::new();
        let objects = BTreeMap::new();
        let unknown = |zone| {
            validate_zone(zone, &world, &npcs, &objects, t)
                .iter()
                .filter(|e| e.contains("links unknown world object"))
                .count()
        };
        let linked = world
            .colliders()
            .iter()
            .filter(|c| c.world_object_id.is_some())
            .count();
        assert_eq!(unknown(ZONE_3_ID), linked);
        for zone in [STARTER_ZONE_ID, ZONE_2_ID, 4] {
            assert_eq!(unknown(zone), world.colliders().len(), "zone {zone}");
        }
    }

    /// Own frame pillars of each portal, named by collider id. The Kingsmarket
    /// portals have no pillar colliders.
    fn own_portal_pillars(portal_id: &str) -> &'static [&'static str] {
        match portal_id {
            PORTAL_Z1_TO_Z2 => &["z1_portal_pillar_north", "z1_portal_pillar_south"],
            PORTAL_Z2_TO_Z1 => &["z2_portal_pillar_north", "z2_portal_pillar_south"],
            _ => &[],
        }
    }

    /// Every portal and every arrival point has 1.0 m of clearance beyond the
    /// 0.4 m player capsule, measured to the real circle or OBB surface.
    /// A portal position is exempt only from its own pillars; arrival points
    /// have no exemptions. Gates count whether they are open or closed.
    #[test]
    fn all_portals_and_arrivals_have_collider_clearance() {
        const REQUIRED: f64 = 0.4 + 1.0;
        assert_eq!(Body::PLAYER.radius, 0.4);
        let zones = [STARTER_ZONE_ID, ZONE_2_ID, ZONE_3_ID];
        let mut errors = Vec::new();
        let mut checked = 0;
        for zone in zones {
            let world = CollisionWorld::for_zone(zone).unwrap();
            assert!(
                !world.colliders().is_empty(),
                "zone {zone} has no colliders"
            );

            // The mapping must name real pillar colliders, and every pillar in
            // the zone must belong to exactly one portal starting in that zone.
            let mut mapped: Vec<&str> = Vec::new();
            for p in PORTALS.iter().filter(|p| p.from_zone_id == zone) {
                for &id in own_portal_pillars(p.portal_id) {
                    let c = world
                        .colliders()
                        .iter()
                        .find(|c| c.id == id)
                        .unwrap_or_else(|| panic!("zone {zone}: missing pillar {id}"));
                    assert_eq!(c.source.as_deref(), Some("scenery:portal_pillar"), "{id}");
                    assert!(!mapped.contains(&id), "{id} belongs to two portals");
                    mapped.push(id);
                }
            }
            for c in world.colliders() {
                if c.source.as_deref() == Some("scenery:portal_pillar") {
                    assert!(
                        mapped.contains(&c.id.as_str()),
                        "zone {zone}: pillar {} is not assigned to a portal",
                        c.id
                    );
                }
            }

            let mut points: Vec<(String, f32, f32, &[&str])> = Vec::new();
            for p in PORTALS {
                if p.from_zone_id == zone {
                    points.push((
                        format!("portal {}", p.portal_id),
                        p.portal_x,
                        p.portal_z,
                        own_portal_pillars(p.portal_id),
                    ));
                }
                if p.to_zone_id == zone {
                    points.push((
                        format!("arrival of {}", p.portal_id),
                        p.arrival_x,
                        p.arrival_z,
                        &[],
                    ));
                }
            }
            assert!(!points.is_empty(), "zone {zone} has no portals");
            for (what, x, z, exempt) in points {
                checked += 1;
                for c in world.colliders() {
                    if exempt.contains(&c.id.as_str())
                        && c.source.as_deref() == Some("scenery:portal_pillar")
                    {
                        continue;
                    }
                    // Deliberately ignore c.is_active() and vertical bands so a
                    // gate or door always counts as closed.
                    let distance = c.gap((f64::from(x), f64::from(z)), 0.0).0;
                    if distance < REQUIRED {
                        errors.push(format!(
                            "zone {zone}: {what} at ({x}, {z}) is {distance:.3} m from collider '{}' (need {REQUIRED:.1} m)",
                            c.id
                        ));
                    }
                }
            }
        }
        for p in PORTALS {
            assert!(zones.contains(&p.from_zone_id), "{}", p.portal_id);
            assert!(zones.contains(&p.to_zone_id), "{}", p.portal_id);
        }
        assert_eq!(checked, 2 * PORTALS.len());
        assert!(errors.is_empty(), "{}", errors.join("\n"));
    }

    #[test]
    fn real_zone_data_is_valid() {
        validate_all_zones().unwrap();
    }

    #[test]
    fn crossing_patrol_and_blocked_spawn_are_reported() {
        let t = HeightmapTerrain::zone_2();
        let world = CollisionWorld::for_zone(ZONE_2_ID).unwrap();
        let mut npcs = build_zone_npcs(ZONE_2_ID, 1.0, t);
        let objects = build_zone_world_objects(ZONE_2_ID, t);
        let kael = npcs.get_mut(&(NPC_ENTITY_ID_BASE + 108)).unwrap();
        kael.patrol_waypoints = vec![Vec3::new(-8.0, 0.0, -8.0), Vec3::new(8.0, 0.0, -8.0)];
        npcs.get_mut(&(NPC_ENTITY_ID_BASE + 100))
            .unwrap()
            .home_position = Vec3::new(-3.5, 0.0, -7.5);
        let errors = validate_zone(ZONE_2_ID, &world, &npcs, &objects, t).join("\n");
        assert!(errors.contains("Outpost Scout Kael (1000108) patrol segment (-8.00, -8.00) -> (8.00, -8.00) crosses collider 'z2_"), "{errors}");
        assert!(
            errors.contains("(8.00, -8.00) -> (-8.00, -8.00)"),
            "closing segment: {errors}"
        );
        assert!(errors.contains("Ranger Lyra"), "{errors}");
    }

    #[test]
    fn drift_from_world_objects_is_reported() {
        let t = HeightmapTerrain::zone_1();
        let world = CollisionWorld::for_zone(STARTER_ZONE_ID).unwrap();
        let npcs = build_zone_npcs(STARTER_ZONE_ID, 1.0, t);
        let mut objects = build_zone_world_objects(STARTER_ZONE_ID, t);
        objects
            .get_mut(&(WORLD_OBJECT_ID_BASE + 4))
            .unwrap()
            .position
            .x += 0.1;
        objects.get_mut(&(WORLD_OBJECT_ID_BASE + 8)).unwrap().yaw += 0.1;
        objects.remove(&(WORLD_OBJECT_ID_BASE + 2));
        let errors = validate_zone(STARTER_ZONE_ID, &world, &npcs, &objects, t).join("\n");
        for id in [
            "sanctuary_gate_leaf",
            "sanctuary_gate_fence_left",
            "station_alchemy",
            "campfire_stool",
        ] {
            assert!(errors.contains(&format!("'z1_{id}'")), "{errors}");
        }
    }

    #[test]
    fn every_linked_prop_is_reachable() {
        for (zone_id, t) in [
            (STARTER_ZONE_ID, HeightmapTerrain::zone_1()),
            (ZONE_2_ID, HeightmapTerrain::zone_2()),
        ] {
            let world = CollisionWorld::for_zone(zone_id).unwrap();
            for o in build_zone_world_objects(zone_id, t).values() {
                let range = match o.kind {
                    WorldObjectKind::Seat => SEAT_INTERACT_RANGE,
                    WorldObjectKind::Door => DOOR_INTERACT_RANGE,
                    WorldObjectKind::HarvestNode => HARVEST_INTERACT_RANGE,
                    WorldObjectKind::CraftingStation => CRAFT_INTERACT_RANGE,
                    WorldObjectKind::Mailbox => crate::protocol::MAILBOX_INTERACT_RANGE,
                } as f64;
                let [x, y, z] = p3(o.position);
                let free = (0..16).any(|i| {
                    let a = i as f64 * std::f64::consts::TAU / 16.0;
                    let r = range - 0.2;
                    world
                        .overlapping((x + r * a.cos(), z + r * a.sin()), y, Body::PLAYER)
                        .is_none()
                });
                assert!(free, "{} unreachable", o.name);
            }
        }
    }
}
