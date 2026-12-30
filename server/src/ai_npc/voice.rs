//! Voice delivery (ADR-0021 sections 5, 8 and 10): per-connection low-priority
//! queues and the async TTS service that fills them.

use super::limits::{CircuitBreaker, Ticket};
use super::log::{PendingLog, TtsOutcome};
use super::tts::{
    validate_and_cap, TtsBackend, TtsChunk, TtsError, MAX_UTTERANCE_CHUNKS, MAX_UTTERANCE_SAMPLES,
};
use super::LYRA_ENTITY_ID;
use crate::config::{AiNpcConfig, TtsCodec};
use crate::protocol::{ServerMessage, NPC_VOICE_SAMPLE_RATE, NPC_VOICE_STALL_SECS};
use base64::Engine;
use std::collections::VecDeque;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::time::{Duration, Instant};
use tokio::sync::{mpsc, Notify, Semaphore};
use tracing::debug;

/// Next process-unique utterance id. Never 0.
pub fn next_utterance_id() -> u64 {
    static NEXT: AtomicU64 = AtomicU64::new(1);
    NEXT.fetch_add(1, Ordering::Relaxed)
}

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

fn ms(samples: u32) -> u64 {
    u64::from(samples) * 1000 / u64::from(NPC_VOICE_SAMPLE_RATE)
}

struct Active {
    id: u64,
    queue: VecDeque<(ServerMessage, u32)>,
    delivered: u32,
    cancel: Arc<Notify>,
    log: Option<PendingLog>,
    outcome: TtsOutcome,
    /// Why synthesis ended early, while queued chunks are still draining.
    truncated: Option<&'static str>,
}

impl Active {
    fn finish(mut self, dropped: Option<&'static str>) {
        if let Some(log) = self.log.take() {
            self.outcome.dropped = dropped;
            self.outcome.audio_ms = Some(ms(self.delivered));
            log.finish(self.outcome);
        }
    }
}

/// Low-priority voice queue of one connection. Holds at most one utterance.
#[derive(Default)]
pub struct VoiceLane {
    active: Mutex<Option<Active>>,
    /// One credit to write a chunk, granted once per tick.
    credit: std::sync::atomic::AtomicBool,
    wake: Notify,
}

impl VoiceLane {
    fn begin(&self, id: u64, log: Option<PendingLog>) -> Arc<Notify> {
        let cancel = Arc::new(Notify::new());
        let old = lock(&self.active).replace(Active {
            id,
            queue: VecDeque::new(),
            delivered: 0,
            truncated: None,
            cancel: Arc::clone(&cancel),
            log,
            outcome: TtsOutcome {
                utterance_id: Some(id),
                ..TtsOutcome::default()
            },
        });
        if let Some(old) = old {
            old.cancel.notify_one();
            old.finish(Some("superseded"));
        }
        cancel
    }

    /// Drops whatever is queued and cancels its synthesis.
    pub fn clear(&self, reason: &'static str) {
        let old = lock(&self.active).take();
        if let Some(old) = old {
            old.cancel.notify_one();
            old.finish(Some(reason));
        }
    }

    pub fn current(&self) -> Option<u64> {
        lock(&self.active).as_ref().map(|a| a.id)
    }

    fn update(&self, id: u64, f: impl FnOnce(&mut Active)) -> bool {
        match lock(&self.active).as_mut() {
            Some(a) if a.id == id => {
                f(a);
                true
            }
            _ => false,
        }
    }

    fn stop(&self, id: u64, reason: &'static str) {
        let mut g = lock(&self.active);
        if g.as_ref().is_some_and(|a| a.id == id) {
            if let Some(a) = g.take() {
                a.finish(Some(reason));
            }
        }
    }

    /// Ends synthesis after a sidecar error but keeps queued chunks, marking
    /// the last one final. With nothing queued there is no chunk left to mark.
    fn truncate(&self, id: u64, reason: &'static str) {
        let mut g = lock(&self.active);
        let Some(a) = g.as_mut().filter(|a| a.id == id) else {
            return;
        };
        match a.queue.back_mut() {
            Some((ServerMessage::NpcVoice { is_final, .. }, _)) => {
                *is_final = true;
                a.truncated = Some(reason);
            }
            _ => {
                if let Some(a) = g.take() {
                    a.finish(Some(reason));
                }
            }
        }
    }

