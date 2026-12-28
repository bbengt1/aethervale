//! Live Milestone 1–5 integration and negative test scenarios against `aethervale-server`.

use crate::client::{HeadlessClient, NpcSpawn};
use crate::protocol::{
    class_max_hp, class_resource_type, class_start_resource, expected_step, fireball_damage,
    heroic_strike_damage, xp_to_next, CharacterAppearance, ClientMessage, EntitySnapshot,
    ServerMessage, Vec3, BAG_CAPACITY, BLESSING_OF_LIGHT_COOLDOWN_MS, CHAT_MAX_CHARS,
    CHAT_RATE_LIMIT_COUNT, FIREBALL_COOLDOWN_MS, FLASH_HEAL_COOLDOWN_MS, FROST_NOVA_COOLDOWN_MS,
    GCD_MS, HEROIC_STRIKE_COOLDOWN_MS, HOLY_BURN_COOLDOWN_MS, LOOT_ID_START,
    MAX_CHARACTERS_PER_ACCOUNT, MAX_FRAME_LEN, MAX_RESOURCE, NPC_ENTITY_ID_START,
    PLAYER_START_LEVEL, PLAYER_START_XP, PORTAL_Z1_TO_Z2, PORTAL_Z2_TO_Z1, PROTOCOL_VERSION,
    RUN_SPEED, SECOND_WIND_COOLDOWN_MS, SHIELD_WALL_COOLDOWN_MS, SPAWN_MAX_RADIUS,
    STARTER_NPC_COUNT, STARTER_ZONE_ID, TICK_DT, TIMBER_WOLF_XP, WHIRLWIND_COOLDOWN_MS,
    ZONE_1_ARRIVAL_POS, ZONE_1_PORTAL_POS, ZONE_2_ARRIVAL_POS, ZONE_2_ID, ZONE_2_NAME,
    ZONE_2_NPC_COUNT, ZONE_2_PORTAL_POS, ZONE_MAX_X, ZONE_MAX_Z, ZONE_MIN_X, ZONE_MIN_Z,
};
use crate::terrain::{HeightmapTerrain, TerrainSampler};
use std::time::{Duration, SystemTime, UNIX_EPOCH};
use tokio::time::Instant;

#[derive(Debug)]
pub struct ScenarioResult {
    pub name: &'static str,
    pub outcome: Result<(), String>,
    pub elapsed: Duration,
}

fn unique_suffix() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64 % 100_000)
        .unwrap_or(1)
}

fn find_entity(entities: &[EntitySnapshot], id: u64) -> Option<&EntitySnapshot> {
    entities.iter().find(|e| e.entity_id == id)
}

/// Scenario 1: Basic v0.2 handshake, login, initial stats/spawn bounds, and Ping/Pong keep-alive.
pub async fn handshake_login_ping(addr: &str) -> Result<(), String> {
    let name = format!("QaPing_{}", unique_suffix());
    let (mut client, info) = HeadlessClient::connect_and_login(addr, &name).await?;
    if info.zone_id != 1 {
        return Err(format!("expected zone_id 1, got {}", info.zone_id));
    }
    let expected_hp = class_max_hp("warrior", PLAYER_START_LEVEL);
    if info.class_id != "warrior"
        || info.level != PLAYER_START_LEVEL
        || info.xp != PLAYER_START_XP
        || info.hp != expected_hp
        || info.max_hp != expected_hp
        || info.resource_type != "rage"
        || info.resource != 0
        || info.max_resource != MAX_RESOURCE
        || info.xp_to_next != xp_to_next(PLAYER_START_LEVEL)
    {
        return Err(format!("unexpected initial character stats: {info:?}"));
    }
    let origin = Vec3 {
        x: 0.0,
        y: 0.0,
        z: 0.0,
    };
    let dist = info.position.planar_distance(&origin);
    if dist > SPAWN_MAX_RADIUS + 0.01 {
        return Err(format!(
            "initial spawn {:?} is {:.2}m from origin (max {:.2}m)",
            info.position, dist, SPAWN_MAX_RADIUS
        ));
    }
    if info.position.y.abs() > 1e-4 {
        return Err(format!("expected y=0.0 at spawn, got {}", info.position.y));
    }
    if !info.yaw.is_finite() {
        return Err(format!("non-finite initial yaw: {}", info.yaw));
    }
    let pong_tick = client.ping(42, 1_734_530_000_000).await?;
    if pong_tick < info.server_tick {
        return Err(format!(
            "server_tick went backwards: login={} pong={pong_tick}",
            info.server_tick
        ));
    }
    Ok(())
}

/// Scenario 2: Two-client Spawn, movement snapshots, ChatBroadcast (<250ms), and Despawn (<5s).
pub async fn two_client_walk_chat_despawn(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();
    let name_a = format!("QaA_{tag}");
    let name_b = format!("QaB_{tag}");

    let (mut a, info_a) = HeadlessClient::connect_and_login(addr, &name_a).await?;
    let (mut b, info_b) = HeadlessClient::connect_and_login(addr, &name_b).await?;

    if info_a.entity_id == info_b.entity_id {
        return Err(format!("duplicate entity_id {}", info_a.entity_id));
    }

    // Client A must receive Spawn for B (not self).
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Spawn {
            entity_id,
            kind,
            archetype,
            name,
            ..
        } if entity_id == info_b.entity_id
            && kind == "player"
            && archetype == "player"
            && name == name_b =>
        {
            Some(())
        }
        _ => None,
    })
    .await
    .map_err(|e| format!("Client A did not receive Spawn for B: {e}"))?;

    // Client B must receive Spawn for A.
    b.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Spawn {
            entity_id,
            kind,
            archetype,
            name,
            ..
        } if entity_id == info_a.entity_id
            && kind == "player"
            && archetype == "player"
            && name == name_a =>
        {
            Some(())
        }
        _ => None,
    })
    .await
    .map_err(|e| format!("Client B did not receive Spawn for A: {e}"))?;

    // Move Client A forward (yaw = 0 -> -Z) for 10 ticks at 20 Hz.
    let mut last_seq = 0;
    for _ in 0..10 {
        last_seq = a.send_move(1, 0, 0, 0.0, true).await?;
        tokio::time::sleep(Duration::from_millis(50)).await;
    }

    // Wait for WorldSnapshot on A with last_processed_seq == last_seq.
    let snap_a = a
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::WorldSnapshot {
                last_processed_seq,
                entities,
                ..
            } if last_processed_seq >= last_seq => Some(entities),
            _ => None,
        })
        .await
        .map_err(|e| format!("Client A missing WorldSnapshot for seq {last_seq}: {e}"))?;

    let ent_a = find_entity(&snap_a, info_a.entity_id)
        .ok_or_else(|| "Client A missing from its own WorldSnapshot".to_string())?;
    let dz = ent_a.position.z - info_a.position.z;
    if dz >= -0.5 {
        return Err(format!(
            "expected Client A to move along -Z, start={} end={}",
            info_a.position.z, ent_a.position.z
        ));
    }

    // Verify Client B also observes Client A's displaced position.
    b.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::WorldSnapshot { entities, .. } => {
            let ea = find_entity(&entities, info_a.entity_id)?;
            if (ea.position.z - info_a.position.z) < -0.5 {
                Some(())
            } else {
                None
            }
        }
        _ => None,
    })
    .await
    .map_err(|e| format!("Client B did not observe Client A movement: {e}"))?;

    // Zone chat from A -> both A and B receive ChatBroadcast within 250ms.
    let chat_text = format!("Hello Aethervale {tag}");
    let chat_start = Instant::now();
    a.send(&ClientMessage::ChatSend {
        channel: "zone".into(),
        text: chat_text.clone(),
    })
    .await?;

    a.recv_until(Duration::from_millis(250), |msg| match msg {
        ServerMessage::ChatBroadcast {
            channel,
            from_entity_id,
            from_name,
            text,
            ..
        } if channel == "zone"
            && from_entity_id == info_a.entity_id
            && from_name == name_a
            && text == chat_text =>
        {
            Some(())
        }
        _ => None,
    })
    .await
    .map_err(|e| format!("Sender A did not receive ChatBroadcast within 250ms: {e}"))?;

    b.recv_until(Duration::from_millis(250), |msg| match msg {
        ServerMessage::ChatBroadcast {
            channel,
            from_entity_id,
            from_name,
            text,
            ..
        } if channel == "zone"
            && from_entity_id == info_a.entity_id
            && from_name == name_a
            && text == chat_text =>
        {
            Some(())
        }
        _ => None,
    })
    .await
    .map_err(|e| {
        format!(
            "Receiver B did not receive ChatBroadcast within 250ms (elapsed {:?}): {e}",
            chat_start.elapsed()
        )
    })?;

    // Clean disconnect of B -> A must receive Despawn("disconnected") within 5s.
    drop(b);
    a.recv_until(Duration::from_secs(5), |msg| match msg {
        ServerMessage::Despawn { entity_id, reason }
            if entity_id == info_b.entity_id && reason == "disconnected" =>
        {
            Some(())
        }
        _ => None,
    })
    .await
    .map_err(|e| format!("Client A did not receive Despawn for B within 5s: {e}"))?;

    Ok(())
}

/// Scenario 3: Authoritative movement validation (anti-speed-hack flood, no ghost-running,
/// stale seq ignored silently, invalid MoveInput -> Error("bad_message") keep-open).
pub async fn movement_validation(addr: &str) -> Result<(), String> {
    let name = format!("QaMove_{}", unique_suffix());
    let (mut c, info) = HeadlessClient::connect_and_login(addr, &name).await?;

    // Anti-speed-hack: burst 30 MoveInput frames immediately without sleeping.
    let mut last_seq = 0;
    for _ in 0..30 {
        last_seq = c.send_move(1, 0, 0, 0.0, true).await?;
    }

    let snap = c
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::WorldSnapshot {
                last_processed_seq,
                entities,
                ..
            } if last_processed_seq >= last_seq => Some(entities),
            _ => None,
        })
        .await
        .map_err(|e| format!("missing snapshot after MoveInput flood: {e}"))?;

    let ent = find_entity(&snap, info.entity_id)
        .ok_or_else(|| "player missing from snapshot".to_string())?;
    let dist = ent.position.planar_distance(&info.position);
    let max_allowed = RUN_SPEED * TICK_DT * 4.0;
    if dist > max_allowed {
        return Err(format!(
            "speed-hack flood moved player {dist:.2}m (max allowed {max_allowed:.2}m)"
        ));
    }

    // No ghost-running: stop sending MoveInput for 200ms and verify speed drops to 0.0.
    tokio::time::sleep(Duration::from_millis(200)).await;
    c.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::WorldSnapshot { entities, .. } => {
            let e = find_entity(&entities, info.entity_id)?;
            if e.speed.abs() < 1e-4 {
                Some(())
            } else {
                None
            }
        }
        _ => None,
    })
    .await
    .map_err(|e| format!("player kept moving after MoveInput stopped (ghost-running): {e}"))?;

    if !(ZONE_MIN_X..=ZONE_MAX_X).contains(&ent.position.x)
        || !(ZONE_MIN_Z..=ZONE_MAX_Z).contains(&ent.position.z)
    {
        return Err(format!("entity escaped zone bounds: {:?}", ent.position));
    }

    // Stale seq ignored silently.
    c.send(&ClientMessage::MoveInput {
        seq: 1,
        forward: 1,
        strafe: 0,
        turn: 0,
        yaw: 0.0,
        run: true,
    })
    .await?;

    // Invalid MoveInput (forward = 2) -> Error("bad_message") and keep socket open.
    c.send(&ClientMessage::MoveInput {
        seq: last_seq + 1,
        forward: 2,
        strafe: 0,
        turn: 0,
        yaw: 0.0,
        run: true,
    })
    .await?;
    c.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "bad_message" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected Error(bad_message) for forward=2: {e}"))?;

    c.ping(99, 12345).await?;

    let (_, _, diag_back_speed) = expected_step(-1, 1, 0.0, true);
    if (diag_back_speed - 4.5).abs() > 1e-4 {
        return Err("internal expected_step mismatch".into());
    }

    Ok(())
}

/// Scenario 4: Chat validation (empty, bad channel, >256 chars, rate limit 5 msgs / 5 s).
pub async fn chat_limits(addr: &str) -> Result<(), String> {
    let name = format!("QaChat_{}", unique_suffix());
    let (mut c, _) = HeadlessClient::connect_and_login(addr, &name).await?;

    c.send(&ClientMessage::ChatSend {
        channel: "global".into(),
        text: "hello".into(),
    })
    .await?;
    c.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "bad_message" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected bad_message for invalid channel: {e}"))?;

    c.send(&ClientMessage::ChatSend {
        channel: "zone".into(),
        text: "   ".into(),
    })
    .await?;
    c.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "bad_message" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected bad_message for whitespace-only chat: {e}"))?;

    c.send(&ClientMessage::ChatSend {
        channel: "zone".into(),
        text: "a".repeat(CHAT_MAX_CHARS + 1),
    })
    .await?;
    c.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "chat_too_long" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected chat_too_long for 257-char chat: {e}"))?;

    for i in 1..=CHAT_RATE_LIMIT_COUNT {
        let text = format!("rate-test-{i}");
        c.send(&ClientMessage::ChatSend {
            channel: "zone".into(),
            text: text.clone(),
        })
        .await?;
        c.recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::ChatBroadcast { text: t, .. } if t == text => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected ChatBroadcast for message {i}/5: {e}"))?;
    }

    c.send(&ClientMessage::ChatSend {
        channel: "zone".into(),
        text: "rate-test-6-blocked".into(),
    })
    .await?;
    c.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "rate_limited" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected rate_limited on 6th chat message: {e}"))?;

    c.ping(101, 54321).await?;
    Ok(())
}

/// Scenario 5: Character name validation on v0.3 (too short, illegal chars, too long, case-insensitive duplicate).
pub async fn login_validation(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();
    let mut c = HeadlessClient::connect(addr).await?;
    c.handshake().await?;
    c.register_account(
        &format!("qaname1_{tag}@qa.aethervale.test"),
        "QaPassword123!",
    )
    .await?;

    for bad_name in ["ab", "bad name", "bad@name", "this_name_is_way_too_long_21"] {
        c.send(&ClientMessage::CharacterCreate {
            name: bad_name.into(),
            class_id: "warrior".into(),
            appearance: CharacterAppearance::default(),
        })
        .await?;
        let resp = c
            .recv(Duration::from_secs(2))
            .await?
            .ok_or_else(|| format!("server closed socket on invalid name '{bad_name}'"))?;
        match resp {
            ServerMessage::CharacterActionReject { action, reason }
                if action == "create" && reason == "name_invalid" => {}
            other => {
                return Err(format!(
                    "expected CharacterActionReject(create, name_invalid) for '{bad_name}', got {other:?}"
                ))
            }
        }
    }

    let valid = format!("QaName_{tag}");
    let created = c
        .create_character(&valid, "warrior", CharacterAppearance::default())
        .await?;
    c.enter_world(created.character_id).await?;

    let mut c2 = HeadlessClient::connect(addr).await?;
    c2.handshake().await?;
    c2.register_account(
        &format!("qaname2_{tag}@qa.aethervale.test"),
        "QaPassword123!",
    )
    .await?;
    c2.send(&ClientMessage::CharacterCreate {
        name: valid.to_lowercase(),
        class_id: "warrior".into(),
        appearance: CharacterAppearance::default(),
    })
    .await?;
    let resp = c2
        .recv(Duration::from_secs(2))
        .await?
        .ok_or_else(|| "server closed socket on name_taken".to_string())?;
    match resp {
        ServerMessage::CharacterActionReject { action, reason }
            if action == "create" && reason == "name_taken" => {}
        other => {
            return Err(format!(
                "expected CharacterActionReject(create, name_taken) for case-insensitive duplicate, got {other:?}"
            ))
        }
    }
    let c2_char = c2
        .create_character(
            &format!("QaName2_{tag}"),
            "warrior",
            CharacterAppearance::default(),
        )
        .await?;
    c2.enter_world(c2_char.character_id).await?;
    Ok(())
}

/// Scenario 6: Negative framing, v0.1 & unknown protocol_version rejection, malformed JSON/UTF-8, state violations.
pub async fn negative_protocol_and_framing(addr: &str) -> Result<(), String> {
    // 6a: Legacy protocol_version = 1..=4 AND unknown version = 99 -> HelloReject(supported_version: 5) + close.
    for bad_ver in [1u32, 2u32, 3u32, 4u32, 99u32] {
        let mut c = HeadlessClient::connect(addr).await?;
        c.send(&ClientMessage::Hello {
            protocol_version: bad_ver,
            client_version: "0.1.0-qa".into(),
        })
        .await?;
        let seen = c.expect_closed(Duration::from_secs(3)).await?;
        let got_reject = seen.iter().any(|m| {
            matches!(
                m,
                ServerMessage::HelloReject {
                    reason,
                    supported_version,
                } if reason == "unsupported_protocol_version" && *supported_version == PROTOCOL_VERSION
            )
        });
        if !got_reject {
            return Err(format!(
                "expected HelloReject(supported_version={PROTOCOL_VERSION}) for version {bad_ver}, saw {seen:?}"
            ));
        }
    }

    // 6b: 0-length frame -> server closes cleanly.
    {
        let mut c = HeadlessClient::connect(addr).await?;
        c.send_raw_bytes(&0u32.to_be_bytes()).await?;
        c.expect_closed(Duration::from_secs(3)).await?;
    }

    // 6c: Oversized frame (> 64 KiB header) -> server closes cleanly without crashing.
    {
        let mut c = HeadlessClient::connect(addr).await?;
        let huge = (MAX_FRAME_LEN as u32) + 1;
        c.send_raw_bytes(&huge.to_be_bytes()).await?;
        c.expect_closed(Duration::from_secs(3)).await?;
    }

    // 6d: Malformed JSON -> server closes cleanly.
    {
        let mut c = HeadlessClient::connect(addr).await?;
        c.send_raw_payload(b"{not valid json").await?;
        c.expect_closed(Duration::from_secs(3)).await?;
    }

    // 6e: Invalid UTF-8 -> server closes cleanly.
    {
        let mut c = HeadlessClient::connect(addr).await?;
        c.send_raw_payload(&[0xFF, 0xFE, 0xFD]).await?;
        c.expect_closed(Duration::from_secs(3)).await?;
    }

    // 6f: Non-Hello in Connected state -> Error("not_logged_in") + close.
    {
        let mut c = HeadlessClient::connect(addr).await?;
        c.send(&ClientMessage::AuthLogin {
            email: "early@qa.aethervale.test".into(),
            password: "QaPassword123!".into(),
        })
        .await?;
        let seen = c.expect_closed(Duration::from_secs(3)).await?;
        let got_err = seen
            .iter()
            .any(|m| matches!(m, ServerMessage::Error { code, .. } if code == "not_logged_in"));
        if !got_err {
            return Err(format!(
                "expected Error(not_logged_in) before close for pre-Hello AuthLogin, saw {seen:?}"
            ));
        }
    }

    // 6g: Lobby and gameplay messages in Handshaked state -> Error("not_logged_in") + keep open.
    {
        let mut c = HeadlessClient::connect(addr).await?;
        c.handshake().await?;
        for early_msg in [
            ClientMessage::CharacterList,
            ClientMessage::ChatSend {
                channel: "zone".into(),
                text: "too early".into(),
            },
        ] {
            c.send(&early_msg).await?;
            c.recv_until(Duration::from_secs(2), |msg| match msg {
                ServerMessage::Error { code, .. } if code == "not_logged_in" => Some(()),
                _ => None,
            })
            .await
            .map_err(|e| {
                format!("expected not_logged_in in Handshaked state for {early_msg:?}: {e}")
            })?;
        }
        c.ping(7, 777).await?;
    }

    handshake_login_ping(addr).await
}

/// Scenario 7: Silent network drop / idle timeout triggers Despawn("timeout") within idle_timeout + 2s.
pub async fn idle_timeout_despawn(addr: &str, idle_timeout_ms: u64) -> Result<(), String> {
    let tag = unique_suffix();
    let (mut observer, _) =
        HeadlessClient::connect_and_login(addr, &format!("QaObs_{tag}")).await?;
    let (silent, info_silent) =
        HeadlessClient::connect_and_login(addr, &format!("QaIdle_{tag}")).await?;

    observer
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Spawn { entity_id, .. } if entity_id == info_silent.entity_id => {
                Some(())
            }
            _ => None,
        })
        .await?;

    let deadline = Instant::now() + Duration::from_millis(idle_timeout_ms + 2_000);
    let mut last_ping = Instant::now();
    let mut nonce = 1u64;
    let mut despawned = false;

    while Instant::now() < deadline {
        if last_ping.elapsed() >= Duration::from_millis(1_500) {
            observer
                .send(&ClientMessage::Ping {
                    nonce,
                    client_time_ms: nonce,
                })
                .await?;
            nonce += 1;
            last_ping = Instant::now();
        }
        match observer.recv(Duration::from_millis(250)).await {
            Ok(Some(ServerMessage::Despawn { entity_id, reason }))
                if entity_id == info_silent.entity_id =>
            {
                if reason != "timeout" {
                    return Err(format!("expected Despawn reason 'timeout', got '{reason}'"));
                }
                despawned = true;
                break;
            }
            Ok(Some(_)) => {}
            Ok(None) => return Err("observer disconnected unexpectedly".into()),
            Err(_) => {}
        }
    }

    drop(silent);
    if !despawned {
        return Err(format!(
            "silent client {} did not despawn within {}ms + 2s",
            info_silent.entity_id, idle_timeout_ms
        ));
    }
    Ok(())
}

