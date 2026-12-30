//! End-to-end scenarios for spoken NPC voice and protocol v10 (ADR-0021
//! Phase 21D) against fake model and TTS sidecars.

use aethervale_server::ai_npc::tts::{encode_tts_frame, TTS_CONTENT_TYPE};
use aethervale_server::ai_npc::{LYRA_ENTITY_ID, THINKING_LINE};
use aethervale_server::config::{ApiKey, Argon2Profile, ServerConfig, TtsCodec};
use aethervale_server::protocol::{
    decode_server_payload, CharacterAppearance, ClientMessage, HelloRejectReason, ServerMessage,
    PROTOCOL_VERSION,
};
use aethervale_server::{start_server, RunningServer};
use base64::Engine;
use serde_json::{json, Value};
use std::net::SocketAddr;
use std::path::PathBuf;
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use tokio::io::{AsyncReadExt, AsyncWriteExt};
use tokio::net::{TcpListener, TcpStream};

const CANNED: &str = "Keep to the path, traveler.";

async fn read_request(c: &mut TcpStream) -> Option<(String, Value)> {
    let mut buf = Vec::new();
    let mut tmp = [0u8; 4096];
    loop {
        let n = c.read(&mut tmp).await.unwrap_or(0);
        if n == 0 {
            return None;
        }
        buf.extend_from_slice(&tmp[..n]);
        let Some(pos) = buf.windows(4).position(|w| w == b"\r\n\r\n") else {
            continue;
        };
        let head = String::from_utf8_lossy(&buf[..pos]).to_lowercase();
        let len: usize = head
            .lines()
            .find_map(|l| l.strip_prefix("content-length:"))
            .unwrap()
            .trim()
            .parse()
            .unwrap();
        if buf.len() >= pos + 4 + len {
            return Some((
                head,
                serde_json::from_slice(&buf[pos + 4..pos + 4 + len]).unwrap(),
            ));
        }
    }
}

async fn fake_model(delay_ms: u64) -> String {
    let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
    let url = format!("http://{}", l.local_addr().unwrap());
    tokio::spawn(async move {
        while let Ok((mut c, _)) = l.accept().await {
            tokio::spawn(async move {
                if read_request(&mut c).await.is_none() {
                    return;
                }
                let ev = json!({"choices":[{"delta":{"content":CANNED}}]});
                let _ = c
                    .write_all(b"HTTP/1.1 200 OK\r\ncontent-type: text/event-stream\r\nconnection: close\r\n\r\ndata: {\"choices\":[{\"delta\":{\"content\":\"\"}}]}\n\n")
                    .await;
                if delay_ms > 0 {
                    let _ = c
                        .write_all(b"data: {\"choices\":[{\"delta\":{\"content\":\" \"}}]}\n\n")
                        .await;
                    tokio::time::sleep(Duration::from_millis(delay_ms)).await;
                }
                let _ = c
                    .write_all(format!("data: {ev}\n\ndata: [DONE]\n\n").as_bytes())
                    .await;
            });
        }
    });
    url
}

/// What the fake sidecar does after sending `chunks` valid frames.
#[derive(Clone, Default)]
enum Tail {
    /// The last valid frame is final.
    #[default]
    Final,
    /// Send these raw bytes, then hold the connection open.
    Raw(Vec<u8>),
    /// Hold the connection open without sending anything.
    Silent,
}

/// What the fake TTS sidecar does for each request.
#[derive(Clone)]
struct Plan {
    codec: &'static str,
    error: bool,
    first_delay_ms: u64,
    /// Delay before every later chunk.
    gap_ms: u64,
    chunks: usize,
    chunk: Vec<u8>,
    tail: Tail,
}

impl Plan {
    fn canned(chunks: usize) -> Self {
        Self {
            codec: "pcm16",
            error: false,
            first_delay_ms: 0,
            gap_ms: 0,
            chunks,
            chunk: (0..8192u32).map(|i| (i % 251) as u8).collect(),
            tail: Tail::Final,
        }
    }
}

#[derive(Clone)]
struct Tts {
    url: String,
    plan: Arc<Mutex<Plan>>,
    requests: Arc<Mutex<Vec<(String, Value)>>>,
    closed: Arc<Mutex<usize>>,
}

