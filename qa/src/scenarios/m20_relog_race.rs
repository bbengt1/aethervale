//! #208: fast reconnects must preserve gold, inventory, limited vendor stock and position.
//!
//! This suite owns an isolated server because it seeds a disposable SQLite database
//! and restarts the server. It is excluded from `all` until #216 lands.

use crate::client::{HeadlessClient, SessionInfo};
use crate::protocol::{BagSlot, CharacterAppearance, ClientMessage, ServerMessage, Vec3};
use rusqlite::{params, Connection, OpenFlags, OptionalExtension};
use std::collections::BTreeMap;
use std::fs::{self, File, OpenOptions};
use std::net::TcpListener;
use std::path::PathBuf;
use std::process::{Child, Command, Stdio};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

const CYCLES: usize = 50;
const VENDOR: u64 = 1_000_203;
const KINGSMARKET: u32 = 3;
const SALVE: &str = "silverleaf_salve";
const POTION: &str = "minor_healing_potion";
const HERB: &str = "silverleaf_herb";
const LOOT: &str = "basalt_shard";
const NAME: &str = "RelogRacer";
const EMAIL: &str = "relog-racer@qa.aethervale.test";
const PASSWORD: &str = "QaPassword123!";
const WAIT: Duration = Duration::from_secs(3);

type Res<T> = Result<T, String>;

fn sql<T>(r: rusqlite::Result<T>) -> Res<T> {
    r.map_err(|e| format!("SQLite: {e}"))
}

#[derive(Debug, Clone, PartialEq, Eq)]
struct Ledger {
    gold: u64,
    bag: BTreeMap<u8, (String, u32)>,
    stock: u32,
}

fn buy_price(item: &str) -> u64 {
    match item {
        SALVE => 48,
        POTION | HERB => 8,
        _ => panic!("no buy price recorded for {item}"),
    }
}

fn sell_price(item: &str) -> u64 {
    match item {
        SALVE => 12,
        POTION => 3,
        HERB => 5,
        LOOT => 24,
        _ => panic!("no sell price recorded for {item}"),
    }
}

#[derive(Debug, Clone)]
enum Trade {
    Buy(&'static str, u32),
    Sell(u8, u32),
}

impl Trade {
    fn message(&self) -> ClientMessage {
        match *self {
            Trade::Buy(item, quantity) => ClientMessage::VendorBuy {
                npc_entity_id: VENDOR,
                item_id: item.to_string(),
                quantity,
            },
            Trade::Sell(bag_slot, quantity) => ClientMessage::VendorSell {
                npc_entity_id: VENDOR,
                bag_slot,
                quantity,
            },
        }
    }
}

fn bag_map(bag: Vec<BagSlot>) -> Res<BTreeMap<u8, (String, u32)>> {
    let mut out = BTreeMap::new();
    for entry in bag {
        if out
            .insert(entry.slot, (entry.item_id.clone(), entry.quantity))
            .is_some()
        {
            return Err(format!("duplicate bag slot {} in inventory", entry.slot));
        }
    }
    Ok(out)
}

impl Ledger {
    fn slot_of(&self, item: &str) -> Option<u8> {
        self.bag
            .iter()
            .find(|(_, (id, _))| id == item)
            .map(|(slot, _)| *slot)
    }

    fn apply(&mut self, trade: &Trade) -> Res<()> {
        match *trade {
            Trade::Buy(item, quantity) => {
                if item == SALVE {
                    self.stock = self
                        .stock
                        .checked_sub(quantity)
                        .ok_or("ledger: limited stock exhausted")?;
                }
                self.gold = self
                    .gold
                    .checked_sub(buy_price(item) * u64::from(quantity))
                    .ok_or("ledger: insufficient gold")?;
                if let Some(slot) = self.slot_of(item) {
                    let entry = self.bag.get_mut(&slot).expect("existing slot");
                    entry.1 += quantity;
                    if entry.1 > 20 {
                        return Err(format!("ledger: test exceeds one stack of {item}"));
                    }
                } else {
                    let slot = (0..16u8)
                        .find(|slot| !self.bag.contains_key(slot))
                        .ok_or("ledger: bag is full")?;
                    self.bag.insert(slot, (item.to_string(), quantity));
                }
            }
            Trade::Sell(slot, quantity) => {
                let (item, have) = self
                    .bag
                    .get_mut(&slot)
                    .ok_or_else(|| format!("ledger: bag slot {slot} is empty"))?;
                if *have < quantity {
                    return Err(format!("ledger: not enough items in bag slot {slot}"));
                }
                self.gold += sell_price(item) * u64::from(quantity);
                *have -= quantity;
                if *have == 0 {
                    self.bag.remove(&slot);
                }
                // Selling an item back to the vendor never refunds limited stock.
            }
        }
        Ok(())
    }

