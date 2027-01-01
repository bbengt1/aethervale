//! Protocol v12 fake-client suites for M20.1b (#217, QA #223), against draft PR #238.
//!
//! Each case starts its own isolated `aethervale-server` on a free local port with a
//! temporary on-disk SQLite database, so nothing here touches a shared or live server.
//!
//! Cases:
//! - `m20_v12_handshake`: v11 `Hello` -> `HelloReject { supported_version: 12 }`; v12 accepted.
//! - `m20_v12_stale_epoch`: stale non-movement command -> `stale_state`; stale `MoveInput` dropped silently.
//! - `m20_v12_epoch_filter`: §8.4 client-side filter after a `ZoneTransfer` (harness model).
//! - `m20_v12_vendor_request_id`: idempotent retry, conflicting reuse, retry across relog.
//! - `m20_v12_missing_epoch`: gameplay command without `zone_epoch` -> `bad_message`, no change;
//!   `MoveInput` without `zone_epoch` dropped silently (Architect review on #238).
//! - `m20_v12_migration_v6_v7`: a v6 database copy migrates to v7 with identical gold and items.
//! - `m20_v12_d1_competing_buys`: one character, two buys of its last limited stock unit in the same tick.

use crate::client::HeadlessClient;
use crate::epoch_filter::Decision;
use crate::protocol::{CharacterAppearance, ClientMessage, PORTAL_Z1_TO_Z2, ZONE_1_PORTAL_POS};
use rusqlite::{params, Connection};
use std::collections::BTreeMap;
use std::fs::{self, File, OpenOptions};
use std::net::TcpListener;
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

const PASSWORD: &str = "QaPassword123!";
const WAIT: Duration = Duration::from_secs(3);
/// Upper bound for a snapshot to acknowledge a movement input.
const ACK_WAIT: Duration = Duration::from_secs(10);
const ODETTE: u64 = 1_000_203;
const KINGSMARKET: u32 = 3;
const SALVE: &str = "silverleaf_salve";
const SALVE_PRICE: u64 = 48;
const POTION: &str = "minor_healing_potion";
const POTION_PRICE: u64 = 8;

type Res<T> = Result<T, String>;

fn server_binary() -> Res<PathBuf> {
    let mut args = std::env::args().skip(1);
    while let Some(arg) = args.next() {
        if arg == "--server-bin" {
            return args
                .next()
                .map(PathBuf::from)
                .ok_or_else(|| "--server-bin requires a path".to_string());
        }
    }
    if let Some(path) = std::env::var_os("AETHERVALE_SERVER_BIN") {
        return Ok(PathBuf::from(path));
    }
    let name = format!("aethervale-server{}", std::env::consts::EXE_SUFFIX);
    let mut candidates = Vec::new();
    if let Ok(exe) = std::env::current_exe() {
        if let Some(dir) = exe.parent() {
            candidates.push(dir.join(&name));
        }
    }
    for dir in [
        "server/target/debug",
        "../server/target/debug",
        "server/target/release",
        "../server/target/release",
    ] {
        candidates.push(PathBuf::from(dir).join(&name));
    }
    candidates.into_iter().find(|p| p.is_file()).ok_or_else(|| {
        "cannot find aethervale-server; build it and pass --server-bin PATH or set AETHERVALE_SERVER_BIN"
            .to_string()
    })
}

struct TestServer {
    binary: PathBuf,
    dir: PathBuf,
    child: Option<Child>,
    addr: String,
}

impl TestServer {
    fn new(label: &str) -> Res<Self> {
        let binary = server_binary()?;
        let binary = fs::canonicalize(&binary)
            .map_err(|e| format!("cannot open server binary {}: {e}", binary.display()))?;
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!(
            "aethervale-v12-{label}-{}-{nanos}",
            std::process::id()
        ));
        fs::create_dir(&dir).map_err(|e| format!("create {}: {e}", dir.display()))?;
        Ok(Self {
            binary,
            dir,
            child: None,
            addr: String::new(),
        })
    }

    fn db(&self) -> PathBuf {
        self.dir.join("test.db")
    }

    fn log_path(&self) -> PathBuf {
        self.dir.join("server.log")
    }

    async fn start(&mut self) -> Res<()> {
        self.start_with_db(&self.db()).await
    }

    async fn start_with_db(&mut self, db: &Path) -> Res<()> {
        let listener =
            TcpListener::bind("127.0.0.1:0").map_err(|e| format!("reserve port: {e}"))?;
        self.addr = listener
            .local_addr()
            .map_err(|e| format!("read port: {e}"))?
            .to_string();
        drop(listener);
        let log = OpenOptions::new()
            .create(true)
            .append(true)
            .open(self.log_path())
            .map_err(|e| format!("open server log: {e}"))?;
        let err_log: File = log.try_clone().map_err(|e| format!("clone log: {e}"))?;
        let offset = fs::metadata(self.log_path())
            .map(|m| m.len() as usize)
            .unwrap_or(0);
        let mut cmd = Command::new(&self.binary);
        for (key, _) in std::env::vars_os() {
            if key.to_string_lossy().starts_with("AETHERVALE_") {
                cmd.env_remove(key);
            }
        }
        cmd.arg("--bind")
            .arg(&self.addr)
            .arg("--db-path")
            .arg(db)
            .args([
                "--argon2-profile",
                "fast",
                "--auth-rate-limit",
                "0",
                "--ai-npc-enabled",
                "false",
            ])
            .env("RUST_LOG", "info")
            .env("NO_COLOR", "1")
            .stdin(Stdio::null())
            .stdout(Stdio::from(log))
            .stderr(Stdio::from(err_log));
        self.child = Some(
            cmd.spawn()
                .map_err(|e| format!("start {}: {e}", self.binary.display()))?,
        );
        let deadline = Instant::now() + Duration::from_secs(20);
        loop {
            if let Some(status) = self
                .child
                .as_mut()
                .expect("started")
                .try_wait()
                .map_err(|e| format!("check server: {e}"))?
            {
                self.child = None;
                return Err(format!(
                    "server exited during startup: {status}\n{}",
                    self.tail()
                ));
            }
            let bytes = fs::read(self.log_path()).unwrap_or_default();
            if String::from_utf8_lossy(bytes.get(offset..).unwrap_or_default())
                .contains("Aethervale server ready")
            {
                return Ok(());
            }
            if Instant::now() >= deadline {
                return Err(format!(
                    "timed out waiting for test server\n{}",
                    self.tail()
                ));
            }
            tokio::time::sleep(Duration::from_millis(25)).await;
        }
    }

    async fn stop(&mut self) -> Res<()> {
        let Some(child) = self.child.as_mut() else {
            return Ok(());
        };
        let _ = Command::new("kill")
            .args(["-TERM", &child.id().to_string()])
            .status();
        let deadline = Instant::now() + Duration::from_secs(10);
        loop {
            if let Some(status) = child.try_wait().map_err(|e| format!("wait server: {e}"))? {
                self.child = None;
                return if status.success() {
                    Ok(())
                } else {
                    Err(format!("test server stopped with {status}"))
                };
            }
            if Instant::now() >= deadline {
                let _ = child.kill();
                let _ = child.wait();
                self.child = None;
                return Err("test server did not shut down within 10 seconds".into());
            }
            tokio::time::sleep(Duration::from_millis(25)).await;
        }
    }

    fn tail(&self) -> String {
        let text =
            String::from_utf8_lossy(&fs::read(self.log_path()).unwrap_or_default()).into_owned();
        let lines: Vec<&str> = text.lines().collect();
        lines[lines.len().saturating_sub(25)..].join("\n")
    }
}

impl Drop for TestServer {
    fn drop(&mut self) {
        if let Some(mut child) = self.child.take() {
            let _ = child.kill();
            let _ = child.wait();
        }
        if std::env::var_os("QA_V12_KEEP_DIR").is_none() {
            let _ = fs::remove_dir_all(&self.dir);
        } else {
            eprintln!("kept {}", self.dir.display());
        }
    }
}

#[derive(Debug, Clone)]
struct Who {
    email: String,
    character_id: u64,
}

/// Register an account and create a character (not entering the world).
async fn create_who(addr: &str, name: &str) -> Res<Who> {
    let mut c = HeadlessClient::connect(addr).await?;
    c.handshake().await?;
    let email = format!("{}@qa.aethervale.test", name.to_ascii_lowercase());
    c.register_account(&email, PASSWORD).await?;
    let character_id = c
        .create_character(name, "warrior", CharacterAppearance::default())
        .await?
        .character_id;
    c.close_normally().await?;
    Ok(Who {
        email,
        character_id,
    })
}

/// Log in and enter the world; returns the client, entity id and `LoginOk.transfer_epoch`.
async fn enter(addr: &str, who: &Who) -> Res<(HeadlessClient, u64)> {
    let mut c = HeadlessClient::connect(addr).await?;
    c.handshake().await?;
    c.login_account(&who.email, PASSWORD).await?;
    let info = c.enter_world(who.character_id).await?;
    Ok((c, info.entity_id))
}

fn db_exec(db: &Path, f: impl FnOnce(&Connection) -> rusqlite::Result<()>) -> Res<()> {
    let conn = Connection::open(db).map_err(|e| format!("open {}: {e}", db.display()))?;
    f(&conn).map_err(|e| format!("SQLite: {e}"))
}

fn place(db: &Path, id: u64, zone: u32, x: f64, z: f64, gold: i64) -> Res<()> {
    db_exec(db, |c| {
        c.execute(
            "UPDATE characters SET zone_id = ?1, pos_x = ?2, pos_z = ?3, gold = ?4 WHERE id = ?5",
            params![zone, x, z, gold, id as i64],
        )?;
        Ok(())
    })
}

#[derive(Debug, Clone, PartialEq, Eq)]
struct Assets {
    gold: i64,
    bag: BTreeMap<u8, (String, u32)>,
    equipment: BTreeMap<String, String>,
}

fn read_assets(db: &Path, id: u64) -> Res<Assets> {
    let conn = Connection::open(db).map_err(|e| format!("open db: {e}"))?;
    let gold: i64 = conn
        .query_row(
            "SELECT gold FROM characters WHERE id = ?1",
            [id as i64],
            |r| r.get(0),
        )
        .map_err(|e| format!("read gold: {e}"))?;
    let mut bag = BTreeMap::new();
    {
        let mut st = conn
            .prepare(
                "SELECT slot, item_id, quantity FROM character_inventory WHERE character_id = ?1",
            )
            .map_err(|e| e.to_string())?;
        let rows = st
            .query_map([id as i64], |r| {
                Ok((
                    r.get::<_, u8>(0)?,
                    (r.get::<_, String>(1)?, r.get::<_, u32>(2)?),
                ))
            })
            .map_err(|e| e.to_string())?;
        for row in rows {
            let (s, it) = row.map_err(|e| e.to_string())?;
            bag.insert(s, it);
        }
    }
    let mut equipment = BTreeMap::new();
    {
        let mut st = conn
            .prepare("SELECT equip_slot, item_id FROM character_equipment WHERE character_id = ?1")
            .map_err(|e| e.to_string())?;
        let rows = st
            .query_map([id as i64], |r| {
                Ok((r.get::<_, String>(0)?, r.get::<_, String>(1)?))
            })
            .map_err(|e| e.to_string())?;
        for row in rows {
            let (s, it) = row.map_err(|e| e.to_string())?;
            equipment.insert(s, it);
        }
    }
    Ok(Assets {
        gold,
        bag,
        equipment,
    })
}

fn count_item(a: &Assets, item: &str) -> u32 {
    a.bag
        .values()
        .filter(|(id, _)| id == item)
        .map(|(_, q)| q)
        .sum()
}

static PING_NONCE: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(1);