fn verify_starter_npc_roster(npcs: &[NpcSpawn]) -> Result<(), String> {
    if npcs.len() != STARTER_NPC_COUNT {
        return Err(format!(
            "expected {STARTER_NPC_COUNT} starter NPCs, got {}",
            npcs.len()
        ));
    }
    let mut dummies = 0;
    let mut wolves = 0;
    let mut boars = 0;
    let mut quest_givers = 0;
    let mut vendors = 0;
    let mut guards = 0;
    for npc in npcs {
        if npc.entity_id < NPC_ENTITY_ID_START {
            return Err(format!(
                "NPC '{}' entity_id {} < {}",
                npc.name, npc.entity_id, NPC_ENTITY_ID_START
            ));
        }
        if npc.hp > npc.max_hp {
            return Err(format!(
                "NPC '{}' hp {} exceeds max_hp {}",
                npc.name, npc.hp, npc.max_hp
            ));
        }
        if npc.state != "alive" && npc.state != "dead" {
            return Err(format!(
                "NPC '{}' has invalid state '{}'",
                npc.name, npc.state
            ));
        }
        match npc.archetype.as_str() {
            "training_dummy" => {
                if npc.max_hp != 200 || npc.level != 1 {
                    return Err(format!("unexpected Training Dummy stats: {npc:?}"));
                }
                dummies += 1;
            }
            "timber_wolf" => {
                if npc.max_hp != 60 || npc.level != 1 {
                    return Err(format!("unexpected Timber Wolf stats: {npc:?}"));
                }
                wolves += 1;
            }
            "wild_boar" => {
                if npc.max_hp != 90 || npc.level != 2 {
                    return Err(format!("unexpected Wild Boar stats: {npc:?}"));
                }
                boars += 1;
            }
            "quest_giver" => {
                if npc.max_hp != 500 || npc.level != 10 {
                    return Err(format!("unexpected Quest Giver stats: {npc:?}"));
                }
                quest_givers += 1;
            }
            "vendor" => {
                if npc.max_hp != 500 || npc.level != 10 {
                    return Err(format!("unexpected Vendor stats: {npc:?}"));
                }
                vendors += 1;
            }
            "guard" => {
                if npc.max_hp != 500 || npc.level != 10 {
                    return Err(format!("unexpected Guard stats: {npc:?}"));
                }
                guards += 1;
            }
            other => return Err(format!("unexpected NPC archetype '{other}'")),
        }
    }
    if dummies != 1 || wolves != 3 || boars != 2 || quest_givers != 1 || vendors != 1 || guards != 1
    {
        return Err(format!(
            "unexpected starter NPC roster counts: dummies={dummies}, wolves={wolves}, boars={boars}, quest_givers={quest_givers}, vendors={vendors}, guards={guards}"
        ));
    }
    Ok(())
}

/// Scenario 8 (M2): Combat negative rules (unknown_ability, invalid_target/PvP, out_of_range, on_cooldown).
pub async fn combat_negative_rules(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();
    let (mut a, info_a) =
        HeadlessClient::connect_and_login_as(addr, &format!("QaNegA_{tag}"), "mage").await?;
    let npcs = a
        .collect_npc_spawns(STARTER_NPC_COUNT, Duration::from_secs(3))
        .await?;
    verify_starter_npc_roster(&npcs)?;

    let (mut b, info_b) =
        HeadlessClient::connect_and_login_as(addr, &format!("QaNegB_{tag}"), "warrior").await?;

    let dummy = npcs
        .iter()
        .find(|n| n.archetype == "training_dummy")
        .ok_or_else(|| "training_dummy missing".to_string())?;
    let boar = npcs
        .iter()
        .find(|n| n.archetype == "wild_boar")
        .ok_or_else(|| "wild_boar missing".to_string())?;

    // 1. unknown_ability: bogus ID, removed M2-M4 legacy ID, and cross-class ability -> Error("unknown_ability").
    for bad_ability in ["meteor_swarm", "melee_strike", "heroic_strike"] {
        a.use_ability(bad_ability, Some(dummy.entity_id)).await?;
        a.recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "unknown_ability" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected unknown_ability for '{bad_ability}': {e}"))?;
    }

    // 2. Bogus target_id -> Error("invalid_target"), keep open.
    a.select_target(Some(9_999_999)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "invalid_target" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected invalid_target for bogus target_id: {e}"))?;

    // 3. PvP disabled -> damage ability on another player returns Error("invalid_target").
    a.use_ability("fireball", Some(info_b.entity_id)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "invalid_target" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected invalid_target for PvP fireball: {e}"))?;

    b.use_ability("heroic_strike", Some(info_a.entity_id))
        .await?;
    b.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "invalid_target" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected invalid_target for PvP heroic_strike: {e}"))?;

    // 4. Self-damage -> Error("invalid_target").
    a.use_ability("fireball", Some(info_a.entity_id)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "invalid_target" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected invalid_target for self-damage: {e}"))?;

    // 5. out_of_range: Warrior heroic_strike on Training Dummy (~11.3 m > 3.5 m) and Mage fireball on Wild Boar (> 30 m > 22 m).
    b.use_ability("heroic_strike", Some(dummy.entity_id))
        .await?;
    b.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "out_of_range" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected out_of_range for distant heroic_strike: {e}"))?;

    a.use_ability("fireball", Some(boar.entity_id)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "out_of_range" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected out_of_range for distant fireball: {e}"))?;

    // 6. insufficient_resource: Warrior starts at 0 Rage -> whirlwind (30 Rage) fails with insufficient_resource.
    b.use_ability("whirlwind", None).await?;
    b.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "insufficient_resource" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected insufficient_resource for 0-Rage whirlwind: {e}"))?;

    // 7. on_cooldown: cast fireball at dummy (in range), then immediately cast again (ability CD) and another spell (GCD).
    a.use_ability("fireball", Some(dummy.entity_id)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::AbilityCooldown {
            ability_id,
            cooldown_ms,
            gcd_ms,
            ..
        } if ability_id == "fireball"
            && cooldown_ms == FIREBALL_COOLDOWN_MS
            && gcd_ms == GCD_MS =>
        {
            Some(())
        }
        _ => None,
    })
    .await
    .map_err(|e| format!("expected AbilityCooldown(gcd_ms=1000) for initial fireball: {e}"))?;

    a.use_ability("fireball", Some(dummy.entity_id)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "on_cooldown" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected on_cooldown for immediate fireball recast: {e}"))?;

    a.use_ability("arcane_barrage", Some(dummy.entity_id))
        .await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "on_cooldown" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected on_cooldown for GCD-blocked arcane_barrage: {e}"))?;

    // Both connections remain healthy.
    a.ping(201, 20100).await?;
    b.ping(202, 20200).await?;
    Ok(())
}

/// Helper: kill a targeted NPC as a Warrior using `heroic_strike` (and `second_wind` when injured),
/// respecting the 1.0 s GCD and returning the `ProgressionUpdate` received on kill.
async fn fight_and_kill_npc(
    client: &mut HeadlessClient,
    self_id: u64,
    npc: &NpcSpawn,
    heal_verified: &mut bool,
) -> Result<(u32, u32, u32, u32, bool), String> {
    // Walk within melee range of the wolf so heroic_strike connects and the wolf aggros.
    client
        .walk_within_range(self_id, npc.position, 2.8, 220)
        .await?;
    client.select_target(Some(npc.entity_id)).await?;

    let mut next_gcd = Instant::now();
    let mut next_melee = Instant::now();
    let mut next_heal = Instant::now();
    let mut last_ping = Instant::now();
    let mut ping_nonce = 500u64;

    let mut npc_dead = false;
    let mut progression: Option<(u32, u32, u32, u32, bool)> = None;
    let deadline = Instant::now() + Duration::from_secs(20);

    while Instant::now() < deadline && (!npc_dead || progression.is_none()) {
        if last_ping.elapsed() >= Duration::from_millis(1_500) {
            client
                .send(&ClientMessage::Ping {
                    nonce: ping_nonce,
                    client_time_ms: ping_nonce,
                })
                .await?;
            ping_nonce += 1;
            last_ping = Instant::now();
        }

        match client.recv(Duration::from_millis(150)).await? {
            None => return Err("connection closed mid-combat".into()),
            Some(ServerMessage::CombatEvent {
                target_id,
                kind,
                ability_id,
                ..
            }) => {
                if target_id == npc.entity_id && kind == "death" {
                    npc_dead = true;
                }
                if target_id == self_id && kind == "heal" && ability_id == "second_wind" {
                    *heal_verified = true;
                }
            }
            Some(ServerMessage::ProgressionUpdate {
                entity_id,
                level,
                xp,
                xp_to_next,
                max_hp,
                leveled_up,
            }) if entity_id == self_id => {
                progression = Some((level, xp, xp_to_next, max_hp, leveled_up));
            }
            Some(ServerMessage::WorldSnapshot { entities, .. }) if !npc_dead => {
                let me = find_entity(&entities, self_id);
                let target = find_entity(&entities, npc.entity_id);
                if let (Some(me), Some(target)) = (me, target) {
                    if target.state == "dead" {
                        npc_dead = true;
                        continue;
                    }
                    let dist = me.position.planar_distance(&target.position);
                    let now = Instant::now();
                    if me.hp < me.max_hp && now >= next_heal && now >= next_gcd {
                        client.use_ability("second_wind", None).await?;
                        next_heal =
                            now + Duration::from_millis(u64::from(SECOND_WIND_COOLDOWN_MS) + 150);
                        next_gcd = now + Duration::from_millis(u64::from(GCD_MS) + 150);
                    } else if dist <= 3.2 && now >= next_melee && now >= next_gcd {
                        client.use_ability("heroic_strike", None).await?;
                        next_melee =
                            now + Duration::from_millis(u64::from(HEROIC_STRIKE_COOLDOWN_MS) + 150);
                        next_gcd = now + Duration::from_millis(u64::from(GCD_MS) + 150);
                    } else if dist > 3.0 {
                        let yaw = me.position.yaw_toward(&target.position);
                        client.send_move(1, 0, 0, yaw, true).await?;
                    }
                }
            }
            Some(_) => {}
        }
    }

    if !npc_dead {
        return Err(format!(
            "NPC {} ({}) did not die within 20s",
            npc.name, npc.entity_id
        ));
    }
    let prog = progression.ok_or_else(|| {
        format!(
            "missing ProgressionUpdate after killing {} ({})",
            npc.name, npc.entity_id
        )
    })?;

    // Verify dead NPC remains in WorldSnapshot with state = "dead", hp = 0 (no Despawn churn).
    client
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::WorldSnapshot { entities, .. } => {
                let dead = find_entity(&entities, npc.entity_id)?;
                if dead.state == "dead" && dead.hp == 0 && dead.target_id.is_none() {
                    Some(())
                } else {
                    None
                }
            }
            _ => None,
        })
        .await
        .map_err(|e| {
            format!(
                "dead NPC {} missing or not state='dead'/hp=0 in snapshot: {e}",
                npc.entity_id
            )
        })?;

    Ok(prog)
}

/// Scenario 9 (M2): Starter NPC roster, targeting, melee/ranged/heal abilities, wolf kills, XP & level-up.
pub async fn npc_roster_and_combat_progression(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();
    let (mut c, info) = HeadlessClient::connect_and_login(addr, &format!("QaCombat_{tag}")).await?;
    let npcs = c
        .collect_npc_spawns(STARTER_NPC_COUNT, Duration::from_secs(3))
        .await?;
    verify_starter_npc_roster(&npcs)?;

    let dummy = npcs
        .iter()
        .find(|n| n.archetype == "training_dummy")
        .ok_or_else(|| "training_dummy missing".to_string())?
        .clone();
    let wolves: Vec<NpcSpawn> = npcs
        .iter()
        .filter(|n| n.archetype == "timber_wolf")
        .cloned()
        .collect();

    // Select Training Dummy and verify WorldSnapshot reflects target_id.
    c.select_target(Some(dummy.entity_id)).await?;
    c.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::WorldSnapshot { entities, .. } => {
            let me = find_entity(&entities, info.entity_id)?;
            if me.target_id == Some(dummy.entity_id) {
                Some(())
            } else {
                None
            }
        }
        _ => None,
    })
    .await
    .map_err(|e| format!("WorldSnapshot did not reflect TargetSelect on dummy: {e}"))?;

    // Walk into melee range of Training Dummy and cast heroic_strike using selected target (target_id: None).
    c.walk_within_range(info.entity_id, dummy.position, 2.5, 100)
        .await?;
    c.use_ability("heroic_strike", None).await?;
    let mut got_melee_cd = false;
    let mut got_melee_dmg = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline && (!got_melee_cd || !got_melee_dmg) {
        match c.recv(Duration::from_millis(500)).await? {
            Some(ServerMessage::AbilityCooldown {
                ability_id,
                cooldown_ms,
                gcd_ms,
                ..
            }) if ability_id == "heroic_strike"
                && cooldown_ms == HEROIC_STRIKE_COOLDOWN_MS
                && gcd_ms == GCD_MS =>
            {
                got_melee_cd = true;
            }
            Some(ServerMessage::CombatEvent {
                source_id,
                target_id,
                ability_id,
                kind,
                amount,
                ..
            }) if source_id == info.entity_id
                && target_id == dummy.entity_id
                && ability_id == "heroic_strike"
                && kind == "damage"
                && amount == heroic_strike_damage(1) =>
            {
                got_melee_dmg = true;
            }
            Some(_) => {}
            None => return Err("connection closed during heroic_strike check".into()),
        }
    }
    if !got_melee_cd || !got_melee_dmg {
        return Err(format!(
            "heroic_strike check incomplete: got_cd={got_melee_cd}, got_dmg={got_melee_dmg}"
        ));
    }

    // Kill all 3 Timber Wolves (3 * 35 XP = 105 XP -> Level 2 with 5 XP, Warrior max_hp = 156).
    let mut heal_verified = false;
    for (idx, wolf) in wolves.iter().enumerate() {
        let (level, xp, next_xp, max_hp, leveled_up) =
            fight_and_kill_npc(&mut c, info.entity_id, wolf, &mut heal_verified).await?;
        let kill_num = (idx + 1) as u32;
        if kill_num < 3 {
            let expected_xp = kill_num * TIMBER_WOLF_XP;
            if level != 1 || xp != expected_xp || next_xp != xp_to_next(1) || leveled_up {
                return Err(format!(
                    "unexpected progression after wolf #{kill_num}: level={level} xp={xp}/{next_xp} leveled_up={leveled_up}"
                ));
            }
        } else {
            let expected_carry = 3 * TIMBER_WOLF_XP - xp_to_next(1);
            let expected_l2_hp = class_max_hp("warrior", 2);
            if level != 2
                || xp != expected_carry
                || next_xp != xp_to_next(2)
                || max_hp != expected_l2_hp
                || !leveled_up
            {
                return Err(format!(
                    "expected level-up to L2 (xp={expected_carry}/200, max_hp={expected_l2_hp}) after 3rd wolf, got level={level} xp={xp}/{next_xp} max_hp={max_hp} leveled_up={leveled_up}"
                ));
            }
        }
    }

    // Ensure second_wind works after GCD even if wolves didn't land a hit before dying.
    if !heal_verified {
        tokio::time::sleep(Duration::from_millis(u64::from(GCD_MS) + 150)).await;
        c.use_ability("second_wind", None).await?;
        c.recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::AbilityCooldown {
                ability_id,
                cooldown_ms,
                gcd_ms,
                ..
            } if ability_id == "second_wind"
                && cooldown_ms == SECOND_WIND_COOLDOWN_MS
                && gcd_ms == GCD_MS =>
            {
                Some(())
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("expected AbilityCooldown for second_wind: {e}"))?;
    }

    // Clear target and confirm target_id == None in WorldSnapshot.
    c.select_target(None).await?;
    c.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::WorldSnapshot { entities, .. } => {
            let me = find_entity(&entities, info.entity_id)?;
            if me.target_id.is_none() {
                Some(())
            } else {
                None
            }
        }
        _ => None,
    })
    .await
    .map_err(|e| format!("WorldSnapshot did not clear target_id after TargetSelect(null): {e}"))?;

    Ok(())
}

/// Scenario 10 (M2): Character position persists across clean disconnect + case-insensitive reconnect.
pub async fn persistence_across_reconnect(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();
    let name = format!("QaPers_{tag}");
    let dest = Vec3 {
        x: -12.0,
        y: 0.0,
        z: 0.0,
    };

    let (mut c, info) = HeadlessClient::connect_and_login(addr, &name).await?;
    let reached = c.walk_within_range(info.entity_id, dest, 1.5, 120).await?;

    // Stop moving and read settled position from WorldSnapshot.
    tokio::time::sleep(Duration::from_millis(100)).await;
    let snap = c.next_snapshot(Duration::from_secs(2)).await?;
    let saved_pos = find_entity(&snap, info.entity_id)
        .map(|e| e.position)
        .unwrap_or(reached);

    // Clean disconnect -> server persists character on Leave.
    drop(c);
    tokio::time::sleep(Duration::from_millis(300)).await;

    // Reconnect with lowercase variant to verify case-insensitive CharacterStore lookup.
    let (_c2, info2) = HeadlessClient::connect_and_login(addr, &name.to_lowercase()).await?;
    let drift = info2.position.planar_distance(&saved_pos);
    if drift > 0.5 {
        return Err(format!(
            "persisted position mismatch after reconnect: saved={saved_pos:?}, loaded={:?} (drift={drift:.2}m)",
            info2.position
        ));
    }
    if info2.level != info.level || info2.xp != info.xp || info2.max_hp != info.max_hp {
        return Err(format!(
            "persisted stats mismatch after reconnect: before={info:?}, after={info2:?}"
        ));
    }
    Ok(())
}

/// Tolerance (meters) for live authoritative `Position.y` vs `protocol/terrain/zone_1_heightmap.{r16,json}`.
const TERRAIN_LIVE_TOLERANCE_M: f32 = 0.01;

fn assert_y_matches_terrain(
    terrain: &dyn TerrainSampler,
    label: &str,
    pos: Vec3,
) -> Result<(), String> {
    let expected = terrain.height_at(pos.x, pos.z);
    let diff = (pos.y - expected).abs();
    if !pos.y.is_finite() || diff > TERRAIN_LIVE_TOLERANCE_M {
        return Err(format!(
            "{label} elevation mismatch at ({:.2}, {:.2}): expected y={expected:.4}, got y={:.4} (diff={diff:.4}m > {TERRAIN_LIVE_TOLERANCE_M}m)",
            pos.x, pos.z, pos.y
        ));
    }
    Ok(())
}

/// Scenario 11 (M3): Authoritative terrain elevation sync for NPC spawns, player hill/pond movement, and persisted reconnect.
pub async fn terrain_elevation_sync(addr: &str) -> Result<(), String> {
    let terrain = HeightmapTerrain::zone_1();
    let tag = unique_suffix();
    let name = format!("QaTerr_{tag}");

    let (mut c, info) = HeadlessClient::connect_and_login(addr, &name).await?;
    assert_y_matches_terrain(&terrain, "player initial spawn", info.position)?;

    // Collect all 6 starter NPCs and verify every Spawn.position.y matches Zone 1 terrain.
    let npcs = c
        .collect_npc_spawns(STARTER_NPC_COUNT, Duration::from_secs(3))
        .await?;
    let mut elevated_npcs = 0usize;
    for npc in &npcs {
        assert_y_matches_terrain(
            &terrain,
            &format!("NPC '{}' (id={}) spawn", npc.name, npc.entity_id),
            npc.position,
        )?;
        if npc.position.y.abs() > 0.5 {
            elevated_npcs += 1;
        }
    }
    if elevated_npcs < 5 {
        return Err(format!(
            "expected at least 5 of {} starter NPCs on non-zero hill elevation, got {elevated_npcs}",
            STARTER_NPC_COUNT
        ));
    }

    // Verify WorldSnapshot entities also report authoritative terrain height.
    let snap = c.next_snapshot(Duration::from_secs(2)).await?;
    for entity in &snap {
        assert_y_matches_terrain(
            &terrain,
            &format!("WorldSnapshot entity {}", entity.entity_id),
            entity.position,
        )?;
    }

    // Walk onto the eastern hill slope (safe from hostile NPC aggro) and assert non-zero y > 1.0 m.
    let hill_dest = Vec3 {
        x: 24.0,
        y: 0.0,
        z: 0.0,
    };
    let hill_pos = c
        .walk_within_range(info.entity_id, hill_dest, 1.5, 160)
        .await?;
    assert_y_matches_terrain(&terrain, "player on eastern hill", hill_pos)?;
    if hill_pos.y <= 0.5 {
        return Err(format!(
            "expected positive hill elevation (> 0.5m) at {:?}, got y={:.4}",
            hill_pos, hill_pos.y
        ));
    }

    // Walk to the sunken pond basin bank (safe from hostile NPC aggro) and assert negative y < 0.0 m.
    let pond_dest = Vec3 {
        x: -18.0,
        y: 0.0,
        z: 6.0,
    };
    let pond_pos = c
        .walk_within_range(info.entity_id, pond_dest, 1.5, 260)
        .await?;
    assert_y_matches_terrain(&terrain, "player at pond bank", pond_pos)?;
    if pond_pos.y >= 0.0 {
        return Err(format!(
            "expected sunken pond bank elevation (< 0.0m) at {:?}, got y={:.4}",
            pond_pos, pond_pos.y
        ));
    }

    // Clean disconnect and reconnect: persisted position must remain snapped to terrain_height(x, z).
    drop(c);
    tokio::time::sleep(Duration::from_millis(300)).await;
    let (_c2, info2) = HeadlessClient::connect_and_login(addr, &name).await?;
    assert_y_matches_terrain(&terrain, "player persisted reconnect", info2.position)?;
    if info2.position.y >= 0.0 {
        return Err(format!(
            "expected persisted pond bank elevation (< 0.0m) after reconnect, got {:?}",
            info2.position
        ));
    }

    Ok(())
}

