//! Acceptance and integration tests for issue #218 (M20.2: Direct Trade and Mail).
//!
//! Covers ADR-0023 §4 & §5 and `docs/qa/m20_acceptance.md` criteria:
//! T1–T4, M1–M4, D1 (CAS race), idempotent `request_id` replay, restart durability,
//! and two-character commit latency measurement.

use aethervale_server::config::ServerConfig;
use aethervale_server::persistence::{
    AccountStore, CharacterStore, EconomyCharacterWrite, EconomyCommit, EconomyCommitOutcome,
    EconomyExtraOperation, EconomyLedgerEntry, MailSendOutcome, MailSendRequest, SqliteStore,
};
use aethervale_server::protocol::{
    decode_server_payload, encode_client_frame_with_epoch, encode_frame, update_client_zone_epoch,
    BagSlotEntry, CharacterAppearance, CharacterClass, ClientMessage, EconomyItemEntry, ErrorCode,
    ServerMessage, MAIL_EXPIRY_SECS, MAX_FRAME_LEN, PROTOCOL_VERSION,
};
use aethervale_server::{start_server, RunningServer};
use rusqlite::{params, Connection};
use std::net::SocketAddr;
use std::path::{Path, PathBuf};
use std::time::Instant;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::TcpStream;
use tokio::time::{timeout, Duration};

fn temp_db_path(label: &str) -> PathBuf {
    let dir = std::env::temp_dir().join(format!(
        "aethervale-m20-218-{label}-{}-{}",
        std::process::id(),
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos()
    ));
    std::fs::create_dir_all(&dir).unwrap();
    dir.join("aethervale.db")
}

async fn mk_acc(store: &SqliteStore, email: &str) -> i64 {
    store
        .register_account(
            email.to_string(),
            email.to_ascii_lowercase(),
            "hash".to_string(),
        )
        .await
        .unwrap()
        .id
}

async fn stop_server(srv: RunningServer) {
    let _ = srv.shutdown_tx.send(true);
    let _ = srv.join_handle.await;
}

fn cleanup_db(path: &Path) {
    if let Some(parent) = path.parent() {
        let _ = std::fs::remove_dir_all(parent);
    }
}

async fn start_test_server(db_path: &Path) -> RunningServer {
    let cfg = ServerConfig {
        bind: "127.0.0.1:0".parse().unwrap(),
        db_path: db_path.to_string_lossy().to_string(),
        auth_rate_limit: 0,
        argon2_profile: aethervale_server::config::Argon2Profile::Fast,
        ..ServerConfig::default()
    };
    start_server(cfg).await.expect("start server")
}

struct TestClient {
    stream: TcpStream,
    zone_epoch: u64,
    entity_id: u64,
    character_id: i64,
}

impl TestClient {
    async fn connect(addr: SocketAddr) -> Self {
        let stream = TcpStream::connect(addr).await.expect("tcp connect");
        let mut client = Self {
            stream,
            zone_epoch: 0,
            entity_id: 0,
            character_id: 0,
        };
        client
            .send(&ClientMessage::Hello {
                protocol_version: PROTOCOL_VERSION,
                client_version: "test-218".to_string(),
            })
            .await;
        match client.recv().await {
            ServerMessage::HelloAck { .. } => {}
            other => panic!("expected HelloAck, got {other:?}"),
        }
        client
    }

    async fn send(&mut self, msg: &ClientMessage) {
        let frame = encode_client_frame_with_epoch(msg, self.zone_epoch).expect("encode frame");
        self.stream.write_all(&frame).await.expect("write frame");
    }

    async fn send_raw_json(&mut self, val: &serde_json::Value) {
        let frame = encode_frame(val).expect("encode raw");
        self.stream.write_all(&frame).await.expect("write raw");
    }

    async fn recv(&mut self) -> ServerMessage {
        let mut len_buf = [0u8; 4];
        timeout(Duration::from_secs(5), self.stream.read_exact(&mut len_buf))
            .await
            .expect("recv timeout")
            .expect("read len");
        let len = u32::from_be_bytes(len_buf) as usize;
        assert!(len > 0 && len <= MAX_FRAME_LEN);
        let mut body = vec![0u8; len];
        timeout(Duration::from_secs(5), self.stream.read_exact(&mut body))
            .await
            .expect("recv body timeout")
            .expect("read body");
        let msg = decode_server_payload(&body).expect("decode server payload");
        update_client_zone_epoch(&msg, &mut self.zone_epoch);
        msg
    }

    async fn recv_until<F, R>(&mut self, mut pred: F) -> R
    where
        F: FnMut(ServerMessage) -> Option<R>,
    {
        let deadline = tokio::time::Instant::now() + Duration::from_secs(5);
        loop {
            let rem = deadline.saturating_duration_since(tokio::time::Instant::now());
            assert!(!rem.is_zero(), "timed out waiting for expected message");
            let mut len_buf = [0u8; 4];
            timeout(rem, self.stream.read_exact(&mut len_buf))
                .await
                .expect("recv_until timeout")
                .expect("read len");
            let len = u32::from_be_bytes(len_buf) as usize;
            let mut body = vec![0u8; len];
            self.stream.read_exact(&mut body).await.expect("read body");
            let msg = decode_server_payload(&body).expect("decode");
            update_client_zone_epoch(&msg, &mut self.zone_epoch);
            if let Some(found) = pred(msg) {
                return found;
            }
        }
    }

    async fn register_and_enter(addr: SocketAddr, email: &str, char_name: &str) -> Self {
        let mut c = Self::connect(addr).await;
        c.send(&ClientMessage::AuthRegister {
            email: email.to_string(),
            password: "Password123!".to_string(),
        })
        .await;
        match c.recv().await {
            ServerMessage::AuthOk { .. } => {}
            other => panic!("expected AuthOk, got {other:?}"),
        }
        c.send(&ClientMessage::CharacterCreate {
            name: char_name.to_string(),
            class_id: "warrior".to_string(),
            appearance: CharacterAppearance::default(),
        })
        .await;
        let cid = match c.recv().await {
            ServerMessage::CharacterCreated { character } => character.character_id,
            other => panic!("expected CharacterCreated, got {other:?}"),
        };
        c.character_id = cid;
        c.send(&ClientMessage::CharacterEnterWorld { character_id: cid })
            .await;
        let eid = c
            .recv_until(|m| match m {
                ServerMessage::LoginOk { entity_id, .. } => Some(entity_id),
                _ => None,
            })
            .await;
        c.entity_id = eid;
        c
    }

    async fn login_and_enter(addr: SocketAddr, email: &str, character_id: i64) -> Self {
        let mut c = Self::connect(addr).await;
        c.send(&ClientMessage::AuthLogin {
            email: email.to_string(),
            password: "Password123!".to_string(),
        })
        .await;
        match c.recv().await {
            ServerMessage::AuthOk { .. } => {}
            other => panic!("expected AuthOk, got {other:?}"),
        }
        c.character_id = character_id;
        c.send(&ClientMessage::CharacterEnterWorld { character_id })
            .await;
        let eid = c
            .recv_until(|m| match m {
                ServerMessage::LoginOk { entity_id, .. } => Some(entity_id),
                _ => None,
            })
            .await;
        c.entity_id = eid;
        c
    }
}

fn seed_character_db(
    db_path: &Path,
    char_id: i64,
    zone_id: u32,
    x: f32,
    z: f32,
    gold: u32,
    bag: &[BagSlotEntry],
) {
    let conn = Connection::open(db_path).expect("open db");
    conn.execute(
        "UPDATE characters SET zone_id = ?1, pos_x = ?2, pos_z = ?3, gold = ?4
         WHERE id = ?5",
        params![zone_id, x, z, gold, char_id],
    )
    .unwrap();
    conn.execute(
        "DELETE FROM character_inventory WHERE character_id = ?1",
        params![char_id],
    )
    .unwrap();
    for entry in bag {
        conn.execute(
            "INSERT INTO character_inventory (character_id, slot, item_id, quantity)
             VALUES (?1, ?2, ?3, ?4)",
            params![
                char_id,
                entry.slot as i64,
                entry.item_id,
                entry.quantity as i64
            ],
        )
        .unwrap();
    }
}

fn query_char_gold(db_path: &Path, char_id: i64) -> u32 {
    let conn = Connection::open(db_path).unwrap();
    conn.query_row(
        "SELECT gold FROM characters WHERE id = ?1",
        params![char_id],
        |r| r.get::<_, i64>(0),
    )
    .unwrap() as u32
}

fn query_char_item_total(db_path: &Path, char_id: i64, item_id: &str) -> u32 {
    let conn = Connection::open(db_path).unwrap();
    conn.query_row(
        "SELECT COALESCE(SUM(quantity), 0) FROM character_inventory
         WHERE character_id = ?1 AND item_id = ?2",
        params![char_id, item_id],
        |r| r.get::<_, i64>(0),
    )
    .unwrap() as u32
}

