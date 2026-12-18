//! Character persistence boundary (ADR-0003).
//!
//! Defines the pluggable async `CharacterStore` trait and its Milestone 2
//! embedded SQLite implementation (`SqliteCharacterStore`, WAL mode, all disk
//! I/O executed via `tokio::task::spawn_blocking` off the 20 Hz tick loop).

use crate::protocol::{
    max_hp_for_level, normalize_yaw, PLAYER_START_HP, PLAYER_START_LEVEL, STARTER_ZONE_ID,
    ZONE_MAX_X, ZONE_MAX_Z, ZONE_MIN_X, ZONE_MIN_Z,
};
use crate::terrain::{AnalyticalTerrain, TerrainSampler};
use rusqlite::{params, Connection, OptionalExtension};
use std::future::Future;
use std::path::Path;
use std::pin::Pin;
use std::sync::{Arc, Mutex};

/// Boxed future alias used by `CharacterStore` so the trait stays object-safe.
pub type BoxFuture<'a, T> = Pin<Box<dyn Future<Output = T> + Send + 'a>>;

/// Persisted character state (ADR-0003).
#[derive(Debug, Clone, PartialEq)]
pub struct CharacterRecord {
    pub name: String,
    pub zone_id: u32,
    pub pos_x: f32,
    pub pos_y: f32,
    pub pos_z: f32,
    pub yaw: f32,
    pub hp: u32,
    pub max_hp: u32,
    pub level: u32,
    pub xp: u32,
}

impl CharacterRecord {
    /// Creates a brand-new level 1 starter character at the origin.
    pub fn new_starter(name: String) -> Self {
        Self {
            name,
            zone_id: STARTER_ZONE_ID,
            pos_x: 0.0,
            pos_y: 0.0,
            pos_z: 0.0,
            yaw: 0.0,
            hp: PLAYER_START_HP,
            max_hp: PLAYER_START_HP,
            level: PLAYER_START_LEVEL,
            xp: 0,
        }
    }

    /// Sanitizes loaded coordinates, yaw, level, and HP invariants, snapping
    /// `pos_y` to the authoritative Zone 1 terrain height (ADR-0004) so legacy
    /// Milestone 2 saves at `y = 0.0` land cleanly on hills on first login.
    pub fn sanitized(self) -> Self {
        self.sanitized_with_terrain(AnalyticalTerrain::zone_1())
    }

    /// Sanitizes loaded coordinates, yaw, level, and HP invariants using `terrain`.
    pub fn sanitized_with_terrain(mut self, terrain: &dyn TerrainSampler) -> Self {
        self.level = self.level.max(PLAYER_START_LEVEL);
        self.max_hp = max_hp_for_level(self.level);
        if self.hp == 0 || self.hp > self.max_hp {
            self.hp = self.max_hp;
        }
        self.pos_x = if self.pos_x.is_finite() {
            self.pos_x.clamp(ZONE_MIN_X, ZONE_MAX_X)
        } else {
            0.0
        };
        self.pos_z = if self.pos_z.is_finite() {
            self.pos_z.clamp(ZONE_MIN_Z, ZONE_MAX_Z)
        } else {
            0.0
        };
        self.pos_y = terrain.height_at(self.pos_x, self.pos_z);
        self.yaw = normalize_yaw(self.yaw);
        self
    }
}

/// Errors returned by `CharacterStore`.
#[derive(Debug)]
pub enum PersistenceError {
    Io(std::io::Error),
    Sqlite(rusqlite::Error),
    Join(String),
}

impl std::fmt::Display for PersistenceError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Io(e) => write!(f, "persistence I/O error: {e}"),
            Self::Sqlite(e) => write!(f, "sqlite error: {e}"),
            Self::Join(msg) => write!(f, "persistence task join error: {msg}"),
        }
    }
}

impl std::error::Error for PersistenceError {}

impl From<std::io::Error> for PersistenceError {
    fn from(value: std::io::Error) -> Self {
        Self::Io(value)
    }
}

impl From<rusqlite::Error> for PersistenceError {
    fn from(value: rusqlite::Error) -> Self {
        Self::Sqlite(value)
    }
}

/// Pluggable async persistence seam (SQLite in M2, PostgreSQL in M3+).
pub trait CharacterStore: Send + Sync {
    fn load_or_create<'a>(
        &'a self,
        name: String,
    ) -> BoxFuture<'a, Result<CharacterRecord, PersistenceError>>;

    fn save<'a>(&'a self, record: CharacterRecord) -> BoxFuture<'a, Result<(), PersistenceError>>;
}

/// Embedded SQLite `CharacterStore` (WAL mode, `spawn_blocking` off the tick loop).
#[derive(Clone)]
pub struct SqliteCharacterStore {
    conn: Arc<Mutex<Connection>>,
}

impl SqliteCharacterStore {
    /// Opens or creates a SQLite database at `path` (supports `:memory:`).
    pub fn open(path: &str) -> Result<Self, PersistenceError> {
        let conn = if path == ":memory:" {
            Connection::open_in_memory()?
        } else {
            let db_path = Path::new(path);
            if let Some(parent) = db_path.parent() {
                if !parent.as_os_str().is_empty() {
                    std::fs::create_dir_all(parent)?;
                }
            }
            Connection::open(db_path)?
        };

        conn.execute_batch(
            "
            PRAGMA journal_mode = WAL;
            PRAGMA synchronous = NORMAL;
            PRAGMA busy_timeout = 5000;
            CREATE TABLE IF NOT EXISTS characters (
                name_lower TEXT PRIMARY KEY,
                name TEXT NOT NULL,
                zone_id INTEGER NOT NULL,
                pos_x REAL NOT NULL,
                pos_y REAL NOT NULL,
                pos_z REAL NOT NULL,
                yaw REAL NOT NULL,
                hp INTEGER NOT NULL,
                max_hp INTEGER NOT NULL,
                level INTEGER NOT NULL,
                xp INTEGER NOT NULL,
                updated_at INTEGER NOT NULL DEFAULT (strftime('%s', 'now'))
            );
            ",
        )?;

        Ok(Self {
            conn: Arc::new(Mutex::new(conn)),
        })
    }
}

