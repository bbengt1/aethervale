//! Account & character persistence boundary (ADR-0003 & ADR-0005).
//!
//! Defines the pluggable async `AccountStore` and `CharacterStore` traits and
//! their Milestone 4 embedded SQLite implementation (`SqliteStore`, WAL mode,
//! `PRAGMA foreign_keys = ON`, `PRAGMA user_version = 1` migration, all disk
//! I/O executed via `tokio::task::spawn_blocking` off the 20 Hz tick loop).

use crate::items::{compute_character_stats, lookup_item};
use crate::protocol::{
    normalize_yaw, BagSlotEntry, CharacterAppearance, CharacterClass, CharacterSummary, EquipSlot,
    EquipmentLoadout, GuildRank, QuestStatus, BAG_CAPACITY, MAX_CHARACTERS_PER_ACCOUNT, MAX_GOLD,
    PLAYER_START_LEVEL, STARTER_ZONE_ID,
};

/// Current SQLite `PRAGMA user_version` supported by this server binary (ADR-0023 §9).
pub const CURRENT_SCHEMA_VERSION: i32 = 7;

/// Retention period for closed mail (7 days, ADR-0023 §9).
pub const CLOSED_MAIL_RETENTION_SECS: i64 = 7 * 86_400;

/// Retention period for `economy_operations` (`request_id`), `economy_ledger`, and closed auctions (30 days, ADR-0023 §3.4 & §9).
pub const ECONOMY_RETENTION_SECS: i64 = 30 * 86_400;
use crate::quests::{lookup_quest, PersistedQuestState};
use crate::terrain::{HeightmapTerrain, TerrainSampler};
use rusqlite::{params, Connection, ErrorCode as SqliteErrorCode, OptionalExtension};
use std::collections::BTreeMap;
use std::future::Future;
use std::path::Path;
use std::pin::Pin;
use std::sync::{Arc, Mutex};

mod mail;
mod save_chain;
pub use mail::*;
pub use save_chain::EconomyInFlight;
use save_chain::{Chain, ChainGuard, SaveChains, SharedChains, WriteContext};
pub use save_chain::{RestoreMemory, SaveTicket};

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
    pub fn sanitized_with_terrain(self, terrain: &dyn TerrainSampler) -> Self {
        let deferred = DeferredSqliteLogs::default();
        self.sanitized_with_terrain_deferred(terrain, &deferred.sink())
    }

    pub(super) fn sanitized_deferred(self, logs: &DeferredLogSink) -> Self {
        self.sanitized_with_terrain_deferred(HeightmapTerrain::zone_1(), logs)
    }

    fn sanitized_with_terrain_deferred(
        mut self,
        terrain: &dyn TerrainSampler,
        logs: &DeferredLogSink,
    ) -> Self {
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
                logs.push(DeferredSqliteLog::UnknownPersistedBagItem {
                    character_id: self.id,
                    item_id: entry.item_id,
                });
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
                    logs.push(DeferredSqliteLog::InvalidPersistedEquipmentItem {
                        character_id: self.id,
                        equip_slot: slot.as_str(),
                        item_id: bad,
                    });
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
                logs.push(DeferredSqliteLog::UnknownPersistedQuest {
                    character_id: self.id,
                    quest_id,
                });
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
        // Corridor positions outside the core bounds are valid (ADR-0023 §8).
        let (cx, cz) = crate::zone_links::zone_links().clamp_saved(
            self.zone_id,
            f64::from(self.pos_x),
            f64::from(self.pos_z),
        );
        self.pos_x = cx as f32;
        self.pos_z = cz as f32;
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
    /// A queued write was dropped before running because an earlier economy
    /// commit was discarded.
    DroppedSave {
        character_id: i64,
        seq: i64,
    },
    /// The character write was skipped: the sequence was not newer than the
    /// stored one, or the character row does not exist for this account.
    StaleSave {
        character_id: i64,
        seq: i64,
        base_seq: Option<i64>,
        stored_seq: Option<i64>,
    },
    /// Database migration aborted (e.g., out-of-range gold during v6 -> v7).
    Migration(String),
    /// Database `PRAGMA user_version` is newer than this binary supports.
    UnsupportedSchemaVersion {
        found: i32,
        max_supported: i32,
    },
}

impl std::fmt::Display for PersistenceError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Io(e) => write!(f, "persistence I/O error: {e}"),
            Self::Sqlite(e) => write!(f, "sqlite error: {e}"),
            Self::Join(msg) => write!(f, "persistence task join error: {msg}"),
            Self::DroppedSave { character_id, seq } => write!(
                f,
                "character {character_id} save sequence {seq} was dropped after a discarded economy commit"
            ),
            Self::StaleSave { character_id, seq, .. } => write!(
                f,
                "character save skipped: character {character_id} save sequence {seq} is stale or the character is missing"
            ),
            Self::Migration(msg) => write!(f, "database migration failed: {msg}"),
            Self::UnsupportedSchemaVersion {
                found,
                max_supported,
            } => write!(
                f,
                "database schema version {found} is newer than supported version {max_supported}"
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

/// Result of tombstoning/deleting a character (`ADR-0023 §9`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum CharacterDeleteResult {
    /// Character was tombstoned and its destroyed assets recorded in the ledger.
    Deleted,
    /// Character was not found, already deleted, or owned by another account.
    NotFound,
    /// Deletion blocked because the character has active auctions or open mail with assets.
    HasEconomyAssets,
}

/// One asset-transfer entry written to `economy_ledger` (`ADR-0023 §9`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct EconomyLedgerEntry {
    pub from_location: String,
    pub to_location: String,
    /// `"gold"` or `"item:<item_id>"`.
    pub asset: String,
    pub quantity: u32,
}

/// One character row update inside an `EconomyCommit`.
#[derive(Debug, Clone)]
pub struct EconomyCharacterWrite {
    pub record: CharacterRecord,
    pub seq: i64,
    /// Stored save_seq this write was built from. The row is updated only if
    /// its current save_seq still equals this base.
    pub base_seq: i64,
    pub vendor_stock: Option<VendorStockWrite>,
}

/// Shared atomic economy transaction (`ADR-0023 §3.1, §3.4`).
///
/// Later trade, mail, and auction-house work (#218, #219) builds on this API.
#[derive(Debug, Clone)]
pub struct EconomyCommit {
    pub actor_character_id: Option<i64>,
    pub request_id: Option<String>,
    pub kind: String,
    pub payload: String,
    pub result_json: String,
    pub now_unix: i64,
    pub characters: Vec<EconomyCharacterWrite>,
    pub ledger: Vec<EconomyLedgerEntry>,
}

/// Additional per-actor idempotency operation recorded inside the same
/// SQLite transaction as a multi-character `EconomyCommit` (e.g. both sides
/// of a direct trade settlement).
#[derive(Debug, Clone)]
pub struct EconomyExtraOperation {
    pub actor_character_id: i64,
    pub request_id: String,
    pub kind: String,
    pub payload: String,
    pub result_json: String,
}

/// System mail inserted inside the same SQLite transaction as an `EconomyCommit`
/// (e.g. excess party loot gold over `MAX_GOLD`, ADR-0023 §3.2 / #218).
#[derive(Debug, Clone)]
pub struct SystemMailInsert {
    pub recipient_id: i64,
    pub subject: String,
    pub body: String,
    pub gold: u32,
    pub items: Vec<(String, u32)>,
    pub source_key: String,
    pub ledger_from: String,
}

/// Outcome of `CharacterStore::commit_economy`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum EconomyCommitOutcome {
    /// Committed atomically in SQLite; returns the new `economy_operations.id`.
    Committed { operation_id: i64 },
    /// Idempotent replay: same `(actor_character_id, request_id)` and identical `payload`.
    /// No state was modified; returns the stored `result_json`.
    Replayed {
        operation_id: i64,
        result_json: String,
    },
    /// Conflicting replay: same `(actor_character_id, request_id)` with a different `payload`.
    ConflictingRequestId,
    /// A character write was skipped (stale `save_seq` or missing/tombstoned character).
    /// Entire transaction was rolled back.
    StaleSave,
    /// A character's gold exceeded `MAX_GOLD` (9,999,999). Transaction rolled back.
    GoldCap,
}