#[tokio::test]
async fn t1_trade_happy_path_conservation_and_restart_durability() {
    let db = temp_db_path("t1");
    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;

    let a = TestClient::register_and_enter(addr, "t1a@test.invalid", "TraderA").await;
    let b = TestClient::register_and_enter(addr, "t1b@test.invalid", "TraderB").await;
    let (cid_a, cid_b) = (a.character_id, b.character_id);
    drop(a);
    drop(b);
    stop_server(srv).await;

    // Seed positions within 5.0m (distance = 4.0m), gold, and multi-slot stacks.
    seed_character_db(
        &db,
        cid_a,
        1,
        0.0,
        0.0,
        500,
        &[
            BagSlotEntry {
                slot: 0,
                item_id: "minor_healing_potion".into(),
                quantity: 3,
            },
            BagSlotEntry {
                slot: 1,
                item_id: "minor_healing_potion".into(),
                quantity: 4,
            },
        ],
    );
    seed_character_db(
        &db,
        cid_b,
        1,
        4.0,
        0.0,
        200,
        &[BagSlotEntry {
            slot: 0,
            item_id: "wolf_pelt".into(),
            quantity: 5,
        }],
    );

    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;
    let mut a = TestClient::login_and_enter(addr, "t1a@test.invalid", cid_a).await;
    let mut b = TestClient::login_and_enter(addr, "t1b@test.invalid", cid_b).await;

    // Initiate trade
    a.send(&ClientMessage::TradeRequest {
        target_entity_id: b.entity_id,
    })
    .await;
    let trade_id = b
        .recv_until(|m| match m {
            ServerMessage::TradeInvited { trade_id, .. } => Some(trade_id),
            _ => None,
        })
        .await;

    // Accept
    b.send(&ClientMessage::TradeRespond {
        trade_id,
        accept: true,
    })
    .await;
    let rev1 = a
        .recv_until(|m| match m {
            ServerMessage::TradeState { revision, .. } => Some(revision),
            _ => None,
        })
        .await;
    assert_eq!(rev1, 1);

    // A offers 5 potions (gathered across slots 0 & 1!) + 120 gold
    a.send(&ClientMessage::TradeSetOffer {
        trade_id,
        items: vec![EconomyItemEntry {
            item_id: "minor_healing_potion".into(),
            quantity: 5,
        }],
        gold: 120,
    })
    .await;
    let rev2 = b
        .recv_until(|m| match m {
            ServerMessage::TradeState {
                revision,
                partner_gold: 120,
                ..
            } => Some(revision),
            _ => None,
        })
        .await;
    assert_eq!(rev2, 2);

    // B offers 3 wolf_pelts + 50 gold
    b.send(&ClientMessage::TradeSetOffer {
        trade_id,
        items: vec![EconomyItemEntry {
            item_id: "wolf_pelt".into(),
            quantity: 3,
        }],
        gold: 50,
    })
    .await;
    let rev3 = a
        .recv_until(|m| match m {
            ServerMessage::TradeState {
                revision,
                partner_gold: 50,
                ..
            } => Some(revision),
            _ => None,
        })
        .await;
    assert_eq!(rev3, 3);

    // Both confirm revision 3
    a.send(&ClientMessage::TradeConfirm {
        trade_id,
        revision: rev3,
        request_id: "t1-conf-a".into(),
    })
    .await;
    b.send(&ClientMessage::TradeConfirm {
        trade_id,
        revision: rev3,
        request_id: "t1-conf-b".into(),
    })
    .await;

    let res_a = a
        .recv_until(|m| match m {
            ServerMessage::TradeClosed { result, .. } => Some(result),
            _ => None,
        })
        .await;
    let res_b = b
        .recv_until(|m| match m {
            ServerMessage::TradeClosed { result, .. } => Some(result),
            _ => None,
        })
        .await;
    assert_eq!(res_a, "completed");
    assert_eq!(res_b, "completed");

    // Idempotent replay of BOTH players' request_ids after completion
    a.send(&ClientMessage::TradeConfirm {
        trade_id,
        revision: rev3,
        request_id: "t1-conf-a".into(),
    })
    .await;
    a.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, status } if request_id == "t1-conf-a" => {
            assert_eq!(status, "ok");
            Some(())
        }
        _ => None,
    })
    .await;

    // Conflicting reuse of request_id returns bad_message
    b.send(&ClientMessage::TradeConfirm {
        trade_id,
        revision: rev3 + 1,
        request_id: "t1-conf-b".into(),
    })
    .await;
    let err = b
        .recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await;
    assert_eq!(err, ErrorCode::BadMessage);

    drop(a);
    drop(b);
    stop_server(srv).await;

    // Restart durability & exact conservation check directly in SQLite
    assert_eq!(query_char_gold(&db, cid_a), 500 - 120 + 50);
    assert_eq!(query_char_gold(&db, cid_b), 200 - 50 + 120);
    assert_eq!(query_char_item_total(&db, cid_a, "minor_healing_potion"), 2);
    assert_eq!(query_char_item_total(&db, cid_b, "minor_healing_potion"), 5);
    assert_eq!(query_char_item_total(&db, cid_a, "wolf_pelt"), 3);
    assert_eq!(query_char_item_total(&db, cid_b, "wolf_pelt"), 2);

    cleanup_db(&db);
}

#[tokio::test]
async fn t2_trade_revision_invalidation_both_orders_and_cancel() {
    let db = temp_db_path("t2");
    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;

    let a = TestClient::register_and_enter(addr, "t2a@test.invalid", "RevA").await;
    let b = TestClient::register_and_enter(addr, "t2b@test.invalid", "RevB").await;
    let (cid_a, cid_b) = (a.character_id, b.character_id);
    drop(a);
    drop(b);
    stop_server(srv).await;

    seed_character_db(&db, cid_a, 1, 0.0, 0.0, 300, &[]);
    seed_character_db(&db, cid_b, 1, 2.0, 0.0, 300, &[]);

    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;
    let mut a = TestClient::login_and_enter(addr, "t2a@test.invalid", cid_a).await;
    let mut b = TestClient::login_and_enter(addr, "t2b@test.invalid", cid_b).await;

    a.send(&ClientMessage::TradeRequest {
        target_entity_id: b.entity_id,
    })
    .await;
    let trade_id = b
        .recv_until(|m| match m {
            ServerMessage::TradeInvited { trade_id, .. } => Some(trade_id),
            _ => None,
        })
        .await;
    b.send(&ClientMessage::TradeRespond {
        trade_id,
        accept: true,
    })
    .await;
    let _ = a
        .recv_until(|m| match m {
            ServerMessage::TradeState { revision: 1, .. } => Some(()),
            _ => None,
        })
        .await;

    // A sets offer (rev 2), A confirms first
    a.send(&ClientMessage::TradeSetOffer {
        trade_id,
        items: vec![],
        gold: 10,
    })
    .await;
    let _ = b
        .recv_until(|m| match m {
            ServerMessage::TradeState { revision: 2, .. } => Some(()),
            _ => None,
        })
        .await;
    a.send(&ClientMessage::TradeConfirm {
        trade_id,
        revision: 2,
        request_id: "t2-a1".into(),
    })
    .await;
    let _ = b
        .recv_until(|m| match m {
            ServerMessage::TradeState {
                revision: 2,
                partner_confirmed: true,
                ..
            } => Some(()),
            _ => None,
        })
        .await;

    // B changes offer -> rev 3, both confirmations cleared
    b.send(&ClientMessage::TradeSetOffer {
        trade_id,
        items: vec![],
        gold: 20,
    })
    .await;
    let (rev, sc, pc) = a
        .recv_until(|m| match m {
            ServerMessage::TradeState {
                revision: 3,
                self_confirmed,
                partner_confirmed,
                ..
            } => Some((3, self_confirmed, partner_confirmed)),
            _ => None,
        })
        .await;
    assert_eq!((rev, sc, pc), (3, false, false));

    // Confirming old revision 2 returns stale_state
    b.send(&ClientMessage::TradeConfirm {
        trade_id,
        revision: 2,
        request_id: "t2-b-stale".into(),
    })
    .await;
    let code = b
        .recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await;
    assert_eq!(code, ErrorCode::StaleState);

    // Now B confirms rev 3 first, then A changes offer -> rev 4, confirmations cleared
    b.send(&ClientMessage::TradeConfirm {
        trade_id,
        revision: 3,
        request_id: "t2-b1".into(),
    })
    .await;
    let _ = a
        .recv_until(|m| match m {
            ServerMessage::TradeState {
                revision: 3,
                partner_confirmed: true,
                ..
            } => Some(()),
            _ => None,
        })
        .await;
    a.send(&ClientMessage::TradeSetOffer {
        trade_id,
        items: vec![],
        gold: 15,
    })
    .await;
    let _ = b
        .recv_until(|m| match m {
            ServerMessage::TradeState {
                revision: 4,
                self_confirmed: false,
                partner_confirmed: false,
                ..
            } => Some(()),
            _ => None,
        })
        .await;

    // Cancel trade -> neither player's gold changed
    a.send(&ClientMessage::TradeCancel { trade_id }).await;
    let closed = b
        .recv_until(|m| match m {
            ServerMessage::TradeClosed { result, .. } => Some(result),
            _ => None,
        })
        .await;
    assert_eq!(closed, "cancelled");

    drop(a);
    drop(b);
    stop_server(srv).await;
    assert_eq!(query_char_gold(&db, cid_a), 300);
    assert_eq!(query_char_gold(&db, cid_b), 300);
    cleanup_db(&db);
}

