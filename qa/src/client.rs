//! Async headless TCP client for black-box testing against `aethervale-server`.

use std::sync::atomic::{AtomicU64, Ordering};

static QA_REQUEST_SEQ: AtomicU64 = AtomicU64::new(1);

fn next_qa_request_id(prefix: &str) -> String {
    let n = QA_REQUEST_SEQ.fetch_add(1, Ordering::Relaxed);
    format!("qa-{prefix}-{n}")
}
use crate::protocol::{
    encode_frame, BagSlot, CharacterAppearance, CharacterSummary, ClientMessage, CraftRecipeDef,
    DerivedStats, EntitySnapshot, EquipmentSlots, FriendEntry, GuildInfo, QuestEntry,
    ServerMessage, Vec3, VendorCatalogItem, MAX_FRAME_LEN, MIN_FRAME_LEN, PROTOCOL_VERSION,
    SERVER_TICK_RATE,
};
use std::time::Duration;
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::TcpStream;
use tokio::time::{timeout, Instant};

#[allow(dead_code)]
#[derive(Debug, Clone)]
pub struct AuthInfo {
    pub account_id: u64,
    pub email: String,
    pub max_characters: u32,
    pub characters: Vec<CharacterSummary>,
}

#[allow(dead_code)]
#[derive(Debug, Clone)]
pub struct SessionInfo {
    pub character_id: u64,
    pub entity_id: u64,
    pub zone_id: u32,
    pub server_tick: u64,
    pub name: String,
    pub class_id: String,
    pub appearance: CharacterAppearance,
    pub position: Vec3,
    pub yaw: f32,
    pub hp: u32,
    pub max_hp: u32,
    pub resource_type: String,
    pub resource: u32,
    pub max_resource: u32,
    pub level: u32,
    pub xp: u32,
    pub xp_to_next: u32,
}

#[derive(Debug, Clone)]
pub struct NpcSpawn {
    pub entity_id: u64,
    pub archetype: String,
    pub name: String,
    pub position: Vec3,
    pub hp: u32,
    pub max_hp: u32,
    pub level: u32,
    pub state: String,
}

#[derive(Debug, Clone)]
pub struct InventoryState {
    pub gold: u64,
    pub bag_capacity: u8,
    pub bag: Vec<BagSlot>,
    pub equipment: EquipmentSlots,
    pub stats: DerivedStats,
}

/// Protocol v12: `LoginOk` and `ZoneTransfer` set the client's current zone
/// epoch to their `transfer_epoch` (messages.md, Protocol v12). A `LoginOk`
/// legitimately resets it (normally to 0) when a player goes back to character
/// select and re-enters the world on the same connection, so whoever reads a
/// frame straight off the socket, in arrival order, stores the epoch as given.
fn set_epoch(epoch: &AtomicU64, e: u64) {
    epoch.store(e, Ordering::SeqCst);
}

fn track_epoch_arcs(epoch: &AtomicU64, self_id: &AtomicU64, msg: &ServerMessage) {
    if let ServerMessage::LoginOk { entity_id, .. } = msg {
        self_id.store(*entity_id, Ordering::SeqCst);
    }
    if let Some(e) = crate::protocol::server_transfer_epoch(msg) {
        set_epoch(epoch, e);
    }
}

pub(crate) type MessageObserver = Box<dyn FnMut(Option<&ServerMessage>) + Send>;

#[derive(Default)]
struct InboxState {
    queue: std::collections::VecDeque<ServerMessage>,
    closed: Option<Result<(), String>>,
    waker: Option<std::task::Waker>,
}

/// Opt-in reader used by the load suite: timestamps every message on arrival,
/// independently of when a scenario helper consumes it.
struct BackgroundReader {
    inbox: std::sync::Arc<std::sync::Mutex<InboxState>>,
    task: tokio::task::JoinHandle<()>,
}

impl Drop for BackgroundReader {
    fn drop(&mut self) {
        self.task.abort();
    }
}

#[cfg(unix)]
fn duplicate_stream(stream: &TcpStream) -> std::io::Result<std::net::TcpStream> {
    use std::os::fd::AsFd;
    Ok(std::net::TcpStream::from(
        stream.as_fd().try_clone_to_owned()?,
    ))
}

#[cfg(windows)]
fn duplicate_stream(stream: &TcpStream) -> std::io::Result<std::net::TcpStream> {
    use std::os::windows::io::AsSocket;
    Ok(std::net::TcpStream::from(
        stream.as_socket().try_clone_to_owned()?,
    ))
}

pub(crate) fn is_inventory_economy_conflict(code: &str, command: Option<&str>) -> bool {
    code == "economy_conflict" && command.is_some_and(is_inventory_action)
}

struct InventoryRetry {
    frame: Vec<u8>,
    retried: bool,
}

fn is_inventory_action(kind: &str) -> bool {
    matches!(
        kind,
        "LootPickup"
            | "ItemEquip"
            | "ItemUnequip"
            | "ItemUse"
            | "ItemDrop"
            | "WorldObjectInteract"
            | "CraftRequest"
            | "QuestTurnIn"
    )
}

struct BufferedPingFrame {
    message: ServerMessage,
    raw: Option<Vec<u8>>,
}

pub struct HeadlessClient {
    stream: TcpStream,
    next_seq: u32,
    background: Option<BackgroundReader>,
    /// Frames read while waiting for a Pong, delivered to later readers in order.
    ping_buffer: std::collections::VecDeque<BufferedPingFrame>,
    capturing_ping: bool,
    preserving_ping_frames: bool,
    captured_raw: Option<Vec<u8>>,
    /// Protocol v12: current zone epoch from the latest `LoginOk` / `ZoneTransfer`.
    zone_epoch: std::sync::Arc<AtomicU64>,
    /// Own entity id, used by the §8.4 Mixed-message rules.
    self_entity_id: std::sync::Arc<AtomicU64>,
    /// Protocol v12 §8.4 client-side filter model.
    epoch_filter: crate::epoch_filter::EpochFilter,
    /// Messages dropped by the §8.4 filter (type names), for assertions.
    dropped_by_filter: Vec<String>,
    /// Apply the §8.4 filter to inbound messages (default false; opt-in per test).
    filter_inbound: bool,
    /// Serializes writes between this client and its keepalive thread.
    write_gate: std::sync::Arc<std::sync::Mutex<Option<std::net::TcpStream>>>,
    /// Send-gap tracking and the running keepalive thread, when enabled.
    keepalive: Option<Keepalive>,
    inventory_retry: Option<InventoryRetry>,
    inventory_retry_count: u64,
    /// Enabled only for load bots.
    load_trace: Option<std::sync::Arc<crate::load_diagnostics::LoadTrace>>,
}
/// Gap between consecutive frames sent on one connection, tracked per label
/// (the collider a collision-walk client is currently probing).
#[derive(Default)]
struct GapState {
    last_send: Option<std::time::Instant>,
    label: String,
    /// label -> (max gap seconds, keepalive pings sent)
    per_label: std::collections::BTreeMap<String, (f64, u64)>,
    pings: u64,
}

struct Keepalive {
    state: std::sync::Arc<std::sync::Mutex<GapState>>,
    stop: std::sync::Arc<std::sync::atomic::AtomicBool>,
    wake: std::sync::mpsc::Sender<()>,
    thread: std::thread::JoinHandle<()>,
}

/// write_all on a non-blocking socket: waits briefly while the socket would block.
fn write_nonblocking(w: &std::net::TcpStream, mut bytes: &[u8]) -> std::io::Result<()> {
    use std::io::Write;
    while !bytes.is_empty() {
        match (&*w).write(bytes) {
            Ok(0) => {
                return Err(std::io::Error::new(
                    std::io::ErrorKind::WriteZero,
                    "socket write returned 0",
                ))
            }
            Ok(n) => bytes = &bytes[n..],
            Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => {
                std::thread::sleep(Duration::from_millis(1));
            }
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => {}
            Err(e) => return Err(e),
        }
    }
    Ok(())
}

impl GapState {
    fn note_send(&mut self, ping: bool) {
        let now = std::time::Instant::now();
        if let Some(prev) = self.last_send {
            let gap = now.duration_since(prev).as_secs_f64();
            let e = self.per_label.entry(self.label.clone()).or_insert((0.0, 0));
            if gap > e.0 {
                e.0 = gap;
            }
        }
        if ping {
            self.pings += 1;
            self.per_label
                .entry(self.label.clone())
                .or_insert((0.0, 0))
                .1 += 1;
        }
        self.last_send = Some(now);
    }
}

/// Idle time after which the keepalive thread sends a `Ping`.
const KEEPALIVE_IDLE: Duration = Duration::from_millis(1000);
/// How often the keepalive thread checks the idle time.
const KEEPALIVE_POLL: Duration = Duration::from_millis(250);

impl HeadlessClient {
    pub async fn connect(addr: &str) -> Result<Self, String> {
        let stream = timeout(Duration::from_secs(5), TcpStream::connect(addr))
            .await
            .map_err(|_| format!("timed out connecting to {addr}"))?
            .map_err(|e| format!("failed to connect to {addr}: {e}"))?;
        stream
            .set_nodelay(true)
            .map_err(|e| format!("failed to set TCP_NODELAY: {e}"))?;
        Ok(Self {
            stream,
            next_seq: 1,
            background: None,
            ping_buffer: std::collections::VecDeque::new(),
            capturing_ping: false,
            preserving_ping_frames: false,
            captured_raw: None,
            zone_epoch: std::sync::Arc::new(AtomicU64::new(0)),
            self_entity_id: std::sync::Arc::new(AtomicU64::new(0)),
            epoch_filter: crate::epoch_filter::EpochFilter::default(),
            dropped_by_filter: Vec::new(),
            filter_inbound: false,
            write_gate: std::sync::Arc::new(std::sync::Mutex::new(None)),
            keepalive: None,
            inventory_retry: None,
            inventory_retry_count: 0,
            load_trace: None,
        })
    }

