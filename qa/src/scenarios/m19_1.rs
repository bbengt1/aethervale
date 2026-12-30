//! Milestone 19.1: server-side NPC interaction guards in Zone 1 and Zone 2.
//!
//! There is no dedicated "interact" message. The NPC requests that carry an
//! `npc_entity_id` are `QuestAccept`, `QuestTurnIn`, `VendorCatalogRequest`, `VendorBuy`
//! and `VendorSell`, and all of them go through `validate_npc_interaction` in
//! `server/src/zone/mod.rs`.

use super::{find_entity, m18_transfer_zone, unique_suffix};
use crate::client::{HeadlessClient, NpcSpawn};
use crate::protocol::{
    ServerMessage, Vec3, NPC_ENTITY_ID_START, STARTER_NPC_COUNT, TICK_DT, WALK_SPEED, ZONE_2_ID,
    ZONE_2_NPC_COUNT,
};
use std::f32::consts::PI;
use std::time::Duration;

/// `INTERACT_RANGE` in `server/src/protocol/mod.rs`: planar distance, inclusive.
const INTERACT_RANGE: f32 = 5.0;
/// How far either side of the boundary the probes stand.
const MARGIN: f32 = 0.1;
const OUTSIDE: f32 = INTERACT_RANGE + MARGIN;
const INSIDE: f32 = INTERACT_RANGE - MARGIN;
/// Allowed placement error; must stay below `MARGIN`.
const PLACEMENT_TOLERANCE: f32 = 0.05;
const REPLY_WAIT: Duration = Duration::from_secs(3);

/// One zone's friendly NPCs and a quest its quest giver offers.
struct ZoneNpcs {
    zone: u32,
    giver: u64,
    giver_pos: Vec3,
    vendor: u64,
    vendor_pos: Vec3,
    quest: &'static str,
}

const fn at(x: f32, z: f32) -> Vec3 {
    Vec3 { x, y: 0.0, z }
}

const ZONE_1: ZoneNpcs = ZoneNpcs {
    zone: 1,
    giver: NPC_ENTITY_ID_START + 6,
    giver_pos: at(-4.5, -3.5),
    vendor: NPC_ENTITY_ID_START + 7,
    vendor_pos: at(4.5, -3.5),
    quest: "training_grounds",
};

const ZONE_2: ZoneNpcs = ZoneNpcs {
    zone: 2,
    giver: NPC_ENTITY_ID_START + 100,
    giver_pos: at(-5.0, -4.0),
    vendor: NPC_ENTITY_ID_START + 101,
    vendor_pos: at(5.0, -4.0),
    quest: "shadows_of_ashenwood",
};

