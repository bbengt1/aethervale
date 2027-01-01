//! Pure v0.3 wire protocol types, framing, constants, and validation.
//!
//! Matches `protocol/README.md` and `protocol/messages.md` (v0.3 locked).
//! Intentionally independent of Tokio sockets and zone internals so headless
//! QA clients and tests can reuse this module directly.

use serde::{Deserialize, Serialize};
use std::f32::consts::PI;

/// Protocol v0.11 (M19: Kingsmarket zone 3, vendors and trading).
pub const PROTOCOL_VERSION: u32 = 12;

/// Maximum length in bytes of a client idempotency `request_id` (ADR-0023 §3.4).
pub const MAX_REQUEST_ID_LEN: usize = 64;

/// Validates a client idempotency `request_id`: 1–64 non-control ASCII characters (ADR-0023 §3.4).
pub fn is_valid_request_id(id: &str) -> bool {
    !id.is_empty()
        && id.len() <= MAX_REQUEST_ID_LEN
        && id.bytes().all(|b| b.is_ascii() && !b.is_ascii_control())
}

/// Maximum decoded `audio_b64` length of one `NpcVoice` chunk.
pub const NPC_VOICE_MAX_CHUNK_BYTES: usize = 8192;
/// Default time from sending the text reply until the first audio chunk is ready.
pub const NPC_VOICE_TTS_BUDGET_SECS: f64 = 3.0;
/// Maximum time between one audio chunk being ready and the next.
pub const NPC_VOICE_STALL_SECS: f64 = 1.0;
/// Maximum audio duration of one utterance.
pub const NPC_VOICE_MAX_UTTERANCE_SECS: f64 = 20.0;
/// Maximum voice chunks written per connection per tick.
pub const NPC_VOICE_MAX_CHUNKS_PER_TICK: usize = 1;
pub const NPC_VOICE_SAMPLE_RATE: u32 = 24000;
pub const NPC_VOICE_OPUS_FRAME_MS: u32 = 20;

/// Maximum interaction range for crafting stations (meters, `ADR-0019`).
pub const CRAFT_INTERACT_RANGE: f32 = 4.0;

/// Authoritative station profession identifiers (`ADR-0019`, v0.9).
pub const STATION_ALCHEMY: &str = "alchemy";
pub const STATION_BLACKSMITHING: &str = "blacksmithing";

/// Gold cost deducted atomically when founding a new guild (`ADR-0019`).
pub const GUILD_CREATE_COST_GOLD: u32 = 10;

/// Maximum members in a persistent guild (`ADR-0019`).
pub const MAX_GUILD_MEMBERS: usize = 50;

/// Maximum friends on a character's persistent friend list (`ADR-0019`).
pub const MAX_FRIENDS: usize = 50;

/// Guild name length bounds (`ADR-0019`).
pub const MIN_GUILD_NAME_LEN: usize = 3;
pub const MAX_GUILD_NAME_LEN: usize = 24;

/// Maximum characters in a guild Message of the Day (`ADR-0019`).
pub const MAX_GUILD_MOTD_LEN: usize = 200;

/// Pending guild invite timeout in seconds and 20 Hz ticks (30 seconds).
pub const GUILD_INVITE_TIMEOUT_SECS: u32 = 30;
pub const GUILD_INVITE_TIMEOUT_TICKS: u64 = 600;

/// Starting world-object ID reserved for deterministic zone interactive props (`ADR-0018`).
pub const WORLD_OBJECT_ID_BASE: u64 = 3_000_000;

/// Maximum interaction range for seats and `/sit` auto-snap (meters).
pub const SEAT_INTERACT_RANGE: f32 = 2.5;

/// Maximum interaction range for doors/gates (meters).
pub const DOOR_INTERACT_RANGE: f32 = 3.0;

/// Maximum interaction range for harvest nodes (meters).
pub const HARVEST_INTERACT_RANGE: f32 = 2.5;

/// Default harvest node respawn duration in 20 Hz ticks (45 seconds, scaled by `respawn_scale`).
pub const HARVEST_RESPAWN_TICKS: u64 = 900;

/// Default auto-close duration for open doors/gates in 20 Hz ticks (60 seconds).
pub const DOOR_AUTO_CLOSE_TICKS: u64 = 1_200;

/// Maximum item quantity in a single economy item entry or mail total (ADR-0023 §3.4, §5.1).
pub const MAX_ECONOMY_ITEM_QUANTITY: u32 = 200;

/// Maximum distinct item entries in a direct trade offer (ADR-0023 §4).
pub const MAX_TRADE_ITEMS: usize = 6;

/// Direct trade invitation timeout: 30 s at 20 Hz (ADR-0023 §4).
pub const TRADE_INVITE_TIMEOUT_TICKS: u64 = 600;

/// Direct trade open inactivity timeout: 120 s at 20 Hz (ADR-0023 §4).
pub const TRADE_INACTIVITY_TIMEOUT_TICKS: u64 = 2_400;

/// Interaction range for mailboxes and direct trade (ADR-0023 §4, §5.1).
pub const MAILBOX_INTERACT_RANGE: f32 = 5.0;

/// Maximum attachments per mail (ADR-0023 §5.1).
pub const MAX_MAIL_ATTACHMENTS: usize = 5;

/// Maximum total item units across all attachments of one mail (ADR-0023 §5.1).
pub const MAX_MAIL_ATTACHMENT_UNITS: u32 = 200;

/// Mail subject length bounds in Unicode scalar values (ADR-0023 §5.1).
pub const MAX_MAIL_SUBJECT_LEN: usize = 60;

/// Mail body max length in Unicode scalar values (ADR-0023 §5.1).
pub const MAX_MAIL_BODY_LEN: usize = 1_000;

/// Mail list page size (ADR-0023 §7).
pub const MAIL_PAGE_SIZE: u32 = 10;

/// Maximum open player-sent mails held by one recipient (ADR-0023 §5.2).
pub const MAIL_RECIPIENT_OPEN_CAP: i64 = 50;

/// Maximum open sent + returned mails outstanding for one sender (ADR-0023 §5.2).
pub const MAIL_SENDER_OPEN_CAP: i64 = 30;

/// Mail send rate limits (ADR-0023 §5.2).
pub const MAIL_RATE_LIMIT_10M: i64 = 10;
pub const MAIL_RATE_LIMIT_10M_SECS: i64 = 600;
pub const MAIL_RATE_LIMIT_24H: i64 = 30;
pub const MAIL_RATE_LIMIT_24H_SECS: i64 = 86_400;

/// Player mail expiry in real Unix seconds: 30 days (ADR-0023 §5.2).
pub const MAIL_EXPIRY_SECS: i64 = 30 * 86_400;

/// Authoritative walking speed for patrolling guards and idle roaming wildlife (m/s).
pub const NPC_PATROL_SPEED: f32 = 1.8;

/// Archetype identifier for friendly patrolling sanctuary/outpost guards (`ADR-0018`).
pub const ARCHETYPE_GUARD: &str = "guard";

/// Maximum members in an ephemeral party (`ADR-0018`).
pub const MAX_PARTY_SIZE: usize = 5;

/// Pending party invite timeout in 20 Hz ticks (30 seconds).
pub const PARTY_INVITE_TIMEOUT_TICKS: u64 = 600;

/// Same-zone proximity radius for shared party quest credit, XP, gold, and loot (meters).
pub const PARTY_SHARE_RANGE: f32 = 40.0;

/// Periodic `PartySync` throttle interval in 20 Hz ticks (~2 Hz = every 500 ms).
pub const PARTY_SYNC_INTERVAL_TICKS: u64 = 10;

/// Group XP bonus percentage per additional eligible party member within `PARTY_SHARE_RANGE`
/// (capped at +40% for 5 eligible members).
pub const PARTY_XP_BONUS_PER_MEMBER_PCT: u32 = 10;

/// Maximum number of characters allowed per account (ADR-0005).
pub const MAX_CHARACTERS_PER_ACCOUNT: usize = 5;

/// Account email length bounds.
pub const MIN_EMAIL_LEN: usize = 5;
pub const MAX_EMAIL_LEN: usize = 254;

/// Account password length bounds (Unicode scalar values).
pub const MIN_PASSWORD_LEN: usize = 8;
pub const MAX_PASSWORD_LEN: usize = 128;

/// Valid appearance palette indices (`0..=5`, 6 Knight color palettes).
pub const MAX_APPEARANCE_COLOR: u8 = 5;

/// Default auth rate limit (attempts per IP per 60-second window).
pub const DEFAULT_AUTH_RATE_LIMIT: usize = 10;
pub const AUTH_RATE_LIMIT_WINDOW_SECS: u64 = 60;

/// Default TCP listen address.
pub const DEFAULT_BIND_ADDR: &str = "0.0.0.0:7777";

/// Default TCP port.
pub const DEFAULT_PORT: u16 = 7777;

/// Default SQLite database path (ADR-0003).
pub const DEFAULT_DB_PATH: &str = "./data/aethervale.db";

/// Default respawn timer multiplier.
pub const DEFAULT_RESPAWN_SCALE: f32 = 1.0;

/// Minimum allowed respawn timer multiplier.
pub const MIN_RESPAWN_SCALE: f32 = 0.01;

/// Authoritative server simulation tick rate in Hz.
pub const TICK_RATE_HZ: u32 = 20;

/// Fixed simulation step duration in seconds (1 / 20 Hz).
pub const TICK_DT: f32 = 0.05;

/// Fixed simulation tick duration in milliseconds.
pub const TICK_INTERVAL_MS: u64 = 50;

/// Minimum valid frame payload length in bytes.
pub const MIN_FRAME_LEN: usize = 1;

/// Maximum valid frame payload length in bytes (64 KiB).
pub const MAX_FRAME_LEN: usize = 65_536;

/// Default handshake timeout in milliseconds (5 seconds).
pub const DEFAULT_HANDSHAKE_TIMEOUT_MS: u64 = 5_000;

/// Default idle timeout in milliseconds (5 seconds).
pub const DEFAULT_IDLE_TIMEOUT_MS: u64 = 5_000;

/// Default maximum players in the starter zone.
pub const DEFAULT_MAX_PLAYERS: usize = 100;

/// Starter zone identifier ("Aethervale Meadow").
pub const STARTER_ZONE_ID: u32 = 1;
/// Zone 2 identifier ("Ashenwood Hollow").
pub const ZONE_2_ID: u32 = 2;
/// Zone 3 identifier ("Kingsmarket").
pub const ZONE_3_ID: u32 = 3;

/// Canonical zone display names.
pub const ZONE_1_NAME: &str = "Aethervale Meadow";
pub const ZONE_2_NAME: &str = "Ashenwood Hollow";
/// Zone 3 display name.
pub const ZONE_3_NAME: &str = "Kingsmarket";

/// Returns the canonical display name for a known `zone_id`.
pub fn zone_name(zone_id: u32) -> Option<&'static str> {
    match zone_id {
        STARTER_ZONE_ID => Some(ZONE_1_NAME),
        ZONE_2_ID => Some(ZONE_2_NAME),
        ZONE_3_ID => Some(ZONE_3_NAME),
        _ => None,
    }
}

/// Authoritative world day/night clock defaults (ADR-0015, v0.7).
/// Live server default uses a 1:1 24-hour real-time clock (86,400 s/day);
/// synthetic accelerated cycles default to 1,200 s (20 minutes) when enabled.
pub const REALTIME_DAY_LENGTH_SECS: f32 = 86_400.0;
pub const DEFAULT_DAY_LENGTH_SECS: f32 = 1200.0;
pub const MIN_DAY_LENGTH_SECS: f32 = 10.0;
pub const DEFAULT_START_TIME_HOURS: f32 = 10.0;
pub const WORLD_TIME_SYNC_INTERVAL_TICKS: u64 = 1_200; // 60 s at 20 Hz

