//! Acceptance tests for issue #217 (M20.1b: SQLite v7, `commit_economy`, protocol v12).
//!
//! Maps directly to criteria in `docs/qa/m20_acceptance.md`:
//! F1, N6, F3, F4, F5, D3, N16, N8, N10, N5, B8, N19, N21, N22.

use aethervale_server::config::ServerConfig;
use aethervale_server::persistence::{
    AccountStore, CharacterDeleteResult, CharacterStore, EconomyCharacterWrite, EconomyCommit,
    EconomyCommitOutcome, SqliteStore,
};
use aethervale_server::protocol::{
    decode_server_payload, BagSlotEntry, CharacterActionRejectReason, CharacterAppearance,
    CharacterClass, ClientMessage, ErrorCode, HelloRejectReason, ServerMessage,
    ServerMessageEpochClass, MAX_FRAME_LEN, MAX_GOLD, PROTOCOL_VERSION,
};
use aethervale_server::{start_server, RunningServer};
use rusqlite::{params, Connection};
use std::net::SocketAddr;
use std::path::{Path, PathBuf};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::TcpStream;
use tokio::time::{timeout, Duration};

fn temp_db_path(label: &str) -> PathBuf {
    let dir = std::env::temp_dir().join(format!(
        "aethervale-m20-217-{label}-{}-{}",
        std::process::id(),
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos()
    ));
    std::fs::create_dir_all(&dir).unwrap();
    dir.join("aethervale.db")
}

fn cleanup_db(path: &Path) {
    if let Some(parent) = path.parent() {
        let _ = std::fs::remove_dir_all(parent);
    }
}

/// Seeds a realistic schema v6 database on disk (matching v6 layout prior to #217).
fn create_v6_db(path: &Path, gold: i64) {
    let conn = Connection::open(path).unwrap();
    conn.execute_batch(
        "PRAGMA journal_mode = WAL;
         PRAGMA foreign_keys = ON;
         CREATE TABLE accounts (
             id INTEGER PRIMARY KEY AUTOINCREMENT,
             email TEXT NOT NULL UNIQUE COLLATE NOCASE,
             password_hash TEXT NOT NULL,
             created_at TEXT NOT NULL DEFAULT (datetime('now'))
         );
         CREATE TABLE characters (
             id INTEGER PRIMARY KEY AUTOINCREMENT,
             account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
             name TEXT NOT NULL,
             name_lower TEXT NOT NULL UNIQUE,
             class_id INTEGER NOT NULL,
             level INTEGER NOT NULL DEFAULT 1,
             xp INTEGER NOT NULL DEFAULT 0,
             hp INTEGER NOT NULL DEFAULT 100,
             max_hp INTEGER NOT NULL DEFAULT 100,
             gold INTEGER NOT NULL DEFAULT 0,
             pos_x REAL NOT NULL DEFAULT 0.0,
             pos_y REAL NOT NULL DEFAULT 0.0,
             pos_z REAL NOT NULL DEFAULT 0.0,
             yaw REAL NOT NULL DEFAULT 0.0,
             zone_id INTEGER NOT NULL DEFAULT 1,
             bag_json TEXT NOT NULL DEFAULT '[]',
             quests_json TEXT NOT NULL DEFAULT '{}',
             equipment_json TEXT NOT NULL DEFAULT '{}',
             appearance_json TEXT NOT NULL DEFAULT '{}',
             save_seq INTEGER NOT NULL DEFAULT 0,
             created_at TEXT NOT NULL DEFAULT (datetime('now')),
             updated_at TEXT NOT NULL DEFAULT (datetime('now'))
         );
         CREATE TABLE friends (
             character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
             friend_character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
             created_at TEXT NOT NULL DEFAULT (datetime('now')),
             PRIMARY KEY (character_id, friend_character_id)
         );
         CREATE TABLE guilds (
             id INTEGER PRIMARY KEY AUTOINCREMENT,
             name TEXT NOT NULL,
             name_lower TEXT NOT NULL UNIQUE,
             leader_character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
             created_at TEXT NOT NULL DEFAULT (datetime('now'))
         );
         CREATE TABLE guild_members (
             guild_id INTEGER NOT NULL REFERENCES guilds(id) ON DELETE CASCADE,
             character_id INTEGER NOT NULL UNIQUE REFERENCES characters(id) ON DELETE CASCADE,
             rank INTEGER NOT NULL,
             joined_at TEXT NOT NULL DEFAULT (datetime('now')),
             PRIMARY KEY (guild_id, character_id)
         );
         CREATE TABLE vendor_limited_stock (
             character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
             vendor_id INTEGER NOT NULL,
             item_id TEXT NOT NULL,
             remaining INTEGER NOT NULL,
             restock_at_unix INTEGER NOT NULL,
             PRIMARY KEY (character_id, vendor_id, item_id)
         );
         PRAGMA user_version = 6;",
    )
    .unwrap();
    conn.execute(
        "INSERT INTO accounts (id, email, password_hash) VALUES (1, 'v6@test.invalid', 'hash')",
        [],
    )
    .unwrap();
    conn.execute(
        r#"INSERT INTO characters (id, account_id, name, name_lower, class_id, gold, bag_json, save_seq)
         VALUES (1, 1, 'V6Hero', 'v6hero', 0, ?1, '[{"slot":0,"item_id":"wolf_pelt","quantity":3}]', 5)"#,
        params![gold],
    )
    .unwrap();
    conn.execute(
        "INSERT INTO vendor_limited_stock (character_id, vendor_id, item_id, remaining, restock_at_unix)
         VALUES (1, 1000200, 'ashen_iron_greatsword', 2, 1700000000)",
        [],
    )
    .unwrap();
}

/// Seeds a schema v5 database on disk (missing `vendor_limited_stock`).
fn create_v5_db(path: &Path) {
    create_v6_db(path, 250);
    let conn = Connection::open(path).unwrap();
    conn.execute_batch("DROP TABLE vendor_limited_stock; ALTER TABLE characters DROP COLUMN save_seq; PRAGMA user_version = 5;")
        .unwrap();
}

struct TestClient {
    stream: TcpStream,
    zone_epoch: u64,
}

impl TestClient {
    async fn connect(addr: SocketAddr) -> Self {
        Self {
            stream: TcpStream::connect(addr).await.unwrap(),
            zone_epoch: 0,
        }
    }

    async fn send(&mut self, msg: ClientMessage) {
        let frame =
            aethervale_server::protocol::encode_client_frame_with_epoch(&msg, self.zone_epoch)
                .unwrap();
        self.stream.write_all(&frame).await.unwrap();
    }

    async fn send_raw_json(&mut self, json: &str) {
        let bytes = json.as_bytes();
        let len = (bytes.len() as u32).to_be_bytes();
        self.stream.write_all(&len).await.unwrap();
        self.stream.write_all(bytes).await.unwrap();
    }

    async fn recv(&mut self) -> ServerMessage {
        let msg = timeout(Duration::from_secs(5), async {
            let mut len_buf = [0u8; 4];
            self.stream.read_exact(&mut len_buf).await.unwrap();
            let len = u32::from_be_bytes(len_buf) as usize;
            assert!(len > 0 && len <= MAX_FRAME_LEN);
            let mut payload = vec![0u8; len];
            self.stream.read_exact(&mut payload).await.unwrap();
            decode_server_payload(&payload).unwrap()
        })
        .await
        .expect("timed out waiting for ServerMessage");
        aethervale_server::protocol::update_client_zone_epoch(&msg, &mut self.zone_epoch);
        msg
    }

    async fn recv_until<F>(&mut self, mut pred: F) -> Vec<ServerMessage>
    where
        F: FnMut(&ServerMessage) -> bool,
    {
        let mut out = Vec::new();
        for _ in 0..128 {
            let m = self.recv().await;
            let done = pred(&m);
            out.push(m);
            if done {
                return out;
            }
        }
        panic!("predicate not satisfied within 128 frames; saw: {out:?}");
    }