impl Tts {
    async fn start(plan: Plan) -> Self {
        let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let t = Tts {
            url: format!("http://{}", l.local_addr().unwrap()),
            plan: Arc::new(Mutex::new(plan)),
            requests: Default::default(),
            closed: Default::default(),
        };
        let s = t.clone();
        tokio::spawn(async move {
            while let Ok((c, _)) = l.accept().await {
                let s = s.clone();
                tokio::spawn(async move { s.serve(c).await });
            }
        });
        t
    }
    fn set(&self, p: Plan) {
        *self.plan.lock().unwrap() = p;
    }
    fn count(&self) -> usize {
        self.requests.lock().unwrap().len()
    }
    async fn serve(&self, mut c: TcpStream) {
        let Some(req) = read_request(&mut c).await else {
            return;
        };
        self.requests.lock().unwrap().push(req);
        let p = self.plan.lock().unwrap().clone();
        if p.error {
            let _ = c
                .write_all(b"HTTP/1.1 500 Internal Server Error\r\ncontent-length: 0\r\nconnection: close\r\n\r\n")
                .await;
            return;
        }
        tokio::time::sleep(Duration::from_millis(p.first_delay_ms)).await;
        let hdr = format!(
            "HTTP/1.1 200 OK\r\ncontent-type: {TTS_CONTENT_TYPE}\r\nx-aethervale-codec: {}\r\nx-aethervale-sample-rate: 24000\r\nconnection: close\r\n\r\n",
            p.codec
        );
        let _ = c.write_all(hdr.as_bytes()).await;
        for i in 0..p.chunks {
            if i > 0 && p.gap_ms > 0 {
                tokio::time::sleep(Duration::from_millis(p.gap_ms)).await;
            }
            let last = i + 1 == p.chunks && matches!(p.tail, Tail::Final);
            if c.write_all(&encode_tts_frame(&p.chunk, last))
                .await
                .is_err()
            {
                return;
            }
        }
        if matches!(p.tail, Tail::Final) {
            return;
        }
        if let Tail::Raw(raw) = &p.tail {
            if p.chunks > 0 {
                tokio::time::sleep(Duration::from_millis(p.gap_ms)).await;
            }
            let _ = c.write_all(raw).await;
        }
        // Wait for the server to give up and close the connection.
        let mut tmp = [0u8; 64];
        while c.read(&mut tmp).await.unwrap_or(0) > 0 {}
        *self.closed.lock().unwrap() += 1;
    }
}

fn opus_chunk(packets: usize) -> Vec<u8> {
    let mut v = Vec::new();
    for i in 0..packets {
        v.extend_from_slice(&60u16.to_le_bytes());
        v.push(0x78);
        v.extend(std::iter::repeat_n(i as u8, 59));
    }
    v
}

#[derive(Debug)]
struct Chunk {
    id: u64,
    codec: String,
    index: u32,
    is_final: bool,
    audio: Vec<u8>,
    tick: u64,
}

struct Client {
    s: TcpStream,
    zone_epoch: u64,
    tick: u64,
    /// Voice chunks seen while waiting for something else.
    seen: Vec<Chunk>,
}