/// Scenario 12 (M4): Account registration, login, logout, negative validation, non-enumeration,
/// single-session enforcement, and Authenticated-state gameplay rejection.
pub async fn auth_register_login_negative(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();
    let email = format!("QaAuth_{tag}@Example.COM");
    let email_lower = email.to_ascii_lowercase();
    let password = "StrongPassword123!";

    let mut c1 = HeadlessClient::connect(addr).await?;
    c1.handshake().await?;

    // Invalid email rejection
    for bad_email in ["", "not-an-email", "@missing.com", "no-domain@"] {
        c1.send(&ClientMessage::AuthRegister {
            email: bad_email.into(),
            password: password.into(),
        })
        .await?;
        let resp = c1
            .recv(Duration::from_secs(3))
            .await?
            .ok_or_else(|| format!("server closed on invalid email '{bad_email}'"))?;
        match resp {
            ServerMessage::AuthReject { reason } if reason == "invalid_email" => {}
            other => {
                return Err(format!(
                    "expected AuthReject(invalid_email) for '{bad_email}', got {other:?}"
                ))
            }
        }
    }

    // Weak password rejection (< 8 chars)
    c1.send(&ClientMessage::AuthRegister {
        email: email.clone(),
        password: "short77".into(),
    })
    .await?;
    match c1
        .recv(Duration::from_secs(3))
        .await?
        .ok_or_else(|| "server closed on weak_password".to_string())?
    {
        ServerMessage::AuthReject { reason } if reason == "weak_password" => {}
        other => return Err(format!("expected AuthReject(weak_password), got {other:?}")),
    }

    // Unknown email login -> generic invalid_credentials (non-enumeration)
    c1.send(&ClientMessage::AuthLogin {
        email: format!("nobody_{tag}@qa.aethervale.test"),
        password: password.into(),
    })
    .await?;
    match c1
        .recv(Duration::from_secs(10))
        .await?
        .ok_or_else(|| "server closed on unknown email login".to_string())?
    {
        ServerMessage::AuthReject { reason } if reason == "invalid_credentials" => {}
        other => {
            return Err(format!(
                "expected AuthReject(invalid_credentials) for unknown email, got {other:?}"
            ))
        }
    }

    // Valid registration -> AuthOk with normalized lowercase email & empty roster
    let auth = c1.register_account(&email, password).await?;
    // protocol/messages.md stores emails as entered (trimmed) and matches them
    // case-insensitively via email_lower, so AuthOk.email may keep the
    // registered casing. Require the same address ignoring case.
    if auth.email.to_ascii_lowercase() != email_lower {
        return Err(format!(
            "expected AuthOk email matching '{email}' case-insensitively, got '{}'",
            auth.email
        ));
    }
    if auth.max_characters as usize != MAX_CHARACTERS_PER_ACCOUNT {
        return Err(format!(
            "expected max_characters == {MAX_CHARACTERS_PER_ACCOUNT}, got {}",
            auth.max_characters
        ));
    }
    if !auth.characters.is_empty() {
        return Err(format!(
            "expected empty character list on new account, got {:?}",
            auth.characters
        ));
    }

    // Gameplay message while Authenticated (not yet InWorld) -> Error("not_logged_in") + keep open
    c1.send(&ClientMessage::ChatSend {
        channel: "zone".into(),
        text: "lobby chat should fail".into(),
    })
    .await?;
    c1.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "not_logged_in" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected not_logged_in for Authenticated ChatSend: {e}"))?;

    // Second client tests duplicate email, wrong password, and single active session enforcement
    let mut c2 = HeadlessClient::connect(addr).await?;
    c2.handshake().await?;

    c2.send(&ClientMessage::AuthRegister {
        email: email.to_ascii_uppercase(),
        password: password.into(),
    })
    .await?;
    match c2
        .recv(Duration::from_secs(10))
        .await?
        .ok_or_else(|| "server closed on duplicate email".to_string())?
    {
        ServerMessage::AuthReject { reason } if reason == "email_taken" => {}
        other => return Err(format!("expected AuthReject(email_taken), got {other:?}")),
    }

    c2.send(&ClientMessage::AuthLogin {
        email: email.clone(),
        password: "WrongPassword999!".into(),
    })
    .await?;
    match c2
        .recv(Duration::from_secs(10))
        .await?
        .ok_or_else(|| "server closed on wrong password".to_string())?
    {
        ServerMessage::AuthReject { reason } if reason == "invalid_credentials" => {}
        other => {
            return Err(format!(
                "expected AuthReject(invalid_credentials) for wrong password, got {other:?}"
            ))
        }
    }

    c2.send(&ClientMessage::AuthLogin {
        email: email.clone(),
        password: password.into(),
    })
    .await?;
    match c2
        .recv(Duration::from_secs(10))
        .await?
        .ok_or_else(|| "server closed on account_already_logged_in".to_string())?
    {
        ServerMessage::AuthReject { reason } if reason == "account_already_logged_in" => {}
        other => {
            return Err(format!(
                "expected AuthReject(account_already_logged_in), got {other:?}"
            ))
        }
    }

    // c1 logs out -> c2 can now log in cleanly
    c1.logout_account().await?;
    let auth2 = c2.login_account(&email, password).await?;
    if auth2.account_id != auth.account_id {
        return Err(format!(
            "expected same account_id {}, got {}",
            auth.account_id, auth2.account_id
        ));
    }
    Ok(())
}

/// Scenario 13 (M4): Character CRUD, appearance validation, 5-character cap, cross-account
/// IDOR isolation (`not_found`), and slot freeing after delete.
pub async fn character_crud_and_five_cap(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();
    let mut a = HeadlessClient::connect(addr).await?;
    a.handshake().await?;
    a.register_account(
        &format!("qacrud_a_{tag}@qa.aethervale.test"),
        "QaPassword123!",
    )
    .await?;

    // Invalid appearance rejected (color index > 5)
    a.send(&ClientMessage::CharacterCreate {
        name: format!("BadApp_{tag}"),
        class_id: "warrior".into(),
        appearance: CharacterAppearance {
            primary_color: 6,
            accent_color: 0,
        },
    })
    .await?;
    match a
        .recv(Duration::from_secs(3))
        .await?
        .ok_or_else(|| "server closed on invalid_appearance".to_string())?
    {
        ServerMessage::CharacterActionReject { action, reason }
            if action == "create" && reason == "invalid_appearance" => {}
        other => {
            return Err(format!(
                "expected CharacterActionReject(create, invalid_appearance), got {other:?}"
            ))
        }
    }

    // Create 5 characters with varied appearances
    let mut created_ids = Vec::with_capacity(MAX_CHARACTERS_PER_ACCOUNT);
    for i in 0..MAX_CHARACTERS_PER_ACCOUNT {
        let app = CharacterAppearance {
            primary_color: (i as u8) % 6,
            accent_color: ((i as u8) + 1) % 6,
        };
        let cname = format!("QaCap{i}_{tag}");
        let summary = a.create_character(&cname, "warrior", app).await?;
        if summary.name != cname || summary.appearance != app {
            return Err(format!(
                "character summary mismatch for {cname}: got {summary:?}"
            ));
        }
        created_ids.push(summary.character_id);
    }

    let (max_chars, list) = a.list_characters().await?;
    if max_chars as usize != MAX_CHARACTERS_PER_ACCOUNT || list.len() != MAX_CHARACTERS_PER_ACCOUNT
    {
        return Err(format!(
            "expected {MAX_CHARACTERS_PER_ACCOUNT} characters, got max={max_chars} len={}",
            list.len()
        ));
    }

    // 6th character must be rejected with max_characters_reached
    a.send(&ClientMessage::CharacterCreate {
        name: format!("QaCap6_{tag}"),
        class_id: "warrior".into(),
        appearance: CharacterAppearance::default(),
    })
    .await?;
    match a
        .recv(Duration::from_secs(3))
        .await?
        .ok_or_else(|| "server closed on max_characters_reached".to_string())?
    {
        ServerMessage::CharacterActionReject { action, reason }
            if action == "create" && reason == "max_characters_reached" => {}
        other => {
            return Err(format!(
                "expected CharacterActionReject(create, max_characters_reached), got {other:?}"
            ))
        }
    }

    // Cross-account IDOR protection: Account B cannot delete or enter world with Account A's character
    let mut b = HeadlessClient::connect(addr).await?;
    b.handshake().await?;
    b.register_account(
        &format!("qacrud_b_{tag}@qa.aethervale.test"),
        "QaPassword123!",
    )
    .await?;

    let victim_id = created_ids[0];
    b.send(&ClientMessage::CharacterDelete {
        character_id: victim_id,
    })
    .await?;
    match b
        .recv(Duration::from_secs(3))
        .await?
        .ok_or_else(|| "server closed on cross-account CharacterDelete".to_string())?
    {
        ServerMessage::CharacterActionReject { action, reason }
            if action == "delete" && reason == "not_found" => {}
        other => {
            return Err(format!(
                "expected CharacterActionReject(delete, not_found) for cross-account IDOR, got {other:?}"
            ))
        }
    }

    b.send(&ClientMessage::CharacterEnterWorld {
        character_id: victim_id,
    })
    .await?;
    match b
        .recv(Duration::from_secs(3))
        .await?
        .ok_or_else(|| "server closed on cross-account CharacterEnterWorld".to_string())?
    {
        ServerMessage::CharacterActionReject { action, reason }
            if action == "enter_world" && reason == "not_found" => {}
        other => {
            return Err(format!(
                "expected CharacterActionReject(enter_world, not_found) for cross-account IDOR, got {other:?}"
            ))
        }
    }

    // Account A deletes slot #5 -> frees a slot -> can create a replacement 5th character
    let deleted_id = created_ids[4];
    a.delete_character(deleted_id).await?;
    let (_, list_after_del) = a.list_characters().await?;
    if list_after_del.len() != MAX_CHARACTERS_PER_ACCOUNT - 1 {
        return Err(format!(
            "expected {} characters after delete, got {}",
            MAX_CHARACTERS_PER_ACCOUNT - 1,
            list_after_del.len()
        ));
    }

    let replacement = a
        .create_character(
            &format!("QaCapNew_{tag}"),
            "mage",
            CharacterAppearance {
                primary_color: 5,
                accent_color: 2,
            },
        )
        .await?;
    if replacement.character_id == deleted_id {
        return Err("replacement character unexpectedly reused deleted character_id".into());
    }
    Ok(())
}

/// Scenario 14 (M4): In-world character switching via `ReturnToCharacterSelect`, appearance
/// replication on `Spawn`, `Despawn("returned_to_character_select")` to observers, and per-character
/// position persistence.
pub async fn character_switch_and_persistence(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();
    let (mut observer, _) =
        HeadlessClient::connect_and_login(addr, &format!("QaSwObs_{tag}")).await?;

    let mut player = HeadlessClient::connect(addr).await?;
    player.handshake().await?;
    player
        .register_account(
            &format!("qaswitch_{tag}@qa.aethervale.test"),
            "QaPassword123!",
        )
        .await?;

    let app_a = CharacterAppearance {
        primary_color: 1,
        accent_color: 4,
    };
    let app_b = CharacterAppearance {
        primary_color: 5,
        accent_color: 2,
    };
    let char_a = player
        .create_character(&format!("QaSwA_{tag}"), "warrior", app_a)
        .await?;
    let char_b = player
        .create_character(&format!("QaSwB_{tag}"), "mage", app_b)
        .await?;

    // Enter world with Char A
    let info_a = player.enter_world(char_a.character_id).await?;
    if info_a.character_id != char_a.character_id || info_a.appearance != app_a {
        return Err(format!(
            "LoginOk mismatch for Char A: got id={} app={:?}",
            info_a.character_id, info_a.appearance
        ));
    }

    // Observer must receive Spawn for Char A carrying app_a
    observer
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::Spawn {
                entity_id,
                appearance,
                ..
            } if entity_id == info_a.entity_id => Some(appearance),
            _ => None,
        })
        .await
        .and_then(|seen_app| {
            if seen_app == Some(app_a) {
                Ok(())
            } else {
                Err(format!(
                    "expected Observer Spawn for Char A to have appearance {app_a:?}, got {seen_app:?}"
                ))
            }
        })?;

    // Walk Char A to a distinct position away from origin
    let target = Vec3 {
        x: 16.0,
        y: 0.0,
        z: 0.0,
    };
    let moved_a = player
        .walk_within_range(info_a.entity_id, target, 2.0, 80)
        .await?;
    if moved_a.x < 10.0 {
        return Err(format!(
            "Char A did not walk far enough before switching: {moved_a:?}"
        ));
    }

    // ReturnToCharacterSelect -> observer sees Despawn("returned_to_character_select")
    let (_, roster) = player.return_to_character_select().await?;
    if roster.len() != 2 {
        return Err(format!(
            "expected 2 characters in ReturnedToCharacterSelect, got {}",
            roster.len()
        ));
    }

    observer
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::Despawn { entity_id, reason }
                if entity_id == info_a.entity_id && reason == "returned_to_character_select" =>
            {
                Some(())
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("observer missed Despawn(returned_to_character_select): {e}"))?;

    // Enter world with Char B on the same TCP connection -> verify appearance on LoginOk & Observer Spawn
    let info_b = player.enter_world(char_b.character_id).await?;
    if info_b.character_id != char_b.character_id || info_b.appearance != app_b {
        return Err(format!(
            "LoginOk mismatch for Char B: got id={} app={:?}",
            info_b.character_id, info_b.appearance
        ));
    }

    observer
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::Spawn {
                entity_id,
                appearance,
                ..
            } if entity_id == info_b.entity_id => Some(appearance),
            _ => None,
        })
        .await
        .and_then(|seen_app| {
            if seen_app == Some(app_b) {
                Ok(())
            } else {
                Err(format!(
                    "expected Observer Spawn for Char B to have appearance {app_b:?}, got {seen_app:?}"
                ))
            }
        })?;

    // Switch back to Char A and confirm its moved position persisted independently of Char B
    player.return_to_character_select().await?;
    let info_a2 = player.enter_world(char_a.character_id).await?;
    let drift = info_a2.position.planar_distance(&moved_a);
    if drift > 1.5 {
        return Err(format!(
            "Char A position did not persist across character switch: saved {moved_a:?}, restored {:?} (drift {drift:.2}m)",
            info_a2.position
        ));
    }
    Ok(())
}

/// Scenario 15 (M5): Class creation validation (`invalid_class`), all 3 classes' stat/resource
/// curves on `LoginOk` & remote `Spawn`, cross-class ability rejection, Warrior Rage build/spend,
/// and 1.0 s GCD enforcement.
pub async fn classes_creation_validation_and_resources(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();
    let (mut observer, _) =
        HeadlessClient::connect_and_login_as(addr, &format!("QaClsObs_{tag}"), "warrior").await?;

    let mut player = HeadlessClient::connect(addr).await?;
    player.handshake().await?;
    player
        .register_account(&format!("qacls_{tag}@qa.aethervale.test"), "QaPassword123!")
        .await?;

    // Invalid class_id must be rejected with CharacterActionReject("create", "invalid_class")
    player
        .send(&ClientMessage::CharacterCreate {
            name: format!("QaBadCls_{tag}"),
            class_id: "paladin".into(),
            appearance: CharacterAppearance::default(),
        })
        .await?;
    match player
        .recv(Duration::from_secs(3))
        .await?
        .ok_or_else(|| "server closed on invalid_class".to_string())?
    {
        ServerMessage::CharacterActionReject { action, reason }
            if action == "create" && reason == "invalid_class" => {}
        other => {
            return Err(format!(
                "expected CharacterActionReject(create, invalid_class), got {other:?}"
            ))
        }
    }

    // Create Warrior, Mage, and Cleric and verify each class's LoginOk + Observer Spawn + cross-class rejection
    let classes = [
        ("warrior", format!("QaWar_{tag}"), "fireball"),
        ("mage", format!("QaMag_{tag}"), "smite"),
        ("cleric", format!("QaCle_{tag}"), "heroic_strike"),
    ];

    let mut warrior_id = 0u64;
    for (cls, cname, wrong_ability) in &classes {
        let created = player
            .create_character(cname, cls, CharacterAppearance::default())
            .await?;
        if created.class_id != *cls {
            return Err(format!(
                "CharacterCreated mismatch for {cname}: expected class_id '{cls}', got '{}'",
                created.class_id
            ));
        }
        if *cls == "warrior" {
            warrior_id = created.character_id;
        }

        let info = player.enter_world(created.character_id).await?;
        let exp_hp = class_max_hp(cls, 1);
        let exp_res_type = class_resource_type(cls);
        let exp_res = class_start_resource(cls);
        if info.class_id != *cls
            || info.hp != exp_hp
            || info.max_hp != exp_hp
            || info.resource_type != exp_res_type
            || info.resource != exp_res
            || info.max_resource != MAX_RESOURCE
        {
            return Err(format!(
                "LoginOk class stats mismatch for {cls}: got hp={}/{} res={}:{}/{}",
                info.hp, info.max_hp, info.resource_type, info.resource, info.max_resource
            ));
        }

        // Observer sees Spawn carrying class_id and resource metadata
        observer
            .recv_until(Duration::from_secs(3), |msg| match msg {
                ServerMessage::Spawn {
                    entity_id,
                    class_id,
                    resource_type,
                    resource,
                    max_resource,
                    ..
                } if entity_id == info.entity_id => {
                    Some((class_id, resource_type, resource, max_resource))
                }
                _ => None,
            })
            .await
            .and_then(|(s_cls, s_rt, s_r, s_mr)| {
                if s_cls.as_deref() == Some(*cls)
                    && s_rt.as_deref() == Some(exp_res_type)
                    && s_r == Some(exp_res)
                    && s_mr == Some(MAX_RESOURCE)
                {
                    Ok(())
                } else {
                    Err(format!(
                        "Observer Spawn mismatch for {cls}: got class={s_cls:?} res={s_rt:?}:{s_r:?}/{s_mr:?}"
                    ))
                }
            })?;

        // Cross-class ability must fail with unknown_ability
        player.use_ability(wrong_ability, None).await?;
        player
            .recv_until(Duration::from_secs(2), |msg| match msg {
                ServerMessage::Error { code, .. } if code == "unknown_ability" => Some(()),
                _ => None,
            })
            .await
            .map_err(|e| {
                format!("expected unknown_ability for {cls} casting {wrong_ability}: {e}")
            })?;

        player.return_to_character_select().await?;
    }

    // Re-enter as Warrior: verify 0 Rage -> whirlwind rejected -> build Rage via 2x heroic_strike -> whirlwind spends 30 Rage
    let war_info = player.enter_world(warrior_id).await?;
    let npcs = player
        .collect_npc_spawns(STARTER_NPC_COUNT, Duration::from_secs(3))
        .await?;
    let dummy = npcs
        .iter()
        .find(|n| n.archetype == "training_dummy")
        .ok_or_else(|| "training_dummy missing".to_string())?;

    player.use_ability("whirlwind", None).await?;
    player
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "insufficient_resource" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected insufficient_resource for 0-Rage whirlwind: {e}"))?;

    player
        .walk_within_range(war_info.entity_id, dummy.position, 2.5, 100)
        .await?;
    for strike in 0..2 {
        if strike > 0 {
            tokio::time::sleep(Duration::from_millis(
                u64::from(HEROIC_STRIKE_COOLDOWN_MS) + 150,
            ))
            .await;
        }
        player
            .use_ability("heroic_strike", Some(dummy.entity_id))
            .await?;
        player
            .recv_until(Duration::from_secs(2), |msg| match msg {
                ServerMessage::AbilityCooldown { ability_id, .. }
                    if ability_id == "heroic_strike" =>
                {
                    Some(())
                }
                _ => None,
            })
            .await?;
    }

    // Wait out GCD, then cast whirlwind (costs 30 Rage, we have 40 Rage)
    tokio::time::sleep(Duration::from_millis(u64::from(GCD_MS) + 150)).await;
    player.use_ability("whirlwind", None).await?;
    player
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::AbilityCooldown {
                ability_id,
                cooldown_ms,
                gcd_ms,
                ..
            } if ability_id == "whirlwind"
                && cooldown_ms == WHIRLWIND_COOLDOWN_MS
                && gcd_ms == GCD_MS =>
            {
                Some(())
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("expected AbilityCooldown for whirlwind after building Rage: {e}"))?;

    // Immediately casting second_wind within the 1.0 s GCD must fail with on_cooldown
    player.use_ability("second_wind", None).await?;
    player
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "on_cooldown" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected on_cooldown for GCD-blocked second_wind: {e}"))?;

    Ok(())
}

