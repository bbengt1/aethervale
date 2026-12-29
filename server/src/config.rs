//! Server configuration loaded from CLI flags and environment variables.

use crate::protocol::{
    DEFAULT_AUTH_RATE_LIMIT, DEFAULT_BIND_ADDR, DEFAULT_DAY_LENGTH_SECS, DEFAULT_DB_PATH,
    DEFAULT_HANDSHAKE_TIMEOUT_MS, DEFAULT_IDLE_TIMEOUT_MS, DEFAULT_MAX_PLAYERS,
    DEFAULT_RESPAWN_SCALE, DEFAULT_START_TIME_HOURS, MIN_DAY_LENGTH_SECS, MIN_RESPAWN_SCALE,
    REALTIME_DAY_LENGTH_SECS,
};
use chrono::Timelike;
use clap::builder::BoolishValueParser;
use clap::{Args, Parser, ValueEnum};
use std::time::Duration;

/// Argon2id cost profile (ADR-0005).
#[derive(Debug, Clone, Copy, PartialEq, Eq, ValueEnum)]
pub enum Argon2Profile {
    /// OWASP production Argon2id parameters (19 MiB, t=2, p=1).
    Prod,
    /// Low-cost Argon2id parameters for automated CI / E2E suites.
    Fast,
}

/// Authoritative world day/night clock mode (ADR-0015).
#[derive(Debug, Clone, Copy, PartialEq, Eq, ValueEnum)]
pub enum WorldClockMode {
    /// 1:1 24-hour wall clock synced to the server's local timezone (`TZ`).
    Realtime,
    /// Accelerated or fixed-start synthetic day/night cycle (`day_length_secs` / `start_time_hours`).
    Synthetic,
}

/// Resolved world clock configuration passed into `ZoneManager`.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum WorldClockConfig {
    /// Follow the server's live local wall clock (`86,400 s` per 24-hour day).
    Realtime,
    /// Synthetic clock starting at `start_time_hours` and looping every `day_length_secs`.
    Synthetic {
        day_length_secs: f32,
        start_time_hours: f32,
    },
}

impl WorldClockConfig {
    pub fn day_length_secs(&self) -> f32 {
        match *self {
            Self::Realtime => REALTIME_DAY_LENGTH_SECS,
            Self::Synthetic {
                day_length_secs, ..
            } => day_length_secs,
        }
    }

    pub fn initial_time_hours(&self) -> f32 {
        match *self {
            Self::Realtime => current_local_time_hours(),
            Self::Synthetic {
                start_time_hours, ..
            } => start_time_hours.rem_euclid(24.0),
        }
    }

    pub fn mode_name(&self) -> &'static str {
        match self {
            Self::Realtime => "realtime",
            Self::Synthetic { .. } => "synthetic",
        }
    }
}

/// Returns the server's current local wall-clock time of day in hours `[0.0, 24.0)`,
/// honoring the process `TZ` environment variable.
pub fn current_local_time_hours() -> f32 {
    let now = chrono::Local::now();
    let secs = now.num_seconds_from_midnight() as f64 + (now.nanosecond() as f64) * 1e-9;
    ((secs / 3600.0) as f32).rem_euclid(24.0)
}

/// CLI and environment configuration for `aethervale-server`.
#[derive(Debug, Clone, Parser)]
#[command(
    name = "aethervale-server",
    version,
    about = "Aethervale authoritative Linux game server"
)]
pub struct ServerConfig {
    /// TCP listen address (host:port).
    #[arg(long, env = "AETHERVALE_BIND", default_value = DEFAULT_BIND_ADDR)]
    pub bind: String,

    /// Maximum concurrent players allowed in the starter zone.
    #[arg(long, env = "AETHERVALE_MAX_PLAYERS", default_value_t = DEFAULT_MAX_PLAYERS)]
    pub max_players: usize,