impl Client {
    async fn connect(addr: SocketAddr) -> Self {
        Self {
            s: TcpStream::connect(addr).await.unwrap(),
            zone_epoch: 0,
            tick: 0,
            seen: Vec::new(),
        }
    }
    async fn send(&mut self, m: ClientMessage) {
        self.s
            .write_all(
                &aethervale_server::protocol::encode_client_frame_with_epoch(&m, self.zone_epoch)
                    .unwrap(),
            )
            .await
            .unwrap();
    }
    async fn recv(&mut self) -> ServerMessage {
        let mut h = [0u8; 4];
        tokio::time::timeout(Duration::from_secs(5), self.s.read_exact(&mut h))
            .await
            .expect("frame in time")
            .unwrap();
        let mut b = vec![0u8; u32::from_be_bytes(h) as usize];
        self.s.read_exact(&mut b).await.unwrap();
        let m = decode_server_payload(&b).unwrap();
        aethervale_server::protocol::update_client_zone_epoch(&m, &mut self.zone_epoch);
        match &m {
            ServerMessage::WorldSnapshot { server_tick, .. } => self.tick = *server_tick,
            ServerMessage::NpcVoice {
                npc_entity_id,
                utterance_id,
                codec,
                sample_rate,
                chunk_index,
                is_final,
                audio_b64,
                ..
            } => {
                assert_eq!((*npc_entity_id, *sample_rate), (LYRA_ENTITY_ID, 24000));
                let audio = base64::engine::general_purpose::STANDARD
                    .decode(audio_b64)
                    .unwrap();
                assert!(!audio.is_empty() && audio.len() <= 8192);
                self.seen.push(Chunk {
                    id: *utterance_id,
                    codec: codec.clone(),
                    index: *chunk_index,
                    is_final: *is_final,
                    audio,
                    tick: self.tick,
                });
            }
            ServerMessage::Error { code, message, .. } => panic!("error {code:?}: {message}"),
            _ => {}
        }
        m
    }
    async fn chat(&mut self, text: &str) {
        self.send(ClientMessage::ChatSend {
            channel: "zone".into(),
            text: text.into(),
        })
        .await;
    }
    async fn next_chat(&mut self) -> (String, String, Option<u64>) {
        loop {
            if let ServerMessage::ChatBroadcast {
                channel,
                text,
                utterance_id,
                ..
            } = self.recv().await
            {
                return (channel, text, utterance_id);
            }
        }
    }
    async fn ask(&mut self, q: &str) -> (String, u64) {
        self.chat(&format!("/talk {q}")).await;
        loop {
            let (ch, text, id) = self.next_chat().await;
            assert_eq!(ch, "npc");
            if text == THINKING_LINE {
                assert_eq!(id, None);
                continue;
            }
            let id = id.expect("utterance_id on npc reply");
            assert_ne!(id, 0);
            assert!(self.seen.iter().all(|c| c.id != id), "voice before text");
            return (text, id);
        }
    }
    /// Collects chunks until the final one.
    async fn utterance(&mut self, id: u64) -> Vec<Chunk> {
        while !self.seen.last().is_some_and(|c| c.is_final) {
            self.recv().await;
        }
        let got = std::mem::take(&mut self.seen);
        for (i, c) in got.iter().enumerate() {
            assert_eq!((c.id, c.index as usize), (id, i));
            assert_eq!(c.is_final, i + 1 == got.len());
            if i > 0 {
                assert!(c.tick > got[i - 1].tick, "more than one chunk in a tick");
            }
        }
        got
    }
    async fn wait_chunks(&mut self, n: usize) {
        while self.seen.len() < n {
            self.recv().await;
        }
    }
    /// Reads for the given time and returns the voice chunks collected so far.
    async fn listen(&mut self, ms: u64) -> Vec<Chunk> {
        let end = Instant::now() + Duration::from_millis(ms);
        while Instant::now() < end {
            self.recv().await;
        }
        std::mem::take(&mut self.seen)
    }
    async fn walk(&mut self, seq: u32, forward: i8) {
        self.send(ClientMessage::MoveInput {
            seq,
            forward,
            strafe: 0,
            turn: 0,
            yaw: 0.0,
            run: true,
        })
        .await;
    }
}

struct Env {
    dir: PathBuf,
    server: RunningServer,
}

