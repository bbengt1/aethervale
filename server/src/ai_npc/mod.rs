//! AI NPC service for Ranger Lyra (ADR-0021, Phases 21B and 21D).
//!
//! The service runs in its own tokio task. It receives read-only snapshots and
//! returns plain text. It has no handle to game state, so model output can
//! never change quests, gold, items, or XP.

pub mod fallback;
pub mod limits;
pub mod llm;
pub mod log;
pub mod memory;
pub mod prompt;
pub mod sanitize;
pub mod tts;
pub mod voice;

use crate::config::AiNpcConfig;
use crate::protocol::NPC_ENTITY_ID_BASE;
use argon2::password_hash::rand_core::{OsRng, RngCore};
use limits::{CircuitBreaker, Ticket};
use llm::{HttpLlmClient, LlmBackend, LlmError};
use log::{LogEntry, PendingLog, PlaytestLog};
use memory::ConversationMemory;
use prompt::PlayerSnapshot;
use std::collections::{HashMap, VecDeque};
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex, MutexGuard};
use std::time::{Duration, Instant};
use tokio::sync::{mpsc, oneshot};
use tokio::task::{AbortHandle, JoinSet};
use tracing::{debug, info, warn};
use tts::HttpTtsClient;
use voice::VoiceService;

pub const LYRA_ENTITY_ID: u64 = NPC_ENTITY_ID_BASE + 100;
pub const LYRA_NAME: &str = "Ranger Lyra";
pub const NPC_CHANNEL: &str = "npc";
pub const SYSTEM_CHANNEL: &str = "system";
pub const HINT_TOO_FAR: &str = "You need to be near Ranger Lyra to talk to him.";
pub const HINT_USAGE: &str = "Say something to Ranger Lyra, like: /talk hello";
pub const THINKING_LINE: &str = "Lyra is thinking…";

/// Returns the message part if `text` is a `/talk` or `/lyra` command.
pub fn parse_talk(text: &str) -> Option<&str> {
    let text = text.trim();
    let end = text.find(char::is_whitespace).unwrap_or(text.len());
    let cmd = &text[..end];
    if cmd.eq_ignore_ascii_case("/talk") || cmd.eq_ignore_ascii_case("/lyra") {
        Some(text[end..].trim())
    } else {
        None
    }
}

/// Shortens a `/talk` command that exceeds the chat length limit while keeping
/// it over the `/talk` cap, so the zone answers with a scripted line.
pub fn clamp_overlong_talk(text: &str) -> Option<String> {
    let question = parse_talk(text)?;
    let kept = prompt::truncate_chars(question, crate::config::AI_NPC_MAX_INPUT_CHARS + 40);
    // The ellipsis keeps trailing spaces from trimming it back under the cap.
    Some(format!("/talk {kept}…"))
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FallbackReason {
    Disabled,
    TimeoutFirstToken,
    TimeoutTotal,
    Error,
    HostUnavailable,
    CircuitOpen,
    QueueOverflow,
    QueueTimeout,
    Sanitized,
    RateLimited,
    InFlight,
    InputTooLong,
}

impl FallbackReason {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Disabled => "disabled",
            Self::TimeoutFirstToken => "timeout_first_token",
            Self::TimeoutTotal => "timeout_total",
            Self::Error => "error",
            Self::HostUnavailable => "host_unavailable",
            Self::CircuitOpen => "circuit_open",
            Self::QueueOverflow => "queue_overflow",
            Self::QueueTimeout => "queue_timeout",
            Self::Sanitized => "sanitized",
            Self::RateLimited => "rate_limited",
            Self::InFlight => "in_flight",
            Self::InputTooLong => "input_too_long",
        }
    }
}

