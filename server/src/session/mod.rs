//! Auth & Session Directory layer (ADR-0001 & ADR-0005).
//!
//! Tracks active authenticated account sessions (at most one active
//! `Authenticated` or `InWorld` session per account), `EntityId` allocation,
//! zone capacity enforcement, and `SessionId -> WorldSessionRecord` routing
//! behind the `SessionStore` trait.

mod connection;
pub use connection::{SessionConnection, StaleSession};

use crate::protocol::{
    AuthRejectReason, CharacterActionRejectReason, CharacterAppearance, CharacterClass,
};
use std::collections::{HashMap, HashSet};
use std::future::Future;
use std::pin::Pin;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Arc;
use tokio::sync::RwLock;

/// Unique gateway connection/session identifier.
pub type SessionId = u64;

/// Active in-world session record.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct WorldSessionRecord {
    pub session_id: SessionId,
    pub account_id: i64,
    pub character_id: i64,
    pub entity_id: u64,
    pub zone_id: u32,
    pub name: String,
    pub class_id: CharacterClass,
    pub appearance: CharacterAppearance,
}

/// Boxed future helper for object-safe async `SessionStore` trait methods.
pub type BoxFuture<'a, T> = Pin<Box<dyn Future<Output = T> + Send + 'a>>;

/// Pluggable session directory interface (M1–M4: in-memory; M5+: Redis/Postgres).
pub trait SessionStore: Send + Sync {
    /// Allocates a new unique connection `SessionId`.
    fn next_session_id(&self) -> SessionId;

    /// Claims the single active session slot for `account_id`.
    fn authenticate_account<'a>(
        &'a self,
        session_id: SessionId,
        account_id: i64,
    ) -> BoxFuture<'a, Result<(), AuthRejectReason>>;

    /// Releases the account session for `session_id` (used on `AuthLogout`).
    fn logout_account<'a>(&'a self, session_id: SessionId) -> BoxFuture<'a, ()>;

    /// Admits an authenticated session's character into the starter zone.
    #[allow(clippy::too_many_arguments)]
    fn enter_world<'a>(
        &'a self,
        session_id: SessionId,
        account_id: i64,
        character_id: i64,
        zone_id: u32,
        name: String,
        class_id: CharacterClass,
        appearance: CharacterAppearance,
    ) -> BoxFuture<'a, Result<WorldSessionRecord, CharacterActionRejectReason>>;

    /// Removes a session from the world while keeping its account authenticated
    /// (used on `ReturnToCharacterSelect`).
    fn leave_world<'a>(
        &'a self,
        session_id: SessionId,
    ) -> BoxFuture<'a, Option<WorldSessionRecord>>;

    /// Attaches a gateway connection before it authenticates.
    fn attach_connection<'a>(
        &'a self,
        _session_id: SessionId,
        _connection: Arc<SessionConnection>,
    ) -> BoxFuture<'a, ()> {
        Box::pin(async {})
    }

    fn detach_connection<'a>(&'a self, _session_id: SessionId) -> BoxFuture<'a, ()> {
        Box::pin(async {})
    }

    /// Atomically claims the account or reports whether the existing session
    /// is live or stale. Avoids a race between a failed login and a release.
    fn claim_account<'a>(
        &'a self,
        session_id: SessionId,
        account_id: i64,
    ) -> BoxFuture<'a, AccountClaim> {
        Box::pin(async move {
            match self.authenticate_account(session_id, account_id).await {
                Ok(()) => AccountClaim::Claimed,
                Err(_) => AccountClaim::Rejected,
            }
        })
    }

    /// Fully removes a disconnected session (both in-world and account slot).
    fn remove_session<'a>(
        &'a self,
        session_id: SessionId,
    ) -> BoxFuture<'a, Option<WorldSessionRecord>>;
}

/// Result of claiming an account for a gateway connection.
pub enum AccountClaim {
    Claimed,
    Rejected,
    Stale(StaleSession),
}

#[derive(Default)]
struct StoreInner {
    account_to_session: HashMap<i64, SessionId>,
    session_to_account: HashMap<SessionId, i64>,
    world_sessions: HashMap<SessionId, WorldSessionRecord>,
    active_character_ids: HashSet<i64>,
    connections: HashMap<SessionId, Arc<SessionConnection>>,
}

/// In-memory `SessionStore` implementation.
pub struct InMemorySessionStore {
    max_players: usize,
    next_session_id: AtomicU64,
    next_entity_id: AtomicU64,
    inner: RwLock<StoreInner>,
}

impl InMemorySessionStore {
    pub fn new(max_players: usize) -> Self {
        Self {
            max_players,
            next_session_id: AtomicU64::new(1),
            next_entity_id: AtomicU64::new(1),
            inner: RwLock::new(StoreInner::default()),
        }
    }
}

impl SessionStore for InMemorySessionStore {
    fn next_session_id(&self) -> SessionId {
        self.next_session_id.fetch_add(1, Ordering::Relaxed)
    }