/// Walk `self_id` until it is within `stop_dist` meters of a live, alive Timber Wolf, tracking the
/// wolf's current `WorldSnapshot` position (wolves patrol and may have moved since `Spawn`).
/// Prefers `preferred_id` when it is alive, otherwise any alive wolf from `wolf_ids`.
/// Returns the entity id of the wolf that was approached.
async fn approach_live_wolf(
    client: &mut HeadlessClient,
    self_id: u64,
    preferred_id: u64,
    wolf_ids: &[u64],
    stop_dist: f32,
) -> Result<u64, String> {
    let deadline = Instant::now() + Duration::from_secs(20);
    loop {
        let entities = client.next_snapshot(Duration::from_secs(2)).await?;
        let alive = |e: &&EntitySnapshot| e.state == "alive" && e.hp > 0;
        let wolf = find_entity(&entities, preferred_id)
            .filter(|e| alive(e))
            .or_else(|| {
                wolf_ids
                    .iter()
                    .filter_map(|id| find_entity(&entities, *id))
                    .find(alive)
            });
        if let (Some(me), Some(wolf)) = (find_entity(&entities, self_id), wolf) {
            let wolf_id = wolf.entity_id;
            let wolf_pos = wolf.position;
            if me.position.planar_distance(&wolf_pos) <= stop_dist {
                return Ok(wolf_id);
            }
            // Walk toward the live position; bounded steps so we re-sample a moving wolf often.
            let _ = client
                .walk_within_range(self_id, wolf_pos, stop_dist * 0.6, 12)
                .await;
        }
        if Instant::now() >= deadline {
            return Err(format!(
                "could not get within {stop_dist:.1} m of a live Timber Wolf within 20 s"
            ));
        }
    }
}