/// Send a Ping and collect every frame that arrives before its Pong.
///
/// Used as the barrier for negative checks ("nothing arrives"): the frames
/// returned are everything the server sent before answering the Ping.
async fn ping_barrier(c: &mut HeadlessClient) -> Res<Vec<serde_json::Value>> {
    let nonce = PING_NONCE.fetch_add(1, std::sync::atomic::Ordering::SeqCst) + 1_000_000;
    c.send_json_exact(&serde_json::json!({"type":"Ping","nonce":nonce,"client_time_ms":nonce}))
        .await?;
    let mut out = Vec::new();
    let deadline = Instant::now() + WAIT;
    loop {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err(format!("timed out waiting for Pong {nonce}"));
        }
        match c.recv_json(remaining).await {
            Ok(Some(v)) => {
                if ty(&v) == "Pong" && v.get("nonce").and_then(|n| n.as_u64()) == Some(nonce) {
                    return Ok(out);
                }
                out.push(v);
            }
            Ok(None) => return Err("connection closed while waiting for Pong".into()),
            Err(e) => return Err(e),
        }
    }
}

/// Collect frames until a vendor reply (EconomyResult, or an Error) arrives,
/// then keep collecting through a Ping/Pong barrier so a following
/// InventorySync is included. Fails if no reply arrives within WAIT.
async fn collect_vendor_reply(c: &mut HeadlessClient, ctx: &str) -> Res<Vec<serde_json::Value>> {
    let mut out = Vec::new();
    let deadline = Instant::now() + WAIT;
    loop {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err(format!(
                "{ctx}: no EconomyResult or Error within {WAIT:?}; got {:?}",
                out.iter().map(ty).collect::<Vec<_>>()
            ));
        }
        match c.recv_json(remaining).await {
            Ok(Some(v)) => {
                let done = ty(&v) == "EconomyResult" || ty(&v) == "Error";
                out.push(v);
                if done {
                    out.extend(ping_barrier(c).await?);
                    return Ok(out);
                }
            }
            Ok(None) => return Err(format!("{ctx}: connection closed waiting for vendor reply")),
            Err(e) => return Err(e),
        }
    }
}

/// Collect frames until at least n WorldSnapshot frames containing entity have arrived.
async fn collect_snapshots(
    c: &mut HeadlessClient,
    entity: u64,
    n: usize,
    ctx: &str,
) -> Res<Vec<serde_json::Value>> {
    let mut out = Vec::new();
    let mut seen = 0;
    let deadline = Instant::now() + WAIT;
    while seen < n {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err(format!(
                "{ctx}: expected {n} snapshot(s) containing entity {entity}, saw {seen}"
            ));
        }
        match c.recv_json(remaining).await {
            Ok(Some(v)) => {
                if ty(&v) == "WorldSnapshot" && snapshot_has(&v, entity) {
                    seen += 1;
                }
                out.push(v);
            }
            Ok(None) => return Err(format!("{ctx}: connection closed waiting for snapshot")),
            Err(e) if e.starts_with("timed out") => {
                return Err(format!(
                    "{ctx}: expected {n} snapshot(s) containing entity {entity}, saw {seen}"
                ));
            }
            Err(e) => return Err(e),
        }
    }
    Ok(out)
}

/// Collect frames until a WorldSnapshot containing `entity` acknowledges
/// movement input `seq` (`last_processed_seq >= seq`), so every input up to and
/// including `seq` has been applied (or dropped) before the position is read.
/// Fails clearly if no such snapshot arrives within ACK_WAIT.
async fn collect_until_acked(
    c: &mut HeadlessClient,
    entity: u64,
    seq: u32,
    ctx: &str,
) -> Res<Vec<serde_json::Value>> {
    let mut out = Vec::new();
    let deadline = Instant::now() + ACK_WAIT;
    let mut best: Option<u64> = None;
    let mut snapshots = 0;
    loop {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err(format!(
                "{ctx}: timed out after {ACK_WAIT:?} waiting for a snapshot acknowledging movement seq {seq}; highest last_processed_seq seen {best:?} in {snapshots} snapshot(s); errors {:?}",
                errors(&out)
            ));
        }
        match c.recv_json(remaining).await {
            Ok(Some(v)) => {
                let acked = ty(&v) == "WorldSnapshot"
                    && snapshot_has(&v, entity)
                    && v.get("last_processed_seq")
                        .and_then(|s| s.as_u64())
                        .is_some_and(|s| {
                            best = Some(best.map_or(s, |b| b.max(s)));
                            s >= u64::from(seq)
                        });
                if ty(&v) == "WorldSnapshot" && snapshot_has(&v, entity) {
                    snapshots += 1;
                }
                out.push(v);
                if acked {
                    return Ok(out);
                }
            }
            Ok(None) => return Err(format!("{ctx}: connection closed waiting for movement ack")),
            Err(e) if e.starts_with("timed out") => continue,
            Err(e) => return Err(e),
        }
    }
}

/// Send a stationary MoveInput carrying `epoch` (forward 0, no turn) and return
/// its seq. Inputs rejected for a stale or missing epoch never reach the zone,
/// so they are never acknowledged; this probe is the equivalent ack. It is
/// queued behind the inputs under test, so once it is acknowledged those inputs
/// have been handled, and standing still it does not move the player.
async fn send_ack_probe(c: &mut HeadlessClient, epoch: u64) -> Res<u32> {
    let seq = c.next_move_seq();
    c.send_move_with_epoch(seq, 0, 0.0, false, Some(epoch))
        .await?;
    Ok(seq)
}

/// Collect frames until n vendor replies (EconomyResult or Error) arrived, then
/// run a Ping/Pong barrier.
async fn collect_vendor_replies(
    c: &mut HeadlessClient,
    n: usize,
    ctx: &str,
) -> Res<Vec<serde_json::Value>> {
    let mut out = Vec::new();
    let deadline = Instant::now() + WAIT;
    loop {
        let replies = out
            .iter()
            .filter(|f| ty(f) == "EconomyResult" || ty(f) == "Error")
            .count();
        if replies >= n {
            out.extend(ping_barrier(c).await?);
            return Ok(out);
        }
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err(format!(
                "{ctx}: expected {n} vendor replies, got {replies}; frames {:?} errors {:?}",
                out.iter().map(ty).collect::<Vec<_>>(),
                error_details(&out)
            ));
        }
        match c.recv_json(remaining).await {
            Ok(Some(v)) => out.push(v),
            Ok(None) => {
                return Err(format!(
                    "{ctx}: connection closed waiting for vendor replies"
                ))
            }
            Err(e) if e.starts_with("timed out") => continue,
            Err(e) => return Err(e),
        }
    }
}

fn snapshot_has(f: &serde_json::Value, entity: u64) -> bool {
    f.get("entities")
        .and_then(|e| e.as_array())
        .is_some_and(|list| {
            list.iter()
                .any(|e| e.get("entity_id").and_then(|i| i.as_u64()) == Some(entity))
        })
}

/// Close the connection and wait until the server closes its side (EOF), so the
/// account session is released before the next login.
async fn close_and_wait_eof(mut c: HeadlessClient, ctx: &str) -> Res<()> {
    c.shutdown_write().await?;
    let deadline = Instant::now() + Duration::from_secs(10);
    loop {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err(format!(
                "{ctx}: server did not close the connection after logout"
            ));
        }
        match c.recv_json(remaining).await {
            Ok(None) => return Ok(()),
            Ok(Some(_)) => continue,
            Err(e) if e.starts_with("timed out") => {
                return Err(format!(
                    "{ctx}: server did not close the connection after logout"
                ));
            }
            Err(e) => return Err(e),
        }
    }
}

/// Error frames as (code, request_id, message).
fn error_details(frames: &[serde_json::Value]) -> Vec<(String, Option<String>, String)> {
    frames
        .iter()
        .filter(|f| ty(f) == "Error")
        .map(|f| {
            (
                f.get("code")
                    .and_then(|c| c.as_str())
                    .unwrap_or("")
                    .to_string(),
                f.get("request_id")
                    .and_then(|r| r.as_str())
                    .map(str::to_string),
                f.get("message")
                    .and_then(|m| m.as_str())
                    .unwrap_or("")
                    .to_string(),
            )
        })
        .collect()
}

/// Gold and item counts from an InventorySync frame.
fn sync_contents(f: &serde_json::Value) -> (u64, BTreeMap<String, u64>) {
    let gold = f.get("gold").and_then(|g| g.as_u64()).unwrap_or(u64::MAX);
    let mut items = BTreeMap::new();
    if let Some(bag) = f.get("bag").and_then(|b| b.as_array()) {
        for slot in bag {
            if let (Some(id), Some(q)) = (
                slot.get("item_id").and_then(|i| i.as_str()),
                slot.get("quantity").and_then(|q| q.as_u64()),
            ) {
                *items.entry(id.to_string()).or_insert(0) += q;
            }
        }
    }
    (gold, items)
}

fn assets_contents(a: &Assets) -> (u64, BTreeMap<String, u64>) {
    let mut items = BTreeMap::new();
    for (id, q) in a.bag.values() {
        *items.entry(id.clone()).or_insert(0) += u64::from(*q);
    }
    (a.gold as u64, items)
}

/// The InventorySync that follows the EconomyResult for id must match the DB.
fn check_sync_matches(
    frames: &[serde_json::Value],
    id: &str,
    db_assets: &Assets,
    ctx: &str,
) -> Res<()> {
    let idx = frames
        .iter()
        .position(|f| {
            ty(f) == "EconomyResult" && f.get("request_id").and_then(|r| r.as_str()) == Some(id)
        })
        .ok_or_else(|| format!("{ctx}: no EconomyResult for {id}"))?;
    let sync = frames[idx + 1..]
        .iter()
        .find(|f| ty(f) == "InventorySync")
        .ok_or_else(|| format!("{ctx}: no InventorySync after EconomyResult for {id}"))?;
    let got = sync_contents(sync);
    let want = assets_contents(db_assets);
    if got != want {
        return Err(format!(
            "{ctx}: InventorySync after {id} shows gold {} items {:?}, DB has gold {} items {:?}",
            got.0, got.1, want.0, want.1
        ));
    }
    Ok(())
}

fn ty(v: &serde_json::Value) -> &str {
    v.get("type").and_then(|t| t.as_str()).unwrap_or("")
}

fn errors(frames: &[serde_json::Value]) -> Vec<(String, Option<u64>)> {
    frames
        .iter()
        .filter(|f| ty(f) == "Error")
        .map(|f| {
            (
                f.get("code")
                    .and_then(|c| c.as_str())
                    .unwrap_or("")
                    .to_string(),
                f.get("zone_epoch").and_then(|e| e.as_u64()),
            )
        })
        .collect()
}

/// Latest self position from snapshots in `frames`.
fn self_pos(frames: &[serde_json::Value], entity: u64) -> Option<(f64, f64)> {
    let mut pos = None;
    for f in frames.iter().filter(|f| ty(f) == "WorldSnapshot") {
        if let Some(list) = f.get("entities").and_then(|e| e.as_array()) {
            for e in list {
                if e.get("entity_id").and_then(|i| i.as_u64()) == Some(entity) {
                    let p = &e["position"];
                    pos = Some((
                        p["x"].as_f64().unwrap_or(0.0),
                        p["z"].as_f64().unwrap_or(0.0),
                    ));
                }
            }
        }
    }
    pos
}

fn dist(a: (f64, f64), b: (f64, f64)) -> f64 {
    ((a.0 - b.0).powi(2) + (a.1 - b.1).powi(2)).sqrt()
}

/// Create characters in an isolated server, stop it, seed, restart.
async fn setup_kingsmarket(label: &str, names: &[&str], gold: i64) -> Res<(TestServer, Vec<Who>)> {
    let mut server = TestServer::new(label)?;
    server.start().await?;
    let mut whos = Vec::new();
    for n in names {
        whos.push(create_who(&server.addr, n).await?);
    }
    server.stop().await?;
    for w in &whos {
        place(&server.db(), w.character_id, KINGSMARKET, 41.8, 12.0, gold)?;
    }
    server.start().await?;
    Ok((server, whos))
}

async fn with_server<F, Fut>(label: &str, f: F) -> Res<()>
where
    F: FnOnce(TestServer) -> Fut,
    Fut: std::future::Future<Output = (TestServer, Res<()>)>,
{
    let server = TestServer::new(label)?;
    let (mut server, result) = f(server).await;
    let stopped = server.stop().await;
    result.map_err(|e| format!("{e}\n--- test server log (tail) ---\n{}", server.tail()))?;
    stopped
}

// ---------------------------------------------------------------- handshake

