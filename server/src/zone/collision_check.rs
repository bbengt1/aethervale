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
    let zones: [(u32, &dyn TerrainSampler); 2] = [
        (STARTER_ZONE_ID, HeightmapTerrain::zone_1()),
        (ZONE_2_ID, HeightmapTerrain::zone_2()),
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
        radius: Body::PLAYER.radius + SPAWN_OFFSET_MAX_RADIUS as f64,
        ..Body::PLAYER
    };
    point("spawn/respawn area".into(), at(0.0, 0.0), disc);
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
        let Some(oid) = c.world_object_id else {
            continue;
        };
        let Some(o) = objects.get(&oid) else {
            errors.push(format!(
                "zone {zone_id}: collider '{}' links unknown world object {oid}",
                c.id
            ));
            continue;
        };
        let [x, y, z] = p3(o.position);
        let yaw_ok = matches!(c.shape, Shape::Circle { .. }) || (c.yaw - o.yaw as f64).abs() < 1e-4;
        if c.source.as_deref() != Some(o.template_id)
            || (c.x - x).hypot(c.z - z) > 1.5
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