    /// Allows one chunk to be written. The zone calls this once per tick,
    /// after every world update of that tick has been queued.
    pub fn grant_tick(&self) {
        if lock(&self.active)
            .as_ref()
            .is_some_and(|a| !a.queue.is_empty())
        {
            self.credit.store(true, Ordering::SeqCst);
            self.wake.notify_one();
        }
    }

    /// Resolves when a credit may be available.
    pub async fn woken(&self) {
        self.wake.notified().await;
    }

    /// Takes at most one chunk per granted tick.
    pub fn take_for_tick(&self) -> Option<ServerMessage> {
        if self.credit.swap(false, Ordering::SeqCst) {
            self.pop()
        } else {
            None
        }
    }

    /// Takes the next chunk for writing.
    pub fn pop(&self) -> Option<ServerMessage> {
        let mut g = lock(&self.active);
        let a = g.as_mut()?;
        let (msg, samples) = a.queue.pop_front()?;
        a.delivered += samples;
        if matches!(msg, ServerMessage::NpcVoice { is_final: true, .. }) {
            if let Some(a) = g.take() {
                let why = a.truncated;
                a.finish(why);
            }
        }
        Some(msg)
    }
}

#[cfg(test)]
impl VoiceLane {
    pub fn fill_for_test(&self, n: u32) {
        self.begin(7, None);
        for i in 0..n {
            let m = ServerMessage::NpcVoice {
                zone_epoch: 0,
                npc_entity_id: LYRA_ENTITY_ID,
                utterance_id: 7,
                codec: "pcm16".into(),
                sample_rate: NPC_VOICE_SAMPLE_RATE,
                chunk_index: i,
                is_final: i + 1 == n,
                audio_b64: "AAA=".into(),
            };
            self.update(7, |a| a.queue.push_back((m, 1)));
        }
    }
}

impl Drop for VoiceLane {
    fn drop(&mut self) {
        self.clear("left");
    }
}

/// Scripted lines fetched at once outside the synthesis queue.
const MAX_SCRIPTED_IN_FLIGHT: usize = 4;

struct Limits {
    breaker: CircuitBreaker,
    admitted: usize,
    /// Admitted jobs still waiting for a slot.
    waiting: usize,
    /// Start time of each running synthesis.
    running: Vec<(u64, Instant)>,
    /// Moving average of the time to the first chunk.
    estimate: Option<Duration>,
    scripted: usize,
}

impl Limits {
    /// Whether a job due by `deadline` that must queue is expected to miss it.
    fn will_miss(&self, now: Instant, deadline: Instant, ahead: usize, slots: usize) -> bool {
        let Some(est) = self.estimate else {
            return false;
        };
        // Admitted jobs that have not started yet will take a slot now.
        let mut free: Vec<Instant> = self
            .running
            .iter()
            .map(|(_, start)| (*start + est).max(now))
            .collect();
        free.resize(slots.max(free.len()), now + est);
        free.sort();
        let start = free[ahead % free.len()] + est * (ahead / free.len()) as u32;
        start + est > deadline
    }

    fn observe(&mut self, took: Duration) {
        self.estimate = Some(match self.estimate {
            Some(e) => (e * 3 + took) / 4,
            None => took,
        });
    }
}

type Lanes = Vec<(mpsc::WeakSender<ServerMessage>, Arc<VoiceLane>)>;

struct Inner {
    backend: Arc<dyn TtsBackend>,
    codec: TtsCodec,
    budget: Duration,
    capacity: usize,
    max_running: usize,
    slots: Semaphore,
    limits: Mutex<Limits>,
    lanes: Mutex<Lanes>,
}

/// Handle to the async TTS service. Every method called from the zone is non-blocking.
#[derive(Clone)]
pub struct VoiceService {
    inner: Arc<Inner>,
}

/// Releases admission and settles the breaker exactly once.
struct Admission {
    inner: Arc<Inner>,
    ticket: Ticket,
    verdict: Option<bool>,
    id: u64,
    queued: bool,
    waiting: bool,
    /// Scripted line served outside the synthesis queue.
    scripted: bool,
}

impl Admission {
    fn stop_waiting(&mut self) {
        if std::mem::take(&mut self.waiting) {
            let mut l = lock(&self.inner.limits);
            l.waiting = l.waiting.saturating_sub(1);
        }
    }