async fn handshake_case(addr: &str) -> Res<()> {
    // An account that a rejected v11 connection must not leave logged in.
    let who = create_who(addr, "V12Handshake").await?;
    // v11 -> HelloReject
    let mut c = HeadlessClient::connect(addr).await?;
    c.send_json_exact(
        &serde_json::json!({"type":"Hello","protocol_version":11,"client_version":"qa-v11"}),
    )
    .await?;
    let reply = c
        .recv_json(WAIT)
        .await?
        .ok_or("server closed without replying to v11 Hello")?;
    if ty(&reply) != "HelloReject"
        || reply.get("reason").and_then(|r| r.as_str()) != Some("unsupported_protocol_version")
        || reply.get("supported_version").and_then(|v| v.as_u64()) != Some(12)
    {
        return Err(format!(
            "v11 Hello: expected HelloReject unsupported_protocol_version supported_version 12, got {reply}"
        ));
    }
    // The rejected v11 connection then tries to log in. It must be refused or
    // closed, and must not create a session.
    let wrote = c
        .send_json_exact(&serde_json::json!({
            "type": "AuthLogin", "email": who.email, "password": PASSWORD
        }))
        .await;
    match c.recv_json(WAIT).await {
        Ok(None) => {} // closed
        Ok(Some(v)) => match ty(&v) {
            "AuthReject" | "Error" | "HelloReject" => {
                println!("    rejected v11 connection: login refused with {}", ty(&v))
            }
            _ => {
                return Err(format!(
                    "rejected v11 connection: expected login refusal or close, got {v}"
                ));
            }
        },
        Err(e)
            if e.contains("Connection reset")
                || e.contains("Broken pipe")
                || e.contains("unexpected end of file") => {}
        Err(e) => {
            return Err(format!(
                "rejected v11 connection: expected login refusal or close, got {e} (write: {wrote:?})"
            ));
        }
    }
    // Keep the rejected connection until the fresh v12 login has entered the
    // world, so closing it here cannot hide a session it left behind.
    let _rejected_v11 = c;
    // The rejected v11 connection must leave no session: a fresh v12 login for
    // the same account succeeds without account_already_logged_in.
    let mut c = HeadlessClient::connect(addr).await?;
    c.handshake().await?;
    c.login_account(&who.email, PASSWORD).await.map_err(|e| {
        format!(
            "v12 login after a rejected v11 connection failed (rejected v11 left a session?): {e}"
        )
    })?;
    // LoginOk.transfer_epoch must be present on the wire and equal 0 (the typed
    // client defaults a missing field to 0, so inspect the raw JSON).
    c.send(&ClientMessage::CharacterEnterWorld {
        character_id: who.character_id,
    })
    .await?;
    let deadline = Instant::now() + WAIT;
    let login_ok = loop {
        let remaining = deadline.saturating_duration_since(Instant::now());
        let v = c
            .recv_json(remaining)
            .await
            .map_err(|e| format!("waiting for LoginOk: {e}"))?
            .ok_or("closed waiting for LoginOk")?;
        if ty(&v) == "LoginOk" {
            break v;
        }
        if ty(&v) == "Error" || ty(&v) == "AuthReject" {
            return Err(format!("CharacterEnterWorld failed: {v}"));
        }
    };
    match login_ok.get("transfer_epoch") {
        Some(e) if e.as_u64() == Some(0) => {}
        Some(e) => return Err(format!("LoginOk.transfer_epoch should be 0, got {e}")),
        None => return Err(format!("LoginOk is missing transfer_epoch: {login_ok}")),
    }
    let _ = ping_barrier(&mut c).await?;
    close_and_wait_eof(c, "handshake").await
}

pub async fn handshake() -> Res<()> {
    with_server("handshake", |mut s| async move {
        let r = async {
            s.start().await?;
            handshake_case(&s.addr.clone()).await
        }
        .await;
        (s, r)
    })
    .await
}

// ------------------------------------------------------------- stale epoch

/// Walk to the Zone 1 portal and transfer; returns the new epoch.
async fn transfer_to_zone_2(c: &mut HeadlessClient, entity: u64) -> Res<u64> {
    c.walk_within_range(entity, ZONE_1_PORTAL_POS, 3.5, 280)
        .await
        .map_err(|e| format!("walk to Zone 1 portal: {e}"))?;
    c.use_portal(PORTAL_Z1_TO_Z2).await?;
    let deadline = Instant::now() + WAIT;
    loop {
        let remaining = deadline.saturating_duration_since(Instant::now());
        let v = c
            .recv_json(remaining)
            .await
            .map_err(|e| format!("waiting for ZoneTransfer: {e}"))?
            .ok_or("closed waiting for ZoneTransfer")?;
        if ty(&v) == "ZoneTransfer" {
            if v.get("to_zone_id").and_then(|z| z.as_u64()) != Some(2) {
                return Err(format!("unexpected ZoneTransfer {v}"));
            }
            if v.get("transfer_reason").and_then(|r| r.as_str()) != Some("portal") {
                return Err(format!("ZoneTransfer missing transfer_reason=portal: {v}"));
            }
            let epoch = v
                .get("transfer_epoch")
                .and_then(|e| e.as_u64())
                .ok_or_else(|| format!("ZoneTransfer missing transfer_epoch: {v}"))?;
            if v.get("last_processed_seq")
                .and_then(|s| s.as_u64())
                .is_none()
            {
                return Err(format!("ZoneTransfer missing last_processed_seq: {v}"));
            }
            if epoch == 0 {
                return Err(format!("transfer_epoch did not advance: {v}"));
            }
            // The client is "loaded": acknowledge.
            c.send(&ClientMessage::ZoneTransferReady {
                transfer_epoch: epoch,
            })
            .await?;
            return Ok(epoch);
        }
    }
}

async fn setup_zone1_portal(label: &str, name: &str) -> Res<(TestServer, Who)> {
    let mut server = TestServer::new(label)?;
    server.start().await?;
    let who = create_who(&server.addr, name).await?;
    server.stop().await?;
    place(
        &server.db(),
        who.character_id,
        1,
        ZONE_1_PORTAL_POS.x as f64,
        ZONE_1_PORTAL_POS.z as f64 + 1.0,
        0,
    )?;
    server.start().await?;
    Ok((server, who))
}

pub async fn stale_epoch() -> Res<()> {
    let (server, who) = setup_zone1_portal("stale", "V12Stale").await?;
    let mut server = server;
    let result = stale_epoch_body(&server.addr, &who).await;
    finish(&mut server, result).await
}

async fn stale_epoch_body(addr: &str, who: &Who) -> Res<()> {
    let s = addr;
    {
        let who = who.clone();
        let (mut c, entity) = enter(s, &who).await?;
        if c.zone_epoch() != 0 {
            return Err(format!(
                "LoginOk epoch should start at 0, got {}",
                c.zone_epoch()
            ));
        }
        let _ = ping_barrier(&mut c).await?;
        let epoch = transfer_to_zone_2(&mut c, entity).await?;
        let _ = collect_snapshots(&mut c, entity, 1, "after transfer").await?;
        if c.zone_epoch() != epoch {
            return Err(format!(
                "client epoch {} != transfer_epoch {epoch}",
                c.zone_epoch()
            ));
        }
        let old = epoch - 1;

        // 1. Stale TargetSelect -> stale_state carrying the current epoch.
        c.send_json_exact(
            &serde_json::json!({"type":"TargetSelect","zone_epoch":old,"target_id":null}),
        )
        .await?;
        let frames = collect_vendor_reply(&mut c, "stale TargetSelect").await?;
        let errs = errors(&frames);
        if !errs
            .iter()
            .any(|(code, e)| code == "stale_state" && *e == Some(epoch))
        {
            return Err(format!(
                "stale TargetSelect (zone_epoch {old}): expected Error stale_state with zone_epoch {epoch}, got errors {errs:?}"
            ));
        }

        // 2. Stale MoveInput -> silently dropped, position not applied.
        let before = collect_snapshots(&mut c, entity, 1, "before stale move").await?;
        let p0 = self_pos(&before, entity).ok_or("no snapshot before stale move")?;
        let seq = c.next_move_seq();
        for i in 0..10 {
            c.send_move_with_epoch(seq + i, 1, 0.0, true, Some(old))
                .await?;
        }
        // Stale inputs are never acknowledged, so follow them with a stationary
        // current-epoch probe and wait until a snapshot acknowledges the probe.
        let probe = send_ack_probe(&mut c, epoch).await?;
        let frames = collect_until_acked(&mut c, entity, probe, "after stale MoveInput").await?;
        let errs = errors(&frames);
        if !errs.is_empty() {
            return Err(format!(
                "stale MoveInput: expected silent drop, got errors {errs:?}"
            ));
        }
        let p1 = self_pos(&frames, entity).ok_or(
            "stale MoveInput: no snapshot arrived afterwards; cannot confirm the position",
        )?;
        if dist(p0, p1) > 0.05 {
            return Err(format!(
                "stale MoveInput (zone_epoch {old}) was applied: moved {:.3} m from {p0:?} to {p1:?}",
                dist(p0, p1)
            ));
        }
        // Control: current-epoch movement does move (proves the input itself was valid).
        let seq = c.next_move_seq();
        for i in 0..10 {
            c.send_move_with_epoch(seq + i, 1, 0.0, true, Some(epoch))
                .await?;
        }
        let seq = c.next_move_seq();
        c.send_move_with_epoch(seq, 0, 0.0, true, Some(epoch))
            .await?;
        // `seq` is the stop input sent last: the control's final seq.
        let frames = collect_until_acked(&mut c, entity, seq, "control move").await?;
        let p2 = self_pos(&frames, entity)
            .ok_or("control: no snapshot arrived after current-epoch MoveInput")?;
        if dist(p1, p2) < 0.5 {
            return Err(format!(
                "control: current-epoch MoveInput did not move the player ({p1:?} -> {p2:?}); stale-move check inconclusive"
            ));
        }
        close_and_wait_eof(c, "stale epoch").await
    }
}

async fn finish(server: &mut TestServer, result: Res<()>) -> Res<()> {
    let stopped = server.stop().await;
    result.map_err(|e| format!("{e}\n--- test server log (tail) ---\n{}", server.tail()))?;
    stopped
}

// ------------------------------------------------------------- epoch filter

pub async fn epoch_filter() -> Res<()> {
    let (mut server, who) = setup_zone1_portal("filter", "V12Filter").await?;
    let result = epoch_filter_body(&server.addr, &who).await;
    finish(&mut server, result).await
}