/// Bidirectional Runestone Portal constants (ADR-0015, v0.7).
pub const PORTAL_INTERACT_RANGE: f32 = 4.5;
pub const PORTAL_COOLDOWN_MS: u64 = 2_000;
pub const PORTAL_COOLDOWN_TICKS: u64 = 40; // 2.0 s at 20 Hz
pub const PORTAL_Z1_TO_Z2: &str = "portal_z1_to_z2";
pub const PORTAL_Z2_TO_Z1: &str = "portal_z2_to_z1";
/// Kingsmarket portals (Zone 3 spec, PR #197).
pub const PORTAL_Z1_TO_Z3: &str = "portal_z1_to_z3";
pub const PORTAL_Z3_TO_Z1: &str = "portal_z3_to_z1";
pub const PORTAL_Z2_TO_Z3: &str = "portal_z2_to_z3";
pub const PORTAL_Z3_TO_Z2: &str = "portal_z3_to_z2";

/// Movement speeds (m/s).
pub const RUN_SPEED: f32 = 7.0;
pub const WALK_SPEED: f32 = 2.5;
pub const BACKPEDAL_SPEED: f32 = 4.5;
pub const TURN_RATE: f32 = PI;

/// Prop collision body (meters, ADR-0022, `protocol/collision.md`).
pub const PLAYER_COLLISION_RADIUS: f64 = 0.4;
/// Body height above the feet (`position.y`) for height-band tests.
pub const PLAYER_COLLISION_HEIGHT: f64 = 1.8;
pub const NPC_COLLISION_RADIUS: f64 = 0.4;

/// Starter zone playable bounds (meters).
pub const ZONE_MIN_X: f32 = -100.0;
pub const ZONE_MAX_X: f32 = 100.0;
pub const ZONE_MIN_Z: f32 = -100.0;
pub const ZONE_MAX_Z: f32 = 100.0;

/// Maximum radius around origin for initial spawn offsets (meters).
pub const SPAWN_OFFSET_MAX_RADIUS: f32 = 2.0;

/// Display name constraints.
pub const MIN_NAME_LEN: usize = 3;
pub const MAX_NAME_LEN: usize = 20;

/// Client version string max length.
pub const MAX_CLIENT_VERSION_LEN: usize = 32;

/// Chat limits.
pub const MAX_CHAT_CHARS: usize = 256;
pub const CHAT_RATE_LIMIT_MAX: usize = 5;
pub const CHAT_RATE_LIMIT_WINDOW_SECS: u64 = 5;

/// Combat, progression, and NPC constants (v0.2).
pub const PLAYER_START_LEVEL: u32 = 1;
pub const PLAYER_START_HP: u32 = 100;
pub const PLAYER_HP_PER_LEVEL: u32 = 20;
pub const OUT_OF_COMBAT_DELAY_TICKS: u64 = 100; // 5.0 s at 20 Hz
pub const REGEN_INTERVAL_TICKS: u64 = 4; // 1 HP every 4 ticks = 5 HP/s
pub const PLAYER_RESPAWN_TICKS: u64 = 100; // 5.0 s at 20 Hz
pub const TRAINING_DUMMY_REGEN_DELAY_TICKS: u64 = 100; // 5.0 s at 20 Hz
pub const AUTOSAVE_INTERVAL_TICKS: u64 = 600; // 30.0 s at 20 Hz

/// Starting entity ID for deterministic zone-spawned NPCs.
pub const NPC_ENTITY_ID_BASE: u64 = 1_000_000;

/// Loot, inventory, and equipment constants (`ADR-0008`, `protocol/messages.md` v0.5).
pub const BAG_CAPACITY: usize = 16;
pub const LOOT_ID_BASE: u64 = 2_000_000;
pub const LOOT_PICKUP_RANGE: f32 = 5.0;
pub const LOOT_OWNER_EXCLUSIVITY_TICKS: u64 = 600; // 30.0 s at 20 Hz
pub const LOOT_DESPAWN_TICKS: u64 = 1_200; // 60.0 s at 20 Hz
pub const CONSUMABLE_COOLDOWN_MS: u64 = 5_000;
pub const CONSUMABLE_COOLDOWN_TICKS: u64 = 100; // 5.0 s at 20 Hz

/// NPC AI radii & speeds (v0.2).
pub const NPC_AGGRO_RADIUS: f32 = 10.0;
pub const NPC_LEASH_RADIUS: f32 = 25.0;
pub const NPC_MELEE_RANGE: f32 = 3.0;
pub const NPC_LEASH_SPEED: f32 = 7.0;

/// Canonical starter ability identifiers.
pub const MAX_RESOURCE: u32 = 100;
pub const GCD_MS: u64 = 1_000;
pub const GCD_TICKS: u64 = 20;

// Warrior abilities
pub const ABILITY_HEROIC_STRIKE: &str = "heroic_strike";
pub const ABILITY_WHIRLWIND: &str = "whirlwind";
pub const ABILITY_SHIELD_WALL: &str = "shield_wall";
pub const ABILITY_SECOND_WIND: &str = "second_wind";
// Mage abilities
pub const ABILITY_FIREBALL: &str = "fireball";
pub const ABILITY_FROST_NOVA: &str = "frost_nova";
pub const ABILITY_ARCANE_BARRAGE: &str = "arcane_barrage";
pub const ABILITY_ARCANE_BARRIER: &str = "arcane_barrier";
// Cleric abilities
pub const ABILITY_SMITE: &str = "smite";
pub const ABILITY_HOLY_BURN: &str = "holy_burn";
pub const ABILITY_FLASH_HEAL: &str = "flash_heal";
pub const ABILITY_BLESSING_OF_LIGHT: &str = "blessing_of_light";
// NPC attack
pub const ABILITY_NPC_ATTACK: &str = "npc_attack";

// Status effects
pub const EFFECT_SHIELD_WALL: &str = "shield_wall";
pub const EFFECT_ARCANE_BARRIER: &str = "arcane_barrier";
pub const EFFECT_FROZEN: &str = "frozen";
pub const EFFECT_BURNING: &str = "burning";
pub const EFFECT_BLESSED: &str = "blessed";

/// Canonical NPC archetypes.
pub const ARCHETYPE_PLAYER: &str = "player";
pub const ARCHETYPE_TRAINING_DUMMY: &str = "training_dummy";
pub const ARCHETYPE_TIMBER_WOLF: &str = "timber_wolf";
pub const ARCHETYPE_WILD_BOAR: &str = "wild_boar";
pub const ARCHETYPE_QUEST_GIVER: &str = "quest_giver";
pub const ARCHETYPE_VENDOR: &str = "vendor";
pub const ARCHETYPE_AUCTIONEER: &str = "auctioneer";
pub const ARCHETYPE_ASHEN_STALKER: &str = "ashen_stalker";
pub const ARCHETYPE_MOSSBACK_GOLEM: &str = "mossback_golem";
pub const ARCHETYPE_HOLLOW_RAVAGER: &str = "hollow_ravager";

/// Friendly NPC interaction range in meters (`ADR-0011`, `protocol/messages.md` v0.6).
pub const INTERACT_RANGE: f32 = 5.0;

/// Maximum quantity allowed per single vendor buy/sell trade (Protocol v0.11).
/// Quantity must be `1..=200`; bought items spread across bag slots.
pub const MAX_VENDOR_QUANTITY: u32 = 200;

/// Maximum gold a character can hold (Protocol v0.11). Gold is a single unit stored as `u32`.
pub const MAX_GOLD: u32 = 9_999_999;

/// Auction House constants (ADR-0023 §6, Protocol v12).
pub const AUCTION_MAX_ACTIVE_PER_CHAR: i64 = 10;
pub const AUCTION_PAGE_SIZE: u32 = 20;
pub const AUCTION_SEARCH_TEXT_MAX_LEN: usize = 60;
pub const AUCTION_SEARCH_RATE_LIMIT_PER_SEC: usize = 4;
pub const AUCTION_EXPIRY_BATCH_LIMIT: usize = 20;
pub const AUCTION_CUT_PERCENT: u64 = 5;
pub const AUCTION_MIN_BID_INCREMENT_PERCENT: u64 = 5;

/// XP required to advance from `level` to `level + 1`.
pub fn xp_to_next(level: u32) -> u32 {
    level.max(1).saturating_mul(100)
}

/// Maximum HP for a player of `level`.
pub fn max_hp_for_level(level: u32) -> u32 {
    PLAYER_START_HP.saturating_add(level.saturating_sub(1).saturating_mul(PLAYER_HP_PER_LEVEL))
}

/// Right-handed Y-up position in meters.
#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
pub struct Vec3 {
    pub x: f32,
    pub y: f32,
    pub z: f32,
}

impl Vec3 {
    pub const ZERO: Self = Self {
        x: 0.0,
        y: 0.0,
        z: 0.0,
    };

    pub fn new(x: f32, y: f32, z: f32) -> Self {
        Self { x, y, z }
    }

    pub fn is_finite(self) -> bool {
        self.x.is_finite() && self.y.is_finite() && self.z.is_finite()
    }

    /// Planar (XZ) Euclidean distance to another point.
    pub fn planar_distance(self, other: Self) -> f32 {
        (self.x - other.x).hypot(self.z - other.z)
    }
}

/// Entity kind in `Spawn` messages.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum EntityKind {
    Player,
    Npc,
}

/// Alive/dead state for players and NPCs.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum EntityState {
    Alive,
    Dead,
}

/// Combat event kind in `CombatEvent`.
/// Playable character class (`ADR-0006`).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum CharacterClass {
    #[default]
    Warrior,
    Mage,
    Cleric,
}

impl CharacterClass {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Warrior => "warrior",
            Self::Mage => "mage",
            Self::Cleric => "cleric",
        }
    }

    pub fn parse(raw: &str) -> Option<Self> {
        match raw.trim() {
            "warrior" => Some(Self::Warrior),
            "mage" => Some(Self::Mage),
            "cleric" => Some(Self::Cleric),
            _ => None,
        }
    }

    pub fn resource_type(self) -> ResourceType {
        match self {
            Self::Warrior => ResourceType::Rage,
            Self::Mage | Self::Cleric => ResourceType::Mana,
        }
    }

    pub fn starting_resource(self) -> u32 {
        match self {
            Self::Warrior => 0,
            Self::Mage | Self::Cleric => MAX_RESOURCE,
        }
    }

    pub fn max_hp_for_level(self, level: u32) -> u32 {
        let lvl = level.max(1);
        match self {
            Self::Warrior => 130 + (lvl - 1) * 26,
            Self::Mage => 85 + (lvl - 1) * 16,
            Self::Cleric => 105 + (lvl - 1) * 20,
        }
    }
}

/// Class resource pool type.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ResourceType {
    Rage,
    Mana,
}

/// Active status effect entry serialized in `EntitySnapshot.effects`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct StatusEffectSnapshot {
    pub id: String,
    pub remaining_ms: u32,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum CombatEventKind {
    Damage,
    Heal,
    DotTick,
    HotTick,
    EffectApplied,
    EffectExpired,
    Death,
    Respawn,
}

/// Reason for `HelloReject`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum HelloRejectReason {
    UnsupportedProtocolVersion,
}

/// Knight armor/cape palette appearance (`0..=5` each).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct CharacterAppearance {
    pub primary_color: u8,
    pub accent_color: u8,
}

impl Default for CharacterAppearance {
    fn default() -> Self {
        Self {
            primary_color: 0,
            accent_color: 3,
        }
    }
}

impl CharacterAppearance {
    pub fn is_valid(self) -> bool {
        self.primary_color <= MAX_APPEARANCE_COLOR && self.accent_color <= MAX_APPEARANCE_COLOR
    }
}

/// Character roster entry returned in `AuthOk`, `CharacterListOk`, `CharacterCreated`,
/// and `ReturnedToCharacterSelect`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct CharacterSummary {
    pub character_id: i64,
    pub name: String,
    pub class_id: CharacterClass,
    pub level: u32,
    pub zone_id: u32,
    pub appearance: CharacterAppearance,
}