/// Row counts removed by `CharacterStore::purge_expired_economy_records`.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct PurgeStats {
    pub closed_mail_purged: usize,
    pub operations_purged: usize,
    pub closed_auctions_purged: usize,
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

    /// Deletes (tombstones) a character owned by `account_id`, rejecting deletion
    /// with `HasEconomyAssets` when active auctions or open mail with assets exist
    /// (`ADR-0023 §9`).
    fn delete_character_checked<'a>(
        &'a self,
        account_id: i64,
        character_id: i64,
    ) -> BoxFuture<'a, Result<CharacterDeleteResult, PersistenceError>>;

    /// Deletes a character owned by `account_id`. Returns `Ok(true)` if a row was
    /// deleted, or `Ok(false)` if not found / owned by another account (no IDOR).
    fn delete_character<'a>(
        &'a self,
        account_id: i64,
        character_id: i64,
    ) -> BoxFuture<'a, Result<bool, PersistenceError>> {
        Box::pin(async move {
            Ok(matches!(
                self.delete_character_checked(account_id, character_id)
                    .await?,
                CharacterDeleteResult::Deleted
            ))
        })
    }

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

    /// In-memory sequence of the snapshot captured when next_save_seq handed out seq.
    fn allocated_save_base(&self, character_id: i64, seq: i64) -> Option<i64> {
        let _ = (character_id, seq);
        None
    }

    /// Registers a background snapshot so later writes apply it first, in order.
    fn queue_background_save(&self, record: CharacterRecord) -> i64 {
        self.next_save_seq(record.id)
    }

    /// Cancels a write that failed before reaching the underlying store.
    fn abort_save(&self, character_id: i64, seq: i64) {
        let _ = (character_id, seq);
    }

    /// Retains a snapshot when a wrapper simulates a storage failure.
    fn retain_failed_save(&self, record: CharacterRecord, seq: i64) {
        self.abort_save(record.id, seq);
    }

    /// Allocates a write and captures its identity atomically.
    fn allocate_tracked_save(&self, character_id: i64) -> SaveTicket {
        SaveTicket::untracked(self.next_save_seq(character_id))
    }

    /// Registers a background snapshot and captures its identity atomically.
    fn queue_tracked_save(&self, record: CharacterRecord) -> SaveTicket {
        SaveTicket::untracked(self.queue_background_save(record))
    }

    /// Writes only if this exact allocation has not been dropped.
    fn save_tracked<'a>(
        &'a self,
        record: CharacterRecord,
        ticket: SaveTicket,
    ) -> BoxFuture<'a, Result<(), PersistenceError>> {
        self.save_seq(record, ticket.seq())
    }

    /// Completes the fresh save replacing a dropped write.
    fn finish_recovered_save<'a>(
        &'a self,
        ticket: SaveTicket,
    ) -> BoxFuture<'a, Result<(), PersistenceError>> {
        let (replacement, record) = match ticket.replacement() {
            Some(value) => value,
            None => {
                return Box::pin(async {
                    Err(PersistenceError::Io(std::io::Error::other(
                        "dropped save has no replacement",
                    )))
                })
            }
        };
        self.save_seq(record, replacement.seq())
    }

    /// Whether an economy commit for this character is currently in flight.
    /// Ordinary character saves and autosaves are excluded.
    fn economy_in_flight(&self, character_id: i64) -> bool {
        let _ = character_id;
        false
    }

    fn begin_economy_in_flight(&self, _character_ids: &[i64]) -> Option<EconomyInFlight> {
        None
    }

    /// Reads a pending restoration without consuming it.
    fn peek_restored_memory(&self, character_id: i64) -> Option<RestoreMemory> {
        let _ = character_id;
        None
    }

    /// Takes memory restored after an economy commit discarded queued writes.
    fn take_restored_memory(&self, character_id: i64) -> Option<RestoreMemory> {
        let _ = character_id;
        None
    }

    /// Starts a new session from the state currently stored for a character.
    fn reset_save_chain(&self, character_id: i64) -> Result<(), PersistenceError> {
        let _ = character_id;
        Ok(())
    }

    /// Persists an existing character's state by `record.id` only if `seq` is
    /// strictly greater than the stored `save_seq`.
    ///
    /// Returns OK only when this snapshot was committed. If the stored sequence
    /// is equal or newer, or the character is missing, returns
    /// [`PersistenceError::StaleSave`] and leaves SQLite unchanged. Callers must
    /// discard a skipped final save and release its barrier.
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

    /// Commits an atomic multi-character economy transaction with `request_id`
    /// idempotency, `MAX_GOLD` checks, `save_seq` enforcement, and ledger rows
    /// (`ADR-0023 §3.1, §3.4`).
    fn commit_economy(
        &self,
        commit: &EconomyCommit,
    ) -> Result<EconomyCommitOutcome, PersistenceError>;

    /// Commits an atomic multi-character economy transaction with optional
    /// additional per-actor idempotency operations and in-transaction system mails.
    fn commit_economy_extended(
        &self,
        commit: &EconomyCommit,
        extra_operations: &[EconomyExtraOperation],
        system_mails: &[SystemMailInsert],
    ) -> Result<EconomyCommitOutcome, PersistenceError> {
        let _ = (extra_operations, system_mails);
        self.commit_economy(commit)
    }

    /// Returns unread and open mail counts for `recipient_id`.
    fn mail_counts(&self, recipient_id: i64) -> Result<MailCounts, PersistenceError> {
        let _ = recipient_id;
        Ok(MailCounts::default())
    }

    /// Lists one page (up to 10 rows) of open mail for `recipient_id`.
    fn list_mail(&self, recipient_id: i64, page: u32) -> Result<MailListPage, PersistenceError> {
        let _ = (recipient_id, page);
        Ok(MailListPage {
            total_count: 0,
            mails: Vec::new(),
        })
    }

    /// Reads an open mail owned by `recipient_id` and marks it read.
    fn read_mail(
        &self,
        recipient_id: i64,
        mail_id: i64,
    ) -> Result<Option<MailDetailRow>, PersistenceError> {
        let _ = (recipient_id, mail_id);
        Ok(None)
    }

    /// Reads an open mail owned by `recipient_id` without marking it read.
    fn peek_open_mail(
        &self,
        recipient_id: i64,
        mail_id: i64,
    ) -> Result<Option<MailDetailRow>, PersistenceError> {
        let _ = (recipient_id, mail_id);
        Ok(None)
    }

    /// Commits an atomic `MailSend` transaction (sender CAS write + mail + ledger).
    fn commit_mail_send(&self, req: &MailSendRequest) -> Result<MailSendOutcome, PersistenceError> {
        let _ = req;
        Err(PersistenceError::Io(std::io::Error::other(
            "mail_send unsupported on this store",
        )))
    }

    /// Commits an atomic `MailClaim` transaction (mail claimed + recipient CAS write + ledger).
    fn commit_mail_claim(
        &self,
        req: &MailClaimRequest,
    ) -> Result<MailClaimOutcome, PersistenceError> {
        let _ = req;
        Err(PersistenceError::Io(std::io::Error::other(
            "mail_claim unsupported on this store",
        )))
    }

    /// Commits an atomic `MailReturn` transaction.
    fn commit_mail_return(
        &self,
        actor_id: i64,
        mail_id: i64,
        request_id: &str,
        payload: &str,
        now_unix: i64,
    ) -> Result<MailReturnOutcome, PersistenceError> {
        let _ = (actor_id, mail_id, request_id, payload, now_unix);
        Err(PersistenceError::Io(std::io::Error::other(
            "mail_return unsupported on this store",
        )))
    }

    /// Commits an atomic `MailDelete` transaction for asset-free mail.
    fn commit_mail_delete(
        &self,
        actor_id: i64,
        mail_id: i64,
        request_id: &str,
        payload: &str,
        now_unix: i64,
    ) -> Result<MailDeleteOutcome, PersistenceError> {
        let _ = (actor_id, mail_id, request_id, payload, now_unix);
        Err(PersistenceError::Io(std::io::Error::other(
            "mail_delete unsupported on this store",
        )))
    }

    /// Processes up to `batch_limit` expired open player mails at `now_unix`.
    fn process_expired_mail(
        &self,
        now_unix: i64,
        batch_limit: usize,
    ) -> Result<MailExpiryResult, PersistenceError> {
        let _ = (now_unix, batch_limit);
        Ok(MailExpiryResult::default())
    }

    /// Returns the full list of character names blocked by this character, sorted by name.
    fn list_mail_blocks(&self, character_id: i64) -> Result<Vec<String>, PersistenceError> {
        let _ = character_id;
        Ok(Vec::new())
    }

    /// Adds or removes a mail block entry.
    fn set_mail_block(
        &self,
        character_id: i64,
        target_name_lower: &str,
        blocked: bool,
    ) -> Result<MailBlockOutcome, PersistenceError> {
        let _ = (character_id, target_name_lower, blocked);
        Ok(MailBlockOutcome::TargetNotFound)
    }

    /// Looks up a previously committed `(actor_character_id, request_id)` for
    /// idempotency replay before re-validating live state (ADR-0023 §3.1, D3).
    /// Returns `Ok(None)` if unseen, `Ok(Some(Replayed { .. }))` if `payload`
    /// matches, or `Ok(Some(ConflictingRequestId))` if `payload` differs.
    fn lookup_economy_request(
        &self,
        actor_character_id: i64,
        request_id: &str,
        payload: &str,
    ) -> Result<Option<EconomyCommitOutcome>, PersistenceError> {
        let _ = (actor_character_id, request_id, payload);
        Ok(None)
    }

    /// Purges expired closed mail (>7 days) and expired economy operations,
    /// ledger entries, and closed auctions (>30 days) (`ADR-0023 §9`).
    fn purge_expired_economy_records(&self, now_unix: i64) -> Result<PurgeStats, PersistenceError> {
        let _ = now_unix;
        Ok(PurgeStats::default())
    }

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
    /// Per-character in-memory chain of assigned snapshots.
    save_chains: SharedChains,
}

/// Backwards-compatible alias for `SqliteStore`.
pub type SqliteCharacterStore = SqliteStore;

#[cfg(test)]
impl SqliteStore {
    /// Runs fixture SQL (for example, to make a trade's commit fail) in tests.
    pub(crate) fn test_recovery_rows(&self) -> Vec<(i64, i64, i64)> {
        let conn = lock_sqlite(&self.conn);
        let mut stmt = conn
            .prepare("SELECT gold, save_seq, items FROM recovery_log ORDER BY rowid")
            .unwrap();
        stmt.query_map([], |r| Ok((r.get(0)?, r.get(1)?, r.get(2)?)))
            .unwrap()
            .map(Result::unwrap)
            .collect()
    }

    pub(crate) fn test_sql(&self, sql: &str) {
        lock_sqlite(&self.conn).execute_batch(sql).unwrap();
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
        let mut conn = if path == ":memory:" {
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

        let file_path = if path == ":memory:" {
            None
        } else {
            Some(Path::new(path))
        };
        Self::migrate(&mut conn, file_path)?;

        Ok(Self {
            conn: Arc::new(Mutex::new(conn)),
            save_chains: Arc::new(Mutex::new(SaveChains::default())),
        })
    }

    /// Returns the pre-v7 backup path for a file-backed database.
    pub fn pre_v7_backup_path(db_path: &Path) -> std::path::PathBuf {
        let mut s = db_path.as_os_str().to_os_string();
        s.push(".pre-v7.bak");
        std::path::PathBuf::from(s)
    }

    /// Copies the live SQLite database to `dst_path` using SQLite's online backup API.
    pub fn backup_to(&self, dst_path: &Path) -> Result<(), PersistenceError> {
        let guard = lock_sqlite(&self.conn);
        backup_connection_to(&guard, dst_path)
    }

    /// Idempotent `PRAGMA user_version` migration (ADR-0005).
    ///
    /// When `user_version == 0`, any pre-M4 `characters` table without an
    /// `account_id` column is renamed to `legacy_characters` (preserving all
    /// M2/M3 rows with zero data loss), then `accounts` and the new
    /// account-owned `characters` table are created and `user_version` is set to 1.
    fn migrate(conn: &mut Connection, db_path: Option<&Path>) -> Result<(), PersistenceError> {
        let mut user_version: i32 = conn.query_row("PRAGMA user_version;", [], |row| row.get(0))?;
        if user_version > CURRENT_SCHEMA_VERSION {
            return Err(PersistenceError::UnsupportedSchemaVersion {
                found: user_version,
                max_supported: CURRENT_SCHEMA_VERSION,
            });
        }

        // Back up an existing file-backed database with SQLite's backup API
        // before running any migration that upgrades to v7 (ADR-0023 §9).
        if user_version > 0 && user_version < CURRENT_SCHEMA_VERSION {
            if let Some(path) = db_path {
                let backup_path = Self::pre_v7_backup_path(path);
                backup_connection_to(conn, &backup_path)?;
                tracing::info!(
                    from_version = user_version,
                    backup = %backup_path.display(),
                    "created pre-v7 SQLite backup"
                );
            }
        }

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

        // v7 (M20.1b, Protocol v12, ADR-0023 §9): character tombstones,
        // economy_operations (idempotency), auctions, mail, mail_attachments,
        // mail_blocks, economy_ledger, and character gold bounds triggers.
        let user_version: i32 = conn.query_row("PRAGMA user_version;", [], |row| row.get(0))?;
        if user_version < 7 {
            let tx = conn.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;

            // Abort cleanly without changing any balances if any character has
            // non-integer or out-of-range gold (0..=9,999,999; F1 / ADR-0023 §9).
            let bad_ids: Vec<i64> = {
                let mut stmt = tx.prepare(
                    "SELECT id FROM characters
                     WHERE typeof(gold) <> 'integer' OR gold < 0 OR gold > 9999999
                     ORDER BY id ASC",
                )?;
                let ids = stmt
                    .query_map([], |row| row.get::<_, i64>(0))?
                    .collect::<Result<Vec<_>, _>>()?;
                ids
            };
            if !bad_ids.is_empty() {
                tracing::error!(
                    character_ids = ?bad_ids,
                    "aborting v6->v7 migration: character gold out of bounds (0..=9999999)"
                );
                return Err(PersistenceError::Migration(format!(
                    "characters with invalid gold (must be integer in 0..=9999999): {bad_ids:?}"
                )));
            }

            let has_deleted_at: bool = {
                let mut stmt = tx.prepare("PRAGMA table_info(characters)")?;
                let cols: Vec<String> = stmt
                    .query_map([], |row| row.get::<_, String>(1))?
                    .collect::<Result<Vec<_>, _>>()?;
                cols.iter().any(|c| c == "deleted_at")
            };
            if !has_deleted_at {
                tx.execute_batch("ALTER TABLE characters ADD COLUMN deleted_at INTEGER;")?;
            }

            tx.execute_batch(
                "CREATE TABLE IF NOT EXISTS economy_operations (
                  id INTEGER PRIMARY KEY AUTOINCREMENT,
                  actor_character_id INTEGER REFERENCES characters(id),
                  request_id TEXT,
                  kind TEXT NOT NULL,
                  payload TEXT NOT NULL,
                  result_json TEXT NOT NULL,
                  created_at INTEGER NOT NULL,
                  UNIQUE(actor_character_id, request_id)
                );

                CREATE TABLE IF NOT EXISTS auctions (
                  id INTEGER PRIMARY KEY AUTOINCREMENT,
                  seller_id INTEGER NOT NULL REFERENCES characters(id),
                  item_id TEXT NOT NULL,
                  quantity INTEGER NOT NULL CHECK(typeof(quantity)='integer' AND quantity BETWEEN 1 AND 200),
                  start_bid INTEGER NOT NULL CHECK(typeof(start_bid)='integer' AND start_bid BETWEEN 1 AND 9999999),
                  buyout INTEGER CHECK(buyout IS NULL OR (typeof(buyout)='integer' AND buyout BETWEEN start_bid AND 9999999)),
                  deposit INTEGER NOT NULL CHECK(typeof(deposit)='integer' AND deposit BETWEEN 1 AND 9999999),
                  current_bid INTEGER CHECK(current_bid IS NULL OR (typeof(current_bid)='integer' AND current_bid BETWEEN 1 AND 9999999)),
                  highest_bidder_id INTEGER REFERENCES characters(id),
                  version INTEGER NOT NULL DEFAULT 1,
                  status TEXT NOT NULL CHECK(status IN ('active','sold','expired','cancelled')),
                  created_at INTEGER NOT NULL,
                  expires_at INTEGER NOT NULL,
                  closed_at INTEGER,
                  CHECK((current_bid IS NULL) = (highest_bidder_id IS NULL))
                );
                CREATE INDEX IF NOT EXISTS idx_auctions_active_expiry ON auctions(status, expires_at, id);
                CREATE INDEX IF NOT EXISTS idx_auctions_seller ON auctions(seller_id, status);

                CREATE TABLE IF NOT EXISTS mail (
                  id INTEGER PRIMARY KEY AUTOINCREMENT,
                  recipient_id INTEGER NOT NULL REFERENCES characters(id),
                  sender_id INTEGER REFERENCES characters(id),
                  kind TEXT NOT NULL CHECK(kind IN ('player','returned','system')),
                  subject TEXT NOT NULL,
                  body TEXT NOT NULL DEFAULT '',
                  gold INTEGER NOT NULL DEFAULT 0 CHECK(typeof(gold)='integer' AND gold BETWEEN 0 AND 9999999),
                  source_key TEXT NOT NULL UNIQUE,
                  auction_id INTEGER REFERENCES auctions(id),
                  returned_from_id INTEGER UNIQUE REFERENCES mail(id),
                  status TEXT NOT NULL CHECK(status IN ('open','claimed','returned','closed')),
                  is_read INTEGER NOT NULL DEFAULT 0 CHECK(is_read IN (0,1)),
                  created_at INTEGER NOT NULL,
                  expires_at INTEGER NOT NULL
                );
                CREATE INDEX IF NOT EXISTS idx_mail_recipient ON mail(recipient_id, status, id);
                CREATE INDEX IF NOT EXISTS idx_mail_sender ON mail(sender_id, status);
                CREATE INDEX IF NOT EXISTS idx_mail_expiry ON mail(status, expires_at);

                CREATE TABLE IF NOT EXISTS mail_attachments (
                  mail_id INTEGER NOT NULL REFERENCES mail(id),
                  attachment_index INTEGER NOT NULL CHECK(attachment_index BETWEEN 0 AND 4),
                  item_id TEXT NOT NULL,
                  quantity INTEGER NOT NULL CHECK(typeof(quantity)='integer' AND quantity BETWEEN 1 AND 200),
                  PRIMARY KEY(mail_id, attachment_index)
                );

                CREATE TABLE IF NOT EXISTS mail_blocks (
                  character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
                  blocked_character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
                  PRIMARY KEY(character_id, blocked_character_id),
                  CHECK(character_id <> blocked_character_id)
                );

                CREATE TABLE IF NOT EXISTS economy_ledger (
                  id INTEGER PRIMARY KEY AUTOINCREMENT,
                  operation_id INTEGER NOT NULL REFERENCES economy_operations(id),
                  from_location TEXT NOT NULL,
                  to_location TEXT NOT NULL,
                  asset TEXT NOT NULL,
                  quantity INTEGER NOT NULL CHECK(typeof(quantity)='integer' AND quantity > 0)
                );
                CREATE INDEX IF NOT EXISTS idx_economy_ledger_operation ON economy_ledger(operation_id);

                CREATE TRIGGER IF NOT EXISTS characters_gold_insert_check BEFORE INSERT ON characters
                WHEN typeof(NEW.gold) <> 'integer' OR NEW.gold < 0 OR NEW.gold > 9999999
                BEGIN SELECT RAISE(ABORT, 'gold_cap'); END;

                CREATE TRIGGER IF NOT EXISTS characters_gold_update_check BEFORE UPDATE OF gold ON characters
                WHEN typeof(NEW.gold) <> 'integer' OR NEW.gold < 0 OR NEW.gold > 9999999
                BEGIN SELECT RAISE(ABORT, 'gold_cap'); END;

                PRAGMA user_version = 7;",
            )?;
            timed_sqlite_commit("migration_v7", || tx.commit())?;
        }

        Ok(())
    }
}