async fn epoch_filter_body(addr: &str, who: &Who) -> Res<()> {
    let (mut c, entity) = enter(addr, who).await?;
    c.set_filter_inbound(true);
    let _ = ping_barrier(&mut c).await?;
    // Live check: every zone-scoped frame before the transfer carries epoch 0.
    let pre = collect_snapshots(&mut c, entity, 2, "pre-transfer").await?;
    if !pre.iter().any(|f| crate_zone_scoped(ty(f))) {
        return Err("no zone-scoped frames observed before ZoneTransfer".into());
    }
    for f in &pre {
        if crate_zone_scoped(ty(f)) && f.get("zone_epoch").and_then(|e| e.as_u64()) != Some(0) {
            return Err(format!(
                "pre-transfer zone-scoped frame without zone_epoch 0: {f}"
            ));
        }
    }
    let epoch = transfer_to_zone_2(&mut c, entity).await?;
    let post = collect_snapshots(&mut c, entity, 2, "post-transfer").await?;
    let mut post_scoped = 0;
    for f in &post {
        if crate_zone_scoped(ty(f)) {
            post_scoped += 1;
            if f.get("zone_epoch").and_then(|e| e.as_u64()) != Some(epoch) {
                return Err(format!(
                    "post-transfer zone-scoped frame does not carry zone_epoch {epoch}: {f}"
                ));
            }
        }
    }
    if post_scoped == 0 {
        return Err("no zone-scoped frames observed after ZoneTransfer".into());
    }
    if c.epoch_filter().current_epoch != epoch {
        return Err(format!(
            "filter model epoch {} != transfer_epoch {epoch}",
            c.epoch_filter().current_epoch
        ));
    }
    if !c.dropped_by_filter().is_empty() {
        return Err(format!(
            "filter dropped live current-epoch messages: {:?}",
            c.dropped_by_filter()
        ));
    }

    // Model: replay old-zone (epoch 0) frames as if they arrived after the transfer.
    let old = epoch - 1;
    let me = entity;
    let other = entity + 1_000_000;
    let mut failures = Vec::new();
    let mut expect =
        |label: &str, msg: serde_json::Value, want: Decision, c: &mut HeadlessClient| {
            let got = c.model_inbound(&msg);
            if got != want {
                failures.push(format!("{label}: expected {want:?}, got {got:?} for {msg}"));
            }
        };
    for t in [
        "Spawn",
        "Despawn",
        "WorldSnapshot",
        "CombatEvent",
        "LootSpawn",
        "LootDespawn",
        "WorldObjectSync",
        "WorldObjectUpdate",
        "VendorCatalog",
        "NpcVoice",
    ] {
        expect(
            t,
            serde_json::json!({"type": t, "zone_epoch": old}),
            Decision::Drop,
            &mut c,
        );
        expect(t, serde_json::json!({"type": t}), Decision::Drop, &mut c);
        expect(
            t,
            serde_json::json!({"type": t, "zone_epoch": epoch}),
            Decision::Apply,
            &mut c,
        );
    }
    // Mixed with an epoch: treated as zone-scoped.
    expect(
        "other EquipmentUpdate old",
        serde_json::json!({"type":"EquipmentUpdate","entity_id":other,"zone_epoch":old}),
        Decision::Drop,
        &mut c,
    );
    expect(
        "say old",
        serde_json::json!({"type":"ChatBroadcast","channel":"say","zone_epoch":old}),
        Decision::Drop,
        &mut c,
    );
    expect(
        "zone Error old",
        serde_json::json!({"type":"Error","code":"sold_out","zone_epoch":old}),
        Decision::Drop,
        &mut c,
    );
    expect(
        "station CraftRecipesSync old",
        serde_json::json!({"type":"CraftRecipesSync","zone_epoch":old}),
        Decision::Drop,
        &mut c,
    );
    expect(
        "zone Error current",
        serde_json::json!({"type":"Error","code":"sold_out","zone_epoch":epoch}),
        Decision::Apply,
        &mut c,
    );
    // Mixed without an epoch: rejected only when the fields show an epoch was required.
    expect(
        "other EquipmentUpdate no epoch",
        serde_json::json!({"type":"EquipmentUpdate","entity_id":other}),
        Decision::DropWarn,
        &mut c,
    );
    expect(
        "own EquipmentUpdate no epoch",
        serde_json::json!({"type":"EquipmentUpdate","entity_id":me}),
        Decision::Apply,
        &mut c,
    );
    for ch in ["say", "yell", "zone", "npc"] {
        expect(
            ch,
            serde_json::json!({"type":"ChatBroadcast","channel":ch}),
            Decision::DropWarn,
            &mut c,
        );
    }
    for ch in ["party", "guild", "system"] {
        expect(
            ch,
            serde_json::json!({"type":"ChatBroadcast","channel":ch}),
            Decision::Apply,
            &mut c,
        );
    }
    expect(
        "login CraftRecipesSync",
        serde_json::json!({"type":"CraftRecipesSync"}),
        Decision::Apply,
        &mut c,
    );
    expect(
        "account Error",
        serde_json::json!({"type":"Error","code":"bad_message"}),
        Decision::Apply,
        &mut c,
    );
    // Account-level always applies.
    for t in [
        "InventorySync",
        "EconomyResult",
        "QuestSync",
        "ProgressionUpdate",
        "WorldTimeSync",
    ] {
        expect(t, serde_json::json!({"type": t}), Decision::Apply, &mut c);
    }
    if !failures.is_empty() {
        return Err(format!("§8.4 filter mismatches:\n{}", failures.join("\n")));
    }
    close_and_wait_eof(c, "epoch filter").await
}

fn crate_zone_scoped(t: &str) -> bool {
    matches!(
        t,
        "Spawn"
            | "Despawn"
            | "WorldSnapshot"
            | "CombatEvent"
            | "LootSpawn"
            | "LootDespawn"
            | "WorldObjectSync"
            | "WorldObjectUpdate"
            | "VendorCatalog"
            | "NpcVoice"
    )
}

// --------------------------------------------------------- vendor request_id

/// Send a buy and wait for its EconomyResult/Error and the following InventorySync.
async fn buy(
    c: &mut HeadlessClient,
    item: &str,
    quantity: u32,
    request_id: &str,
) -> Res<Vec<serde_json::Value>> {
    c.vendor_buy_with_id(ODETTE, item, quantity, request_id)
        .await?;
    collect_vendor_reply(
        c,
        &format!("VendorBuy {item} x{quantity} request_id {request_id}"),
    )
    .await
}

fn economy_results(frames: &[serde_json::Value]) -> Vec<(String, String)> {
    frames
        .iter()
        .filter(|f| ty(f) == "EconomyResult")
        .map(|f| {
            (
                f.get("request_id")
                    .and_then(|r| r.as_str())
                    .unwrap_or("")
                    .to_string(),
                f.get("status")
                    .and_then(|r| r.as_str())
                    .unwrap_or("")
                    .to_string(),
            )
        })
        .collect()
}

/// EconomyResult must be followed by InventorySync.
fn check_result_then_sync(frames: &[serde_json::Value], id: &str, ctx: &str) -> Res<()> {
    let idx = frames
        .iter()
        .position(|f| {
            ty(f) == "EconomyResult" && f.get("request_id").and_then(|r| r.as_str()) == Some(id)
        })
        .ok_or_else(|| {
            format!(
                "{ctx}: no EconomyResult for {id}; got {:?}",
                frames.iter().map(ty).collect::<Vec<_>>()
            )
        })?;
    if frames[idx].get("status").and_then(|s| s.as_str()) != Some("ok") {
        return Err(format!(
            "{ctx}: EconomyResult status not ok: {}",
            frames[idx]
        ));
    }
    if frames[idx].get("zone_epoch").is_some() {
        return Err(format!(
            "{ctx}: account-level EconomyResult carried zone_epoch: {}",
            frames[idx]
        ));
    }
    if !frames[idx + 1..].iter().any(|f| ty(f) == "InventorySync") {
        return Err(format!(
            "{ctx}: EconomyResult for {id} was not followed by InventorySync; got {:?}",
            frames.iter().map(ty).collect::<Vec<_>>()
        ));
    }
    Ok(())
}

pub async fn vendor_request_id() -> Res<()> {
    let (mut server, whos) = setup_kingsmarket("reqid", &["V12ReqId"], 1000).await?;
    let who = whos[0].clone();
    let db = server.db();
    let result = vendor_request_id_body(&mut server, &who, &db).await;
    finish(&mut server, result).await
}

async fn vendor_request_id_body(server: &mut TestServer, who: &Who, db: &Path) -> Res<()> {
    let addr = server.addr.clone();
    let addr = addr.as_str();
    let (mut c, _) = enter(addr, who).await?;
    let _ = ping_barrier(&mut c).await?;

    // First buy: 1 potion for 8 gold.
    let frames = buy(&mut c, POTION, 1, "v12-req-a").await?;
    check_result_then_sync(&frames, "v12-req-a", "initial buy")?;
    let a1 = read_assets(db, who.character_id)?;
    check_sync_matches(&frames, "v12-req-a", &a1, "initial buy")?;
    if a1.gold != 1000 - POTION_PRICE as i64 || count_item(&a1, POTION) != 1 {
        return Err(format!(
            "initial buy: expected gold 992 and 1 potion, got {a1:?}"
        ));
    }

    // Identical retry with the same id: stored result replayed, charged once.
    let frames = buy(&mut c, POTION, 1, "v12-req-a").await?;
    check_result_then_sync(&frames, "v12-req-a", "identical retry")?;
    let a2 = read_assets(db, who.character_id)?;
    check_sync_matches(&frames, "v12-req-a", &a2, "identical retry")?;
    if a2 != a1 {
        return Err(format!(
            "identical retry of request_id v12-req-a changed assets: before {a1:?}, after {a2:?}"
        ));
    }

    // Same id, different payload (quantity 2): bad_message, nothing changes.
    let frames = buy(&mut c, POTION, 2, "v12-req-a").await?;
    let errs = errors(&frames);
    if !errs.iter().any(|(code, _)| code == "bad_message") {
        return Err(format!(
            "request_id v12-req-a reused with quantity 2: expected bad_message, got errors {errs:?}, results {:?}",
            economy_results(&frames)
        ));
    }
    let a3 = read_assets(db, who.character_id)?;
    if a3 != a1 {
        return Err(format!(
            "conflicting request_id reuse changed assets: {a1:?} -> {a3:?}"
        ));
    }
    // Same id, different item.
    let frames = buy(&mut c, SALVE, 1, "v12-req-a").await?;
    let errs = errors(&frames);
    if !errs.iter().any(|(code, _)| code == "bad_message") {
        return Err(format!(
            "request_id v12-req-a reused with a different item: expected bad_message, got {errs:?}"
        ));
    }
    let a4 = read_assets(db, who.character_id)?;
    if a4 != a1 {
        return Err(format!(
            "conflicting request_id reuse (item) changed assets: {a1:?} -> {a4:?}"
        ));
    }

    // Sell with its own id, then retry it.
    let slot = a1
        .bag
        .iter()
        .find(|(_, (id, _))| id == POTION)
        .map(|(s, _)| *s)
        .ok_or("potion missing from bag")?;
    c.vendor_sell_with_id(ODETTE, slot, 1, "v12-sell-a").await?;
    let frames = collect_vendor_reply(&mut c, "sell").await?;
    check_result_then_sync(&frames, "v12-sell-a", "sell")?;
    let s1 = read_assets(db, who.character_id)?;
    check_sync_matches(&frames, "v12-sell-a", &s1, "sell")?;
    if count_item(&s1, POTION) != 0 || s1.gold <= a1.gold {
        return Err(format!(
            "sell: expected potion sold and gold increased, got {s1:?}"
        ));
    }
    c.vendor_sell_with_id(ODETTE, slot, 1, "v12-sell-a").await?;
    let frames = collect_vendor_reply(&mut c, "sell retry").await?;
    check_result_then_sync(&frames, "v12-sell-a", "sell retry")?;
    let s2 = read_assets(db, who.character_id)?;
    check_sync_matches(&frames, "v12-sell-a", &s2, "sell retry")?;
    if s2 != s1 {
        return Err(format!(
            "identical sell retry changed assets: {s1:?} -> {s2:?}"
        ));
    }

    // Relog, then retry the original buy id: must replay, not charge again.
    close_and_wait_eof(c, "before relog").await?;
    let (mut c, _) = enter(addr, who).await?;
    let _ = ping_barrier(&mut c).await?;
    let frames = buy(&mut c, POTION, 1, "v12-req-a").await?;
    check_result_then_sync(&frames, "v12-req-a", "identical retry after relog")?;
    check_sync_matches(
        &frames,
        "v12-req-a",
        &read_assets(db, who.character_id)?,
        "identical retry after relog",
    )?;
    let r1 = read_assets(db, who.character_id)?;
    if r1 != s1 {
        return Err(format!(
            "retry of request_id v12-req-a after relog was applied again: before {s1:?}, after {r1:?}"
        ));
    }

    // Zone change: log out, place the character next to the Kingsmarket -> Zone 1
    // portal (avoids a long walk across Kingsmarket), log back
    // in and use the portal.
    close_and_wait_eof(c, "before zone change").await?;
    server.stop().await?;
    place(db, who.character_id, KINGSMARKET, -14.0, 60.5, r1.gold)?;
    server.start().await?;
    let addr = server.addr.clone();
    let addr = addr.as_str();
    let (mut c, _) = enter(addr, who).await?;
    let _ = ping_barrier(&mut c).await?;
    let old_epoch = c.zone_epoch();
    c.use_portal("portal_z3_to_z1").await?;
    let deadline = Instant::now() + WAIT;
    let mut new_epoch = None;
    while Instant::now() < deadline {
        let remaining = deadline.saturating_duration_since(Instant::now());
        let v = c
            .recv_json(remaining)
            .await
            .map_err(|e| format!("waiting for ZoneTransfer to Zone 1: {e}"))?
            .ok_or("closed waiting for ZoneTransfer to Zone 1")?;
        if ty(&v) == "ZoneTransfer" {
            if v.get("to_zone_id").and_then(|z| z.as_u64()) != Some(1) {
                return Err(format!("unexpected ZoneTransfer {v}"));
            }
            new_epoch = v.get("transfer_epoch").and_then(|e| e.as_u64());
            break;
        }
    }
    let new_epoch = new_epoch.ok_or("no ZoneTransfer to Zone 1")?;
    c.send(&ClientMessage::ZoneTransferReady {
        transfer_epoch: new_epoch,
    })
    .await?;
    let _ = ping_barrier(&mut c).await?;
    if c.zone_epoch() != new_epoch || new_epoch == 0 {
        return Err(format!(
            "after zone change client epoch {} != transfer_epoch {new_epoch}",
            c.zone_epoch()
        ));
    }
    if new_epoch == old_epoch {
        return Err(format!(
            "zone change did not advance epoch (still {old_epoch})"
        ));
    }
    // A retry carrying the OLD epoch must be rejected as stale_state (echoing
    // request_id) before any request_id replay is considered.
    c.send_json_exact(&serde_json::json!({
        "type": "VendorBuy", "zone_epoch": old_epoch, "npc_entity_id": ODETTE,
        "item_id": POTION, "quantity": 1, "request_id": "v12-req-a"
    }))
    .await?;
    let frames = collect_vendor_reply(&mut c, "stale-epoch retry after zone change").await?;
    let details = error_details(&frames);
    let first_reply = frames
        .iter()
        .find(|f| ty(f) == "Error" || ty(f) == "EconomyResult")
        .cloned()
        .unwrap_or(serde_json::Value::Null);
    if ty(&first_reply) != "Error"
        || first_reply.get("code").and_then(|c| c.as_str()) != Some("stale_state")
    {
        return Err(format!(
            "retry of request_id v12-req-a with old zone_epoch {old_epoch} after zone change (current {new_epoch}): expected Error stale_state before any replay, got {first_reply}; errors {details:?}, results {:?}",
            economy_results(&frames)
        ));
    }
    if first_reply.get("request_id").and_then(|r| r.as_str()) != Some("v12-req-a") {
        return Err(format!(
            "stale_state for retry with old zone_epoch did not echo request_id v12-req-a: {first_reply}"
        ));
    }
    if !economy_results(&frames).is_empty() {
        return Err(format!(
            "retry with old zone_epoch {old_epoch} was replayed: {:?}",
            economy_results(&frames)
        ));
    }
    let z0 = read_assets(db, who.character_id)?;
    if z0 != r1 {
        return Err(format!(
            "retry with old zone_epoch changed assets: before {r1:?}, after {z0:?}"
        ));
    }

    // Retry with the current epoch: recorded result replayed, charged once.
    let frames = buy(&mut c, POTION, 1, "v12-req-a").await?;
    check_result_then_sync(&frames, "v12-req-a", "identical retry after zone change")?;
    check_sync_matches(
        &frames,
        "v12-req-a",
        &read_assets(db, who.character_id)?,
        "identical retry after zone change",
    )?;
    let z1 = read_assets(db, who.character_id)?;
    if z1 != r1 {
        return Err(format!(
            "retry of request_id v12-req-a after a zone change was applied again: before {r1:?}, after {z1:?}"
        ));
    }
    // Conflicting reuse after the zone change is still rejected.
    let frames = buy(&mut c, POTION, 2, "v12-req-a").await?;
    let errs = errors(&frames);
    if !errs.iter().any(|(code, _)| code == "bad_message") {
        return Err(format!(
            "request_id v12-req-a reused with quantity 2 after zone change: expected bad_message, got errors {errs:?}, results {:?}",
            economy_results(&frames)
        ));
    }
    let z2 = read_assets(db, who.character_id)?;
    if z2 != r1 {
        return Err(format!(
            "conflicting request_id reuse after zone change altered assets: {r1:?} -> {z2:?}"
        ));
    }
    close_and_wait_eof(c, "vendor request_id").await
}

