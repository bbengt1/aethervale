//! Server configuration loaded from CLI flags and environment variables.

use crate::protocol::{
    DEFAULT_BIND_ADDR, DEFAULT_HANDSHAKE_TIMEOUT_MS, DEFAULT_IDLE_TIMEOUT_MS, DEFAULT_MAX_PLAYERS,
};
use clap::Parser;
use std::time::Duration;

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
}

impl Default for ServerConfig {
    fn default() -> Self {
        Self {
            bind: DEFAULT_BIND_ADDR.to_string(),
            max_players: DEFAULT_MAX_PLAYERS,
            idle_timeout_ms: DEFAULT_IDLE_TIMEOUT_MS,
            handshake_timeout_ms: DEFAULT_HANDSHAKE_TIMEOUT_MS,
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
}
