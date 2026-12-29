//! Playtest log (ADR-0021 §13): JSON lines in one file per UTC day, written
//! on a dedicated thread and pruned after the retention period.

use chrono::{DateTime, NaiveDate, SecondsFormat, Utc};
use serde::Serialize;
use std::fs::{self, OpenOptions};
use std::io::{BufRead, BufReader, Write};
use std::path::{Path, PathBuf};
use std::sync::mpsc::{sync_channel, Receiver, RecvTimeoutError, SyncSender};
use std::time::{Duration, Instant};
use tracing::warn;

const PREFIX: &str = "ai-npc-";
const SUFFIX: &str = ".jsonl";
const PRUNE_EVERY: Duration = Duration::from_secs(3600);

#[derive(Debug, Clone, Serialize)]
pub struct LogEntry {
    pub ts: String,
    pub ts_unix: i64,
    pub request_id: u64,
    pub account_id: i64,
    pub character_id: i64,
    pub npc_entity_id: u64,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub question: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub reply: Option<String>,
    pub first_token_ms: Option<u64>,
    pub total_ms: u64,
    pub fell_back: bool,
    pub fallback_reason: Option<&'static str>,
    /// `disabled`, `sent` or `dropped`.
    pub tts_result: &'static str,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub utterance_id: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub tts_reason: Option<&'static str>,
    /// Time from sending the text until the first audio chunk was ready.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub tts_first_chunk_ms: Option<u64>,
    /// Time from sending the text until synthesis ended.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub tts_ms: Option<u64>,
    /// Audio delivered to the client, in milliseconds.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub tts_audio_ms: Option<u64>,
}

/// TTS outcome recorded on a deferred log entry.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct TtsOutcome {
    pub utterance_id: Option<u64>,
    /// `None` means the whole utterance was sent.
    pub dropped: Option<&'static str>,
    pub first_chunk_ms: Option<u64>,
    pub synth_ms: Option<u64>,
    pub audio_ms: Option<u64>,
}

struct PendingInner(std::sync::Mutex<Option<(PlaytestLog, LogEntry)>>);

impl PendingInner {
    fn finish(&self, o: TtsOutcome) {
        let taken = self.0.lock().unwrap_or_else(|e| e.into_inner()).take();
        if let Some((log, mut e)) = taken {
            e.tts_result = if o.dropped.is_some() {
                "dropped"
            } else {
                "sent"
            };
            e.utterance_id = o.utterance_id;
            e.tts_reason = o.dropped;
            e.tts_first_chunk_ms = o.first_chunk_ms;
            e.tts_ms = o.synth_ms;
            e.tts_audio_ms = o.audio_ms;
            log.write(e);
        }
    }
}

impl Drop for PendingInner {
    fn drop(&mut self) {
        self.finish(TtsOutcome {
            dropped: Some("not_delivered"),
            ..TtsOutcome::default()
        });
    }
}

/// A log entry held back until its TTS outcome is known. Written exactly once;
/// if every holder goes away first it is written as `not_delivered`.
#[derive(Clone)]
pub struct PendingLog(std::sync::Arc<PendingInner>);

impl PendingLog {
    pub fn new(log: PlaytestLog, entry: LogEntry) -> Self {
        Self(std::sync::Arc::new(PendingInner(std::sync::Mutex::new(
            Some((log, entry)),
        ))))
    }
    pub fn finish(&self, outcome: TtsOutcome) {
        self.0.finish(outcome);
    }
}

impl std::fmt::Debug for PendingLog {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("PendingLog")
    }
}
impl PartialEq for PendingLog {
    fn eq(&self, other: &Self) -> bool {
        std::sync::Arc::ptr_eq(&self.0, &other.0)
    }
}
impl Eq for PendingLog {}

impl LogEntry {
    pub fn stamp(&mut self, now: DateTime<Utc>) {
        self.ts = now.to_rfc3339_opts(SecondsFormat::Millis, true);
        self.ts_unix = now.timestamp();
    }
}

#[derive(Clone, Default)]
pub struct PlaytestLog {
    tx: Option<SyncSender<LogEntry>>,
    pub include_text: bool,
}