    fn authenticate_account<'a>(
        &'a self,
        session_id: SessionId,
        account_id: i64,
    ) -> BoxFuture<'a, Result<(), AuthRejectReason>> {
        Box::pin(async move {
            let mut inner = self.inner.write().await;
            if inner.account_to_session.contains_key(&account_id) {
                return Err(AuthRejectReason::AccountAlreadyLoggedIn);
            }
            inner.account_to_session.insert(account_id, session_id);
            inner.session_to_account.insert(session_id, account_id);
            Ok(())
        })
    }

    fn attach_connection<'a>(
        &'a self,
        session_id: SessionId,
        connection: Arc<SessionConnection>,
    ) -> BoxFuture<'a, ()> {
        Box::pin(async move {
            self.inner
                .write()
                .await
                .connections
                .insert(session_id, connection);
        })
    }

    fn detach_connection<'a>(&'a self, session_id: SessionId) -> BoxFuture<'a, ()> {
        Box::pin(async move {
            if let Some(connection) = self.inner.write().await.connections.remove(&session_id) {
                connection.close_probe();
            }
        })
    }

    fn claim_account<'a>(
        &'a self,
        session_id: SessionId,
        account_id: i64,
    ) -> BoxFuture<'a, AccountClaim> {
        Box::pin(async move {
            let mut inner = self.inner.write().await;
            if let Some(existing) = inner.account_to_session.get(&account_id) {
                return match inner.connections.get(existing) {
                    Some(connection) if !connection.is_live() => {
                        AccountClaim::Stale(StaleSession {
                            connection: Arc::clone(connection),
                            released: connection.subscribe_released(),
                        })
                    }
                    _ => AccountClaim::Rejected,
                };
            }
            inner.account_to_session.insert(account_id, session_id);
            inner.session_to_account.insert(session_id, account_id);
            AccountClaim::Claimed
        })
    }

    fn logout_account<'a>(&'a self, session_id: SessionId) -> BoxFuture<'a, ()> {
        Box::pin(async move {
            let mut inner = self.inner.write().await;
            if let Some(world) = inner.world_sessions.remove(&session_id) {
                inner.active_character_ids.remove(&world.character_id);
            }
            if let Some(account_id) = inner.session_to_account.remove(&session_id) {
                if inner.account_to_session.get(&account_id) == Some(&session_id) {
                    inner.account_to_session.remove(&account_id);
                }
                if let Some(connection) = inner.connections.get(&session_id) {
                    connection.notify_released();
                }
            }
        })
    }

    fn enter_world<'a>(
        &'a self,
        session_id: SessionId,
        account_id: i64,
        character_id: i64,
        zone_id: u32,
        name: String,
        class_id: CharacterClass,
        appearance: CharacterAppearance,
    ) -> BoxFuture<'a, Result<WorldSessionRecord, CharacterActionRejectReason>> {
        Box::pin(async move {
            let mut inner = self.inner.write().await;
            if inner.world_sessions.contains_key(&session_id)
                || inner.active_character_ids.contains(&character_id)
            {
                return Err(CharacterActionRejectReason::AlreadyInWorld);
            }
            if inner.world_sessions.len() >= self.max_players {
                return Err(CharacterActionRejectReason::ZoneFull);
            }
            let entity_id = self.next_entity_id.fetch_add(1, Ordering::Relaxed);
            let record = WorldSessionRecord {
                session_id,
                account_id,
                character_id,
                entity_id,
                zone_id,
                name,
                class_id,
                appearance,
            };
            inner.active_character_ids.insert(character_id);
            inner.world_sessions.insert(session_id, record.clone());
            Ok(record)
        })
    }

    fn leave_world<'a>(
        &'a self,
        session_id: SessionId,
    ) -> BoxFuture<'a, Option<WorldSessionRecord>> {
        Box::pin(async move {
            let mut inner = self.inner.write().await;
            let removed = inner.world_sessions.remove(&session_id);
            if let Some(ref rec) = removed {
                inner.active_character_ids.remove(&rec.character_id);
            }
            removed
        })
    }

    fn remove_session<'a>(
        &'a self,
        session_id: SessionId,
    ) -> BoxFuture<'a, Option<WorldSessionRecord>> {
        Box::pin(async move {
            let mut inner = self.inner.write().await;
            let removed = inner.world_sessions.remove(&session_id);
            if let Some(ref rec) = removed {
                inner.active_character_ids.remove(&rec.character_id);
            }
            if let Some(account_id) = inner.session_to_account.remove(&session_id) {
                if inner.account_to_session.get(&account_id) == Some(&session_id) {
                    inner.account_to_session.remove(&account_id);
                }
                if let Some(connection) = inner.connections.get(&session_id) {
                    connection.notify_released();
                }
            }
            removed
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[tokio::test]
    async fn enforces_single_session_per_account_and_zone_capacity() {
        let store = InMemorySessionStore::new(1);
        let s1 = store.next_session_id();
        let s2 = store.next_session_id();

        store.authenticate_account(s1, 10).await.unwrap();
        assert_eq!(
            store.authenticate_account(s2, 10).await,
            Err(AuthRejectReason::AccountAlreadyLoggedIn)
        );
        store.authenticate_account(s2, 20).await.unwrap();

        let w1 = store
            .enter_world(
                s1,
                10,
                100,
                1,
                "Brent".into(),
                CharacterClass::Warrior,
                CharacterAppearance::default(),
            )
            .await
            .unwrap();
        assert_eq!(w1.entity_id, 1);

        // Zone capacity of 1 blocks s2 from entering world.
        assert_eq!(
            store
                .enter_world(
                    s2,
                    20,
                    200,
                    1,
                    "Stacey".into(),
                    CharacterClass::Cleric,
                    CharacterAppearance::default()
                )
                .await,
            Err(CharacterActionRejectReason::ZoneFull)
        );

        // Returning to character select frees zone capacity while keeping account 10 logged in.
        store.leave_world(s1).await;
        assert_eq!(
            store
                .authenticate_account(store.next_session_id(), 10)
                .await,
            Err(AuthRejectReason::AccountAlreadyLoggedIn)
        );
        let w2 = store
            .enter_world(
                s2,
                20,
                200,
                1,
                "Stacey".into(),
                CharacterClass::Cleric,
                CharacterAppearance::default(),
            )
            .await
            .unwrap();
        assert_eq!(w2.entity_id, 2);

        // Logout releases account 10.
        store.logout_account(s1).await;
        let s3 = store.next_session_id();
        store.authenticate_account(s3, 10).await.unwrap();
    }
}
