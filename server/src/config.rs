//! Server configuration loaded from CLI flags and environment variables.

use crate::protocol::{
    DEFAULT_AUTH_RATE_LIMIT, DEFAULT_BIND_ADDR, DEFAULT_DAY_LENGTH_SECS, DEFAULT_DB_PATH,
    DEFAULT_HANDSHAKE_TIMEOUT_MS, DEFAULT_IDLE_TIMEOUT_MS, DEFAULT_MAX_PLAYERS,
    DEFAULT_RESPAWN_SCALE, DEFAULT_START_TIME_HOURS, MIN_DAY_LENGTH_SECS, MIN_RESPAWN_SCALE,
    REALTIME_DAY_LENGTH_SECS,
};
use chrono::Timelike;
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
    fn current_local_time_hours_is_within_24h_range() {
        let hours = current_local_time_hours();
        assert!((0.0..24.0).contains(&hours), "hours={hours}");
    }
}