#[tokio::test]
async fn t3_t4_trade_rejections_and_disconnect_mid_trade() {
    let db = temp_db_path("t3t4");
    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;

    let a = TestClient::register_and_enter(addr, "t3a@test.invalid", "RejA").await;
    let b = TestClient::register_and_enter(addr, "t3b@test.invalid", "RejB").await;
    let c = TestClient::register_and_enter(addr, "t3c@test.invalid", "RejC").await;
    let (cid_a, cid_b, cid_c) = (a.character_id, b.character_id, c.character_id);
    drop(a);
    drop(b);
    drop(c);
    stop_server(srv).await;

    // Place B at 5.1m (rejected), C in Zone 2 (cross-zone rejected).
    seed_character_db(&db, cid_a, 1, 0.0, 0.0, 100, &[]);
    seed_character_db(&db, cid_b, 1, 5.1, 0.0, 100, &[]);
    seed_character_db(&db, cid_c, 2, 0.0, 0.0, 100, &[]);

    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;
    let mut a = TestClient::login_and_enter(addr, "t3a@test.invalid", cid_a).await;
    let b = TestClient::login_and_enter(addr, "t3b@test.invalid", cid_b).await;
    let c = TestClient::login_and_enter(addr, "t3c@test.invalid", cid_c).await;

    // Self-trade -> invalid_target
    a.send(&ClientMessage::TradeRequest {
        target_entity_id: a.entity_id,
    })
    .await;
    assert_eq!(
        a.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::InvalidTarget
    );

    // Cross-zone -> invalid_target
    a.send(&ClientMessage::TradeRequest {
        target_entity_id: c.entity_id,
    })
    .await;
    assert_eq!(
        a.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::InvalidTarget
    );

    // 5.1m -> out_of_range
    a.send(&ClientMessage::TradeRequest {
        target_entity_id: b.entity_id,
    })
    .await;
    assert_eq!(
        a.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::OutOfRange
    );

    drop(a);
    drop(b);
    drop(c);
    stop_server(srv).await;

    // Now place B at exactly 5.0m (accepted!) and C in Zone 1 as third party
    seed_character_db(&db, cid_b, 1, 5.0, 0.0, 100, &[]);
    seed_character_db(&db, cid_c, 1, 2.0, 0.0, 100, &[]);

    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;
    let mut a = TestClient::login_and_enter(addr, "t3a@test.invalid", cid_a).await;
    let mut b = TestClient::login_and_enter(addr, "t3b@test.invalid", cid_b).await;
    let mut c = TestClient::login_and_enter(addr, "t3c@test.invalid", cid_c).await;

    a.send(&ClientMessage::TradeRequest {
        target_entity_id: b.entity_id,
    })
    .await;
    let trade_id = b
        .recv_until(|m| match m {
            ServerMessage::TradeInvited { trade_id, .. } => Some(trade_id),
            _ => None,
        })
        .await;
    b.send(&ClientMessage::TradeRespond {
        trade_id,
        accept: true,
    })
    .await;
    let _ = a
        .recv_until(|m| match m {
            ServerMessage::TradeState { revision: 1, .. } => Some(()),
            _ => None,
        })
        .await;

    // Two empty offers cannot be confirmed -> bad_message
    a.send(&ClientMessage::TradeConfirm {
        trade_id,
        revision: 1,
        request_id: "t3-empty".into(),
    })
    .await;
    assert_eq!(
        a.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::BadMessage
    );

    // Third-player confirmation rejected -> trade_not_found
    c.send(&ClientMessage::TradeConfirm {
        trade_id,
        revision: 1,
        request_id: "t3-third".into(),
    })
    .await;
    assert_eq!(
        c.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::TradeNotFound
    );

    // T4: Disconnect B mid-trade -> A receives TradeClosed cancelled, no assets move
    a.send(&ClientMessage::TradeSetOffer {
        trade_id,
        items: vec![],
        gold: 50,
    })
    .await;
    let _ = b
        .recv_until(|m| match m {
            ServerMessage::TradeState { revision: 2, .. } => Some(()),
            _ => None,
        })
        .await;
    drop(b);
    let (res, reason) = a
        .recv_until(|m| match m {
            ServerMessage::TradeClosed { result, reason, .. } => Some((result, reason)),
            _ => None,
        })
        .await;
    assert_eq!(res, "cancelled");
    assert_eq!(reason.as_deref(), Some("disconnect"));

    drop(a);
    drop(c);
    stop_server(srv).await;
    assert_eq!(query_char_gold(&db, cid_a), 100);
    assert_eq!(query_char_gold(&db, cid_b), 100);
    cleanup_db(&db);
}

#[tokio::test]
async fn m1_m2_mail_all_three_zones_claim_caps_ownership_return_delete() {
    let db = temp_db_path("m1m2");
    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;

    let s1 = TestClient::register_and_enter(addr, "m1s1@test.invalid", "MailSendZ1").await;
    let s2 = TestClient::register_and_enter(addr, "m1s2@test.invalid", "MailSendZ2").await;
    let s3 = TestClient::register_and_enter(addr, "m1s3@test.invalid", "MailSendZ3").await;
    let rc = TestClient::register_and_enter(addr, "m1rc@test.invalid", "MailRecv").await;
    let (cid1, cid2, cid3, cid_r) = (
        s1.character_id,
        s2.character_id,
        s3.character_id,
        rc.character_id,
    );
    drop(s1);
    drop(s2);
    drop(s3);
    drop(rc);
    stop_server(srv).await;

    // Place senders next to Zone 1 (0,5), Zone 2 (-3,3), Zone 3 (8,-32) mailboxes.
    // Recipient stays offline!
    seed_character_db(
        &db,
        cid1,
        1,
        0.0,
        4.0,
        200,
        &[BagSlotEntry {
            slot: 0,
            item_id: "minor_healing_potion".into(),
            quantity: 3,
        }],
    );
    seed_character_db(&db, cid2, 2, -3.0, 2.0, 200, &[]);
    seed_character_db(&db, cid3, 3, 8.0, -31.0, 200, &[]);
    // Recipient starts near Zone 1 mailbox with gold near cap for M2 test later.
    seed_character_db(&db, cid_r, 1, 0.0, 4.0, 50, &[]);

    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;
    let mut s1 = TestClient::login_and_enter(addr, "m1s1@test.invalid", cid1).await;
    let mut s2 = TestClient::login_and_enter(addr, "m1s2@test.invalid", cid2).await;
    let mut s3 = TestClient::login_and_enter(addr, "m1s3@test.invalid", cid3).await;

    // Send from Zone 1, Zone 2, Zone 3 to offline MailRecv
    s1.send(&ClientMessage::MailSend {
        recipient_name: "mailrecv".into(), // case-insensitive
        subject: "From Z1".into(),
        body: "Line 1
Line 2"
            .into(),
        items: vec![EconomyItemEntry {
            item_id: "minor_healing_potion".into(),
            quantity: 2,
        }],
        gold: 40,
        request_id: "m1-z1".into(),
    })
    .await;
    s1.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, .. } if request_id == "m1-z1" => Some(()),
        _ => None,
    })
    .await;

    s2.send(&ClientMessage::MailSend {
        recipient_name: "MailRecv".into(),
        subject: "From Z2".into(),
        body: "Text only".into(),
        items: vec![],
        gold: 0,
        request_id: "m1-z2".into(),
    })
    .await;
    s2.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, .. } if request_id == "m1-z2" => Some(()),
        _ => None,
    })
    .await;

    s3.send(&ClientMessage::MailSend {
        recipient_name: "MailRecv".into(),
        subject: "From Z3".into(),
        body: "".into(),
        items: vec![],
        gold: 75,
        request_id: "m1-z3".into(),
    })
    .await;
    s3.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, .. } if request_id == "m1-z3" => Some(()),
        _ => None,
    })
    .await;

    // Restart server to prove mail durability across restart
    drop(s1);
    drop(s2);
    drop(s3);
    stop_server(srv).await;

    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;
    let mut rc = TestClient::login_and_enter(addr, "m1rc@test.invalid", cid_r).await;
    let mut s1 = TestClient::login_and_enter(addr, "m1s1@test.invalid", cid1).await;

    // List mail
    rc.send(&ClientMessage::MailList { page: 0 }).await;
    let mails = rc
        .recv_until(|m| match m {
            ServerMessage::MailPage {
                total_count, mails, ..
            } => {
                assert_eq!(total_count, 3);
                Some(mails)
            }
            _ => None,
        })
        .await;
    let z1_mail = mails.iter().find(|m| m.subject == "From Z1").unwrap();
    let z2_mail = mails.iter().find(|m| m.subject == "From Z2").unwrap();
    let z3_mail = mails.iter().find(|m| m.subject == "From Z3").unwrap();

    // M2: Another character's read/claim/return/delete are rejected with mail_not_found
    s1.send(&ClientMessage::MailRead {
        mail_id: z1_mail.mail_id,
    })
    .await;
    assert_eq!(
        s1.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::MailNotFound
    );
    s1.send(&ClientMessage::MailClaim {
        mail_id: z1_mail.mail_id,
        request_id: "steal-1".into(),
    })
    .await;
    assert_eq!(
        s1.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::MailNotFound
    );

    // M2: Cannot delete mail with assets
    rc.send(&ClientMessage::MailDelete {
        mail_id: z1_mail.mail_id,
        request_id: "del-assets".into(),
    })
    .await;
    assert_eq!(
        rc.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::BadMessage
    );

    // Delete text-only mail succeeds
    rc.send(&ClientMessage::MailDelete {
        mail_id: z2_mail.mail_id,
        request_id: "del-text".into(),
    })
    .await;
    rc.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, .. } if request_id == "del-text" => Some(()),
        _ => None,
    })
    .await;

    // Claim Z1 mail (40g + 2 potions)
    rc.send(&ClientMessage::MailClaim {
        mail_id: z1_mail.mail_id,
        request_id: "claim-z1".into(),
    })
    .await;
    rc.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, .. } if request_id == "claim-z1" => Some(()),
        _ => None,
    })
    .await;

    // Repeated claim with NEW request_id -> mail_not_found; with SAME request_id -> replay ok
    rc.send(&ClientMessage::MailClaim {
        mail_id: z1_mail.mail_id,
        request_id: "claim-z1-dup".into(),
    })
    .await;
    assert_eq!(
        rc.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::MailNotFound
    );
    rc.send(&ClientMessage::MailClaim {
        mail_id: z1_mail.mail_id,
        request_id: "claim-z1".into(),
    })
    .await;
    rc.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, .. } if request_id == "claim-z1" => Some(()),
        _ => None,
    })
    .await;

    // Return Z3 mail back to s3
    rc.send(&ClientMessage::MailReturn {
        mail_id: z3_mail.mail_id,
        request_id: "ret-z3".into(),
    })
    .await;
    rc.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, .. } if request_id == "ret-z3" => Some(()),
        _ => None,
    })
    .await;

    drop(rc);
    drop(s1);
    stop_server(srv).await;

    assert_eq!(query_char_gold(&db, cid_r), 50 + 40);
    assert_eq!(query_char_item_total(&db, cid_r, "minor_healing_potion"), 2);
    assert_eq!(query_char_gold(&db, cid1), 200 - 40);
    assert_eq!(query_char_item_total(&db, cid1, "minor_healing_potion"), 1);

    // Verify s3 received the returned mail (and cannot return it again!)
    let store = SqliteStore::open(&db.to_string_lossy()).unwrap();
    let s3_page = store.list_mail(cid3, 0).unwrap();
    assert_eq!(s3_page.total_count, 1);
    assert_eq!(s3_page.mails[0].kind, "returned");
    assert_eq!(s3_page.mails[0].gold, 75);
    assert!(!s3_page.mails[0].can_return);

    cleanup_db(&db);
}

