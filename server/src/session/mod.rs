//! Auth & Session Directory layer (ADR-0001).
//!
//! Owns display-name validation, case-insensitive uniqueness, `EntityId`
//! allocation, zone capacity enforcement, and `SessionId -> (EntityId, ZoneId)`
//! routing behind the `SessionStore` trait so M2+ can swap in Postgres/Redis
//! without changing Gateway or Zone logic.

use crate::protocol::{validate_display_name, LoginRejectReason, STARTER_ZONE_ID};
use std::collections::{HashMap, HashSet};
use std::future::Future;
use std::pin::Pin;
use std::sync::atomic::{AtomicU64, Ordering};
use tokio::sync::RwLock;

/// Unique gateway connection/session identifier.
pub type SessionId = u64;

/// Active authenticated session record.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SessionRecord {
    pub session_id: SessionId,
    pub entity_id: u64,
    pub zone_id: u32,
    pub name: String,
}

/// Boxed future helper for object-safe async `SessionStore` trait methods.
pub type BoxFuture<'a, T> = Pin<Box<dyn Future<Output = T> + Send + 'a>>;

/// Pluggable session directory interface (M1: in-memory; M2+: Redis/Postgres).
pub trait SessionStore: Send + Sync {
    /// Allocates a new unique connection `SessionId`.
    fn next_session_id(&self) -> SessionId;

    /// Validates and registers a player login, returning their `SessionRecord`.
    fn create_session<'a>(
        &'a self,
        session_id: SessionId,
        name: String,
    ) -> BoxFuture<'a, Result<SessionRecord, LoginRejectReason>>;

    /// Looks up an active session by `SessionId`.
    fn get_session<'a>(&'a self, session_id: SessionId) -> BoxFuture<'a, Option<SessionRecord>>;

    /// Releases an active session and frees its display name.
    fn remove_session<'a>(&'a self, session_id: SessionId) -> BoxFuture<'a, Option<SessionRecord>>;
}

#[derive(Default)]
struct StoreInner {
    sessions: HashMap<SessionId, SessionRecord>,
    active_names_lower: HashSet<String>,
}

/// Milestone 1 in-memory `SessionStore` implementation.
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

    fn create_session<'a>(
        &'a self,
        session_id: SessionId,
        name: String,
    ) -> BoxFuture<'a, Result<SessionRecord, LoginRejectReason>> {
        Box::pin(async move {
            if !validate_display_name(&name) {
                return Err(LoginRejectReason::NameInvalid);
            }
            let lower = name.to_ascii_lowercase();
            let mut inner = self.inner.write().await;

            if inner.active_names_lower.contains(&lower) {
                return Err(LoginRejectReason::NameTaken);
            }
            if inner.sessions.len() >= self.max_players {
                return Err(LoginRejectReason::ZoneFull);
            }

            let entity_id = self.next_entity_id.fetch_add(1, Ordering::Relaxed);
            let record = SessionRecord {
                session_id,
                entity_id,
                zone_id: STARTER_ZONE_ID,
                name,
            };
            inner.active_names_lower.insert(lower);
            inner.sessions.insert(session_id, record.clone());
            Ok(record)
        })
    }

    fn get_session<'a>(&'a self, session_id: SessionId) -> BoxFuture<'a, Option<SessionRecord>> {
        Box::pin(async move { self.inner.read().await.sessions.get(&session_id).cloned() })
    }

    fn remove_session<'a>(&'a self, session_id: SessionId) -> BoxFuture<'a, Option<SessionRecord>> {
        Box::pin(async move {
            let mut inner = self.inner.write().await;
            let removed = inner.sessions.remove(&session_id);
            if let Some(ref rec) = removed {
                inner
                    .active_names_lower
                    .remove(&rec.name.to_ascii_lowercase());
            }
            removed
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[tokio::test]
    async fn enforces_name_uniqueness_case_insensitive_and_capacity() {
        let store = InMemorySessionStore::new(2);
        let s1 = store.next_session_id();
        let r1 = store.create_session(s1, "Brent".into()).await.unwrap();
        assert_eq!(r1.entity_id, 1);

        let s2 = store.next_session_id();
        assert_eq!(
            store.create_session(s2, "brent".into()).await,
            Err(LoginRejectReason::NameTaken)
        );
        assert_eq!(
            store.create_session(s2, "x".into()).await,
            Err(LoginRejectReason::NameInvalid)
        );

        let r2 = store.create_session(s2, "Stacey".into()).await.unwrap();
        assert_eq!(r2.entity_id, 2);

        let s3 = store.next_session_id();
        assert_eq!(
            store.create_session(s3, "Third".into()).await,
            Err(LoginRejectReason::ZoneFull)
        );

        store.remove_session(s1).await;
        let r3 = store.create_session(s3, "BRENT".into()).await.unwrap();
        assert_eq!(r3.entity_id, 3);
    }
}