/// Reason for `AuthReject`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum AuthRejectReason {
    InvalidEmail,
    WeakPassword,
    EmailTaken,
    InvalidCredentials,
    AccountAlreadyLoggedIn,
    RateLimited,
}

/// Action name in `CharacterActionReject`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum CharacterAction {
    Create,
    Delete,
    EnterWorld,
}

/// Reason for `CharacterActionReject`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum CharacterActionRejectReason {
    NameInvalid,
    NameTaken,
    MaxCharactersReached,
    InvalidAppearance,
    InvalidClass,
    NotFound,
    ZoneFull,
    AlreadyInWorld,
    CharacterSaving,
    /// The zone refused or could not complete the join after the save-barrier
    /// wait. Not retried automatically; the client remains at character select.
    ZoneJoinFailed,
    /// The character could not be loaded from persistence. Not retried
    /// automatically; the client remains at character select.
    CharacterLoadFailed,
    /// Character deletion blocked by active auctions or open mail with assets (v12).
    CharacterHasEconomy,
}

/// Reason for `Despawn`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum DespawnReason {
    Disconnected,
    Timeout,
    ReturnedToCharacterSelect,
    ZoneTransfer,
}

/// Canonical v0.2 error codes.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ErrorCode {
    BadMessage,
    NotLoggedIn,
    RateLimited,
    ChatTooLong,
    InvalidTarget,
    OutOfRange,
    OnCooldown,
    CasterDead,
    UnknownAbility,
    InsufficientResource,
    LootNotFound,
    NotLootOwner,
    InventoryFull,
    EmptySlot,
    CannotEquip,
    CannotUseItem,
    QuestNotFound,
    QuestNotAvailable,
    QuestNotActive,
    QuestNotReady,
    InsufficientGold,
    UnknownItem,
    /// A limited vendor item is exhausted for this player (v0.11).
    SoldOut,
    /// A sale would take gold above `MAX_GOLD` (v0.11).
    GoldCap,
    InvalidPortal,
    Dead,
    ObjectNotFound,
    ObjectUnavailable,
    NotInParty,
    AlreadyInParty,
    PartyFull,
    NotPartyLeader,
    InviteNotFound,
    PlayerNotFound,
    NotInGuild,
    AlreadyInGuild,
    GuildFull,
    GuildNameTaken,
    InvalidGuildName,
    InsufficientGuildRank,
    FriendListFull,
    AlreadyFriends,
    NotFriends,
    CannotTargetSelf,
    RecipeNotFound,
    WrongStation,
    MissingReagents,
    /// Database transaction failed; nothing changed (v12).
    PersistenceFailed,
    /// Outdated trade revision, auction version, or zone epoch (v12).
    StaleState,
    /// A compare-and-swap economy commit lost because the character changed (v12).
    /// Retryable: the losing commit is not recorded, so the same request_id can be retried.
    EconomyConflict,
    /// Participant already has an open trade or invitation (v12).
    TradeBusy,
    /// Trade missing or caller is not a participant (v12).
    TradeNotFound,
    /// Trade or border crossing attempted during combat (v12).
    InCombat,
    /// Item cannot be transferred in player economy (v12).
    ItemNotTradable,
    /// Not enough items in the bag (v12).
    InsufficientItems,
    /// Sender or recipient mail cap reached (v12).
    MailboxFull,
    /// Mail missing, no longer open, or owned by someone else (v12).
    MailNotFound,
    /// Seller already has 10 active auctions (v12).
    AuctionLimit,
    /// Auction sold, expired, canceled, or missing (v12).
    AuctionClosed,
    /// Bid below the minimum (v12).
    BidTooLow,
    /// Seller tried to cancel an auction with a bid (v12).
    AuctionHasBids,
    /// Auction price exceeds the 1..=9,999,999 range (v12).
    PriceOutOfRange,
    /// Action sent before acknowledging a zone transfer (v12).
    ZoneLoading,
}

/// Canonical equipment slot (`ADR-0008`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum EquipSlot {
    Weapon,
    Head,
    Chest,
    Trinket,
}

impl EquipSlot {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Weapon => "weapon",
            Self::Head => "head",
            Self::Chest => "chest",
            Self::Trinket => "trinket",
        }
    }

    pub fn parse(raw: &str) -> Option<Self> {
        match raw.trim() {
            "weapon" => Some(Self::Weapon),
            "head" => Some(Self::Head),
            "chest" => Some(Self::Chest),
            "trinket" => Some(Self::Trinket),
            _ => None,
        }
    }
}

/// Occupied bag slot in `InventorySync` and `CharacterRecord`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct BagSlotEntry {
    pub slot: u8,
    pub item_id: String,
    pub quantity: u32,
}

/// Equipped item IDs across the 4 canonical equipment slots (`ADR-0008`).
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct EquipmentLoadout {
    pub weapon: Option<String>,
    pub head: Option<String>,
    pub chest: Option<String>,
    pub trinket: Option<String>,
}

impl EquipmentLoadout {
    pub fn get(&self, slot: EquipSlot) -> Option<&str> {
        match slot {
            EquipSlot::Weapon => self.weapon.as_deref(),
            EquipSlot::Head => self.head.as_deref(),
            EquipSlot::Chest => self.chest.as_deref(),
            EquipSlot::Trinket => self.trinket.as_deref(),
        }
    }

    pub fn set(&mut self, slot: EquipSlot, value: Option<String>) -> Option<String> {
        match slot {
            EquipSlot::Weapon => std::mem::replace(&mut self.weapon, value),
            EquipSlot::Head => std::mem::replace(&mut self.head, value),
            EquipSlot::Chest => std::mem::replace(&mut self.chest, value),
            EquipSlot::Trinket => std::mem::replace(&mut self.trinket, value),
        }
    }
}

/// Derived character combat stats sent in `InventorySync`.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct CharacterStats {
    pub max_hp: u32,
    pub bonus_hp: u32,
    pub bonus_power: u32,
    pub bonus_armor: u32,
}

/// Single item entry in a `LootSpawn` drop.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct LootItem {
    pub item_id: String,
    pub quantity: u32,
}

/// Reason a world loot drop despawned.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum LootDespawnReason {
    Looted,
    Expired,
}

/// Authoritative quest status per character (`ADR-0011`, `protocol/messages.md` v0.6).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum QuestStatus {
    Available,
    InProgress,
    Ready,
    Completed,
}

impl QuestStatus {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Available => "available",
            Self::InProgress => "in_progress",
            Self::Ready => "ready",
            Self::Completed => "completed",
        }
    }

    pub fn parse(raw: &str) -> Option<Self> {
        match raw.trim() {
            "available" => Some(Self::Available),
            "in_progress" => Some(Self::InProgress),
            "ready" => Some(Self::Ready),
            "completed" => Some(Self::Completed),
            _ => None,
        }
    }
}

/// One quest entry inside `QuestSync` (`protocol/messages.md` v0.6).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct QuestEntry {
    pub quest_id: String,
    pub title: String,
    pub description: String,
    pub giver_archetype: String,
    pub status: QuestStatus,
    pub objective_text: String,
    pub progress: u32,
    pub required: u32,
    pub reward_xp: u32,
    pub reward_gold: u32,
    pub reward_items: Vec<LootItem>,
}

/// One vendor stock item inside `VendorCatalog` (`protocol/messages.md` v0.6).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct VendorCatalogItem {
    pub item_id: String,
    pub buy_price: u32,
    pub sell_price: u32,
    /// Limited items only (v0.11): units this player can still buy.
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub stock_remaining: Option<u32>,
    /// Limited items only (v0.11): seconds until this player's stock refills
    /// (0 unless sold out for this player).
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub restock_seconds: Option<u32>,
}

/// Authoritative entity posture inside `EntitySnapshot` (`ADR-0018`, v0.8).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum EntityPosture {
    #[default]
    Standing,
    Seated,
}

/// Interactive world-object category (`ADR-0018`, v0.8).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum WorldObjectKind {
    Seat,
    Door,
    HarvestNode,
    CraftingStation,
    Mailbox,
}

/// Economy item entry used in direct trade offers and mail attachments (ADR-0023 §3.4).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct EconomyItemEntry {
    pub item_id: String,
    pub quantity: u32,
}

/// Summary row inside `MailPage` (ADR-0023 §5, §7).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct MailSummary {
    pub mail_id: i64,
    pub kind: String,
    pub sender_name: String,
    pub subject: String,
    pub gold: u32,
    pub attachment_count: u32,
    pub is_read: bool,
    pub can_return: bool,
    pub created_at: i64,
    pub expires_at: i64,
}

/// Wire snapshot of a single interactive world object (`WorldObjectSync` / `WorldObjectUpdate`).
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct WorldObjectEntry {
    pub object_id: u64,
    pub kind: WorldObjectKind,
    pub template_id: String,
    pub name: String,
    pub position: Vec3,
    pub yaw: f32,
    pub state: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub occupied_by: Option<u64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub station_kind: Option<String>,
}

/// Wire snapshot of a single party member inside `PartySync` (`ADR-0018`, v0.8).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct PartyMemberSnapshot {
    pub character_id: i64,
    pub entity_id: u64,
    pub name: String,
    pub class_id: CharacterClass,
    pub level: u32,
    pub zone_id: u32,
    pub hp: u32,
    pub max_hp: u32,
    pub resource: u32,
    pub max_resource: u32,
    pub online: bool,
}

/// Single friend entry inside `FriendListSync` (`ADR-0019`, v0.9).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct FriendEntry {
    pub name: String,
    pub class_id: CharacterClass,
    pub level: u32,
    pub online: bool,
    pub zone_id: u32,
}

/// Persistent guild membership rank (`ADR-0019`, v0.9).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum GuildRank {
    Leader,
    Officer,
    Member,
}

impl GuildRank {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Leader => "leader",
            Self::Officer => "officer",
            Self::Member => "member",
        }
    }

    pub fn parse(raw: &str) -> Option<Self> {
        match raw.trim().to_ascii_lowercase().as_str() {
            "leader" => Some(Self::Leader),
            "officer" => Some(Self::Officer),
            "member" => Some(Self::Member),
            _ => None,
        }
    }
}

/// Single member row inside `GuildInfo` (`ADR-0019`, v0.9).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct GuildMemberInfo {
    pub character_id: i64,
    pub name: String,
    pub class_id: CharacterClass,
    pub level: u32,
    pub rank: GuildRank,
    pub online: bool,
    pub zone_id: u32,
}

/// Full guild snapshot payload inside `GuildSync` (`ADR-0019`, v0.9).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct GuildInfo {
    pub id: i64,
    pub name: String,
    pub motd: String,
    pub members: Vec<GuildMemberInfo>,
}

/// Single reagent requirement inside `CraftRecipeDef` (`ADR-0019`, v0.9).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct CraftIngredientDef {
    pub item_id: String,
    pub quantity: u32,
}

/// Authoritative crafting recipe definition sent in `CraftRecipesSync` (`ADR-0019`, v0.9).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct CraftRecipeDef {
    pub recipe_id: String,
    pub name: String,
    pub station_kind: String,
    pub ingredients: Vec<CraftIngredientDef>,
    pub output_item_id: String,
    pub output_quantity: u32,
}

/// Entity transform & combat snapshot inside `WorldSnapshot`.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct EntitySnapshot {
    pub entity_id: u64,
    pub position: Vec3,
    pub yaw: f32,
    pub speed: f32,
    pub hp: u32,
    pub max_hp: u32,
    pub resource: u32,
    pub max_resource: u32,
    pub state: EntityState,
    #[serde(default)]
    pub posture: EntityPosture,
    pub target_id: Option<u64>,
    pub effects: Vec<StatusEffectSnapshot>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub guild_name: Option<String>,
}