/// Scenario 16 (M5): Status effects, AoE, root, DoT, and co-op ally healing:
/// - Warrior `shield_wall` buff in `WorldSnapshot.effects`
/// - Mage `frost_nova` AoE damage + `"frozen"` root on NPC
/// - Cleric `holy_burn` `"burning"` DoT ticks + `flash_heal` out-of-range check & co-op ally heal +
///   `blessing_of_light` `"blessed"` HoT on ally.
pub async fn combat_effects_aoe_root_dot_and_coop_heal(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();

    // 1. Warrior: build 20+ Rage on dummy -> cast shield_wall -> verify WorldSnapshot.effects
    let (mut war, war_info) =
        HeadlessClient::connect_and_login_as(addr, &format!("QaEffW_{tag}"), "warrior").await?;
    let npcs = war
        .collect_npc_spawns(STARTER_NPC_COUNT, Duration::from_secs(3))
        .await?;
    let dummy = npcs
        .iter()
        .find(|n| n.archetype == "training_dummy")
        .ok_or_else(|| "training_dummy missing".to_string())?;
    let wolf = npcs
        .iter()
        .find(|n| n.archetype == "timber_wolf")
        .ok_or_else(|| "timber_wolf missing".to_string())?;

    war.walk_within_range(war_info.entity_id, dummy.position, 2.5, 100)
        .await?;
    war.use_ability("heroic_strike", Some(dummy.entity_id))
        .await?;
    war.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::AbilityCooldown { ability_id, .. } if ability_id == "heroic_strike" => {
            Some(())
        }
        _ => None,
    })
    .await?;

    tokio::time::sleep(Duration::from_millis(u64::from(GCD_MS) + 150)).await;
    war.use_ability("shield_wall", None).await?;
    war.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::AbilityCooldown {
            ability_id,
            cooldown_ms,
            ..
        } if ability_id == "shield_wall" && cooldown_ms == SHIELD_WALL_COOLDOWN_MS => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected AbilityCooldown for shield_wall: {e}"))?;

    war.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::WorldSnapshot { entities, .. } => {
            let me = find_entity(&entities, war_info.entity_id)?;
            me.effects
                .iter()
                .any(|e| e.id == "shield_wall" && e.remaining_ms > 0)
                .then_some(())
        }
        _ => None,
    })
    .await
    .map_err(|e| format!("shield_wall effect missing from WorldSnapshot: {e}"))?;

    // 2. Mage: frost_nova near a Timber Wolf applies "frozen" root
    let (mut mage, mage_info) =
        HeadlessClient::connect_and_login_as(addr, &format!("QaEffM_{tag}"), "mage").await?;
    // Timber Wolves patrol (`ADR-0018`), so chase the wolf's live `WorldSnapshot` position
    // instead of its `Spawn` position, and re-check right before casting so it is well inside
    // `frost_nova`'s 6 m AoE radius.
    let wolf_ids: Vec<u64> = npcs
        .iter()
        .filter(|n| n.archetype == "timber_wolf")
        .map(|n| n.entity_id)
        .collect();
    let wolf_id = approach_live_wolf(
        &mut mage,
        mage_info.entity_id,
        wolf.entity_id,
        &wolf_ids,
        2.5,
    )
    .await?;
    mage.use_ability("frost_nova", None).await?;
    mage.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::AbilityCooldown {
            ability_id,
            cooldown_ms,
            ..
        } if ability_id == "frost_nova" && cooldown_ms == FROST_NOVA_COOLDOWN_MS => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected AbilityCooldown for frost_nova: {e}"))?;

    mage.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::WorldSnapshot { entities, .. } => {
            let w = find_entity(&entities, wolf_id)?;
            w.effects
                .iter()
                .any(|e| e.id == "frozen" && e.remaining_ms > 0)
                .then_some(())
        }
        _ => None,
    })
    .await
    .map_err(|e| format!("frozen root effect missing from wolf WorldSnapshot: {e}"))?;

    // 3. Cleric: holy_burn DoT ticks on Training Dummy + co-op ally flash_heal (OOR + in-range) & blessing_of_light HoT
    let (mut cleric, cleric_info) =
        HeadlessClient::connect_and_login_as(addr, &format!("QaEffC_{tag}"), "cleric").await?;
    let (mut ally, ally_info) =
        HeadlessClient::connect_and_login_as(addr, &format!("QaEffA_{tag}"), "warrior").await?;

    // Cast holy_burn on Training Dummy (~11.3 m <= 18 m) and verify dot_tick arrives (~2 s)
    cleric
        .use_ability("holy_burn", Some(dummy.entity_id))
        .await?;
    cleric
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::AbilityCooldown {
                ability_id,
                cooldown_ms,
                ..
            } if ability_id == "holy_burn" && cooldown_ms == HOLY_BURN_COOLDOWN_MS => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected AbilityCooldown for holy_burn: {e}"))?;

    cleric
        .recv_until(Duration::from_secs(4), |msg| match msg {
            ServerMessage::CombatEvent {
                source_id,
                target_id,
                kind,
                ..
            } if source_id == cleric_info.entity_id
                && target_id == dummy.entity_id
                && kind == "dot_tick" =>
            {
                Some(())
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("expected burning dot_tick CombatEvent on dummy: {e}"))?;

    // Move ally > 20 m away in two hops, keeping Cleric alive with pings so it never hits the 5 s idle timeout.
    cleric.ping(501, 1000).await?;
    ally.walk_within_range(
        ally_info.entity_id,
        Vec3 {
            x: 13.0,
            y: 0.0,
            z: 0.0,
        },
        2.0,
        80,
    )
    .await?;
    cleric.ping(502, 2000).await?;
    ally.walk_within_range(
        ally_info.entity_id,
        Vec3 {
            x: 26.0,
            y: 0.0,
            z: 0.0,
        },
        2.0,
        80,
    )
    .await?;
    cleric
        .use_ability("flash_heal", Some(ally_info.entity_id))
        .await?;
    cleric
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "out_of_range" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected out_of_range for distant ally flash_heal: {e}"))?;

    // Move ally back within 10 m -> Cleric flash_heal + blessing_of_light heal & buff ally
    cleric.ping(503, 3000).await?;
    ally.walk_within_range(
        ally_info.entity_id,
        Vec3 {
            x: 13.0,
            y: 0.0,
            z: 0.0,
        },
        2.0,
        80,
    )
    .await?;
    cleric.ping(504, 4000).await?;
    ally.walk_within_range(
        ally_info.entity_id,
        Vec3 {
            x: 3.0,
            y: 0.0,
            z: 0.0,
        },
        2.0,
        80,
    )
    .await?;
    cleric
        .use_ability("flash_heal", Some(ally_info.entity_id))
        .await?;
    cleric
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::AbilityCooldown {
                ability_id,
                cooldown_ms,
                ..
            } if ability_id == "flash_heal" && cooldown_ms == FLASH_HEAL_COOLDOWN_MS => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected AbilityCooldown for co-op ally flash_heal: {e}"))?;

    tokio::time::sleep(Duration::from_millis(u64::from(GCD_MS) + 150)).await;
    cleric
        .use_ability("blessing_of_light", Some(ally_info.entity_id))
        .await?;
    cleric
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::AbilityCooldown {
                ability_id,
                cooldown_ms,
                ..
            } if ability_id == "blessing_of_light"
                && cooldown_ms == BLESSING_OF_LIGHT_COOLDOWN_MS =>
            {
                Some(())
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("expected AbilityCooldown for blessing_of_light: {e}"))?;

    // Verify ally receives at least one hot_tick CombatEvent
    cleric
        .recv_until(Duration::from_secs(4), |msg| match msg {
            ServerMessage::CombatEvent {
                source_id,
                target_id,
                kind,
                ..
            } if source_id == cleric_info.entity_id
                && target_id == ally_info.entity_id
                && kind == "hot_tick" =>
            {
                Some(())
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("expected blessed hot_tick CombatEvent on ally: {e}"))?;

    // Quick liveness check for fireball damage formula coverage
    mage.use_ability("fireball", Some(dummy.entity_id)).await?;
    let _ = fireball_damage(1);

    Ok(())
}

/// Scenario 17 (M7): Authoritative loot drops, ownership/range enforcement, bag/equip/unequip/use/drop, and persistence.
pub async fn loot_inventory_and_equipment(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();
    let email = format!("qa_m7_{tag}@example.com");
    let password = "QaM7Password123!";
    let char_name = format!("QaM7M_{tag}");

    let mut killer = HeadlessClient::connect(addr).await?;
    killer.handshake().await?;
    let _ = killer.register_account(&email, password).await?;
    let created = killer
        .create_character(&char_name, "mage", CharacterAppearance::default())
        .await?;
    let killer_info = killer.enter_world(created.character_id).await?;

    // 1. Initial InventorySync on LoginOk must be empty with base Mage max_hp.
    let initial_inv = killer
        .expect_inventory_sync(Duration::from_secs(3))
        .await
        .map_err(|e| format!("missing initial InventorySync after LoginOk: {e}"))?;
    let base_max_hp = class_max_hp("mage", killer_info.level);
    if initial_inv.gold != 0
        || initial_inv.bag_capacity != BAG_CAPACITY
        || !initial_inv.bag.is_empty()
        || initial_inv.equipment.weapon.is_some()
        || initial_inv.equipment.head.is_some()
        || initial_inv.equipment.chest.is_some()
        || initial_inv.equipment.trinket.is_some()
        || initial_inv.stats.max_hp != base_max_hp
        || initial_inv.stats.bonus_hp != 0
        || initial_inv.stats.bonus_power != 0
        || initial_inv.stats.bonus_armor != 0
    {
        return Err(format!("unexpected initial InventorySync: {initial_inv:?}"));
    }

    // Collect starter NPCs (sent immediately after LoginOk + InventorySync) and pick a Timber Wolf.
    let npcs = killer
        .collect_npc_spawns(STARTER_NPC_COUNT, Duration::from_secs(3))
        .await?;
    let wolf = npcs
        .iter()
        .find(|n| n.archetype == "timber_wolf")
        .ok_or("no timber_wolf in starter NPC roster")?
        .clone();

    // 2. Negative inventory checks on empty bag/equipment.
    killer.loot_pickup(LOOT_ID_START + 999_999).await?;
    killer
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "loot_not_found" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected loot_not_found for bogus loot_id: {e}"))?;

    killer.item_equip(0).await?;
    killer
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "empty_slot" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected empty_slot on ItemEquip(0): {e}"))?;

    killer.item_unequip("weapon").await?;
    killer
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "empty_slot" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected empty_slot on ItemUnequip(weapon): {e}"))?;

    killer.item_use(0).await?;
    killer
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "empty_slot" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected empty_slot on ItemUse(0): {e}"))?;

    killer.item_drop(0).await?;
    killer
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "empty_slot" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected empty_slot on ItemDrop(0): {e}"))?;

    killer.item_equip(BAG_CAPACITY).await?;
    killer
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "bad_message" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected bad_message on out-of-range bag_slot: {e}"))?;

    // Connect a second player (bystander) to verify 30 s loot exclusivity.
    let (mut bystander, bystander_info) =
        HeadlessClient::connect_and_login_as(addr, &format!("QaM7B_{tag}"), "warrior").await?;
    let _ = bystander
        .expect_inventory_sync(Duration::from_secs(2))
        .await?;

    // Wait until the chosen wolf is alive (in case a prior scenario just killed it).
    let wolf_pos = killer
        .recv_until(Duration::from_secs(16), |msg| match msg {
            ServerMessage::WorldSnapshot { entities, .. } => {
                let w = find_entity(&entities, wolf.entity_id)?;
                (w.state == "alive" && w.hp > 0).then_some(w.position)
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("wolf did not become alive: {e}"))?;

    // Walk Mage within 10 m of the wolf's live position (well outside 5 m loot pickup range, and
    // inside 22 m Fireball range even if the patrolling wolf moves across its <= 8 m loop).
    bystander.ping(701, 1000).await?;
    let _ = killer
        .walk_within_range(killer_info.entity_id, wolf_pos, 10.0, 200)
        .await?;

    // 3. Kill the Timber Wolf and capture LootSpawn.
    struct ObservedLoot {
        loot_id: u64,
        owner_id: u64,
        position: Vec3,
        gold: u64,
        items: Vec<(String, u32)>,
    }
    let mut loot_drop: Option<ObservedLoot> = None;
    let kill_deadline = Instant::now() + Duration::from_secs(25);
    let mut ping_nonce = 702u64;
    while loot_drop.is_none() && Instant::now() < kill_deadline {
        bystander.ping(ping_nonce, 1000).await?;
        ping_nonce += 1;
        killer.use_ability("fireball", Some(wolf.entity_id)).await?;
        let step_deadline = Instant::now() + Duration::from_millis(2_150);
        while Instant::now() < step_deadline {
            let rem = step_deadline.saturating_duration_since(Instant::now());
            match killer.recv(rem).await {
                Ok(Some(ServerMessage::LootSpawn {
                    loot_id,
                    owner_entity_id,
                    position,
                    gold,
                    items,
                })) if owner_entity_id == killer_info.entity_id => {
                    let item_pairs = items
                        .into_iter()
                        .map(|it| (it.item_id, it.quantity))
                        .collect();
                    loot_drop = Some(ObservedLoot {
                        loot_id,
                        owner_id: owner_entity_id,
                        position,
                        gold,
                        items: item_pairs,
                    });
                    break;
                }
                Ok(Some(_)) => {}
                Ok(None) => return Err("killer disconnected during wolf kill".into()),
                Err(_) => break,
            }
        }
    }

    let ObservedLoot {
        loot_id,
        owner_id,
        position: loot_pos,
        gold: loot_gold,
        items: loot_items,
    } = loot_drop.ok_or("did not receive LootSpawn after killing timber_wolf")?;
    if loot_id < LOOT_ID_START {
        return Err(format!(
            "expected loot_id >= {LOOT_ID_START}, got {loot_id}"
        ));
    }
    if owner_id != killer_info.entity_id {
        return Err(format!(
            "expected loot owner {}, got {owner_id}",
            killer_info.entity_id
        ));
    }
    if !(3..=6).contains(&loot_gold) {
        return Err(format!(
            "timber_wolf gold out of [3..=6] range: {loot_gold}"
        ));
    }
    if !loot_items
        .iter()
        .any(|(id, qty)| id == "wolf_pelt" && *qty == 1)
        || loot_items.len() != 2
    {
        return Err(format!(
            "expected 1x wolf_pelt + 1 bonus item from timber_wolf, got {loot_items:?}"
        ));
    }

    // 4. Bystander walks within 3.5 m and attempts to steal -> not_loot_owner.
    killer.ping(750, 2000).await?;
    bystander
        .walk_within_range(bystander_info.entity_id, loot_pos, 3.5, 220)
        .await?;
    bystander.loot_pickup(loot_id).await?;
    bystander
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "not_loot_owner" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected not_loot_owner for bystander LootPickup: {e}"))?;
    drop(bystander);

    // 5. Killer attempts out-of-range LootPickup (> 5 m) -> out_of_range.
    let current_killer_pos = killer
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::WorldSnapshot { entities, .. } => {
                find_entity(&entities, killer_info.entity_id).map(|e| e.position)
            }
            _ => None,
        })
        .await?;
    if current_killer_pos.planar_distance(&loot_pos) <= 5.5 {
        killer
            .walk_within_range(
                killer_info.entity_id,
                Vec3 {
                    x: 0.0,
                    y: 0.0,
                    z: 0.0,
                },
                2.5,
                200,
            )
            .await?;
    }
    killer.loot_pickup(loot_id).await?;
    killer
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "out_of_range" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected out_of_range for distant LootPickup: {e}"))?;

    // 6. Killer walks within 3.5 m and loots -> InventorySync + LootDespawn("looted").
    killer
        .walk_within_range(killer_info.entity_id, loot_pos, 3.5, 220)
        .await?;
    killer.loot_pickup(loot_id).await?;

    let mut post_loot_inv = None;
    let mut got_despawn = false;
    let loot_deadline = Instant::now() + Duration::from_secs(3);
    while (post_loot_inv.is_none() || !got_despawn) && Instant::now() < loot_deadline {
        let rem = loot_deadline.saturating_duration_since(Instant::now());
        match killer.recv(rem).await? {
            Some(ServerMessage::InventorySync {
                gold,
                bag_capacity,
                bag,
                equipment,
                stats,
            }) => {
                post_loot_inv = Some(crate::client::InventoryState {
                    gold,
                    bag_capacity,
                    bag,
                    equipment,
                    stats,
                });
            }
            Some(ServerMessage::LootDespawn {
                loot_id: despawned_id,
                reason,
            }) if despawned_id == loot_id && reason == "looted" => {
                got_despawn = true;
            }
            Some(_) => {}
            None => return Err("killer disconnected during LootPickup".into()),
        }
    }
    let inv = post_loot_inv.ok_or("missing InventorySync after LootPickup")?;
    if !got_despawn {
        return Err("missing LootDespawn(reason=looted) after LootPickup".into());
    }
    if inv.gold != loot_gold {
        return Err(format!(
            "expected gold={loot_gold} after loot, got {}",
            inv.gold
        ));
    }

    // 7. Non-equippable / non-consumable checks on guaranteed wolf_pelt.
    let pelt_slot = inv
        .bag
        .iter()
        .find(|s| s.item_id == "wolf_pelt")
        .ok_or("wolf_pelt missing from bag after LootPickup")?
        .slot;
    killer.item_equip(pelt_slot).await?;
    killer
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "cannot_equip" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected cannot_equip on wolf_pelt: {e}"))?;

    killer.item_use(pelt_slot).await?;
    killer
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "cannot_use_item" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected cannot_use_item on wolf_pelt: {e}"))?;

    // 8. Exercise bonus item (equip/unequip/re-equip for gear, or use for potion).
    let mut expected_equipped_weapon: Option<String> = None;
    let mut expected_equipped_chest: Option<String> = None;
    if let Some(gear) = inv.bag.iter().find(|s| {
        matches!(
            s.item_id.as_str(),
            "wolfhide_jerkin" | "apprentice_ash_staff" | "runed_frost_staff"
        )
    }) {
        let gear_slot = gear.slot;
        let gear_id = gear.item_id.clone();
        let equip_slot_name = if gear_id == "wolfhide_jerkin" {
            "chest"
        } else {
            "weapon"
        };
        killer.item_equip(gear_slot).await?;
        let eq_inv = killer
            .expect_inventory_sync(Duration::from_secs(2))
            .await
            .map_err(|e| format!("missing InventorySync after ItemEquip({gear_id}): {e}"))?;
        if eq_inv.stats.bonus_hp == 0 || eq_inv.stats.max_hp <= base_max_hp {
            return Err(format!(
                "expected bonus_hp > 0 after equipping {gear_id}, got {:?}",
                eq_inv.stats
            ));
        }

        // Unequip and verify stats revert.
        killer.item_unequip(equip_slot_name).await?;
        let uneq_inv = killer
            .expect_inventory_sync(Duration::from_secs(2))
            .await
            .map_err(|e| {
                format!("missing InventorySync after ItemUnequip({equip_slot_name}): {e}")
            })?;
        if uneq_inv.stats.bonus_hp != 0 {
            return Err(format!(
                "expected bonus_hp == 0 after unequip, got {:?}",
                uneq_inv.stats
            ));
        }

        // Re-equip so equipped gear persistence is also verified below.
        let returned_slot = uneq_inv
            .bag
            .iter()
            .find(|s| s.item_id == gear_id)
            .ok_or("unequipped gear missing from bag")?
            .slot;
        killer.item_equip(returned_slot).await?;
        let _ = killer.expect_inventory_sync(Duration::from_secs(2)).await?;
        if equip_slot_name == "weapon" {
            expected_equipped_weapon = Some(gear_id);
        } else {
            expected_equipped_chest = Some(gear_id);
        }
    } else if let Some(potion) = inv.bag.iter().find(|s| s.item_id == "minor_healing_potion") {
        killer.item_use(potion.slot).await?;
        let mut got_heal = false;
        let mut got_sync = false;
        let use_deadline = Instant::now() + Duration::from_secs(3);
        while (!got_heal || !got_sync) && Instant::now() < use_deadline {
            let rem = use_deadline.saturating_duration_since(Instant::now());
            match killer.recv(rem).await? {
                Some(ServerMessage::CombatEvent {
                    source_id,
                    ability_id,
                    kind,
                    ..
                }) if source_id == killer_info.entity_id
                    && ability_id == "minor_healing_potion"
                    && kind == "heal" =>
                {
                    got_heal = true;
                }
                Some(ServerMessage::InventorySync { .. }) => {
                    got_sync = true;
                }
                Some(_) => {}
                None => return Err("killer disconnected during ItemUse".into()),
            }
        }
        if !got_heal || !got_sync {
            return Err(format!(
                "expected CombatEvent(heal) + InventorySync after potion use (got_heal={got_heal}, got_sync={got_sync})"
            ));
        }
    }

    // 9. Persistence across ReturnToCharacterSelect -> CharacterEnterWorld.
    killer.return_to_character_select().await?;
    let _ = killer.enter_world(created.character_id).await?;
    let persisted_inv = killer
        .expect_inventory_sync(Duration::from_secs(3))
        .await
        .map_err(|e| format!("missing InventorySync after re-entering world: {e}"))?;
    if persisted_inv.gold != loot_gold {
        return Err(format!(
            "persisted gold mismatch: expected {loot_gold}, got {}",
            persisted_inv.gold
        ));
    }
    let persisted_pelt = persisted_inv
        .bag
        .iter()
        .find(|s| s.item_id == "wolf_pelt")
        .ok_or("wolf_pelt did not persist across ReturnToCharacterSelect")?;
    if persisted_inv.equipment.weapon != expected_equipped_weapon
        || persisted_inv.equipment.chest != expected_equipped_chest
    {
        return Err(format!(
            "persisted equipment mismatch: expected weapon={expected_equipped_weapon:?} chest={expected_equipped_chest:?}, got {:?}",
            persisted_inv.equipment
        ));
    }

    // 10. ItemDrop removes wolf_pelt cleanly and emits InventorySync.
    killer.item_drop(persisted_pelt.slot).await?;
    let after_drop = killer
        .expect_inventory_sync(Duration::from_secs(2))
        .await
        .map_err(|e| format!("missing InventorySync after ItemDrop: {e}"))?;
    if after_drop.bag.iter().any(|s| s.item_id == "wolf_pelt") {
        return Err("wolf_pelt still in bag after ItemDrop".into());
    }

    Ok(())
}

/// Scenario 18 (Milestone 10): Friendly NPCs (Captain Aldric & Merchant Mara) are
/// invulnerable to hostile abilities (`invalid_target`), reject wrong-role actions
/// (`invalid_target`), and enforce the 5.0 m planar interact range (`out_of_range`).
pub async fn friendly_npcs_invulnerable_and_range(addr: &str) -> Result<(), String> {
    let suffix = unique_suffix();
    let name = format!("M10Rng{suffix}");
    let (mut client, info) = HeadlessClient::connect_and_login_as(addr, &name, "mage").await?;

    let npcs = client.collect_npc_spawns(8, Duration::from_secs(3)).await?;
    let aldric = npcs
        .iter()
        .find(|n| n.archetype == "quest_giver")
        .ok_or_else(|| "quest_giver (Captain Aldric) missing from starter spawns".to_string())?;
    let mara = npcs
        .iter()
        .find(|n| n.archetype == "vendor")
        .ok_or_else(|| "vendor (Merchant Mara) missing from starter spawns".to_string())?;

    if aldric.hp != 500 || aldric.state != "alive" {
        return Err(format!(
            "Captain Aldric expected hp=500 alive, got hp={} state={}",
            aldric.hp, aldric.state
        ));
    }
    if mara.hp != 500 || mara.state != "alive" {
        return Err(format!(
            "Merchant Mara expected hp=500 alive, got hp={} state={}",
            mara.hp, mara.state
        ));
    }

    // At default spawn (0, 0), both (-4.5, -3.5) and (4.5, -3.5) are 5.70 m away (> 5.0 m).
    client
        .quest_accept(aldric.entity_id, "training_grounds")
        .await?;
    client
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "out_of_range" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected out_of_range for QuestAccept from spawn: {e}"))?;

    client.vendor_catalog_request(mara.entity_id).await?;
    client
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "out_of_range" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected out_of_range for VendorCatalogRequest from spawn: {e}"))?;

    // Walk within 3.0 m of Captain Aldric -> hostile ability rejected with invalid_target,
    // and VendorCatalogRequest on a quest_giver rejected with invalid_target.
    client
        .walk_within_range(info.entity_id, aldric.position, 3.0, 120)
        .await?;
    client
        .use_ability("fireball", Some(aldric.entity_id))
        .await?;
    client
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "invalid_target" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected invalid_target attacking Captain Aldric: {e}"))?;

    client.vendor_catalog_request(aldric.entity_id).await?;
    client
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "invalid_target" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| {
            format!("expected invalid_target requesting vendor catalog from Aldric: {e}")
        })?;

    // Walk within 3.0 m of Merchant Mara -> hostile ability rejected with invalid_target,
    // and QuestAccept on a vendor rejected with invalid_target.
    client
        .walk_within_range(info.entity_id, mara.position, 3.0, 160)
        .await?;
    client.use_ability("fireball", Some(mara.entity_id)).await?;
    client
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "invalid_target" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected invalid_target attacking Merchant Mara: {e}"))?;

    client
        .quest_accept(mara.entity_id, "training_grounds")
        .await?;
    client
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "invalid_target" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected invalid_target accepting quest from Mara: {e}"))?;

    Ok(())
}

/// Scenario 19 (Milestone 10): Full quest lifecycle (`available` -> `in_progress` ->
/// `QuestAbandon` reset -> re-accept -> `ready`), persistence across reconnect,
/// reward delivery (`40 XP`, `10 gold`, `2x minor_healing_potion`), and duplicate
/// turn-in / re-accept rejection.
pub async fn quest_lifecycle_abandon_and_persistence(addr: &str) -> Result<(), String> {
    let suffix = unique_suffix();
    let name = format!("M10Qst{suffix}");
    let (mut client, info) = HeadlessClient::connect_and_login_as(addr, &name, "mage").await?;

    // Initial QuestSync arrives right after LoginOk + InventorySync.
    let initial_quests = client.expect_quest_sync(Duration::from_secs(3)).await?;
    if initial_quests.len() != 5 {
        return Err(format!(
            "expected 5 quests in initial QuestSync, got {}",
            initial_quests.len()
        ));
    }
    for qid in ["training_grounds", "cull_the_pack", "tusk_trouble"] {
        let q = initial_quests
            .iter()
            .find(|q| q.quest_id == qid)
            .ok_or_else(|| format!("missing starter quest '{qid}'"))?;
        if q.status != "available" || q.progress != 0 {
            return Err(format!(
                "quest '{qid}' expected available 0/N, got {} {}/{}",
                q.status, q.progress, q.required
            ));
        }
    }

    let npcs = client.collect_npc_spawns(8, Duration::from_secs(3)).await?;
    let aldric = npcs
        .iter()
        .find(|n| n.archetype == "quest_giver")
        .ok_or_else(|| "Captain Aldric missing".to_string())?;
    let dummy = npcs
        .iter()
        .find(|n| n.archetype == "training_dummy")
        .ok_or_else(|| "Training Dummy missing".to_string())?;

    // Walk within 3.0 m of Captain Aldric and test unknown quest rejection.
    client
        .walk_within_range(info.entity_id, aldric.position, 3.0, 120)
        .await?;
    client
        .quest_accept(aldric.entity_id, "nonexistent_quest")
        .await?;
    client
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "quest_not_found" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected quest_not_found for bogus quest_id: {e}"))?;

    // Accept training_grounds -> in_progress 0/3.
    client
        .quest_accept(aldric.entity_id, "training_grounds")
        .await?;
    let qs = client.expect_quest_sync(Duration::from_secs(2)).await?;
    let tg = qs
        .iter()
        .find(|q| q.quest_id == "training_grounds")
        .ok_or_else(|| "training_grounds missing after accept".to_string())?;
    if tg.status != "in_progress" || tg.progress != 0 || tg.required != 3 {
        return Err(format!(
            "after accept expected in_progress 0/3, got {} {}/{}",
            tg.status, tg.progress, tg.required
        ));
    }

    // Cast 1 Fireball on Training Dummy (~13.3 m from Aldric, well inside 22 m range) -> 1/3.
    client
        .use_ability("fireball", Some(dummy.entity_id))
        .await?;
    let qs = client.expect_quest_sync(Duration::from_secs(2)).await?;
    let tg = qs
        .iter()
        .find(|q| q.quest_id == "training_grounds")
        .ok_or_else(|| "training_grounds missing after 1st hit".to_string())?;
    if tg.status != "in_progress" || tg.progress != 1 {
        return Err(format!(
            "after 1st hit expected in_progress 1/3, got {} {}/{}",
            tg.status, tg.progress, tg.required
        ));
    }

    // Abandon quest -> resets to available 0/3.
    client.quest_abandon("training_grounds").await?;
    let qs = client.expect_quest_sync(Duration::from_secs(2)).await?;
    let tg = qs
        .iter()
        .find(|q| q.quest_id == "training_grounds")
        .ok_or_else(|| "training_grounds missing after abandon".to_string())?;
    if tg.status != "available" || tg.progress != 0 {
        return Err(format!(
            "after abandon expected available 0/3, got {} {}/{}",
            tg.status, tg.progress, tg.required
        ));
    }

    // Re-accept and hit Training Dummy 3 times -> ready 3/3.
    client
        .quest_accept(aldric.entity_id, "training_grounds")
        .await?;
    let _ = client.expect_quest_sync(Duration::from_secs(2)).await?;

    for expected_progress in 1..=3u32 {
        tokio::time::sleep(Duration::from_millis(2_150)).await;
        client
            .use_ability("fireball", Some(dummy.entity_id))
            .await?;
        let qs = client.expect_quest_sync(Duration::from_secs(2)).await?;
        let tg = qs
            .iter()
            .find(|q| q.quest_id == "training_grounds")
            .ok_or_else(|| "training_grounds missing during progress".to_string())?;
        let expected_status = if expected_progress == 3 {
            "ready"
        } else {
            "in_progress"
        };
        if tg.status != expected_status || tg.progress != expected_progress {
            return Err(format!(
                "hit {expected_progress}: expected {expected_status} {expected_progress}/3, got {} {}/{}",
                tg.status, tg.progress, tg.required
            ));
        }
    }

    // Disconnect and reconnect to verify SQLite v4 persistence of `ready` state.
    drop(client);
    tokio::time::sleep(Duration::from_millis(200)).await;

    let (mut client, info) = HeadlessClient::connect_and_login_as(addr, &name, "mage").await?;
    let qs = client.expect_quest_sync(Duration::from_secs(3)).await?;
    let tg = qs
        .iter()
        .find(|q| q.quest_id == "training_grounds")
        .ok_or_else(|| "training_grounds missing after reconnect".to_string())?;
    if tg.status != "ready" || tg.progress != 3 {
        return Err(format!(
            "after reconnect expected ready 3/3, got {} {}/{}",
            tg.status, tg.progress, tg.required
        ));
    }

    // Walk back within 3.0 m of Captain Aldric (persisted pos is already right beside him) and turn in.
    client
        .walk_within_range(info.entity_id, aldric.position, 3.0, 120)
        .await?;
    client
        .quest_turn_in(aldric.entity_id, "training_grounds")
        .await?;

    let mut saw_xp = false;
    let mut saw_inv = false;
    let mut saw_completed = false;
    let deadline = tokio::time::Instant::now() + Duration::from_secs(3);
    while !(saw_xp && saw_inv && saw_completed) && tokio::time::Instant::now() < deadline {
        let Some(msg) = client.recv(Duration::from_secs(1)).await? else {
            return Err("server closed during QuestTurnIn".to_string());
        };
        match msg {
            ServerMessage::ProgressionUpdate { entity_id, xp, .. }
                if entity_id == info.entity_id =>
            {
                if xp < 40 {
                    return Err(format!("expected xp >= 40 on turn-in, got {xp}"));
                }
                saw_xp = true;
            }
            ServerMessage::InventorySync { gold, bag, .. } => {
                let potion_qty: u32 = bag
                    .iter()
                    .filter(|s| s.item_id == "minor_healing_potion")
                    .map(|s| s.quantity)
                    .sum();
                if gold != 10 || potion_qty != 2 {
                    return Err(format!(
                        "expected gold=10 and 2x minor_healing_potion on turn-in, got gold={gold}, potions={potion_qty}"
                    ));
                }
                saw_inv = true;
            }
            ServerMessage::QuestSync { quests } => {
                if let Some(tg) = quests.iter().find(|q| q.quest_id == "training_grounds") {
                    if tg.status == "completed" {
                        saw_completed = true;
                    }
                }
            }
            _ => {}
        }
    }
    if !(saw_xp && saw_inv && saw_completed) {
        return Err(format!(
            "incomplete turn-in updates: saw_xp={saw_xp} saw_inv={saw_inv} saw_completed={saw_completed}"
        ));
    }

    // Duplicate turn-in -> quest_not_ready; re-accept -> quest_not_available.
    client
        .quest_turn_in(aldric.entity_id, "training_grounds")
        .await?;
    client
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "quest_not_ready" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected quest_not_ready on duplicate turn-in: {e}"))?;

    client
        .quest_accept(aldric.entity_id, "training_grounds")
        .await?;
    client
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "quest_not_available" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected quest_not_available on completed re-accept: {e}"))?;

    // Reconnect once more and confirm `completed` + gold/potions persisted.
    drop(client);
    tokio::time::sleep(Duration::from_millis(200)).await;
    let (mut client, _info) = HeadlessClient::connect_and_login_as(addr, &name, "mage").await?;
    let inv = client.expect_inventory_sync(Duration::from_secs(3)).await?;
    let qs = client.expect_quest_sync(Duration::from_secs(3)).await?;
    if inv.gold != 10 {
        return Err(format!(
            "expected persisted gold=10 after turn-in reconnect, got {}",
            inv.gold
        ));
    }
    let tg = qs
        .iter()
        .find(|q| q.quest_id == "training_grounds")
        .ok_or_else(|| "training_grounds missing after final reconnect".to_string())?;
    if tg.status != "completed" {
        return Err(format!(
            "expected persisted status=completed, got {}",
            tg.status
        ));
    }

    Ok(())
}

/// Scenario 20 (Milestone 10): Merchant Mara's `VendorCatalog` (6 items, anti-arbitrage
/// `buy_price > 2 * sell_price`), negative buy/sell bounds (`insufficient_gold`,
/// `unknown_item`, invalid quantity), `VendorSell`, `VendorBuy`, and persistence across
/// reconnect.
pub async fn vendor_catalog_buy_sell_and_persistence(addr: &str) -> Result<(), String> {
    let suffix = unique_suffix();
    let name = format!("M10Vnd{suffix}");
    let (mut client, info) = HeadlessClient::connect_and_login_as(addr, &name, "mage").await?;

    let npcs = client.collect_npc_spawns(8, Duration::from_secs(3)).await?;
    let aldric = npcs
        .iter()
        .find(|n| n.archetype == "quest_giver")
        .ok_or_else(|| "Captain Aldric missing".to_string())?;
    let mara = npcs
        .iter()
        .find(|n| n.archetype == "vendor")
        .ok_or_else(|| "Merchant Mara missing".to_string())?;
    let dummy = npcs
        .iter()
        .find(|n| n.archetype == "training_dummy")
        .ok_or_else(|| "Training Dummy missing".to_string())?;

    // Earn deterministic starting capital (10 gold + 2x minor_healing_potion) via training_grounds.
    client
        .walk_within_range(info.entity_id, aldric.position, 3.0, 120)
        .await?;
    client
        .quest_accept(aldric.entity_id, "training_grounds")
        .await?;
    let _ = client.expect_quest_sync(Duration::from_secs(2)).await?;
    for _ in 0..3 {
        tokio::time::sleep(Duration::from_millis(2_150)).await;
        client
            .use_ability("fireball", Some(dummy.entity_id))
            .await?;
        let _ = client.expect_quest_sync(Duration::from_secs(2)).await?;
    }
    client
        .quest_turn_in(aldric.entity_id, "training_grounds")
        .await?;
    let inv = client.expect_inventory_sync(Duration::from_secs(3)).await?;
    let potion_slot = inv
        .bag
        .iter()
        .find(|s| s.item_id == "minor_healing_potion")
        .map(|s| s.slot)
        .ok_or_else(|| "minor_healing_potion missing after quest turn-in".to_string())?;
    if inv.gold != 10 {
        return Err(format!(
            "expected 10 gold before vendor trip, got {}",
            inv.gold
        ));
    }

    // Walk to Merchant Mara and fetch VendorCatalog.
    client
        .walk_within_range(info.entity_id, mara.position, 3.0, 160)
        .await?;
    client.vendor_catalog_request(mara.entity_id).await?;
    let (npc_name, items) = client
        .expect_vendor_catalog(mara.entity_id, Duration::from_secs(2))
        .await?;
    if npc_name != "Merchant Mara" {
        return Err(format!(
            "expected npc_name 'Merchant Mara', got '{npc_name}'"
        ));
    }
    if items.len() != 6 {
        return Err(format!(
            "expected 6 vendor catalog items, got {}",
            items.len()
        ));
    }
    for item in &items {
        if item.buy_price <= 2 * item.sell_price {
            return Err(format!(
                "anti-arbitrage violated on {}: buy_price={} <= 2 * sell_price={}",
                item.item_id, item.buy_price, item.sell_price
            ));
        }
    }

    // Negative bounds: insufficient_gold, unknown_item, quantity 0 / 25 -> Error.
    client
        .vendor_buy(mara.entity_id, "iron_broadsword", 1)
        .await?;
    client
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "insufficient_gold" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected insufficient_gold buying iron_broadsword with 10g: {e}"))?;

    client
        .vendor_buy(mara.entity_id, "not_a_real_item", 1)
        .await?;
    client
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "unknown_item" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected unknown_item for bogus vendor buy: {e}"))?;

    for bad_qty in [0u32, 25u32] {
        client
            .vendor_buy(mara.entity_id, "minor_healing_potion", bad_qty)
            .await?;
        client
            .recv_until(Duration::from_secs(2), |msg| match msg {
                ServerMessage::Error { code, .. } if code == "bad_message" => Some(()),
                _ => None,
            })
            .await
            .map_err(|e| format!("expected bad_message for VendorBuy qty={bad_qty}: {e}"))?;
    }

    // Sell 1x minor_healing_potion (sell_price = 3g) -> gold becomes 13, potion qty becomes 1.
    client.vendor_sell(mara.entity_id, potion_slot, 1).await?;
    let inv = client.expect_inventory_sync(Duration::from_secs(2)).await?;
    let potion_qty: u32 = inv
        .bag
        .iter()
        .filter(|s| s.item_id == "minor_healing_potion")
        .map(|s| s.quantity)
        .sum();
    if inv.gold != 13 || potion_qty != 1 {
        return Err(format!(
            "after VendorSell expected gold=13 potions=1, got gold={} potions={}",
            inv.gold, potion_qty
        ));
    }

    // Buy 1x minor_mana_draught (buy_price = 8g) -> gold becomes 5, draught in bag.
    client
        .vendor_buy(mara.entity_id, "minor_mana_draught", 1)
        .await?;
    let inv = client.expect_inventory_sync(Duration::from_secs(2)).await?;
    let draught_qty: u32 = inv
        .bag
        .iter()
        .filter(|s| s.item_id == "minor_mana_draught")
        .map(|s| s.quantity)
        .sum();
    if inv.gold != 5 || draught_qty != 1 {
        return Err(format!(
            "after VendorBuy expected gold=5 draughts=1, got gold={} draughts={}",
            inv.gold, draught_qty
        ));
    }

    // Disconnect and reconnect -> verify gold=5, 1x minor_healing_potion, 1x minor_mana_draught persisted.
    drop(client);
    tokio::time::sleep(Duration::from_millis(200)).await;
    let (mut client, _info) = HeadlessClient::connect_and_login_as(addr, &name, "mage").await?;
    let inv = client.expect_inventory_sync(Duration::from_secs(3)).await?;
    let potion_qty: u32 = inv
        .bag
        .iter()
        .filter(|s| s.item_id == "minor_healing_potion")
        .map(|s| s.quantity)
        .sum();
    let draught_qty: u32 = inv
        .bag
        .iter()
        .filter(|s| s.item_id == "minor_mana_draught")
        .map(|s| s.quantity)
        .sum();
    if inv.gold != 5 || potion_qty != 1 || draught_qty != 1 {
        return Err(format!(
            "persisted vendor state mismatch: gold={} potions={} draughts={}",
            inv.gold, potion_qty, draught_qty
        ));
    }

    Ok(())
}

/// Drain `client` until `stop` is set, keeping raw `Spawn` and `EquipmentUpdate` frames.
/// Short read timeouts keep frame boundaries intact when the stop flag flips.
async fn drain_raw_frames(
    mut client: HeadlessClient,
    stop: std::sync::Arc<std::sync::atomic::AtomicBool>,
) -> Result<(HeadlessClient, Vec<serde_json::Value>), String> {
    let mut frames = Vec::new();
    let mut last_ping = Instant::now();
    let mut ping_nonce = 9_000u64;
    loop {
        if stop.load(std::sync::atomic::Ordering::SeqCst) {
            return Ok((client, frames));
        }
        if last_ping.elapsed() >= Duration::from_millis(1_000) {
            client
                .ping(ping_nonce, ping_nonce)
                .await
                .map_err(|e| format!("observer keep-alive ping failed: {e}"))?;
            ping_nonce += 1;
            last_ping = Instant::now();
        }
        match client.recv_json(Duration::from_millis(100)).await {
            Ok(Some(value)) => {
                let kind = value.get("type").and_then(|t| t.as_str()).unwrap_or("");
                if kind == "Spawn" || kind == "EquipmentUpdate" {
                    frames.push(value);
                }
            }
            Ok(None) => return Err("observer disconnected while draining frames".into()),
            Err(e) if e.starts_with("timed out") => {}
            Err(e) => return Err(e),
        }
    }
}

fn json_equipment_slot(equipment: &serde_json::Value, slot: &str) -> Option<String> {
    equipment
        .get(slot)
        .and_then(|v| v.as_str())
        .map(|s| s.to_string())
}

fn equipment_is_empty(equipment: &serde_json::Value) -> bool {
    ["weapon", "head", "chest", "trinket"]
        .iter()
        .all(|slot| equipment.get(slot).map(|v| v.is_null()).unwrap_or(false))
}

async fn hit_training_dummy(
    client: &mut HeadlessClient,
    self_id: u64,
    dummy: &NpcSpawn,
) -> Result<(), String> {
    client
        .walk_within_range(self_id, dummy.position, 2.8, 220)
        .await?;
    client.select_target(Some(dummy.entity_id)).await?;
    client.use_ability("heroic_strike", None).await?;
    client
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::CombatEvent {
                source_id,
                target_id,
                kind,
                ..
            } if source_id == self_id && target_id == dummy.entity_id && kind != "miss" => Some(()),
            ServerMessage::Error { .. } => None,
            _ => None,
        })
        .await
        .map_err(|e| format!("heroic_strike on Training Dummy did not land: {e}"))?;
    Ok(())
}