    /// Start a background keepalive: whenever no frame has been sent on this
    /// connection for `KEEPALIVE_IDLE`, send a `Ping`. It runs on its own thread,
    /// so it keeps the connection alive even while the scenario thread is busy
    /// with synchronous work (path planning) and sends nothing. `Ping` is valid
    /// in every state after the handshake and resets the server's idle timer;
    /// the `Pong` replies are ignored by the scenario's receive loops.
    pub fn start_keepalive(&mut self) -> Result<(), String> {
        if self.keepalive.is_some() {
            return Ok(());
        }
        let state = std::sync::Arc::new(std::sync::Mutex::new(GapState {
            last_send: Some(std::time::Instant::now()),
            ..GapState::default()
        }));
        {
            let mut g = self.write_gate.lock().unwrap_or_else(|e| e.into_inner());
            if g.is_none() {
                // The duplicate shares file status flags with the tokio stream,
                // so it must stay non-blocking; writes use write_nonblocking.
                let w = duplicate_stream(&self.stream)
                    .map_err(|e| format!("failed to start keepalive: {e}"))?;
                *g = Some(w);
            }
        }
        let gate = std::sync::Arc::clone(&self.write_gate);
        let shared = std::sync::Arc::clone(&state);
        let stop = std::sync::Arc::new(std::sync::atomic::AtomicBool::new(false));
        let stop_thread = std::sync::Arc::clone(&stop);
        let (wake, wake_rx) = std::sync::mpsc::channel::<()>();
        // A dedicated OS thread, not a tokio task: synchronous path planning
        // (block_in_place) can occupy every runtime worker, which would stall
        // a tokio keepalive task exactly when the client is silent.
        let thread = std::thread::Builder::new()
            .name("qa-keepalive".into())
            .spawn(move || {
                let mut nonce = 0x6b61_0000_u64;
                while !stop_thread.load(std::sync::atomic::Ordering::SeqCst) {
                    match wake_rx.recv_timeout(KEEPALIVE_POLL) {
                        Err(std::sync::mpsc::RecvTimeoutError::Timeout) => {}
                        // The client was dropped (or the sender is gone).
                        _ => break,
                    }
                    let idle = {
                        let st = shared.lock().unwrap_or_else(|e| e.into_inner());
                        st.last_send.map(|t| t.elapsed()).unwrap_or_default()
                    };
                    if idle < KEEPALIVE_IDLE {
                        continue;
                    }
                    nonce += 1;
                    let frame = match crate::protocol::encode_client_message(&ClientMessage::Ping {
                        nonce,
                        client_time_ms: nonce,
                    }) {
                        Ok(f) => f,
                        Err(_) => continue,
                    };
                    let mut g = gate.lock().unwrap_or_else(|e| e.into_inner());
                    // Re-check: the scenario may have sent while we waited for the gate.
                    let idle = {
                        let st = shared.lock().unwrap_or_else(|e| e.into_inner());
                        st.last_send.map(|t| t.elapsed()).unwrap_or_default()
                    };
                    if idle < KEEPALIVE_IDLE {
                        continue;
                    }
                    if stop_thread.load(std::sync::atomic::Ordering::SeqCst) {
                        break;
                    }
                    let ok = match g.as_mut() {
                        Some(w) => write_nonblocking(w, &frame).is_ok(),
                        None => false,
                    };
                    drop(g);
                    if !ok {
                        break;
                    }
                    shared
                        .lock()
                        .unwrap_or_else(|e| e.into_inner())
                        .note_send(true);
                }
            })
            .map_err(|e| format!("failed to start keepalive thread: {e}"))?;
        self.keepalive = Some(Keepalive {
            state,
            stop,
            wake,
            thread,
        });
        Ok(())
    }

    /// Label subsequent sends (e.g. the collider being probed) for gap logging.
    pub fn set_gap_label(&mut self, label: &str) {
        if let Some(k) = &self.keepalive {
            k.state.lock().unwrap().label = label.to_string();
        }
    }

    /// Per-label (max send gap seconds, keepalive pings), and total pings.
    pub fn gap_report(&self) -> (Vec<(String, f64, u64)>, u64) {
        match &self.keepalive {
            Some(k) => {
                let st = k.state.lock().unwrap();
                (
                    st.per_label
                        .iter()
                        .map(|(l, (g, p))| (l.clone(), *g, *p))
                        .collect(),
                    st.pings,
                )
            }
            None => (Vec::new(), 0),
        }
    }

    /// Discard already-observed messages; the load observer retains current state.
    pub(crate) fn drain_background(&mut self) {
        self.ping_buffer.clear();
        if let Some(bg) = &self.background {
            bg.inbox.lock().unwrap().queue.clear();
        }
    }

    pub(crate) fn peer_addr(&self) -> Result<std::net::SocketAddr, String> {
        self.stream
            .peer_addr()
            .map_err(|e| format!("failed to read peer address: {e}"))
    }

    /// Start continuous reading. The observer receives every message, and
    /// `None` when the connection closes or fails.
    pub(crate) fn start_background_reader(
        &mut self,
        observer: MessageObserver,
    ) -> Result<(), String> {
        let epoch = std::sync::Arc::clone(&self.zone_epoch);
        let self_id = std::sync::Arc::clone(&self.self_entity_id);
        let mut observer = observer;
        let mut stream = duplicate_stream(&self.stream)
            .and_then(TcpStream::from_std)
            .map_err(|e| format!("failed to start background reader: {e}"))?;
        let inbox = std::sync::Arc::new(std::sync::Mutex::new(InboxState::default()));
        let shared = std::sync::Arc::clone(&inbox);
        let task = tokio::spawn(async move {
            loop {
                let result: Result<ServerMessage, Option<String>> = async {
                    let mut header = [0u8; 4];
                    let io_err = |e: std::io::Error| {
                        if matches!(
                            e.kind(),
                            std::io::ErrorKind::UnexpectedEof
                                | std::io::ErrorKind::ConnectionReset
                                | std::io::ErrorKind::BrokenPipe
                        ) {
                            None
                        } else {
                            Some(format!("socket read error: {e}"))
                        }
                    };
                    stream.read_exact(&mut header).await.map_err(io_err)?;
                    let len = u32::from_be_bytes(header) as usize;
                    if !(MIN_FRAME_LEN..=MAX_FRAME_LEN).contains(&len) {
                        return Err(Some(format!("server sent out-of-range frame length {len}")));
                    }
                    let mut payload = vec![0u8; len];
                    stream.read_exact(&mut payload).await.map_err(io_err)?;
                    serde_json::from_slice(&payload)
                        .map_err(|e| Some(format!("invalid server JSON ({e})")))
                }
                .await;
                if let Ok(msg) = &result {
                    track_epoch_arcs(&epoch, &self_id, msg);
                }
                match &result {
                    Ok(msg) => observer(Some(msg)),
                    Err(_) => observer(None),
                }
                let mut state = shared.lock().unwrap();
                let stop = result.is_err();
                match result {
                    Ok(msg) => state.queue.push_back(msg),
                    Err(e) => {
                        state.closed = Some(match e {
                            Some(e) => Err(e),
                            None => Ok(()),
                        })
                    }
                }
                if let Some(w) = state.waker.take() {
                    w.wake();
                }
                if stop {
                    break;
                }
            }
        });
        self.background = Some(BackgroundReader { inbox, task });
        Ok(())
    }

    /// Close the connection normally (TCP FIN).
    pub(crate) async fn close_normally(mut self) -> Result<(), String> {
        self.stream
            .shutdown()
            .await
            .map_err(|e| format!("failed to shut down TCP stream: {e}"))
    }

    /// Send a TCP FIN on the write half without dropping the client, so the
    /// caller can keep reading until the server closes its side (EOF).
    pub(crate) async fn shutdown_write(&mut self) -> Result<(), String> {
        self.stream
            .shutdown()
            .await
            .map_err(|e| format!("failed to shut down TCP stream: {e}"))
    }

    /// Close the connection abruptly with a TCP reset.
    pub(crate) fn abort_connection(self) -> Result<(), String> {
        self.stream
            .set_zero_linger()
            .map_err(|e| format!("failed to set TCP reset: {e}"))?;
        drop(self);
        Ok(())
    }

    pub(crate) fn enable_load_trace(
        &mut self,
        trace: std::sync::Arc<crate::load_diagnostics::LoadTrace>,
    ) {
        self.load_trace = Some(trace);
    }

    /// Send arbitrary raw bytes on the TCP stream (for negative framing tests).
    pub async fn send_raw_bytes(&mut self, bytes: &[u8]) -> Result<(), String> {
        if let Some(trace) = self.load_trace.clone() {
            trace.sent(bytes);
            let limit = crate::load_diagnostics::MAX_WAIT;
            return timeout(limit, self.send_raw_bytes_inner(bytes))
                .await
                .map_err(|_| trace.timeout("sending a command to the server", limit))?;
        }
        self.send_raw_bytes_inner(bytes).await
    }

    async fn send_raw_bytes_inner(&mut self, bytes: &[u8]) -> Result<(), String> {
        if self.keepalive.is_some() {
            let res = {
                let mut g = self.write_gate.lock().unwrap_or_else(|e| e.into_inner());
                match g.as_mut() {
                    Some(w) => write_nonblocking(w, bytes),
                    None => Err(std::io::Error::other("keepalive writer missing")),
                }
            }
            .map_err(|e| format!("write_all failed: {e}"));
            if res.is_ok() {
                if let Some(k) = &self.keepalive {
                    k.state.lock().unwrap().note_send(false);
                }
            }
            return res;
        }
        let res = self
            .stream
            .write_all(bytes)
            .await
            .map_err(|e| format!("write_all failed: {e}"));
        if res.is_ok() {
            if let Some(k) = &self.keepalive {
                k.state.lock().unwrap().note_send(false);
            }
        }
        res
    }

    /// Send a length-prefixed frame with an arbitrary payload (for malformed UTF-8 / JSON tests).
    pub async fn send_raw_payload(&mut self, payload: &[u8]) -> Result<(), String> {
        let frame = encode_frame(payload)?;
        self.send_raw_bytes(&frame).await
    }

    fn track_inventory_action(&mut self, kind: &str, frame: &[u8]) {
        if is_inventory_action(kind) {
            self.inventory_retry = Some(InventoryRetry {
                frame: frame.to_vec(),
                retried: false,
            });
        } else if !matches!(kind, "MoveInput" | "Ping" | "ZoneTransferReady") {
            self.inventory_retry = None;
        }
    }

    /// Send a typed client message, adding the current epoch to gameplay commands.
    pub async fn send(&mut self, msg: &ClientMessage) -> Result<(), String> {
        let frame = crate::protocol::encode_client_message_with_epoch(
            msg,
            self.zone_epoch.load(Ordering::SeqCst),
        )?;
        let mut value = serde_json::from_slice::<serde_json::Value>(&frame[4..])
            .map_err(|e| format!("serialize failed: {e}"))?;
        let kind = value
            .get("type")
            .and_then(|t| t.as_str())
            .unwrap_or("")
            .to_string();
        let frame = if is_inventory_action(&kind) {
            if value.get("request_id").and_then(|v| v.as_str()).is_none() {
                value["request_id"] = serde_json::Value::String(next_qa_request_id("inventory"));
            }
            let payload =
                serde_json::to_vec(&value).map_err(|e| format!("serialize failed: {e}"))?;
            encode_frame(&payload)?
        } else {
            frame
        };
        self.send_raw_bytes(&frame).await?;
        self.track_inventory_action(&kind, &frame);
        Ok(())
    }