/// Validated movement intent payload.
#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
pub struct MoveInputData {
    pub seq: u32,
    pub forward: i8,
    pub strafe: i8,
    pub turn: i8,
    pub yaw: f32,
    pub run: bool,
}

/// One listing row in `AuctionPage` and `AuctionUpdated` (v12, ADR-0023 §6, §7).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct AuctionListingRow {
    pub auction_id: i64,
    pub item_id: String,
    pub quantity: u32,
    pub start_bid: u32,
    pub current_bid: Option<u32>,
    pub buyout: Option<u32>,
    pub version: u64,
    pub status: String,
    pub time_left_s: u64,
    pub is_own: bool,
    pub is_highest_bidder: bool,
}

/// Messages sent from client to server (`C -> S`).
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(tag = "type")]
pub enum ClientMessage {
    Hello {
        protocol_version: u32,
        client_version: String,
    },
    AuthRegister {
        email: String,
        password: String,
    },
    AuthLogin {
        email: String,
        password: String,
    },
    AuthLogout,
    CharacterList,
    CharacterCreate {
        name: String,
        class_id: String,
        appearance: CharacterAppearance,
    },
    CharacterDelete {
        character_id: i64,
    },
    CharacterEnterWorld {
        character_id: i64,
    },
    ReturnToCharacterSelect,
    MoveInput {
        seq: u32,
        forward: i8,
        strafe: i8,
        turn: i8,
        yaw: f32,
        run: bool,
    },
    TargetSelect {
        target_id: Option<u64>,
    },
    AbilityUse {
        ability_id: String,
        target_id: Option<u64>,
    },
    LootPickup {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        request_id: Option<String>,
        loot_id: u64,
    },
    ItemEquip {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        request_id: Option<String>,
        bag_slot: u8,
    },
    ItemUnequip {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        request_id: Option<String>,
        equip_slot: String,
    },
    ItemUse {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        request_id: Option<String>,
        bag_slot: u8,
    },
    ItemDrop {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        request_id: Option<String>,
        bag_slot: u8,
    },
    QuestAccept {
        npc_entity_id: u64,
        quest_id: String,
    },
    QuestAbandon {
        quest_id: String,
    },
    QuestTurnIn {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        request_id: Option<String>,
        npc_entity_id: u64,
        quest_id: String,
    },
    VendorCatalogRequest {
        npc_entity_id: u64,
    },
    VendorBuy {
        npc_entity_id: u64,
        item_id: String,
        quantity: u32,
        request_id: String,
    },
    VendorSell {
        npc_entity_id: u64,
        bag_slot: u8,
        quantity: u32,
        request_id: String,
    },
    PortalUse {
        portal_id: String,
    },
    ZoneTransferReady {
        transfer_epoch: u64,
    },
    WorldObjectInteract {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        request_id: Option<String>,
        object_id: u64,
    },
    EmoteSit,
    PartyInvite {
        target_name: String,
    },
    PartyInviteResponse {
        invite_id: u64,
        accept: bool,
    },
    PartyLeave,
    PartyKick {
        target_character_id: i64,
    },
    WhisperSend {
        target_name: String,
        message: String,
    },
    FriendAdd {
        target_name: String,
    },
    FriendRemove {
        target_name: String,
    },
    FriendListRequest,
    GuildCreate {
        name: String,
    },
    GuildInvite {
        target_name: String,
    },
    GuildInviteResponse {
        guild_id: i64,
        accept: bool,
    },
    GuildLeave,
    GuildKick {
        target_name: String,
    },
    GuildPromote {
        target_name: String,
        rank: GuildRank,
    },
    GuildSetMotd {
        motd: String,
    },
    GuildDisband,
    CraftRequest {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        request_id: Option<String>,
        station_object_id: u64,
        recipe_id: String,
    },
    ChatSend {
        channel: String,
        text: String,
    },
    TradeRequest {
        target_entity_id: u64,
    },
    TradeRespond {
        trade_id: u64,
        accept: bool,
    },
    TradeSetOffer {
        trade_id: u64,
        #[serde(default)]
        items: Vec<EconomyItemEntry>,
        #[serde(default)]
        gold: u32,
    },
    TradeConfirm {
        trade_id: u64,
        revision: u64,
        request_id: String,
    },
    TradeCancel {
        trade_id: u64,
    },
    MailList {
        #[serde(default)]
        page: u32,
    },
    MailRead {
        mail_id: i64,
    },
    MailSend {
        recipient_name: String,
        subject: String,
        #[serde(default)]
        body: String,
        #[serde(default)]
        items: Vec<EconomyItemEntry>,
        #[serde(default)]
        gold: u32,
        request_id: String,
    },
    MailClaim {
        mail_id: i64,
        request_id: String,
    },
    MailReturn {
        mail_id: i64,
        request_id: String,
    },
    MailDelete {
        mail_id: i64,
        request_id: String,
    },
    MailBlock {
        character_name: String,
        #[serde(default)]
        request_id: Option<String>,
    },
    MailUnblock {
        character_name: String,
        #[serde(default)]
        request_id: Option<String>,
    },
    AuctionSearch {
        #[serde(default)]
        text: String,
        #[serde(default)]
        kind: Option<String>,
        #[serde(default)]
        mine: bool,
        #[serde(default)]
        page: u32,
    },
    AuctionCreate {
        item_id: String,
        quantity: u32,
        start_bid: u64,
        #[serde(default)]
        buyout: Option<u64>,
        duration_hours: u32,
        request_id: String,
    },
    AuctionBid {
        auction_id: i64,
        amount: u64,
        expected_version: u64,
        request_id: String,
    },
    AuctionBuyout {
        auction_id: i64,
        expected_version: u64,
        request_id: String,
    },
    AuctionCancel {
        auction_id: i64,
        expected_version: u64,
        request_id: String,
    },
    Ping {
        nonce: u64,
        client_time_ms: u64,
    },
}

/// Messages sent from server to client (`S -> C`).
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(tag = "type")]
pub enum ServerMessage {
    HelloAck {
        protocol_version: u32,
        server_tick_rate: u32,
    },
    HelloReject {
        reason: HelloRejectReason,
        supported_version: u32,
    },
    AuthOk {
        account_id: i64,
        email: String,
        max_characters: usize,
        characters: Vec<CharacterSummary>,
    },
    AuthReject {
        reason: AuthRejectReason,
    },
    AuthLoggedOut,
    CharacterListOk {
        max_characters: usize,
        characters: Vec<CharacterSummary>,
    },
    CharacterCreated {
        character: CharacterSummary,
    },
    CharacterDeleted {
        character_id: i64,
    },
    CharacterActionReject {
        action: CharacterAction,
        reason: CharacterActionRejectReason,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        retry_after_ms: Option<u32>,
    },
    LoginOk {
        character_id: i64,
        entity_id: u64,
        zone_id: u32,
        server_tick: u64,
        name: String,
        class_id: CharacterClass,
        appearance: CharacterAppearance,
        position: Vec3,
        yaw: f32,
        hp: u32,
        max_hp: u32,
        resource_type: ResourceType,
        resource: u32,
        max_resource: u32,
        level: u32,
        xp: u32,
        xp_to_next: u32,
        #[serde(default)]
        transfer_epoch: u64,
    },
    ReturnedToCharacterSelect {
        max_characters: usize,
        characters: Vec<CharacterSummary>,
    },
    Spawn {
        zone_epoch: u64,
        entity_id: u64,
        kind: EntityKind,
        archetype: String,
        name: String,
        #[serde(skip_serializing_if = "Option::is_none")]
        class_id: Option<CharacterClass>,
        #[serde(skip_serializing_if = "Option::is_none")]
        appearance: Option<CharacterAppearance>,
        position: Vec3,
        yaw: f32,
        hp: u32,
        max_hp: u32,
        #[serde(skip_serializing_if = "Option::is_none")]
        resource_type: Option<ResourceType>,
        #[serde(skip_serializing_if = "Option::is_none")]
        resource: Option<u32>,
        #[serde(skip_serializing_if = "Option::is_none")]
        max_resource: Option<u32>,
        level: u32,
        state: EntityState,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        equipment: Option<EquipmentLoadout>,
    },
    Despawn {
        zone_epoch: u64,
        entity_id: u64,
        reason: DespawnReason,
    },
    WorldSnapshot {
        zone_epoch: u64,
        server_tick: u64,
        last_processed_seq: u32,
        entities: Vec<EntitySnapshot>,
    },
    AbilityCooldown {
        ability_id: String,
        cooldown_ms: u64,
        ready_at_tick: u64,
        gcd_ms: u64,
        gcd_ready_at_tick: u64,
    },
    CombatEvent {
        zone_epoch: u64,
        server_tick: u64,
        source_id: u64,
        target_id: u64,
        ability_id: String,
        kind: CombatEventKind,
        amount: u32,
        target_hp: u32,
        target_max_hp: u32,
    },
    ProgressionUpdate {
        entity_id: u64,
        level: u32,
        xp: u32,
        xp_to_next: u32,
        max_hp: u32,
        leveled_up: bool,
    },
    InventorySync {
        gold: u32,
        bag_capacity: u8,
        bag: Vec<BagSlotEntry>,
        equipment: EquipmentLoadout,
        stats: CharacterStats,
    },
    EquipmentUpdate {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        zone_epoch: Option<u64>,
        entity_id: u64,
        equipment: EquipmentLoadout,
        server_tick: u64,
    },
    LootSpawn {
        zone_epoch: u64,
        loot_id: u64,
        owner_entity_id: u64,
        position: Vec3,
        gold: u32,
        items: Vec<LootItem>,
    },
    LootDespawn {
        zone_epoch: u64,
        loot_id: u64,
        reason: LootDespawnReason,
    },
    QuestSync {
        quests: Vec<QuestEntry>,
    },
    VendorCatalog {
        zone_epoch: u64,
        npc_entity_id: u64,
        npc_name: String,
        items: Vec<VendorCatalogItem>,
    },
    ZoneTransfer {
        from_zone_id: u32,
        to_zone_id: u32,
        zone_name: String,
        position: Vec3,
        yaw: f32,
        world_time_hours: f32,
        day_length_seconds: f32,
        transfer_reason: String,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        link_id: Option<String>,
        transfer_epoch: u64,
        last_processed_seq: u32,
    },
    WorldTimeSync {
        time_of_day_hours: f32,
        day_length_seconds: f32,
        server_tick: u64,
    },
    ChatBroadcast {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        zone_epoch: Option<u64>,
        channel: String,
        from_entity_id: u64,
        from_name: String,
        text: String,
        server_tick: u64,
        /// Present only on AI NPC replies (v10).
        #[serde(default, skip_serializing_if = "Option::is_none")]
        utterance_id: Option<u64>,
    },
    /// One chunk of synthesized speech for an AI NPC reply (v10, ADR-0021).
    NpcVoice {
        zone_epoch: u64,
        npc_entity_id: u64,
        utterance_id: u64,
        codec: String,
        sample_rate: u32,
        chunk_index: u32,
        #[serde(rename = "final")]
        is_final: bool,
        audio_b64: String,
    },
    WorldObjectSync {
        zone_epoch: u64,
        zone_id: u32,
        objects: Vec<WorldObjectEntry>,
    },
    WorldObjectUpdate {
        zone_epoch: u64,
        object: WorldObjectEntry,
    },
    PartyInviteReceived {
        invite_id: u64,
        from_name: String,
        #[serde(skip_serializing_if = "Option::is_none")]
        party_id: Option<u64>,
    },
    PartySync {
        party_id: Option<u64>,
        leader_character_id: Option<i64>,
        members: Vec<PartyMemberSnapshot>,
    },
    WhisperReceived {
        from_name: String,
        to_name: String,
        message: String,
        outgoing: bool,
    },
    FriendListSync {
        friends: Vec<FriendEntry>,
    },
    GuildInviteReceived {
        guild_id: i64,
        guild_name: String,
        inviter_name: String,
        timeout_secs: u32,
    },
    GuildSync {
        guild: Option<GuildInfo>,
    },
    CraftRecipesSync {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        zone_epoch: Option<u64>,
        recipes: Vec<CraftRecipeDef>,
    },
    CraftResult {
        success: bool,
        recipe_id: String,
        output_item_id: String,
        output_quantity: u32,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        error: Option<String>,
    },
    Pong {
        nonce: u64,
        client_time_ms: u64,
        server_tick: u64,
    },
    /// Account-level result for a mutating economy request carrying `request_id` (v12).
    EconomyResult {
        request_id: String,
        status: String,
    },
    /// Zone-scoped direct trade invitation (v12, ADR-0023 §4).
    TradeInvited {
        zone_epoch: u64,
        trade_id: u64,
        from_entity_id: u64,
        from_name: String,
        expires_in_ms: u64,
    },
    /// Zone-scoped direct trade window snapshot (v12, ADR-0023 §4).
    TradeState {
        zone_epoch: u64,
        trade_id: u64,
        revision: u64,
        partner_entity_id: u64,
        partner_name: String,
        self_items: Vec<EconomyItemEntry>,
        self_gold: u32,
        self_confirmed: bool,
        partner_items: Vec<EconomyItemEntry>,
        partner_gold: u32,
        partner_confirmed: bool,
    },
    /// Zone-scoped direct trade closure notice (v12, ADR-0023 §4).
    TradeClosed {
        zone_epoch: u64,
        trade_id: u64,
        result: String,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        reason: Option<String>,
    },
    /// Account-level paginated mail list (v12, ADR-0023 §5, §7).
    MailPage {
        page: u32,
        total_count: u32,
        has_more: bool,
        mails: Vec<MailSummary>,
    },
    /// Account-level full mail detail (v12, ADR-0023 §5, §7).
    MailDetail {
        mail_id: i64,
        kind: String,
        sender_name: String,
        subject: String,
        body: String,
        gold: u32,
        items: Vec<EconomyItemEntry>,
        is_read: bool,
        can_return: bool,
        created_at: i64,
        expires_at: i64,
    },
    /// Account-level mail unread/open count notice (v12, ADR-0023 §5, §7).
    MailNotice {
        unread_count: u32,
        open_count: u32,
    },
    /// Account-level full mail block list (v12, ADR-0023 §7).
    MailBlockList {
        blocked_characters: Vec<String>,
    },
    /// Zone-scoped paginated Auction House search results (v12, ADR-0023 §6, §7).
    AuctionPage {
        zone_epoch: u64,
        page: u32,
        total_count: u32,
        has_more: bool,
        mine: bool,
        auctions: Vec<AuctionListingRow>,
    },
    /// Zone-scoped single-listing update sent only to the acting player (v12, ADR-0023 §6, §7).
    AuctionUpdated {
        zone_epoch: u64,
        auction: AuctionListingRow,
    },
    Error {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        zone_epoch: Option<u64>,
        code: ErrorCode,
        message: String,
        /// Present only on `sold_out` (v0.11): seconds until the item restocks.
        #[serde(default, skip_serializing_if = "Option::is_none")]
        restock_seconds: Option<u32>,
        /// Echoed on an `Error` that answers `VendorBuy` or `VendorSell` (v12).
        /// Omitted when the error does not answer a vendor buy or sell, or when
        /// the command's `request_id` could not be read.
        #[serde(default, skip_serializing_if = "Option::is_none")]
        request_id: Option<String>,
        /// Exact protocol type of an inventory command rejected with economy_conflict.
        #[serde(default, skip_serializing_if = "Option::is_none")]
        command: Option<String>,
    },
}

