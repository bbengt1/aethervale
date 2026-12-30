//! Account & character persistence boundary (ADR-0003 & ADR-0005).
//!
//! Defines the pluggable async `AccountStore` and `CharacterStore` traits and
//! their Milestone 4 embedded SQLite implementation (`SqliteStore`, WAL mode,
//! `PRAGMA foreign_keys = ON`, `PRAGMA user_version = 1` migration, all disk
//! I/O executed via `tokio::task::spawn_blocking` off the 20 Hz tick loop).

use crate::items::{compute_character_stats, lookup_item};
use crate::protocol::{
    normalize_yaw, BagSlotEntry, CharacterAppearance, CharacterClass, CharacterSummary, EquipSlot,
    EquipmentLoadout, GuildRank, QuestStatus, BAG_CAPACITY, MAX_CHARACTERS_PER_ACCOUNT,
    PLAYER_START_LEVEL, STARTER_ZONE_ID, ZONE_MAX_X, ZONE_MAX_Z, ZONE_MIN_X, ZONE_MIN_Z,
};
use crate::quests::{lookup_quest, PersistedQuestState};
use crate::terrain::{HeightmapTerrain, TerrainSampler};
use rusqlite::{params, Connection, ErrorCode as SqliteErrorCode, OptionalExtension};
use std::collections::BTreeMap;
use std::future::Future;
use std::path::Path;
use std::pin::Pin;
use std::sync::{Arc, Mutex};

/// Boxed future alias used by persistence traits so they stay object-safe.
pub type BoxFuture<'a, T> = Pin<Box<dyn Future<Output = T> + Send + 'a>>;

/// Persisted player account record (ADR-0005).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AccountRecord {
    pub id: i64,
    pub email: String,
    pub email_lower: String,
    pub password_hash: String,
}

/// Persisted character state (ADR-0003 & ADR-0005).
#[derive(Debug, Clone, PartialEq)]
pub struct CharacterRecord {
    pub id: i64,
    pub account_id: i64,
    pub name: String,
    pub class_id: CharacterClass,
    pub zone_id: u32,
    pub pos_x: f32,
    pub pos_y: f32,
    pub pos_z: f32,
    pub yaw: f32,
    pub hp: u32,
    pub max_hp: u32,
    pub level: u32,
    pub xp: u32,
    pub appearance: CharacterAppearance,
    pub gold: u32,
    pub bag: Vec<BagSlotEntry>,
    pub equipment: EquipmentLoadout,
    pub quests: BTreeMap<String, PersistedQuestState>,
}

impl CharacterRecord {
    /// Creates a brand-new level 1 starter character at the origin.
    pub fn new_starter(
        id: i64,
        account_id: i64,
        name: String,
        class_id: CharacterClass,
        appearance: CharacterAppearance,
    ) -> Self {
        let start_hp = class_id.max_hp_for_level(PLAYER_START_LEVEL);
        Self {
            id,
            account_id,
            name,
            class_id,
            zone_id: STARTER_ZONE_ID,
            pos_x: 0.0,
            pos_y: 0.0,
            pos_z: 0.0,
            yaw: 0.0,
            hp: start_hp,
            max_hp: start_hp,
            level: PLAYER_START_LEVEL,
            xp: 0,
            appearance,
            gold: 0,
            bag: Vec::new(),
            equipment: EquipmentLoadout::default(),
            quests: BTreeMap::new(),
        }
    }

    /// Converts this record into a wire `CharacterSummary`.
    pub fn to_summary(&self) -> CharacterSummary {
        CharacterSummary {
            character_id: self.id,
            name: self.name.clone(),
            class_id: self.class_id,
            level: self.level,
            zone_id: self.zone_id,
            appearance: self.appearance,
        }
    }

    /// Sanitizes loaded coordinates, yaw, level, HP, and appearance invariants,
    /// snapping `pos_y` to the authoritative Zone 1 terrain height (ADR-0004).
    pub fn sanitized(self) -> Self {
        self.sanitized_with_terrain(HeightmapTerrain::zone_1())
    }

    /// Sanitizes loaded coordinates, yaw, level, HP, and appearance invariants using `terrain`.
    pub fn sanitized_with_terrain(mut self, terrain: &dyn TerrainSampler) -> Self {
        self.level = self.level.max(PLAYER_START_LEVEL);

        // Defensively validate bag slots against the canonical item catalog.
        let mut seen_slots = [false; BAG_CAPACITY];
        let mut clean_bag = Vec::with_capacity(self.bag.len());
        for entry in self.bag.drain(..) {
            let slot_idx = entry.slot as usize;
            if slot_idx >= BAG_CAPACITY || seen_slots[slot_idx] || entry.quantity == 0 {
                continue;
            }
            let Some(def) = lookup_item(&entry.item_id) else {
                tracing::warn!(
                    character_id = self.id,
                    item_id = %entry.item_id,
                    "skipping unknown item_id in persisted bag"
                );
                continue;
            };
            seen_slots[slot_idx] = true;
            clean_bag.push(BagSlotEntry {
                slot: entry.slot,
                item_id: def.id.to_string(),
                quantity: entry.quantity.min(def.max_stack),
            });
        }
        clean_bag.sort_by_key(|e| e.slot);
        self.bag = clean_bag;

        // Defensively validate equipped slots against catalog, slot, and class.
        for slot in [
            EquipSlot::Weapon,
            EquipSlot::Head,
            EquipSlot::Chest,
            EquipSlot::Trinket,
        ] {
            let valid = self
                .equipment
                .get(slot)
                .and_then(lookup_item)
                .is_some_and(|def| def.slot == Some(slot) && def.can_equip_by(self.class_id));
            if !valid {
                if let Some(bad) = self.equipment.set(slot, None) {
                    tracing::warn!(
                        character_id = self.id,
                        equip_slot = slot.as_str(),
                        item_id = %bad,
                        "clearing invalid persisted equipment item"
                    );
                }
            }
        }

        // Defensively validate persisted quest states against the canonical quest catalog.
        let mut clean_quests = BTreeMap::new();
        for (quest_id, mut state) in std::mem::take(&mut self.quests) {
            if state.status == QuestStatus::Available {
                continue;
            }
            let Some(def) = lookup_quest(&quest_id) else {
                tracing::warn!(
                    character_id = self.id,
                    quest_id = %quest_id,
                    "skipping unknown quest_id in persisted quests"
                );
                continue;
            };
            state.quest_id = def.id.to_string();
            state.progress = state.progress.min(def.required);
            if state.status == QuestStatus::InProgress && state.progress >= def.required {
                state.status = QuestStatus::Ready;
            } else if state.status == QuestStatus::Completed {
                state.progress = def.required;
            }
            clean_quests.insert(def.id.to_string(), state);
        }
        self.quests = clean_quests;

        let stats = compute_character_stats(self.class_id, self.level, &self.equipment);
        self.max_hp = stats.max_hp;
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
        if !self.appearance.is_valid() {
            self.appearance = CharacterAppearance::default();
        }
        self
    }
}

/// Low-level persistence errors.
#[derive(Debug)]
pub enum PersistenceError {
    Io(std::io::Error),
    Sqlite(rusqlite::Error),
    Join(String),
    /// The character write was skipped: the sequence was not newer than the
    /// stored one, or the character row does not exist for this account.
    StaleSave {
        character_id: i64,
        seq: i64,
    },
}

impl std::fmt::Display for PersistenceError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Io(e) => write!(f, "persistence I/O error: {e}"),
            Self::Sqlite(e) => write!(f, "sqlite error: {e}"),
            Self::Join(msg) => write!(f, "persistence task join error: {msg}"),
            Self::StaleSave { character_id, seq } => write!(
                f,
                "character save skipped: character {character_id} save sequence {seq} is stale or the character is missing"
            ),
        }
    }
}

impl std::error::Error for PersistenceError {}

impl From<std::io::Error> for PersistenceError {
    fn from(e: std::io::Error) -> Self {
        Self::Io(e)
    }
}

impl From<rusqlite::Error> for PersistenceError {
    fn from(e: rusqlite::Error) -> Self {
        Self::Sqlite(e)
    }
}

/// Errors returned when registering a new account.
#[derive(Debug)]
pub enum AccountCreateError {
    EmailTaken,
    Persistence(PersistenceError),
}

/// Errors returned when creating a new character.
#[derive(Debug)]
pub enum CharacterCreateError {
    NameTaken,
    MaxCharactersReached,
    Persistence(PersistenceError),
}

/// Errors returned when creating a new persistent guild (`ADR-0019`).
#[derive(Debug)]
pub enum GuildCreateError {
    NameTaken,
    AlreadyInGuild,
    Persistence(PersistenceError),
}

/// Lightweight persisted character profile used for friend lists and guild rosters (`ADR-0019`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CharacterSocialProfile {
    pub id: i64,
    pub name: String,
    pub class_id: CharacterClass,
    pub level: u32,
    pub zone_id: u32,
}

/// Persisted guild member row joined with character profile (`ADR-0019`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PersistedGuildMemberRow {
    pub character_id: i64,
    pub name: String,
    pub class_id: CharacterClass,
    pub level: u32,
    pub zone_id: u32,
    pub rank: GuildRank,
    pub joined_at: i64,
}

/// Persisted guild record with all members ordered by rank & join time (`ADR-0019`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PersistedGuildRow {
    pub id: i64,
    pub name: String,
    pub motd: String,
    pub leader_character_id: i64,
    pub members: Vec<PersistedGuildMemberRow>,
}

/// Pluggable async account persistence trait (ADR-0005).
pub trait AccountStore: Send + Sync {
    fn register_account<'a>(
        &'a self,
        email: String,
        email_lower: String,
        password_hash: String,
    ) -> BoxFuture<'a, Result<AccountRecord, AccountCreateError>>;

    fn find_account_by_email<'a>(
        &'a self,
        email_lower: String,
    ) -> BoxFuture<'a, Result<Option<AccountRecord>, PersistenceError>>;
}