    /// Idle timeout in milliseconds before disconnecting an inactive client.
    #[arg(
        long,
        env = "AETHERVALE_IDLE_TIMEOUT_MS",
        default_value_t = DEFAULT_IDLE_TIMEOUT_MS
    )]
    pub idle_timeout_ms: u64,

    /// Handshake timeout in milliseconds waiting for initial `Hello`.
    #[arg(
        long,
        env = "AETHERVALE_HANDSHAKE_TIMEOUT_MS",
        default_value_t = DEFAULT_HANDSHAKE_TIMEOUT_MS
    )]
    pub handshake_timeout_ms: u64,

    /// SQLite database file path (or `:memory:` for ephemeral/test runs).
    #[arg(long, env = "AETHERVALE_DB_PATH", default_value = DEFAULT_DB_PATH)]
    pub db_path: String,

    /// Multiplier for player and NPC respawn timers (default 1.0, min 0.01).
    #[arg(
        long,
        env = "AETHERVALE_RESPAWN_SCALE",
        default_value_t = DEFAULT_RESPAWN_SCALE
    )]
    pub respawn_scale: f32,

    /// Argon2id password hashing profile (`prod` default, `fast` for CI/E2E).
    #[arg(
        long,
        value_enum,
        env = "AETHERVALE_ARGON2_PROFILE",
        default_value_t = Argon2Profile::Prod
    )]
    pub argon2_profile: Argon2Profile,

    /// Max auth attempts (`AuthRegister` + `AuthLogin`) per IP per 60 seconds.
    #[arg(
        long,
        env = "AETHERVALE_AUTH_RATE_LIMIT",
        default_value_t = DEFAULT_AUTH_RATE_LIMIT
    )]
    pub auth_rate_limit: usize,

    /// World day/night clock mode (`realtime` default, or `synthetic` for accelerated cycles).
    /// If omitted and `--day-length-secs` or `--start-time-hours` is provided, synthetic mode
    /// is selected automatically.
    #[arg(long, value_enum, env = "AETHERVALE_WORLD_CLOCK")]
    pub world_clock: Option<WorldClockMode>,

    /// Real-time seconds per full 24-hour in-game day when using synthetic clock mode
    /// (default 1200.0 = 20 minutes). Providing this flag implicitly selects synthetic mode
    /// unless `--world-clock realtime` is explicitly set.
    #[arg(long, env = "AETHERVALE_DAY_LENGTH_SECS")]
    pub day_length_secs: Option<f32>,

    /// Initial server world time of day in hours `[0.0, 24.0)` when using synthetic clock mode
    /// (default 10.0). Providing this flag implicitly selects synthetic mode unless
    /// `--world-clock realtime` is explicitly set.
    #[arg(long, env = "AETHERVALE_START_TIME_HOURS")]
    pub start_time_hours: Option<f32>,

    /// AI NPC pilot settings (ADR-0021).
    #[command(flatten)]
    pub ai_npc: AiNpcConfig,
}

/// Ollama tag for Qwen3-4B-Instruct-2507 Q4_K_M (ADR-0021 §2).
pub const DEFAULT_AI_NPC_MODEL: &str = "qwen3:4b-instruct-2507-q4_K_M";
/// Smaller fallback model, selected by the operator if 21A shows the 4B misses budget.
pub const FALLBACK_AI_NPC_MODEL: &str = "qwen3:1.7b";
/// Hard upper bounds from ADR-0021; config may lower them but never raise them.
pub const AI_NPC_MAX_INPUT_CHARS: usize = 200;
pub const AI_NPC_MAX_REPLY_CHARS: usize = 300;

/// Default Kokoro voice for Ranger Lyra (ADR-0021 §10).
pub const DEFAULT_AI_NPC_TTS_VOICE: &str = "am_michael";

/// Codec requested from the TTS sidecar and sent in `NpcVoice`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, ValueEnum)]
pub enum TtsCodec {
    #[default]
    Opus,
    Pcm16,
}

impl TtsCodec {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Opus => "opus",
            Self::Pcm16 => "pcm16",
        }
    }
}

/// API key for the LLM and TTS sidecars. `Debug` never prints the value.
#[derive(Clone, PartialEq, Eq)]
pub struct ApiKey(pub String);

impl std::str::FromStr for ApiKey {
    type Err = std::convert::Infallible;
    fn from_str(s: &str) -> Result<Self, Self::Err> {
        Ok(Self(s.to_string()))
    }
}

impl std::fmt::Debug for ApiKey {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("ApiKey(<redacted>)")
    }
}