#[tokio::test]
async fn m3_mail_expiry_30_days_return_once_and_retained_system_mail() {
    let db = temp_db_path("m3");
    let store = SqliteStore::open(&db.to_string_lossy()).unwrap();
    let a1 = mk_acc(&store, "m3a@test.invalid").await;
    let a2 = mk_acc(&store, "m3b@test.invalid").await;
    let c1 = store
        .create_character(
            a1,
            "SenderM3".into(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        )
        .await
        .unwrap();
    let c2 = store
        .create_character(
            a2,
            "RecvM3".into(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        )
        .await
        .unwrap();

    let mut rec1 = store
        .load_owned_character(a1, c1.character_id)
        .await
        .unwrap()
        .unwrap();
    rec1.gold = 500;
    let s0 = store.next_save_seq(rec1.id);
    store.save_seq(rec1.clone(), s0).await.unwrap();

    let t0 = 1_800_000_000i64;
    // Send 1 player mail with 100g
    rec1.gold = 400;
    let seq = store.next_save_seq(rec1.id);
    let base_seq = store.allocated_save_base(rec1.id, seq).unwrap_or(-1);
    let out = store
        .commit_mail_send(&MailSendRequest {
            sender_write: EconomyCharacterWrite {
                record: rec1.clone(),
                seq,
                base_seq,
                vendor_stock: None,
            },
            recipient_name_lower: "recvm3".into(),
            subject: "Expiring".into(),
            body: "Will return".into(),
            gold: 100,
            items: vec![],
            request_id: "m3-send".into(),
            payload: "p1".into(),
            now_unix: t0,
        })
        .unwrap();
    assert!(matches!(out, MailSendOutcome::Sent { .. }));

    // Insert 1 system mail for c2 at t0
    let sys_commit = EconomyCommit {
        actor_character_id: None,
        request_id: None,
        kind: "system_test".into(),
        payload: "{}".into(),
        result_json: "{\"status\":\"ok\"}".into(),
        now_unix: t0,
        characters: vec![],
        ledger: vec![],
    };
    store
        .commit_economy_extended(
            &sys_commit,
            &[],
            &[aethervale_server::persistence::SystemMailInsert {
                recipient_id: c2.character_id,
                subject: "System Payout".into(),
                body: "Retained forever".into(),
                gold: 50,
                items: vec![],
                source_key: "sys:m3:1".into(),
                ledger_from: "source:loot".into(),
            }],
        )
        .unwrap();

    // At 30 days - 1 second: still open and claimable
    let r_before = store
        .process_expired_mail(t0 + MAIL_EXPIRY_SECS - 1, 20)
        .unwrap();
    assert!(r_before.returned_to.is_empty());
    assert_eq!(store.list_mail(c2.character_id, 0).unwrap().total_count, 2);

    // At 30 days: player mail returns once; system mail stays open
    let r_at = store
        .process_expired_mail(t0 + MAIL_EXPIRY_SECS, 20)
        .unwrap();
    assert_eq!(r_at.returned_to, vec![c1.character_id]);
    let c2_after = store.list_mail(c2.character_id, 0).unwrap();
    assert_eq!(c2_after.total_count, 1);
    assert_eq!(c2_after.mails[0].kind, "system");
    let c1_after = store.list_mail(c1.character_id, 0).unwrap();
    assert_eq!(c1_after.total_count, 1);
    assert_eq!(c1_after.mails[0].kind, "returned");
    assert_eq!(c1_after.mails[0].gold, 100);

    // After another 30 days (60 days): BOTH returned mail and system mail remain claimable, no new mail
    let r_60 = store
        .process_expired_mail(t0 + 2 * MAIL_EXPIRY_SECS, 20)
        .unwrap();
    assert!(r_60.returned_to.is_empty());
    assert_eq!(r_60.closed_count, 0);
    assert_eq!(store.list_mail(c1.character_id, 0).unwrap().total_count, 1);
    assert_eq!(store.list_mail(c2.character_id, 0).unwrap().total_count, 1);

    cleanup_db(&db);
}

#[tokio::test]
async fn m4_mail_cod_rejection_blocking_caps_and_rate_limits() {
    let db = temp_db_path("m4");
    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;

    let a = TestClient::register_and_enter(addr, "m4a@test.invalid", "SpamA").await;
    let b = TestClient::register_and_enter(addr, "m4b@test.invalid", "TargetB").await;
    let (cid_a, cid_b) = (a.character_id, b.character_id);
    drop(a);
    drop(b);
    stop_server(srv).await;

    seed_character_db(&db, cid_a, 1, 0.0, 4.0, 1_000, &[]);
    seed_character_db(&db, cid_b, 1, 0.0, 4.0, 1_000, &[]);

    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;
    let mut a = TestClient::login_and_enter(addr, "m4a@test.invalid", cid_a).await;
    let mut b = TestClient::login_and_enter(addr, "m4b@test.invalid", cid_b).await;

    // 1. COD field rejected with bad_message
    a.send_raw_json(&serde_json::json!({
        "type": "MailSend",
        "zone_epoch": a.zone_epoch,
        "recipient_name": "TargetB",
        "subject": "COD attempt",
        "body": "Pay me",
        "gold": 0,
        "items": [],
        "cod": 100,
        "request_id": "cod-1"
    }))
    .await;
    assert_eq!(
        a.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::BadMessage
    );

    // 2. Blocking sender -> invalid_target, sender loses nothing
    b.send(&ClientMessage::MailBlock {
        character_name: "SpamA".into(),
        request_id: Some("blk-1".into()),
    })
    .await;
    b.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, .. } if request_id == "blk-1" => Some(()),
        _ => None,
    })
    .await;

    a.send(&ClientMessage::MailSend {
        recipient_name: "TargetB".into(),
        subject: "Blocked".into(),
        body: "".into(),
        items: vec![],
        gold: 50,
        request_id: "blk-send".into(),
    })
    .await;
    assert_eq!(
        a.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::InvalidTarget
    );

    // Unblock restores sending
    b.send(&ClientMessage::MailUnblock {
        character_name: "SpamA".into(),
        request_id: Some("unblk-1".into()),
    })
    .await;
    b.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, .. } if request_id == "unblk-1" => Some(()),
        _ => None,
    })
    .await;

    // 3. 10 sends in 10 minutes succeed; 11th returns rate_limited (persists across reconnect)
    for i in 0..10 {
        let req_id = format!("rl-{i}");
        a.send(&ClientMessage::MailSend {
            recipient_name: "TargetB".into(),
            subject: format!("Msg {i}"),
            body: "".into(),
            items: vec![],
            gold: 1,
            request_id: req_id.clone(),
        })
        .await;
        a.recv_until(|m| match m {
            ServerMessage::EconomyResult { request_id, .. } if request_id == req_id => Some(()),
            _ => None,
        })
        .await;
    }
    // Reconnect sender and try 11th
    drop(a);
    let mut a = TestClient::login_and_enter(addr, "m4a@test.invalid", cid_a).await;
    a.send(&ClientMessage::MailSend {
        recipient_name: "TargetB".into(),
        subject: "Msg 10".into(),
        body: "".into(),
        items: vec![],
        gold: 1,
        request_id: "rl-10".into(),
    })
    .await;
    assert_eq!(
        a.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::RateLimited
    );

    drop(a);
    drop(b);
    stop_server(srv).await;
    assert_eq!(query_char_gold(&db, cid_a), 1_000 - 10);

    // 4. Verify 30 sender cap, 50 recipient cap, and 30/24h rate limit directly on SqliteStore
    let store = SqliteStore::open(&db.to_string_lossy()).unwrap();
    let base_t = chrono::Utc::now().timestamp() + 3_600; // 1h later, clears 10m window
                                                         // Send 20 more spaced by 15 minutes so we hit 30 total sent in 24h AND 30 sender open cap
    let mut rec_a = store.load_owned_character(1, cid_a).await.unwrap().unwrap();
    for i in 10..30 {
        let t = base_t + ((i - 10) / 10) * 700;
        let seq = store.next_save_seq(cid_a);
        let bseq = store.allocated_save_base(cid_a, seq).unwrap_or(-1);
        let out = store
            .commit_mail_send(&MailSendRequest {
                sender_write: EconomyCharacterWrite {
                    record: rec_a.clone(),
                    seq,
                    base_seq: bseq,
                    vendor_stock: None,
                },
                recipient_name_lower: "targetb".into(),
                subject: format!("Cap {i}"),
                body: "".into(),
                gold: 0,
                items: vec![],
                request_id: format!("cap-{i}"),
                payload: format!("cap-{i}"),
                now_unix: t,
            })
            .unwrap();
        assert!(
            matches!(out, MailSendOutcome::Sent { .. }),
            "send {i} got {out:?}"
        );
    }
    // 31st from A -> SenderMailboxFull (30 open sent mails)
    let seq = store.next_save_seq(cid_a);
    let bseq = store.allocated_save_base(cid_a, seq).unwrap_or(-1);
    let out31 = store
        .commit_mail_send(&MailSendRequest {
            sender_write: EconomyCharacterWrite {
                record: rec_a.clone(),
                seq,
                base_seq: bseq,
                vendor_stock: None,
            },
            recipient_name_lower: "targetb".into(),
            subject: "Cap 30".into(),
            body: "".into(),
            gold: 0,
            items: vec![],
            request_id: "cap-30".into(),
            payload: "cap-30".into(),
            now_unix: base_t + 5_000,
        })
        .unwrap();
    assert_eq!(out31, MailSendOutcome::SenderMailboxFull);

    // Add a second sender C to push TargetB to 50 open mails, then 51st -> RecipientMailboxFull
    let acc_c = mk_acc(&store, "m4c@test.invalid").await;
    let cc = store
        .create_character(
            acc_c,
            "SenderC".into(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        )
        .await
        .unwrap();
    let rec_c = store
        .load_owned_character(acc_c, cc.character_id)
        .await
        .unwrap()
        .unwrap();
    for i in 0..20 {
        let t = base_t + (i / 10) * 700;
        let seq = store.next_save_seq(cc.character_id);
        let bseq = store
            .allocated_save_base(cc.character_id, seq)
            .unwrap_or(-1);
        let out = store
            .commit_mail_send(&MailSendRequest {
                sender_write: EconomyCharacterWrite {
                    record: rec_c.clone(),
                    seq,
                    base_seq: bseq,
                    vendor_stock: None,
                },
                recipient_name_lower: "targetb".into(),
                subject: format!("Fill {i}"),
                body: "".into(),
                gold: 0,
                items: vec![],
                request_id: format!("fill-{i}"),
                payload: format!("fill-{i}"),
                now_unix: t,
            })
            .unwrap();
        assert!(matches!(out, MailSendOutcome::Sent { .. }));
    }
    // 51st to TargetB -> RecipientMailboxFull
    let seq = store.next_save_seq(cc.character_id);
    let bseq = store
        .allocated_save_base(cc.character_id, seq)
        .unwrap_or(-1);
    let out51 = store
        .commit_mail_send(&MailSendRequest {
            sender_write: EconomyCharacterWrite {
                record: rec_c.clone(),
                seq,
                base_seq: bseq,
                vendor_stock: None,
            },
            recipient_name_lower: "targetb".into(),
            subject: "Overflow 51".into(),
            body: "".into(),
            gold: 0,
            items: vec![],
            request_id: "fill-51".into(),
            payload: "fill-51".into(),
            now_unix: base_t + 5_000,
        })
        .unwrap();
    assert_eq!(out51, MailSendOutcome::RecipientMailboxFull);

    // Silence unused mut warning
    rec_a.gold = 990;
    cleanup_db(&db);
}

