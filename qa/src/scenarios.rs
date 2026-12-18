//! Live Milestone 1, Milestone 2, and Milestone 3 integration and negative test scenarios against `aethervale-server`.

use crate::client::{HeadlessClient, NpcSpawn};
use crate::protocol::{
    arcane_bolt_damage, expected_step, max_hp_for_level, melee_strike_damage, xp_to_next,
    ClientMessage, EntitySnapshot, ServerMessage, Vec3, ARCANE_BOLT_COOLDOWN_MS, CHAT_MAX_CHARS,
    CHAT_RATE_LIMIT_COUNT, MAX_FRAME_LEN, MELEE_STRIKE_COOLDOWN_MS, MEND_COOLDOWN_MS,
    NPC_ENTITY_ID_START, PLAYER_START_HP, PLAYER_START_LEVEL, PLAYER_START_XP, PROTOCOL_VERSION,
    RUN_SPEED, SPAWN_MAX_RADIUS, STARTER_NPC_COUNT, TICK_DT, TIMBER_WOLF_XP, ZONE_MAX_X,
    ZONE_MAX_Z, ZONE_MIN_X, ZONE_MIN_Z,
};
use crate::terrain::AnalyticalTerrain;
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
    if info.level != PLAYER_START_LEVEL
        || info.xp != PLAYER_START_XP
        || info.hp != PLAYER_START_HP
        || info.max_hp != PLAYER_START_HP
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

/// Scenario 5: Login name validation and case-insensitive uniqueness.
pub async fn login_validation(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();
    let mut c = HeadlessClient::connect(addr).await?;
    c.handshake().await?;

    for bad_name in ["ab", "bad name", "bad@name", "this_name_is_way_too_long_21"] {
        c.send(&ClientMessage::Login {
            name: bad_name.into(),
        })
        .await?;
        let resp = c
            .recv(Duration::from_secs(2))
            .await?
            .ok_or_else(|| format!("server closed socket on invalid name '{bad_name}'"))?;
        match resp {
            ServerMessage::LoginReject { reason } if reason == "name_invalid" => {}
            other => {
                return Err(format!(
                    "expected LoginReject(name_invalid) for '{bad_name}', got {other:?}"
                ))
            }
        }
    }

    let valid = format!("QaName_{tag}");
    c.login(&valid).await?;

    let mut c2 = HeadlessClient::connect(addr).await?;
    c2.handshake().await?;
    c2.send(&ClientMessage::Login {
        name: valid.to_lowercase(),
    })
    .await?;
    let resp = c2
        .recv(Duration::from_secs(2))
        .await?
        .ok_or_else(|| "server closed socket on name_taken".to_string())?;
    match resp {
        ServerMessage::LoginReject { reason } if reason == "name_taken" => {}
        other => {
            return Err(format!(
                "expected LoginReject(name_taken) for case-insensitive duplicate, got {other:?}"
            ))
        }
    }
    c2.login(&format!("QaName2_{tag}")).await?;
    Ok(())
}

/// Scenario 6: Negative framing, v0.1 & unknown protocol_version rejection, malformed JSON/UTF-8, state violations.
pub async fn negative_protocol_and_framing(addr: &str) -> Result<(), String> {
    // 6a: Legacy protocol_version = 1 AND unknown version = 99 -> HelloReject(supported_version: 2) + close.
    for bad_ver in [1u32, 99u32] {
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
        c.send(&ClientMessage::Login {
            name: "EarlyBird".into(),
        })
        .await?;
        let seen = c.expect_closed(Duration::from_secs(3)).await?;
        let got_err = seen
            .iter()
            .any(|m| matches!(m, ServerMessage::Error { code, .. } if code == "not_logged_in"));
        if !got_err {
            return Err(format!(
                "expected Error(not_logged_in) before close for pre-Hello Login, saw {seen:?}"
            ));
        }
    }

    // 6g: Gameplay message in Handshaked state -> Error("not_logged_in") + keep open.
    {
        let mut c = HeadlessClient::connect(addr).await?;
        c.handshake().await?;
        c.send(&ClientMessage::ChatSend {
            channel: "zone".into(),
            text: "too early".into(),
        })
        .await?;
        c.recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Error { code, .. } if code == "not_logged_in" => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected not_logged_in in Handshaked state: {e}"))?;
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
            other => return Err(format!("unexpected NPC archetype '{other}'")),
        }
    }
    if dummies != 1 || wolves != 3 || boars != 2 {
        return Err(format!(
            "unexpected starter NPC roster counts: dummies={dummies}, wolves={wolves}, boars={boars}"
        ));
    }
    Ok(())
}

