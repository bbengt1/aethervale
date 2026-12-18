//! End-to-end TCP integration tests for Milestone 1 (`protocol/messages.md` v0.1).

use aethervale_server::config::ServerConfig;
use aethervale_server::protocol::{
    decode_server_payload, encode_frame, ClientMessage, DespawnReason, ErrorCode,
    HelloRejectReason, LoginRejectReason, ServerMessage, PROTOCOL_VERSION, RUN_SPEED, TICK_DT,
    TICK_RATE_HZ, ZONE_MAX_X,
};
use aethervale_server::start_server;
use std::net::SocketAddr;
use std::time::Duration;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::TcpStream;

struct TestClient {
    stream: TcpStream,
}

impl TestClient {
    async fn connect(addr: SocketAddr) -> Self {
        let stream = TcpStream::connect(addr).await.expect("connect");
        stream.set_nodelay(true).expect("nodelay");
        Self { stream }
    }

    async fn send(&mut self, msg: &ClientMessage) {
        let frame = encode_frame(msg).expect("encode");
        self.stream.write_all(&frame).await.expect("write");
    }

    async fn send_raw(&mut self, bytes: &[u8]) {
        self.stream.write_all(bytes).await.expect("write_raw");
    }

    async fn recv(&mut self) -> Option<ServerMessage> {
        let mut hdr = [0u8; 4];
        match tokio::time::timeout(Duration::from_secs(2), self.stream.read_exact(&mut hdr)).await {
            Ok(Ok(_)) => {}
            Ok(Err(_)) => return None,
            Err(_) => panic!("timed out waiting for server frame"),
        }
        let len = u32::from_be_bytes(hdr) as usize;
        let mut buf = vec![0u8; len];
        self.stream.read_exact(&mut buf).await.expect("read body");
        Some(decode_server_payload(&buf).expect("decode ServerMessage"))
    }

    async fn recv_matching<F>(&mut self, mut pred: F) -> ServerMessage
    where
        F: FnMut(&ServerMessage) -> bool,
    {
        for _ in 0..40 {
            let msg = self.recv().await.expect("unexpected EOF");
            if pred(&msg) {
                return msg;
            }
        }
        panic!("did not receive matching ServerMessage within 40 frames");
    }

    async fn hello_and_login(&mut self, name: &str) -> u64 {
        self.send(&ClientMessage::Hello {
            protocol_version: PROTOCOL_VERSION,
            client_version: "0.1.0-test".into(),
        })
        .await;
        match self.recv().await.expect("HelloAck") {
            ServerMessage::HelloAck {
                protocol_version,
                server_tick_rate,
            } => {
                assert_eq!(protocol_version, PROTOCOL_VERSION);
                assert_eq!(server_tick_rate, TICK_RATE_HZ);
            }
            other => panic!("expected HelloAck, got {other:?}"),
        }

        self.send(&ClientMessage::Login {
            name: name.to_string(),
        })
        .await;
        match self.recv().await.expect("LoginOk") {
            ServerMessage::LoginOk { entity_id, .. } => entity_id,
            other => panic!("expected LoginOk, got {other:?}"),
        }
    }
}

fn test_config() -> ServerConfig {
    ServerConfig {
        bind: "127.0.0.1:0".to_string(),
        max_players: 10,
        idle_timeout_ms: 5_000,
        handshake_timeout_ms: 2_000,
    }
}