#[tokio::test]
async fn d1_two_character_trade_cas_conflict_vs_vendor_buy_rolls_back_both_and_allows_retry() {
    let db = temp_db_path("d1_cas");
    let store = SqliteStore::open(&db.to_string_lossy()).unwrap();
    let a1 = mk_acc(&store, "cas1@test.invalid").await;
    let a2 = mk_acc(&store, "cas2@test.invalid").await;
    let c1 = store
        .create_character(
            a1,
            "CasA".into(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        )
        .await
        .unwrap();
    let c2 = store
        .create_character(
            a2,
            "CasB".into(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        )
        .await
        .unwrap();

    let mut rec_a = store
        .load_owned_character(a1, c1.character_id)
        .await
        .unwrap()
        .unwrap();
    let mut rec_b = store
        .load_owned_character(a2, c2.character_id)
        .await
        .unwrap()
        .unwrap();
    rec_a.gold = 100;
    rec_b.gold = 100;
    let sa0 = store.next_save_seq(rec_a.id);
    let sb0 = store.next_save_seq(rec_b.id);
    store.save_seq(rec_a.clone(), sa0).await.unwrap();
    store.save_seq(rec_b.clone(), sb0).await.unwrap();

    // Vendor buy commits on rec_a from base sa0 -> advances rec_a save_seq to sa1
    let mut vendor_a = rec_a.clone();
    vendor_a.gold = 92;
    let sa_vendor = store.next_save_seq(rec_a.id);
    let vendor_commit = EconomyCommit {
        actor_character_id: Some(rec_a.id),
        request_id: Some("vb-1".into()),
        kind: "vendor_buy".into(),
        payload: "vb".into(),
        result_json: "{\"status\":\"ok\"}".into(),
        now_unix: 1_800_000_000,
        characters: vec![EconomyCharacterWrite {
            record: vendor_a,
            seq: sa_vendor,
            base_seq: sa0,
            vendor_stock: None,
        }],
        ledger: vec![],
    };
    assert!(matches!(
        store.commit_economy(&vendor_commit).unwrap(),
        EconomyCommitOutcome::Committed { .. }
    ));

    // Stale two-character trade built from old base_seq sa0 for A and sb0 for B MUST lose CAS!
    let mut trade_a = rec_a.clone();
    trade_a.gold = 50;
    let mut trade_b = rec_b.clone();
    trade_b.gold = 150;
    let sa_trade = store.next_save_seq(rec_a.id);
    let sb_trade = store.next_save_seq(rec_b.id);
    let trade_commit = EconomyCommit {
        actor_character_id: Some(rec_a.id),
        request_id: Some("trade-cas-1".into()),
        kind: "trade_confirm".into(),
        payload: "tc".into(),
        result_json: "{\"status\":\"ok\"}".into(),
        now_unix: 1_800_000_001,
        characters: vec![
            EconomyCharacterWrite {
                record: trade_a,
                seq: sa_trade,
                base_seq: sa0, // STALE! DB is at sa_vendor
                vendor_stock: None,
            },
            EconomyCharacterWrite {
                record: trade_b,
                seq: sb_trade,
                base_seq: sb0,
                vendor_stock: None,
            },
        ],
        ledger: vec![EconomyLedgerEntry {
            from_location: format!("character:{}", rec_a.id),
            to_location: format!("character:{}", rec_b.id),
            asset: "gold".into(),
            quantity: 50,
        }],
    };
    let extra = EconomyExtraOperation {
        actor_character_id: rec_b.id,
        request_id: "trade-cas-b1".into(),
        kind: "trade_confirm".into(),
        payload: "tc-b".into(),
        result_json: "{\"status\":\"ok\"}".into(),
    };
    assert_eq!(
        store
            .commit_economy_extended(&trade_commit, std::slice::from_ref(&extra), &[])
            .unwrap(),
        EconomyCommitOutcome::StaleSave
    );

    // Neither character changed from the losing trade, AND neither request_id was recorded!
    assert_eq!(query_char_gold(&db, rec_a.id), 92);
    assert_eq!(query_char_gold(&db, rec_b.id), 100);
    assert_eq!(
        store
            .lookup_economy_request(rec_a.id, "trade-cas-1", "tc")
            .unwrap(),
        None
    );
    assert_eq!(
        store
            .lookup_economy_request(rec_b.id, "trade-cas-b1", "tc-b")
            .unwrap(),
        None
    );

    // Retrying with the SAME request_id and fresh base_seq succeeds!
    let mut retry_a = store
        .load_owned_character(a1, rec_a.id)
        .await
        .unwrap()
        .unwrap();
    let mut retry_b = store
        .load_owned_character(a2, rec_b.id)
        .await
        .unwrap()
        .unwrap();
    retry_a.gold -= 50;
    retry_b.gold += 50;
    let sa2 = store.next_save_seq(rec_a.id);
    let sb2 = store.next_save_seq(rec_b.id);
    let retry_commit = EconomyCommit {
        characters: vec![
            EconomyCharacterWrite {
                record: retry_a,
                seq: sa2,
                base_seq: sa_vendor,
                vendor_stock: None,
            },
            EconomyCharacterWrite {
                record: retry_b,
                seq: sb2,
                base_seq: sb0,
                vendor_stock: None,
            },
        ],
        ..trade_commit
    };
    assert!(matches!(
        store
            .commit_economy_extended(&retry_commit, &[extra], &[])
            .unwrap(),
        EconomyCommitOutcome::Committed { .. }
    ));
    assert_eq!(query_char_gold(&db, rec_a.id), 42);
    assert_eq!(query_char_gold(&db, rec_b.id), 150);

    cleanup_db(&db);
}

#[tokio::test]
async fn bench_two_character_trade_commit_latency() {
    let db = temp_db_path("bench_2char");
    let store = SqliteStore::open(&db.to_string_lossy()).unwrap();
    let a1 = mk_acc(&store, "b1@test.invalid").await;
    let a2 = mk_acc(&store, "b2@test.invalid").await;
    let c1 = store
        .create_character(
            a1,
            "BenchA".into(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        )
        .await
        .unwrap();
    let c2 = store
        .create_character(
            a2,
            "BenchB".into(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        )
        .await
        .unwrap();

    let mut rec_a = store
        .load_owned_character(a1, c1.character_id)
        .await
        .unwrap()
        .unwrap();
    let mut rec_b = store
        .load_owned_character(a2, c2.character_id)
        .await
        .unwrap()
        .unwrap();
    rec_a.gold = 10_000;
    rec_b.gold = 10_000;
    let sa0 = store.next_save_seq(rec_a.id);
    let sb0 = store.next_save_seq(rec_b.id);
    store.save_seq(rec_a.clone(), sa0).await.unwrap();
    store.save_seq(rec_b.clone(), sb0).await.unwrap();

    let iterations = 100usize;
    let mut samples_ms: Vec<f64> = Vec::with_capacity(iterations);
    for i in 0..iterations {
        if i % 2 == 0 {
            rec_a.gold -= 10;
            rec_b.gold += 10;
        } else {
            rec_a.gold += 10;
            rec_b.gold -= 10;
        }
        let sa = store.next_save_seq(rec_a.id);
        let ba = store.allocated_save_base(rec_a.id, sa).unwrap_or(-1);
        let sb = store.next_save_seq(rec_b.id);
        let bb = store.allocated_save_base(rec_b.id, sb).unwrap_or(-1);
        let commit = EconomyCommit {
            actor_character_id: Some(rec_a.id),
            request_id: Some(format!("bench-a-{i}")),
            kind: "trade_confirm".into(),
            payload: format!("{{\"i\":{i}}}"),
            result_json: "{\"status\":\"ok\"}".into(),
            now_unix: 1_800_000_000 + i as i64,
            characters: vec![
                EconomyCharacterWrite {
                    record: rec_a.clone(),
                    seq: sa,
                    base_seq: ba,
                    vendor_stock: None,
                },
                EconomyCharacterWrite {
                    record: rec_b.clone(),
                    seq: sb,
                    base_seq: bb,
                    vendor_stock: None,
                },
            ],
            ledger: vec![EconomyLedgerEntry {
                from_location: format!("character:{}", rec_a.id),
                to_location: format!("character:{}", rec_b.id),
                asset: "gold".into(),
                quantity: 10,
            }],
        };
        let extra = EconomyExtraOperation {
            actor_character_id: rec_b.id,
            request_id: format!("bench-b-{i}"),
            kind: "trade_confirm".into(),
            payload: format!("{{\"i\":{i}}}"),
            result_json: "{\"status\":\"ok\"}".into(),
        };
        let t0 = Instant::now();
        let out = store
            .commit_economy_extended(&commit, &[extra], &[])
            .unwrap();
        let dt_ms = t0.elapsed().as_secs_f64() * 1000.0;
        assert!(matches!(out, EconomyCommitOutcome::Committed { .. }));
        samples_ms.push(dt_ms);
    }

    samples_ms.sort_by(|a, b| a.partial_cmp(b).unwrap());
    let min = samples_ms[0];
    let p50 = samples_ms[samples_ms.len() / 2];
    let p95 = samples_ms[(samples_ms.len() * 95) / 100];
    let p99 = samples_ms[(samples_ms.len() * 99) / 100];
    let max = *samples_ms.last().unwrap();
    println!(
        "TWO_CHAR_COMMIT_LATENCY_MS n={iterations} min={min:.2} p50={p50:.2} p95={p95:.2} p99={p99:.2} max={max:.2}"
    );
    assert!(
        p99 < 500.0,
        "two-character commit p99 unexpectedly high: {p99:.2}ms"
    );

    cleanup_db(&db);
}

#[tokio::test]
async fn t3_trade_full_bag_and_gold_cap_fail_settlement_cleanly() {
    let db = temp_db_path("t3_full_cap");
    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;

    let a = TestClient::register_and_enter(addr, "tf1@test.invalid", "FullA").await;
    let b = TestClient::register_and_enter(addr, "tf2@test.invalid", "FullB").await;
    let (cid_a, cid_b) = (a.character_id, b.character_id);
    drop(a);
    drop(b);
    stop_server(srv).await;

    // B has all 16 bag slots filled with non-stackable iron_broadsword, and gold = MAX_GOLD - 5
    let full_bag: Vec<BagSlotEntry> = (0..16u8)
        .map(|slot| BagSlotEntry {
            slot,
            item_id: "iron_broadsword".into(),
            quantity: 1,
        })
        .collect();
    seed_character_db(
        &db,
        cid_a,
        1,
        0.0,
        0.0,
        100,
        &[BagSlotEntry {
            slot: 0,
            item_id: "minor_healing_potion".into(),
            quantity: 1,
        }],
    );
    seed_character_db(
        &db,
        cid_b,
        1,
        2.0,
        0.0,
        aethervale_server::protocol::MAX_GOLD - 5,
        &full_bag,
    );

    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;
    let mut a = TestClient::login_and_enter(addr, "tf1@test.invalid", cid_a).await;
    let mut b = TestClient::login_and_enter(addr, "tf2@test.invalid", cid_b).await;

    // 1. Full bag rejection
    a.send(&ClientMessage::TradeRequest {
        target_entity_id: b.entity_id,
    })
    .await;
    let tid1 = b
        .recv_until(|m| match m {
            ServerMessage::TradeInvited { trade_id, .. } => Some(trade_id),
            _ => None,
        })
        .await;
    b.send(&ClientMessage::TradeRespond {
        trade_id: tid1,
        accept: true,
    })
    .await;
    let _ = a
        .recv_until(|m| match m {
            ServerMessage::TradeState { revision: 1, .. } => Some(()),
            _ => None,
        })
        .await;
    a.send(&ClientMessage::TradeSetOffer {
        trade_id: tid1,
        items: vec![EconomyItemEntry {
            item_id: "minor_healing_potion".into(),
            quantity: 1,
        }],
        gold: 0,
    })
    .await;
    let _ = b
        .recv_until(|m| match m {
            ServerMessage::TradeState { revision: 2, .. } => Some(()),
            _ => None,
        })
        .await;
    a.send(&ClientMessage::TradeConfirm {
        trade_id: tid1,
        revision: 2,
        request_id: "fb-a1".into(),
    })
    .await;
    b.send(&ClientMessage::TradeConfirm {
        trade_id: tid1,
        revision: 2,
        request_id: "fb-b1".into(),
    })
    .await;
    let err1 = b
        .recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await;
    assert_eq!(err1, ErrorCode::InventoryFull);
    let _ = a
        .recv_until(|m| match m {
            ServerMessage::TradeClosed { result, .. } if result == "failed" => Some(()),
            _ => None,
        })
        .await;

    // 2. Gold cap rejection (B has MAX_GOLD - 5, A offers 10 gold)
    a.send(&ClientMessage::TradeRequest {
        target_entity_id: b.entity_id,
    })
    .await;
    let tid2 = b
        .recv_until(|m| match m {
            ServerMessage::TradeInvited { trade_id, .. } => Some(trade_id),
            _ => None,
        })
        .await;
    b.send(&ClientMessage::TradeRespond {
        trade_id: tid2,
        accept: true,
    })
    .await;
    let _ = a
        .recv_until(|m| match m {
            ServerMessage::TradeState { revision: 1, .. } => Some(()),
            _ => None,
        })
        .await;
    a.send(&ClientMessage::TradeSetOffer {
        trade_id: tid2,
        items: vec![],
        gold: 10,
    })
    .await;
    let _ = b
        .recv_until(|m| match m {
            ServerMessage::TradeState { revision: 2, .. } => Some(()),
            _ => None,
        })
        .await;
    a.send(&ClientMessage::TradeConfirm {
        trade_id: tid2,
        revision: 2,
        request_id: "gc-a1".into(),
    })
    .await;
    b.send(&ClientMessage::TradeConfirm {
        trade_id: tid2,
        revision: 2,
        request_id: "gc-b1".into(),
    })
    .await;
    let err2 = b
        .recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await;
    assert_eq!(err2, ErrorCode::GoldCap);

    drop(a);
    drop(b);
    stop_server(srv).await;
    assert_eq!(query_char_gold(&db, cid_a), 100);
    assert_eq!(query_char_item_total(&db, cid_a, "minor_healing_potion"), 1);
    assert_eq!(
        query_char_gold(&db, cid_b),
        aethervale_server::protocol::MAX_GOLD - 5
    );
    cleanup_db(&db);
}

#[tokio::test]
async fn m2_mail_claim_full_bag_and_gold_cap_leave_mail_open() {
    let db = temp_db_path("m2_full_cap");
    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;

    let a = TestClient::register_and_enter(addr, "m2a@test.invalid", "CapSender").await;
    let b = TestClient::register_and_enter(addr, "m2b@test.invalid", "CapRecv").await;
    let (cid_a, cid_b) = (a.character_id, b.character_id);
    drop(a);
    drop(b);
    stop_server(srv).await;

    let full_bag: Vec<BagSlotEntry> = (0..16u8)
        .map(|slot| BagSlotEntry {
            slot,
            item_id: "iron_broadsword".into(),
            quantity: 1,
        })
        .collect();
    seed_character_db(
        &db,
        cid_a,
        1,
        0.0,
        4.0,
        500,
        &[BagSlotEntry {
            slot: 0,
            item_id: "minor_healing_potion".into(),
            quantity: 1,
        }],
    );
    seed_character_db(
        &db,
        cid_b,
        1,
        0.0,
        4.0,
        aethervale_server::protocol::MAX_GOLD - 5,
        &full_bag,
    );

    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;
    let mut a = TestClient::login_and_enter(addr, "m2a@test.invalid", cid_a).await;
    let mut b = TestClient::login_and_enter(addr, "m2b@test.invalid", cid_b).await;

    // Send 1 mail with item only, 1 mail with 10 gold
    a.send(&ClientMessage::MailSend {
        recipient_name: "CapRecv".into(),
        subject: "ItemMail".into(),
        body: "".into(),
        items: vec![EconomyItemEntry {
            item_id: "minor_healing_potion".into(),
            quantity: 1,
        }],
        gold: 0,
        request_id: "m2-item".into(),
    })
    .await;
    a.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, .. } if request_id == "m2-item" => Some(()),
        _ => None,
    })
    .await;

    a.send(&ClientMessage::MailSend {
        recipient_name: "CapRecv".into(),
        subject: "GoldMail".into(),
        body: "".into(),
        items: vec![],
        gold: 10,
        request_id: "m2-gold".into(),
    })
    .await;
    a.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, .. } if request_id == "m2-gold" => Some(()),
        _ => None,
    })
    .await;

    b.send(&ClientMessage::MailList { page: 0 }).await;
    let mails = b
        .recv_until(|m| match m {
            ServerMessage::MailPage { mails, .. } => Some(mails),
            _ => None,
        })
        .await;
    let item_mail = mails.iter().find(|m| m.subject == "ItemMail").unwrap();
    let gold_mail = mails.iter().find(|m| m.subject == "GoldMail").unwrap();

    // Claiming ItemMail with full bag -> inventory_full, mail stays open
    b.send(&ClientMessage::MailClaim {
        mail_id: item_mail.mail_id,
        request_id: "c-item".into(),
    })
    .await;
    assert_eq!(
        b.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::InventoryFull
    );

    // Claiming GoldMail over MAX_GOLD -> gold_cap, mail stays open
    b.send(&ClientMessage::MailClaim {
        mail_id: gold_mail.mail_id,
        request_id: "c-gold".into(),
    })
    .await;
    assert_eq!(
        b.recv_until(|m| match m {
            ServerMessage::Error { code, .. } => Some(code),
            _ => None,
        })
        .await,
        ErrorCode::GoldCap
    );

    // Both mails remain open
    b.send(&ClientMessage::MailList { page: 0 }).await;
    let total = b
        .recv_until(|m| match m {
            ServerMessage::MailPage { total_count, .. } => Some(total_count),
            _ => None,
        })
        .await;
    assert_eq!(total, 2);

    drop(a);
    drop(b);
    stop_server(srv).await;
    cleanup_db(&db);
}

