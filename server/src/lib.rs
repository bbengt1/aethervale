//! Aethervale authoritative Linux game server library.
//!
//! Structured around ADR-0001 boundaries (`protocol`, `gateway`, `session`, `zone`)
//! so Milestone 1 runs as a single zero-dependency binary on Rocky Linux 9 while
//! remaining cleanly splittable across Gateway and Zone nodes in M2+.

pub mod config;
pub mod gateway;
pub mod protocol;
pub mod session;
pub mod zone;

use crate::config::ServerConfig;
use crate::protocol::STARTER_ZONE_ID;
use crate::session::InMemorySessionStore;
use std::net::SocketAddr;
use std::sync::Arc;
use tokio::net::TcpListener;
use tokio::sync::watch;

/// Handle to a running server instance (useful for integration tests and main).
pub struct RunningServer {
    pub local_addr: SocketAddr,
    pub shutdown_tx: watch::Sender<bool>,
    pub join_handle: tokio::task::JoinHandle<()>,
}

/// Binds the TCP listener and spawns the Zone worker + Gateway accept loop.
pub async fn start_server(config: ServerConfig) -> std::io::Result<RunningServer> {
    let listener = TcpListener::bind(&config.bind).await?;
    let local_addr = listener.local_addr()?;

    let (shutdown_tx, shutdown_rx) = watch::channel(false);
    let sessions = Arc::new(InMemorySessionStore::new(config.max_players));
    let (zone_handle, zone_task) = zone::spawn_zone(STARTER_ZONE_ID, shutdown_rx.clone());
    let cfg = Arc::new(config);

    let join_handle = tokio::spawn(async move {
        gateway::run_gateway(listener, cfg, sessions, zone_handle, shutdown_rx).await;
        let _ = zone_task.await;
    });

    Ok(RunningServer {
        local_addr,
        shutdown_tx,
        join_handle,
    })
}