    fn started(&mut self, now: Instant) {
        self.stop_waiting();
        if !self.scripted {
            lock(&self.inner.limits).running.push((self.id, now));
        }
    }
}

impl Drop for Admission {
    fn drop(&mut self) {
        let mut l = lock(&self.inner.limits);
        if self.scripted {
            l.scripted = l.scripted.saturating_sub(1);
            // A cached hit says nothing about synthesis health, unless it is
            // the probe that has to settle the breaker.
            if self.verdict == Some(true) && !self.ticket.probe {
                return;
            }
        } else {
            l.admitted = l.admitted.saturating_sub(1);
            l.running.retain(|(id, _)| *id != self.id);
            if self.waiting {
                l.waiting = l.waiting.saturating_sub(1);
            }
        }
        match self.verdict {
            Some(true) => l.breaker.success(self.ticket),
            Some(false) => l.breaker.failure(self.ticket, Instant::now()),
            None => l.breaker.abandon(self.ticket, Instant::now()),
        }
    }
}

impl VoiceService {
    pub fn new(cfg: &AiNpcConfig, backend: Arc<dyn TtsBackend>) -> Self {
        let cfg = cfg.normalized();
        Self {
            inner: Arc::new(Inner {
                backend,
                codec: cfg.tts_codec,
                budget: Duration::from_millis(cfg.tts_budget_ms),
                capacity: cfg.max_concurrent + cfg.max_queue,
                max_running: cfg.max_concurrent,
                slots: Semaphore::new(cfg.max_concurrent),
                limits: Mutex::new(Limits {
                    breaker: CircuitBreaker::new(
                        cfg.breaker_threshold,
                        Duration::from_millis(cfg.breaker_cooldown_ms),
                    ),
                    admitted: 0,
                    waiting: 0,
                    running: Vec::new(),
                    estimate: None,
                    scripted: 0,
                }),
                lanes: Mutex::new(Vec::new()),
            }),
        }
    }

    /// Creates the voice lane for the connection that owns `outbound`.
    pub fn register(&self, outbound: &mpsc::Sender<ServerMessage>) -> Arc<VoiceLane> {
        let lane = Arc::new(VoiceLane::default());
        let mut lanes = lock(&self.inner.lanes);
        lanes.retain(|(w, _)| w.strong_count() > 0);
        lanes.push((outbound.downgrade(), Arc::clone(&lane)));
        lane
    }

    /// Removes a connection's lane when the connection ends.
    pub fn unregister(&self, lane: &Arc<VoiceLane>) {
        lock(&self.inner.lanes).retain(|(_, l)| !Arc::ptr_eq(l, lane));
        lane.clear("left");
    }

    /// Like [`Self::register`], returning a guard that unregisters on drop.
    pub fn attach(&self, outbound: &mpsc::Sender<ServerMessage>) -> LaneGuard {
        LaneGuard {
            lane: self.register(outbound),
            service: self.clone(),
        }
    }

    fn lane_for(&self, outbound: &mpsc::Sender<ServerMessage>) -> Option<Arc<VoiceLane>> {
        lock(&self.inner.lanes)
            .iter()
            .find(|(w, _)| w.upgrade().is_some_and(|s| s.same_channel(outbound)))
            .map(|(_, l)| Arc::clone(l))
    }