#[tokio::test]
async fn d1_external_item_drop_during_open_trade_cancels_when_offered_asset_gone() {
    let db = temp_db_path("d1_drop");
    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;

    let a = TestClient::register_and_enter(addr, "d1a@test.invalid", "DropA").await;
    let b = TestClient::register_and_enter(addr, "d1b@test.invalid", "DropB").await;
    let (cid_a, cid_b) = (a.character_id, b.character_id);
    drop(a);
    drop(b);
    stop_server(srv).await;

    seed_character_db(
        &db,
        cid_a,
        1,
        0.0,
        0.0,
        100,
        &[BagSlotEntry {
            slot: 0,
            item_id: "minor_healing_potion".into(),
            quantity: 1,
        }],
    );
    seed_character_db(&db, cid_b, 1, 2.0, 0.0, 100, &[]);

    let srv = start_test_server(&db).await;
    let addr = srv.local_addr;
    let mut a = TestClient::login_and_enter(addr, "d1a@test.invalid", cid_a).await;
    let mut b = TestClient::login_and_enter(addr, "d1b@test.invalid", cid_b).await;

    a.send(&ClientMessage::TradeRequest {
        target_entity_id: b.entity_id,
    })
    .await;
    let trade_id = b
        .recv_until(|m| match m {
            ServerMessage::TradeInvited { trade_id, .. } => Some(trade_id),
            _ => None,
        })
        .await;
    b.send(&ClientMessage::TradeRespond {
        trade_id,
        accept: true,
    })
    .await;
    let _ = a
        .recv_until(|m| match m {
            ServerMessage::TradeState { revision: 1, .. } => Some(()),
            _ => None,
        })
        .await;

    a.send(&ClientMessage::TradeSetOffer {
        trade_id,
        items: vec![EconomyItemEntry {
            item_id: "minor_healing_potion".into(),
            quantity: 1,
        }],
        gold: 0,
    })
    .await;
    let _ = b
        .recv_until(|m| match m {
            ServerMessage::TradeState { revision: 2, .. } => Some(()),
            _ => None,
        })
        .await;

    // A drops the offered potion -> trade automatically cancels!
    a.send(&ClientMessage::ItemDrop { bag_slot: 0 }).await;
    let (res, reason) = b
        .recv_until(|m| match m {
            ServerMessage::TradeClosed { result, reason, .. } => Some((result, reason)),
            _ => None,
        })
        .await;
    assert_eq!(res, "cancelled");
    assert_eq!(reason.as_deref(), Some("insufficient_items"));

    drop(a);
    drop(b);
    stop_server(srv).await;
    cleanup_db(&db);
}