/// Pluggable async character persistence trait (ADR-0003 & ADR-0005).
pub trait CharacterStore: Send + Sync {
    fn list_characters<'a>(
        &'a self,
        account_id: i64,
    ) -> BoxFuture<'a, Result<Vec<CharacterSummary>, PersistenceError>>;

    fn create_character<'a>(
        &'a self,
        account_id: i64,
        name: String,
        class_id: CharacterClass,
        appearance: CharacterAppearance,
    ) -> BoxFuture<'a, Result<CharacterSummary, CharacterCreateError>>;

    /// Deletes a character owned by `account_id`. Returns `Ok(true)` if a row was
    /// deleted, or `Ok(false)` if not found / owned by another account (no IDOR).
    fn delete_character<'a>(
        &'a self,
        account_id: i64,
        character_id: i64,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>>;

    /// Loads a character only if owned by `account_id`.
    fn load_owned_character<'a>(
        &'a self,
        account_id: i64,
        character_id: i64,
    ) -> BoxFuture<'a, Result<Option<CharacterRecord>, PersistenceError>>;

    /// Hands out the next save sequence for `character_id`. Call it on the tick
    /// thread when the snapshot is taken, and pass it to [`CharacterStore::save_seq`],
    /// [`CharacterStore::commit_character`], [`CharacterStore::commit_characters`],
    /// [`CharacterStore::commit_vendor_trade`], or [`CharacterStore::commit_guild_create`],
    /// so writes land strictly in snapshot order (`ADR-0023 §3.2`).
    fn next_save_seq(&self, character_id: i64) -> i64;

    /// Persists an existing character's state by `record.id` only if `seq` is
    /// strictly greater than the stored `save_seq`.
    ///
    /// Returns OK only when this snapshot was committed. If the stored sequence
    /// is equal or newer, or the character is missing, returns
    /// [`PersistenceError::StaleSave`] and leaves SQLite unchanged. Callers must
    /// not confirm a skipped write or clear a save barrier because of it.
    fn save_seq<'a>(
        &'a self,
        record: CharacterRecord,
        seq: i64,
    ) -> BoxFuture<'a, Result<(), PersistenceError>>;

    /// Commits one character state mutation synchronously on the calling (tick)
    /// thread as a single SQLite transaction. Returns `Ok(false)` if a newer or
    /// equal snapshot (`save_seq >= seq`) was already stored or the row is missing.
    fn commit_character(
        &self,
        record: &CharacterRecord,
        seq: i64,
    ) -> Result<bool, PersistenceError> {
        self.commit_vendor_trade(record, seq, None)
    }

    /// Commits multiple character state mutations synchronously in a single
    /// `BEGIN IMMEDIATE` SQLite transaction (e.g. party gold split). If any
    /// record is stale or missing, the entire transaction rolls back and returns
    /// `Ok(false)`.
    fn commit_characters(
        &self,
        records: &[(CharacterRecord, i64)],
    ) -> Result<bool, PersistenceError>;

    /// Commits one vendor trade synchronously on the calling (tick) thread as a
    /// single SQLite transaction: gold and bag, plus the limited-stock row when
    /// `stock` is given. Returns `Ok(false)` if a newer or equal snapshot was already saved.
    fn commit_vendor_trade(
        &self,
        record: &CharacterRecord,
        seq: i64,
        stock: Option<&VendorStockWrite>,
    ) -> Result<bool, PersistenceError>;

    /// Loads one persisted limited-stock row.
    fn load_vendor_stock(
        &self,
        character_id: i64,
        npc_entity_id: u64,
        item_id: &str,
    ) -> Result<Option<VendorStockState>, PersistenceError>;

    /// Case-insensitive lookup of a character's social profile by display name (`ADR-0019`).
    fn find_character_by_name<'a>(
        &'a self,
        name: String,
    ) -> BoxFuture<'a, Result<Option<CharacterSocialProfile>, PersistenceError>>;

    /// Lists all friends of `character_id` ordered by name (`ADR-0019`).
    fn list_friends<'a>(
        &'a self,
        character_id: i64,
    ) -> BoxFuture<'a, Result<Vec<CharacterSocialProfile>, PersistenceError>>;

    /// Lists all `character_id`s who have `target_character_id` on their friend list.
    fn list_reverse_friend_ids<'a>(
        &'a self,
        target_character_id: i64,
    ) -> BoxFuture<'a, Result<Vec<i64>, PersistenceError>>;

    /// Adds `friend_character_id` to `character_id`'s friend list. Returns `Ok(true)` if inserted,
    /// `Ok(false)` if already present.
    fn add_friend<'a>(
        &'a self,
        character_id: i64,
        friend_character_id: i64,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>>;

    /// Removes `friend_character_id` from `character_id`'s friend list.
    fn remove_friend<'a>(
        &'a self,
        character_id: i64,
        friend_character_id: i64,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>>;

    /// Creates a new persistent guild and adds `leader_character_id` as `Leader` atomically.
    fn create_guild<'a>(
        &'a self,
        name: String,
        leader_character_id: i64,
    ) -> BoxFuture<'a, Result<PersistedGuildRow, GuildCreateError>>;

    /// Atomically creates a new persistent guild, adds `leader_record.id` as `Leader`,
    /// and commits `leader_record` (with the creation gold deducted) at `seq` in one
    /// SQLite transaction (`ADR-0023 §3.2`).
    fn commit_guild_create<'a>(
        &'a self,
        name: String,
        leader_record: CharacterRecord,
        seq: i64,
    ) -> BoxFuture<'a, Result<PersistedGuildRow, GuildCreateError>>;

    /// Loads the guild `character_id` belongs to, if any.
    fn load_guild_for_character<'a>(
        &'a self,
        character_id: i64,
    ) -> BoxFuture<'a, Result<Option<PersistedGuildRow>, PersistenceError>>;

    /// Loads a guild by its numeric `guild_id`.
    fn load_guild_by_id<'a>(
        &'a self,
        guild_id: i64,
    ) -> BoxFuture<'a, Result<Option<PersistedGuildRow>, PersistenceError>>;

    /// Adds a member to `guild_id` with `rank`. Returns `Ok(true)` if inserted, `Ok(false)` if already in a guild.
    fn add_guild_member<'a>(
        &'a self,
        guild_id: i64,
        character_id: i64,
        rank: GuildRank,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>>;

    /// Removes `character_id` from `guild_id`.
    fn remove_guild_member<'a>(
        &'a self,
        guild_id: i64,
        character_id: i64,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>>;

    /// Updates `character_id`'s rank in `guild_id`.
    fn update_guild_member_rank<'a>(
        &'a self,
        guild_id: i64,
        character_id: i64,
        rank: GuildRank,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>>;

    /// Transfers guild leadership atomically (updates `guilds.leader_character_id` and member ranks).
    fn transfer_guild_leader<'a>(
        &'a self,
        guild_id: i64,
        old_leader_id: i64,
        new_leader_id: i64,
        remove_old_leader: bool,
    ) -> BoxFuture<'a, Result<(), PersistenceError>>;

    /// Updates a guild's Message of the Day.
    fn update_guild_motd<'a>(
        &'a self,
        guild_id: i64,
        motd: String,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>>;

    /// Deletes a guild (and cascades `guild_members`).
    fn delete_guild<'a>(&'a self, guild_id: i64) -> BoxFuture<'a, Result<bool, PersistenceError>>;
}

/// Persisted per-player limited vendor stock.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct VendorStockState {
    pub remaining: u32,
    /// Unix seconds when the stock refills.
    pub restock_at: i64,
}

/// Limited-stock row written together with a trade.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct VendorStockWrite {
    pub character_id: i64,
    pub npc_entity_id: u64,
    pub item_id: String,
    pub remaining: u32,
    pub restock_at: i64,
}

/// Embedded SQLite store implementing both `AccountStore` and `CharacterStore`.
pub struct SqliteStore {
    conn: Arc<Mutex<Connection>>,
    /// Highest save sequence handed out per character (see `next_save_seq`).
    save_seqs: Mutex<BTreeMap<i64, i64>>,
}

/// Backwards-compatible alias for `SqliteStore`.
pub type SqliteCharacterStore = SqliteStore;

#[cfg(test)]
impl SqliteStore {
    /// Runs fixture SQL (for example, to make a trade's commit fail) in tests.
    pub(crate) fn test_sql(&self, sql: &str) {
        self.conn.lock().unwrap().execute_batch(sql).unwrap();
    }
}

fn is_unique_violation(err: &rusqlite::Error) -> bool {
    matches!(
        err,
        rusqlite::Error::SqliteFailure(e, _)
            if e.code == SqliteErrorCode::ConstraintViolation
                && (e.extended_code == rusqlite::ffi::SQLITE_CONSTRAINT_UNIQUE
                    || e.extended_code == rusqlite::ffi::SQLITE_CONSTRAINT_PRIMARYKEY)
    )
}

impl SqliteStore {
    /// Opens (or creates) the SQLite database at `path` (`:memory:` supported),
    /// enables WAL mode and foreign keys, and runs the idempotent `user_version = 1`
    /// Milestone 4 migration.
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
            "PRAGMA journal_mode = WAL;
             PRAGMA synchronous = FULL;
             PRAGMA foreign_keys = ON;
             PRAGMA busy_timeout = 5000;",
        )?;

        Self::migrate(&conn)?;

        Ok(Self {
            conn: Arc::new(Mutex::new(conn)),
            save_seqs: Mutex::new(BTreeMap::new()),
        })
    }

    /// Idempotent `PRAGMA user_version` migration (ADR-0005).
    ///
    /// When `user_version == 0`, any pre-M4 `characters` table without an
    /// `account_id` column is renamed to `legacy_characters` (preserving all
    /// M2/M3 rows with zero data loss), then `accounts` and the new
    /// account-owned `characters` table are created and `user_version` is set to 1.
    fn migrate(conn: &Connection) -> Result<(), PersistenceError> {
        let mut user_version: i32 = conn.query_row("PRAGMA user_version;", [], |row| row.get(0))?;

        if user_version < 1 {
            let tx = conn.unchecked_transaction()?;

            let has_characters: bool = tx
                .query_row(
                    "SELECT EXISTS(SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'characters')",
                    [],
                    |row| row.get::<_, i64>(0),
                )?
                != 0;

            if has_characters {
                let mut stmt = tx.prepare("PRAGMA table_info(characters)")?;
                let cols: Vec<String> = stmt
                    .query_map([], |row| row.get::<_, String>(1))?
                    .collect::<Result<Vec<_>, _>>()?;
                drop(stmt);

                if !cols.iter().any(|c| c == "account_id") {
                    tx.execute_batch("ALTER TABLE characters RENAME TO legacy_characters;")?;
                }
            }

            tx.execute_batch(
                "CREATE TABLE IF NOT EXISTS accounts (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    email TEXT NOT NULL,
                    email_lower TEXT NOT NULL UNIQUE,
                    password_hash TEXT NOT NULL,
                    created_at INTEGER NOT NULL DEFAULT (unixepoch())
                );

                CREATE TABLE IF NOT EXISTS characters (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
                    name_lower TEXT NOT NULL UNIQUE,
                    name TEXT NOT NULL,
                    class_id TEXT NOT NULL DEFAULT 'warrior',
                    zone_id INTEGER NOT NULL DEFAULT 1,
                    pos_x REAL NOT NULL DEFAULT 0.0,
                    pos_y REAL NOT NULL DEFAULT 0.0,
                    pos_z REAL NOT NULL DEFAULT 0.0,
                    yaw REAL NOT NULL DEFAULT 0.0,
                    hp INTEGER NOT NULL DEFAULT 130,
                    max_hp INTEGER NOT NULL DEFAULT 130,
                    level INTEGER NOT NULL DEFAULT 1,
                    xp INTEGER NOT NULL DEFAULT 0,
                    primary_color INTEGER NOT NULL DEFAULT 0,
                    accent_color INTEGER NOT NULL DEFAULT 3,
                    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
                    updated_at INTEGER NOT NULL DEFAULT (unixepoch())
                );

                CREATE INDEX IF NOT EXISTS idx_characters_account_id
                    ON characters(account_id);

                PRAGMA user_version = 2;",
            )?;

            timed_sqlite_commit("migration", || tx.commit())?;
            user_version = 2;
        }

        if user_version < 2 {
            let tx = conn.unchecked_transaction()?;
            let mut stmt = tx.prepare("PRAGMA table_info(characters)")?;
            let cols: Vec<String> = stmt
                .query_map([], |row| row.get::<_, String>(1))?
                .collect::<Result<Vec<_>, _>>()?;
            drop(stmt);

            if !cols.iter().any(|c| c == "class_id") {
                tx.execute_batch(
                    "ALTER TABLE characters ADD COLUMN class_id TEXT NOT NULL DEFAULT 'warrior';",
                )?;
            }
            tx.execute_batch("PRAGMA user_version = 2;")?;
            timed_sqlite_commit("migration", || tx.commit())?;
            user_version = 2;
        }

        if user_version < 3 {
            let tx = conn.unchecked_transaction()?;
            let mut stmt = tx.prepare("PRAGMA table_info(characters)")?;
            let cols: Vec<String> = stmt
                .query_map([], |row| row.get::<_, String>(1))?
                .collect::<Result<Vec<_>, _>>()?;
            drop(stmt);

            if !cols.iter().any(|c| c == "gold") {
                tx.execute_batch(
                    "ALTER TABLE characters ADD COLUMN gold INTEGER NOT NULL DEFAULT 0;",
                )?;
            }

            tx.execute_batch(
                "CREATE TABLE IF NOT EXISTS character_inventory (
                    character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
                    slot         INTEGER NOT NULL CHECK (slot >= 0 AND slot < 16),
                    item_id      TEXT    NOT NULL,
                    quantity     INTEGER NOT NULL CHECK (quantity >= 1),
                    PRIMARY KEY (character_id, slot)
                );

                CREATE TABLE IF NOT EXISTS character_equipment (
                    character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
                    equip_slot   TEXT    NOT NULL CHECK (equip_slot IN ('weapon','head','chest','trinket')),
                    item_id      TEXT    NOT NULL,
                    PRIMARY KEY (character_id, equip_slot)
                );

                PRAGMA user_version = 3;",
            )?;
            timed_sqlite_commit("migration", || tx.commit())?;
            user_version = 3;
        }

        if user_version < 4 {
            let tx = conn.unchecked_transaction()?;
            tx.execute_batch(
                "CREATE TABLE IF NOT EXISTS character_quests (
                    character_id INTEGER NOT NULL,
                    quest_id     TEXT    NOT NULL,
                    status       TEXT    NOT NULL,
                    progress     INTEGER NOT NULL DEFAULT 0,
                    updated_at   TEXT    NOT NULL,
                    PRIMARY KEY (character_id, quest_id),
                    FOREIGN KEY (character_id) REFERENCES characters(id) ON DELETE CASCADE
                );

                PRAGMA user_version = 4;",
            )?;
            timed_sqlite_commit("migration", || tx.commit())?;
            user_version = 4;
        }

        if user_version < 5 {
            let tx = conn.unchecked_transaction()?;
            tx.execute_batch(
                "CREATE TABLE IF NOT EXISTS friends (
                    character_id        INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
                    friend_character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
                    created_at          INTEGER NOT NULL,
                    PRIMARY KEY (character_id, friend_character_id)
                );

                CREATE INDEX IF NOT EXISTS idx_friends_reverse
                    ON friends(friend_character_id);

                CREATE TABLE IF NOT EXISTS guilds (
                    id                  INTEGER PRIMARY KEY AUTOINCREMENT,
                    name                TEXT    NOT NULL UNIQUE COLLATE NOCASE,
                    motd                TEXT    NOT NULL DEFAULT '',
                    leader_character_id INTEGER NOT NULL,
                    created_at          INTEGER NOT NULL
                );

                CREATE TABLE IF NOT EXISTS guild_members (
                    guild_id     INTEGER NOT NULL REFERENCES guilds(id) ON DELETE CASCADE,
                    character_id INTEGER NOT NULL UNIQUE REFERENCES characters(id) ON DELETE CASCADE,
                    rank         TEXT    NOT NULL CHECK (rank IN ('leader', 'officer', 'member')),
                    joined_at    INTEGER NOT NULL,
                    PRIMARY KEY (guild_id, character_id)
                );

                PRAGMA user_version = 5;",
            )?;
            timed_sqlite_commit("migration", || tx.commit())?;
        }

        // v6 (Kingsmarket, Protocol v0.11): per-player limited vendor stock and a
        // save sequence so a stale asynchronous save cannot overwrite a trade
        // that committed after that save's snapshot was taken.
        let user_version: i32 = conn.query_row("PRAGMA user_version;", [], |row| row.get(0))?;
        if user_version < 6 {
            let tx = conn.unchecked_transaction()?;
            tx.execute_batch(
                "ALTER TABLE characters ADD COLUMN save_seq INTEGER NOT NULL DEFAULT 0;

                CREATE TABLE IF NOT EXISTS vendor_limited_stock (
                    character_id     INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
                    vendor_id        INTEGER NOT NULL,
                    item_id          TEXT    NOT NULL,
                    remaining        INTEGER NOT NULL,
                    restock_at_unix  INTEGER NOT NULL,
                    PRIMARY KEY (character_id, vendor_id, item_id)
                );

                PRAGMA user_version = 6;",
            )?;
            timed_sqlite_commit("migration", || tx.commit())?;
        }

        Ok(())
    }
}