// ------------------------------------------------------------ missing epoch

pub async fn missing_epoch() -> Res<()> {
    let (mut server, whos) = setup_kingsmarket("noepoch", &["V12NoEpoch"], 1000).await?;
    let who = whos[0].clone();
    let db = server.db();
    let result = missing_epoch_body(&server.addr, &who, &db).await;
    finish(&mut server, result).await
}

async fn missing_epoch_body(addr: &str, who: &Who, db: &Path) -> Res<()> {
    let (mut c, entity) = enter(addr, who).await?;
    let _ = ping_barrier(&mut c).await?;
    let before = read_assets(db, who.character_id)?;
    let mut failures = Vec::new();

    // VendorBuy without zone_epoch: bad_message, gold and bags unchanged.
    c.send_json_exact(&serde_json::json!({
        "type": "VendorBuy", "npc_entity_id": ODETTE, "item_id": POTION,
        "quantity": 1, "request_id": "v12-noepoch-buy"
    }))
    .await?;
    let frames = collect_vendor_reply(&mut c, "VendorBuy without zone_epoch").await?;
    let errs = errors(&frames);
    let after = read_assets(db, who.character_id)?;
    if !error_details(&frames)
        .iter()
        .any(|(code, rid, _)| code == "bad_message" && rid.as_deref() == Some("v12-noepoch-buy"))
    {
        failures.push(format!(
            "VendorBuy without zone_epoch: expected Error bad_message echoing request_id v12-noepoch-buy, got {:?}",
            error_details(&frames)
        ));
    }
    if !errs.iter().any(|(code, _)| code == "bad_message") {
        failures.push(format!(
            "VendorBuy without zone_epoch: expected Error bad_message, got errors {errs:?}, EconomyResult {:?}",
            economy_results(&frames)
        ));
    }
    if after != before {
        failures.push(format!(
            "VendorBuy without zone_epoch changed state: before {before:?}, after {after:?}"
        ));
    }

    // Other non-movement gameplay commands without zone_epoch: bad_message.
    // say/yell are rejected as unsupported channels with bad_message, so they
    // would pass even if the epoch check broke. Use zone chat, which the server
    // accepts when the epoch is present, and require the epoch-specific message.
    for msg in [
        serde_json::json!({"type":"TargetSelect","target_id":null}),
        serde_json::json!({"type":"VendorCatalogRequest","npc_entity_id":ODETTE}),
        serde_json::json!({"type":"EmoteSit"}),
        serde_json::json!({"type":"ChatSend","channel":"zone","text":"no epoch"}),
    ] {
        c.send_json_exact(&msg).await?;
        let mut frames = Vec::new();
        let deadline = Instant::now() + WAIT;
        while !frames.iter().any(|f| ty(f) == "Error") {
            let remaining = deadline.saturating_duration_since(Instant::now());
            if remaining.is_zero() {
                break;
            }
            match c.recv_json(remaining).await {
                Ok(Some(v)) => frames.push(v),
                Ok(None) => return Err(format!("closed waiting for reply to {msg}")),
                Err(e) if e.starts_with("timed out") => break,
                Err(e) => return Err(e),
            }
        }
        frames.extend(ping_barrier(&mut c).await?);
        let details = error_details(&frames);
        if !details
            .iter()
            .any(|(code, _, m)| code == "bad_message" && m.contains("requires zone_epoch"))
        {
            failures.push(format!(
                "{msg} without zone_epoch: expected Error bad_message mentioning \"requires zone_epoch\", got errors {details:?}; replies {:?}",
                frames.iter().map(ty).collect::<Vec<_>>()
            ));
        }
        if frames.iter().any(|f| ty(f) == "ChatBroadcast") {
            failures.push(format!(
                "{msg} without zone_epoch was broadcast: {frames:?}"
            ));
        }
    }
    let after_cmds = read_assets(db, who.character_id)?;
    if after_cmds != before {
        failures.push(format!(
            "gameplay commands without zone_epoch changed state: before {before:?}, after {after_cmds:?}"
        ));
    }

    // MoveInput without zone_epoch: dropped silently, position unchanged.
    let snap = collect_snapshots(&mut c, entity, 1, "before epoch-less move").await?;
    let p0 = self_pos(&snap, entity).ok_or("no snapshot before epoch-less move")?;
    let seq = c.next_move_seq();
    for i in 0..10 {
        c.send_move_with_epoch(seq + i, 1, 0.0, true, None).await?;
    }
    // Epoch-less inputs are never acknowledged, so follow them with a
    // stationary probe carrying the current epoch and wait for its ack.
    let epoch_now = c.zone_epoch();
    let probe = send_ack_probe(&mut c, epoch_now).await?;
    let frames = collect_until_acked(&mut c, entity, probe, "after epoch-less move").await?;
    let errs = errors(&frames);
    if !errs.is_empty() {
        failures.push(format!(
            "MoveInput without zone_epoch: expected silent drop, got errors {errs:?}"
        ));
    }
    let p1 = self_pos(&frames, entity).ok_or(
        "MoveInput without zone_epoch: no snapshot arrived afterwards; cannot confirm the position",
    )?;
    if dist(p0, p1) > 0.05 {
        failures.push(format!(
            "MoveInput without zone_epoch was applied: moved {:.3} m from {p0:?} to {p1:?}",
            dist(p0, p1)
        ));
    }
    // Control with epoch.
    let seq = c.next_move_seq();
    for i in 0..10 {
        c.send_move_with_epoch(seq + i, 1, 0.0, true, Some(c.zone_epoch()))
            .await?;
    }
    let seq = c.next_move_seq();
    c.send_move_with_epoch(seq, 0, 0.0, true, Some(c.zone_epoch()))
        .await?;
    // `seq` is the stop input sent last: the control's final seq.
    let frames = collect_until_acked(&mut c, entity, seq, "control move with epoch").await?;
    let p2 = self_pos(&frames, entity)
        .ok_or("control: no snapshot arrived after MoveInput with zone_epoch")?;
    if dist(p1, p2) < 0.5 {
        failures.push(format!(
            "control: MoveInput with zone_epoch did not move ({p1:?} -> {p2:?}); epoch-less move check inconclusive"
        ));
    }
    let _ = close_and_wait_eof(c, "missing epoch").await;
    if failures.is_empty() {
        Ok(())
    } else {
        Err(failures.join("\n"))
    }
}

// ------------------------------------------------------------- migration