#[derive(Debug, Clone)]
pub struct TalkRequest {
    pub request_id: u64,
    /// Unique per stay in the zone; keys conversation memory.
    pub session: u64,
    pub entity_id: u64,
    pub account_id: i64,
    pub character_id: i64,
    pub question: String,
    pub player: PlayerSnapshot,
    pub fallback_seed: u64,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TalkReply {
    pub request_id: u64,
    pub session: u64,
    pub entity_id: u64,
    pub text: String,
    pub fallback: Option<FallbackReason>,
    /// Log entry waiting for the TTS outcome, when voice is on.
    pub log: Option<PendingLog>,
}

/// Delivers a reply back to the zone. Called only from the service task.
pub type ReplySink =
    Arc<dyn Fn(TalkReply) -> crate::persistence::BoxFuture<'static, ()> + Send + Sync>;

struct Shared {
    breaker: CircuitBreaker,
    admitted: usize,
}

enum Msg {
    Submit(Box<Job>),
    Forget(u64),
}

struct Job {
    req: TalkRequest,
    ticket: Ticket,
    accepted: Instant,
    queued: bool,
}

struct Inner {
    cfg: AiNpcConfig,
    log: PlaytestLog,
    service: Option<(mpsc::UnboundedSender<Msg>, Arc<Mutex<Shared>>)>,
    voice: Option<VoiceService>,
}

/// Non-blocking handle used by the zone loop.
#[derive(Clone)]
pub struct AiNpcHandle {
    inner: Arc<Inner>,
}

fn lock(m: &Mutex<Shared>) -> MutexGuard<'_, Shared> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

fn log_dir(cfg: &AiNpcConfig, db_path: &str) -> Option<PathBuf> {
    if let Some(d) = cfg.log_dir.as_deref().filter(|d| !d.is_empty()) {
        return Some(PathBuf::from(d));
    }
    if db_path == ":memory:" || db_path.is_empty() || db_path.starts_with("file:") {
        return None;
    }
    Some(
        Path::new(db_path)
            .parent()
            .unwrap_or(Path::new(""))
            .join("ai-npc-logs"),
    )
}

impl Default for AiNpcHandle {
    fn default() -> Self {
        Self::disabled(AiNpcConfig::default(), PlaytestLog::default())
    }
}

impl AiNpcHandle {
    pub fn disabled(cfg: AiNpcConfig, log: PlaytestLog) -> Self {
        Self {
            inner: Arc::new(Inner {
                cfg: cfg.normalized(),
                log,
                service: None,
                voice: None,
            }),
        }
    }

    /// Starts the service from config. A bad or missing URL degrades to fallback.
    pub fn start(cfg: &AiNpcConfig, db_path: &str, sink: ReplySink) -> Self {
        let cfg = cfg.normalized();
        let voice = if !cfg.tts_enabled {
            None
        } else if !cfg.enabled {
            warn!("AI NPC voice needs AETHERVALE_AI_NPC_ENABLED; sending text only");
            None
        } else {
            match HttpTtsClient::new(&cfg) {
                Ok(client) => {
                    info!(voice = %cfg.tts_voice, codec = cfg.tts_codec.as_str(), "AI NPC voice enabled");
                    Some(VoiceService::new(&cfg, Arc::new(client)))
                }
                Err(e) => {
                    warn!("AI NPC voice enabled but unusable ({e}); sending text only");
                    None
                }
            }
        };
        let write = cfg.enabled || cfg.log_dir.is_some();
        let log = match log_dir(&cfg, db_path) {
            Some(dir) => PlaytestLog::start(dir, cfg.log_retention_days, cfg.log_text, write),
            None => PlaytestLog::default(),
        };
        if !cfg.enabled {
            return Self::disabled(cfg, log);
        }
        match HttpLlmClient::new(&cfg) {
            Ok(client) => {
                info!(model = %cfg.model, max_concurrent = cfg.max_concurrent, "AI NPC service enabled");
                Self::with_backends(cfg, Arc::new(client), voice, log, sink)
            }
            Err(e) => {
                warn!("AI NPC enabled but unusable ({e}); using scripted lines");
                Self::disabled_with_voice(cfg, log, voice)
            }
        }
    }

    fn disabled_with_voice(
        cfg: AiNpcConfig,
        log: PlaytestLog,
        voice: Option<VoiceService>,
    ) -> Self {
        Self {
            inner: Arc::new(Inner {
                cfg: cfg.normalized(),
                log,
                service: None,
                voice,
            }),
        }
    }

    /// Spawns the dedicated service task around `backend`.
    pub fn with_backend(
        cfg: AiNpcConfig,
        backend: Arc<dyn LlmBackend>,
        log: PlaytestLog,
        sink: ReplySink,
    ) -> Self {
        Self::with_backends(cfg, backend, None, log, sink)
    }