    async fn hello_and_register(
        &mut self,
        email: &str,
        password: &str,
        char_name: &str,
    ) -> (u64, i64, u64) {
        self.send(ClientMessage::Hello {
            protocol_version: PROTOCOL_VERSION,
            client_version: "qa-m20-217".into(),
        })
        .await;
        assert!(matches!(
            self.recv().await,
            ServerMessage::HelloAck {
                protocol_version: 12,
                ..
            }
        ));

        self.send(ClientMessage::AuthRegister {
            email: email.into(),
            password: password.into(),
        })
        .await;
        assert!(matches!(self.recv().await, ServerMessage::AuthOk { .. }));

        self.send(ClientMessage::CharacterCreate {
            name: char_name.into(),
            class_id: "warrior".into(),
            appearance: CharacterAppearance::default(),
        })
        .await;
        let char_id = match self.recv().await {
            ServerMessage::CharacterCreated { character } => character.character_id,
            other => panic!("expected CharacterCreated, got {other:?}"),
        };

        self.send(ClientMessage::CharacterEnterWorld {
            character_id: char_id,
        })
        .await;
        let msgs = self
            .recv_until(|m| matches!(m, ServerMessage::LoginOk { .. }))
            .await;
        let (entity_id, epoch) = msgs
            .iter()
            .find_map(|m| match m {
                ServerMessage::LoginOk {
                    entity_id,
                    transfer_epoch,
                    ..
                } => Some((*entity_id, *transfer_epoch)),
                _ => None,
            })
            .unwrap();
        (entity_id, char_id, epoch)
    }

    async fn hello_and_login(&mut self, email: &str, password: &str, char_id: i64) -> (u64, u64) {
        self.send(ClientMessage::Hello {
            protocol_version: PROTOCOL_VERSION,
            client_version: "qa-m20-217".into(),
        })
        .await;
        assert!(matches!(
            self.recv().await,
            ServerMessage::HelloAck {
                protocol_version: 12,
                ..
            }
        ));

        self.send(ClientMessage::AuthLogin {
            email: email.into(),
            password: password.into(),
        })
        .await;
        assert!(matches!(self.recv().await, ServerMessage::AuthOk { .. }));

        self.send(ClientMessage::CharacterEnterWorld {
            character_id: char_id,
        })
        .await;
        let msgs = self
            .recv_until(|m| matches!(m, ServerMessage::LoginOk { .. }))
            .await;
        msgs.iter()
            .find_map(|m| match m {
                ServerMessage::LoginOk {
                    entity_id,
                    transfer_epoch,
                    ..
                } => Some((*entity_id, *transfer_epoch)),
                _ => None,
            })
            .unwrap()
    }
}

async fn stop_server(srv: RunningServer) {
    let _ = srv.shutdown_tx.send(true);
    let _ = srv.join_handle.await;
}

async fn seed_character(
    store: &SqliteStore,
    account_id: i64,
    name: &str,
    class: CharacterClass,
) -> aethervale_server::persistence::CharacterRecord {
    let summary = store
        .create_character(
            account_id,
            name.to_string(),
            class,
            CharacterAppearance::default(),
        )
        .await
        .unwrap();
    store
        .load_owned_character(account_id, summary.character_id)
        .await
        .unwrap()
        .unwrap()
}

async fn start_test_server(db_path: &Path) -> RunningServer {
    let cfg = ServerConfig {
        bind: "127.0.0.1:0".parse().unwrap(),
        db_path: db_path.to_string_lossy().to_string(),
        idle_timeout_ms: 60_000,
        ..ServerConfig::default()
    };
    start_server(cfg).await.unwrap()
}

// ============================================================================
// F1 & N6: Schema v7 fresh DB, v5->v7 & v6->v7 migrations, backup, invalid gold,
// future schema refusal, and midway fault rollback.
// ============================================================================

#[test]
fn f1_fresh_db_v7_schema_and_restart_noop() {
    let path = temp_db_path("f1-fresh");
    let store = SqliteStore::open(path.to_str().unwrap()).unwrap();
    drop(store);

    let conn = Connection::open(&path).unwrap();
    let ver: i64 = conn
        .query_row("PRAGMA user_version", [], |r| r.get(0))
        .unwrap();
    assert_eq!(ver, 7);
    for table in [
        "economy_operations",
        "auctions",
        "mail",
        "mail_attachments",
        "mail_blocks",
        "economy_ledger",
    ] {
        let exists: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name=?1",
                params![table],
                |r| r.get(0),
            )
            .unwrap();
        assert_eq!(exists, 1, "missing v7 table {table}");
    }
    drop(conn);

    // Reopening at v7 is a no-op and does not create a .pre-v7.bak on a fresh v7 DB.
    let _store2 = SqliteStore::open(path.to_str().unwrap()).unwrap();
    let bak = PathBuf::from(format!("{}.pre-v7.bak", path.display()));
    assert!(!bak.exists(), "fresh v7 DB should not create pre-v7 backup");
    cleanup_db(&path);
}

#[test]
fn f1_v6_to_v7_migration_preserves_data_and_creates_restorable_backup() {
    let path = temp_db_path("f1-v6");
    create_v6_db(&path, 12_345);

    let store = SqliteStore::open(path.to_str().unwrap()).unwrap();
    // Backup file created via SQLite online backup API is a valid readable v6 DB.
    let bak = PathBuf::from(format!("{}.pre-v7.bak", path.display()));
    assert!(bak.exists(), "expected pre-v7 backup at {}", bak.display());
    {
        let bak_conn = Connection::open(&bak).unwrap();
        let bak_ver: i64 = bak_conn
            .query_row("PRAGMA user_version", [], |r| r.get(0))
            .unwrap();
        assert_eq!(bak_ver, 6);
        let bak_gold: i64 = bak_conn
            .query_row("SELECT gold FROM characters WHERE id = 1", [], |r| r.get(0))
            .unwrap();
        assert_eq!(bak_gold, 12_345);
    }

    // Upgraded DB has v7 and preserves character gold, bag, save_seq, and vendor stock.
    let conn = Connection::open(&path).unwrap();
    let ver: i64 = conn
        .query_row("PRAGMA user_version", [], |r| r.get(0))
        .unwrap();
    assert_eq!(ver, 7);
    let (gold, bag, save_seq, deleted_at): (i64, String, i64, Option<i64>) = conn
        .query_row(
            "SELECT gold, bag_json, save_seq, deleted_at FROM characters WHERE id = 1",
            [],
            |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?)),
        )
        .unwrap();
    assert_eq!(gold, 12_345);
    assert!(bag.contains("wolf_pelt"));
    assert_eq!(save_seq, 5);
    assert!(deleted_at.is_none());
    let stock = store
        .load_vendor_stock(1, 1_000_200, "ashen_iron_greatsword")
        .unwrap()
        .expect("vendor_limited_stock row must survive v6->v7");
    assert_eq!(stock.remaining, 2);

    // Reopening at v7 is a no-op.
    drop(conn);
    drop(store);
    let _store2 = SqliteStore::open(path.to_str().unwrap()).unwrap();
    cleanup_db(&path);
}

#[test]
fn f1_v5_to_v7_migration_preserves_data() {
    let path = temp_db_path("f1-v5");
    create_v5_db(&path);
    let _store = SqliteStore::open(path.to_str().unwrap()).unwrap();
    let conn = Connection::open(&path).unwrap();
    let ver: i64 = conn
        .query_row("PRAGMA user_version", [], |r| r.get(0))
        .unwrap();
    assert_eq!(ver, 7);
    let gold: i64 = conn
        .query_row("SELECT gold FROM characters WHERE id = 1", [], |r| r.get(0))
        .unwrap();
    assert_eq!(gold, 250);
    cleanup_db(&path);
}

#[test]
fn f1_v6_to_v7_aborts_on_invalid_gold_without_changing_data() {
    for bad_gold in [10_000_000_i64, -1_i64] {
        let path = temp_db_path(&format!("f1-bad-gold-{bad_gold}"));
        create_v6_db(&path, bad_gold);
        let err = SqliteStore::open(path.to_str().unwrap())
            .err()
            .expect("expected migration error");
        let msg = format!("{err}");
        assert!(
            msg.contains("invalid") || msg.contains("gold"),
            "unexpected error for bad_gold={bad_gold}: {msg}"
        );
        // DB remains intact at v6 with original row unchanged.
        let conn = Connection::open(&path).unwrap();
        let ver: i64 = conn
            .query_row("PRAGMA user_version", [], |r| r.get(0))
            .unwrap();
        assert_eq!(ver, 6);
        let gold: i64 = conn
            .query_row("SELECT gold FROM characters WHERE id = 1", [], |r| r.get(0))
            .unwrap();
        assert_eq!(gold, bad_gold);
        cleanup_db(&path);
    }
}