/// Writes gold, bag, equipment, quests and position for a record inside an
/// existing transaction, requiring `seq` to be strictly greater than the stored
/// `save_seq` (`ADR-0023 §3.2`). When `stock` is given, the limited vendor
/// stock row is written in the same transaction. Returns `Ok(false)` when the
/// character does not exist or `save_seq >= seq`.
fn write_character_in_tx(
    tx: &rusqlite::Transaction<'_>,
    record: &CharacterRecord,
    seq: i64,
    stock: Option<&VendorStockWrite>,
) -> Result<bool, PersistenceError> {
    let affected = tx.execute(
        "UPDATE characters
                     SET zone_id = ?2,
                         pos_x = ?3,
                         pos_y = ?4,
                         pos_z = ?5,
                         yaw = ?6,
                         hp = ?7,
                         max_hp = ?8,
                         level = ?9,
                         xp = ?10,
                         gold = ?11,
                         updated_at = unixepoch(),
                         save_seq = ?13
                     WHERE id = ?1 AND account_id = ?12 AND save_seq < ?13",
        params![
            record.id,
            record.zone_id,
            record.pos_x as f64,
            record.pos_y as f64,
            record.pos_z as f64,
            record.yaw as f64,
            record.hp,
            record.max_hp,
            record.level,
            record.xp,
            record.gold as i64,
            record.account_id,
            seq,
        ],
    )?;

    if affected > 0 {
        tx.execute(
            "DELETE FROM character_inventory WHERE character_id = ?1",
            params![record.id],
        )?;
        for entry in &record.bag {
            if (entry.slot as usize) < BAG_CAPACITY && entry.quantity > 0 {
                tx.execute(
                    "INSERT INTO character_inventory (character_id, slot, item_id, quantity)
                                 VALUES (?1, ?2, ?3, ?4)",
                    params![
                        record.id,
                        entry.slot as i64,
                        entry.item_id,
                        entry.quantity as i64,
                    ],
                )?;
            }
        }

        tx.execute(
            "DELETE FROM character_equipment WHERE character_id = ?1",
            params![record.id],
        )?;
        for slot in [
            EquipSlot::Weapon,
            EquipSlot::Head,
            EquipSlot::Chest,
            EquipSlot::Trinket,
        ] {
            if let Some(item_id) = record.equipment.get(slot) {
                tx.execute(
                    "INSERT INTO character_equipment (character_id, equip_slot, item_id)
                                 VALUES (?1, ?2, ?3)",
                    params![record.id, slot.as_str(), item_id],
                )?;
            }
        }

        tx.execute(
            "DELETE FROM character_quests WHERE character_id = ?1",
            params![record.id],
        )?;
        for state in record.quests.values() {
            if state.status != QuestStatus::Available {
                tx.execute(
                                "INSERT INTO character_quests (character_id, quest_id, status, progress, updated_at)
                                 VALUES (?1, ?2, ?3, ?4, datetime('now'))",
                                params![
                                    record.id,
                                    state.quest_id,
                                    state.status.as_str(),
                                    state.progress as i64,
                                ],
                            )?;
            }
        }
    }

    if affected == 0 {
        // Either the character does not exist or a newer/equal snapshot is stored.
        tracing::warn!(
            character_id = record.id,
            save_seq = seq,
            "character write skipped: save sequence is stale or character is missing"
        );
        return Ok(false);
    }
    if let Some(stock) = stock {
        tx.execute(
            "INSERT INTO vendor_limited_stock
                 (character_id, vendor_id, item_id, remaining, restock_at_unix)
             VALUES (?1, ?2, ?3, ?4, ?5)
             ON CONFLICT(character_id, vendor_id, item_id)
             DO UPDATE SET remaining = excluded.remaining,
                           restock_at_unix = excluded.restock_at_unix",
            params![
                stock.character_id,
                stock.npc_entity_id as i64,
                stock.item_id,
                stock.remaining as i64,
                stock.restock_at,
            ],
        )?;
    }
    Ok(true)
}

/// Commits taking longer than this are logged as warnings.
const SLOW_COMMIT_WARN_MS: u64 = 10;

#[inline]
fn timed_sqlite_commit<T, E>(
    operation: &'static str,
    commit: impl FnOnce() -> Result<T, E>,
) -> Result<T, E> {
    let started = std::time::Instant::now();
    let result = commit();
    let elapsed = started.elapsed();
    log_commit_timing(operation, elapsed);
    result
}

#[inline]
fn log_commit_timing(operation: &'static str, elapsed: std::time::Duration) {
    if elapsed > std::time::Duration::from_millis(SLOW_COMMIT_WARN_MS) {
        tracing::warn!(
            operation,
            duration_ms = elapsed.as_secs_f64() * 1000.0,
            "slow SQLite commit"
        );
    } else {
        tracing::debug!(
            operation,
            duration_ms = elapsed.as_secs_f64() * 1000.0,
            "SQLite commit"
        );
    }
}

/// Writes gold, bag, equipment, quests and position for a record in one
/// `BEGIN IMMEDIATE` transaction, unless a newer or equal snapshot
/// (`save_seq >= seq`) is already stored.
fn write_character_tx(
    conn: &mut Connection,
    record: &CharacterRecord,
    seq: i64,
    stock: Option<&VendorStockWrite>,
) -> Result<bool, PersistenceError> {
    let operation = if stock.is_some() {
        "vendor_trade"
    } else {
        "save_character"
    };
    let tx = conn.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;
    if !write_character_in_tx(&tx, record, seq, stock)? {
        tx.rollback()?;
        return Ok(false);
    }
    timed_sqlite_commit(operation, || tx.commit())?;
    Ok(true)
}

impl AccountStore for SqliteStore {
    fn register_account<'a>(
        &'a self,
        email: String,
        email_lower: String,
        password_hash: String,
    ) -> BoxFuture<'a, Result<AccountRecord, AccountCreateError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                match timed_sqlite_commit("register_account", || {
                    guard.execute(
                        "INSERT INTO accounts (email, email_lower, password_hash)
                     VALUES (?1, ?2, ?3)",
                        params![email, email_lower, password_hash],
                    )
                }) {
                    Ok(_) => {
                        let id = guard.last_insert_rowid();
                        Ok(AccountRecord {
                            id,
                            email,
                            email_lower,
                            password_hash,
                        })
                    }
                    Err(e) if is_unique_violation(&e) => Err(AccountCreateError::EmailTaken),
                    Err(e) => Err(AccountCreateError::Persistence(PersistenceError::Sqlite(e))),
                }
            })
            .await
            .map_err(|e| AccountCreateError::Persistence(PersistenceError::Join(e.to_string())))?
        })
    }

    fn find_account_by_email<'a>(
        &'a self,
        email_lower: String,
    ) -> BoxFuture<'a, Result<Option<AccountRecord>, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let found = guard
                    .query_row(
                        "SELECT id, email, email_lower, password_hash
                         FROM accounts
                         WHERE email_lower = ?1",
                        params![email_lower],
                        |row| {
                            Ok(AccountRecord {
                                id: row.get(0)?,
                                email: row.get(1)?,
                                email_lower: row.get(2)?,
                                password_hash: row.get(3)?,
                            })
                        },
                    )
                    .optional()?;
                Ok(found)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }
}