impl Env {
    async fn start(name: &str, f: impl FnOnce(&mut ServerConfig)) -> Self {
        let dir = std::env::temp_dir().join(format!("av_voice_e2e_{name}_{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let mut cfg = ServerConfig {
            bind: "127.0.0.1:0".into(),
            idle_timeout_ms: 30_000,
            db_path: dir.join("game.db").to_str().unwrap().into(),
            argon2_profile: Argon2Profile::Fast,
            auth_rate_limit: 0,
            ..ServerConfig::default()
        };
        f(&mut cfg);
        Env {
            dir,
            server: start_server(cfg).await.unwrap(),
        }
    }

    async fn enabled(name: &str, url: &str, f: impl FnOnce(&mut ServerConfig)) -> Self {
        Self::start(name, |c| {
            c.ai_npc.enabled = true;
            c.ai_npc.url = Some(url.into());
            c.ai_npc.rate_limit_enabled = false;
            f(c);
        })
        .await
    }

    fn db(&self) -> rusqlite::Connection {
        let c = rusqlite::Connection::open(self.dir.join("game.db")).unwrap();
        c.busy_timeout(Duration::from_secs(5)).unwrap();
        c
    }

    async fn player(&self, name: &str, zone: u32, x: f64, z: f64) -> Client {
        let addr: SocketAddr = self.server.local_addr;
        let mut c = Client::connect(addr).await;
        c.send(ClientMessage::Hello {
            protocol_version: PROTOCOL_VERSION,
            client_version: "test".into(),
        })
        .await;
        c.recv().await;
        c.send(ClientMessage::AuthRegister {
            email: format!("{name}@example.com"),
            password: "Password123!".into(),
        })
        .await;
        assert!(matches!(c.recv().await, ServerMessage::AuthOk { .. }));
        c.send(ClientMessage::CharacterCreate {
            name: name.into(),
            class_id: "warrior".into(),
            appearance: CharacterAppearance::default(),
        })
        .await;
        let ServerMessage::CharacterCreated { character } = c.recv().await else {
            panic!("create failed");
        };
        self.db()
            .execute(
                "UPDATE characters SET zone_id=?1, pos_x=?2, pos_z=?3 WHERE id=?4",
                rusqlite::params![zone, x, z, character.character_id],
            )
            .unwrap();
        c.send(ClientMessage::CharacterEnterWorld {
            character_id: character.character_id,
        })
        .await;
        assert!(
            matches!(c.recv().await, ServerMessage::LoginOk { zone_id, .. } if zone_id == zone)
        );
        c
    }

    async fn near(&self, name: &str) -> Client {
        self.player(name, 2, -4.0, -3.0).await
    }

    async fn logs(&self, n: usize) -> Vec<Value> {
        for _ in 0..200 {
            let mut v = Vec::new();
            if let Ok(rd) = std::fs::read_dir(self.dir.join("ai-npc-logs")) {
                for e in rd.flatten() {
                    let body = std::fs::read_to_string(e.path()).unwrap();
                    v.extend(
                        body.lines()
                            .filter_map(|l| serde_json::from_str::<Value>(l).ok()),
                    );
                }
            }
            if v.len() >= n {
                return v;
            }
            tokio::time::sleep(Duration::from_millis(10)).await;
        }
        panic!("expected {n} log entries");
    }

    async fn stop(self) {
        let _ = self.server.shutdown_tx.send(true);
        let _ = self.server.join_handle.await;
        let _ = std::fs::remove_dir_all(&self.dir);
    }
}

async fn voiced(name: &str, tts_url: &str, f: impl FnOnce(&mut ServerConfig)) -> Env {
    let model = fake_model(0).await;
    Env::enabled(name, &model, |c| {
        c.ai_npc.tts_enabled = true;
        c.ai_npc.tts_url = Some(tts_url.into());
        c.ai_npc.tts_codec = TtsCodec::Pcm16;
        f(c);
    })
    .await
}

#[tokio::test]
async fn v12_accepted_and_v11_refused() {
    let env = Env::start("hello", |_| {}).await;
    let v: i64 = env
        .db()
        .query_row("PRAGMA user_version", [], |r| r.get(0))
        .unwrap();
    assert_eq!(v, 7);
    let hello = |protocol_version| ClientMessage::Hello {
        protocol_version,
        client_version: "test".into(),
    };
    let mut c = Client::connect(env.server.local_addr).await;
    c.send(hello(12)).await;
    assert_eq!(
        c.recv().await,
        ServerMessage::HelloAck {
            protocol_version: 12,
            server_tick_rate: 20
        }
    );
    for old in [11, 13] {
        let mut c = Client::connect(env.server.local_addr).await;
        c.send(hello(old)).await;
        assert_eq!(
            c.recv().await,
            ServerMessage::HelloReject {
                reason: HelloRejectReason::UnsupportedProtocolVersion,
                supported_version: 12,
            }
        );
        let mut b = [0u8; 1];
        assert_eq!(c.s.read(&mut b).await.unwrap_or(0), 0);
    }
    env.stop().await;
}

#[tokio::test]
async fn utterance_ids_only_on_replies_and_no_voice_when_off() {
    let tts = Tts::start(Plan::canned(2)).await;
    // Main flag off: no TTS call even with the TTS flag on.
    let env = Env::start("off", |c| {
        c.ai_npc.tts_enabled = true;
        c.ai_npc.tts_url = Some(tts.url.clone());
    })
    .await;
    let mut a = env.near("Alda").await;
    let (_, one) = a.ask("hello").await;
    let (_, two) = a.ask("again").await;
    assert_ne!(one, two);
    a.chat("plain chat").await;
    assert_eq!(
        a.next_chat().await,
        ("zone".into(), "plain chat".into(), None)
    );
    a.chat("/talk").await;
    let (ch, _, id) = a.next_chat().await;
    assert_eq!((ch.as_str(), id), ("system", None));
    assert!(a.listen(200).await.is_empty());
    env.stop().await;

    let model = fake_model(300).await;
    let env = Env::enabled("ttsoff", &model, |c| {
        c.ai_npc.tts_url = Some(tts.url.clone());
        c.ai_npc.thinking_delay_ms = 50;
    })
    .await;
    let mut a = env.near("Alda").await;
    a.chat("/talk hello").await;
    assert_eq!(
        a.next_chat().await,
        ("npc".into(), THINKING_LINE.into(), None)
    );
    let (_, text, id) = a.next_chat().await;
    assert_eq!(text, CANNED);
    assert!(id.is_some_and(|i| i != 0));
    assert!(a.listen(200).await.is_empty());
    assert_eq!(tts.count(), 0);
    env.stop().await;
}

#[tokio::test]
async fn voice_after_text_only_to_asker_paced() {
    let plan = Plan::canned(8);
    let tts = Tts::start(plan.clone()).await;
    let env = voiced("happy", &tts.url, |c| {
        c.ai_npc.api_key = Some(ApiKey("testkey".into()));
    })
    .await;
    let mut a = env.near("Alda").await;
    let mut b = env.near("Bryn").await;
    let (text, id) = a.ask("Any news?").await;
    assert_eq!(text, CANNED);
    let got = a.utterance(id).await;
    assert_eq!(got.len(), 8);
    assert!(got
        .iter()
        .all(|c| c.codec == "pcm16" && c.audio == plan.chunk));
    {
        let reqs = tts.requests.lock().unwrap();
        let (head, body) = &reqs[0];
        assert!(head.starts_with("post /v1/tts "));
        assert!(head.contains("authorization: bearer testkey"));
        assert_eq!(
            body,
            &json!({"text": CANNED, "voice": "am_michael", "codec": "pcm16", "sample_rate": 24000})
        );
    }
    a.chat("marker").await;
    assert_eq!(b.next_chat().await.1, "marker");
    assert!(b.seen.is_empty());

    let l = &env.logs(1).await[0];
    assert_eq!(l["tts_result"], "sent");
    assert_eq!(l["utterance_id"], id);
    assert!(l["tts_first_chunk_ms"].is_u64() && l["tts_ms"].is_u64());
    assert!(l["tts_audio_ms"].as_u64().unwrap() > 1300);
    env.stop().await;
}

#[tokio::test]
async fn opus_forwarded_and_capped_at_twenty_seconds() {
    // 25 chunks of 1 s each.
    let chunk = opus_chunk(50);
    let tts = Tts::start(Plan {
        codec: "opus",
        chunk: chunk.clone(),
        ..Plan::canned(25)
    })
    .await;
    let env = voiced("opus", &tts.url, |c| {
        c.ai_npc.tts_codec = TtsCodec::default()
    })
    .await;
    let mut a = env.near("Alda").await;
    let (_, id) = a.ask("hello").await;
    let got = a.utterance(id).await;
    assert_eq!(got.len(), 20);
    assert!(got.iter().all(|c| c.codec == "opus" && c.audio == chunk));
    assert_eq!(env.logs(1).await[0]["tts_audio_ms"], 20000);

    // A codec the server did not ask for is ignored.
    tts.set(Plan::canned(2));
    assert_eq!(a.ask("again").await.0, CANNED);
    assert!(a.listen(300).await.is_empty());
    assert_eq!(env.logs(2).await[1]["tts_reason"], "error");
    env.stop().await;
}

#[tokio::test]
async fn first_chunk_budget_miss_sends_no_audio() {
    // The real 3 s default.
    let tts = Tts::start(Plan {
        first_delay_ms: 3400,
        ..Plan::canned(2)
    })
    .await;
    let env = voiced("slow", &tts.url, |_| {}).await;
    let mut a = env.near("Alda").await;
    assert_eq!(a.ask("hello").await.0, CANNED);
    assert!(a.listen(3800).await.is_empty());
    let l = &env.logs(1).await[0];
    assert_eq!(
        (&l["tts_result"], &l["tts_reason"]),
        (&json!("dropped"), &json!("budget_exceeded"))
    );
    env.stop().await;
}

#[tokio::test]
async fn stall_stops_without_final_but_long_streams_continue() {
    // Total stream time exceeds the budget, but each gap is under 1 s.
    let tts = Tts::start(Plan {
        gap_ms: 300,
        ..Plan::canned(4)
    })
    .await;
    let env = voiced("stall", &tts.url, |c| c.ai_npc.tts_budget_ms = 700).await;
    let mut a = env.near("Alda").await;
    let (_, id) = a.ask("hello").await;
    assert_eq!(a.utterance(id).await.len(), 4);

    tts.set(Plan {
        gap_ms: 1500,
        ..Plan::canned(3)
    });
    let (text, id) = a.ask("again").await;
    assert_eq!(text, CANNED);
    let got = a.listen(2000).await;
    assert_eq!(got.len(), 1);
    assert_eq!((got[0].id, got[0].is_final), (id, false));
    assert_eq!(env.logs(2).await[1]["tts_reason"], "stalled");
    env.stop().await;
}

#[tokio::test]
async fn walk_away_after_text_drops_voice_only() {
    let tts = Tts::start(Plan::canned(100)).await;
    let env = voiced("walk", &tts.url, |_| {}).await;
    // 4.5 m from Lyra; running away leaves range quickly.
    let mut a = env.player("Alda", 2, -5.0, -8.5).await;
    let (text, id) = a.ask("hello").await;
    assert_eq!(text, CANNED);
    a.wait_chunks(2).await;
    for seq in 1..=8 {
        a.walk(seq, 1).await;
    }
    let got = a.listen(800).await;
    assert!(got.iter().all(|c| c.id == id && !c.is_final));
    assert!(got.len() < 18, "{} chunks", got.len());
    assert!(a.listen(400).await.is_empty());
    let l = &env.logs(1).await[0];
    assert_eq!(l["tts_reason"], "out_of_range");
    assert_eq!(l["reply"], CANNED);
    env.stop().await;
}

#[tokio::test]
async fn newer_reply_drops_older_audio() {
    let tts = Tts::start(Plan::canned(100)).await;
    let env = voiced("newer", &tts.url, |_| {}).await;
    let mut a = env.near("Alda").await;
    let mut b = env.near("Bryn").await;
    let (_, first) = a.ask("one").await;
    a.wait_chunks(2).await;

    tts.set(Plan::canned(4));
    // Another player's reply does not interrupt.
    let (_, other) = b.ask("hi").await;
    assert_eq!(b.utterance(other).await.len(), 4);
    let n = a.seen.len();
    a.wait_chunks(n + 2).await;

    let (_, second) = a.ask("two").await;
    assert_ne!(first, second);
    let old = std::mem::take(&mut a.seen);
    assert!(old.iter().all(|c| c.id == first && !c.is_final));
    assert_eq!(a.utterance(second).await.len(), 4);
    let logs = env.logs(3).await;
    let l = logs.iter().find(|l| l["utterance_id"] == first).unwrap();
    assert_eq!(l["tts_reason"], "superseded");
    env.stop().await;
}

#[tokio::test]
async fn tts_failure_keeps_text_and_connection() {
    let tts = Tts::start(Plan {
        error: true,
        ..Plan::canned(2)
    })
    .await;
    let env = voiced("err", &tts.url, |_| {}).await;
    let mut a = env.near("Alda").await;
    for i in 1..=4 {
        assert_eq!(a.ask("hello").await.0, CANNED);
        let logs = env.logs(i).await;
        let want = if i <= 3 { "error" } else { "circuit_open" };
        assert_eq!(logs[i - 1]["tts_reason"], want);
    }
    assert_eq!(tts.count(), 3);
    assert!(a.listen(200).await.is_empty());
    env.stop().await;

    let l = TcpListener::bind("127.0.0.1:0").await.unwrap();
    let dead = format!("http://{}", l.local_addr().unwrap());
    drop(l);
    let env = voiced("down", &dead, |_| {}).await;
    let mut a = env.near("Alda").await;
    assert_eq!(a.ask("hello").await.0, CANNED);
    assert_eq!(env.logs(1).await[0]["tts_reason"], "host_unavailable");
    a.chat("still here").await;
    assert_eq!(a.next_chat().await.1, "still here");
    assert!(a.seen.is_empty());
    env.stop().await;
}

#[tokio::test]
async fn leaving_world_drops_voice() {
    let tts = Tts::start(Plan::canned(100)).await;
    let env = voiced("leave", &tts.url, |_| {}).await;
    let mut a = env.near("Alda").await;
    a.ask("hello").await;
    a.wait_chunks(1).await;
    a.send(ClientMessage::ReturnToCharacterSelect).await;
    while !matches!(
        a.recv().await,
        ServerMessage::ReturnedToCharacterSelect { .. }
    ) {}
    assert_eq!(env.logs(1).await[0]["tts_reason"], "left");
    env.stop().await;
}

async fn wait_closed(tts: &Tts, n: usize) {
    for _ in 0..300 {
        if *tts.closed.lock().unwrap() >= n {
            return;
        }
        tokio::time::sleep(Duration::from_millis(10)).await;
    }
    panic!("server did not close the TTS connection");
}

#[tokio::test]
async fn bad_sidecar_frames_drop_voice_only() {
    let oversized = [vec![0, 0x01, 0x20], vec![0; 8193]].concat();
    let cases = [
        oversized.clone(),
        vec![0, 0xff, 0xff],
        vec![0x80, 2, 0, 0, 0],             // unknown flags
        vec![1, 0, 0],                      // empty frame
        encode_tts_frame(&[0, 0, 0], true), // odd pcm16 length
    ];
    let tts = Tts::start(Plan::canned(1)).await;
    let env = voiced("badframe", &tts.url, |c| c.ai_npc.breaker_threshold = 100).await;
    let mut a = env.near("Alda").await;
    let mut n = 0;
    for raw in cases {
        // Stay under the chat limit of 5 per 5 s by using a fresh player midway.
        if n == 3 {
            a = env.near("Bryn").await;
        }
        n += 1;
        tts.set(Plan {
            tail: Tail::Raw(raw),
            ..Plan::canned(0)
        });
        assert_eq!(a.ask("hello").await.0, CANNED);
        let logs = env.logs(n).await;
        assert_eq!(logs[n - 1]["tts_reason"], "error");
        wait_closed(&tts, n).await;
        assert!(a.listen(150).await.is_empty());
    }

    // Mid-stream: valid queued chunks still go out and the last is final.
    // Sent in one write so the parser sees good and bad frames together.
    let burst = [encode_tts_frame(&[1; 960], false).repeat(4), oversized].concat();
    tts.set(Plan {
        tail: Tail::Raw(burst),
        ..Plan::canned(0)
    });
    let (text, id) = a.ask("again").await;
    assert_eq!(text, CANNED);
    assert_eq!(a.utterance(id).await.len(), 4);
    assert_eq!(env.logs(n + 1).await[n]["tts_reason"], "error");
    wait_closed(&tts, n + 1).await;

    // The connection and the voice service still work.
    tts.set(Plan::canned(2));
    let (_, id) = a.ask("once more").await;
    assert_eq!(a.utterance(id).await.len(), 2);
    env.stop().await;
}

#[tokio::test]
async fn silent_sidecar_mid_stream_stalls() {
    let tts = Tts::start(Plan {
        gap_ms: 100,
        tail: Tail::Silent,
        ..Plan::canned(2)
    })
    .await;
    let env = voiced("silent", &tts.url, |_| {}).await;
    let mut a = env.near("Alda").await;
    let (text, id) = a.ask("hello").await;
    assert_eq!(text, CANNED);
    a.wait_chunks(2).await;
    let t = Instant::now();
    wait_closed(&tts, 1).await;
    assert!(
        t.elapsed() >= Duration::from_millis(600),
        "{:?}",
        t.elapsed()
    );
    let l = &env.logs(1).await[0];
    assert_eq!(l["tts_reason"], "stalled");
    let got = a.listen(200).await;
    assert_eq!(got.len(), 2);
    assert!(got.iter().all(|c| c.id == id && !c.is_final));
    a.chat("still here").await;
    assert_eq!(a.next_chat().await.1, "still here");
    env.stop().await;
}

/// Snapshot inter-arrival gaps in ms over `secs` seconds, plus chunks seen.
async fn measure(c: &mut Client, secs: u64, voiced: bool) -> (Vec<f64>, usize) {
    let end = Instant::now() + Duration::from_secs(secs);
    let (mut last, mut gaps, mut chunks) = (None::<Instant>, Vec::new(), 0);
    let mut idle = voiced;
    while Instant::now() < end {
        if idle {
            c.chat("/talk keep talking").await;
            idle = false;
        }
        match c.recv().await {
            ServerMessage::WorldSnapshot { .. } => {
                let now = Instant::now();
                if let Some(l) = last {
                    gaps.push((now - l).as_secs_f64() * 1000.0);
                }
                last = Some(now);
            }
            ServerMessage::NpcVoice { is_final, .. } => {
                chunks += 1;
                idle = is_final;
            }
            _ => {}
        }
    }
    for w in c.seen.windows(2) {
        assert!(w[1].tick > w[0].tick, "more than one chunk in a tick");
    }
    c.seen.clear();
    gaps.sort_by(f64::total_cmp);
    (gaps, chunks)
}

/// Strict tick-safety check from the QA checklist. Ignored by default: a hard
/// 100 ms ceiling on wall-clock gaps is at the mercy of shared CI runners.
/// Run with: cargo test --test npc_voice_e2e -- --ignored --nocapture
#[tokio::test(flavor = "multi_thread", worker_threads = 4)]
#[ignore = "wall-clock timing check; run manually"]
async fn tick_safety_during_ten_seconds_of_voice() {
    // About 3 s of delivery per reply, so several replies cover 10 s.
    let tts = Tts::start(Plan::canned(60)).await;
    let env = voiced("ticks", &tts.url, |_| {}).await;
    let mut a = env.near("Alda").await;
    let mut b = env.near("Bryn").await;
    let mover = tokio::spawn(async move {
        let mut seq = 0u32;
        loop {
            seq += 1;
            b.walk(seq, if (seq / 10) % 2 == 0 { 1 } else { -1 }).await;
            while !matches!(b.recv().await, ServerMessage::WorldSnapshot { .. }) {}
        }
    });
    a.listen(500).await;
    let (base, _) = measure(&mut a, 10, false).await;
    let (gaps, chunks) = measure(&mut a, 10, true).await;
    mover.abort();
    let pct = |g: &[f64], p: f64| g[((g.len() - 1) as f64 * p).round() as usize];
    for (name, g) in [("baseline", &base), ("voice", &gaps)] {
        println!(
            "{name}: n={} median={:.1} p95={:.1} p99={:.1} max={:.1} ms",
            g.len(),
            pct(g, 0.5),
            pct(g, 0.95),
            pct(g, 0.99),
            pct(g, 1.0)
        );
    }
    assert!(chunks > 100, "{chunks} chunks");
    assert!((pct(&gaps, 0.5) - 50.0).abs() <= 5.0);
    assert!(pct(&gaps, 1.0) <= 100.0);
    assert!(pct(&gaps, 0.99) <= pct(&base, 0.99) + 10.0);
    env.stop().await;
}