    /// Shared retry for inventory actions rejected during an economy commit.
    /// Resends the original frame, including any identifiers, once after 250 ms.
    pub(crate) async fn retry_inventory_conflict(
        &mut self,
        code: &str,
        message: &str,
        command: Option<&str>,
        request_id: Option<&str>,
    ) -> Result<bool, String> {
        if !is_inventory_economy_conflict(code, command) {
            return Ok(false);
        }
        if let Some(retry) = &self.inventory_retry {
            let sent: serde_json::Value = serde_json::from_slice(&retry.frame[4..])
                .map_err(|e| format!("invalid stored inventory command: {e}"))?;
            if sent.get("type").and_then(|t| t.as_str()) != command
                || sent.get("request_id").and_then(|t| t.as_str()) != request_id
            {
                return Ok(false);
            }
        }
        let Some(retry) = self.inventory_retry.as_mut() else {
            return Ok(false);
        };
        if retry.retried {
            self.inventory_retry = None;
            return Err(format!(
                "economy_conflict persisted after one inventory action retry: {message}"
            ));
        }
        retry.retried = true;
        let frame = retry.frame.clone();
        tokio::time::sleep(Duration::from_millis(250)).await;
        self.send_raw_bytes(&frame).await?;
        self.inventory_retry_count += 1;
        Ok(true)
    }

    /// Send a raw JSON client message without attaching the zone epoch.
    /// Inventory actions without a string `request_id` get one, as with `send`.
    pub async fn send_json_exact(&mut self, value: &serde_json::Value) -> Result<(), String> {
        let kind = value.get("type").and_then(|t| t.as_str()).unwrap_or("");
        let mut tagged;
        let outgoing = if is_inventory_action(kind)
            && value.get("request_id").and_then(|v| v.as_str()).is_none()
        {
            tagged = value.clone();
            tagged["request_id"] = serde_json::Value::String(next_qa_request_id("inventory"));
            &tagged
        } else {
            value
        };
        let payload = serde_json::to_vec(outgoing).map_err(|e| format!("serialize failed: {e}"))?;
        self.send_raw_payload(&payload).await?;
        let kind = value.get("type").and_then(|t| t.as_str()).unwrap_or("");
        if is_inventory_action(kind) {
            let frame = encode_frame(&payload)?;
            self.track_inventory_action(kind, &frame);
        } else if !matches!(kind, "MoveInput" | "Ping" | "ZoneTransferReady") {
            self.inventory_retry = None;
        }
        Ok(())
    }

    /// Current protocol v12 zone epoch.
    pub fn zone_epoch(&self) -> u64 {
        self.zone_epoch.load(Ordering::SeqCst)
    }

    /// Next movement sequence number that `send_move` will use.
    pub fn next_move_seq(&self) -> u32 {
        self.next_seq
    }

    /// Send a `MoveInput` with an explicit sequence number and explicit epoch
    /// (`None` omits `zone_epoch`). Does not change the tracked epoch.
    pub async fn send_move_with_epoch(
        &mut self,
        seq: u32,
        forward: i8,
        yaw: f32,
        run: bool,
        epoch: Option<u64>,
    ) -> Result<(), String> {
        if seq >= self.next_seq {
            self.next_seq = seq + 1;
        }
        let mut v = serde_json::json!({
            "type": "MoveInput", "seq": seq, "forward": forward, "strafe": 0,
            "turn": 0, "yaw": yaw, "run": run
        });
        if let Some(e) = epoch {
            v["zone_epoch"] = serde_json::Value::from(e);
        }
        self.send_json_exact(&v).await
    }

    /// Enable or disable the §8.4 inbound filter model.
    pub fn set_filter_inbound(&mut self, on: bool) {
        self.filter_inbound = on;
    }

    pub fn dropped_by_filter(&self) -> &[String] {
        &self.dropped_by_filter
    }

    pub fn epoch_filter(&self) -> &crate::epoch_filter::EpochFilter {
        &self.epoch_filter
    }

    /// Feed a raw server JSON message through the §8.4 model as if it arrived now.
    pub fn model_inbound(&mut self, value: &serde_json::Value) -> crate::epoch_filter::Decision {
        self.epoch_filter.observe(value)
    }

    /// `VendorBuy` with an explicit `request_id` (retries reuse the id).
    pub async fn vendor_buy_with_id(
        &mut self,
        npc_entity_id: u64,
        item_id: &str,
        quantity: u32,
        request_id: &str,
    ) -> Result<(), String> {
        self.send(&ClientMessage::VendorBuy {
            npc_entity_id,
            item_id: item_id.to_string(),
            quantity,
            request_id: request_id.to_string(),
        })
        .await
    }

    /// `VendorSell` with an explicit `request_id`.
    pub async fn vendor_sell_with_id(
        &mut self,
        npc_entity_id: u64,
        bag_slot: u8,
        quantity: u32,
        request_id: &str,
    ) -> Result<(), String> {
        self.send(&ClientMessage::VendorSell {
            npc_entity_id,
            bag_slot,
            quantity,
            request_id: request_id.to_string(),
        })
        .await
    }

    fn note_inbound(&mut self, msg: &ServerMessage) {
        if let ServerMessage::LoginOk { entity_id, .. } = msg {
            self.self_entity_id.store(*entity_id, Ordering::SeqCst);
        }
        // With the background reader running, every frame was already applied
        // to the epoch by the reader, in arrival order, before it was queued.
        // A frame recv() hands back from that queue can therefore be older than
        // what the reader has applied (for example the LoginOk before a
        // ZoneTransfer, or anything before a re-enter LoginOk that reset the
        // epoch), so it must not change the epoch again. Only messages that
        // recv() reads directly from the socket set the epoch here.
        if self.background.is_none() {
            if let Some(e) = crate::protocol::server_transfer_epoch(msg) {
                set_epoch(&self.zone_epoch, e);
            }
        }
        if let Ok(value) = serde_json::to_value(msg) {
            let decision = self.epoch_filter.observe(&value);
            if decision != crate::epoch_filter::Decision::Apply {
                let ty = value
                    .get("type")
                    .and_then(|t| t.as_str())
                    .unwrap_or("?")
                    .to_string();
                self.dropped_by_filter.push(format!("{ty}:{decision:?}"));
            }
        }
    }

    /// True when the §8.4 model says this inbound message must be dropped.
    fn inbound_dropped(&self, msg: &ServerMessage) -> bool {
        if !self.filter_inbound {
            return false;
        }
        match serde_json::to_value(msg) {
            Ok(value) => self.epoch_filter.peek(&value) != crate::epoch_filter::Decision::Apply,
            Err(_) => false,
        }
    }

    /// Send a `MoveInput` with an automatically incremented sequence number, returning the `seq` used.
    pub async fn send_move(
        &mut self,
        forward: i8,
        strafe: i8,
        turn: i8,
        yaw: f32,
        run: bool,
    ) -> Result<u32, String> {
        let seq = self.next_seq;
        self.next_seq += 1;
        self.send(&ClientMessage::MoveInput {
            seq,
            forward,
            strafe,
            turn,
            yaw,
            run,
        })
        .await?;
        Ok(seq)
    }

    /// Send `TargetSelect`.
    pub async fn select_target(&mut self, target_id: Option<u64>) -> Result<(), String> {
        self.send(&ClientMessage::TargetSelect { target_id }).await
    }

    /// Send `AbilityUse`.
    pub async fn use_ability(
        &mut self,
        ability_id: &str,
        target_id: Option<u64>,
    ) -> Result<(), String> {
        self.send(&ClientMessage::AbilityUse {
            ability_id: ability_id.to_string(),
            target_id,
        })
        .await
    }

    /// Send `LootPickup`.
    pub async fn loot_pickup(&mut self, loot_id: u64) -> Result<(), String> {
        self.send(&ClientMessage::LootPickup {
            loot_id,
            request_id: None,
        })
        .await
    }

    /// Send `ItemEquip`.
    pub async fn item_equip(&mut self, bag_slot: u8) -> Result<(), String> {
        self.send(&ClientMessage::ItemEquip {
            bag_slot,
            request_id: None,
        })
        .await
    }

    /// Send `ItemUnequip`.
    pub async fn item_unequip(&mut self, equip_slot: &str) -> Result<(), String> {
        self.send(&ClientMessage::ItemUnequip {
            equip_slot: equip_slot.to_string(),
            request_id: None,
        })
        .await
    }

    /// Send `ItemUse`.
    pub async fn item_use(&mut self, bag_slot: u8) -> Result<(), String> {
        self.send(&ClientMessage::ItemUse {
            bag_slot,
            request_id: None,
        })
        .await
    }

    /// Send `ItemDrop`.
    pub async fn item_drop(&mut self, bag_slot: u8) -> Result<(), String> {
        self.send(&ClientMessage::ItemDrop {
            bag_slot,
            request_id: None,
        })
        .await
    }

    /// Send `QuestAccept`.
    pub async fn quest_accept(&mut self, npc_entity_id: u64, quest_id: &str) -> Result<(), String> {
        self.send(&ClientMessage::QuestAccept {
            npc_entity_id,
            quest_id: quest_id.to_string(),
        })
        .await
    }

    /// Send `QuestAbandon`.
    pub async fn quest_abandon(&mut self, quest_id: &str) -> Result<(), String> {
        self.send(&ClientMessage::QuestAbandon {
            quest_id: quest_id.to_string(),
        })
        .await
    }

    /// Send `QuestTurnIn`.
    pub async fn quest_turn_in(
        &mut self,
        npc_entity_id: u64,
        quest_id: &str,
    ) -> Result<(), String> {
        self.send(&ClientMessage::QuestTurnIn {
            npc_entity_id,
            quest_id: quest_id.to_string(),
            request_id: None,
        })
        .await
    }

    /// Send `VendorCatalogRequest`.
    pub async fn vendor_catalog_request(&mut self, npc_entity_id: u64) -> Result<(), String> {
        self.send(&ClientMessage::VendorCatalogRequest { npc_entity_id })
            .await
    }

    /// Send `VendorBuy`.
    pub async fn vendor_buy(
        &mut self,
        npc_entity_id: u64,
        item_id: &str,
        quantity: u32,
    ) -> Result<(), String> {
        self.send(&ClientMessage::VendorBuy {
            npc_entity_id,
            item_id: item_id.to_string(),
            quantity,
            request_id: next_qa_request_id("buy"),
        })
        .await
    }

    /// Send `VendorSell`.
    pub async fn vendor_sell(
        &mut self,
        npc_entity_id: u64,
        bag_slot: u8,
        quantity: u32,
    ) -> Result<(), String> {
        self.send(&ClientMessage::VendorSell {
            npc_entity_id,
            bag_slot,
            quantity,
            request_id: next_qa_request_id("sell"),
        })
        .await
    }

    pub async fn use_portal(&mut self, portal_id: &str) -> Result<(), String> {
        self.send(&ClientMessage::PortalUse {
            portal_id: portal_id.to_string(),
        })
        .await
    }

    /// Interact with a world object (`seat`, `door`, or `harvest_node`) (`ADR-0018`).
    pub async fn world_object_interact(&mut self, object_id: u64) -> Result<(), String> {
        self.send(&ClientMessage::WorldObjectInteract {
            object_id,
            request_id: None,
        })
        .await
    }

    /// Toggle `/sit` posture or snap into a nearby seat (`ADR-0018`).
    pub async fn emote_sit(&mut self) -> Result<(), String> {
        self.send(&ClientMessage::EmoteSit).await
    }

    /// Invite `target_name` into a party (`ADR-0018`).
    pub async fn party_invite(&mut self, target_name: &str) -> Result<(), String> {
        self.send(&ClientMessage::PartyInvite {
            target_name: target_name.to_string(),
        })
        .await
    }