impl CharacterStore for SqliteCharacterStore {
    fn load_or_create<'a>(
        &'a self,
        name: String,
    ) -> BoxFuture<'a, Result<CharacterRecord, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn
                    .lock()
                    .map_err(|e| PersistenceError::Join(format!("mutex poisoned: {e}")))?;
                let key = name.to_ascii_lowercase();
                let existing = guard
                    .query_row(
                        "SELECT name, zone_id, pos_x, pos_y, pos_z, yaw, hp, max_hp, level, xp
                         FROM characters WHERE name_lower = ?1",
                        params![key],
                        |row| {
                            Ok(CharacterRecord {
                                name: row.get(0)?,
                                zone_id: row.get::<_, i64>(1)? as u32,
                                pos_x: row.get::<_, f64>(2)? as f32,
                                pos_y: row.get::<_, f64>(3)? as f32,
                                pos_z: row.get::<_, f64>(4)? as f32,
                                yaw: row.get::<_, f64>(5)? as f32,
                                hp: row.get::<_, i64>(6)? as u32,
                                max_hp: row.get::<_, i64>(7)? as u32,
                                level: row.get::<_, i64>(8)? as u32,
                                xp: row.get::<_, i64>(9)? as u32,
                            })
                        },
                    )
                    .optional()?;

                if let Some(record) = existing {
                    return Ok(record.sanitized());
                }

                let fresh = CharacterRecord::new_starter(name);
                guard.execute(
                    "INSERT INTO characters (
                        name_lower, name, zone_id, pos_x, pos_y, pos_z, yaw, hp, max_hp, level, xp
                     ) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11)",
                    params![
                        key,
                        fresh.name,
                        fresh.zone_id as i64,
                        fresh.pos_x as f64,
                        fresh.pos_y as f64,
                        fresh.pos_z as f64,
                        fresh.yaw as f64,
                        fresh.hp as i64,
                        fresh.max_hp as i64,
                        fresh.level as i64,
                        fresh.xp as i64,
                    ],
                )?;
                Ok(fresh)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn save<'a>(&'a self, record: CharacterRecord) -> BoxFuture<'a, Result<(), PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn
                    .lock()
                    .map_err(|e| PersistenceError::Join(format!("mutex poisoned: {e}")))?;
                let key = record.name.to_ascii_lowercase();
                guard.execute(
                    "INSERT INTO characters (
                        name_lower, name, zone_id, pos_x, pos_y, pos_z, yaw, hp, max_hp, level, xp, updated_at
                     ) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, strftime('%s', 'now'))
                     ON CONFLICT(name_lower) DO UPDATE SET
                        name = excluded.name,
                        zone_id = excluded.zone_id,
                        pos_x = excluded.pos_x,
                        pos_y = excluded.pos_y,
                        pos_z = excluded.pos_z,
                        yaw = excluded.yaw,
                        hp = excluded.hp,
                        max_hp = excluded.max_hp,
                        level = excluded.level,
                        xp = excluded.xp,
                        updated_at = strftime('%s', 'now')",
                    params![
                        key,
                        record.name,
                        record.zone_id as i64,
                        record.pos_x as f64,
                        record.pos_y as f64,
                        record.pos_z as f64,
                        record.yaw as f64,
                        record.hp as i64,
                        record.max_hp as i64,
                        record.level as i64,
                        record.xp as i64,
                    ],
                )?;
                Ok(())
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[tokio::test]
    async fn sqlite_roundtrip_and_case_insensitive_lookup() {
        let store = SqliteCharacterStore::open(":memory:").unwrap();
        let mut rec = store.load_or_create("Brent".to_string()).await.unwrap();
        assert_eq!(rec.name, "Brent");
        assert_eq!(rec.level, 1);
        assert_eq!(rec.hp, 100);

        rec.pos_x = 12.5;
        rec.pos_z = -7.25;
        rec.level = 2;
        rec.max_hp = 120;
        rec.hp = 0; // Should restore to full max_hp on next load.
        rec.xp = 45;
        store.save(rec.clone()).await.unwrap();

        let loaded = store.load_or_create("bReNt".to_string()).await.unwrap();
        assert_eq!(loaded.name, "Brent");
        assert_eq!(loaded.level, 2);
        assert_eq!(loaded.max_hp, 120);
        assert_eq!(loaded.hp, 120);
        assert_eq!(loaded.xp, 45);
        assert!((loaded.pos_x - 12.5).abs() < 1e-5);
        assert!((loaded.pos_z + 7.25).abs() < 1e-5);
    }

    #[test]
    fn sanitized_lifts_legacy_m2_zero_y_onto_zone_1_hill() {
        let mut rec = CharacterRecord::new_starter("LegacyHero".to_string());
        rec.pos_x = 20.0;
        rec.pos_y = 0.0;
        rec.pos_z = -20.0;
        let sanitized = rec.sanitized();
        let expected_y = AnalyticalTerrain::zone_1().height_at(20.0, -20.0);
        assert!(
            (sanitized.pos_y - expected_y).abs() < 0.002,
            "expected lifted y={expected_y}, got {}",
            sanitized.pos_y
        );
        assert!(sanitized.pos_y > 6.0, "timber_wolf_1 hill should be > 6m");
    }
}