impl CharacterStore for SqliteStore {
    fn list_characters<'a>(
        &'a self,
        account_id: i64,
    ) -> BoxFuture<'a, Result<Vec<CharacterSummary>, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let mut stmt = guard.prepare(
                    "SELECT id, name, class_id, level, zone_id, primary_color, accent_color
                     FROM characters
                     WHERE account_id = ?1
                     ORDER BY id ASC",
                )?;
                let rows = stmt.query_map(params![account_id], |row| {
                    let raw_class: String = row.get(2)?;
                    let class_id = CharacterClass::parse(&raw_class).unwrap_or_default();
                    let app = CharacterAppearance {
                        primary_color: row.get::<_, u32>(5)? as u8,
                        accent_color: row.get::<_, u32>(6)? as u8,
                    };
                    Ok(CharacterSummary {
                        character_id: row.get(0)?,
                        name: row.get(1)?,
                        class_id,
                        level: row.get::<_, u32>(3)?.max(PLAYER_START_LEVEL),
                        zone_id: row.get(4)?,
                        appearance: if app.is_valid() {
                            app
                        } else {
                            CharacterAppearance::default()
                        },
                    })
                })?;
                let mut list = Vec::new();
                for r in rows {
                    list.push(r?);
                }
                Ok(list)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn create_character<'a>(
        &'a self,
        account_id: i64,
        name: String,
        class_id: CharacterClass,
        appearance: CharacterAppearance,
    ) -> BoxFuture<'a, Result<CharacterSummary, CharacterCreateError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let mut guard = conn.lock().expect("sqlite mutex poisoned");
                let tx = guard
                    .transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)
                    .map_err(|e| CharacterCreateError::Persistence(PersistenceError::Sqlite(e)))?;

                let count: i64 = tx
                    .query_row(
                        "SELECT COUNT(*) FROM characters WHERE account_id = ?1",
                        params![account_id],
                        |row| row.get(0),
                    )
                    .map_err(|e| CharacterCreateError::Persistence(PersistenceError::Sqlite(e)))?;

                if count as usize >= MAX_CHARACTERS_PER_ACCOUNT {
                    return Err(CharacterCreateError::MaxCharactersReached);
                }

                let name_lower = name.to_ascii_lowercase();
                let start_hp = class_id.max_hp_for_level(PLAYER_START_LEVEL);
                match tx.execute(
                    "INSERT INTO characters
                        (account_id, name_lower, name, class_id, zone_id, pos_x, pos_y, pos_z, yaw,
                         hp, max_hp, level, xp, primary_color, accent_color)
                     VALUES (?1, ?2, ?3, ?4, ?5, 0.0, 0.0, 0.0, 0.0, ?6, ?6, ?7, 0, ?8, ?9)",
                    params![
                        account_id,
                        name_lower,
                        name,
                        class_id.as_str(),
                        STARTER_ZONE_ID,
                        start_hp,
                        PLAYER_START_LEVEL,
                        appearance.primary_color as u32,
                        appearance.accent_color as u32,
                    ],
                ) {
                    Ok(_) => {
                        let character_id = tx.last_insert_rowid();
                        timed_sqlite_commit("create_character", || tx.commit()).map_err(|e| {
                            CharacterCreateError::Persistence(PersistenceError::Sqlite(e))
                        })?;
                        Ok(CharacterSummary {
                            character_id,
                            name,
                            class_id,
                            level: PLAYER_START_LEVEL,
                            zone_id: STARTER_ZONE_ID,
                            appearance,
                        })
                    }
                    Err(e) if is_unique_violation(&e) => Err(CharacterCreateError::NameTaken),
                    Err(e) => Err(CharacterCreateError::Persistence(PersistenceError::Sqlite(
                        e,
                    ))),
                }
            })
            .await
            .map_err(|e| CharacterCreateError::Persistence(PersistenceError::Join(e.to_string())))?
        })
    }

    fn delete_character<'a>(
        &'a self,
        account_id: i64,
        character_id: i64,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let affected = timed_sqlite_commit("delete_character", || {
                    guard.execute(
                        "DELETE FROM characters WHERE id = ?1 AND account_id = ?2",
                        params![character_id, account_id],
                    )
                })?;
                Ok(affected > 0)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn load_owned_character<'a>(
        &'a self,
        account_id: i64,
        character_id: i64,
    ) -> BoxFuture<'a, Result<Option<CharacterRecord>, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let mut existing = guard
                    .query_row(
                        "SELECT id, account_id, name, class_id, zone_id, pos_x, pos_y, pos_z, yaw,
                                hp, max_hp, level, xp, primary_color, accent_color, gold
                         FROM characters
                         WHERE id = ?1 AND account_id = ?2",
                        params![character_id, account_id],
                        |row| {
                            let raw_class: String = row.get(3)?;
                            let class_id = CharacterClass::parse(&raw_class).unwrap_or_default();
                            Ok(CharacterRecord {
                                id: row.get(0)?,
                                account_id: row.get(1)?,
                                name: row.get(2)?,
                                class_id,
                                zone_id: row.get(4)?,
                                pos_x: row.get::<_, f64>(5)? as f32,
                                pos_y: row.get::<_, f64>(6)? as f32,
                                pos_z: row.get::<_, f64>(7)? as f32,
                                yaw: row.get::<_, f64>(8)? as f32,
                                hp: row.get(9)?,
                                max_hp: row.get(10)?,
                                level: row.get(11)?,
                                xp: row.get(12)?,
                                appearance: CharacterAppearance {
                                    primary_color: row.get::<_, u32>(13)? as u8,
                                    accent_color: row.get::<_, u32>(14)? as u8,
                                },
                                gold: row.get::<_, i64>(15)?.max(0) as u32,
                                bag: Vec::new(),
                                equipment: EquipmentLoadout::default(),
                                quests: BTreeMap::new(),
                            })
                        },
                    )
                    .optional()?;

                if let Some(ref mut rec) = existing {
                    let mut inv_stmt = guard.prepare(
                        "SELECT slot, item_id, quantity
                         FROM character_inventory
                         WHERE character_id = ?1
                         ORDER BY slot ASC",
                    )?;
                    let inv_rows = inv_stmt.query_map(params![rec.id], |row| {
                        Ok(BagSlotEntry {
                            slot: row.get::<_, u32>(0)? as u8,
                            item_id: row.get(1)?,
                            quantity: row.get::<_, i64>(2)?.max(0) as u32,
                        })
                    })?;
                    for row in inv_rows {
                        rec.bag.push(row?);
                    }
                    drop(inv_stmt);

                    let mut eq_stmt = guard.prepare(
                        "SELECT equip_slot, item_id
                         FROM character_equipment
                         WHERE character_id = ?1",
                    )?;
                    let eq_rows = eq_stmt.query_map(params![rec.id], |row| {
                        Ok((row.get::<_, String>(0)?, row.get::<_, String>(1)?))
                    })?;
                    for row in eq_rows {
                        let (slot_str, item_id) = row?;
                        if let Some(slot) = EquipSlot::parse(&slot_str) {
                            rec.equipment.set(slot, Some(item_id));
                        }
                    }
                    drop(eq_stmt);

                    let mut quest_stmt = guard.prepare(
                        "SELECT quest_id, status, progress
                         FROM character_quests
                         WHERE character_id = ?1",
                    )?;
                    let quest_rows = quest_stmt.query_map(params![rec.id], |row| {
                        Ok((
                            row.get::<_, String>(0)?,
                            row.get::<_, String>(1)?,
                            row.get::<_, i64>(2)?.max(0) as u32,
                        ))
                    })?;
                    for row in quest_rows {
                        let (quest_id, status_str, progress) = row?;
                        if let Some(status) = QuestStatus::parse(&status_str) {
                            rec.quests.insert(
                                quest_id.clone(),
                                PersistedQuestState {
                                    quest_id,
                                    status,
                                    progress,
                                },
                            );
                        }
                    }
                }

                Ok(existing.map(CharacterRecord::sanitized))
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn next_save_seq(&self, character_id: i64) -> i64 {
        let mut seqs = self.save_seqs.lock().expect("save seq mutex poisoned");
        let entry = seqs.entry(character_id).or_insert_with(|| {
            let guard = self.conn.lock().expect("sqlite mutex poisoned");
            match guard.query_row(
                "SELECT save_seq FROM characters WHERE id = ?1",
                params![character_id],
                |row| row.get::<_, i64>(0),
            ) {
                Ok(seq) => seq,
                Err(rusqlite::Error::QueryReturnedNoRows) => 0,
                Err(err) => {
                    tracing::error!(character_id, error = %err, "failed to read save sequence");
                    0
                }
            }
        });
        *entry += 1;
        *entry
    }

    fn save_seq<'a>(
        &'a self,
        record: CharacterRecord,
        seq: i64,
    ) -> BoxFuture<'a, Result<(), PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let mut guard = conn.lock().expect("sqlite mutex poisoned");
                if write_character_tx(&mut guard, &record, seq, None)? {
                    Ok(())
                } else {
                    Err(PersistenceError::StaleSave {
                        character_id: record.id,
                        seq,
                    })
                }
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn commit_characters(
        &self,
        records: &[(CharacterRecord, i64)],
    ) -> Result<bool, PersistenceError> {
        if records.is_empty() {
            return Ok(true);
        }
        let mut guard = self.conn.lock().expect("sqlite mutex poisoned");
        let tx = guard.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;
        for (record, seq) in records {
            if !write_character_in_tx(&tx, record, *seq, None)? {
                tx.rollback()?;
                return Ok(false);
            }
        }
        timed_sqlite_commit("commit_characters", || tx.commit())?;
        Ok(true)
    }

    fn commit_vendor_trade(
        &self,
        record: &CharacterRecord,
        seq: i64,
        stock: Option<&VendorStockWrite>,
    ) -> Result<bool, PersistenceError> {
        let mut guard = self.conn.lock().expect("sqlite mutex poisoned");
        write_character_tx(&mut guard, record, seq, stock)
    }

    fn load_vendor_stock(
        &self,
        character_id: i64,
        npc_entity_id: u64,
        item_id: &str,
    ) -> Result<Option<VendorStockState>, PersistenceError> {
        let guard = self.conn.lock().expect("sqlite mutex poisoned");
        let row = guard
            .query_row(
                "SELECT remaining, restock_at_unix FROM vendor_limited_stock
                 WHERE character_id = ?1 AND vendor_id = ?2 AND item_id = ?3",
                params![character_id, npc_entity_id as i64, item_id],
                |row| {
                    Ok(VendorStockState {
                        remaining: row.get::<_, i64>(0)?.max(0) as u32,
                        restock_at: row.get(1)?,
                    })
                },
            )
            .optional()?;
        Ok(row)
    }

    fn find_character_by_name<'a>(
        &'a self,
        name: String,
    ) -> BoxFuture<'a, Result<Option<CharacterSocialProfile>, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let lower = name.trim().to_ascii_lowercase();
                let found = guard
                    .query_row(
                        "SELECT id, name, class_id, level, zone_id
                         FROM characters
                         WHERE name_lower = ?1",
                        params![lower],
                        |row| {
                            let class_raw: String = row.get(2)?;
                            Ok(CharacterSocialProfile {
                                id: row.get(0)?,
                                name: row.get(1)?,
                                class_id: CharacterClass::parse(&class_raw)
                                    .unwrap_or(CharacterClass::Warrior),
                                level: row.get::<_, i64>(3)?.max(1) as u32,
                                zone_id: row.get::<_, i64>(4)?.max(1) as u32,
                            })
                        },
                    )
                    .optional()?;
                Ok(found)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn list_friends<'a>(
        &'a self,
        character_id: i64,
    ) -> BoxFuture<'a, Result<Vec<CharacterSocialProfile>, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let mut stmt = guard.prepare(
                    "SELECT c.id, c.name, c.class_id, c.level, c.zone_id
                     FROM friends f
                     JOIN characters c ON c.id = f.friend_character_id
                     WHERE f.character_id = ?1
                     ORDER BY c.name_lower ASC",
                )?;
                let rows = stmt.query_map(params![character_id], |row| {
                    let class_raw: String = row.get(2)?;
                    Ok(CharacterSocialProfile {
                        id: row.get(0)?,
                        name: row.get(1)?,
                        class_id: CharacterClass::parse(&class_raw)
                            .unwrap_or(CharacterClass::Warrior),
                        level: row.get::<_, i64>(3)?.max(1) as u32,
                        zone_id: row.get::<_, i64>(4)?.max(1) as u32,
                    })
                })?;
                let mut out = Vec::new();
                for r in rows {
                    out.push(r?);
                }
                Ok(out)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn list_reverse_friend_ids<'a>(
        &'a self,
        target_character_id: i64,
    ) -> BoxFuture<'a, Result<Vec<i64>, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let mut stmt = guard
                    .prepare("SELECT character_id FROM friends WHERE friend_character_id = ?1")?;
                let rows =
                    stmt.query_map(params![target_character_id], |row| row.get::<_, i64>(0))?;
                let mut out = Vec::new();
                for r in rows {
                    out.push(r?);
                }
                Ok(out)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn add_friend<'a>(
        &'a self,
        character_id: i64,
        friend_character_id: i64,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let now = std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .map(|d| d.as_secs() as i64)
                    .unwrap_or(0);
                match timed_sqlite_commit("add_friend", || {
                    guard.execute(
                        "INSERT INTO friends (character_id, friend_character_id, created_at)
                     VALUES (?1, ?2, ?3)",
                        params![character_id, friend_character_id, now],
                    )
                }) {
                    Ok(_) => Ok(true),
                    Err(e) if is_unique_violation(&e) => Ok(false),
                    Err(e) => Err(PersistenceError::Sqlite(e)),
                }
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn remove_friend<'a>(
        &'a self,
        character_id: i64,
        friend_character_id: i64,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let deleted = timed_sqlite_commit("remove_friend", || {
                    guard.execute(
                        "DELETE FROM friends WHERE character_id = ?1 AND friend_character_id = ?2",
                        params![character_id, friend_character_id],
                    )
                })?;
                Ok(deleted > 0)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn create_guild<'a>(
        &'a self,
        name: String,
        leader_character_id: i64,
    ) -> BoxFuture<'a, Result<PersistedGuildRow, GuildCreateError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let mut guard = conn.lock().expect("sqlite mutex poisoned");
                let tx = guard
                    .transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)
                    .map_err(|e| GuildCreateError::Persistence(PersistenceError::Sqlite(e)))?;

                let existing_membership: Option<i64> = tx
                    .query_row(
                        "SELECT guild_id FROM guild_members WHERE character_id = ?1",
                        params![leader_character_id],
                        |row| row.get(0),
                    )
                    .optional()
                    .map_err(|e| GuildCreateError::Persistence(PersistenceError::Sqlite(e)))?;
                if existing_membership.is_some() {
                    return Err(GuildCreateError::AlreadyInGuild);
                }

                let now = std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .map(|d| d.as_secs() as i64)
                    .unwrap_or(0);

                match tx.execute(
                    "INSERT INTO guilds (name, motd, leader_character_id, created_at)
                     VALUES (?1, '', ?2, ?3)",
                    params![name, leader_character_id, now],
                ) {
                    Ok(_) => {}
                    Err(e) if is_unique_violation(&e) => return Err(GuildCreateError::NameTaken),
                    Err(e) => {
                        return Err(GuildCreateError::Persistence(PersistenceError::Sqlite(e)))
                    }
                }
                let guild_id = tx.last_insert_rowid();

                tx.execute(
                    "INSERT INTO guild_members (guild_id, character_id, rank, joined_at)
                     VALUES (?1, ?2, 'leader', ?3)",
                    params![guild_id, leader_character_id, now],
                )
                .map_err(|e| GuildCreateError::Persistence(PersistenceError::Sqlite(e)))?;

                let row = load_guild_by_id_tx(&tx, guild_id)
                    .map_err(|e| GuildCreateError::Persistence(PersistenceError::Sqlite(e)))?
                    .expect("newly created guild must exist");
                timed_sqlite_commit("create_guild", || tx.commit())
                    .map_err(|e| GuildCreateError::Persistence(PersistenceError::Sqlite(e)))?;
                Ok(row)
            })
            .await
            .map_err(|e| GuildCreateError::Persistence(PersistenceError::Join(e.to_string())))?
        })
    }

    fn commit_guild_create<'a>(
        &'a self,
        name: String,
        leader_record: CharacterRecord,
        seq: i64,
    ) -> BoxFuture<'a, Result<PersistedGuildRow, GuildCreateError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let mut guard = conn.lock().expect("sqlite mutex poisoned");
                let tx = guard
                    .transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)
                    .map_err(|e| GuildCreateError::Persistence(PersistenceError::Sqlite(e)))?;

                let leader_character_id = leader_record.id;
                let existing_membership: Option<i64> = tx
                    .query_row(
                        "SELECT guild_id FROM guild_members WHERE character_id = ?1",
                        params![leader_character_id],
                        |row| row.get(0),
                    )
                    .optional()
                    .map_err(|e| GuildCreateError::Persistence(PersistenceError::Sqlite(e)))?;
                if existing_membership.is_some() {
                    return Err(GuildCreateError::AlreadyInGuild);
                }

                let now = std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .map(|d| d.as_secs() as i64)
                    .unwrap_or(0);

                match tx.execute(
                    "INSERT INTO guilds (name, motd, leader_character_id, created_at)
                     VALUES (?1, '', ?2, ?3)",
                    params![name, leader_character_id, now],
                ) {
                    Ok(_) => {}
                    Err(e) if is_unique_violation(&e) => return Err(GuildCreateError::NameTaken),
                    Err(e) => {
                        return Err(GuildCreateError::Persistence(PersistenceError::Sqlite(e)))
                    }
                }
                let guild_id = tx.last_insert_rowid();

                tx.execute(
                    "INSERT INTO guild_members (guild_id, character_id, rank, joined_at)
                     VALUES (?1, ?2, 'leader', ?3)",
                    params![guild_id, leader_character_id, now],
                )
                .map_err(|e| GuildCreateError::Persistence(PersistenceError::Sqlite(e)))?;

                if !write_character_in_tx(&tx, &leader_record, seq, None)
                    .map_err(GuildCreateError::Persistence)?
                {
                    let _ = tx.rollback();
                    return Err(GuildCreateError::Persistence(PersistenceError::StaleSave {
                        character_id: leader_record.id,
                        seq,
                    }));
                }

                let row = load_guild_by_id_tx(&tx, guild_id)
                    .map_err(|e| GuildCreateError::Persistence(PersistenceError::Sqlite(e)))?
                    .expect("newly created guild must exist");
                timed_sqlite_commit("commit_guild_create", || tx.commit())
                    .map_err(|e| GuildCreateError::Persistence(PersistenceError::Sqlite(e)))?;
                Ok(row)
            })
            .await
            .map_err(|e| GuildCreateError::Persistence(PersistenceError::Join(e.to_string())))?
        })
    }

    fn load_guild_for_character<'a>(
        &'a self,
        character_id: i64,
    ) -> BoxFuture<'a, Result<Option<PersistedGuildRow>, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let guild_id: Option<i64> = guard
                    .query_row(
                        "SELECT guild_id FROM guild_members WHERE character_id = ?1",
                        params![character_id],
                        |row| row.get(0),
                    )
                    .optional()?;
                match guild_id {
                    Some(gid) => Ok(load_guild_by_id_tx(&guard, gid)?),
                    None => Ok(None),
                }
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn load_guild_by_id<'a>(
        &'a self,
        guild_id: i64,
    ) -> BoxFuture<'a, Result<Option<PersistedGuildRow>, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                Ok(load_guild_by_id_tx(&guard, guild_id)?)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn add_guild_member<'a>(
        &'a self,
        guild_id: i64,
        character_id: i64,
        rank: GuildRank,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let now = std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .map(|d| d.as_secs() as i64)
                    .unwrap_or(0);
                match timed_sqlite_commit("add_guild_member", || {
                    guard.execute(
                        "INSERT INTO guild_members (guild_id, character_id, rank, joined_at)
                     VALUES (?1, ?2, ?3, ?4)",
                        params![guild_id, character_id, rank.as_str(), now],
                    )
                }) {
                    Ok(_) => Ok(true),
                    Err(e) if is_unique_violation(&e) => Ok(false),
                    Err(e) => Err(PersistenceError::Sqlite(e)),
                }
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn remove_guild_member<'a>(
        &'a self,
        guild_id: i64,
        character_id: i64,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let deleted = timed_sqlite_commit("remove_guild_member", || {
                    guard.execute(
                        "DELETE FROM guild_members WHERE guild_id = ?1 AND character_id = ?2",
                        params![guild_id, character_id],
                    )
                })?;
                Ok(deleted > 0)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn update_guild_member_rank<'a>(
        &'a self,
        guild_id: i64,
        character_id: i64,
        rank: GuildRank,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let updated = timed_sqlite_commit("update_guild_member_rank", || {
                    guard.execute(
                    "UPDATE guild_members SET rank = ?3 WHERE guild_id = ?1 AND character_id = ?2",
                    params![guild_id, character_id, rank.as_str()],
                )
                })?;
                Ok(updated > 0)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn transfer_guild_leader<'a>(
        &'a self,
        guild_id: i64,
        old_leader_id: i64,
        new_leader_id: i64,
        remove_old_leader: bool,
    ) -> BoxFuture<'a, Result<(), PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let mut guard = conn.lock().expect("sqlite mutex poisoned");
                let tx = guard
                    .transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;
                tx.execute(
                    "UPDATE guilds SET leader_character_id = ?2 WHERE id = ?1",
                    params![guild_id, new_leader_id],
                )?;
                tx.execute(
                    "UPDATE guild_members SET rank = 'leader' WHERE guild_id = ?1 AND character_id = ?2",
                    params![guild_id, new_leader_id],
                )?;
                if remove_old_leader {
                    tx.execute(
                        "DELETE FROM guild_members WHERE guild_id = ?1 AND character_id = ?2",
                        params![guild_id, old_leader_id],
                    )?;
                } else {
                    tx.execute(
                        "UPDATE guild_members SET rank = 'officer' WHERE guild_id = ?1 AND character_id = ?2",
                        params![guild_id, old_leader_id],
                    )?;
                }
                timed_sqlite_commit("transfer_guild_leader", || tx.commit())?;
                Ok(())
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn update_guild_motd<'a>(
        &'a self,
        guild_id: i64,
        motd: String,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let updated = timed_sqlite_commit("update_guild_motd", || {
                    guard.execute(
                        "UPDATE guilds SET motd = ?2 WHERE id = ?1",
                        params![guild_id, motd],
                    )
                })?;
                Ok(updated > 0)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn delete_guild<'a>(&'a self, guild_id: i64) -> BoxFuture<'a, Result<bool, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let guard = conn.lock().expect("sqlite mutex poisoned");
                let deleted = timed_sqlite_commit("delete_guild", || {
                    guard.execute("DELETE FROM guilds WHERE id = ?1", params![guild_id])
                })?;
                Ok(deleted > 0)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }
}

