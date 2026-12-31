//! M20.5 walkable zone borders (#221, ADR-0023 §8.1–8.4).
//!
//! Starts its own isolated server on a free local port with a temporary database.
//! Characters are placed in the corridor by editing the offline database between
//! server runs, so the suite never touches a shared or live server.
//!
//! Checks:
//! - walking the `z1_z2` corridor east produces one `ZoneTransfer` with
//!   `transfer_reason: "border"` and `link_id: "z1_z2"`, preserving world X;
//! - moves sent before `ZoneTransferReady` are not applied, and a stale-epoch
//!   Ready does not open the gate;
//! - after the matching Ready, movement resumes and walking back west is a
//!   normal reverse handoff;
//! - the corridor sides hold the player inside the 8 m road.

use crate::client::HeadlessClient;
use rusqlite::{params, Connection};
use std::fs::{self, File, OpenOptions};
use std::net::TcpListener;
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

const PASSWORD: &str = "QaPassword123!";
const YAW_POS_X: f32 = -std::f32::consts::FRAC_PI_2;
const YAW_NEG_X: f32 = std::f32::consts::FRAC_PI_2;
const YAW_POS_Z: f32 = std::f32::consts::PI;

type Res<T> = Result<T, String>;

fn server_binary() -> Res<PathBuf> {
    let mut candidates = Vec::new();
    let mut args = std::env::args().skip(1);
    while let Some(arg) = args.next() {
        if arg == "--server-bin" {
            if let Some(p) = args.next() {
                candidates.push(PathBuf::from(p));
            }
        }
    }
    if let Ok(p) = std::env::var("AETHERVALE_SERVER_BIN") {
        candidates.push(PathBuf::from(p));
    }
    for dir in [
        "../server/target/debug",
        "server/target/debug",
        "../server/target/release",
        "server/target/release",
    ] {
        candidates.push(PathBuf::from(dir).join("aethervale-server"));
    }
    candidates.into_iter().find(|p| p.is_file()).ok_or_else(|| {
        "cannot find aethervale-server; build it and pass --server-bin PATH".to_string()
    })
}

struct TestServer {
    binary: PathBuf,
    dir: PathBuf,
    child: Option<Child>,
    addr: String,
}

impl TestServer {
    fn new() -> Res<Self> {
        let binary =
            fs::canonicalize(server_binary()?).map_err(|e| format!("server binary: {e}"))?;
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos();
        let dir =
            std::env::temp_dir().join(format!("aethervale-221-{}-{nanos}", std::process::id()));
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
        let seen_before = fs::read_to_string(self.log_path())
            .unwrap_or_default()
            .matches("gateway listening")
            .count();
        let mut cmd = Command::new(&self.binary);
        for (key, _) in std::env::vars_os() {
            if key.to_string_lossy().starts_with("AETHERVALE_") {
                cmd.env_remove(key);
            }
        }
        cmd.arg("--bind")
            .arg(&self.addr)
            .arg("--db-path")
            .arg(self.db())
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
        self.child = Some(cmd.spawn().map_err(|e| format!("start server: {e}"))?);
        let deadline = Instant::now() + Duration::from_secs(20);
        loop {
            let text = fs::read_to_string(self.log_path()).unwrap_or_default();
            if text.matches("gateway listening").count() > seen_before {
                return Ok(());
            }
            if let Some(status) = self
                .child
                .as_mut()
                .unwrap()
                .try_wait()
                .map_err(|e| e.to_string())?
            {
                self.child = None;
                return Err(format!("server exited during startup: {status}\n{text}"));
            }
            if Instant::now() >= deadline {
                return Err("timed out waiting for test server".into());
            }
            tokio::time::sleep(Duration::from_millis(25)).await;
        }
    }

    async fn stop(&mut self) {
        if let Some(mut child) = self.child.take() {
            let _ = child.kill();
            let _ = child.wait();
        }
        tokio::time::sleep(Duration::from_millis(200)).await;
    }
}

impl Drop for TestServer {
    fn drop(&mut self) {
        if let Some(mut child) = self.child.take() {
            let _ = child.kill();
            let _ = child.wait();
        }
        let _ = fs::remove_dir_all(&self.dir);
    }
}

fn place(db: &Path, id: u64, zone: u32, x: f64, z: f64) -> Res<()> {
    let conn = Connection::open(db).map_err(|e| format!("open db: {e}"))?;
    conn.execute(
        "UPDATE characters SET zone_id = ?1, pos_x = ?2, pos_z = ?3 WHERE id = ?4",
        params![zone, x, z, id as i64],
    )
    .map_err(|e| format!("place character: {e}"))?;
    Ok(())
}

async fn create_character(addr: &str, name: &str) -> Res<(String, u64)> {
    let mut c = HeadlessClient::connect(addr).await?;
    c.handshake().await?;
    let email = format!("{}@qa.aethervale.test", name.to_ascii_lowercase());
    c.register_account(&email, PASSWORD).await?;
    let id = c
        .create_character(
            name,
            "warrior",
            crate::protocol::CharacterAppearance::default(),
        )
        .await?
        .character_id;
    c.close_normally().await?;
    Ok((email, id))
}

async fn enter(addr: &str, email: &str, id: u64) -> Res<(HeadlessClient, u64)> {
    let mut c = HeadlessClient::connect(addr).await?;
    c.handshake().await?;
    c.login_account(email, PASSWORD).await?;
    let info = c.enter_world(id).await?;
    Ok((c, info.entity_id))
}