#[tokio::test]
async fn two_clients_spawn_move_chat_and_despawn() {
    let server = start_server(test_config()).await.expect("start_server");

    let mut c1 = TestClient::connect(server.local_addr).await;
    let id1 = c1.hello_and_login("Brent").await;

    let mut c2 = TestClient::connect(server.local_addr).await;
    let id2 = c2.hello_and_login("Stacey").await;
    assert_ne!(id1, id2);

    // Both clients must see each other's Spawn.
    let spawn_for_c2 = c2
        .recv_matching(|m| matches!(m, ServerMessage::Spawn { entity_id, .. } if *entity_id == id1))
        .await;
    assert!(matches!(spawn_for_c2, ServerMessage::Spawn { name, .. } if name == "Brent"));

    let spawn_for_c1 = c1
        .recv_matching(|m| matches!(m, ServerMessage::Spawn { entity_id, .. } if *entity_id == id2))
        .await;
    assert!(matches!(spawn_for_c1, ServerMessage::Spawn { name, .. } if name == "Stacey"));

    // Move c1 forward at run speed for 1 tick and verify snapshot updates.
    c1.send(&ClientMessage::MoveInput {
        seq: 1,
        forward: 1,
        strafe: 0,
        turn: 0,
        yaw: 0.0,
        run: true,
    })
    .await;

    let snap = c1
        .recv_matching(|m| {
            matches!(
                m,
                ServerMessage::WorldSnapshot {
                    last_processed_seq: 1,
                    ..
                }
            )
        })
        .await;

    if let ServerMessage::WorldSnapshot { entities, .. } = snap {
        let e1 = entities.iter().find(|e| e.entity_id == id1).unwrap();
        assert!((e1.position.z - (-RUN_SPEED * TICK_DT)).abs() < 1e-4);
        assert!((e1.speed - RUN_SPEED).abs() < 1e-3);
    }

    // Next tick with no new MoveInput must stop c1 (speed == 0.0).
    let stopped_snap = c1
        .recv_matching(|m| {
            matches!(m, ServerMessage::WorldSnapshot { entities, .. }
                if entities.iter().any(|e| e.entity_id == id1 && e.speed == 0.0))
        })
        .await;
    assert!(matches!(stopped_snap, ServerMessage::WorldSnapshot { .. }));

    // Chat broadcast reaches both clients.
    c1.send(&ClientMessage::ChatSend {
        channel: "zone".into(),
        text: "Hello, Aethervale!".into(),
    })
    .await;

    let chat1 = c1
        .recv_matching(|m| matches!(m, ServerMessage::ChatBroadcast { .. }))
        .await;
    let chat2 = c2
        .recv_matching(|m| matches!(m, ServerMessage::ChatBroadcast { .. }))
        .await;
    for chat in [chat1, chat2] {
        assert!(matches!(
            chat,
            ServerMessage::ChatBroadcast {
                from_entity_id,
                from_name,
                text,
                ..
            } if from_entity_id == id1 && from_name == "Brent" && text == "Hello, Aethervale!"
        ));
    }

    // Ping / Pong keep-alive.
    c1.send(&ClientMessage::Ping {
        nonce: 99,
        client_time_ms: 123_456,
    })
    .await;
    let pong = c1
        .recv_matching(|m| matches!(m, ServerMessage::Pong { nonce: 99, .. }))
        .await;
    assert!(matches!(
        pong,
        ServerMessage::Pong {
            nonce: 99,
            client_time_ms: 123_456,
            ..
        }
    ));

    // Clean disconnect triggers Despawn("disconnected") on the other client.
    drop(c2);
    let despawn = c1
        .recv_matching(
            |m| matches!(m, ServerMessage::Despawn { entity_id, .. } if *entity_id == id2),
        )
        .await;
    assert!(matches!(
        despawn,
        ServerMessage::Despawn {
            reason: DespawnReason::Disconnected,
            ..
        }
    ));

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
}

#[tokio::test]
async fn flood_move_input_cannot_speed_hack_and_clamps_bounds() {
    let server = start_server(test_config()).await.expect("start_server");
    let mut c = TestClient::connect(server.local_addr).await;
    let id = c.hello_and_login("Runner").await;

    // Flood 20 MoveInputs in one burst (much faster than a single 50 ms tick).
    for seq in 1..=20 {
        c.send(&ClientMessage::MoveInput {
            seq,
            forward: 0,
            strafe: 1,
            turn: 0,
            yaw: 0.0,
            run: true,
        })
        .await;
    }

    let snap = c
        .recv_matching(|m| {
            matches!(
                m,
                ServerMessage::WorldSnapshot {
                    last_processed_seq: 20,
                    ..
                }
            )
        })
        .await;
    if let ServerMessage::WorldSnapshot { entities, .. } = snap {
        let e = entities.iter().find(|e| e.entity_id == id).unwrap();
        // At most a few ticks could have elapsed; definitely far less than 20 * 0.35 = 7.0 m.
        assert!(e.position.x <= ZONE_MAX_X);
        assert!(
            e.position.x < 1.5,
            "flood moved too far: x={}",
            e.position.x
        );
    }

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
}

#[tokio::test]
async fn login_rejects_keep_connection_open_for_retry() {
    let mut cfg = test_config();
    cfg.max_players = 1;
    let server = start_server(cfg).await.expect("start_server");

    let mut c1 = TestClient::connect(server.local_addr).await;
    c1.send(&ClientMessage::Hello {
        protocol_version: PROTOCOL_VERSION,
        client_version: "0.1.0".into(),
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::HelloAck { .. })
    ));

    // Invalid name -> LoginReject(NameInvalid), socket stays open.
    c1.send(&ClientMessage::Login { name: "x".into() }).await;
    assert_eq!(
        c1.recv().await,
        Some(ServerMessage::LoginReject {
            reason: LoginRejectReason::NameInvalid
        })
    );

    // Retry with valid name succeeds on same socket.
    c1.send(&ClientMessage::Login {
        name: "Alice".into(),
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::LoginOk { .. })
    ));

    // Second client hits NameTaken (case-insensitive) and then ZoneFull.
    let mut c2 = TestClient::connect(server.local_addr).await;
    c2.send(&ClientMessage::Hello {
        protocol_version: PROTOCOL_VERSION,
        client_version: "0.1.0".into(),
    })
    .await;
    assert!(matches!(
        c2.recv().await,
        Some(ServerMessage::HelloAck { .. })
    ));

    c2.send(&ClientMessage::Login {
        name: "alice".into(),
    })
    .await;
    assert_eq!(
        c2.recv().await,
        Some(ServerMessage::LoginReject {
            reason: LoginRejectReason::NameTaken
        })
    );

    c2.send(&ClientMessage::Login { name: "Bob".into() }).await;
    assert_eq!(
        c2.recv().await,
        Some(ServerMessage::LoginReject {
            reason: LoginRejectReason::ZoneFull
        })
    );

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
}