/// Schema of a real v6 database as written by the pre-#217 server (main @ 0098e28).
const V6_SCHEMA: &str = r#"
CREATE TABLE accounts (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    email TEXT NOT NULL,
    email_lower TEXT NOT NULL UNIQUE,
    password_hash TEXT NOT NULL,
    created_at INTEGER NOT NULL DEFAULT (unixepoch())
);
CREATE TABLE characters (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
    name_lower TEXT NOT NULL UNIQUE,
    name TEXT NOT NULL,
    class_id TEXT NOT NULL DEFAULT 'warrior',
    zone_id INTEGER NOT NULL DEFAULT 1,
    pos_x REAL NOT NULL DEFAULT 0.0,
    pos_y REAL NOT NULL DEFAULT 0.0,
    pos_z REAL NOT NULL DEFAULT 0.0,
    yaw REAL NOT NULL DEFAULT 0.0,
    hp INTEGER NOT NULL DEFAULT 130,
    max_hp INTEGER NOT NULL DEFAULT 130,
    level INTEGER NOT NULL DEFAULT 1,
    xp INTEGER NOT NULL DEFAULT 0,
    primary_color INTEGER NOT NULL DEFAULT 0,
    accent_color INTEGER NOT NULL DEFAULT 3,
    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
    updated_at INTEGER NOT NULL DEFAULT (unixepoch()),
    gold INTEGER NOT NULL DEFAULT 0,
    save_seq INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE character_inventory (
    character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
    slot         INTEGER NOT NULL CHECK (slot >= 0 AND slot < 16),
    item_id      TEXT    NOT NULL,
    quantity     INTEGER NOT NULL CHECK (quantity >= 1),
    PRIMARY KEY (character_id, slot)
);
CREATE TABLE character_equipment (
    character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
    equip_slot   TEXT    NOT NULL CHECK (equip_slot IN ('weapon','head','chest','trinket')),
    item_id      TEXT    NOT NULL,
    PRIMARY KEY (character_id, equip_slot)
);
CREATE TABLE character_quests (
    character_id INTEGER NOT NULL,
    quest_id     TEXT    NOT NULL,
    status       TEXT    NOT NULL,
    progress     INTEGER NOT NULL DEFAULT 0,
    updated_at   TEXT    NOT NULL,
    PRIMARY KEY (character_id, quest_id)
);
CREATE TABLE vendor_limited_stock (
    character_id     INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
    vendor_id        INTEGER NOT NULL,
    item_id          TEXT    NOT NULL,
    remaining        INTEGER NOT NULL,
    restock_at_unix  INTEGER NOT NULL,
    PRIMARY KEY (character_id, vendor_id, item_id)
);
PRAGMA user_version = 6;
"#;

fn user_version(db: &Path) -> Res<i64> {
    let conn = Connection::open(db).map_err(|e| format!("open {}: {e}", db.display()))?;
    conn.query_row("PRAGMA user_version", [], |r| r.get(0))
        .map_err(|e| format!("user_version: {e}"))
}

fn all_character_ids(db: &Path) -> Res<Vec<u64>> {
    let conn = Connection::open(db).map_err(|e| format!("open db: {e}"))?;
    let mut st = conn
        .prepare("SELECT id FROM characters ORDER BY id")
        .map_err(|e| e.to_string())?;
    let rows = st
        .query_map([], |r| r.get::<_, i64>(0))
        .map_err(|e| e.to_string())?;
    let mut out = Vec::new();
    for r in rows {
        out.push(r.map_err(|e| e.to_string())? as u64);
    }
    Ok(out)
}

pub async fn migration_v6_v7() -> Res<()> {
    let mut server = TestServer::new("migrate")?;
    let result = migration_body(&mut server).await;
    finish(&mut server, result).await
}

async fn migration_body(server: &mut TestServer) -> Res<()> {
    // Build the v6 copy on real disk, optionally from QA_V12_V6_TEMPLATE (a v6 DB
    // produced by the pre-#217 server); otherwise from the v6 schema fixture.
    let v6 = server.dir.join("copy-v6.db");
    match std::env::var_os("QA_V12_V6_TEMPLATE") {
        Some(tpl) => {
            println!(
                "    migration source: QA_V12_V6_TEMPLATE ({})",
                PathBuf::from(&tpl).display()
            );
            fs::copy(&tpl, &v6).map_err(|e| format!("copy v6 template: {e}"))?;
        }
        None => {
            println!(
                "    note: QA_V12_V6_TEMPLATE is not set; this migration run uses the reduced v6 SQL fixture, not a real v6 database from the pre-#217 server"
            );
            let conn = Connection::open(&v6).map_err(|e| format!("create v6: {e}"))?;
            conn.execute_batch(V6_SCHEMA)
                .map_err(|e| format!("v6 schema: {e}"))?;
            conn.execute_batch(
                "INSERT INTO accounts (id, email, email_lower, password_hash) VALUES
                   (1, 'v6a@qa.aethervale.test', 'v6a@qa.aethervale.test', 'x'),
                   (2, 'v6b@qa.aethervale.test', 'v6b@qa.aethervale.test', 'x');
                 INSERT INTO characters (id, account_id, name, name_lower, gold, save_seq, zone_id) VALUES
                   (1, 1, 'V6Hero', 'v6hero', 12345, 5, 1),
                   (2, 1, 'V6Rich', 'v6rich', 9999999, 9, 3),
                   (3, 2, 'V6Broke', 'v6broke', 0, 0, 2);
                 INSERT INTO character_inventory (character_id, slot, item_id, quantity) VALUES
                   (1, 0, 'wolf_pelt', 3), (1, 1, 'minor_healing_potion', 7), (1, 5, 'basalt_shard', 20),
                   (2, 0, 'ashen_iron_greatsword', 1), (2, 2, 'silverleaf_salve', 4);
                 INSERT INTO character_equipment (character_id, equip_slot, item_id) VALUES
                   (1, 'weapon', 'iron_broadsword'), (2, 'head', 'linen_cap');
                 INSERT INTO vendor_limited_stock VALUES (2, 1000200, 'ashen_iron_greatsword', 2, 1700000000);",
            )
            .map_err(|e| format!("seed v6: {e}"))?;
        }
    }
    let v = user_version(&v6)?;
    if v != 6 {
        return Err(format!(
            "source copy is not a v6 database (user_version {v})"
        ));
    }
    let ids = all_character_ids(&v6)?;
    if ids.is_empty() {
        return Err("v6 copy has no characters".into());
    }
    let mut before = BTreeMap::new();
    for id in &ids {
        before.insert(*id, read_assets(&v6, *id)?);
    }
    let stock_before = stock_rows(&v6)?;

    server.start_with_db(&v6).await?;
    // Give startup migration time to settle, then stop cleanly.
    tokio::time::sleep(Duration::from_millis(300)).await;
    server.stop().await?;

    let v = user_version(&v6)?;
    if v != 7 {
        return Err(format!(
            "after starting the v12 server, user_version is {v}, expected 7"
        ));
    }
    let mut diffs = Vec::new();
    for id in &ids {
        let after = read_assets(&v6, *id)?;
        if after != before[id] {
            diffs.push(format!(
                "character {id}: before {:?}, after {after:?}",
                before[id]
            ));
        }
    }
    let stock_after = stock_rows(&v6)?;
    if stock_after != stock_before {
        diffs.push(format!(
            "vendor_limited_stock changed: before {stock_before:?}, after {stock_after:?}"
        ));
    }
    let bak = PathBuf::from(format!("{}.pre-v7.bak", v6.display()));
    if !bak.is_file() {
        diffs.push(format!("pre-v7 backup {} was not created", bak.display()));
    } else if user_version(&bak)? != 6 {
        diffs.push("pre-v7 backup is not at user_version 6".into());
    }
    if diffs.is_empty() {
        println!(
            "    migrated {} character(s) v6 -> v7 with identical gold, bags and equipment",
            ids.len()
        );
        Ok(())
    } else {
        Err(diffs.join("\n"))
    }
}

type StockRow = (i64, i64, String, i64, i64);

fn stock_rows(db: &Path) -> Res<Vec<StockRow>> {
    let conn = Connection::open(db).map_err(|e| format!("open db: {e}"))?;
    let mut st = conn
        .prepare("SELECT character_id, vendor_id, item_id, remaining, restock_at_unix FROM vendor_limited_stock ORDER BY 1, 2, 3")
        .map_err(|e| e.to_string())?;
    let rows = st
        .query_map([], |r| {
            Ok((r.get(0)?, r.get(1)?, r.get(2)?, r.get(3)?, r.get(4)?))
        })
        .map_err(|e| e.to_string())?;
    let mut out = Vec::new();
    for r in rows {
        out.push(r.map_err(|e| e.to_string())?);
    }
    Ok(out)
}

// ----------------------------------------------------------------------- D1

pub async fn d1_competing_buys() -> Res<()> {
    let (mut server, whos) =
        setup_kingsmarket("d1", &["V12DOneA", "V12DOneB", "V12DOneC"], 2000).await?;
    let db = server.db();
    // Leave exactly one silverleaf_salve in each character's per-player limited stock.
    db_exec(&db, |c| {
        for w in &whos {
            c.execute(
                "INSERT OR REPLACE INTO vendor_limited_stock (character_id, vendor_id, item_id, remaining, restock_at_unix) VALUES (?1, ?2, ?3, 1, ?4)",
                params![w.character_id as i64, ODETTE as i64, SALVE, now_unix() + 800],
            )?;
        }
        Ok(())
    })?;
    let result = d1_body(&server.addr, &whos, &db).await;
    finish(&mut server, result).await
}

fn now_unix() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_secs() as i64
}

fn stock_remaining(db: &Path, id: u64) -> Res<Option<i64>> {
    let conn = Connection::open(db).map_err(|e| format!("open db: {e}"))?;
    conn.query_row(
        "SELECT remaining FROM vendor_limited_stock WHERE character_id = ?1 AND vendor_id = ?2 AND item_id = ?3",
        params![id as i64, ODETTE as i64, SALVE],
        |r| r.get(0),
    )
    .map(Some)
    .or_else(|e| match e {
        rusqlite::Error::QueryReturnedNoRows => Ok(None),
        e => Err(format!("stock: {e}")),
    })
}

async fn d1_body(addr: &str, whos: &[Who], db: &Path) -> Res<()> {
    let mut failures = Vec::new();

    // Case 1: one character sends two buys of its last limited unit back to back
    // (same tick), with different request ids.
    {
        let who = &whos[0];
        let (mut c, _) = enter(addr, who).await?;
        let _ = ping_barrier(&mut c).await?;
        let before = read_assets(db, who.character_id)?;
        c.vendor_buy_with_id(ODETTE, SALVE, 1, "d1-same-1").await?;
        c.vendor_buy_with_id(ODETTE, SALVE, 1, "d1-same-2").await?;
        let frames = collect_vendor_replies(&mut c, 2, "D1 same-connection replies").await?;
        check_one_winner(
            "same connection, same tick",
            &frames,
            &["d1-same-1", "d1-same-2"],
            &before,
            &read_assets(db, who.character_id)?,
            stock_remaining(db, who.character_id)?,
            &mut failures,
        );
        check_each_result_sync(
            &frames,
            &read_assets(db, who.character_id)?,
            "D1 same connection, same tick",
            &mut failures,
        );
        close_and_wait_eof(c, "D1 case 1").await?;
    }

    // Case 2: two connections. A character has one session, so the second login
    // is expected to be refused; record what happens, and if both sessions are
    // live, race them.
    {
        let who = &whos[1];
        let (mut a, _) = enter(addr, who).await?;
        let _ = ping_barrier(&mut a).await?;
        let mut b = HeadlessClient::connect(addr).await?;
        b.handshake().await?;
        let second = match b.login_account(&who.email, PASSWORD).await {
            Ok(_) => b.enter_world(who.character_id).await.map(|_| ()),
            Err(e) => Err(e),
        };
        match second {
            Ok(()) => {
                let before = read_assets(db, who.character_id)?;
                a.vendor_buy_with_id(ODETTE, SALVE, 1, "d1-two-a").await?;
                b.vendor_buy_with_id(ODETTE, SALVE, 1, "d1-two-b").await?;
                let frames_a = collect_vendor_reply(&mut a, "D1 two-connection reply a").await?;
                let frames_b = collect_vendor_reply(&mut b, "D1 two-connection reply b").await?;
                let mut frames = frames_a.clone();
                frames.extend(frames_b.iter().cloned());
                check_one_winner(
                    "two connections, same tick",
                    &frames,
                    &["d1-two-a", "d1-two-b"],
                    &before,
                    &read_assets(db, who.character_id)?,
                    stock_remaining(db, who.character_id)?,
                    &mut failures,
                );
                // "Followed by" only holds within one connection's stream.
                let after = read_assets(db, who.character_id)?;
                check_each_result_sync(&frames_a, &after, "D1 two connections, a", &mut failures);
                check_each_result_sync(&frames_b, &after, "D1 two connections, b", &mut failures);
            }
            Err(e) => {
                if !e.contains("account_already_logged_in") {
                    failures.push(format!(
                        "second simultaneous session for one account: expected account_already_logged_in, got: {e}"
                    ));
                } else {
                    println!(
                        "    second simultaneous session for one account refused with account_already_logged_in"
                    );
                }
            }
        }
        // Case 3 logs this character in again: wait until the old session is closed.
        close_and_wait_eof(a, "D1 case 2 session a").await?;
        let _ = b.shutdown_write().await;
    }

    // Case 3: two different characters, each with exactly 1 unit left of the same
    // limited item, buy it in the same tick. Limited stock is stored per character
    // (`vendor_limited_stock` PRIMARY KEY (character_id, vendor_id, item_id);
    // protocol/messages.md v0.11 "counted per player"), so the two players do not
    // share a last unit: both buys are expected to succeed, each charged once,
    // and each player's own stock goes to 0. The contended last-unit case is
    // Case 1 (one character, two buys).
    {
        let (mut x, _) = enter(addr, &whos[1]).await?;
        let (mut y, _) = enter(addr, &whos[2]).await?;
        let _ = ping_barrier(&mut x).await?;
        let _ = ping_barrier(&mut y).await?;
        let bx = read_assets(db, whos[1].character_id)?;
        let by = read_assets(db, whos[2].character_id)?;
        for who in [&whos[1], &whos[2]] {
            let st = stock_remaining(db, who.character_id)?;
            if st != Some(1) {
                failures.push(format!(
                    "two-player case: {} should start with 1 limited unit, got {st:?}",
                    who.character_id
                ));
            }
        }
        x.vendor_buy_with_id(ODETTE, SALVE, 1, "d1-x").await?;
        y.vendor_buy_with_id(ODETTE, SALVE, 1, "d1-y").await?;
        let fx = collect_vendor_reply(&mut x, "D1 player B reply").await?;
        let fy = collect_vendor_reply(&mut y, "D1 player C reply").await?;
        for (label, who, before, frames) in [
            ("player B", &whos[1], &bx, &fx),
            ("player C", &whos[2], &by, &fy),
        ] {
            let after = read_assets(db, who.character_id)?;
            let bought = count_item(&after, SALVE) as i64 - count_item(before, SALVE) as i64;
            let spent = before.gold - after.gold;
            let results = economy_results(frames);
            let ok = results.len();
            let want_id = if label == "player B" { "d1-x" } else { "d1-y" };
            if results
                .iter()
                .any(|(id, status)| id != want_id || status != "ok")
            {
                failures.push(format!(
                    "two-player same-tick buy: {label} expected EconomyResult request_id {want_id} status ok, got {results:?}"
                ));
            }
            println!(
                "    two-player same-tick buy: {label} bought {bought}, spent {spent}, EconomyResult count {ok}, errors {:?}",
                errors(frames)
            );
            let st = stock_remaining(db, who.character_id)?;
            if ok != 1 || bought != 1 || spent != SALVE_PRICE as i64 || st != Some(0) {
                failures.push(format!(
                    "two-player same-tick buy: {label} had its own last unit, so expected 1 EconomyResult, +1 salve, -{SALVE_PRICE} gold and stock 0; got {ok} EconomyResult, salves +{bought}, gold -{spent}, stock {st:?}, errors {:?}",
                    errors(frames)
                ));
            }
            if bought < 0 || spent != bought * SALVE_PRICE as i64 {
                failures.push(format!(
                    "two-player race: {label} gold/items inconsistent: bought {bought}, spent {spent}"
                ));
            }
            check_each_result_sync(
                frames,
                &after,
                &format!("two-player same-tick buy: {label}"),
                &mut failures,
            );
        }
        let _ = close_and_wait_eof(x, "D1 player B").await;
        let _ = close_and_wait_eof(y, "D1 player C").await;
    }

    if failures.is_empty() {
        Ok(())
    } else {
        Err(failures.join("\n"))
    }
}

