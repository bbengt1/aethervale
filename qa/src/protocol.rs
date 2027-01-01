//! Wire protocol v0.5 types, constants, and framing helpers matching `protocol/messages.md`.

use serde::{Deserialize, Serialize};

pub const PROTOCOL_VERSION: u32 = 12;
pub const SERVER_TICK_RATE: u32 = 20;
pub const TICK_DT: f32 = 0.05;

pub const MIN_FRAME_LEN: usize = 1;
pub const MAX_FRAME_LEN: usize = 65_536;

pub const RUN_SPEED: f32 = 7.0;
pub const WALK_SPEED: f32 = 2.5;
pub const BACKPEDAL_SPEED: f32 = 4.5;

pub const ZONE_MIN_X: f32 = -100.0;
pub const ZONE_MAX_X: f32 = 100.0;
pub const ZONE_MIN_Z: f32 = -100.0;
pub const ZONE_MAX_Z: f32 = 100.0;
pub const SPAWN_MAX_RADIUS: f32 = 2.0;

pub const CHAT_MAX_CHARS: usize = 256;
pub const CHAT_RATE_LIMIT_COUNT: usize = 5;

// Combat, class, progression, and starter NPC constants (v0.4)
pub const NPC_ENTITY_ID_START: u64 = 1_000_000;
pub const PLAYER_START_LEVEL: u32 = 1;
pub const PLAYER_START_XP: u32 = 0;

pub const GCD_MS: u32 = 1000;
pub const MAX_RESOURCE: u32 = 100;

pub const HEROIC_STRIKE_COOLDOWN_MS: u32 = 1500;
pub const WHIRLWIND_COOLDOWN_MS: u32 = 5000;
pub const SHIELD_WALL_COOLDOWN_MS: u32 = 15000;
pub const SECOND_WIND_COOLDOWN_MS: u32 = 12000;

pub const FIREBALL_COOLDOWN_MS: u32 = 2000;
pub const FROST_NOVA_COOLDOWN_MS: u32 = 10000;
pub const HOLY_BURN_COOLDOWN_MS: u32 = 6000;
pub const FLASH_HEAL_COOLDOWN_MS: u32 = 3000;
pub const BLESSING_OF_LIGHT_COOLDOWN_MS: u32 = 10000;

pub const STARTER_NPC_COUNT: usize = 9;
pub const TIMBER_WOLF_XP: u32 = 35;

// Account, character, and appearance constants (v0.3+)
pub const MAX_CHARACTERS_PER_ACCOUNT: usize = 5;

// Loot, inventory, and equipment constants (v0.5)
pub const BAG_CAPACITY: u8 = 16;
pub const LOOT_ID_START: u64 = 2_000_000;
#[allow(dead_code)]
pub const LOOT_PICKUP_RANGE: f32 = 5.0;
#[allow(dead_code)]
pub const CONSUMABLE_COOLDOWN_MS: u32 = 5_000;

// World expansion & day/night constants (v0.7, ADR-0015)
pub const STARTER_ZONE_ID: u32 = 1;
pub const ZONE_2_ID: u32 = 2;
pub const ZONE_2_NAME: &str = "Ashenwood Hollow";
pub const ZONE_2_NPC_COUNT: usize = 9;
pub const PORTAL_Z1_TO_Z2: &str = "portal_z1_to_z2";
pub const PORTAL_Z2_TO_Z1: &str = "portal_z2_to_z1";
pub const ZONE_1_PORTAL_POS: Vec3 = Vec3 {
    x: 58.0,
    y: 0.0,
    z: -52.0,
};
pub const ZONE_2_PORTAL_POS: Vec3 = Vec3 {
    x: -14.0,
    y: 0.0,
    z: 12.0,
};
pub const ZONE_2_ARRIVAL_POS: Vec3 = Vec3 {
    x: -9.0,
    y: 0.0,
    z: 9.0,
};
pub const ZONE_1_ARRIVAL_POS: Vec3 = Vec3 {
    x: 54.0,
    y: 0.0,
    z: -48.0,
};

pub fn xp_to_next(level: u32) -> u32 {
    level * 100
}

pub fn class_max_hp(class_id: &str, level: u32) -> u32 {
    let lvl_bonus = level.saturating_sub(1);
    match class_id {
        "warrior" => 130 + lvl_bonus * 26,
        "mage" => 85 + lvl_bonus * 16,
        "cleric" => 105 + lvl_bonus * 20,
        _ => 100 + lvl_bonus * 20,
    }
}

pub fn class_resource_type(class_id: &str) -> &'static str {
    match class_id {
        "warrior" => "rage",
        _ => "mana",
    }
}

pub fn class_start_resource(class_id: &str) -> u32 {
    match class_id {
        "warrior" => 0,
        _ => MAX_RESOURCE,
    }
}

pub fn heroic_strike_damage(level: u32) -> u32 {
    18 + (level.saturating_sub(1)) * 3
}

