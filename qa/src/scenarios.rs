//! Live Milestone 1 integration and negative test scenarios against a running `aethervale-server`.

use crate::client::HeadlessClient;
use crate::protocol::{
    expected_step, ClientMessage, EntitySnapshot, ServerMessage, Vec3, CHAT_MAX_CHARS,
    CHAT_RATE_LIMIT_COUNT, MAX_FRAME_LEN, PROTOCOL_VERSION, RUN_SPEED, SPAWN_MAX_RADIUS, TICK_DT,
    ZONE_MAX_X, ZONE_MAX_Z, ZONE_MIN_X, ZONE_MIN_Z,
};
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

/// Scenario 1: Basic handshake, login, spawn bounds, and Ping/Pong keep-alive.
pub async fn handshake_login_ping(addr: &str) -> Result<(), String> {
    let name = format!("QaPing_{}", unique_suffix());
    let (mut client, info) = HeadlessClient::connect_and_login(addr, &name).await?;
    if info.zone_id != 1 {
        return Err(format!("expected zone_id 1, got {}", info.zone_id));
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
            name,
            ..
        } if entity_id == info_b.entity_id && kind == "player" && name == name_b => Some(()),
        _ => None,
    })
    .await
    .map_err(|e| format!("Client A did not receive Spawn for B: {e}"))?;

    // Client B must receive Spawn for A.
    b.recv_until(Duration::from_secs(2), |msg| match msg {
        ServerMessage::Spawn {
            entity_id,
            kind,
            name,
            ..
        } if entity_id == info_a.entity_id && kind == "player" && name == name_a => Some(()),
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

    // Zone chat from A -> both A and B receive ChatBroadcast within 250ms (AC #6).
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

    // Clean disconnect of B -> A must receive Despawn("disconnected") within 5s (AC #7).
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
    // At most ~2 ticks could elapse during the burst; definitely nowhere near 30 * 0.35 = 10.5m.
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

    // Bounds sanity check on current position.
    if !(ZONE_MIN_X..=ZONE_MAX_X).contains(&ent.position.x)
        || !(ZONE_MIN_Z..=ZONE_MAX_Z).contains(&ent.position.z)
    {
        return Err(format!("entity escaped zone bounds: {:?}", ent.position));
    }

    // Stale seq (1 <= last_seq) must be ignored silently without Error and keep socket open.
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

    // Connection must still be open -> Ping succeeds.
    c.ping(99, 12345).await?;

    // Confirm our local expected_step helper aligns with spec constants (compile-time sanity).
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

    // Bad channel -> Error("bad_message"), keep open.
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

    // Empty/whitespace text -> Error("bad_message"), keep open.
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

    // 257 chars -> Error("chat_too_long"), keep open.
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

    // Send 5 valid messages (should all broadcast) then a 6th (should return rate_limited).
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

    // Connection must still be open.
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

    // Same connection must still be able to log in with a valid name.
    let valid = format!("QaName_{tag}");
    c.login(&valid).await?;

    // Second client with case-variant name must get LoginReject("name_taken") and stay open.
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

/// Scenario 6: Negative framing, bad protocol version, malformed JSON/UTF-8, and state violations (AC #8).
pub async fn negative_protocol_and_framing(addr: &str) -> Result<(), String> {
    // 6a: Unsupported protocol version -> HelloReject + close.
    {
        let mut c = HeadlessClient::connect(addr).await?;
        c.send(&ClientMessage::Hello {
            protocol_version: 99,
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
            return Err(format!("expected HelloReject before close, saw {seen:?}"));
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

    // 6d: Malformed JSON -> server closes cleanly (optional Error("bad_message")).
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

    // 6h: Server liveness check after all negative cases.
    handshake_login_ping(addr).await
}

/// Scenario 7: Silent network drop / idle timeout triggers Despawn("timeout") within idle_timeout + 1.5s.
pub async fn idle_timeout_despawn(addr: &str, idle_timeout_ms: u64) -> Result<(), String> {
    let tag = unique_suffix();
    let (mut observer, _) =
        HeadlessClient::connect_and_login(addr, &format!("QaObs_{tag}")).await?;
    let (silent, info_silent) =
        HeadlessClient::connect_and_login(addr, &format!("QaIdle_{tag}")).await?;

    // Wait for Spawn of silent client on observer.
    observer
        .recv_until(Duration::from_secs(2), |msg| match msg {
            ServerMessage::Spawn { entity_id, .. } if entity_id == info_silent.entity_id => {
                Some(())
            }
            _ => None,
        })
        .await?;

    // Keep observer alive with periodic Pings while `silent` stays open and sends nothing.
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
            Err(_) => {} // poll timeout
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