/// Reads raw frames (no automatic Ready) until a ZoneTransfer arrives.
async fn walk_until_transfer(
    c: &mut HeadlessClient,
    yaw: f32,
    run: bool,
    limit: Duration,
) -> Res<serde_json::Value> {
    let deadline = Instant::now() + limit;
    let mut last_move = Instant::now() - Duration::from_secs(1);
    while Instant::now() < deadline {
        if last_move.elapsed() >= Duration::from_millis(50) {
            c.send_move(1, 0, 0, yaw, run).await?;
            last_move = Instant::now();
        }
        match c.recv_json(Duration::from_millis(20)).await {
            Ok(Some(v)) if v["type"] == "ZoneTransfer" => return Ok(v),
            Ok(_) => {}
            Err(e) if e.contains("timed out") => {}
            Err(e) => return Err(e),
        }
    }
    Err("no ZoneTransfer while walking the corridor".into())
}

/// Latest own position from snapshots over `window`, while optionally moving.
async fn position_over(
    c: &mut HeadlessClient,
    entity: u64,
    window: Duration,
    moving: Option<f32>,
) -> Res<Option<(f64, f64)>> {
    let deadline = Instant::now() + window;
    let mut last = None;
    let mut last_move = Instant::now() - Duration::from_secs(1);
    while Instant::now() < deadline {
        if let Some(yaw) = moving {
            if last_move.elapsed() >= Duration::from_millis(50) {
                c.send_move(1, 0, 0, yaw, false).await?;
                last_move = Instant::now();
            }
        }
        match c.recv_json(Duration::from_millis(20)).await {
            Ok(Some(v)) if v["type"] == "WorldSnapshot" => {
                if let Some(e) = v["entities"]
                    .as_array()
                    .and_then(|a| a.iter().find(|e| e["entity_id"].as_u64() == Some(entity)))
                {
                    last = Some((
                        e["position"]["x"].as_f64().unwrap_or(f64::NAN),
                        e["position"]["z"].as_f64().unwrap_or(f64::NAN),
                    ));
                }
            }
            Ok(_) => {}
            Err(e) if e.contains("timed out") => {}
            Err(e) => return Err(e),
        }
    }
    Ok(last)
}

pub async fn run() -> Res<()> {
    let mut server = TestServer::new()?;
    server.start().await?;
    let suffix = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis()
        % 100_000;
    let (email, id) = create_character(&server.addr, &format!("Border{suffix}")).await?;
    let (side_email, side_id) = create_character(&server.addr, &format!("Bside{suffix}")).await?;
    server.stop().await;
    place(&server.db(), id, 1, 104.0, 0.0)?;
    place(&server.db(), side_id, 1, 104.0, 0.0)?;
    server.start().await?;

    // Eastbound crossing.
    let (mut c, entity) = enter(&server.addr, &email, id).await?;
    let t = walk_until_transfer(&mut c, YAW_POS_X, false, Duration::from_secs(20)).await?;
    if t["transfer_reason"] != "border" || t["link_id"] != "z1_z2" {
        return Err(format!("unexpected transfer: {t}"));
    }
    if t["from_zone_id"] != 1 || t["to_zone_id"] != 2 {
        return Err(format!("unexpected zones: {t}"));
    }
    let x = t["position"]["x"].as_f64().unwrap_or(f64::NAN);
    let world_x = x + 240.0;
    if !(119.99..120.3).contains(&world_x) {
        return Err(format!("world X not preserved across seam: {world_x}"));
    }
    let epoch = t["transfer_epoch"].as_u64().unwrap_or(0);

    // Loading gate: movement is not applied before Ready.
    let before = position_over(&mut c, entity, Duration::from_millis(300), None).await?;
    let during = position_over(&mut c, entity, Duration::from_millis(800), Some(YAW_NEG_X)).await?;
    if let (Some(b), Some(d)) = (before, during) {
        if (b.0 - d.0).abs() > 0.01 || (b.1 - d.1).abs() > 0.01 {
            return Err(format!("moved during loading gate: {b:?} -> {d:?}"));
        }
    }
    // Stale Ready is ignored; the gate stays closed.
    c.send_json_exact(
        &serde_json::json!({"type": "ZoneTransferReady", "transfer_epoch": epoch + 7}),
    )
    .await?;
    let stale = position_over(&mut c, entity, Duration::from_millis(800), Some(YAW_NEG_X)).await?;
    if let (Some(b), Some(d)) = (before, stale) {
        if (b.0 - d.0).abs() > 0.01 {
            return Err(format!("stale Ready opened the gate: {b:?} -> {d:?}"));
        }
    }
    c.send_json_exact(&serde_json::json!({"type": "ZoneTransferReady", "transfer_epoch": epoch}))
        .await?;
    let after = position_over(&mut c, entity, Duration::from_millis(800), Some(YAW_POS_X)).await?;
    match (before, after) {
        (Some(b), Some(a)) if a.0 > b.0 + 0.3 => {}
        other => return Err(format!("movement did not resume after Ready: {other:?}")),
    }

    // Walking back west is a reverse border handoff.
    let back = walk_until_transfer(&mut c, YAW_NEG_X, true, Duration::from_secs(20)).await?;
    if back["transfer_reason"] != "border" || back["to_zone_id"] != 1 {
        return Err(format!("unexpected reverse transfer: {back}"));
    }
    c.close_normally().await?;

    // Corridor sides hold the player.
    let (mut s, side_entity) = enter(&server.addr, &side_email, side_id).await?;
    let side = position_over(&mut s, side_entity, Duration::from_secs(3), Some(YAW_POS_Z)).await?;
    match side {
        Some((_, z)) if z <= 3.6 + 0.05 => {}
        other => return Err(format!("corridor side did not block: {other:?}")),
    }
    s.close_normally().await?;
    server.stop().await;
    Ok(())
}