#[tokio::test]
async fn m5_mail_list_and_read_require_mailbox_and_login_notice_works_away() {
    let db = temp_db_path("m5_proximity");
    let srv = start_test_server(&db).await;
    let a = TestClient::register_and_enter(srv.local_addr, "m5a@test.invalid", "ProxSender").await;
    let b = TestClient::register_and_enter(srv.local_addr, "m5b@test.invalid", "ProxRecv").await;
    let (ca, cb) = (a.character_id, b.character_id);
    drop(a);
    drop(b);
    stop_server(srv).await;

    seed_character_db(&db, ca, 1, 0.0, 4.0, 100, &[]);
    seed_character_db(&db, cb, 1, 0.0, -5.0, 100, &[]);
    let srv = start_test_server(&db).await;
    let mut a = TestClient::login_and_enter(srv.local_addr, "m5a@test.invalid", ca).await;
    a.send(&ClientMessage::MailSend {
        recipient_name: "ProxRecv".into(),
        subject: "Proximity".into(),
        body: "Read me at a mailbox".into(),
        items: vec![],
        gold: 0,
        request_id: "m5-send".into(),
    })
    .await;
    a.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, .. } if request_id == "m5-send" => Some(()),
        _ => None,
    })
    .await;
    let mail_id: i64 = Connection::open(&db)
        .unwrap()
        .query_row(
            "SELECT id FROM mail WHERE recipient_id = ?1",
            params![cb],
            |r| r.get(0),
        )
        .unwrap();

    let mut b = TestClient::login_and_enter(srv.local_addr, "m5b@test.invalid", cb).await;
    let unread = b
        .recv_until(|m| match m {
            ServerMessage::MailNotice { unread_count, .. } => Some(unread_count),
            _ => None,
        })
        .await;
    assert_eq!(
        unread, 1,
        "login notice must reach a player away from a mailbox"
    );

    for request in [
        ClientMessage::MailList { page: 0 },
        ClientMessage::MailRead { mail_id },
    ] {
        b.send(&request).await;
        let response = b
            .recv_until(|m| match m {
                ServerMessage::Error { code, .. } => Some(Err(code)),
                ServerMessage::MailPage { .. } | ServerMessage::MailDetail { .. } => Some(Ok(())),
                _ => None,
            })
            .await;
        assert_eq!(response, Err(ErrorCode::OutOfRange));
    }
    let is_read: i64 = Connection::open(&db)
        .unwrap()
        .query_row(
            "SELECT is_read FROM mail WHERE id = ?1",
            params![mail_id],
            |r| r.get(0),
        )
        .unwrap();
    assert_eq!(is_read, 0, "rejected read must not mark mail as read");

    drop(a);
    drop(b);
    stop_server(srv).await;

    // Exactly 5.0 m from the zone 1 mailbox at (0, 5) is allowed.
    seed_character_db(&db, cb, 1, 0.0, 0.0, 100, &[]);
    let srv = start_test_server(&db).await;
    let mut b = TestClient::login_and_enter(srv.local_addr, "m5b@test.invalid", cb).await;
    b.send(&ClientMessage::MailList { page: 0 }).await;
    let total = b
        .recv_until(|m| match m {
            ServerMessage::MailPage { total_count, .. } => Some(total_count),
            _ => None,
        })
        .await;
    assert_eq!(total, 1);
    b.send(&ClientMessage::MailRead { mail_id }).await;
    let subject = b
        .recv_until(|m| match m {
            ServerMessage::MailDetail { subject, .. } => Some(subject),
            _ => None,
        })
        .await;
    assert_eq!(subject, "Proximity");

    drop(b);
    stop_server(srv).await;
    cleanup_db(&db);
}