/// `zone_epoch` message classification from ADR-0023 §8.4.
///
/// Every `ServerMessage` variant belongs to exactly one class, enforced by an
/// exhaustive match in `ServerMessage::epoch_class`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ServerMessageEpochClass {
    /// Sets the client's current zone epoch (`LoginOk`, `ZoneTransfer`).
    SetsEpoch,
    /// Always carries a top-level `zone_epoch: u64`.
    ZoneScoped,
    /// Carries `zone_epoch: Option<u64>` only in the §8.4 zone-scoped cases.
    Mixed,
    /// Never carries `zone_epoch`; always applied regardless of zone transfers.
    AccountLevel,
}

/// Returns `true` if a `ChatBroadcast` channel is zone-scoped per ADR-0023 §8.4.
/// `party`, `guild`, and `system` are account-level; `say`, `yell`, `zone`,
/// `npc` (and any unknown channel) are zone-scoped.
pub fn is_zone_scoped_chat_channel(channel: &str) -> bool {
    !matches!(channel, "party" | "guild" | "system")
}

impl ServerMessage {
    /// Account-level error (no `zone_epoch`; used for auth, character select,
    /// mail, party, guild, friend, whisper, chat, and gateway/framing errors).
    pub fn error(code: ErrorCode, message: impl Into<String>) -> Self {
        Self::Error {
            zone_epoch: None,
            code,
            message: message.into(),
            restock_seconds: None,
            request_id: None,
            command: None,
        }
    }

    /// Zone-scoped error (carries `zone_epoch: Some(epoch)`; used for vendor,
    /// loot, world object, crafting, quest NPC, portal, targeting, combat, trade,
    /// and Auction House requests).
    pub fn zone_error(code: ErrorCode, message: impl Into<String>, zone_epoch: u64) -> Self {
        Self::Error {
            zone_epoch: Some(zone_epoch),
            code,
            message: message.into(),
            restock_seconds: None,
            request_id: None,
            command: None,
        }
    }

    /// Attaches the rejected inventory command to an economy_conflict error.
    pub fn with_inventory_command(mut self, command_name: &'static str) -> Self {
        if let Self::Error {
            code: ErrorCode::EconomyConflict,
            command,
            ..
        } = &mut self
        {
            *command = Some(command_name.to_string());
        }
        self
    }

    /// Attaches the vendor `request_id` to an `Error`. Other messages are unchanged.
    pub fn with_request_id(mut self, request_id: Option<String>) -> Self {
        if let Self::Error {
            request_id: slot, ..
        } = &mut self
        {
            *slot = request_id;
        }
        self
    }

    /// Exhaustive ADR-0023 §8.4 classification of every `ServerMessage` variant.
    /// Adding a new `ServerMessage` variant without classifying it fails to compile.
    pub fn epoch_class(&self) -> ServerMessageEpochClass {
        match self {
            Self::LoginOk { .. } | Self::ZoneTransfer { .. } => ServerMessageEpochClass::SetsEpoch,

            Self::Spawn { .. }
            | Self::Despawn { .. }
            | Self::WorldSnapshot { .. }
            | Self::CombatEvent { .. }
            | Self::LootSpawn { .. }
            | Self::LootDespawn { .. }
            | Self::WorldObjectSync { .. }
            | Self::WorldObjectUpdate { .. }
            | Self::VendorCatalog { .. }
            | Self::NpcVoice { .. }
            | Self::TradeInvited { .. }
            | Self::TradeState { .. }
            | Self::TradeClosed { .. }
            | Self::AuctionPage { .. }
            | Self::AuctionUpdated { .. } => ServerMessageEpochClass::ZoneScoped,

            Self::EquipmentUpdate { .. }
            | Self::ChatBroadcast { .. }
            | Self::CraftRecipesSync { .. }
            | Self::Error { .. } => ServerMessageEpochClass::Mixed,

            Self::HelloAck { .. }
            | Self::HelloReject { .. }
            | Self::AuthOk { .. }
            | Self::AuthReject { .. }
            | Self::AuthLoggedOut
            | Self::CharacterListOk { .. }
            | Self::CharacterCreated { .. }
            | Self::CharacterDeleted { .. }
            | Self::CharacterActionReject { .. }
            | Self::ReturnedToCharacterSelect { .. }
            | Self::Pong { .. }
            | Self::WorldTimeSync { .. }
            | Self::AbilityCooldown { .. }
            | Self::ProgressionUpdate { .. }
            | Self::InventorySync { .. }
            | Self::QuestSync { .. }
            | Self::CraftResult { .. }
            | Self::WhisperReceived { .. }
            | Self::PartyInviteReceived { .. }
            | Self::PartySync { .. }
            | Self::FriendListSync { .. }
            | Self::GuildInviteReceived { .. }
            | Self::GuildSync { .. }
            | Self::EconomyResult { .. }
            | Self::MailPage { .. }
            | Self::MailDetail { .. }
            | Self::MailNotice { .. }
            | Self::MailBlockList { .. } => ServerMessageEpochClass::AccountLevel,
        }
    }

    /// Returns the `zone_epoch` carried by this message, if any.
    pub fn zone_epoch(&self) -> Option<u64> {
        match self {
            Self::Spawn { zone_epoch, .. }
            | Self::Despawn { zone_epoch, .. }
            | Self::WorldSnapshot { zone_epoch, .. }
            | Self::CombatEvent { zone_epoch, .. }
            | Self::LootSpawn { zone_epoch, .. }
            | Self::LootDespawn { zone_epoch, .. }
            | Self::WorldObjectSync { zone_epoch, .. }
            | Self::WorldObjectUpdate { zone_epoch, .. }
            | Self::VendorCatalog { zone_epoch, .. }
            | Self::NpcVoice { zone_epoch, .. }
            | Self::TradeInvited { zone_epoch, .. }
            | Self::TradeState { zone_epoch, .. }
            | Self::TradeClosed { zone_epoch, .. } => Some(*zone_epoch),

            Self::EquipmentUpdate { zone_epoch, .. }
            | Self::ChatBroadcast { zone_epoch, .. }
            | Self::CraftRecipesSync { zone_epoch, .. }
            | Self::Error { zone_epoch, .. } => *zone_epoch,

            Self::LoginOk { .. }
            | Self::ZoneTransfer { .. }
            | Self::HelloAck { .. }
            | Self::HelloReject { .. }
            | Self::AuthOk { .. }
            | Self::AuthReject { .. }
            | Self::AuthLoggedOut
            | Self::CharacterListOk { .. }
            | Self::CharacterCreated { .. }
            | Self::CharacterDeleted { .. }
            | Self::CharacterActionReject { .. }
            | Self::ReturnedToCharacterSelect { .. }
            | Self::Pong { .. }
            | Self::WorldTimeSync { .. }
            | Self::AbilityCooldown { .. }
            | Self::ProgressionUpdate { .. }
            | Self::InventorySync { .. }
            | Self::QuestSync { .. }
            | Self::CraftResult { .. }
            | Self::WhisperReceived { .. }
            | Self::PartyInviteReceived { .. }
            | Self::PartySync { .. }
            | Self::FriendListSync { .. }
            | Self::GuildInviteReceived { .. }
            | Self::GuildSync { .. }
            | Self::EconomyResult { .. }
            | Self::MailPage { .. }
            | Self::MailDetail { .. }
            | Self::MailNotice { .. }
            | Self::MailBlockList { .. } => None,
        }
    }