async fn alive_wolves(
    client: &mut HeadlessClient,
    wolves: &[NpcSpawn],
) -> Result<Vec<NpcSpawn>, String> {
    let deadline = Instant::now() + Duration::from_secs(25);
    loop {
        let entities = client.next_snapshot(Duration::from_secs(2)).await?;
        let alive: Vec<NpcSpawn> = wolves
            .iter()
            .filter(|wolf| {
                find_entity(&entities, wolf.entity_id)
                    .map(|e| e.state == "alive" && e.hp > 0)
                    .unwrap_or(false)
            })
            .cloned()
            .collect();
        if alive.len() >= 3 || Instant::now() >= deadline {
            return Ok(alive);
        }
        tokio::time::sleep(Duration::from_millis(500)).await;
    }
}

/// Scenario 21 (Milestone 12): additive v0.6.1 equipment replication.
/// Player `Spawn` carries `equipment`, NPC `Spawn` omits it, `EquipmentUpdate` reaches other
/// zone players but not the owner, an unequipped weapon is sent as `weapon: null`, a late
/// joiner sees the current loadout, and a `protocol_version = 6` client that ignores the new
/// message type and field keeps playing.
pub async fn m12_equipment_spawn_and_updates(addr: &str) -> Result<(), String> {
    let suffix = unique_suffix();
    let observer_name = format!("M12Obs{suffix}");
    let actor_name = format!("M12Act{suffix}");

    let (mut observer, observer_info) =
        HeadlessClient::connect_and_login(addr, &observer_name).await?;

    // Initial NPC spawns, inspected as raw JSON so an omitted `equipment` key is visible.
    let mut npc_spawns = 0usize;
    let deadline = Instant::now() + Duration::from_secs(3);
    let mut roster: Vec<NpcSpawn> = Vec::new();
    while npc_spawns < STARTER_NPC_COUNT {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err(format!(
                "timed out waiting for {STARTER_NPC_COUNT} NPC spawns (got {npc_spawns})"
            ));
        }
        let Some(value) = observer.recv_json(remaining).await? else {
            return Err("observer disconnected while collecting NPC spawns".into());
        };
        if value.get("type").and_then(|t| t.as_str()) != Some("Spawn") {
            continue;
        }
        if value.get("kind").and_then(|k| k.as_str()) != Some("npc") {
            continue;
        }
        if value.get("equipment").is_some() {
            return Err(format!("NPC Spawn must omit equipment, got {value}"));
        }
        npc_spawns += 1;
        let spawn: ServerMessage =
            serde_json::from_value(value).map_err(|e| format!("NPC Spawn did not decode: {e}"))?;
        if let ServerMessage::Spawn {
            entity_id,
            archetype,
            name,
            position,
            hp,
            max_hp,
            level,
            state,
            ..
        } = spawn
        {
            roster.push(NpcSpawn {
                entity_id,
                archetype,
                name,
                position,
                hp,
                max_hp,
                level,
                state,
            });
        }
    }
    verify_starter_npc_roster(&roster)?;

    let aldric = roster
        .iter()
        .find(|n| n.archetype == "quest_giver")
        .cloned()
        .ok_or_else(|| "Captain Aldric missing".to_string())?;
    let mara = roster
        .iter()
        .find(|n| n.archetype == "vendor")
        .cloned()
        .ok_or_else(|| "Merchant Mara missing".to_string())?;
    let dummy = roster
        .iter()
        .find(|n| n.archetype == "training_dummy")
        .cloned()
        .ok_or_else(|| "Training Dummy missing".to_string())?;
    let wolves: Vec<NpcSpawn> = roster
        .iter()
        .filter(|n| n.archetype == "timber_wolf")
        .cloned()
        .collect();

    // Actor enters. Observer should see the actor's player Spawn with an equipment object.
    let (mut actor, actor_info) = HeadlessClient::connect_and_login(addr, &actor_name).await?;

    let mut actor_spawn_seen_by_observer = false;
    let deadline = Instant::now() + Duration::from_secs(4);
    while !actor_spawn_seen_by_observer {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err("observer did not receive the actor's player Spawn".into());
        }
        let Some(value) = observer.recv_json(remaining).await? else {
            return Err("observer disconnected before actor Spawn".into());
        };
        if value.get("type").and_then(|t| t.as_str()) != Some("Spawn")
            || value.get("kind").and_then(|k| k.as_str()) != Some("player")
            || value.get("entity_id").and_then(|v| v.as_u64()) != Some(actor_info.entity_id)
        {
            continue;
        }
        let equipment = value
            .get("equipment")
            .ok_or_else(|| format!("player Spawn for actor is missing equipment: {value}"))?;
        if !equipment.is_object() {
            return Err(format!("player Spawn equipment is not an object: {value}"));
        }
        if !equipment_is_empty(equipment) {
            return Err(format!(
                "fresh warrior Spawn should start with empty equipment, got {equipment}"
            ));
        }
        actor_spawn_seen_by_observer = true;
    }

    // Actor should see the observer's player Spawn, also carrying equipment.
    let mut observer_spawn_seen_by_actor = false;
    let deadline = Instant::now() + Duration::from_secs(4);
    while !observer_spawn_seen_by_actor {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err("actor did not receive the observer's player Spawn".into());
        }
        let Some(value) = actor.recv_json(remaining).await? else {
            return Err("actor disconnected before observer Spawn".into());
        };
        if value.get("type").and_then(|t| t.as_str()) == Some("Spawn")
            && value.get("kind").and_then(|k| k.as_str()) == Some("npc")
            && value.get("equipment").is_some()
        {
            return Err(format!(
                "NPC Spawn sent to actor included equipment: {value}"
            ));
        }
        if value.get("type").and_then(|t| t.as_str()) != Some("Spawn")
            || value.get("kind").and_then(|k| k.as_str()) != Some("player")
            || value.get("entity_id").and_then(|v| v.as_u64()) != Some(observer_info.entity_id)
        {
            continue;
        }
        let equipment = value
            .get("equipment")
            .ok_or_else(|| format!("player Spawn for observer is missing equipment: {value}"))?;
        if !equipment.is_object() {
            return Err(format!(
                "observer player Spawn equipment is not an object: {value}"
            ));
        }
        observer_spawn_seen_by_actor = true;
    }

    // Keep the observer drained while the actor earns gear.
    let stop = std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false));
    let observer_task = tokio::spawn(drain_raw_frames(observer, stop.clone()));

    actor
        .walk_within_range(actor_info.entity_id, aldric.position, 3.0, 160)
        .await?;
    actor
        .quest_accept(aldric.entity_id, "training_grounds")
        .await?;
    let _ = actor.expect_quest_sync(Duration::from_secs(2)).await?;
    actor
        .quest_accept(aldric.entity_id, "cull_the_pack")
        .await?;
    let _ = actor.expect_quest_sync(Duration::from_secs(2)).await?;

    for hit in 1..=3 {
        if hit > 1 {
            tokio::time::sleep(Duration::from_millis(2_150)).await;
        }
        hit_training_dummy(&mut actor, actor_info.entity_id, &dummy)
            .await
            .map_err(|e| format!("training dummy hit {hit}: {e}"))?;
    }

    let wolves = alive_wolves(&mut actor, &wolves).await?;
    if wolves.len() < 3 {
        stop.store(true, std::sync::atomic::Ordering::SeqCst);
        let _ = observer_task.await;
        return Err(format!(
            "needed 3 alive timber wolves for cull_the_pack, found {}",
            wolves.len()
        ));
    }
    let mut heal_verified = false;
    for wolf in wolves.iter().take(3) {
        fight_and_kill_npc(&mut actor, actor_info.entity_id, wolf, &mut heal_verified).await?;
    }

    actor
        .walk_within_range(actor_info.entity_id, aldric.position, 3.0, 220)
        .await?;
    actor
        .quest_turn_in(aldric.entity_id, "training_grounds")
        .await?;
    let _ = actor.expect_inventory_sync(Duration::from_secs(3)).await?;
    actor
        .quest_turn_in(aldric.entity_id, "cull_the_pack")
        .await?;
    let inv = actor.expect_inventory_sync(Duration::from_secs(3)).await?;
    let jerkin_slot = inv
        .bag
        .iter()
        .find(|s| s.item_id == "wolfhide_jerkin")
        .map(|s| s.slot)
        .ok_or_else(|| format!("wolfhide_jerkin missing after cull_the_pack: {:?}", inv.bag))?;
    if inv.gold < 30 {
        stop.store(true, std::sync::atomic::Ordering::SeqCst);
        let _ = observer_task.await;
        return Err(format!(
            "expected at least 30 gold after both quest turn-ins, got {}",
            inv.gold
        ));
    }

    // Equip the jerkin. Owner gets InventorySync; observer gets EquipmentUpdate.
    actor.item_equip(jerkin_slot).await?;
    let equipped = actor
        .expect_inventory_sync(Duration::from_secs(3))
        .await
        .map_err(|e| format!("missing InventorySync after equipping wolfhide_jerkin: {e}"))?;
    if equipped.equipment.chest.as_deref() != Some("wolfhide_jerkin") {
        stop.store(true, std::sync::atomic::Ordering::SeqCst);
        let _ = observer_task.await;
        return Err(format!(
            "owner chest slot expected wolfhide_jerkin, got {:?}",
            equipped.equipment.chest
        ));
    }

    // Owner must not receive EquipmentUpdate for its own change.
    let owner_deadline = Instant::now() + Duration::from_millis(800);
    while Instant::now() < owner_deadline {
        let remaining = owner_deadline.saturating_duration_since(Instant::now());
        match actor.recv_json(remaining).await {
            Ok(Some(value)) => {
                if value.get("type").and_then(|t| t.as_str()) == Some("EquipmentUpdate")
                    && value.get("entity_id").and_then(|v| v.as_u64()) == Some(actor_info.entity_id)
                {
                    stop.store(true, std::sync::atomic::Ordering::SeqCst);
                    let _ = observer_task.await;
                    return Err(format!(
                        "owner received EquipmentUpdate for its own equip: {value}"
                    ));
                }
            }
            Ok(None) => {
                stop.store(true, std::sync::atomic::Ordering::SeqCst);
                let _ = observer_task.await;
                return Err("actor disconnected while checking owner EquipmentUpdate".into());
            }
            Err(e) if e.starts_with("timed out") => break,
            Err(e) => {
                stop.store(true, std::sync::atomic::Ordering::SeqCst);
                let _ = observer_task.await;
                return Err(e);
            }
        }
    }

    // Buy and equip the warrior sword, then unequip it for bare hands.
    actor
        .walk_within_range(actor_info.entity_id, mara.position, 3.0, 220)
        .await?;
    actor
        .vendor_buy(mara.entity_id, "iron_broadsword", 1)
        .await?;
    let inv = actor
        .expect_inventory_sync(Duration::from_secs(3))
        .await
        .map_err(|e| format!("missing InventorySync after buying iron_broadsword: {e}"))?;
    let sword_slot = inv
        .bag
        .iter()
        .find(|s| s.item_id == "iron_broadsword")
        .map(|s| s.slot)
        .ok_or_else(|| format!("iron_broadsword missing after vendor buy: {:?}", inv.bag))?;
    actor.item_equip(sword_slot).await?;
    let inv = actor
        .expect_inventory_sync(Duration::from_secs(3))
        .await
        .map_err(|e| format!("missing InventorySync after equipping iron_broadsword: {e}"))?;
    if inv.equipment.weapon.as_deref() != Some("iron_broadsword") {
        stop.store(true, std::sync::atomic::Ordering::SeqCst);
        let _ = observer_task.await;
        return Err(format!(
            "owner weapon expected iron_broadsword, got {:?}",
            inv.equipment.weapon
        ));
    }

    actor.item_unequip("weapon").await?;
    let inv = actor
        .expect_inventory_sync(Duration::from_secs(3))
        .await
        .map_err(|e| format!("missing InventorySync after unequipping weapon: {e}"))?;
    if inv.equipment.weapon.is_some() {
        stop.store(true, std::sync::atomic::Ordering::SeqCst);
        let _ = observer_task.await;
        return Err(format!(
            "owner weapon expected empty after unequip, got {:?}",
            inv.equipment.weapon
        ));
    }

    tokio::time::sleep(Duration::from_millis(400)).await;
    stop.store(true, std::sync::atomic::Ordering::SeqCst);
    let (observer, frames) = observer_task
        .await
        .map_err(|e| format!("observer drain task failed: {e}"))??;
    let mut observer = observer;

    let updates: Vec<&serde_json::Value> = frames
        .iter()
        .filter(|value| {
            value.get("type").and_then(|t| t.as_str()) == Some("EquipmentUpdate")
                && value.get("entity_id").and_then(|v| v.as_u64()) == Some(actor_info.entity_id)
        })
        .collect();
    if updates.is_empty() {
        return Err("observer received no EquipmentUpdate for the actor".into());
    }
    let saw_chest = updates.iter().any(|value| {
        value
            .get("equipment")
            .map(|eq| json_equipment_slot(eq, "chest").as_deref() == Some("wolfhide_jerkin"))
            .unwrap_or(false)
    });
    let saw_sword = updates.iter().any(|value| {
        value
            .get("equipment")
            .map(|eq| json_equipment_slot(eq, "weapon").as_deref() == Some("iron_broadsword"))
            .unwrap_or(false)
    });
    let saw_bare_hands = updates.iter().any(|value| {
        value.get("equipment").is_some_and(|eq| {
            eq.get("weapon").map(|w| w.is_null()).unwrap_or(false)
                && json_equipment_slot(eq, "chest").as_deref() == Some("wolfhide_jerkin")
        })
    });
    if !saw_chest {
        return Err(format!(
            "observer never saw chest=wolfhide_jerkin in EquipmentUpdate: {updates:?}"
        ));
    }
    if !saw_sword {
        return Err(format!(
            "observer never saw weapon=iron_broadsword in EquipmentUpdate: {updates:?}"
        ));
    }
    if !saw_bare_hands {
        return Err(format!(
            "observer never saw weapon=null with chest still equipped after unequip: {updates:?}"
        ));
    }
    for value in &updates {
        if value.get("server_tick").and_then(|v| v.as_u64()).is_none() {
            return Err(format!("EquipmentUpdate missing server_tick: {value}"));
        }
    }

    // Late joiner sees the actor's current loadout on Spawn: bare hands, jerkin equipped.
    let late_name = format!("M12Late{suffix}");
    let (mut late, _) = HeadlessClient::connect_and_login(addr, &late_name).await?;
    let mut late_saw_actor = false;
    let deadline = Instant::now() + Duration::from_secs(4);
    while !late_saw_actor {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err("late joiner did not receive the actor's player Spawn".into());
        }
        let Some(value) = late.recv_json(remaining).await? else {
            return Err("late joiner disconnected before actor Spawn".into());
        };
        if value.get("type").and_then(|t| t.as_str()) == Some("Spawn")
            && value.get("kind").and_then(|k| k.as_str()) == Some("npc")
            && value.get("equipment").is_some()
        {
            return Err(format!(
                "NPC Spawn sent to late joiner included equipment: {value}"
            ));
        }
        if value.get("type").and_then(|t| t.as_str()) != Some("Spawn")
            || value.get("kind").and_then(|k| k.as_str()) != Some("player")
            || value.get("entity_id").and_then(|v| v.as_u64()) != Some(actor_info.entity_id)
        {
            continue;
        }
        let equipment = value
            .get("equipment")
            .ok_or_else(|| format!("late joiner player Spawn is missing equipment: {value}"))?;
        if json_equipment_slot(equipment, "chest").as_deref() != Some("wolfhide_jerkin") {
            return Err(format!(
                "late joiner expected actor chest=wolfhide_jerkin, got {equipment}"
            ));
        }
        if !equipment
            .get("weapon")
            .map(|w| w.is_null())
            .unwrap_or(false)
        {
            return Err(format!(
                "late joiner expected actor weapon=null (bare hands), got {equipment}"
            ));
        }
        late_saw_actor = true;
    }

    // Older protocol_version = 6 client: decode frames as JSON, ignore EquipmentUpdate and
    // Spawn.equipment, then keep the session alive with Ping and a snapshot.
    let legacy_name = format!("M12Old{suffix}");
    let (mut legacy, legacy_info) = HeadlessClient::connect_and_login(addr, &legacy_name).await?;
    let bag = actor
        .expect_inventory_sync(Duration::from_millis(400))
        .await;
    let sword_slot = match bag {
        Ok(inv) => inv
            .bag
            .iter()
            .find(|s| s.item_id == "iron_broadsword")
            .map(|s| s.slot)
            .unwrap_or(sword_slot),
        Err(_) => sword_slot,
    };
    actor.item_equip(sword_slot).await?;
    let reequipped = actor
        .expect_inventory_sync(Duration::from_secs(3))
        .await
        .map_err(|e| format!("missing InventorySync after re-equipping iron_broadsword: {e}"))?;
    if reequipped.equipment.weapon.as_deref() != Some("iron_broadsword") {
        return Err(format!(
            "re-equip expected weapon iron_broadsword, got {:?}",
            reequipped.equipment.weapon
        ));
    }

    let mut ignored_update = false;
    let mut saw_snapshot = false;
    let deadline = Instant::now() + Duration::from_secs(4);
    while Instant::now() < deadline && !(ignored_update && saw_snapshot) {
        let remaining = deadline.saturating_duration_since(Instant::now());
        let Some(value) = legacy.recv_json(remaining).await? else {
            return Err("legacy client disconnected while ignoring additive equipment data".into());
        };
        match value.get("type").and_then(|t| t.as_str()) {
            Some("EquipmentUpdate") => {
                ignored_update = true;
            }
            Some("WorldSnapshot") => {
                saw_snapshot = true;
            }
            Some("Spawn") => {
                // Older clients ignore the additive equipment field and keep the spawn.
                let _ = value.get("equipment");
            }
            _ => {}
        }
    }
    if !saw_snapshot {
        return Err(
            "legacy client stopped receiving WorldSnapshot while ignoring additive data".into(),
        );
    }
    if !ignored_update {
        return Err(
            "legacy client never received EquipmentUpdate to ignore after the actor re-equipped"
                .into(),
        );
    }
    legacy.ping(1201, 1201).await?;
    let _ = legacy_info;

    // Observer still connected and responsive.
    observer.ping(1202, 1202).await?;
    Ok(())
}

