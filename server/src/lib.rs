//! Aethervale authoritative Linux game server library.
//!
//! Structured around ADR-0001 and ADR-0003 boundaries (`protocol`, `gateway`,
//! `session`, `persistence`, `zone`) so Milestone 2 runs as a single binary
//! with SQLite WAL persistence while remaining cleanly splittable across
//! Gateway and Zone nodes in future milestones.

pub mod config;
pub mod gateway;
pub mod persistence;
pub mod protocol;
pub mod session;
pub mod terrain;
pub mod zone;

use crate::config::ServerConfig;
use crate::persistence::{CharacterStore, SqliteCharacterStore};
use crate::protocol::STARTER_ZONE_ID;
use crate::session::InMemorySessionStore;
use crate::terrain::{AnalyticalTerrain, TerrainSampler};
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

/// Binds the TCP listener, opens SQLite character persistence, and spawns the
/// Zone worker + Gateway accept loop.
pub async fn start_server(config: ServerConfig) -> std::io::Result<RunningServer> {
    let store_impl = SqliteCharacterStore::open(&config.db_path)
        .map_err(|e| std::io::Error::other(format!("failed to open character DB: {e}")))?;
    let store: Arc<dyn CharacterStore> = Arc::new(store_impl);

    let listener = TcpListener::bind(&config.bind).await?;
    let local_addr = listener.local_addr()?;

    let (shutdown_tx, shutdown_rx) = watch::channel(false);
    let sessions = Arc::new(InMemorySessionStore::new(config.max_players));
    let respawn_scale = config.effective_respawn_scale();
    let terrain: Arc<dyn TerrainSampler> = Arc::new(AnalyticalTerrain::from_zone_1_spec());
    let (zone_handle, zone_task) = zone::spawn_zone(
        STARTER_ZONE_ID,
        respawn_scale,
        Arc::clone(&store),
        terrain,
        shutdown_rx.clone(),
    );
    let cfg = Arc::new(config);

    let join_handle = tokio::spawn(async move {
        gateway::run_gateway(listener, cfg, sessions, store, zone_handle, shutdown_rx).await;
        let _ = zone_task.await;
    });

    Ok(RunningServer {
        local_addr,
        shutdown_tx,
        join_handle,
    })
}