    /// Returns a copy of this message stamped with `recipient_epoch` for
    /// `recipient_entity_id` per ADR-0023 §8.4.
    pub fn stamped_for_recipient(&self, recipient_entity_id: u64, recipient_epoch: u64) -> Self {
        let mut msg = self.clone();
        match &mut msg {
            Self::Spawn { zone_epoch, .. }
            | Self::Despawn { zone_epoch, .. }
            | Self::WorldSnapshot { zone_epoch, .. }
            | Self::CombatEvent { zone_epoch, .. }
            | Self::LootSpawn { zone_epoch, .. }
            | Self::LootDespawn { zone_epoch, .. }
            | Self::WorldObjectSync { zone_epoch, .. }
            | Self::WorldObjectUpdate { zone_epoch, .. }
            | Self::VendorCatalog { zone_epoch, .. }
            | Self::NpcVoice { zone_epoch, .. }
            | Self::TradeInvited { zone_epoch, .. }
            | Self::TradeState { zone_epoch, .. }
            | Self::TradeClosed { zone_epoch, .. } => {
                *zone_epoch = recipient_epoch;
            }
            Self::EquipmentUpdate {
                zone_epoch,
                entity_id,
                ..
            } => {
                *zone_epoch = if *entity_id == recipient_entity_id {
                    None
                } else {
                    Some(recipient_epoch)
                };
            }
            Self::ChatBroadcast {
                zone_epoch,
                channel,
                ..
            } => {
                *zone_epoch = if is_zone_scoped_chat_channel(channel) {
                    Some(recipient_epoch)
                } else {
                    None
                };
            }
            Self::CraftRecipesSync { zone_epoch, .. } | Self::Error { zone_epoch, .. } => {
                if zone_epoch.is_some() {
                    *zone_epoch = Some(recipient_epoch);
                }
            }
            Self::LoginOk { .. }
            | Self::ZoneTransfer { .. }
            | Self::HelloAck { .. }
            | Self::HelloReject { .. }
            | Self::AuthOk { .. }
            | Self::AuthReject { .. }
            | Self::AuthLoggedOut
            | Self::CharacterListOk { .. }
            | Self::CharacterCreated { .. }
            | Self::CharacterDeleted { .. }
            | Self::CharacterActionReject { .. }
            | Self::ReturnedToCharacterSelect { .. }
            | Self::Pong { .. }
            | Self::WorldTimeSync { .. }
            | Self::AbilityCooldown { .. }
            | Self::ProgressionUpdate { .. }
            | Self::InventorySync { .. }
            | Self::QuestSync { .. }
            | Self::CraftResult { .. }
            | Self::WhisperReceived { .. }
            | Self::PartyInviteReceived { .. }
            | Self::PartySync { .. }
            | Self::FriendListSync { .. }
            | Self::GuildInviteReceived { .. }
            | Self::GuildSync { .. }
            | Self::EconomyResult { .. }
            | Self::MailPage { .. }
            | Self::MailDetail { .. }
            | Self::MailNotice { .. }
            | Self::MailBlockList { .. } => {}
        }
        msg
    }
}

/// Framing errors when encoding or decoding `[u32 BE length][payload]`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum FrameError {
    /// Length prefix was `0` or exceeded `MAX_FRAME_LEN`.
    InvalidLength(usize),
    /// Payload was not valid UTF-8 or malformed JSON (should close connection).
    MalformedJson(String),
    /// Valid JSON object, but unknown `"type"` or invalid/missing fields.
    InvalidMessage(String),
}

impl std::fmt::Display for FrameError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::InvalidLength(len) => write!(f, "invalid frame length: {len}"),
            Self::MalformedJson(msg) => write!(f, "malformed json: {msg}"),
            Self::InvalidMessage(msg) => write!(f, "invalid message: {msg}"),
        }
    }
}

impl std::error::Error for FrameError {}

/// Validates a frame payload length before allocating a buffer.
pub fn validate_frame_length(len: u32) -> Result<usize, FrameError> {
    let len_usize = len as usize;
    if !(MIN_FRAME_LEN..=MAX_FRAME_LEN).contains(&len_usize) {
        return Err(FrameError::InvalidLength(len_usize));
    }
    Ok(len_usize)
}

/// Encodes any serializable message into `[u32 BE length][UTF-8 JSON payload]`.
pub fn encode_frame<T: Serialize>(msg: &T) -> Result<Vec<u8>, FrameError> {
    let payload = serde_json::to_vec(msg).map_err(|e| FrameError::MalformedJson(e.to_string()))?;
    if !(MIN_FRAME_LEN..=MAX_FRAME_LEN).contains(&payload.len()) {
        return Err(FrameError::InvalidLength(payload.len()));
    }
    let mut frame = Vec::with_capacity(4 + payload.len());
    frame.extend_from_slice(&(payload.len() as u32).to_be_bytes());
    frame.extend_from_slice(&payload);
    Ok(frame)
}

/// Checks whether a client message is a gameplay command requiring a zone epoch.
pub fn is_client_gameplay_command(msg: &ClientMessage) -> bool {
    match msg {
        ClientMessage::MoveInput { .. }
        | ClientMessage::TargetSelect { .. }
        | ClientMessage::AbilityUse { .. }
        | ClientMessage::LootPickup { .. }
        | ClientMessage::ItemEquip { .. }
        | ClientMessage::ItemUnequip { .. }
        | ClientMessage::ItemUse { .. }
        | ClientMessage::ItemDrop { .. }
        | ClientMessage::QuestAccept { .. }
        | ClientMessage::QuestAbandon { .. }
        | ClientMessage::QuestTurnIn { .. }
        | ClientMessage::VendorCatalogRequest { .. }
        | ClientMessage::VendorBuy { .. }
        | ClientMessage::VendorSell { .. }
        | ClientMessage::PortalUse { .. }
        | ClientMessage::WorldObjectInteract { .. }
        | ClientMessage::EmoteSit
        | ClientMessage::CraftRequest { .. }
        | ClientMessage::TradeRequest { .. }
        | ClientMessage::TradeRespond { .. }
        | ClientMessage::TradeSetOffer { .. }
        | ClientMessage::TradeConfirm { .. }
        | ClientMessage::TradeCancel { .. }
        | ClientMessage::MailList { .. }
        | ClientMessage::MailRead { .. }
        | ClientMessage::MailSend { .. }
        | ClientMessage::MailClaim { .. }
        | ClientMessage::MailReturn { .. }
        | ClientMessage::MailDelete { .. }
        | ClientMessage::AuctionSearch { .. }
        | ClientMessage::AuctionCreate { .. }
        | ClientMessage::AuctionBid { .. }
        | ClientMessage::AuctionBuyout { .. }
        | ClientMessage::AuctionCancel { .. } => true,
        ClientMessage::ChatSend { channel, .. } => {
            matches!(channel.as_str(), "say" | "yell" | "zone")
        }
        _ => false,
    }
}

/// Encodes a client message for test clients, adding the epoch to gameplay commands.
#[doc(hidden)]
pub fn encode_client_frame_with_epoch(
    msg: &ClientMessage,
    zone_epoch: u64,
) -> Result<Vec<u8>, FrameError> {
    if !is_client_gameplay_command(msg) {
        return encode_frame(msg);
    }
    let mut value =
        serde_json::to_value(msg).map_err(|e| FrameError::MalformedJson(e.to_string()))?;
    if let Some(obj) = value.as_object_mut() {
        obj.insert("zone_epoch".into(), zone_epoch.into());
    }
    encode_frame(&value)
}

/// Tracks the epoch set by `LoginOk` or `ZoneTransfer`.
pub fn update_client_zone_epoch(msg: &ServerMessage, zone_epoch: &mut u64) {
    match msg {
        ServerMessage::LoginOk { transfer_epoch, .. }
        | ServerMessage::ZoneTransfer { transfer_epoch, .. } => *zone_epoch = *transfer_epoch,
        _ => {}
    }
}

/// If a raw client payload is a `VendorBuy` or `VendorSell` with a string
/// `request_id`, returns that id so an `Error` answering it can echo it.
pub fn vendor_request_id_from_payload(payload: &[u8]) -> Option<String> {
    let value: serde_json::Value = serde_json::from_slice(payload).ok()?;
    let kind = value.get("type")?.as_str()?;
    if !matches!(
        kind,
        "VendorBuy"
            | "VendorSell"
            | "TradeConfirm"
            | "MailSend"
            | "MailClaim"
            | "MailReturn"
            | "MailDelete"
            | "MailBlock"
            | "MailUnblock"
            | "AuctionCreate"
            | "AuctionBid"
            | "AuctionBuyout"
            | "AuctionCancel"
    ) {
        return None;
    }
    value.get("request_id")?.as_str().map(str::to_string)
}

/// `request_id` carried by a decoded vendor buy or sell.
pub fn client_vendor_request_id(msg: &ClientMessage) -> Option<String> {
    match msg {
        ClientMessage::VendorBuy { request_id, .. }
        | ClientMessage::VendorSell { request_id, .. }
        | ClientMessage::TradeConfirm { request_id, .. }
        | ClientMessage::MailSend { request_id, .. }
        | ClientMessage::MailClaim { request_id, .. }
        | ClientMessage::MailReturn { request_id, .. }
        | ClientMessage::MailDelete { request_id, .. }
        | ClientMessage::AuctionCreate { request_id, .. }
        | ClientMessage::AuctionBid { request_id, .. }
        | ClientMessage::AuctionBuyout { request_id, .. }
        | ClientMessage::AuctionCancel { request_id, .. } => Some(request_id.clone()),
        ClientMessage::MailBlock { request_id, .. }
        | ClientMessage::MailUnblock { request_id, .. } => request_id.clone(),
        _ => None,
    }
}

pub fn inventory_request_id(msg: &ClientMessage) -> Option<String> {
    match msg {
        ClientMessage::LootPickup { request_id, .. }
        | ClientMessage::ItemEquip { request_id, .. }
        | ClientMessage::ItemUnequip { request_id, .. }
        | ClientMessage::ItemUse { request_id, .. }
        | ClientMessage::ItemDrop { request_id, .. }
        | ClientMessage::WorldObjectInteract { request_id, .. }
        | ClientMessage::CraftRequest { request_id, .. }
        | ClientMessage::QuestTurnIn { request_id, .. } => request_id.clone(),
        _ => None,
    }
}

/// Extracts the top-level `zone_epoch` field from a raw client JSON payload.
///
/// Used by the gateway to reject stale-epoch gameplay commands after a zone transfer
/// without adding the field to every `ClientMessage` variant (ADR-0023 §8.3).
pub fn extract_client_zone_epoch(payload: &[u8]) -> Option<u64> {
    if !payload
        .windows(b"zone_epoch".len())
        .any(|w| w == b"zone_epoch")
    {
        return None;
    }
    #[derive(Deserialize)]
    struct EpochPeek {
        #[serde(default)]
        zone_epoch: Option<u64>,
    }
    serde_json::from_slice::<EpochPeek>(payload)
        .ok()
        .and_then(|p| p.zone_epoch)
}

/// Whether a client payload contains a top-level `zone_epoch` field.
pub fn client_has_zone_epoch(payload: &[u8]) -> bool {
    if !payload
        .windows(b"zone_epoch".len())
        .any(|w| w == b"zone_epoch")
    {
        return false;
    }
    serde_json::from_slice::<serde_json::Value>(payload)
        .ok()
        .and_then(|v| v.as_object().map(|o| o.contains_key("zone_epoch")))
        .unwrap_or(false)
}

/// Decodes a raw frame payload into a `ClientMessage`, distinguishing malformed
/// UTF-8/JSON (fatal, closes connection) from valid JSON with unknown/invalid
/// message fields (non-fatal `bad_message` in `Handshaked`/`InWorld` states).
pub fn decode_client_payload(payload: &[u8]) -> Result<ClientMessage, FrameError> {
    let text = std::str::from_utf8(payload)
        .map_err(|e| FrameError::MalformedJson(format!("invalid UTF-8: {e}")))?;
    let value: serde_json::Value =
        serde_json::from_str(text).map_err(|e| FrameError::MalformedJson(e.to_string()))?;
    let Some(obj) = value.as_object() else {
        return Err(FrameError::MalformedJson(
            "expected JSON object".to_string(),
        ));
    };
    if obj.get("type").and_then(|v| v.as_str()) == Some("MailSend")
        && obj.keys().any(|k| {
            let lower = k.to_ascii_lowercase();
            lower == "cod" || lower.starts_with("cod_") || lower.ends_with("_cod")
        })
    {
        return Err(FrameError::InvalidMessage(
            "COD mail is not supported in M20".to_string(),
        ));
    }
    serde_json::from_value::<ClientMessage>(value)
        .map_err(|e| FrameError::InvalidMessage(e.to_string()))
}