    /// Accept or decline a pending party invite (`ADR-0018`).
    pub async fn party_invite_response(
        &mut self,
        invite_id: u64,
        accept: bool,
    ) -> Result<(), String> {
        self.send(&ClientMessage::PartyInviteResponse { invite_id, accept })
            .await
    }

    /// Leave the current party (`ADR-0018`).
    pub async fn party_leave(&mut self) -> Result<(), String> {
        self.send(&ClientMessage::PartyLeave).await
    }

    /// Kick `target_character_id` from the current party (leader only) (`ADR-0018`).
    pub async fn party_kick(&mut self, target_character_id: u64) -> Result<(), String> {
        self.send(&ClientMessage::PartyKick {
            target_character_id,
        })
        .await
    }

    /// Wait for the next `WorldObjectSync` message and return `(zone_id, objects)`.
    pub async fn expect_world_object_sync(
        &mut self,
        wait: Duration,
    ) -> Result<(u32, Vec<crate::protocol::WorldObjectEntry>), String> {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::WorldObjectSync {
                zone_id, objects, ..
            } => Some((zone_id, objects)),
            _ => None,
        })
        .await
    }

    /// Wait for the next `QuestSync` frame.
    pub async fn expect_quest_sync(&mut self, wait: Duration) -> Result<Vec<QuestEntry>, String> {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::QuestSync { quests } => Some(quests),
            _ => None,
        })
        .await
    }

    /// Wait for the next `VendorCatalog` frame for `npc_entity_id`.
    pub async fn expect_vendor_catalog(
        &mut self,
        npc_entity_id: u64,
        wait: Duration,
    ) -> Result<(String, Vec<VendorCatalogItem>), String> {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::VendorCatalog {
                npc_entity_id: id,
                npc_name,
                items,
                ..
            } if id == npc_entity_id => Some((npc_name, items)),
            _ => None,
        })
        .await
    }

    /// Wait for the next `InventorySync` frame.
    pub async fn expect_inventory_sync(
        &mut self,
        wait: Duration,
    ) -> Result<InventoryState, String> {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::InventorySync {
                gold,
                bag_capacity,
                bag,
                equipment,
                stats,
            } => Some(InventoryState {
                gold,
                bag_capacity,
                bag,
                equipment,
                stats,
            }),
            _ => None,
        })
        .await
    }

    /// Read one `ServerMessage` within `wait`, returning `Ok(None)` on clean EOF/reset.
    pub async fn recv(&mut self, wait: Duration) -> Result<Option<ServerMessage>, String> {
        self.capturing_ping = false;
        self.recv_current(wait).await
    }

    async fn recv_current(&mut self, wait: Duration) -> Result<Option<ServerMessage>, String> {
        if let Some(trace) = self.load_trace.clone() {
            if let Some(e) = trace.fatal() {
                return Err(e);
            }
            let bounded = wait.min(crate::load_diagnostics::MAX_WAIT);
            let result = match timeout(bounded, self.recv_inner(bounded)).await {
                Ok(r) => r,
                Err(_) => Err(trace.timeout("server frame", bounded)),
            };
            if let Some(e) = trace.fatal() {
                return Err(e);
            }
            return result.map_err(|e| {
                if e.starts_with("timed out") && !e.contains("last message received:") {
                    trace.timeout("server frame", bounded)
                } else {
                    e
                }
            });
        }
        self.recv_inner(wait).await
    }

    async fn recv_inner(&mut self, wait: Duration) -> Result<Option<ServerMessage>, String> {
        if !self.capturing_ping {
            if let Some(frame) = self.ping_buffer.pop_front() {
                return Ok(Some(frame.message));
            }
        }
        let mut deadline = Instant::now() + wait;
        loop {
            let remaining = deadline.saturating_duration_since(Instant::now());
            let msg = self.recv_unfiltered(remaining).await?;
            match msg {
                Some(m) => {
                    let dropped = self.inbound_dropped(&m);
                    if self.background.is_none() {
                        if let Some(trace) = &self.load_trace {
                            trace.received(&m);
                            if let ServerMessage::Error {
                                code,
                                message,
                                request_id,
                                ..
                            } = &m
                            {
                                trace.unexpected(code, message, request_id.as_deref());
                            }
                        }
                    }
                    self.note_inbound(&m);
                    if dropped {
                        continue;
                    }
                    // The load scenario retries through its observer-based wait loop.
                    if self.background.is_none() {
                        if let ServerMessage::Error {
                            code,
                            message,
                            command,
                            request_id,
                            ..
                        } = &m
                        {
                            if self
                                .retry_inventory_conflict(
                                    code,
                                    message,
                                    command.as_deref(),
                                    request_id.as_deref(),
                                )
                                .await?
                            {
                                deadline += Duration::from_millis(500);
                                continue;
                            }
                        }
                    }
                    if let ServerMessage::ZoneTransfer { transfer_epoch, .. } = m {
                        // Protocol v12: acknowledge the transfer once "loaded".
                        let ready = serde_json::json!({
                            "type": "ZoneTransferReady", "transfer_epoch": transfer_epoch
                        });
                        self.send_json_exact(&ready).await?;
                    }
                    return Ok(Some(m));
                }
                None => return Ok(None),
            }
        }
    }

    async fn recv_unfiltered(&mut self, wait: Duration) -> Result<Option<ServerMessage>, String> {
        self.captured_raw = None;
        if let Some(bg) = &self.background {
            let inbox = &bg.inbox;
            let next = std::future::poll_fn(|cx| {
                let mut state = inbox.lock().unwrap();
                if let Some(msg) = state.queue.pop_front() {
                    return std::task::Poll::Ready(Ok(Some(msg)));
                }
                if let Some(closed) = &state.closed {
                    return std::task::Poll::Ready(match closed {
                        Ok(()) => Ok(None),
                        Err(e) => Err(e.clone()),
                    });
                }
                state.waker = Some(cx.waker().clone());
                std::task::Poll::Pending
            });
            return timeout(wait, next)
                .await
                .map_err(|_| format!("timed out waiting for server frame after {wait:?}"))?;
        }
        let mut header = [0u8; 4];
        let read_res = timeout(wait, self.stream.read_exact(&mut header)).await;
        match read_res {
            Err(_) => Err(format!("timed out waiting for server frame after {wait:?}")),
            Ok(Err(e))
                if matches!(
                    e.kind(),
                    std::io::ErrorKind::UnexpectedEof
                        | std::io::ErrorKind::ConnectionReset
                        | std::io::ErrorKind::BrokenPipe
                ) =>
            {
                Ok(None)
            }
            Ok(Err(e)) => Err(format!("socket read error: {e}")),
            Ok(Ok(_)) => {
                let len = u32::from_be_bytes(header) as usize;
                if !(MIN_FRAME_LEN..=MAX_FRAME_LEN).contains(&len) {
                    return Err(format!("server sent out-of-range frame length {len}"));
                }
                let mut payload = vec![0u8; len];
                timeout(wait, self.stream.read_exact(&mut payload))
                    .await
                    .map_err(|_| "timed out reading frame payload".to_string())?
                    .map_err(|e| format!("failed reading frame payload: {e}"))?;
                let msg: ServerMessage = serde_json::from_slice(&payload).map_err(|e| {
                    format!(
                        "invalid server JSON ({e}): {}",
                        String::from_utf8_lossy(&payload)
                    )
                })?;
                if self.capturing_ping {
                    self.captured_raw = Some(payload);
                }
                Ok(Some(msg))
            }
        }
    }

    /// Read one server frame as raw JSON so tests can tell an omitted field from a null one.
    pub async fn recv_json(&mut self, wait: Duration) -> Result<Option<serde_json::Value>, String> {
        self.capturing_ping = false;
        loop {
            if let Some(frame) = self.ping_buffer.pop_front() {
                let value = match frame.raw {
                    Some(raw) => serde_json::from_slice(&raw),
                    None => serde_json::to_value(&frame.message),
                }
                .map_err(|e| format!("invalid buffered server frame: {e}"))?;
                return Ok(Some(value));
            }
            let value = self.recv_json_inner(wait).await?;
            if let Some(v) = &value {
                if v.get("type").and_then(|t| t.as_str()) == Some("Error") {
                    let code = v.get("code").and_then(|c| c.as_str()).unwrap_or("");
                    let message = v.get("message").and_then(|c| c.as_str()).unwrap_or("");
                    let command = v.get("command").and_then(|c| c.as_str());
                    let request_id = v.get("request_id").and_then(|c| c.as_str());
                    if self
                        .retry_inventory_conflict(code, message, command, request_id)
                        .await?
                    {
                        continue;
                    }
                }
            }
            return Ok(value);
        }
    }

    async fn recv_json_inner(
        &mut self,
        wait: Duration,
    ) -> Result<Option<serde_json::Value>, String> {
        let mut header = [0u8; 4];
        let read_res = timeout(wait, self.stream.read_exact(&mut header)).await;
        match read_res {
            Err(_) => Err(format!("timed out waiting for server frame after {wait:?}")),
            Ok(Err(e))
                if matches!(
                    e.kind(),
                    std::io::ErrorKind::UnexpectedEof
                        | std::io::ErrorKind::ConnectionReset
                        | std::io::ErrorKind::BrokenPipe
                ) =>
            {
                Ok(None)
            }
            Ok(Err(e)) => Err(format!("socket read error: {e}")),
            Ok(Ok(_)) => {
                let len = u32::from_be_bytes(header) as usize;
                if !(MIN_FRAME_LEN..=MAX_FRAME_LEN).contains(&len) {
                    return Err(format!("server sent out-of-range frame length {len}"));
                }
                let mut payload = vec![0u8; len];
                timeout(wait, self.stream.read_exact(&mut payload))
                    .await
                    .map_err(|_| "timed out reading frame payload".to_string())?
                    .map_err(|e| format!("failed reading frame payload: {e}"))?;
                let value: serde_json::Value = serde_json::from_slice(&payload).map_err(|e| {
                    format!(
                        "invalid server JSON ({e}): {}",
                        String::from_utf8_lossy(&payload)
                    )
                })?;
                match value.get("type").and_then(|t| t.as_str()) {
                    Some("LoginOk") => {
                        if let Some(id) = value.get("entity_id").and_then(|v| v.as_u64()) {
                            self.self_entity_id.store(id, Ordering::SeqCst);
                        }
                        if let Some(e) = value.get("transfer_epoch").and_then(|v| v.as_u64()) {
                            set_epoch(&self.zone_epoch, e);
                        }
                    }
                    Some("ZoneTransfer") => {
                        if let Some(e) = value.get("transfer_epoch").and_then(|v| v.as_u64()) {
                            set_epoch(&self.zone_epoch, e);
                        }
                    }
                    _ => {}
                }
                let _ = self.epoch_filter.observe(&value);
                Ok(Some(value))
            }
        }
    }

    /// Read messages until `pred` returns `Some(T)` or `wait` expires.
    pub async fn recv_until<T, F>(&mut self, wait: Duration, pred: F) -> Result<T, String>
    where
        F: FnMut(ServerMessage) -> Option<T>,
    {
        self.recv_until_mode(wait, pred, false).await
    }

    async fn recv_until_mode<T, F>(
        &mut self,
        wait: Duration,
        pred: F,
        preserve: bool,
    ) -> Result<T, String>
    where
        F: FnMut(ServerMessage) -> Option<T>,
    {
        self.preserving_ping_frames = preserve;
        if let Some(trace) = self.load_trace.clone() {
            let bounded = wait.min(crate::load_diagnostics::MAX_WAIT);
            let result = match timeout(bounded, self.recv_until_inner(bounded, pred)).await {
                Ok(r) => r,
                Err(_) => return Err(trace.timeout("matching server message", bounded)),
            };
            if let Some(e) = trace.fatal() {
                return Err(e);
            }
            return result.map_err(|e| {
                if e.starts_with("timed out") {
                    trace.timeout("matching server message", bounded)
                } else {
                    trace.context(e, "waiting for matching server message")
                }
            });
        }
        self.recv_until_inner(wait, pred).await
    }

    async fn recv_until_inner<T, F>(&mut self, wait: Duration, mut pred: F) -> Result<T, String>
    where
        F: FnMut(ServerMessage) -> Option<T>,
    {
        let mut deadline = Instant::now() + wait;
        loop {
            let remaining = deadline.saturating_duration_since(Instant::now());
            if remaining.is_zero() {
                return Err(format!(
                    "timed out after {wait:?} waiting for matching message"
                ));
            }
            let retries_before = self.inventory_retry_count;
            self.capturing_ping = self.preserving_ping_frames;
            let preserve = self.preserving_ping_frames;
            let received = self.recv_current(remaining).await;
            self.capturing_ping = false;
            let received = received?;
            if self.inventory_retry_count != retries_before {
                deadline += Duration::from_millis(500);
            }
            match received {
                None => return Err("connection closed before matching message arrived".into()),
                Some(msg) => {
                    if preserve {
                        if let Some(found) = pred(msg.clone()) {
                            return Ok(found);
                        }
                        let raw = self.captured_raw.take();
                        self.ping_buffer
                            .push_back(BufferedPingFrame { message: msg, raw });
                    } else if let Some(found) = pred(msg) {
                        return Ok(found);
                    }
                }
            }
        }
    }

    /// Collect `expected_npcs` NPC `Spawn` messages sent immediately after `LoginOk`.
    pub async fn collect_npc_spawns(
        &mut self,
        expected_npcs: usize,
        wait: Duration,
    ) -> Result<Vec<NpcSpawn>, String> {
        let mut npcs = Vec::with_capacity(expected_npcs);
        let deadline = Instant::now() + wait;
        while npcs.len() < expected_npcs {
            let remaining = deadline.saturating_duration_since(Instant::now());
            if remaining.is_zero() {
                return Err(format!(
                    "timed out after {wait:?} waiting for {expected_npcs} NPC spawns (got {})",
                    npcs.len()
                ));
            }
            match self.recv(remaining).await? {
                None => return Err("connection closed while collecting NPC spawns".into()),
                Some(ServerMessage::Spawn {
                    entity_id,
                    kind,
                    archetype,
                    name,
                    position,
                    hp,
                    max_hp,
                    level,
                    state,
                    ..
                }) if kind == "npc" => {
                    npcs.push(NpcSpawn {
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
                Some(_) => {}
            }
        }
        Ok(npcs)
    }

    /// Fetch the next `WorldSnapshot` and return its entity list.
    pub async fn next_snapshot(&mut self, wait: Duration) -> Result<Vec<EntitySnapshot>, String> {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::WorldSnapshot { entities, .. } => Some(entities),
            _ => None,
        })
        .await
    }

    /// Walk toward `target` until within `stop_dist` meters (or fail after `max_steps` ticks).
    pub async fn walk_within_range(
        &mut self,
        self_id: u64,
        target: Vec3,
        stop_dist: f32,
        max_steps: usize,
    ) -> Result<Vec3, String> {
        let mut current = self
            .next_snapshot(Duration::from_secs(2))
            .await?
            .into_iter()
            .find(|e| e.entity_id == self_id)
            .map(|e| e.position)
            .ok_or_else(|| "self missing from WorldSnapshot".to_string())?;

        // Sidestep prop colliders (M19.1) when the straight walk stalls.
        let mut detour_steps = 0;
        let mut detour_yaw = 0.0f32;
        let mut detour_len = 8;
        let mut side = 1.0f32;
        for _ in 0..max_steps {
            if current.planar_distance(&target) <= stop_dist {
                return Ok(current);
            }
            let before = current;
            let yaw = if detour_steps > 0 {
                detour_steps -= 1;
                detour_yaw
            } else {
                current.yaw_toward(&target)
            };
            let seq = self.send_move(1, 0, 0, yaw, true).await?;
            tokio::time::sleep(Duration::from_millis(50)).await;
            let entities = self
                .recv_until(Duration::from_secs(2), |msg| match msg {
                    ServerMessage::WorldSnapshot {
                        last_processed_seq,
                        entities,
                        ..
                    } if last_processed_seq >= seq => Some(entities),
                    _ => None,
                })
                .await?;
            if let Some(me) = entities.into_iter().find(|e| e.entity_id == self_id) {
                current = me.position;
            }
            if before.planar_distance(&current) < 0.1 {
                if detour_steps > 0 {
                    side = -side;
                }
                detour_yaw = current.yaw_toward(&target) + side * 1.4;
                detour_steps = detour_len;
                detour_len = (detour_len + 4).min(24);
            }
        }
        if current.planar_distance(&target) <= stop_dist {
            Ok(current)
        } else {
            Err(format!(
                "failed to reach within {stop_dist:.1}m of {target:?} (ended at {current:?}, dist {:.2}m)",
                current.planar_distance(&target)
            ))
        }
    }

    /// Assert that the server closes the connection within `wait` (ignoring an optional final `Error` frame).
    pub async fn expect_closed(&mut self, wait: Duration) -> Result<Vec<ServerMessage>, String> {
        let deadline = Instant::now() + wait;
        let mut seen = Vec::new();
        loop {
            let remaining = deadline.saturating_duration_since(Instant::now());
            if remaining.is_zero() {
                return Err(format!(
                    "expected server to close connection within {wait:?}, still open (seen: {seen:?})"
                ));
            }
            match self.recv(remaining).await {
                Ok(None) => return Ok(seen),
                Ok(Some(msg)) => seen.push(msg),
                Err(e) => return Err(e),
            }
        }
    }

    /// Perform the standard v0.4 `Hello` -> `HelloAck` handshake.
    pub async fn handshake(&mut self) -> Result<(), String> {
        self.send(&ClientMessage::Hello {
            protocol_version: PROTOCOL_VERSION,
            client_version: "0.7.0-qa".into(),
        })
        .await?;
        let msg = self
            .recv(Duration::from_secs(3))
            .await?
            .ok_or_else(|| "server closed connection during handshake".to_string())?;
        match msg {
            ServerMessage::HelloAck {
                protocol_version,
                server_tick_rate,
            } => {
                if protocol_version != PROTOCOL_VERSION {
                    return Err(format!(
                        "expected protocol_version {PROTOCOL_VERSION}, got {protocol_version}"
                    ));
                }
                if server_tick_rate != SERVER_TICK_RATE {
                    return Err(format!(
                        "expected server_tick_rate {SERVER_TICK_RATE}, got {server_tick_rate}"
                    ));
                }
                Ok(())
            }
            other => Err(format!("expected HelloAck, got {other:?}")),
        }
    }

    /// Perform `AuthRegister` -> `AuthOk`.
    pub async fn register_account(
        &mut self,
        email: &str,
        password: &str,
    ) -> Result<AuthInfo, String> {
        self.send(&ClientMessage::AuthRegister {
            email: email.to_string(),
            password: password.to_string(),
        })
        .await?;
        let msg = self
            .recv(Duration::from_secs(10))
            .await?
            .ok_or_else(|| "server closed connection during AuthRegister".to_string())?;
        match msg {
            ServerMessage::AuthOk {
                account_id,
                email,
                max_characters,
                characters,
            } => Ok(AuthInfo {
                account_id,
                email,
                max_characters,
                characters,
            }),
            other => Err(format!(
                "expected AuthOk for register '{email}', got {other:?}"
            )),
        }
    }

    /// Perform `AuthLogin` -> `AuthOk`.
    pub async fn login_account(&mut self, email: &str, password: &str) -> Result<AuthInfo, String> {
        self.send(&ClientMessage::AuthLogin {
            email: email.to_string(),
            password: password.to_string(),
        })
        .await?;
        let msg = self
            .recv(Duration::from_secs(10))
            .await?
            .ok_or_else(|| "server closed connection during AuthLogin".to_string())?;
        match msg {
            ServerMessage::AuthOk {
                account_id,
                email,
                max_characters,
                characters,
            } => Ok(AuthInfo {
                account_id,
                email,
                max_characters,
                characters,
            }),
            other => Err(format!(
                "expected AuthOk for login '{email}', got {other:?}"
            )),
        }
    }

    /// Perform `AuthLogout` -> `AuthLoggedOut`.
    pub async fn logout_account(&mut self) -> Result<(), String> {
        self.send(&ClientMessage::AuthLogout).await?;
        let msg = self
            .recv(Duration::from_secs(3))
            .await?
            .ok_or_else(|| "server closed connection during AuthLogout".to_string())?;
        match msg {
            ServerMessage::AuthLoggedOut => Ok(()),
            other => Err(format!("expected AuthLoggedOut, got {other:?}")),
        }
    }

    /// Perform `CharacterList` -> `CharacterListOk`.
    pub async fn list_characters(&mut self) -> Result<(u32, Vec<CharacterSummary>), String> {
        self.send(&ClientMessage::CharacterList).await?;
        let msg = self
            .recv(Duration::from_secs(3))
            .await?
            .ok_or_else(|| "server closed connection during CharacterList".to_string())?;
        match msg {
            ServerMessage::CharacterListOk {
                max_characters,
                characters,
            } => Ok((max_characters, characters)),
            other => Err(format!("expected CharacterListOk, got {other:?}")),
        }
    }

    /// Perform `CharacterCreate` -> `CharacterCreated`.
    pub async fn create_character(
        &mut self,
        name: &str,
        class_id: &str,
        appearance: CharacterAppearance,
    ) -> Result<CharacterSummary, String> {
        self.send(&ClientMessage::CharacterCreate {
            name: name.to_string(),
            class_id: class_id.to_string(),
            appearance,
        })
        .await?;
        let msg = self
            .recv(Duration::from_secs(3))
            .await?
            .ok_or_else(|| "server closed connection during CharacterCreate".to_string())?;
        match msg {
            ServerMessage::CharacterCreated { character } => Ok(character),
            other => Err(format!(
                "expected CharacterCreated for '{name}', got {other:?}"
            )),
        }
    }

    /// Perform `CharacterDelete` -> `CharacterDeleted`.
    pub async fn delete_character(&mut self, character_id: u64) -> Result<u64, String> {
        self.send(&ClientMessage::CharacterDelete { character_id })
            .await?;
        let msg = self
            .recv(Duration::from_secs(3))
            .await?
            .ok_or_else(|| "server closed connection during CharacterDelete".to_string())?;
        match msg {
            ServerMessage::CharacterDeleted {
                character_id: deleted,
            } if deleted == character_id => Ok(deleted),
            other => Err(format!(
                "expected CharacterDeleted({character_id}), got {other:?}"
            )),
        }
    }

    /// Perform `CharacterEnterWorld` -> `LoginOk`.
    pub async fn enter_world(&mut self, character_id: u64) -> Result<SessionInfo, String> {
        self.send(&ClientMessage::CharacterEnterWorld { character_id })
            .await?;
        let msg = self
            .recv(Duration::from_secs(3))
            .await?
            .ok_or_else(|| "server closed connection during CharacterEnterWorld".to_string())?;
        match msg {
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
                ..
            } => Ok(SessionInfo {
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
            }),
            other => Err(format!(
                "expected LoginOk for character_id {character_id}, got {other:?}"
            )),
        }
    }

    /// Perform `ReturnToCharacterSelect` -> `ReturnedToCharacterSelect`.
    pub async fn return_to_character_select(
        &mut self,
    ) -> Result<(u32, Vec<CharacterSummary>), String> {
        self.send(&ClientMessage::ReturnToCharacterSelect).await?;
        self.recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::ReturnedToCharacterSelect {
                max_characters,
                characters,
            } => Some((max_characters, characters)),
            _ => None,
        })
        .await
    }

    /// Convenience for M1-M5 scenarios: connect, handshake, register-or-login a deterministic
    /// QA account derived from `name`, create-or-reuse character `name` as `"warrior"`, and enter world.
    pub async fn connect_and_login(addr: &str, name: &str) -> Result<(Self, SessionInfo), String> {
        Self::connect_and_login_as(addr, name, "warrior").await
    }

    /// Connect, handshake, register-or-login a deterministic QA account derived from `name`,
    /// create-or-reuse character `name` with `class_id`, and enter world.
    pub async fn connect_and_login_as(
        addr: &str,
        name: &str,
        class_id: &str,
    ) -> Result<(Self, SessionInfo), String> {
        let mut client = Self::connect(addr).await?;
        client.handshake().await?;
        let email = format!("{}@qa.aethervale.test", name.to_ascii_lowercase());
        let password = "QaPassword123!";
        client
            .send(&ClientMessage::AuthRegister {
                email: email.clone(),
                password: password.to_string(),
            })
            .await?;
        let auth = match client
            .recv(Duration::from_secs(10))
            .await?
            .ok_or_else(|| "server closed connection during AuthRegister".to_string())?
        {
            ServerMessage::AuthOk {
                account_id,
                email,
                max_characters,
                characters,
            } => AuthInfo {
                account_id,
                email,
                max_characters,
                characters,
            },
            ServerMessage::AuthReject { reason } if reason == "email_taken" => {
                client.login_account(&email, password).await?
            }
            other => {
                return Err(format!(
                    "expected AuthOk or AuthReject(email_taken) for '{email}', got {other:?}"
                ))
            }
        };

        let character_id = if let Some(existing) = auth
            .characters
            .iter()
            .find(|c| c.name.eq_ignore_ascii_case(name))
        {
            existing.character_id
        } else {
            client
                .create_character(name, class_id, CharacterAppearance::default())
                .await?
                .character_id
        };

        let info = client.enter_world(character_id).await?;
        Ok((client, info))
    }

    // ---- Protocol v9 (Milestone 18): whispers, friends, guilds, crafting (ADR-0019) ----

    /// Send a private `WhisperSend` to `target_name` (cross-zone).
    pub async fn whisper_send(&mut self, target_name: &str, message: &str) -> Result<(), String> {
        self.send(&ClientMessage::WhisperSend {
            target_name: target_name.to_string(),
            message: message.to_string(),
        })
        .await
    }

    /// Add `target_name` to the persistent friend list.
    pub async fn friend_add(&mut self, target_name: &str) -> Result<(), String> {
        self.send(&ClientMessage::FriendAdd {
            target_name: target_name.to_string(),
        })
        .await
    }

    /// Remove `target_name` from the persistent friend list.
    pub async fn friend_remove(&mut self, target_name: &str) -> Result<(), String> {
        self.send(&ClientMessage::FriendRemove {
            target_name: target_name.to_string(),
        })
        .await
    }

    /// Request a fresh `FriendListSync`.
    pub async fn friend_list_request(&mut self) -> Result<(), String> {
        self.send(&ClientMessage::FriendListRequest).await
    }

    /// Found a new guild (costs 10 gold).
    pub async fn guild_create(&mut self, name: &str) -> Result<(), String> {
        self.send(&ClientMessage::GuildCreate {
            name: name.to_string(),
        })
        .await
    }

    /// Invite an online player into the guild (leader/officer only).
    pub async fn guild_invite(&mut self, target_name: &str) -> Result<(), String> {
        self.send(&ClientMessage::GuildInvite {
            target_name: target_name.to_string(),
        })
        .await
    }

    /// Accept or decline a pending guild invite.
    pub async fn guild_invite_response(
        &mut self,
        guild_id: i64,
        accept: bool,
    ) -> Result<(), String> {
        self.send(&ClientMessage::GuildInviteResponse { guild_id, accept })
            .await
    }

    /// Leave the current guild.
    pub async fn guild_leave(&mut self) -> Result<(), String> {
        self.send(&ClientMessage::GuildLeave).await
    }

    /// Kick `target_name` from the guild (leader/officer only).
    pub async fn guild_kick(&mut self, target_name: &str) -> Result<(), String> {
        self.send(&ClientMessage::GuildKick {
            target_name: target_name.to_string(),
        })
        .await
    }

    /// Change `target_name`'s guild rank (`"leader"`, `"officer"`, `"member"`; leader only).
    pub async fn guild_promote(&mut self, target_name: &str, rank: &str) -> Result<(), String> {
        self.send(&ClientMessage::GuildPromote {
            target_name: target_name.to_string(),
            rank: rank.to_string(),
        })
        .await
    }

    /// Set the guild MOTD (leader/officer only).
    pub async fn guild_set_motd(&mut self, motd: &str) -> Result<(), String> {
        self.send(&ClientMessage::GuildSetMotd {
            motd: motd.to_string(),
        })
        .await
    }

    /// Disband the guild (leader only).
    pub async fn guild_disband(&mut self) -> Result<(), String> {
        self.send(&ClientMessage::GuildDisband).await
    }

    /// Send guild chat (`ChatSend { channel: "guild" }`, `/g`).
    pub async fn chat_guild(&mut self, text: &str) -> Result<(), String> {
        self.send(&ClientMessage::ChatSend {
            channel: "guild".to_string(),
            text: text.to_string(),
        })
        .await
    }

    /// Request crafting `recipe_id` at `station_object_id`.
    pub async fn craft_request(
        &mut self,
        station_object_id: u64,
        recipe_id: &str,
    ) -> Result<(), String> {
        self.send(&ClientMessage::CraftRequest {
            station_object_id,
            recipe_id: recipe_id.to_string(),
            request_id: None,
        })
        .await
    }

    /// Wait for the next `WhisperReceived`, returning `(from_name, to_name, message, outgoing)`.
    pub async fn expect_whisper_received(
        &mut self,
        wait: Duration,
    ) -> Result<(String, String, String, bool), String> {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::WhisperReceived {
                from_name,
                to_name,
                message,
                outgoing,
            } => Some((from_name, to_name, message, outgoing)),
            _ => None,
        })
        .await
    }

    /// Wait for the next `FriendListSync`.
    pub async fn expect_friend_list_sync(
        &mut self,
        wait: Duration,
    ) -> Result<Vec<FriendEntry>, String> {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::FriendListSync { friends } => Some(friends),
            _ => None,
        })
        .await
    }

    /// Wait for the next `FriendListSync` satisfying `pred` (skips stale presence updates).
    pub async fn expect_friend_list_sync_where<F>(
        &mut self,
        wait: Duration,
        mut pred: F,
    ) -> Result<Vec<FriendEntry>, String>
    where
        F: FnMut(&[FriendEntry]) -> bool,
    {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::FriendListSync { friends } if pred(&friends) => Some(friends),
            _ => None,
        })
        .await
    }

    /// Wait for the next `GuildSync` (`None` means the player is not in a guild).
    pub async fn expect_guild_sync(&mut self, wait: Duration) -> Result<Option<GuildInfo>, String> {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::GuildSync { guild } => Some(guild),
            _ => None,
        })
        .await
    }

    /// Wait for the next `GuildSync` satisfying `pred` (skips stale roster/presence updates).
    pub async fn expect_guild_sync_where<F>(
        &mut self,
        wait: Duration,
        mut pred: F,
    ) -> Result<Option<GuildInfo>, String>
    where
        F: FnMut(&Option<GuildInfo>) -> bool,
    {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::GuildSync { guild } if pred(&guild) => Some(guild),
            _ => None,
        })
        .await
    }

    /// Wait for the next `GuildInviteReceived`, returning
    /// `(guild_id, guild_name, inviter_name, timeout_secs)`.
    pub async fn expect_guild_invite_received(
        &mut self,
        wait: Duration,
    ) -> Result<(i64, String, String, u32), String> {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::GuildInviteReceived {
                guild_id,
                guild_name,
                inviter_name,
                timeout_secs,
            } => Some((guild_id, guild_name, inviter_name, timeout_secs)),
            _ => None,
        })
        .await
    }

    /// Wait for the next `CraftRecipesSync`.
    pub async fn expect_craft_recipes_sync(
        &mut self,
        wait: Duration,
    ) -> Result<Vec<CraftRecipeDef>, String> {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::CraftRecipesSync { recipes, .. } => Some(recipes),
            _ => None,
        })
        .await
    }

    /// Wait for the next `CraftResult`, returning
    /// `(success, recipe_id, output_item_id, output_quantity, error)`.
    pub async fn expect_craft_result(
        &mut self,
        wait: Duration,
    ) -> Result<(bool, String, String, u32, Option<String>), String> {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::CraftResult {
                success,
                recipe_id,
                output_item_id,
                output_quantity,
                error,
            } => Some((success, recipe_id, output_item_id, output_quantity, error)),
            _ => None,
        })
        .await
    }

    /// Wait for the next `Error` frame, returning `(code, message)`.
    pub async fn expect_error(&mut self, wait: Duration) -> Result<(String, String), String> {
        self.recv_until(wait, |msg| match msg {
            ServerMessage::Error { code, message, .. } => Some((code, message)),
            _ => None,
        })
        .await
    }

    /// Send a `Ping` and verify the matching `Pong` arrives.
    /// Any other frames remain queued for the next read, in arrival order.
    pub async fn ping(&mut self, nonce: u64, client_time_ms: u64) -> Result<u64, String> {
        self.send(&ClientMessage::Ping {
            nonce,
            client_time_ms,
        })
        .await?;
        let result = self
            .recv_until_mode(
                Duration::from_secs(3),
                |msg| match msg {
                    ServerMessage::Pong {
                        nonce: n,
                        client_time_ms: ts,
                        server_tick,
                    } if n == nonce && ts == client_time_ms => Some(server_tick),
                    _ => None,
                },
                true,
            )
            .await;
        match (result, &self.load_trace) {
            (Err(e), Some(trace)) if e.starts_with("timed out") => {
                Err(trace.timeout("Pong", Duration::from_secs(3)))
            }
            (result, _) => result,
        }
    }
}