/// Configuration for the AI-voiced NPC pilot (ADR-0021, Phases 21B and 21D).
#[derive(Debug, Clone, Args)]
pub struct AiNpcConfig {
    /// Enable model-written replies from Ranger Lyra. When off, `/talk` gets scripted lines.
    #[arg(id = "ai_npc_enabled", long = "ai-npc-enabled", env = "AETHERVALE_AI_NPC_ENABLED",
        default_value_t = false, action = clap::ArgAction::Set, value_parser = BoolishValueParser::new())]
    pub enabled: bool,

    /// Base URL of the OpenAI-compatible LLM sidecar, e.g. http://<llm-host>:<port>.
    #[arg(id = "ai_npc_url", long = "ai-npc-url", env = "AETHERVALE_AI_NPC_URL")]
    pub url: Option<String>,

    /// Model name sent to the LLM sidecar.
    #[arg(id = "ai_npc_model", long = "ai-npc-model", env = "AETHERVALE_AI_NPC_MODEL",
        default_value = DEFAULT_AI_NPC_MODEL)]
    pub model: String,

    /// Disable thinking mode. Defaults to on for hybrid Qwen3 models such as qwen3:1.7b.
    #[arg(id = "ai_npc_disable_thinking", long = "ai-npc-disable-thinking",
        env = "AETHERVALE_AI_NPC_DISABLE_THINKING", action = clap::ArgAction::Set,
        value_parser = BoolishValueParser::new())]
    pub disable_thinking: Option<bool>,

    /// Optional bearer token for the LLM and TTS sidecars.
    #[arg(
        id = "ai_npc_api_key",
        long = "ai-npc-api-key",
        env = "AETHERVALE_AI_NPC_API_KEY",
        hide_env_values = true
    )]
    pub api_key: Option<ApiKey>,

    /// Hard total timeout per request in milliseconds, including queue wait.
    #[arg(
        id = "ai_npc_timeout_ms",
        long = "ai-npc-timeout-ms",
        env = "AETHERVALE_AI_NPC_TIMEOUT_MS",
        default_value_t = 4000
    )]
    pub timeout_ms: u64,

    /// Timeout to the first streamed token in milliseconds.
    #[arg(
        id = "ai_npc_first_token_timeout_ms",
        long = "ai-npc-first-token-timeout-ms",
        env = "AETHERVALE_AI_NPC_FIRST_TOKEN_TIMEOUT_MS",
        default_value_t = 2500
    )]
    pub first_token_timeout_ms: u64,

    /// Delay before the "Lyra is thinking…" line in milliseconds (0 disables it).
    #[arg(
        id = "ai_npc_thinking_delay_ms",
        long = "ai-npc-thinking-delay-ms",
        env = "AETHERVALE_AI_NPC_THINKING_DELAY_MS",
        default_value_t = 1000
    )]
    pub thinking_delay_ms: u64,

    /// Maximum concurrent model requests.
    #[arg(
        id = "ai_npc_max_concurrent",
        long = "ai-npc-max-concurrent",
        env = "AETHERVALE_AI_NPC_MAX_CONCURRENT",
        default_value_t = 2
    )]
    pub max_concurrent: usize,

    /// Maximum requests waiting for a model slot.
    #[arg(
        id = "ai_npc_max_queue",
        long = "ai-npc-max-queue",
        env = "AETHERVALE_AI_NPC_MAX_QUEUE",
        default_value_t = 4
    )]
    pub max_queue: usize,

    /// Enable per-player `/talk` rate limits.
    #[arg(id = "ai_npc_rate_limit_enabled", long = "ai-npc-rate-limit-enabled",
        env = "AETHERVALE_AI_NPC_RATE_LIMIT_ENABLED", default_value_t = true,
        action = clap::ArgAction::Set, value_parser = BoolishValueParser::new())]
    pub rate_limit_enabled: bool,

    /// Minimum milliseconds between one player's model requests.
    #[arg(
        id = "ai_npc_rate_limit_interval_ms",
        long = "ai-npc-rate-limit-interval-ms",
        env = "AETHERVALE_AI_NPC_RATE_LIMIT_INTERVAL_MS",
        default_value_t = 3000
    )]
    pub rate_limit_interval_ms: u64,

    /// Maximum model requests per player in any 60-second window.
    #[arg(
        id = "ai_npc_rate_limit_per_minute",
        long = "ai-npc-rate-limit-per-minute",
        env = "AETHERVALE_AI_NPC_RATE_LIMIT_PER_MINUTE",
        default_value_t = 10
    )]
    pub rate_limit_per_minute: usize,

    /// Maximum `/talk` question length in characters (at most 200).
    #[arg(id = "ai_npc_max_input_chars", long = "ai-npc-max-input-chars",
        env = "AETHERVALE_AI_NPC_MAX_INPUT_CHARS", default_value_t = AI_NPC_MAX_INPUT_CHARS)]
    pub max_input_chars: usize,

    /// Maximum reply length in characters (at most 300).
    #[arg(id = "ai_npc_max_reply_chars", long = "ai-npc-max-reply-chars",
        env = "AETHERVALE_AI_NPC_MAX_REPLY_CHARS", default_value_t = AI_NPC_MAX_REPLY_CHARS)]
    pub max_reply_chars: usize,

    /// Consecutive failures or timeouts that open the circuit breaker.
    #[arg(
        id = "ai_npc_breaker_threshold",
        long = "ai-npc-breaker-threshold",
        env = "AETHERVALE_AI_NPC_BREAKER_THRESHOLD",
        default_value_t = 3
    )]
    pub breaker_threshold: u32,

    /// Milliseconds the circuit breaker stays open before one probe.
    #[arg(
        id = "ai_npc_breaker_cooldown_ms",
        long = "ai-npc-breaker-cooldown-ms",
        env = "AETHERVALE_AI_NPC_BREAKER_COOLDOWN_MS",
        default_value_t = 30000
    )]
    pub breaker_cooldown_ms: u64,

    /// Enable spoken voice for Ranger Lyra. Requires `AETHERVALE_AI_NPC_ENABLED`.
    #[arg(id = "ai_npc_tts_enabled", long = "ai-npc-tts-enabled", env = "AETHERVALE_AI_NPC_TTS_ENABLED",
        default_value_t = false, action = clap::ArgAction::Set, value_parser = BoolishValueParser::new())]
    pub tts_enabled: bool,

    /// Base URL of the TTS sidecar, e.g. http://<tts-host>:<port>.
    #[arg(
        id = "ai_npc_tts_url",
        long = "ai-npc-tts-url",
        env = "AETHERVALE_AI_NPC_TTS_URL"
    )]
    pub tts_url: Option<String>,

    /// Milliseconds from sending the text reply until the first audio chunk must be ready.
    #[arg(
        id = "ai_npc_tts_budget_ms",
        long = "ai-npc-tts-budget-ms",
        env = "AETHERVALE_AI_NPC_TTS_BUDGET_MS",
        default_value_t = 3000
    )]
    pub tts_budget_ms: u64,

    /// Voice name sent to the TTS sidecar.
    #[arg(
        id = "ai_npc_tts_voice",
        long = "ai-npc-tts-voice",
        env = "AETHERVALE_AI_NPC_TTS_VOICE",
        default_value = DEFAULT_AI_NPC_TTS_VOICE
    )]
    pub tts_voice: String,

    /// Codec requested from the TTS sidecar.
    #[arg(
        id = "ai_npc_tts_codec",
        long = "ai-npc-tts-codec",
        env = "AETHERVALE_AI_NPC_TTS_CODEC",
        value_enum,
        default_value_t = TtsCodec::Opus
    )]
    pub tts_codec: TtsCodec,

    /// Include full question and reply text in the playtest log.
    #[arg(id = "ai_npc_log_text", long = "ai-npc-log-text", env = "AETHERVALE_AI_NPC_LOG_TEXT",
        default_value_t = true, action = clap::ArgAction::Set, value_parser = BoolishValueParser::new())]
    pub log_text: bool,

    /// Directory for playtest logs. Defaults to `ai-npc-logs` beside the SQLite file.
    #[arg(
        id = "ai_npc_log_dir",
        long = "ai-npc-log-dir",
        env = "AETHERVALE_AI_NPC_LOG_DIR"
    )]
    pub log_dir: Option<String>,

    /// Days to keep playtest logs.
    #[arg(
        id = "ai_npc_log_retention_days",
        long = "ai-npc-log-retention-days",
        env = "AETHERVALE_AI_NPC_LOG_RETENTION_DAYS",
        default_value_t = 7
    )]
    pub log_retention_days: u32,
}