/// Scenario 22 (Milestone 14 / v0.7): Bidirectional Runestone Portals, error codes,
/// WorldTimeSync, strict per-zone broadcast/chat isolation, Zone 2 NPCs/quests/vendor,
/// SQLite `zone_id = 2` persistence across reconnect, and portal cooldown.
pub async fn m14_world_expansion_portals_isolation_and_persistence(
    addr: &str,
) -> Result<(), String> {
    let tag = unique_suffix();
    let email = format!("qa_m14_{tag}@example.com");
    let password = "QaPassword123!";
    let traveler_name = format!("M14Trav_{tag}");
    let watcher_name = format!("M14Watch_{tag}");

    // 1. Register & enter world as Traveler (Zone 1) and connect Watcher (Zone 1).
    let mut traveler = HeadlessClient::connect(addr).await?;
    traveler.handshake().await?;
    traveler.register_account(&email, password).await?;
    let char_id = traveler
        .create_character(&traveler_name, "warrior", CharacterAppearance::default())
        .await?
        .character_id;
    let trav_info = traveler.enter_world(char_id).await?;
    if trav_info.zone_id != STARTER_ZONE_ID {
        return Err(format!(
            "expected initial zone_id={STARTER_ZONE_ID}, got {}",
            trav_info.zone_id
        ));
    }

    // Verify immediate WorldTimeSync on join.
    let (join_time, join_day_len) = traveler
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::WorldTimeSync {
                time_of_day_hours,
                day_length_seconds,
                ..
            } => Some((time_of_day_hours, day_length_seconds)),
            _ => None,
        })
        .await
        .map_err(|e| format!("missing WorldTimeSync on join: {e}"))?;
    if !(0.0..24.0).contains(&join_time) || join_day_len <= 0.0 {
        return Err(format!(
            "invalid initial WorldTimeSync: time={join_time}, day_length_seconds={join_day_len}"
        ));
    }

    // 2. Negative portal checks from Zone 1 spawn: invalid_portal and out_of_range.
    traveler.use_portal("nonexistent_portal").await?;
    let invalid_code = traveler
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected invalid_portal Error: {e}"))?;
    if invalid_code != "invalid_portal" {
        return Err(format!(
            "expected Error code 'invalid_portal', got '{invalid_code}'"
        ));
    }

    traveler.use_portal(PORTAL_Z1_TO_Z2).await?;
    let range_code = traveler
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected out_of_range Error: {e}"))?;
    if range_code != "out_of_range" {
        return Err(format!(
            "expected Error code 'out_of_range', got '{range_code}'"
        ));
    }

    // 3. Walk to Zone 1 Runestone Portal (58, -52) and transfer to Zone 2.
    traveler
        .walk_within_range(trav_info.entity_id, ZONE_1_PORTAL_POS, 3.5, 280)
        .await
        .map_err(|e| format!("failed walking to Zone 1 portal: {e}"))?;

    // Connect Watcher in Zone 1 right before transfer so Watcher stays well within idle timeout.
    let (mut watcher, _watch_info) = HeadlessClient::connect_and_login(addr, &watcher_name).await?;

    traveler.use_portal(PORTAL_Z1_TO_Z2).await?;

    let (from_z, to_z, z_name, arrival_pos, transfer_time) = traveler
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::ZoneTransfer {
                from_zone_id,
                to_zone_id,
                zone_name,
                position,
                world_time_hours,
                ..
            } => Some((
                from_zone_id,
                to_zone_id,
                zone_name,
                position,
                world_time_hours,
            )),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected ZoneTransfer 1 -> 2: {e}"))?;

    let z2_terrain = HeightmapTerrain::zone_2();
    let expected_z2_y = z2_terrain.height_at(ZONE_2_ARRIVAL_POS.x, ZONE_2_ARRIVAL_POS.z);
    if from_z != STARTER_ZONE_ID
        || to_z != ZONE_2_ID
        || z_name != ZONE_2_NAME
        || (arrival_pos.x - ZONE_2_ARRIVAL_POS.x).abs() > 0.05
        || (arrival_pos.z - ZONE_2_ARRIVAL_POS.z).abs() > 0.05
        || (arrival_pos.y - expected_z2_y).abs() > 0.05
        || !(0.0..24.0).contains(&transfer_time)
    {
        return Err(format!(
            "unexpected ZoneTransfer 1->2 payload: from={from_z} to={to_z} name='{z_name}' pos={arrival_pos:?} expected_y={expected_z2_y:.3} time={transfer_time}"
        ));
    }

    // Verify Zone 2 NPC spawns arrive (8 NPCs including Ranger Lyra & Quartermaster Bram).
    let z2_npcs = traveler
        .collect_npc_spawns(ZONE_2_NPC_COUNT, Duration::from_secs(3))
        .await
        .map_err(|e| format!("failed collecting {ZONE_2_NPC_COUNT} Zone 2 NPCs: {e}"))?;
    let lyra = z2_npcs
        .iter()
        .find(|n| n.name == "Ranger Lyra")
        .cloned()
        .ok_or_else(|| format!("Ranger Lyra missing from Zone 2 spawns: {z2_npcs:?}"))?;
    let bram = z2_npcs
        .iter()
        .find(|n| n.name == "Quartermaster Bram")
        .cloned()
        .ok_or_else(|| format!("Quartermaster Bram missing from Zone 2 spawns: {z2_npcs:?}"))?;

    // 4. Watcher in Zone 1 must see Despawn(zone_transfer) for Traveler.
    watcher
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::Despawn { entity_id, reason }
                if entity_id == trav_info.entity_id && reason == "zone_transfer" =>
            {
                Some(())
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("Zone 1 watcher did not see Despawn(zone_transfer): {e}"))?;

    // 5. Strict per-zone broadcast/chat isolation: Traveler chats in Zone 2; Watcher sees neither chat nor snapshots.
    let secret_msg = format!("ashenwood_only_{tag}");
    traveler
        .send(&ClientMessage::ChatSend {
            channel: "zone".into(),
            text: secret_msg.clone(),
        })
        .await?;
    traveler
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::ChatBroadcast { text, .. } if text == secret_msg => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("Traveler did not see own Zone 2 chat: {e}"))?;

    let isolation_deadline = Instant::now() + Duration::from_millis(600);
    while Instant::now() < isolation_deadline {
        let rem = isolation_deadline.saturating_duration_since(Instant::now());
        match watcher.recv(rem).await {
            Ok(Some(ServerMessage::ChatBroadcast { text, .. })) if text == secret_msg => {
                return Err("Zone 1 watcher leaked Zone 2 ChatBroadcast!".into());
            }
            Ok(Some(ServerMessage::WorldSnapshot { entities, .. }))
                if entities.iter().any(|e| e.entity_id == trav_info.entity_id) =>
            {
                return Err("Zone 1 watcher leaked Zone 2 player in WorldSnapshot!".into());
            }
            Ok(Some(_)) => {}
            Ok(None) | Err(_) => break,
        }
    }

    // 6. Zone 2 NPCs: Ranger Lyra accepts Zone 2 quest and rejects Zone 1 quest; Quartermaster Bram serves Tier-2 stock.
    traveler
        .walk_within_range(trav_info.entity_id, lyra.position, 4.0, 80)
        .await
        .map_err(|e| format!("failed walking to Ranger Lyra: {e}"))?;

    traveler
        .quest_accept(lyra.entity_id, "shadows_of_ashenwood")
        .await?;
    let quests = traveler.expect_quest_sync(Duration::from_secs(2)).await?;
    let shadows = quests
        .iter()
        .find(|q| q.quest_id == "shadows_of_ashenwood")
        .ok_or_else(|| "shadows_of_ashenwood missing from QuestSync".to_string())?;
    if shadows.status != "in_progress" {
        return Err(format!(
            "expected shadows_of_ashenwood status 'in_progress', got '{}'",
            shadows.status
        ));
    }

    // Zone 1 quest must be rejected by Zone 2 quest giver.
    traveler
        .quest_accept(lyra.entity_id, "training_grounds")
        .await?;
    traveler
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { .. } => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected Error when accepting Zone 1 quest from Lyra: {e}"))?;

    traveler
        .walk_within_range(trav_info.entity_id, bram.position, 4.0, 80)
        .await
        .map_err(|e| format!("failed walking to Quartermaster Bram: {e}"))?;
    traveler.vendor_catalog_request(bram.entity_id).await?;
    let (v_name, v_items) = traveler
        .expect_vendor_catalog(bram.entity_id, Duration::from_secs(2))
        .await?;
    if v_name != "Quartermaster Bram"
        || !v_items
            .iter()
            .any(|i| i.item_id == "greater_healing_potion")
        || !v_items.iter().any(|i| i.item_id == "ashen_greatsword")
    {
        return Err(format!(
            "unexpected Zone 2 vendor catalog from '{v_name}': {v_items:?}"
        ));
    }

    // 7. Persistence across reconnect: disconnect and relogin -> must enter world directly in Zone 2.
    drop(traveler);
    tokio::time::sleep(Duration::from_millis(200)).await;

    let mut trav_re = HeadlessClient::connect(addr).await?;
    trav_re.handshake().await?;
    trav_re.login_account(&email, password).await?;
    let re_info = trav_re.enter_world(char_id).await?;
    if re_info.zone_id != ZONE_2_ID {
        return Err(format!(
            "expected relogin in zone_id={ZONE_2_ID}, got {}",
            re_info.zone_id
        ));
    }

    // 8. Return portal Zone 2 -> Zone 1, then verify 2000ms portal cooldown on immediate bounce-back.
    trav_re
        .walk_within_range(re_info.entity_id, ZONE_2_PORTAL_POS, 3.5, 100)
        .await
        .map_err(|e| format!("failed walking to Zone 2 return portal: {e}"))?;
    trav_re.use_portal(PORTAL_Z2_TO_Z1).await?;

    let (back_from, back_to, back_pos) = trav_re
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::ZoneTransfer {
                from_zone_id,
                to_zone_id,
                position,
                ..
            } => Some((from_zone_id, to_zone_id, position)),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected ZoneTransfer 2 -> 1: {e}"))?;
    let z1_terrain = HeightmapTerrain::zone_1();
    let expected_z1_y = z1_terrain.height_at(ZONE_1_ARRIVAL_POS.x, ZONE_1_ARRIVAL_POS.z);
    if back_from != ZONE_2_ID
        || back_to != STARTER_ZONE_ID
        || (back_pos.x - ZONE_1_ARRIVAL_POS.x).abs() > 0.05
        || (back_pos.z - ZONE_1_ARRIVAL_POS.z).abs() > 0.05
        || (back_pos.y - expected_z1_y).abs() > 0.05
    {
        return Err(format!(
            "unexpected ZoneTransfer 2->1 payload: from={back_from} to={back_to} pos={back_pos:?} expected_y={expected_z1_y:.3}"
        ));
    }

    // Immediately walk 5.66m to portal_z1_to_z2 and attempt use -> must hit on_cooldown (<2s).
    trav_re
        .walk_within_range(re_info.entity_id, ZONE_1_PORTAL_POS, 3.5, 25)
        .await
        .map_err(|e| format!("failed walking back to Zone 1 portal for cooldown check: {e}"))?;
    trav_re.use_portal(PORTAL_Z1_TO_Z2).await?;
    let cd_code = trav_re
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected on_cooldown Error on immediate re-portal: {e}"))?;
    if cd_code != "on_cooldown" {
        return Err(format!(
            "expected Error code 'on_cooldown', got '{cd_code}'"
        ));
    }

    // Wait out remaining cooldown and verify transfer succeeds again.
    tokio::time::sleep(Duration::from_millis(2100)).await;
    trav_re.use_portal(PORTAL_Z1_TO_Z2).await?;
    trav_re
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::ZoneTransfer {
                from_zone_id: STARTER_ZONE_ID,
                to_zone_id: ZONE_2_ID,
                ..
            } => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected ZoneTransfer 1->2 after cooldown elapsed: {e}"))?;

    drop(watcher);
    drop(trav_re);
    Ok(())
}

/// Milestone 17 Scenario 1: Interactive World Objects — seats, `/sit`, contention, auto-stand,
/// disconnect cleanup, doors, and harvest nodes (`ADR-0018`, Protocol v0.8).
pub async fn m17_world_objects_seats_doors_and_harvest(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();
    let name_a = format!("QaObjA_{tag}");
    let name_b = format!("QaObjB_{tag}");

    let (mut a, info_a) = HeadlessClient::connect_and_login(addr, &name_a).await?;
    let (zone_id, objects) = a
        .expect_world_object_sync(Duration::from_secs(3))
        .await
        .map_err(|e| format!("missing initial WorldObjectSync for A: {e}"))?;
    if zone_id != 1 {
        return Err(format!(
            "expected zone_id 1 in WorldObjectSync, got {zone_id}"
        ));
    }

    let seat = objects
        .iter()
        .find(|o| o.kind == "seat")
        .cloned()
        .ok_or_else(|| "Zone 1 WorldObjectSync missing any seat".to_string())?;
    let door = objects
        .iter()
        .find(|o| o.kind == "door")
        .cloned()
        .ok_or_else(|| "Zone 1 WorldObjectSync missing any door".to_string())?;
    let herb = objects
        .iter()
        .find(|o| o.kind == "harvest_node" && o.state == "ready")
        .cloned()
        .ok_or_else(|| "Zone 1 WorldObjectSync missing any ready harvest_node".to_string())?;

    if seat.template_id.is_empty() || door.template_id.is_empty() || herb.template_id.is_empty() {
        return Err("expected non-empty template_id on WorldObjectEntry".to_string());
    }

    // Walk A to seat first, then connect B so neither hits idle timeout.
    a.walk_within_range(info_a.entity_id, seat.position, 1.5, 160)
        .await
        .map_err(|e| format!("A failed walking to seat {}: {e}", seat.name))?;

    let (mut b, info_b) = HeadlessClient::connect_and_login(addr, &name_b).await?;
    let _ = b.expect_world_object_sync(Duration::from_secs(3)).await?;
    b.walk_within_range(info_b.entity_id, seat.position, 1.5, 160)
        .await
        .map_err(|e| format!("B failed walking to seat {}: {e}", seat.name))?;

    // 1. A interacts with seat -> both A and B receive WorldObjectUpdate(occupied_by = A),
    //    and A's snapshot posture becomes "seated".
    a.world_object_interact(seat.object_id).await?;
    let upd_a = a
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::WorldObjectUpdate { object } if object.object_id == seat.object_id => {
                Some(object)
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("A missing WorldObjectUpdate after sitting: {e}"))?;
    if upd_a.occupied_by != Some(info_a.entity_id) || upd_a.state != "occupied" {
        return Err(format!(
            "expected seat occupied by {}, got state={} occupied_by={:?}",
            info_a.entity_id, upd_a.state, upd_a.occupied_by
        ));
    }

    let upd_b = b
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::WorldObjectUpdate { object }
                if object.object_id == seat.object_id
                    && object.occupied_by == Some(info_a.entity_id) =>
            {
                Some(object)
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("B missing seat occupancy broadcast: {e}"))?;
    if upd_b.state != "occupied" {
        return Err(format!("B saw unexpected seat state '{}'", upd_b.state));
    }

    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::WorldSnapshot { entities, .. } => find_entity(&entities, info_a.entity_id)
            .filter(|e| e.posture == "seated")
            .map(|_| ()),
        _ => None,
    })
    .await
    .map_err(|e| format!("A posture did not become 'seated': {e}"))?;

    // 2. Seat contention: B tries to sit on the same occupied seat -> object_unavailable.
    b.world_object_interact(seat.object_id).await?;
    let contend_err = b
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected object_unavailable for B seat contention: {e}"))?;
    if contend_err != "object_unavailable" {
        return Err(format!(
            "expected 'object_unavailable' on occupied seat, got '{contend_err}'"
        ));
    }

    // 3. Auto-stand on movement: A moves -> seat freed and posture returns to "standing".
    let _ = a.send_move(1, 0, 0, 0.0, false).await?;
    let freed_a = a
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::WorldObjectUpdate { object }
                if object.object_id == seat.object_id && object.occupied_by.is_none() =>
            {
                Some(object)
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("seat did not release on A movement: {e}"))?;
    if freed_a.state != "ready" {
        return Err(format!(
            "expected seat state 'ready' after A stood up, got '{}'",
            freed_a.state
        ));
    }
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::WorldSnapshot { entities, .. } => find_entity(&entities, info_a.entity_id)
            .filter(|e| e.posture == "standing")
            .map(|_| ()),
        _ => None,
    })
    .await
    .map_err(|e| format!("A posture did not return to 'standing': {e}"))?;

    // 4. `/sit` seat snap + disconnect cleanup: B uses EmoteSit near the now-free seat, then drops.
    b.emote_sit().await?;
    let b_seated = a
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::WorldObjectUpdate { object }
                if object.object_id == seat.object_id
                    && object.occupied_by == Some(info_b.entity_id) =>
            {
                Some(object)
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("A did not see B snap into seat via EmoteSit: {e}"))?;
    if b_seated.state != "occupied" {
        return Err(format!(
            "expected 'occupied' after B EmoteSit, got '{}'",
            b_seated.state
        ));
    }

    drop(b);
    let freed_dc = a
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::WorldObjectUpdate { object }
                if object.object_id == seat.object_id && object.occupied_by.is_none() =>
            {
                Some(object)
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("seat not released after B disconnect: {e}"))?;
    if freed_dc.state != "ready" {
        return Err(format!(
            "expected 'ready' after B disconnect, got '{}'",
            freed_dc.state
        ));
    }

    // 5. Ground `/sit` toggle away from seats: walk to origin, sit, verify seated, sit again -> standing.
    a.walk_within_range(
        info_a.entity_id,
        Vec3 {
            x: 0.0,
            y: 0.0,
            z: 0.0,
        },
        1.5,
        160,
    )
    .await?;
    a.emote_sit().await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::WorldSnapshot { entities, .. } => find_entity(&entities, info_a.entity_id)
            .filter(|e| e.posture == "seated")
            .map(|_| ()),
        _ => None,
    })
    .await
    .map_err(|e| format!("ground EmoteSit did not set posture 'seated': {e}"))?;

    a.emote_sit().await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::WorldSnapshot { entities, .. } => find_entity(&entities, info_a.entity_id)
            .filter(|e| e.posture == "standing")
            .map(|_| ()),
        _ => None,
    })
    .await
    .map_err(|e| format!("second EmoteSit did not stand player up: {e}"))?;

    // 6. Interactive door toggle: closed -> open -> closed.
    a.walk_within_range(info_a.entity_id, door.position, 2.0, 200)
        .await
        .map_err(|e| format!("A failed walking to door {}: {e}", door.name))?;
    a.world_object_interact(door.object_id).await?;
    let door_open = a
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::WorldObjectUpdate { object } if object.object_id == door.object_id => {
                Some(object)
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("door open update missing: {e}"))?;
    let expected_first = if door.state == "open" {
        "closed"
    } else {
        "open"
    };
    if door_open.state != expected_first {
        return Err(format!(
            "expected door state '{expected_first}', got '{}'",
            door_open.state
        ));
    }

    a.world_object_interact(door.object_id).await?;
    let door_toggled = a
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::WorldObjectUpdate { object }
                if object.object_id == door.object_id && object.state != door_open.state =>
            {
                Some(object)
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("door second toggle update missing: {e}"))?;
    if door_toggled.state == door_open.state {
        return Err("door did not toggle back on second interact".to_string());
    }

    // 7. Harvestable node: gather -> node depleted + item in inventory; re-harvest -> object_unavailable.
    a.walk_within_range(info_a.entity_id, herb.position, 1.8, 220)
        .await
        .map_err(|e| format!("A failed walking to harvest node {}: {e}", herb.name))?;
    a.world_object_interact(herb.object_id).await?;

    let mut saw_depleted = false;
    let mut saw_item = false;
    let deadline = Instant::now() + Duration::from_secs(3);
    while (!saw_depleted || !saw_item) && Instant::now() < deadline {
        if let Some(msg) = a.recv(Duration::from_millis(500)).await? {
            match msg {
                ServerMessage::WorldObjectUpdate { object }
                    if object.object_id == herb.object_id && object.state == "depleted" =>
                {
                    saw_depleted = true;
                }
                ServerMessage::InventorySync { bag, .. } => {
                    if bag
                        .iter()
                        .any(|s| s.item_id == herb.template_id && s.quantity >= 1)
                    {
                        saw_item = true;
                    }
                }
                _ => {}
            }
        }
    }
    if !saw_depleted {
        return Err(format!(
            "harvest node {} did not transition to 'depleted'",
            herb.object_id
        ));
    }
    if !saw_item {
        return Err(format!(
            "InventorySync did not contain harvested item '{}'",
            herb.template_id
        ));
    }

    a.world_object_interact(herb.object_id).await?;
    let depleted_err = a
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected object_unavailable on depleted harvest node: {e}"))?;
    if depleted_err != "object_unavailable" {
        return Err(format!(
            "expected 'object_unavailable' on depleted node, got '{depleted_err}'"
        ));
    }

    Ok(())
}