/// Decodes a raw frame payload into a `ServerMessage` (used by tests & headless clients).
pub fn decode_server_payload(payload: &[u8]) -> Result<ServerMessage, FrameError> {
    let text = std::str::from_utf8(payload)
        .map_err(|e| FrameError::MalformedJson(format!("invalid UTF-8: {e}")))?;
    serde_json::from_str(text).map_err(|e| FrameError::InvalidMessage(e.to_string()))
}

/// Validates a display name against `^[A-Za-z0-9_-]{3,20}$`.
pub fn validate_display_name(name: &str) -> bool {
    let len = name.len();
    if !(MIN_NAME_LEN..=MAX_NAME_LEN).contains(&len) {
        return false;
    }
    name.bytes()
        .all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-')
}

/// Validates `Hello.client_version` (non-empty, max 32 chars, no control chars).
pub fn validate_client_version(version: &str) -> bool {
    let count = version.chars().count();
    (1..=MAX_CLIENT_VERSION_LEN).contains(&count) && !version.chars().any(|c| c.is_ascii_control())
}

/// Normalizes an angle in radians to `[-π, π]`.
pub fn normalize_yaw(yaw: f32) -> f32 {
    if !yaw.is_finite() {
        return 0.0;
    }
    let two_pi = 2.0 * PI;
    let mut wrapped = (yaw + PI).rem_euclid(two_pi) - PI;
    if wrapped == -PI {
        wrapped = PI;
    }
    wrapped
}

/// Validates `MoveInput` fields per v0.2 spec.
pub fn validate_move_input(input: MoveInputData) -> Result<MoveInputData, &'static str> {
    if !(-1..=1).contains(&input.forward) {
        return Err("forward must be -1, 0, or 1");
    }
    if !(-1..=1).contains(&input.strafe) {
        return Err("strafe must be -1, 0, or 1");
    }
    if !(-1..=1).contains(&input.turn) {
        return Err("turn must be -1, 0, or 1");
    }
    if !input.yaw.is_finite() {
        return Err("yaw must be finite");
    }
    Ok(MoveInputData {
        yaw: normalize_yaw(input.yaw),
        ..input
    })
}

/// Chat validation error distinguishing `bad_message` vs `chat_too_long`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ChatValidationError {
    BadChannel,
    EmptyOrControlChars,
    TooLong,
}

impl ChatValidationError {
    pub fn error_code(self) -> ErrorCode {
        match self {
            Self::BadChannel | Self::EmptyOrControlChars => ErrorCode::BadMessage,
            Self::TooLong => ErrorCode::ChatTooLong,
        }
    }

    pub fn message(self) -> &'static str {
        match self {
            Self::BadChannel => {
                "unsupported chat channel (only 'zone', 'party', or 'guild' is allowed)"
            }
            Self::EmptyOrControlChars => "chat text must be non-empty without control characters",
            Self::TooLong => "chat text exceeds 256 characters",
        }
    }
}

/// Validates and trims chat or whisper message text (non-empty, <=256 chars, no control chars).
pub fn validate_chat_text(text: &str) -> Result<String, ChatValidationError> {
    let trimmed = text.trim();
    if trimmed.is_empty() {
        return Err(ChatValidationError::EmptyOrControlChars);
    }
    if trimmed
        .bytes()
        .any(|b| (0x00..=0x1F).contains(&b) || b == 0x7F)
    {
        return Err(ChatValidationError::EmptyOrControlChars);
    }
    if trimmed.chars().count() > MAX_CHAT_CHARS {
        return Err(ChatValidationError::TooLong);
    }
    Ok(trimmed.to_string())
}

/// Validates and trims `ChatSend` per v0.9 spec (`zone`, `party`, or `guild`).
pub fn validate_chat(channel: &str, text: &str) -> Result<String, ChatValidationError> {
    if channel != "zone" && channel != "party" && channel != "guild" {
        return Err(ChatValidationError::BadChannel);
    }
    validate_chat_text(text)
}

/// Validates and trims a guild name per ADR-0019 (3–24 ASCII letters, numbers, and single spaces).
pub fn validate_guild_name(raw: &str) -> Option<String> {
    let trimmed = raw.trim();
    let len = trimmed.len();
    if !(MIN_GUILD_NAME_LEN..=MAX_GUILD_NAME_LEN).contains(&len) {
        return None;
    }
    if !trimmed
        .bytes()
        .all(|b| b.is_ascii_alphanumeric() || b == b' ')
    {
        return None;
    }
    if trimmed.contains("  ") {
        return None;
    }
    Some(trimmed.to_string())
}

/// Validates and trims a guild MOTD (<=200 chars, no ASCII control chars).
pub fn validate_guild_motd(raw: &str) -> Option<String> {
    let trimmed = raw.trim();
    if trimmed.chars().count() > MAX_GUILD_MOTD_LEN {
        return None;
    }
    if trimmed
        .bytes()
        .any(|b| (0x00..=0x1F).contains(&b) || b == 0x7F)
    {
        return None;
    }
    Some(trimmed.to_string())
}

/// Validates and normalizes an account email per v0.3 rules.
///
/// Returns `Some((trimmed_email, email_lower))` on success.
pub fn normalize_and_validate_email(raw: &str) -> Option<(String, String)> {
    let trimmed = raw.trim();
    let len = trimmed.chars().count();
    if !(MIN_EMAIL_LEN..=MAX_EMAIL_LEN).contains(&len) {
        return None;
    }
    if trimmed
        .chars()
        .any(|c| c.is_whitespace() || c.is_ascii_control())
    {
        return None;
    }
    let mut parts = trimmed.split('@');
    let local = parts.next()?;
    let domain = parts.next()?;
    if parts.next().is_some() || local.is_empty() || domain.is_empty() {
        return None;
    }
    if !domain.contains('.') {
        return None;
    }
    if domain.split('.').any(|label| label.is_empty()) {
        return None;
    }
    Some((trimmed.to_string(), trimmed.to_ascii_lowercase()))
}