impl Default for AiNpcConfig {
    fn default() -> Self {
        Self {
            enabled: false,
            url: None,
            model: DEFAULT_AI_NPC_MODEL.to_string(),
            disable_thinking: None,
            api_key: None,
            timeout_ms: 4000,
            first_token_timeout_ms: 2500,
            thinking_delay_ms: 1000,
            max_concurrent: 2,
            max_queue: 4,
            rate_limit_enabled: true,
            rate_limit_interval_ms: 3000,
            rate_limit_per_minute: 10,
            max_input_chars: AI_NPC_MAX_INPUT_CHARS,
            max_reply_chars: AI_NPC_MAX_REPLY_CHARS,
            breaker_threshold: 3,
            breaker_cooldown_ms: 30000,
            tts_enabled: false,
            tts_url: None,
            tts_budget_ms: 3000,
            tts_voice: DEFAULT_AI_NPC_TTS_VOICE.to_string(),
            tts_codec: TtsCodec::Opus,
            log_text: true,
            log_dir: None,
            log_retention_days: 7,
        }
    }
}

impl AiNpcConfig {
    /// Returns a copy with out-of-range values clamped to safe bounds.
    pub fn normalized(&self) -> Self {
        let mut c = self.clone();
        c.timeout_ms = c.timeout_ms.clamp(1, 60_000);
        c.first_token_timeout_ms = c.first_token_timeout_ms.clamp(1, c.timeout_ms);
        c.max_concurrent = c.max_concurrent.clamp(1, 16);
        c.max_queue = c.max_queue.min(64);
        c.rate_limit_per_minute = c.rate_limit_per_minute.clamp(1, 1000);
        c.max_input_chars = c.max_input_chars.clamp(1, AI_NPC_MAX_INPUT_CHARS);
        c.max_reply_chars = c.max_reply_chars.clamp(40, AI_NPC_MAX_REPLY_CHARS);
        c.breaker_threshold = c.breaker_threshold.max(1);
        c.breaker_cooldown_ms = c.breaker_cooldown_ms.min(3_600_000);
        c.tts_budget_ms = c.tts_budget_ms.clamp(1, 60_000);
        c.tts_url = c
            .tts_url
            .map(|u| u.trim().to_string())
            .filter(|u| !u.is_empty());
        c.tts_voice = c.tts_voice.trim().to_string();
        if c.tts_voice.is_empty() {
            c.tts_voice = DEFAULT_AI_NPC_TTS_VOICE.to_string();
        }
        c.log_retention_days = c.log_retention_days.clamp(1, 365);
        c.url = c
            .url
            .map(|u| u.trim().to_string())
            .filter(|u| !u.is_empty());
        c
    }

