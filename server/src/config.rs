//! Server configuration loaded from CLI flags and environment variables.

use crate::protocol::{
    DEFAULT_AUTH_RATE_LIMIT, DEFAULT_BIND_ADDR, DEFAULT_DAY_LENGTH_SECS, DEFAULT_DB_PATH,
    DEFAULT_HANDSHAKE_TIMEOUT_MS, DEFAULT_IDLE_TIMEOUT_MS, DEFAULT_MAX_PLAYERS,
    DEFAULT_RESPAWN_SCALE, DEFAULT_START_TIME_HOURS, MIN_DAY_LENGTH_SECS, MIN_RESPAWN_SCALE,
};
use clap::{Parser, ValueEnum};
use std::time::Duration;

/// Argon2id cost profile (ADR-0005).
#[derive(Debug, Clone, Copy, PartialEq, Eq, ValueEnum)]
pub enum Argon2Profile {
    /// OWASP production Argon2id parameters (19 MiB, t=2, p=1).
    Prod,
    /// Low-cost Argon2id parameters for automated CI / E2E suites.
    Fast,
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

    /// Real-time seconds per full 24-hour in-game day (default 1200.0 = 20 minutes).
    #[arg(
        long,
        env = "AETHERVALE_DAY_LENGTH_SECS",
        default_value_t = DEFAULT_DAY_LENGTH_SECS
    )]
    pub day_length_secs: f32,

    /// Initial server world time of day in hours `[0.0, 24.0)` (default 10.0).
    #[arg(
        long,
        env = "AETHERVALE_START_TIME_HOURS",
        default_value_t = DEFAULT_START_TIME_HOURS
    )]
    pub start_time_hours: f32,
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
            day_length_secs: DEFAULT_DAY_LENGTH_SECS,
            start_time_hours: DEFAULT_START_TIME_HOURS,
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
        if self.day_length_secs.is_finite() {
            self.day_length_secs.max(MIN_DAY_LENGTH_SECS)
        } else {
            DEFAULT_DAY_LENGTH_SECS
        }
    }

    pub fn effective_start_time_hours(&self) -> f32 {
        if self.start_time_hours.is_finite() {
            self.start_time_hours.rem_euclid(24.0)
        } else {
            DEFAULT_START_TIME_HOURS
        }
    }
}