    /// Like [`Self::with_backend`], with an optional voice service.
    pub fn with_backends(
        cfg: AiNpcConfig,
        backend: Arc<dyn LlmBackend>,
        voice: Option<VoiceService>,
        log: PlaytestLog,
        sink: ReplySink,
    ) -> Self {
        let cfg = cfg.normalized();
        let shared = Arc::new(Mutex::new(Shared {
            breaker: CircuitBreaker::new(
                cfg.breaker_threshold,
                Duration::from_millis(cfg.breaker_cooldown_ms),
            ),
            admitted: 0,
        }));
        // Unbounded is safe: submissions are capped by admission control.
        let (tx, rx) = mpsc::unbounded_channel();
        let service = Service {
            cfg: cfg.clone(),
            backend,
            log: log.clone(),
            defer_log: voice.is_some(),
            sink,
            shared: Arc::clone(&shared),
            memory: ConversationMemory::default(),
            delimiters: HashMap::new(),
            queue: VecDeque::new(),
            running: HashMap::new(),
            tasks: JoinSet::new(),
            estimate: None,
        };
        tokio::spawn(service.run(rx));
        Self {
            inner: Arc::new(Inner {
                cfg,
                log,
                service: Some((tx, shared)),
                voice,
            }),
        }
    }

    pub fn voice(&self) -> Option<&VoiceService> {
        self.inner.voice.as_ref()
    }

    #[cfg(test)]
    pub(crate) fn admitted(&self) -> usize {
        self.inner
            .service
            .as_ref()
            .map_or(0, |(_, s)| lock(s).admitted)
    }

    pub fn config(&self) -> &AiNpcConfig {
        &self.inner.cfg
    }

    /// Why no request can be served at all right now, if so.
    pub fn unavailable(&self) -> Option<FallbackReason> {
        match &self.inner.service {
            None if self.inner.cfg.enabled => Some(FallbackReason::HostUnavailable),
            None => Some(FallbackReason::Disabled),
            Some((_, shared)) if !lock(shared).breaker.allows(Instant::now()) => {
                Some(FallbackReason::CircuitOpen)
            }
            Some(_) => None,
        }
    }

    /// Hands a request to the service without waiting.
    pub fn submit(&self, req: TalkRequest) -> Result<(), FallbackReason> {
        let Some((tx, shared)) = &self.inner.service else {
            return Err(self.unavailable().unwrap_or(FallbackReason::Disabled));
        };
        let cfg = &self.inner.cfg;
        let now = Instant::now();
        let mut s = lock(shared);
        if !s.breaker.allows(now) {
            return Err(FallbackReason::CircuitOpen);
        }
        if s.admitted >= cfg.max_concurrent + cfg.max_queue {
            return Err(FallbackReason::QueueOverflow);
        }
        let ticket = s.breaker.admit(now).ok_or(FallbackReason::CircuitOpen)?;
        let queued = s.admitted >= cfg.max_concurrent;
        s.admitted += 1;
        let job = Box::new(Job {
            req,
            ticket,
            accepted: now,
            queued,
        });
        if tx.send(Msg::Submit(job)).is_err() {
            s.admitted -= 1;
            s.breaker.abandon(ticket, now);
            return Err(FallbackReason::Error);
        }
        Ok(())
    }

    /// Drops memory and cancels work for a player who left.
    pub fn forget(&self, session: u64) {
        if let Some((tx, _)) = &self.inner.service {
            let _ = tx.send(Msg::Forget(session));
        }
    }

    /// Produces and logs an immediate scripted reply.
    pub fn immediate_fallback(
        &self,
        req: &TalkRequest,
        reason: FallbackReason,
    ) -> (String, Option<PendingLog>) {
        let text = fallback::fallback_line(
            reason,
            &req.player,
            req.fallback_seed,
            self.inner.cfg.max_reply_chars,
        );
        let log = write_log(
            &self.inner.log,
            self.inner.voice.is_some(),
            req,
            &text,
            None,
            Duration::ZERO,
            Some(reason),
        );
        (text, log)
    }
}

fn write_log(
    log: &PlaytestLog,
    defer: bool,
    req: &TalkRequest,
    reply: &str,
    first: Option<Duration>,
    total: Duration,
    fallback: Option<FallbackReason>,
) -> Option<PendingLog> {
    if !log.is_active() {
        return None;
    }
    let mut e = LogEntry {
        ts: String::new(),
        ts_unix: 0,
        request_id: req.request_id,
        account_id: req.account_id,
        character_id: req.character_id,
        npc_entity_id: LYRA_ENTITY_ID,
        question: Some(prompt::truncate_chars(&req.question, 256)),
        reply: Some(reply.to_string()),
        first_token_ms: first.map(|d| d.as_millis() as u64),
        total_ms: total.as_millis() as u64,
        fell_back: fallback.is_some(),
        fallback_reason: fallback.map(FallbackReason::as_str),
        tts_result: "disabled",
        utterance_id: None,
        tts_reason: None,
        tts_first_chunk_ms: None,
        tts_ms: None,
        tts_audio_ms: None,
    };
    e.stamp(chrono::Utc::now());
    if defer {
        return Some(PendingLog::new(log.clone(), e));
    }
    log.write(e);
    None
}

struct Outcome {
    id: u64,
    result: Result<String, FallbackReason>,
    first: Option<Duration>,
    took: Duration,
}

struct Running {
    job: Job,
    abort: AbortHandle,
}

struct Service {
    cfg: AiNpcConfig,
    backend: Arc<dyn LlmBackend>,
    log: PlaytestLog,
    defer_log: bool,
    sink: ReplySink,
    shared: Arc<Mutex<Shared>>,
    memory: ConversationMemory,
    delimiters: HashMap<u64, String>,
    queue: VecDeque<Job>,
    running: HashMap<u64, Running>,
    tasks: JoinSet<Outcome>,
    estimate: Option<Duration>,
}

fn new_delimiter() -> String {
    format!("{:016x}", OsRng.next_u64())
}

impl Service {
    fn total(&self) -> Duration {
        Duration::from_millis(self.cfg.timeout_ms)
    }