pub fn fireball_damage(level: u32) -> u32 {
    22 + (level.saturating_sub(1)) * 4
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
pub struct Vec3 {
    pub x: f32,
    pub y: f32,
    pub z: f32,
}

impl Vec3 {
    pub fn planar_distance(&self, other: &Self) -> f32 {
        let dx = self.x - other.x;
        let dz = self.z - other.z;
        (dx * dx + dz * dz).sqrt()
    }

    /// Yaw in radians matching `protocol/messages.md` (`forward = (-sin(yaw), 0, -cos(yaw))`).
    pub fn yaw_toward(&self, target: &Self) -> f32 {
        let dx = target.x - self.x;
        let dz = target.z - self.z;
        (-dx).atan2(-dz)
    }
}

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

#[allow(dead_code)]
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct CharacterSummary {
    pub character_id: u64,
    pub name: String,
    pub class_id: String,
    pub level: u32,
    pub zone_id: u32,
    pub appearance: CharacterAppearance,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct ActiveEffect {
    pub id: String,
    pub remaining_ms: u32,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct BagSlot {
    pub slot: u8,
    pub item_id: String,
    pub quantity: u32,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct EquipmentSlots {
    pub weapon: Option<String>,
    pub head: Option<String>,
    pub chest: Option<String>,
    pub trinket: Option<String>,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub struct DerivedStats {
    pub max_hp: u32,
    pub bonus_hp: u32,
    pub bonus_power: u32,
    pub bonus_armor: u32,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct LootItem {
    pub item_id: String,
    pub quantity: u32,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct QuestEntry {
    pub quest_id: String,
    pub title: String,
    pub description: String,
    pub giver_archetype: String,
    pub status: String,
    pub objective_text: String,
    pub progress: u32,
    pub required: u32,
    pub reward_xp: u32,
    pub reward_gold: u32,
    pub reward_items: Vec<LootItem>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct VendorCatalogItem {
    pub item_id: String,
    pub buy_price: u32,
    pub sell_price: u32,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub stock_remaining: Option<u32>,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct WorldObjectEntry {
    pub object_id: u64,
    pub kind: String,
    #[serde(default)]
    pub template_id: String,
    pub name: String,
    pub position: Vec3,
    pub yaw: f32,
    pub state: String,
    #[serde(default)]
    pub occupied_by: Option<u64>,
    #[serde(default)]
    pub item_id: Option<String>,
    #[serde(default)]
    pub station_kind: Option<String>,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct PartyMemberSnapshot {
    pub character_id: u64,
    pub entity_id: Option<u64>,
    pub name: String,
    pub class_id: String,
    pub level: u32,
    pub zone_id: u32,
    pub hp: u32,
    pub max_hp: u32,
    pub resource: u32,
    pub max_resource: u32,
    pub online: bool,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct FriendEntry {
    pub name: String,
    pub class_id: String,
    pub level: u32,
    pub online: bool,
    pub zone_id: u32,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct GuildMemberInfo {
    pub character_id: i64,
    pub name: String,
    pub class_id: String,
    pub level: u32,
    pub rank: String,
    pub online: bool,
    pub zone_id: u32,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct GuildInfo {
    pub id: i64,
    pub name: String,
    pub motd: String,
    pub members: Vec<GuildMemberInfo>,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct CraftIngredientDef {
    pub item_id: String,
    pub quantity: u32,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct CraftRecipeDef {
    pub recipe_id: String,
    pub name: String,
    pub station_kind: String,
    pub ingredients: Vec<CraftIngredientDef>,
    pub output_item_id: String,
    pub output_quantity: u32,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct EconomyItemEntry {
    pub item_id: String,
    pub quantity: u32,
}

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
        character_id: u64,
    },
    CharacterEnterWorld {
        character_id: u64,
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
    ChatSend {
        channel: String,
        text: String,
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
        target_character_id: u64,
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
        rank: String,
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
    Ping {
        nonce: u64,
        client_time_ms: u64,
    },
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct EntitySnapshot {
    pub entity_id: u64,
    pub position: Vec3,
    pub yaw: f32,
    pub speed: f32,
    pub hp: u32,
    pub max_hp: u32,
    #[serde(default)]
    pub resource: u32,
    #[serde(default)]
    pub max_resource: u32,
    pub state: String,
    pub target_id: Option<u64>,
    #[serde(default)]
    pub effects: Vec<ActiveEffect>,
    #[serde(default)]
    pub posture: String,
    #[serde(default)]
    pub guild_name: Option<String>,
}

#[allow(dead_code)]
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(tag = "type")]
pub enum ServerMessage {
    HelloAck {
        protocol_version: u32,
        server_tick_rate: u32,
    },
    HelloReject {
        reason: String,
        supported_version: u32,
    },
    AuthOk {
        account_id: u64,
        email: String,
        max_characters: u32,
        characters: Vec<CharacterSummary>,
    },
    AuthReject {
        reason: String,
    },
    AuthLoggedOut,
    CharacterListOk {
        max_characters: u32,
        characters: Vec<CharacterSummary>,
    },
    CharacterCreated {
        character: CharacterSummary,
    },
    CharacterDeleted {
        character_id: u64,
    },
    CharacterActionReject {
        action: String,
        reason: String,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        #[allow(dead_code)]
        retry_after_ms: Option<u32>,
    },
    LoginOk {
        character_id: u64,
        entity_id: u64,
        zone_id: u32,
        server_tick: u64,
        name: String,
        class_id: String,
        appearance: CharacterAppearance,
        position: Vec3,
        yaw: f32,
        hp: u32,
        max_hp: u32,
        resource_type: String,
        resource: u32,
        max_resource: u32,
        level: u32,
        xp: u32,
        xp_to_next: u32,
        #[serde(default)]
        transfer_epoch: u64,
    },
    ReturnedToCharacterSelect {
        max_characters: u32,
        characters: Vec<CharacterSummary>,
    },
    Spawn {
        zone_epoch: u64,
        entity_id: u64,
        kind: String,
        archetype: String,
        name: String,
        #[serde(default)]
        class_id: Option<String>,
        #[serde(default)]
        appearance: Option<CharacterAppearance>,
        position: Vec3,
        yaw: f32,
        hp: u32,
        max_hp: u32,
        #[serde(default)]
        resource_type: Option<String>,
        #[serde(default)]
        resource: Option<u32>,
        #[serde(default)]
        max_resource: Option<u32>,
        level: u32,
        state: String,
        #[serde(default)]
        equipment: Option<EquipmentSlots>,
    },
    Despawn {
        zone_epoch: u64,
        entity_id: u64,
        reason: String,
    },
    WorldSnapshot {
        zone_epoch: u64,
        server_tick: u64,
        last_processed_seq: u32,
        entities: Vec<EntitySnapshot>,
    },
    AbilityCooldown {
        ability_id: String,
        cooldown_ms: u32,
        ready_at_tick: u64,
        gcd_ms: u32,
        gcd_ready_at_tick: u64,
    },
    CombatEvent {
        zone_epoch: u64,
        server_tick: u64,
        source_id: u64,
        target_id: u64,
        ability_id: String,
        kind: String,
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
        gold: u64,
        bag_capacity: u8,
        bag: Vec<BagSlot>,
        equipment: EquipmentSlots,
        stats: DerivedStats,
    },
    EquipmentUpdate {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        zone_epoch: Option<u64>,
        entity_id: u64,
        equipment: EquipmentSlots,
        server_tick: u64,
    },
    LootSpawn {
        zone_epoch: u64,
        loot_id: u64,
        owner_entity_id: u64,
        position: Vec3,
        gold: u64,
        items: Vec<LootItem>,
    },
    LootDespawn {
        zone_epoch: u64,
        loot_id: u64,
        reason: String,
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
    Pong {
        nonce: u64,
        client_time_ms: u64,
        server_tick: u64,
    },
    ZoneTransfer {
        from_zone_id: u32,
        to_zone_id: u32,
        zone_name: String,
        position: Vec3,
        yaw: f32,
        world_time_hours: f32,
        day_length_seconds: f32,
        #[serde(default)]
        transfer_reason: String,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        link_id: Option<String>,
        #[serde(default)]
        transfer_epoch: u64,
        #[serde(default)]
        last_processed_seq: u32,
    },
    WorldTimeSync {
        time_of_day_hours: f32,
        day_length_seconds: f32,
        server_tick: u64,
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
        party_id: Option<u64>,
    },
    PartySync {
        party_id: Option<u64>,
        leader_character_id: Option<u64>,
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
        #[serde(default)]
        error: Option<String>,
    },
    EconomyResult {
        request_id: String,
        status: String,
    },
    TradeInvited {
        zone_epoch: u64,
        trade_id: u64,
        from_entity_id: u64,
        from_name: String,
        expires_in_ms: u64,
    },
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
    TradeClosed {
        zone_epoch: u64,
        trade_id: u64,
        result: String,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        reason: Option<String>,
    },
    MailPage {
        page: u32,
        total_count: u32,
        has_more: bool,
        mails: Vec<MailSummary>,
    },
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
    MailNotice {
        unread_count: u32,
        open_count: u32,
    },
    MailBlockList {
        blocked_characters: Vec<String>,
    },
    Error {
        #[serde(default, skip_serializing_if = "Option::is_none")]
        zone_epoch: Option<u64>,
        code: String,
        message: String,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        restock_seconds: Option<u32>,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        request_id: Option<String>,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        command: Option<String>,
    },
}

/// Encode a payload into a `[u32 BE length][payload]` frame.
pub fn encode_frame(payload: &[u8]) -> Result<Vec<u8>, String> {
    if payload.len() < MIN_FRAME_LEN || payload.len() > MAX_FRAME_LEN {
        return Err(format!(
            "payload length {} outside [{}, {}]",
            payload.len(),
            MIN_FRAME_LEN,
            MAX_FRAME_LEN
        ));
    }
    let len = u32::try_from(payload.len()).map_err(|e| e.to_string())?;
    let mut buf = Vec::with_capacity(4 + payload.len());
    buf.extend_from_slice(&len.to_be_bytes());
    buf.extend_from_slice(payload);
    Ok(buf)
}

/// Encode a `ClientMessage` into a length-prefixed JSON frame.
pub fn encode_client_message(msg: &ClientMessage) -> Result<Vec<u8>, String> {
    let json = serde_json::to_vec(msg).map_err(|e| format!("serialize failed: {e}"))?;
    encode_frame(&json)
}

/// Whether a v12 client message must carry the current zone epoch.
pub fn client_message_requires_zone_epoch(msg: &ClientMessage) -> bool {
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
        | ClientMessage::MailDelete { .. } => true,
        ClientMessage::ChatSend { channel, .. } => {
            matches!(channel.as_str(), "say" | "yell" | "zone")
        }
        _ => false,
    }
}

/// Encode a client message, adding the current epoch to gameplay commands.
pub fn encode_client_message_with_epoch(
    msg: &ClientMessage,
    zone_epoch: u64,
) -> Result<Vec<u8>, String> {
    if !client_message_requires_zone_epoch(msg) {
        return encode_client_message(msg);
    }
    let mut value = serde_json::to_value(msg).map_err(|e| format!("serialize failed: {e}"))?;
    value
        .as_object_mut()
        .ok_or_else(|| "client message is not a JSON object".to_string())?
        .insert("zone_epoch".into(), zone_epoch.into());
    let json = serde_json::to_vec(&value).map_err(|e| format!("serialize failed: {e}"))?;
    encode_frame(&json)
}

/// Returns the new epoch carried by a sets-epoch server message.
pub fn server_transfer_epoch(msg: &ServerMessage) -> Option<u64> {
    match msg {
        ServerMessage::LoginOk { transfer_epoch, .. }
        | ServerMessage::ZoneTransfer { transfer_epoch, .. } => Some(*transfer_epoch),
        _ => None,
    }
}

/// Expected planar displacement per tick per `protocol/messages.md` v0.4.
pub fn expected_step(forward: i8, strafe: i8, yaw: f32, run: bool) -> (f32, f32, f32) {
    if forward == 0 && strafe == 0 {
        return (0.0, 0.0, 0.0);
    }
    let speed = if !run {
        WALK_SPEED
    } else if forward == -1 {
        BACKPEDAL_SPEED
    } else {
        RUN_SPEED
    };
    let fwd_x = -yaw.sin();
    let fwd_z = -yaw.cos();
    let right_x = yaw.cos();
    let right_z = -yaw.sin();

    let mut dir_x = f32::from(forward) * fwd_x + f32::from(strafe) * right_x;
    let mut dir_z = f32::from(forward) * fwd_z + f32::from(strafe) * right_z;
    let mag = (dir_x * dir_x + dir_z * dir_z).sqrt();
    if mag > 0.0 {
        dir_x /= mag;
        dir_z /= mag;
    }
    (dir_x * speed * TICK_DT, dir_z * speed * TICK_DT, speed)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn frame_roundtrip_and_bounds() {
        assert!(encode_frame(&[]).is_err());
        assert!(encode_frame(&vec![b'a'; MAX_FRAME_LEN + 1]).is_err());

        let msg = ClientMessage::Hello {
            protocol_version: PROTOCOL_VERSION,
            client_version: "0.7.0-qa".into(),
        };
        let frame = encode_client_message(&msg).expect("encode Hello");
        let len = u32::from_be_bytes([frame[0], frame[1], frame[2], frame[3]]) as usize;
        assert_eq!(len, frame.len() - 4);
        let decoded: ClientMessage = serde_json::from_slice(&frame[4..]).expect("decode Hello");
        assert_eq!(decoded, msg);
    }

    #[test]
    fn client_v04_messages_roundtrip() {
        let msgs = [
            ClientMessage::AuthRegister {
                email: "brent@example.com".into(),
                password: "correct-horse-battery".into(),
            },
            ClientMessage::AuthLogin {
                email: "brent@example.com".into(),
                password: "correct-horse-battery".into(),
            },
            ClientMessage::AuthLogout,
            ClientMessage::CharacterList,
            ClientMessage::CharacterCreate {
                name: "Brent".into(),
                class_id: "warrior".into(),
                appearance: CharacterAppearance {
                    primary_color: 1,
                    accent_color: 3,
                },
            },
            ClientMessage::CharacterDelete { character_id: 7 },
            ClientMessage::CharacterEnterWorld { character_id: 7 },
            ClientMessage::ReturnToCharacterSelect,
            ClientMessage::TargetSelect {
                target_id: Some(1_000_001),
            },
            ClientMessage::TargetSelect { target_id: None },
            ClientMessage::AbilityUse {
                ability_id: "heroic_strike".into(),
                target_id: Some(1_000_001),
            },
            ClientMessage::AbilityUse {
                ability_id: "whirlwind".into(),
                target_id: None,
            },
        ];
        for msg in msgs {
            let encoded = serde_json::to_string(&msg).expect("serialize");
            let decoded: ClientMessage = serde_json::from_str(&encoded).expect("deserialize");
            assert_eq!(decoded, msg);
        }
    }

    #[test]
    fn server_messages_deserialize_from_v04_spec_examples() {
        let samples = [
            r#"{ "type": "HelloAck", "protocol_version": 6, "server_tick_rate": 20 }"#,
            r#"{ "type": "HelloReject", "reason": "unsupported_protocol_version", "supported_version": 8 }"#,
            r#"{ "type": "AuthOk", "account_id": 1, "email": "brent@example.com", "max_characters": 5, "characters": [ { "character_id": 7, "name": "Brent", "class_id": "warrior", "level": 1, "zone_id": 1, "appearance": { "primary_color": 0, "accent_color": 3 } } ] }"#,
            r#"{ "type": "AuthReject", "reason": "invalid_credentials" }"#,
            r#"{ "type": "AuthLoggedOut" }"#,
            r#"{ "type": "CharacterListOk", "max_characters": 5, "characters": [] }"#,
            r#"{ "type": "CharacterCreated", "character": { "character_id": 7, "name": "Brent", "class_id": "mage", "level": 1, "zone_id": 1, "appearance": { "primary_color": 0, "accent_color": 3 } } }"#,
            r#"{ "type": "CharacterDeleted", "character_id": 7 }"#,
            r#"{ "type": "CharacterActionReject", "action": "create", "reason": "invalid_class" }"#,
            r#"{ "type": "LoginOk", "character_id": 7, "entity_id": 42, "zone_id": 1, "server_tick": 1000, "name": "Brent", "class_id": "warrior", "appearance": { "primary_color": 0, "accent_color": 3 }, "position": { "x": 0.0, "y": 0.0, "z": 0.0 }, "yaw": 0.0, "hp": 130, "max_hp": 130, "resource_type": "rage", "resource": 0, "max_resource": 100, "level": 1, "xp": 0, "xp_to_next": 100 }"#,
            r#"{ "type": "ReturnedToCharacterSelect", "max_characters": 5, "characters": [] }"#,
            r#"{ "type": "Spawn", "zone_epoch": 0, "entity_id": 43, "kind": "player", "archetype": "player", "name": "Arthas", "class_id": "mage", "appearance": { "primary_color": 1, "accent_color": 3 }, "position": { "x": 2.0, "y": 0.0, "z": -1.5 }, "yaw": 0.0, "hp": 85, "max_hp": 85, "resource_type": "mana", "resource": 100, "max_resource": 100, "level": 1, "state": "alive" }"#,
            r#"{ "type": "Spawn", "zone_epoch": 0, "entity_id": 1000001, "kind": "npc", "archetype": "timber_wolf", "name": "Timber Wolf", "position": { "x": 20.0, "y": 6.605, "z": -20.0 }, "yaw": 0.0, "hp": 60, "max_hp": 60, "level": 1, "state": "alive" }"#,
            r#"{ "type": "Despawn", "zone_epoch": 0, "entity_id": 43, "reason": "returned_to_character_select" }"#,
            r#"{ "type": "WorldSnapshot", "zone_epoch": 0, "server_tick": 1001, "last_processed_seq": 17, "entities": [ { "entity_id": 42, "position": { "x": 1.2, "y": 0.0, "z": -3.4 }, "yaw": 1.57, "speed": 7.0, "hp": 122, "max_hp": 130, "resource": 40, "max_resource": 100, "state": "alive", "target_id": 1000001, "effects": [{ "id": "shield_wall", "remaining_ms": 4200 }] } ] }"#,
            r#"{ "type": "AbilityCooldown", "ability_id": "heroic_strike", "cooldown_ms": 1500, "ready_at_tick": 1050, "gcd_ms": 1000, "gcd_ready_at_tick": 1040 }"#,
            r#"{ "type": "CombatEvent", "zone_epoch": 0, "server_tick": 1020, "source_id": 42, "target_id": 1000001, "ability_id": "heroic_strike", "kind": "damage", "amount": 18, "target_hp": 42, "target_max_hp": 60 }"#,
            r#"{ "type": "CombatEvent", "zone_epoch": 0, "server_tick": 1020, "source_id": 42, "target_id": 42, "ability_id": "shield_wall", "kind": "effect_applied", "amount": 0, "target_hp": 130, "target_max_hp": 130 }"#,
            r#"{ "type": "ProgressionUpdate", "entity_id": 42, "level": 2, "xp": 10, "xp_to_next": 200, "max_hp": 156, "leveled_up": true }"#,
            r#"{ "type": "ChatBroadcast", "channel": "zone", "from_entity_id": 42, "from_name": "Brent", "text": "Hello, Aethervale!", "server_tick": 1002 }"#,
            r#"{ "type": "Pong", "nonce": 9, "client_time_ms": 1734530000000, "server_tick": 1003 }"#,
            r#"{ "type": "Error", "code": "insufficient_resource", "message": "not enough rage" }"#,
            r#"{ "type": "WorldObjectSync", "zone_epoch": 0, "zone_id": 1, "objects": [{ "object_id": 1001, "kind": "seat", "template_id": "sanctuary_bench", "name": "Sanctuary Bench", "position": { "x": 1.0, "y": 0.0, "z": 2.0 }, "yaw": 0.0, "state": "ready" }] }"#,
            r#"{ "type": "WorldObjectUpdate", "zone_epoch": 0, "object": { "object_id": 1001, "kind": "seat", "template_id": "sanctuary_bench", "name": "Sanctuary Bench", "position": { "x": 1.0, "y": 0.0, "z": 2.0 }, "yaw": 0.0, "state": "occupied", "occupied_by": 42 } }"#,
            r#"{ "type": "PartyInviteReceived", "invite_id": 7, "from_name": "Aldric", "party_id": 3 }"#,
            r#"{ "type": "PartySync", "party_id": 3, "leader_character_id": 11, "members": [{ "character_id": 11, "entity_id": 42, "name": "Aldric", "class_id": "warrior", "level": 1, "zone_id": 1, "hp": 120, "max_hp": 120, "resource": 0, "max_resource": 100, "online": true }] }"#,
        ];
        for raw in samples {
            let parsed: Result<ServerMessage, _> = serde_json::from_str(raw);
            assert!(parsed.is_ok(), "failed to parse spec sample: {raw}");
        }
    }

    #[test]
    fn movement_and_yaw_math_matches_v04_spec() {
        let (dx, dz, speed) = expected_step(1, 0, 0.0, true);
        assert!((dx - 0.0).abs() < 1e-5);
        assert!((dz - (-RUN_SPEED * TICK_DT)).abs() < 1e-5);
        assert!((speed - RUN_SPEED).abs() < 1e-5);

        let (dx, dz, speed) = expected_step(1, 1, 0.0, true);
        let planar = (dx * dx + dz * dz).sqrt();
        assert!((planar - RUN_SPEED * TICK_DT).abs() < 1e-4);
        assert!((speed - RUN_SPEED).abs() < 1e-5);

        let (dx, dz, speed) = expected_step(-1, 1, 0.0, true);
        let planar = (dx * dx + dz * dz).sqrt();
        assert!((planar - BACKPEDAL_SPEED * TICK_DT).abs() < 1e-4);
        assert!((speed - BACKPEDAL_SPEED).abs() < 1e-5);

        let origin = Vec3 {
            x: 0.0,
            y: 0.0,
            z: 0.0,
        };
        let target = Vec3 {
            x: 20.0,
            y: 0.0,
            z: -20.0,
        };
        let yaw = origin.yaw_toward(&target);
        let (dx, dz, _) = expected_step(1, 0, yaw, true);
        assert!(dx > 0.0 && dz < 0.0);
        assert!((dx + dz).abs() < 1e-4);
    }

    #[test]
    fn class_stats_and_combat_formulas_match_v04_spec() {
        assert_eq!(xp_to_next(1), 100);
        assert_eq!(xp_to_next(2), 200);
        assert_eq!(class_max_hp("warrior", 1), 130);
        assert_eq!(class_max_hp("warrior", 2), 156);
        assert_eq!(class_max_hp("mage", 1), 85);
        assert_eq!(class_max_hp("mage", 2), 101);
        assert_eq!(class_max_hp("cleric", 1), 105);
        assert_eq!(class_max_hp("cleric", 2), 125);
        assert_eq!(class_resource_type("warrior"), "rage");
        assert_eq!(class_resource_type("mage"), "mana");
        assert_eq!(class_resource_type("cleric"), "mana");
        assert_eq!(class_start_resource("warrior"), 0);
        assert_eq!(class_start_resource("mage"), 100);
        assert_eq!(class_start_resource("cleric"), 100);
        assert_eq!(heroic_strike_damage(1), 18);
        assert_eq!(heroic_strike_damage(2), 21);
        assert_eq!(fireball_damage(1), 22);
        assert_eq!(fireball_damage(2), 26);
    }

    #[test]
    fn client_v05_loot_inventory_messages_roundtrip() {
        let msgs = [
            ClientMessage::LootPickup {
                loot_id: 2_000_001,
                request_id: None,
            },
            ClientMessage::ItemEquip {
                bag_slot: 1,
                request_id: None,
            },
            ClientMessage::ItemUnequip {
                equip_slot: "weapon".into(),
                request_id: None,
            },
            ClientMessage::ItemUse {
                bag_slot: 2,
                request_id: None,
            },
            ClientMessage::ItemDrop {
                bag_slot: 0,
                request_id: None,
            },
        ];
        for msg in &msgs {
            let frame = encode_client_message(msg).expect("encode v0.5 client msg");
            let decoded: ClientMessage =
                serde_json::from_slice(&frame[4..]).expect("decode v0.5 client msg");
            assert_eq!(&decoded, msg);
        }
    }

    #[test]
    fn server_v05_loot_inventory_examples_deserialize() {
        let samples = [
            r#"{
                "type": "InventorySync",
                "gold": 12,
                "bag_capacity": 16,
                "bag": [
                    { "slot": 0, "item_id": "wolf_pelt", "quantity": 2 },
                    { "slot": 1, "item_id": "minor_healing_potion", "quantity": 1 }
                ],
                "equipment": {
                    "weapon": "iron_broadsword",
                    "head": null,
                    "chest": "wolfhide_jerkin",
                    "trinket": null
                },
                "stats": {
                    "max_hp": 160,
                    "bonus_hp": 30,
                    "bonus_power": 4,
                    "bonus_armor": 2
                }
            }"#,
            r#"{
                "type": "LootSpawn", "zone_epoch": 0,
                "loot_id": 2000001,
                "owner_entity_id": 42,
                "position": { "x": 19.5, "y": 1.2, "z": -19.8 },
                "gold": 5,
                "items": [
                    { "item_id": "wolf_pelt", "quantity": 1 },
                    { "item_id": "wolfhide_jerkin", "quantity": 1 }
                ]
            }"#,
            r#"{ "type": "LootDespawn", "zone_epoch": 0, "loot_id": 2000001, "reason": "looted" }"#,
            r#"{ "type": "Error", "code": "not_loot_owner", "message": "loot belongs to another player" }"#,
            r#"{ "type": "Error", "code": "cannot_equip", "message": "wrong class" }"#,
        ];
        for raw in samples {
            let parsed: ServerMessage = serde_json::from_str(raw)
                .unwrap_or_else(|e| panic!("failed to parse v0.5 sample {raw}: {e}"));
            let _ = parsed;
        }
    }

    #[test]
    fn client_v06_quest_and_vendor_messages_roundtrip() {
        let msgs = [
            ClientMessage::QuestAccept {
                npc_entity_id: 1_000_006,
                quest_id: "training_grounds".into(),
            },
            ClientMessage::QuestAbandon {
                quest_id: "training_grounds".into(),
            },
            ClientMessage::QuestTurnIn {
                npc_entity_id: 1_000_006,
                quest_id: "training_grounds".into(),
                request_id: None,
            },
            ClientMessage::VendorCatalogRequest {
                npc_entity_id: 1_000_007,
            },
            ClientMessage::VendorBuy {
                npc_entity_id: 1_000_007,
                item_id: "minor_healing_potion".into(),
                quantity: 2,
                request_id: "qa-test-buy".into(),
            },
            ClientMessage::VendorSell {
                npc_entity_id: 1_000_007,
                bag_slot: 0,
                quantity: 1,
                request_id: "qa-test-sell".into(),
            },
        ];
        for msg in &msgs {
            let frame = encode_client_message(msg).expect("encode v0.6 client msg");
            let decoded: ClientMessage =
                serde_json::from_slice(&frame[4..]).expect("decode v0.6 client msg");
            assert_eq!(&decoded, msg);
        }
    }

    #[test]
    fn server_v06_quest_sync_and_vendor_catalog_deserialize() {
        let samples = [
            r#"{
                "type": "QuestSync",
                "quests": [
                    {
                        "quest_id": "training_grounds",
                        "title": "Training Grounds",
                        "description": "Strike the Training Dummy three times.",
                        "giver_archetype": "quest_giver",
                        "status": "in_progress",
                        "objective_text": "Hit the Training Dummy 3 times",
                        "progress": 1,
                        "required": 3,
                        "reward_xp": 40,
                        "reward_gold": 10,
                        "reward_items": [{ "item_id": "minor_healing_potion", "quantity": 2 }]
                    }
                ]
            }"#,
            r#"{
                "type": "VendorCatalog", "zone_epoch": 0,
                "npc_entity_id": 1000007,
                "npc_name": "Merchant Mara",
                "items": [
                    { "item_id": "minor_healing_potion", "buy_price": 8, "sell_price": 3 },
                    { "item_id": "iron_broadsword", "buy_price": 30, "sell_price": 10 }
                ]
            }"#,
            r#"{ "type": "Error", "code": "quest_not_ready", "message": "quest not ready" }"#,
            r#"{ "type": "Error", "code": "insufficient_gold", "message": "not enough gold" }"#,
        ];
        for raw in samples {
            let parsed: ServerMessage = serde_json::from_str(raw)
                .unwrap_or_else(|e| panic!("failed to parse v0.6 sample {raw}: {e}"));
            let _ = parsed;
        }
    }

    #[test]
    fn v07_portal_zone_transfer_and_world_time_roundtrip() {
        let portal_use = ClientMessage::PortalUse {
            portal_id: PORTAL_Z1_TO_Z2.into(),
        };
        let encoded = serde_json::to_string(&portal_use).expect("serialize PortalUse");
        assert!(encoded.contains(r#""type":"PortalUse""#));
        assert!(encoded.contains(r#""portal_id":"portal_z1_to_z2""#));

        let samples = [
            r#"{
                "type": "ZoneTransfer",
                "from_zone_id": 1,
                "to_zone_id": 2,
                "zone_name": "Ashenwood Hollow",
                "position": { "x": -9.0, "y": 0.0, "z": 9.0 },
                "yaw": 0.0,
                "world_time_hours": 10.5,
                "day_length_seconds": 1200.0
            }"#,
            r#"{
                "type": "WorldTimeSync",
                "time_of_day_hours": 14.25,
                "day_length_seconds": 1200.0,
                "server_tick": 1200
            }"#,
            r#"{ "type": "Despawn", "zone_epoch": 0, "entity_id": 7, "reason": "zone_transfer" }"#,
            r#"{ "type": "Error", "code": "invalid_portal", "message": "unknown portal" }"#,
            r#"{ "type": "Error", "code": "dead", "message": "cannot use portal while dead" }"#,
        ];
        for raw in samples {
            let parsed: ServerMessage = serde_json::from_str(raw)
                .unwrap_or_else(|e| panic!("failed to parse v0.7 sample {raw}: {e}"));
            let _ = parsed;
        }
    }

    #[test]
    fn client_v09_social_and_crafting_messages_roundtrip() {
        let cases: Vec<(ClientMessage, &str)> = vec![
            (
                ClientMessage::WhisperSend {
                    target_name: "Bob".into(),
                    message: "meet at the forge".into(),
                },
                r#""type":"WhisperSend""#,
            ),
            (
                ClientMessage::FriendAdd {
                    target_name: "Bob".into(),
                },
                r#""type":"FriendAdd""#,
            ),
            (
                ClientMessage::FriendRemove {
                    target_name: "Bob".into(),
                },
                r#""type":"FriendRemove""#,
            ),
            (
                ClientMessage::FriendListRequest,
                r#""type":"FriendListRequest""#,
            ),
            (
                ClientMessage::GuildCreate {
                    name: "Silver Wardens".into(),
                },
                r#""type":"GuildCreate""#,
            ),
            (
                ClientMessage::GuildInvite {
                    target_name: "Bob".into(),
                },
                r#""type":"GuildInvite""#,
            ),
            (
                ClientMessage::GuildInviteResponse {
                    guild_id: 7,
                    accept: true,
                },
                r#""guild_id":7"#,
            ),
            (ClientMessage::GuildLeave, r#""type":"GuildLeave""#),
            (
                ClientMessage::GuildKick {
                    target_name: "Bob".into(),
                },
                r#""type":"GuildKick""#,
            ),
            (
                ClientMessage::GuildPromote {
                    target_name: "Bob".into(),
                    rank: "officer".into(),
                },
                r#""rank":"officer""#,
            ),
            (
                ClientMessage::GuildSetMotd {
                    motd: "Raid at 8pm CT!".into(),
                },
                r#""type":"GuildSetMotd""#,
            ),
            (ClientMessage::GuildDisband, r#""type":"GuildDisband""#),
            (
                ClientMessage::CraftRequest {
                    station_object_id: 3_000_008,
                    recipe_id: "craft_minor_healing_potion".into(),
                    request_id: None,
                },
                r#""station_object_id":3000008"#,
            ),
            (
                ClientMessage::ChatSend {
                    channel: "guild".into(),
                    text: "hello guild".into(),
                },
                r#""channel":"guild""#,
            ),
        ];
        for (msg, needle) in cases {
            let encoded = serde_json::to_string(&msg).expect("serialize v0.9 client message");
            assert!(
                encoded.contains(needle),
                "expected {needle} in encoded v0.9 message {encoded}"
            );
            let decoded: ClientMessage =
                serde_json::from_str(&encoded).expect("deserialize v0.9 client message");
            assert_eq!(decoded, msg);
        }
        assert_eq!(PROTOCOL_VERSION, 12);
    }

    #[test]
    fn server_v09_social_and_crafting_examples_deserialize() {
        let whisper: ServerMessage = serde_json::from_str(
            r#"{
                "type": "WhisperReceived",
                "from_name": "Alice",
                "to_name": "Bob",
                "message": "meet at the forge",
                "outgoing": true
            }"#,
        )
        .expect("parse WhisperReceived");
        assert!(matches!(
            whisper,
            ServerMessage::WhisperReceived { outgoing: true, .. }
        ));

        let friends: ServerMessage = serde_json::from_str(
            r#"{
                "type": "FriendListSync",
                "friends": [
                    { "name": "Bob", "class_id": "warrior", "level": 3, "online": true, "zone_id": 2 },
                    { "name": "Carol", "class_id": "mage", "level": 1, "online": false, "zone_id": 1 }
                ]
            }"#,
        )
        .expect("parse FriendListSync");
        match friends {
            ServerMessage::FriendListSync { friends } => {
                assert_eq!(friends.len(), 2);
                assert!(friends[0].online);
                assert_eq!(friends[0].zone_id, 2);
                assert!(!friends[1].online);
            }
            other => panic!("expected FriendListSync, got {other:?}"),
        }

        let invite: ServerMessage = serde_json::from_str(
            r#"{
                "type": "GuildInviteReceived",
                "guild_id": 7,
                "guild_name": "Silver Wardens",
                "inviter_name": "Alice",
                "timeout_secs": 30
            }"#,
        )
        .expect("parse GuildInviteReceived");
        assert!(matches!(
            invite,
            ServerMessage::GuildInviteReceived {
                guild_id: 7,
                timeout_secs: 30,
                ..
            }
        ));

        let guild: ServerMessage = serde_json::from_str(
            r#"{
                "type": "GuildSync",
                "guild": {
                    "id": 7,
                    "name": "Silver Wardens",
                    "motd": "Raid at 8pm CT!",
                    "members": [
                        {
                            "character_id": 1,
                            "name": "Alice",
                            "class_id": "mage",
                            "level": 2,
                            "rank": "leader",
                            "online": true,
                            "zone_id": 1
                        }
                    ]
                }
            }"#,
        )
        .expect("parse GuildSync");
        match guild {
            ServerMessage::GuildSync { guild: Some(info) } => {
                assert_eq!(info.name, "Silver Wardens");
                assert_eq!(info.members[0].rank, "leader");
            }
            other => panic!("expected GuildSync with guild, got {other:?}"),
        }

        let none: ServerMessage =
            serde_json::from_str(r#"{ "type": "GuildSync", "guild": null }"#).expect("parse none");
        assert!(matches!(none, ServerMessage::GuildSync { guild: None }));

        let recipes: ServerMessage = serde_json::from_str(
            r#"{
                "type": "CraftRecipesSync",
                "recipes": [
                    {
                        "recipe_id": "craft_minor_healing_potion",
                        "name": "Minor Healing Potion",
                        "station_kind": "alchemy",
                        "ingredients": [ { "item_id": "silverleaf_herb", "quantity": 2 } ],
                        "output_item_id": "minor_healing_potion",
                        "output_quantity": 2
                    }
                ]
            }"#,
        )
        .expect("parse CraftRecipesSync");
        match recipes {
            ServerMessage::CraftRecipesSync { recipes, .. } => {
                assert_eq!(recipes[0].recipe_id, "craft_minor_healing_potion");
                assert_eq!(recipes[0].ingredients[0].quantity, 2);
                assert_eq!(recipes[0].output_quantity, 2);
            }
            other => panic!("expected CraftRecipesSync, got {other:?}"),
        }

        let ok: ServerMessage = serde_json::from_str(
            r#"{
                "type": "CraftResult",
                "success": true,
                "recipe_id": "craft_minor_healing_potion",
                "output_item_id": "minor_healing_potion",
                "output_quantity": 2
            }"#,
        )
        .expect("parse successful CraftResult without error field");
        assert!(matches!(
            ok,
            ServerMessage::CraftResult {
                success: true,
                error: None,
                ..
            }
        ));

        let fail: ServerMessage = serde_json::from_str(
            r#"{
                "type": "CraftResult",
                "success": false,
                "recipe_id": "craft_minor_healing_potion",
                "output_item_id": "",
                "output_quantity": 0,
                "error": "missing required reagents for 'Minor Healing Potion'"
            }"#,
        )
        .expect("parse failed CraftResult");
        assert!(matches!(
            fail,
            ServerMessage::CraftResult {
                success: false,
                error: Some(_),
                ..
            }
        ));

        let station: ServerMessage = serde_json::from_str(
            r#"{
                "type": "WorldObjectSync", "zone_epoch": 0,
                "zone_id": 1,
                "objects": [
                    {
                        "object_id": 3000008,
                        "kind": "crafting_station",
                        "template_id": "station_alchemy",
                        "name": "Sanctuary Alchemy Table",
                        "position": { "x": -7.5, "y": 0.0, "z": -7.0 },
                        "yaw": 0.4,
                        "state": "ready",
                        "station_kind": "alchemy"
                    }
                ]
            }"#,
        )
        .expect("parse crafting station WorldObjectSync");
        match station {
            ServerMessage::WorldObjectSync { objects, .. } => {
                assert_eq!(objects[0].kind, "crafting_station");
                assert_eq!(objects[0].station_kind.as_deref(), Some("alchemy"));
            }
            other => panic!("expected WorldObjectSync, got {other:?}"),
        }

        let unguilded: EntitySnapshot = serde_json::from_str(
            r#"{
                "entity_id": 3,
                "position": { "x": 0.0, "y": 0.0, "z": 0.0 },
                "yaw": 0.0,
                "speed": 0.0,
                "hp": 100,
                "max_hp": 100,
                "state": "alive",
                "target_id": null
            }"#,
        )
        .expect("parse snapshot without guild_name");
        assert_eq!(unguilded.guild_name, None);

        let guilded: EntitySnapshot = serde_json::from_str(
            r#"{
                "entity_id": 3,
                "position": { "x": 0.0, "y": 0.0, "z": 0.0 },
                "yaw": 0.0,
                "speed": 0.0,
                "hp": 100,
                "max_hp": 100,
                "state": "alive",
                "target_id": null,
                "guild_name": "Silver Wardens"
            }"#,
        )
        .expect("parse snapshot with guild_name");
        assert_eq!(guilded.guild_name.as_deref(), Some("Silver Wardens"));

        for code in [
            "player_not_found",
            "not_in_guild",
            "already_in_guild",
            "guild_name_taken",
            "invalid_guild_name",
            "insufficient_guild_rank",
            "already_friends",
            "not_friends",
            "cannot_target_self",
            "insufficient_gold",
        ] {
            let raw = format!(r#"{{ "type": "Error", "code": "{code}", "message": "x" }}"#);
            let parsed: ServerMessage = serde_json::from_str(&raw)
                .unwrap_or_else(|e| panic!("failed to parse v0.9 error {raw}: {e}"));
            assert!(matches!(parsed, ServerMessage::Error { .. }));
        }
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
    #[test]
    fn trade_and_mail_messages_encode_with_expected_zone_epoch_rules() {
        let trade_confirm = ClientMessage::TradeConfirm {
            trade_id: 7,
            revision: 3,
            request_id: "tc-1".to_string(),
        };
        assert!(client_message_requires_zone_epoch(&trade_confirm));
        let framed = encode_client_message_with_epoch(&trade_confirm, 4).unwrap();
        let val: serde_json::Value = serde_json::from_slice(&framed[4..]).unwrap();
        assert_eq!(val["type"], "TradeConfirm");
        assert_eq!(val["zone_epoch"], 4);
        assert_eq!(val["request_id"], "tc-1");

        let mail_send = ClientMessage::MailSend {
            recipient_name: "Bob".to_string(),
            subject: "Hi".to_string(),
            body: "Loot".to_string(),
            items: vec![EconomyItemEntry {
                item_id: "minor_healing_potion".to_string(),
                quantity: 2,
            }],
            gold: 25,
            request_id: "ms-1".to_string(),
        };
        assert!(client_message_requires_zone_epoch(&mail_send));
        let framed = encode_client_message_with_epoch(&mail_send, 2).unwrap();
        let val: serde_json::Value = serde_json::from_slice(&framed[4..]).unwrap();
        assert_eq!(val["type"], "MailSend");
        assert_eq!(val["zone_epoch"], 2);
        assert_eq!(val["items"][0]["quantity"], 2);

        let mail_block = ClientMessage::MailBlock {
            character_name: "Spammer".to_string(),
            request_id: Some("mb-1".to_string()),
        };
        assert!(!client_message_requires_zone_epoch(&mail_block));
        let framed = encode_client_message_with_epoch(&mail_block, 2).unwrap();
        let val: serde_json::Value = serde_json::from_slice(&framed[4..]).unwrap();
        assert!(val.get("zone_epoch").is_none());
    }

    #[test]
    fn mail_block_list_roundtrips_without_zone_epoch() {
        for blocked_characters in [
            vec![],
            vec!["AmySender".to_string(), "ZedSender".to_string()],
        ] {
            let msg = ServerMessage::MailBlockList {
                blocked_characters: blocked_characters.clone(),
            };
            let encoded = serde_json::to_vec(&msg).unwrap();
            let framed = encode_frame(&encoded).unwrap();
            let decoded: ServerMessage = serde_json::from_slice(&framed[4..]).unwrap();
            assert_eq!(decoded, msg);
            let val: serde_json::Value = serde_json::from_slice(&framed[4..]).unwrap();
            assert_eq!(
                val,
                serde_json::json!({
                    "type": "MailBlockList",
                    "blocked_characters": blocked_characters
                })
            );
            assert_eq!(server_transfer_epoch(&decoded), None);
        }
    }
}
