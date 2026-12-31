//! Aethervale authoritative Linux game server library.
//!
//! Structured around ADR-0001, ADR-0003, and ADR-0005 boundaries (`auth`,
//! `protocol`, `gateway`, `session`, `persistence`, `terrain`, `zone`) so
//! Milestone 4 runs as a single binary with SQLite WAL persistence while
//! remaining cleanly splittable across Gateway and Zone nodes in future
//! milestones.

pub mod ai_npc;
pub mod auth;
pub mod collision;
pub mod config;
pub mod crafting;
pub mod gateway;
pub mod items;
pub mod persistence;
pub mod protocol;
pub mod quests;
pub mod session;
pub mod terrain;
pub mod vendors;
pub mod zone;
pub mod zone_links;

use crate::config::ServerConfig;
use crate::persistence::{AccountStore, CharacterStore, SqliteStore};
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

/// Binds the TCP listener, opens SQLite account + character persistence, and
/// spawns the Zone worker + Gateway accept loop.
pub async fn start_server(config: ServerConfig) -> std::io::Result<RunningServer> {
    zone::collision_check::validate_all_zones().map_err(std::io::Error::other)?;
    zone_links::validate_zone_links().map_err(std::io::Error::other)?;
    let store_impl = Arc::new(
        SqliteStore::open(&config.db_path)
            .map_err(|e| std::io::Error::other(format!("failed to open SQLite DB: {e}")))?,
    );
    let accounts: Arc<dyn AccountStore> = Arc::clone(&store_impl) as Arc<dyn AccountStore>;
    let characters: Arc<dyn CharacterStore> = Arc::clone(&store_impl) as Arc<dyn CharacterStore>;

    let listener = TcpListener::bind(&config.bind).await?;
    let local_addr = listener.local_addr()?;

    let (shutdown_tx, shutdown_rx) = watch::channel(false);
    let sessions = Arc::new(InMemorySessionStore::new(config.max_players));
    let respawn_scale = config.effective_respawn_scale();
    let world_clock = config.effective_world_clock();
    let (zone_handle, zone_task) = zone::spawn_zone_manager_with_ai(
        respawn_scale,
        world_clock,
        Arc::clone(&characters),
        shutdown_rx.clone(),
        |sink| ai_npc::AiNpcHandle::start(&config.ai_npc, &config.db_path, sink),
    );
    let cfg = Arc::new(config);

    let join_handle = tokio::spawn(async move {
        gateway::run_gateway(
            listener,
            cfg,
            accounts,
            characters,
            sessions,
            zone_handle,
            shutdown_rx,
        )
        .await;
        let _ = zone_task.await;
    });

    Ok(RunningServer {
        local_addr,
        shutdown_tx,
        join_handle,
    })
}