    fn after(&self, trade: &Trade) -> Res<Self> {
        let mut next = self.clone();
        next.apply(trade)?;
        Ok(next)
    }

    fn sale(&self, prefer_limited: bool) -> Res<Trade> {
        let order = if prefer_limited {
            [SALVE, POTION, LOOT]
        } else {
            [POTION, SALVE, LOOT]
        };
        for item in order {
            if let Some(slot) = self.slot_of(item) {
                return Ok(Trade::Sell(slot, 1));
            }
        }
        Err("ledger: nothing left to sell".to_string())
    }
}

fn show_slot(slot: Option<&(String, u32)>) -> String {
    match slot {
        Some((item, quantity)) => format!("{item} x{quantity}"),
        None => "<empty>".to_string(),
    }
}

fn position_diff(expected: &Vec3, actual: &Vec3) -> Option<String> {
    let same = (expected.x - actual.x).abs() <= 0.01
        && (expected.y - actual.y).abs() <= 0.01
        && (expected.z - actual.z).abs() <= 0.01;
    if same {
        None
    } else {
        Some(format!(
            "  position: expected ({:.3}, {:.3}, {:.3}), actual ({:.3}, {:.3}, {:.3})",
            expected.x, expected.y, expected.z, actual.x, actual.y, actual.z
        ))
    }
}

fn ledger_diff(expected: &Ledger, actual: &Ledger) -> Vec<String> {
    let mut diff = Vec::new();
    if expected.gold != actual.gold {
        diff.push(format!(
            "  gold: expected {}, actual {} (actual - expected = {:+})",
            expected.gold,
            actual.gold,
            i128::from(actual.gold) - i128::from(expected.gold)
        ));
    }
    let slots: std::collections::BTreeSet<u8> = expected
        .bag
        .keys()
        .chain(actual.bag.keys())
        .copied()
        .collect();
    for slot in slots {
        if expected.bag.get(&slot) != actual.bag.get(&slot) {
            diff.push(format!(
                "  bag slot {slot}: expected {}, actual {}",
                show_slot(expected.bag.get(&slot)),
                show_slot(actual.bag.get(&slot))
            ));
        }
    }
    if expected.stock != actual.stock {
        diff.push(format!(
            "  limited stock {SALVE}: expected {}, actual {}",
            expected.stock, actual.stock
        ));
    }
    diff
}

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
    fn new() -> Res<Self> {
        let binary = server_binary()?;
        let binary = fs::canonicalize(&binary)
            .map_err(|e| format!("cannot open server binary {}: {e}", binary.display()))?;
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .unwrap_or_default()
            .as_nanos();
        let dir = std::env::temp_dir().join(format!(
            "aethervale-relog-race-{}-{nanos}",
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

    fn log_offset(&self) -> usize {
        fs::metadata(self.log_path())
            .map(|m| m.len() as usize)
            .unwrap_or(0)
    }

    async fn start(&mut self) -> Res<()> {
        let listener = TcpListener::bind("127.0.0.1:0")
            .map_err(|e| format!("cannot reserve local port: {e}"))?;
        self.addr = listener
            .local_addr()
            .map_err(|e| format!("cannot read local port: {e}"))?
            .to_string();
        drop(listener);

        let log = OpenOptions::new()
            .create(true)
            .append(true)
            .open(self.log_path())
            .map_err(|e| format!("open server log: {e}"))?;
        let err_log: File = log
            .try_clone()
            .map_err(|e| format!("clone server log: {e}"))?;
        let offset = self.log_offset();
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
        self.child = Some(
            cmd.spawn()
                .map_err(|e| format!("start {}: {e}", self.binary.display()))?,
        );

        let deadline = Instant::now() + Duration::from_secs(15);
        loop {
            let status = self
                .child
                .as_mut()
                .expect("server started")
                .try_wait()
                .map_err(|e| format!("check server process: {e}"))?;
            if let Some(status) = status {
                self.child = None;
                return Err(format!("server exited during startup: {status}"));
            }
            let bytes = fs::read(self.log_path()).map_err(|e| format!("read server log: {e}"))?;
            let text = String::from_utf8_lossy(bytes.get(offset..).unwrap_or_default());
            if text.contains("Aethervale server ready") {
                return Ok(());
            }
            if Instant::now() >= deadline {
                return Err("timed out waiting for test server to start".to_string());
            }
            tokio::time::sleep(Duration::from_millis(25)).await;
        }
    }

    async fn stop(&mut self) -> Res<()> {
        let Some(child) = self.child.as_mut() else {
            return Ok(());
        };
        let status = Command::new("kill")
            .args(["-TERM", &child.id().to_string()])
            .status()
            .map_err(|e| format!("send SIGTERM to test server: {e}"))?;
        if !status.success() {
            return Err(format!("send SIGTERM to test server failed: {status}"));
        }
        let deadline = Instant::now() + Duration::from_secs(10);
        loop {
            if let Some(status) = child
                .try_wait()
                .map_err(|e| format!("wait for test server: {e}"))?
            {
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
                return Err("test server did not shut down within 10 seconds".to_string());
            }
            tokio::time::sleep(Duration::from_millis(25)).await;
        }
    }

    fn tail(&self) -> String {
        let bytes = fs::read(self.log_path()).unwrap_or_default();
        let text = String::from_utf8_lossy(&bytes);
        let lines: Vec<&str> = text.lines().collect();
        lines[lines.len().saturating_sub(30)..].join("\n")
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

struct Persisted {
    ledger: Ledger,
    zone: u32,
    position: Vec3,
}

fn read_db(server: &TestServer, character: u64) -> Res<Persisted> {
    let id = character as i64;
    let mut conn = sql(Connection::open_with_flags(
        server.db(),
        OpenFlags::SQLITE_OPEN_READ_ONLY,
    ))?;
    sql(conn.busy_timeout(WAIT))?;
    let tx = sql(conn.transaction())?;
    let (gold, zone, x, y, z) = sql(tx.query_row(
        "SELECT gold, zone_id, pos_x, pos_y, pos_z FROM characters WHERE id = ?1",
        [id],
        |r| {
            Ok((
                r.get::<_, i64>(0)?,
                r.get::<_, u32>(1)?,
                r.get::<_, f32>(2)?,
                r.get::<_, f32>(3)?,
                r.get::<_, f32>(4)?,
            ))
        },
    ))?;
    if gold < 0 {
        return Err(format!("SQLite gold is negative: {gold}"));
    }
    let mut bag = BTreeMap::new();
    {
        let mut stmt = sql(tx.prepare(
            "SELECT slot, item_id, quantity FROM character_inventory WHERE character_id = ?1 ORDER BY slot",
        ))?;
        let rows = sql(stmt.query_map([id], |r| {
            Ok((
                r.get::<_, u8>(0)?,
                (r.get::<_, String>(1)?, r.get::<_, u32>(2)?),
            ))
        }))?;
        for row in rows {
            let (slot, item) = sql(row)?;
            bag.insert(slot, item);
        }
    }
    let stock = sql(tx
        .query_row(
            "SELECT remaining FROM vendor_limited_stock WHERE character_id = ?1 AND vendor_id = ?2 AND item_id = ?3",
            params![id, VENDOR as i64, SALVE],
            |r| r.get::<_, u32>(0),
        )
        .optional())?
    .unwrap_or(3);
    Ok(Persisted {
        ledger: Ledger {
            gold: gold as u64,
            bag,
            stock,
        },
        zone,
        position: Vec3 { x, y, z },
    })
}

async fn connected(addr: &str) -> Res<HeadlessClient> {
    let mut client = HeadlessClient::connect(addr).await?;
    client.handshake().await?;
    Ok(client)
}

async fn login(
    mut client: HeadlessClient,
    character: u64,
    retries: &mut usize,
) -> Res<(HeadlessClient, SessionInfo)> {
    let deadline = Instant::now() + WAIT;
    loop {
        client
            .send(&ClientMessage::AuthLogin {
                email: EMAIL.to_string(),
                password: PASSWORD.to_string(),
            })
            .await?;
        match client.recv(WAIT).await? {
            Some(ServerMessage::AuthOk { .. }) => break,
            Some(ServerMessage::AuthReject { reason })
                if reason == "account_already_logged_in" && Instant::now() < deadline =>
            {
                // Retry immediately: a delay would hide the reconnect race.
                *retries += 1;
            }
            other => return Err(format!("login failed: {other:?}")),
        }
    }
    loop {
        client
            .send(&ClientMessage::CharacterEnterWorld {
                character_id: character,
            })
            .await?;
        match client.recv(WAIT).await? {
            Some(ServerMessage::Error { code, message })
                if code == "bad_message"
                    && message == "character final save is still pending; please retry"
                    && Instant::now() < deadline =>
            {
                *retries += 1;
            }
            Some(
                message @ (ServerMessage::LoginOk { .. }
                | ServerMessage::CharacterActionReject { .. }),
            ) => match message {
                ServerMessage::CharacterActionReject { reason, .. }
                    if reason == "already_in_world" && Instant::now() < deadline =>
                {
                    *retries += 1;
                }
                ServerMessage::LoginOk {
                    character_id,
                    entity_id,
                    zone_id,
                    server_tick,
                    name,
                    class_id,
                    appearance,
                    position,
                    yaw,
                    hp,
                    max_hp,
                    resource_type,
                    resource,
                    max_resource,
                    level,
                    xp,
                    xp_to_next,
                } => {
                    let info = SessionInfo {
                        character_id,
                        entity_id,
                        zone_id,
                        server_tick,
                        name,
                        class_id,
                        appearance,
                        position,
                        yaw,
                        hp,
                        max_hp,
                        resource_type,
                        resource,
                        max_resource,
                        level,
                        xp,
                        xp_to_next,
                    };
                    return Ok((client, info));
                }
                other => return Err(format!("enter world failed: {other:?}")),
            },
            other => return Err(format!("enter world failed: {other:?}")),
        }
    }
}

async fn inventory_response(client: &mut HeadlessClient, context: &str) -> Res<LedgerPart> {
    let result = client
        .recv_until(WAIT, |msg| match msg {
            ServerMessage::InventorySync { gold, bag, .. } => Some(Ok((gold, bag))),
            ServerMessage::Error { code, message } => {
                Some(Err(format!("server error {code}: {message}")))
            }
            _ => None,
        })
        .await
        .map_err(|e| format!("{context}: {e}"))?
        .map_err(|e| format!("{context}: {e}"))?;
    Ok(LedgerPart {
        gold: result.0,
        bag: bag_map(result.1)?,
    })
}

struct LedgerPart {
    gold: u64,
    bag: BTreeMap<u8, (String, u32)>,
}

/// Request the catalog and read the live limited stock.
async fn catalog_stock(client: &mut HeadlessClient, duplicates: &mut Vec<u64>) -> Res<u32> {
    client
        .send(&ClientMessage::VendorCatalogRequest {
            npc_entity_id: VENDOR,
        })
        .await?;
    let items = client
        .recv_until(WAIT, |msg| match msg {
            ServerMessage::VendorCatalog {
                npc_entity_id,
                items,
                ..
            } if npc_entity_id == VENDOR => Some(Ok(items)),
            ServerMessage::Spawn {
                entity_id,
                kind,
                name,
                ..
            } if kind == "player" && name == NAME => {
                duplicates.push(entity_id);
                None
            }
            ServerMessage::Error { code, message } => Some(Err(format!(
                "catalog request: server error {code}: {message}"
            ))),
            _ => None,
        })
        .await??;
    let item = items
        .iter()
        .find(|i| i.item_id == SALVE)
        .ok_or_else(|| format!("vendor catalog is missing {SALVE}"))?;
    if u64::from(item.buy_price) != buy_price(SALVE)
        || u64::from(item.sell_price) != sell_price(SALVE)
    {
        return Err(format!(
            "vendor price for {SALVE}: expected buy {}/sell {}, actual buy {}/sell {}",
            buy_price(SALVE),
            sell_price(SALVE),
            item.buy_price,
            item.sell_price
        ));
    }
    item.stock_remaining
        .ok_or_else(|| format!("vendor catalog did not report stock_remaining for {SALVE}"))
}

async fn acknowledged(client: &mut HeadlessClient, ledger: &mut Ledger, trade: &Trade) -> Res<()> {
    let next = ledger.after(trade)?;
    client.send(&trade.message()).await?;
    let context = format!("acknowledged trade {trade:?}");
    let part = inventory_response(client, &context).await?;
    let stock = catalog_stock(client, &mut Vec::new()).await?;
    let actual = Ledger {
        gold: part.gold,
        bag: part.bag,
        stock,
    };
    let diff = ledger_diff(&next, &actual);
    if !diff.is_empty() {
        return Err(format!("{context}: state mismatch\n{}", diff.join("\n")));
    }
    *ledger = next;
    Ok(())
}

async fn step(client: &mut HeadlessClient, info: &SessionInfo, right: bool) -> Res<Vec3> {
    let yaw = if right {
        -std::f32::consts::FRAC_PI_2
    } else {
        std::f32::consts::FRAC_PI_2
    };
    let seq = client.send_move(1, 0, 0, yaw, false).await?;
    client
        .recv_until(WAIT, |msg| match msg {
            ServerMessage::WorldSnapshot {
                last_processed_seq,
                entities,
                ..
            } if last_processed_seq >= seq => entities
                .into_iter()
                .find(|e| e.entity_id == info.entity_id)
                .map(|e| Ok(e.position)),
            ServerMessage::Error { code, message } => {
                Some(Err(format!("server error {code}: {message}")))
            }
            _ => None,
        })
        .await
        .and_then(|r| r)
        .map_err(|e| format!("waiting for movement: {e}"))
}

async fn drop_herb(client: &mut HeadlessClient, ledger: &mut Ledger) -> Res<()> {
    acknowledged(client, ledger, &Trade::Buy(HERB, 1)).await?;
    let slot = ledger.slot_of(HERB).ok_or("ledger: herb missing")?;
    client
        .send(&ClientMessage::ItemDrop { bag_slot: slot })
        .await?;
    ledger.bag.remove(&slot);
    let part = inventory_response(client, "drop herb").await?;
    let stock = catalog_stock(client, &mut Vec::new()).await?;
    let actual = Ledger {
        gold: part.gold,
        bag: part.bag,
        stock,
    };
    let diff = ledger_diff(ledger, &actual);
    if !diff.is_empty() {
        return Err(format!("drop herb: state mismatch\n{}", diff.join("\n")));
    }
    Ok(())
}

async fn move_near_vendor(
    client: &mut HeadlessClient,
    info: &SessionInfo,
    current: Vec3,
) -> Res<Vec3> {
    let right = current.x < 42.0;
    let moved = step(client, info, right).await?;
    if moved.planar_distance(&current) < 0.01 {
        return Err(format!(
            "movement did not change position: before {current:?}, after {moved:?}"
        ));
    }
    Ok(moved)
}

/// Accept only the previous state or the state after the single in-flight trade.
/// Both the client and SQLite must agree on the same candidate.
fn reconcile(
    context: &str,
    before: &Ledger,
    pending: Option<(&Trade, &Ledger)>,
    position: &Vec3,
    live: Option<(&Ledger, u32, &Vec3)>,
    db: &Persisted,
) -> Result<bool, String> {
    let compare = |expected: &Ledger| {
        let mut lines = Vec::new();
        if let Some((actual, zone, pos)) = live {
            let d = ledger_diff(expected, actual);
            if !d.is_empty() {
                lines.push(" client:".to_string());
                lines.extend(d);
            }
            if let Some(d) = position_diff(position, pos) {
                if !lines.iter().any(|l| l == " client:") {
                    lines.push(" client:".to_string());
                }
                lines.push(d);
            }
            if zone != KINGSMARKET {
                lines.push(format!(
                    " client zone: expected {KINGSMARKET}, actual {zone}"
                ));
            }
        }
        let mut d = ledger_diff(expected, &db.ledger);
        if let Some(p) = position_diff(position, &db.position) {
            d.push(p);
        }
        if db.zone != KINGSMARKET {
            d.push(format!(
                "  zone: expected {KINGSMARKET}, actual {}",
                db.zone
            ));
        }
        if !d.is_empty() {
            lines.push(" SQLite:".to_string());
            lines.extend(d);
        }
        lines
    };

    let before_diff = compare(before);
    if let Some((trade, after)) = pending {
        let after_diff = compare(after);
        if after_diff.is_empty() {
            return Ok(true);
        }
        if before_diff.is_empty() {
            return Ok(false);
        }
        return Err(format!(
            "{context}: state mismatch; in-flight {trade:?} must be applied exactly once or not at all\n\
             compared with trade applied:\n{}\n\
             compared with trade not applied:\n{}",
            after_diff.join("\n"),
            before_diff.join("\n")
        ));
    }
    if before_diff.is_empty() {
        Ok(false)
    } else {
        Err(format!(
            "{context}: state mismatch\n{}",
            before_diff.join("\n")
        ))
    }
}

async fn enter(
    client: HeadlessClient,
    character: u64,
    retries: &mut usize,
    failures: &mut Vec<String>,
    context: &str,
) -> Res<(HeadlessClient, SessionInfo, Ledger)> {
    let (mut client, info) = login(client, character, retries)
        .await
        .map_err(|e| format!("{context}: {e}"))?;
    let part = inventory_response(&mut client, context).await?;
    let mut duplicates = Vec::new();
    let stock = catalog_stock(&mut client, &mut duplicates)
        .await
        .map_err(|e| format!("{context}: {e}"))?;
    if !duplicates.is_empty() {
        failures.push(format!(
            "{context}: duplicate session: expected one entity for {NAME}, also saw player entities {duplicates:?}"
        ));
    }
    Ok((
        client,
        info,
        Ledger {
            gold: part.gold,
            bag: part.bag,
            stock,
        },
    ))
}

async fn check_sold_out(
    server: &TestServer,
    client: &mut HeadlessClient,
    character: u64,
    ledger: &Ledger,
    context: &str,
) -> Res<()> {
    client
        .send(&Trade::Buy(SALVE, 1).message())
        .await
        .map_err(|e| format!("{context}: {e}"))?;
    client
        .recv_until(WAIT, |msg| match msg {
            ServerMessage::Error { code, message } => Some(if code == "sold_out" {
                Ok(())
            } else {
                Err(format!(
                    "expected sold_out, actual server error {code}: {message}"
                ))
            }),
            ServerMessage::InventorySync { gold, bag, .. } => Some(Err(format!(
                "expected sold_out, actual inventory change: gold {gold}, bag {bag:?}"
            ))),
            _ => None,
        })
        .await
        .and_then(|r| r)
        .map_err(|e| format!("{context}: purchase after selling out: {e}"))?;
    let stock = catalog_stock(client, &mut Vec::new()).await?;
    if stock != ledger.stock {
        return Err(format!(
            "{context}: limited stock {SALVE}: expected {}, actual {stock}",
            ledger.stock
        ));
    }
    let db = read_db(server, character)?;
    let diff = ledger_diff(ledger, &db.ledger);
    if !diff.is_empty() {
        return Err(format!(
            "{context}: SQLite state mismatch after sold-out purchase\n{}",
            diff.join("\n")
        ));
    }
    Ok(())
}

pub async fn run() -> Res<()> {
    let mut server = TestServer::new()?;
    println!(
        "m20_relog_race: starting isolated server {} (ignoring --addr)",
        server.binary.display()
    );
    let mut failures = Vec::new();
    let outcome = scenario(&mut server, &mut failures).await;
    let mut result = outcome;
    if !failures.is_empty() {
        let mut message = format!(
            "{} state mismatch(es) during fast reconnects\n{}",
            failures.len(),
            failures.join("\n")
        );
        if let Err(e) = &result {
            message.push_str(&format!("\nfurther error: {e}"));
        }
        result = Err(message);
    }
    if result.is_ok() {
        if let Err(e) = server.stop().await {
            result = Err(e);
        }
    }
    result.map_err(|e| {
        format!(
            "{e}\n--- test server log (last 30 lines) ---\n{}",
            server.tail()
        )
    })
}

async fn scenario(server: &mut TestServer, failures: &mut Vec<String>) -> Res<()> {
    server.start().await?;
    let mut client = connected(&server.addr).await?;
    client.register_account(EMAIL, PASSWORD).await?;
    let character = client
        .create_character(NAME, "warrior", CharacterAppearance::default())
        .await?
        .character_id;
    drop(client);
    server.stop().await?;

    // The server has no gold-granting flag. Seed only this disposable database
    // with loot, and place the new character next to Odette in Kingsmarket.
    {
        let mut conn = sql(Connection::open(server.db()))?;
        let tx = sql(conn.transaction())?;
        sql(tx.execute(
            "UPDATE characters SET zone_id = ?1, pos_x = 41.8, pos_y = 0, pos_z = 12.0, gold = 0 WHERE id = ?2",
            params![KINGSMARKET, character as i64],
        ))?;
        sql(tx.execute(
            "DELETE FROM character_inventory WHERE character_id = ?1",
            [character as i64],
        ))?;
        for slot in 0..3u8 {
            sql(tx.execute(
                "INSERT INTO character_inventory (character_id, slot, item_id, quantity) VALUES (?1, ?2, ?3, 20)",
                params![character as i64, slot, LOOT],
            ))?;
        }
        sql(tx.commit())?;
    }
    server.start().await?;

    let mut ledger = Ledger {
        gold: 0,
        bag: (0..3u8)
            .map(|slot| (slot, (LOOT.to_string(), 20)))
            .collect(),
        stock: 3,
    };
    let mut retries = 0;
    let c = connected(&server.addr).await?;
    let (mut client, mut info, actual) =
        enter(c, character, &mut retries, failures, "initial login").await?;
    let mut position = info.position;
    let db = read_db(server, character)?;
    reconcile(
        "initial login",
        &ledger,
        None,
        &position,
        Some((&actual, info.zone_id, &info.position)),
        &db,
    )?;

    acknowledged(&mut client, &mut ledger, &Trade::Sell(0, 20)).await?;
    acknowledged(&mut client, &mut ledger, &Trade::Sell(1, 20)).await?;
    acknowledged(&mut client, &mut ledger, &Trade::Buy(SALVE, 1)).await?;

    let mut applied = 0;
    let mut not_applied = 0;
    for cycle in 1..=CYCLES {
        let abrupt = cycle % 2 == 0;
        let mode = if abrupt { "abrupt RST" } else { "normal close" };
        let mut pending: Option<Trade> = None;
        let mut description = String::new();

        // Prepare half of the new connections beforehand to maximize the race.
        // The other half connect only after the old connection has closed.
        let prepared = if cycle % 2 == 1 {
            Some(connected(&server.addr).await?)
        } else {
            None
        };

        let step_result: Res<()> = async {
            match (cycle - 1) % 5 {
                0 => {
                    let trade = if ledger.stock > 0 {
                        Trade::Buy(SALVE, 1)
                    } else {
                        Trade::Buy(POTION, 1)
                    };
                    acknowledged(&mut client, &mut ledger, &trade).await?;
                    description = format!("acknowledged {trade:?}");
                }
                1 => {
                    let trade = ledger.sale(cycle % 10 == 7)?;
                    acknowledged(&mut client, &mut ledger, &trade).await?;
                    description = format!("acknowledged {trade:?}");
                }
                2 => {
                    pending = Some(if ledger.stock > 0 {
                        Trade::Buy(SALVE, 1)
                    } else {
                        Trade::Buy(POTION, 1)
                    });
                }
                3 => {
                    pending = Some(ledger.sale(cycle % 10 == 4)?);
                }
                _ => {
                    // Item drops are not committed immediately on main, so reconnecting
                    // must wait for the disconnect save to persist them.
                    drop_herb(&mut client, &mut ledger).await?;
                    description = "acknowledged item drop".to_string();
                    return Ok(());
                }
            }
            position = move_near_vendor(&mut client, &info, position).await?;
            // On half of the acknowledged trade cycles, drop an item as the last
            // acknowledged mutation before disconnecting.
            if (cycle - 1) % 5 < 2 && ((cycle - 1) / 5) % 2 == 1 {
                drop_herb(&mut client, &mut ledger).await?;
                description.push_str(", then acknowledged item drop");
            }
            Ok(())
        }
        .await;
        step_result.map_err(|e| format!("cycle {cycle}/{CYCLES}: {e}"))?;

        let after = match &pending {
            Some(trade) => {
                description = format!("in-flight {trade:?}");
                let after = ledger.after(trade)?;
                client.send(&trade.message()).await?;
                Some(after)
            }
            None => None,
        };
        let context = format!("cycle {cycle}/{CYCLES} ({description}, {mode})");

        if abrupt {
            client.abort_connection()?;
        } else {
            client.close_normally().await?;
        }
        let next = match prepared {
            Some(c) => c,
            None => connected(&server.addr).await?,
        };
        let (new_client, new_info, actual) =
            enter(next, character, &mut retries, failures, &context).await?;
        client = new_client;
        info = new_info;
        let db = read_db(server, character)?;
        match reconcile(
            &context,
            &ledger,
            pending.as_ref().zip(after.as_ref()),
            &position,
            Some((&actual, info.zone_id, &info.position)),
            &db,
        ) {
            Ok(true) => {
                applied += 1;
                ledger = after.expect("pending trade");
            }
            Ok(false) => {
                if pending.is_some() {
                    not_applied += 1;
                }
            }
            Err(e) => {
                eprintln!("m20_relog_race: {e}");
                failures.push(e);
                // Continue from the observed session so later cycles can reveal
                // additional mismatches. The run still fails at the end.
                ledger = actual;
                position = info.position;
            }
        }

        if ledger.stock == 0 && cycle % 10 == 0 {
            if let Err(e) = check_sold_out(server, &mut client, character, &ledger, &context).await
            {
                failures.push(e);
            }
        }
    }

    // Exhaust any limited stock left if an in-flight purchase was discarded.
    while ledger.stock > 0 {
        acknowledged(&mut client, &mut ledger, &Trade::Buy(SALVE, 1)).await?;
    }
    if applied == 0 {
        failures.push("no in-flight buy or sell was applied during the 50 reconnects".to_string());
    }

    // Leave a mutation that only the disconnect/shutdown save is guaranteed to persist.
    position = move_near_vendor(&mut client, &info, position).await?;
    if let Err(e) = drop_herb(&mut client, &mut ledger).await {
        failures.push(format!("before server restart: {e}"));
    }

    // Restart while the character is still in the world.
    server.stop().await?;
    drop(client);
    let db = read_db(server, character)?;
    if let Err(e) = reconcile("after server shutdown", &ledger, None, &position, None, &db) {
        failures.push(e);
    }

    server.start().await?;
    let c = connected(&server.addr).await?;
    let (mut client, info, actual) =
        enter(c, character, &mut retries, failures, "after server restart").await?;
    let db = read_db(server, character)?;
    match reconcile(
        "after server restart",
        &ledger,
        None,
        &position,
        Some((&actual, info.zone_id, &info.position)),
        &db,
    ) {
        Ok(_) => {
            if let Err(e) = check_sold_out(
                server,
                &mut client,
                character,
                &ledger,
                "after server restart",
            )
            .await
            {
                failures.push(e);
            }
        }
        Err(e) => failures.push(e),
    }

    println!(
        "m20_relog_race: {CYCLES} reconnects; in-flight trades applied: {applied}, not applied: {not_applied}; immediate login retries: {retries}; mismatches: {}; final gold: {}, limited stock: {}",
        failures.len(),
        ledger.gold,
        ledger.stock
    );
    client.close_normally().await?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ledger_sale_does_not_restore_limited_stock() {
        let mut ledger = Ledger {
            gold: 100,
            bag: BTreeMap::new(),
            stock: 3,
        };
        ledger.apply(&Trade::Buy(SALVE, 2)).unwrap();
        ledger.apply(&Trade::Sell(0, 1)).unwrap();
        assert_eq!(ledger.gold, 16);
        assert_eq!(ledger.stock, 1);
        assert_eq!(ledger.bag.get(&0), Some(&(SALVE.to_string(), 1)));
    }

    #[test]
    fn diff_names_every_mismatched_field() {
        let expected = Ledger {
            gold: 100,
            bag: BTreeMap::new(),
            stock: 2,
        };
        let mut actual = expected.clone();
        assert!(ledger_diff(&expected, &actual).is_empty());
        actual.gold = 124;
        actual.bag.insert(3, (SALVE.to_string(), 1));
        actual.stock = 3;
        let diff = ledger_diff(&expected, &actual).join("\n");
        assert!(diff.contains("gold: expected 100, actual 124"));
        assert!(diff.contains("bag slot 3: expected <empty>, actual silverleaf_salve x1"));
        assert!(diff.contains("limited stock silverleaf_salve: expected 2, actual 3"));
    }

    #[test]
    fn in_flight_trade_must_be_atomic() {
        let before = Ledger {
            gold: 100,
            bag: BTreeMap::new(),
            stock: 3,
        };
        let trade = Trade::Buy(SALVE, 1);
        let after = before.after(&trade).unwrap();
        let position = Vec3 {
            x: 42.0,
            y: 0.0,
            z: 12.0,
        };
        let mut db = Persisted {
            ledger: before.clone(),
            zone: KINGSMARKET,
            position,
        };
        let check = |db: &Persisted| {
            reconcile(
                "cycle",
                &before,
                Some((&trade, &after)),
                &position,
                Some((&db.ledger, KINGSMARKET, &position)),
                db,
            )
        };
        assert_eq!(check(&db), Ok(false));
        db.ledger = after.clone();
        assert_eq!(check(&db), Ok(true));
        db.ledger = after.clone();
        db.ledger.stock = 3;
        assert!(check(&db).unwrap_err().contains("limited stock"));
    }
}