/// Validates an account password per v0.3 rules (`8..=128` Unicode chars, never trimmed).
pub fn validate_password(raw: &str) -> bool {
    let len = raw.chars().count();
    (MIN_PASSWORD_LEN..=MAX_PASSWORD_LEN).contains(&len)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn encode_decode_roundtrip() {
        let msg = ClientMessage::Hello {
            protocol_version: PROTOCOL_VERSION,
            client_version: "0.2.0".to_string(),
        };
        let frame = encode_frame(&msg).expect("encode");
        let len = u32::from_be_bytes([frame[0], frame[1], frame[2], frame[3]]) as usize;
        assert_eq!(len, frame.len() - 4);
        let decoded = decode_client_payload(&frame[4..]).expect("decode");
        assert_eq!(decoded, msg);
    }

    #[test]
    fn combat_messages_roundtrip() {
        let ts = ClientMessage::TargetSelect {
            target_id: Some(1_000_001),
        };
        let frame = encode_frame(&ts).unwrap();
        assert_eq!(decode_client_payload(&frame[4..]).unwrap(), ts);

        let au = ClientMessage::AbilityUse {
            ability_id: ABILITY_HEROIC_STRIKE.to_string(),
            target_id: None,
        };
        let frame = encode_frame(&au).unwrap();
        assert_eq!(decode_client_payload(&frame[4..]).unwrap(), au);

        let ev = ServerMessage::CombatEvent {
            zone_epoch: 0,
            server_tick: 100,
            source_id: 1,
            target_id: 1_000_001,
            ability_id: ABILITY_HEROIC_STRIKE.to_string(),
            kind: CombatEventKind::Damage,
            amount: 15,
            target_hp: 45,
            target_max_hp: 60,
        };
        let frame = encode_frame(&ev).unwrap();
        assert_eq!(decode_server_payload(&frame[4..]).unwrap(), ev);
    }

    #[test]
    fn progression_formulas() {
        assert_eq!(xp_to_next(1), 100);
        assert_eq!(xp_to_next(2), 200);
        assert_eq!(max_hp_for_level(1), 100);
        assert_eq!(max_hp_for_level(2), 120);
        assert_eq!(max_hp_for_level(3), 140);
    }

    #[test]
    fn frame_length_bounds() {
        assert!(validate_frame_length(0).is_err());
        assert_eq!(validate_frame_length(1), Ok(1));
        assert_eq!(validate_frame_length(65_536), Ok(65_536));
        assert!(validate_frame_length(65_537).is_err());
    }

    #[test]
    fn display_name_rules() {
        assert!(validate_display_name("Brent"));
        assert!(validate_display_name("a_b-3"));
        assert!(validate_display_name("12345678901234567890"));
        assert!(!validate_display_name("ab"));
        assert!(!validate_display_name("123456789012345678901"));
        assert!(!validate_display_name("Brent B"));
        assert!(!validate_display_name("Brent!"));
        assert!(!validate_display_name("Brent\n"));
    }

    #[test]
    fn chat_validation_rules() {
        assert_eq!(validate_chat("zone", "  hello  "), Ok("hello".to_string()));
        assert_eq!(
            validate_chat("whisper", "hi"),
            Err(ChatValidationError::BadChannel)
        );
        assert_eq!(
            validate_chat("zone", "   "),
            Err(ChatValidationError::EmptyOrControlChars)
        );
        assert_eq!(
            validate_chat("zone", "hi\nthere"),
            Err(ChatValidationError::EmptyOrControlChars)
        );
        let ok_256 = "a".repeat(256);
        assert_eq!(validate_chat("zone", &ok_256), Ok(ok_256));
        let too_long = "a".repeat(257);
        assert_eq!(
            validate_chat("zone", &too_long),
            Err(ChatValidationError::TooLong)
        );
    }

    #[test]
    fn yaw_normalization() {
        assert!((normalize_yaw(0.0) - 0.0).abs() < 1e-6);
        assert!((normalize_yaw(3.0 * PI) - PI).abs() < 1e-5);
        assert!((normalize_yaw(-3.0 * PI).abs() - PI).abs() < 1e-5);
        assert!((normalize_yaw(2.0 * PI) - 0.0).abs() < 1e-5);
    }

    #[test]
    fn move_input_validation() {
        let valid = MoveInputData {
            seq: 1,
            forward: 1,
            strafe: -1,
            turn: 0,
            yaw: 0.5,
            run: true,
        };
        assert!(validate_move_input(valid).is_ok());
        assert!(validate_move_input(MoveInputData {
            forward: 2,
            ..valid
        })
        .is_err());
        assert!(validate_move_input(MoveInputData {
            strafe: -2,
            ..valid
        })
        .is_err());
        assert!(validate_move_input(MoveInputData {
            yaw: f32::NAN,
            ..valid
        })
        .is_err());
        assert!(validate_move_input(MoveInputData {
            yaw: f32::INFINITY,
            ..valid
        })
        .is_err());
    }

    #[test]
    fn email_password_and_appearance_validation() {
        assert_eq!(
            normalize_and_validate_email("  Brent@Example.COM "),
            Some(("Brent@Example.COM".into(), "brent@example.com".into()))
        );
        assert_eq!(normalize_and_validate_email("no-at.com"), None);
        assert_eq!(normalize_and_validate_email("a@b"), None);
        assert_eq!(normalize_and_validate_email("a@.com"), None);
        assert_eq!(normalize_and_validate_email("a b@example.com"), None);
        assert_eq!(normalize_and_validate_email("a@b@c.com"), None);

        assert!(!validate_password("short77"));
        assert!(validate_password("12345678"));
        assert!(validate_password("   8ch  ")); // never trimmed
        assert!(!validate_password(&"x".repeat(129)));

        assert!(CharacterAppearance {
            primary_color: 0,
            accent_color: 5
        }
        .is_valid());
        assert!(!CharacterAppearance {
            primary_color: 6,
            accent_color: 0
        }
        .is_valid());
        assert!(!CharacterAppearance {
            primary_color: 0,
            accent_color: 6
        }
        .is_valid());
    }

    #[test]
    fn v05_loot_and_inventory_round_trip() {
        let sync = ServerMessage::InventorySync {
            gold: 12,
            bag_capacity: BAG_CAPACITY as u8,
            bag: vec![
                BagSlotEntry {
                    slot: 0,
                    item_id: "wolf_pelt".to_string(),
                    quantity: 2,
                },
                BagSlotEntry {
                    slot: 1,
                    item_id: "minor_healing_potion".to_string(),
                    quantity: 1,
                },
            ],
            equipment: EquipmentLoadout {
                weapon: Some("iron_broadsword".to_string()),
                head: None,
                chest: Some("wolfhide_jerkin".to_string()),
                trinket: None,
            },
            stats: CharacterStats {
                max_hp: 160,
                bonus_hp: 30,
                bonus_power: 4,
                bonus_armor: 2,
            },
        };
        let encoded = encode_frame(&sync).unwrap();
        let decoded = decode_server_payload(&encoded[4..]).unwrap();
        assert_eq!(decoded, sync);

        let loot = ServerMessage::LootSpawn {
            zone_epoch: 0,
            loot_id: LOOT_ID_BASE + 1,
            owner_entity_id: 42,
            position: Vec3::new(19.5, 1.2, -19.8),
            gold: 5,
            items: vec![LootItem {
                item_id: "wolf_pelt".to_string(),
                quantity: 1,
            }],
        };
        let encoded = encode_frame(&loot).unwrap();
        let decoded = decode_server_payload(&encoded[4..]).unwrap();
        assert_eq!(decoded, loot);

        let pickup = ClientMessage::LootPickup {
            loot_id: LOOT_ID_BASE + 1,
            request_id: None,
        };
        let encoded = encode_frame(&pickup).unwrap();
        let decoded = decode_client_payload(&encoded[4..]).unwrap();
        assert_eq!(decoded, pickup);
    }

    #[test]
    fn roundtrip_v06_quest_and_vendor_messages() {
        let qsync = ServerMessage::QuestSync {
            quests: vec![QuestEntry {
                quest_id: "training_grounds".to_string(),
                title: "Training Grounds".to_string(),
                description: "Hit the dummy.".to_string(),
                giver_archetype: ARCHETYPE_QUEST_GIVER.to_string(),
                status: QuestStatus::InProgress,
                objective_text: "Hit Training Dummy".to_string(),
                progress: 1,
                required: 3,
                reward_xp: 40,
                reward_gold: 10,
                reward_items: vec![LootItem {
                    item_id: "minor_healing_potion".to_string(),
                    quantity: 2,
                }],
            }],
        };
        let encoded = encode_frame(&qsync).unwrap();
        assert_eq!(decode_server_payload(&encoded[4..]).unwrap(), qsync);

        let catalog = ServerMessage::VendorCatalog {
            zone_epoch: 0,
            npc_entity_id: 1_000_007,
            npc_name: "Merchant Mara".to_string(),
            items: vec![VendorCatalogItem {
                item_id: "minor_healing_potion".to_string(),
                buy_price: 8,
                sell_price: 3,
                stock_remaining: None,
                restock_seconds: None,
            }],
        };
        let encoded = encode_frame(&catalog).unwrap();
        assert_eq!(decode_server_payload(&encoded[4..]).unwrap(), catalog);

        for cmsg in [
            ClientMessage::QuestAccept {
                npc_entity_id: 1_000_006,
                quest_id: "training_grounds".to_string(),
            },
            ClientMessage::QuestAbandon {
                quest_id: "training_grounds".to_string(),
            },
            ClientMessage::QuestTurnIn {
                npc_entity_id: 1_000_006,
                quest_id: "training_grounds".to_string(),
                request_id: None,
            },
            ClientMessage::VendorCatalogRequest {
                npc_entity_id: 1_000_007,
            },
            ClientMessage::VendorBuy {
                npc_entity_id: 1_000_007,
                item_id: "minor_healing_potion".to_string(),
                quantity: 2,
                request_id: "req-1".to_string(),
            },
            ClientMessage::VendorSell {
                npc_entity_id: 1_000_007,
                bag_slot: 0,
                quantity: 2,
                request_id: "req-1".to_string(),
            },
        ] {
            let encoded = encode_frame(&cmsg).unwrap();
            assert_eq!(decode_client_payload(&encoded[4..]).unwrap(), cmsg);
        }
    }

    #[test]
    fn roundtrip_v061_spawn_equipment_and_equipment_update() {
        let loadout = EquipmentLoadout {
            weapon: Some("runed_frost_staff".to_string()),
            head: None,
            chest: Some("wolfhide_jerkin".to_string()),
            trinket: None,
        };
        let player_spawn = ServerMessage::Spawn {
            zone_epoch: 0,
            entity_id: 43,
            kind: EntityKind::Player,
            archetype: ARCHETYPE_PLAYER.to_string(),
            name: "Arthas".to_string(),
            class_id: Some(CharacterClass::Mage),
            appearance: Some(CharacterAppearance::default()),
            position: Vec3::ZERO,
            yaw: 0.0,
            hp: 85,
            max_hp: 85,
            resource_type: Some(ResourceType::Mana),
            resource: Some(100),
            max_resource: Some(100),
            level: 1,
            state: EntityState::Alive,
            equipment: Some(loadout.clone()),
        };
        let json = serde_json::to_string(&player_spawn).unwrap();
        assert!(json.contains(r#""equipment""#));
        let decoded: ServerMessage = serde_json::from_str(&json).unwrap();
        assert_eq!(decoded, player_spawn);

        let npc_spawn = ServerMessage::Spawn {
            zone_epoch: 0,
            entity_id: 1_000_006,
            kind: EntityKind::Npc,
            archetype: ARCHETYPE_QUEST_GIVER.to_string(),
            name: "Captain Aldric".to_string(),
            class_id: None,
            appearance: None,
            position: Vec3::ZERO,
            yaw: 0.0,
            hp: 100,
            max_hp: 100,
            resource_type: None,
            resource: None,
            max_resource: None,
            level: 1,
            state: EntityState::Alive,
            equipment: None,
        };
        let npc_json = serde_json::to_string(&npc_spawn).unwrap();
        assert!(
            !npc_json.contains(r#""equipment""#),
            "NPC Spawn must omit equipment field: {npc_json}"
        );
        let decoded_npc: ServerMessage = serde_json::from_str(&npc_json).unwrap();
        assert_eq!(decoded_npc, npc_spawn);

        let update = ServerMessage::EquipmentUpdate {
            zone_epoch: None,
            entity_id: 43,
            equipment: loadout,
            server_tick: 1042,
        };
        let update_json = serde_json::to_string(&update).unwrap();
        assert!(update_json.contains(r#""type":"EquipmentUpdate""#));
        assert!(update_json.contains(r#""server_tick":1042"#));
        let decoded_update: ServerMessage = serde_json::from_str(&update_json).unwrap();
        assert_eq!(decoded_update, update);
    }

    #[test]
    fn v07_portal_zone_transfer_and_world_time_sync_roundtrip() {
        let portal = ClientMessage::PortalUse {
            portal_id: PORTAL_Z1_TO_Z2.to_string(),
        };
        let frame = encode_frame(&portal).unwrap();
        let decoded = decode_client_payload(&frame[4..]).unwrap();
        assert_eq!(decoded, portal);

        let transfer = ServerMessage::ZoneTransfer {
            from_zone_id: STARTER_ZONE_ID,
            to_zone_id: ZONE_2_ID,
            zone_name: ZONE_2_NAME.to_string(),
            position: Vec3::new(-9.0, 0.0, 9.0),
            yaw: 0.0,
            world_time_hours: 18.5,
            day_length_seconds: 1200.0,
            transfer_reason: "portal".to_string(),
            link_id: None,
            transfer_epoch: 1,
            last_processed_seq: 0,
        };
        let frame = encode_frame(&transfer).unwrap();
        let decoded = decode_server_payload(&frame[4..]).unwrap();
        assert_eq!(decoded, transfer);

        let time_sync = ServerMessage::WorldTimeSync {
            time_of_day_hours: 18.5,
            day_length_seconds: 1200.0,
            server_tick: 4200,
        };
        let frame = encode_frame(&time_sync).unwrap();
        let decoded = decode_server_payload(&frame[4..]).unwrap();
        assert_eq!(decoded, time_sync);
    }

    #[test]
    fn protocol_v9_social_and_crafting_round_trip_and_validators() {
        assert_eq!(PROTOCOL_VERSION, 12);
        assert_eq!(
            validate_chat("guild", "  For the Vale!  ").unwrap(),
            "For the Vale!"
        );
        assert_eq!(
            validate_guild_name("  Silver Wardens  ").as_deref(),
            Some("Silver Wardens")
        );
        assert!(validate_guild_name("ab").is_none());
        assert!(validate_guild_name("Bad!Guild").is_none());
        assert!(validate_guild_name("Two  Spaces").is_none());
        assert_eq!(
            validate_guild_motd("  Raid at 8pm CT  ").as_deref(),
            Some("Raid at 8pm CT")
        );
        assert!(validate_guild_motd("bad\nline").is_none());

        let cm = ClientMessage::CraftRequest {
            station_object_id: WORLD_OBJECT_ID_BASE + 8,
            recipe_id: "craft_minor_healing_potion".to_string(),
            request_id: None,
        };
        let frame = encode_frame(&cm).unwrap();
        assert_eq!(decode_client_payload(&frame[4..]).unwrap(), cm);

        let sm = ServerMessage::GuildSync {
            guild: Some(GuildInfo {
                id: 7,
                name: "Silver Wardens".to_string(),
                motd: "Welcome!".to_string(),
                members: vec![GuildMemberInfo {
                    character_id: 1,
                    name: "Alden".to_string(),
                    class_id: CharacterClass::Warrior,
                    level: 3,
                    rank: GuildRank::Leader,
                    online: true,
                    zone_id: STARTER_ZONE_ID,
                }],
            }),
        };
        let sframe = encode_frame(&sm).unwrap();
        assert_eq!(decode_server_payload(&sframe[4..]).unwrap(), sm);
    }

    #[test]
    fn protocol_v10_npc_voice_wire_format() {
        assert_eq!(PROTOCOL_VERSION, 12);
        let voice = r#"{"type":"NpcVoice","zone_epoch":0,"npc_entity_id":1000100,"utterance_id":42,"codec":"opus","sample_rate":24000,"chunk_index":0,"final":true,"audio_b64":"AwCqu8w="}"#;
        let m: ServerMessage = serde_json::from_str(voice).unwrap();
        assert!(matches!(
            &m,
            ServerMessage::NpcVoice {
                utterance_id: 42,
                is_final: true,
                ..
            }
        ));
        assert_eq!(serde_json::to_string(&m).unwrap(), voice);

        let chat = r#"{"type":"ChatBroadcast","channel":"zone","from_entity_id":42,"from_name":"A","text":"hi","server_tick":7}"#;
        let m: ServerMessage = serde_json::from_str(chat).unwrap();
        assert!(matches!(
            &m,
            ServerMessage::ChatBroadcast {
                utterance_id: None,
                ..
            }
        ));
        assert_eq!(serde_json::to_string(&m).unwrap(), chat);
        let npc = chat
            .replace(r#""zone""#, r#""npc""#)
            .replace('}', r#","utterance_id":42}"#);
        let m: ServerMessage = serde_json::from_str(&npc).unwrap();
        assert!(matches!(
            &m,
            ServerMessage::ChatBroadcast {
                utterance_id: Some(42),
                ..
            }
        ));
        assert_eq!(serde_json::to_string(&m).unwrap(), npc);
    }
}