#[tokio::test]
async fn chat_limits_and_rate_limiting() {
    let server = start_server(test_config()).await.expect("start_server");
    let mut c = TestClient::connect(server.local_addr).await;
    let _ = c.hello_and_login("Chatter").await;

    // Too long -> ChatTooLong, socket stays open.
    c.send(&ClientMessage::ChatSend {
        channel: "zone".into(),
        text: "x".repeat(257),
    })
    .await;
    let err = c
        .recv_matching(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(matches!(
        err,
        ServerMessage::Error {
            code: ErrorCode::ChatTooLong,
            ..
        }
    ));

    // 5 valid messages succeed, 6th hits RateLimited.
    for i in 1..=5 {
        c.send(&ClientMessage::ChatSend {
            channel: "zone".into(),
            text: format!("msg {i}"),
        })
        .await;
        let _ = c
            .recv_matching(|m| matches!(m, ServerMessage::ChatBroadcast { .. }))
            .await;
    }

    c.send(&ClientMessage::ChatSend {
        channel: "zone".into(),
        text: "msg 6".into(),
    })
    .await;
    let rl = c
        .recv_matching(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(matches!(
        rl,
        ServerMessage::Error {
            code: ErrorCode::RateLimited,
            ..
        }
    ));

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
}

#[tokio::test]
async fn idle_timeout_despawns_player_with_timeout_reason() {
    let mut cfg = test_config();
    cfg.idle_timeout_ms = 250;
    let server = start_server(cfg).await.expect("start_server");

    let mut active = TestClient::connect(server.local_addr).await;
    let _ = active.hello_and_login("Active").await;

    let mut silent = TestClient::connect(server.local_addr).await;
    let silent_id = silent.hello_and_login("Silent").await;

    // Keep `active` alive with periodic Pings while `silent` sends nothing.
    let despawn = tokio::time::timeout(Duration::from_secs(2), async {
        loop {
            active
                .send(&ClientMessage::Ping {
                    nonce: 1,
                    client_time_ms: 0,
                })
                .await;
            let msg = active.recv().await.expect("active stays connected");
            if let ServerMessage::Despawn { entity_id, reason } = msg {
                if entity_id == silent_id {
                    break reason;
                }
            }
        }
    })
    .await
    .expect("expected timeout despawn");

    assert_eq!(despawn, DespawnReason::Timeout);
    // Keep `silent` alive until after assertion so it's a genuine idle timeout, not EOF.
    drop(silent);

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
}

#[tokio::test]
async fn negative_protocol_cases_disconnect_cleanly() {
    let server = start_server(test_config()).await.expect("start_server");

    // 1. Unsupported protocol version -> HelloReject then close.
    {
        let mut c = TestClient::connect(server.local_addr).await;
        c.send(&ClientMessage::Hello {
            protocol_version: 99,
            client_version: "0.1.0".into(),
        })
        .await;
        assert_eq!(
            c.recv().await,
            Some(ServerMessage::HelloReject {
                reason: HelloRejectReason::UnsupportedProtocolVersion,
                supported_version: PROTOCOL_VERSION,
            })
        );
        assert_eq!(c.recv().await, None);
    }

    // 2. Zero-length frame closes cleanly.
    {
        let mut c = TestClient::connect(server.local_addr).await;
        c.send_raw(&0u32.to_be_bytes()).await;
        assert_eq!(c.recv().await, None);
    }

    // 3. Oversized frame (> 64 KiB) closes cleanly without crashing server.
    {
        let mut c = TestClient::connect(server.local_addr).await;
        c.send_raw(&(65_537u32).to_be_bytes()).await;
        assert_eq!(c.recv().await, None);
    }

    // 4. Malformed JSON sends Error(BadMessage) and closes.
    {
        let mut c = TestClient::connect(server.local_addr).await;
        let bad = b"{not valid json";
        let mut raw = Vec::new();
        raw.extend_from_slice(&(bad.len() as u32).to_be_bytes());
        raw.extend_from_slice(bad);
        c.send_raw(&raw).await;
        assert!(matches!(
            c.recv().await,
            Some(ServerMessage::Error {
                code: ErrorCode::BadMessage,
                ..
            })
        ));
        assert_eq!(c.recv().await, None);
    }

    // 5. Non-Hello message in Connected state sends Error(NotLoggedIn) and closes.
    {
        let mut c = TestClient::connect(server.local_addr).await;
        c.send(&ClientMessage::Login {
            name: "Early".into(),
        })
        .await;
        assert!(matches!(
            c.recv().await,
            Some(ServerMessage::Error {
                code: ErrorCode::NotLoggedIn,
                ..
            })
        ));
        assert_eq!(c.recv().await, None);
    }

    // 6. Server is still completely healthy after all malformed clients.
    let mut healthy = TestClient::connect(server.local_addr).await;
    let id = healthy.hello_and_login("Survivor").await;
    assert!(id >= 1);

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
}