    /// Latest moment a queued job can start and still be expected to finish.
    fn latest_start(&self, job: &Job) -> Instant {
        let total = self.total();
        let need = self.estimate.unwrap_or(Duration::ZERO).min(total);
        job.accepted + (total - need)
    }

    async fn run(mut self, mut rx: mpsc::UnboundedReceiver<Msg>) {
        let mut sweep = tokio::time::interval(Duration::from_secs(60));
        loop {
            let next_expiry = self.queue.front().map(|j| self.latest_start(j));
            let expiry = async move {
                match next_expiry {
                    Some(t) => tokio::time::sleep_until(t.into()).await,
                    None => std::future::pending().await,
                }
            };
            tokio::select! {
                msg = rx.recv() => match msg {
                    Some(Msg::Submit(job)) => self.queue.push_back(*job),
                    Some(Msg::Forget(session)) => self.forget(session),
                    None => return,
                },
                Some(done) = self.tasks.join_next(), if !self.tasks.is_empty() => match done {
                    Ok(outcome) => self.complete(outcome).await,
                    Err(e) => self.task_lost(e).await,
                },
                _ = expiry => {}
                _ = sweep.tick() => {
                    self.memory.expire(Instant::now());
                    if self.delimiters.len() > memory::MAX_PLAYERS * 2 {
                        self.delimiters.clear();
                    }
                }
            }
            self.pump().await;
        }
    }

    fn release(&self, ticket: Ticket, verdict: Option<bool>) {
        let mut s = lock(&self.shared);
        s.admitted = s.admitted.saturating_sub(1);
        match verdict {
            Some(true) => s.breaker.success(ticket),
            Some(false) => s.breaker.failure(ticket, Instant::now()),
            None => s.breaker.abandon(ticket, Instant::now()),
        }
    }

    fn forget(&mut self, session: u64) {
        self.memory.forget(session);
        self.delimiters.remove(&session);
        let (gone, keep): (VecDeque<Job>, VecDeque<Job>) =
            self.queue.drain(..).partition(|j| j.req.session == session);
        self.queue = keep;
        for j in gone {
            self.release(j.ticket, None);
        }
        let ids: Vec<u64> = self
            .running
            .iter()
            .filter(|(_, r)| r.job.req.session == session)
            .map(|(id, _)| *id)
            .collect();
        for id in ids {
            if let Some(r) = self.running.remove(&id) {
                r.abort.abort();
                self.release(r.job.ticket, None);
            }
        }
    }

    async fn pump(&mut self) {
        while let Some(job) = self.queue.front() {
            let now = Instant::now();
            let current = lock(&self.shared).breaker.is_current(job.ticket);
            let expired = (job.queued || self.running.len() >= self.cfg.max_concurrent)
                && now >= self.latest_start(job);
            if current && !expired && self.running.len() >= self.cfg.max_concurrent {
                return;
            }
            let Some(job) = self.queue.pop_front() else {
                return;
            };
            if !current {
                self.finish(job, Err(FallbackReason::CircuitOpen), None, None)
                    .await;
            } else if expired {
                self.finish(job, Err(FallbackReason::QueueTimeout), None, None)
                    .await;
            } else {
                self.launch(job);
            }
        }
    }