/// Copies `src` into a new SQLite file at `dst_path` using SQLite's backup API.
fn backup_connection_to(src: &Connection, dst_path: &Path) -> Result<(), PersistenceError> {
    if let Some(parent) = dst_path.parent() {
        if !parent.as_os_str().is_empty() {
            std::fs::create_dir_all(parent)?;
        }
    }
    if dst_path.exists() {
        std::fs::remove_file(dst_path)?;
    }
    let mut dst = Connection::open(dst_path)?;
    let backup = rusqlite::backup::Backup::new(src, &mut dst)?;
    backup.run_to_completion(100, std::time::Duration::from_millis(5), None)?;
    Ok(())
}

fn read_stored_save_seq(conn: &Connection, id: i64) -> Result<Option<i64>, PersistenceError> {
    Ok(conn
        .query_row(
            "SELECT save_seq FROM characters WHERE id = ?1",
            params![id],
            |row| row.get::<_, i64>(0),
        )
        .optional()?)
}

/// Acquires SQLite only after earlier writes for every affected character have
/// finished. Registered background snapshots and retained storage failures are
/// applied first, in version order. Other unfinished predecessors are awaited.
fn lock_ordered_writes<'a>(
    conn: &'a Mutex<Connection>,
    chains: &SharedChains,
    writes: &[(i64, i64)],
) -> Result<SqliteGuard<'a>, PersistenceError> {
    loop {
        let mut guard = lock_sqlite(conn);
        if let Some((character_id, seq)) = save_chain::active_cancelled() {
            return Err(PersistenceError::DroppedSave { character_id, seq });
        }
        enum Action {
            Ready,
            Wait,
            Apply(i64, i64, Box<CharacterRecord>),
        }
        let action = {
            let c = chains.lock().expect("save chain mutex poisoned");
            let mut action = Action::Ready;
            'outer: for &(id, seq) in writes {
                if let Some(chain) = c.chars.get(&id) {
                    for (&prev, node) in chain.nodes.range(..seq) {
                        match node.state {
                            save_chain::NodeState::Retry => {
                                if let Some(record) = &node.retained {
                                    action = Action::Apply(id, prev, Box::new(record.clone()));
                                    break 'outer;
                                }
                            }
                            save_chain::NodeState::Pending => {
                                if let Some(record) = &node.queued {
                                    action = Action::Apply(id, prev, Box::new(record.clone()));
                                } else {
                                    action = Action::Wait;
                                }
                                break 'outer;
                            }
                            save_chain::NodeState::Committed | save_chain::NodeState::Discarded => {
                            }
                        }
                    }
                }
            }
            action
        };
        match action {
            Action::Ready => return Ok(guard),
            Action::Apply(id, seq, record) => {
                let chain_guard = ChainGuard::internal(chains, id, seq);
                let base = {
                    let c = chains.lock().expect("save chain mutex poisoned");
                    checked_base(&c, id, seq, None)
                };
                match write_character_tx(&mut guard, &record, seq, base, None) {
                    Ok(true) => {
                        chain_guard.commit();
                        if let Some(node) = chains
                            .lock()
                            .expect("save chain mutex poisoned")
                            .chars
                            .get_mut(&id)
                            .and_then(|c| c.nodes.get_mut(&seq))
                        {
                            node.preflushed = true;
                        }
                    }
                    Ok(false) => drop(chain_guard),
                    Err(err) => {
                        chain_guard.retry(*record);
                        return Err(err);
                    }
                }
            }
            Action::Wait => {
                let c = chains.lock().expect("save chain mutex poisoned");
                let changed = Arc::clone(&c.changed);
                drop(guard);
                // Every completion updates the chain while holding SQLite.
                // Check once more under the chain lock is unnecessary because
                // completion also takes this lock; use a bounded wait as a
                // fallback against any missed notification.
                let _ = changed
                    .wait_timeout(c, std::time::Duration::from_millis(50))
                    .expect("save chain mutex poisoned");
            }
        }
    }
}

fn cancel_writes(conn: &Mutex<Connection>, chains: &SharedChains, writes: Vec<(i64, i64)>) {
    let guard = lock_sqlite(conn);
    drop(ChainGuard::new(chains, writes).economy(&guard));
}

impl SqliteStore {
    fn capture_writes(&self, writes: &[(i64, i64, &CharacterRecord)]) -> Vec<SaveTicket> {
        let mut c = self.save_chains.lock().expect("save chain mutex poisoned");
        writes
            .iter()
            .map(|(id, seq, record)| {
                let ticket = c.capture(*id, *seq, Some(*record));
                if !ticket.is_cancelled() {
                    if let Some(node) = c.chars.get_mut(id).and_then(|ch| ch.nodes.get_mut(seq)) {
                        if node.snapshot.is_none() {
                            node.snapshot = Some((*record).clone());
                        }
                    }
                }
                ticket
            })
            .collect()
    }

    fn save_with_ticket<'a>(
        &'a self,
        record: CharacterRecord,
        ticket: SaveTicket,
    ) -> BoxFuture<'a, Result<(), PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        let chains = Arc::clone(&self.save_chains);
        let seq = ticket.seq();
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let _context = WriteContext::enter(vec![ticket.clone()]);
                let result = save_seq_blocking(&conn, &chains, record.clone(), seq);
                if ticket.is_cancelled() {
                    save_chain::consume_dropped(&chains, &ticket);
                    return Err(PersistenceError::DroppedSave {
                        character_id: record.id,
                        seq,
                    });
                }
                result
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }
}

fn save_seq_blocking(
    conn: &Arc<Mutex<Connection>>,
    chains: &SharedChains,
    record: CharacterRecord,
    seq: i64,
) -> Result<(), PersistenceError> {
    let mut guard = match lock_ordered_writes(conn, chains, &[(record.id, seq)]) {
        Ok(guard) => guard,
        Err(err @ PersistenceError::DroppedSave { .. }) => return Err(err),
        Err(err) => {
            let _conn = lock_sqlite(conn);
            ChainGuard::new(chains, vec![(record.id, seq)]).retry(record);
            return Err(err);
        }
    };
    {
        let mut c = chains.lock().expect("save chain mutex poisoned");
        if let Some(node) = c
            .chars
            .get_mut(&record.id)
            .and_then(|c| c.nodes.get_mut(&seq))
        {
            if node.preflushed {
                node.preflushed = false;
                return Ok(());
            }
        }
    }
    let chain_guard = ChainGuard::new(chains, vec![(record.id, seq)]);
    let base_seq = effective_base(chains, record.id, seq, None)?;
    match write_character_tx(&mut guard, &record, seq, base_seq, None) {
        Ok(true) => {
            chain_guard.commit();
            Ok(())
        }
        Ok(false) => {
            let stored_seq = read_stored_save_seq(&guard, record.id).ok().flatten();
            Err(PersistenceError::StaleSave {
                character_id: record.id,
                seq,
                base_seq: Some(base_seq),
                stored_seq,
            })
        }
        Err(err) => {
            chain_guard.retry(record);
            Err(err)
        }
    }
}

fn checked_base(c: &SaveChains, id: i64, seq: i64, supplied: Option<i64>) -> i64 {
    let Some(chain) = c.chars.get(&id) else {
        return seq;
    };
    let Some(node) = chain.nodes.get(&seq) else {
        return seq;
    };
    if chain.initialization_failed
        || !matches!(
            node.state,
            save_chain::NodeState::Pending | save_chain::NodeState::Retry
        )
    {
        return seq;
    }
    let base = supplied.unwrap_or(node.base);
    if let Some(prev) = chain.nodes.get(&base) {
        if prev.state == save_chain::NodeState::Discarded {
            return seq;
        }
    }
    base
}