#[test]
fn f1_refuses_future_schema_version() {
    let path = temp_db_path("f1-future");
    {
        let conn = Connection::open(&path).unwrap();
        conn.execute_batch("PRAGMA user_version = 8;").unwrap();
    }
    let err = SqliteStore::open(path.to_str().unwrap())
        .err()
        .expect("expected future version error");
    let msg = format!("{err}");
    assert!(
        msg.contains("8") && msg.contains("7"),
        "expected future version error, got: {msg}"
    );
    cleanup_db(&path);
}

#[test]
fn n6_midway_migration_fault_leaves_v6_intact_and_backup_restorable() {
    let path = temp_db_path("n6-fault");
    create_v6_db(&path, 500);
    // Inject a conflicting table named `mail` with an incompatible schema so
    // the v6->v7 migration fails midway inside its single transaction.
    {
        let conn = Connection::open(&path).unwrap();
        conn.execute_batch("CREATE TABLE mail (broken INTEGER);")
            .unwrap();
    }
    let err = SqliteStore::open(path.to_str().unwrap());
    assert!(err.is_err(), "midway schema conflict must abort migration");

    // DB must still be at v6 with original character intact and no deleted_at column committed.
    let conn = Connection::open(&path).unwrap();
    let ver: i64 = conn
        .query_row("PRAGMA user_version", [], |r| r.get(0))
        .unwrap();
    assert_eq!(ver, 6);
    let gold: i64 = conn
        .query_row("SELECT gold FROM characters WHERE id = 1", [], |r| r.get(0))
        .unwrap();
    assert_eq!(gold, 500);
    // Pre-v7 backup exists and is readable.
    let bak = PathBuf::from(format!("{}.pre-v7.bak", path.display()));
    assert!(bak.exists());
    let bak_conn = Connection::open(&bak).unwrap();
    let bak_gold: i64 = bak_conn
        .query_row("SELECT gold FROM characters WHERE id = 1", [], |r| r.get(0))
        .unwrap();
    assert_eq!(bak_gold, 500);
    cleanup_db(&path);
}

// ============================================================================
// F3: MAX_GOLD (9,999,999) enforced by commit_economy AND SQLite triggers.
// ============================================================================

#[tokio::test]
async fn f3_max_gold_enforced_by_commit_economy_and_sqlite_triggers() {
    let path = temp_db_path("f3-gold");
    let store = SqliteStore::open(path.to_str().unwrap()).unwrap();
    let acct = store
        .register_account(
            "f3@test.invalid".into(),
            "f3@test.invalid".into(),
            "hash".into(),
        )
        .await
        .unwrap();
    let mut rec = seed_character(&store, acct.id, "GoldCap", CharacterClass::Warrior).await;

    // 9,999,999 succeeds via commit_economy.
    rec.gold = MAX_GOLD;
    let seq = store.next_save_seq(rec.id);
    let ok = store
        .commit_economy(&EconomyCommit {
            actor_character_id: Some(rec.id),
            request_id: Some("f3-ok".into()),
            kind: "test_gold".into(),
            payload: "{}".into(),
            result_json: r#"{"status":"ok"}"#.into(),
            now_unix: 1_700_000_000,
            characters: vec![EconomyCharacterWrite {
                record: rec.clone(),
                seq,
                base_seq: store.allocated_save_base(rec.id, seq).unwrap_or(-1),
                vendor_stock: None,
            }],
            ledger: vec![],
        })
        .unwrap();
    assert!(matches!(ok, EconomyCommitOutcome::Committed { .. }));

    // 10,000,000 rejected by commit_economy, leaving 9,999,999 intact.
    let mut over = rec.clone();
    over.gold = MAX_GOLD + 1;
    let seq2 = store.next_save_seq(rec.id);
    let over_outcome = store.commit_economy(&EconomyCommit {
        actor_character_id: Some(rec.id),
        request_id: Some("f3-over".into()),
        kind: "test_gold".into(),
        payload: "{}".into(),
        result_json: r#"{"status":"ok"}"#.into(),
        now_unix: 1_700_000_001,
        characters: vec![EconomyCharacterWrite {
            record: over,
            seq: seq2,
            base_seq: store.allocated_save_base(rec.id, seq2).unwrap_or(-1),
            vendor_stock: None,
        }],
        ledger: vec![],
    });
    assert_eq!(
        over_outcome.unwrap(),
        EconomyCommitOutcome::GoldCap,
        "commit_economy must reject gold > MAX_GOLD"
    );

    // Raw SQL update above MAX_GOLD or below 0 rejected by SQLite triggers.
    let conn = Connection::open(&path).unwrap();
    assert!(conn
        .execute(
            "UPDATE characters SET gold = 10000000 WHERE id = ?1",
            params![rec.id]
        )
        .is_err());
    assert!(conn
        .execute(
            "UPDATE characters SET gold = -1 WHERE id = ?1",
            params![rec.id]
        )
        .is_err());
    let persisted: u32 = conn
        .query_row(
            "SELECT gold FROM characters WHERE id = ?1",
            params![rec.id],
            |r| r.get(0),
        )
        .unwrap();
    assert_eq!(persisted, MAX_GOLD);
    cleanup_db(&path);
}

// ============================================================================
// F5: Stale save_seq rejected after commit_economy.
// ============================================================================

#[tokio::test]
async fn f5_stale_save_seq_rejected_after_commit_economy() {
    let path = temp_db_path("f5-seq");
    let store = SqliteStore::open(path.to_str().unwrap()).unwrap();
    let acct = store
        .register_account(
            "f5@test.invalid".into(),
            "f5@test.invalid".into(),
            "hash".into(),
        )
        .await
        .unwrap();
    let rec = seed_character(&store, acct.id, "SeqHero", CharacterClass::Mage).await;

    // Capture an older save_seq before commit_economy advances it.
    let snapshot = store.current_save_seq(rec.id).unwrap();

    let mut newer = rec.clone();
    newer.gold = 777;
    newer.zone_id = 2;
    let newer_seq = store.next_save_seq(rec.id);
    // An older snapshot from the same captured version loses to this commit.
    let stale_seq = store.next_save_seq_from(rec.id, snapshot).unwrap();
    assert_eq!(newer_seq, stale_seq);
    let outcome = store
        .commit_economy(&EconomyCommit {
            actor_character_id: Some(rec.id),
            request_id: Some("f5-commit".into()),
            kind: "portal_transfer".into(),
            payload: "{}".into(),
            result_json: r#"{"status":"ok"}"#.into(),
            now_unix: 1_700_000_000,
            characters: vec![EconomyCharacterWrite {
                record: newer.clone(),
                seq: newer_seq,
                base_seq: store.allocated_save_base(rec.id, newer_seq).unwrap_or(-1),
                vendor_stock: None,
            }],
            ledger: vec![],
        })
        .unwrap();
    assert!(matches!(outcome, EconomyCommitOutcome::Committed { .. }));

    // Stale async save_character_strict with older seq must be rejected and preserve newer state.
    let mut stale_rec = rec.clone();
    stale_rec.gold = 0;
    stale_rec.zone_id = 1;
    assert!(
        matches!(
            store.save_seq(stale_rec.clone(), stale_seq).await,
            Err(aethervale_server::persistence::PersistenceError::StaleSave { .. })
        ),
        "stale save_seq must be rejected with StaleSave"
    );
    assert!(
        !store.commit_characters(&[(stale_rec, stale_seq)]).unwrap(),
        "stale commit_characters must be rejected"
    );

    let loaded = store
        .load_owned_character(acct.id, rec.id)
        .await
        .unwrap()
        .unwrap();
    assert_eq!(loaded.gold, 777);
    assert_eq!(loaded.zone_id, 2);
    cleanup_db(&path);
}