    pub fn should_disable_thinking(&self) -> bool {
        self.disable_thinking.unwrap_or_else(|| {
            let m = self.model.to_ascii_lowercase();
            m.contains("qwen3") && !m.contains("instruct")
        })
    }
}

impl Default for ServerConfig {
    fn default() -> Self {
        Self {
            bind: DEFAULT_BIND_ADDR.to_string(),
            max_players: DEFAULT_MAX_PLAYERS,
            idle_timeout_ms: DEFAULT_IDLE_TIMEOUT_MS,
            handshake_timeout_ms: DEFAULT_HANDSHAKE_TIMEOUT_MS,
            db_path: DEFAULT_DB_PATH.to_string(),
            respawn_scale: DEFAULT_RESPAWN_SCALE,
            argon2_profile: Argon2Profile::Prod,
            auth_rate_limit: DEFAULT_AUTH_RATE_LIMIT,
            world_clock: None,
            day_length_secs: None,
            start_time_hours: None,
            ai_npc: AiNpcConfig::default(),
        }
    }
}

impl ServerConfig {
    pub fn idle_timeout(&self) -> Duration {
        Duration::from_millis(self.idle_timeout_ms)
    }

    pub fn handshake_timeout(&self) -> Duration {
        Duration::from_millis(self.handshake_timeout_ms)
    }

    pub fn effective_respawn_scale(&self) -> f32 {
        if self.respawn_scale.is_finite() {
            self.respawn_scale.max(MIN_RESPAWN_SCALE)
        } else {
            DEFAULT_RESPAWN_SCALE
        }
    }

    pub fn effective_day_length_secs(&self) -> f32 {
        match self.day_length_secs {
            Some(v) if v.is_finite() => v.max(MIN_DAY_LENGTH_SECS),
            _ => DEFAULT_DAY_LENGTH_SECS,
        }
    }

    pub fn effective_start_time_hours(&self) -> f32 {
        match self.start_time_hours {
            Some(v) if v.is_finite() => v.rem_euclid(24.0),
            _ => DEFAULT_START_TIME_HOURS,
        }
    }

