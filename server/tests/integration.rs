//! End-to-end TCP integration tests for Milestone 2 (`protocol/messages.md` v0.2).

use aethervale_server::config::{Argon2Profile, ServerConfig};
use aethervale_server::protocol::{
    decode_server_payload, AuthRejectReason, CharacterAction, CharacterActionRejectReason,
    CharacterAppearance, CharacterClass, ClientMessage, DespawnReason, ErrorCode,
    HelloRejectReason, ServerMessage, PROTOCOL_VERSION, RUN_SPEED, TICK_DT, TICK_RATE_HZ,
    ZONE_MAX_X,
};
use aethervale_server::start_server;
use std::net::SocketAddr;
use std::time::Duration;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::TcpStream;

struct TestClient {
    stream: TcpStream,
    zone_epoch: u64,
}

impl TestClient {
    async fn connect(addr: SocketAddr) -> Self {
        let stream = TcpStream::connect(addr).await.expect("connect");
        stream.set_nodelay(true).expect("nodelay");
        Self {
            stream,
            zone_epoch: 0,
        }
    }

    async fn send(&mut self, msg: &ClientMessage) {
        let frame =
            aethervale_server::protocol::encode_client_frame_with_epoch(msg, self.zone_epoch)
                .expect("encode");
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
        let msg = decode_server_payload(&buf).expect("decode ServerMessage");
        aethervale_server::protocol::update_client_zone_epoch(&msg, &mut self.zone_epoch);
        Some(msg)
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

    async fn hello(&mut self) {
        self.send(&ClientMessage::Hello {
            protocol_version: PROTOCOL_VERSION,
            client_version: "0.4.0-test".into(),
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
    }

    async fn hello_and_login(&mut self, name: &str) -> u64 {
        self.hello().await;
        let email = format!("{}@aethervale.test", name.to_ascii_lowercase());
        self.send(&ClientMessage::AuthRegister {
            email,
            password: "Password123!".into(),
        })
        .await;
        match self.recv().await.expect("AuthOk") {
            ServerMessage::AuthOk { .. } => {}
            other => panic!("expected AuthOk, got {other:?}"),
        }

        self.send(&ClientMessage::CharacterCreate {
            name: name.to_string(),
            class_id: "warrior".into(),
            appearance: CharacterAppearance::default(),
        })
        .await;
        let character_id = match self.recv().await.expect("CharacterCreated") {
            ServerMessage::CharacterCreated { character } => character.character_id,
            other => panic!("expected CharacterCreated, got {other:?}"),
        };

        self.send(&ClientMessage::CharacterEnterWorld { character_id })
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
        db_path: ":memory:".to_string(),
        respawn_scale: 0.05,
        argon2_profile: Argon2Profile::Fast,
        auth_rate_limit: 100,
        ..ServerConfig::default()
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
    c1.hello().await;
    c1.send(&ClientMessage::AuthRegister {
        email: "alice@aethervale.test".into(),
        password: "Password123!".into(),
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::AuthOk { .. })
    ));

    // Invalid character name -> CharacterActionReject(Create, NameInvalid), socket stays open.
    c1.send(&ClientMessage::CharacterCreate {
        name: "x".into(),
        class_id: "warrior".into(),
        appearance: CharacterAppearance::default(),
    })
    .await;
    assert_eq!(
        c1.recv().await,
        Some(ServerMessage::CharacterActionReject {
            action: CharacterAction::Create,
            reason: CharacterActionRejectReason::NameInvalid,
            retry_after_ms: None,
        })
    );

    // Retry with valid name succeeds on same socket.
    c1.send(&ClientMessage::CharacterCreate {
        name: "Alice".into(),
        class_id: "warrior".into(),
        appearance: CharacterAppearance::default(),
    })
    .await;
    let alice_id = match c1.recv().await {
        Some(ServerMessage::CharacterCreated { character }) => character.character_id,
        other => panic!("expected CharacterCreated, got {other:?}"),
    };
    c1.send(&ClientMessage::CharacterEnterWorld {
        character_id: alice_id,
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::LoginOk { .. })
    ));

    // Second account hits NameTaken (case-insensitive) on create and ZoneFull on enter_world.
    let mut c2 = TestClient::connect(server.local_addr).await;
    c2.hello().await;
    c2.send(&ClientMessage::AuthRegister {
        email: "bob@aethervale.test".into(),
        password: "Password123!".into(),
    })
    .await;
    assert!(matches!(
        c2.recv().await,
        Some(ServerMessage::AuthOk { .. })
    ));

    c2.send(&ClientMessage::CharacterCreate {
        name: "alice".into(),
        class_id: "warrior".into(),
        appearance: CharacterAppearance::default(),
    })
    .await;
    assert_eq!(
        c2.recv().await,
        Some(ServerMessage::CharacterActionReject {
            action: CharacterAction::Create,
            reason: CharacterActionRejectReason::NameTaken,
            retry_after_ms: None,
        })
    );

    c2.send(&ClientMessage::CharacterCreate {
        name: "Bob".into(),
        class_id: "warrior".into(),
        appearance: CharacterAppearance::default(),
    })
    .await;
    let bob_id = match c2.recv().await {
        Some(ServerMessage::CharacterCreated { character }) => character.character_id,
        other => panic!("expected CharacterCreated, got {other:?}"),
    };
    c2.send(&ClientMessage::CharacterEnterWorld {
        character_id: bob_id,
    })
    .await;
    assert_eq!(
        c2.recv().await,
        Some(ServerMessage::CharacterActionReject {
            action: CharacterAction::EnterWorld,
            reason: CharacterActionRejectReason::ZoneFull,
            retry_after_ms: None,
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
            if let ServerMessage::Despawn {
                entity_id, reason, ..
            } = msg
            {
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
        c.send(&ClientMessage::AuthLogin {
            email: "early@aethervale.test".into(),
            password: "Password123!".into(),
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

#[tokio::test]
async fn starter_npcs_spawn_and_combat_rules_enforced() {
    use aethervale_server::protocol::{
        CombatEventKind, EntityKind, ResourceType, ABILITY_FIREBALL, ABILITY_FLASH_HEAL,
        ABILITY_HEROIC_STRIKE, ABILITY_SECOND_WIND, NPC_ENTITY_ID_BASE,
    };

    let server = start_server(test_config()).await.expect("start_server");
    let mut c1 = TestClient::connect(server.local_addr).await;
    let id1 = c1.hello_and_login("WarriorOne").await;

    // Collect all 8 starter NPC Spawns (1_000_000..=1_000_007).
    let mut npc_ids = Vec::new();
    for _ in 0..8 {
        let msg = c1
            .recv_matching(|m| {
                matches!(
                    m,
                    ServerMessage::Spawn {
                        kind: EntityKind::Npc,
                        ..
                    }
                )
            })
            .await;
        if let ServerMessage::Spawn { entity_id, .. } = msg {
            npc_ids.push(entity_id);
        }
    }
    npc_ids.sort();
    assert_eq!(
        npc_ids,
        (NPC_ENTITY_ID_BASE..NPC_ENTITY_ID_BASE + 8).collect::<Vec<_>>()
    );

    // Target Training Dummy (at (8, 0, -8) -> ~11.3 m from origin).
    c1.send(&ClientMessage::TargetSelect {
        target_id: Some(NPC_ENTITY_ID_BASE),
    })
    .await;

    // Heroic Strike from origin (~11.3 m > 3.5 m) must return out_of_range.
    c1.send(&ClientMessage::AbilityUse {
        ability_id: ABILITY_HEROIC_STRIKE.to_string(),
        target_id: Some(NPC_ENTITY_ID_BASE),
    })
    .await;
    let err = c1
        .recv_matching(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(matches!(
        err,
        ServerMessage::Error {
            code: ErrorCode::OutOfRange,
            ..
        }
    ));

    // Wrong-class ability (Mage's fireball on a Warrior) returns unknown_ability.
    c1.send(&ClientMessage::AbilityUse {
        ability_id: ABILITY_FIREBALL.to_string(),
        target_id: Some(NPC_ENTITY_ID_BASE),
    })
    .await;
    let wrong_class_err = c1
        .recv_matching(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(matches!(
        wrong_class_err,
        ServerMessage::Error {
            code: ErrorCode::UnknownAbility,
            ..
        }
    ));

    // Self-heal Second Wind emits AbilityCooldown (with 1000 ms GCD) + CombatEvent(Heal).
    c1.send(&ClientMessage::AbilityUse {
        ability_id: ABILITY_SECOND_WIND.to_string(),
        target_id: None,
    })
    .await;
    let cd = c1
        .recv_matching(|m| matches!(m, ServerMessage::AbilityCooldown { .. }))
        .await;
    assert!(matches!(
        cd,
        ServerMessage::AbilityCooldown {
            ref ability_id,
            cooldown_ms: 12000,
            gcd_ms: 1000,
            ..
        } if ability_id == ABILITY_SECOND_WIND
    ));
    let heal = c1
        .recv_matching(|m| {
            matches!(
                m,
                ServerMessage::CombatEvent {
                    kind: CombatEventKind::Heal,
                    ..
                }
            )
        })
        .await;
    assert!(matches!(
        heal,
        ServerMessage::CombatEvent {
            source_id,
            target_id,
            amount: 30,
            ..
        } if source_id == id1 && target_id == id1
    ));

    // Immediate cast of another ability while GCD is active returns on_cooldown.
    c1.send(&ClientMessage::AbilityUse {
        ability_id: ABILITY_HEROIC_STRIKE.to_string(),
        target_id: Some(NPC_ENTITY_ID_BASE),
    })
    .await;
    let gcd_err = c1
        .recv_matching(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(matches!(
        gcd_err,
        ServerMessage::Error {
            code: ErrorCode::OnCooldown,
            ..
        }
    ));

    // Connect a Mage and cast Fireball (range 22 m) at Training Dummy + verify invalid_class reject.
    let mut c2 = TestClient::connect(server.local_addr).await;
    c2.hello().await;
    c2.send(&ClientMessage::AuthRegister {
        email: "mage@aethervale.test".into(),
        password: "Password123!".into(),
    })
    .await;
    assert!(matches!(
        c2.recv().await,
        Some(ServerMessage::AuthOk { .. })
    ));

    // Invalid class_id is rejected with CharacterActionReject(Create, InvalidClass).
    c2.send(&ClientMessage::CharacterCreate {
        name: "BadClass".into(),
        class_id: "paladin".into(),
        appearance: CharacterAppearance::default(),
    })
    .await;
    assert_eq!(
        c2.recv().await,
        Some(ServerMessage::CharacterActionReject {
            action: CharacterAction::Create,
            reason: CharacterActionRejectReason::InvalidClass,
            retry_after_ms: None,
        })
    );

    // Create Mage and enter world.
    c2.send(&ClientMessage::CharacterCreate {
        name: "Pyro".into(),
        class_id: "mage".into(),
        appearance: CharacterAppearance::default(),
    })
    .await;
    let mage_cid = match c2.recv().await {
        Some(ServerMessage::CharacterCreated { character }) => {
            assert_eq!(character.class_id, CharacterClass::Mage);
            character.character_id
        }
        other => panic!("expected CharacterCreated, got {other:?}"),
    };
    c2.send(&ClientMessage::CharacterEnterWorld {
        character_id: mage_cid,
    })
    .await;
    let id2 = match c2.recv().await {
        Some(ServerMessage::LoginOk {
            entity_id,
            class_id,
            max_hp,
            resource_type,
            resource,
            max_resource,
            ..
        }) => {
            assert_eq!(class_id, CharacterClass::Mage);
            assert_eq!(max_hp, 85);
            assert_eq!(resource_type, ResourceType::Mana);
            assert_eq!(resource, 100);
            assert_eq!(max_resource, 100);
            entity_id
        }
        other => panic!("expected LoginOk, got {other:?}"),
    };

    // Fireball hits Training Dummy for 22 damage.
    c2.send(&ClientMessage::AbilityUse {
        ability_id: ABILITY_FIREBALL.to_string(),
        target_id: Some(NPC_ENTITY_ID_BASE),
    })
    .await;
    let dmg = c2
        .recv_matching(|m| {
            matches!(
                m,
                ServerMessage::CombatEvent {
                    kind: CombatEventKind::Damage,
                    ..
                }
            )
        })
        .await;
    assert!(matches!(
        dmg,
        ServerMessage::CombatEvent {
            source_id,
            target_id,
            amount: 22,
            target_hp: 178,
            target_max_hp: 200,
            ..
        } if source_id == id2 && target_id == NPC_ENTITY_ID_BASE
    ));

    // Connect a Cleric and cast Flash Heal on the Warrior ally (co-op targeting).
    let mut c3 = TestClient::connect(server.local_addr).await;
    c3.hello().await;
    c3.send(&ClientMessage::AuthRegister {
        email: "cleric@aethervale.test".into(),
        password: "Password123!".into(),
    })
    .await;
    assert!(matches!(
        c3.recv().await,
        Some(ServerMessage::AuthOk { .. })
    ));
    c3.send(&ClientMessage::CharacterCreate {
        name: "Mender".into(),
        class_id: "cleric".into(),
        appearance: CharacterAppearance::default(),
    })
    .await;
    let cleric_cid = match c3.recv().await {
        Some(ServerMessage::CharacterCreated { character }) => character.character_id,
        other => panic!("expected CharacterCreated, got {other:?}"),
    };
    c3.send(&ClientMessage::CharacterEnterWorld {
        character_id: cleric_cid,
    })
    .await;
    let id3 = match c3.recv().await {
        Some(ServerMessage::LoginOk {
            entity_id,
            class_id,
            max_hp,
            ..
        }) => {
            assert_eq!(class_id, CharacterClass::Cleric);
            assert_eq!(max_hp, 105);
            entity_id
        }
        other => panic!("expected LoginOk, got {other:?}"),
    };

    c3.send(&ClientMessage::AbilityUse {
        ability_id: ABILITY_FLASH_HEAL.to_string(),
        target_id: Some(id1),
    })
    .await;
    let ally_heal = c3
        .recv_matching(|m| {
            matches!(
                m,
                ServerMessage::CombatEvent {
                    kind: CombatEventKind::Heal,
                    ..
                }
            )
        })
        .await;
    assert!(matches!(
        ally_heal,
        ServerMessage::CombatEvent {
            source_id,
            target_id,
            amount: 35,
            ..
        } if source_id == id3 && target_id == id1
    ));

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
}

#[tokio::test]
async fn character_position_persists_across_server_restart() {
    let tmp_db =
        std::env::temp_dir().join(format!("aethervale-m2-persist-{}.db", std::process::id()));
    let _ = std::fs::remove_file(&tmp_db);
    let db_str = tmp_db.to_string_lossy().to_string();

    // Run 1: login, move forward 5 ticks, disconnect, and shut down server.
    {
        let mut cfg = test_config();
        cfg.db_path = db_str.clone();
        let server = start_server(cfg).await.expect("start_server #1");

        let mut c1 = TestClient::connect(server.local_addr).await;
        let _id1 = c1.hello_and_login("PersistentHero").await;

        for seq in 1..=5 {
            c1.send(&ClientMessage::MoveInput {
                seq,
                forward: 1,
                strafe: 0,
                turn: 0,
                yaw: 0.0,
                run: true,
            })
            .await;
            let _ = c1
                .recv_matching(|m| {
                    matches!(
                        m,
                        ServerMessage::WorldSnapshot {
                            last_processed_seq,
                            ..
                        } if *last_processed_seq == seq
                    )
                })
                .await;
        }

        drop(c1);
        tokio::time::sleep(Duration::from_millis(100)).await;
        let _ = server.shutdown_tx.send(true);
        let _ = server.join_handle.await;
    }

    // Run 2: restart server against the exact same SQLite DB and verify restored position.
    {
        let mut cfg = test_config();
        cfg.db_path = db_str.clone();
        let server = start_server(cfg).await.expect("start_server #2");

        let mut c1 = TestClient::connect(server.local_addr).await;
        c1.hello().await;
        c1.send(&ClientMessage::AuthLogin {
            email: "persistenthero@aethervale.test".into(),
            password: "Password123!".into(),
        })
        .await;
        let char_id = match c1.recv().await.expect("AuthOk") {
            ServerMessage::AuthOk { characters, .. } => {
                assert_eq!(characters.len(), 1);
                characters[0].character_id
            }
            other => panic!("expected AuthOk, got {other:?}"),
        };
        c1.send(&ClientMessage::CharacterEnterWorld {
            character_id: char_id,
        })
        .await;
        match c1.recv().await.expect("LoginOk") {
            ServerMessage::LoginOk {
                position,
                level,
                max_hp,
                ..
            } => {
                assert!(
                    position.z < -1.0,
                    "expected saved z < -1.0 after restart, got {}",
                    position.z
                );
                assert_eq!(level, 1);
                assert_eq!(max_hp, 130);
            }
            other => panic!("expected LoginOk, got {other:?}"),
        }

        let _ = server.shutdown_tx.send(true);
        let _ = server.join_handle.await;
    }

    let _ = std::fs::remove_file(&tmp_db);
    let _ = std::fs::remove_file(format!("{db_str}-wal"));
    let _ = std::fs::remove_file(format!("{db_str}-shm"));
}

#[tokio::test]
async fn terrain_elevation_on_npcs_hill_walk_and_legacy_save() {
    use aethervale_server::persistence::{CharacterRecord, CharacterStore, SqliteCharacterStore};
    use aethervale_server::terrain::{HeightmapTerrain, TerrainSampler};

    let terrain = HeightmapTerrain::from_zone_1_spec();
    let tmp_db =
        std::env::temp_dir().join(format!("aethervale-m3-terrain-{}.db", std::process::id()));
    let db_str = tmp_db.to_string_lossy().to_string();
    let _ = std::fs::remove_file(&tmp_db);

    // Seed an account + character saved on a hill with legacy pos_y = 0.0.
    let hill_char_id: i64;
    {
        use aethervale_server::auth;
        use aethervale_server::persistence::AccountStore;
        let store = SqliteCharacterStore::open(&db_str).expect("open db");
        let hash = auth::hash_password("Password123!".into(), Argon2Profile::Fast)
            .await
            .expect("hash");
        let acc = store
            .register_account(
                "hill@aethervale.test".into(),
                "hill@aethervale.test".into(),
                hash,
            )
            .await
            .expect("register");
        let summary = store
            .create_character(
                acc.id,
                "HillHero".into(),
                CharacterClass::Warrior,
                CharacterAppearance::default(),
            )
            .await
            .expect("create");
        hill_char_id = summary.character_id;
        let mut legacy = CharacterRecord::new_starter(
            hill_char_id,
            acc.id,
            "HillHero".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        legacy.pos_x = 20.0;
        legacy.pos_y = 0.0;
        legacy.pos_z = -20.0;
        let seq = store.next_save_seq(legacy.id);
        store.save_seq(legacy, seq).await.expect("seed legacy save");
    }

    let mut cfg = test_config();
    cfg.max_players = 16;
    cfg.db_path = db_str.clone();
    let server = start_server(cfg).await.expect("start server");

    // 1. Saved character with pos_y=0.0 logs in and gets lifted to authoritative hill height.
    let mut c1 = TestClient::connect(server.local_addr).await;
    c1.hello().await;
    c1.send(&ClientMessage::AuthLogin {
        email: "hill@aethervale.test".into(),
        password: "Password123!".into(),
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::AuthOk { .. })
    ));
    c1.send(&ClientMessage::CharacterEnterWorld {
        character_id: hill_char_id,
    })
    .await;
    let expected_hill_y = terrain.height_at(20.0, -20.0);
    match c1.recv().await.expect("LoginOk") {
        ServerMessage::LoginOk { position, .. } => {
            assert!(
                (position.y - expected_hill_y).abs() <= 0.002,
                "expected legacy save lifted to y={expected_hill_y}, got {}",
                position.y
            );
        }
        other => panic!("expected LoginOk, got {other:?}"),
    }

    // 2. Verify all 6 starter NPCs in WorldSnapshot sit on authoritative terrain height.
    let mut checked_npcs = 0usize;
    for _ in 0..20 {
        if let Some(ServerMessage::WorldSnapshot { entities, .. }) = c1.recv().await {
            let npcs: Vec<_> = entities
                .iter()
                .filter(|e| e.entity_id >= 1_000_000)
                .collect();
            if npcs.len() == 9 {
                for npc in &npcs {
                    let expected = terrain.height_at(npc.position.x, npc.position.z);
                    assert!(
                        (npc.position.y - expected).abs() <= 0.002,
                        "NPC {} at ({}, {}) has y={}, expected {}",
                        npc.entity_id,
                        npc.position.x,
                        npc.position.z,
                        npc.position.y,
                        expected
                    );
                }
                checked_npcs = npcs.len();
                break;
            }
        }
    }
    assert_eq!(checked_npcs, 9, "expected 9 starter NPCs in WorldSnapshot");

    // 3. Walk across the hill and confirm authoritative y tracks terrain height.
    for seq in 1..=10u32 {
        c1.send(&ClientMessage::MoveInput {
            seq,
            forward: 1,
            strafe: 0,
            turn: 0,
            yaw: 0.0,
            run: true,
        })
        .await;
        tokio::time::sleep(Duration::from_millis(55)).await;
    }
    let mut moved_checked = false;
    for _ in 0..20 {
        if let Some(ServerMessage::WorldSnapshot { entities, .. }) = c1.recv().await {
            if let Some(me) = entities.iter().find(|e| e.entity_id < 1_000_000) {
                if me.position.z < -20.5 {
                    let expected = terrain.height_at(me.position.x, me.position.z);
                    assert!(
                        (me.position.y - expected).abs() <= 0.002,
                        "moved player at ({}, {}) has y={}, expected {}",
                        me.position.x,
                        me.position.z,
                        me.position.y,
                        expected
                    );
                    assert!(
                        me.position.y > 1.0,
                        "expected non-flat hill elevation, got {}",
                        me.position.y
                    );
                    moved_checked = true;
                    break;
                }
            }
        }
    }
    assert!(moved_checked, "expected player movement snapshot on hill");

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
    let _ = std::fs::remove_file(&tmp_db);
    let _ = std::fs::remove_file(format!("{db_str}-wal"));
    let _ = std::fs::remove_file(format!("{db_str}-shm"));
}

#[tokio::test]
async fn auth_register_login_duplicate_session_and_rate_limit() {
    let mut cfg = test_config();
    cfg.auth_rate_limit = 5;
    let server = start_server(cfg).await.expect("start_server");

    let mut c1 = TestClient::connect(server.local_addr).await;
    c1.hello().await;

    // 1. Invalid email & weak password.
    c1.send(&ClientMessage::AuthRegister {
        email: "not-an-email".into(),
        password: "Password123!".into(),
    })
    .await;
    assert_eq!(
        c1.recv().await,
        Some(ServerMessage::AuthReject {
            reason: AuthRejectReason::InvalidEmail
        })
    );

    c1.send(&ClientMessage::AuthRegister {
        email: "hero@aethervale.test".into(),
        password: "short".into(),
    })
    .await;
    assert_eq!(
        c1.recv().await,
        Some(ServerMessage::AuthReject {
            reason: AuthRejectReason::WeakPassword
        })
    );

    // 2. Successful registration.
    c1.send(&ClientMessage::AuthRegister {
        email: "Hero@Aethervale.Test".into(),
        password: "Password123!".into(),
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::AuthOk {
            max_characters: 5,
            ..
        })
    ));

    // 3. Second socket: duplicate session rejected, bad password returns InvalidCredentials.
    let mut c2 = TestClient::connect(server.local_addr).await;
    c2.hello().await;
    c2.send(&ClientMessage::AuthLogin {
        email: "hero@aethervale.test".into(),
        password: "Password123!".into(),
    })
    .await;
    assert_eq!(
        c2.recv().await,
        Some(ServerMessage::AuthReject {
            reason: AuthRejectReason::AccountAlreadyLoggedIn
        })
    );

    c2.send(&ClientMessage::AuthLogin {
        email: "hero@aethervale.test".into(),
        password: "WrongPassword!".into(),
    })
    .await;
    assert_eq!(
        c2.recv().await,
        Some(ServerMessage::AuthReject {
            reason: AuthRejectReason::InvalidCredentials
        })
    );

    // 4. 6th auth attempt from 127.0.0.1 hits RateLimited (limit = 5).
    c2.send(&ClientMessage::AuthLogin {
        email: "nobody@aethervale.test".into(),
        password: "Password123!".into(),
    })
    .await;
    assert_eq!(
        c2.recv().await,
        Some(ServerMessage::AuthReject {
            reason: AuthRejectReason::RateLimited
        })
    );

    // 5. AuthLogout returns c1 to Handshaked cleanly.
    c1.send(&ClientMessage::AuthLogout).await;
    assert_eq!(c1.recv().await, Some(ServerMessage::AuthLoggedOut));

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
}

#[tokio::test]
async fn five_character_cap_delete_frees_slot_and_cross_account_idor() {
    let server = start_server(test_config()).await.expect("start_server");

    let mut c1 = TestClient::connect(server.local_addr).await;
    c1.hello().await;
    c1.send(&ClientMessage::AuthRegister {
        email: "owner@aethervale.test".into(),
        password: "Password123!".into(),
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::AuthOk { .. })
    ));

    let mut created_ids = Vec::new();
    for i in 1..=5 {
        c1.send(&ClientMessage::CharacterCreate {
            name: format!("HeroSlot{i}"),
            class_id: "warrior".into(),
            appearance: CharacterAppearance {
                primary_color: (i as u8) % 6,
                accent_color: ((i + 1) as u8) % 6,
            },
        })
        .await;
        match c1.recv().await {
            Some(ServerMessage::CharacterCreated { character }) => {
                created_ids.push(character.character_id);
            }
            other => panic!("expected CharacterCreated, got {other:?}"),
        }
    }

    // 6th character rejected with MaxCharactersReached.
    c1.send(&ClientMessage::CharacterCreate {
        name: "HeroSlot6".into(),
        class_id: "warrior".into(),
        appearance: CharacterAppearance::default(),
    })
    .await;
    assert_eq!(
        c1.recv().await,
        Some(ServerMessage::CharacterActionReject {
            action: CharacterAction::Create,
            reason: CharacterActionRejectReason::MaxCharactersReached,
            retry_after_ms: None,
        })
    );

    // Account B cannot delete or enter Account A's character (non-leaking NotFound).
    let mut c2 = TestClient::connect(server.local_addr).await;
    c2.hello().await;
    c2.send(&ClientMessage::AuthRegister {
        email: "other@aethervale.test".into(),
        password: "Password123!".into(),
    })
    .await;
    assert!(matches!(
        c2.recv().await,
        Some(ServerMessage::AuthOk { .. })
    ));

    c2.send(&ClientMessage::CharacterDelete {
        character_id: created_ids[0],
    })
    .await;
    assert_eq!(
        c2.recv().await,
        Some(ServerMessage::CharacterActionReject {
            action: CharacterAction::Delete,
            reason: CharacterActionRejectReason::NotFound,
            retry_after_ms: None,
        })
    );

    c2.send(&ClientMessage::CharacterEnterWorld {
        character_id: created_ids[0],
    })
    .await;
    assert_eq!(
        c2.recv().await,
        Some(ServerMessage::CharacterActionReject {
            action: CharacterAction::EnterWorld,
            reason: CharacterActionRejectReason::NotFound,
            retry_after_ms: None,
        })
    );

    // Account A deletes slot 1 and can now create slot 6.
    c1.send(&ClientMessage::CharacterDelete {
        character_id: created_ids[0],
    })
    .await;
    assert_eq!(
        c1.recv().await,
        Some(ServerMessage::CharacterDeleted {
            character_id: created_ids[0],
        })
    );

    c1.send(&ClientMessage::CharacterCreate {
        name: "HeroSlot6".into(),
        class_id: "warrior".into(),
        appearance: CharacterAppearance::default(),
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::CharacterCreated { .. })
    ));

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
}

#[tokio::test]
async fn return_to_character_select_persists_and_switches_characters() {
    let server = start_server(test_config()).await.expect("start_server");

    // Observer in world.
    let mut observer = TestClient::connect(server.local_addr).await;
    let _obs_id = observer.hello_and_login("Observer").await;

    // Switcher registers and creates 2 characters with distinct appearances.
    let mut switcher = TestClient::connect(server.local_addr).await;
    switcher.hello().await;
    switcher
        .send(&ClientMessage::AuthRegister {
            email: "switcher@aethervale.test".into(),
            password: "Password123!".into(),
        })
        .await;
    assert!(matches!(
        switcher.recv().await,
        Some(ServerMessage::AuthOk { .. })
    ));

    switcher
        .send(&ClientMessage::CharacterCreate {
            name: "FirstHero".into(),
            class_id: "warrior".into(),
            appearance: CharacterAppearance {
                primary_color: 1,
                accent_color: 3,
            },
        })
        .await;
    let char1_id = match switcher.recv().await {
        Some(ServerMessage::CharacterCreated { character }) => character.character_id,
        other => panic!("expected CharacterCreated, got {other:?}"),
    };

    let char2_appearance = CharacterAppearance {
        primary_color: 4,
        accent_color: 2,
    };
    switcher
        .send(&ClientMessage::CharacterCreate {
            name: "SecondHero".into(),
            class_id: "warrior".into(),
            appearance: char2_appearance,
        })
        .await;
    let char2_id = match switcher.recv().await {
        Some(ServerMessage::CharacterCreated { character }) => character.character_id,
        other => panic!("expected CharacterCreated, got {other:?}"),
    };

    // Enter world as FirstHero and move forward 5 ticks.
    switcher
        .send(&ClientMessage::CharacterEnterWorld {
            character_id: char1_id,
        })
        .await;
    let first_entity_id = match switcher.recv().await {
        Some(ServerMessage::LoginOk {
            entity_id,
            character_id,
            ..
        }) => {
            assert_eq!(character_id, char1_id);
            entity_id
        }
        other => panic!("expected LoginOk, got {other:?}"),
    };

    for seq in 1..=5 {
        switcher
            .send(&ClientMessage::MoveInput {
                seq,
                forward: 1,
                strafe: 0,
                turn: 0,
                yaw: 0.0,
                run: true,
            })
            .await;
        let _ = switcher
            .recv_matching(|m| {
                matches!(
                    m,
                    ServerMessage::WorldSnapshot {
                        last_processed_seq,
                        ..
                    } if *last_processed_seq == seq
                )
            })
            .await;
    }

    // Return to Character Select -> observer gets Despawn(ReturnedToCharacterSelect).
    switcher.send(&ClientMessage::ReturnToCharacterSelect).await;
    let ret = switcher
        .recv_matching(|m| matches!(m, ServerMessage::ReturnedToCharacterSelect { .. }))
        .await;
    assert!(matches!(
        ret,
        ServerMessage::ReturnedToCharacterSelect {
            ref characters,
            max_characters: 5
        } if characters.len() == 2
    ));

    let despawn = observer
        .recv_matching(|m| {
            matches!(
                m,
                ServerMessage::Despawn {
                    entity_id,
                    reason: DespawnReason::ReturnedToCharacterSelect,
                    ..
                } if *entity_id == first_entity_id
            )
        })
        .await;
    assert!(matches!(despawn, ServerMessage::Despawn { .. }));

    // Enter world as SecondHero -> observer sees Spawn with custom appearance.
    switcher
        .send(&ClientMessage::CharacterEnterWorld {
            character_id: char2_id,
        })
        .await;
    let second_entity_id = match switcher.recv().await {
        Some(ServerMessage::LoginOk {
            entity_id,
            appearance,
            ..
        }) => {
            assert_eq!(appearance, char2_appearance);
            entity_id
        }
        other => panic!("expected LoginOk for SecondHero, got {other:?}"),
    };

    let spawn = observer
        .recv_matching(|m| matches!(m, ServerMessage::Spawn { entity_id, .. } if *entity_id == second_entity_id))
        .await;
    assert!(matches!(
        spawn,
        ServerMessage::Spawn {
            appearance: Some(app),
            ..
        } if app == char2_appearance
    ));

    // Switch back to FirstHero -> verify moved position was persisted on ReturnToCharacterSelect!
    switcher.send(&ClientMessage::ReturnToCharacterSelect).await;
    let _ = switcher
        .recv_matching(|m| matches!(m, ServerMessage::ReturnedToCharacterSelect { .. }))
        .await;
    switcher
        .send(&ClientMessage::CharacterEnterWorld {
            character_id: char1_id,
        })
        .await;
    match switcher.recv().await {
        Some(ServerMessage::LoginOk { position, .. }) => {
            assert!(
                position.z < -1.0,
                "expected persisted z < -1.0 after ReturnToCharacterSelect, got {}",
                position.z
            );
        }
        other => panic!("expected LoginOk for FirstHero re-entry, got {other:?}"),
    }

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
}

#[tokio::test]
async fn m10_quests_vendor_and_persistence_across_reconnect() {
    let dir = std::env::temp_dir().join(format!("aethervale_m10_integ_{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).unwrap();
    let db_path = dir.join("m10.sqlite");

    let mut cfg = test_config();
    cfg.db_path = db_path.to_str().unwrap().to_string();
    let server = start_server(cfg).await.expect("start_server");

    let mut c = TestClient::connect(server.local_addr).await;
    c.hello().await;
    c.send(&ClientMessage::AuthRegister {
        email: "m10hero@example.com".into(),
        password: "Password123!".into(),
    })
    .await;
    assert!(matches!(c.recv().await, Some(ServerMessage::AuthOk { .. })));

    c.send(&ClientMessage::CharacterCreate {
        name: "M10Hero".into(),
        class_id: "warrior".into(),
        appearance: CharacterAppearance::default(),
    })
    .await;
    let char_id = match c.recv().await.expect("CharacterCreated") {
        ServerMessage::CharacterCreated { character } => character.character_id,
        other => panic!("expected CharacterCreated, got {other:?}"),
    };

    c.send(&ClientMessage::CharacterEnterWorld {
        character_id: char_id,
    })
    .await;

    let mut saw_quest_sync = false;
    let mut saw_aldric = false;
    let mut saw_mara = false;
    for _ in 0..20 {
        match c.recv().await.expect("initial join frame") {
            ServerMessage::QuestSync { quests } => {
                assert_eq!(quests.len(), 5);
                assert!(quests
                    .iter()
                    .all(|q| q.status == aethervale_server::protocol::QuestStatus::Available));
                saw_quest_sync = true;
            }
            ServerMessage::Spawn {
                entity_id: 1_000_006,
                archetype,
                ..
            } => {
                assert_eq!(archetype, "quest_giver");
                saw_aldric = true;
            }
            ServerMessage::Spawn {
                entity_id: 1_000_007,
                archetype,
                ..
            } => {
                assert_eq!(archetype, "vendor");
                saw_mara = true;
            }
            _ => {}
        }
        if saw_quest_sync && saw_aldric && saw_mara {
            break;
        }
    }
    assert!(saw_quest_sync && saw_aldric && saw_mara);

    // Move toward Captain Aldric (-4.5, -3.5) for ~1s (yaw = 0 -> forward = -Z, strafe -1 = -X).
    for seq in 1..=20u32 {
        c.send(&ClientMessage::MoveInput {
            seq,
            forward: 1,
            strafe: -1,
            turn: 0,
            yaw: 0.0,
            run: true,
        })
        .await;
        tokio::time::sleep(Duration::from_millis(25)).await;
    }

    c.send(&ClientMessage::QuestAccept {
        npc_entity_id: 1_000_006,
        quest_id: "training_grounds".into(),
    })
    .await;
    let accepted = c
        .recv_matching(|m| {
            matches!(
                m,
                ServerMessage::QuestSync { quests }
                if quests.iter().any(|q| {
                    q.quest_id == "training_grounds"
                        && q.status == aethervale_server::protocol::QuestStatus::InProgress
                })
            )
        })
        .await;
    assert!(matches!(accepted, ServerMessage::QuestSync { .. }));

    // Disconnect and reconnect to verify SQLite v4 persistence.
    // Under #208 + PRAGMA synchronous = FULL, the gateway holds the session until
    // the departing leave and final save have committed, so retry briefly if
    // AccountAlreadyLoggedIn is returned while the disconnect flush finishes.
    drop(c);
    let mut c2 = {
        let deadline = tokio::time::Instant::now() + Duration::from_secs(5);
        loop {
            let mut attempt = TestClient::connect(server.local_addr).await;
            attempt.hello().await;
            attempt
                .send(&ClientMessage::AuthLogin {
                    email: "m10hero@example.com".into(),
                    password: "Password123!".into(),
                })
                .await;
            match attempt.recv().await {
                Some(ServerMessage::AuthOk { .. }) => break attempt,
                Some(ServerMessage::AuthReject {
                    reason: aethervale_server::protocol::AuthRejectReason::AccountAlreadyLoggedIn,
                }) if tokio::time::Instant::now() < deadline => {
                    drop(attempt);
                    tokio::time::sleep(Duration::from_millis(25)).await;
                }
                other => panic!("expected AuthOk on reconnect, got {other:?}"),
            }
        }
    };

    c2.send(&ClientMessage::CharacterEnterWorld {
        character_id: char_id,
    })
    .await;
    let persisted = c2
        .recv_matching(|m| {
            matches!(
                m,
                ServerMessage::QuestSync { quests }
                if quests.iter().any(|q| {
                    q.quest_id == "training_grounds"
                        && q.status == aethervale_server::protocol::QuestStatus::InProgress
                })
            )
        })
        .await;
    assert!(matches!(persisted, ServerMessage::QuestSync { .. }));

    let _ = std::fs::remove_dir_all(&dir);
}

#[tokio::test]
async fn m12_spawn_equipment_and_live_equipment_update_over_tcp() {
    let dir = std::env::temp_dir().join(format!(
        "aethervale_m12_equip_test_{}_{}",
        std::process::id(),
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos()
    ));
    std::fs::create_dir_all(&dir).unwrap();
    let db_path = dir.join("world.db");
    let db_str = db_path.to_string_lossy().to_string();

    use aethervale_server::auth::hash_password;
    use aethervale_server::config::Argon2Profile;
    use aethervale_server::persistence::{
        AccountStore, CharacterRecord, CharacterStore, SqliteStore,
    };
    use aethervale_server::protocol::EntityKind;

    let hero_char_id: i64;
    {
        let store = SqliteStore::open(&db_str).expect("open store");
        let hash = hash_password("Password123!".to_string(), Argon2Profile::Fast)
            .await
            .expect("hash");
        let acc = store
            .register_account(
                "gearhero@aethervale.test".into(),
                "gearhero@aethervale.test".into(),
                hash,
            )
            .await
            .expect("create account");
        let summary = store
            .create_character(
                acc.id,
                "GearHero".into(),
                CharacterClass::Warrior,
                CharacterAppearance::default(),
            )
            .await
            .expect("create character");
        hero_char_id = summary.character_id;
        let mut seeded = CharacterRecord::new_starter(
            hero_char_id,
            acc.id,
            "GearHero".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        seeded.equipment.weapon = Some("iron_broadsword".to_string());
        seeded.bag = vec![aethervale_server::protocol::BagSlotEntry {
            slot: 0,
            item_id: "boarhide_helm".to_string(),
            quantity: 1,
        }];
        let seq = store.next_save_seq(seeded.id);
        store.save_seq(seeded, seq).await.expect("seed character");
    }

    let mut cfg = test_config();
    cfg.db_path = db_str;
    let server = start_server(cfg).await.expect("start server");

    // 1. GearHero logs in and enters Zone 1.
    let mut c1 = TestClient::connect(server.local_addr).await;
    c1.hello().await;
    c1.send(&ClientMessage::AuthLogin {
        email: "gearhero@aethervale.test".into(),
        password: "Password123!".into(),
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::AuthOk { .. })
    ));
    c1.send(&ClientMessage::CharacterEnterWorld {
        character_id: hero_char_id,
    })
    .await;
    let id1 = match c1
        .recv_matching(|m| matches!(m, ServerMessage::LoginOk { .. }))
        .await
    {
        ServerMessage::LoginOk { entity_id, .. } => entity_id,
        other => panic!("expected LoginOk, got {other:?}"),
    };

    // 2. Observer joins and receives GearHero's Spawn carrying equipped iron_broadsword.
    let mut c2 = TestClient::connect(server.local_addr).await;
    let _id2 = c2.hello_and_login("Observer").await;
    let spawn_for_c2 = c2
        .recv_matching(|m| matches!(m, ServerMessage::Spawn { entity_id, .. } if *entity_id == id1))
        .await;
    match spawn_for_c2 {
        ServerMessage::Spawn {
            kind, equipment, ..
        } => {
            assert_eq!(kind, EntityKind::Player);
            let eq = equipment.expect("player Spawn must include equipment");
            assert_eq!(eq.weapon.as_deref(), Some("iron_broadsword"));
            assert_eq!(eq.head, None);
        }
        other => panic!("expected Spawn for GearHero, got {other:?}"),
    }

    // 3. GearHero equips boarhide_helm -> Observer receives live EquipmentUpdate.
    c1.send(&ClientMessage::ItemEquip {
        bag_slot: 0,
        request_id: None,
    })
    .await;
    let inv_sync = c1
        .recv_matching(|m| matches!(m, ServerMessage::InventorySync { .. }))
        .await;
    assert!(matches!(inv_sync, ServerMessage::InventorySync { .. }));

    let eq_update = c2
        .recv_matching(
            |m| matches!(m, ServerMessage::EquipmentUpdate { entity_id, .. } if *entity_id == id1),
        )
        .await;
    match eq_update {
        ServerMessage::EquipmentUpdate { equipment, .. } => {
            assert_eq!(equipment.weapon.as_deref(), Some("iron_broadsword"));
            assert_eq!(equipment.head.as_deref(), Some("boarhide_helm"));
        }
        other => panic!("expected EquipmentUpdate on equip, got {other:?}"),
    }

    // 4. GearHero unequips weapon (bare hands) -> Observer receives EquipmentUpdate with weapon: None.
    c1.send(&ClientMessage::ItemUnequip {
        equip_slot: "weapon".to_string(),
        request_id: None,
    })
    .await;
    let eq_unequip = c2
        .recv_matching(|m| {
            matches!(
                m,
                ServerMessage::EquipmentUpdate {
                    entity_id,
                    equipment,
                    ..
                } if *entity_id == id1 && equipment.weapon.is_none()
            )
        })
        .await;
    match eq_unequip {
        ServerMessage::EquipmentUpdate { equipment, .. } => {
            assert_eq!(equipment.weapon, None);
            assert_eq!(equipment.head.as_deref(), Some("boarhide_helm"));
        }
        other => panic!("expected EquipmentUpdate on unequip, got {other:?}"),
    }

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
    let _ = std::fs::remove_dir_all(&dir);
}

#[tokio::test]
async fn m14_portal_transfer_zone2_relogin_and_world_time_over_tcp() {
    use aethervale_server::protocol::{PORTAL_Z1_TO_Z2, STARTER_ZONE_ID, ZONE_2_ID};

    let tmp_db = std::env::temp_dir().join(format!("aethervale_m14_it_{}.db", std::process::id()));
    let _ = std::fs::remove_file(&tmp_db);

    let mut cfg = test_config();
    cfg.db_path = tmp_db.to_str().unwrap().to_string();
    cfg.start_time_hours = Some(18.5);
    cfg.day_length_secs = Some(600.0);
    let server = start_server(cfg.clone()).await.expect("start_server");

    let mut c1 = TestClient::connect(server.local_addr).await;
    c1.hello().await;
    c1.send(&ClientMessage::AuthRegister {
        email: "m14_traveler@example.com".into(),
        password: "Password123!".into(),
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::AuthOk { .. })
    ));
    c1.send(&ClientMessage::CharacterCreate {
        name: "Traveler".into(),
        class_id: "warrior".into(),
        appearance: CharacterAppearance::default(),
    })
    .await;
    let char_id = match c1.recv().await.expect("CharacterCreated") {
        ServerMessage::CharacterCreated { character } => character.character_id,
        other => panic!("expected CharacterCreated, got {other:?}"),
    };
    c1.send(&ClientMessage::CharacterEnterWorld {
        character_id: char_id,
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::LoginOk {
            zone_id: STARTER_ZONE_ID,
            ..
        })
    ));

    // Verify WorldTimeSync arrives right after LoginOk.
    let time_msg = c1
        .recv_matching(|m| matches!(m, ServerMessage::WorldTimeSync { .. }))
        .await;
    match time_msg {
        ServerMessage::WorldTimeSync {
            time_of_day_hours,
            day_length_seconds,
            ..
        } => {
            assert!((time_of_day_hours - 18.5).abs() < 0.1);
            assert!((day_length_seconds - 600.0).abs() < 1e-3);
        }
        other => panic!("expected WorldTimeSync, got {other:?}"),
    }

    // Out-of-range portal attempt from Zone 1 camp -> OutOfRange.
    c1.send(&ClientMessage::PortalUse {
        portal_id: PORTAL_Z1_TO_Z2.to_string(),
    })
    .await;
    let err = c1
        .recv_matching(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(matches!(
        err,
        ServerMessage::Error {
            code: ErrorCode::OutOfRange,
            ..
        }
    ));

    // Disconnect c1, place Traveler next to portal_z1_to_z2 (58.0, y, -52.0) in SQLite, then reconnect.
    drop(c1);
    tokio::time::sleep(Duration::from_millis(120)).await;
    {
        let conn = rusqlite::Connection::open(&tmp_db).expect("open tmp db");
        conn.execute(
            "UPDATE characters SET pos_x = 58.0, pos_z = -52.0 WHERE id = ?1",
            [char_id],
        )
        .expect("move traveler to portal");
    }

    let mut c1 = TestClient::connect(server.local_addr).await;
    c1.hello().await;
    c1.send(&ClientMessage::AuthLogin {
        email: "m14_traveler@example.com".into(),
        password: "Password123!".into(),
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::AuthOk { .. })
    ));
    c1.send(&ClientMessage::CharacterEnterWorld {
        character_id: char_id,
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::LoginOk { .. })
    ));

    let mut c2 = TestClient::connect(server.local_addr).await;
    let _c2_id = c2.hello_and_login("Watcher").await;
    tokio::time::sleep(Duration::from_millis(100)).await;

    // Traveler uses portal_z1_to_z2 -> transfers to Zone 2 (-9.0, y, 9.0).
    c1.send(&ClientMessage::PortalUse {
        portal_id: PORTAL_Z1_TO_Z2.to_string(),
    })
    .await;

    let transfer = c1
        .recv_matching(|m| matches!(m, ServerMessage::ZoneTransfer { .. }))
        .await;
    match transfer {
        ServerMessage::ZoneTransfer {
            from_zone_id,
            to_zone_id,
            zone_name,
            position,
            ..
        } => {
            assert_eq!(from_zone_id, STARTER_ZONE_ID);
            assert_eq!(to_zone_id, ZONE_2_ID);
            assert_eq!(zone_name, "Ashenwood Hollow");
            assert!((position.x - (-9.0)).abs() < 1e-3);
            assert!((position.z - 9.0).abs() < 1e-3);
        }
        other => panic!("expected ZoneTransfer, got {other:?}"),
    }

    // Watcher in Zone 1 sees Despawn(ZoneTransfer).
    let despawn = c2
        .recv_matching(|m| {
            matches!(
                m,
                ServerMessage::Despawn {
                    reason: DespawnReason::ZoneTransfer,
                    ..
                }
            )
        })
        .await;
    assert!(matches!(
        despawn,
        ServerMessage::Despawn {
            reason: DespawnReason::ZoneTransfer,
            ..
        }
    ));

    // Disconnect and restart server: Traveler must relogin directly in Zone 2!
    drop(c1);
    drop(c2);
    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;

    let server2 = start_server(cfg).await.expect("restart server");
    let mut c1_re = TestClient::connect(server2.local_addr).await;
    c1_re.hello().await;
    c1_re
        .send(&ClientMessage::AuthLogin {
            email: "m14_traveler@example.com".into(),
            password: "Password123!".into(),
        })
        .await;
    assert!(matches!(
        c1_re.recv().await,
        Some(ServerMessage::AuthOk { .. })
    ));
    c1_re
        .send(&ClientMessage::CharacterEnterWorld {
            character_id: char_id,
        })
        .await;
    match c1_re.recv().await.expect("LoginOk") {
        ServerMessage::LoginOk {
            zone_id, position, ..
        } => {
            assert_eq!(zone_id, ZONE_2_ID);
            assert!((position.x - (-9.0)).abs() < 1e-2);
            assert!((position.z - 9.0).abs() < 1e-2);
        }
        other => panic!("expected LoginOk in Zone 2, got {other:?}"),
    }

    let _ = server2.shutdown_tx.send(true);
    let _ = server2.join_handle.await;
    let _ = std::fs::remove_file(&tmp_db);
}

#[tokio::test]
async fn m14_default_realtime_world_clock_over_tcp() {
    let server = start_server(test_config()).await.expect("start_server");
    let mut c1 = TestClient::connect(server.local_addr).await;
    c1.hello().await;
    c1.send(&ClientMessage::AuthRegister {
        email: "m14_realtime@example.com".into(),
        password: "Password123!".into(),
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::AuthOk { .. })
    ));
    c1.send(&ClientMessage::CharacterCreate {
        name: "ClockTester".into(),
        class_id: "mage".into(),
        appearance: CharacterAppearance::default(),
    })
    .await;
    let char_id = match c1.recv().await.expect("CharacterCreated") {
        ServerMessage::CharacterCreated { character } => character.character_id,
        other => panic!("expected CharacterCreated, got {other:?}"),
    };
    c1.send(&ClientMessage::CharacterEnterWorld {
        character_id: char_id,
    })
    .await;
    assert!(matches!(
        c1.recv().await,
        Some(ServerMessage::LoginOk { .. })
    ));

    let time_msg = c1
        .recv_matching(|m| matches!(m, ServerMessage::WorldTimeSync { .. }))
        .await;
    match time_msg {
        ServerMessage::WorldTimeSync {
            time_of_day_hours,
            day_length_seconds,
            ..
        } => {
            assert!((day_length_seconds - 86_400.0).abs() < 1e-3);
            assert!((0.0..24.0).contains(&time_of_day_hours));
        }
        other => panic!("expected WorldTimeSync, got {other:?}"),
    }

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
}

#[tokio::test]
async fn f0_instant_relog_50x_preserves_gold_items_and_position() {
    use aethervale_server::auth::hash_password;
    use aethervale_server::config::Argon2Profile;
    use aethervale_server::persistence::{
        AccountStore, CharacterRecord, CharacterStore, SqliteStore,
    };
    use aethervale_server::protocol::{AuthRejectReason, CharacterAppearance, CharacterClass};

    let dir = std::env::temp_dir().join(format!(
        "aethervale_f0_relog_{}_{}",
        std::process::id(),
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos()
    ));
    std::fs::create_dir_all(&dir).unwrap();
    let db_path = dir.join("relog.db");
    let db_str = db_path.to_str().unwrap().to_string();

    let start_gold: u32 = 5_000;
    let char_id: i64;
    {
        let store = SqliteStore::open(&db_str).expect("open relog db");
        let pw = hash_password("Password123!".to_string(), Argon2Profile::Fast)
            .await
            .expect("hash");
        let acc = store
            .register_account(
                "relog50@aethervale.test".into(),
                "relog50@aethervale.test".into(),
                pw,
            )
            .await
            .expect("register");
        let ch = store
            .create_character(
                acc.id,
                "RelogHero".into(),
                CharacterClass::Warrior,
                CharacterAppearance::default(),
            )
            .await
            .expect("create char");
        char_id = ch.character_id;
        let mut rec = CharacterRecord::new_starter(
            char_id,
            acc.id,
            "RelogHero".into(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        // Stand right next to Merchant Mara (1_000_007 at (5.0, -4.0)) in Zone 1.
        rec.pos_x = 4.5;
        rec.pos_z = -3.5;
        rec.gold = start_gold;
        let seq = store.next_save_seq(rec.id);
        store.save_seq(rec, seq).await.expect("seed char");
    }

    let mut cfg = test_config();
    cfg.db_path = db_str.clone();
    let server = start_server(cfg).await.expect("start server");

    let mut expected_gold = start_gold;
    let mut expected_potions: u32 = 0;
    let mut expected_pos: Option<(f32, f32)> = None;
    let mut potion_price: Option<u32> = None;

    const ITERATIONS: u32 = 50;
    for iter in 0..ITERATIONS {
        // Immediately reconnect with zero delay. The first login attempt must
        // succeed; any account_already_logged_in response fails the test.
        let mut client = TestClient::connect(server.local_addr).await;
        client.hello().await;
        client
            .send(&ClientMessage::AuthLogin {
                email: "relog50@aethervale.test".into(),
                password: "Password123!".into(),
            })
            .await;
        match client.recv().await {
            Some(ServerMessage::AuthOk { .. }) => {}
            Some(ServerMessage::AuthReject {
                reason: AuthRejectReason::AccountAlreadyLoggedIn,
            }) => panic!("iter {iter}: instant relog must not return account_already_logged_in"),
            other => panic!("iter {iter}: unexpected auth response: {other:?}"),
        }

        client
            .send(&ClientMessage::CharacterEnterWorld {
                character_id: char_id,
            })
            .await;

        let (my_entity_id, loaded_x, loaded_z) = match client
            .recv_matching(|m| matches!(m, ServerMessage::LoginOk { .. }))
            .await
        {
            ServerMessage::LoginOk {
                entity_id,
                position,
                ..
            } => (entity_id, position.x, position.z),
            other => panic!("iter {iter}: expected LoginOk, got {other:?}"),
        };
        let (loaded_gold, loaded_potions) = match client
            .recv_matching(|m| matches!(m, ServerMessage::InventorySync { .. }))
            .await
        {
            ServerMessage::InventorySync { gold, bag, .. } => {
                let qty: u32 = bag
                    .iter()
                    .filter(|s| s.item_id == "minor_healing_potion")
                    .map(|s| s.quantity)
                    .sum();
                (gold, qty)
            }
            other => panic!("iter {iter}: expected InventorySync, got {other:?}"),
        };

        assert_eq!(
            loaded_gold, expected_gold,
            "iter {iter}: stale gold loaded after instant reconnect"
        );
        assert_eq!(
            loaded_potions, expected_potions,
            "iter {iter}: stale item count loaded after instant reconnect"
        );
        if let Some((ex, ez)) = expected_pos {
            assert!(
                (loaded_x - ex).abs() < 0.05 && (loaded_z - ez).abs() < 0.05,
                "iter {iter}: stale position loaded ({loaded_x:.3}, {loaded_z:.3}) != ({ex:.3}, {ez:.3})"
            );
        }

        // Buy 1 minor_healing_potion from Merchant Mara (1_000_007).
        client
            .send(&ClientMessage::VendorBuy {
                npc_entity_id: 1_000_007,
                item_id: "minor_healing_potion".into(),
                quantity: 1,
                request_id: format!("relog-buy-{iter}"),
            })
            .await;
        let (after_gold, after_potions) = match client
            .recv_matching(|m| {
                matches!(
                    m,
                    ServerMessage::InventorySync { gold, .. } if *gold < expected_gold
                )
            })
            .await
        {
            ServerMessage::InventorySync { gold, bag, .. } => {
                let qty: u32 = bag
                    .iter()
                    .filter(|s| s.item_id == "minor_healing_potion")
                    .map(|s| s.quantity)
                    .sum();
                (gold, qty)
            }
            other => panic!("iter {iter}: expected post-buy InventorySync, got {other:?}"),
        };
        let price = *potion_price.get_or_insert(expected_gold - after_gold);
        assert_eq!(after_gold, expected_gold - price);
        assert_eq!(after_potions, expected_potions + 1);
        expected_gold = after_gold;
        expected_potions = after_potions;

        // Also nudge position slightly (alternating forward/back so we stay within Mara's 5 m range)
        // to prove disconnect-flushed async position state is also never stale on instant relog.
        let forward: i8 = if iter % 2 == 0 { 1 } else { -1 };
        client
            .send(&ClientMessage::MoveInput {
                seq: 1,
                forward,
                strafe: 0,
                turn: 0,
                yaw: 0.0,
                run: false,
            })
            .await;
        let new_pos = match client
            .recv_matching(|m| {
                matches!(
                    m,
                    ServerMessage::WorldSnapshot {
                        last_processed_seq: 1,
                        ..
                    }
                )
            })
            .await
        {
            ServerMessage::WorldSnapshot { entities, .. } => {
                let me = entities
                    .iter()
                    .find(|e| e.entity_id == my_entity_id)
                    .expect("RelogHero in snapshot");
                (me.position.x, me.position.z)
            }
            other => panic!("iter {iter}: expected WorldSnapshot, got {other:?}"),
        };
        expected_pos = Some(new_pos);

        // Drop TCP socket immediately with zero delay!
        drop(client);
    }

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;

    // Verify SQLite has the exact final state after 50 instant relogs.
    let store = SqliteStore::open(&db_str).expect("reopen db");
    let final_rec = store
        .load_owned_character(1, char_id)
        .await
        .expect("load final")
        .expect("char exists");
    assert_eq!(final_rec.gold, expected_gold);
    let final_potions: u32 = final_rec
        .bag
        .iter()
        .filter(|s| s.item_id == "minor_healing_potion")
        .map(|s| s.quantity)
        .sum();
    assert_eq!(final_potions, ITERATIONS);
    let (ex, ez) = expected_pos.unwrap();
    assert!((final_rec.pos_x - ex).abs() < 0.05);
    assert!((final_rec.pos_z - ez).abs() < 0.05);
    drop(store);
    let _ = std::fs::remove_dir_all(&dir);
}