impl PlaytestLog {
    /// Starts the writer thread. With `write == false` it only prunes old
    /// files, at startup and then hourly.
    pub fn start(dir: PathBuf, retention_days: u32, include_text: bool, write: bool) -> Self {
        if !write {
            if dir.is_dir() {
                let spawned = std::thread::Builder::new()
                    .name("ai-npc-prune".into())
                    .spawn(move || prune_forever(&dir, retention_days, PRUNE_EVERY, None));
                if let Err(e) = spawned {
                    warn!("failed to start AI NPC prune thread: {e}");
                }
            }
            return Self::default();
        }
        let (tx, rx) = sync_channel(1024);
        match std::thread::Builder::new()
            .name("ai-npc-log".into())
            .spawn(move || run(dir, retention_days, rx))
        {
            Ok(_) => Self {
                tx: Some(tx),
                include_text,
            },
            Err(e) => {
                warn!("failed to start AI NPC log thread: {e}");
                Self::default()
            }
        }
    }

    pub fn is_active(&self) -> bool {
        self.tx.is_some()
    }

    /// Never blocks; drops the entry if the writer is backed up.
    pub fn write(&self, mut entry: LogEntry) {
        if let Some(tx) = &self.tx {
            if !self.include_text {
                entry.question = None;
                entry.reply = None;
            }
            let _ = tx.try_send(entry);
        }
    }
}

fn file_for(dir: &Path, day: NaiveDate) -> PathBuf {
    dir.join(format!("{PREFIX}{}{SUFFIX}", day.format("%Y-%m-%d")))
}

fn run(dir: PathBuf, retention_days: u32, rx: Receiver<LogEntry>) {
    if let Err(e) = fs::create_dir_all(&dir) {
        warn!("cannot create AI NPC log dir: {e}");
    }
    prune(&dir, retention_days, Utc::now());
    let mut last_prune = Instant::now();
    let mut warned = false;
    loop {
        match rx.recv_timeout(PRUNE_EVERY) {
            Ok(entry) => {
                let day = DateTime::from_timestamp(entry.ts_unix, 0)
                    .unwrap_or_else(Utc::now)
                    .date_naive();
                let res = (|| -> std::io::Result<()> {
                    let mut line = serde_json::to_string(&entry)?;
                    line.push('\n');
                    let mut opts = OpenOptions::new();
                    opts.create(true).append(true);
                    #[cfg(unix)]
                    {
                        use std::os::unix::fs::OpenOptionsExt;
                        opts.mode(0o600);
                    }
                    opts.open(file_for(&dir, day))?.write_all(line.as_bytes())
                })();
                if let Err(e) = res {
                    if !warned {
                        warn!("cannot write AI NPC log: {e}");
                        warned = true;
                    }
                }
            }
            Err(RecvTimeoutError::Timeout) => {}
            Err(RecvTimeoutError::Disconnected) => return,
        }
        if last_prune.elapsed() >= PRUNE_EVERY {
            prune(&dir, retention_days, Utc::now());
            last_prune = Instant::now();
        }
    }
}

/// Prunes now and then every `every`. `rounds` bounds the loop in tests.
fn prune_forever(dir: &Path, retention_days: u32, every: Duration, rounds: Option<usize>) {
    let mut done = 0;
    loop {
        prune(dir, retention_days, Utc::now());
        done += 1;
        if rounds.is_some_and(|r| done >= r) {
            return;
        }
        std::thread::sleep(every);
    }
}

/// Deletes log entries older than `retention_days`. Other files are untouched.
pub fn prune(dir: &Path, retention_days: u32, now: DateTime<Utc>) {
    let cutoff = now - chrono::Duration::days(i64::from(retention_days));
    let Ok(entries) = fs::read_dir(dir) else {
        return;
    };
    for e in entries.flatten() {
        let name = e.file_name().to_string_lossy().into_owned();
        let Some(day) = name
            .strip_prefix(PREFIX)
            .and_then(|n| n.strip_suffix(SUFFIX))
            .and_then(|d| NaiveDate::parse_from_str(d, "%Y-%m-%d").ok())
        else {
            continue;
        };
        let path = e.path();
        let res = if day < cutoff.date_naive() {
            fs::remove_file(&path)
        } else if day == cutoff.date_naive() {
            trim_file(&path, cutoff.timestamp())
        } else {
            Ok(())
        };
        if let Err(err) = res {
            warn!("cannot prune AI NPC log: {err}");
        }
    }
}

