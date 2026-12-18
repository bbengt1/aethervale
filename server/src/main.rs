//! Aethervale authoritative game server.
//!
//! Milestone 0 scaffolding: prints a startup banner and exits. The network
//! listener, tick loop, and protocol handling arrive in Milestone 1
//! (see `docs/MILESTONE-1.md`).

/// Default TCP port the game server will listen on (Milestone 1).
const DEFAULT_PORT: u16 = 7777;

/// Server simulation tick rate in Hz (Milestone 1 proposal).
const TICK_RATE_HZ: u32 = 20;

/// Builds the startup banner shown when the server launches.
fn startup_banner(version: &str) -> String {
    format!(
        "Aethervale server v{version}\n  tick rate: {TICK_RATE_HZ} Hz\n  listen port: {DEFAULT_PORT} (not yet listening)\n  status: ok"
    )
}

fn main() {
    println!("{}", startup_banner(env!("CARGO_PKG_VERSION")));
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn banner_contains_name_and_version() {
        let banner = startup_banner("0.1.0");
        assert!(banner.contains("Aethervale server"));
        assert!(banner.contains("v0.1.0"));
    }

    #[test]
    fn banner_reports_healthy_status() {
        assert!(startup_banner("0.1.0").contains("status: ok"));
    }

    #[test]
    fn defaults_match_milestone_plan() {
        assert_eq!(DEFAULT_PORT, 7777);
        assert_eq!(TICK_RATE_HZ, 20);
    }
}