fn effective_base(
    chains: &SharedChains,
    id: i64,
    seq: i64,
    supplied: Option<i64>,
) -> Result<i64, PersistenceError> {
    let c = chains.lock().expect("save chain mutex poisoned");
    if c.chars
        .get(&id)
        .is_some_and(|chain| chain.initialization_failed)
    {
        return Err(PersistenceError::Io(std::io::Error::other(
            "failed to read initial save sequence",
        )));
    }
    Ok(checked_base(&c, id, seq, supplied))
}

impl SqliteStore {
    /// Current in-memory version of a character.
    pub fn current_save_seq(&self, character_id: i64) -> Result<i64, PersistenceError> {
        let conn = lock_sqlite(&self.conn);
        let mut c = self.save_chains.lock().expect("save chain mutex poisoned");
        if let std::collections::btree_map::Entry::Vacant(e) = c.chars.entry(character_id) {
            let stored = read_stored_save_seq(&conn, character_id)?.unwrap_or(0);
            e.insert(Chain {
                head: stored,
                ..Chain::default()
            });
        }
        Ok(c.chars[&character_id].head)
    }

    /// Allocates a competing write from a previously captured in-memory version.
    pub fn next_save_seq_from(
        &self,
        character_id: i64,
        base_seq: i64,
    ) -> Result<i64, PersistenceError> {
        self.current_save_seq(character_id)?;
        Ok(self
            .save_chains
            .lock()
            .expect("save chain mutex poisoned")
            .allocate(character_id, Some(base_seq)))
    }
}

pub(super) enum DeferredSqliteLog {
    CommitTiming {
        operation: &'static str,
        elapsed: std::time::Duration,
    },
    WriteRejectNotBasePlusOne {
        character_id: i64,
        save_seq: i64,
        base_seq: i64,
    },
    WriteRejectStaleSnapshot {
        character_id: i64,
        save_seq: i64,
        base_seq: i64,
    },
    WriteRejectBaseAhead {
        character_id: i64,
        base_seq: i64,
        stored_seq: i64,
    },
    WriteRejectStaleSeq {
        character_id: i64,
        base_seq: i64,
        stored_seq: i64,
    },
    WriteRejectMissing {
        character_id: i64,
        base_seq: i64,
    },
    SaveSeqBaseErr {
        character_id: i64,
        error: String,
    },
    RetainedMailCountErr {
        character_id: i64,
        error: String,
    },
    RetainedMailWarn {
        character_id: i64,
        open_count: i64,
    },
    UnknownPersistedBagItem {
        character_id: i64,
        item_id: String,
    },
    InvalidPersistedEquipmentItem {
        character_id: i64,
        equip_slot: &'static str,
        item_id: String,
    },
    UnknownPersistedQuest {
        character_id: i64,
        quest_id: String,
    },
    ReadPreCommitCharacterFailed {
        character_id: i64,
        error: String,
    },
    DroppedChainedWrite {
        character_id: i64,
        base_seq: i64,
        save_seq: i64,
        failed_base_seq: i64,
    },
}

/// Shared sink for queuing `DeferredSqliteLog` entries while holding a
/// `SqliteGuard`. Does not flush on drop; the owning `DeferredSqliteLogs`
/// inside `SqliteGuard` flushes all queued entries after the SQLite mutex
/// guard is released.
#[derive(Clone, Default)]
pub(super) struct DeferredLogSink(Arc<Mutex<Vec<DeferredSqliteLog>>>);

impl DeferredLogSink {
    pub(super) fn push(&self, entry: DeferredSqliteLog) {
        self.0.lock().unwrap_or_else(|p| p.into_inner()).push(entry);
    }

    pub(super) fn extend(&self, entries: Vec<DeferredSqliteLog>) {
        if entries.is_empty() {
            return;
        }
        self.0
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .extend(entries);
    }
}

/// Buffers log entries recorded while holding the SQLite mutex and flushes them
/// on drop, after the mutex guard has already been released.
#[derive(Default)]
pub(super) struct DeferredSqliteLogs(DeferredLogSink);

impl DeferredSqliteLogs {
    pub(super) fn sink(&self) -> DeferredLogSink {
        self.0.clone()
    }

    pub(super) fn push(&mut self, entry: DeferredSqliteLog) {
        self.0.push(entry);
    }

    pub(super) fn record_commit<T, E>(
        &mut self,
        operation: &'static str,
        commit: impl FnOnce() -> Result<T, E>,
    ) -> Result<T, E> {
        let started = std::time::Instant::now();
        let result = commit();
        let elapsed = started.elapsed();
        self.0
            .push(DeferredSqliteLog::CommitTiming { operation, elapsed });
        result
    }

    pub(super) fn push_retained_mail_warnings(&mut self, crossings: &[(i64, i64)]) {
        for &(character_id, open_count) in crossings {
            self.0.push(DeferredSqliteLog::RetainedMailWarn {
                character_id,
                open_count,
            });
        }
    }
}

impl Drop for DeferredSqliteLogs {
    fn drop(&mut self) {
        if std::thread::panicking() {
            return;
        }
        let entries: Vec<DeferredSqliteLog> = {
            let mut guard = self.0 .0.lock().unwrap_or_else(|p| p.into_inner());
            std::mem::take(&mut *guard)
        };
        for entry in entries {
            match entry {
                DeferredSqliteLog::CommitTiming { operation, elapsed } => {
                    log_commit_timing(operation, elapsed);
                }
                DeferredSqliteLog::WriteRejectNotBasePlusOne {
                    character_id,
                    save_seq,
                    base_seq,
                } => {
                    tracing::error!(
                        character_id,
                        save_seq,
                        base_seq,
                        "character write rejected: save sequence is not base + 1"
                    );
                }
                DeferredSqliteLog::WriteRejectStaleSnapshot {
                    character_id,
                    save_seq,
                    base_seq,
                } => {
                    tracing::warn!(
                        character_id,
                        save_seq,
                        base_seq,
                        "character write discarded: snapshot or predecessor is stale"
                    );
                }
                DeferredSqliteLog::WriteRejectBaseAhead {
                    character_id,
                    base_seq,
                    stored_seq,
                } => {
                    tracing::error!(
                        character_id,
                        base_seq,
                        stored_seq,
                        "character write rejected: base is ahead of stored save sequence"
                    );
                }
                DeferredSqliteLog::WriteRejectStaleSeq {
                    character_id,
                    base_seq,
                    stored_seq,
                } => {
                    tracing::warn!(
                        character_id,
                        base_seq,
                        stored_seq,
                        "character write discarded: stale save sequence"
                    );
                }
                DeferredSqliteLog::WriteRejectMissing {
                    character_id,
                    base_seq,
                } => {
                    tracing::warn!(
                        character_id,
                        base_seq,
                        "character write discarded: character is missing"
                    );
                }
                DeferredSqliteLog::SaveSeqBaseErr {
                    character_id,
                    error,
                } => {
                    tracing::error!(
                        character_id,
                        error = %error,
                        "failed to read save sequence base"
                    );
                }
                DeferredSqliteLog::RetainedMailCountErr {
                    character_id,
                    error,
                } => {
                    tracing::error!(
                        character_id,
                        error = %error,
                        "failed to count open system and returned mail"
                    );
                }
                DeferredSqliteLog::RetainedMailWarn {
                    character_id,
                    open_count,
                } => {
                    tracing::warn!(
                        character_id,
                        open_count,
                        threshold = mail::RETAINED_MAIL_WARN_THRESHOLD,
                        "character has more than 200 open system or returned mails"
                    );
                }
                DeferredSqliteLog::UnknownPersistedBagItem {
                    character_id,
                    item_id,
                } => {
                    tracing::warn!(
                        character_id,
                        item_id = %item_id,
                        "skipping unknown item_id in persisted bag"
                    );
                }
                DeferredSqliteLog::InvalidPersistedEquipmentItem {
                    character_id,
                    equip_slot,
                    item_id,
                } => {
                    tracing::warn!(
                        character_id,
                        equip_slot,
                        item_id = %item_id,
                        "clearing invalid persisted equipment item"
                    );
                }
                DeferredSqliteLog::UnknownPersistedQuest {
                    character_id,
                    quest_id,
                } => {
                    tracing::warn!(
                        character_id,
                        quest_id = %quest_id,
                        "skipping unknown quest_id in persisted quests"
                    );
                }
                DeferredSqliteLog::ReadPreCommitCharacterFailed {
                    character_id,
                    error,
                } => {
                    tracing::error!(
                        character_id,
                        error = %error,
                        "failed to read pre-commit character state"
                    );
                }
                DeferredSqliteLog::DroppedChainedWrite {
                    character_id,
                    base_seq,
                    save_seq,
                    failed_base_seq,
                } => {
                    tracing::warn!(
                        character_id,
                        base_seq,
                        save_seq,
                        failed_base_seq,
                        "dropping queued character write chained after a discarded economy commit"
                    );
                }
            }
        }
    }
}

/// Guard holding the SQLite connection mutex together with deferred logs.
///
/// Field drop order is top-to-bottom in Rust: `guard` drops first (releasing
/// the SQLite mutex), then `deferred` drops and emits any queued `tracing`
/// events with the mutex no longer held.
pub(super) struct SqliteGuard<'a> {
    guard: std::sync::MutexGuard<'a, Connection>,
    deferred: DeferredSqliteLogs,
}

impl SqliteGuard<'_> {
    pub(super) fn parts_mut(&mut self) -> (&mut Connection, &mut DeferredSqliteLogs) {
        (&mut self.guard, &mut self.deferred)
    }

    pub(super) fn push_log(&mut self, entry: DeferredSqliteLog) {
        self.deferred.push(entry);
    }

    pub(super) fn log_sink(&self) -> DeferredLogSink {
        self.deferred.sink()
    }
}

impl std::ops::Deref for SqliteGuard<'_> {
    type Target = Connection;

    fn deref(&self) -> &Self::Target {
        &self.guard
    }
}

impl std::ops::DerefMut for SqliteGuard<'_> {
    fn deref_mut(&mut self) -> &mut Self::Target {
        &mut self.guard
    }
}