#[derive(Clone, Copy, Debug)]
enum Request<'a> {
    Accept(u64, &'a str),
    TurnIn(u64, &'a str),
    Catalog(u64),
}

#[derive(Debug, PartialEq)]
enum Reply {
    Accepted,
    Rejected(String, String),
}

/// Yaw for the next walking step that moves `from` onto the circle of
/// radius `dist` around `center`, or `None` once it is close enough.
///
/// A step is a fixed length, so the last step is angled off the radial line
/// to cover only the remaining radial distance.
fn radial_step_yaw(from: Vec3, center: Vec3, dist: f32, step: f32) -> Option<f32> {
    let current = from.planar_distance(&center);
    let remaining = current - dist; // positive: move inward
    if remaining.abs() <= PLACEMENT_TOLERANCE / 2.0 {
        return None;
    }
    let inward = from.yaw_toward(&center);
    let heading = if remaining > 0.0 { inward } else { inward + PI };
    if remaining.abs() >= step {
        return Some(heading);
    }
    // Solve |p + step * (cos a, sin a)| = dist in the radial frame.
    let cos_a =
        ((current * current + step * step - dist * dist) / (2.0 * current * step)).clamp(-1.0, 1.0);
    Some(inward + cos_a.acos())
}

/// Stand `dist` meters from `npc` on its +Z side, the open side of both hubs.
async fn stand_at_distance(
    client: &mut HeadlessClient,
    self_id: u64,
    npc: Vec3,
    dist: f32,
) -> Result<Vec3, String> {
    let mut current = client
        .walk_within_range(self_id, at(npc.x, npc.z + dist), 0.4, 200)
        .await?;
    for _ in 0..40 {
        let Some(yaw) = radial_step_yaw(current, npc, dist, WALK_SPEED * TICK_DT) else {
            break;
        };
        let seq = client.send_move(1, 0, 0, yaw, false).await?;
        let entities = client
            .recv_until(Duration::from_secs(2), |msg| match msg {
                ServerMessage::WorldSnapshot {
                    last_processed_seq,
                    entities,
                    ..
                } if last_processed_seq >= seq => Some(entities),
                _ => None,
            })
            .await?;
        current = find_entity(&entities, self_id)
            .map(|e| e.position)
            .ok_or_else(|| "self missing from WorldSnapshot".to_string())?;
    }
    let actual = current.planar_distance(&npc);
    if (actual - dist).abs() > PLACEMENT_TOLERANCE {
        return Err(format!(
            "could not stand {dist:.2} m from NPC at {npc:?} (ended {actual:.3} m away at {current:?})"
        ));
    }
    Ok(current)
}

/// Send one NPC request and classify the server's answer.
async fn request(client: &mut HeadlessClient, req: Request<'_>) -> Result<Reply, String> {
    match req {
        Request::Accept(id, quest) => client.quest_accept(id, quest).await?,
        Request::TurnIn(id, quest) => client.quest_turn_in(id, quest).await?,
        Request::Catalog(id) => client.vendor_catalog_request(id).await?,
    }
    client
        .recv_until(REPLY_WAIT, |msg| match (req, msg) {
            (_, ServerMessage::Error { code, message, .. }) => Some(Reply::Rejected(code, message)),
            (Request::Accept(_, quest), ServerMessage::QuestSync { quests }) => quests
                .iter()
                .any(|q| q.quest_id == quest && q.status == "in_progress")
                .then_some(Reply::Accepted),
            (Request::Catalog(id), ServerMessage::VendorCatalog { npc_entity_id, .. })
                if npc_entity_id == id =>
            {
                Some(Reply::Accepted)
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("no reply to {req:?}: {e}"))
}

async fn expect_rejected(
    client: &mut HeadlessClient,
    req: Request<'_>,
    expected: &str,
    context: &str,
) -> Result<(), String> {
    match request(client, req).await? {
        Reply::Rejected(code, _) if code == expected => Ok(()),
        other => Err(format!(
            "{context}: expected {req:?} to be rejected with '{expected}', got {other:?}"
        )),
    }
}

async fn expect_accepted(
    client: &mut HeadlessClient,
    req: Request<'_>,
    context: &str,
) -> Result<(), String> {
    match request(client, req).await? {
        Reply::Accepted => Ok(()),
        other => Err(format!(
            "{context}: expected {req:?} to be accepted, got {other:?}"
        )),
    }
}

fn find_npc<'a>(npcs: &'a [NpcSpawn], archetype: &str, zone: u32) -> Result<&'a NpcSpawn, String> {
    npcs.iter()
        .find(|n| n.archetype == archetype)
        .ok_or_else(|| format!("zone {zone}: no {archetype} NPC spawned"))
}

async fn check_boundary(
    client: &mut HeadlessClient,
    self_id: u64,
    npcs: &[NpcSpawn],
    zone: &ZoneNpcs,
) -> Result<(), String> {
    let giver = find_npc(npcs, "quest_giver", zone.zone)?;
    let vendor = find_npc(npcs, "vendor", zone.zone)?;
    let accept = Request::Accept(giver.entity_id, zone.quest);
    let turn_in = Request::TurnIn(giver.entity_id, zone.quest);
    let catalog = Request::Catalog(vendor.entity_id);

    for (npc, req, extra) in [(giver, accept, Some(turn_in)), (vendor, catalog, None)] {
        let pos = stand_at_distance(client, self_id, npc.position, OUTSIDE).await?;
        let ctx = format!(
            "zone {} {} at {:.3} m",
            zone.zone,
            npc.name,
            pos.planar_distance(&npc.position)
        );
        expect_rejected(client, req, "out_of_range", &ctx).await?;
        if let Some(extra) = extra {
            expect_rejected(client, extra, "out_of_range", &ctx).await?;
        }

        let pos = stand_at_distance(client, self_id, npc.position, INSIDE).await?;
        let ctx = format!(
            "zone {} {} at {:.3} m",
            zone.zone,
            npc.name,
            pos.planar_distance(&npc.position)
        );
        expect_accepted(client, req, &ctx).await?;
    }
    Ok(())
}

/// Stand on the other zone's NPC coordinates, so a lookup that ignored zones
/// would find that NPC in range, and send requests carrying its id.
async fn check_cross_zone(
    client: &mut HeadlessClient,
    self_id: u64,
    here: &ZoneNpcs,
    there: &ZoneNpcs,
) -> Result<(), String> {
    let ctx = format!(
        "zone {} client targeting zone {} NPC",
        here.zone, there.zone
    );

    client
        .walk_within_range(self_id, there.giver_pos, 3.0, 200)
        .await?;
    for quest in [there.quest, here.quest] {
        expect_rejected(
            client,
            Request::Accept(there.giver, quest),
            "invalid_target",
            &ctx,
        )
        .await?;
    }
    expect_rejected(
        client,
        Request::TurnIn(there.giver, there.quest),
        "invalid_target",
        &ctx,
    )
    .await?;

    client
        .walk_within_range(self_id, there.vendor_pos, 3.0, 200)
        .await?;
    expect_rejected(
        client,
        Request::Catalog(there.vendor),
        "invalid_target",
        &ctx,
    )
    .await?;

    // Control: the same request for this zone's own vendor still works.
    expect_accepted(client, Request::Catalog(here.vendor), &ctx).await
}

async fn login(addr: &str, prefix: &str) -> Result<(HeadlessClient, u64, Vec<NpcSpawn>), String> {
    let name = format!("{prefix}{}", unique_suffix());
    let (mut client, info) = HeadlessClient::connect_and_login(addr, &name).await?;
    let npcs = client
        .collect_npc_spawns(STARTER_NPC_COUNT, Duration::from_secs(3))
        .await?;
    Ok((client, info.entity_id, npcs))
}

async fn go_to_zone_2(client: &mut HeadlessClient, self_id: u64) -> Result<Vec<NpcSpawn>, String> {
    // Leave the hub south of its props so the walk to the portal is clear.
    client
        .walk_within_range(self_id, at(12.0, 0.0), 1.0, 200)
        .await?;
    let mut nonce = 0;
    m18_transfer_zone(client, self_id, ZONE_2_ID, &mut [], &mut nonce).await?;
    client
        .collect_npc_spawns(ZONE_2_NPC_COUNT, Duration::from_secs(3))
        .await
}

/// M19.1 item 1: NPC requests just outside the 5.0 m range are rejected with
/// `out_of_range` and just inside it are accepted, in both zones.
pub async fn m19_1_interact_range_boundary(addr: &str) -> Result<(), String> {
    let (mut client, self_id, npcs) = login(addr, "M191Rng").await?;
    check_boundary(&mut client, self_id, &npcs, &ZONE_1).await?;
    let npcs = go_to_zone_2(&mut client, self_id).await?;
    check_boundary(&mut client, self_id, &npcs, &ZONE_2).await
}

/// M19.1 item 1: a spoofed NPC request for an NPC in the other zone is
/// rejected with `invalid_target`, in both directions.
pub async fn m19_1_cross_zone_interact_rejected(addr: &str) -> Result<(), String> {
    let (mut client, self_id, npcs) = login(addr, "M191Xz").await?;
    check_roster(&npcs, &ZONE_1)?;
    check_cross_zone(&mut client, self_id, &ZONE_1, &ZONE_2).await?;
    let npcs = go_to_zone_2(&mut client, self_id).await?;
    check_roster(&npcs, &ZONE_2)?;
    check_cross_zone(&mut client, self_id, &ZONE_2, &ZONE_1).await
}

/// The spoofed ids must be real NPCs, or the rejection would prove nothing.
fn check_roster(npcs: &[NpcSpawn], zone: &ZoneNpcs) -> Result<(), String> {
    for (archetype, id, pos) in [
        ("quest_giver", zone.giver, zone.giver_pos),
        ("vendor", zone.vendor, zone.vendor_pos),
    ] {
        let npc = find_npc(npcs, archetype, zone.zone)?;
        if npc.entity_id != id || npc.position.planar_distance(&pos) > 0.01 {
            return Err(format!(
                "zone {} {archetype}: expected id {id} at {pos:?}, got {} at {:?}",
                zone.zone, npc.entity_id, npc.position
            ));
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::protocol::expected_step;

    #[test]
    fn radial_steps_land_on_the_requested_side_of_the_boundary() {
        let center = at(-4.5, -3.5);
        for start in [at(-4.2, 1.9), at(-4.8, 1.3), at(-1.0, 0.0), at(-4.5, 1.55)] {
            for dist in [OUTSIDE, INSIDE] {
                let mut p = start;
                for _ in 0..40 {
                    let Some(yaw) = radial_step_yaw(p, center, dist, WALK_SPEED * TICK_DT) else {
                        break;
                    };
                    let (dx, dz, _) = expected_step(1, 0, yaw, false);
                    p = at(p.x + dx, p.z + dz);
                }
                let d = p.planar_distance(&center);
                assert!((d - dist).abs() <= PLACEMENT_TOLERANCE, "{start:?} -> {d}");
                assert_eq!(d > INTERACT_RANGE, dist > INTERACT_RANGE);
            }
        }
    }
}