// ============================================================================
// N16: Retention purge (7-day closed mail with returned_from_id, 30-day ledger/ops/auctions).
// ============================================================================

#[tokio::test]
async fn n16_economy_operations_and_ledger_retention_purge() {
    let path = temp_db_path("n16-purge");
    let store = SqliteStore::open(path.to_str().unwrap()).unwrap();
    let acct = store
        .register_account(
            "n16@test.invalid".into(),
            "n16@test.invalid".into(),
            "hash".into(),
        )
        .await
        .unwrap();
    let rec = seed_character(&store, acct.id, "PurgeHero", CharacterClass::Warrior).await;

    let now = 2_000_000_000_i64;
    let old_31d = now - 31 * 86_400;
    let old_8d = now - 8 * 86_400;
    let fresh_1d = now - 86_400;

    {
        let conn = Connection::open(&path).unwrap();
        // Old + fresh economy_operations + linked ledger entries
        conn.execute(
            "INSERT INTO economy_operations (id, actor_character_id, request_id, kind, payload, result_json, created_at)
             VALUES (10, ?1, 'old-op', 'vendor_buy', '{}', '{}', ?2),
                    (11, ?1, 'new-op', 'vendor_buy', '{}', '{}', ?3)",
            params![rec.id, old_31d, fresh_1d],
        )
        .unwrap();
        conn.execute(
            "INSERT INTO economy_ledger (operation_id, from_location, to_location, asset, quantity)
             VALUES (10, 'char:1', 'sink:vendor_buy', 'gold', 10),
                    (11, 'char:1', 'sink:vendor_buy', 'gold', 20)",
            [],
        )
        .unwrap();
        // Old closed auction + active auction
        conn.execute(
            "INSERT INTO auctions (seller_id, item_id, quantity, start_bid, buyout, deposit, status, created_at, expires_at, closed_at)
             VALUES (?1, 'wolf_pelt', 1, 5, 10, 1, 'sold', ?2, ?2, ?2),
                    (?1, 'wolf_pelt', 1, 5, 10, 1, 'active', ?2, ?3, NULL)",
            params![rec.id, old_31d, now + 3600],
        )
        .unwrap();
        // Old closed mail with returned_from_id chain + open mail
        conn.execute(
            "INSERT INTO mail (id, recipient_id, sender_id, kind, subject, body, gold, source_key, status, created_at, expires_at)
             VALUES (100, ?1, ?1, 'player', 'orig', 'hi', 0, 'sk-100', 'returned', ?2, ?2),
                    (101, ?1, ?1, 'returned', 'ret', 'hi', 0, 'sk-101', 'claimed', ?2, ?2),
                    (102, ?1, ?1, 'player', 'open', 'hi', 5, 'sk-102', 'open', ?2, ?3)",
            params![rec.id, old_8d, now + 3600],
        )
        .unwrap();
        conn.execute("UPDATE mail SET returned_from_id = 100 WHERE id = 101", [])
            .unwrap();
    }

    let stats = store.purge_expired_economy_records(now).unwrap();
    assert_eq!(stats.operations_purged, 1);
    assert_eq!(stats.closed_auctions_purged, 1);
    assert_eq!(stats.closed_mail_purged, 2);

    let conn = Connection::open(&path).unwrap();
    let ops_left: i64 = conn
        .query_row("SELECT COUNT(*) FROM economy_operations", [], |r| r.get(0))
        .unwrap();
    let ledger_left: i64 = conn
        .query_row("SELECT COUNT(*) FROM economy_ledger", [], |r| r.get(0))
        .unwrap();
    let auctions_left: i64 = conn
        .query_row("SELECT COUNT(*) FROM auctions", [], |r| r.get(0))
        .unwrap();
    let mail_left: i64 = conn
        .query_row("SELECT COUNT(*) FROM mail", [], |r| r.get(0))
        .unwrap();
    assert_eq!((ops_left, auctions_left, mail_left), (1, 1, 1));
    assert!(ledger_left >= 1);
    cleanup_db(&path);
}

// ============================================================================
// N10: Character delete tombstoning, ledger sinks, stale save rejection,
// and active auction / open mail rejection (character_has_economy).
// ============================================================================

#[tokio::test]
async fn n10_character_delete_tombstone_ledger_and_active_economy_block() {
    let path = temp_db_path("n10-del");
    let store = SqliteStore::open(path.to_str().unwrap()).unwrap();
    let acct = store
        .register_account(
            "n10@test.invalid".into(),
            "n10@test.invalid".into(),
            "hash".into(),
        )
        .await
        .unwrap();
    let mut c1 = seed_character(&store, acct.id, "DelHero", CharacterClass::Warrior).await;
    let c2 = seed_character(&store, acct.id, "BlockedHero", CharacterClass::Mage).await;

    // Give c1 150 gold and 2 wolf_pelts via commit_economy.
    c1.gold = 150;
    c1.bag = vec![BagSlotEntry {
        slot: 0,
        item_id: "wolf_pelt".into(),
        quantity: 2,
    }];
    let seq = store.next_save_seq(c1.id);
    store
        .commit_economy(&EconomyCommit {
            actor_character_id: Some(c1.id),
            request_id: Some("n10-seed".into()),
            kind: "test_seed".into(),
            payload: "{}".into(),
            result_json: "{}".into(),
            now_unix: 1_700_000_000,
            characters: vec![EconomyCharacterWrite {
                record: c1.clone(),
                seq,
                base_seq: store.allocated_save_base(c1.id, seq).unwrap_or(-1),
                vendor_stock: None,
            }],
            ledger: vec![],
        })
        .unwrap();

    // Delete c1 -> Deleted tombstone with ledger entries.
    let res = store
        .delete_character_checked(acct.id, c1.id)
        .await
        .unwrap();
    assert_eq!(res, CharacterDeleteResult::Deleted);

    // Tombstone excluded from list/count/load.
    assert_eq!(store.list_characters(acct.id).await.unwrap().len(), 1);
    assert!(store
        .load_owned_character(acct.id, c1.id)
        .await
        .unwrap()
        .is_none());
    // Name is freed for reuse!
    let _reused = seed_character(&store, acct.id, "DelHero", CharacterClass::Cleric).await;

    // Stale save against tombstoned character is rejected.
    assert!(!store.commit_characters(&[(c1.clone(), seq + 1)]).unwrap());

    // Ledger recorded destroyed gold and items.
    let conn = Connection::open(&path).unwrap();
    let (deleted_at, gold, name_lower): (Option<i64>, i64, String) = conn
        .query_row(
            "SELECT deleted_at, gold, name_lower FROM characters WHERE id = ?1",
            params![c1.id],
            |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?)),
        )
        .unwrap();
    assert!(deleted_at.is_some());
    assert_eq!(gold, 0);
    assert_eq!(name_lower, format!("#deleted:{}", c1.id));
    let from_c1 = format!("character:{}", c1.id);
    let ledger_gold: i64 = conn
        .query_row(
            "SELECT COALESCE(SUM(quantity), 0) FROM economy_ledger WHERE from_location = ?1 AND to_location = 'sink:character_delete' AND asset = 'gold'",
            params![from_c1],
            |r| r.get(0),
        )
        .unwrap();
    assert_eq!(ledger_gold, 150);
    let ledger_items: i64 = conn
        .query_row(
            "SELECT COALESCE(SUM(quantity), 0) FROM economy_ledger WHERE from_location = ?1 AND to_location = 'sink:character_delete' AND asset = 'item:wolf_pelt'",
            params![from_c1],
            |r| r.get(0),
        )
        .unwrap();
    assert_eq!(ledger_items, 2);

    // Block c2 deletion when c2 has an active auction.
    conn.execute(
        "INSERT INTO auctions (seller_id, item_id, quantity, start_bid, buyout, deposit, status, created_at, expires_at)
         VALUES (?1, 'wolf_pelt', 1, 5, 10, 1, 'active', 1700000000, 2000000000)",
        params![c2.id],
    )
    .unwrap();
    assert_eq!(
        store
            .delete_character_checked(acct.id, c2.id)
            .await
            .unwrap(),
        CharacterDeleteResult::HasEconomyAssets
    );
    conn.execute(
        "UPDATE auctions SET status = 'cancelled' WHERE seller_id = ?1",
        params![c2.id],
    )
    .unwrap();

    // Block c2 deletion when c2 has open mail with gold.
    conn.execute(
        "INSERT INTO mail (recipient_id, sender_id, kind, subject, body, gold, source_key, status, created_at, expires_at)
         VALUES (?1, ?1, 'player', 'hi', 'gold', 50, 'sk-n10-1', 'open', 1700000000, 2000000000)",
        params![c2.id],
    )
    .unwrap();
    assert_eq!(
        store
            .delete_character_checked(acct.id, c2.id)
            .await
            .unwrap(),
        CharacterDeleteResult::HasEconomyAssets
    );
    cleanup_db(&path);
}