    fn launch(&mut self, job: Job) {
        let now = Instant::now();
        let id = job.req.request_id;
        let delimiter = self
            .delimiters
            .entry(job.req.session)
            .or_insert_with(new_delimiter)
            .clone();
        let turns = self.memory.recent(job.req.session, now);
        let messages = prompt::build_messages(
            &job.req.player,
            &turns,
            &job.req.question,
            &delimiter,
            self.cfg.should_disable_thinking(),
        );
        let backend = Arc::clone(&self.backend);
        let deadline = job.accepted + self.total();
        let first_limit = now + Duration::from_millis(self.cfg.first_token_timeout_ms);
        let max_chars = self.cfg.max_reply_chars;
        let abort = self.tasks.spawn(async move {
            let (result, first) =
                generate_with_timeouts(backend.as_ref(), messages, now, first_limit, deadline)
                    .await;
            let result = result.and_then(|raw| {
                sanitize::sanitize_reply(&raw, &delimiter, max_chars)
                    .ok_or(FallbackReason::Sanitized)
            });
            Outcome {
                id,
                result,
                first,
                took: now.elapsed(),
            }
        });
        self.running.insert(id, Running { job, abort });
    }

    /// Settles a task that panicked or was aborted, so its slot and breaker
    /// ticket are always released. Tasks aborted by `forget` are already gone.
    async fn task_lost(&mut self, e: tokio::task::JoinError) {
        let id = self
            .running
            .iter()
            .find(|(_, r)| r.abort.id() == e.id())
            .map(|(id, _)| *id);
        let Some(r) = id.and_then(|id| self.running.remove(&id)) else {
            return;
        };
        warn!("AI NPC reply task ended unexpectedly: {e}");
        let verdict = e.is_panic().then_some(false);
        self.finish(r.job, Err(FallbackReason::Error), None, verdict)
            .await;
    }

    async fn complete(&mut self, o: Outcome) {
        let Some(r) = self.running.remove(&o.id) else {
            return;
        };
        // Sanitized output means the host is healthy; counting it would let one
        // player trip the breaker for everyone.
        let healthy = matches!(o.result, Ok(_) | Err(FallbackReason::Sanitized));
        if healthy {
            self.estimate = Some(match self.estimate {
                Some(e) => (e * 3 + o.took) / 4,
                None => o.took,
            });
        }
        if let Ok(text) = &o.result {
            self.memory
                .record(r.job.req.session, &r.job.req.question, text, Instant::now());
        }
        self.finish(r.job, o.result, o.first, Some(healthy)).await;
    }

    async fn finish(
        &mut self,
        job: Job,
        result: Result<String, FallbackReason>,
        first: Option<Duration>,
        verdict: Option<bool>,
    ) {
        self.release(job.ticket, verdict);
        let (text, fallback) = match result {
            Ok(t) => (t, None),
            Err(reason) => (
                fallback::fallback_line(
                    reason,
                    &job.req.player,
                    job.req.fallback_seed,
                    self.cfg.max_reply_chars,
                ),
                Some(reason),
            ),
        };
        let log = write_log(
            &self.log,
            self.defer_log,
            &job.req,
            &text,
            first,
            job.accepted.elapsed(),
            fallback,
        );
        (self.sink)(TalkReply {
            request_id: job.req.request_id,
            session: job.req.session,
            entity_id: job.req.entity_id,
            text,
            fallback,
            log,
        })
        .await;
    }
}

/// Runs one generation under both deadlines. Returning drops the backend
/// future, which cancels the HTTP request.
async fn generate_with_timeouts(
    backend: &dyn LlmBackend,
    messages: Vec<prompt::ChatMessage>,
    start: Instant,
    first_limit: Instant,
    deadline: Instant,
) -> (Result<String, FallbackReason>, Option<Duration>) {
    let (tx, mut rx) = oneshot::channel();
    let fut = backend.generate(messages, tx);
    tokio::pin!(fut);
    let map = |r: Result<String, LlmError>| {
        r.map_err(|e| {
            debug!("AI NPC model call failed: {e:?}");
            match e {
                LlmError::Unavailable(_) => FallbackReason::HostUnavailable,
                LlmError::Failed(_) => FallbackReason::Error,
            }
        })
    };
    let (early, early_reason) = if first_limit < deadline {
        (first_limit, FallbackReason::TimeoutFirstToken)
    } else {
        (deadline, FallbackReason::TimeoutTotal)
    };
    tokio::select! {
        biased;
        r = &mut fut => return (map(r), Some(start.elapsed())),
        Ok(()) = &mut rx => {}
        _ = tokio::time::sleep_until(early.into()) => return (Err(early_reason), None),
    }
    let first = Some(start.elapsed());
    match tokio::time::timeout_at(deadline.into(), fut).await {
        Ok(r) => (map(r), first),
        Err(_) => (Err(FallbackReason::TimeoutTotal), first),
    }
}