fn trim_file(path: &Path, cutoff: i64) -> std::io::Result<()> {
    let mut kept = String::new();
    for line in BufReader::new(fs::File::open(path)?).lines() {
        let line = line?;
        let ts = serde_json::from_str::<serde_json::Value>(&line)
            .ok()
            .and_then(|v| v["ts_unix"].as_i64());
        if ts.is_some_and(|t| t >= cutoff) {
            kept.push_str(&line);
            kept.push('\n');
        }
    }
    if kept.is_empty() {
        fs::remove_file(path)
    } else {
        fs::write(path, kept)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn entry(now: DateTime<Utc>) -> LogEntry {
        let mut e = LogEntry {
            ts: String::new(),
            ts_unix: 0,
            request_id: 1,
            account_id: 2,
            character_id: 3,
            npc_entity_id: 1_000_100,
            question: Some("q".into()),
            reply: Some("r".into()),
            first_token_ms: Some(10),
            total_ms: 20,
            fell_back: false,
            fallback_reason: None,
            tts_result: "disabled",
            utterance_id: None,
            tts_reason: None,
            tts_first_chunk_ms: None,
            tts_ms: None,
            tts_audio_ms: None,
        };
        e.stamp(now);
        e
    }

    fn tmp(name: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("av_ai_log_{name}_{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        d
    }

    #[test]
    fn prunes_entries_older_than_seven_days() {
        let d = tmp("prune");
        let now: DateTime<Utc> = "2026-12-29T12:00:00Z".parse().unwrap();
        let put = |t: DateTime<Utc>| {
            let mut f = OpenOptions::new()
                .create(true)
                .append(true)
                .open(file_for(&d, t.date_naive()))
                .unwrap();
            writeln!(f, "{}", serde_json::to_string(&entry(t)).unwrap()).unwrap();
        };
        let old = now - chrono::Duration::days(9);
        let edge_old = now - chrono::Duration::days(7) - chrono::Duration::hours(1);
        let edge_new = now - chrono::Duration::days(7) + chrono::Duration::hours(1);
        for t in [old, edge_old, edge_new, now] {
            put(t);
        }
        fs::write(d.join("other.txt"), "keep").unwrap();
        prune(&d, 7, now);
        assert!(!file_for(&d, old.date_naive()).exists());
        let edge = fs::read_to_string(file_for(&d, edge_new.date_naive())).unwrap();
        assert_eq!(edge.lines().count(), 1);
        assert!(edge.contains(&edge_new.timestamp().to_string()));
        assert!(file_for(&d, now.date_naive()).exists());
        assert!(d.join("other.txt").exists());
        fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn pruning_repeats_when_logging_is_off() {
        let d = tmp("repeat");
        let old = Utc::now() - chrono::Duration::days(9);
        let path = file_for(&d, old.date_naive());
        let line = serde_json::to_string(&entry(old)).unwrap();
        let dir = d.clone();
        let t =
            std::thread::spawn(move || prune_forever(&dir, 7, Duration::from_millis(300), Some(2)));
        // Appears after the first round, so only a later round can remove it.
        std::thread::sleep(Duration::from_millis(100));
        fs::write(&path, line).unwrap();
        t.join().unwrap();
        assert!(!path.exists());

        let log = PlaytestLog::start(d.clone(), 7, true, false);
        assert!(!log.is_active());
        fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn omits_text_when_disabled() {
        let d = tmp("notext");
        let log = PlaytestLog::start(d.clone(), 7, false, true);
        let now = Utc::now();
        log.write(entry(now));
        let path = file_for(&d, now.date_naive());
        let mut body = String::new();
        for _ in 0..200 {
            body = fs::read_to_string(&path).unwrap_or_default();
            if body.ends_with('\n') {
                break;
            }
            std::thread::sleep(Duration::from_millis(10));
        }
        let v: serde_json::Value = serde_json::from_str(&body).unwrap();
        assert!(v.get("question").is_none() && v.get("reply").is_none());
        assert_eq!(v["character_id"], 3);
        drop(log);
        fs::remove_dir_all(&d).unwrap();
    }
}