/// Every EconomyResult in `frames` must be followed by an InventorySync, and
/// that sync's gold and items must match the character's DB state.
fn check_each_result_sync(
    frames: &[serde_json::Value],
    db_assets: &Assets,
    ctx: &str,
    failures: &mut Vec<String>,
) {
    let want = assets_contents(db_assets);
    for (i, f) in frames.iter().enumerate() {
        if ty(f) != "EconomyResult" {
            continue;
        }
        let id = f.get("request_id").and_then(|r| r.as_str()).unwrap_or("?");
        match frames[i + 1..].iter().find(|g| ty(g) == "InventorySync") {
            None => failures.push(format!(
                "{ctx}: EconomyResult {id} was not followed by InventorySync; frames after it {:?}",
                frames[i + 1..].iter().map(ty).collect::<Vec<_>>()
            )),
            Some(sync) => {
                let got = sync_contents(sync);
                if got != want {
                    failures.push(format!(
                        "{ctx}: InventorySync after EconomyResult {id} shows gold {} items {:?}, DB has gold {} items {:?}",
                        got.0, got.1, want.0, want.1
                    ));
                }
            }
        }
    }
}

fn check_one_winner(
    label: &str,
    frames: &[serde_json::Value],
    ids: &[&str; 2],
    before: &Assets,
    after: &Assets,
    stock: Option<i64>,
    failures: &mut Vec<String>,
) {
    let results = economy_results(frames);
    let wins = results.len();
    let errs = errors(frames);
    let details = error_details(frames);
    for (id, status) in &results {
        if !ids.contains(&id.as_str()) || status != "ok" {
            failures.push(format!(
                "D1 {label}: unexpected EconomyResult request_id {id:?} status {status:?}; expected one of {ids:?} with status ok"
            ));
        }
    }
    let bought = count_item(after, SALVE) as i64 - count_item(before, SALVE) as i64;
    let spent = before.gold - after.gold;
    println!(
        "    D1 {label}: EconomyResult {wins}, errors {errs:?}, salves +{bought}, gold -{spent}, stock now {stock:?}"
    );
    if wins != 1 || bought != 1 || spent != SALVE_PRICE as i64 {
        failures.push(format!(
            "D1 {label}: expected exactly one winning buy (1 salve, {SALVE_PRICE} gold); got {wins} EconomyResult, salves +{bought}, gold -{spent}, errors {errs:?}"
        ));
    }
    if wins == 1 {
        let winner = results[0].0.as_str();
        let loser = if winner == ids[0] { ids[1] } else { ids[0] };
        // With off-tick economy commits (#253 Rule 3), a second buy submitted
        // while the first commit is still in flight returns economy_conflict;
        // if the first commit already applied, it returns sold_out.
        let rejected = details.iter().any(|(c, rid, _)| {
            (c == "sold_out" || c == "economy_conflict") && rid.as_deref() == Some(loser)
        });
        if !rejected || details.len() != 1 {
            failures.push(format!(
                "D1 {label}: losing buy {loser} must return exactly one Error sold_out or economy_conflict echoing its request_id; errors {details:?}"
            ));
        }
    }
    if stock != Some(0) {
        failures.push(format!(
            "D1 {label}: limited stock should be 0 after one sale, got {stock:?}"
        ));
    }
}

// ------------------------------------------------------ economy coverage

fn db_i64(db: &Path, sql: &str, id: u64) -> Res<i64> {
    let conn = Connection::open(db).map_err(|e| format!("open db: {e}"))?;
    conn.query_row(sql, [id as i64], |r| r.get(0))
        .map_err(|e| format!("{sql}: {e}"))
}

fn save_seq(db: &Path, id: u64) -> Res<i64> {
    db_i64(db, "SELECT save_seq FROM characters WHERE id = ?1", id)
}

fn operation_count(db: &Path, id: u64, request_id: &str) -> Res<i64> {
    let conn = Connection::open(db).map_err(|e| format!("open db: {e}"))?;
    conn.query_row(
        "SELECT COUNT(*) FROM economy_operations WHERE actor_character_id = ?1 AND request_id = ?2",
        params![id as i64, request_id],
        |r| r.get(0),
    )
    .map_err(|e| format!("economy_operations: {e}"))
}

fn set_stock(db: &Path, id: u64, remaining: i64) -> Res<()> {
    db_exec(db, |c| {
        c.execute(
            "INSERT OR REPLACE INTO vendor_limited_stock (character_id, vendor_id, item_id, remaining, restock_at_unix) VALUES (?1, ?2, ?3, ?4, ?5)",
            params![id as i64, ODETTE as i64, SALVE, remaining, now_unix() + 800],
        )?;
        Ok(())
    })
}

/// Require an Error with the given code, echoing request_id, and no EconomyResult.
fn expect_vendor_error(
    frames: &[serde_json::Value],
    code: &str,
    request_id: &str,
    ctx: &str,
    failures: &mut Vec<String>,
) {
    let details = error_details(frames);
    let hit = details
        .iter()
        .any(|(c, rid, _)| c == code && rid.as_deref() == Some(request_id));
    if !hit {
        failures.push(format!(
            "{ctx}: expected Error {code} echoing request_id {request_id}, got errors {details:?}, results {:?}",
            economy_results(frames)
        ));
    }
    if !economy_results(frames).is_empty() {
        failures.push(format!(
            "{ctx}: rejected vendor command produced EconomyResult {:?}",
            economy_results(frames)
        ));
    }
}

/// Restores a character's stored `save_seq` when dropped, so the temporary
/// database is cleaned up on every return path, including `?` errors.
struct RestoreSaveSeq {
    db: PathBuf,
    character_id: u64,
    seq: i64,
    armed: bool,
}

impl RestoreSaveSeq {
    fn restore(&mut self) -> Res<()> {
        db_exec(&self.db, |conn| {
            conn.execute(
                "UPDATE characters SET save_seq = ?1 WHERE id = ?2",
                params![self.seq, self.character_id as i64],
            )?;
            Ok(())
        })?;
        self.armed = false;
        Ok(())
    }
}

impl Drop for RestoreSaveSeq {
    fn drop(&mut self) {
        if self.armed {
            if let Err(e) = self.restore() {
                // Use a write that cannot panic during unwinding.
                let _ = std::io::Write::write_fmt(
                    &mut std::io::stderr(),
                    format_args!(
                        "failed to restore save_seq for character {}: {e}\n",
                        self.character_id
                    ),
                );
            }
        }
    }
}

/// Drops the injected `qa_fail_character_write` trigger when dropped, so it is
/// removed on every return path, including `?` errors.
struct DropFailTrigger {
    db: PathBuf,
    armed: bool,
}

impl DropFailTrigger {
    fn remove(&mut self) -> Res<()> {
        db_exec(&self.db, |conn| {
            conn.execute_batch("DROP TRIGGER IF EXISTS qa_fail_character_write")?;
            Ok(())
        })?;
        self.armed = false;
        Ok(())
    }
}

impl Drop for DropFailTrigger {
    fn drop(&mut self) {
        if self.armed {
            if let Err(e) = self.remove() {
                let _ = std::io::Write::write_fmt(
                    &mut std::io::stderr(),
                    format_args!("failed to drop qa_fail_character_write trigger: {e}\n"),
                );
            }
        }
    }
}

pub async fn economy_errors() -> Res<()> {
    let (mut server, whos) = setup_kingsmarket(
        "econerr",
        &[
            "V12SoldOut",
            "V12Poor",
            "V12NoEp",
            "V12Conflict",
            "V12Persist",
            "V12Quick",
        ],
        1000,
    )
    .await?;
    let db = server.db();
    let result = economy_errors_body(&mut server, &whos, &db).await;
    finish(&mut server, result).await
}

