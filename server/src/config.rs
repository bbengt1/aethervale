//! Server configuration loaded from CLI flags and environment variables.

use crate::protocol::{
    DEFAULT_AUTH_RATE_LIMIT, DEFAULT_BIND_ADDR, DEFAULT_DB_PATH, DEFAULT_HANDSHAKE_TIMEOUT_MS,
    DEFAULT_IDLE_TIMEOUT_MS, DEFAULT_MAX_PLAYERS, DEFAULT_RESPAWN_SCALE, MIN_RESPAWN_SCALE,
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
}