/// Scenario 8 (M2): Combat negative rules (unknown_ability, invalid_target/PvP, out_of_range, on_cooldown).
pub async fn combat_negative_rules(addr: &str) -> Result<(), String> {
    let tag = unique_suffix();
    let (mut a, info_a) = HeadlessClient::connect_and_login(addr, &format!("QaNegA_{tag}")).await?;
    let npcs = a
        .collect_npc_spawns(STARTER_NPC_COUNT, Duration::from_secs(3))
        .await?;
    verify_starter_npc_roster(&npcs)?;

    let (mut b, info_b) = HeadlessClient::connect_and_login(addr, &format!("QaNegB_{tag}")).await?;

    let dummy = npcs
        .iter()
        .find(|n| n.archetype == "training_dummy")
        .ok_or_else(|| "training_dummy missing".to_string())?;
    let boar = npcs
        .iter()
        .find(|n| n.archetype == "wild_boar")
        .ok_or_else(|| "wild_boar missing".to_string())?;

    // 1. unknown_ability -> Error("unknown_ability"), keep open.
    a.use_ability("fireball", Some(dummy.entity_id)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "unknown_ability" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected unknown_ability: {e}"))?;

    // 2. Bogus target_id -> Error("invalid_target"), keep open.
    a.select_target(Some(9_999_999)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "invalid_target" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected invalid_target for bogus target_id: {e}"))?;

    // 3. PvP disabled -> damage ability on another player returns Error("invalid_target").
    a.use_ability("arcane_bolt", Some(info_b.entity_id)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "invalid_target" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected invalid_target for PvP arcane_bolt: {e}"))?;

    a.use_ability("melee_strike", Some(info_b.entity_id))
        .await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "invalid_target" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected invalid_target for PvP melee_strike: {e}"))?;

    // 4. Self-damage -> Error("invalid_target").
    a.use_ability("arcane_bolt", Some(info_a.entity_id)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "invalid_target" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected invalid_target for self-damage: {e}"))?;

    // 5. out_of_range: melee_strike on Training Dummy (~11.3 m away > 3.5 m) and arcane_bolt on Wild Boar (> 30 m > 20 m).
    a.use_ability("melee_strike", Some(dummy.entity_id)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "out_of_range" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected out_of_range for distant melee_strike: {e}"))?;

    a.use_ability("arcane_bolt", Some(boar.entity_id)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "out_of_range" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected out_of_range for distant arcane_bolt: {e}"))?;

    // 6. on_cooldown: cast arcane_bolt at dummy (in range), then immediately cast again.
    a.use_ability("arcane_bolt", Some(dummy.entity_id)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::AbilityCooldown { ability_id, .. } if ability_id == "arcane_bolt" => {
            Some(())
        }
        _ => None,
    })
    .await
    .map_err(|e| format!("expected AbilityCooldown for initial arcane_bolt: {e}"))?;

    a.use_ability("arcane_bolt", Some(dummy.entity_id)).await?;
    a.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Error { code, .. } if code == "on_cooldown" => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("expected on_cooldown for immediate recast: {e}"))?;

    // Both connections remain healthy.
    a.ping(201, 20100).await?;
    b.ping(202, 20200).await?;
    Ok(())
}

/// Helper: kill a targeted NPC using `arcane_bolt` + `melee_strike` (and `mend` when injured),
/// returning the `ProgressionUpdate` received on kill.
async fn fight_and_kill_npc(
    client: &mut HeadlessClient,
    self_id: u64,
    npc: &NpcSpawn,
    mend_verified: &mut bool,
) -> Result<(u32, u32, u32, u32, bool), String> {
    // Walk within 12 m of the wolf so arcane_bolt is in range and the wolf aggros/chases us.
    client
        .walk_within_range(self_id, npc.position, 12.0, 180)
        .await?;
    client.select_target(Some(npc.entity_id)).await?;

    let mut next_melee = Instant::now();
    let mut next_bolt = Instant::now();
    let mut next_mend = Instant::now();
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
                if target_id == self_id && kind == "heal" && ability_id == "mend" {
                    *mend_verified = true;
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
                    if me.hp < me.max_hp && now >= next_mend {
                        client.use_ability("mend", None).await?;
                        next_mend = now + Duration::from_millis(u64::from(MEND_COOLDOWN_MS) + 150);
                    }
                    if dist <= 19.0 && now >= next_bolt {
                        client.use_ability("arcane_bolt", None).await?;
                        next_bolt =
                            now + Duration::from_millis(u64::from(ARCANE_BOLT_COOLDOWN_MS) + 150);
                    }
                    if dist <= 3.2 && now >= next_melee {
                        client.use_ability("melee_strike", None).await?;
                        next_melee =
                            now + Duration::from_millis(u64::from(MELEE_STRIKE_COOLDOWN_MS) + 150);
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

    // Cast arcane_bolt using selected target (target_id: None) and verify cooldown + damage event.
    c.use_ability("arcane_bolt", None).await?;
    let mut got_cd = false;
    let mut got_dmg = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline && (!got_cd || !got_dmg) {
        match c.recv(Duration::from_millis(500)).await? {
            Some(ServerMessage::AbilityCooldown {
                ability_id,
                cooldown_ms,
                ..
            }) if ability_id == "arcane_bolt" && cooldown_ms == ARCANE_BOLT_COOLDOWN_MS => {
                got_cd = true;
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
                && ability_id == "arcane_bolt"
                && kind == "damage"
                && amount == arcane_bolt_damage(1) =>
            {
                got_dmg = true;
            }
            Some(_) => {}
            None => return Err("connection closed during arcane_bolt check".into()),
        }
    }
    if !got_cd || !got_dmg {
        return Err(format!(
            "arcane_bolt check incomplete: got_cd={got_cd}, got_dmg={got_dmg}"
        ));
    }

    // Walk into melee range of Training Dummy and cast melee_strike.
    c.walk_within_range(info.entity_id, dummy.position, 2.5, 100)
        .await?;
    c.use_ability("melee_strike", Some(dummy.entity_id)).await?;
    let mut got_melee_cd = false;
    let mut got_melee_dmg = false;
    let deadline = Instant::now() + Duration::from_secs(2);
    while Instant::now() < deadline && (!got_melee_cd || !got_melee_dmg) {
        match c.recv(Duration::from_millis(500)).await? {
            Some(ServerMessage::AbilityCooldown {
                ability_id,
                cooldown_ms,
                ..
            }) if ability_id == "melee_strike" && cooldown_ms == MELEE_STRIKE_COOLDOWN_MS => {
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
                && ability_id == "melee_strike"
                && kind == "damage"
                && amount == melee_strike_damage(1) =>
            {
                got_melee_dmg = true;
            }
            Some(_) => {}
            None => return Err("connection closed during melee_strike check".into()),
        }
    }
    if !got_melee_cd || !got_melee_dmg {
        return Err(format!(
            "melee_strike check incomplete: got_cd={got_melee_cd}, got_dmg={got_melee_dmg}"
        ));
    }

    // Kill all 3 Timber Wolves (3 * 35 XP = 105 XP -> Level 2 with 5 XP, max_hp = 120).
    let mut mend_verified = false;
    for (idx, wolf) in wolves.iter().enumerate() {
        let (level, xp, next_xp, max_hp, leveled_up) =
            fight_and_kill_npc(&mut c, info.entity_id, wolf, &mut mend_verified).await?;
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
            if level != 2
                || xp != expected_carry
                || next_xp != xp_to_next(2)
                || max_hp != max_hp_for_level(2)
                || !leveled_up
            {
                return Err(format!(
                    "expected level-up to L2 (xp={expected_carry}/200, max_hp=120) after 3rd wolf, got level={level} xp={xp}/{next_xp} max_hp={max_hp} leveled_up={leveled_up}"
                ));
            }
        }
    }

    // Ensure Mend works even if wolves didn't land a hit before dying.
    if !mend_verified {
        c.use_ability("mend", None).await?;
        c.recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::AbilityCooldown {
                ability_id,
                cooldown_ms,
                ..
            } if ability_id == "mend" && cooldown_ms == MEND_COOLDOWN_MS => Some(()),
            _ => None,
        })
        .await
        .map_err(|e| format!("expected AbilityCooldown for mend: {e}"))?;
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

/// Tolerance (meters) for live authoritative `Position.y` vs `protocol/terrain/zone_1.json`.
const TERRAIN_LIVE_TOLERANCE_M: f32 = 0.01;

fn assert_y_matches_terrain(
    terrain: &AnalyticalTerrain,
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
    let terrain = AnalyticalTerrain::zone_1();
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