    fn admit(
        &self,
        id: u64,
        now: Instant,
        deadline: Instant,
        scripted: bool,
    ) -> Result<Admission, &'static str> {
        let mut l = lock(&self.inner.limits);
        if !l.breaker.allows(now) {
            return Err("circuit_open");
        }
        let make = |ticket, queued, scripted| Admission {
            inner: Arc::clone(&self.inner),
            ticket,
            verdict: None,
            id,
            queued,
            waiting: queued,
            scripted,
        };
        if scripted {
            if l.scripted >= MAX_SCRIPTED_IN_FLIGHT {
                return Err("queue_overflow");
            }
            let ticket = l.breaker.admit(now).ok_or("circuit_open")?;
            l.scripted += 1;
            return Ok(make(ticket, false, true));
        }
        if l.admitted >= self.inner.capacity {
            return Err("queue_overflow");
        }
        let queued = l.admitted >= self.inner.max_running;
        if queued && l.will_miss(now, deadline, l.waiting, self.inner.max_running) {
            return Err("queue_timeout");
        }
        let ticket = l.breaker.admit(now).ok_or("circuit_open")?;
        l.admitted += 1;
        if queued {
            l.waiting += 1;
        }
        Ok(make(ticket, queued, false))
    }

    /// Starts synthesizing `text`, which was sent at `sent`. Returns the lane
    /// the audio will arrive on, or `None` if no audio will be produced.
    pub fn speak(
        &self,
        outbound: &mpsc::Sender<ServerMessage>,
        zone_epoch: u64,
        id: u64,
        text: String,
        sent: Instant,
        log: Option<PendingLog>,
    ) -> Option<Arc<VoiceLane>> {
        self.start(outbound, zone_epoch, id, text, sent, log, false)
    }

    /// Like [`Self::speak`] for a scripted line. The sidecar pre-renders these,
    /// so the request bypasses the synthesis slots and queue.
    pub fn speak_scripted(
        &self,
        outbound: &mpsc::Sender<ServerMessage>,
        zone_epoch: u64,
        id: u64,
        text: String,
        sent: Instant,
        log: Option<PendingLog>,
    ) -> Option<Arc<VoiceLane>> {
        self.start(outbound, zone_epoch, id, text, sent, log, true)
    }

    #[allow(clippy::too_many_arguments)]
    fn start(
        &self,
        outbound: &mpsc::Sender<ServerMessage>,
        zone_epoch: u64,
        id: u64,
        text: String,
        sent: Instant,
        log: Option<PendingLog>,
        scripted: bool,
    ) -> Option<Arc<VoiceLane>> {
        let deadline = sent + self.inner.budget;
        let admitted = self
            .lane_for(outbound)
            .ok_or("not_delivered")
            .and_then(|lane| Ok((lane, self.admit(id, Instant::now(), deadline, scripted)?)));
        let (lane, admission) = match admitted {
            Ok(v) => v,
            Err(reason) => {
                if let Some(log) = log {
                    log.finish(TtsOutcome {
                        utterance_id: Some(id),
                        dropped: Some(reason),
                        ..TtsOutcome::default()
                    });
                }
                return None;
            }
        };
        let cancel = lane.begin(id, log);
        let job = Job {
            inner: Arc::clone(&self.inner),
            lane: Arc::clone(&lane),
            zone_epoch,
            id,
            sent,
        };
        tokio::spawn(async move {
            tokio::select! {
                biased;
                _ = cancel.notified() => {}
                _ = job.run(text, admission) => {}
            }
        });
        Some(lane)
    }
}

/// Keeps a connection's lane registered for as long as it lives.
pub struct LaneGuard {
    pub lane: Arc<VoiceLane>,
    service: VoiceService,
}

impl Drop for LaneGuard {
    fn drop(&mut self) {
        self.service.unregister(&self.lane);
    }
}

struct Job {
    inner: Arc<Inner>,
    lane: Arc<VoiceLane>,
    zone_epoch: u64,
    id: u64,
    sent: Instant,
}

impl Job {
    fn fail(&self, mut adm: Admission, reason: &'static str, verdict: Option<bool>) {
        adm.verdict = verdict;
        drop(adm);
        let t = self.sent.elapsed().as_millis() as u64;
        self.lane.update(self.id, |a| a.outcome.synth_ms = Some(t));
        if matches!(reason, "error" | "host_unavailable") {
            self.lane.truncate(self.id, reason);
        } else {
            // Budget misses and stalls end without a final chunk.
            self.lane.stop(self.id, reason);
        }
    }

