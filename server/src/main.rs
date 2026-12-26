//! Aethervale authoritative Linux game server binary.

use aethervale_server::config::ServerConfig;
use aethervale_server::protocol::{PROTOCOL_VERSION, TICK_RATE_HZ};
use aethervale_server::start_server;
use clap::Parser;
use tracing::{error, info};
use tracing_subscriber::EnvFilter;

#[tokio::main]
async fn main() {
    let filter = EnvFilter::try_from_default_env().unwrap_or_else(|_| EnvFilter::new("info"));
    tracing_subscriber::fmt().with_env_filter(filter).init();

    let config = ServerConfig::parse();
    info!(
        version = env!("CARGO_PKG_VERSION"),
        protocol_version = PROTOCOL_VERSION,
        tick_rate_hz = TICK_RATE_HZ,
        bind = %config.bind,
        db_path = %config.db_path,
        respawn_scale = config.effective_respawn_scale(),
        world_clock = config.effective_world_clock().mode_name(),
        day_length_secs = config.effective_world_clock().day_length_secs(),
        max_players = config.max_players,
        idle_timeout_ms = config.idle_timeout_ms,
        "starting Aethervale server"
    );

    let server = match start_server(config).await {
        Ok(s) => s,
        Err(e) => {
            error!("failed to start server: {e}");
            std::process::exit(1);
        }
    };

    info!(addr = %server.local_addr, "Aethervale server ready");

    wait_for_shutdown_signal().await;
    info!("shutdown signal received; stopping server");

    let _ = server.shutdown_tx.send(true);
    let _ = server.join_handle.await;
    info!("Aethervale server stopped cleanly");
}

async fn wait_for_shutdown_signal() {
    let ctrl_c = async {
        let _ = tokio::signal::ctrl_c().await;
    };

    #[cfg(unix)]
    let terminate = async {
        if let Ok(mut sig) =
            tokio::signal::unix::signal(tokio::signal::unix::SignalKind::terminate())
        {
            sig.recv().await;
        }
    };

    #[cfg(not(unix))]
    let terminate = std::future::pending::<()>();

    tokio::select! {
        _ = ctrl_c => {}
        _ = terminate => {}
    }
}