/// Milestone 17 Scenario 2: Authoritative 20 Hz patrols vs. anchored hub NPCs (`ADR-0018`).
pub async fn m17_authoritative_patrols_and_anchored_hub_npcs(addr: &str) -> Result<(), String> {
    let name = format!("QaPatrol_{}", unique_suffix());
    let (mut client, _info) = HeadlessClient::connect_and_login(addr, &name).await?;

    let npcs = client
        .collect_npc_spawns(STARTER_NPC_COUNT, Duration::from_secs(3))
        .await
        .map_err(|e| format!("failed collecting Zone 1 NPCs: {e}"))?;

    let rowan = npcs
        .iter()
        .find(|n| n.archetype == "guard")
        .cloned()
        .ok_or_else(|| {
            "Zone 1 missing friendly guard patrol NPC (Sanctuary Guard Rowan)".to_string()
        })?;
    let aldric = npcs
        .iter()
        .find(|n| n.archetype == "quest_giver")
        .cloned()
        .ok_or_else(|| "Zone 1 missing quest_giver Captain Aldric".to_string())?;
    let mara = npcs
        .iter()
        .find(|n| n.archetype == "vendor")
        .cloned()
        .ok_or_else(|| "Zone 1 missing vendor Merchant Mara".to_string())?;

    // Sample snapshots for up to 7.0 s (sending periodic pings to stay well under idle timeout)
    // until Sanctuary Guard Rowan has moved >= 0.5 m while Aldric and Mara stay strictly anchored.
    let mut rowan_initial: Option<Vec3> = None;
    let mut rowan_max_disp = 0.0f32;
    let mut aldric_initial: Option<Vec3> = None;
    let mut mara_initial: Option<Vec3> = None;

    let deadline = Instant::now() + Duration::from_secs(7);
    let mut last_ping = Instant::now();
    let mut nonce = 1u64;

    while Instant::now() < deadline {
        if last_ping.elapsed() >= Duration::from_secs(2) {
            client
                .send(&ClientMessage::Ping {
                    nonce,
                    client_time_ms: 1_734_530_000_000 + nonce,
                })
                .await?;
            nonce += 1;
            last_ping = Instant::now();
        }
        if let Some(ServerMessage::WorldSnapshot { entities, .. }) =
            client.recv(Duration::from_millis(250)).await?
        {
            if let Some(r) = find_entity(&entities, rowan.entity_id) {
                let start = *rowan_initial.get_or_insert(r.position);
                let d = start.planar_distance(&r.position);
                if d > rowan_max_disp {
                    rowan_max_disp = d;
                }
            }
            if let Some(a) = find_entity(&entities, aldric.entity_id) {
                let start = *aldric_initial.get_or_insert(a.position);
                let d = start.planar_distance(&a.position);
                if d > 0.01 {
                    return Err(format!(
                        "anchored quest_giver Captain Aldric drifted by {d:.3}m"
                    ));
                }
            }
            if let Some(m) = find_entity(&entities, mara.entity_id) {
                let start = *mara_initial.get_or_insert(m.position);
                let d = start.planar_distance(&m.position);
                if d > 0.01 {
                    return Err(format!("anchored vendor Merchant Mara drifted by {d:.3}m"));
                }
            }
            if rowan_max_disp >= 0.5 && aldric_initial.is_some() && mara_initial.is_some() {
                break;
            }
        }
    }

    if rowan_max_disp < 0.5 {
        return Err(format!(
            "Sanctuary Guard Rowan did not patrol >= 0.5m within 7s (max disp {rowan_max_disp:.3}m)"
        ));
    }

    Ok(())
}

/// Milestone 17 Scenario 3: Ephemeral Party lifecycle, cross-zone `/p` chat & non-party isolation,
/// 40 m same-zone shared quest-kill credit + party XP, kick, and auto-disband (`ADR-0018`).
pub async fn m17_party_lifecycle_cross_zone_chat_and_shared_credit(
    addr: &str,
) -> Result<(), String> {
    let tag = unique_suffix();
    let leader_name = format!("QaLead_{tag}");
    let ally_a_name = format!("QaAllyA_{tag}");
    let ally_b_name = format!("QaAllyB_{tag}");
    let outsider_name = format!("QaOut_{tag}");

    // Leader is a Mage (ranged Fireball kills Timber Wolves cleanly).
    let (mut leader, lead_info) =
        HeadlessClient::connect_and_login_as(addr, &leader_name, "mage").await?;
    let npcs = leader
        .collect_npc_spawns(STARTER_NPC_COUNT, Duration::from_secs(3))
        .await?;
    let (mut ally_a, ally_a_info) = HeadlessClient::connect_and_login(addr, &ally_a_name).await?;
    let (mut ally_b, ally_b_info) = HeadlessClient::connect_and_login(addr, &ally_b_name).await?;
    let (mut outsider, _out_info) = HeadlessClient::connect_and_login(addr, &outsider_name).await?;

    // 1. Invite -> Decline -> Re-invite -> Accept.
    leader.party_invite(&ally_a_name).await?;
    let invite_1 = ally_a
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::PartyInviteReceived {
                invite_id,
                from_name,
                ..
            } if from_name == leader_name => Some(invite_id),
            _ => None,
        })
        .await
        .map_err(|e| format!("AllyA missing first PartyInviteReceived: {e}"))?;
    ally_a.party_invite_response(invite_1, false).await?;
    // Allow server to process the decline before re-inviting from Leader's socket.
    let _ = ally_a.ping(9001, 1_734_530_009_001).await?;

    // Re-invite AllyA and accept.
    leader.party_invite(&ally_a_name).await?;
    let invite_2 = ally_a
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::PartyInviteReceived {
                invite_id,
                from_name,
                ..
            } if from_name == leader_name => Some(invite_id),
            _ => None,
        })
        .await
        .map_err(|e| format!("AllyA missing second PartyInviteReceived: {e}"))?;
    ally_a.party_invite_response(invite_2, true).await?;

    let (party_id, members_2) = leader
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::PartySync {
                party_id: Some(pid),
                leader_character_id,
                members,
            } if members.len() == 2 && leader_character_id == Some(lead_info.character_id) => {
                Some((pid, members))
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("Leader missing 2-member PartySync: {e}"))?;
    if members_2.len() != 2 {
        return Err(format!("expected 2 party members, got {}", members_2.len()));
    }

    // 2. Non-leader cannot invite (not_party_leader).
    ally_a.party_invite(&ally_b_name).await?;
    let non_leader_err = ally_a
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected not_party_leader when AllyA invites: {e}"))?;
    if non_leader_err != "not_party_leader" {
        return Err(format!(
            "expected 'not_party_leader', got '{non_leader_err}'"
        ));
    }

    // 3. Leader invites AllyB -> 3-member party.
    leader.party_invite(&ally_b_name).await?;
    let invite_b = ally_b
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::PartyInviteReceived {
                invite_id,
                from_name,
                ..
            } if from_name == leader_name => Some(invite_id),
            _ => None,
        })
        .await
        .map_err(|e| format!("AllyB missing PartyInviteReceived: {e}"))?;
    ally_b.party_invite_response(invite_b, true).await?;

    leader
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::PartySync {
                party_id: Some(pid),
                members,
                ..
            } if pid == party_id && members.len() == 3 => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("Leader missing 3-member PartySync: {e}"))?;

    // 4. AllyB transfers to Zone 2 via Runestone Portal, keeping party & receiving cross-zone `/p` chat.
    //    Keep other clients alive while AllyB walks to the portal.
    let mut current_b = ally_b
        .next_snapshot(Duration::from_secs(2))
        .await?
        .into_iter()
        .find(|e| e.entity_id == ally_b_info.entity_id)
        .map(|e| e.position)
        .ok_or_else(|| "AllyB missing from WorldSnapshot".to_string())?;
    let mut keepalive_nonce = 100u64;
    for step in 0..280usize {
        if current_b.planar_distance(&ZONE_1_PORTAL_POS) <= 3.5 {
            break;
        }
        let yaw = current_b.yaw_toward(&ZONE_1_PORTAL_POS);
        let seq = ally_b.send_move(1, 0, 0, yaw, true).await?;
        if step % 20 == 0 {
            for c in [&mut leader, &mut ally_a, &mut outsider] {
                keepalive_nonce += 1;
                c.send(&ClientMessage::Ping {
                    nonce: keepalive_nonce,
                    client_time_ms: 1_734_530_000_000 + keepalive_nonce,
                })
                .await?;
            }
        }
        tokio::time::sleep(Duration::from_millis(50)).await;
        let entities = ally_b
            .recv_until(Duration::from_secs(2), |msg| match msg {
                ServerMessage::WorldSnapshot {
                    last_processed_seq,
                    entities,
                    ..
                } if last_processed_seq >= seq => Some(entities),
                _ => None,
            })
            .await?;
        if let Some(me) = entities
            .into_iter()
            .find(|e| e.entity_id == ally_b_info.entity_id)
        {
            current_b = me.position;
        }
    }
    if current_b.planar_distance(&ZONE_1_PORTAL_POS) > 3.5 {
        return Err("AllyB failed to reach Zone 1 portal".to_string());
    }

    ally_b.use_portal(PORTAL_Z1_TO_Z2).await?;
    ally_b
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::ZoneTransfer { to_zone_id: 2, .. } => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("AllyB ZoneTransfer to Zone 2 failed: {e}"))?;
    let (z2_id, z2_objs) = ally_b
        .expect_world_object_sync(Duration::from_secs(3))
        .await
        .map_err(|e| format!("AllyB missing Zone 2 WorldObjectSync: {e}"))?;
    if z2_id != 2 || z2_objs.is_empty() {
        return Err(format!(
            "expected non-empty Zone 2 WorldObjectSync, got zone_id={z2_id} len={}",
            z2_objs.len()
        ));
    }

    // Leader sends `/p` chat from Zone 1 -> AllyA (Zone 1) and AllyB (Zone 2) receive it; Outsider does not.
    let secret_msg = format!("party-cross-zone-{tag}");
    leader
        .send(&ClientMessage::ChatSend {
            channel: "party".to_string(),
            text: secret_msg.clone(),
        })
        .await?;

    ally_a
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::ChatBroadcast {
                channel,
                from_name,
                text,
                ..
            } if channel == "party" && from_name == leader_name && text == secret_msg => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("AllyA missing party ChatBroadcast: {e}"))?;

    ally_b
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::ChatBroadcast {
                channel,
                from_name,
                text,
                ..
            } if channel == "party" && from_name == leader_name && text == secret_msg => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("AllyB in Zone 2 missing cross-zone party ChatBroadcast: {e}"))?;

    // Drain outsider briefly and assert it never received the party chat.
    let leak_deadline = Instant::now() + Duration::from_millis(350);
    while Instant::now() < leak_deadline {
        if let Some(ServerMessage::ChatBroadcast { channel, text, .. }) =
            outsider.recv(Duration::from_millis(100)).await?
        {
            if channel == "party" && text == secret_msg {
                return Err("non-party Outsider received party ChatBroadcast!".to_string());
            }
        }
    }
    drop(outsider);

    // 5. Kick AllyB -> AllyB receives empty PartySync; Leader & AllyA drop to 2 members.
    leader.party_kick(ally_b_info.character_id).await?;
    ally_b
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::PartySync {
                party_id: None,
                members,
                ..
            } if members.is_empty() => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("kicked AllyB did not receive empty PartySync: {e}"))?;
    drop(ally_b);

    // 6. Shared 40 m same-zone quest-kill credit (`cull_the_pack`) + party XP:
    //    Both Leader and AllyA accept `cull_the_pack` from Captain Aldric; Leader solo-kills a
    //    Timber Wolf while AllyA stands within 40 m doing zero damage.
    let aldric = npcs
        .iter()
        .find(|n| n.archetype == "quest_giver")
        .cloned()
        .ok_or_else(|| "Captain Aldric not found in Zone 1".to_string())?;
    let wolf = npcs
        .iter()
        .find(|n| n.archetype == "timber_wolf")
        .cloned()
        .ok_or_else(|| "Timber Wolf not found in Zone 1".to_string())?;

    leader
        .walk_within_range(lead_info.entity_id, aldric.position, 3.0, 120)
        .await?;
    ally_a
        .walk_within_range(ally_a_info.entity_id, aldric.position, 3.0, 120)
        .await?;

    leader
        .quest_accept(aldric.entity_id, "cull_the_pack")
        .await?;
    let _ = leader.expect_quest_sync(Duration::from_secs(2)).await?;
    ally_a
        .quest_accept(aldric.entity_id, "cull_the_pack")
        .await?;
    let _ = ally_a.expect_quest_sync(Duration::from_secs(2)).await?;

    // Walk both within 18 m of the Timber Wolf (well inside 40 m party credit & 22 m Fireball range).
    leader
        .walk_within_range(lead_info.entity_id, wolf.position, 18.0, 180)
        .await?;
    ally_a
        .walk_within_range(ally_a_info.entity_id, wolf.position, 22.0, 180)
        .await?;

    // Leader casts Fireball until the Timber Wolf dies; AllyA stays idle (pings only).
    let mut wolf_dead = false;
    for cast in 0..8u64 {
        leader.use_ability("fireball", Some(wolf.entity_id)).await?;
        ally_a
            .send(&ClientMessage::Ping {
                nonce: 500 + cast,
                client_time_ms: 1_734_530_000_500 + cast,
            })
            .await?;
        let wait_until = Instant::now() + Duration::from_millis(2_150);
        while Instant::now() < wait_until {
            if let Some(msg) = leader.recv(Duration::from_millis(150)).await? {
                if let ServerMessage::CombatEvent {
                    target_id,
                    target_hp,
                    ..
                } = msg
                {
                    if target_id == wolf.entity_id && target_hp == 0 {
                        wolf_dead = true;
                        break;
                    }
                }
            }
        }
        if wolf_dead {
            break;
        }
    }
    if !wolf_dead {
        return Err("Leader failed to slay Timber Wolf within 8 Fireballs".to_string());
    }

    // Verify AllyA received shared quest-kill credit (`cull_the_pack` progress >= 1).
    ally_a
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::QuestSync { quests } => quests
                .iter()
                .find(|q| q.quest_id == "cull_the_pack" && q.progress >= 1)
                .map(|_| ()),
            _ => None,
        })
        .await
        .map_err(|e| format!("AllyA did not receive shared 40m quest-kill credit: {e}"))?;

    // 7. Auto-disband below 2 members when Leader leaves.
    leader.party_leave().await?;
    ally_a
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::PartySync {
                party_id: None,
                members,
                ..
            } if members.is_empty() => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("party did not auto-disband when Leader left: {e}"))?;

    Ok(())
}

pub async fn run_suite(addr: &str, suite: &str, idle_timeout_ms: u64) -> Vec<ScenarioResult> {
    let mut results = Vec::new();
    let run_all = suite == "all";

    if run_all || suite == "smoke" {
        let t = Instant::now();
        let outcome = handshake_login_ping(addr).await;
        results.push(ScenarioResult {
            name: "handshake_login_ping",
            outcome,
            elapsed: t.elapsed(),
        });

        let t = Instant::now();
        let outcome = two_client_walk_chat_despawn(addr).await;
        results.push(ScenarioResult {
            name: "two_client_walk_chat_despawn",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "movement" {
        let t = Instant::now();
        let outcome = movement_validation(addr).await;
        results.push(ScenarioResult {
            name: "movement_validation",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "chat" {
        let t = Instant::now();
        let outcome = chat_limits(addr).await;
        results.push(ScenarioResult {
            name: "chat_limits",
            outcome,
            elapsed: t.elapsed(),
        });

        let t = Instant::now();
        let outcome = login_validation(addr).await;
        results.push(ScenarioResult {
            name: "login_validation",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "negative" {
        let t = Instant::now();
        let outcome = negative_protocol_and_framing(addr).await;
        results.push(ScenarioResult {
            name: "negative_protocol_and_framing",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "combat_negative" {
        let t = Instant::now();
        let outcome = combat_negative_rules(addr).await;
        results.push(ScenarioResult {
            name: "combat_negative_rules",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "combat" {
        let t = Instant::now();
        let outcome = npc_roster_and_combat_progression(addr).await;
        results.push(ScenarioResult {
            name: "npc_roster_and_combat_progression",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "persistence" {
        let t = Instant::now();
        let outcome = persistence_across_reconnect(addr).await;
        results.push(ScenarioResult {
            name: "persistence_across_reconnect",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "terrain" {
        let t = Instant::now();
        let outcome = terrain_elevation_sync(addr).await;
        results.push(ScenarioResult {
            name: "terrain_elevation_sync",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "auth" {
        let t = Instant::now();
        let outcome = auth_register_login_negative(addr).await;
        results.push(ScenarioResult {
            name: "auth_register_login_negative",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "characters" {
        let t = Instant::now();
        let outcome = character_crud_and_five_cap(addr).await;
        results.push(ScenarioResult {
            name: "character_crud_and_five_cap",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "character_switch" {
        let t = Instant::now();
        let outcome = character_switch_and_persistence(addr).await;
        results.push(ScenarioResult {
            name: "character_switch_and_persistence",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "classes" {
        let t = Instant::now();
        let outcome = classes_creation_validation_and_resources(addr).await;
        results.push(ScenarioResult {
            name: "classes_creation_validation_and_resources",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "combat_effects" {
        let t = Instant::now();
        let outcome = combat_effects_aoe_root_dot_and_coop_heal(addr).await;
        results.push(ScenarioResult {
            name: "combat_effects_aoe_root_dot_and_coop_heal",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "loot_inventory" {
        let t = Instant::now();
        let outcome = loot_inventory_and_equipment(addr).await;
        results.push(ScenarioResult {
            name: "loot_inventory_and_equipment",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "quests_vendors" {
        let t = Instant::now();
        let outcome = friendly_npcs_invulnerable_and_range(addr).await;
        results.push(ScenarioResult {
            name: "friendly_npcs_invulnerable_and_range",
            outcome,
            elapsed: t.elapsed(),
        });

        let t = Instant::now();
        let outcome = quest_lifecycle_abandon_and_persistence(addr).await;
        results.push(ScenarioResult {
            name: "quest_lifecycle_abandon_and_persistence",
            outcome,
            elapsed: t.elapsed(),
        });

        let t = Instant::now();
        let outcome = vendor_catalog_buy_sell_and_persistence(addr).await;
        results.push(ScenarioResult {
            name: "vendor_catalog_buy_sell_and_persistence",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "m12_equipment" {
        let t = Instant::now();
        let outcome = m12_equipment_spawn_and_updates(addr).await;
        results.push(ScenarioResult {
            name: "m12_equipment_spawn_and_updates",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "m14_world_expansion" {
        let t = Instant::now();
        let outcome = m14_world_expansion_portals_isolation_and_persistence(addr).await;
        results.push(ScenarioResult {
            name: "m14_world_expansion_portals_isolation_and_persistence",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "m17_living_world" {
        let t = Instant::now();
        let outcome = m17_world_objects_seats_doors_and_harvest(addr).await;
        results.push(ScenarioResult {
            name: "m17_world_objects_seats_doors_and_harvest",
            outcome,
            elapsed: t.elapsed(),
        });

        let t = Instant::now();
        let outcome = m17_authoritative_patrols_and_anchored_hub_npcs(addr).await;
        results.push(ScenarioResult {
            name: "m17_authoritative_patrols_and_anchored_hub_npcs",
            outcome,
            elapsed: t.elapsed(),
        });

        let t = Instant::now();
        let outcome = m17_party_lifecycle_cross_zone_chat_and_shared_credit(addr).await;
        results.push(ScenarioResult {
            name: "m17_party_lifecycle_cross_zone_chat_and_shared_credit",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    if run_all || suite == "timeout" {
        let t = Instant::now();
        let outcome = idle_timeout_despawn(addr, idle_timeout_ms).await;
        results.push(ScenarioResult {
            name: "idle_timeout_despawn",
            outcome,
            elapsed: t.elapsed(),
        });
    }

    results
}