async fn economy_errors_body(server: &mut TestServer, whos: &[Who], db: &Path) -> Res<()> {
    let mut failures = Vec::new();

    // (d) sold_out echoes request_id.
    {
        let who = &whos[0];
        set_stock(db, who.character_id, 0)?;
        let (mut c, _) = enter(&server.addr, who).await?;
        let _ = ping_barrier(&mut c).await?;
        let before = read_assets(db, who.character_id)?;
        let frames = buy(&mut c, SALVE, 1, "cov-sold-out").await?;
        expect_vendor_error(
            &frames,
            "sold_out",
            "cov-sold-out",
            "sold_out",
            &mut failures,
        );
        let after = read_assets(db, who.character_id)?;
        if after != before {
            failures.push(format!(
                "sold_out buy changed assets: {before:?} -> {after:?}"
            ));
        }
        close_and_wait_eof(c, "sold_out").await?;
    }

    // (d) insufficient_gold echoes request_id.
    {
        let who = &whos[1];
        let (mut c, _) = enter(&server.addr, who).await?;
        let _ = ping_barrier(&mut c).await?;
        close_and_wait_eof(c, "before poor seed").await?;
        server.stop().await?;
        place(db, who.character_id, KINGSMARKET, 41.8, 12.0, 0)?;
        server.start().await?;
        let (mut c, _) = enter(&server.addr, who).await?;
        let _ = ping_barrier(&mut c).await?;
        let before = read_assets(db, who.character_id)?;
        if before.gold != 0 {
            failures.push(format!("insufficient_gold setup: gold is {}", before.gold));
        }
        let frames = buy(&mut c, POTION, 1, "cov-poor").await?;
        expect_vendor_error(
            &frames,
            "insufficient_gold",
            "cov-poor",
            "insufficient_gold",
            &mut failures,
        );
        let after = read_assets(db, who.character_id)?;
        if after != before {
            failures.push(format!(
                "insufficient_gold buy changed assets: {before:?} -> {after:?}"
            ));
        }
        close_and_wait_eof(c, "insufficient_gold").await?;
    }

    // (d) bad_message from a missing zone_epoch echoes request_id.
    {
        let who = &whos[2];
        let (mut c, _) = enter(&server.addr, who).await?;
        let _ = ping_barrier(&mut c).await?;
        let before = read_assets(db, who.character_id)?;
        c.send_json_exact(&serde_json::json!({
            "type": "VendorBuy", "npc_entity_id": ODETTE, "item_id": POTION,
            "quantity": 1, "request_id": "cov-noepoch"
        }))
        .await?;
        let frames = collect_vendor_reply(&mut c, "missing epoch buy").await?;
        expect_vendor_error(
            &frames,
            "bad_message",
            "cov-noepoch",
            "missing zone_epoch",
            &mut failures,
        );
        if !error_details(&frames)
            .iter()
            .any(|(_, _, m)| m.contains("requires zone_epoch"))
        {
            failures.push(format!(
                "missing zone_epoch: error message should mention 'requires zone_epoch', got {:?}",
                error_details(&frames)
            ));
        }
        let after = read_assets(db, who.character_id)?;
        if after != before {
            failures.push(format!(
                "missing-epoch buy changed assets: {before:?} -> {after:?}"
            ));
        }
        close_and_wait_eof(c, "missing epoch buy").await?;
    }

    // (a) economy_conflict.
    {
        let who = &whos[3];
        let (mut c, _) = enter(&server.addr, who).await?;
        let _ = ping_barrier(&mut c).await?;
        let before = read_assets(db, who.character_id)?;
        let seq = save_seq(db, who.character_id)?;
        // Black-box trigger: move the stored save_seq ahead of the version the
        // server's next economy commit was built on, so the compare-and-swap
        // UPDATE ... WHERE save_seq = base matches no row (StaleSave, reported
        // as economy_conflict).
        db_exec(db, |conn| {
            conn.execute(
                "UPDATE characters SET save_seq = save_seq + 1000 WHERE id = ?1",
                [who.character_id as i64],
            )?;
            Ok(())
        })?;
        let mut restore_seq = RestoreSaveSeq {
            db: db.to_path_buf(),
            character_id: who.character_id,
            seq,
            armed: true,
        };
        let frames = buy(&mut c, POTION, 1, "cov-conflict").await?;
        let details = error_details(&frames);
        let conflict = details
            .iter()
            .any(|(code, _, _)| code == "economy_conflict");
        // Restore now, before the retry buy; the guard covers early returns.
        restore_seq.restore()?;
        if conflict {
            expect_vendor_error(
                &frames,
                "economy_conflict",
                "cov-conflict",
                "economy_conflict",
                &mut failures,
            );
            let after = read_assets(db, who.character_id)?;
            if after != before {
                failures.push(format!(
                    "economy_conflict buy changed assets: {before:?} -> {after:?}"
                ));
            }
            if operation_count(db, who.character_id, "cov-conflict")? != 0 {
                failures.push(
                    "economy_conflict recorded request_id cov-conflict; a losing commit must not be recorded"
                        .into(),
                );
            }
            let frames = buy(&mut c, POTION, 1, "cov-conflict").await?;
            if let Err(e) =
                check_result_then_sync(&frames, "cov-conflict", "retry after economy_conflict")
            {
                failures.push(format!("{e}; errors {:?}", error_details(&frames)));
            }
            let retried = read_assets(db, who.character_id)?;
            if retried.gold != before.gold - POTION_PRICE as i64
                || count_item(&retried, POTION) != count_item(&before, POTION) + 1
            {
                failures.push(format!(
                    "retry after economy_conflict: expected one fresh purchase (-{POTION_PRICE} gold, +1 potion), before {before:?}, after {retried:?}"
                ));
            } else if let Err(e) = check_sync_matches(
                &frames,
                "cov-conflict",
                &retried,
                "retry after economy_conflict",
            ) {
                failures.push(e);
            }
        } else {
            failures.push(format!(
                "economy_conflict: advancing stored save_seq did not produce economy_conflict; errors {details:?}, results {:?}",
                economy_results(&frames)
            ));
        }
        close_and_wait_eof(c, "economy_conflict").await?;
    }

    // (b) persistence_failed: inject a storage failure with a SQLite trigger that
    // aborts writes to this character, then remove it.
    {
        let who = &whos[4];
        let (mut c, _) = enter(&server.addr, who).await?;
        let _ = ping_barrier(&mut c).await?;
        let before = read_assets(db, who.character_id)?;
        db_exec(db, |conn| {
            conn.execute_batch(&format!(
                "CREATE TRIGGER qa_fail_character_write BEFORE UPDATE ON characters
                 WHEN NEW.id = {} BEGIN SELECT RAISE(ABORT, 'qa injected storage failure'); END;",
                who.character_id
            ))?;
            Ok(())
        })?;
        let mut drop_trigger = DropFailTrigger {
            db: db.to_path_buf(),
            armed: true,
        };
        let frames = buy(&mut c, POTION, 1, "cov-persist").await?;
        // Remove the trigger now, before checking the result; the guard covers
        // early returns.
        drop_trigger.remove()?;
        let details = error_details(&frames);
        if details
            .iter()
            .any(|(code, _, _)| code == "persistence_failed")
        {
            expect_vendor_error(
                &frames,
                "persistence_failed",
                "cov-persist",
                "persistence_failed",
                &mut failures,
            );
            let after = read_assets(db, who.character_id)?;
            if after != before {
                failures.push(format!(
                    "persistence_failed buy changed assets: {before:?} -> {after:?}"
                ));
            }
        } else {
            failures.push(format!(
                "persistence_failed: injected storage failure did not produce persistence_failed; errors {details:?}, results {:?}",
                economy_results(&frames)
            ));
        }
        close_and_wait_eof(c, "persistence_failed").await?;
    }

    // (e) Buy, log out immediately, relog: state after relog matches the last server state.
    {
        let who = &whos[5];
        let (mut c, _) = enter(&server.addr, who).await?;
        let _ = ping_barrier(&mut c).await?;
        let frames = buy(&mut c, POTION, 1, "cov-quick-logout").await?;
        check_result_then_sync(&frames, "cov-quick-logout", "buy before immediate logout")?;
        let idx = frames
            .iter()
            .position(|f| ty(f) == "EconomyResult")
            .ok_or("no EconomyResult before logout")?;
        let sync = frames[idx + 1..]
            .iter()
            .find(|f| ty(f) == "InventorySync")
            .ok_or("no InventorySync before logout")?;
        let last_sync = sync_contents(sync);
        // Log out immediately, without any further action.
        close_and_wait_eof(c, "immediate logout").await?;
        let last = read_assets(db, who.character_id)?;
        if assets_contents(&last) != last_sync {
            failures.push(format!(
                "buy before immediate logout: InventorySync gold {} items {:?} != DB {:?}",
                last_sync.0,
                last_sync.1,
                assets_contents(&last)
            ));
        }
        let (mut c, _) = enter(&server.addr, who).await?;
        let frames = ping_barrier(&mut c).await?;
        let relog_sync = frames.iter().rev().find(|f| ty(f) == "InventorySync");
        let db_after = read_assets(db, who.character_id)?;
        if db_after != last {
            failures.push(format!(
                "buy then immediate logout: DB state after relog {db_after:?} != last server state {last:?}"
            ));
        }
        match relog_sync {
            Some(f) => {
                let got = sync_contents(f);
                if got != assets_contents(&last) {
                    failures.push(format!(
                        "buy then immediate logout: InventorySync after relog gold {} items {:?}, last server state {:?}",
                        got.0,
                        got.1,
                        assets_contents(&last)
                    ));
                }
            }
            None => failures.push(format!(
                "buy then immediate logout: no InventorySync after relog; got {:?}",
                frames.iter().map(ty).collect::<Vec<_>>()
            )),
        }
        close_and_wait_eof(c, "relog").await?;
    }

    if failures.is_empty() {
        Ok(())
    } else {
        Err(failures.join("\n"))
    }
}

// ------------------------------------------------- character_has_economy

pub async fn character_has_economy() -> Res<()> {
    let mut server = TestServer::new("hasecon")?;
    server.start().await?;
    let blocked = create_who(&server.addr, "V12MailHeld").await?;
    // Second character on the same account, as the allowed-delete control.
    let free = {
        let mut c = HeadlessClient::connect(&server.addr).await?;
        c.handshake().await?;
        c.login_account(&blocked.email, PASSWORD).await?;
        let id = c
            .create_character("V12MailFree", "warrior", CharacterAppearance::default())
            .await?
            .character_id;
        close_and_wait_eof(c, "create control").await?;
        id
    };
    server.stop().await?;
    let db = server.db();
    // Open mail carrying gold, received by the character (ADR-0023 section 9).
    db_exec(&db, |c| {
        c.execute(
            "INSERT INTO mail (recipient_id, sender_id, kind, subject, gold, source_key, status, created_at, expires_at)
             VALUES (?1, NULL, 'system', 'qa held gold', 25, 'qa-character-has-economy', 'open', ?2, ?3)",
            params![blocked.character_id as i64, now_unix(), now_unix() + 86400],
        )?;
        Ok(())
    })?;
    server.start().await?;
    let result = character_has_economy_body(&server.addr, &blocked, free, &db).await;
    finish(&mut server, result).await
}

async fn delete_character(addr: &str, who: &Who, character_id: u64) -> Res<serde_json::Value> {
    let mut c = HeadlessClient::connect(addr).await?;
    c.handshake().await?;
    c.login_account(&who.email, PASSWORD).await?;
    c.send(&ClientMessage::CharacterDelete { character_id })
        .await?;
    let deadline = Instant::now() + WAIT;
    let reply = loop {
        let remaining = deadline.saturating_duration_since(Instant::now());
        let v = c
            .recv_json(remaining)
            .await
            .map_err(|e| format!("waiting for delete reply: {e}"))?
            .ok_or("closed waiting for delete reply")?;
        if ty(&v) == "CharacterDeleted" || ty(&v) == "CharacterActionReject" || ty(&v) == "Error" {
            break v;
        }
    };
    close_and_wait_eof(c, "delete").await?;
    Ok(reply)
}

fn character_exists(db: &Path, id: u64) -> Res<bool> {
    let conn = Connection::open(db).map_err(|e| format!("open db: {e}"))?;
    let n: i64 = conn
        .query_row(
            "SELECT COUNT(*) FROM characters WHERE id = ?1 AND deleted_at IS NULL",
            [id as i64],
            |r| r.get(0),
        )
        .map_err(|e| format!("character exists: {e}"))?;
    Ok(n == 1)
}

async fn character_has_economy_body(addr: &str, blocked: &Who, free: u64, db: &Path) -> Res<()> {
    let reply = delete_character(addr, blocked, blocked.character_id).await?;
    if ty(&reply) != "CharacterActionReject"
        || reply.get("action").and_then(|a| a.as_str()) != Some("delete")
        || reply.get("reason").and_then(|r| r.as_str()) != Some("character_has_economy")
    {
        return Err(format!(
            "delete character {} with open mail carrying gold: expected CharacterActionReject delete character_has_economy, got {reply}",
            blocked.character_id
        ));
    }
    if !character_exists(db, blocked.character_id)? {
        return Err("character rejected with character_has_economy was deleted anyway".into());
    }
    let reply = delete_character(addr, blocked, free).await?;
    if ty(&reply) != "CharacterDeleted" {
        return Err(format!(
            "control: delete character {free} without economy holds: expected CharacterDeleted, got {reply}"
        ));
    }
    Ok(())
}