    pub fn effective_world_clock(&self) -> WorldClockConfig {
        match self.world_clock {
            Some(WorldClockMode::Realtime) => WorldClockConfig::Realtime,
            Some(WorldClockMode::Synthetic) => WorldClockConfig::Synthetic {
                day_length_secs: self.effective_day_length_secs(),
                start_time_hours: self.effective_start_time_hours(),
            },
            None => {
                if self.day_length_secs.is_some() || self.start_time_hours.is_some() {
                    WorldClockConfig::Synthetic {
                        day_length_secs: self.effective_day_length_secs(),
                        start_time_hours: self.effective_start_time_hours(),
                    }
                } else {
                    WorldClockConfig::Realtime
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn default_config_uses_realtime_world_clock() {
        let cfg = ServerConfig::default();
        assert_eq!(cfg.effective_world_clock(), WorldClockConfig::Realtime);
        assert_eq!(
            cfg.effective_world_clock().day_length_secs(),
            REALTIME_DAY_LENGTH_SECS
        );
    }

    #[test]
    fn explicit_synthetic_or_overrides_select_synthetic_clock() {
        let cfg = ServerConfig {
            world_clock: Some(WorldClockMode::Synthetic),
            ..Default::default()
        };
        assert_eq!(
            cfg.effective_world_clock(),
            WorldClockConfig::Synthetic {
                day_length_secs: DEFAULT_DAY_LENGTH_SECS,
                start_time_hours: DEFAULT_START_TIME_HOURS,
            }
        );

        let mut override_cfg = ServerConfig {
            day_length_secs: Some(600.0),
            start_time_hours: Some(18.5),
            ..Default::default()
        };
        assert_eq!(
            override_cfg.effective_world_clock(),
            WorldClockConfig::Synthetic {
                day_length_secs: 600.0,
                start_time_hours: 18.5,
            }
        );

        // Explicit --world-clock realtime wins even if synthetic env vars are set.
        override_cfg.world_clock = Some(WorldClockMode::Realtime);
        assert_eq!(
            override_cfg.effective_world_clock(),
            WorldClockConfig::Realtime
        );
    }

    #[test]
    fn ai_npc_defaults_match_cli_defaults() {
        let parsed = ServerConfig::try_parse_from(["aethervale-server"]).unwrap();
        let d = AiNpcConfig::default();
        assert_eq!(format!("{:?}", parsed.ai_npc), format!("{d:?}"));
        assert!(!d.enabled && !d.tts_enabled && d.rate_limit_enabled && d.log_text);
        assert_eq!((d.first_token_timeout_ms, d.timeout_ms), (2500, 4000));
        assert_eq!((d.max_concurrent, d.max_queue), (2, 4));
        assert_eq!(
            (d.rate_limit_interval_ms, d.rate_limit_per_minute),
            (3000, 10)
        );
        assert!(!d.should_disable_thinking());
        assert_eq!(d.tts_budget_ms, 3000);
        assert_eq!(d.tts_voice, "am_michael");
        assert_eq!(d.tts_codec, TtsCodec::Opus);
        let parsed = ServerConfig::try_parse_from([
            "aethervale-server",
            "--ai-npc-tts-codec",
            "pcm16",
            "--ai-npc-tts-voice",
            "bf_emma",
        ])
        .unwrap();
        assert_eq!(parsed.ai_npc.tts_codec, TtsCodec::Pcm16);
        assert_eq!(parsed.ai_npc.tts_voice, "bf_emma");
    }

    #[test]
    fn ai_npc_flags_parse_and_redact_key() {
        let parsed = ServerConfig::try_parse_from([
            "aethervale-server",
            "--ai-npc-enabled",
            "true",
            "--ai-npc-rate-limit-enabled",
            "false",
            "--ai-npc-model",
            FALLBACK_AI_NPC_MODEL,
            "--ai-npc-api-key",
            "example-key-value",
        ])
        .unwrap();
        assert!(parsed.ai_npc.enabled && !parsed.ai_npc.rate_limit_enabled);
        assert!(parsed.ai_npc.should_disable_thinking());
        assert!(!format!("{parsed:?}").contains("example-key-value"));
    }

    #[test]
    fn current_local_time_hours_is_within_24h_range() {
        let hours = current_local_time_hours();
        assert!((0.0..24.0).contains(&hours), "hours={hours}");
    }
}