    async fn run(&self, text: String, mut adm: Admission) {
        let mut deadline = self.sent + self.inner.budget;
        let stall = Duration::from_secs_f64(NPC_VOICE_STALL_SECS);

        let estimate = || lock(&self.inner.limits).estimate.unwrap_or_default();
        let _slot = if adm.scripted {
            None
        } else {
            let slot = match self.inner.slots.try_acquire() {
                Ok(p) => p,
                Err(_) => {
                    adm.queued = true;
                    let latest = deadline.checked_sub(estimate()).unwrap_or(deadline);
                    match tokio::time::timeout_at(latest.into(), self.inner.slots.acquire()).await {
                        Ok(Ok(p)) => p,
                        _ => return self.fail(adm, "queue_timeout", None),
                    }
                }
            };
            // The estimate may have grown while waiting.
            if adm.queued && Instant::now() + estimate() > deadline {
                drop(slot);
                return self.fail(adm, "queue_timeout", None);
            }
            Some(slot)
        };
        if !lock(&self.inner.limits).breaker.is_current(adm.ticket) {
            return self.fail(adm, "circuit_open", None);
        }
        let started = Instant::now();
        adm.started(started);

        let (tx, mut rx) = mpsc::channel::<TtsChunk>(4);
        let fut = self.inner.backend.synthesize(text, tx);
        tokio::pin!(fut);
        let mut ended: Option<Result<(), TtsError>> = None;
        let (mut index, mut total) = (0u32, 0u32);

        loop {
            let late = if index == 0 {
                "budget_exceeded"
            } else {
                "stalled"
            };
            let chunk = tokio::select! {
                biased;
                _ = tokio::time::sleep_until(deadline.into()) => {
                    // A miss after waiting in the queue is a budget miss and
                    // does not count. A job that started at once and got
                    // nothing in the whole budget, or a stall, is a timeout.
                    let verdict = (index > 0 || !adm.queued).then_some(false);
                    return self.fail(adm, late, verdict);
                }
                c = rx.recv() => c,
                r = &mut fut, if ended.is_none() => {
                    ended = Some(r);
                    rx.try_recv().ok()
                }
            };
            let Some(mut chunk) = chunk else {
                let reason = match ended {
                    Some(Err(TtsError::Unavailable(e))) => {
                        debug!("TTS sidecar unavailable: {e}");
                        "host_unavailable"
                    }
                    Some(Err(TtsError::Failed(e))) => {
                        debug!("TTS sidecar failed: {e}");
                        "error"
                    }
                    _ => "error",
                };
                return self.fail(adm, reason, Some(false));
            };
            let ready = Instant::now();
            if index >= MAX_UTTERANCE_CHUNKS {
                return self.fail(adm, "error", Some(false));
            }
            let samples = match validate_and_cap(
                self.inner.codec,
                &mut chunk.audio,
                MAX_UTTERANCE_SAMPLES - total,
            ) {
                Ok(n) => n,
                Err(e) => {
                    debug!("TTS chunk rejected: {e:?}");
                    return self.fail(adm, "error", Some(false));
                }
            };
            total += samples;
            if index == 0 && !adm.scripted {
                lock(&self.inner.limits).observe(ready.saturating_duration_since(started));
            }
            let is_final = chunk.is_final || total >= MAX_UTTERANCE_SAMPLES;
            let msg = ServerMessage::NpcVoice {
                zone_epoch: self.zone_epoch,
                npc_entity_id: LYRA_ENTITY_ID,
                utterance_id: self.id,
                codec: self.inner.codec.as_str().to_string(),
                sample_rate: NPC_VOICE_SAMPLE_RATE,
                chunk_index: index,
                is_final,
                audio_b64: base64::engine::general_purpose::STANDARD.encode(&chunk.audio),
            };
            let t = ready.saturating_duration_since(self.sent).as_millis() as u64;
            let live = self.lane.update(self.id, |a| {
                if index == 0 {
                    a.outcome.first_chunk_ms = Some(t);
                }
                if is_final {
                    a.outcome.synth_ms = Some(t);
                }
                a.queue.push_back((msg, samples));
            });
            if !live {
                return;
            }
            if is_final {
                adm.verdict = Some(true);
                return;
            }
            index += 1;
            deadline = ready + stall;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::ai_npc::tts::opus_records;
    use crate::persistence::BoxFuture;
    use std::sync::atomic::AtomicUsize;

    /// Steps of (delay ms, audio, final); no audio means fail.
    type Step = (u64, Option<Vec<u8>>, bool);
    #[derive(Default)]
    struct Fake {
        steps: Mutex<Vec<Step>>,
        calls: AtomicUsize,
        active: Arc<AtomicUsize>,
    }
    struct Guard(Arc<AtomicUsize>);
    impl Drop for Guard {
        fn drop(&mut self) {
            self.0.fetch_sub(1, Ordering::SeqCst);
        }
    }
    impl TtsBackend for Fake {
        fn synthesize(
            &self,
            _text: String,
            out: mpsc::Sender<TtsChunk>,
        ) -> BoxFuture<'_, Result<(), TtsError>> {
            self.calls.fetch_add(1, Ordering::SeqCst);
            let steps = self.steps.lock().unwrap().clone();
            self.active.fetch_add(1, Ordering::SeqCst);
            let g = Guard(Arc::clone(&self.active));
            Box::pin(async move {
                let _g = g;
                for (d, audio, is_final) in steps {
                    tokio::time::sleep(Duration::from_millis(d)).await;
                    let audio = audio.ok_or_else(|| TtsError::Failed("boom".into()))?;
                    let _ = out.send(TtsChunk { audio, is_final }).await;
                }
                Ok(())
            })
        }
    }

    fn setup(codec: TtsCodec, budget: u64) -> (VoiceService, Arc<Fake>) {
        let fake = Arc::new(Fake::default());
        let cfg = AiNpcConfig {
            tts_codec: codec,
            tts_budget_ms: budget,
            ..AiNpcConfig::default()
        };
        (VoiceService::new(&cfg, fake.clone()), fake)
    }
    fn conn(s: &VoiceService) -> (mpsc::Sender<ServerMessage>, mpsc::Receiver<ServerMessage>) {
        let (tx, rx) = mpsc::channel(1);
        s.register(&tx);
        (tx, rx)
    }
    async fn settle(fake: &Fake) {
        for _ in 0..300 {
            tokio::time::sleep(Duration::from_millis(10)).await;
            if fake.calls.load(Ordering::SeqCst) > 0 && fake.active.load(Ordering::SeqCst) == 0 {
                tokio::time::sleep(Duration::from_millis(10)).await;
                return;
            }
        }
        panic!("synthesis did not end");
    }
    fn drain(l: &VoiceLane) -> Vec<(u32, bool, Vec<u8>)> {
        std::iter::from_fn(|| l.pop())
            .map(|m| match m {
                ServerMessage::NpcVoice {
                    chunk_index,
                    is_final,
                    audio_b64,
                    ..
                } => (
                    chunk_index,
                    is_final,
                    base64::engine::general_purpose::STANDARD
                        .decode(audio_b64)
                        .unwrap(),
                ),
                other => panic!("{other:?}"),
            })
            .collect()
    }

    #[test]
    fn ids_are_unique_and_nonzero() {
        let (a, b) = (next_utterance_id(), next_utterance_id());
        assert!(a != 0 && b > a);
    }

    #[tokio::test]
    async fn opus_is_forwarded_verbatim_and_capped() {
        let (s, fake) = setup(TtsCodec::Opus, 3000);
        let (tx, _rx) = conn(&s);
        let c = opus_records(60, 60); // 1.2 s
        *fake.steps.lock().unwrap() = vec![(0, Some(c.clone()), false); 25];
        let lane = s
            .speak(&tx, 0, 1, "hi".into(), Instant::now(), None)
            .unwrap();
        settle(&fake).await;
        let got = drain(&lane);
        assert_eq!(got.len(), 17);
        for (i, (idx, fin, bytes)) in got.iter().enumerate() {
            assert_eq!(*idx as usize, i);
            assert_eq!(*fin, i == 16);
            let want = if i == 16 { &c[..40 * 62] } else { &c[..] };
            assert_eq!(bytes, want);
        }
        assert_eq!(lane.current(), None);
    }

    #[tokio::test]
    async fn mid_stream_error_keeps_queue_and_breaker_opens() {
        let (s, fake) = setup(TtsCodec::Pcm16, 3000);
        let (tx, _rx) = conn(&s);
        let ok = (0, Some(vec![0; 960]), false);
        // A sidecar error, an oversized chunk and a malformed chunk.
        for (i, bad) in [None, Some(vec![0; 8194]), Some(vec![0; 3])]
            .into_iter()
            .enumerate()
        {
            *fake.steps.lock().unwrap() = vec![ok.clone(), ok.clone(), (0, bad, false)];
            let lane = s
                .speak(&tx, 0, i as u64 + 1, "hi".into(), Instant::now(), None)
                .unwrap();
            settle(&fake).await;
            let got = drain(&lane);
            assert_eq!(got.len(), 2);
            assert_eq!((got[0].0, got[0].1), (0, false));
            assert_eq!((got[1].0, got[1].1), (1, true));
            assert_eq!(lane.current(), None);
        }
        assert!(s
            .speak(&tx, 0, 4, "hi".into(), Instant::now(), None)
            .is_none());
        assert_eq!(fake.calls.load(Ordering::SeqCst), 3);
    }

    #[tokio::test]
    async fn concurrency_queue_and_cancel() {
        let (s, fake) = setup(TtsCodec::Pcm16, 5000);
        *fake.steps.lock().unwrap() = vec![(60_000, Some(vec![0; 960]), true)];
        let conns: Vec<_> = (0..7).map(|_| conn(&s)).collect();
        let lanes: Vec<_> = conns
            .iter()
            .enumerate()
            .map(|(i, (tx, _))| s.speak(tx, 0, i as u64 + 1, "hi".into(), Instant::now(), None))
            .collect();
        assert!(lanes[..6].iter().all(Option::is_some));
        assert!(lanes[6].is_none());
        tokio::time::sleep(Duration::from_millis(50)).await;
        assert_eq!(fake.active.load(Ordering::SeqCst), 2);
        for l in lanes.iter().flatten() {
            l.clear("left");
        }
        settle(&fake).await;
        assert_eq!(lock(&s.inner.limits).admitted, 0);
    }

    #[tokio::test]
    async fn truncated_queue_still_drops_and_stall_has_no_final() {
        let (s, fake) = setup(TtsCodec::Pcm16, 3000);
        let (tx, _rx) = conn(&s);
        let ok = (0, Some(vec![0; 960]), false);
        *fake.steps.lock().unwrap() = vec![ok.clone(), (0, None, false)];
        let lane = s
            .speak(&tx, 0, 1, "hi".into(), Instant::now(), None)
            .unwrap();
        settle(&fake).await;
        assert_eq!(lane.current(), Some(1));
        lane.clear("out_of_range");
        assert!(lane.pop().is_none());

        *fake.steps.lock().unwrap() = vec![ok.clone(), (5000, Some(vec![0; 960]), true)];
        let lane = s
            .speak(&tx, 0, 2, "hi".into(), Instant::now(), None)
            .unwrap();
        settle(&fake).await;
        assert_eq!(lane.current(), None);
        assert!(lane.pop().is_none());
    }

    #[tokio::test]
    async fn lane_removed_when_connection_ends() {
        let (s, fake) = setup(TtsCodec::Pcm16, 3000);
        *fake.steps.lock().unwrap() = vec![(0, Some(vec![0; 960]), true)];
        let (tx1, _rx1) = mpsc::channel(1);
        let (tx2, _rx2) = mpsc::channel(1);
        let g1 = s.attach(&tx1);
        let g2 = s.attach(&tx2);
        let lane = s
            .speak(&tx1, 0, 1, "hi".into(), Instant::now(), None)
            .unwrap();
        settle(&fake).await;
        assert_eq!(lane.current(), Some(1));
        // Removed immediately, even while a sender is still alive.
        drop(g1);
        assert_eq!(lock(&s.inner.lanes).len(), 1);
        assert_eq!(lane.current(), None);
        assert!(s.lane_for(&tx1).is_none());
        assert!(s.lane_for(&tx2).is_some());
        drop(g2);
        assert!(lock(&s.inner.lanes).is_empty());
    }

    fn breaker_closed(s: &VoiceService) -> bool {
        lock(&s.inner.limits).breaker.allows(Instant::now())
    }

    async fn idle(s: &VoiceService) {
        for _ in 0..500 {
            tokio::time::sleep(Duration::from_millis(10)).await;
            let l = lock(&s.inner.limits);
            if l.admitted == 0 && l.scripted == 0 {
                assert!(l.waiting == 0 && l.running.is_empty());
                return;
            }
        }
        panic!("voice jobs did not end");
    }

    #[tokio::test]
    async fn burst_of_four_voices_second_and_keeps_breaker_closed() {
        // Scaled from the 1.74 s synthesis in a 3 s budget.
        let (s, fake) = setup(TtsCodec::Pcm16, 900);
        *fake.steps.lock().unwrap() = vec![(520, Some(vec![0; 960]), true)];
        let conns: Vec<_> = (0..4).map(|_| conn(&s)).collect();
        let burst = |base: u64| -> Vec<Option<Arc<VoiceLane>>> {
            conns
                .iter()
                .enumerate()
                .map(|(i, (tx, _))| {
                    s.speak(tx, 0, base + i as u64, "hi".into(), Instant::now(), None)
                })
                .collect()
        };
        // No estimate yet: the queued pair misses after waiting.
        let lanes = burst(1);
        idle(&s).await;
        for l in &lanes[..2] {
            assert_eq!(drain(l.as_ref().unwrap()).len(), 1);
        }
        for l in &lanes[2..] {
            assert!(drain(l.as_ref().unwrap()).is_empty());
        }
        assert!(breaker_closed(&s));
        // With an estimate the queued pair fails fast.
        for round in 1..3 {
            let lanes = burst(10 * round);
            assert!(lanes[2].is_none() && lanes[3].is_none());
            idle(&s).await;
            assert_eq!(drain(lanes[1].as_ref().unwrap()).len(), 1);
        }
        assert!(breaker_closed(&s));
        assert_eq!(fake.calls.load(Ordering::SeqCst), 6);
    }

    #[tokio::test]
    async fn queued_job_that_misses_does_not_charge_breaker() {
        let (s, fake) = setup(TtsCodec::Pcm16, 700);
        let conns: Vec<_> = (0..5).map(|_| conn(&s)).collect();
        *fake.steps.lock().unwrap() = vec![(450, Some(vec![0; 960]), true)];
        // An optimistic estimate lets the queued jobs start late.
        lock(&s.inner.limits).estimate = Some(Duration::from_millis(1));
        let lanes: Vec<_> = conns
            .iter()
            .enumerate()
            .map(|(i, (tx, _))| {
                s.speak(tx, 0, i as u64 + 1, "hi".into(), Instant::now(), None)
                    .unwrap()
            })
            .collect();
        idle(&s).await;
        assert_eq!(fake.calls.load(Ordering::SeqCst), 4);
        assert!(drain(&lanes[2]).is_empty());
        assert!(breaker_closed(&s));
    }

    #[tokio::test]
    async fn real_timeouts_still_open_breaker() {
        let (s, fake) = setup(TtsCodec::Pcm16, 50);
        let (tx, _rx) = conn(&s);
        *fake.steps.lock().unwrap() = vec![(5000, Some(vec![0; 960]), true)];
        for id in 1..=3 {
            s.speak(&tx, 0, id, "hi".into(), Instant::now(), None)
                .unwrap();
            idle(&s).await;
        }
        assert!(!breaker_closed(&s));
    }

    #[tokio::test]
    async fn scripted_lines_bypass_the_synthesis_queue() {
        let (s, fake) = setup(TtsCodec::Pcm16, 5000);
        *fake.steps.lock().unwrap() = vec![(60_000, Some(vec![0; 960]), true)];
        let conns: Vec<_> = (0..7).map(|_| conn(&s)).collect();
        let busy: Vec<_> = conns[..6]
            .iter()
            .enumerate()
            .map(|(i, (tx, _))| {
                s.speak(tx, 0, i as u64 + 1, "hi".into(), Instant::now(), None)
                    .unwrap()
            })
            .collect();
        tokio::time::sleep(Duration::from_millis(50)).await;
        *fake.steps.lock().unwrap() = vec![(0, Some(vec![0; 960]), true)];
        let lane = s
            .speak_scripted(&conns[6].0, 0, 100, "line".into(), Instant::now(), None)
            .unwrap();
        tokio::time::sleep(Duration::from_millis(100)).await;
        assert_eq!(drain(&lane).len(), 1);
        assert_eq!(lock(&s.inner.limits).estimate, None);
        for l in busy {
            l.clear("left");
        }
        idle(&s).await;
    }

    #[tokio::test]
    async fn budget_counts_from_text_send_time() {
        let (s, fake) = setup(TtsCodec::Pcm16, 300);
        let (tx, _rx) = conn(&s);
        *fake.steps.lock().unwrap() = vec![(0, Some(vec![0; 960]), true)];
        let sent = Instant::now() - Duration::from_millis(400);
        let lane = s.speak(&tx, 0, 1, "hi".into(), sent, None).unwrap();
        tokio::time::sleep(Duration::from_millis(50)).await;
        assert_eq!(lane.current(), None);
    }
}