/// Locks the SQLite mutex, recovering cleanly if a previous holder panicked.
///
/// If the mutex was poisoned, the inner connection is recovered, any unfinished
/// SQLite transaction (`!is_autocommit()`) is rolled back, the poison flag is
/// cleared, and the recovery is logged once *after* dropping the mutex guard.
pub(super) fn lock_sqlite(conn: &Mutex<Connection>) -> SqliteGuard<'_> {
    loop {
        match conn.lock() {
            Ok(guard) => {
                return SqliteGuard {
                    guard,
                    deferred: DeferredSqliteLogs::default(),
                };
            }
            Err(poisoned) => {
                let rollback_outcome = {
                    let guard = poisoned.into_inner();
                    let outcome = if !guard.is_autocommit() {
                        match guard.execute_batch("ROLLBACK") {
                            Ok(()) => Ok(true),
                            Err(err) => Err(err.to_string()),
                        }
                    } else {
                        Ok(false)
                    };
                    conn.clear_poison();
                    outcome
                };
                match rollback_outcome {
                    Ok(true) => tracing::warn!(
                        "recovered poisoned SQLite mutex and rolled back unfinished transaction"
                    ),
                    Ok(false) => tracing::warn!(
                        "recovered poisoned SQLite mutex (no unfinished transaction)"
                    ),
                    Err(error) => tracing::error!(
                        error = %error,
                        "recovered poisoned SQLite mutex but ROLLBACK failed"
                    ),
                }
            }
        }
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
    base_seq: i64,
    stock: Option<&VendorStockWrite>,
    deferred: &mut DeferredSqliteLogs,
) -> Result<bool, PersistenceError> {
    if base_seq < 0 || seq != base_seq + 1 {
        if seq != base_seq + 1 && base_seq >= 0 && seq > base_seq {
            deferred.push(DeferredSqliteLog::WriteRejectNotBasePlusOne {
                character_id: record.id,
                save_seq: seq,
                base_seq,
            });
        } else {
            deferred.push(DeferredSqliteLog::WriteRejectStaleSnapshot {
                character_id: record.id,
                save_seq: seq,
                base_seq,
            });
        }
        return Ok(false);
    }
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
                     WHERE id = ?1 AND account_id = ?12 AND save_seq = ?14 AND deleted_at IS NULL",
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
            base_seq,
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
        let stored: Option<i64> = tx
            .query_row(
                "SELECT save_seq FROM characters WHERE id = ?1",
                params![record.id],
                |row| row.get(0),
            )
            .optional()?;
        match stored {
            Some(stored_seq) if base_seq > stored_seq => {
                deferred.push(DeferredSqliteLog::WriteRejectBaseAhead {
                    character_id: record.id,
                    base_seq,
                    stored_seq,
                });
            }
            Some(stored_seq) => {
                deferred.push(DeferredSqliteLog::WriteRejectStaleSeq {
                    character_id: record.id,
                    base_seq,
                    stored_seq,
                });
            }
            None => {
                deferred.push(DeferredSqliteLog::WriteRejectMissing {
                    character_id: record.id,
                    base_seq,
                });
            }
        }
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

/// Commits lasting exactly the threshold are still debug; only longer
/// commits are warnings.
#[inline]
fn commit_timing_level(elapsed: std::time::Duration) -> tracing::Level {
    if elapsed > std::time::Duration::from_millis(SLOW_COMMIT_WARN_MS) {
        tracing::Level::WARN
    } else {
        tracing::Level::DEBUG
    }
}

#[inline]
fn log_commit_timing(operation: &'static str, elapsed: std::time::Duration) {
    if commit_timing_level(elapsed) == tracing::Level::WARN {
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
    guard: &mut SqliteGuard<'_>,
    record: &CharacterRecord,
    seq: i64,
    base_seq: i64,
    stock: Option<&VendorStockWrite>,
) -> Result<bool, PersistenceError> {
    let operation = if stock.is_some() {
        "vendor_trade"
    } else {
        "save_character"
    };
    let (conn, deferred) = guard.parts_mut();
    let tx = conn.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;
    if !write_character_in_tx(&tx, record, seq, base_seq, stock, deferred)? {
        tx.rollback()?;
        return Ok(false);
    }
    deferred.record_commit(operation, || tx.commit())?;
    Ok(true)
}

fn read_character(
    guard: &Connection,
    logs: &DeferredLogSink,
    account_id: i64,
    character_id: i64,
) -> Result<Option<CharacterRecord>, PersistenceError> {
    let mut existing = guard
        .query_row(
            "SELECT id, account_id, name, class_id, zone_id, pos_x, pos_y, pos_z, yaw,
                    hp, max_hp, level, xp, primary_color, accent_color, gold
             FROM characters
             WHERE id = ?1 AND account_id = ?2 AND deleted_at IS NULL",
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

    Ok(existing.map(|rec| rec.sanitized_deferred(logs)))
}

fn read_character_by_id(
    conn: &Connection,
    logs: &DeferredLogSink,
    character_id: i64,
) -> Result<Option<CharacterRecord>, PersistenceError> {
    let account: Option<i64> = conn
        .query_row(
            "SELECT account_id FROM characters WHERE id = ?1 AND deleted_at IS NULL",
            params![character_id],
            |row| row.get(0),
        )
        .optional()?;
    match account {
        Some(account) => read_character(conn, logs, account, character_id),
        None => Ok(None),
    }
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
                let mut guard = lock_sqlite(&conn);
                let (conn_ref, deferred) = guard.parts_mut();
                match deferred.record_commit("register_account", || {
                    conn_ref.execute(
                        "INSERT INTO accounts (email, email_lower, password_hash)
                     VALUES (?1, ?2, ?3)",
                        params![email, email_lower, password_hash],
                    )
                }) {
                    Ok(_) => {
                        let id = conn_ref.last_insert_rowid();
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
                let guard = lock_sqlite(&conn);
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

impl SqliteStore {
    fn initialize_save_chain(&self, character_id: i64) {
        if self
            .save_chains
            .lock()
            .expect("save chain mutex poisoned")
            .chars
            .contains_key(&character_id)
        {
            return;
        }
        let mut conn = lock_sqlite(&self.conn);
        let mut c = self.save_chains.lock().expect("save chain mutex poisoned");
        if let std::collections::btree_map::Entry::Vacant(e) = c.chars.entry(character_id) {
            match read_stored_save_seq(&conn, character_id) {
                Ok(stored) => {
                    e.insert(Chain {
                        head: stored.unwrap_or(0),
                        ..Chain::default()
                    });
                }
                Err(err) => {
                    conn.push_log(DeferredSqliteLog::SaveSeqBaseErr {
                        character_id,
                        error: err.to_string(),
                    });
                    e.insert(Chain {
                        initialization_failed: true,
                        ..Chain::default()
                    });
                }
            }
        }
    }
}

#[cfg(test)]
impl SqliteStore {
    pub(crate) fn test_economy_in_flight(&self, character_id: i64) -> save_chain::EconomyInFlight {
        save_chain::EconomyInFlight::new(&self.save_chains, [character_id])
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
                let guard = lock_sqlite(&conn);
                let mut stmt = guard.prepare(
                    "SELECT id, name, class_id, level, zone_id, primary_color, accent_color
                     FROM characters
                     WHERE account_id = ?1 AND deleted_at IS NULL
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
                let mut guard = lock_sqlite(&conn);
                let (conn_ref, deferred) = guard.parts_mut();
                let tx = conn_ref
                    .transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)
                    .map_err(|e| CharacterCreateError::Persistence(PersistenceError::Sqlite(e)))?;

                let count: i64 = tx
                    .query_row(
                        "SELECT COUNT(*) FROM characters WHERE account_id = ?1 AND deleted_at IS NULL",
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
                        deferred.record_commit("create_character", || tx.commit()).map_err(|e| {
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

    fn delete_character_checked<'a>(
        &'a self,
        account_id: i64,
        character_id: i64,
    ) -> BoxFuture<'a, Result<CharacterDeleteResult, PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let mut guard = lock_sqlite(&conn);
                let (conn_ref, deferred) = guard.parts_mut();
                let tx =
                    conn_ref.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;

                let existing_gold: Option<i64> = tx
                    .query_row(
                        "SELECT gold FROM characters
                         WHERE id = ?1 AND account_id = ?2 AND deleted_at IS NULL",
                        params![character_id, account_id],
                        |row| row.get(0),
                    )
                    .optional()?;
                let Some(gold) = existing_gold else {
                    return Ok(CharacterDeleteResult::NotFound);
                };

                // Block deletion if seller or highest bidder on any active auction (ADR-0023 §9).
                let has_active_auction: bool = tx.query_row(
                    "SELECT EXISTS(
                        SELECT 1 FROM auctions
                        WHERE status = 'active'
                          AND (seller_id = ?1 OR highest_bidder_id = ?1)
                    )",
                    params![character_id],
                    |row| row.get::<_, i64>(0),
                )? != 0;
                if has_active_auction {
                    return Ok(CharacterDeleteResult::HasEconomyAssets);
                }

                // Block deletion if any open mail received by or originally sent by
                // this character still carries gold or item attachments (ADR-0023 §9).
                let has_open_asset_mail: bool = tx.query_row(
                    "SELECT EXISTS(
                        SELECT 1 FROM mail m
                        WHERE m.status = 'open'
                          AND (m.recipient_id = ?1 OR m.sender_id = ?1)
                          AND (
                              m.gold > 0
                              OR EXISTS(SELECT 1 FROM mail_attachments a WHERE a.mail_id = m.id)
                          )
                    )",
                    params![character_id],
                    |row| row.get::<_, i64>(0),
                )? != 0;
                if has_open_asset_mail {
                    return Ok(CharacterDeleteResult::HasEconomyAssets);
                }

                // Collect destroyed assets for the conservation ledger (N10).
                let mut destroyed_items: BTreeMap<String, u32> = BTreeMap::new();
                {
                    let mut inv_stmt = tx.prepare(
                        "SELECT item_id, quantity FROM character_inventory WHERE character_id = ?1",
                    )?;
                    let rows = inv_stmt.query_map(params![character_id], |row| {
                        Ok((row.get::<_, String>(0)?, row.get::<_, i64>(1)?))
                    })?;
                    for r in rows {
                        let (item_id, qty) = r?;
                        if qty > 0 {
                            *destroyed_items.entry(item_id).or_insert(0) += qty as u32;
                        }
                    }
                }
                {
                    let mut eq_stmt = tx.prepare(
                        "SELECT item_id FROM character_equipment WHERE character_id = ?1",
                    )?;
                    let rows =
                        eq_stmt.query_map(params![character_id], |row| row.get::<_, String>(0))?;
                    for r in rows {
                        let item_id = r?;
                        *destroyed_items.entry(item_id).or_insert(0) += 1;
                    }
                }

                if gold > 0 || !destroyed_items.is_empty() {
                    let now_unix = chrono::Utc::now().timestamp();
                    let payload = format!("{{\"character_id\":{character_id}}}");
                    tx.execute(
                        "INSERT INTO economy_operations
                            (actor_character_id, request_id, kind, payload, result_json, created_at)
                         VALUES (?1, NULL, 'character_delete', ?2, '{\"status\":\"ok\"}', ?3)",
                        params![character_id, payload, now_unix],
                    )?;
                    let op_id = tx.last_insert_rowid();
                    let from_loc = format!("character:{character_id}");
                    if gold > 0 {
                        tx.execute(
                            "INSERT INTO economy_ledger
                                (operation_id, from_location, to_location, asset, quantity)
                             VALUES (?1, ?2, 'sink:character_delete', 'gold', ?3)",
                            params![op_id, from_loc, gold],
                        )?;
                    }
                    for (item_id, qty) in destroyed_items {
                        tx.execute(
                            "INSERT INTO economy_ledger
                                (operation_id, from_location, to_location, asset, quantity)
                             VALUES (?1, ?2, 'sink:character_delete', ?3, ?4)",
                            params![op_id, from_loc, format!("item:{item_id}"), i64::from(qty)],
                        )?;
                    }
                }

                // Tombstone the character row and strip its inventory, equipment,
                // quests, vendor stock, and social memberships (ADR-0023 §9).
                let tombstone_name = format!("#deleted:{character_id}");
                tx.execute(
                    "UPDATE characters
                     SET deleted_at = unixepoch(),
                         gold = 0,
                         name_lower = ?2,
                         save_seq = save_seq + 1,
                         updated_at = unixepoch()
                     WHERE id = ?1",
                    params![character_id, tombstone_name],
                )?;
                tx.execute(
                    "DELETE FROM character_inventory WHERE character_id = ?1",
                    params![character_id],
                )?;
                tx.execute(
                    "DELETE FROM character_equipment WHERE character_id = ?1",
                    params![character_id],
                )?;
                tx.execute(
                    "DELETE FROM character_quests WHERE character_id = ?1",
                    params![character_id],
                )?;
                tx.execute(
                    "DELETE FROM vendor_limited_stock WHERE character_id = ?1",
                    params![character_id],
                )?;
                tx.execute(
                    "DELETE FROM friends WHERE character_id = ?1 OR friend_character_id = ?1",
                    params![character_id],
                )?;
                tx.execute(
                    "DELETE FROM guild_members WHERE character_id = ?1",
                    params![character_id],
                )?;
                tx.execute(
                    "DELETE FROM mail_blocks WHERE character_id = ?1 OR blocked_character_id = ?1",
                    params![character_id],
                )?;
                tx.execute(
                    "UPDATE mail SET status = 'closed'
                     WHERE status = 'open' AND recipient_id = ?1",
                    params![character_id],
                )?;

                deferred.record_commit("delete_character", || tx.commit())?;
                Ok(CharacterDeleteResult::Deleted)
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
                let guard = lock_sqlite(&conn);
                read_character(&guard, &guard.log_sink(), account_id, character_id)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn next_save_seq(&self, character_id: i64) -> i64 {
        self.initialize_save_chain(character_id);
        self.save_chains
            .lock()
            .expect("save chain mutex poisoned")
            .allocate(character_id, None)
    }

    fn allocated_save_base(&self, character_id: i64, seq: i64) -> Option<i64> {
        self.save_chains
            .lock()
            .expect("save chain mutex poisoned")
            .chars
            .get(&character_id)
            .and_then(|c| c.nodes.get(&seq))
            .map(|n| n.base)
    }

    fn queue_background_save(&self, record: CharacterRecord) -> i64 {
        self.queue_tracked_save(record).seq()
    }

    fn allocate_tracked_save(&self, character_id: i64) -> SaveTicket {
        self.initialize_save_chain(character_id);
        let mut c = self.save_chains.lock().expect("save chain mutex poisoned");
        let seq = c.allocate(character_id, None);
        c.ticket(character_id, seq)
    }

    fn queue_tracked_save(&self, record: CharacterRecord) -> SaveTicket {
        let id = record.id;
        self.initialize_save_chain(id);
        let mut c = self.save_chains.lock().expect("save chain mutex poisoned");
        let seq = c.allocate(id, None);
        let node = c
            .chars
            .get_mut(&id)
            .and_then(|c| c.nodes.get_mut(&seq))
            .expect("allocated save");
        node.queued = Some(record.clone());
        node.snapshot = Some(record);
        node.ticket.clone()
    }

    fn save_tracked<'a>(
        &'a self,
        record: CharacterRecord,
        ticket: SaveTicket,
    ) -> BoxFuture<'a, Result<(), PersistenceError>> {
        self.save_with_ticket(record, ticket)
    }

    fn finish_recovered_save<'a>(
        &'a self,
        ticket: SaveTicket,
    ) -> BoxFuture<'a, Result<(), PersistenceError>> {
        let conn = Arc::clone(&self.conn);
        let chains = Arc::clone(&self.save_chains);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                save_chain::complete_recovery(&conn, &chains, &ticket)
            })
            .await
            .map_err(|e| PersistenceError::Join(e.to_string()))?
        })
    }

    fn economy_in_flight(&self, character_id: i64) -> bool {
        self.save_chains
            .lock()
            .expect("save chain mutex poisoned")
            .economy_in_flight
            .contains_key(&character_id)
    }

    fn begin_economy_in_flight(&self, character_ids: &[i64]) -> Option<EconomyInFlight> {
        Some(save_chain::EconomyInFlight::new(
            &self.save_chains,
            character_ids.iter().copied(),
        ))
    }

    fn peek_restored_memory(&self, character_id: i64) -> Option<RestoreMemory> {
        self.save_chains
            .lock()
            .expect("save chain mutex poisoned")
            .chars
            .get(&character_id)
            .and_then(|c| c.restored_for_zone.clone())
    }

    fn take_restored_memory(&self, character_id: i64) -> Option<RestoreMemory> {
        self.save_chains
            .lock()
            .expect("save chain mutex poisoned")
            .chars
            .get_mut(&character_id)
            .and_then(|c| c.restored_for_zone.take())
    }

    fn abort_save(&self, character_id: i64, seq: i64) {
        let guard = lock_sqlite(&self.conn);
        drop(ChainGuard::new(&self.save_chains, vec![(character_id, seq)]).economy(&guard));
    }

    fn retain_failed_save(&self, record: CharacterRecord, seq: i64) {
        let _conn = lock_sqlite(&self.conn);
        ChainGuard::new(&self.save_chains, vec![(record.id, seq)]).retry(record);
    }

    fn reset_save_chain(&self, character_id: i64) -> Result<(), PersistenceError> {
        let conn = lock_sqlite(&self.conn);
        let stored = read_stored_save_seq(&conn, character_id)?.unwrap_or(0);
        let mut c = self.save_chains.lock().expect("save chain mutex poisoned");
        let chain = c.chars.entry(character_id).or_default();
        chain.clear_session(stored);
        c.notify();
        Ok(())
    }

    fn save_seq<'a>(
        &'a self,
        record: CharacterRecord,
        seq: i64,
    ) -> BoxFuture<'a, Result<(), PersistenceError>> {
        let ticket = self
            .capture_writes(&[(record.id, seq, &record)])
            .pop()
            .expect("one captured write");
        self.save_with_ticket(record, ticket)
    }

    fn commit_characters(
        &self,
        records: &[(CharacterRecord, i64)],
    ) -> Result<bool, PersistenceError> {
        if records.is_empty() {
            return Ok(true);
        }
        let _in_flight =
            save_chain::EconomyInFlight::new(&self.save_chains, records.iter().map(|(r, _)| r.id));
        let writes: Vec<_> = records.iter().map(|(r, seq)| (r.id, *seq)).collect();
        let captured: Vec<_> = records.iter().map(|(r, seq)| (r.id, *seq, r)).collect();
        let _context = WriteContext::enter(self.capture_writes(&captured));
        let mut guard = match lock_ordered_writes(&self.conn, &self.save_chains, &writes) {
            Ok(guard) => guard,
            Err(PersistenceError::DroppedSave { .. }) => {
                cancel_writes(&self.conn, &self.save_chains, writes);
                return Ok(false);
            }
            Err(err) => {
                cancel_writes(&self.conn, &self.save_chains, writes);
                return Err(err);
            }
        };
        let chain_guard = ChainGuard::new(&self.save_chains, writes).economy(&guard);
        let (conn, deferred) = guard.parts_mut();
        let tx = conn.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;
        for (record, seq) in records {
            let base_seq = effective_base(&self.save_chains, record.id, *seq, None)?;
            if !write_character_in_tx(&tx, record, *seq, base_seq, None, deferred)? {
                tx.rollback()?;
                return Ok(false);
            }
        }
        deferred.record_commit("commit_characters", || tx.commit())?;
        chain_guard.commit();
        Ok(true)
    }

    fn commit_vendor_trade(
        &self,
        record: &CharacterRecord,
        seq: i64,
        stock: Option<&VendorStockWrite>,
    ) -> Result<bool, PersistenceError> {
        let _in_flight = save_chain::EconomyInFlight::new(&self.save_chains, [record.id]);
        let _context = WriteContext::enter(self.capture_writes(&[(record.id, seq, record)]));
        let mut guard =
            match lock_ordered_writes(&self.conn, &self.save_chains, &[(record.id, seq)]) {
                Ok(guard) => guard,
                Err(PersistenceError::DroppedSave { .. }) => return Ok(false),
                Err(err) => {
                    if stock.is_none() {
                        let _conn = lock_sqlite(&self.conn);
                        ChainGuard::new(&self.save_chains, vec![(record.id, seq)])
                            .retry(record.clone());
                    } else {
                        cancel_writes(&self.conn, &self.save_chains, vec![(record.id, seq)]);
                    }
                    return Err(err);
                }
            };
        let mut chain_guard = ChainGuard::new(&self.save_chains, vec![(record.id, seq)]);
        if stock.is_some() {
            chain_guard = chain_guard.economy(&guard);
        }
        let base_seq = effective_base(&self.save_chains, record.id, seq, None)?;
        match write_character_tx(&mut guard, record, seq, base_seq, stock) {
            Ok(true) => {
                chain_guard.commit();
                Ok(true)
            }
            Ok(false) => Ok(false),
            Err(err) => {
                if stock.is_none() {
                    chain_guard.retry(record.clone());
                } else {
                    drop(chain_guard);
                }
                Err(err)
            }
        }
    }

    fn lookup_economy_request(
        &self,
        actor_character_id: i64,
        request_id: &str,
        payload: &str,
    ) -> Result<Option<EconomyCommitOutcome>, PersistenceError> {
        let guard = lock_sqlite(&self.conn);
        let existing: Option<(i64, String, String)> = guard
            .query_row(
                "SELECT id, payload, result_json FROM economy_operations
                 WHERE actor_character_id = ?1 AND request_id = ?2",
                params![actor_character_id, request_id],
                |row| Ok((row.get(0)?, row.get(1)?, row.get(2)?)),
            )
            .optional()?;
        Ok(existing.map(|(operation_id, stored_payload, result_json)| {
            if stored_payload == payload {
                EconomyCommitOutcome::Replayed {
                    operation_id,
                    result_json,
                }
            } else {
                EconomyCommitOutcome::ConflictingRequestId
            }
        }))
    }

    fn commit_economy(
        &self,
        commit: &EconomyCommit,
    ) -> Result<EconomyCommitOutcome, PersistenceError> {
        self.commit_economy_extended(commit, &[], &[])
    }

    fn commit_economy_extended(
        &self,
        commit: &EconomyCommit,
        extra_operations: &[EconomyExtraOperation],
        system_mails: &[SystemMailInsert],
    ) -> Result<EconomyCommitOutcome, PersistenceError> {
        let _in_flight = save_chain::EconomyInFlight::new(
            &self.save_chains,
            commit.characters.iter().map(|cw| cw.record.id),
        );
        // Deterministic character_id ordering prevents lock/save-chain inversion
        // across concurrent multi-character commits (e.g. direct trade).
        let mut ordered_chars: Vec<&EconomyCharacterWrite> = commit.characters.iter().collect();
        ordered_chars.sort_by_key(|cw| cw.record.id);

        let captured: Vec<_> = ordered_chars
            .iter()
            .map(|cw| (cw.record.id, cw.seq, &cw.record))
            .collect();
        let _context = WriteContext::enter(self.capture_writes(&captured));
        if ordered_chars.iter().any(|cw| cw.record.gold > MAX_GOLD)
            || system_mails.iter().any(|sm| sm.gold > MAX_GOLD)
        {
            let _guard = lock_sqlite(&self.conn);
            drop(
                ChainGuard::new(
                    &self.save_chains,
                    ordered_chars
                        .iter()
                        .map(|cw| (cw.record.id, cw.seq))
                        .collect(),
                )
                .economy(&_guard),
            );
            return Ok(EconomyCommitOutcome::GoldCap);
        }
        let writes: Vec<_> = ordered_chars
            .iter()
            .map(|cw| (cw.record.id, cw.seq))
            .collect();
        let mut guard = match lock_ordered_writes(&self.conn, &self.save_chains, &writes) {
            Ok(guard) => guard,
            Err(PersistenceError::DroppedSave { .. }) => {
                cancel_writes(&self.conn, &self.save_chains, writes);
                return Ok(EconomyCommitOutcome::StaleSave);
            }
            Err(err) => {
                cancel_writes(&self.conn, &self.save_chains, writes);
                return Err(err);
            }
        };
        let chain_guard = ChainGuard::new(
            &self.save_chains,
            ordered_chars
                .iter()
                .map(|cw| (cw.record.id, cw.seq))
                .collect(),
        )
        .economy(&guard);
        let (conn, deferred) = guard.parts_mut();
        let tx = conn.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;

        // 1. Check idempotency records for primary and extra operations.
        if let (Some(actor_id), Some(req_id)) =
            (commit.actor_character_id, commit.request_id.as_deref())
        {
            let existing: Option<(i64, String, String)> = tx
                .query_row(
                    "SELECT id, payload, result_json FROM economy_operations
                     WHERE actor_character_id = ?1 AND request_id = ?2",
                    params![actor_id, req_id],
                    |row| Ok((row.get(0)?, row.get(1)?, row.get(2)?)),
                )
                .optional()?;
            if let Some((operation_id, stored_payload, result_json)) = existing {
                tx.rollback()?;
                if stored_payload == commit.payload {
                    return Ok(EconomyCommitOutcome::Replayed {
                        operation_id,
                        result_json,
                    });
                }
                return Ok(EconomyCommitOutcome::ConflictingRequestId);
            }
        }
        for extra in extra_operations {
            let existing: Option<(i64, String, String)> = tx
                .query_row(
                    "SELECT id, payload, result_json FROM economy_operations
                     WHERE actor_character_id = ?1 AND request_id = ?2",
                    params![extra.actor_character_id, extra.request_id],
                    |row| Ok((row.get(0)?, row.get(1)?, row.get(2)?)),
                )
                .optional()?;
            if let Some((operation_id, stored_payload, result_json)) = existing {
                tx.rollback()?;
                if stored_payload == extra.payload {
                    return Ok(EconomyCommitOutcome::Replayed {
                        operation_id,
                        result_json,
                    });
                }
                return Ok(EconomyCommitOutcome::ConflictingRequestId);
            }
        }

        // 2. Write every affected character atomically with strict CAS save_seq.
        for cw in &ordered_chars {
            let base_seq =
                effective_base(&self.save_chains, cw.record.id, cw.seq, Some(cw.base_seq))?;
            if !write_character_in_tx(
                &tx,
                &cw.record,
                cw.seq,
                base_seq,
                cw.vendor_stock.as_ref(),
                deferred,
            )? {
                tx.rollback()?;
                return Ok(EconomyCommitOutcome::StaleSave);
            }
        }

        // 3. Record the primary operation, extra operations, and conservation ledger entries.
        tx.execute(
            "INSERT INTO economy_operations
                (actor_character_id, request_id, kind, payload, result_json, created_at)
             VALUES (?1, ?2, ?3, ?4, ?5, ?6)",
            params![
                commit.actor_character_id,
                commit.request_id.as_deref(),
                commit.kind,
                commit.payload,
                commit.result_json,
                commit.now_unix,
            ],
        )?;
        let operation_id = tx.last_insert_rowid();

        for extra in extra_operations {
            tx.execute(
                "INSERT INTO economy_operations
                    (actor_character_id, request_id, kind, payload, result_json, created_at)
                 VALUES (?1, ?2, ?3, ?4, ?5, ?6)",
                params![
                    extra.actor_character_id,
                    extra.request_id,
                    extra.kind,
                    extra.payload,
                    extra.result_json,
                    commit.now_unix,
                ],
            )?;
        }

        for entry in &commit.ledger {
            if entry.quantity == 0 {
                continue;
            }
            tx.execute(
                "INSERT INTO economy_ledger
                    (operation_id, from_location, to_location, asset, quantity)
                 VALUES (?1, ?2, ?3, ?4, ?5)",
                params![
                    operation_id,
                    entry.from_location,
                    entry.to_location,
                    entry.asset,
                    i64::from(entry.quantity),
                ],
            )?;
        }

        // 4. Insert any in-transaction system mails (e.g. party loot gold overflow).
        let mail_expires_at = commit
            .now_unix
            .saturating_add(crate::protocol::MAIL_EXPIRY_SECS);
        let monitor = mail::RetainedMailMonitor::capture(
            &tx,
            system_mails.iter().map(|sm| sm.recipient_id),
            deferred,
        );
        for sm in system_mails {
            tx.execute(
                "INSERT INTO mail
                    (recipient_id, sender_id, kind, subject, body, gold, source_key,
                     auction_id, returned_from_id, status, is_read, created_at, expires_at)
                 VALUES (?1, NULL, 'system', ?2, ?3, ?4, ?5, NULL, NULL, 'open', 0, ?6, ?7)",
                params![
                    sm.recipient_id,
                    sm.subject,
                    sm.body,
                    i64::from(sm.gold),
                    sm.source_key,
                    commit.now_unix,
                    mail_expires_at,
                ],
            )?;
            let mail_id = tx.last_insert_rowid();
            let to_loc = format!("mail:{mail_id}");
            if sm.gold > 0 {
                tx.execute(
                    "INSERT INTO economy_ledger
                        (operation_id, from_location, to_location, asset, quantity)
                     VALUES (?1, ?2, ?3, 'gold', ?4)",
                    params![operation_id, sm.ledger_from, to_loc, i64::from(sm.gold)],
                )?;
            }
            for (idx, (item_id, qty)) in sm.items.iter().enumerate() {
                tx.execute(
                    "INSERT INTO mail_attachments (mail_id, attachment_index, item_id, quantity)
                     VALUES (?1, ?2, ?3, ?4)",
                    params![mail_id, idx as i64, item_id, i64::from(*qty)],
                )?;
                if *qty > 0 {
                    tx.execute(
                        "INSERT INTO economy_ledger
                            (operation_id, from_location, to_location, asset, quantity)
                         VALUES (?1, ?2, ?3, ?4, ?5)",
                        params![
                            operation_id,
                            sm.ledger_from,
                            to_loc,
                            format!("item:{item_id}"),
                            i64::from(*qty),
                        ],
                    )?;
                }
            }
        }

        let op_label = if ordered_chars.len() >= 2 {
            "commit_economy_two_char"
        } else {
            "commit_economy"
        };
        let crossings = monitor.crossings(&tx, deferred);
        deferred.record_commit(op_label, || tx.commit())?;
        chain_guard.commit();
        deferred.push_retained_mail_warnings(&crossings);
        Ok(EconomyCommitOutcome::Committed { operation_id })
    }

    fn mail_counts(&self, recipient_id: i64) -> Result<MailCounts, PersistenceError> {
        self.mail_counts_impl(recipient_id)
    }

    fn list_mail(&self, recipient_id: i64, page: u32) -> Result<MailListPage, PersistenceError> {
        self.list_mail_impl(recipient_id, page)
    }

    fn read_mail(
        &self,
        recipient_id: i64,
        mail_id: i64,
    ) -> Result<Option<MailDetailRow>, PersistenceError> {
        self.read_mail_impl(recipient_id, mail_id)
    }

    fn peek_open_mail(
        &self,
        recipient_id: i64,
        mail_id: i64,
    ) -> Result<Option<MailDetailRow>, PersistenceError> {
        self.peek_open_mail_impl(recipient_id, mail_id)
    }

    fn commit_mail_send(&self, req: &MailSendRequest) -> Result<MailSendOutcome, PersistenceError> {
        self.commit_mail_send_impl(req)
    }

    fn commit_mail_claim(
        &self,
        req: &MailClaimRequest,
    ) -> Result<MailClaimOutcome, PersistenceError> {
        self.commit_mail_claim_impl(req)
    }

    fn commit_mail_return(
        &self,
        actor_id: i64,
        mail_id: i64,
        request_id: &str,
        payload: &str,
        now_unix: i64,
    ) -> Result<MailReturnOutcome, PersistenceError> {
        self.commit_mail_return_impl(actor_id, mail_id, request_id, payload, now_unix)
    }

    fn commit_mail_delete(
        &self,
        actor_id: i64,
        mail_id: i64,
        request_id: &str,
        payload: &str,
        now_unix: i64,
    ) -> Result<MailDeleteOutcome, PersistenceError> {
        self.commit_mail_delete_impl(actor_id, mail_id, request_id, payload, now_unix)
    }

    fn process_expired_mail(
        &self,
        now_unix: i64,
        batch_limit: usize,
    ) -> Result<MailExpiryResult, PersistenceError> {
        self.process_expired_mail_impl(now_unix, batch_limit)
    }

    fn set_mail_block(
        &self,
        character_id: i64,
        target_name_lower: &str,
        blocked: bool,
    ) -> Result<MailBlockOutcome, PersistenceError> {
        self.set_mail_block_impl(character_id, target_name_lower, blocked)
    }

    fn list_mail_blocks(&self, character_id: i64) -> Result<Vec<String>, PersistenceError> {
        self.list_mail_blocks_impl(character_id)
    }

    fn purge_expired_economy_records(&self, now_unix: i64) -> Result<PurgeStats, PersistenceError> {
        let mail_cutoff = now_unix.saturating_sub(CLOSED_MAIL_RETENTION_SECS);
        let economy_cutoff = now_unix.saturating_sub(ECONOMY_RETENTION_SECS);

        let mut guard = lock_sqlite(&self.conn);
        let (conn_ref, deferred) = guard.parts_mut();
        let tx = conn_ref.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;

        // 1. Purge closed mail older than 7 days, clearing returned_from_id references first.
        tx.execute(
            "UPDATE mail SET returned_from_id = NULL
             WHERE returned_from_id IN (
                 SELECT id FROM mail WHERE status IN ('claimed', 'returned', 'closed') AND created_at <= ?1
             )",
            params![mail_cutoff],
        )?;
        tx.execute(
            "DELETE FROM mail_attachments
             WHERE mail_id IN (
                 SELECT id FROM mail WHERE status IN ('claimed', 'returned', 'closed') AND created_at <= ?1
             )",
            params![mail_cutoff],
        )?;
        let closed_mail_purged = tx.execute(
            "DELETE FROM mail WHERE status IN ('claimed', 'returned', 'closed') AND created_at <= ?1",
            params![mail_cutoff],
        )?;

        // 2. Purge ledger entries and economy_operations older than 30 days in FK order.
        tx.execute(
            "DELETE FROM economy_ledger
             WHERE operation_id IN (
                 SELECT id FROM economy_operations WHERE created_at <= ?1
             )",
            params![economy_cutoff],
        )?;
        let operations_purged = tx.execute(
            "DELETE FROM economy_operations WHERE created_at <= ?1",
            params![economy_cutoff],
        )?;

        // 3. Purge closed auctions older than 30 days that are no longer referenced by mail.
        let closed_auctions_purged = tx.execute(
            "DELETE FROM auctions
             WHERE status <> 'active'
               AND COALESCE(closed_at, created_at) <= ?1
               AND id NOT IN (SELECT auction_id FROM mail WHERE auction_id IS NOT NULL)",
            params![economy_cutoff],
        )?;

        deferred.record_commit("purge_expired_economy_records", || tx.commit())?;
        Ok(PurgeStats {
            closed_mail_purged,
            operations_purged,
            closed_auctions_purged,
        })
    }

    fn load_vendor_stock(
        &self,
        character_id: i64,
        npc_entity_id: u64,
        item_id: &str,
    ) -> Result<Option<VendorStockState>, PersistenceError> {
        let guard = lock_sqlite(&self.conn);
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
                let guard = lock_sqlite(&conn);
                let lower = name.trim().to_ascii_lowercase();
                let found = guard
                    .query_row(
                        "SELECT id, name, class_id, level, zone_id
                         FROM characters
                         WHERE name_lower = ?1 AND deleted_at IS NULL",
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
                let guard = lock_sqlite(&conn);
                let mut stmt = guard.prepare(
                    "SELECT c.id, c.name, c.class_id, c.level, c.zone_id
                     FROM friends f
                     JOIN characters c ON c.id = f.friend_character_id
                     WHERE f.character_id = ?1 AND c.deleted_at IS NULL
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
                let guard = lock_sqlite(&conn);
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
                let mut guard = lock_sqlite(&conn);
                let (conn_ref, deferred) = guard.parts_mut();
                let now = std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .map(|d| d.as_secs() as i64)
                    .unwrap_or(0);
                match deferred.record_commit("add_friend", || {
                    conn_ref.execute(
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
                let mut guard = lock_sqlite(&conn);
                let (conn_ref, deferred) = guard.parts_mut();
                let deleted = deferred.record_commit("remove_friend", || {
                    conn_ref.execute(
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
                let mut guard = lock_sqlite(&conn);
                let (conn_ref, deferred) = guard.parts_mut();
                let tx = conn_ref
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
                deferred
                    .record_commit("create_guild", || tx.commit())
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
        let chains = Arc::clone(&self.save_chains);
        let captured = self.capture_writes(&[(leader_record.id, seq, &leader_record)]);
        let in_flight = save_chain::EconomyInFlight::new(&self.save_chains, [leader_record.id]);
        Box::pin(async move {
            tokio::task::spawn_blocking(move || {
                let _in_flight = in_flight;
                let _context = WriteContext::enter(captured);
                let mut guard =
                    match lock_ordered_writes(&conn, &chains, &[(leader_record.id, seq)]) {
                        Ok(guard) => guard,
                        Err(err) => {
                            cancel_writes(&conn, &chains, vec![(leader_record.id, seq)]);
                            return Err(GuildCreateError::Persistence(err));
                        }
                    };
                let chain_guard =
                    ChainGuard::new(&chains, vec![(leader_record.id, seq)]).economy(&guard);
                let base_seq = effective_base(&chains, leader_record.id, seq, None)
                    .map_err(GuildCreateError::Persistence)?;
                let (conn_ref, deferred) = guard.parts_mut();
                let tx = conn_ref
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

                if !write_character_in_tx(&tx, &leader_record, seq, base_seq, None, deferred)
                    .map_err(GuildCreateError::Persistence)?
                {
                    let _ = tx.rollback();
                    return Err(GuildCreateError::Persistence(PersistenceError::StaleSave {
                        character_id: leader_record.id,
                        seq,
                        base_seq: Some(base_seq),
                        stored_seq: None,
                    }));
                }

                let row = load_guild_by_id_tx(&tx, guild_id)
                    .map_err(|e| GuildCreateError::Persistence(PersistenceError::Sqlite(e)))?
                    .expect("newly created guild must exist");
                deferred
                    .record_commit("commit_guild_create", || tx.commit())
                    .map_err(|e| GuildCreateError::Persistence(PersistenceError::Sqlite(e)))?;
                chain_guard.commit();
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
                let guard = lock_sqlite(&conn);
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
                let guard = lock_sqlite(&conn);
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
                let mut guard = lock_sqlite(&conn);
                let (conn_ref, deferred) = guard.parts_mut();
                let now = std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .map(|d| d.as_secs() as i64)
                    .unwrap_or(0);
                match deferred.record_commit("add_guild_member", || {
                    conn_ref.execute(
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
                let mut guard = lock_sqlite(&conn);
                let (conn_ref, deferred) = guard.parts_mut();
                let deleted = deferred.record_commit("remove_guild_member", || {
                    conn_ref.execute(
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
                let mut guard = lock_sqlite(&conn);
                let (conn_ref, deferred) = guard.parts_mut();
                let updated = deferred.record_commit("update_guild_member_rank", || {
                    conn_ref.execute(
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
                let mut guard = lock_sqlite(&conn);
                let (conn_ref, deferred) = guard.parts_mut();
                let tx = conn_ref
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
                deferred.record_commit("transfer_guild_leader", || tx.commit())?;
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
                let mut guard = lock_sqlite(&conn);
                let (conn_ref, deferred) = guard.parts_mut();
                let updated = deferred.record_commit("update_guild_motd", || {
                    conn_ref.execute(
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
                let mut guard = lock_sqlite(&conn);
                let (conn_ref, deferred) = guard.parts_mut();
                let deleted = deferred.record_commit("delete_guild", || {
                    conn_ref.execute("DELETE FROM guilds WHERE id = ?1", params![guild_id])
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
            assert_eq!(ver, 7);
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
        assert_eq!(ver, 7);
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
        assert_eq!(ver, 7);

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
            assert_eq!(ver, 7);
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
            assert_eq!(ver, 7);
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

        let threshold = Duration::from_millis(SLOW_COMMIT_WARN_MS);
        assert_eq!(commit_timing_level(Duration::ZERO), tracing::Level::DEBUG);
        assert_eq!(
            commit_timing_level(threshold - Duration::from_nanos(1)),
            tracing::Level::DEBUG
        );
        assert_eq!(commit_timing_level(threshold), tracing::Level::DEBUG);
        assert_eq!(
            commit_timing_level(threshold + Duration::from_nanos(1)),
            tracing::Level::WARN
        );
    }

    #[test]
    fn timed_sqlite_commit_returns_success_and_error_results() {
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

        let success: Result<u32, &str> = timed_sqlite_commit("successful_commit", || Ok(42));
        assert_eq!(success, Ok(42));
        let failure: Result<(), &str> =
            timed_sqlite_commit("failed_commit", || Err("commit failed"));
        assert_eq!(failure, Err("commit failed"));
    }

    #[tokio::test]
    async fn poisoned_sqlite_mutex_recovers_and_rolls_back_unfinished_tx() {
        let store = Arc::new(SqliteStore::open(":memory:").unwrap());
        let acc = store
            .register_account(
                "before-poison@test.invalid".into(),
                "before-poison@test.invalid".into(),
                "hash".into(),
            )
            .await
            .unwrap();
        let ch = store
            .create_character(
                acc.id,
                "BeforePoison".into(),
                CharacterClass::Warrior,
                CharacterAppearance::default(),
            )
            .await
            .unwrap();
        let mut record = store
            .load_owned_character(acc.id, ch.character_id)
            .await
            .unwrap()
            .expect("character must exist");

        // Poison the SQLite mutex while holding an unfinished transaction.
        let conn_clone = Arc::clone(&store.conn);
        let handle = std::thread::spawn(move || {
            let guard = conn_clone.lock().unwrap();
            guard
                .execute_batch(
                    "BEGIN IMMEDIATE;
                     INSERT INTO accounts (email, email_lower, password_hash)
                     VALUES ('uncommitted@test.invalid', 'uncommitted@test.invalid', 'h');",
                )
                .unwrap();
            assert!(!guard.is_autocommit());
            panic!("simulated panic while holding sqlite mutex");
        });
        assert!(handle.join().is_err());
        assert!(store.conn.is_poisoned());

        // Next registration must recover, roll back the unfinished tx, and succeed.
        let acc2 = store
            .register_account(
                "after-poison@test.invalid".into(),
                "after-poison@test.invalid".into(),
                "hash2".into(),
            )
            .await
            .unwrap();
        assert!(acc2.id > acc.id);
        assert!(!store.conn.is_poisoned());

        // The uncommitted row from the panicking thread must have been rolled back.
        assert!(store
            .find_account_by_email("uncommitted@test.invalid".into())
            .await
            .unwrap()
            .is_none());

        // Next character save must also succeed and persist cleanly.
        record.gold = 777;
        let seq = store.next_save_seq(ch.character_id);
        store.save_seq(record.clone(), seq).await.unwrap();
        let reloaded = store
            .load_owned_character(acc.id, ch.character_id)
            .await
            .unwrap()
            .expect("character must exist after save");
        assert_eq!(reloaded.gold, 777);
    }

    async fn chain_fixture() -> (Arc<SqliteStore>, CharacterRecord) {
        let store = Arc::new(SqliteStore::open(":memory:").unwrap());
        let acc = store
            .register_account(
                "chain@test.invalid".into(),
                "chain@test.invalid".into(),
                "hash".into(),
            )
            .await
            .unwrap();
        let ch = store
            .create_character(
                acc.id,
                "ChainHero".into(),
                CharacterClass::Warrior,
                CharacterAppearance::default(),
            )
            .await
            .unwrap();
        let rec = store
            .load_owned_character(acc.id, ch.character_id)
            .await
            .unwrap()
            .unwrap();
        (store, rec)
    }

    #[tokio::test]
    async fn overlapping_saves_chain_from_memory_and_wait_for_earlier_write() {
        let (store, mut rec) = chain_fixture().await;
        let initial = store.current_save_seq(rec.id).unwrap();
        let seq1 = store.next_save_seq(rec.id);
        let mut snap1 = rec.clone();
        snap1.gold = 222;
        rec.gold = 333;
        let seq2 = store.next_save_seq(rec.id);
        assert_eq!(store.allocated_save_base(rec.id, seq1), Some(initial));
        assert_eq!(store.allocated_save_base(rec.id, seq2), Some(seq1));
        assert_eq!(seq2, seq1 + 1);

        let (done_tx, done_rx) = std::sync::mpsc::channel();
        let later_store = Arc::clone(&store);
        let later_rec = rec.clone();
        let later = std::thread::spawn(move || {
            let result = later_store.commit_character(&later_rec, seq2).unwrap();
            done_tx.send(()).unwrap();
            result
        });
        assert!(done_rx
            .recv_timeout(std::time::Duration::from_millis(50))
            .is_err());

        assert!(store.commit_character(&snap1, seq1).unwrap());
        assert!(later.join().unwrap());
        let db = store
            .load_owned_character(rec.account_id, rec.id)
            .await
            .unwrap()
            .unwrap();
        assert_eq!(db.gold, 333);
        assert_eq!(store.current_save_seq(rec.id).unwrap(), seq2);
    }

    #[tokio::test]
    async fn stale_multi_character_commit_drops_chained_saves_and_recovers() {
        let (store, rec) = chain_fixture().await;
        let other = store
            .create_character(
                rec.account_id,
                "OtherHero".into(),
                CharacterClass::Warrior,
                CharacterAppearance::default(),
            )
            .await
            .unwrap();
        let mut other = store
            .load_owned_character(rec.account_id, other.character_id)
            .await
            .unwrap()
            .unwrap();

        let v = store.current_save_seq(rec.id).unwrap();
        let mut losing = rec.clone();
        losing.gold = 40;
        let losing_seq = store.next_save_seq(rec.id);
        other.gold = 60;
        let other_seq = store.next_save_seq(other.id);

        // Untracked generic successor, as used by the numeric sequence API.
        let successor_seq = store.next_save_seq(rec.id);
        // The other character's stored version moved, so the atomic commit
        // loses compare-and-swap and must roll back this character as well.
        store.test_sql(&format!(
            "UPDATE characters SET save_seq = save_seq + 1 WHERE id = {};",
            other.id
        ));
        assert!(!store
            .commit_characters(&[(losing.clone(), losing_seq), (other, other_seq)])
            .unwrap());

        assert_eq!(store.current_save_seq(rec.id).unwrap(), v + 1);
        assert!(matches!(
            store.save_seq(losing, successor_seq).await,
            Err(PersistenceError::DroppedSave { .. })
        ));

        let mut next = rec.clone();
        next.gold = 10;
        let next_seq = store.next_save_seq(rec.id);
        assert_eq!(next_seq, v + 2);
        store.save_seq(next, next_seq).await.unwrap();
        let db = store
            .load_owned_character(rec.account_id, rec.id)
            .await
            .unwrap()
            .unwrap();
        assert_eq!(db.gold, 10);
    }

    #[tokio::test]
    async fn persistence_failure_blocks_later_writes_until_predecessor_commits() {
        let (store, mut rec) = chain_fixture().await;
        rec.gold = 222;
        let seq1 = store.next_save_seq(rec.id);
        store.test_sql(
            "CREATE TRIGGER fail_chain BEFORE UPDATE ON characters
             BEGIN SELECT RAISE(ABORT, 'storage unavailable'); END;",
        );
        assert!(store.save_seq(rec.clone(), seq1).await.is_err());

        let mut later = rec.clone();
        later.gold = 333;
        let seq2 = store.next_save_seq(rec.id);
        assert!(store.save_seq(later, seq2).await.is_err());
        let db = store
            .load_owned_character(rec.account_id, rec.id)
            .await
            .unwrap()
            .unwrap();
        assert_ne!(db.gold, 222);
        assert_ne!(db.gold, 333);

        // Record each committed value to verify the retained write lands first.
        store.test_sql(
            "DROP TRIGGER fail_chain;
             CREATE TABLE chain_log (gold INTEGER);
             CREATE TRIGGER log_chain AFTER UPDATE ON characters
             BEGIN INSERT INTO chain_log(gold) VALUES (NEW.gold); END;",
        );
        rec.gold = 444;
        let seq3 = store.next_save_seq(rec.id);
        store.save_seq(rec.clone(), seq3).await.unwrap();
        let values: Vec<i64> = {
            let conn = store.conn.lock().unwrap();
            let mut stmt = conn
                .prepare("SELECT gold FROM chain_log ORDER BY rowid")
                .unwrap();
            stmt.query_map([], |r| r.get(0))
                .unwrap()
                .map(Result::unwrap)
                .collect()
        };
        assert_eq!(values, vec![222, 333, 444]);
    }
}