impl Drop for HeadlessClient {
    fn drop(&mut self) {
        if let Some(k) = &self.keepalive {
            k.stop.store(true, std::sync::atomic::Ordering::SeqCst);
        }
        if self.background.is_some() || self.keepalive.is_some() {
            // Background reader and keepalive threads own duplicate descriptors.
            // Shut down without taking write_gate: the keepalive may be writing.
            if let Ok(stream) = duplicate_stream(&self.stream) {
                let _ = stream.shutdown(std::net::Shutdown::Both);
            }
            self.background = None;
        }
        if let Some(k) = self.keepalive.take() {
            let _ = k.wake.send(());
            let _ = k.thread.join();
            self.write_gate
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .take();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tokio::net::TcpListener;

    #[tokio::test]
    async fn ping_preserves_interleaved_frames_in_order() {
        let listener = TcpListener::bind("127.0.0.1:0").await.expect("bind");
        let addr = listener.local_addr().expect("addr").to_string();
        let equipment = serde_json::json!({
            "type": "EquipmentUpdate",
            "zone_epoch": 0,
            "entity_id": 2,
            "equipment": {"weapon": "iron_broadsword", "head": null, "chest": null, "trinket": null},
            "server_tick": 10
        });
        let spawn = serde_json::json!({
            "type": "Spawn",
            "zone_epoch": 0,
            "entity_id": 3,
            "kind": "npc",
            "archetype": "vendor",
            "name": "Merchant Mara",
            "position": {"x": 0.0, "y": 0.0, "z": 0.0},
            "yaw": 0.0,
            "hp": 100,
            "max_hp": 100,
            "level": 1,
            "state": "alive"
        });
        let after = serde_json::json!({
            "type": "Despawn", "zone_epoch": 0, "entity_id": 3, "reason": "test"
        });
        let sent = [equipment.clone(), spawn.clone(), after.clone()];
        let server_task = tokio::spawn(async move {
            let (mut sock, _) = listener.accept().await.expect("accept");
            for nonce in 1..=2u64 {
                let mut hdr = [0u8; 4];
                sock.read_exact(&mut hdr).await.expect("header");
                let mut body = vec![0u8; u32::from_be_bytes(hdr) as usize];
                sock.read_exact(&mut body).await.expect("body");
                let request: serde_json::Value = serde_json::from_slice(&body).expect("ping");
                assert_eq!(request["type"], "Ping");
                assert_eq!(request["nonce"], nonce);
                let mut frames = if nonce == 1 {
                    vec![sent[0].clone(), sent[1].clone()]
                } else {
                    vec![sent[2].clone()]
                };
                frames.push(serde_json::json!({
                    "type": "Pong", "nonce": nonce, "client_time_ms": nonce, "server_tick": 11
                }));
                for frame in frames {
                    let encoded = encode_frame(&serde_json::to_vec(&frame).unwrap()).unwrap();
                    sock.write_all(&encoded).await.expect("write frame");
                }
            }
        });

        let mut client = HeadlessClient::connect(&addr).await.expect("connect");
        assert_eq!(client.ping(1, 1).await.expect("first ping"), 11);
        // A later ping must append behind frames preserved by an earlier ping.
        assert_eq!(client.ping(2, 2).await.expect("second ping"), 11);
        let wait = Duration::from_secs(2);
        let first = client.recv(wait).await.unwrap().unwrap();
        let expected: ServerMessage = serde_json::from_value(equipment).unwrap();
        assert_eq!(first, expected);
        let second = client.recv_json(wait).await.unwrap().unwrap();
        assert_eq!(second, spawn);
        assert!(second.get("equipment").is_none());
        let third = client.recv_json(wait).await.unwrap().unwrap();
        assert_eq!(third, after);
        server_task.await.expect("server join");
    }

    #[tokio::test]
    async fn headless_client_handles_split_tcp_frames_and_eof() {
        let listener = TcpListener::bind("127.0.0.1:0").await.expect("bind");
        let addr = listener.local_addr().expect("addr").to_string();

        let server_task = tokio::spawn(async move {
            let (mut sock, _) = listener.accept().await.expect("accept");
            // Read Hello frame
            let mut hdr = [0u8; 4];
            sock.read_exact(&mut hdr).await.expect("hdr");
            let len = u32::from_be_bytes(hdr) as usize;
            let mut body = vec![0u8; len];
            sock.read_exact(&mut body).await.expect("body");
            let hello: ClientMessage = serde_json::from_slice(&body).expect("parse Hello");
            assert!(matches!(
                hello,
                ClientMessage::Hello {
                    protocol_version: PROTOCOL_VERSION,
                    ..
                }
            ));

            // Send HelloAck split across two writes to test reassembly
            let ack = serde_json::to_vec(&ServerMessage::HelloAck {
                protocol_version: PROTOCOL_VERSION,
                server_tick_rate: SERVER_TICK_RATE,
            })
            .expect("serialize HelloAck");
            let frame = encode_frame(&ack).expect("frame");
            sock.write_all(&frame[..6]).await.expect("part1");
            tokio::time::sleep(Duration::from_millis(10)).await;
            sock.write_all(&frame[6..]).await.expect("part2");
            // Then close cleanly
            sock.shutdown().await.expect("shutdown");
        });

        let mut client = HeadlessClient::connect(&addr).await.expect("connect");
        client.handshake().await.expect("handshake");
        let seen = client
            .expect_closed(Duration::from_secs(2))
            .await
            .expect("expect closed");
        assert!(seen.is_empty());
        server_task.await.expect("server join");
    }

    #[tokio::test]
    async fn inventory_economy_conflict_retries_once_after_250_ms() {
        let listener = TcpListener::bind("127.0.0.1:0").await.expect("bind");
        let addr = listener.local_addr().expect("addr").to_string();

        let server_task = tokio::spawn(async move {
            let (mut sock, _) = listener.accept().await.expect("accept");
            async fn read(sock: &mut TcpStream) -> Vec<u8> {
                let mut hdr = [0u8; 4];
                sock.read_exact(&mut hdr).await.expect("header");
                let mut body = vec![0u8; u32::from_be_bytes(hdr) as usize];
                sock.read_exact(&mut body).await.expect("body");
                body
            }
            fn conflict_for(request: &[u8]) -> Vec<u8> {
                let request: serde_json::Value = serde_json::from_slice(request).expect("request");
                let id = request["request_id"]
                    .as_str()
                    .expect("inventory request_id");
                assert!(id.starts_with("qa-inventory-"));
                frame(serde_json::json!({
                    "type": "Error",
                    "code": "economy_conflict",
                    "message": "inventory action rejected",
                    "command": request["type"],
                    "request_id": id
                }))
            }
            let response = frame(serde_json::json!({"type": "HelloAck",
                "protocol_version": PROTOCOL_VERSION, "server_tick_rate": SERVER_TICK_RATE}));

            let first = read(&mut sock).await;
            let unrelated = frame(serde_json::json!({
                "type": "Error",
                "code": "economy_conflict",
                "message": "different inventory request",
                "command": "ItemEquip",
                "request_id": "another-request"
            }));
            sock.write_all(&unrelated)
                .await
                .expect("unrelated conflict");
            sock.write_all(&conflict_for(&first))
                .await
                .expect("conflict");
            let sent = Instant::now();
            let retry = read(&mut sock).await;
            assert_eq!(first, retry);
            assert!(sent.elapsed() >= Duration::from_millis(200));
            sock.write_all(&response).await.expect("response");

            let loot = read(&mut sock).await;
            let first_value: serde_json::Value = serde_json::from_slice(&first).unwrap();
            let loot_value: serde_json::Value = serde_json::from_slice(&loot).unwrap();
            assert_ne!(first_value["request_id"], loot_value["request_id"]);
            let loot_conflict = conflict_for(&loot);
            sock.write_all(&loot_conflict)
                .await
                .expect("first conflict");
            let retry = read(&mut sock).await;
            assert_eq!(loot, retry);
            sock.write_all(&loot_conflict)
                .await
                .expect("second conflict");

            let vendor = frame(serde_json::json!({
                "type": "Error",
                "code": "economy_conflict",
                "message": "economy operation already in flight; retry with the same request_id"
            }));
            let _ = read(&mut sock).await;
            sock.write_all(&vendor).await.expect("vendor conflict");

            let mut extra = [0u8; 1];
            let n = timeout(Duration::from_secs(2), sock.read(&mut extra))
                .await
                .expect("client closes")
                .expect("read close");
            assert_eq!(n, 0, "no further retry should be sent");
        });

        let mut client = HeadlessClient::connect(&addr).await.expect("connect");
        client.item_equip(0).await.expect("equip");
        let unrelated = client.recv(Duration::from_secs(2)).await.expect("receive");
        assert!(matches!(
            unrelated,
            Some(ServerMessage::Error { request_id: Some(ref id), .. }) if id == "another-request"
        ));
        assert_eq!(client.inventory_retry_count, 0);
        let started = Instant::now();
        let response = client.recv(Duration::from_secs(2)).await.expect("receive");
        assert!(matches!(response, Some(ServerMessage::HelloAck { .. })));
        assert!(started.elapsed() >= Duration::from_millis(250));
        assert_eq!(client.inventory_retry_count, 1);

        client.loot_pickup(1).await.expect("loot");
        let err = client
            .recv(Duration::from_secs(2))
            .await
            .expect_err("second conflict must fail");
        assert!(
            err.contains("persisted after one inventory action retry"),
            "{err}"
        );
        assert_eq!(client.inventory_retry_count, 2);

        client
            .vendor_buy_with_id(1, "copper_dagger", 1, "same-request")
            .await
            .expect("buy");
        let response = client.recv(Duration::from_secs(2)).await.expect("receive");
        assert!(matches!(response, Some(ServerMessage::Error { .. })));
        assert_eq!(client.inventory_retry_count, 2);
        client.close_normally().await.expect("close");
        server_task.await.expect("server task");
    }

    fn frame(value: serde_json::Value) -> Vec<u8> {
        encode_frame(&serde_json::to_vec(&value).expect("serialize")).expect("frame")
    }

    fn login_ok(epoch: u64) -> serde_json::Value {
        serde_json::json!({
            "type": "LoginOk", "character_id": 1, "entity_id": 7, "zone_id": 1,
            "server_tick": 1, "name": "Epoch", "class_id": "warrior",
            "appearance": {"primary_color": 0, "accent_color": 0},
            "position": {"x": 0.0, "y": 0.0, "z": 0.0}, "yaw": 0.0,
            "hp": 100, "max_hp": 100, "resource_type": "rage", "resource": 0,
            "max_resource": 100, "level": 1, "xp": 0, "xp_to_next": 100,
            "transfer_epoch": epoch
        })
    }

    /// The background reader records epochs as frames arrive; recv() consumes
    /// them later. Consuming the older LoginOk (epoch 0) after the reader has
    /// already seen ZoneTransfer (epoch 1) must not roll the epoch back.
    #[tokio::test]
    async fn recv_never_rolls_zone_epoch_back_behind_background_reader() {
        let listener = TcpListener::bind("127.0.0.1:0").await.expect("bind");
        let addr = listener.local_addr().expect("addr").to_string();
        let server_task = tokio::spawn(async move {
            let (mut sock, _) = listener.accept().await.expect("accept");
            sock.write_all(&frame(login_ok(0))).await.expect("login");
            sock.write_all(&frame(serde_json::json!({
                "type": "ZoneTransfer", "from_zone_id": 1, "to_zone_id": 2,
                "zone_name": "Zone 2", "world_time_hours": 12.0, "day_length_seconds": 1200.0, "transfer_epoch": 1,
                "transfer_reason": "portal", "last_processed_seq": 0,
                "position": {"x": 0.0, "y": 0.0, "z": 0.0}, "yaw": 0.0
            })))
            .await
            .expect("transfer");
            tokio::time::sleep(Duration::from_secs(3)).await;
        });

        let mut client = HeadlessClient::connect(&addr).await.expect("connect");
        client
            .start_background_reader(Box::new(|_| {}))
            .expect("background reader");
        // Wait until the reader has observed both frames (epoch advanced to 1).
        let deadline = Instant::now() + Duration::from_secs(5);
        while client.zone_epoch() != 1 {
            assert!(
                Instant::now() < deadline,
                "background reader did not see epoch 1"
            );
            tokio::time::sleep(Duration::from_millis(5)).await;
        }
        let first = client
            .recv(Duration::from_secs(2))
            .await
            .expect("recv")
            .expect("frame");
        assert!(matches!(first, ServerMessage::LoginOk { .. }), "{first:?}");
        assert_eq!(
            client.zone_epoch(),
            1,
            "recv() rolled the epoch back to the older LoginOk"
        );
        let second = client
            .recv(Duration::from_secs(2))
            .await
            .expect("recv")
            .expect("frame");
        assert!(
            matches!(second, ServerMessage::ZoneTransfer { .. }),
            "{second:?}"
        );
        assert_eq!(client.zone_epoch(), 1);

        server_task.await.expect("server join");
    }

    fn zone_transfer(epoch: u64) -> serde_json::Value {
        serde_json::json!({
            "type": "ZoneTransfer", "from_zone_id": 1, "to_zone_id": 2,
            "zone_name": "Zone 2", "world_time_hours": 12.0, "day_length_seconds": 1200.0,
            "transfer_epoch": epoch, "transfer_reason": "portal", "last_processed_seq": 0,
            "position": {"x": 0.0, "y": 0.0, "z": 0.0}, "yaw": 0.0
        })
    }

    fn returned_to_character_select() -> serde_json::Value {
        serde_json::json!({
            "type": "ReturnedToCharacterSelect", "max_characters": 5, "characters": []
        })
    }

    async fn expect_frame(client: &mut HeadlessClient, what: &str) -> ServerMessage {
        client
            .recv(Duration::from_secs(2))
            .await
            .unwrap_or_else(|e| panic!("recv {what}: {e}"))
            .unwrap_or_else(|| panic!("closed waiting for {what}"))
    }

    /// Mock server that writes `frames` in order, reads whatever the client
    /// sends (ZoneTransferReady acknowledgements), and holds the connection.
    async fn serve_frames(frames: Vec<serde_json::Value>) -> (String, tokio::task::JoinHandle<()>) {
        let listener = TcpListener::bind("127.0.0.1:0").await.expect("bind");
        let addr = listener.local_addr().expect("addr").to_string();
        let task = tokio::spawn(async move {
            let (mut sock, _) = listener.accept().await.expect("accept");
            for f in frames {
                sock.write_all(&frame(f)).await.expect("write frame");
            }
            let mut buf = [0u8; 1024];
            let _ = timeout(Duration::from_secs(3), async {
                loop {
                    match sock.read(&mut buf).await {
                        Ok(0) | Err(_) => break,
                        Ok(_) => {}
                    }
                }
            })
            .await;
        });
        (addr, task)
    }

    /// Going back to character select and re-entering the world on the same
    /// connection: the new LoginOk resets the tracked epoch to its
    /// transfer_epoch (0), even after an earlier session reached a higher one.
    #[tokio::test]
    async fn reenter_through_character_select_resets_zone_epoch() {
        let (addr, server_task) = serve_frames(vec![
            login_ok(0),
            returned_to_character_select(),
            login_ok(0),
        ])
        .await;
        let mut client = HeadlessClient::connect(&addr).await.expect("connect");
        assert!(matches!(
            expect_frame(&mut client, "LoginOk").await,
            ServerMessage::LoginOk { .. }
        ));
        assert_eq!(client.zone_epoch(), 0);
        // Pretend the first session had transferred zones before returning.
        client.zone_epoch.store(2, Ordering::SeqCst);
        assert!(matches!(
            expect_frame(&mut client, "ReturnedToCharacterSelect").await,
            ServerMessage::ReturnedToCharacterSelect { .. }
        ));
        assert!(matches!(
            expect_frame(&mut client, "second LoginOk").await,
            ServerMessage::LoginOk { .. }
        ));
        assert_eq!(
            client.zone_epoch(),
            0,
            "re-entering through character select must reset the epoch to the new LoginOk value"
        );
        server_task.abort();
    }

    /// Same, through the raw-JSON reader used by the v12 suites.
    #[tokio::test]
    async fn reenter_through_character_select_resets_zone_epoch_recv_json() {
        let (addr, server_task) = serve_frames(vec![
            login_ok(0),
            returned_to_character_select(),
            login_ok(0),
        ])
        .await;
        let mut client = HeadlessClient::connect(&addr).await.expect("connect");
        for what in ["LoginOk", "ReturnedToCharacterSelect"] {
            client
                .recv_json(Duration::from_secs(2))
                .await
                .expect("recv_json")
                .unwrap_or_else(|| panic!("closed waiting for {what}"));
        }
        client.zone_epoch.store(2, Ordering::SeqCst);
        let v = client
            .recv_json(Duration::from_secs(2))
            .await
            .expect("recv_json")
            .expect("second LoginOk");
        assert_eq!(v["type"], "LoginOk");
        assert_eq!(
            client.zone_epoch(),
            0,
            "recv_json: re-entering through character select must reset the epoch"
        );
        server_task.abort();
    }

    /// A ZoneTransfer raises the epoch; returning to character select and
    /// re-entering on the same connection resets it to the new LoginOk value.
    /// Repeated once more to show the reset is not a one-off.
    #[tokio::test]
    async fn zone_transfer_then_reenter_resets_zone_epoch() {
        let (addr, server_task) = serve_frames(vec![
            login_ok(0),
            zone_transfer(1),
            returned_to_character_select(),
            login_ok(0),
            zone_transfer(1),
            zone_transfer(2),
            returned_to_character_select(),
            login_ok(0),
        ])
        .await;
        let mut client = HeadlessClient::connect(&addr).await.expect("connect");
        expect_frame(&mut client, "LoginOk").await;
        assert_eq!(client.zone_epoch(), 0);
        expect_frame(&mut client, "ZoneTransfer 1").await;
        assert_eq!(client.zone_epoch(), 1);
        expect_frame(&mut client, "ReturnedToCharacterSelect").await;
        expect_frame(&mut client, "LoginOk after re-enter").await;
        assert_eq!(
            client.zone_epoch(),
            0,
            "LoginOk after a ZoneTransfer and character select must reset the epoch"
        );
        expect_frame(&mut client, "ZoneTransfer 1 again").await;
        assert_eq!(client.zone_epoch(), 1);
        expect_frame(&mut client, "ZoneTransfer 2").await;
        assert_eq!(client.zone_epoch(), 2);
        expect_frame(&mut client, "ReturnedToCharacterSelect again").await;
        expect_frame(&mut client, "LoginOk after second re-enter").await;
        assert_eq!(client.zone_epoch(), 0);
        server_task.abort();
    }

    /// With the background reader, frames queued before a re-enter LoginOk
    /// (here a ZoneTransfer with epoch 2) are older than what the reader has
    /// applied once it saw the new LoginOk; handing them back from the queue
    /// must not raise the epoch again.
    #[tokio::test]
    async fn queued_frames_before_reenter_do_not_restore_old_zone_epoch() {
        let (addr, server_task) = serve_frames(vec![
            login_ok(0),
            zone_transfer(1),
            zone_transfer(2),
            returned_to_character_select(),
            login_ok(0),
        ])
        .await;
        let mut client = HeadlessClient::connect(&addr).await.expect("connect");
        client
            .start_background_reader(Box::new(|_| {}))
            .expect("background reader");
        // Wait until the reader has queued all five frames.
        let deadline = Instant::now() + Duration::from_secs(5);
        loop {
            let queued = client
                .background
                .as_ref()
                .map(|bg| bg.inbox.lock().unwrap().queue.len())
                .unwrap_or(0);
            if queued >= 5 {
                break;
            }
            assert!(
                Instant::now() < deadline,
                "background reader queued {queued} of 5 frames"
            );
            tokio::time::sleep(Duration::from_millis(5)).await;
        }
        assert_eq!(
            client.zone_epoch(),
            0,
            "reader must apply the re-enter LoginOk"
        );
        for what in [
            "LoginOk",
            "ZoneTransfer 1",
            "ZoneTransfer 2",
            "ReturnedToCharacterSelect",
            "LoginOk after re-enter",
        ] {
            expect_frame(&mut client, what).await;
            assert_eq!(
                client.zone_epoch(),
                0,
                "queued {what} changed the epoch after the reader applied the re-enter LoginOk"
            );
        }
        server_task.abort();
    }

    #[tokio::test]
    async fn dropping_keepalive_client_closes_connection_immediately() {
        let listener = TcpListener::bind("127.0.0.1:0").await.expect("bind");
        let addr = listener.local_addr().expect("addr").to_string();
        let mut client = HeadlessClient::connect(&addr).await.expect("connect");
        let (mut peer, _) = listener.accept().await.expect("accept");
        client.start_keepalive().expect("start keepalive");
        let gate = std::sync::Arc::downgrade(&client.write_gate);

        drop(client);

        // Deterministic regardless of CI load: the heartbeat thread must have
        // exited and released its duplicate descriptor before drop returns.
        assert!(
            gate.upgrade().is_none(),
            "keepalive thread still holds the socket after dropping the client"
        );
        let mut buf = [0u8; 1];
        let n = timeout(Duration::from_secs(1), peer.read(&mut buf))
            .await
            .expect("peer should observe disconnect")
            .expect("read");
        assert_eq!(n, 0);
    }
}