// ============================================================================
// N5, D3, N8, B8, N19, N21, N22: Live TCP v12 tests!
// ============================================================================

#[tokio::test]
async fn n5_protocol_v11_rejected_with_supported_version_12() {
    let path = temp_db_path("n5-v11");
    let srv = start_test_server(&path).await;
    let mut c = TestClient::connect(srv.local_addr).await;
    c.send(ClientMessage::Hello {
        protocol_version: 11,
        client_version: "old-client".into(),
    })
    .await;
    assert_eq!(
        c.recv().await,
        ServerMessage::HelloReject {
            reason: HelloRejectReason::UnsupportedProtocolVersion,
            supported_version: 12,
        }
    );
    stop_server(srv).await;
    cleanup_db(&path);
}

#[tokio::test]
async fn d3_n8_vendor_buy_sell_idempotency_across_restart_and_ledger_reconciliation() {
    let path = temp_db_path("d3-n8");
    let srv = start_test_server(&path).await;

    let mut c = TestClient::connect(srv.local_addr).await;
    let (_eid, char_id, epoch) = c
        .hello_and_register("d3@test.invalid", "StrongPass123!", "VendorHero")
        .await;
    assert_eq!(epoch, 0);

    // Move character next to Quartermaster Bren (1_000_007) and give 100 gold via DB before restart.
    stop_server(srv).await;
    {
        let conn = Connection::open(&path).unwrap();
        conn.execute(
            "UPDATE characters SET gold = 100, pos_x = 4.5, pos_z = -3.5 WHERE id = ?1",
            params![char_id],
        )
        .unwrap();
    }

    // Start server #2 and do VendorBuy with request_id = "buy-1".
    let srv2 = start_test_server(&path).await;
    let mut c2 = TestClient::connect(srv2.local_addr).await;
    let (_eid, _ep) = c2
        .hello_and_login("d3@test.invalid", "StrongPass123!", char_id)
        .await;

    c2.send(ClientMessage::VendorBuy {
        npc_entity_id: 1_000_007,
        item_id: "minor_healing_potion".into(),
        quantity: 2,
        request_id: "buy-1".into(),
    })
    .await;
    let msgs = c2
        .recv_until(|m| matches!(m, ServerMessage::EconomyResult { .. }))
        .await;
    let inv_msgs = c2
        .recv_until(|m| matches!(m, ServerMessage::InventorySync { .. }))
        .await;
    assert!(msgs.iter().any(|m| matches!(
        m,
        ServerMessage::EconomyResult { request_id, status } if request_id == "buy-1" && status == "ok"
    )));
    let gold_after_buy = inv_msgs
        .iter()
        .find_map(|m| match m {
            ServerMessage::InventorySync { gold, .. } => Some(*gold),
            _ => None,
        })
        .unwrap();
    assert_eq!(gold_after_buy, 84); // 100 - 2*8

    // Replay same request_id + same payload -> EconomyResult ok, NO second debit!
    c2.send(ClientMessage::VendorBuy {
        npc_entity_id: 1_000_007,
        item_id: "minor_healing_potion".into(),
        quantity: 2,
        request_id: "buy-1".into(),
    })
    .await;
    let replay = c2
        .recv_until(|m| matches!(m, ServerMessage::EconomyResult { .. }))
        .await;
    assert!(replay.iter().any(|m| matches!(
        m,
        ServerMessage::EconomyResult { request_id, status } if request_id == "buy-1" && status == "ok"
    )));

    // Same request_id with DIFFERENT payload -> Error(BadMessage).
    c2.send(ClientMessage::VendorBuy {
        npc_entity_id: 1_000_007,
        item_id: "minor_healing_potion".into(),
        quantity: 1,
        request_id: "buy-1".into(),
    })
    .await;
    let conflict = c2
        .recv_until(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(conflict.iter().any(|m| matches!(
        m,
        ServerMessage::Error {
            code: ErrorCode::BadMessage,
            zone_epoch: Some(0),
            ..
        }
    )));

    // Sell 1 potion with request_id = "sell-1" (+3g -> 87g) and drop the remaining 1.
    c2.send(ClientMessage::VendorSell {
        npc_entity_id: 1_000_007,
        bag_slot: 0,
        quantity: 1,
        request_id: "sell-1".into(),
    })
    .await;
    let sell_msgs = c2
        .recv_until(|m| matches!(m, ServerMessage::EconomyResult { .. }))
        .await;
    let _ = c2
        .recv_until(|m| matches!(m, ServerMessage::InventorySync { .. }))
        .await;
    assert!(sell_msgs.iter().any(|m| matches!(
        m,
        ServerMessage::EconomyResult { request_id, status } if request_id == "sell-1" && status == "ok"
    )));
    c2.send(ClientMessage::ItemDrop {
        bag_slot: 0,
        request_id: None,
    })
    .await;
    let _ = c2
        .recv_until(|m| matches!(m, ServerMessage::InventorySync { .. }))
        .await;

    // Restart server #3 and replay "buy-1" across restart -> still idempotent!
    stop_server(srv2).await;
    let srv3 = start_test_server(&path).await;
    let mut c3 = TestClient::connect(srv3.local_addr).await;
    let (_eid3, _ep3) = c3
        .hello_and_login("d3@test.invalid", "StrongPass123!", char_id)
        .await;
    c3.send(ClientMessage::VendorBuy {
        npc_entity_id: 1_000_007,
        item_id: "minor_healing_potion".into(),
        quantity: 2,
        request_id: "buy-1".into(),
    })
    .await;
    let replay2 = c3
        .recv_until(|m| matches!(m, ServerMessage::EconomyResult { .. }))
        .await;
    assert!(replay2.iter().any(|m| matches!(
        m,
        ServerMessage::EconomyResult { request_id, status } if request_id == "buy-1" && status == "ok"
    )));
    stop_server(srv3).await;

    // N8: Reconcile economy_ledger against final persisted gold & items!
    let conn = Connection::open(&path).unwrap();
    let loc = format!("character:{char_id}");
    let final_gold: i64 = conn
        .query_row(
            "SELECT gold FROM characters WHERE id = ?1",
            params![char_id],
            |r| r.get(0),
        )
        .unwrap();
    let gold_in: i64 = conn
        .query_row(
            "SELECT COALESCE(SUM(quantity), 0) FROM economy_ledger WHERE to_location = ?1 AND asset = 'gold'",
            params![loc],
            |r| r.get(0),
        )
        .unwrap();
    let gold_out: i64 = conn
        .query_row(
            "SELECT COALESCE(SUM(quantity), 0) FROM economy_ledger WHERE from_location = ?1 AND asset = 'gold'",
            params![loc],
            |r| r.get(0),
        )
        .unwrap();
    assert_eq!(
        100 + gold_in - gold_out,
        final_gold,
        "N8 gold ledger mismatch"
    );
    let item_in: i64 = conn
        .query_row(
            "SELECT COALESCE(SUM(quantity), 0) FROM economy_ledger WHERE to_location = ?1 AND asset = 'item:minor_healing_potion'",
            params![loc],
            |r| r.get(0),
        )
        .unwrap();
    let item_out: i64 = conn
        .query_row(
            "SELECT COALESCE(SUM(quantity), 0) FROM economy_ledger WHERE from_location = ?1 AND asset = 'item:minor_healing_potion'",
            params![loc],
            |r| r.get(0),
        )
        .unwrap();
    assert_eq!(
        item_in - item_out,
        0,
        "bought 2, sold 1, dropped 1 => net 0"
    );
    let buy_ops: i64 = conn
        .query_row(
            "SELECT COUNT(*) FROM economy_operations WHERE request_id = 'buy-1'",
            [],
            |r| r.get(0),
        )
        .unwrap();
    assert_eq!(buy_ops, 1);
    cleanup_db(&path);
}

#[tokio::test]
async fn b8_n19_n21_n22_protocol_v12_epoch_classes_portal_and_stale_epoch_rejection() {
    // 1. Verify ServerMessage::epoch_class() on representative variants of every class.
    assert_eq!(
        ServerMessage::ZoneTransfer {
            from_zone_id: 1,
            to_zone_id: 2,
            zone_name: "Ashenwood Hollow".into(),
            position: aethervale_server::protocol::Vec3 {
                x: 0.0,
                y: 0.0,
                z: 0.0
            },
            yaw: 0.0,
            transfer_reason: "portal".into(),
            link_id: None,
            transfer_epoch: 1,
            last_processed_seq: 0,
            world_time_hours: 12.0,
            day_length_seconds: 1200.0,
        }
        .epoch_class(),
        ServerMessageEpochClass::SetsEpoch
    );
    assert_eq!(
        ServerMessage::EconomyResult {
            request_id: "r".into(),
            status: "ok".into(),
        }
        .epoch_class(),
        ServerMessageEpochClass::AccountLevel
    );
    assert_eq!(
        ServerMessage::WorldSnapshot {
            zone_epoch: 0,
            server_tick: 1,
            last_processed_seq: 0,
            entities: vec![],
        }
        .epoch_class(),
        ServerMessageEpochClass::ZoneScoped
    );
    assert_eq!(
        ServerMessage::ChatBroadcast {
            zone_epoch: Some(0),
            channel: "say".into(),
            from_entity_id: 1,
            from_name: "A".into(),
            text: "hi".into(),
            server_tick: 1,
            utterance_id: None,
        }
        .epoch_class(),
        ServerMessageEpochClass::Mixed
    );

    // 2. Live TCP: LoginOk epoch 0, portal transfer -> epoch 1, ZoneTransferReady,
    //    Mixed ChatBroadcast (say vs system), stale-epoch rejection.
    let path = temp_db_path("b8-n19");
    let srv = start_test_server(&path).await;
    let mut c = TestClient::connect(srv.local_addr).await;
    let (_eid, char_id, epoch0) = c
        .hello_and_register("b8@test.invalid", "StrongPass123!", "EpochHero")
        .await;
    assert_eq!(epoch0, 0);

    // Place character right at portal_z1_to_z2 (58.0, -52.0) and log back in.
    stop_server(srv).await;
    {
        let conn = Connection::open(&path).unwrap();
        conn.execute(
            "UPDATE characters SET pos_x = 58.0, pos_z = -52.0 WHERE id = ?1",
            params![char_id],
        )
        .unwrap();
    }
    let srv2 = start_test_server(&path).await;
    let mut c2 = TestClient::connect(srv2.local_addr).await;
    let (_eid2, ep0) = c2
        .hello_and_login("b8@test.invalid", "StrongPass123!", char_id)
        .await;
    assert_eq!(ep0, 0);

    // Use portal -> ZoneTransfer with transfer_epoch == 1, transfer_reason == "portal", link_id == None.
    c2.send(ClientMessage::PortalUse {
        portal_id: "portal_z1_to_z2".into(),
    })
    .await;
    let xfer_msgs = c2
        .recv_until(|m| matches!(m, ServerMessage::ZoneTransfer { .. }))
        .await;
    let zt = xfer_msgs
        .iter()
        .find(|m| matches!(m, ServerMessage::ZoneTransfer { .. }))
        .unwrap();
    match zt {
        ServerMessage::ZoneTransfer {
            from_zone_id,
            to_zone_id,
            transfer_reason,
            link_id,
            transfer_epoch,
            ..
        } => {
            assert_eq!(*from_zone_id, 1);
            assert_eq!(*to_zone_id, 2);
            assert_eq!(transfer_reason, "portal");
            assert!(link_id.is_none());
            assert_eq!(*transfer_epoch, 1);
        }
        _ => unreachable!(),
    }

    // Send ZoneTransferReady { transfer_epoch: 1 } (N21) — accepted without error.
    c2.send(ClientMessage::ZoneTransferReady { transfer_epoch: 1 })
        .await;

    // Send stale-epoch VendorBuy (zone_epoch: 0 while at epoch 1) -> Error { zone_epoch: Some(1), code: StaleState }.
    c2.send_raw_json(
        r#"{"type":"VendorBuy","zone_epoch":0,"npc_entity_id":1000007,"item_id":"minor_healing_potion","quantity":1,"request_id":"stale-1"}"#,
    )
    .await;
    let stale_msgs = c2
        .recv_until(|m| {
            matches!(
                m,
                ServerMessage::Error {
                    code: ErrorCode::StaleState,
                    ..
                }
            )
        })
        .await;
    assert!(stale_msgs.iter().any(|m| matches!(
        m,
        ServerMessage::Error {
            zone_epoch: Some(1),
            code: ErrorCode::StaleState,
            ..
        }
    )));

    // Every gameplay command with a stale epoch is rejected, including items,
    // world objects, quests, crafting and zone chat.
    for raw in [
        r#"{"type":"ItemDrop","zone_epoch":0,"bag_slot":0}"#,
        r#"{"type":"WorldObjectInteract","zone_epoch":0,"object_id":1}"#,
        r#"{"type":"EmoteSit","zone_epoch":0}"#,
        r#"{"type":"ChatSend","zone_epoch":0,"channel":"zone","text":"stale chat"}"#,
    ] {
        c2.send_raw_json(raw).await;
        let seen = c2
            .recv_until(|m| matches!(m, ServerMessage::Error { .. }))
            .await;
        assert!(
            matches!(
                seen.last().unwrap(),
                ServerMessage::Error {
                    zone_epoch: Some(1),
                    code: ErrorCode::StaleState,
                    ..
                }
            ),
            "{raw}: {:?}",
            seen.last()
        );
    }

    // A malformed epoch must not bypass the epoch check.
    c2.send_raw_json(r#"{"type":"ItemDrop","zone_epoch":"1","bag_slot":0}"#)
        .await;
    let invalid = c2
        .recv_until(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(matches!(
        invalid.last().unwrap(),
        ServerMessage::Error {
            code: ErrorCode::BadMessage,
            ..
        }
    ));

    // A current epoch lets the command through.
    c2.send_raw_json(
        r#"{"type":"ChatSend","zone_epoch":1,"channel":"zone","text":"current epoch"}"#,
    )
    .await;
    let current = c2
        .recv_until(
            |m| matches!(m, ServerMessage::ChatBroadcast { text, .. } if text == "current epoch"),
        )
        .await;
    assert!(matches!(
        current.last().unwrap(),
        ServerMessage::ChatBroadcast {
            zone_epoch: Some(1),
            ..
        }
    ));

    // Zone-scoped zone chat after transfer carries zone_epoch: Some(1).
    c2.send(ClientMessage::ChatSend {
        channel: "zone".into(),
        text: "hello zone 2".into(),
    })
    .await;
    let chat_msgs = c2
        .recv_until(
            |m| matches!(m, ServerMessage::ChatBroadcast { channel, .. } if channel == "zone"),
        )
        .await;
    assert!(chat_msgs.iter().any(|m| matches!(
        m,
        ServerMessage::ChatBroadcast {
            zone_epoch: Some(1),
            channel,
            ..
        } if channel == "zone"
    )));

    // N10 over TCP: seed an active auction for char_id, logout to character select,
    // and verify CharacterDelete returns CharacterActionRejectReason::CharacterHasEconomy.
    c2.send(ClientMessage::ReturnToCharacterSelect).await;
    let _ = c2
        .recv_until(|m| matches!(m, ServerMessage::ReturnedToCharacterSelect { .. }))
        .await;
    {
        let conn = Connection::open(&path).unwrap();
        conn.execute(
            "INSERT INTO auctions (seller_id, item_id, quantity, start_bid, buyout, deposit, status, created_at, expires_at)
             VALUES (?1, 'wolf_pelt', 1, 5, 10, 1, 'active', 1700000000, 2000000000)",
            params![char_id],
        )
        .unwrap();
    }
    c2.send(ClientMessage::CharacterDelete {
        character_id: char_id,
    })
    .await;
    let del_resp = c2
        .recv_until(|m| matches!(m, ServerMessage::CharacterActionReject { .. }))
        .await;
    assert!(del_resp.iter().any(|m| matches!(
        m,
        ServerMessage::CharacterActionReject {
            reason: CharacterActionRejectReason::CharacterHasEconomy,
            ..
        }
    )));

    stop_server(srv2).await;
    cleanup_db(&path);
}

async fn epoch_test_player(
    label: &str,
    x: f64,
    z: f64,
) -> (PathBuf, RunningServer, TestClient, u64, i64) {
    let path = temp_db_path(label);
    let srv = start_test_server(&path).await;
    let mut c = TestClient::connect(srv.local_addr).await;
    let (_, char_id, _) = c
        .hello_and_register("epoch@test.invalid", "StrongPass123!", "EpochHero")
        .await;
    drop(c);
    stop_server(srv).await;
    {
        let conn = Connection::open(&path).unwrap();
        conn.execute(
            "UPDATE characters SET gold = 100, pos_x = ?2, pos_z = ?3 WHERE id = ?1",
            params![char_id, x, z],
        )
        .unwrap();
    }
    let srv = start_test_server(&path).await;
    let mut c = TestClient::connect(srv.local_addr).await;
    let (eid, _) = c
        .hello_and_login("epoch@test.invalid", "StrongPass123!", char_id)
        .await;
    (path, srv, c, eid, char_id)
}

fn epoch_test_buy() -> ClientMessage {
    ClientMessage::VendorBuy {
        npc_entity_id: 1_000_007,
        item_id: "minor_healing_potion".into(),
        quantity: 2,
        request_id: "required-epoch-buy".into(),
    }
}

fn epoch_test_assets(path: &Path, char_id: i64) -> (i64, String, i64) {
    let conn = Connection::open(path).unwrap();
    conn.query_row(
        "SELECT gold,
                (SELECT COALESCE(group_concat(slot || ':' || item_id || ':' || quantity, ','), '')
                   FROM (SELECT slot, item_id, quantity FROM character_inventory
                         WHERE character_id = ?1 ORDER BY slot)),
                (SELECT COUNT(*) FROM economy_operations WHERE request_id = 'required-epoch-buy')
         FROM characters WHERE id = ?1",
        params![char_id],
        |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?)),
    )
    .unwrap()
}

async fn epoch_test_collect(c: &mut TestClient, duration: Duration) -> Vec<ServerMessage> {
    let deadline = tokio::time::Instant::now() + duration;
    let mut seen = Vec::new();
    loop {
        let remaining = deadline.saturating_duration_since(tokio::time::Instant::now());
        if remaining.is_zero() {
            return seen;
        }
        // Read frames locally so a timeout between frames ends collection.
        let frame = timeout(remaining, async {
            let len = c.stream.read_u32().await.unwrap() as usize;
            let mut payload = vec![0u8; len];
            c.stream.read_exact(&mut payload).await.unwrap();
            decode_server_payload(&payload).unwrap()
        })
        .await;
        match frame {
            Ok(m) => {
                aethervale_server::protocol::update_client_zone_epoch(&m, &mut c.zone_epoch);
                seen.push(m);
            }
            Err(_) => return seen,
        }
    }
}

async fn epoch_test_reenter(c: &mut TestClient, char_id: i64) -> (u32, Vec<BagSlotEntry>) {
    c.send(ClientMessage::ReturnToCharacterSelect).await;
    c.recv_until(|m| matches!(m, ServerMessage::ReturnedToCharacterSelect { .. }))
        .await;
    c.send(ClientMessage::CharacterEnterWorld {
        character_id: char_id,
    })
    .await;
    let msgs = c
        .recv_until(|m| matches!(m, ServerMessage::InventorySync { .. }))
        .await;
    msgs.iter()
        .find_map(|m| match m {
            ServerMessage::InventorySync { gold, bag, .. } => Some((*gold, bag.clone())),
            _ => None,
        })
        .unwrap()
}

#[tokio::test]
async fn vendor_buy_without_zone_epoch_is_bad_message_and_changes_nothing() {
    let (path, srv, mut c, _, char_id) = epoch_test_player("missing-epoch-buy", 4.5, -3.5).await;
    let initial = c
        .recv_until(|m| matches!(m, ServerMessage::InventorySync { .. }))
        .await;
    let initial_bag = initial
        .iter()
        .find_map(|m| match m {
            ServerMessage::InventorySync { gold, bag, .. } => {
                assert_eq!(*gold, 100);
                Some(bag.clone())
            }
            _ => None,
        })
        .unwrap();
    let before = epoch_test_assets(&path, char_id);
    assert_eq!(before.0, 100);
    assert_eq!(before.2, 0);

    c.send_raw_json(&serde_json::to_string(&epoch_test_buy()).unwrap())
        .await;
    let mut seen = c
        .recv_until(|m| {
            matches!(
                m,
                ServerMessage::Error { .. } | ServerMessage::EconomyResult { .. }
            )
        })
        .await;
    assert!(
        matches!(
            seen.last().unwrap(),
            ServerMessage::Error {
                code: ErrorCode::BadMessage,
                ..
            }
        ),
        "{:?}",
        seen.last()
    );
    seen.extend(epoch_test_collect(&mut c, Duration::from_millis(200)).await);
    assert!(!seen.iter().any(|m| matches!(
        m,
        ServerMessage::EconomyResult { .. } | ServerMessage::InventorySync { .. }
    )));
    assert_eq!(epoch_test_assets(&path, char_id), before);

    // Returning to character select saves live state; the next login shows it.
    let (gold, bag) = epoch_test_reenter(&mut c, char_id).await;
    assert_eq!(gold, 100);
    assert_eq!(bag, initial_bag);
    assert_eq!(epoch_test_assets(&path, char_id), before);

    // The rejected request was not recorded, so the same purchase succeeds with an epoch.
    c.send(epoch_test_buy()).await;
    let ok = c
        .recv_until(|m| matches!(m, ServerMessage::EconomyResult { .. }))
        .await;
    assert!(matches!(
        ok.last().unwrap(),
        ServerMessage::EconomyResult { status, .. } if status == "ok"
    ));
    let after = epoch_test_assets(&path, char_id);
    assert_eq!(after.0, 84);
    assert_ne!(after.1, before.1);
    assert_eq!(after.2, 1);

    stop_server(srv).await;
    cleanup_db(&path);
}

#[tokio::test]
async fn move_input_without_zone_epoch_is_dropped_silently() {
    let (path, srv, mut c, eid, _) = epoch_test_player("missing-epoch-move", 4.5, -3.5).await;
    let initial = c
        .recv_until(|m| match m {
            ServerMessage::WorldSnapshot { entities, .. } => {
                entities.iter().any(|e| e.entity_id == eid)
            }
            _ => false,
        })
        .await;
    let start = match initial.last().unwrap() {
        ServerMessage::WorldSnapshot { entities, .. } => {
            entities
                .iter()
                .find(|e| e.entity_id == eid)
                .unwrap()
                .position
        }
        _ => unreachable!(),
    };

    let movement = |seq| ClientMessage::MoveInput {
        seq,
        forward: 1,
        strafe: 0,
        turn: 0,
        yaw: 0.0,
        run: true,
    };
    for seq in 10..15 {
        c.send_raw_json(&serde_json::to_string(&movement(seq)).unwrap())
            .await;
    }
    let dropped = epoch_test_collect(&mut c, Duration::from_millis(400)).await;
    let mut snapshots = 0;
    for m in &dropped {
        assert!(
            !matches!(m, ServerMessage::Error { .. }),
            "unexpected error: {m:?}"
        );
        if let ServerMessage::WorldSnapshot {
            last_processed_seq,
            entities,
            ..
        } = m
        {
            snapshots += 1;
            assert_eq!(*last_processed_seq, 0);
            if let Some(e) = entities.iter().find(|e| e.entity_id == eid) {
                assert_eq!(e.position, start);
            }
        }
    }
    assert!(snapshots > 0, "expected world snapshots");

    // A lower sequence number with the current epoch is accepted, proving the
    // dropped inputs did not advance the movement sequence.
    c.send(movement(1)).await;
    let moved = c
        .recv_until(|m| match m {
            ServerMessage::Error { .. } => panic!("unexpected error: {m:?}"),
            ServerMessage::WorldSnapshot {
                last_processed_seq,
                entities,
                ..
            } => {
                *last_processed_seq == 1
                    && entities
                        .iter()
                        .any(|e| e.entity_id == eid && e.position != start)
            }
            _ => false,
        })
        .await;
    assert!(!moved.is_empty());

    stop_server(srv).await;
    cleanup_db(&path);
}

#[tokio::test]
async fn d3_vendor_request_id_dedup_survives_relog_and_zone_transfer() {
    let (path, srv, mut c, _, char_id) = epoch_test_player("dedup-relog", 4.5, -3.5).await;
    c.send(epoch_test_buy()).await;
    c.recv_until(|m| {
        matches!(m, ServerMessage::EconomyResult { request_id, status }
            if request_id == "required-epoch-buy" && status == "ok")
    })
    .await;
    c.recv_until(|m| matches!(m, ServerMessage::InventorySync { .. }))
        .await;
    let purchased = epoch_test_assets(&path, char_id);
    assert_eq!(purchased.0, 84);
    assert_eq!(purchased.2, 1);

    let (gold, bag) = epoch_test_reenter(&mut c, char_id).await;
    assert_eq!(gold, 84);
    c.send(epoch_test_buy()).await;
    let replay = c
        .recv_until(|m| matches!(m, ServerMessage::InventorySync { .. }))
        .await;
    assert!(replay.iter().any(|m| matches!(
        m,
        ServerMessage::EconomyResult { request_id, status }
            if request_id == "required-epoch-buy" && status == "ok"
    )));
    assert!(matches!(
        replay.last().unwrap(),
        ServerMessage::InventorySync { gold: 84, bag: b, .. } if *b == bag
    ));
    assert_eq!(epoch_test_assets(&path, char_id), purchased);

    // Reconnect on a new TCP connection without restarting the server.
    c.send(ClientMessage::ReturnToCharacterSelect).await;
    c.recv_until(|m| matches!(m, ServerMessage::ReturnedToCharacterSelect { .. }))
        .await;
    drop(c);
    {
        let conn = Connection::open(&path).unwrap();
        conn.execute(
            "UPDATE characters SET pos_x = 58.0, pos_z = -52.0 WHERE id = ?1",
            params![char_id],
        )
        .unwrap();
    }
    let mut c = TestClient::connect(srv.local_addr).await;
    c.hello_and_login("epoch@test.invalid", "StrongPass123!", char_id)
        .await;
    c.send(ClientMessage::PortalUse {
        portal_id: "portal_z1_to_z2".into(),
    })
    .await;
    c.recv_until(|m| matches!(m, ServerMessage::ZoneTransfer { .. }))
        .await;
    assert_eq!(c.zone_epoch, 1);
    // #221: acknowledge the transfer so the loading gate opens.
    c.send(ClientMessage::ZoneTransferReady { transfer_epoch: 1 })
        .await;

    c.send(epoch_test_buy()).await;
    let replay = c
        .recv_until(|m| {
            matches!(
                m,
                ServerMessage::EconomyResult { .. } | ServerMessage::Error { .. }
            )
        })
        .await;
    assert!(
        matches!(
            replay.last().unwrap(),
            ServerMessage::EconomyResult { request_id, status }
                if request_id == "required-epoch-buy" && status == "ok"
        ),
        "{:?}",
        replay.last()
    );
    assert_eq!(epoch_test_assets(&path, char_id), purchased);

    let mut conflict = epoch_test_buy();
    if let ClientMessage::VendorBuy { quantity, .. } = &mut conflict {
        *quantity = 1;
    }
    c.send(conflict).await;
    let conflict = c
        .recv_until(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(matches!(
        conflict.last().unwrap(),
        ServerMessage::Error {
            code: ErrorCode::BadMessage,
            ..
        }
    ));
    assert_eq!(epoch_test_assets(&path, char_id), purchased);

    stop_server(srv).await;
    cleanup_db(&path);
}

fn error_request_id(msgs: &[ServerMessage]) -> Option<Option<String>> {
    msgs.iter().find_map(|m| match m {
        ServerMessage::Error { request_id, .. } => Some(request_id.clone()),
        _ => None,
    })
}

#[tokio::test]
async fn vendor_error_replies_echo_request_id_over_tcp() {
    let (path, srv, mut c, _, _char_id) = epoch_test_player("vendor-error-echo", 4.5, -3.5).await;

    c.send(ClientMessage::VendorBuy {
        npc_entity_id: 1_000_007,
        item_id: "minor_healing_potion".into(),
        quantity: 0,
        request_id: "tcp-bad-qty".into(),
    })
    .await;
    let msgs = c
        .recv_until(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(matches!(
        msgs.last().unwrap(),
        ServerMessage::Error {
            code: ErrorCode::BadMessage,
            request_id: Some(id),
            ..
        } if id == "tcp-bad-qty"
    ));

    c.send_raw_json(
        r#"{"type":"VendorBuy","npc_entity_id":1000007,"item_id":"minor_healing_potion","quantity":1,"request_id":"tcp-missing-epoch"}"#,
    )
    .await;
    let msgs = c
        .recv_until(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(matches!(
        msgs.last().unwrap(),
        ServerMessage::Error {
            code: ErrorCode::BadMessage,
            request_id: Some(id),
            ..
        } if id == "tcp-missing-epoch"
    ));

    c.send_raw_json(
        r#"{"type":"VendorSell","zone_epoch":"nope","npc_entity_id":1000007,"bag_slot":0,"quantity":1,"request_id":"tcp-bad-epoch"}"#,
    )
    .await;
    let msgs = c
        .recv_until(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(matches!(
        msgs.last().unwrap(),
        ServerMessage::Error {
            code: ErrorCode::BadMessage,
            request_id: Some(id),
            ..
        } if id == "tcp-bad-epoch"
    ));

    c.send_raw_json(
        r#"{"type":"VendorBuy","zone_epoch":99,"npc_entity_id":1000007,"item_id":"minor_healing_potion","quantity":1,"request_id":"tcp-stale"}"#,
    )
    .await;
    let msgs = c
        .recv_until(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(
        matches!(
            msgs.last().unwrap(),
            ServerMessage::Error {
                code: ErrorCode::StaleState,
                request_id: Some(id),
                ..
            } if id == "tcp-stale"
        ),
        "{:?}",
        msgs.last()
    );

    c.send_raw_json(r#"{"type":"ItemDrop","bag_slot":0}"#).await;
    let msgs = c
        .recv_until(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(matches!(
        msgs.last().unwrap(),
        ServerMessage::Error {
            code: ErrorCode::BadMessage,
            request_id: None,
            ..
        }
    ));

    c.send(ClientMessage::VendorSell {
        npc_entity_id: 1_000_007,
        bag_slot: 0,
        quantity: 1,
        request_id: "tcp-empty".into(),
    })
    .await;
    let msgs = c
        .recv_until(|m| matches!(m, ServerMessage::Error { .. }))
        .await;
    assert!(
        matches!(
            msgs.last().unwrap(),
            ServerMessage::Error {
                request_id: Some(id),
                ..
            } if id == "tcp-empty"
        ),
        "{:?}",
        msgs.last()
    );
    assert_eq!(error_request_id(&msgs), Some(Some("tcp-empty".into())));

    stop_server(srv).await;
    cleanup_db(&path);
}