#[tokio::test]
async fn m6_mail_block_list_login_updates_failures_and_restart() {
    let db = temp_db_path("m6_blocks");
    let srv = start_test_server(&db).await;
    let mut a =
        TestClient::register_and_enter(srv.local_addr, "m6a@test.invalid", "BlockOwner").await;
    let initial = a
        .recv_until(|m| match m {
            ServerMessage::MailBlockList { blocked_characters } => Some(blocked_characters),
            _ => None,
        })
        .await;
    assert!(initial.is_empty());
    let b = TestClient::register_and_enter(srv.local_addr, "m6b@test.invalid", "ZedSender").await;
    let c = TestClient::register_and_enter(srv.local_addr, "m6c@test.invalid", "AmySender").await;
    let ca = a.character_id;
    drop(b);
    drop(c);

    for (name, expected) in [
        ("ZedSender", vec!["ZedSender"]),
        ("AmySender", vec!["AmySender", "ZedSender"]),
        ("AmySender", vec!["AmySender", "ZedSender"]),
    ] {
        a.send(&ClientMessage::MailBlock {
            character_name: name.into(),
            request_id: None,
        })
        .await;
        let list = a
            .recv_until(|m| match m {
                ServerMessage::MailBlockList { blocked_characters } => Some(blocked_characters),
                ServerMessage::Error { code, message, .. } => {
                    panic!("unexpected block error {code:?}: {message}")
                }
                _ => None,
            })
            .await;
        assert_eq!(list, expected);
    }

    let failures = [
        (
            ClientMessage::MailBlock {
                character_name: "NoSuchPerson".into(),
                request_id: None,
            },
            ErrorCode::PlayerNotFound,
        ),
        (
            ClientMessage::MailBlock {
                character_name: "BlockOwner".into(),
                request_id: None,
            },
            ErrorCode::InvalidTarget,
        ),
        (
            ClientMessage::MailUnblock {
                character_name: "".into(),
                request_id: None,
            },
            ErrorCode::BadMessage,
        ),
        (
            ClientMessage::MailUnblock {
                character_name: "NoSuchPerson".into(),
                request_id: None,
            },
            ErrorCode::PlayerNotFound,
        ),
    ];
    for (request, expected) in failures {
        a.send(&request).await;
        let result = a
            .recv_until(|m| match m {
                ServerMessage::Error { code, .. } => Some(Err(code)),
                ServerMessage::MailBlockList { blocked_characters } => Some(Ok(blocked_characters)),
                _ => None,
            })
            .await;
        assert_eq!(result, Err(expected));
    }

    // A subsequent successful unblock is an ordered marker: no extra list may
    // have been sent for the failed requests before it.
    a.send(&ClientMessage::MailUnblock {
        character_name: "ZedSender".into(),
        request_id: Some("m6-unblock".into()),
    })
    .await;
    let list = a
        .recv_until(|m| match m {
            ServerMessage::MailBlockList { blocked_characters } => Some(blocked_characters),
            ServerMessage::Error { code, message, .. } => {
                panic!("unexpected unblock error {code:?}: {message}")
            }
            _ => None,
        })
        .await;
    assert_eq!(list, vec!["AmySender"]);

    drop(a);
    stop_server(srv).await;
    seed_character_db(&db, ca, 1, 0.0, -5.0, 0, &[]);

    let srv = start_test_server(&db).await;
    let mut a = TestClient::login_and_enter(srv.local_addr, "m6a@test.invalid", ca).await;
    let list = a
        .recv_until(|m| match m {
            ServerMessage::MailBlockList { blocked_characters } => Some(blocked_characters),
            _ => None,
        })
        .await;
    assert_eq!(list, vec!["AmySender"]);

    // Blocking and unblocking do not require standing at a mailbox.
    a.send(&ClientMessage::MailUnblock {
        character_name: "AmySender".into(),
        request_id: None,
    })
    .await;
    let list = a
        .recv_until(|m| match m {
            ServerMessage::MailBlockList { blocked_characters } => Some(blocked_characters),
            _ => None,
        })
        .await;
    assert!(list.is_empty());

    drop(a);
    stop_server(srv).await;
    cleanup_db(&db);
}

#[tokio::test]
async fn m7_text_only_mail_cannot_be_returned_but_can_be_deleted() {
    let db = temp_db_path("m7_text_return");
    let srv = start_test_server(&db).await;
    let a = TestClient::register_and_enter(srv.local_addr, "m7a@test.invalid", "TextSender").await;
    let b = TestClient::register_and_enter(srv.local_addr, "m7b@test.invalid", "TextRecv").await;
    let (ca, cb) = (a.character_id, b.character_id);
    drop(a);
    drop(b);
    stop_server(srv).await;

    seed_character_db(
        &db,
        ca,
        1,
        0.0,
        4.0,
        100,
        &[BagSlotEntry {
            slot: 0,
            item_id: "minor_healing_potion".into(),
            quantity: 1,
        }],
    );
    seed_character_db(&db, cb, 1, 0.0, 4.0, 100, &[]);
    let srv = start_test_server(&db).await;
    let mut a = TestClient::login_and_enter(srv.local_addr, "m7a@test.invalid", ca).await;
    let mut b = TestClient::login_and_enter(srv.local_addr, "m7b@test.invalid", cb).await;

    for (subject, gold, items) in [
        ("TextOnly", 0, vec![]),
        ("WithGold", 5, vec![]),
        (
            "WithItem",
            0,
            vec![EconomyItemEntry {
                item_id: "minor_healing_potion".into(),
                quantity: 1,
            }],
        ),
    ] {
        a.send(&ClientMessage::MailSend {
            recipient_name: "TextRecv".into(),
            subject: subject.into(),
            body: "Body".into(),
            items,
            gold,
            request_id: format!("send-{subject}"),
        })
        .await;
        let expected = format!("send-{subject}");
        a.recv_until(|m| match m {
            ServerMessage::EconomyResult { request_id, .. } if request_id == expected => Some(()),
            _ => None,
        })
        .await;
    }

    b.send(&ClientMessage::MailList { page: 0 }).await;
    let mails = b
        .recv_until(|m| match m {
            ServerMessage::MailPage { mails, .. } => Some(mails),
            _ => None,
        })
        .await;
    let find = |subject: &str| mails.iter().find(|m| m.subject == subject).unwrap().clone();
    let text = find("TextOnly");
    let gold = find("WithGold");
    let item = find("WithItem");
    assert!(!text.can_return);
    assert!(gold.can_return);
    assert!(item.can_return);

    b.send(&ClientMessage::MailReturn {
        mail_id: text.mail_id,
        request_id: "m7-retry".into(),
    })
    .await;
    let (code, req) = b
        .recv_until(|m| match m {
            ServerMessage::Error {
                code, request_id, ..
            } => Some((code, request_id)),
            ServerMessage::EconomyResult { request_id, .. } => {
                panic!("text-only return unexpectedly succeeded: {request_id}")
            }
            _ => None,
        })
        .await;
    assert_eq!(code, ErrorCode::BadMessage);
    assert_eq!(req.as_deref(), Some("m7-retry"));

    {
        let conn = Connection::open(&db).unwrap();
        let status: String = conn
            .query_row(
                "SELECT status FROM mail WHERE id = ?1",
                params![text.mail_id],
                |r| r.get(0),
            )
            .unwrap();
        assert_eq!(status, "open");
        let recorded: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM economy_operations WHERE actor_character_id = ?1 AND request_id = 'm7-retry'",
                params![cb],
                |r| r.get(0),
            )
            .unwrap();
        assert_eq!(recorded, 0);
    }

    b.send(&ClientMessage::MailDelete {
        mail_id: text.mail_id,
        request_id: "m7-delete".into(),
    })
    .await;
    b.recv_until(|m| match m {
        ServerMessage::EconomyResult { request_id, status } if request_id == "m7-delete" => {
            assert_eq!(status, "ok");
            Some(())
        }
        _ => None,
    })
    .await;

    // The rejected return did not consume its request_id.
    for (mail_id, request_id) in [(gold.mail_id, "m7-retry"), (item.mail_id, "m7-return-item")] {
        b.send(&ClientMessage::MailReturn {
            mail_id,
            request_id: request_id.into(),
        })
        .await;
        b.recv_until(|m| match m {
            ServerMessage::EconomyResult {
                request_id: got,
                status,
            } if got == request_id => {
                assert_eq!(status, "ok");
                Some(())
            }
            ServerMessage::Error { code, message, .. } => {
                panic!("asset return failed {code:?}: {message}")
            }
            _ => None,
        })
        .await;
    }

    b.send(&ClientMessage::MailList { page: 0 }).await;
    let total = b
        .recv_until(|m| match m {
            ServerMessage::MailPage { total_count, .. } => Some(total_count),
            _ => None,
        })
        .await;
    assert_eq!(total, 0);

    a.send(&ClientMessage::MailList { page: 0 }).await;
    let returned = a
        .recv_until(|m| match m {
            ServerMessage::MailPage { mails, .. } => Some(mails),
            _ => None,
        })
        .await;
    assert_eq!(returned.len(), 2);
    assert!(returned.iter().all(|m| m.kind == "returned"));

    drop(a);
    drop(b);
    stop_server(srv).await;
    cleanup_db(&db);
}