fn load_guild_by_id_tx(
    conn: &Connection,
    guild_id: i64,
) -> Result<Option<PersistedGuildRow>, rusqlite::Error> {
    let header: Option<(i64, String, String, i64)> = conn
        .query_row(
            "SELECT id, name, motd, leader_character_id FROM guilds WHERE id = ?1",
            params![guild_id],
            |row| Ok((row.get(0)?, row.get(1)?, row.get(2)?, row.get(3)?)),
        )
        .optional()?;
    let Some((id, name, motd, leader_character_id)) = header else {
        return Ok(None);
    };
    let mut stmt = conn.prepare(
        "SELECT gm.character_id, c.name, c.class_id, c.level, c.zone_id, gm.rank, gm.joined_at
         FROM guild_members gm
         JOIN characters c ON c.id = gm.character_id
         WHERE gm.guild_id = ?1
         ORDER BY
             CASE gm.rank
                 WHEN 'leader' THEN 0
                 WHEN 'officer' THEN 1
                 ELSE 2
             END ASC,
             gm.joined_at ASC,
             c.name_lower ASC",
    )?;
    let rows = stmt.query_map(params![guild_id], |row| {
        let class_raw: String = row.get(2)?;
        let rank_raw: String = row.get(5)?;
        Ok(PersistedGuildMemberRow {
            character_id: row.get(0)?,
            name: row.get(1)?,
            class_id: CharacterClass::parse(&class_raw).unwrap_or(CharacterClass::Warrior),
            level: row.get::<_, i64>(3)?.max(1) as u32,
            zone_id: row.get::<_, i64>(4)?.max(1) as u32,
            rank: GuildRank::parse(&rank_raw).unwrap_or(GuildRank::Member),
            joined_at: row.get(6)?,
        })
    })?;
    let mut members = Vec::new();
    for r in rows {
        members.push(r?);
    }
    Ok(Some(PersistedGuildRow {
        id,
        name,
        motd,
        leader_character_id,
        members,
    }))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[tokio::test]
    async fn account_and_five_character_cap_and_idor_protection() {
        let store = SqliteStore::open(":memory:").unwrap();

        let acc1 = store
            .register_account(
                "Brent@Example.com".into(),
                "brent@example.com".into(),
                "$argon2id$fakehash1".into(),
            )
            .await
            .unwrap();
        assert!(matches!(
            store
                .register_account(
                    "brent@example.com".into(),
                    "brent@example.com".into(),
                    "$argon2id$fakehash2".into(),
                )
                .await,
            Err(AccountCreateError::EmailTaken)
        ));

        let acc2 = store
            .register_account(
                "other@example.com".into(),
                "other@example.com".into(),
                "$argon2id$fakehash3".into(),
            )
            .await
            .unwrap();

        // Create 5 characters on acc1.
        let mut ids = Vec::new();
        for i in 1..=5 {
            let created = store
                .create_character(
                    acc1.id,
                    format!("Hero_{i}"),
                    CharacterClass::Warrior,
                    CharacterAppearance {
                        primary_color: (i % 6) as u8,
                        accent_color: 3,
                    },
                )
                .await
                .unwrap();
            ids.push(created.character_id);
        }

        // 6th character is rejected with MaxCharactersReached.
        assert!(matches!(
            store
                .create_character(
                    acc1.id,
                    "Hero_6".into(),
                    CharacterClass::Mage,
                    CharacterAppearance::default()
                )
                .await,
            Err(CharacterCreateError::MaxCharactersReached)
        ));

        // Global case-insensitive name uniqueness across accounts.
        assert!(matches!(
            store
                .create_character(
                    acc2.id,
                    "hero_1".into(),
                    CharacterClass::Cleric,
                    CharacterAppearance::default()
                )
                .await,
            Err(CharacterCreateError::NameTaken)
        ));

        // Cross-account IDOR: acc2 cannot load or delete acc1's character.
        assert!(store
            .load_owned_character(acc2.id, ids[0])
            .await
            .unwrap()
            .is_none());
        assert!(!store.delete_character(acc2.id, ids[0]).await.unwrap());

        // Deleting a character frees a slot on acc1.
        assert!(store.delete_character(acc1.id, ids[0]).await.unwrap());
        let replacement = store
            .create_character(
                acc1.id,
                "Hero_6".into(),
                CharacterClass::Mage,
                CharacterAppearance::default(),
            )
            .await
            .unwrap();
        assert_eq!(replacement.name, "Hero_6");
        assert_eq!(store.list_characters(acc1.id).await.unwrap().len(), 5);

        // Save & reload roundtrip restores 0 HP to full max_hp.
        let mut rec = store
            .load_owned_character(acc1.id, replacement.character_id)
            .await
            .unwrap()
            .unwrap();
        rec.pos_x = 12.5;
        rec.pos_z = -7.25;
        rec.level = 2;
        rec.max_hp = 120;
        rec.hp = 0;
        rec.xp = 45;
        let seq = store.next_save_seq(rec.id);
        store.save_seq(rec, seq).await.unwrap();

        let loaded = store
            .load_owned_character(acc1.id, replacement.character_id)
            .await
            .unwrap()
            .unwrap();
        assert_eq!(loaded.level, 2);
        assert_eq!(loaded.max_hp, CharacterClass::Mage.max_hp_for_level(2));
        assert_eq!(loaded.hp, CharacterClass::Mage.max_hp_for_level(2));
        assert_eq!(loaded.xp, 45);
    }

    #[tokio::test]
    async fn migrates_legacy_m2_m3_database_without_data_loss() {
        let tmp_db =
            std::env::temp_dir().join(format!("aethervale-m4-migration-{}.db", std::process::id()));
        let db_str = tmp_db.to_string_lossy().to_string();
        let _ = std::fs::remove_file(&tmp_db);

        // Seed a legacy M2/M3 SQLite database (PRAGMA user_version = 0, no account_id).
        {
            let conn = Connection::open(&tmp_db).unwrap();
            conn.execute_batch(
                "CREATE TABLE characters (
                    name_lower TEXT PRIMARY KEY,
                    name TEXT NOT NULL,
                    zone_id INTEGER NOT NULL DEFAULT 1,
                    pos_x REAL NOT NULL DEFAULT 0.0,
                    pos_y REAL NOT NULL DEFAULT 0.0,
                    pos_z REAL NOT NULL DEFAULT 0.0,
                    yaw REAL NOT NULL DEFAULT 0.0,
                    hp INTEGER NOT NULL DEFAULT 100,
                    max_hp INTEGER NOT NULL DEFAULT 100,
                    level INTEGER NOT NULL DEFAULT 1,
                    xp INTEGER NOT NULL DEFAULT 0,
                    updated_at INTEGER NOT NULL DEFAULT (unixepoch())
                );
                INSERT INTO characters (name_lower, name, level, xp)
                VALUES ('brent', 'Brent', 3, 120);",
            )
            .unwrap();
        }

        // Open with M4 SqliteStore: must archive to legacy_characters and allow fresh "Brent".
        let store = SqliteStore::open(&db_str).unwrap();
        let acc = store
            .register_account(
                "brent@example.com".into(),
                "brent@example.com".into(),
                "$argon2id$hash".into(),
            )
            .await
            .unwrap();
        let new_brent = store
            .create_character(
                acc.id,
                "Brent".into(),
                CharacterClass::Warrior,
                CharacterAppearance::default(),
            )
            .await
            .unwrap();
        assert_eq!(new_brent.name, "Brent");

        // Verify legacy_characters still holds the old row untouched and user_version == 1.
        {
            let conn = Connection::open(&tmp_db).unwrap();
            let ver: i32 = conn
                .query_row("PRAGMA user_version;", [], |r| r.get(0))
                .unwrap();
            assert_eq!(ver, 6);
            let legacy_level: u32 = conn
                .query_row(
                    "SELECT level FROM legacy_characters WHERE name_lower = 'brent'",
                    [],
                    |r| r.get(0),
                )
                .unwrap();
            assert_eq!(legacy_level, 3);
        }

        // Re-opening is idempotent.
        let _reopened = SqliteStore::open(&db_str).unwrap();

        let _ = std::fs::remove_file(&tmp_db);
        let _ = std::fs::remove_file(format!("{db_str}-wal"));
        let _ = std::fs::remove_file(format!("{db_str}-shm"));
    }

    #[test]
    fn sanitized_lifts_legacy_m2_zero_y_onto_zone_1_hill() {
        let mut rec = CharacterRecord::new_starter(
            1,
            1,
            "LegacyHero".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        rec.pos_x = 20.0;
        rec.pos_y = 0.0;
        rec.pos_z = -20.0;
        let sanitized = rec.sanitized();
        let expected_y = HeightmapTerrain::zone_1().height_at(20.0, -20.0);
        assert!(
            (sanitized.pos_y - expected_y).abs() < 0.002,
            "expected lifted y={expected_y}, got {}",
            sanitized.pos_y
        );
        assert!(sanitized.pos_y > 6.0, "timber_wolf_1 hill should be > 6m");
    }

    #[tokio::test]
    async fn migrates_v1_database_to_v2_with_default_warrior_class() {
        let dir = std::env::temp_dir().join(format!(
            "aethervale_m5_mig_{}_{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir_all(&dir).unwrap();
        let db_path = dir.join("world.db");

        // Seed an M4 (user_version = 1) database without the `class_id` column.
        {
            let conn = Connection::open(&db_path).unwrap();
            conn.execute_batch(
                "CREATE TABLE accounts (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    email TEXT NOT NULL,
                    email_lower TEXT NOT NULL UNIQUE,
                    password_hash TEXT NOT NULL,
                    created_at INTEGER NOT NULL DEFAULT (unixepoch())
                );
                CREATE TABLE characters (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
                    name_lower TEXT NOT NULL UNIQUE,
                    name TEXT NOT NULL,
                    zone_id INTEGER NOT NULL DEFAULT 1,
                    pos_x REAL NOT NULL DEFAULT 0.0,
                    pos_y REAL NOT NULL DEFAULT 0.0,
                    pos_z REAL NOT NULL DEFAULT 0.0,
                    yaw REAL NOT NULL DEFAULT 0.0,
                    hp INTEGER NOT NULL DEFAULT 100,
                    max_hp INTEGER NOT NULL DEFAULT 100,
                    level INTEGER NOT NULL DEFAULT 1,
                    xp INTEGER NOT NULL DEFAULT 0,
                    primary_color INTEGER NOT NULL DEFAULT 0,
                    accent_color INTEGER NOT NULL DEFAULT 3,
                    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
                    updated_at INTEGER NOT NULL DEFAULT (unixepoch())
                );
                INSERT INTO accounts (email, email_lower, password_hash)
                    VALUES ('legacy@example.com', 'legacy@example.com', 'hash');
                INSERT INTO characters (account_id, name_lower, name, hp, max_hp, level, xp)
                    VALUES (1, 'oldknight', 'OldKnight', 100, 100, 2, 42);
                PRAGMA user_version = 1;",
            )
            .unwrap();
        }

        let store = SqliteStore::open(db_path.to_str().unwrap()).unwrap();
        let roster = store.list_characters(1).await.unwrap();
        assert_eq!(roster.len(), 1);
        assert_eq!(roster[0].name, "OldKnight");
        assert_eq!(roster[0].class_id, CharacterClass::Warrior);
        assert_eq!(roster[0].level, 2);

        let loaded = store
            .load_owned_character(1, roster[0].character_id)
            .await
            .unwrap()
            .expect("migrated character loads");
        assert_eq!(loaded.class_id, CharacterClass::Warrior);
        assert_eq!(loaded.xp, 42);
        assert_eq!(loaded.max_hp, CharacterClass::Warrior.max_hp_for_level(2));

        let ver: i32 = {
            let conn = Connection::open(&db_path).unwrap();
            conn.query_row("PRAGMA user_version;", [], |r| r.get(0))
                .unwrap()
        };
        assert_eq!(ver, 6);
        assert_eq!(loaded.gold, 0);
        assert!(loaded.bag.is_empty());
        assert_eq!(loaded.equipment, EquipmentLoadout::default());

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[tokio::test]
    async fn migrates_v2_database_to_v3_and_persists_inventory_and_cascade_deletes() {
        let dir = std::env::temp_dir().join(format!(
            "aethervale_m7_mig_{}_{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir_all(&dir).unwrap();
        let db_path = dir.join("world.db");

        // Seed an M5/M6 (user_version = 2) database without gold or inventory/equipment tables.
        {
            let conn = Connection::open(&db_path).unwrap();
            conn.execute_batch(
                "CREATE TABLE accounts (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    email TEXT NOT NULL,
                    email_lower TEXT NOT NULL UNIQUE,
                    password_hash TEXT NOT NULL,
                    created_at INTEGER NOT NULL DEFAULT (unixepoch())
                );
                CREATE TABLE characters (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
                    name_lower TEXT NOT NULL UNIQUE,
                    name TEXT NOT NULL,
                    class_id TEXT NOT NULL DEFAULT 'warrior',
                    zone_id INTEGER NOT NULL DEFAULT 1,
                    pos_x REAL NOT NULL DEFAULT 0.0,
                    pos_y REAL NOT NULL DEFAULT 0.0,
                    pos_z REAL NOT NULL DEFAULT 0.0,
                    yaw REAL NOT NULL DEFAULT 0.0,
                    hp INTEGER NOT NULL DEFAULT 130,
                    max_hp INTEGER NOT NULL DEFAULT 130,
                    level INTEGER NOT NULL DEFAULT 1,
                    xp INTEGER NOT NULL DEFAULT 0,
                    primary_color INTEGER NOT NULL DEFAULT 0,
                    accent_color INTEGER NOT NULL DEFAULT 3,
                    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
                    updated_at INTEGER NOT NULL DEFAULT (unixepoch())
                );
                INSERT INTO accounts (email, email_lower, password_hash)
                    VALUES ('m6@example.com', 'm6@example.com', 'hash');
                INSERT INTO characters (account_id, name_lower, name, class_id, hp, max_hp, level, xp)
                    VALUES (1, 'vanguard', 'Vanguard', 'warrior', 130, 130, 1, 15);
                PRAGMA user_version = 2;",
            )
            .unwrap();
        }

        let store = SqliteStore::open(db_path.to_str().unwrap()).unwrap();
        let mut loaded = store
            .load_owned_character(1, 1)
            .await
            .unwrap()
            .expect("v2 character migrated cleanly");
        assert_eq!(loaded.gold, 0);
        assert!(loaded.bag.is_empty());
        assert_eq!(loaded.equipment, EquipmentLoadout::default());

        // Persist gold, bag, and equipment and verify round-trip + derived max_hp.
        loaded.gold = 77;
        loaded.bag = vec![
            BagSlotEntry {
                slot: 0,
                item_id: "wolf_pelt".to_string(),
                quantity: 4,
            },
            BagSlotEntry {
                slot: 3,
                item_id: "minor_healing_potion".to_string(),
                quantity: 2,
            },
        ];
        loaded.equipment = EquipmentLoadout {
            weapon: Some("iron_broadsword".to_string()),
            head: None,
            chest: Some("wolfhide_jerkin".to_string()),
            trinket: Some("aether_charm".to_string()),
        };
        loaded.hp = 175;
        loaded.max_hp = 175;
        let seq = store.next_save_seq(loaded.id);
        store.save_seq(loaded.clone(), seq).await.unwrap();

        let reloaded = store
            .load_owned_character(1, 1)
            .await
            .unwrap()
            .expect("reloaded character");
        assert_eq!(reloaded.gold, 77);
        assert_eq!(reloaded.bag, loaded.bag);
        assert_eq!(reloaded.equipment, loaded.equipment);
        // Warrior L1 (130) + wolfhide_jerkin (+30) + aether_charm (+15) = 175
        assert_eq!(reloaded.max_hp, 175);
        assert_eq!(reloaded.hp, 175);

        // Deleting the character cascades to character_inventory and character_equipment.
        assert!(store.delete_character(1, 1).await.unwrap());
        {
            let conn = Connection::open(&db_path).unwrap();
            let inv_count: i64 = conn
                .query_row("SELECT COUNT(*) FROM character_inventory", [], |r| r.get(0))
                .unwrap();
            let eq_count: i64 = conn
                .query_row("SELECT COUNT(*) FROM character_equipment", [], |r| r.get(0))
                .unwrap();
            assert_eq!(inv_count, 0);
            assert_eq!(eq_count, 0);
        }

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[tokio::test]
    async fn migrates_v3_database_to_v4_and_persists_quests_and_cascade_deletes() {
        let dir = std::env::temp_dir().join(format!(
            "aethervale_m10_v3_v4_test_{}_{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        std::fs::create_dir_all(&dir).unwrap();
        let db_path = dir.join("world.db");

        // Seed an M7-M9 (user_version = 3) database without character_quests.
        {
            let conn = Connection::open(&db_path).unwrap();
            conn.execute_batch(
                "PRAGMA foreign_keys = ON;
                CREATE TABLE accounts (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    email TEXT NOT NULL,
                    email_lower TEXT NOT NULL UNIQUE,
                    password_hash TEXT NOT NULL,
                    created_at INTEGER NOT NULL DEFAULT (unixepoch())
                );
                CREATE TABLE characters (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    account_id INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
                    name_lower TEXT NOT NULL UNIQUE,
                    name TEXT NOT NULL,
                    class_id TEXT NOT NULL DEFAULT 'warrior',
                    zone_id INTEGER NOT NULL DEFAULT 1,
                    pos_x REAL NOT NULL DEFAULT 0.0,
                    pos_y REAL NOT NULL DEFAULT 0.0,
                    pos_z REAL NOT NULL DEFAULT 0.0,
                    yaw REAL NOT NULL DEFAULT 0.0,
                    hp INTEGER NOT NULL DEFAULT 130,
                    max_hp INTEGER NOT NULL DEFAULT 130,
                    level INTEGER NOT NULL DEFAULT 1,
                    xp INTEGER NOT NULL DEFAULT 0,
                    primary_color INTEGER NOT NULL DEFAULT 0,
                    accent_color INTEGER NOT NULL DEFAULT 3,
                    gold INTEGER NOT NULL DEFAULT 0,
                    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
                    updated_at INTEGER NOT NULL DEFAULT (unixepoch())
                );
                CREATE TABLE character_inventory (
                    character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
                    slot INTEGER NOT NULL,
                    item_id TEXT NOT NULL,
                    quantity INTEGER NOT NULL,
                    PRIMARY KEY (character_id, slot)
                );
                CREATE TABLE character_equipment (
                    character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
                    equip_slot TEXT NOT NULL,
                    item_id TEXT NOT NULL,
                    PRIMARY KEY (character_id, equip_slot)
                );
                INSERT INTO accounts (email, email_lower, password_hash)
                    VALUES ('m9@example.com', 'm9@example.com', 'hash');
                INSERT INTO characters (account_id, name_lower, name, class_id, hp, max_hp, level, xp, gold)
                    VALUES (1, 'aldricfan', 'AldricFan', 'mage', 85, 85, 1, 20, 45);
                INSERT INTO character_inventory (character_id, slot, item_id, quantity)
                    VALUES (1, 0, 'wolf_pelt', 3);
                PRAGMA user_version = 3;",
            )
            .unwrap();
        }

        let store =
            SqliteStore::open(db_path.to_str().unwrap()).expect("v3 -> v4 migration succeeds");
        let ver: i32 = {
            let conn = Connection::open(&db_path).unwrap();
            conn.query_row("PRAGMA user_version;", [], |r| r.get(0))
                .unwrap()
        };
        assert_eq!(ver, 6);

        let mut loaded = store
            .load_owned_character(1, 1)
            .await
            .unwrap()
            .expect("v3 character preserved");
        assert_eq!(loaded.gold, 45);
        assert_eq!(loaded.bag.len(), 1);
        assert!(loaded.quests.is_empty());

        loaded.quests.insert(
            "training_grounds".to_string(),
            PersistedQuestState {
                quest_id: "training_grounds".to_string(),
                status: QuestStatus::InProgress,
                progress: 2,
            },
        );
        loaded.quests.insert(
            "cull_the_pack".to_string(),
            PersistedQuestState {
                quest_id: "cull_the_pack".to_string(),
                status: QuestStatus::Completed,
                progress: 3,
            },
        );
        let seq = store.next_save_seq(loaded.id);
        store.save_seq(loaded.clone(), seq).await.unwrap();

        let reloaded = store
            .load_owned_character(1, 1)
            .await
            .unwrap()
            .expect("reloaded character");
        assert_eq!(reloaded.quests.len(), 2);
        assert_eq!(
            reloaded.quests["training_grounds"].status,
            QuestStatus::InProgress
        );
        assert_eq!(reloaded.quests["training_grounds"].progress, 2);
        assert_eq!(
            reloaded.quests["cull_the_pack"].status,
            QuestStatus::Completed
        );
        assert_eq!(reloaded.quests["cull_the_pack"].progress, 3);

        // Deleting the character cascades to character_quests.
        assert!(store.delete_character(1, 1).await.unwrap());
        {
            let conn = Connection::open(&db_path).unwrap();
            let quest_count: i64 = conn
                .query_row("SELECT COUNT(*) FROM character_quests", [], |r| r.get(0))
                .unwrap();
            assert_eq!(quest_count, 0);
        }

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[tokio::test]
    async fn m19_populated_v5_to_v6_migration_preserves_character_and_inventory() {
        let dir =
            std::env::temp_dir().join(format!("aethervale_v5_to_v6_test_{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let db_path = dir.join("v5.db");
        drop(SqliteStore::open(db_path.to_str().unwrap()).unwrap());

        // Revert the additive v6 changes to get a v5 schema, then populate it.
        {
            let conn = Connection::open(&db_path).unwrap();
            conn.execute_batch(
                "PRAGMA foreign_keys = ON;
                 DROP TABLE vendor_limited_stock;
                 ALTER TABLE characters DROP COLUMN save_seq;
                 INSERT INTO accounts (id, email, email_lower, password_hash)
                     VALUES (1, 'a@ex.com', 'a@ex.com', '$argon2id$h1');
                 INSERT INTO characters (id, account_id, name_lower, name, class_id, level, gold)
                     VALUES (1, 1, 'alden', 'Alden', 'warrior', 3, 75);
                 INSERT INTO character_inventory (character_id, slot, item_id, quantity)
                     VALUES (1, 0, 'wolf_pelt', 2);
                 PRAGMA user_version = 5;",
            )
            .unwrap();
        }

        let store = SqliteStore::open(db_path.to_str().unwrap()).expect("v5 -> v6 migration");
        {
            let conn = Connection::open(&db_path).unwrap();
            let ver: i32 = conn
                .query_row("PRAGMA user_version;", [], |r| r.get(0))
                .unwrap();
            assert_eq!(ver, 6);
            let seq: i64 = conn
                .query_row("SELECT save_seq FROM characters WHERE id = 1", [], |r| {
                    r.get(0)
                })
                .unwrap();
            assert_eq!(seq, 0);
            let rows: i64 = conn
                .query_row("SELECT COUNT(*) FROM vendor_limited_stock", [], |r| {
                    r.get(0)
                })
                .unwrap();
            assert_eq!(rows, 0);
        }
        let mut rec = store
            .load_owned_character(1, 1)
            .await
            .unwrap()
            .expect("character preserved");
        assert_eq!(rec.name, "Alden");
        assert_eq!(rec.level, 3);
        assert_eq!(rec.gold, 75);
        assert_eq!(rec.bag.len(), 1);
        assert_eq!(rec.bag[0].item_id, "wolf_pelt");
        assert_eq!(rec.bag[0].quantity, 2);

        // The migrated database accepts a trade with limited stock.
        rec.gold = 50;
        let stock = VendorStockWrite {
            character_id: 1,
            npc_entity_id: 1_000_200,
            item_id: "ashen_iron_greatsword".into(),
            remaining: 2,
            restock_at: 1_900_000_900,
        };
        let seq = store.next_save_seq(1);
        assert!(store.commit_vendor_trade(&rec, seq, Some(&stock)).unwrap());
        drop(store);

        let reopened = SqliteStore::open(db_path.to_str().unwrap()).expect("v6 reopen");
        assert_eq!(
            reopened
                .load_vendor_stock(1, 1_000_200, "ashen_iron_greatsword")
                .unwrap(),
            Some(VendorStockState {
                remaining: 2,
                restock_at: 1_900_000_900
            })
        );
        assert_eq!(
            reopened
                .load_owned_character(1, 1)
                .await
                .unwrap()
                .unwrap()
                .gold,
            50
        );
        drop(reopened);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[tokio::test]
    async fn m18_v4_to_v5_migration_friends_and_guilds_persistence() {
        let dir =
            std::env::temp_dir().join(format!("aethervale_v4_to_v5_test_{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let db_path = dir.join("v4.db");

        // Seed a realistic user_version = 4 database with two characters.
        {
            let conn = Connection::open(&db_path).unwrap();
            conn.execute_batch(
                "PRAGMA foreign_keys = ON;
                CREATE TABLE accounts (
                    id            INTEGER PRIMARY KEY AUTOINCREMENT,
                    email         TEXT    NOT NULL,
                    email_lower   TEXT    NOT NULL UNIQUE,
                    password_hash TEXT    NOT NULL,
                    created_at    TEXT    NOT NULL DEFAULT (datetime('now'))
                );
                CREATE TABLE characters (
                    id            INTEGER PRIMARY KEY AUTOINCREMENT,
                    account_id    INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
                    name_lower    TEXT    NOT NULL UNIQUE,
                    name          TEXT    NOT NULL,
                    class_id      TEXT    NOT NULL DEFAULT 'warrior',
                    zone_id       INTEGER NOT NULL DEFAULT 1,
                    pos_x         REAL    NOT NULL DEFAULT 0.0,
                    pos_y         REAL    NOT NULL DEFAULT 0.0,
                    pos_z         REAL    NOT NULL DEFAULT 0.0,
                    yaw           REAL    NOT NULL DEFAULT 0.0,
                    hp            INTEGER NOT NULL DEFAULT 100,
                    max_hp        INTEGER NOT NULL DEFAULT 100,
                    level         INTEGER NOT NULL DEFAULT 1,
                    xp            INTEGER NOT NULL DEFAULT 0,
                    primary_color INTEGER NOT NULL DEFAULT 0,
                    accent_color  INTEGER NOT NULL DEFAULT 0,
                    gold          INTEGER NOT NULL DEFAULT 25,
                    updated_at    TEXT    NOT NULL DEFAULT (datetime('now'))
                );
                CREATE TABLE character_inventory (
                    character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
                    slot         INTEGER NOT NULL CHECK (slot >= 0 AND slot < 16),
                    item_id      TEXT    NOT NULL,
                    quantity     INTEGER NOT NULL CHECK (quantity >= 1),
                    PRIMARY KEY (character_id, slot)
                );
                CREATE TABLE character_equipment (
                    character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
                    equip_slot   TEXT    NOT NULL CHECK (equip_slot IN ('weapon','head','chest','trinket')),
                    item_id      TEXT    NOT NULL,
                    PRIMARY KEY (character_id, equip_slot)
                );
                CREATE TABLE character_quests (
                    character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
                    quest_id     TEXT    NOT NULL,
                    status       TEXT    NOT NULL,
                    progress     INTEGER NOT NULL DEFAULT 0,
                    updated_at   TEXT    NOT NULL,
                    PRIMARY KEY (character_id, quest_id)
                );
                INSERT INTO accounts (id, email, email_lower, password_hash)
                    VALUES (1, 'a@ex.com', 'a@ex.com', '$argon2id$h1');
                INSERT INTO characters (id, account_id, name_lower, name, class_id, level, gold)
                    VALUES (1, 1, 'alden', 'Alden', 'warrior', 3, 25),
                           (2, 1, 'lyra', 'Lyra', 'mage', 4, 30);
                PRAGMA user_version = 4;",
            )
            .unwrap();
        }

        // Open with SqliteStore: migrates v4 -> v5 idempotently.
        let store =
            SqliteStore::open(db_path.to_str().unwrap()).expect("v4 -> v5 migration succeeds");
        let _reopened =
            SqliteStore::open(db_path.to_str().unwrap()).expect("v5 reopen is idempotent");
        {
            let conn = Connection::open(&db_path).unwrap();
            let ver: i32 = conn
                .query_row("PRAGMA user_version;", [], |r| r.get(0))
                .unwrap();
            assert_eq!(ver, 6);
        }

        // Existing characters preserved.
        let alden = store
            .find_character_by_name("ALDEN".into())
            .await
            .unwrap()
            .expect("Alden preserved");
        assert_eq!(alden.id, 1);
        assert_eq!(alden.level, 3);

        // Friends CRUD + reverse lookup.
        assert!(store.add_friend(1, 2).await.unwrap());
        assert!(!store.add_friend(1, 2).await.unwrap()); // idempotent duplicate
        let friends = store.list_friends(1).await.unwrap();
        assert_eq!(friends.len(), 1);
        assert_eq!(friends[0].name, "Lyra");
        assert_eq!(store.list_reverse_friend_ids(2).await.unwrap(), vec![1]);

        // Guild CRUD + case-insensitive unique name + leadership transfer.
        let guild = store
            .create_guild("Silver Wardens".into(), 1)
            .await
            .expect("guild created");
        assert_eq!(guild.name, "Silver Wardens");
        assert_eq!(guild.members.len(), 1);
        assert_eq!(guild.members[0].rank, GuildRank::Leader);

        assert!(matches!(
            store.create_guild("silver wardens".into(), 2).await,
            Err(GuildCreateError::NameTaken)
        ));
        assert!(store
            .add_guild_member(guild.id, 2, GuildRank::Member)
            .await
            .unwrap());
        assert!(store
            .update_guild_member_rank(guild.id, 2, GuildRank::Officer)
            .await
            .unwrap());
        assert!(store
            .update_guild_motd(guild.id, "Welcome Wardens!".into())
            .await
            .unwrap());
        let loaded_g = store
            .load_guild_for_character(2)
            .await
            .unwrap()
            .expect("Lyra in guild");
        assert_eq!(loaded_g.motd, "Welcome Wardens!");
        assert_eq!(loaded_g.members.len(), 2);
        assert_eq!(loaded_g.members[1].rank, GuildRank::Officer);

        // Transfer leadership to Lyra and remove Alden.
        store
            .transfer_guild_leader(guild.id, 1, 2, true)
            .await
            .unwrap();
        let after_transfer = store.load_guild_by_id(guild.id).await.unwrap().unwrap();
        assert_eq!(after_transfer.leader_character_id, 2);
        assert_eq!(after_transfer.members.len(), 1);
        assert_eq!(after_transfer.members[0].rank, GuildRank::Leader);

        // Deleting character 2 cascades friends & guild_members.
        assert!(store.delete_character(1, 2).await.unwrap());
        assert!(store.list_friends(1).await.unwrap().is_empty());

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[tokio::test]
    async fn pragma_synchronous_is_full_and_save_seq_is_strictly_increasing() {
        let store = SqliteStore::open(":memory:").expect("open in-memory store");
        {
            let guard = store.conn.lock().unwrap();
            let sync_mode: i64 = guard
                .query_row("PRAGMA synchronous;", [], |r| r.get(0))
                .unwrap();
            // SQLite PRAGMA synchronous: 0 = OFF, 1 = NORMAL, 2 = FULL, 3 = EXTRA.
            assert_eq!(sync_mode, 2, "PRAGMA synchronous must be FULL (2)");
        }

        let acc = store
            .register_account(
                "seq@test.invalid".into(),
                "seq@test.invalid".into(),
                "hash".into(),
            )
            .await
            .unwrap();
        let ch = store
            .create_character(
                acc.id,
                "SeqHero".into(),
                CharacterClass::Warrior,
                CharacterAppearance::default(),
            )
            .await
            .unwrap();

        let mut rec = store
            .load_owned_character(acc.id, ch.character_id)
            .await
            .unwrap()
            .unwrap();
        // Unsequenced (seq = 0) must be rejected because stored save_seq == 0.
        rec.gold = 111;
        assert!(!store.commit_character(&rec, 0).unwrap());

        let seq1 = store.next_save_seq(rec.id);
        assert_eq!(seq1, 1);
        rec.gold = 222;
        assert!(store.commit_character(&rec, seq1).unwrap());

        // Reusing the same seq (seq1) or a lower seq must be rejected.
        rec.gold = 333;
        assert!(!store.commit_character(&rec, seq1).unwrap());
        assert!(!store.commit_character(&rec, seq1 - 1).unwrap());

        let loaded = store
            .load_owned_character(acc.id, ch.character_id)
            .await
            .unwrap()
            .unwrap();
        assert_eq!(loaded.gold, 222);
    }

    #[tokio::test]
    async fn commit_characters_is_atomic_on_stale_or_missing_member() {
        let store = SqliteStore::open(":memory:").expect("open in-memory store");
        let acc1 = store
            .register_account(
                "p1@test.invalid".into(),
                "p1@test.invalid".into(),
                "hash".into(),
            )
            .await
            .unwrap();
        let acc2 = store
            .register_account(
                "p2@test.invalid".into(),
                "p2@test.invalid".into(),
                "hash".into(),
            )
            .await
            .unwrap();
        let c1 = store
            .create_character(
                acc1.id,
                "PartyOne".into(),
                CharacterClass::Warrior,
                CharacterAppearance::default(),
            )
            .await
            .unwrap();
        let c2 = store
            .create_character(
                acc2.id,
                "PartyTwo".into(),
                CharacterClass::Mage,
                CharacterAppearance::default(),
            )
            .await
            .unwrap();

        let mut r1 = store
            .load_owned_character(acc1.id, c1.character_id)
            .await
            .unwrap()
            .unwrap();
        let mut r2 = store
            .load_owned_character(acc2.id, c2.character_id)
            .await
            .unwrap()
            .unwrap();

        // Advance r2's save_seq so a stale seq for r2 will fail the multi-character tx.
        let r2_live_seq = store.next_save_seq(r2.id);
        r2.gold = 10;
        assert!(store.commit_character(&r2, r2_live_seq).unwrap());

        r1.gold = 50;
        r2.gold = 60;
        let r1_seq = store.next_save_seq(r1.id);
        // Pass stale seq (r2_live_seq) for r2 -> whole tx must roll back, including r1!
        assert!(!store
            .commit_characters(&[(r1.clone(), r1_seq), (r2.clone(), r2_live_seq)])
            .unwrap());

        let db1 = store
            .load_owned_character(acc1.id, c1.character_id)
            .await
            .unwrap()
            .unwrap();
        let db2 = store
            .load_owned_character(acc2.id, c2.character_id)
            .await
            .unwrap()
            .unwrap();
        assert_eq!(
            db1.gold, 0,
            "first character must roll back when second fails"
        );
        assert_eq!(db2.gold, 10);

        // Now with fresh sequences for both, both commit atomically.
        let r1_seq2 = store.next_save_seq(r1.id);
        let r2_seq2 = store.next_save_seq(r2.id);
        assert!(store
            .commit_characters(&[(r1.clone(), r1_seq2), (r2.clone(), r2_seq2)])
            .unwrap());
        assert_eq!(
            store
                .load_owned_character(acc1.id, c1.character_id)
                .await
                .unwrap()
                .unwrap()
                .gold,
            50
        );
        assert_eq!(
            store
                .load_owned_character(acc2.id, c2.character_id)
                .await
                .unwrap()
                .unwrap()
                .gold,
            60
        );
    }

    #[tokio::test]
    async fn commit_guild_create_is_atomic_with_gold_deduction() {
        let store = SqliteStore::open(":memory:").expect("open in-memory store");
        let acc = store
            .register_account(
                "g@test.invalid".into(),
                "g@test.invalid".into(),
                "hash".into(),
            )
            .await
            .unwrap();
        let ch = store
            .create_character(
                acc.id,
                "Founder".into(),
                CharacterClass::Warrior,
                CharacterAppearance::default(),
            )
            .await
            .unwrap();
        let mut rec = store
            .load_owned_character(acc.id, ch.character_id)
            .await
            .unwrap()
            .unwrap();
        rec.gold = 200;
        let init_seq = store.next_save_seq(rec.id);
        assert!(store.commit_character(&rec, init_seq).unwrap());

        // Stale seq must roll back guild creation too!
        let mut proposed = rec.clone();
        proposed.gold = 100;
        let err = store
            .commit_guild_create("Bronze Dawn".into(), proposed.clone(), init_seq)
            .await
            .unwrap_err();
        assert!(matches!(err, GuildCreateError::Persistence(_)));
        assert!(store
            .load_guild_for_character(rec.id)
            .await
            .unwrap()
            .is_none());
        assert_eq!(
            store
                .load_owned_character(acc.id, rec.id)
                .await
                .unwrap()
                .unwrap()
                .gold,
            200
        );

        // Fresh seq commits guild + gold deduction together.
        let seq = store.next_save_seq(rec.id);
        let guild = store
            .commit_guild_create("Bronze Dawn".into(), proposed, seq)
            .await
            .unwrap();
        assert_eq!(guild.name, "Bronze Dawn");
        assert_eq!(
            store
                .load_owned_character(acc.id, rec.id)
                .await
                .unwrap()
                .unwrap()
                .gold,
            100
        );
    }

    #[test]
    fn sqlite_commit_timing_logs_slow_commits_as_warnings_and_fast_ones_as_debug() {
        use std::time::Duration;
        use tracing::field::{Field, Visit};
        use tracing_subscriber::prelude::*;

        #[derive(Default)]
        struct Fields(BTreeMap<String, String>);
        impl Visit for Fields {
            fn record_debug(&mut self, field: &Field, value: &dyn std::fmt::Debug) {
                self.0
                    .insert(field.name().to_string(), format!("{value:?}"));
            }
        }

        type Events = Arc<Mutex<Vec<(tracing::Level, BTreeMap<String, String>)>>>;
        struct Capture(Events);
        impl<S: tracing::Subscriber> tracing_subscriber::Layer<S> for Capture {
            fn on_event(
                &self,
                event: &tracing::Event<'_>,
                _ctx: tracing_subscriber::layer::Context<'_, S>,
            ) {
                let mut fields = Fields::default();
                event.record(&mut fields);
                self.0
                    .lock()
                    .unwrap()
                    .push((*event.metadata().level(), fields.0));
            }
        }

        let events: Events = Arc::new(Mutex::new(Vec::new()));
        let subscriber = tracing_subscriber::registry().with(Capture(Arc::clone(&events)));
        tracing::subscriber::with_default(subscriber, || {
            log_commit_timing("save_character", Duration::from_millis(SLOW_COMMIT_WARN_MS));
            log_commit_timing(
                "commit_characters",
                Duration::from_millis(SLOW_COMMIT_WARN_MS) + Duration::from_micros(1),
            );
            let mut conn = Connection::open_in_memory().unwrap();
            conn.execute_batch("CREATE TABLE timing_test (id INTEGER);")
                .unwrap();
            let tx = conn.transaction().unwrap();
            tx.execute("INSERT INTO timing_test (id) VALUES (1)", [])
                .unwrap();
            timed_sqlite_commit("actual_commit", || tx.commit()).unwrap();
            let count: i64 = conn
                .query_row("SELECT COUNT(*) FROM timing_test", [], |r| r.get(0))
                .unwrap();
            assert_eq!(count, 1);

            let failure: Result<(), &str> =
                timed_sqlite_commit("failed_commit", || Err("commit failed"));
            assert_eq!(failure, Err("commit failed"));
        });

        let events = events.lock().unwrap();
        assert_eq!(events.len(), 4, "{events:?}");
        for ((level, fields), (expected_level, operation)) in events.iter().zip([
            (tracing::Level::DEBUG, "save_character"),
            (tracing::Level::WARN, "commit_characters"),
            (tracing::Level::DEBUG, "actual_commit"),
            (tracing::Level::DEBUG, "failed_commit"),
        ]) {
            assert_eq!(*level, expected_level);
            assert_eq!(fields.get("operation").unwrap(), &format!("{operation:?}"));
            assert!(fields.contains_key("duration_ms"));
        }
    }
}
