//! Isolated Zone Simulation actor (ADR-0001).
//!
//! Owns `WorldState` and the fixed 20 Hz tick loop (`TICK_DT = 0.05 s`).
//! Communicates with the Gateway exclusively through typed bounded channels
//! (`ZoneCommand` in, `ServerMessage` outbound channels out), persists
//! character state asynchronously through `CharacterStore` off the tick loop,
//! and never touches sockets directly.

mod ai_talk;
#[cfg(test)]
mod asset_trade_tests;
mod assets;
pub mod collision_check;
#[cfg(test)]
mod collision_tests;
mod deferred;
mod economy_worker;
mod mail;
pub mod party;
mod save_barrier;
mod trade;

use self::party::{PartyManager, PartyRemovalOutcome};
use crate::collision::{Body, CollisionWorld};
use crate::config::{current_local_time_hours, WorldClockConfig};
use crate::crafting::{all_recipe_defs, lookup_recipe};
use crate::items::{compute_character_stats, lookup_item, roll_mob_loot, ItemKind};
use crate::persistence::{
    CharacterRecord, CharacterSocialProfile, CharacterStore, GuildCreateError, PersistedGuildRow,
};
use crate::protocol::{
    normalize_yaw, validate_chat_text, validate_guild_motd, validate_guild_name, xp_to_next,
    zone_name, BagSlotEntry, CharacterAppearance, CharacterClass, CharacterStats, CombatEventKind,
    DespawnReason, EconomyItemEntry, EntityKind, EntityPosture, EntitySnapshot, EntityState,
    EquipSlot, EquipmentLoadout, ErrorCode, FriendEntry, GuildInfo, GuildMemberInfo, GuildRank,
    LootDespawnReason, LootItem, MoveInputData, PartyMemberSnapshot, QuestStatus, ResourceType,
    ServerMessage, StatusEffectSnapshot, Vec3, WorldObjectEntry, WorldObjectKind,
    ABILITY_ARCANE_BARRAGE, ABILITY_ARCANE_BARRIER, ABILITY_BLESSING_OF_LIGHT, ABILITY_FIREBALL,
    ABILITY_FLASH_HEAL, ABILITY_FROST_NOVA, ABILITY_HEROIC_STRIKE, ABILITY_HOLY_BURN,
    ABILITY_NPC_ATTACK, ABILITY_SECOND_WIND, ABILITY_SHIELD_WALL, ABILITY_SMITE, ABILITY_WHIRLWIND,
    ARCHETYPE_ASHEN_STALKER, ARCHETYPE_GUARD, ARCHETYPE_HOLLOW_RAVAGER, ARCHETYPE_MOSSBACK_GOLEM,
    ARCHETYPE_PLAYER, ARCHETYPE_QUEST_GIVER, ARCHETYPE_TIMBER_WOLF, ARCHETYPE_TRAINING_DUMMY,
    ARCHETYPE_VENDOR, ARCHETYPE_WILD_BOAR, AUTOSAVE_INTERVAL_TICKS, BACKPEDAL_SPEED, BAG_CAPACITY,
    CONSUMABLE_COOLDOWN_TICKS, CRAFT_INTERACT_RANGE, DOOR_AUTO_CLOSE_TICKS, DOOR_INTERACT_RANGE,
    EFFECT_ARCANE_BARRIER, EFFECT_BLESSED, EFFECT_BURNING, EFFECT_FROZEN, EFFECT_SHIELD_WALL,
    GCD_MS, GCD_TICKS, GUILD_CREATE_COST_GOLD, GUILD_INVITE_TIMEOUT_SECS,
    GUILD_INVITE_TIMEOUT_TICKS, HARVEST_INTERACT_RANGE, HARVEST_RESPAWN_TICKS, INTERACT_RANGE,
    LOOT_DESPAWN_TICKS, LOOT_ID_BASE, LOOT_OWNER_EXCLUSIVITY_TICKS, LOOT_PICKUP_RANGE,
    MAILBOX_INTERACT_RANGE, MAX_FRIENDS, MAX_GOLD, MAX_GUILD_MEMBERS, MAX_RESOURCE,
    MAX_VENDOR_QUANTITY, NPC_AGGRO_RADIUS, NPC_ENTITY_ID_BASE, NPC_LEASH_RADIUS, NPC_LEASH_SPEED,
    NPC_MELEE_RANGE, NPC_PATROL_SPEED, OUT_OF_COMBAT_DELAY_TICKS, PARTY_SHARE_RANGE,
    PARTY_SYNC_INTERVAL_TICKS, PARTY_XP_BONUS_PER_MEMBER_PCT, PLAYER_RESPAWN_TICKS,
    PORTAL_COOLDOWN_TICKS, PORTAL_INTERACT_RANGE, PORTAL_Z1_TO_Z2, PORTAL_Z1_TO_Z3,
    PORTAL_Z2_TO_Z1, PORTAL_Z2_TO_Z3, PORTAL_Z3_TO_Z1, PORTAL_Z3_TO_Z2, REGEN_INTERVAL_TICKS,
    RUN_SPEED, SEAT_INTERACT_RANGE, SPAWN_OFFSET_MAX_RADIUS, STARTER_ZONE_ID, STATION_ALCHEMY,
    STATION_BLACKSMITHING, TICK_DT, TICK_INTERVAL_MS, TICK_RATE_HZ,
    TRAINING_DUMMY_REGEN_DELAY_TICKS, WALK_SPEED, WORLD_OBJECT_ID_BASE,
    WORLD_TIME_SYNC_INTERVAL_TICKS, ZONE_2_ID, ZONE_3_ID, ZONE_MAX_X, ZONE_MAX_Z, ZONE_MIN_X,
    ZONE_MIN_Z,
};
use crate::quests::{
    build_quest_sync_entries, lookup_quest, PersistedQuestState, QuestObjectiveKind, QUEST_CATALOG,
};
use crate::terrain::{FlatTerrain, HeightmapTerrain, TerrainSampler};
use std::collections::{BTreeMap, HashMap, VecDeque};
use std::f32::consts::TAU;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Arc;
use std::time::Duration;
use tokio::sync::{mpsc, oneshot, watch};
use tokio::time::MissedTickBehavior;
use tracing::{debug, info, warn};

/// Commands sent from the Gateway layer into a Zone worker.
pub enum ZoneCommand {
    /// Carries an echo-only correlation ID for a player inventory command.
    WithInventoryRequestId {
        entity_id: u64,
        request_id: String,
        inner: Box<ZoneCommand>,
    },
    /// Registers the gateway connection for an entity so the loading-gate
    /// timeout can disconnect it.
    RegisterConnection {
        entity_id: u64,
        connection: Arc<crate::session::SessionConnection>,
    },
    Join {
        entity_id: u64,
        name: String,
        record: Box<CharacterRecord>,
        is_new_character: bool,
        outbound: mpsc::Sender<ServerMessage>,
        reply: oneshot::Sender<Result<(), &'static str>>,
    },
    /// Ensures no live entity or pending failed-save barrier exists for
    /// `character_id` before the gateway loads the character from SQLite (`#208`, `ADR-0023 §3.3`).
    EnsureSaveBarrierCleared {
        character_id: i64,
        reply: oneshot::Sender<Result<(), &'static str>>,
    },
    MoveInput {
        entity_id: u64,
        input: MoveInputData,
    },
    TargetSelect {
        entity_id: u64,
        target_id: Option<u64>,
    },
    AbilityUse {
        entity_id: u64,
        ability_id: String,
        target_id: Option<u64>,
    },
    LootPickup {
        entity_id: u64,
        loot_id: u64,
    },
    ItemEquip {
        entity_id: u64,
        bag_slot: u8,
    },
    ItemUnequip {
        entity_id: u64,
        equip_slot: String,
    },
    ItemUse {
        entity_id: u64,
        bag_slot: u8,
    },
    ItemDrop {
        entity_id: u64,
        bag_slot: u8,
    },
    QuestAccept {
        entity_id: u64,
        npc_entity_id: u64,
        quest_id: String,
    },
    QuestAbandon {
        entity_id: u64,
        quest_id: String,
    },
    QuestTurnIn {
        entity_id: u64,
        npc_entity_id: u64,
        quest_id: String,
    },
    VendorCatalogRequest {
        entity_id: u64,
        npc_entity_id: u64,
    },
    VendorBuy {
        entity_id: u64,
        npc_entity_id: u64,
        item_id: String,
        quantity: u32,
        request_id: String,
    },
    VendorSell {
        entity_id: u64,
        npc_entity_id: u64,
        bag_slot: u8,
        quantity: u32,
        request_id: String,
    },
    TradeRequest {
        entity_id: u64,
        target_entity_id: u64,
    },
    TradeRespond {
        entity_id: u64,
        trade_id: u64,
        accept: bool,
    },
    TradeSetOffer {
        entity_id: u64,
        trade_id: u64,
        items: Vec<EconomyItemEntry>,
        gold: u32,
    },
    TradeConfirm {
        entity_id: u64,
        trade_id: u64,
        revision: u64,
        request_id: String,
    },
    TradeCancel {
        entity_id: u64,
        trade_id: u64,
    },
    MailList {
        entity_id: u64,
        page: u32,
    },
    MailRead {
        entity_id: u64,
        mail_id: i64,
    },
    MailSend {
        entity_id: u64,
        recipient_name: String,
        subject: String,
        body: String,
        items: Vec<EconomyItemEntry>,
        gold: u32,
        request_id: String,
    },
    MailClaim {
        entity_id: u64,
        mail_id: i64,
        request_id: String,
    },
    MailReturn {
        entity_id: u64,
        mail_id: i64,
        request_id: String,
    },
    MailDelete {
        entity_id: u64,
        mail_id: i64,
        request_id: String,
    },
    MailBlock {
        entity_id: u64,
        character_name: String,
        blocked: bool,
        request_id: Option<String>,
    },
    PortalUse {
        entity_id: u64,
        portal_id: String,
    },
    ZoneTransferReady {
        entity_id: u64,
        transfer_epoch: u64,
    },
    /// Routes `CharacterDelete` through `ZoneManager` so it never races with
    /// an active session or pending save barrier (ADR-0023 §9).
    DeleteCharacter {
        account_id: i64,
        character_id: i64,
        reply: oneshot::Sender<
            Result<crate::persistence::CharacterDeleteResult, crate::persistence::PersistenceError>,
        >,
    },
    /// Wraps a gameplay command with a client-supplied top-level `zone_epoch`
    /// to reject stale-epoch requests with `stale_state` (ADR-0023 §8.3).
    WithEpoch {
        entity_id: u64,
        zone_epoch: u64,
        inner: Box<ZoneCommand>,
    },
    WorldObjectInteract {
        entity_id: u64,
        object_id: u64,
    },
    EmoteSit {
        entity_id: u64,
    },
    PartyInvite {
        entity_id: u64,
        target_name: String,
    },
    PartyInviteResponse {
        entity_id: u64,
        invite_id: u64,
        accept: bool,
    },
    PartyLeave {
        entity_id: u64,
    },
    PartyKick {
        entity_id: u64,
        target_character_id: i64,
    },
    WhisperSend {
        entity_id: u64,
        target_name: String,
        message: String,
    },
    FriendAdd {
        entity_id: u64,
        target_name: String,
    },
    FriendRemove {
        entity_id: u64,
        target_name: String,
    },
    FriendListRequest {
        entity_id: u64,
    },
    GuildCreate {
        entity_id: u64,
        name: String,
    },
    GuildInvite {
        entity_id: u64,
        target_name: String,
    },
    GuildInviteResponse {
        entity_id: u64,
        guild_id: i64,
        accept: bool,
    },
    GuildLeave {
        entity_id: u64,
    },
    GuildKick {
        entity_id: u64,
        target_name: String,
    },
    GuildPromote {
        entity_id: u64,
        target_name: String,
        rank: GuildRank,
    },
    GuildSetMotd {
        entity_id: u64,
        motd: String,
    },
    GuildDisband {
        entity_id: u64,
    },
    CraftRequest {
        entity_id: u64,
        station_object_id: u64,
        recipe_id: String,
    },
    Chat {
        entity_id: u64,
        channel: String,
        text: String,
    },
    /// Finished reply from the AI NPC service task (ADR-0021).
    AiNpcReply(crate::ai_npc::TalkReply),
    Leave {
        entity_id: u64,
        reason: DespawnReason,
        reply: Option<oneshot::Sender<Result<(), &'static str>>>,
    },
    /// Removes the player and registers a final-save barrier in the same step.
    /// Replies once the barrier exists; the save itself continues in the background.
    LeaveInBackground {
        entity_id: u64,
        reason: DespawnReason,
        registered: oneshot::Sender<Result<(), &'static str>>,
    },
}

impl ZoneCommand {
    fn into_leave_mode(self) -> (Self, bool) {
        match self {
            Self::LeaveInBackground {
                entity_id,
                reason,
                registered,
            } => (
                Self::Leave {
                    entity_id,
                    reason,
                    reply: Some(registered),
                },
                true,
            ),
            other => (other, false),
        }
    }
}

/// Sender that attaches the client's epoch to every gameplay command.
#[derive(Clone)]
struct ZoneSender {
    inner: mpsc::Sender<ZoneCommand>,
    epoch: Option<(u64, u64)>,
    inventory_request_id: Option<String>,
}

impl From<mpsc::Sender<ZoneCommand>> for ZoneSender {
    fn from(inner: mpsc::Sender<ZoneCommand>) -> Self {
        Self {
            inner,
            epoch: None,
            inventory_request_id: None,
        }
    }
}

impl ZoneSender {
    #[allow(clippy::result_large_err)]
    async fn send(&self, cmd: ZoneCommand) -> Result<(), mpsc::error::SendError<ZoneCommand>> {
        let pass_through = matches!(
            cmd,
            ZoneCommand::Join { .. }
                | ZoneCommand::EnsureSaveBarrierCleared { .. }
                | ZoneCommand::DeleteCharacter { .. }
                | ZoneCommand::ZoneTransferReady { .. }
                | ZoneCommand::AiNpcReply(_)
                | ZoneCommand::Leave { .. }
                | ZoneCommand::LeaveInBackground { .. }
                | ZoneCommand::WithEpoch { .. }
        );
        let cmd = match self.inventory_request_id.as_ref() {
            Some(request_id) => {
                let unwrapped = match &cmd {
                    ZoneCommand::WithEpoch { inner, .. } => inner.as_ref(),
                    other => other,
                };
                let entity_id = match unwrapped {
                    ZoneCommand::LootPickup { entity_id, .. }
                    | ZoneCommand::ItemEquip { entity_id, .. }
                    | ZoneCommand::ItemUnequip { entity_id, .. }
                    | ZoneCommand::ItemUse { entity_id, .. }
                    | ZoneCommand::ItemDrop { entity_id, .. }
                    | ZoneCommand::WorldObjectInteract { entity_id, .. }
                    | ZoneCommand::CraftRequest { entity_id, .. }
                    | ZoneCommand::QuestTurnIn { entity_id, .. } => Some(*entity_id),
                    _ => None,
                };
                match entity_id {
                    Some(entity_id) => match cmd {
                        ZoneCommand::WithEpoch {
                            entity_id: epoch_entity,
                            zone_epoch,
                            inner,
                        } => ZoneCommand::WithEpoch {
                            entity_id: epoch_entity,
                            zone_epoch,
                            inner: Box::new(ZoneCommand::WithInventoryRequestId {
                                entity_id,
                                request_id: request_id.clone(),
                                inner,
                            }),
                        },
                        other => ZoneCommand::WithInventoryRequestId {
                            entity_id,
                            request_id: request_id.clone(),
                            inner: Box::new(other),
                        },
                    },
                    None => cmd,
                }
            }
            None => cmd,
        };
        let cmd = match self.epoch {
            Some((entity_id, zone_epoch)) if !pass_through => ZoneCommand::WithEpoch {
                entity_id,
                zone_epoch,
                inner: Box::new(cmd),
            },
            _ => cmd,
        };
        self.inner.send(cmd).await
    }
}

/// Cloneable handle used by the Gateway to talk to a Zone worker.
#[derive(Clone)]
pub struct ZoneHandle {
    zone_id: u32,
    tx: ZoneSender,
    current_tick: Arc<AtomicU64>,
    voice: Option<crate::ai_npc::voice::VoiceService>,
}

impl ZoneHandle {
    /// Returns a handle that checks the supplied epoch before applying gameplay commands.
    pub fn with_client_epoch(&self, entity_id: u64, zone_epoch: u64) -> Self {
        let mut scoped = self.clone();
        scoped.tx.epoch = Some((entity_id, zone_epoch));
        scoped
    }

    pub fn with_inventory_request_id(mut self, request_id: Option<String>) -> Self {
        self.tx.inventory_request_id = request_id;
        self
    }

    pub fn zone_id(&self) -> u32 {
        self.zone_id
    }

    /// Creates the low-priority voice lane for a connection, if voice is on.
    pub fn voice_lane(
        &self,
        outbound: &mpsc::Sender<ServerMessage>,
    ) -> Option<crate::ai_npc::voice::LaneGuard> {
        self.voice.as_ref().map(|v| v.attach(outbound))
    }

    pub fn current_tick(&self) -> u64 {
        self.current_tick.load(Ordering::Relaxed)
    }

    pub async fn register_connection(
        &self,
        entity_id: u64,
        connection: Arc<crate::session::SessionConnection>,
    ) {
        let _ = self
            .tx
            .send(ZoneCommand::RegisterConnection {
                entity_id,
                connection,
            })
            .await;
    }

    pub async fn join(
        &self,
        entity_id: u64,
        name: String,
        record: CharacterRecord,
        is_new_character: bool,
        outbound: mpsc::Sender<ServerMessage>,
    ) -> Result<(), &'static str> {
        let (reply_tx, reply_rx) = oneshot::channel();
        self.tx
            .send(ZoneCommand::Join {
                entity_id,
                name,
                record: Box::new(record),
                is_new_character,
                outbound,
                reply: reply_tx,
            })
            .await
            .map_err(|_| "zone channel closed")?;
        reply_rx.await.map_err(|_| "zone join reply dropped")?
    }

    /// Test proxy that forwards commands to this zone and rejects one join
    /// when `fail_next_join` is set.
    #[cfg(test)]
    pub(crate) fn with_join_failure_proxy(
        &self,
        fail_next_join: Arc<std::sync::atomic::AtomicBool>,
    ) -> ZoneHandle {
        let (tx, mut rx) = mpsc::channel::<ZoneCommand>(1024);
        let inner = self.clone();
        tokio::spawn(async move {
            while let Some(cmd) = rx.recv().await {
                match cmd {
                    ZoneCommand::Join { reply, .. }
                        if fail_next_join.swap(false, Ordering::SeqCst) =>
                    {
                        let _ = reply.send(Err("injected zone join failure"));
                    }
                    other => {
                        if inner.tx.send(other).await.is_err() {
                            break;
                        }
                    }
                }
            }
        });
        ZoneHandle {
            zone_id: self.zone_id,
            tx: tx.into(),
            current_tick: Arc::clone(&self.current_tick),
            voice: None,
        }
    }

    /// Blocks until any pending final-save barrier for `character_id` has been
    /// retried and committed, and confirms no live entity exists for the character.
    pub async fn ensure_save_barrier_cleared(&self, character_id: i64) -> Result<(), &'static str> {
        let (reply_tx, reply_rx) = oneshot::channel();
        self.tx
            .send(ZoneCommand::EnsureSaveBarrierCleared {
                character_id,
                reply: reply_tx,
            })
            .await
            .map_err(|_| "zone channel closed")?;
        reply_rx.await.map_err(|_| "save barrier reply dropped")?
    }

    pub async fn send_move_input(&self, entity_id: u64, input: MoveInputData) {
        if self
            .tx
            .send(ZoneCommand::MoveInput { entity_id, input })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward MoveInput: zone closed");
        }
    }

    pub async fn send_target_select(&self, entity_id: u64, target_id: Option<u64>) {
        if self
            .tx
            .send(ZoneCommand::TargetSelect {
                entity_id,
                target_id,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward TargetSelect: zone closed");
        }
    }

    pub async fn send_ability_use(
        &self,
        entity_id: u64,
        ability_id: String,
        target_id: Option<u64>,
    ) {
        if self
            .tx
            .send(ZoneCommand::AbilityUse {
                entity_id,
                ability_id,
                target_id,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward AbilityUse: zone closed");
        }
    }

    pub async fn send_loot_pickup(&self, entity_id: u64, loot_id: u64) {
        if self
            .tx
            .send(ZoneCommand::LootPickup { entity_id, loot_id })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward LootPickup: zone closed");
        }
    }

    pub async fn send_item_equip(&self, entity_id: u64, bag_slot: u8) {
        if self
            .tx
            .send(ZoneCommand::ItemEquip {
                entity_id,
                bag_slot,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward ItemEquip: zone closed");
        }
    }

    pub async fn send_item_unequip(&self, entity_id: u64, equip_slot: String) {
        if self
            .tx
            .send(ZoneCommand::ItemUnequip {
                entity_id,
                equip_slot,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward ItemUnequip: zone closed");
        }
    }

    pub async fn send_item_use(&self, entity_id: u64, bag_slot: u8) {
        if self
            .tx
            .send(ZoneCommand::ItemUse {
                entity_id,
                bag_slot,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward ItemUse: zone closed");
        }
    }

    pub async fn send_item_drop(&self, entity_id: u64, bag_slot: u8) {
        if self
            .tx
            .send(ZoneCommand::ItemDrop {
                entity_id,
                bag_slot,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward ItemDrop: zone closed");
        }
    }

    pub async fn send_quest_accept(&self, entity_id: u64, npc_entity_id: u64, quest_id: String) {
        if self
            .tx
            .send(ZoneCommand::QuestAccept {
                entity_id,
                npc_entity_id,
                quest_id,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward QuestAccept: zone closed");
        }
    }

    pub async fn send_quest_abandon(&self, entity_id: u64, quest_id: String) {
        if self
            .tx
            .send(ZoneCommand::QuestAbandon {
                entity_id,
                quest_id,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward QuestAbandon: zone closed");
        }
    }

    pub async fn send_quest_turn_in(&self, entity_id: u64, npc_entity_id: u64, quest_id: String) {
        if self
            .tx
            .send(ZoneCommand::QuestTurnIn {
                entity_id,
                npc_entity_id,
                quest_id,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward QuestTurnIn: zone closed");
        }
    }

    pub async fn send_vendor_catalog_request(&self, entity_id: u64, npc_entity_id: u64) {
        if self
            .tx
            .send(ZoneCommand::VendorCatalogRequest {
                entity_id,
                npc_entity_id,
            })
            .await
            .is_err()
        {
            warn!(
                entity_id,
                "failed to forward VendorCatalogRequest: zone closed"
            );
        }
    }

    pub async fn send_vendor_buy(
        &self,
        entity_id: u64,
        npc_entity_id: u64,
        item_id: String,
        quantity: u32,
        request_id: String,
    ) {
        if self
            .tx
            .send(ZoneCommand::VendorBuy {
                entity_id,
                npc_entity_id,
                item_id,
                quantity,
                request_id,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward VendorBuy: zone closed");
        }
    }

    pub async fn send_vendor_sell(
        &self,
        entity_id: u64,
        npc_entity_id: u64,
        bag_slot: u8,
        quantity: u32,
        request_id: String,
    ) {
        if self
            .tx
            .send(ZoneCommand::VendorSell {
                entity_id,
                npc_entity_id,
                bag_slot,
                quantity,
                request_id,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward VendorSell: zone closed");
        }
    }

    pub async fn send_mail_block(
        &self,
        entity_id: u64,
        character_name: String,
        blocked: bool,
        request_id: Option<String>,
    ) {
        if self
            .tx
            .send(ZoneCommand::MailBlock {
                entity_id,
                character_name,
                blocked,
                request_id,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward MailBlock: zone closed");
        }
    }

    pub async fn send_zone_transfer_ready(&self, entity_id: u64, transfer_epoch: u64) {
        if self
            .tx
            .send(ZoneCommand::ZoneTransferReady {
                entity_id,
                transfer_epoch,
            })
            .await
            .is_err()
        {
            warn!(
                entity_id,
                "failed to forward ZoneTransferReady: zone closed"
            );
        }
    }

    pub async fn delete_character(
        &self,
        account_id: i64,
        character_id: i64,
    ) -> Result<crate::persistence::CharacterDeleteResult, crate::persistence::PersistenceError>
    {
        let (tx, rx) = oneshot::channel();
        if self
            .tx
            .send(ZoneCommand::DeleteCharacter {
                account_id,
                character_id,
                reply: tx,
            })
            .await
            .is_err()
        {
            return Err(crate::persistence::PersistenceError::Join(
                "zone manager closed".into(),
            ));
        }
        rx.await.map_err(|_| {
            crate::persistence::PersistenceError::Join("zone manager dropped delete reply".into())
        })?
    }

    pub async fn send_with_epoch(&self, entity_id: u64, zone_epoch: u64, inner: ZoneCommand) {
        if self
            .tx
            .send(ZoneCommand::WithEpoch {
                entity_id,
                zone_epoch,
                inner: Box::new(inner),
            })
            .await
            .is_err()
        {
            warn!(
                entity_id,
                "failed to forward epoch-checked command: zone closed"
            );
        }
    }

    pub async fn send_portal_use(&self, entity_id: u64, portal_id: String) {
        if self
            .tx
            .send(ZoneCommand::PortalUse {
                entity_id,
                portal_id,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward PortalUse: zone closed");
        }
    }

    pub async fn send_world_object_interact(&self, entity_id: u64, object_id: u64) {
        if self
            .tx
            .send(ZoneCommand::WorldObjectInteract {
                entity_id,
                object_id,
            })
            .await
            .is_err()
        {
            warn!(
                entity_id,
                "failed to forward WorldObjectInteract: zone closed"
            );
        }
    }

    pub async fn send_emote_sit(&self, entity_id: u64) {
        if self
            .tx
            .send(ZoneCommand::EmoteSit { entity_id })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward EmoteSit: zone closed");
        }
    }

    pub async fn send_party_invite(&self, entity_id: u64, target_name: String) {
        if self
            .tx
            .send(ZoneCommand::PartyInvite {
                entity_id,
                target_name,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward PartyInvite: zone closed");
        }
    }

    pub async fn send_party_invite_response(&self, entity_id: u64, invite_id: u64, accept: bool) {
        if self
            .tx
            .send(ZoneCommand::PartyInviteResponse {
                entity_id,
                invite_id,
                accept,
            })
            .await
            .is_err()
        {
            warn!(
                entity_id,
                "failed to forward PartyInviteResponse: zone closed"
            );
        }
    }

    pub async fn send_party_leave(&self, entity_id: u64) {
        if self
            .tx
            .send(ZoneCommand::PartyLeave { entity_id })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward PartyLeave: zone closed");
        }
    }

    pub async fn send_party_kick(&self, entity_id: u64, target_character_id: i64) {
        if self
            .tx
            .send(ZoneCommand::PartyKick {
                entity_id,
                target_character_id,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward PartyKick: zone closed");
        }
    }

    pub async fn send_whisper(&self, entity_id: u64, target_name: String, message: String) {
        if self
            .tx
            .send(ZoneCommand::WhisperSend {
                entity_id,
                target_name,
                message,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward WhisperSend: zone closed");
        }
    }

    pub async fn send_friend_add(&self, entity_id: u64, target_name: String) {
        if self
            .tx
            .send(ZoneCommand::FriendAdd {
                entity_id,
                target_name,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward FriendAdd: zone closed");
        }
    }

    pub async fn send_friend_remove(&self, entity_id: u64, target_name: String) {
        if self
            .tx
            .send(ZoneCommand::FriendRemove {
                entity_id,
                target_name,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward FriendRemove: zone closed");
        }
    }

    pub async fn send_friend_list_request(&self, entity_id: u64) {
        if self
            .tx
            .send(ZoneCommand::FriendListRequest { entity_id })
            .await
            .is_err()
        {
            warn!(
                entity_id,
                "failed to forward FriendListRequest: zone closed"
            );
        }
    }

    pub async fn send_guild_create(&self, entity_id: u64, name: String) {
        if self
            .tx
            .send(ZoneCommand::GuildCreate { entity_id, name })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward GuildCreate: zone closed");
        }
    }

    pub async fn send_guild_invite(&self, entity_id: u64, target_name: String) {
        if self
            .tx
            .send(ZoneCommand::GuildInvite {
                entity_id,
                target_name,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward GuildInvite: zone closed");
        }
    }

    pub async fn send_guild_invite_response(&self, entity_id: u64, guild_id: i64, accept: bool) {
        if self
            .tx
            .send(ZoneCommand::GuildInviteResponse {
                entity_id,
                guild_id,
                accept,
            })
            .await
            .is_err()
        {
            warn!(
                entity_id,
                "failed to forward GuildInviteResponse: zone closed"
            );
        }
    }

    pub async fn send_guild_leave(&self, entity_id: u64) {
        if self
            .tx
            .send(ZoneCommand::GuildLeave { entity_id })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward GuildLeave: zone closed");
        }
    }

    pub async fn send_guild_kick(&self, entity_id: u64, target_name: String) {
        if self
            .tx
            .send(ZoneCommand::GuildKick {
                entity_id,
                target_name,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward GuildKick: zone closed");
        }
    }

    pub async fn send_guild_promote(&self, entity_id: u64, target_name: String, rank: GuildRank) {
        if self
            .tx
            .send(ZoneCommand::GuildPromote {
                entity_id,
                target_name,
                rank,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward GuildPromote: zone closed");
        }
    }

    pub async fn send_guild_set_motd(&self, entity_id: u64, motd: String) {
        if self
            .tx
            .send(ZoneCommand::GuildSetMotd { entity_id, motd })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward GuildSetMotd: zone closed");
        }
    }

    pub async fn send_guild_disband(&self, entity_id: u64) {
        if self
            .tx
            .send(ZoneCommand::GuildDisband { entity_id })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward GuildDisband: zone closed");
        }
    }

    pub async fn send_craft_request(
        &self,
        entity_id: u64,
        station_object_id: u64,
        recipe_id: String,
    ) {
        if self
            .tx
            .send(ZoneCommand::CraftRequest {
                entity_id,
                station_object_id,
                recipe_id,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward CraftRequest: zone closed");
        }
    }

    pub async fn send_chat(&self, entity_id: u64, channel: String, text: String) {
        if self
            .tx
            .send(ZoneCommand::Chat {
                entity_id,
                channel,
                text,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward Chat: zone closed");
        }
    }

    /// Removes the player from the zone, commits their final `CharacterRecord`
    /// (recording a save barrier on failure), and waits for acknowledgment before
    /// returning (`#208`, `ADR-0023 §3.3`).
    pub async fn leave_and_commit(
        &self,
        entity_id: u64,
        reason: DespawnReason,
    ) -> Result<(), &'static str> {
        let (reply_tx, reply_rx) = oneshot::channel();
        self.tx
            .send(ZoneCommand::Leave {
                entity_id,
                reason,
                reply: Some(reply_tx),
            })
            .await
            .map_err(|_| "zone channel closed")?;
        reply_rx.await.map_err(|_| "zone leave reply dropped")?
    }

    pub async fn leave(&self, entity_id: u64, reason: DespawnReason) {
        let _ = self.leave_and_commit(entity_id, reason).await;
    }

    /// Removes the player and returns as soon as the final-save barrier is
    /// registered. The gateway can then release the account session immediately.
    pub async fn leave_and_save_in_background(
        &self,
        entity_id: u64,
        reason: DespawnReason,
    ) -> Result<(), &'static str> {
        let (reply_tx, reply_rx) = oneshot::channel();
        self.tx
            .send(ZoneCommand::LeaveInBackground {
                entity_id,
                reason,
                registered: reply_tx,
            })
            .await
            .map_err(|_| "zone channel closed")?;
        reply_rx.await.map_err(|_| "zone leave reply dropped")?
    }
}

/// Active timed buff, debuff, DoT, or HoT on an entity (`ADR-0006`).
#[derive(Debug, Clone)]
struct ActiveEffect {
    id: &'static str,
    remaining_ticks: u64,
    tick_interval: u64,
    next_tick_in: u64,
    source_entity_id: u64,
    tick_amount: u32,
}

impl ActiveEffect {
    fn to_snapshot(&self) -> StatusEffectSnapshot {
        StatusEffectSnapshot {
            id: self.id.to_string(),
            remaining_ms: (self.remaining_ticks * TICK_INTERVAL_MS) as u32,
        }
    }
}

fn apply_or_refresh_effect(effects: &mut Vec<ActiveEffect>, next: ActiveEffect) {
    if let Some(existing) = effects.iter_mut().find(|e| e.id == next.id) {
        existing.remaining_ticks = next.remaining_ticks;
        existing.tick_interval = next.tick_interval;
        existing.next_tick_in = next.next_tick_in;
        existing.source_entity_id = next.source_entity_id;
        existing.tick_amount = next.tick_amount;
    } else {
        effects.push(next);
    }
}

/// Single occupied slot in a player's 16-slot bag.
#[derive(Debug, Clone, PartialEq, Eq)]
struct BagSlot {
    item_id: String,
    quantity: u32,
}

/// Authoritative world loot drop spawned on hostile NPC death (`ADR-0008`).
#[derive(Debug, Clone)]
struct WorldLoot {
    loot_id: u64,
    owner_entity_id: u64,
    position: Vec3,
    gold: u32,
    items: Vec<LootItem>,
    exclusive_until_tick: u64,
    expires_at_tick: u64,
}

impl WorldLoot {
    fn to_spawn_message(&self, zone_epoch: u64) -> ServerMessage {
        ServerMessage::LootSpawn {
            zone_epoch,
            loot_id: self.loot_id,
            owner_entity_id: self.owner_entity_id,
            position: self.position,
            gold: self.gold,
            items: self.items.clone(),
        }
    }
}

/// Authoritative interactive world object inside a zone (`ADR-0018`, Protocol v8).
#[derive(Debug, Clone)]
struct WorldObject {
    object_id: u64,
    kind: WorldObjectKind,
    template_id: &'static str,
    name: &'static str,
    position: Vec3,
    yaw: f32,
    state: &'static str,
    occupied_by: Option<u64>,
    harvest_item_id: Option<&'static str>,
    station_kind: Option<&'static str>,
    reset_at_tick: u64,
}

impl WorldObject {
    fn to_entry(&self) -> WorldObjectEntry {
        WorldObjectEntry {
            object_id: self.object_id,
            kind: self.kind,
            template_id: self.template_id.to_string(),
            name: self.name.to_string(),
            position: self.position,
            yaw: self.yaw,
            state: self.state.to_string(),
            occupied_by: self.occupied_by,
            station_kind: self.station_kind.map(str::to_string),
        }
    }
}

/// Deferred NPC kill record resolved inline with optional party sharing (`ADR-0018`).
#[derive(Debug, Clone)]
struct NpcKillRecord {
    killer_entity_id: u64,
    npc_entity_id: u64,
    archetype: &'static str,
    position: Vec3,
    xp_reward: u32,
}

/// Maximum number of queued `MoveInput` frames buffered per player (150 ms jitter buffer at 20 Hz).
const MAX_PENDING_MOVE_INPUTS: usize = 3;
/// Maximum number of queued `MoveInput` frames simulated in a single 50 ms server tick
/// to absorb TCP/Wi-Fi packet coalescing without rubber-banding.
const MAX_MOVE_INPUTS_PER_TICK: usize = 3;
/// 30 s at 20 Hz to acknowledge a zone transfer (ADR-0023 §8.3 step 7).
const ZONE_LOADING_TIMEOUT_TICKS: u64 = 600;
/// Fixed-point token-bucket scale for per-tick movement credits (1 step = 5 credits).
const MOVE_CREDIT_SCALE: u8 = 5;
/// Movement credits accrued per 20 Hz server tick (6/5 = 1.2 steps/tick = 24 steps/sec max).
const MOVE_CREDIT_REFILL_PER_TICK: u8 = 6;
/// Maximum burst movement credits (15/5 = 3 steps) so 2–3 coalesced jitter packets drain in one tick.
const MAX_MOVE_CREDITS: u8 = MAX_MOVE_INPUTS_PER_TICK as u8 * MOVE_CREDIT_SCALE;
/// Sliding window length (in 20 Hz ticks = 1.0 s) for movement rate limiting.
const MOVE_RATE_WINDOW_TICKS: u64 = 20;
/// Maximum movement steps allowed per player within `MOVE_RATE_WINDOW_TICKS` (20 Hz nominal + 20% jitter headroom).
const MAX_MOVE_STEPS_PER_WINDOW: usize = 24;

/// Authoritative per-player state inside a zone.
#[derive(Debug)]
struct ZonePlayer {
    entity_id: u64,
    character_id: i64,
    account_id: i64,
    name: String,
    class_id: CharacterClass,
    appearance: CharacterAppearance,
    position: Vec3,
    yaw: f32,
    speed: f32,
    hp: u32,
    max_hp: u32,
    resource: u32,
    max_resource: u32,
    level: u32,
    xp: u32,
    state: EntityState,
    posture: EntityPosture,
    seated_object_id: Option<u64>,
    target_id: Option<u64>,
    last_processed_seq: u32,
    pending_inputs: VecDeque<MoveInputData>,
    move_credits: u8,
    move_input_overflowed: bool,
    recent_move_step_ticks: VecDeque<u64>,
    cooldowns: HashMap<&'static str, u64>,
    gcd_ready_at_tick: u64,
    effects: Vec<ActiveEffect>,
    assets: assets::PlayerAssets,
    quests: BTreeMap<String, PersistedQuestState>,
    bonus_hp: u32,
    bonus_power: u32,
    bonus_armor: u32,
    consumable_ready_at_tick: u64,
    /// Food heal-over-time still to deliver (HP) and HP per second (Kingsmarket food).
    food_hot_remaining: u32,
    food_hot_per_sec: u32,
    last_combat_tick: u64,
    respawn_at_tick: u64,
    guild_id: Option<i64>,
    guild_name: Option<String>,
    zone_epoch: u64,
    dirty: deferred::DirtyState,
    outbound: mpsc::Sender<ServerMessage>,
    /// Manager tick by which `ZoneTransferReady` must arrive after a transfer.
    loading_deadline_tick: Option<u64>,
    /// Position before the movement step that entered the other zone's half.
    border_source_pos: Option<Vec3>,
}

/// Gold and bag snapshot used to compute a trade before it is committed.
struct TradeState {
    gold: u32,
    bag: [Option<BagSlot>; BAG_CAPACITY],
}

impl TradeState {
    fn try_add_item(&mut self, item_id: &str, mut quantity: u32) -> u32 {
        let Some(def) = lookup_item(item_id) else {
            return quantity;
        };
        let max_stack = def.max_stack.max(1);

        // 1. Top up existing partial stacks of the same item.
        if max_stack > 1 {
            for slot in &mut self.bag {
                if quantity == 0 {
                    break;
                }
                if let Some(existing) = slot.as_mut() {
                    if existing.item_id == def.id && existing.quantity < max_stack {
                        let space = max_stack - existing.quantity;
                        let add = quantity.min(space);
                        existing.quantity += add;
                        quantity -= add;
                    }
                }
            }
        }

        // 2. Fill lowest empty slots.
        for slot in &mut self.bag {
            if quantity == 0 {
                break;
            }
            if slot.is_none() {
                let add = quantity.min(max_stack);
                *slot = Some(BagSlot {
                    item_id: def.id.to_string(),
                    quantity: add,
                });
                quantity -= add;
            }
        }

        quantity
    }

    fn count_item(&self, item_id: &str) -> u32 {
        self.bag
            .iter()
            .filter_map(|s| s.as_ref())
            .filter(|s| s.item_id == item_id)
            .fold(0u32, |acc, s| acc.saturating_add(s.quantity))
    }

    /// Removes `quantity` units of `item_id` from bag slots in ascending slot order
    /// (ADR-0023 §3.4). Returns `false` without mutating if fewer units exist.
    fn try_remove_item(&mut self, item_id: &str, mut quantity: u32) -> bool {
        if self.count_item(item_id) < quantity {
            return false;
        }
        for slot in &mut self.bag {
            if quantity == 0 {
                break;
            }
            if let Some(existing) = slot.as_mut() {
                if existing.item_id == item_id {
                    let take = quantity.min(existing.quantity);
                    existing.quantity -= take;
                    quantity -= take;
                    if existing.quantity == 0 {
                        *slot = None;
                    }
                }
            }
        }
        true
    }

    fn to_record_like(&self, player: &ZonePlayer, zone_id: u32) -> CharacterRecord {
        let mut rec = player.to_character_record(zone_id);
        rec.gold = self.gold;
        rec.bag = self
            .bag
            .iter()
            .enumerate()
            .filter_map(|(idx, slot)| {
                slot.as_ref().map(|s| BagSlotEntry {
                    slot: idx as u8,
                    item_id: s.item_id.clone(),
                    quantity: s.quantity,
                })
            })
            .collect();
        rec
    }
}

impl ZonePlayer {
    fn is_in_combat(&self, tick: u64) -> bool {
        self.last_combat_tick != 0 && tick < self.last_combat_tick + OUT_OF_COMBAT_DELAY_TICKS
    }

    fn count_item(&self, item_id: &str) -> u32 {
        self.assets
            .bag()
            .iter()
            .filter_map(|s| s.as_ref())
            .filter(|s| s.item_id == item_id)
            .fold(0u32, |acc, s| acc.saturating_add(s.quantity))
    }

    fn clone_trade_state(&self) -> TradeState {
        TradeState {
            gold: self.assets.gold(),
            bag: self.assets.bag().clone(),
        }
    }

    fn bag_entries(&self) -> Vec<BagSlotEntry> {
        self.assets
            .bag()
            .iter()
            .enumerate()
            .filter_map(|(idx, slot)| {
                slot.as_ref().map(|s| BagSlotEntry {
                    slot: idx as u8,
                    item_id: s.item_id.clone(),
                    quantity: s.quantity,
                })
            })
            .collect()
    }

    fn stats(&self) -> CharacterStats {
        CharacterStats {
            max_hp: self.max_hp,
            bonus_hp: self.bonus_hp,
            bonus_power: self.bonus_power,
            bonus_armor: self.bonus_armor,
        }
    }

    fn recompute_stats(&mut self) {
        let stats = compute_character_stats(self.class_id, self.level, self.assets.equipment());
        self.bonus_hp = stats.bonus_hp;
        self.bonus_power = stats.bonus_power;
        self.bonus_armor = stats.bonus_armor;
        self.max_hp = stats.max_hp;
        if self.hp > self.max_hp {
            self.hp = self.max_hp;
        }
    }

    fn send_inventory_sync(&self) {
        let _ = self.outbound.try_send(ServerMessage::InventorySync {
            gold: self.assets.gold(),
            bag_capacity: BAG_CAPACITY as u8,
            bag: self.bag_entries(),
            equipment: self.assets.equipment().clone(),
            stats: self.stats(),
        });
    }

    fn send_quest_sync(&self) {
        let _ = self.outbound.try_send(ServerMessage::QuestSync {
            quests: build_quest_sync_entries(&self.quests),
        });
    }

    /// Atomic dry-run check verifying whether all `(item_id, quantity)` pairs fit
    /// into the player's bag without mutating `self.assets.bag()`.
    fn can_fit_items(&self, items: &[(&str, u32)]) -> bool {
        let mut simulated = self.assets.bag().clone();
        for &(item_id, mut quantity) in items {
            if quantity == 0 {
                continue;
            }
            let Some(def) = lookup_item(item_id) else {
                return false;
            };
            let max_stack = def.max_stack.max(1);
            if max_stack > 1 {
                for slot in &mut simulated {
                    if quantity == 0 {
                        break;
                    }
                    if let Some(existing) = slot.as_mut() {
                        if existing.item_id == def.id && existing.quantity < max_stack {
                            let space = max_stack - existing.quantity;
                            let add = quantity.min(space);
                            existing.quantity += add;
                            quantity -= add;
                        }
                    }
                }
            }
            for slot in &mut simulated {
                if quantity == 0 {
                    break;
                }
                if slot.is_none() {
                    let add = quantity.min(max_stack);
                    *slot = Some(BagSlot {
                        item_id: def.id.to_string(),
                        quantity: add,
                    });
                    quantity -= add;
                }
            }
            if quantity > 0 {
                return false;
            }
        }
        true
    }

    /// Atomically verifies reagents and post-consumption bag capacity on a cloned
    /// bag without mutating `self.assets.bag()`, returning the post-craft bag (`ADR-0023 §3.2`).
    fn simulate_craft_items(
        &self,
        inputs: &[(&str, u32)],
        output_item_id: &str,
        output_quantity: u32,
    ) -> Result<[Option<BagSlot>; BAG_CAPACITY], ErrorCode> {
        let Some(out_def) = lookup_item(output_item_id) else {
            return Err(ErrorCode::RecipeNotFound);
        };
        let mut simulated = self.assets.bag().clone();

        for &(item_id, mut needed) in inputs {
            let have: u32 = simulated
                .iter()
                .filter_map(|s| s.as_ref())
                .filter(|s| s.item_id == item_id)
                .map(|s| s.quantity)
                .sum();
            if have < needed {
                return Err(ErrorCode::MissingReagents);
            }
            for slot in &mut simulated {
                if needed == 0 {
                    break;
                }
                let mut clear = false;
                if let Some(existing) = slot.as_mut() {
                    if existing.item_id == item_id {
                        let take = existing.quantity.min(needed);
                        existing.quantity -= take;
                        needed -= take;
                        if existing.quantity == 0 {
                            clear = true;
                        }
                    }
                }
                if clear {
                    *slot = None;
                }
            }
        }

        let mut remaining = output_quantity;
        let max_stack = out_def.max_stack.max(1);
        if max_stack > 1 {
            for slot in &mut simulated {
                if remaining == 0 {
                    break;
                }
                if let Some(existing) = slot.as_mut() {
                    if existing.item_id == out_def.id && existing.quantity < max_stack {
                        let add = remaining.min(max_stack - existing.quantity);
                        existing.quantity += add;
                        remaining -= add;
                    }
                }
            }
        }
        for slot in &mut simulated {
            if remaining == 0 {
                break;
            }
            if slot.is_none() {
                let add = remaining.min(max_stack);
                *slot = Some(BagSlot {
                    item_id: out_def.id.to_string(),
                    quantity: add,
                });
                remaining -= add;
            }
        }
        if remaining > 0 {
            return Err(ErrorCode::InventoryFull);
        }

        Ok(simulated)
    }

    fn to_character_record(&self, zone_id: u32) -> CharacterRecord {
        CharacterRecord {
            id: self.character_id,
            account_id: self.account_id,
            name: self.name.clone(),
            class_id: self.class_id,
            zone_id,
            pos_x: self.position.x,
            pos_y: self.position.y,
            pos_z: self.position.z,
            yaw: self.yaw,
            hp: self.hp,
            max_hp: self.max_hp,
            level: self.level,
            xp: self.xp,
            appearance: self.appearance,
            gold: self.assets.gold(),
            bag: self.bag_entries(),
            equipment: self.assets.equipment().clone(),
            quests: self.quests.clone(),
        }
    }

    fn to_snapshot(&self) -> EntitySnapshot {
        EntitySnapshot {
            entity_id: self.entity_id,
            position: self.position,
            yaw: self.yaw,
            speed: self.speed,
            hp: self.hp,
            max_hp: self.max_hp,
            resource: self.resource,
            max_resource: self.max_resource,
            state: self.state,
            posture: self.posture,
            target_id: self.target_id,
            effects: self.effects.iter().map(ActiveEffect::to_snapshot).collect(),
            guild_name: self.guild_name.clone(),
        }
    }

    fn has_effect(&self, id: &str) -> bool {
        self.effects.iter().any(|e| e.id == id)
    }

    /// Applies flat `bonus_armor` first (`max(1)`), then active damage-reduction buffs
    /// (`shield_wall` 50%, `arcane_barrier` 35%), using integer floor and minimum 1 damage (`ADR-0008`).
    fn mitigate_damage(&self, raw_damage: u32) -> u32 {
        if raw_damage == 0 {
            return 0;
        }
        let after_armor = raw_damage.saturating_sub(self.bonus_armor).max(1);
        let mitigated = if self.has_effect(EFFECT_SHIELD_WALL) {
            (after_armor * 50) / 100
        } else if self.has_effect(EFFECT_ARCANE_BARRIER) {
            (after_armor * 65) / 100
        } else {
            after_armor
        };
        mitigated.max(1)
    }
}

/// NPC AI state machine.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum NpcAiState {
    Idle,
    Chasing,
    Leashing,
    Dead,
}

/// Authoritative NPC state inside a zone.
#[derive(Debug, Clone)]
struct ZoneNpc {
    entity_id: u64,
    archetype: &'static str,
    name: &'static str,
    home_position: Vec3,
    position: Vec3,
    yaw: f32,
    speed: f32,
    move_speed: f32,
    hp: u32,
    max_hp: u32,
    level: u32,
    melee_damage: u32,
    attack_interval_ticks: u64,
    respawn_ticks: u64,
    xp_reward: u32,
    passive: bool,
    state: EntityState,
    ai: NpcAiState,
    target_id: Option<u64>,
    next_attack_tick: u64,
    last_hit_tick: u64,
    respawn_at_tick: u64,
    effects: Vec<ActiveEffect>,
    patrol_waypoints: Vec<Vec3>,
    patrol_index: usize,
    patrol_pause_until_tick: u64,
    patrol_pause_ticks: u64,
}

impl ZoneNpc {
    fn is_friendly(&self) -> bool {
        self.archetype == ARCHETYPE_QUEST_GIVER
            || self.archetype == ARCHETYPE_VENDOR
            || self.archetype == ARCHETYPE_GUARD
    }

    fn has_effect(&self, id: &str) -> bool {
        self.effects.iter().any(|e| e.id == id)
    }

    fn to_snapshot(&self) -> EntitySnapshot {
        EntitySnapshot {
            entity_id: self.entity_id,
            position: self.position,
            yaw: self.yaw,
            speed: self.speed,
            hp: self.hp,
            max_hp: self.max_hp,
            resource: 0,
            max_resource: 0,
            state: self.state,
            posture: EntityPosture::Standing,
            target_id: self.target_id,
            effects: self.effects.iter().map(ActiveEffect::to_snapshot).collect(),
            guild_name: None,
        }
    }

    fn to_spawn_message(&self, zone_epoch: u64) -> ServerMessage {
        ServerMessage::Spawn {
            zone_epoch,
            entity_id: self.entity_id,
            kind: EntityKind::Npc,
            archetype: self.archetype.to_string(),
            name: self.name.to_string(),
            class_id: None,
            appearance: None,
            position: self.position,
            yaw: self.yaw,
            hp: self.hp,
            max_hp: self.max_hp,
            resource_type: None,
            resource: None,
            max_resource: None,
            level: self.level,
            state: self.state,
            equipment: None,
        }
    }
}

/// Targeting mode for Milestone 5 class abilities (`protocol/messages.md` v0.4).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum AbilityTargetMode {
    HostileSingle,
    HostileAoe,
    SelfOnly,
    FriendlySingle,
}

/// Authoritative Milestone 5 ability specification (`ADR-0006`).
#[derive(Debug, Clone, Copy)]
struct AbilitySpec {
    id: &'static str,
    class_id: CharacterClass,
    mode: AbilityTargetMode,
    range: f32,
    cooldown_ms: u64,
    cooldown_ticks: u64,
    resource_cost: u32,
    resource_gain: u32,
}

fn lookup_ability(class_id: CharacterClass, id: &str) -> Option<AbilitySpec> {
    let spec = match id {
        ABILITY_HEROIC_STRIKE => AbilitySpec {
            id: ABILITY_HEROIC_STRIKE,
            class_id: CharacterClass::Warrior,
            mode: AbilityTargetMode::HostileSingle,
            range: 3.5,
            cooldown_ms: 1500,
            cooldown_ticks: 30,
            resource_cost: 0,
            resource_gain: 20,
        },
        ABILITY_WHIRLWIND => AbilitySpec {
            id: ABILITY_WHIRLWIND,
            class_id: CharacterClass::Warrior,
            mode: AbilityTargetMode::HostileAoe,
            range: 5.0,
            cooldown_ms: 5000,
            cooldown_ticks: 100,
            resource_cost: 30,
            resource_gain: 0,
        },
        ABILITY_SHIELD_WALL => AbilitySpec {
            id: ABILITY_SHIELD_WALL,
            class_id: CharacterClass::Warrior,
            mode: AbilityTargetMode::SelfOnly,
            range: 0.0,
            cooldown_ms: 15000,
            cooldown_ticks: 300,
            resource_cost: 20,
            resource_gain: 0,
        },
        ABILITY_SECOND_WIND => AbilitySpec {
            id: ABILITY_SECOND_WIND,
            class_id: CharacterClass::Warrior,
            mode: AbilityTargetMode::SelfOnly,
            range: 0.0,
            cooldown_ms: 12000,
            cooldown_ticks: 240,
            resource_cost: 0,
            resource_gain: 15,
        },
        ABILITY_FIREBALL => AbilitySpec {
            id: ABILITY_FIREBALL,
            class_id: CharacterClass::Mage,
            mode: AbilityTargetMode::HostileSingle,
            range: 22.0,
            cooldown_ms: 2000,
            cooldown_ticks: 40,
            resource_cost: 15,
            resource_gain: 0,
        },
        ABILITY_FROST_NOVA => AbilitySpec {
            id: ABILITY_FROST_NOVA,
            class_id: CharacterClass::Mage,
            mode: AbilityTargetMode::HostileAoe,
            range: 6.0,
            cooldown_ms: 10000,
            cooldown_ticks: 200,
            resource_cost: 25,
            resource_gain: 0,
        },
        ABILITY_ARCANE_BARRAGE => AbilitySpec {
            id: ABILITY_ARCANE_BARRAGE,
            class_id: CharacterClass::Mage,
            mode: AbilityTargetMode::HostileSingle,
            range: 20.0,
            cooldown_ms: 4000,
            cooldown_ticks: 80,
            resource_cost: 20,
            resource_gain: 0,
        },
        ABILITY_ARCANE_BARRIER => AbilitySpec {
            id: ABILITY_ARCANE_BARRIER,
            class_id: CharacterClass::Mage,
            mode: AbilityTargetMode::SelfOnly,
            range: 0.0,
            cooldown_ms: 12000,
            cooldown_ticks: 240,
            resource_cost: 20,
            resource_gain: 0,
        },
        ABILITY_SMITE => AbilitySpec {
            id: ABILITY_SMITE,
            class_id: CharacterClass::Cleric,
            mode: AbilityTargetMode::HostileSingle,
            range: 18.0,
            cooldown_ms: 1800,
            cooldown_ticks: 36,
            resource_cost: 12,
            resource_gain: 0,
        },
        ABILITY_HOLY_BURN => AbilitySpec {
            id: ABILITY_HOLY_BURN,
            class_id: CharacterClass::Cleric,
            mode: AbilityTargetMode::HostileSingle,
            range: 18.0,
            cooldown_ms: 6000,
            cooldown_ticks: 120,
            resource_cost: 20,
            resource_gain: 0,
        },
        ABILITY_FLASH_HEAL => AbilitySpec {
            id: ABILITY_FLASH_HEAL,
            class_id: CharacterClass::Cleric,
            mode: AbilityTargetMode::FriendlySingle,
            range: 20.0,
            cooldown_ms: 3000,
            cooldown_ticks: 60,
            resource_cost: 20,
            resource_gain: 0,
        },
        ABILITY_BLESSING_OF_LIGHT => AbilitySpec {
            id: ABILITY_BLESSING_OF_LIGHT,
            class_id: CharacterClass::Cleric,
            mode: AbilityTargetMode::FriendlySingle,
            range: 20.0,
            cooldown_ms: 10000,
            cooldown_ticks: 200,
            resource_cost: 25,
            resource_gain: 0,
        },
        _ => return None,
    };
    if spec.class_id == class_id {
        Some(spec)
    } else {
        None
    }
}

fn ability_amount(ability_id: &str, level: u32) -> u32 {
    let bonus = level.saturating_sub(1);
    match ability_id {
        ABILITY_HEROIC_STRIKE => 18 + bonus * 3,
        ABILITY_WHIRLWIND => 20 + bonus * 3,
        ABILITY_SECOND_WIND => 30 + bonus * 6,
        ABILITY_FIREBALL => 22 + bonus * 4,
        ABILITY_FROST_NOVA => 10 + bonus * 2,
        ABILITY_ARCANE_BARRAGE => 26 + bonus * 4,
        ABILITY_ARCANE_BARRIER => 15 + bonus * 3,
        ABILITY_SMITE => 16 + bonus * 3,
        ABILITY_HOLY_BURN => 8 + bonus * 2,
        ABILITY_FLASH_HEAL => 35 + bonus * 6,
        _ => 0,
    }
}

fn periodic_tick_amount(effect_id: &str, level: u32) -> u32 {
    let bonus = level.saturating_sub(1);
    match effect_id {
        EFFECT_BURNING => 6 + bonus * 2,
        EFFECT_BLESSED => 8 + bonus * 2,
        _ => 0,
    }
}

/// Scales a base tick count by `respawn_scale` (at least 1 tick).
pub fn scale_ticks(base_ticks: u64, respawn_scale: f32) -> u64 {
    let scale = if respawn_scale.is_finite() {
        respawn_scale.max(0.01)
    } else {
        1.0
    };
    ((base_ticks as f32) * scale).round().max(1.0) as u64
}

/// Builds the deterministic Milestone 2 starter zone NPC roster.
fn build_starter_npcs(respawn_scale: f32, terrain: &dyn TerrainSampler) -> BTreeMap<u64, ZoneNpc> {
    let at = |x: f32, z: f32| Vec3::new(x, terrain.height_at(x, z), z);
    let wolf_respawn = scale_ticks(300, respawn_scale); // 15 s
    let boar_respawn = scale_ticks(400, respawn_scale); // 20 s

    let specs = vec![
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE,
            archetype: ARCHETYPE_TRAINING_DUMMY,
            name: "Training Dummy",
            home_position: at(8.0, -8.0),
            position: at(8.0, -8.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 0.0,
            hp: 200,
            max_hp: 200,
            level: 1,
            melee_damage: 0,
            attack_interval_ticks: 0,
            respawn_ticks: 0,
            xp_reward: 0,
            passive: true,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 1,
            archetype: ARCHETYPE_TIMBER_WOLF,
            name: "Timber Wolf",
            home_position: at(20.0, -20.0),
            position: at(20.0, -20.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 5.0,
            hp: 60,
            max_hp: 60,
            level: 1,
            melee_damage: 8,
            attack_interval_ticks: 40, // 2000 ms
            respawn_ticks: wolf_respawn,
            xp_reward: 35,
            passive: false,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 2,
            archetype: ARCHETYPE_TIMBER_WOLF,
            name: "Timber Wolf",
            home_position: at(-22.0, -18.0),
            position: at(-22.0, -18.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 5.0,
            hp: 60,
            max_hp: 60,
            level: 1,
            melee_damage: 8,
            attack_interval_ticks: 40,
            respawn_ticks: wolf_respawn,
            xp_reward: 35,
            passive: false,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 3,
            archetype: ARCHETYPE_TIMBER_WOLF,
            name: "Timber Wolf",
            home_position: at(15.0, 24.0),
            position: at(15.0, 24.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 5.0,
            hp: 60,
            max_hp: 60,
            level: 1,
            melee_damage: 8,
            attack_interval_ticks: 40,
            respawn_ticks: wolf_respawn,
            xp_reward: 35,
            passive: false,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 4,
            archetype: ARCHETYPE_WILD_BOAR,
            name: "Wild Boar",
            home_position: at(-28.0, 22.0),
            position: at(-28.0, 22.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 4.5,
            hp: 90,
            max_hp: 90,
            level: 2,
            melee_damage: 11,
            attack_interval_ticks: 44, // 2200 ms
            respawn_ticks: boar_respawn,
            xp_reward: 50,
            passive: false,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 5,
            archetype: ARCHETYPE_WILD_BOAR,
            name: "Wild Boar",
            home_position: at(32.0, -30.0),
            position: at(32.0, -30.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 4.5,
            hp: 90,
            max_hp: 90,
            level: 2,
            melee_damage: 11,
            attack_interval_ticks: 44,
            respawn_ticks: boar_respawn,
            xp_reward: 50,
            passive: false,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 6,
            archetype: ARCHETYPE_QUEST_GIVER,
            name: "Captain Aldric",
            home_position: at(-4.5, -3.5),
            position: at(-4.5, -3.5),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 0.0,
            hp: 500,
            max_hp: 500,
            level: 10,
            melee_damage: 0,
            attack_interval_ticks: 0,
            respawn_ticks: 0,
            xp_reward: 0,
            passive: true,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 7,
            archetype: ARCHETYPE_VENDOR,
            name: "Merchant Mara",
            home_position: at(4.5, -3.5),
            position: at(4.5, -3.5),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 0.0,
            hp: 500,
            max_hp: 500,
            level: 10,
            melee_damage: 0,
            attack_interval_ticks: 0,
            respawn_ticks: 0,
            xp_reward: 0,
            passive: true,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
    ];

    // Sanctuary Guard Rowan: friendly roaming patrol loop around the Zone 1 hub (`ADR-0018`).
    // M19.1 (ADR-0022): runs outside the hub props and the Training Dummy.
    let rowan_loop = vec![
        at(-10.5, -11.0),
        at(10.5, -11.0),
        at(10.5, 6.0),
        at(-10.5, 6.0),
    ];
    let mut specs = specs;
    // Assign deterministic <= 8 m idle patrol loops to Zone 1 Timber Wolves & Wild Boars.
    for npc in &mut specs {
        if npc.archetype == ARCHETYPE_TIMBER_WOLF || npc.archetype == ARCHETYPE_WILD_BOAR {
            let h = npc.home_position;
            npc.patrol_waypoints = vec![
                at(h.x + 5.0, h.z),
                at(h.x, h.z + 5.0),
                at(h.x - 5.0, h.z),
                at(h.x, h.z - 5.0),
            ];
            npc.patrol_pause_until_tick = 40; // 2 s initial pause before roaming
            npc.patrol_pause_ticks = 60; // 3 s waypoint pause
        }
    }
    specs.push(ZoneNpc {
        entity_id: NPC_ENTITY_ID_BASE + 8,
        archetype: ARCHETYPE_GUARD,
        name: "Sanctuary Guard Rowan",
        home_position: rowan_loop[0],
        position: rowan_loop[0],
        yaw: 0.0,
        speed: 0.0,
        move_speed: NPC_PATROL_SPEED,
        hp: 500,
        max_hp: 500,
        level: 10,
        melee_damage: 0,
        attack_interval_ticks: 0,
        respawn_ticks: 0,
        xp_reward: 0,
        passive: true,
        state: EntityState::Alive,
        ai: NpcAiState::Idle,
        target_id: None,
        next_attack_tick: 0,
        last_hit_tick: 0,
        respawn_at_tick: 0,
        effects: Vec::new(),
        patrol_waypoints: rowan_loop,
        patrol_index: 1,
        patrol_pause_until_tick: 0,
        patrol_pause_ticks: 80, // 4 s pause at each waypoint
    });

    specs.into_iter().map(|n| (n.entity_id, n)).collect()
}

/// Deterministic spawn position within 2.0 m of origin so simultaneous new logins
/// do not overlap directly on top of one another.
pub fn spawn_position_for_entity(entity_id: u64) -> Vec3 {
    if entity_id <= 1 {
        return Vec3::ZERO;
    }
    let angle = ((entity_id.wrapping_mul(137)) % 360) as f32 * (TAU / 360.0);
    let radius = 0.8 + ((entity_id % 4) as f32) * 0.35;
    let clamped_r = radius.min(SPAWN_OFFSET_MAX_RADIUS);
    Vec3::new(clamped_r * angle.cos(), 0.0, clamped_r * angle.sin())
}

/// Authoritative Godot Y-up movement step for a single 50 ms (`TICK_DT`) tick on flat ground.
pub fn step_movement(position: &mut Vec3, yaw: &mut f32, speed: &mut f32, input: &MoveInputData) {
    step_movement_on_terrain(position, yaw, speed, input, &FlatTerrain);
}

/// Authoritative Godot Y-up movement step for a single 50 ms (`TICK_DT`) tick,
/// snapping `position.y` to `terrain.height_at(x, z)` (ADR-0004).
pub fn step_movement_on_terrain(
    position: &mut Vec3,
    yaw: &mut f32,
    speed: &mut f32,
    input: &MoveInputData,
    terrain: &dyn TerrainSampler,
) {
    step_movement_inner(position, yaw, speed, input, terrain, None, None);
}

/// Like [`step_movement_on_terrain`], resolving the move against prop
/// colliders (ADR-0022, `protocol/collision.md`).
pub fn step_movement_with_collision(
    position: &mut Vec3,
    yaw: &mut f32,
    speed: &mut f32,
    input: &MoveInputData,
    terrain: &dyn TerrainSampler,
    collision: &CollisionWorld,
) {
    step_movement_inner(position, yaw, speed, input, terrain, Some(collision), None);
}

/// Player movement inside `zone_id`, also constrained to the core plus the
/// zone's walkable corridor halves (ADR-0023 §8.2).
#[allow(clippy::too_many_arguments)]
pub fn step_player_movement(
    position: &mut Vec3,
    yaw: &mut f32,
    speed: &mut f32,
    input: &MoveInputData,
    terrain: &dyn TerrainSampler,
    collision: &CollisionWorld,
    zone_id: u32,
) {
    step_movement_inner(
        position,
        yaw,
        speed,
        input,
        terrain,
        Some(collision),
        Some(zone_id),
    );
}

fn step_movement_inner(
    position: &mut Vec3,
    yaw: &mut f32,
    speed: &mut f32,
    input: &MoveInputData,
    terrain: &dyn TerrainSampler,
    collision: Option<&CollisionWorld>,
    zone_id: Option<u32>,
) {
    *yaw = normalize_yaw(input.yaw);

    let f = input.forward as f32;
    let s = input.strafe as f32;

    if input.forward == 0 && input.strafe == 0 {
        *speed = 0.0;
        position.y = terrain.height_at(position.x, position.z);
        return;
    }

    let allowed_speed = if !input.run {
        WALK_SPEED
    } else if input.forward == -1 {
        BACKPEDAL_SPEED
    } else {
        RUN_SPEED
    };

    let (local_f, local_s) = if input.forward != 0 && input.strafe != 0 {
        let inv_sqrt2 = std::f32::consts::FRAC_1_SQRT_2;
        (f * inv_sqrt2, s * inv_sqrt2)
    } else {
        (f, s)
    };

    let sin_y = yaw.sin();
    let cos_y = yaw.cos();
    let dir_x = -sin_y * local_f + cos_y * local_s;
    let dir_z = -cos_y * local_f - sin_y * local_s;

    let step = allowed_speed * TICK_DT;
    let prev_x = position.x;
    let prev_z = position.z;

    let (dx, dz) = (dir_x * step, dir_z * step);
    let (nx, nz) = match collision {
        Some(c) => resolve_move(c, *position, dx, dz, Body::PLAYER, terrain),
        None => (prev_x + dx, prev_z + dz),
    };
    match zone_id {
        Some(zone) => {
            let (cx, cz) = crate::zone_links::zone_links().constrain_move(
                zone,
                (prev_x as f64, prev_z as f64),
                (nx as f64, nz as f64),
            );
            position.x = cx as f32;
            position.z = cz as f32;
        }
        None => {
            position.x = nx.clamp(ZONE_MIN_X, ZONE_MAX_X);
            position.z = nz.clamp(ZONE_MIN_Z, ZONE_MAX_Z);
        }
    }
    position.y = terrain.height_at(position.x, position.z);

    let actual_dist = (position.x - prev_x).hypot(position.z - prev_z);
    *speed = actual_dist / TICK_DT;
}

/// Computes Godot Y-up yaw facing from `from` toward `to` (`yaw = 0` faces `-Z`).
fn yaw_towards(from: Vec3, to: Vec3) -> f32 {
    let dx = to.x - from.x;
    let dz = to.z - from.z;
    normalize_yaw((-dx).atan2(-dz))
}

/// Steps a position linearly toward `goal` by at most `max_step`, stopping at `stop_dist`.
fn step_towards(
    pos: &mut Vec3,
    goal: Vec3,
    max_step: f32,
    stop_dist: f32,
    terrain: &dyn TerrainSampler,
) -> f32 {
    let dx = goal.x - pos.x;
    let dz = goal.z - pos.z;
    let dist = dx.hypot(dz);
    if dist <= stop_dist + 1e-4 {
        return 0.0;
    }
    let travel = (dist - stop_dist).min(max_step);
    let nx = dx / dist;
    let nz = dz / dist;
    pos.x = (pos.x + nx * travel).clamp(ZONE_MIN_X, ZONE_MAX_X);
    pos.z = (pos.z + nz * travel).clamp(ZONE_MIN_Z, ZONE_MAX_Z);
    pos.y = terrain.height_at(pos.x, pos.z);
    travel / TICK_DT
}

/// Resolves a displacement, keeping the exact `f32` result when unobstructed.
fn resolve_move(
    c: &CollisionWorld,
    pos: Vec3,
    dx: f32,
    dz: f32,
    body: Body,
    terrain: &dyn TerrainSampler,
) -> (f32, f32) {
    let p = (pos.x as f64, pos.z as f64);
    let d = (dx as f64, dz as f64);
    // Ground height at f32 precision, as stored in `position.y`.
    let ground = |x: f64, z: f64| f64::from(terrain.height_at(x as f32, z as f32));
    let out = c.resolve_on_ground(p, pos.y as f64, d, body, Some(&ground));
    if out == (p.0 + d.0, p.1 + d.1) {
        (pos.x + dx, pos.z + dz)
    } else {
        (out.0 as f32, out.1 as f32)
    }
}

/// Pushes a mover out of any collider it stands in. Returns whether it moved.
fn push_out_of_colliders(
    c: &CollisionWorld,
    pos: &mut Vec3,
    body: Body,
    terrain: &dyn TerrainSampler,
    zone_id: u32,
) -> bool {
    let p = (pos.x as f64, pos.z as f64);
    let out = c.push_out(p, pos.y as f64, body);
    if out == p {
        return false;
    }
    let (cx, cz) = crate::zone_links::zone_links().clamp_saved(zone_id, out.0, out.1);
    pos.x = cx as f32;
    pos.z = cz as f32;
    pos.y = terrain.height_at(pos.x, pos.z);
    true
}

/// [`step_towards`] for NPCs, resolved against colliders.
fn step_npc_towards(
    pos: &mut Vec3,
    goal: Vec3,
    max_step: f32,
    stop_dist: f32,
    terrain: &dyn TerrainSampler,
    collision: &CollisionWorld,
) -> f32 {
    let start = *pos;
    let speed = step_towards(pos, goal, max_step, stop_dist, terrain);
    if speed == 0.0 || collision.is_empty() {
        return speed;
    }
    let (dx, dz) = (pos.x - start.x, pos.z - start.z);
    let (nx, nz) = resolve_move(collision, start, dx, dz, Body::NPC, terrain);
    if nx == start.x + dx && nz == start.z + dz {
        return speed;
    }
    *pos = Vec3::new(nx, terrain.height_at(nx, nz), nz);
    start.planar_distance(*pos) / TICK_DT
}

/// Ticks a leashing NPC may stay blocked before it is returned home.
const LEASH_STUCK_TICKS: u32 = 60;

/// Builds the canonical Zone 2 ("Ashenwood Hollow", L3–L5) NPC roster (ADR-0015).
fn build_zone_2_npcs(respawn_scale: f32, terrain: &dyn TerrainSampler) -> BTreeMap<u64, ZoneNpc> {
    let at = |x: f32, z: f32| Vec3::new(x, terrain.height_at(x, z), z);
    let stalker_respawn = scale_ticks(360, respawn_scale); // 18 s
    let golem_respawn = scale_ticks(480, respawn_scale); // 24 s
    let boss_respawn = scale_ticks(600, respawn_scale); // 30 s

    let specs = vec![
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 100,
            archetype: ARCHETYPE_QUEST_GIVER,
            name: "Ranger Lyra",
            home_position: at(-5.0, -4.0),
            position: at(-5.0, -4.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 0.0,
            hp: 500,
            max_hp: 500,
            level: 10,
            melee_damage: 0,
            attack_interval_ticks: 0,
            respawn_ticks: 0,
            xp_reward: 0,
            passive: true,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 101,
            archetype: ARCHETYPE_VENDOR,
            name: "Quartermaster Bram",
            home_position: at(5.0, -4.0),
            position: at(5.0, -4.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 0.0,
            hp: 500,
            max_hp: 500,
            level: 10,
            melee_damage: 0,
            attack_interval_ticks: 0,
            respawn_ticks: 0,
            xp_reward: 0,
            passive: true,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 102,
            archetype: ARCHETYPE_ASHEN_STALKER,
            name: "Ashen Stalker",
            home_position: at(24.0, -18.0),
            position: at(24.0, -18.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 5.4,
            hp: 130,
            max_hp: 130,
            level: 3,
            melee_damage: 14,
            attack_interval_ticks: 38, // 1900 ms
            respawn_ticks: stalker_respawn,
            xp_reward: 75,
            passive: false,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 103,
            archetype: ARCHETYPE_ASHEN_STALKER,
            name: "Ashen Stalker",
            home_position: at(-26.0, -22.0),
            position: at(-26.0, -22.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 5.4,
            hp: 130,
            max_hp: 130,
            level: 3,
            melee_damage: 14,
            attack_interval_ticks: 38,
            respawn_ticks: stalker_respawn,
            xp_reward: 75,
            passive: false,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 104,
            archetype: ARCHETYPE_ASHEN_STALKER,
            name: "Ashen Stalker",
            home_position: at(18.0, 26.0),
            position: at(18.0, 26.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 5.4,
            hp: 130,
            max_hp: 130,
            level: 3,
            melee_damage: 14,
            attack_interval_ticks: 38,
            respawn_ticks: stalker_respawn,
            xp_reward: 75,
            passive: false,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 105,
            archetype: ARCHETYPE_MOSSBACK_GOLEM,
            name: "Mossback Golem",
            home_position: at(-34.0, 24.0),
            position: at(-34.0, 24.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 4.2,
            hp: 185,
            max_hp: 185,
            level: 4,
            melee_damage: 18,
            attack_interval_ticks: 48, // 2400 ms
            respawn_ticks: golem_respawn,
            xp_reward: 105,
            passive: false,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 106,
            archetype: ARCHETYPE_MOSSBACK_GOLEM,
            name: "Mossback Golem",
            home_position: at(36.0, -32.0),
            position: at(36.0, -32.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 4.2,
            hp: 185,
            max_hp: 185,
            level: 4,
            melee_damage: 18,
            attack_interval_ticks: 48,
            respawn_ticks: golem_respawn,
            xp_reward: 105,
            passive: false,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 107,
            archetype: ARCHETYPE_HOLLOW_RAVAGER,
            name: "Hollow Ravager",
            home_position: at(0.0, -58.0),
            position: at(0.0, -58.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 5.0,
            hp: 290,
            max_hp: 290,
            level: 5,
            melee_damage: 24,
            attack_interval_ticks: 44, // 2200 ms
            respawn_ticks: boss_respawn,
            xp_reward: 180,
            passive: false,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
    ];

    // Outpost Scout Kael: friendly roaming patrol loop around the Zone 2 outpost (`ADR-0018`).
    // M19.1 (ADR-0022): runs outside the outpost props.
    let kael_loop = vec![
        at(-11.0, -10.5),
        at(11.0, -10.5),
        at(11.0, 5.0),
        at(-11.0, 5.0),
    ];
    let mut specs = specs;
    // Assign deterministic <= 8 m idle patrol loops to Zone 2 Ashen Stalkers.
    for npc in &mut specs {
        if npc.archetype == ARCHETYPE_ASHEN_STALKER {
            let h = npc.home_position;
            npc.patrol_waypoints = vec![
                at(h.x + 5.5, h.z),
                at(h.x, h.z + 5.5),
                at(h.x - 5.5, h.z),
                at(h.x, h.z - 5.5),
            ];
            npc.patrol_pause_until_tick = 40;
            npc.patrol_pause_ticks = 60;
        }
    }
    specs.push(ZoneNpc {
        entity_id: NPC_ENTITY_ID_BASE + 108,
        archetype: ARCHETYPE_GUARD,
        name: "Outpost Scout Kael",
        home_position: kael_loop[0],
        position: kael_loop[0],
        yaw: 0.0,
        speed: 0.0,
        move_speed: NPC_PATROL_SPEED,
        hp: 500,
        max_hp: 500,
        level: 10,
        melee_damage: 0,
        attack_interval_ticks: 0,
        respawn_ticks: 0,
        xp_reward: 0,
        passive: true,
        state: EntityState::Alive,
        ai: NpcAiState::Idle,
        target_id: None,
        next_attack_tick: 0,
        last_hit_tick: 0,
        respawn_at_tick: 0,
        effects: Vec::new(),
        patrol_waypoints: kael_loop,
        patrol_index: 1,
        patrol_pause_until_tick: 0,
        patrol_pause_ticks: 80,
    });

    specs.into_iter().map(|n| (n.entity_id, n)).collect()
}

/// Deterministic Zone 1 interactive world objects (`ADR-0018`, Protocol v8).
fn build_zone_1_world_objects(terrain: &dyn TerrainSampler) -> BTreeMap<u64, WorldObject> {
    let at = |x: f32, z: f32| Vec3::new(x, terrain.height_at(x, z), z);
    let specs = vec![
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 1,
            kind: WorldObjectKind::Seat,
            template_id: "sanctuary_bench",
            name: "Sanctuary Bench",
            position: at(-3.0, -7.5),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 2,
            kind: WorldObjectKind::Seat,
            template_id: "campfire_stool",
            name: "Campfire Stool",
            position: at(3.0, -7.5),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 3,
            kind: WorldObjectKind::Seat,
            template_id: "tavern_chair",
            name: "Oak Chair",
            position: at(0.0, -9.0),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 4,
            kind: WorldObjectKind::Door,
            template_id: "sanctuary_gate",
            name: "Sanctuary Gate",
            position: at(0.0, -14.0),
            yaw: 0.0,
            state: "closed",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 5,
            kind: WorldObjectKind::HarvestNode,
            template_id: "silverleaf_herb",
            name: "Silverleaf Herb",
            position: at(-14.0, -12.0),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: Some("silverleaf_herb"),
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 6,
            kind: WorldObjectKind::HarvestNode,
            template_id: "silverleaf_herb",
            name: "Silverleaf Herb",
            position: at(15.0, -16.0),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: Some("silverleaf_herb"),
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 7,
            kind: WorldObjectKind::HarvestNode,
            template_id: "silverleaf_herb",
            name: "Silverleaf Herb",
            position: at(-18.0, 12.0),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: Some("silverleaf_herb"),
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 8,
            kind: WorldObjectKind::CraftingStation,
            template_id: "station_alchemy",
            name: "Sanctuary Alchemy Table",
            position: at(-7.5, -7.0),
            yaw: 0.4,
            state: "ready",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: Some(STATION_ALCHEMY),
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 9,
            kind: WorldObjectKind::CraftingStation,
            template_id: "station_forge",
            name: "Sanctuary Forge",
            position: at(7.5, -7.0),
            yaw: -0.4,
            state: "ready",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: Some(STATION_BLACKSMITHING),
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 10,
            kind: WorldObjectKind::Mailbox,
            template_id: "mailbox",
            name: "Mailbox",
            position: at(0.0, 5.0),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: None,
            reset_at_tick: 0,
        },
    ];
    specs.into_iter().map(|o| (o.object_id, o)).collect()
}

/// Deterministic Zone 2 interactive world objects (`ADR-0018`, Protocol v8).
fn build_zone_2_world_objects(terrain: &dyn TerrainSampler) -> BTreeMap<u64, WorldObject> {
    let at = |x: f32, z: f32| Vec3::new(x, terrain.height_at(x, z), z);
    let specs = vec![
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 101,
            kind: WorldObjectKind::Seat,
            template_id: "outpost_bench",
            name: "Outpost Bench",
            position: at(-3.5, -7.5),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 102,
            kind: WorldObjectKind::Seat,
            template_id: "campfire_stool",
            name: "Camp Stool",
            position: at(3.5, -7.5),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 103,
            kind: WorldObjectKind::Door,
            template_id: "outpost_gate",
            name: "Outpost Gate",
            position: at(0.0, -13.5),
            yaw: 0.0,
            state: "closed",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 104,
            kind: WorldObjectKind::HarvestNode,
            template_id: "ashen_cap_mushroom",
            name: "Ashen Cap Mushroom",
            position: at(-16.0, -14.0),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: Some("ashen_cap_mushroom"),
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 105,
            kind: WorldObjectKind::HarvestNode,
            template_id: "ashen_cap_mushroom",
            name: "Ashen Cap Mushroom",
            position: at(14.0, 12.0),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: Some("ashen_cap_mushroom"),
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 106,
            kind: WorldObjectKind::HarvestNode,
            template_id: "iron_vein",
            name: "Iron Vein",
            position: at(18.0, -10.0),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: Some("iron_ore"),
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 107,
            kind: WorldObjectKind::HarvestNode,
            template_id: "iron_vein",
            name: "Iron Vein",
            position: at(-20.0, 10.0),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: Some("iron_ore"),
            station_kind: None,
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 108,
            kind: WorldObjectKind::CraftingStation,
            template_id: "station_alchemy",
            name: "Outpost Alchemy Table",
            position: at(-8.0, -7.0),
            yaw: 0.3,
            state: "ready",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: Some(STATION_ALCHEMY),
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 109,
            kind: WorldObjectKind::CraftingStation,
            template_id: "station_forge",
            name: "Outpost Forge",
            position: at(8.0, -7.0),
            yaw: -0.3,
            state: "ready",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: Some(STATION_BLACKSMITHING),
            reset_at_tick: 0,
        },
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 110,
            kind: WorldObjectKind::Mailbox,
            template_id: "mailbox",
            name: "Mailbox",
            position: at(-3.0, 3.0),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: None,
            reset_at_tick: 0,
        },
    ];
    specs.into_iter().map(|o| (o.object_id, o)).collect()
}

/// Kingsmarket (Zone 3) player spawn and respawn point `(x, z)`, just inside the
/// south gate (the fountain stands at the origin).
const ZONE_3_PLAYER_SPAWN: (f32, f32) = (0.0, 60.0);

/// Kingsmarket (Zone 3) friendly NPCs: seven vendors and the placeholder Auctioneer.
/// Positions come from the Zone 3 spec (PR #197).
fn build_zone_3_npcs(terrain: &dyn TerrainSampler) -> BTreeMap<u64, ZoneNpc> {
    let at = |x: f32, z: f32| Vec3::new(x, terrain.height_at(x, z), z);
    let specs = vec![
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 200,
            archetype: ARCHETYPE_VENDOR,
            name: "Garrick Ironhand",
            home_position: at(-33.0, -17.2),
            position: at(-33.0, -17.2),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 0.0,
            hp: 500,
            max_hp: 500,
            level: 10,
            melee_damage: 0,
            attack_interval_ticks: 0,
            respawn_ticks: 0,
            xp_reward: 0,
            passive: true,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 201,
            archetype: ARCHETYPE_VENDOR,
            name: "Brunhild Stoneguard",
            home_position: at(42.0, -14.0),
            position: at(42.0, -14.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 0.0,
            hp: 500,
            max_hp: 500,
            level: 10,
            melee_damage: 0,
            attack_interval_ticks: 0,
            respawn_ticks: 0,
            xp_reward: 0,
            passive: true,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 202,
            archetype: ARCHETYPE_VENDOR,
            name: "Mirelle Threadwhistle",
            home_position: at(-42.0, 10.0),
            position: at(-42.0, 10.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 0.0,
            hp: 500,
            max_hp: 500,
            level: 10,
            melee_damage: 0,
            attack_interval_ticks: 0,
            respawn_ticks: 0,
            xp_reward: 0,
            passive: true,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 203,
            archetype: ARCHETYPE_VENDOR,
            name: "Odette Vialbright",
            home_position: at(42.0, 10.0),
            position: at(42.0, 10.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 0.0,
            hp: 500,
            max_hp: 500,
            level: 10,
            melee_damage: 0,
            attack_interval_ticks: 0,
            respawn_ticks: 0,
            xp_reward: 0,
            passive: true,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 204,
            archetype: ARCHETYPE_VENDOR,
            name: "Tobin Copperkettle",
            home_position: at(-28.0, 39.0),
            position: at(-28.0, 39.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 0.0,
            hp: 500,
            max_hp: 500,
            level: 10,
            melee_damage: 0,
            attack_interval_ticks: 0,
            respawn_ticks: 0,
            xp_reward: 0,
            passive: true,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 205,
            archetype: ARCHETYPE_VENDOR,
            name: "Hobb Barrelwick",
            home_position: at(20.0, 39.0),
            position: at(20.0, 39.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 0.0,
            hp: 500,
            max_hp: 500,
            level: 10,
            melee_damage: 0,
            attack_interval_ticks: 0,
            respawn_ticks: 0,
            xp_reward: 0,
            passive: true,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 206,
            archetype: ARCHETYPE_VENDOR,
            name: "Wren Quickfletch",
            home_position: at(-38.0, -46.0),
            position: at(-38.0, -46.0),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 0.0,
            hp: 500,
            max_hp: 500,
            level: 10,
            melee_damage: 0,
            attack_interval_ticks: 0,
            respawn_ticks: 0,
            xp_reward: 0,
            passive: true,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
        // The Auctioneer is a passive friendly placeholder until M20. Vendor
        // messages to him return invalid_target and he says his placeholder line.
        ZoneNpc {
            entity_id: NPC_ENTITY_ID_BASE + 207,
            archetype: ARCHETYPE_GUARD,
            name: "Aldous Goldquill",
            home_position: at(0.0, -31.5),
            position: at(0.0, -31.5),
            yaw: 0.0,
            speed: 0.0,
            move_speed: 0.0,
            hp: 500,
            max_hp: 500,
            level: 10,
            melee_damage: 0,
            attack_interval_ticks: 0,
            respawn_ticks: 0,
            xp_reward: 0,
            passive: true,
            state: EntityState::Alive,
            ai: NpcAiState::Idle,
            target_id: None,
            next_attack_tick: 0,
            last_hit_tick: 0,
            respawn_at_tick: 0,
            effects: Vec::new(),
            patrol_waypoints: Vec::new(),
            patrol_index: 0,
            patrol_pause_until_tick: 0,
            patrol_pause_ticks: 0,
        },
    ];
    specs.into_iter().map(|n| (n.entity_id, n)).collect()
}

/// Kingsmarket (Zone 3) world objects. Buildings, counters and props are client
/// scenery with colliders in zone_3.json; the server places no interactive
/// objects in Kingsmarket yet.
fn build_zone_3_world_objects(terrain: &dyn TerrainSampler) -> BTreeMap<u64, WorldObject> {
    let mut map = BTreeMap::new();
    map.insert(
        WORLD_OBJECT_ID_BASE + 201,
        WorldObject {
            object_id: WORLD_OBJECT_ID_BASE + 201,
            kind: WorldObjectKind::Mailbox,
            template_id: "mailbox",
            name: "Mailbox",
            position: Vec3::new(8.0, terrain.height_at(8.0, -32.0), -32.0),
            yaw: 0.0,
            state: "ready",
            occupied_by: None,
            harvest_item_id: None,
            station_kind: None,
            reset_at_tick: 0,
        },
    );
    map
}

fn build_zone_world_objects(
    zone_id: u32,
    terrain: &dyn TerrainSampler,
) -> BTreeMap<u64, WorldObject> {
    match zone_id {
        ZONE_2_ID => build_zone_2_world_objects(terrain),
        ZONE_3_ID => build_zone_3_world_objects(terrain),
        _ => build_zone_1_world_objects(terrain),
    }
}

fn build_zone_npcs(
    zone_id: u32,
    respawn_scale: f32,
    terrain: &dyn TerrainSampler,
) -> BTreeMap<u64, ZoneNpc> {
    match zone_id {
        ZONE_2_ID => build_zone_2_npcs(respawn_scale, terrain),
        ZONE_3_ID => build_zone_3_npcs(terrain),
        _ => build_starter_npcs(respawn_scale, terrain),
    }
}

fn vendor_command_request_id(cmd: &ZoneCommand) -> Option<String> {
    match cmd {
        ZoneCommand::VendorBuy { request_id, .. }
        | ZoneCommand::VendorSell { request_id, .. }
        | ZoneCommand::TradeConfirm { request_id, .. }
        | ZoneCommand::MailSend { request_id, .. }
        | ZoneCommand::MailClaim { request_id, .. }
        | ZoneCommand::MailReturn { request_id, .. }
        | ZoneCommand::MailDelete { request_id, .. } => Some(request_id.clone()),
        ZoneCommand::MailBlock { request_id, .. } => request_id.clone(),
        _ => None,
    }
}

/// Authoritative in-memory world state for a single zone.
struct WorldState {
    zone_id: u32,
    tick: u64,
    respawn_scale: f32,
    player_respawn_ticks: u64,
    players: BTreeMap<u64, ZonePlayer>,
    npcs: BTreeMap<u64, ZoneNpc>,
    world_objects: BTreeMap<u64, WorldObject>,
    loot_drops: BTreeMap<u64, WorldLoot>,
    next_loot_id: u64,
    active_trades: BTreeMap<u64, trade::ActiveTrade>,
    next_trade_id: u64,
    pending_npc_kills: Vec<NpcKillRecord>,
    store: Arc<dyn CharacterStore>,
    terrain: Arc<dyn TerrainSampler>,
    ai_talk: ai_talk::AiTalkState,
    /// Test override for the limited-stock clock (unix seconds).
    vendor_clock_unix: Option<i64>,
    /// request_id of the VendorBuy or VendorSell currently being handled.
    vendor_error_request_id: Option<String>,
    collision: CollisionWorld,
    leash_stuck: BTreeMap<u64, u32>,
    /// Players whose movement entered another zone's corridor half this tick.
    pending_border_crossings: Vec<u64>,
    deferred_border_snapshot: bool,
    /// Dedicated off-tick economy persistence worker handle (Some in ZoneManager / spawn_zone).
    economy_worker: Option<economy_worker::EconomyWorkerHandle>,
    /// Per-character count of in-flight economy commits (held until result is applied on-tick).
    economy_in_flight: BTreeMap<i64, usize>,
    /// Characters whose regular save was deferred until the economy result is applied.
    deferred_economy_saves: std::sync::Mutex<std::collections::BTreeSet<i64>>,
    queued_economy_grants: BTreeMap<i64, Vec<deferred::ServerGrant>>,
    departed_economy_records: BTreeMap<i64, CharacterRecord>,
    completed_departed_economy_records: BTreeMap<i64, CharacterRecord>,
    economy_departures_managed: bool,
    economy_grant_counter: u64,
    inventory_error_request_id: Option<String>,
}

impl WorldState {
    fn new(
        zone_id: u32,
        respawn_scale: f32,
        store: Arc<dyn CharacterStore>,
        terrain: Arc<dyn TerrainSampler>,
    ) -> Self {
        let npcs = build_zone_npcs(zone_id, respawn_scale, terrain.as_ref());
        let world_objects = build_zone_world_objects(zone_id, terrain.as_ref());
        Self {
            zone_id,
            tick: 0,
            respawn_scale,
            player_respawn_ticks: scale_ticks(PLAYER_RESPAWN_TICKS, respawn_scale),
            players: BTreeMap::new(),
            npcs,
            world_objects,
            loot_drops: BTreeMap::new(),
            next_loot_id: LOOT_ID_BASE + 1,
            active_trades: BTreeMap::new(),
            next_trade_id: 1,
            pending_npc_kills: Vec::new(),
            store,
            terrain,
            ai_talk: ai_talk::AiTalkState::default(),
            vendor_clock_unix: None,
            vendor_error_request_id: None,
            collision: CollisionWorld::for_zone(zone_id).unwrap_or_else(|e| panic!("{e}")),
            leash_stuck: BTreeMap::new(),
            pending_border_crossings: Vec::new(),
            deferred_border_snapshot: false,
            economy_worker: None,
            economy_in_flight: BTreeMap::new(),
            deferred_economy_saves: std::sync::Mutex::new(std::collections::BTreeSet::new()),
            queued_economy_grants: BTreeMap::new(),
            departed_economy_records: BTreeMap::new(),
            completed_departed_economy_records: BTreeMap::new(),
            economy_departures_managed: false,
            economy_grant_counter: 0,
            inventory_error_request_id: None,
        }
    }

    pub(super) fn is_economy_in_flight(&self, character_id: i64) -> bool {
        self.economy_in_flight
            .get(&character_id)
            .copied()
            .unwrap_or(0)
            > 0
            || self.store.economy_in_flight(character_id)
    }

    pub(super) fn mark_economy_in_flight(
        &mut self,
        character_ids: &[i64],
    ) -> Option<crate::persistence::EconomyInFlight> {
        for &cid in character_ids {
            *self.economy_in_flight.entry(cid).or_default() += 1;
            if let Some(player) = self.players.values().find(|p| p.character_id == cid) {
                player.dirty.capture_economy();
            }
        }
        self.store.begin_economy_in_flight(character_ids)
    }

    pub(super) fn clear_economy_in_flight(&mut self, character_ids: &[i64]) {
        for &cid in character_ids {
            if let Some(count) = self.economy_in_flight.get_mut(&cid) {
                *count = count.saturating_sub(1);
                if *count == 0 {
                    self.economy_in_flight.remove(&cid);
                }
            }
        }
    }

    pub(super) fn submit_economy_job(&mut self, job: economy_worker::EconomyJob) {
        if let Some(worker) = &self.economy_worker {
            worker.submit(job);
        } else {
            let res = job.execute(&self.store, 0);
            self.apply_economy_result_standalone(res);
        }
    }

    fn apply_economy_result_standalone(&mut self, res: economy_worker::EconomyJobResult) {
        let _ = self.apply_economy_result_local(res);
    }

    fn build_world_object_sync(&self, zone_epoch: u64) -> ServerMessage {
        ServerMessage::WorldObjectSync {
            zone_epoch,
            zone_id: self.zone_id,
            objects: self
                .world_objects
                .values()
                .map(WorldObject::to_entry)
                .collect(),
        }
    }

    /// Restores live economy assets after a discarded economy commit dropped
    /// writes that had been chained after it.
    fn restore_discarded_economy_memory(&mut self) {
        let zone_id = self.zone_id;
        for player in self.players.values_mut() {
            let Some(restore) = self.store.take_restored_memory(player.character_id) else {
                continue;
            };
            let current = player.to_character_record(zone_id);
            let mut changed = false;
            let restored = &restore.restored;
            if current.gold != restored.gold
                && restore.discarded.iter().any(|d| d.gold == current.gold)
            {
                player.assets.set_gold(restored.gold);
                changed = true;
            }
            if current.bag != restored.bag && restore.discarded.iter().any(|d| d.bag == current.bag)
            {
                let mut bag = std::array::from_fn(|_| None);
                for entry in &restored.bag {
                    let idx = entry.slot as usize;
                    if idx < BAG_CAPACITY && entry.quantity > 0 {
                        bag[idx] = Some(BagSlot {
                            item_id: entry.item_id.clone(),
                            quantity: entry.quantity,
                        });
                    }
                }
                player.assets.set_bag(bag);
                changed = true;
            }
            if current.equipment != restored.equipment
                && restore
                    .discarded
                    .iter()
                    .any(|d| d.equipment == current.equipment)
            {
                player.assets.set_equipment(restored.equipment.clone());
                changed = true;
            }
            if changed {
                player.send_inventory_sync();
            }
        }
    }

    fn spawn_save(&self, mut record: CharacterRecord) {
        // Live assets remain pre-commit until the tick applies the economy result.
        // Do not allocate a save sequence for this stale snapshot.
        if self.is_economy_in_flight(record.id) {
            self.defer_save(record.id);
            return;
        }
        let store = Arc::clone(&self.store);
        // A snapshot created before the live player was restored must not
        // reintroduce the discarded commit's assets.
        if let Some(restore) = store.peek_restored_memory(record.id) {
            if record.gold != restore.restored.gold
                && restore.discarded.iter().any(|d| d.gold == record.gold)
            {
                record.gold = restore.restored.gold;
            }
            if record.bag != restore.restored.bag
                && restore.discarded.iter().any(|d| d.bag == record.bag)
            {
                record.bag = restore.restored.bag.clone();
            }
            if record.equipment != restore.restored.equipment
                && restore
                    .discarded
                    .iter()
                    .any(|d| d.equipment == record.equipment)
            {
                record.equipment = restore.restored.equipment.clone();
            }
        }
        // Register at snapshot time so a later write applies this snapshot first.
        let ticket = store.queue_tracked_save(record.clone());
        tokio::spawn(async move {
            if let Err(err) = store.save_tracked(record, ticket).await {
                if matches!(
                    err,
                    crate::persistence::PersistenceError::DroppedSave { .. }
                ) {
                    warn!("background character save was dropped: {err}");
                } else {
                    warn!("failed to persist character record: {err}");
                }
            }
        });
    }

    fn broadcast(&self, msg: &ServerMessage) {
        for player in self.players.values() {
            let _ = player
                .outbound
                .try_send(msg.stamped_for_recipient(player.entity_id, player.zone_epoch));
        }
    }

    fn handle_join(
        &mut self,
        entity_id: u64,
        name: String,
        record: CharacterRecord,
        is_new_character: bool,
        outbound: mpsc::Sender<ServerMessage>,
    ) {
        let mut position = if is_new_character {
            spawn_position_for_entity(entity_id)
        } else {
            Vec3::new(record.pos_x, record.pos_y, record.pos_z)
        };
        position.y = self.terrain.height_at(position.x, position.z);
        // A position saved before M19.1 may lie inside a new collider.
        push_out_of_colliders(
            &self.collision,
            &mut position,
            Body::PLAYER,
            self.terrain.as_ref(),
            self.zone_id,
        );
        let yaw = normalize_yaw(record.yaw);
        let class_id = record.class_id;
        let resource_type = class_id.resource_type();
        let resource = class_id.starting_resource();
        let max_resource = MAX_RESOURCE;
        let level = record.level.max(1);
        let equipment = record.equipment.clone();
        let stats = compute_character_stats(class_id, level, &equipment);
        let max_hp = stats.max_hp;
        let hp = if record.hp == 0 || record.hp > max_hp {
            max_hp
        } else {
            record.hp
        };
        let xp = record.xp;
        let gold = record.gold;
        let mut bag: [Option<BagSlot>; BAG_CAPACITY] = std::array::from_fn(|_| None);
        for entry in &record.bag {
            let idx = entry.slot as usize;
            if idx < BAG_CAPACITY && entry.quantity > 0 {
                bag[idx] = Some(BagSlot {
                    item_id: entry.item_id.clone(),
                    quantity: entry.quantity,
                });
            }
        }

        let character_id = record.id;
        let account_id = record.account_id;
        let appearance = record.appearance;

        // A player entering the world starts from the state loaded from storage.
        if let Err(err) = self.store.reset_save_chain(character_id) {
            tracing::error!(character_id, error = %err, "failed to reset character save chain");
        }

        // 1. Send LoginOk to the joining player.
        let _ = outbound.try_send(ServerMessage::LoginOk {
            character_id,
            entity_id,
            zone_id: self.zone_id,
            server_tick: self.tick,
            name: name.clone(),
            class_id,
            appearance,
            position,
            yaw,
            hp,
            max_hp,
            resource_type,
            resource,
            max_resource,
            level,
            xp,
            xp_to_next: xp_to_next(level),
            transfer_epoch: 0,
        });

        // 1b. Immediately send InventorySync to the joining player (protocol v0.5).
        let _ = outbound.try_send(ServerMessage::InventorySync {
            gold,
            bag_capacity: BAG_CAPACITY as u8,
            bag: record.bag.clone(),
            equipment: equipment.clone(),
            stats,
        });

        // 1c. Immediately send QuestSync to the joining player (protocol v0.6).
        let _ = outbound.try_send(ServerMessage::QuestSync {
            quests: build_quest_sync_entries(&record.quests),
        });

        // 1d. Immediately send WorldObjectSync to the joining player (protocol v0.8).
        let _ = outbound.try_send(self.build_world_object_sync(0));

        // 2. Send Spawn for every existing player to the newcomer.
        for existing in self.players.values() {
            let _ = outbound.try_send(ServerMessage::Spawn {
                zone_epoch: 0,
                entity_id: existing.entity_id,
                kind: EntityKind::Player,
                archetype: ARCHETYPE_PLAYER.to_string(),
                name: existing.name.clone(),
                class_id: Some(existing.class_id),
                appearance: Some(existing.appearance),
                position: existing.position,
                yaw: existing.yaw,
                hp: existing.hp,
                max_hp: existing.max_hp,
                resource_type: Some(existing.class_id.resource_type()),
                resource: Some(existing.resource),
                max_resource: Some(existing.max_resource),
                level: existing.level,
                state: existing.state,
                equipment: Some(existing.assets.equipment().clone()),
            });
        }

        // 3. Send Spawn for every zone NPC to the newcomer.
        for npc in self.npcs.values() {
            let _ = outbound.try_send(npc.to_spawn_message(0));
        }

        // 3b. Send LootSpawn for every active world loot drop to the newcomer.
        for drop in self.loot_drops.values() {
            let _ = outbound.try_send(drop.to_spawn_message(0));
        }

        // 4. Broadcast newcomer's Spawn to all existing players.
        let newcomer_spawn = ServerMessage::Spawn {
            zone_epoch: 0,
            entity_id,
            kind: EntityKind::Player,
            archetype: ARCHETYPE_PLAYER.to_string(),
            name: name.clone(),
            class_id: Some(class_id),
            appearance: Some(appearance),
            position,
            yaw,
            hp,
            max_hp,
            resource_type: Some(resource_type),
            resource: Some(resource),
            max_resource: Some(max_resource),
            level,
            state: EntityState::Alive,
            equipment: Some(equipment.clone()),
        };
        for existing in self.players.values() {
            let _ = existing.outbound.try_send(newcomer_spawn.clone());
        }

        self.players.insert(
            entity_id,
            ZonePlayer {
                entity_id,
                character_id,
                account_id,
                name,
                class_id,
                appearance,
                position,
                yaw,
                speed: 0.0,
                hp,
                max_hp,
                resource,
                max_resource,
                level,
                xp,
                state: EntityState::Alive,
                posture: EntityPosture::Standing,
                seated_object_id: None,
                target_id: None,
                last_processed_seq: 0,
                pending_inputs: VecDeque::with_capacity(MAX_PENDING_MOVE_INPUTS),
                move_credits: MOVE_CREDIT_SCALE,
                move_input_overflowed: false,
                recent_move_step_ticks: VecDeque::with_capacity(MAX_MOVE_STEPS_PER_WINDOW),
                cooldowns: HashMap::new(),
                gcd_ready_at_tick: 0,
                effects: Vec::new(),
                assets: assets::PlayerAssets::new(gold, bag, equipment),
                quests: record.quests,
                bonus_hp: stats.bonus_hp,
                bonus_power: stats.bonus_power,
                bonus_armor: stats.bonus_armor,
                consumable_ready_at_tick: 0,
                food_hot_remaining: 0,
                food_hot_per_sec: 0,
                last_combat_tick: 0,
                respawn_at_tick: 0,
                guild_id: None,
                guild_name: None,
                zone_epoch: 0,
                dirty: deferred::DirtyState::new(is_new_character),
                outbound,
                loading_deadline_tick: None,
                border_source_pos: None,
            },
        );
    }

    fn handle_move_input(&mut self, entity_id: u64, input: MoveInputData) {
        if let Some(player) = self.players.get_mut(&entity_id) {
            let latest_seen_seq = player
                .pending_inputs
                .back()
                .map_or(player.last_processed_seq, |last| last.seq);
            if input.seq <= latest_seen_seq {
                return;
            }
            if player.pending_inputs.len() >= MAX_PENDING_MOVE_INPUTS {
                player.pending_inputs.pop_front();
                player.move_input_overflowed = true;
            }
            player.pending_inputs.push_back(input);
        }
    }

    fn handle_target_select(&mut self, entity_id: u64, target_id: Option<u64>) {
        let valid = match target_id {
            None => true,
            Some(tid) => self.players.contains_key(&tid) || self.npcs.contains_key(&tid),
        };
        if let Some(player) = self.players.get_mut(&entity_id) {
            if valid {
                player.target_id = target_id;
            } else {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::InvalidTarget,
                    "target entity does not exist in zone",
                ));
            }
        }
    }

    fn commit_ability_cast(&mut self, entity_id: u64, spec: AbilitySpec, mark_combat: bool) {
        let ready_at_tick = self.tick + spec.cooldown_ticks;
        let gcd_ready_at_tick = self.tick + GCD_TICKS;
        if let Some(player) = self.players.get_mut(&entity_id) {
            if spec.resource_cost > 0 {
                player.resource = player.resource.saturating_sub(spec.resource_cost);
            }
            if spec.resource_gain > 0 {
                player.resource = (player.resource + spec.resource_gain).min(player.max_resource);
            }
            player.cooldowns.insert(spec.id, ready_at_tick);
            player.gcd_ready_at_tick = gcd_ready_at_tick;
            if mark_combat {
                player.last_combat_tick = self.tick;
            }
            player.dirty.mark();
            let _ = player.outbound.try_send(ServerMessage::AbilityCooldown {
                ability_id: spec.id.to_string(),
                cooldown_ms: spec.cooldown_ms,
                ready_at_tick,
                gcd_ms: GCD_MS,
                gcd_ready_at_tick,
            });
        }
    }

    /// Applies damage from `source_id` to `npc_id`, emitting `CombatEvent`s for
    /// damage (or `DotTick`) and `Death`, and awarding XP on kill.
    /// Returns `true` if the NPC died from this hit.
    fn apply_damage_to_npc(
        &mut self,
        source_id: u64,
        npc_id: u64,
        ability_id: &str,
        kind: CombatEventKind,
        amount: u32,
    ) -> bool {
        let mut killed_xp = 0u32;
        let mut killed_loot_info: Option<(&'static str, Vec3)> = None;
        let mut npc_died = false;
        let (npc_archetype, target_hp, target_max_hp) = {
            let Some(npc) = self.npcs.get_mut(&npc_id) else {
                return false;
            };
            if npc.state != EntityState::Alive || npc.is_friendly() {
                return false;
            }
            npc.last_hit_tick = self.tick;
            if npc.archetype == ARCHETYPE_TRAINING_DUMMY {
                // Training Dummy is unkillable: clamps at 1 HP and regens 5 s after last hit.
                npc.hp = npc.hp.saturating_sub(amount).max(1);
            } else {
                npc.hp = npc.hp.saturating_sub(amount);
                if npc.hp == 0 {
                    npc.state = EntityState::Dead;
                    npc.ai = NpcAiState::Dead;
                    npc.speed = 0.0;
                    npc.target_id = None;
                    npc.effects.clear();
                    npc.respawn_at_tick = self.tick + npc.respawn_ticks;
                    killed_xp = npc.xp_reward;
                    killed_loot_info = Some((npc.archetype, npc.position));
                    npc_died = true;
                } else if !npc.passive && npc.ai == NpcAiState::Idle {
                    npc.ai = NpcAiState::Chasing;
                    npc.target_id = Some(source_id);
                }
            }
            (npc.archetype, npc.hp, npc.max_hp)
        };

        self.broadcast(&ServerMessage::CombatEvent {
            zone_epoch: 0,
            server_tick: self.tick,
            source_id,
            target_id: npc_id,
            ability_id: ability_id.to_string(),
            kind,
            amount,
            target_hp,
            target_max_hp,
        });

        if kind == CombatEventKind::Damage {
            self.advance_quests(source_id, QuestObjectiveKind::HitNpc, npc_archetype);
        }

        if npc_died {
            self.broadcast(&ServerMessage::CombatEvent {
                zone_epoch: 0,
                server_tick: self.tick,
                source_id,
                target_id: npc_id,
                ability_id: String::new(),
                kind: CombatEventKind::Death,
                amount: 0,
                target_hp: 0,
                target_max_hp,
            });

            let kill_pos = killed_loot_info.map(|(_, pos)| pos).unwrap_or(Vec3::ZERO);
            self.pending_npc_kills.push(NpcKillRecord {
                killer_entity_id: source_id,
                npc_entity_id: npc_id,
                archetype: npc_archetype,
                position: kill_pos,
                xp_reward: killed_xp,
            });
        }

        npc_died
    }

    fn apply_player_effect(&mut self, source_id: u64, target_id: u64, effect: ActiveEffect) {
        let effect_id = effect.id;
        let (target_hp, target_max_hp) = {
            let Some(target) = self.players.get_mut(&target_id) else {
                return;
            };
            if target.state != EntityState::Alive {
                return;
            }
            apply_or_refresh_effect(&mut target.effects, effect);
            (target.hp, target.max_hp)
        };
        self.broadcast(&ServerMessage::CombatEvent {
            zone_epoch: 0,
            server_tick: self.tick,
            source_id,
            target_id,
            ability_id: effect_id.to_string(),
            kind: CombatEventKind::EffectApplied,
            amount: 0,
            target_hp,
            target_max_hp,
        });
    }

    fn apply_npc_effect(&mut self, source_id: u64, npc_id: u64, effect: ActiveEffect) {
        let effect_id = effect.id;
        let (target_hp, target_max_hp) = {
            let Some(npc) = self.npcs.get_mut(&npc_id) else {
                return;
            };
            if npc.state != EntityState::Alive {
                return;
            }
            apply_or_refresh_effect(&mut npc.effects, effect);
            (npc.hp, npc.max_hp)
        };
        self.broadcast(&ServerMessage::CombatEvent {
            zone_epoch: 0,
            server_tick: self.tick,
            source_id,
            target_id: npc_id,
            ability_id: effect_id.to_string(),
            kind: CombatEventKind::EffectApplied,
            amount: 0,
            target_hp,
            target_max_hp,
        });
    }

    /// Stands a seated player up and releases any occupied seat, broadcasting `WorldObjectUpdate`.
    fn stand_up_player(&mut self, entity_id: u64) {
        let released_object_id = if let Some(player) = self.players.get_mut(&entity_id) {
            if player.posture == EntityPosture::Standing && player.seated_object_id.is_none() {
                return;
            }
            player.posture = EntityPosture::Standing;
            if push_out_of_colliders(
                &self.collision,
                &mut player.position,
                Body::PLAYER,
                self.terrain.as_ref(),
                self.zone_id,
            ) {
                player.dirty.mark();
            }
            player.seated_object_id.take()
        } else {
            None
        };
        if let Some(oid) = released_object_id {
            if let Some(obj) = self.world_objects.get_mut(&oid) {
                if obj.occupied_by == Some(entity_id) {
                    obj.occupied_by = None;
                    obj.state = "ready";
                    let update = ServerMessage::WorldObjectUpdate {
                        zone_epoch: 0,
                        object: obj.to_entry(),
                    };
                    self.broadcast(&update);
                }
            }
        }
    }

    /// Snaps a player into a specific unoccupied seat and broadcasts `WorldObjectUpdate`.
    fn seat_player_on_object(&mut self, entity_id: u64, object_id: u64) {
        self.stand_up_player(entity_id);
        let Some((seat_pos, seat_yaw, update)) =
            self.world_objects.get_mut(&object_id).map(|obj| {
                obj.occupied_by = Some(entity_id);
                obj.state = "occupied";
                (
                    obj.position,
                    obj.yaw,
                    ServerMessage::WorldObjectUpdate {
                        zone_epoch: 0,
                        object: obj.to_entry(),
                    },
                )
            })
        else {
            return;
        };
        if let Some(player) = self.players.get_mut(&entity_id) {
            player.position = seat_pos;
            player.yaw = seat_yaw;
            player.speed = 0.0;
            player.pending_inputs.clear();
            player.move_input_overflowed = false;
            player.posture = EntityPosture::Seated;
            player.seated_object_id = Some(object_id);
            player.dirty.mark();
        }
        self.broadcast(&update);
    }

    /// Handles `WorldObjectInteract` (`ADR-0018`, Protocol v8).
    fn handle_world_object_interact(&mut self, entity_id: u64, object_id: u64) {
        let (player_alive, player_pos) = match self.players.get(&entity_id) {
            Some(p) => (p.state == EntityState::Alive, p.position),
            None => return,
        };
        if !player_alive {
            if let Some(p) = self.players.get(&entity_id) {
                let _ = p.outbound.try_send(ServerMessage::error(
                    ErrorCode::Dead,
                    "cannot interact with world objects while dead",
                ));
            }
            return;
        }

        let Some((kind, obj_pos, obj_state, occupied_by, harvest_item_id)) =
            self.world_objects.get(&object_id).map(|o| {
                (
                    o.kind,
                    o.position,
                    o.state,
                    o.occupied_by,
                    o.harvest_item_id,
                )
            })
        else {
            if let Some(p) = self.players.get(&entity_id) {
                let _ = p.outbound.try_send(ServerMessage::error(
                    ErrorCode::ObjectNotFound,
                    format!("world object {object_id} not found"),
                ));
            }
            return;
        };

        // Re-interacting with the seat you are currently occupying stands you up.
        if kind == WorldObjectKind::Seat && occupied_by == Some(entity_id) {
            self.stand_up_player(entity_id);
            return;
        }

        let max_range = match kind {
            WorldObjectKind::Seat => SEAT_INTERACT_RANGE,
            WorldObjectKind::Door => DOOR_INTERACT_RANGE,
            WorldObjectKind::HarvestNode => HARVEST_INTERACT_RANGE,
            WorldObjectKind::CraftingStation => CRAFT_INTERACT_RANGE,
            WorldObjectKind::Mailbox => MAILBOX_INTERACT_RANGE,
        };
        let dist = player_pos.planar_distance(obj_pos);
        if dist > max_range {
            if let Some(p) = self.players.get(&entity_id) {
                let _ = p.outbound.try_send(ServerMessage::error(
                    ErrorCode::OutOfRange,
                    format!("too far from world object {object_id} ({dist:.2}m > {max_range:.1}m)"),
                ));
            }
            return;
        }

        if !self.has_interaction_line_of_sight(player_pos, obj_pos, Some(object_id)) {
            if let Some(p) = self.players.get(&entity_id) {
                let _ = p.outbound.try_send(ServerMessage::error(
                    ErrorCode::OutOfRange,
                    format!("world object {object_id} is out of range (line of sight blocked)"),
                ));
            }
            return;
        }

        match kind {
            WorldObjectKind::Seat => {
                if occupied_by.is_some() {
                    if let Some(p) = self.players.get(&entity_id) {
                        let _ = p.outbound.try_send(ServerMessage::error(
                            ErrorCode::ObjectUnavailable,
                            "seat is already occupied",
                        ));
                    }
                    return;
                }
                self.seat_player_on_object(entity_id, object_id);
            }
            WorldObjectKind::Door => {
                let tick = self.tick;
                let occupied = obj_state == "open" && self.doorway_occupied(object_id);
                if let Some(obj) = self.world_objects.get_mut(&object_id) {
                    if occupied {
                        // Never close on anyone; close once the doorway is clear.
                        obj.reset_at_tick = tick.max(1);
                        return;
                    }
                    if obj.state == "open" {
                        obj.state = "closed";
                        obj.reset_at_tick = 0;
                    } else {
                        obj.state = "open";
                        obj.reset_at_tick = tick + DOOR_AUTO_CLOSE_TICKS;
                    }
                    let closed = obj.state == "closed";
                    let update = ServerMessage::WorldObjectUpdate {
                        zone_epoch: 0,
                        object: obj.to_entry(),
                    };
                    self.broadcast(&update);
                    self.set_door_collider(object_id, closed);
                }
            }
            WorldObjectKind::HarvestNode => {
                if self
                    .reject_inventory_action_if_economy_in_flight(entity_id, "WorldObjectInteract")
                {
                    return;
                }
                if obj_state != "ready" {
                    if let Some(p) = self.players.get(&entity_id) {
                        let _ = p.outbound.try_send(ServerMessage::error(
                            ErrorCode::ObjectUnavailable,
                            "harvest node is currently depleted",
                        ));
                    }
                    return;
                }
                let Some(item_id) = harvest_item_id else {
                    return;
                };
                // Deterministic 1..=2 yield per harvest.
                let qty = 1 + ((self.tick.wrapping_add(object_id)) % 2) as u32;
                let (next, record) = {
                    let Some(player) = self.players.get(&entity_id) else {
                        return;
                    };
                    if !player.can_fit_items(&[(item_id, qty)]) {
                        let _ = player.outbound.try_send(ServerMessage::error(
                            ErrorCode::InventoryFull,
                            "not enough bag space to harvest",
                        ));
                        return;
                    }
                    let mut next = player.clone_trade_state();
                    let rem = next.try_add_item(item_id, qty);
                    debug_assert_eq!(rem, 0, "can_fit_items guaranteed space");
                    let record = next.to_record_like(player, self.zone_id);
                    (next, record)
                };
                if !self.commit_character_mutation(&record, "harvest") {
                    self.send_error_to(
                        entity_id,
                        ErrorCode::PersistenceFailed,
                        "harvest could not be saved",
                    );
                    return;
                }
                if let Some(player) = self.players.get_mut(&entity_id) {
                    player.assets.set_bag(next.bag);
                    player.dirty.clear();
                    player.send_inventory_sync();
                }
                self.on_player_assets_changed(entity_id);
                let respawn_ticks = scale_ticks(HARVEST_RESPAWN_TICKS, self.respawn_scale);
                if let Some(obj) = self.world_objects.get_mut(&object_id) {
                    obj.state = "depleted";
                    obj.reset_at_tick = self.tick + respawn_ticks;
                    let update = ServerMessage::WorldObjectUpdate {
                        zone_epoch: 0,
                        object: obj.to_entry(),
                    };
                    self.broadcast(&update);
                }
            }
            WorldObjectKind::CraftingStation => {
                if let Some(p) = self.players.get(&entity_id) {
                    let _ = p.outbound.try_send(ServerMessage::CraftRecipesSync {
                        zone_epoch: Some(p.zone_epoch),
                        recipes: all_recipe_defs(),
                    });
                }
            }
            WorldObjectKind::Mailbox => {
                self.send_mail_notice_for_entity(entity_id);
            }
        }
    }

    /// Handles `ClientMessage::CraftRequest` authoritatively (`ADR-0019`, Protocol v9).
    fn handle_craft_request(&mut self, entity_id: u64, station_object_id: u64, recipe_id: String) {
        if self.reject_inventory_action_if_economy_in_flight(entity_id, "CraftRequest") {
            return;
        }
        let Some((player_pos, player_alive, outbound)) = self.players.get(&entity_id).map(|p| {
            (
                p.position,
                p.state == EntityState::Alive,
                p.outbound.clone(),
            )
        }) else {
            return;
        };

        let send_fail = |code: ErrorCode, msg: String| {
            let _ = outbound.try_send(ServerMessage::CraftResult {
                success: false,
                recipe_id: recipe_id.clone(),
                output_item_id: String::new(),
                output_quantity: 0,
                error: Some(msg.clone()),
            });
            let _ = outbound.try_send(ServerMessage::error(code, msg));
        };

        if !player_alive {
            send_fail(ErrorCode::Dead, "cannot craft while dead".to_string());
            return;
        }

        let Some(recipe) = lookup_recipe(&recipe_id) else {
            send_fail(
                ErrorCode::RecipeNotFound,
                format!("unknown crafting recipe '{recipe_id}'"),
            );
            return;
        };

        let Some(station) = self.world_objects.get(&station_object_id) else {
            send_fail(
                ErrorCode::WrongStation,
                format!("unknown crafting station {station_object_id}"),
            );
            return;
        };
        if station.kind != WorldObjectKind::CraftingStation {
            send_fail(
                ErrorCode::WrongStation,
                format!("world object {station_object_id} is not a crafting station"),
            );
            return;
        }
        if station.station_kind != Some(recipe.station_kind) {
            send_fail(
                ErrorCode::WrongStation,
                format!(
                    "recipe '{}' requires a '{}' station",
                    recipe.recipe_id, recipe.station_kind
                ),
            );
            return;
        }
        let dist = player_pos.planar_distance(station.position);
        if dist > CRAFT_INTERACT_RANGE {
            send_fail(
                ErrorCode::OutOfRange,
                format!(
                    "too far from crafting station {station_object_id} ({dist:.2}m > {CRAFT_INTERACT_RANGE:.1}m)"
                ),
            );
            return;
        }
        if !self.has_interaction_line_of_sight(
            player_pos,
            station.position,
            Some(station_object_id),
        ) {
            send_fail(
                ErrorCode::OutOfRange,
                format!(
                    "crafting station {station_object_id} is out of range (line of sight blocked)"
                ),
            );
            return;
        }

        let inputs: Vec<(&str, u32)> = recipe
            .ingredients
            .iter()
            .map(|i| (i.item_id, i.quantity))
            .collect();

        let (next_bag, record) = {
            let Some(player) = self.players.get(&entity_id) else {
                return;
            };
            match player.simulate_craft_items(
                &inputs,
                recipe.output_item_id,
                recipe.output_quantity,
            ) {
                Ok(bag) => {
                    let next = TradeState {
                        gold: player.assets.gold(),
                        bag,
                    };
                    let record = next.to_record_like(player, self.zone_id);
                    (next.bag, record)
                }
                Err(code) => {
                    let msg = match code {
                        ErrorCode::MissingReagents => {
                            format!("missing required reagents for '{}'", recipe.name)
                        }
                        ErrorCode::InventoryFull => {
                            format!("not enough bag space to craft '{}'", recipe.name)
                        }
                        _ => format!("unable to craft '{}'", recipe.name),
                    };
                    send_fail(code, msg);
                    return;
                }
            }
        };

        if !self.commit_character_mutation(&record, "craft") {
            send_fail(
                ErrorCode::PersistenceFailed,
                "craft could not be saved".to_string(),
            );
            return;
        }

        if let Some(player) = self.players.get_mut(&entity_id) {
            player.assets.set_bag(next_bag);
            player.dirty.clear();
            let _ = player.outbound.try_send(ServerMessage::CraftResult {
                success: true,
                recipe_id: recipe.recipe_id.to_string(),
                output_item_id: recipe.output_item_id.to_string(),
                output_quantity: recipe.output_quantity,
                error: None,
            });
            player.send_inventory_sync();
        }
    }

    /// Handles `EmoteSit` (`/sit`, `ADR-0018`, Protocol v8).
    fn handle_emote_sit(&mut self, entity_id: u64) {
        let (alive, posture, pos) = match self.players.get(&entity_id) {
            Some(p) => (p.state == EntityState::Alive, p.posture, p.position),
            None => return,
        };
        if !alive {
            if let Some(p) = self.players.get(&entity_id) {
                let _ = p.outbound.try_send(ServerMessage::error(
                    ErrorCode::Dead,
                    "cannot sit while dead",
                ));
            }
            return;
        }
        if posture == EntityPosture::Seated {
            self.stand_up_player(entity_id);
            return;
        }

        // Find nearest unoccupied seat within SEAT_INTERACT_RANGE (2.5 m).
        let nearest_seat = self
            .world_objects
            .values()
            .filter(|o| o.kind == WorldObjectKind::Seat && o.occupied_by.is_none())
            .filter_map(|o| {
                let d = pos.planar_distance(o.position);
                if d <= SEAT_INTERACT_RANGE
                    && self.has_interaction_line_of_sight(pos, o.position, Some(o.object_id))
                {
                    Some((o.object_id, d))
                } else {
                    None
                }
            })
            .min_by(|a, b| a.1.total_cmp(&b.1));

        if nearest_seat.is_none()
            && self.world_objects.values().any(|o| {
                o.kind == WorldObjectKind::Seat
                    && o.occupied_by.is_none()
                    && pos.planar_distance(o.position) <= SEAT_INTERACT_RANGE
            })
        {
            if let Some(player) = self.players.get(&entity_id) {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::OutOfRange,
                    "seat is out of range (line of sight blocked)",
                ));
            }
            return;
        }

        if let Some((seat_id, _)) = nearest_seat {
            self.seat_player_on_object(entity_id, seat_id);
        } else if let Some(player) = self.players.get_mut(&entity_id) {
            player.posture = EntityPosture::Seated;
            player.seated_object_id = None;
            player.speed = 0.0;
            player.pending_inputs.clear();
            player.move_input_overflowed = false;
        }
    }

    /// Whether any player or living NPC stands in the doorway.
    fn doorway_occupied(&self, object_id: u64) -> bool {
        let hit = |p: Vec3, body: Body| {
            self.collision
                .object_occupied(object_id, (p.x as f64, p.z as f64), p.y as f64, body)
        };
        self.players.values().any(|p| hit(p.position, Body::PLAYER))
            || self
                .npcs
                .values()
                .any(|n| n.state == EntityState::Alive && hit(n.position, Body::NPC))
    }

    fn set_door_collider(&mut self, object_id: u64, closed: bool) {
        self.collision.set_object_active(object_id, closed);
    }

    /// Ticks door auto-close timers and harvest node respawn timers.
    fn step_world_objects(&mut self) {
        let tick = self.tick;
        let mut updates = Vec::new();
        let mut closed_doors = Vec::new();
        let mut held_open = Vec::new();
        for obj in self.world_objects.values() {
            if obj.kind == WorldObjectKind::Door
                && obj.state == "open"
                && obj.reset_at_tick > 0
                && tick >= obj.reset_at_tick
                && self.doorway_occupied(obj.object_id)
            {
                held_open.push(obj.object_id);
            }
        }
        for obj in self.world_objects.values_mut() {
            match obj.kind {
                WorldObjectKind::Door => {
                    if obj.state == "open"
                        && obj.reset_at_tick > 0
                        && tick >= obj.reset_at_tick
                        && !held_open.contains(&obj.object_id)
                    {
                        obj.state = "closed";
                        obj.reset_at_tick = 0;
                        closed_doors.push(obj.object_id);
                        updates.push(ServerMessage::WorldObjectUpdate {
                            zone_epoch: 0,
                            object: obj.to_entry(),
                        });
                    }
                }
                WorldObjectKind::HarvestNode => {
                    if obj.state == "depleted" && tick >= obj.reset_at_tick {
                        obj.state = "ready";
                        obj.reset_at_tick = 0;
                        updates.push(ServerMessage::WorldObjectUpdate {
                            zone_epoch: 0,
                            object: obj.to_entry(),
                        });
                    }
                }
                WorldObjectKind::Seat
                | WorldObjectKind::CraftingStation
                | WorldObjectKind::Mailbox => {}
            }
        }
        for u in updates {
            self.broadcast(&u);
        }
        for id in closed_doors {
            self.set_door_collider(id, true);
        }
    }

    /// Resolves any NPC kills recorded during an ability cast or DoT tick, applying
    /// 40 m same-zone party sharing (quest credit, XP bonus split, gold split, and
    /// Round-Robin item loot) when the killer is in an active party (`ADR-0018`).
    fn drain_pending_kills(&mut self, mut parties: Option<&mut PartyManager>) {
        let kills: Vec<NpcKillRecord> = std::mem::take(&mut self.pending_npc_kills);
        for kill in kills {
            let mut eligible: Vec<(u64, i64)> = Vec::new();
            let killer_cid = self
                .players
                .get(&kill.killer_entity_id)
                .map(|p| p.character_id);
            let party_id =
                killer_cid.and_then(|cid| parties.as_deref().and_then(|pm| pm.party_id_for(cid)));

            if let (Some(pid), Some(pm)) = (party_id, parties.as_deref()) {
                if let Some(party) = pm.get_party(pid) {
                    for &member_cid in &party.members {
                        if let Some(member) =
                            self.players.values().find(|p| p.character_id == member_cid)
                        {
                            if member.entity_id == kill.killer_entity_id
                                || member.position.planar_distance(kill.position)
                                    <= PARTY_SHARE_RANGE
                            {
                                eligible.push((member.entity_id, member_cid));
                            }
                        }
                    }
                }
            }

            if eligible.len() <= 1 {
                if kill.xp_reward > 0 {
                    self.award_xp(kill.killer_entity_id, kill.xp_reward);
                }
                self.spawn_loot_for_npc(
                    kill.archetype,
                    kill.position,
                    kill.killer_entity_id,
                    kill.npc_entity_id,
                );
                self.advance_quests(
                    kill.killer_entity_id,
                    QuestObjectiveKind::KillNpc,
                    kill.archetype,
                );
                continue;
            }

            let count = eligible.len() as u32;
            if kill.xp_reward > 0 {
                let extra = (count - 1).min(4);
                let bonus_pct = 100 + extra * PARTY_XP_BONUS_PER_MEMBER_PCT;
                let total_xp = (kill.xp_reward * bonus_pct) / 100;
                let share = (total_xp / count).max(1);
                for &(eid, _) in &eligible {
                    self.award_xp(eid, share);
                }
            }

            let killer_class = self
                .players
                .get(&kill.killer_entity_id)
                .map(|p| p.class_id)
                .unwrap_or_default();
            if let Some((gold, mut items)) =
                roll_mob_loot(kill.archetype, killer_class, self.tick, kill.npc_entity_id)
            {
                // A failed split publishes the original rolled gold and items.
                let mut drop_gold: u32 = 0;
                if gold > 0 {
                    let gold_share = (gold / count).max(1);
                    let mut char_writes: Vec<crate::persistence::EconomyCharacterWrite> =
                        Vec::new();
                    let mut ledger: Vec<crate::persistence::EconomyLedgerEntry> = Vec::new();
                    let mut system_mails: Vec<crate::persistence::SystemMailInsert> = Vec::new();
                    let mut updates: Vec<(u64, u32)> = Vec::new();
                    let mut mailed_members: Vec<u64> = Vec::new();
                    for &(eid, _) in &eligible {
                        if let Some(member) = self.players.get(&eid) {
                            let cid = member.character_id;
                            if self.is_economy_in_flight(cid)
                                || self.queued_economy_grants.contains_key(&cid)
                            {
                                self.economy_grant_counter =
                                    self.economy_grant_counter.wrapping_add(1);
                                let source_key = format!(
                                    "party_loot:{}:{}:{}:{}:queued:{}",
                                    self.zone_id,
                                    self.tick,
                                    kill.npc_entity_id,
                                    cid,
                                    self.economy_grant_counter
                                );
                                self.queued_economy_grants.entry(cid).or_default().push(
                                    deferred::ServerGrant::KillGold {
                                        gold: gold_share,
                                        source_key,
                                        position: kill.position,
                                    },
                                );
                                continue;
                            }
                            let headroom = MAX_GOLD.saturating_sub(member.assets.gold());
                            let take = gold_share.min(headroom);
                            let excess = gold_share.checked_sub(take).expect("take <= gold_share");
                            if take > 0 {
                                let new_gold = member
                                    .assets
                                    .gold()
                                    .checked_add(take)
                                    .expect("bounded by MAX_GOLD");
                                let mut rec = member.to_character_record(self.zone_id);
                                rec.gold = new_gold;
                                let seq = self.store.next_save_seq(rec.id);
                                ledger.push(crate::persistence::EconomyLedgerEntry {
                                    from_location: "source:loot".to_string(),
                                    to_location: format!("character:{}", rec.id),
                                    asset: "gold".to_string(),
                                    quantity: take,
                                });
                                let base_seq =
                                    self.store.allocated_save_base(rec.id, seq).unwrap_or(-1);
                                char_writes.push(crate::persistence::EconomyCharacterWrite {
                                    record: rec,
                                    seq,
                                    base_seq,
                                    vendor_stock: None,
                                });
                                updates.push((eid, new_gold));
                            }
                            if excess > 0 {
                                system_mails.push(crate::persistence::SystemMailInsert {
                                    recipient_id: member.character_id,
                                    subject: "Excess Party Gold".to_string(),
                                    body: "Your share of party loot exceeded the gold cap and was sent to your mailbox.".to_string(),
                                    gold: excess,
                                    items: Vec::new(),
                                    source_key: format!(
                                        "party_loot:{}:{}:{}:{}",
                                        self.zone_id, self.tick, kill.npc_entity_id, member.character_id
                                    ),
                                    ledger_from: "source:loot".to_string(),
                                });
                                mailed_members.push(eid);
                            }
                        }
                    }
                    let any_in_flight = char_writes
                        .iter()
                        .any(|cw| self.is_economy_in_flight(cw.record.id));
                    if char_writes.is_empty() && system_mails.is_empty() {
                        drop_gold = 0;
                    } else if any_in_flight {
                        // A member already has an economy commit in flight; keep gold on the corpse.
                        for cw in &char_writes {
                            self.store.abort_save(cw.record.id, cw.seq);
                        }
                        drop_gold = gold;
                    } else {
                        let affected_cids: Vec<i64> =
                            char_writes.iter().map(|cw| cw.record.id).collect();
                        let updates_with_cid: Vec<(u64, i64, u32)> = updates
                            .into_iter()
                            .filter_map(|(eid, new_gold)| {
                                self.players
                                    .get(&eid)
                                    .map(|p| (eid, p.character_id, new_gold))
                            })
                            .collect();
                        let mailed_with_cid: Vec<(u64, i64)> = mailed_members
                            .into_iter()
                            .filter_map(|eid| self.players.get(&eid).map(|p| (eid, p.character_id)))
                            .collect();

                        let commit = crate::persistence::EconomyCommit {
                            actor_character_id: None,
                            request_id: None,
                            kind: "party_loot_gold".to_string(),
                            payload: format!("{{\"npc_entity_id\":{}}}", kill.npc_entity_id),
                            result_json: "{\"status\":\"ok\"}".to_string(),
                            now_unix: self.vendor_now_unix(),
                            characters: char_writes,
                            ledger,
                        };
                        let eligible_cids_rr: Vec<i64> =
                            eligible.iter().map(|&(_, cid)| cid).collect();
                        let chosen_cid_rr = party_id.and_then(|pid| {
                            parties
                                .as_deref_mut()
                                .and_then(|pm| pm.get_party_mut(pid))
                                .and_then(|p| p.next_round_robin_owner(&eligible_cids_rr))
                        });
                        let owner_eid_rr = chosen_cid_rr
                            .and_then(|cid| {
                                eligible
                                    .iter()
                                    .find(|&&(_, c)| c == cid)
                                    .map(|&(eid, _)| eid)
                            })
                            .unwrap_or(kill.killer_entity_id);
                        let in_flight = self.mark_economy_in_flight(&affected_cids);
                        self.submit_economy_job(economy_worker::EconomyJob::PartyOverflow {
                            zone_id: self.zone_id,
                            npc_entity_id: kill.npc_entity_id,
                            kill_pos: kill.position,
                            gold_total: gold,
                            items: std::mem::take(&mut items),
                            owner_entity_id: owner_eid_rr,
                            affected_cids,
                            updates: updates_with_cid,
                            mailed_members: mailed_with_cid,
                            commit,
                            system_mails,
                            in_flight,
                        });
                        drop_gold = 0;
                    }
                }
                if !items.is_empty() || drop_gold > 0 {
                    let eligible_cids: Vec<i64> = eligible.iter().map(|&(_, cid)| cid).collect();
                    let chosen_cid = party_id.and_then(|pid| {
                        parties
                            .as_deref_mut()
                            .and_then(|pm| pm.get_party_mut(pid))
                            .and_then(|p| p.next_round_robin_owner(&eligible_cids))
                    });
                    let owner_entity_id = chosen_cid
                        .and_then(|cid| {
                            eligible
                                .iter()
                                .find(|&&(_, mc)| mc == cid)
                                .map(|&(eid, _)| eid)
                        })
                        .unwrap_or(kill.killer_entity_id);
                    let loot_id = self.next_loot_id;
                    self.next_loot_id = self.next_loot_id.saturating_add(1);
                    let drop = WorldLoot {
                        loot_id,
                        owner_entity_id,
                        position: kill.position,
                        gold: drop_gold,
                        items,
                        exclusive_until_tick: self.tick + LOOT_OWNER_EXCLUSIVITY_TICKS,
                        expires_at_tick: self.tick + LOOT_DESPAWN_TICKS,
                    };
                    let msg = drop.to_spawn_message(0);
                    self.loot_drops.insert(loot_id, drop);
                    self.broadcast(&msg);
                }
            }

            for &(eid, _) in &eligible {
                self.advance_quests(eid, QuestObjectiveKind::KillNpc, kill.archetype);
            }
        }
    }

    fn handle_ability_use(&mut self, entity_id: u64, ability_id: String, target_id: Option<u64>) {
        self.handle_ability_use_with_party(entity_id, ability_id, target_id, None);
    }

    fn handle_ability_use_with_party(
        &mut self,
        entity_id: u64,
        ability_id: String,
        target_id: Option<u64>,
        parties: Option<&mut PartyManager>,
    ) {
        self.stand_up_player(entity_id);
        let Some(player) = self.players.get(&entity_id) else {
            return;
        };

        // Strict error precedence (`protocol/messages.md` v0.4):
        // 1. caster_dead
        if player.state != EntityState::Alive {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::CasterDead,
                "cannot cast abilities while dead",
            ));
            return;
        }

        // 2. unknown_ability (including wrong class or removed M2-M4 abilities)
        let Some(spec) = lookup_ability(player.class_id, &ability_id) else {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::UnknownAbility,
                format!("unknown ability: {ability_id}"),
            ));
            return;
        };

        // 3. on_cooldown (1.0 s GCD or per-ability cooldown)
        if self.tick < player.gcd_ready_at_tick {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::OnCooldown,
                "global cooldown is active",
            ));
            return;
        }
        if let Some(&ready_at) = player.cooldowns.get(spec.id) {
            if self.tick < ready_at {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::OnCooldown,
                    format!("ability '{}' is on cooldown", spec.id),
                ));
                return;
            }
        }

        // 4. insufficient_resource
        if spec.resource_cost > 0 && player.resource < spec.resource_cost {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::InsufficientResource,
                format!(
                    "not enough {} for '{}'",
                    match player.class_id.resource_type() {
                        ResourceType::Rage => "rage",
                        ResourceType::Mana => "mana",
                    },
                    spec.id
                ),
            ));
            return;
        }

        let caster_level = player.level;
        let caster_bonus_power = player.bonus_power;
        let caster_pos = player.position;
        let caster_target = player.target_id;
        let amount = ability_amount(spec.id, caster_level) + caster_bonus_power;

        match spec.mode {
            AbilityTargetMode::SelfOnly => {
                self.commit_ability_cast(entity_id, spec, false);
                match spec.id {
                    ABILITY_SHIELD_WALL => {
                        self.apply_player_effect(
                            entity_id,
                            entity_id,
                            ActiveEffect {
                                id: EFFECT_SHIELD_WALL,
                                remaining_ticks: 120, // 6000 ms
                                tick_interval: 0,
                                next_tick_in: 0,
                                source_entity_id: entity_id,
                                tick_amount: 0,
                            },
                        );
                    }
                    ABILITY_SECOND_WIND => {
                        let (new_hp, max_hp) = {
                            let player = self.players.get_mut(&entity_id).unwrap();
                            player.hp = (player.hp + amount).min(player.max_hp);
                            (player.hp, player.max_hp)
                        };
                        self.broadcast(&ServerMessage::CombatEvent {
                            zone_epoch: 0,
                            server_tick: self.tick,
                            source_id: entity_id,
                            target_id: entity_id,
                            ability_id: spec.id.to_string(),
                            kind: CombatEventKind::Heal,
                            amount,
                            target_hp: new_hp,
                            target_max_hp: max_hp,
                        });
                    }
                    ABILITY_ARCANE_BARRIER => {
                        let (new_hp, max_hp) = {
                            let player = self.players.get_mut(&entity_id).unwrap();
                            player.hp = (player.hp + amount).min(player.max_hp);
                            (player.hp, player.max_hp)
                        };
                        self.broadcast(&ServerMessage::CombatEvent {
                            zone_epoch: 0,
                            server_tick: self.tick,
                            source_id: entity_id,
                            target_id: entity_id,
                            ability_id: spec.id.to_string(),
                            kind: CombatEventKind::Heal,
                            amount,
                            target_hp: new_hp,
                            target_max_hp: max_hp,
                        });
                        self.apply_player_effect(
                            entity_id,
                            entity_id,
                            ActiveEffect {
                                id: EFFECT_ARCANE_BARRIER,
                                remaining_ticks: 120, // 6000 ms
                                tick_interval: 0,
                                next_tick_in: 0,
                                source_entity_id: entity_id,
                                tick_amount: 0,
                            },
                        );
                    }
                    _ => {}
                }
            }

            AbilityTargetMode::FriendlySingle => {
                // 5. invalid_target / 6. out_of_range for friendly heals:
                // null or NPC target falls back to self; explicit/selected player target
                // that is dead -> invalid_target, or > range -> out_of_range (no silent fallback).
                let resolved = target_id.or(caster_target);
                let heal_target_id = match resolved {
                    None => entity_id,
                    Some(tid) if tid == entity_id => entity_id,
                    Some(tid) if self.npcs.contains_key(&tid) => entity_id,
                    Some(tid) => match self.players.get(&tid) {
                        Some(ally) => {
                            if ally.state != EntityState::Alive {
                                let _ = self.players.get(&entity_id).unwrap().outbound.try_send(
                                    ServerMessage::error(
                                        ErrorCode::InvalidTarget,
                                        "cannot heal a dead ally",
                                    ),
                                );
                                return;
                            }
                            let dist = caster_pos.planar_distance(ally.position);
                            if dist > spec.range {
                                let _ = self.players.get(&entity_id).unwrap().outbound.try_send(
                                    ServerMessage::error(
                                        ErrorCode::OutOfRange,
                                        format!(
                                            "ally is out of range ({dist:.2} m > {:.2} m)",
                                            spec.range
                                        ),
                                    ),
                                );
                                return;
                            }
                            tid
                        }
                        None => {
                            let _ = self.players.get(&entity_id).unwrap().outbound.try_send(
                                ServerMessage::error(
                                    ErrorCode::InvalidTarget,
                                    "target entity does not exist in zone",
                                ),
                            );
                            return;
                        }
                    },
                };

                self.commit_ability_cast(entity_id, spec, false);
                match spec.id {
                    ABILITY_FLASH_HEAL => {
                        let (new_hp, max_hp) = {
                            let target = self.players.get_mut(&heal_target_id).unwrap();
                            target.hp = (target.hp + amount).min(target.max_hp);
                            target.dirty.mark();
                            (target.hp, target.max_hp)
                        };
                        self.broadcast(&ServerMessage::CombatEvent {
                            zone_epoch: 0,
                            server_tick: self.tick,
                            source_id: entity_id,
                            target_id: heal_target_id,
                            ability_id: spec.id.to_string(),
                            kind: CombatEventKind::Heal,
                            amount,
                            target_hp: new_hp,
                            target_max_hp: max_hp,
                        });
                    }
                    ABILITY_BLESSING_OF_LIGHT => {
                        self.apply_player_effect(
                            entity_id,
                            heal_target_id,
                            ActiveEffect {
                                id: EFFECT_BLESSED,
                                remaining_ticks: 160, // 8000 ms
                                tick_interval: 40,    // 2000 ms
                                next_tick_in: 40,
                                source_entity_id: entity_id,
                                tick_amount: periodic_tick_amount(EFFECT_BLESSED, caster_level)
                                    + caster_bonus_power / 2,
                            },
                        );
                    }
                    _ => {}
                }
            }

            AbilityTargetMode::HostileAoe => {
                // Empty-radius AoE still succeeds: spends resource, sets CD/GCD, emits 0 CombatEvents.
                let hit_npcs: Vec<u64> = self
                    .npcs
                    .values()
                    .filter(|npc| {
                        npc.state == EntityState::Alive
                            && !npc.is_friendly()
                            && caster_pos.planar_distance(npc.position) <= spec.range
                    })
                    .map(|npc| npc.entity_id)
                    .collect();

                self.commit_ability_cast(entity_id, spec, !hit_npcs.is_empty());

                for npc_id in hit_npcs {
                    let died = self.apply_damage_to_npc(
                        entity_id,
                        npc_id,
                        spec.id,
                        CombatEventKind::Damage,
                        amount,
                    );
                    if !died && spec.id == ABILITY_FROST_NOVA {
                        self.apply_npc_effect(
                            entity_id,
                            npc_id,
                            ActiveEffect {
                                id: EFFECT_FROZEN,
                                remaining_ticks: 80, // 4000 ms
                                tick_interval: 0,
                                next_tick_in: 0,
                                source_entity_id: entity_id,
                                tick_amount: 0,
                            },
                        );
                    }
                }
            }

            AbilityTargetMode::HostileSingle => {
                // 5. invalid_target
                let Some(effective_target_id) = target_id.or(caster_target) else {
                    let _ = self.players.get(&entity_id).unwrap().outbound.try_send(
                        ServerMessage::error(ErrorCode::InvalidTarget, "no target selected"),
                    );
                    return;
                };

                let Some(npc) = self.npcs.get(&effective_target_id) else {
                    let _ = self.players.get(&entity_id).unwrap().outbound.try_send(
                        ServerMessage::error(
                            ErrorCode::InvalidTarget,
                            "damage abilities may only target alive NPCs",
                        ),
                    );
                    return;
                };

                if npc.state != EntityState::Alive {
                    let _ = self.players.get(&entity_id).unwrap().outbound.try_send(
                        ServerMessage::error(ErrorCode::InvalidTarget, "target NPC is dead"),
                    );
                    return;
                }

                if npc.is_friendly() {
                    let _ = self.players.get(&entity_id).unwrap().outbound.try_send(
                        ServerMessage::error(
                            ErrorCode::InvalidTarget,
                            "cannot attack friendly NPCs",
                        ),
                    );
                    return;
                }

                // 6. out_of_range
                let dist = caster_pos.planar_distance(npc.position);
                if dist > spec.range {
                    let _ = self.players.get(&entity_id).unwrap().outbound.try_send(
                        ServerMessage::error(
                            ErrorCode::OutOfRange,
                            format!("target is out of range ({dist:.2} m > {:.2} m)", spec.range),
                        ),
                    );
                    return;
                }

                self.commit_ability_cast(entity_id, spec, true);
                let died = self.apply_damage_to_npc(
                    entity_id,
                    effective_target_id,
                    spec.id,
                    CombatEventKind::Damage,
                    amount,
                );
                if !died && spec.id == ABILITY_HOLY_BURN {
                    self.apply_npc_effect(
                        entity_id,
                        effective_target_id,
                        ActiveEffect {
                            id: EFFECT_BURNING,
                            remaining_ticks: 120, // 6000 ms
                            tick_interval: 40,    // 2000 ms
                            next_tick_in: 40,
                            source_entity_id: entity_id,
                            tick_amount: periodic_tick_amount(EFFECT_BURNING, caster_level)
                                + caster_bonus_power / 2,
                        },
                    );
                }
            }
        }
        self.drain_pending_kills(parties);
    }

    fn award_xp(&mut self, entity_id: u64, xp_gain: u32) {
        let mut save_record = None;
        if let Some(player) = self.players.get_mut(&entity_id) {
            player.xp = player.xp.saturating_add(xp_gain);
            let mut leveled_up = false;
            while player.xp >= xp_to_next(player.level) {
                player.xp -= xp_to_next(player.level);
                player.level += 1;
                player.recompute_stats();
                player.hp = player.max_hp;
                if player.class_id.resource_type() == ResourceType::Mana {
                    player.resource = player.max_resource;
                }
                leveled_up = true;
            }
            player.dirty.mark();
            let _ = player.outbound.try_send(ServerMessage::ProgressionUpdate {
                entity_id: player.entity_id,
                level: player.level,
                xp: player.xp,
                xp_to_next: xp_to_next(player.level),
                max_hp: player.max_hp,
                leveled_up,
            });
            if leveled_up {
                player.send_inventory_sync();
                save_record = Some(player.to_character_record(self.zone_id));
                player.dirty.clear();
            }
        }
        if let Some(rec) = save_record {
            self.spawn_save(rec);
        }
    }

    /// Steps active status effects (HoTs, DoTs, buffs, roots) on all alive entities.
    fn step_status_effects(&mut self) {
        let tick = self.tick;
        let mut events: Vec<ServerMessage> = Vec::new();

        // 1. Player effects (buffs + HoTs).
        for player in self.players.values_mut() {
            if player.state != EntityState::Alive || player.effects.is_empty() {
                continue;
            }
            let mut i = 0;
            while i < player.effects.len() {
                let eff = &mut player.effects[i];
                eff.remaining_ticks = eff.remaining_ticks.saturating_sub(1);

                if eff.tick_interval > 0 {
                    eff.next_tick_in = eff.next_tick_in.saturating_sub(1);
                    if eff.next_tick_in == 0 {
                        eff.next_tick_in = eff.tick_interval;
                        if eff.id == EFFECT_BLESSED && eff.tick_amount > 0 {
                            let heal_amt = eff.tick_amount;
                            let src = eff.source_entity_id;
                            player.hp = (player.hp + heal_amt).min(player.max_hp);
                            player.dirty.mark();
                            events.push(ServerMessage::CombatEvent {
                                zone_epoch: 0,
                                server_tick: tick,
                                source_id: src,
                                target_id: player.entity_id,
                                ability_id: EFFECT_BLESSED.to_string(),
                                kind: CombatEventKind::HotTick,
                                amount: heal_amt,
                                target_hp: player.hp,
                                target_max_hp: player.max_hp,
                            });
                        }
                    }
                }

                if player.effects[i].remaining_ticks == 0 {
                    let expired = player.effects.remove(i);
                    events.push(ServerMessage::CombatEvent {
                        zone_epoch: 0,
                        server_tick: tick,
                        source_id: expired.source_entity_id,
                        target_id: player.entity_id,
                        ability_id: expired.id.to_string(),
                        kind: CombatEventKind::EffectExpired,
                        amount: 0,
                        target_hp: player.hp,
                        target_max_hp: player.max_hp,
                    });
                } else {
                    i += 1;
                }
            }
        }

        for ev in events.drain(..) {
            self.broadcast(&ev);
        }

        // 2. NPC effects (roots + DoTs).
        let npc_ids: Vec<u64> = self.npcs.keys().copied().collect();
        for npc_id in npc_ids {
            let mut dot_triggers: Vec<(u64, u32)> = Vec::new();
            let mut expired_list: Vec<(&'static str, u64)> = Vec::new();

            if let Some(npc) = self.npcs.get_mut(&npc_id) {
                if npc.state != EntityState::Alive || npc.effects.is_empty() {
                    continue;
                }
                let mut i = 0;
                while i < npc.effects.len() {
                    let eff = &mut npc.effects[i];
                    eff.remaining_ticks = eff.remaining_ticks.saturating_sub(1);
                    if eff.tick_interval > 0 {
                        eff.next_tick_in = eff.next_tick_in.saturating_sub(1);
                        if eff.next_tick_in == 0 {
                            eff.next_tick_in = eff.tick_interval;
                            if eff.id == EFFECT_BURNING && eff.tick_amount > 0 {
                                dot_triggers.push((eff.source_entity_id, eff.tick_amount));
                            }
                        }
                    }
                    if npc.effects[i].remaining_ticks == 0 {
                        let expired = npc.effects.remove(i);
                        expired_list.push((expired.id, expired.source_entity_id));
                    } else {
                        i += 1;
                    }
                }
            }

            let mut npc_died = false;
            for (src_id, dmg) in dot_triggers {
                if let Some(caster) = self.players.get_mut(&src_id) {
                    caster.last_combat_tick = tick;
                }
                if self.apply_damage_to_npc(
                    src_id,
                    npc_id,
                    EFFECT_BURNING,
                    CombatEventKind::DotTick,
                    dmg,
                ) {
                    npc_died = true;
                    break;
                }
            }

            if !npc_died {
                if let Some(npc) = self.npcs.get(&npc_id) {
                    let hp = npc.hp;
                    let max_hp = npc.max_hp;
                    for (eff_id, src_id) in expired_list {
                        events.push(ServerMessage::CombatEvent {
                            zone_epoch: 0,
                            server_tick: tick,
                            source_id: src_id,
                            target_id: npc_id,
                            ability_id: eff_id.to_string(),
                            kind: CombatEventKind::EffectExpired,
                            amount: 0,
                            target_hp: hp,
                            target_max_hp: max_hp,
                        });
                    }
                }
            }
        }

        for ev in events {
            self.broadcast(&ev);
        }
    }

    /// Spawns a world loot drop for a killed hostile NPC (`ADR-0008`).
    fn spawn_loot_for_npc(
        &mut self,
        archetype: &str,
        position: Vec3,
        killer_entity_id: u64,
        npc_entity_id: u64,
    ) {
        let killer_class = self
            .players
            .get(&killer_entity_id)
            .map(|p| p.class_id)
            .unwrap_or_default();
        let Some((gold, items)) = roll_mob_loot(archetype, killer_class, self.tick, npc_entity_id)
        else {
            return;
        };
        let loot_id = self.next_loot_id;
        self.next_loot_id = self.next_loot_id.saturating_add(1);
        let drop = WorldLoot {
            loot_id,
            owner_entity_id: killer_entity_id,
            position,
            gold,
            items,
            exclusive_until_tick: self.tick + LOOT_OWNER_EXCLUSIVITY_TICKS,
            expires_at_tick: self.tick + LOOT_DESPAWN_TICKS,
        };
        let msg = drop.to_spawn_message(0);
        self.loot_drops.insert(loot_id, drop);
        self.broadcast(&msg);
    }

    /// Expires unlooted drops whose 60 s lifetime has elapsed.
    fn step_loot_drops(&mut self) {
        let tick = self.tick;
        let expired: Vec<u64> = self
            .loot_drops
            .values()
            .filter(|d| tick >= d.expires_at_tick)
            .map(|d| d.loot_id)
            .collect();
        for loot_id in expired {
            self.loot_drops.remove(&loot_id);
            self.broadcast(&ServerMessage::LootDespawn {
                zone_epoch: 0,
                loot_id,
                reason: LootDespawnReason::Expired,
            });
        }
    }

    /// Handles `LootPickup` (`protocol/messages.md` v0.5):
    /// `caster_dead` -> `loot_not_found` -> `not_loot_owner` -> `out_of_range`.
    fn handle_loot_pickup(&mut self, entity_id: u64, loot_id: u64) {
        if self.reject_inventory_action_if_economy_in_flight(entity_id, "LootPickup") {
            return;
        }
        let (player_state, player_pos, outbound) = {
            let Some(player) = self.players.get(&entity_id) else {
                return;
            };
            (player.state, player.position, player.outbound.clone())
        };

        if player_state != EntityState::Alive {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::CasterDead,
                "cannot loot while dead",
            ));
            return;
        }

        let Some(drop) = self.loot_drops.get(&loot_id) else {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::LootNotFound,
                format!("loot drop {loot_id} does not exist"),
            ));
            return;
        };

        if self.tick < drop.exclusive_until_tick && drop.owner_entity_id != entity_id {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::NotLootOwner,
                "loot drop is reserved for the killer",
            ));
            return;
        }

        let dist = player_pos.planar_distance(drop.position);
        if dist > LOOT_PICKUP_RANGE {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::OutOfRange,
                format!(
                    "loot drop is out of range ({dist:.2} m > {:.2} m)",
                    LOOT_PICKUP_RANGE
                ),
            ));
            return;
        }
        if !self.has_interaction_line_of_sight(player_pos, drop.position, None) {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::OutOfRange,
                "loot drop is out of range (line of sight blocked)",
            ));
            return;
        }

        // Compute proposed gold (bounded by MAX_GOLD) and bag on copies before committing.
        let (next, record, remaining_gold, remaining_items, any_transferred) = {
            let Some(player) = self.players.get(&entity_id) else {
                return;
            };
            let Some(drop) = self.loot_drops.get(&loot_id) else {
                return;
            };
            let mut next = player.clone_trade_state();
            let mut remaining_gold = drop.gold;
            let mut remaining_items: Vec<LootItem> = Vec::new();
            let mut any_transferred = false;

            if remaining_gold > 0 {
                let headroom = MAX_GOLD.saturating_sub(next.gold);
                let take_gold = remaining_gold.min(headroom);
                if take_gold > 0 {
                    next.gold = next
                        .gold
                        .checked_add(take_gold)
                        .expect("bounded by MAX_GOLD");
                    remaining_gold = remaining_gold
                        .checked_sub(take_gold)
                        .expect("take_gold <= remaining_gold");
                    any_transferred = true;
                }
            }

            for item in &drop.items {
                let leftover = next.try_add_item(&item.item_id, item.quantity);
                if leftover < item.quantity {
                    any_transferred = true;
                }
                if leftover > 0 {
                    remaining_items.push(LootItem {
                        item_id: item.item_id.clone(),
                        quantity: leftover,
                    });
                }
            }

            let record = next.to_record_like(player, self.zone_id);
            (
                next,
                record,
                remaining_gold,
                remaining_items,
                any_transferred,
            )
        };

        if !any_transferred {
            if !remaining_items.is_empty() {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::InventoryFull,
                    "bag is full; remaining loot stays on the ground",
                ));
            } else if remaining_gold > 0 {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::GoldCap,
                    format!("gold cap of {MAX_GOLD} reached; remaining gold stays on the ground"),
                ));
            }
            return;
        }

        if !self.commit_character_mutation(&record, "loot_pickup") {
            self.send_error_to(
                entity_id,
                ErrorCode::PersistenceFailed,
                "loot pickup could not be saved",
            );
            return;
        }

        if let Some(player) = self.players.get_mut(&entity_id) {
            player.assets.set_gold(next.gold);
            player.assets.set_bag(next.bag);
            player.dirty.clear();
            player.send_inventory_sync();
        }

        if remaining_items.is_empty() && remaining_gold == 0 {
            self.loot_drops.remove(&loot_id);
            self.broadcast(&ServerMessage::LootDespawn {
                zone_epoch: 0,
                loot_id,
                reason: LootDespawnReason::Looted,
            });
        } else {
            if let Some(drop) = self.loot_drops.get_mut(&loot_id) {
                drop.gold = remaining_gold;
                drop.items = remaining_items.clone();
            }
            if !remaining_items.is_empty() {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::InventoryFull,
                    "bag is full; remaining loot stays on the ground",
                ));
            } else if remaining_gold > 0 {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::GoldCap,
                    format!("gold cap of {MAX_GOLD} reached; remaining gold stays on the ground"),
                ));
            }
        }
    }

    /// Handles `ItemEquip` (`protocol/messages.md` v0.5):
    /// `caster_dead` -> `bad_message` -> `empty_slot` -> `cannot_equip`.
    fn handle_item_equip(&mut self, entity_id: u64, bag_slot: u8) {
        if self.reject_inventory_action_if_economy_in_flight(entity_id, "ItemEquip") {
            return;
        }
        let Some(player) = self.players.get(&entity_id) else {
            return;
        };

        if player.state != EntityState::Alive {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::CasterDead,
                "cannot equip items while dead",
            ));
            return;
        }

        let idx = bag_slot as usize;
        if idx >= BAG_CAPACITY {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::BadMessage,
                format!("bag_slot {bag_slot} out of range (0..{BAG_CAPACITY})"),
            ));
            return;
        }

        let Some(slot_entry) = player.assets.bag()[idx].as_ref() else {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::EmptySlot,
                format!("bag slot {bag_slot} is empty"),
            ));
            return;
        };

        let Some(def) = lookup_item(&slot_entry.item_id) else {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::CannotEquip,
                "unknown item cannot be equipped",
            ));
            return;
        };

        let Some(equip_slot) = def.slot else {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::CannotEquip,
                format!("'{}' is not equippable", def.name),
            ));
            return;
        };

        if !def.can_equip_by(player.class_id) {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::CannotEquip,
                format!("your class cannot equip '{}'", def.name),
            ));
            return;
        }

        // Compute proposed equipment/bag swap on copies before committing.
        let new_item_id = def.id.to_string();
        let mut next_equipment = player.assets.equipment().clone();
        let previous = next_equipment.set(equip_slot, Some(new_item_id.clone()));
        let equipment_changed = previous.as_deref() != Some(new_item_id.as_str());
        let mut next = player.clone_trade_state();
        next.bag[idx] = previous.map(|prev_id| BagSlot {
            item_id: prev_id,
            quantity: 1,
        });
        let next_stats = compute_character_stats(player.class_id, player.level, &next_equipment);
        let mut record = next.to_record_like(player, self.zone_id);
        record.equipment = next_equipment.clone();
        record.max_hp = next_stats.max_hp;
        record.hp = record.hp.min(next_stats.max_hp);

        if !self.commit_character_mutation(&record, "item_equip") {
            self.send_error_to(
                entity_id,
                ErrorCode::PersistenceFailed,
                "equipment change could not be saved",
            );
            return;
        }

        if let Some(player) = self.players.get_mut(&entity_id) {
            player.assets.set_equipment(next_equipment.clone());
            player.assets.set_bag(next.bag);
            player.recompute_stats();
            player.dirty.clear();
            player.send_inventory_sync();
        }

        if equipment_changed {
            self.broadcast_equipment_update(entity_id, next_equipment);
        }
        self.on_player_assets_changed(entity_id);
    }

    fn broadcast_equipment_update(&self, entity_id: u64, equipment: EquipmentLoadout) {
        for (&other_id, other) in &self.players {
            if other_id != entity_id {
                let _ = other.outbound.try_send(ServerMessage::EquipmentUpdate {
                    zone_epoch: Some(other.zone_epoch),
                    entity_id,
                    equipment: equipment.clone(),
                    server_tick: self.tick,
                });
            }
        }
    }

    /// Handles `ItemUnequip` (`protocol/messages.md` v0.5):
    /// `caster_dead` -> `bad_message` -> `empty_slot` -> `inventory_full`.
    fn handle_item_unequip(&mut self, entity_id: u64, equip_slot_raw: String) {
        if self.reject_inventory_action_if_economy_in_flight(entity_id, "ItemUnequip") {
            return;
        }
        let Some(player) = self.players.get(&entity_id) else {
            return;
        };

        if player.state != EntityState::Alive {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::CasterDead,
                "cannot unequip items while dead",
            ));
            return;
        }

        let Some(equip_slot) = EquipSlot::parse(&equip_slot_raw) else {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::BadMessage,
                format!("invalid equip_slot: {equip_slot_raw}"),
            ));
            return;
        };

        if player.assets.equipment().get(equip_slot).is_none() {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::EmptySlot,
                format!("equipment slot '{}' is empty", equip_slot.as_str()),
            ));
            return;
        }

        let Some(empty_idx) = player.assets.bag().iter().position(Option::is_none) else {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::InventoryFull,
                "bag is full; cannot unequip item",
            ));
            return;
        };

        let mut next_equipment = player.assets.equipment().clone();
        let removed_id = next_equipment.set(equip_slot, None).unwrap();
        let mut next = player.clone_trade_state();
        next.bag[empty_idx] = Some(BagSlot {
            item_id: removed_id,
            quantity: 1,
        });
        let next_stats = compute_character_stats(player.class_id, player.level, &next_equipment);
        let mut record = next.to_record_like(player, self.zone_id);
        record.equipment = next_equipment.clone();
        record.max_hp = next_stats.max_hp;
        record.hp = record.hp.min(next_stats.max_hp);

        if !self.commit_character_mutation(&record, "item_unequip") {
            self.send_error_to(
                entity_id,
                ErrorCode::PersistenceFailed,
                "equipment change could not be saved",
            );
            return;
        }

        if let Some(player) = self.players.get_mut(&entity_id) {
            player.assets.set_equipment(next_equipment.clone());
            player.assets.set_bag(next.bag);
            player.recompute_stats();
            player.dirty.clear();
            player.send_inventory_sync();
        }

        self.broadcast_equipment_update(entity_id, next_equipment);
    }

    /// Handles `ItemUse` (`protocol/messages.md` v0.5):
    /// `caster_dead` -> `bad_message` -> `empty_slot` -> `cannot_use_item` -> `on_cooldown`.
    fn handle_item_use(&mut self, entity_id: u64, bag_slot: u8) {
        if self.reject_inventory_action_if_economy_in_flight(entity_id, "ItemUse") {
            return;
        }
        let (next, record, def, food_hot) = {
            let Some(player) = self.players.get(&entity_id) else {
                return;
            };

            if player.state != EntityState::Alive {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::CasterDead,
                    "cannot use items while dead",
                ));
                return;
            }

            let idx = bag_slot as usize;
            if idx >= BAG_CAPACITY {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::BadMessage,
                    format!("bag_slot {bag_slot} out of range (0..{BAG_CAPACITY})"),
                ));
                return;
            }

            let Some(slot_entry) = player.assets.bag()[idx].as_ref() else {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::EmptySlot,
                    format!("bag slot {bag_slot} is empty"),
                ));
                return;
            };

            let Some(def) = lookup_item(&slot_entry.item_id) else {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::CannotUseItem,
                    "unknown item cannot be used",
                ));
                return;
            };

            if def.kind != ItemKind::Consumable {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::CannotUseItem,
                    format!("'{}' is not a consumable item", def.name),
                ));
                return;
            }

            let food_hot = crate::items::food_hot_total(def.id);
            if food_hot.is_some()
                && player.last_combat_tick != 0
                && self.tick < player.last_combat_tick + OUT_OF_COMBAT_DELAY_TICKS
            {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::CannotUseItem,
                    "you can't eat or drink in combat",
                ));
                return;
            }

            if def.requires_mana && player.class_id.resource_type() != ResourceType::Mana {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::CannotUseItem,
                    format!("'{}' requires a Mana-using class", def.name),
                ));
                return;
            }

            if self.tick < player.consumable_ready_at_tick {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::OnCooldown,
                    "consumable is on cooldown",
                ));
                return;
            }

            // Compute consumed bag and post-heal HP on copies before committing.
            let mut next = player.clone_trade_state();
            let should_clear = if let Some(entry) = next.bag[idx].as_mut() {
                entry.quantity = entry.quantity.saturating_sub(1);
                entry.quantity == 0
            } else {
                false
            };
            if should_clear {
                next.bag[idx] = None;
            }
            let mut record = next.to_record_like(player, self.zone_id);
            if def.heal_hp > 0 {
                record.hp = (record.hp.saturating_add(def.heal_hp)).min(record.max_hp);
            }
            (next, record, def, food_hot)
        };

        if !self.commit_character_mutation(&record, "item_use") {
            self.send_error_to(
                entity_id,
                ErrorCode::PersistenceFailed,
                "item use could not be saved",
            );
            return;
        }

        let mut heal_event: Option<ServerMessage> = None;
        if let Some(player) = self.players.get_mut(&entity_id) {
            player.assets.set_bag(next.bag);
            player.consumable_ready_at_tick = self.tick + CONSUMABLE_COOLDOWN_TICKS;

            if let Some(total) = food_hot {
                // Out-of-combat heal over time; a new meal replaces the old one.
                player.food_hot_remaining = total;
                player.food_hot_per_sec =
                    total.div_ceil(crate::items::FOOD_HOT_DURATION_SECS).max(1);
            }

            if def.heal_hp > 0 {
                player.hp = (player.hp.saturating_add(def.heal_hp)).min(player.max_hp);
                heal_event = Some(ServerMessage::CombatEvent {
                    zone_epoch: 0,
                    server_tick: self.tick,
                    source_id: entity_id,
                    target_id: entity_id,
                    ability_id: def.id.to_string(),
                    kind: CombatEventKind::Heal,
                    amount: def.heal_hp,
                    target_hp: player.hp,
                    target_max_hp: player.max_hp,
                });
            }
            if def.restore_mana > 0 {
                player.resource =
                    (player.resource.saturating_add(def.restore_mana)).min(player.max_resource);
            }

            player.dirty.clear();
            player.send_inventory_sync();
        }

        if let Some(ev) = heal_event {
            self.broadcast(&ev);
        }
        self.on_player_assets_changed(entity_id);
    }

    /// Handles `ItemDrop` (`protocol/messages.md` v0.5):
    /// `caster_dead` -> `bad_message` -> `empty_slot`.
    fn handle_item_drop(&mut self, entity_id: u64, bag_slot: u8) {
        if self.reject_inventory_action_if_economy_in_flight(entity_id, "ItemDrop") {
            return;
        }
        let Some(player) = self.players.get(&entity_id) else {
            return;
        };

        if player.state != EntityState::Alive {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::CasterDead,
                "cannot drop items while dead",
            ));
            return;
        }

        let idx = bag_slot as usize;
        if idx >= BAG_CAPACITY {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::BadMessage,
                format!("bag_slot {bag_slot} out of range (0..{BAG_CAPACITY})"),
            ));
            return;
        }

        let Some(dropped) = player.assets.bag()[idx].as_ref() else {
            self.send_error_to(
                entity_id,
                ErrorCode::EmptySlot,
                format!("bag slot {bag_slot} is empty"),
            );
            return;
        };
        let dropped_item_id = dropped.item_id.clone();
        let dropped_qty = dropped.quantity;

        let mut next = player.clone_trade_state();
        next.bag[idx] = None;
        let record = next.to_record_like(player, self.zone_id);

        let ledger = vec![crate::persistence::EconomyLedgerEntry {
            from_location: format!("character:{}", record.id),
            to_location: "sink:item_drop".to_string(),
            asset: format!("item:{dropped_item_id}"),
            quantity: dropped_qty,
        }];
        if !self.commit_character_mutation_with_ledger(&record, "item_drop", ledger) {
            self.send_error_to(
                entity_id,
                ErrorCode::PersistenceFailed,
                "item drop could not be saved",
            );
            return;
        }

        if let Some(player) = self.players.get_mut(&entity_id) {
            player.assets.set_bag(next.bag);
            player.dirty.clear();
            player.send_inventory_sync();
        }
        self.on_player_assets_changed(entity_id);
    }

    /// Advances any active (`in_progress`) quests matching `(kind, target_archetype)` for `entity_id`.
    fn advance_quests(&mut self, entity_id: u64, kind: QuestObjectiveKind, target_archetype: &str) {
        let mut save_record = None;
        if let Some(player) = self.players.get_mut(&entity_id) {
            let mut changed = false;
            for def in QUEST_CATALOG {
                if def.objective_kind != kind || def.target_archetype != target_archetype {
                    continue;
                }
                if let Some(state) = player.quests.get_mut(def.id) {
                    if state.status == QuestStatus::InProgress && state.progress < def.required {
                        state.progress = (state.progress + 1).min(def.required);
                        if state.progress >= def.required {
                            state.status = QuestStatus::Ready;
                        }
                        changed = true;
                    }
                }
            }
            if changed {
                player.send_quest_sync();
                save_record = Some(player.to_character_record(self.zone_id));
                player.dirty.clear();
            }
        }
        if let Some(rec) = save_record {
            self.spawn_save(rec);
        }
    }

    /// Validates alive player, matching friendly NPC archetype, and `5.0 m` planar range (`dx² + dz² <= 25.0`).
    fn validate_npc_interaction(
        &self,
        entity_id: u64,
        npc_entity_id: u64,
        expected_archetype: &'static str,
    ) -> Result<&'static str, ()> {
        let Some(player) = self.players.get(&entity_id) else {
            return Err(());
        };
        if player.state != EntityState::Alive {
            let _ = player.outbound.try_send(
                ServerMessage::error(
                    ErrorCode::CasterDead,
                    "cannot interact with NPCs while dead",
                )
                .with_request_id(self.vendor_error_request_id.clone()),
            );
            return Err(());
        }
        let Some(npc) = self.npcs.get(&npc_entity_id) else {
            let _ = player.outbound.try_send(
                ServerMessage::error(ErrorCode::InvalidTarget, "NPC not found")
                    .with_request_id(self.vendor_error_request_id.clone()),
            );
            return Err(());
        };
        if npc.state != EntityState::Alive || npc.archetype != expected_archetype {
            let _ = player.outbound.try_send(
                ServerMessage::error(
                    ErrorCode::InvalidTarget,
                    format!("target NPC is not a {expected_archetype}"),
                )
                .with_request_id(self.vendor_error_request_id.clone()),
            );
            return Err(());
        }
        let dx = player.position.x - npc.position.x;
        let dz = player.position.z - npc.position.z;
        if dx * dx + dz * dz > INTERACT_RANGE * INTERACT_RANGE {
            let dist = (dx * dx + dz * dz).sqrt();
            let _ = player.outbound.try_send(
                ServerMessage::error(
                    ErrorCode::OutOfRange,
                    format!("NPC is out of range ({dist:.2} m > {INTERACT_RANGE:.2} m)"),
                )
                .with_request_id(self.vendor_error_request_id.clone()),
            );
            return Err(());
        }
        if !self.has_interaction_line_of_sight(player.position, npc.position, None) {
            let _ = player.outbound.try_send(
                ServerMessage::error(
                    ErrorCode::OutOfRange,
                    "NPC is out of range (line of sight blocked)",
                )
                .with_request_id(self.vendor_error_request_id.clone()),
            );
            return Err(());
        }
        Ok(npc.name)
    }

    fn has_interaction_line_of_sight(
        &self,
        from: Vec3,
        to: Vec3,
        ignore_object: Option<u64>,
    ) -> bool {
        self.collision
            .interaction_blocker(
                [f64::from(from.x), f64::from(from.y), f64::from(from.z)],
                [f64::from(to.x), f64::from(to.y), f64::from(to.z)],
                ignore_object,
            )
            .is_none()
    }

    /// Handles `QuestAccept` (`protocol/messages.md` v0.6):
    /// `caster_dead` -> `invalid_target` -> `out_of_range` -> `quest_not_found` -> `quest_not_available`.
    fn handle_quest_accept(&mut self, entity_id: u64, npc_entity_id: u64, quest_id: String) {
        if self
            .validate_npc_interaction(entity_id, npc_entity_id, ARCHETYPE_QUEST_GIVER)
            .is_err()
        {
            return;
        }
        let Some(def) = lookup_quest(&quest_id) else {
            if let Some(player) = self.players.get(&entity_id) {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::QuestNotFound,
                    format!("unknown quest: {quest_id}"),
                ));
            }
            return;
        };

        if def.zone_id != self.zone_id {
            if let Some(player) = self.players.get(&entity_id) {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::QuestNotAvailable,
                    format!("quest '{}' is not offered in this zone", def.id),
                ));
            }
            return;
        }

        let mut save_record = None;
        if let Some(player) = self.players.get_mut(&entity_id) {
            if player.quests.contains_key(def.id) {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::QuestNotAvailable,
                    format!("quest '{}' is already active or completed", def.id),
                ));
                return;
            }
            player.quests.insert(
                def.id.to_string(),
                PersistedQuestState {
                    quest_id: def.id.to_string(),
                    status: QuestStatus::InProgress,
                    progress: 0,
                },
            );
            player.send_quest_sync();
            save_record = Some(player.to_character_record(self.zone_id));
            player.dirty.clear();
        }
        if let Some(rec) = save_record {
            self.spawn_save(rec);
        }
    }

    /// Handles `QuestAbandon` (`protocol/messages.md` v0.6):
    /// `caster_dead` -> `quest_not_found` -> `quest_not_active`.
    fn handle_quest_abandon(&mut self, entity_id: u64, quest_id: String) {
        let mut save_record = None;
        if let Some(player) = self.players.get_mut(&entity_id) {
            if player.state != EntityState::Alive {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::CasterDead,
                    "cannot abandon quests while dead",
                ));
                return;
            }
            let Some(def) = lookup_quest(&quest_id) else {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::QuestNotFound,
                    format!("unknown quest: {quest_id}"),
                ));
                return;
            };
            let is_active = player
                .quests
                .get(def.id)
                .is_some_and(|s| matches!(s.status, QuestStatus::InProgress | QuestStatus::Ready));
            if !is_active {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::QuestNotActive,
                    format!("quest '{}' is not active", def.id),
                ));
                return;
            }
            player.quests.remove(def.id);
            player.send_quest_sync();
            save_record = Some(player.to_character_record(self.zone_id));
            player.dirty.clear();
        }
        if let Some(rec) = save_record {
            self.spawn_save(rec);
        }
    }

    /// Handles `QuestTurnIn` (`protocol/messages.md` v0.6):
    /// `caster_dead` -> `invalid_target` -> `out_of_range` -> `quest_not_found` -> `quest_not_ready` -> `inventory_full`.
    fn handle_quest_turn_in(&mut self, entity_id: u64, npc_entity_id: u64, quest_id: String) {
        if self.reject_inventory_action_if_economy_in_flight(entity_id, "QuestTurnIn") {
            return;
        }
        if self
            .validate_npc_interaction(entity_id, npc_entity_id, ARCHETYPE_QUEST_GIVER)
            .is_err()
        {
            return;
        }
        let Some(def) = lookup_quest(&quest_id) else {
            if let Some(player) = self.players.get(&entity_id) {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::QuestNotFound,
                    format!("unknown quest: {quest_id}"),
                ));
            }
            return;
        };

        if def.zone_id != self.zone_id {
            if let Some(player) = self.players.get(&entity_id) {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::InvalidTarget,
                    format!("quest '{}' cannot be turned in to this NPC", def.id),
                ));
            }
            return;
        }

        // Validate and compute post-turn-in state on copies before committing.
        let (next, next_quests, next_level, next_xp, leveled_up, record) = {
            let Some(player) = self.players.get(&entity_id) else {
                return;
            };
            let is_ready = player
                .quests
                .get(def.id)
                .is_some_and(|s| s.status == QuestStatus::Ready);
            if !is_ready {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::QuestNotReady,
                    format!("quest '{}' is not ready for turn-in", def.id),
                ));
                return;
            }
            if !player.can_fit_items(def.reward_items) {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::InventoryFull,
                    "not enough bag space for quest rewards",
                ));
                return;
            }
            let new_gold = match player.assets.gold().checked_add(def.reward_gold) {
                Some(g) if g <= MAX_GOLD => g,
                _ => {
                    let _ = player.outbound.try_send(ServerMessage::error(
                        ErrorCode::GoldCap,
                        format!("quest reward would exceed the gold cap of {MAX_GOLD}"),
                    ));
                    return;
                }
            };

            let mut next = player.clone_trade_state();
            next.gold = new_gold;
            for &(item_id, qty) in def.reward_items {
                let rem = next.try_add_item(item_id, qty);
                debug_assert_eq!(rem, 0, "can_fit_items guaranteed space");
            }

            let mut next_quests = player.quests.clone();
            next_quests.insert(
                def.id.to_string(),
                PersistedQuestState {
                    quest_id: def.id.to_string(),
                    status: QuestStatus::Completed,
                    progress: def.required,
                },
            );

            let mut next_level = player.level;
            let mut next_xp = player.xp.saturating_add(def.reward_xp);
            let mut leveled_up = false;
            while next_xp >= xp_to_next(next_level) {
                next_xp -= xp_to_next(next_level);
                next_level += 1;
                leveled_up = true;
            }

            let mut record = next.to_record_like(player, self.zone_id);
            record.quests = next_quests.clone();
            record.level = next_level;
            record.xp = next_xp;
            if leveled_up {
                let stats =
                    compute_character_stats(player.class_id, next_level, player.assets.equipment());
                record.max_hp = stats.max_hp;
                record.hp = stats.max_hp;
            }
            (next, next_quests, next_level, next_xp, leveled_up, record)
        };

        if !self.commit_character_mutation(&record, "quest_turn_in") {
            self.send_error_to(
                entity_id,
                ErrorCode::PersistenceFailed,
                "quest turn-in could not be saved",
            );
            return;
        }

        if let Some(player) = self.players.get_mut(&entity_id) {
            player.quests = next_quests;
            player.assets.set_bag(next.bag);
            player.assets.set_gold(next.gold);
            player.level = next_level;
            player.xp = next_xp;
            if leveled_up {
                player.recompute_stats();
                player.hp = player.max_hp;
                if player.class_id.resource_type() == ResourceType::Mana {
                    player.resource = player.max_resource;
                }
            }
            player.dirty.clear();
            let _ = player.outbound.try_send(ServerMessage::ProgressionUpdate {
                entity_id: player.entity_id,
                level: player.level,
                xp: player.xp,
                xp_to_next: xp_to_next(player.level),
                max_hp: player.max_hp,
                leveled_up,
            });
            player.send_inventory_sync();
            player.send_quest_sync();
        }
    }

    /// Sends an error to one player.
    fn send_error_to(&self, entity_id: u64, code: ErrorCode, message: impl Into<String>) {
        if let Some(player) = self.players.get(&entity_id) {
            let _ = player.outbound.try_send(
                ServerMessage::zone_error(code, message, player.zone_epoch)
                    .with_request_id(self.vendor_error_request_id.clone()),
            );
        }
    }

    /// Vendor interaction check. The placeholder Auctioneer (Aldous Goldquill)
    /// is not a vendor: he answers with his placeholder line and the request
    /// is rejected with invalid_target.
    fn check_vendor_interaction(
        &self,
        entity_id: u64,
        npc_entity_id: u64,
    ) -> Result<&'static str, (ErrorCode, String)> {
        let Some(player) = self.players.get(&entity_id) else {
            return Err((ErrorCode::InvalidTarget, "player not found".to_string()));
        };
        if player.state != EntityState::Alive {
            return Err((
                ErrorCode::CasterDead,
                "cannot interact with NPCs while dead".to_string(),
            ));
        }
        let Some(npc) = self.npcs.get(&npc_entity_id) else {
            return Err((ErrorCode::InvalidTarget, "NPC not found".to_string()));
        };
        if npc.state != EntityState::Alive || npc.archetype != ARCHETYPE_VENDOR {
            if npc_entity_id == crate::vendors::KM_ALDOUS {
                let dx = player.position.x - npc.position.x;
                let dz = player.position.z - npc.position.z;
                if dx * dx + dz * dz <= INTERACT_RANGE * INTERACT_RANGE {
                    let _ = player.outbound.try_send(ServerMessage::ChatBroadcast {
                        zone_epoch: Some(player.zone_epoch),
                        channel: "npc".to_string(),
                        from_entity_id: npc.entity_id,
                        from_name: npc.name.to_string(),
                        text: "The Auction House opens soon.".to_string(),
                        server_tick: self.tick,
                        utterance_id: None,
                    });
                }
            }
            return Err((
                ErrorCode::InvalidTarget,
                format!("target NPC is not a {ARCHETYPE_VENDOR}"),
            ));
        }
        let dx = player.position.x - npc.position.x;
        let dz = player.position.z - npc.position.z;
        if dx * dx + dz * dz > INTERACT_RANGE * INTERACT_RANGE {
            let dist = (dx * dx + dz * dz).sqrt();
            return Err((
                ErrorCode::OutOfRange,
                format!("NPC is out of range ({dist:.2} m > {INTERACT_RANGE:.2} m)"),
            ));
        }
        if !self.has_interaction_line_of_sight(player.position, npc.position, None) {
            return Err((
                ErrorCode::OutOfRange,
                "NPC is out of range (line of sight blocked)".to_string(),
            ));
        }
        Ok(npc.archetype)
    }

    fn validate_vendor_interaction(
        &self,
        entity_id: u64,
        npc_entity_id: u64,
    ) -> Result<&'static str, ()> {
        if npc_entity_id == crate::vendors::KM_ALDOUS {
            if let (Some(player), Some(npc)) =
                (self.players.get(&entity_id), self.npcs.get(&npc_entity_id))
            {
                if player.state == EntityState::Alive
                    && player.position.planar_distance(npc.position) <= INTERACT_RANGE
                    && !self.has_interaction_line_of_sight(player.position, npc.position, None)
                {
                    let _ = player.outbound.try_send(
                        ServerMessage::error(
                            ErrorCode::OutOfRange,
                            "NPC is out of range (line of sight blocked)",
                        )
                        .with_request_id(self.vendor_error_request_id.clone()),
                    );
                    return Err(());
                }
            }
        }
        let result = self.validate_npc_interaction(entity_id, npc_entity_id, ARCHETYPE_VENDOR);
        if result.is_err() && npc_entity_id == crate::vendors::KM_ALDOUS {
            if let (Some(player), Some(npc)) =
                (self.players.get(&entity_id), self.npcs.get(&npc_entity_id))
            {
                let dx = player.position.x - npc.position.x;
                let dz = player.position.z - npc.position.z;
                if player.state == EntityState::Alive
                    && dx * dx + dz * dz <= INTERACT_RANGE * INTERACT_RANGE
                {
                    let _ = player.outbound.try_send(ServerMessage::ChatBroadcast {
                        zone_epoch: Some(player.zone_epoch),
                        channel: "npc".to_string(),
                        from_entity_id: npc.entity_id,
                        from_name: npc.name.to_string(),
                        text: crate::vendors::AUCTIONEER_PLACEHOLDER_LINE.to_string(),
                        server_tick: self.tick,
                        utterance_id: None,
                    });
                }
            }
        }
        result
    }

    /// Current unix time in seconds for limited-stock restocks (test clock override).
    fn vendor_now_unix(&self) -> i64 {
        if let Some(t) = self.vendor_clock_unix {
            return t;
        }
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_secs() as i64)
            .unwrap_or(0)
    }

    /// Returns (remaining, restock_seconds) of a limited item for a character.
    fn limited_stock_state(
        &self,
        character_id: i64,
        npc_entity_id: u64,
        item_id: &str,
        per_player: u32,
        now: i64,
    ) -> Result<(u32, u32), String> {
        let row = self
            .store
            .load_vendor_stock(character_id, npc_entity_id, item_id)
            .map_err(|err| {
                tracing::error!(
                    character_id,
                    vendor_npc_id = npc_entity_id,
                    item_id,
                    error = %err,
                    "failed to load vendor stock"
                );
                err.to_string()
            })?;
        Ok(match row {
            Some(s) if now < s.restock_at => {
                let remaining = s.remaining.min(per_player);
                let secs = if remaining == 0 {
                    (s.restock_at - now).clamp(0, u32::MAX as i64) as u32
                } else {
                    0
                };
                (remaining, secs)
            }
            _ => (per_player, 0),
        })
    }

    /// Commits one character asset mutation synchronously through `commit_economy`.
    /// Returns `true` on success; logs `error!` and returns `false` on failure.
    fn commit_character_mutation(
        &mut self,
        record: &CharacterRecord,
        action: &'static str,
    ) -> bool {
        self.commit_character_mutation_with_ledger(record, action, Vec::new())
    }

    fn commit_character_mutation_with_ledger(
        &mut self,
        record: &CharacterRecord,
        action: &'static str,
        ledger: Vec<crate::persistence::EconomyLedgerEntry>,
    ) -> bool {
        if self.is_economy_in_flight(record.id) {
            self.defer_save(record.id);
            tracing::warn!(
                character_id = record.id,
                action,
                "character mutation refused while economy commit is in flight"
            );
            return false;
        }
        self.restore_discarded_economy_memory();
        let seq = self.store.next_save_seq(record.id);
        let commit = crate::persistence::EconomyCommit {
            actor_character_id: Some(record.id),
            request_id: None,
            kind: action.to_string(),
            payload: format!("{{\"character_id\":{}}}", record.id),
            result_json: "{\"status\":\"ok\"}".to_string(),
            now_unix: self.vendor_now_unix(),
            characters: vec![crate::persistence::EconomyCharacterWrite {
                record: record.clone(),
                seq,
                base_seq: self.store.allocated_save_base(record.id, seq).unwrap_or(-1),
                vendor_stock: None,
            }],
            ledger,
        };
        let result = match self.store.commit_economy(&commit) {
            Ok(crate::persistence::EconomyCommitOutcome::Committed { .. }) => true,
            Ok(other) => {
                tracing::error!(
                    character_id = record.id,
                    action,
                    outcome = ?other,
                    "character asset commit failed"
                );
                false
            }
            Err(err) => {
                tracing::error!(
                    character_id = record.id,
                    action,
                    error = %err,
                    "character asset commit failed"
                );
                false
            }
        };
        if !result {
            self.restore_discarded_economy_memory();
        }
        result
    }

    /// Handles VendorCatalogRequest (protocol/messages.md v0.6, v0.11):
    /// caster_dead -> invalid_target -> out_of_range.
    /// The catalog lists the stock of npc_entity_id, not the zone's.
    fn handle_vendor_catalog_request(&self, entity_id: u64, npc_entity_id: u64) {
        let Ok(npc_name) = self.validate_vendor_interaction(entity_id, npc_entity_id) else {
            return;
        };
        let Some(player) = self.players.get(&entity_id) else {
            return;
        };
        let stock = crate::vendors::vendor_stock_for_npc(self.zone_id, npc_entity_id);
        let now = self.vendor_now_unix();
        let character_id = player.character_id;
        let items = crate::vendors::build_catalog(&stock, |entry| {
            let per_player = entry.limited_per_player.unwrap_or(0);
            self.limited_stock_state(character_id, npc_entity_id, entry.item_id, per_player, now)
                .unwrap_or((per_player, 0))
        });
        let _ = player.outbound.try_send(ServerMessage::VendorCatalog {
            zone_epoch: player.zone_epoch,
            npc_entity_id,
            npc_name: npc_name.to_string(),
            items,
        });
    }

    fn handle_vendor_buy(
        &mut self,
        entity_id: u64,
        npc_entity_id: u64,
        item_id: String,
        quantity: u32,
        request_id: String,
    ) {
        self.restore_discarded_economy_memory();
        self.vendor_error_request_id = Some(request_id.clone());
        self.handle_vendor_buy_inner(entity_id, npc_entity_id, item_id, quantity, request_id);
        self.vendor_error_request_id = None;
        self.restore_discarded_economy_memory();
    }

    /// Handles VendorBuy (protocol/messages.md v0.11):
    /// caster_dead -> invalid_target -> out_of_range -> bad_message -> unknown_item -> sold_out -> insufficient_gold -> inventory_full.
    /// The trade is one SQLite transaction; memory changes only after the commit.
    fn handle_vendor_buy_inner(
        &mut self,
        entity_id: u64,
        npc_entity_id: u64,
        item_id: String,
        quantity: u32,
        request_id: String,
    ) {
        if !crate::protocol::is_valid_request_id(&request_id) {
            self.send_error_to(
                entity_id,
                ErrorCode::BadMessage,
                "request_id must be 1..=64 non-control ASCII characters",
            );
            return;
        }

        let payload = format!(
            "{{\"kind\":\"vendor_buy\",\"npc_entity_id\":{npc_entity_id},\"item_id\":{},\"quantity\":{quantity}}}",
            serde_json::to_string(&item_id).unwrap_or_else(|_| "\"\"".to_string())
        );

        let Some(character_id) = self.players.get(&entity_id).map(|p| p.character_id) else {
            return;
        };
        if self.is_economy_in_flight(character_id) {
            self.send_error_to(
                entity_id,
                ErrorCode::EconomyConflict,
                "economy operation already in flight; retry with the same request_id",
            );
            return;
        }

        if let Err((fallback_code, fallback_message)) =
            self.check_vendor_interaction(entity_id, npc_entity_id)
        {
            self.submit_economy_job(economy_worker::EconomyJob::IdempotencyFallback {
                zone_id: self.zone_id,
                entity_id,
                character_id,
                request_id,
                payload,
                fallback_code,
                fallback_message,
            });
            return;
        }

        if quantity == 0 || quantity > MAX_VENDOR_QUANTITY {
            self.send_error_to(
                entity_id,
                ErrorCode::BadMessage,
                format!("quantity must be 1..={MAX_VENDOR_QUANTITY}"),
            );
            return;
        }

        let stock = crate::vendors::vendor_stock_for_npc(self.zone_id, npc_entity_id);
        let Some(entry) = stock.iter().find(|e| e.item_id == item_id).copied() else {
            self.send_error_to(
                entity_id,
                ErrorCode::UnknownItem,
                format!("vendor does not sell '{item_id}'"),
            );
            return;
        };
        if lookup_item(entry.item_id).is_none() {
            return;
        }

        let now = self.vendor_now_unix();
        let limited_stock =
            entry
                .limited_per_player
                .map(|per_player| economy_worker::LimitedStockCheck {
                    npc_entity_id,
                    item_id: entry.item_id,
                    per_player,
                    quantity,
                    now_unix: now,
                    restock_seconds: crate::vendors::LIMITED_STOCK_RESTOCK_SECS,
                });

        let Some(total_cost) = entry.price.checked_mul(quantity) else {
            self.send_error_to(entity_id, ErrorCode::InsufficientGold, "not enough gold");
            return;
        };

        let (next, record) = {
            let Some(player) = self.players.get(&entity_id) else {
                return;
            };
            if player.assets.gold() < total_cost {
                self.submit_economy_job(economy_worker::EconomyJob::IdempotencyFallback {
                    zone_id: self.zone_id,
                    entity_id,
                    character_id,
                    request_id,
                    payload,
                    fallback_code: ErrorCode::InsufficientGold,
                    fallback_message: "not enough gold".to_string(),
                });
                return;
            }
            let mut next = player.clone_trade_state();
            next.gold = next.gold.checked_sub(total_cost).expect("checked above");
            if next.try_add_item(entry.item_id, quantity) != 0 {
                self.submit_economy_job(economy_worker::EconomyJob::IdempotencyFallback {
                    zone_id: self.zone_id,
                    entity_id,
                    character_id,
                    request_id,
                    payload,
                    fallback_code: ErrorCode::InventoryFull,
                    fallback_message: "bag is full".to_string(),
                });
                return;
            }
            let rec = next.to_record_like(player, self.zone_id);
            (next, rec)
        };

        let seq = self.store.next_save_seq(record.id);
        let char_loc = format!("character:{character_id}");
        let mut ledger = Vec::new();
        if total_cost > 0 {
            ledger.push(crate::persistence::EconomyLedgerEntry {
                from_location: char_loc.clone(),
                to_location: "sink:vendor".to_string(),
                asset: "gold".to_string(),
                quantity: total_cost,
            });
        }
        ledger.push(crate::persistence::EconomyLedgerEntry {
            from_location: "source:vendor".to_string(),
            to_location: char_loc,
            asset: format!("item:{}", entry.item_id),
            quantity,
        });
        let commit = crate::persistence::EconomyCommit {
            actor_character_id: Some(character_id),
            request_id: Some(request_id.clone()),
            kind: "vendor_buy".to_string(),
            payload,
            result_json: "{\"status\":\"ok\"}".to_string(),
            now_unix: now,
            characters: vec![crate::persistence::EconomyCharacterWrite {
                base_seq: self.store.allocated_save_base(record.id, seq).unwrap_or(-1),
                record,
                seq,
                vendor_stock: None,
            }],
            ledger,
        };
        let in_flight = self.mark_economy_in_flight(&[character_id]);
        self.submit_economy_job(economy_worker::EconomyJob::VendorBuy {
            zone_id: self.zone_id,
            entity_id,
            character_id,
            npc_entity_id,
            item_id: entry.item_id,
            request_id,
            next_gold: next.gold,
            next_bag: next.bag,
            commit,
            limited_stock,
            in_flight,
        });
    }

    fn handle_vendor_sell(
        &mut self,
        entity_id: u64,
        npc_entity_id: u64,
        bag_slot: u8,
        quantity: u32,
        request_id: String,
    ) {
        self.restore_discarded_economy_memory();
        self.vendor_error_request_id = Some(request_id.clone());
        self.handle_vendor_sell_inner(entity_id, npc_entity_id, bag_slot, quantity, request_id);
        self.vendor_error_request_id = None;
        self.restore_discarded_economy_memory();
    }

    /// Handles VendorSell (protocol/messages.md v0.11):
    /// caster_dead -> invalid_target -> out_of_range -> bad_message -> empty_slot -> bad_message -> gold_cap.
    /// Buyback is the item's sell_value. One SQLite transaction; memory changes after commit.
    fn handle_vendor_sell_inner(
        &mut self,
        entity_id: u64,
        npc_entity_id: u64,
        bag_slot: u8,
        quantity: u32,
        request_id: String,
    ) {
        if !crate::protocol::is_valid_request_id(&request_id) {
            self.send_error_to(
                entity_id,
                ErrorCode::BadMessage,
                "request_id must be 1..=64 non-control ASCII characters",
            );
            return;
        }

        let payload = format!(
            "{{\"kind\":\"vendor_sell\",\"npc_entity_id\":{npc_entity_id},\"bag_slot\":{bag_slot},\"quantity\":{quantity}}}"
        );

        let Some(character_id) = self.players.get(&entity_id).map(|p| p.character_id) else {
            return;
        };
        if self.is_economy_in_flight(character_id) {
            self.send_error_to(
                entity_id,
                ErrorCode::EconomyConflict,
                "economy operation already in flight; retry with the same request_id",
            );
            return;
        }

        if let Err((fallback_code, fallback_message)) =
            self.check_vendor_interaction(entity_id, npc_entity_id)
        {
            self.submit_economy_job(economy_worker::EconomyJob::IdempotencyFallback {
                zone_id: self.zone_id,
                entity_id,
                character_id,
                request_id,
                payload,
                fallback_code,
                fallback_message,
            });
            return;
        }

        let idx = bag_slot as usize;
        if idx >= BAG_CAPACITY || quantity == 0 || quantity > MAX_VENDOR_QUANTITY {
            self.send_error_to(
                entity_id,
                ErrorCode::BadMessage,
                "invalid bag_slot or quantity for VendorSell",
            );
            return;
        }

        let Some(player) = self.players.get(&entity_id) else {
            return;
        };
        let Some(slot) = player.assets.bag()[idx].as_ref() else {
            self.submit_economy_job(economy_worker::EconomyJob::IdempotencyFallback {
                zone_id: self.zone_id,
                entity_id,
                character_id,
                request_id,
                payload,
                fallback_code: ErrorCode::EmptySlot,
                fallback_message: format!("bag slot {bag_slot} is empty"),
            });
            return;
        };
        if quantity > slot.quantity {
            self.send_error_to(
                entity_id,
                ErrorCode::BadMessage,
                format!(
                    "cannot sell {quantity} from bag slot {bag_slot} (only {} present)",
                    slot.quantity
                ),
            );
            return;
        }
        let sell_value = crate::vendors::buyback_value(&slot.item_id);
        let sold_item_id = slot.item_id.clone();
        // Checked math: an overflowing credit is necessarily above the cap.
        let new_gold = crate::vendors::checked_total(sell_value, quantity)
            .and_then(|credit| player.assets.gold().checked_add(credit))
            .map(u64::from);
        let Some(new_gold) = new_gold.filter(|g| *g <= MAX_GOLD as u64) else {
            self.send_error_to(
                entity_id,
                ErrorCode::GoldCap,
                format!("sale would exceed the gold cap of {MAX_GOLD}"),
            );
            return;
        };

        let mut next = player.clone_trade_state();
        if let Some(slot) = next.bag[idx].as_mut() {
            slot.quantity -= quantity;
            if slot.quantity == 0 {
                next.bag[idx] = None;
            }
        }
        let Ok(next_gold) = u32::try_from(new_gold) else {
            self.send_error_to(
                entity_id,
                ErrorCode::GoldCap,
                format!("sale would exceed the gold cap of {MAX_GOLD}"),
            );
            return;
        };
        next.gold = next_gold;
        let character_id = player.character_id;
        let gold_credit = next_gold.saturating_sub(player.assets.gold());
        let record = next.to_record_like(player, self.zone_id);
        let seq = self.store.next_save_seq(record.id);
        let mut ledger = vec![crate::persistence::EconomyLedgerEntry {
            from_location: format!("character:{character_id}"),
            to_location: format!("sink:vendor:{npc_entity_id}"),
            asset: format!("item:{sold_item_id}"),
            quantity,
        }];
        if gold_credit > 0 {
            ledger.push(crate::persistence::EconomyLedgerEntry {
                from_location: format!("source:vendor:{npc_entity_id}"),
                to_location: format!("character:{character_id}"),
                asset: "gold".to_string(),
                quantity: gold_credit,
            });
        }
        let commit = crate::persistence::EconomyCommit {
            actor_character_id: Some(character_id),
            request_id: Some(request_id.clone()),
            kind: "vendor_sell".to_string(),
            payload,
            result_json: "{\"status\":\"ok\"}".to_string(),
            now_unix: self.vendor_now_unix(),
            characters: vec![crate::persistence::EconomyCharacterWrite {
                base_seq: self.store.allocated_save_base(record.id, seq).unwrap_or(-1),
                record,
                seq,
                vendor_stock: None,
            }],
            ledger,
        };
        let in_flight = self.mark_economy_in_flight(&[character_id]);
        self.submit_economy_job(economy_worker::EconomyJob::VendorSell {
            zone_id: self.zone_id,
            entity_id,
            character_id,
            npc_entity_id,
            sold_item_id,
            request_id,
            next_gold: next.gold,
            next_bag: next.bag,
            commit,
            in_flight,
        });
    }

    #[allow(clippy::too_many_arguments)]
    fn apply_vendor_buy_result(
        &mut self,
        entity_id: u64,
        character_id: i64,
        npc_entity_id: u64,
        item_id: &'static str,
        request_id: String,
        next_gold: u32,
        next_bag: [Option<BagSlot>; BAG_CAPACITY],
        outcome: economy_worker::VendorBuyWorkerOutcome,
    ) -> Option<(i64, u32, [Option<BagSlot>; BAG_CAPACITY])> {
        let mut offline_update = None;
        self.vendor_error_request_id = Some(request_id.clone());
        match outcome {
            economy_worker::VendorBuyWorkerOutcome::SoldOut { restock_seconds } => {
                if let Some(player) = self.players.get(&entity_id) {
                    let _ = player.outbound.try_send(ServerMessage::Error {
                        zone_epoch: Some(player.zone_epoch),
                        code: ErrorCode::SoldOut,
                        message: "sold out".to_string(),
                        restock_seconds: Some(restock_seconds),
                        request_id: Some(request_id),
                        command: None,
                    });
                }
            }
            economy_worker::VendorBuyWorkerOutcome::StockLoadFailed => {
                self.send_error_to(entity_id, ErrorCode::BadMessage, "trade could not be saved");
            }
            economy_worker::VendorBuyWorkerOutcome::Commit(Ok(
                crate::persistence::EconomyCommitOutcome::Committed { .. },
            )) => {
                if let Some(player) = self.players.get_mut(&entity_id) {
                    player.assets.set_gold(next_gold);
                    player.assets.set_bag(next_bag);
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                    player.dirty.clear_economy();
                } else {
                    offline_update = Some((character_id, next_gold, next_bag));
                }
                self.on_player_assets_changed(entity_id);
            }
            economy_worker::VendorBuyWorkerOutcome::Commit(Ok(
                crate::persistence::EconomyCommitOutcome::Replayed { .. },
            )) => {
                if let Some(player) = self.players.get(&entity_id) {
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                }
            }
            economy_worker::VendorBuyWorkerOutcome::Commit(Ok(
                crate::persistence::EconomyCommitOutcome::ConflictingRequestId,
            )) => {
                self.send_error_to(
                    entity_id,
                    ErrorCode::BadMessage,
                    "request_id reused with different payload",
                );
            }
            economy_worker::VendorBuyWorkerOutcome::Commit(Ok(
                crate::persistence::EconomyCommitOutcome::GoldCap,
            )) => {
                self.send_error_to(entity_id, ErrorCode::GoldCap, "gold cap exceeded");
            }
            economy_worker::VendorBuyWorkerOutcome::Commit(Ok(
                crate::persistence::EconomyCommitOutcome::StaleSave,
            )) => {
                tracing::error!(
                    character_id,
                    vendor_npc_id = npc_entity_id,
                    item_id,
                    "vendor_buy commit failed: stale save"
                );
                self.send_error_to(
                    entity_id,
                    ErrorCode::EconomyConflict,
                    "economy conflict; retry the same request_id",
                );
            }
            economy_worker::VendorBuyWorkerOutcome::Commit(Err(err)) => {
                tracing::error!(
                    character_id,
                    vendor_npc_id = npc_entity_id,
                    item_id,
                    error = %err,
                    "vendor trade commit failed"
                );
                self.send_error_to(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "trade could not be saved",
                );
            }
        }
        self.vendor_error_request_id = None;
        self.restore_discarded_economy_memory();
        self.clear_economy_in_flight(&[character_id]);
        offline_update
    }

    #[allow(clippy::too_many_arguments)]
    fn apply_vendor_sell_result(
        &mut self,
        entity_id: u64,
        character_id: i64,
        npc_entity_id: u64,
        sold_item_id: String,
        request_id: String,
        next_gold: u32,
        next_bag: [Option<BagSlot>; BAG_CAPACITY],
        outcome: Result<
            crate::persistence::EconomyCommitOutcome,
            crate::persistence::PersistenceError,
        >,
    ) -> Option<(i64, u32, [Option<BagSlot>; BAG_CAPACITY])> {
        let mut offline_update = None;
        self.vendor_error_request_id = Some(request_id.clone());
        match outcome {
            Ok(crate::persistence::EconomyCommitOutcome::Committed { .. }) => {
                if let Some(player) = self.players.get_mut(&entity_id) {
                    player.assets.set_gold(next_gold);
                    player.assets.set_bag(next_bag);
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                    player.dirty.clear_economy();
                } else {
                    offline_update = Some((character_id, next_gold, next_bag));
                }
                self.on_player_assets_changed(entity_id);
            }
            Ok(crate::persistence::EconomyCommitOutcome::Replayed { .. }) => {
                if let Some(player) = self.players.get(&entity_id) {
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                }
            }
            Ok(crate::persistence::EconomyCommitOutcome::ConflictingRequestId) => {
                self.send_error_to(
                    entity_id,
                    ErrorCode::BadMessage,
                    "request_id reused with different payload",
                );
            }
            Ok(crate::persistence::EconomyCommitOutcome::GoldCap) => {
                self.send_error_to(
                    entity_id,
                    ErrorCode::GoldCap,
                    format!("sale would exceed the gold cap of {MAX_GOLD}"),
                );
            }
            Ok(crate::persistence::EconomyCommitOutcome::StaleSave) => {
                tracing::error!(
                    character_id,
                    vendor_npc_id = npc_entity_id,
                    item_id = sold_item_id,
                    "vendor_sell commit failed: stale save"
                );
                self.send_error_to(
                    entity_id,
                    ErrorCode::EconomyConflict,
                    "economy conflict; retry the same request_id",
                );
            }
            Err(err) => {
                tracing::error!(
                    character_id,
                    vendor_npc_id = npc_entity_id,
                    item_id = sold_item_id,
                    error = %err,
                    "vendor trade commit failed"
                );
                self.send_error_to(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "sale could not be saved",
                );
            }
        }
        self.vendor_error_request_id = None;
        self.restore_discarded_economy_memory();
        self.clear_economy_in_flight(&[character_id]);
        offline_update
    }

    #[allow(clippy::too_many_arguments)]
    fn apply_party_overflow_result(
        &mut self,
        npc_entity_id: u64,
        kill_pos: Vec3,
        gold_total: u32,
        items: Vec<LootItem>,
        owner_entity_id: u64,
        affected_cids: Vec<i64>,
        updates: Vec<(u64, i64, u32)>,
        mailed_counts: Vec<(u64, i64, crate::persistence::MailCounts)>,
        outcome: Result<
            crate::persistence::EconomyCommitOutcome,
            crate::persistence::PersistenceError,
        >,
    ) -> Vec<(i64, u32)> {
        let mut offline_gold_updates = Vec::new();
        match outcome {
            Ok(crate::persistence::EconomyCommitOutcome::Committed { .. }) => {
                for (eid, cid, new_gold) in updates {
                    if let Some(member) = self.players.get_mut(&eid) {
                        member.assets.set_gold(new_gold);
                        member.dirty.clear_economy();
                        member.send_inventory_sync();
                    } else {
                        offline_gold_updates.push((cid, new_gold));
                    }
                    self.on_player_assets_changed(eid);
                }
                for (_eid, cid, counts) in mailed_counts {
                    self.deliver_mail_notice_for_character(cid, counts, false);
                }
                if !items.is_empty() {
                    let loot_id = self.next_loot_id;
                    self.next_loot_id = self.next_loot_id.saturating_add(1);
                    let drop = WorldLoot {
                        loot_id,
                        owner_entity_id,
                        position: kill_pos,
                        gold: 0,
                        items,
                        exclusive_until_tick: self.tick + LOOT_OWNER_EXCLUSIVITY_TICKS,
                        expires_at_tick: self.tick + LOOT_DESPAWN_TICKS,
                    };
                    let msg = drop.to_spawn_message(0);
                    self.loot_drops.insert(loot_id, drop);
                    self.broadcast(&msg);
                }
            }
            Ok(other) => {
                tracing::error!(
                    zone_id = self.zone_id,
                    npc_entity_id,
                    outcome = ?other,
                    "party gold commit failed"
                );
                self.restore_discarded_economy_memory();
                if gold_total > 0 || !items.is_empty() {
                    let loot_id = self.next_loot_id;
                    self.next_loot_id = self.next_loot_id.saturating_add(1);
                    let drop = WorldLoot {
                        loot_id,
                        owner_entity_id,
                        position: kill_pos,
                        gold: gold_total,
                        items,
                        exclusive_until_tick: self.tick + LOOT_OWNER_EXCLUSIVITY_TICKS,
                        expires_at_tick: self.tick + LOOT_DESPAWN_TICKS,
                    };
                    let msg = drop.to_spawn_message(0);
                    self.loot_drops.insert(loot_id, drop);
                    self.broadcast(&msg);
                }
            }
            Err(err) => {
                tracing::error!(
                    zone_id = self.zone_id,
                    npc_entity_id,
                    error = %err,
                    "party gold commit failed"
                );
                self.restore_discarded_economy_memory();
                if gold_total > 0 || !items.is_empty() {
                    let loot_id = self.next_loot_id;
                    self.next_loot_id = self.next_loot_id.saturating_add(1);
                    let drop = WorldLoot {
                        loot_id,
                        owner_entity_id,
                        position: kill_pos,
                        gold: gold_total,
                        items,
                        exclusive_until_tick: self.tick + LOOT_OWNER_EXCLUSIVITY_TICKS,
                        expires_at_tick: self.tick + LOOT_DESPAWN_TICKS,
                    };
                    let msg = drop.to_spawn_message(0);
                    self.loot_drops.insert(loot_id, drop);
                    self.broadcast(&msg);
                }
            }
        }
        self.clear_economy_in_flight(&affected_cids);
        offline_gold_updates
    }

    fn apply_idempotency_fallback_result(
        &self,
        entity_id: u64,
        request_id: String,
        outcome: economy_worker::IdempotencyFallbackOutcome,
    ) {
        match outcome {
            economy_worker::IdempotencyFallbackOutcome::Replayed => {
                if let Some(player) = self.players.get(&entity_id) {
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                }
            }
            economy_worker::IdempotencyFallbackOutcome::ConflictingRequestId => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    "request_id reused with different payload",
                    Some(request_id),
                );
            }
            economy_worker::IdempotencyFallbackOutcome::FallbackError { code, message } => {
                self.send_mail_error(entity_id, code, message, Some(request_id));
            }
            economy_worker::IdempotencyFallbackOutcome::LookupFailed(err) => {
                tracing::error!(error = %err, "failed to check economy request_id");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "request could not be checked",
                    Some(request_id),
                );
            }
        }
    }

    #[allow(clippy::type_complexity)]
    fn apply_economy_result_local(
        &mut self,
        res: economy_worker::EconomyJobResult,
    ) -> (
        Vec<(i64, u32, Option<[Option<BagSlot>; BAG_CAPACITY]>)>,
        Vec<(i64, crate::persistence::MailCounts, bool)>,
    ) {
        self.apply_economy_result_with_deferred(res)
    }

    #[allow(clippy::type_complexity)]
    fn apply_economy_result_inner(
        &mut self,
        res: economy_worker::EconomyJobResult,
    ) -> (
        Vec<(i64, u32, Option<[Option<BagSlot>; BAG_CAPACITY]>)>,
        Vec<(i64, crate::persistence::MailCounts, bool)>,
    ) {
        let mut offline_updates = Vec::new();
        let mut notices = Vec::new();
        match res {
            economy_worker::EconomyJobResult::VendorBuy {
                entity_id,
                character_id,
                npc_entity_id,
                item_id,
                request_id,
                next_gold,
                next_bag,
                outcome,
                _in_flight,
                ..
            } => {
                if let Some((cid, g, b)) = self.apply_vendor_buy_result(
                    entity_id,
                    character_id,
                    npc_entity_id,
                    item_id,
                    request_id,
                    next_gold,
                    next_bag,
                    outcome,
                ) {
                    offline_updates.push((cid, g, Some(b)));
                }
                drop(_in_flight);
            }
            economy_worker::EconomyJobResult::VendorSell {
                entity_id,
                character_id,
                npc_entity_id,
                sold_item_id,
                request_id,
                next_gold,
                next_bag,
                outcome,
                _in_flight,
                ..
            } => {
                if let Some((cid, g, b)) = self.apply_vendor_sell_result(
                    entity_id,
                    character_id,
                    npc_entity_id,
                    sold_item_id,
                    request_id,
                    next_gold,
                    next_bag,
                    outcome,
                ) {
                    offline_updates.push((cid, g, Some(b)));
                }
                drop(_in_flight);
            }
            economy_worker::EconomyJobResult::TradeSettle {
                trade_id,
                player_a,
                player_b,
                cid_a,
                cid_b,
                conf_a_req_id,
                conf_b_req_id,
                settling_eid,
                settling_req_id,
                next_a_gold,
                next_a_bag,
                next_b_gold,
                next_b_bag,
                outcome,
                _in_flight,
                ..
            } => {
                for (cid, g, b) in self.apply_trade_settle_result(
                    trade_id,
                    player_a,
                    player_b,
                    cid_a,
                    cid_b,
                    conf_a_req_id,
                    conf_b_req_id,
                    settling_eid,
                    settling_req_id,
                    next_a_gold,
                    next_a_bag,
                    next_b_gold,
                    next_b_bag,
                    outcome,
                ) {
                    offline_updates.push((cid, g, Some(b)));
                }
                drop(_in_flight);
            }
            economy_worker::EconomyJobResult::MailSend {
                entity_id,
                sender_id,
                request_id,
                next_gold,
                next_bag,
                assets_changed,
                outcome,
                recipient_counts,
                _in_flight,
                ..
            } => {
                if let Some((cid, g, b)) = self.apply_mail_send_result(
                    entity_id,
                    sender_id,
                    request_id,
                    next_gold,
                    next_bag,
                    assets_changed,
                    outcome,
                ) {
                    offline_updates.push((cid, g, Some(b)));
                }
                if let Some((rcid, counts)) = recipient_counts {
                    self.deliver_mail_notice_for_character(rcid, counts, false);
                    notices.push((rcid, counts, false));
                }
                drop(_in_flight);
            }
            economy_worker::EconomyJobResult::MailClaim {
                entity_id,
                recipient_id,
                mail_id,
                request_id,
                next_gold,
                next_bag,
                assets_changed,
                outcome,
                actor_counts,
                _in_flight,
                ..
            } => {
                if let Some((cid, g, b)) = self.apply_mail_claim_result(
                    entity_id,
                    recipient_id,
                    mail_id,
                    request_id,
                    next_gold,
                    next_bag,
                    assets_changed,
                    outcome,
                    actor_counts,
                ) {
                    offline_updates.push((cid, g, Some(b)));
                }
                drop(_in_flight);
            }
            economy_worker::EconomyJobResult::MailReturn {
                entity_id,
                actor_id,
                mail_id,
                request_id,
                outcome,
                actor_counts,
                sender_counts,
                _in_flight,
                ..
            } => {
                self.apply_mail_return_result(
                    entity_id,
                    actor_id,
                    mail_id,
                    request_id,
                    outcome,
                    actor_counts,
                );
                if let Some((scid, counts)) = sender_counts {
                    self.deliver_mail_notice_for_character(scid, counts, false);
                    notices.push((scid, counts, false));
                }
                drop(_in_flight);
            }
            economy_worker::EconomyJobResult::MailDelete {
                entity_id,
                actor_id,
                mail_id,
                request_id,
                outcome,
                actor_counts,
                _in_flight,
                ..
            } => {
                self.apply_mail_delete_result(
                    entity_id,
                    actor_id,
                    mail_id,
                    request_id,
                    outcome,
                    actor_counts,
                );
                drop(_in_flight);
            }
            economy_worker::EconomyJobResult::PartyOverflow {
                npc_entity_id,
                kill_pos,
                gold_total,
                items,
                owner_entity_id,
                affected_cids,
                updates,
                mailed_counts,
                outcome,
                _in_flight,
                ..
            } => {
                for (cid, g) in self.apply_party_overflow_result(
                    npc_entity_id,
                    kill_pos,
                    gold_total,
                    items,
                    owner_entity_id,
                    affected_cids,
                    updates,
                    mailed_counts,
                    outcome,
                ) {
                    offline_updates.push((cid, g, None));
                }
                drop(_in_flight);
            }
            economy_worker::EconomyJobResult::IdempotencyFallback {
                entity_id,
                request_id,
                outcome,
                ..
            } => {
                self.apply_idempotency_fallback_result(entity_id, request_id, outcome);
            }
            economy_worker::EconomyJobResult::MailCounts {
                character_id,
                only_if_unread,
                counts,
                ..
            } => {
                if let Some(c) = counts {
                    self.deliver_mail_notice_for_character(character_id, c, only_if_unread);
                    notices.push((character_id, c, only_if_unread));
                }
            }
            economy_worker::EconomyJobResult::MailList {
                entity_id,
                character_id,
                page,
                outcome,
                ..
            } => {
                self.apply_mail_list_result(entity_id, character_id, page, outcome);
            }
            economy_worker::EconomyJobResult::MailRead {
                entity_id,
                character_id,
                mail_id,
                outcome,
                actor_counts,
                ..
            } => {
                self.apply_mail_read_result(
                    entity_id,
                    character_id,
                    mail_id,
                    outcome,
                    actor_counts,
                );
            }
            economy_worker::EconomyJobResult::MailBlockList {
                entity_id,
                character_id,
                outcome,
                ..
            } => match outcome {
                Ok(blocked_characters) => {
                    let target = entity_id
                        .and_then(|eid| self.players.get(&eid))
                        .or_else(|| {
                            self.players
                                .values()
                                .find(|p| p.character_id == character_id)
                        });
                    if let Some(p) = target {
                        let _ = p
                            .outbound
                            .try_send(ServerMessage::MailBlockList { blocked_characters });
                    }
                }
                Err(err) => {
                    tracing::error!(character_id, error = %err, "failed to load mail block list");
                }
            },
            economy_worker::EconomyJobResult::MailBlock {
                entity_id,
                character_id,
                request_id,
                outcome,
                blocks,
                ..
            } => {
                self.apply_mail_block_result(entity_id, character_id, request_id, outcome, blocks);
            }
            economy_worker::EconomyJobResult::MailExpirySweep {
                outcome,
                returned_counts,
            } => {
                if let Err(err) = outcome {
                    tracing::error!(error = %err, "expired mail sweep failed");
                }
                for (cid, counts) in returned_counts {
                    self.deliver_mail_notice_for_character(cid, counts, false);
                    notices.push((cid, counts, false));
                }
            }
            economy_worker::EconomyJobResult::PurgeEconomyRecords { outcome } => {
                if let Err(err) = outcome {
                    tracing::error!(error = %err, "economy record purge failed");
                }
            }
        }
        (offline_updates, notices)
    }

    fn handle_chat(&mut self, entity_id: u64, text: String) {
        if let Some(question) = crate::ai_npc::parse_talk(&text) {
            self.handle_talk(entity_id, question);
            return;
        }
        let Some(sender) = self.players.get(&entity_id) else {
            return;
        };
        let broadcast = ServerMessage::ChatBroadcast {
            zone_epoch: Some(sender.zone_epoch),
            channel: "zone".to_string(),
            from_entity_id: sender.entity_id,
            from_name: sender.name.clone(),
            text,
            server_tick: self.tick,
            utterance_id: None,
        };
        self.broadcast(&broadcast);
    }

    fn handle_leave(
        &mut self,
        entity_id: u64,
        reason: DespawnReason,
        spawn_async_save: bool,
    ) -> Option<CharacterRecord> {
        let _ = self.flush_deferred_economy_saves();
        self.restore_discarded_economy_memory();
        self.cancel_trades_for_player(entity_id, "disconnect");
        self.stand_up_player(entity_id);
        self.forget_ai_talk(entity_id);
        if let Some(player) = self.players.remove(&entity_id) {
            let record = player.to_character_record(self.zone_id);
            if self.is_economy_in_flight(record.id) {
                self.departed_economy_records
                    .insert(record.id, record.clone());
            }
            if spawn_async_save {
                self.spawn_save(record.clone());
            }

            // Clear any player or NPC targeting the departing player.
            for other in self.players.values_mut() {
                if other.target_id == Some(entity_id) {
                    other.target_id = None;
                }
            }
            for npc in self.npcs.values_mut() {
                if npc.target_id == Some(entity_id) {
                    npc.target_id = None;
                    if npc.ai == NpcAiState::Chasing {
                        npc.ai = NpcAiState::Leashing;
                    }
                }
            }

            let despawn = ServerMessage::Despawn {
                zone_epoch: 0,
                entity_id,
                reason,
            };
            self.broadcast(&despawn);
            return Some(record);
        }
        None
    }

    fn step_npcs(&mut self) {
        let mut events: Vec<ServerMessage> = Vec::new();
        let mut stood_up_players: Vec<u64> = Vec::new();
        let tick = self.tick;
        let player_respawn_ticks = self.player_respawn_ticks;

        // Collect alive player positions for deterministic aggro scans.
        let alive_players: Vec<(u64, Vec3)> = self
            .players
            .values()
            .filter(|p| p.state == EntityState::Alive)
            .map(|p| (p.entity_id, p.position))
            .collect();

        let npc_ids: Vec<u64> = self.npcs.keys().copied().collect();
        for npc_id in npc_ids {
            let npc = self.npcs.get_mut(&npc_id).unwrap();

            if npc.archetype == ARCHETYPE_TRAINING_DUMMY {
                if npc.hp < npc.max_hp
                    && tick >= npc.last_hit_tick + TRAINING_DUMMY_REGEN_DELAY_TICKS
                {
                    npc.hp = npc.max_hp;
                }
                continue;
            }

            match npc.ai {
                NpcAiState::Dead => {
                    npc.speed = 0.0;
                    npc.target_id = None;
                    if tick >= npc.respawn_at_tick {
                        npc.position = npc.home_position;
                        npc.yaw = 0.0;
                        npc.hp = npc.max_hp;
                        npc.state = EntityState::Alive;
                        npc.ai = NpcAiState::Idle;
                        npc.patrol_index = 0;
                        npc.patrol_pause_until_tick = tick + npc.patrol_pause_ticks;
                        events.push(ServerMessage::CombatEvent {
                            zone_epoch: 0,
                            server_tick: tick,
                            source_id: npc.entity_id,
                            target_id: npc.entity_id,
                            ability_id: String::new(),
                            kind: CombatEventKind::Respawn,
                            amount: 0,
                            target_hp: npc.hp,
                            target_max_hp: npc.max_hp,
                        });
                    }
                }
                NpcAiState::Idle => {
                    npc.target_id = None;
                    let mut aggroed = false;
                    if !npc.passive {
                        let mut best: Option<(u64, f32)> = None;
                        for &(pid, ppos) in &alive_players {
                            let d = npc.position.planar_distance(ppos);
                            if d <= NPC_AGGRO_RADIUS && best.is_none_or(|(_, bd)| d < bd) {
                                best = Some((pid, d));
                            }
                        }
                        if let Some((pid, _)) = best {
                            npc.target_id = Some(pid);
                            npc.ai = NpcAiState::Chasing;
                            aggroed = true;
                        }
                    }
                    if !aggroed {
                        if !npc.patrol_waypoints.is_empty() && tick >= npc.patrol_pause_until_tick {
                            let goal = npc.patrol_waypoints[npc.patrol_index];
                            let dist = npc.position.planar_distance(goal);
                            let step = NPC_PATROL_SPEED * TICK_DT;
                            if dist <= step.max(0.15) {
                                npc.position = goal;
                                npc.speed = 0.0;
                                npc.patrol_index =
                                    (npc.patrol_index + 1) % npc.patrol_waypoints.len();
                                npc.patrol_pause_until_tick = tick + npc.patrol_pause_ticks;
                            } else {
                                npc.yaw = yaw_towards(npc.position, goal);
                                npc.speed = step_npc_towards(
                                    &mut npc.position,
                                    goal,
                                    step,
                                    0.0,
                                    self.terrain.as_ref(),
                                    &self.collision,
                                );
                            }
                        } else {
                            npc.speed = 0.0;
                        }
                    }
                }
                NpcAiState::Chasing => {
                    let home_dist = npc.position.planar_distance(npc.home_position);
                    if home_dist > NPC_LEASH_RADIUS {
                        npc.ai = NpcAiState::Leashing;
                        npc.target_id = None;
                        continue;
                    }

                    let target_pid = match npc.target_id {
                        Some(pid) => pid,
                        None => {
                            npc.ai = NpcAiState::Leashing;
                            continue;
                        }
                    };

                    let target_alive_pos = self
                        .players
                        .get(&target_pid)
                        .filter(|p| p.state == EntityState::Alive)
                        .map(|p| p.position);

                    let Some(target_pos) = target_alive_pos else {
                        npc.ai = NpcAiState::Leashing;
                        npc.target_id = None;
                        continue;
                    };

                    npc.yaw = yaw_towards(npc.position, target_pos);
                    let dist = npc.position.planar_distance(target_pos);
                    if dist > NPC_MELEE_RANGE {
                        if npc.has_effect(EFFECT_FROZEN) {
                            npc.speed = 0.0;
                        } else {
                            npc.speed = step_npc_towards(
                                &mut npc.position,
                                target_pos,
                                npc.move_speed * TICK_DT,
                                NPC_MELEE_RANGE * 0.9,
                                self.terrain.as_ref(),
                                &self.collision,
                            );
                        }
                    } else {
                        npc.speed = 0.0;
                        if tick >= npc.next_attack_tick {
                            npc.next_attack_tick = tick + npc.attack_interval_ticks;
                            let raw_dmg = npc.melee_damage;
                            let npc_entity_id = npc.entity_id;

                            if let Some(player) = self.players.get_mut(&target_pid) {
                                let dmg = player.mitigate_damage(raw_dmg);
                                player.hp = player.hp.saturating_sub(dmg);
                                if player.class_id == CharacterClass::Warrior && dmg > 0 {
                                    player.resource =
                                        (player.resource + 5).min(player.max_resource);
                                }
                                player.last_combat_tick = tick;
                                player.dirty.mark();
                                let p_hp = player.hp;
                                let p_max_hp = player.max_hp;

                                events.push(ServerMessage::CombatEvent {
                                    zone_epoch: 0,
                                    server_tick: tick,
                                    source_id: npc_entity_id,
                                    target_id: target_pid,
                                    ability_id: ABILITY_NPC_ATTACK.to_string(),
                                    kind: CombatEventKind::Damage,
                                    amount: dmg,
                                    target_hp: p_hp,
                                    target_max_hp: p_max_hp,
                                });

                                if dmg > 0 && player.posture == EntityPosture::Seated {
                                    stood_up_players.push(target_pid);
                                }
                                if player.hp == 0 {
                                    player.state = EntityState::Dead;
                                    player.speed = 0.0;
                                    player.pending_inputs.clear();
                                    player.move_input_overflowed = false;
                                    player.effects.clear();
                                    player.respawn_at_tick = tick + player_respawn_ticks;
                                    events.push(ServerMessage::CombatEvent {
                                        zone_epoch: 0,
                                        server_tick: tick,
                                        source_id: npc_entity_id,
                                        target_id: target_pid,
                                        ability_id: String::new(),
                                        kind: CombatEventKind::Death,
                                        amount: 0,
                                        target_hp: 0,
                                        target_max_hp: p_max_hp,
                                    });
                                    npc.ai = NpcAiState::Leashing;
                                    npc.target_id = None;
                                }
                            }
                        }
                    }
                }
                NpcAiState::Leashing => {
                    npc.target_id = None;
                    if npc.has_effect(EFFECT_FROZEN) {
                        npc.speed = 0.0;
                        continue;
                    }
                    let dist = npc.position.planar_distance(npc.home_position);
                    let step = NPC_LEASH_SPEED * TICK_DT;
                    let stuck = self.leash_stuck.get(&npc_id).copied().unwrap_or(0);
                    if dist <= step || stuck >= LEASH_STUCK_TICKS {
                        if stuck > 0 {
                            self.leash_stuck.remove(&npc_id);
                        }
                        npc.position = npc.home_position;
                        npc.speed = 0.0;
                        npc.hp = npc.max_hp;
                        npc.ai = NpcAiState::Idle;
                        npc.patrol_index = 0;
                        npc.patrol_pause_until_tick = tick + npc.patrol_pause_ticks;
                    } else {
                        npc.yaw = yaw_towards(npc.position, npc.home_position);
                        npc.speed = step_npc_towards(
                            &mut npc.position,
                            npc.home_position,
                            step,
                            0.0,
                            self.terrain.as_ref(),
                            &self.collision,
                        );
                        // Count ticks in which a prop holds the NPC back.
                        if dist - npc.position.planar_distance(npc.home_position) < step * 0.25 {
                            *self.leash_stuck.entry(npc_id).or_insert(0) += 1;
                        }
                    }
                }
            }
        }

        for pid in stood_up_players {
            self.stand_up_player(pid);
        }
        for ev in events {
            self.broadcast(&ev);
        }
    }

    fn step_tick(&mut self) {
        self.step_tick_with_party(None);
    }

    fn step_tick_with_party(&mut self, parties: Option<&mut PartyManager>) {
        self.step_tick_inner(parties);
        self.flush_asset_notifications();
    }

    fn step_tick_inner(&mut self, parties: Option<&mut PartyManager>) {
        self.restore_discarded_economy_memory();
        self.tick += 1;
        self.step_ai_talk();
        self.tick_trades();
        let tick = self.tick;
        let mut respawn_events: Vec<ServerMessage> = Vec::new();
        let mut stood_up_from_move: Vec<u64> = Vec::new();
        let mut border_crossings: Vec<u64> = Vec::new();

        // 1. Step every player: movement, death/respawn, and out-of-combat regen.
        for player in self.players.values_mut() {
            if player.state == EntityState::Dead {
                player.speed = 0.0;
                if let Some(last_input) = player.pending_inputs.back() {
                    player.last_processed_seq = last_input.seq;
                }
                player.pending_inputs.clear();
                player.move_input_overflowed = false;
                if tick >= player.respawn_at_tick {
                    player.position = Vec3::new(0.0, self.terrain.height_at(0.0, 0.0), 0.0);
                    if self.zone_id == ZONE_3_ID {
                        // Kingsmarket has a fountain at the origin; respawn inside the gate.
                        let (x, z) = ZONE_3_PLAYER_SPAWN;
                        player.position = Vec3::new(x, self.terrain.height_at(x, z), z);
                    }
                    player.yaw = 0.0;
                    player.hp = player.max_hp;
                    player.resource = player.class_id.starting_resource();
                    player.effects.clear();
                    player.state = EntityState::Alive;
                    player.dirty.mark();
                    respawn_events.push(ServerMessage::CombatEvent {
                        zone_epoch: 0,
                        server_tick: tick,
                        source_id: player.entity_id,
                        target_id: player.entity_id,
                        ability_id: String::new(),
                        kind: CombatEventKind::Respawn,
                        amount: 0,
                        target_hp: player.hp,
                        target_max_hp: player.max_hp,
                    });
                }
                continue;
            }

            while let Some(&step_tick) = player.recent_move_step_ticks.front() {
                if tick.saturating_sub(step_tick) >= MOVE_RATE_WINDOW_TICKS {
                    player.recent_move_step_ticks.pop_front();
                } else {
                    break;
                }
            }

            player.move_credits = player
                .move_credits
                .saturating_add(MOVE_CREDIT_REFILL_PER_TICK)
                .min(MAX_MOVE_CREDITS);

            if player.loading_deadline_tick.is_some() {
                // Loading gate (ADR-0023 §8.3 step 7): movement is ignored
                // until the client acknowledges the transfer.
                if let Some(last_input) = player.pending_inputs.back() {
                    player.last_processed_seq = last_input.seq;
                }
                player.pending_inputs.clear();
                player.move_input_overflowed = false;
                player.speed = 0.0;
            }

            let mut steps_this_tick = 0usize;
            let mut crossed_border = false;
            while !crossed_border
                && steps_this_tick < MAX_MOVE_INPUTS_PER_TICK
                && player.move_credits >= MOVE_CREDIT_SCALE
                && player.recent_move_step_ticks.len() < MAX_MOVE_STEPS_PER_WINDOW
            {
                let Some(input) = player.pending_inputs.pop_front() else {
                    break;
                };
                if (input.forward != 0 || input.strafe != 0)
                    && player.posture == EntityPosture::Seated
                {
                    stood_up_from_move.push(player.entity_id);
                }
                let prev_pos = player.position;
                let prev_yaw = player.yaw;
                step_player_movement(
                    &mut player.position,
                    &mut player.yaw,
                    &mut player.speed,
                    &input,
                    self.terrain.as_ref(),
                    &self.collision,
                    self.zone_id,
                );
                player.last_processed_seq = input.seq;
                player.move_credits -= MOVE_CREDIT_SCALE;
                player.recent_move_step_ticks.push_back(tick);
                steps_this_tick += 1;
                if crate::zone_links::zone_links()
                    .crossing(
                        self.zone_id,
                        f64::from(player.position.x),
                        f64::from(player.position.z),
                    )
                    .is_some()
                {
                    crossed_border = true;
                    // The manager decides this crossing at the end of the tick,
                    // after every combat and damage source has run.
                    player.border_source_pos = Some(prev_pos);
                    border_crossings.push(player.entity_id);
                    // Stop consuming this player's queued movement.
                    if let Some(last_input) = player.pending_inputs.back() {
                        player.last_processed_seq = last_input.seq;
                    }
                    player.pending_inputs.clear();
                }
                if player.position != prev_pos || (player.yaw - prev_yaw).abs() > 1e-4 {
                    player.dirty.mark();
                }
            }
            if player.move_input_overflowed {
                // If the client flooded past the jitter buffer, acknowledge and discard excess
                // queued inputs that exceeded this tick's rate budget so floods cannot replay later.
                if let Some(last_input) = player.pending_inputs.back() {
                    player.last_processed_seq = last_input.seq;
                }
                player.pending_inputs.clear();
                player.move_input_overflowed = false;
            }
            if steps_this_tick == 0 {
                player.speed = 0.0;
            }

            let out_of_combat = player.last_combat_tick == 0
                || tick >= player.last_combat_tick + OUT_OF_COMBAT_DELAY_TICKS;

            // Out-of-combat HP regeneration: 5 HP/s (1 HP every 4 ticks) after 5 s (100 ticks).
            #[allow(clippy::manual_is_multiple_of)]
            let regen_due = (tick - player.last_combat_tick) % REGEN_INTERVAL_TICKS == 0;
            if player.hp < player.max_hp && out_of_combat && regen_due {
                player.hp = (player.hp + 1).min(player.max_hp);
                player.dirty.mark();
            }

            // Food heal over time (Kingsmarket): once per second, out of combat only.
            // Entering combat cancels the rest of the meal.
            if player.food_hot_remaining > 0 {
                if !out_of_combat || player.state != EntityState::Alive {
                    player.food_hot_remaining = 0;
                } else if tick % TICK_RATE_HZ as u64 == 0 {
                    let heal = player.food_hot_per_sec.min(player.food_hot_remaining);
                    player.food_hot_remaining -= heal;
                    if player.hp < player.max_hp {
                        player.hp = (player.hp + heal).min(player.max_hp);
                        player.dirty.mark();
                    }
                }
            }

            // Class resource regen / decay (`ADR-0006`):
            // - Mage Mana: +4/s in combat (+1 / 5 ticks), +12/s OOC (+3 / 5 ticks).
            // - Cleric Mana: +5/s in combat (+1 / 4 ticks), +14/s OOC (+7 / 10 ticks).
            // - Warrior Rage: -2/s OOC (-1 / 10 ticks).
            #[allow(clippy::manual_is_multiple_of)]
            match player.class_id {
                CharacterClass::Mage => {
                    if player.resource < player.max_resource && tick % 5 == 0 {
                        let gain = if out_of_combat { 3 } else { 1 };
                        player.resource = (player.resource + gain).min(player.max_resource);
                    }
                }
                CharacterClass::Cleric => {
                    if player.resource < player.max_resource {
                        if out_of_combat && tick % 10 == 0 {
                            player.resource = (player.resource + 7).min(player.max_resource);
                        } else if !out_of_combat && tick % 4 == 0 {
                            player.resource = (player.resource + 1).min(player.max_resource);
                        }
                    }
                }
                CharacterClass::Warrior => {
                    if out_of_combat && player.resource > 0 && tick % 10 == 0 {
                        player.resource = player.resource.saturating_sub(1);
                    }
                }
            }
        }

        self.pending_border_crossings.extend(border_crossings);
        for pid in stood_up_from_move {
            self.stand_up_player(pid);
        }
        for ev in respawn_events {
            self.broadcast(&ev);
        }

        // 2. Step active status effects (HoTs, DoTs, buffs, roots) and resolve any DoT kills.
        self.step_status_effects();
        self.drain_pending_kills(parties);

        // 3. Step NPC AI, patrols, combat, leashing, and respawns.
        self.step_npcs();

        // 3a. Step world-object timers (door auto-close & harvest node respawns).
        self.step_world_objects();

        // 3b. Expire unlooted world loot drops.
        self.step_loot_drops();

        // 3. Periodic 30-second autosave for dirty characters (non-blocking).
        #[allow(clippy::manual_is_multiple_of)]
        if tick % AUTOSAVE_INTERVAL_TICKS == 0 {
            let mut to_save = Vec::new();
            for player in self.players.values_mut() {
                if player.dirty.is_dirty() {
                    let mut record = player.to_character_record(self.zone_id);
                    if self.pending_border_crossings.contains(&player.entity_id) {
                        if let Some(source) = player.border_source_pos {
                            record.pos_x = source.x;
                            record.pos_y = source.y;
                            record.pos_z = source.z;
                        }
                    }
                    to_save.push(record);
                    player.dirty.clear();
                }
            }
            for rec in to_save {
                self.spawn_save(rec);
            }
        }

        self.step_ai_voice();

        // 4. Broadcast WorldSnapshot to every connected player.
        if self.players.is_empty() {
            return;
        }
        if !self.pending_border_crossings.is_empty() {
            // Publish only the final positions, after the manager decides
            // this tick's border crossings.
            self.deferred_border_snapshot = true;
            return;
        }
        self.broadcast_world_snapshot();
    }

    fn broadcast_world_snapshot(&mut self) {
        let mut entities: Vec<EntitySnapshot> =
            Vec::with_capacity(self.players.len() + self.npcs.len());
        for p in self.players.values() {
            entities.push(p.to_snapshot());
        }
        for n in self.npcs.values() {
            entities.push(n.to_snapshot());
        }

        for player in self.players.values() {
            let snapshot = ServerMessage::WorldSnapshot {
                zone_epoch: player.zone_epoch,
                server_tick: self.tick,
                last_processed_seq: player.last_processed_seq,
                entities: entities.clone(),
            };
            let _ = player.outbound.try_send(snapshot);
        }
    }

    /// Removes a player from this zone for a portal transfer, clearing NPC aggro
    /// and broadcasting `Despawn { reason: ZoneTransfer }` to remaining players.
    fn take_player_for_transfer(&mut self, entity_id: u64) -> Option<ZonePlayer> {
        let _ = self.flush_deferred_economy_saves();
        self.restore_discarded_economy_memory();
        self.cancel_trades_for_player(entity_id, "zone_transfer");
        self.stand_up_player(entity_id);
        self.forget_ai_talk(entity_id);
        let player = self.players.remove(&entity_id)?;
        for npc in self.npcs.values_mut() {
            if npc.target_id == Some(entity_id) {
                npc.target_id = None;
                if npc.ai == NpcAiState::Chasing {
                    npc.ai = NpcAiState::Leashing;
                }
            }
        }
        for other in self.players.values_mut() {
            if other.target_id == Some(entity_id) {
                other.target_id = None;
            }
        }
        self.broadcast(&ServerMessage::Despawn {
            zone_epoch: 0,
            entity_id,
            reason: DespawnReason::ZoneTransfer,
        });
        Some(player)
    }

    /// Inserts a transferring player into this destination zone, persists their
    /// new `(zone_id, x, y, z, yaw)`, sends `ZoneTransfer`, `WorldTimeSync`,
    /// destination `Spawn`s/`LootSpawn`s/`InventorySync`/`QuestSync`, and
    /// broadcasts their `Spawn` to existing players in this zone.
    #[allow(clippy::too_many_arguments)]
    fn accept_transferred_player(
        &mut self,
        mut player: ZonePlayer,
        from_zone_id: u32,
        dest_x: f32,
        dest_z: f32,
        dest_yaw: f32,
        world_time_hours: f32,
        day_length_seconds: f32,
        transfer_reason: &str,
        link_id: Option<String>,
        loading_deadline_tick: u64,
    ) {
        let dest_y = self.terrain.height_at(dest_x, dest_z);
        player.position = Vec3::new(dest_x, dest_y, dest_z);
        player.yaw = normalize_yaw(dest_yaw);
        player.speed = 0.0;
        player.target_id = None;
        if let Some(last_input) = player.pending_inputs.back() {
            player.last_processed_seq = last_input.seq;
        }
        player.pending_inputs.clear();
        player.move_input_overflowed = false;
        player.dirty.clear();

        player.zone_epoch = player.zone_epoch.saturating_add(1);
        let dest_epoch = player.zone_epoch;

        let dest_zone_name = zone_name(self.zone_id)
            .unwrap_or("Unknown Zone")
            .to_string();

        // 1. Send ZoneTransfer + immediate WorldTimeSync.
        let _ = player.outbound.try_send(ServerMessage::ZoneTransfer {
            from_zone_id,
            to_zone_id: self.zone_id,
            zone_name: dest_zone_name,
            position: player.position,
            yaw: player.yaw,
            world_time_hours,
            day_length_seconds,
            transfer_reason: transfer_reason.to_string(),
            link_id,
            transfer_epoch: dest_epoch,
            last_processed_seq: player.last_processed_seq,
        });
        let _ = player.outbound.try_send(ServerMessage::WorldTimeSync {
            time_of_day_hours: world_time_hours,
            day_length_seconds,
            server_tick: self.tick,
        });

        // 2. Send Spawn for every existing player in destination zone.
        for existing in self.players.values() {
            let _ = player.outbound.try_send(ServerMessage::Spawn {
                zone_epoch: dest_epoch,
                entity_id: existing.entity_id,
                kind: EntityKind::Player,
                archetype: ARCHETYPE_PLAYER.to_string(),
                name: existing.name.clone(),
                class_id: Some(existing.class_id),
                appearance: Some(existing.appearance),
                position: existing.position,
                yaw: existing.yaw,
                hp: existing.hp,
                max_hp: existing.max_hp,
                resource_type: Some(existing.class_id.resource_type()),
                resource: Some(existing.resource),
                max_resource: Some(existing.max_resource),
                level: existing.level,
                state: existing.state,
                equipment: Some(existing.assets.equipment().clone()),
            });
        }

        // 3. Send Spawn for every NPC in destination zone.
        for npc in self.npcs.values() {
            let _ = player.outbound.try_send(npc.to_spawn_message(dest_epoch));
        }

        // 4. Send LootSpawn for every active loot drop in destination zone.
        for drop in self.loot_drops.values() {
            let _ = player.outbound.try_send(drop.to_spawn_message(dest_epoch));
        }

        // 5. Confirm InventorySync, QuestSync, and WorldObjectSync after transfer.
        player.send_inventory_sync();
        player.send_quest_sync();
        let _ = player
            .outbound
            .try_send(self.build_world_object_sync(dest_epoch));

        // 6. Broadcast transferring player's Spawn to existing players in destination zone.
        let newcomer_spawn = ServerMessage::Spawn {
            zone_epoch: dest_epoch,
            entity_id: player.entity_id,
            kind: EntityKind::Player,
            archetype: ARCHETYPE_PLAYER.to_string(),
            name: player.name.clone(),
            class_id: Some(player.class_id),
            appearance: Some(player.appearance),
            position: player.position,
            yaw: player.yaw,
            hp: player.hp,
            max_hp: player.max_hp,
            resource_type: Some(player.class_id.resource_type()),
            resource: Some(player.resource),
            max_resource: Some(player.max_resource),
            level: player.level,
            state: player.state,
            equipment: Some(player.assets.equipment().clone()),
        };
        self.broadcast(&newcomer_spawn);

        player.loading_deadline_tick = Some(loading_deadline_tick);
        self.players.insert(player.entity_id, player);
    }

    /// Flushes all active player records synchronously on graceful server shutdown.
    async fn flush_all_on_shutdown(&mut self) {
        self.restore_discarded_economy_memory();
        let _ = self.flush_deferred_economy_saves();
        for player in self.players.values() {
            let rec = player.to_character_record(self.zone_id);
            let seq = self.store.next_save_seq(rec.id);
            if let Err(err) = self.store.save_seq(rec, seq).await {
                warn!(
                    entity_id = player.entity_id,
                    name = %player.name,
                    "failed to flush character on shutdown: {err}"
                );
            }
        }
    }
}

/// Spawns the isolated 20 Hz Zone Simulation actor and returns its `ZoneHandle`.
pub fn spawn_zone(
    zone_id: u32,
    respawn_scale: f32,
    store: Arc<dyn CharacterStore>,
    terrain: Arc<dyn TerrainSampler>,
    mut shutdown_rx: watch::Receiver<bool>,
) -> (ZoneHandle, tokio::task::JoinHandle<()>) {
    let (tx, mut rx) = mpsc::channel::<ZoneCommand>(1024);
    let current_tick = Arc::new(AtomicU64::new(0));
    let tick_counter = Arc::clone(&current_tick);

    let handle = ZoneHandle {
        zone_id,
        tx: tx.into(),
        current_tick,
        voice: None,
    };

    let task = tokio::spawn(async move {
        let mut economy_worker = economy_worker::EconomyWorker::spawn(Arc::clone(&store));
        let mut world = WorldState::new(zone_id, respawn_scale, store, terrain);
        world.economy_worker = Some(economy_worker.handle());
        let mut save_barriers = save_barrier::SaveBarriers::default();
        let mut interval = tokio::time::interval(Duration::from_millis(TICK_INTERVAL_MS));
        interval.set_missed_tick_behavior(MissedTickBehavior::Skip);

        info!(
            zone_id,
            npc_count = world.npcs.len(),
            respawn_scale,
            "zone simulation started at 20 Hz"
        );

        loop {
            tokio::select! {
                biased;
                _ = shutdown_rx.changed() => {
                    if *shutdown_rx.borrow() {
                        economy_worker.shutdown().await;
                        for res in economy_worker.drain_ready() {
                            world.apply_economy_result_standalone(res);
                        }
                        world.flush_all_on_shutdown().await;
                        save_barriers.flush(&world.store).await;
                        info!(zone_id, tick = world.tick, "zone simulation shutting down");
                        break;
                    }
                }
                Some(cmd) = rx.recv() => {
                    world.restore_discarded_economy_memory();
                    let cmd = match cmd {
                        ZoneCommand::WithEpoch {
                            entity_id,
                            zone_epoch,
                            inner,
                        } => match world.players.get(&entity_id) {
                            Some(p) if p.zone_epoch == zone_epoch => *inner,
                            Some(_) => {
                                if !matches!(*inner, ZoneCommand::MoveInput { .. }) {
                                    world.vendor_error_request_id =
                                        vendor_command_request_id(&inner);
                                    world.send_error_to(
                                        entity_id,
                                        ErrorCode::StaleState,
                                        "stale zone_epoch",
                                    );
                                    world.vendor_error_request_id = None;
                                }
                                continue;
                            }
                            None => continue,
                        },
                        other => other,
                    };
                    world.inventory_error_request_id = None;
                    let cmd = match cmd {
                        ZoneCommand::WithInventoryRequestId {
                            entity_id,
                            request_id,
                            inner,
                        } => {
                            if !crate::protocol::is_valid_request_id(&request_id) {
                                world.send_error_to(
                                    entity_id,
                                    ErrorCode::BadMessage,
                                    "request_id must be 1..=64 non-control ASCII characters",
                                );
                                continue;
                            }
                            world.inventory_error_request_id = Some(request_id);
                            *inner
                        }
                        other => other,
                    };
                    let (cmd, background) = cmd.into_leave_mode();
                    match cmd {
                        ZoneCommand::Join { entity_id, name, record, is_new_character, outbound, reply } => {
                            if economy_worker.handle().has_failed() {
                                let _ = reply.send(Err("persistence_failed: economy persistence worker stopped"));
                            } else if world.players.values().any(|p| p.character_id == record.id) {
                                let _ = reply.send(Err("character already active in zone"));
                            } else if save_barriers.contains_key(&record.id) {
                                let _ = reply.send(Err("character has pending save barrier"));
                            } else {
                                debug!(zone_id, entity_id, %name, "player joined zone");
                                world.handle_join(entity_id, name, *record, is_new_character, outbound);
                                let _ = reply.send(Ok(()));
                            }
                        }
                        ZoneCommand::EnsureSaveBarrierCleared { character_id, reply } => {
                            if world.players.values().any(|p| p.character_id == character_id) {
                                let _ = reply.send(Err("character still active in zone"));
                            } else {
                                let _ = reply.send(save_barriers.ensure_cleared(&world.store, character_id).await);
                            }
                        }
                        ZoneCommand::MoveInput { entity_id, input } => {
                            world.handle_move_input(entity_id, input);
                        }
                        ZoneCommand::TargetSelect { entity_id, target_id } => {
                            world.handle_target_select(entity_id, target_id);
                        }
                        ZoneCommand::AbilityUse { entity_id, ability_id, target_id } => {
                            world.handle_ability_use(entity_id, ability_id, target_id);
                        }
                        ZoneCommand::LootPickup { entity_id, loot_id } => {
                            world.handle_loot_pickup(entity_id, loot_id);
                        }
                        ZoneCommand::ItemEquip { entity_id, bag_slot } => {
                            world.handle_item_equip(entity_id, bag_slot);
                        }
                        ZoneCommand::ItemUnequip { entity_id, equip_slot } => {
                            world.handle_item_unequip(entity_id, equip_slot);
                        }
                        ZoneCommand::ItemUse { entity_id, bag_slot } => {
                            world.handle_item_use(entity_id, bag_slot);
                        }
                        ZoneCommand::ItemDrop { entity_id, bag_slot } => {
                            world.handle_item_drop(entity_id, bag_slot);
                        }
                        ZoneCommand::QuestAccept {
                            entity_id,
                            npc_entity_id,
                            quest_id,
                        } => {
                            world.handle_quest_accept(entity_id, npc_entity_id, quest_id);
                        }
                        ZoneCommand::QuestAbandon {
                            entity_id,
                            quest_id,
                        } => {
                            world.handle_quest_abandon(entity_id, quest_id);
                        }
                        ZoneCommand::QuestTurnIn {
                            entity_id,
                            npc_entity_id,
                            quest_id,
                        } => {
                            world.handle_quest_turn_in(entity_id, npc_entity_id, quest_id);
                        }
                        ZoneCommand::VendorCatalogRequest {
                            entity_id,
                            npc_entity_id,
                        } => {
                            world.handle_vendor_catalog_request(entity_id, npc_entity_id);
                        }
                        ZoneCommand::VendorBuy {
                            entity_id,
                            npc_entity_id,
                            item_id,
                            quantity,
                            request_id,
                        } => {
                            world.handle_vendor_buy(
                                entity_id,
                                npc_entity_id,
                                item_id,
                                quantity,
                                request_id,
                            );
                        }
                        ZoneCommand::VendorSell {
                            entity_id,
                            npc_entity_id,
                            bag_slot,
                            quantity,
                            request_id,
                        } => {
                            world.handle_vendor_sell(
                                entity_id,
                                npc_entity_id,
                                bag_slot,
                                quantity,
                                request_id,
                            );
                        }
                        ZoneCommand::TradeRequest {
                            entity_id,
                            target_entity_id,
                        } => {
                            world.handle_trade_request(entity_id, target_entity_id);
                        }
                        ZoneCommand::TradeRespond {
                            entity_id,
                            trade_id,
                            accept,
                        } => {
                            world.handle_trade_respond(entity_id, trade_id, accept);
                        }
                        ZoneCommand::TradeSetOffer {
                            entity_id,
                            trade_id,
                            items,
                            gold,
                        } => {
                            world.handle_trade_set_offer(entity_id, trade_id, items, gold);
                        }
                        ZoneCommand::TradeConfirm {
                            entity_id,
                            trade_id,
                            revision,
                            request_id,
                        } => {
                            world.handle_trade_confirm(entity_id, trade_id, revision, request_id);
                        }
                        ZoneCommand::TradeCancel {
                            entity_id,
                            trade_id,
                        } => {
                            world.handle_trade_cancel(entity_id, trade_id);
                        }
                        ZoneCommand::MailList { entity_id, page } => {
                            world.handle_mail_list(entity_id, page);
                        }
                        ZoneCommand::MailRead { entity_id, mail_id } => {
                            world.handle_mail_read(entity_id, mail_id);
                        }
                        ZoneCommand::MailSend {
                            entity_id,
                            recipient_name,
                            subject,
                            body,
                            items,
                            gold,
                            request_id,
                        } => {
                            world.handle_mail_send(
                                entity_id,
                                recipient_name,
                                subject,
                                body,
                                items,
                                gold,
                                request_id,
                            );
                        }
                        ZoneCommand::MailClaim {
                            entity_id,
                            mail_id,
                            request_id,
                        } => {
                            world.handle_mail_claim(entity_id, mail_id, request_id);
                        }
                        ZoneCommand::MailReturn {
                            entity_id,
                            mail_id,
                            request_id,
                        } => {
                            world.handle_mail_return(entity_id, mail_id, request_id);
                        }
                        ZoneCommand::MailDelete {
                            entity_id,
                            mail_id,
                            request_id,
                        } => {
                            world.handle_mail_delete(entity_id, mail_id, request_id);
                        }
                        ZoneCommand::MailBlock {
                            entity_id,
                            character_name,
                            blocked,
                            request_id,
                        } => {
                            world.handle_mail_block(entity_id, character_name, blocked, request_id);
                        }
                        ZoneCommand::PortalUse { entity_id, .. } => {
                            if let Some(player) = world.players.get(&entity_id) {
                                let _ = player.outbound.try_send(ServerMessage::error(
                                    ErrorCode::InvalidPortal,
                                    "portals require multi-zone manager",
                                ));
                            }
                        }
                        ZoneCommand::WorldObjectInteract {
                            entity_id,
                            object_id,
                        } => {
                            world.handle_world_object_interact(entity_id, object_id);
                        }
                        ZoneCommand::EmoteSit { entity_id } => {
                            world.handle_emote_sit(entity_id);
                        }
                        ZoneCommand::PartyInvite { entity_id, .. }
                        | ZoneCommand::PartyInviteResponse { entity_id, .. }
                        | ZoneCommand::PartyLeave { entity_id }
                        | ZoneCommand::PartyKick { entity_id, .. } => {
                            if let Some(player) = world.players.get(&entity_id) {
                                let _ = player.outbound.try_send(ServerMessage::error(
                                    ErrorCode::NotInParty,
                                    "parties require multi-zone manager",
                                ));
                            }
                        }
                        ZoneCommand::WhisperSend { entity_id, .. }
                        | ZoneCommand::FriendAdd { entity_id, .. }
                        | ZoneCommand::FriendRemove { entity_id, .. }
                        | ZoneCommand::FriendListRequest { entity_id }
                        | ZoneCommand::GuildCreate { entity_id, .. }
                        | ZoneCommand::GuildInvite { entity_id, .. }
                        | ZoneCommand::GuildInviteResponse { entity_id, .. }
                        | ZoneCommand::GuildLeave { entity_id }
                        | ZoneCommand::GuildKick { entity_id, .. }
                        | ZoneCommand::GuildPromote { entity_id, .. }
                        | ZoneCommand::GuildSetMotd { entity_id, .. }
                        | ZoneCommand::GuildDisband { entity_id } => {
                            if let Some(player) = world.players.get(&entity_id) {
                                let _ = player.outbound.try_send(ServerMessage::error(
                                    ErrorCode::BadMessage,
                                    "social features require multi-zone manager",
                                ));
                            }
                        }
                        ZoneCommand::CraftRequest {
                            entity_id,
                            station_object_id,
                            recipe_id,
                        } => {
                            world.handle_craft_request(entity_id, station_object_id, recipe_id);
                        }
                        ZoneCommand::Chat {
                            entity_id, text, ..
                        } => {
                            world.handle_chat(entity_id, text);
                        }
                        ZoneCommand::AiNpcReply(reply) => world.handle_ai_reply(reply),
                        ZoneCommand::LeaveInBackground { .. } => {
                            unreachable!("background leave is normalized before dispatch")
                        }
                        ZoneCommand::Leave {
                            entity_id,
                            reason,
                            reply,
                        } => {
                            debug!(zone_id, entity_id, ?reason, "player left zone");
                            let rec = world.handle_leave(entity_id, reason, false);
                            let outcome = if background {
                                if let Some(record) = rec {
                                    save_barriers.start(&world.store, record);
                                }
                                Ok(())
                            } else if let Some(record) = rec {
                                save_barriers.save_on_leave(&world.store, record).await
                            } else {
                                Ok(())
                            };
                            if let Some(tx) = reply {
                                let _ = tx.send(outcome);
                            }
                        }
                        ZoneCommand::ZoneTransferReady { .. } => {}
                        ZoneCommand::RegisterConnection { .. } => {}
                        ZoneCommand::DeleteCharacter {
                            account_id,
                            character_id,
                            reply,
                        } => {
                            let res = world
                                .store
                                .delete_character_checked(account_id, character_id)
                                .await;
                            let _ = reply.send(res);
                        }
                        ZoneCommand::WithInventoryRequestId { .. } => {
                            unreachable!("inventory request ID is unwrapped before dispatch")
                        }
                        ZoneCommand::WithEpoch {
                            entity_id,
                            zone_epoch,
                            inner,
                        } => {
                            if let Some(p) = world.players.get(&entity_id) {
                                if p.zone_epoch != zone_epoch {
                                    world.vendor_error_request_id =
                                        vendor_command_request_id(&inner);
                                    world.send_error_to(
                                        entity_id,
                                        ErrorCode::StaleState,
                                        "stale zone_epoch",
                                    );
                                    world.vendor_error_request_id = None;
                                }
                            }
                        }
                    }
                }
                _ = interval.tick() => {
                    for res in economy_worker.drain_ready() {
                        world.apply_economy_result_standalone(res);
                    }
                    world.step_tick();
                    tick_counter.store(world.tick, Ordering::Relaxed);
                }
            }
            world.inventory_error_request_id = None;
            world.flush_asset_notifications();
        }
    });

    (handle, task)
}

/// Static definition of a bidirectional Runestone Portal (ADR-0015).
#[derive(Debug, Clone, Copy)]
struct PortalDef {
    portal_id: &'static str,
    from_zone_id: u32,
    portal_x: f32,
    portal_z: f32,
    to_zone_id: u32,
    arrival_x: f32,
    arrival_z: f32,
    arrival_yaw: f32,
}

const PORTALS: &[PortalDef] = &[
    PortalDef {
        portal_id: PORTAL_Z1_TO_Z2,
        from_zone_id: STARTER_ZONE_ID,
        portal_x: 58.0,
        portal_z: -52.0,
        to_zone_id: ZONE_2_ID,
        arrival_x: -9.0,
        arrival_z: 9.0,
        arrival_yaw: 0.0,
    },
    PortalDef {
        portal_id: PORTAL_Z2_TO_Z1,
        from_zone_id: ZONE_2_ID,
        portal_x: -14.0,
        portal_z: 12.0,
        to_zone_id: STARTER_ZONE_ID,
        arrival_x: 54.0,
        arrival_z: -48.0,
        arrival_yaw: 0.0,
    },
    // Kingsmarket (Zone 3), placement from the Zone 3 spec (PR #197),
    // adjusted in Zone 1 for collider clearance.
    PortalDef {
        portal_id: PORTAL_Z1_TO_Z3,
        from_zone_id: STARTER_ZONE_ID,
        portal_x: -61.0,
        portal_z: -52.0,
        to_zone_id: ZONE_3_ID,
        arrival_x: -6.0,
        arrival_z: 60.0,
        arrival_yaw: 0.0,
    },
    PortalDef {
        portal_id: PORTAL_Z3_TO_Z1,
        from_zone_id: ZONE_3_ID,
        portal_x: -14.0,
        portal_z: 62.0,
        to_zone_id: STARTER_ZONE_ID,
        arrival_x: -57.0,
        arrival_z: -48.0,
        arrival_yaw: 0.0,
    },
    PortalDef {
        portal_id: PORTAL_Z2_TO_Z3,
        from_zone_id: ZONE_2_ID,
        portal_x: 14.0,
        portal_z: 12.0,
        to_zone_id: ZONE_3_ID,
        arrival_x: 6.0,
        arrival_z: 60.0,
        arrival_yaw: 0.0,
    },
    PortalDef {
        portal_id: PORTAL_Z3_TO_Z2,
        from_zone_id: ZONE_3_ID,
        portal_x: 14.0,
        portal_z: 62.0,
        to_zone_id: ZONE_2_ID,
        arrival_x: -9.0,
        arrival_z: 9.0,
        arrival_yaw: 0.0,
    },
];

fn lookup_portal(from_zone_id: u32, portal_id: &str) -> Option<&'static PortalDef> {
    PORTALS
        .iter()
        .find(|p| p.from_zone_id == from_zone_id && p.portal_id == portal_id)
}

/// Multi-zone authoritative coordinator (ADR-0015, Phase 14A).
///
/// Owns `zone_id -> WorldState` for all active zones (Zone 1: *Aethervale
/// Meadow*, Zone 2: *Ashenwood Hollow*), enforces strict per-zone
/// broadcast isolation, handles atomic bidirectional portal transfers, and
/// ticks the shared 24-hour `world_time_hours` clock.
/// Pending cross-zone guild invite awaiting target response (`ADR-0019`).
#[derive(Debug, Clone)]
struct PendingGuildInvite {
    guild_id: i64,
    inviter_character_id: i64,
    expires_at_tick: u64,
}

type PendingDeleteWaiter = (
    i64,
    oneshot::Sender<
        Result<crate::persistence::CharacterDeleteResult, crate::persistence::PersistenceError>,
    >,
);

struct PendingEconomyLeave {
    record: CharacterRecord,
    background: bool,
    reply: Option<oneshot::Sender<Result<(), &'static str>>>,
    _reserve_done: watch::Sender<bool>,
}

struct ZoneManager {
    zones: BTreeMap<u32, WorldState>,
    entity_zones: HashMap<u64, u32>,
    portal_cooldown_until_tick: HashMap<u64, u64>,
    parties: PartyManager,
    store: Arc<dyn CharacterStore>,
    economy_worker: economy_worker::EconomyWorker,
    save_barriers: save_barrier::SaveBarriers,
    pending_economy_leaves: BTreeMap<i64, PendingEconomyLeave>,
    pending_portal_transfers: BTreeMap<i64, (u64, String)>,
    pending_character_deletes: BTreeMap<i64, Vec<PendingDeleteWaiter>>,
    pending_guild_invites: HashMap<i64, PendingGuildInvite>,
    pending_guild_zone_syncs: Vec<i64>,
    connections: HashMap<u64, Arc<crate::session::SessionConnection>>,
    pending_friend_zone_syncs: Vec<i64>,
    tick: u64,
    world_clock: WorldClockConfig,
    world_time_hours: f32,
    day_length_seconds: f32,
}

impl ZoneManager {
    fn new(
        respawn_scale: f32,
        world_clock: WorldClockConfig,
        store: Arc<dyn CharacterStore>,
        zone_1_terrain: Arc<dyn TerrainSampler>,
        zone_2_terrain: Arc<dyn TerrainSampler>,
    ) -> Self {
        Self::new_with_zone_3(
            respawn_scale,
            world_clock,
            store,
            zone_1_terrain,
            zone_2_terrain,
            Arc::new(HeightmapTerrain::from_zone_3_spec()),
        )
    }

    fn new_with_zone_3(
        respawn_scale: f32,
        world_clock: WorldClockConfig,
        store: Arc<dyn CharacterStore>,
        zone_1_terrain: Arc<dyn TerrainSampler>,
        zone_2_terrain: Arc<dyn TerrainSampler>,
        zone_3_terrain: Arc<dyn TerrainSampler>,
    ) -> Self {
        let economy_worker = economy_worker::EconomyWorker::spawn(Arc::clone(&store));
        let worker_handle = economy_worker.handle();
        let mut zones = BTreeMap::new();
        let mut z1 = WorldState::new(
            STARTER_ZONE_ID,
            respawn_scale,
            Arc::clone(&store) as Arc<dyn CharacterStore>,
            zone_1_terrain,
        );
        z1.economy_departures_managed = true;
        z1.economy_worker = Some(worker_handle.clone());
        zones.insert(STARTER_ZONE_ID, z1);
        let mut z2 = WorldState::new(
            ZONE_2_ID,
            respawn_scale,
            Arc::clone(&store) as Arc<dyn CharacterStore>,
            zone_2_terrain,
        );
        z2.economy_departures_managed = true;
        z2.economy_worker = Some(worker_handle.clone());
        zones.insert(ZONE_2_ID, z2);
        let mut z3 = WorldState::new(
            ZONE_3_ID,
            respawn_scale,
            Arc::clone(&store) as Arc<dyn CharacterStore>,
            zone_3_terrain,
        );
        z3.economy_departures_managed = true;
        z3.economy_worker = Some(worker_handle);
        zones.insert(ZONE_3_ID, z3);
        Self {
            zones,
            entity_zones: HashMap::new(),
            portal_cooldown_until_tick: HashMap::new(),
            parties: PartyManager::new(),
            store,
            economy_worker,
            save_barriers: save_barrier::SaveBarriers::default(),
            pending_economy_leaves: BTreeMap::new(),
            pending_portal_transfers: BTreeMap::new(),
            pending_character_deletes: BTreeMap::new(),
            pending_guild_invites: HashMap::new(),
            pending_guild_zone_syncs: Vec::new(),
            connections: HashMap::new(),
            pending_friend_zone_syncs: Vec::new(),
            tick: 0,
            world_clock,
            world_time_hours: world_clock.initial_time_hours(),
            day_length_seconds: world_clock.day_length_secs(),
        }
    }

    async fn handle_join(
        &mut self,
        entity_id: u64,
        name: String,
        record: CharacterRecord,
        is_new_character: bool,
        outbound: mpsc::Sender<ServerMessage>,
    ) {
        let character_id = record.id;
        let target_zone_id = if self.zones.contains_key(&record.zone_id) {
            record.zone_id
        } else {
            STARTER_ZONE_ID
        };
        if let Some(zone) = self.zones.get_mut(&target_zone_id) {
            zone.handle_join(entity_id, name, record, is_new_character, outbound.clone());
            let _ = outbound.try_send(ServerMessage::WorldTimeSync {
                time_of_day_hours: self.current_world_time_hours(),
                day_length_seconds: self.day_length_seconds,
                server_tick: self.tick,
            });
            let _ = outbound.try_send(ServerMessage::CraftRecipesSync {
                zone_epoch: None,
                recipes: all_recipe_defs(),
            });
            self.entity_zones.insert(entity_id, target_zone_id);
        }

        if let Ok(guild_opt) = self.store.load_guild_for_character(character_id).await {
            if let Some(ref g) = guild_opt {
                self.set_online_player_guild(character_id, Some(g.id), Some(g.name.clone()));
                self.broadcast_guild_sync_row(g);
            } else {
                let _ = outbound.try_send(ServerMessage::GuildSync { guild: None });
            }
        }
        self.send_friend_list_sync(character_id).await;
        self.notify_reverse_friends(character_id).await;
        self.economy_worker
            .handle()
            .submit(economy_worker::EconomyJob::MailCounts {
                zone_id: None,
                character_id,
                only_if_unread: true,
            });
        self.economy_worker
            .handle()
            .submit(economy_worker::EconomyJob::MailBlockList {
                zone_id: None,
                entity_id: Some(entity_id),
                character_id,
            });
    }

    /// While a player is behind the loading gate, movement is ignored and
    /// interactions are rejected with `zone_loading` (ADR-0023 §8.3 step 7).
    fn reject_if_zone_loading(&self, cmd: &ZoneCommand) -> bool {
        let gated = |entity_id: u64| {
            self.find_player_by_entity_id(entity_id)
                .is_some_and(|(_, p)| p.loading_deadline_tick.is_some())
        };
        let (entity_id, interaction) = match cmd {
            ZoneCommand::MoveInput { entity_id, .. } => (*entity_id, false),
            ZoneCommand::TargetSelect { entity_id, .. }
            | ZoneCommand::AbilityUse { entity_id, .. }
            | ZoneCommand::LootPickup { entity_id, .. }
            | ZoneCommand::ItemEquip { entity_id, .. }
            | ZoneCommand::ItemUnequip { entity_id, .. }
            | ZoneCommand::ItemUse { entity_id, .. }
            | ZoneCommand::ItemDrop { entity_id, .. }
            | ZoneCommand::QuestAccept { entity_id, .. }
            | ZoneCommand::QuestAbandon { entity_id, .. }
            | ZoneCommand::QuestTurnIn { entity_id, .. }
            | ZoneCommand::VendorCatalogRequest { entity_id, .. }
            | ZoneCommand::VendorBuy { entity_id, .. }
            | ZoneCommand::VendorSell { entity_id, .. }
            | ZoneCommand::PortalUse { entity_id, .. }
            | ZoneCommand::WorldObjectInteract { entity_id, .. }
            | ZoneCommand::EmoteSit { entity_id }
            | ZoneCommand::CraftRequest { entity_id, .. } => (*entity_id, true),
            ZoneCommand::Chat {
                entity_id, channel, ..
            } if matches!(channel.as_str(), "say" | "yell" | "zone") => (*entity_id, true),
            _ => return false,
        };
        if !gated(entity_id) {
            return false;
        }
        if interaction {
            if let Some((_, p)) = self.find_player_by_entity_id(entity_id) {
                let _ = p.outbound.try_send(
                    ServerMessage::zone_error(
                        ErrorCode::ZoneLoading,
                        "zone is still loading",
                        p.zone_epoch,
                    )
                    .with_request_id(vendor_command_request_id(cmd)),
                );
            }
        }
        true
    }

    async fn flush_zone_syncs(&mut self) {
        for guild_id in std::mem::take(&mut self.pending_guild_zone_syncs) {
            self.broadcast_guild_sync(guild_id).await;
        }
        for cid in std::mem::take(&mut self.pending_friend_zone_syncs) {
            self.notify_reverse_friends(cid).await;
        }
    }

    /// Border handoffs detected during this tick's movement (ADR-0023 §8.3).
    fn process_border_crossings(&mut self) {
        let mut pending: Vec<(u32, u64)> = Vec::new();
        for (&zid, zone) in self.zones.iter_mut() {
            for eid in zone.pending_border_crossings.drain(..) {
                pending.push((zid, eid));
            }
        }
        for (from_zone_id, entity_id) in pending {
            self.border_handoff(from_zone_id, entity_id);
        }
    }

    fn border_handoff(&mut self, from_zone_id: u32, entity_id: u64) {
        let links = crate::zone_links::zone_links();
        let Some(source) = self.zones.get(&from_zone_id) else {
            return;
        };
        let Some(player) = source.players.get(&entity_id) else {
            return;
        };
        let Some((link, to_zone_id)) = links.crossing(
            from_zone_id,
            f64::from(player.position.x),
            f64::from(player.position.z),
        ) else {
            if let Some(p) = self
                .zones
                .get_mut(&from_zone_id)
                .and_then(|z| z.players.get_mut(&entity_id))
            {
                p.border_source_pos = None;
            }
            return;
        };
        let link_id = link.id.clone();
        let in_combat = player.last_combat_tick != 0
            && source.tick < player.last_combat_tick + OUT_OF_COMBAT_DELAY_TICKS;
        let refusal = if player.state != EntityState::Alive || player.hp == 0 {
            Some((ErrorCode::Dead, "cannot cross a zone border while dead"))
        } else if in_combat {
            Some((ErrorCode::InCombat, "cannot cross a zone border in combat"))
        } else if source.store.economy_in_flight(player.character_id) {
            Some((
                ErrorCode::EconomyConflict,
                "cannot cross a zone border while an economy operation is in flight",
            ))
        } else {
            None
        };
        if let Some((code, message)) = refusal {
            let target_u = if link.zones[0] == from_zone_id {
                crate::zone_links::HANDOFF_U - 0.05
            } else {
                crate::zone_links::HANDOFF_U
            };
            let (wx, wz) = links.to_world(
                from_zone_id,
                f64::from(player.position.x),
                f64::from(player.position.z),
            );
            let (_, lat) = link.project(wx, wz);
            let (dx, dz) = link.direction();
            let (fx, fz) = links.to_local(
                from_zone_id,
                link.start[0] + dx * target_u - dz * lat,
                link.start[1] + dz * target_u + dx * lat,
            );
            if let Some(source) = self.zones.get_mut(&from_zone_id) {
                if let Some(p) = source.players.get_mut(&entity_id) {
                    let previous = p.border_source_pos.take().filter(|prev| {
                        links
                            .crossing(from_zone_id, f64::from(prev.x), f64::from(prev.z))
                            .is_none()
                    });
                    p.position = previous.unwrap_or_else(|| {
                        let (x, z) = (fx as f32, fz as f32);
                        Vec3::new(x, source.terrain.height_at(x, z), z)
                    });
                    p.speed = 0.0;
                    p.pending_inputs.clear();
                    p.dirty.mark();
                }
                source.send_error_to(entity_id, code, message);
            }
            return;
        }
        let (wx, wz) = links.to_world(
            from_zone_id,
            f64::from(player.position.x),
            f64::from(player.position.z),
        );
        let (dest_x, dest_z) = links.to_local(to_zone_id, wx, wz);
        let (dest_x, dest_z) = (dest_x as f32, dest_z as f32);
        let yaw = player.yaw;

        // Commit destination zone and position before moving the player.
        {
            let Some(dest_zone) = self.zones.get(&to_zone_id) else {
                return;
            };
            let dest_y = dest_zone.terrain.height_at(dest_x, dest_z);
            let Some(source_zone) = self.zones.get_mut(&from_zone_id) else {
                return;
            };
            // Save and carry the restored assets if an earlier economy commit was discarded.
            let _ = source_zone.flush_deferred_economy_saves();
            source_zone.restore_discarded_economy_memory();
            let Some(player) = source_zone.players.get(&entity_id) else {
                return;
            };
            let mut dest_rec = player.to_character_record(to_zone_id);
            dest_rec.pos_x = dest_x;
            dest_rec.pos_y = dest_y;
            dest_rec.pos_z = dest_z;
            dest_rec.yaw = yaw;
            if !source_zone.commit_character_mutation(&dest_rec, "border_transfer") {
                source_zone.send_error_to(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "zone transfer could not be saved",
                );
                // Keep the player at the last valid source position (ADR-0023 §8.3).
                if let Some(p) = source_zone.players.get_mut(&entity_id) {
                    if let Some(prev) = p.border_source_pos.take() {
                        p.position = prev;
                    }
                    p.speed = 0.0;
                    p.dirty.mark();
                }
                return;
            }
        }

        // Cancel before moving either participant or sending ZoneTransfer.
        // Unsettled offers never moved assets, so cancellation changes no
        // asset revision and leaves both inventories and gold balances intact.
        if let Some(source) = self.zones.get_mut(&from_zone_id) {
            source.cancel_trades_for_player(entity_id, "zone_transfer");
        }

        let Some(player) = self
            .zones
            .get_mut(&from_zone_id)
            .and_then(|z| z.take_player_for_transfer(entity_id))
        else {
            return;
        };
        let world_time_hours = self.current_world_time_hours();
        if let Some(dest_zone) = self.zones.get_mut(&to_zone_id) {
            dest_zone.accept_transferred_player(
                player,
                from_zone_id,
                dest_x,
                dest_z,
                yaw,
                world_time_hours,
                self.day_length_seconds,
                "border",
                Some(link_id.clone()),
                self.tick + ZONE_LOADING_TIMEOUT_TICKS,
            );
            self.entity_zones.insert(entity_id, to_zone_id);
            if let Some((cid, gid)) = self
                .find_player_by_entity_id(entity_id)
                .map(|(_, p)| (p.character_id, p.guild_id))
            {
                if let Some(pid) = self.parties.party_id_for(cid) {
                    self.broadcast_party_sync(pid);
                }
                if let Some(guild_id) = gid {
                    self.pending_guild_zone_syncs.push(guild_id);
                }
                self.pending_friend_zone_syncs.push(cid);
            }
            debug!(
                entity_id,
                from_zone_id, to_zone_id, link_id, "border handoff"
            );
        }
    }

    /// Disconnects clients that did not acknowledge a transfer within 30 s.
    fn expire_loading_gates(&mut self) {
        let now = self.tick;
        for zone in self.zones.values_mut() {
            let expired: Vec<u64> = zone
                .players
                .iter()
                .filter(|(_, p)| p.loading_deadline_tick.is_some_and(|d| now >= d))
                .map(|(id, _)| *id)
                .collect();
            for id in expired {
                if let Some(p) = zone.players.get_mut(&id) {
                    debug!(
                        entity_id = id,
                        "zone transfer not acknowledged; disconnecting"
                    );
                    if let Some(conn) = self.connections.get(&id) {
                        conn.supersede();
                    }
                    // Closing the outbound channel ends the writer; the gateway
                    // also observes the superseded connection when registered.
                    p.loading_deadline_tick = None;
                }
            }
        }
    }

    async fn handle_portal_use(&mut self, entity_id: u64, portal_id: String) {
        let Some(&from_zone_id) = self.entity_zones.get(&entity_id) else {
            return;
        };

        // 1. Validate player state, portal id, range, and cooldown.
        let portal = {
            let Some(source_zone) = self.zones.get(&from_zone_id) else {
                return;
            };
            let Some(player) = source_zone.players.get(&entity_id) else {
                return;
            };
            if player.state != EntityState::Alive {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::Dead,
                    "cannot use portal while dead",
                ));
                return;
            }
            let Some(portal) = lookup_portal(from_zone_id, &portal_id) else {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::InvalidPortal,
                    format!("unknown portal '{portal_id}' for zone {from_zone_id}"),
                ));
                return;
            };
            let dist =
                (player.position.x - portal.portal_x).hypot(player.position.z - portal.portal_z);
            if dist > PORTAL_INTERACT_RANGE {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::OutOfRange,
                    format!(
                        "too far from portal '{}' ({dist:.2}m > {PORTAL_INTERACT_RANGE:.1}m)",
                        portal.portal_id
                    ),
                ));
                return;
            }
            let portal_pos = Vec3::new(
                portal.portal_x,
                source_zone
                    .terrain
                    .height_at(portal.portal_x, portal.portal_z),
                portal.portal_z,
            );
            if !source_zone.has_interaction_line_of_sight(player.position, portal_pos, None) {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::OutOfRange,
                    format!(
                        "portal '{}' is out of range (line of sight blocked)",
                        portal.portal_id
                    ),
                ));
                return;
            }
            if let Some(&until_tick) = self.portal_cooldown_until_tick.get(&entity_id) {
                if self.tick < until_tick {
                    let _ = player.outbound.try_send(ServerMessage::error(
                        ErrorCode::OnCooldown,
                        "portal transfer is on cooldown",
                    ));
                    return;
                }
            }
            portal
        };

        // 1b. Commit destination zone and position before transferring (ADR-0023 §8.3, F4).
        {
            let Some(dest_zone) = self.zones.get(&portal.to_zone_id) else {
                return;
            };
            let dest_y = dest_zone
                .terrain
                .height_at(portal.arrival_x, portal.arrival_z);
            let Some(source_zone) = self.zones.get_mut(&from_zone_id) else {
                return;
            };
            // Save and carry the restored assets if an earlier economy commit was discarded.
            let _ = source_zone.flush_deferred_economy_saves();
            source_zone.restore_discarded_economy_memory();
            let Some(player) = source_zone.players.get(&entity_id) else {
                return;
            };
            let mut dest_rec = player.to_character_record(portal.to_zone_id);
            dest_rec.pos_x = portal.arrival_x;
            dest_rec.pos_y = dest_y;
            dest_rec.pos_z = portal.arrival_z;
            dest_rec.yaw = normalize_yaw(portal.arrival_yaw);
            if !source_zone.commit_character_mutation(&dest_rec, "portal_transfer") {
                source_zone.send_error_to(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "zone transfer could not be saved",
                );
                return;
            }
        }

        // 2. Remove from source zone.
        let Some(player) = self
            .zones
            .get_mut(&from_zone_id)
            .and_then(|z| z.take_player_for_transfer(entity_id))
        else {
            return;
        };

        // 3. Insert into destination zone and record cooldown.
        let world_time_hours = self.current_world_time_hours();
        if let Some(dest_zone) = self.zones.get_mut(&portal.to_zone_id) {
            dest_zone.accept_transferred_player(
                player,
                from_zone_id,
                portal.arrival_x,
                portal.arrival_z,
                portal.arrival_yaw,
                world_time_hours,
                self.day_length_seconds,
                "portal",
                None,
                self.tick + ZONE_LOADING_TIMEOUT_TICKS,
            );
            self.entity_zones.insert(entity_id, portal.to_zone_id);
            self.portal_cooldown_until_tick
                .insert(entity_id, self.tick + PORTAL_COOLDOWN_TICKS);
            if let Some((cid, gid)) = self
                .find_player_by_entity_id(entity_id)
                .map(|(_, p)| (p.character_id, p.guild_id))
            {
                if let Some(pid) = self.parties.party_id_for(cid) {
                    self.broadcast_party_sync(pid);
                }
                if let Some(guild_id) = gid {
                    self.broadcast_guild_sync(guild_id).await;
                }
                self.notify_reverse_friends(cid).await;
            }
            debug!(
                entity_id,
                from_zone_id,
                to_zone_id = portal.to_zone_id,
                portal_id = portal.portal_id,
                "player transferred across zones"
            );
        }
    }

    fn find_player_by_entity_id(&self, entity_id: u64) -> Option<(u32, &ZonePlayer)> {
        let &zid = self.entity_zones.get(&entity_id)?;
        let player = self.zones.get(&zid)?.players.get(&entity_id)?;
        Some((zid, player))
    }

    fn find_player_by_character_id(&self, character_id: i64) -> Option<(u32, &ZonePlayer)> {
        for (&zid, zone) in &self.zones {
            if let Some(p) = zone
                .players
                .values()
                .find(|p| p.character_id == character_id)
            {
                return Some((zid, p));
            }
        }
        None
    }

    fn find_player_by_name(&self, name: &str) -> Option<(u32, &ZonePlayer)> {
        for (&zid, zone) in &self.zones {
            if let Some(p) = zone
                .players
                .values()
                .find(|p| p.name.eq_ignore_ascii_case(name))
            {
                return Some((zid, p));
            }
        }
        None
    }

    fn send_empty_party_sync(&self, character_id: i64) {
        if let Some((_, p)) = self.find_player_by_character_id(character_id) {
            let _ = p.outbound.try_send(ServerMessage::PartySync {
                party_id: None,
                leader_character_id: None,
                members: Vec::new(),
            });
        }
    }

    fn broadcast_party_sync(&self, party_id: u64) {
        let Some(party) = self.parties.get_party(party_id) else {
            return;
        };
        let mut snapshots = Vec::with_capacity(party.members.len());
        let mut outbounds = Vec::with_capacity(party.members.len());
        for &cid in &party.members {
            if let Some((zid, p)) = self.find_player_by_character_id(cid) {
                snapshots.push(PartyMemberSnapshot {
                    character_id: p.character_id,
                    entity_id: p.entity_id,
                    name: p.name.clone(),
                    class_id: p.class_id,
                    level: p.level,
                    zone_id: zid,
                    hp: p.hp,
                    max_hp: p.max_hp,
                    resource: p.resource,
                    max_resource: p.max_resource,
                    online: true,
                });
                outbounds.push(p.outbound.clone());
            }
        }
        let msg = ServerMessage::PartySync {
            party_id: Some(party.party_id),
            leader_character_id: Some(party.leader_character_id),
            members: snapshots,
        };
        for tx in outbounds {
            let _ = tx.try_send(msg.clone());
        }
    }

    fn apply_party_removal_outcome(&self, outcome: PartyRemovalOutcome) {
        match outcome {
            PartyRemovalOutcome::NotInParty => {}
            PartyRemovalOutcome::Disbanded { cleared_members } => {
                for cid in cleared_members {
                    self.send_empty_party_sync(cid);
                }
            }
            PartyRemovalOutcome::Updated {
                removed_character_id,
                remaining_party_id,
            } => {
                self.send_empty_party_sync(removed_character_id);
                self.broadcast_party_sync(remaining_party_id);
            }
        }
    }

    fn handle_party_invite(&mut self, entity_id: u64, target_name: String) {
        let Some((_, inviter)) = self.find_player_by_entity_id(entity_id) else {
            return;
        };
        let inviter_cid = inviter.character_id;
        let inviter_name = inviter.name.clone();
        let inviter_tx = inviter.outbound.clone();

        let trimmed = target_name.trim();
        let Some((_, target)) = self.find_player_by_name(trimmed) else {
            let _ = inviter_tx.try_send(ServerMessage::error(
                ErrorCode::PlayerNotFound,
                format!("player '{trimmed}' is not online"),
            ));
            return;
        };
        let target_cid = target.character_id;
        let target_tx = target.outbound.clone();

        match self
            .parties
            .create_invite(inviter_cid, inviter_name, target_cid, self.tick)
        {
            Ok(inv) => {
                let _ = target_tx.try_send(ServerMessage::PartyInviteReceived {
                    invite_id: inv.invite_id,
                    from_name: inv.from_name,
                    party_id: inv.party_id,
                });
            }
            Err((code, msg)) => {
                let _ = inviter_tx.try_send(ServerMessage::error(code, msg));
            }
        }
    }

    fn handle_party_invite_response(&mut self, entity_id: u64, invite_id: u64, accept: bool) {
        let Some((_, responder)) = self.find_player_by_entity_id(entity_id) else {
            return;
        };
        let responder_cid = responder.character_id;
        let responder_tx = responder.outbound.clone();

        let result = self
            .parties
            .respond_invite(responder_cid, invite_id, accept, true, self.tick);
        match result {
            Ok(Some(party_id)) => {
                self.broadcast_party_sync(party_id);
            }
            Ok(None) => {}
            Err((code, msg)) => {
                let _ = responder_tx.try_send(ServerMessage::error(code, msg));
            }
        }
    }

    fn handle_party_leave(&mut self, entity_id: u64) {
        let Some((_, player)) = self.find_player_by_entity_id(entity_id) else {
            return;
        };
        let cid = player.character_id;
        let tx = player.outbound.clone();
        let outcome = self.parties.remove_member(cid);
        if outcome == PartyRemovalOutcome::NotInParty {
            let _ = tx.try_send(ServerMessage::error(
                ErrorCode::NotInParty,
                "you are not in a party",
            ));
            return;
        }
        self.apply_party_removal_outcome(outcome);
    }

    fn handle_party_kick(&mut self, entity_id: u64, target_character_id: i64) {
        let Some((_, player)) = self.find_player_by_entity_id(entity_id) else {
            return;
        };
        let leader_cid = player.character_id;
        let tx = player.outbound.clone();
        match self.parties.kick_member(leader_cid, target_character_id) {
            Ok(outcome) => self.apply_party_removal_outcome(outcome),
            Err((code, msg)) => {
                let _ = tx.try_send(ServerMessage::error(code, msg));
            }
        }
    }

    fn handle_party_chat(&self, entity_id: u64, text: String) {
        let Some((_, sender)) = self.find_player_by_entity_id(entity_id) else {
            return;
        };
        let Some(party) = self.parties.party_for_character(sender.character_id) else {
            let _ = sender.outbound.try_send(ServerMessage::error(
                ErrorCode::NotInParty,
                "you are not in a party",
            ));
            return;
        };
        let broadcast = ServerMessage::ChatBroadcast {
            zone_epoch: None,
            channel: "party".to_string(),
            from_entity_id: sender.entity_id,
            from_name: sender.name.clone(),
            text,
            server_tick: self.tick,
            utterance_id: None,
        };
        for &cid in &party.members {
            if let Some((_, member)) = self.find_player_by_character_id(cid) {
                let _ = member.outbound.try_send(broadcast.clone());
            }
        }
    }

    fn set_online_player_guild(
        &mut self,
        character_id: i64,
        guild_id: Option<i64>,
        guild_name: Option<String>,
    ) {
        for zone in self.zones.values_mut() {
            for player in zone.players.values_mut() {
                if player.character_id == character_id {
                    player.guild_id = guild_id;
                    player.guild_name = guild_name;
                    return;
                }
            }
        }
    }

    fn build_friend_entries(&self, profiles: Vec<CharacterSocialProfile>) -> Vec<FriendEntry> {
        profiles
            .into_iter()
            .map(|p| {
                if let Some((zid, live)) = self.find_player_by_character_id(p.id) {
                    FriendEntry {
                        name: live.name.clone(),
                        class_id: live.class_id,
                        level: live.level,
                        online: true,
                        zone_id: zid,
                    }
                } else {
                    FriendEntry {
                        name: p.name,
                        class_id: p.class_id,
                        level: p.level,
                        online: false,
                        zone_id: p.zone_id,
                    }
                }
            })
            .collect()
    }

    async fn send_friend_list_sync(&self, character_id: i64) {
        let Some((_, player)) = self.find_player_by_character_id(character_id) else {
            return;
        };
        let outbound = player.outbound.clone();
        if let Ok(profiles) = self.store.list_friends(character_id).await {
            let friends = self.build_friend_entries(profiles);
            let _ = outbound.try_send(ServerMessage::FriendListSync { friends });
        }
    }

    async fn notify_reverse_friends(&self, target_character_id: i64) {
        if let Ok(watcher_ids) = self
            .store
            .list_reverse_friend_ids(target_character_id)
            .await
        {
            for watcher_cid in watcher_ids {
                if self.find_player_by_character_id(watcher_cid).is_some() {
                    self.send_friend_list_sync(watcher_cid).await;
                }
            }
        }
    }

    fn build_guild_info(&self, row: &PersistedGuildRow) -> GuildInfo {
        let members = row
            .members
            .iter()
            .map(|m| {
                if let Some((zid, live)) = self.find_player_by_character_id(m.character_id) {
                    GuildMemberInfo {
                        character_id: m.character_id,
                        name: live.name.clone(),
                        class_id: live.class_id,
                        level: live.level,
                        rank: m.rank,
                        online: true,
                        zone_id: zid,
                    }
                } else {
                    GuildMemberInfo {
                        character_id: m.character_id,
                        name: m.name.clone(),
                        class_id: m.class_id,
                        level: m.level,
                        rank: m.rank,
                        online: false,
                        zone_id: m.zone_id,
                    }
                }
            })
            .collect();
        GuildInfo {
            id: row.id,
            name: row.name.clone(),
            motd: row.motd.clone(),
            members,
        }
    }

    fn broadcast_guild_sync_row(&self, row: &PersistedGuildRow) {
        let info = self.build_guild_info(row);
        let msg = ServerMessage::GuildSync { guild: Some(info) };
        for m in &row.members {
            if let Some((_, p)) = self.find_player_by_character_id(m.character_id) {
                let _ = p.outbound.try_send(msg.clone());
            }
        }
    }

    async fn broadcast_guild_sync(&self, guild_id: i64) {
        if let Ok(Some(row)) = self.store.load_guild_by_id(guild_id).await {
            self.broadcast_guild_sync_row(&row);
        }
    }

    fn handle_whisper_send(&self, entity_id: u64, target_name: String, message: String) {
        let Some((_, sender)) = self.find_player_by_entity_id(entity_id) else {
            return;
        };
        let sender_name = sender.name.clone();
        let sender_cid = sender.character_id;
        let sender_out = sender.outbound.clone();

        let cleaned = match validate_chat_text(&message) {
            Ok(c) => c,
            Err(err) => {
                let _ = sender_out.try_send(ServerMessage::error(err.error_code(), err.message()));
                return;
            }
        };

        let Some((_, target)) = self.find_player_by_name(&target_name) else {
            let _ = sender_out.try_send(ServerMessage::error(
                ErrorCode::PlayerNotFound,
                format!("player '{}' is not online", target_name.trim()),
            ));
            return;
        };
        if target.character_id == sender_cid {
            let _ = sender_out.try_send(ServerMessage::error(
                ErrorCode::CannotTargetSelf,
                "cannot whisper yourself",
            ));
            return;
        }
        let target_name_canon = target.name.clone();
        let _ = target.outbound.try_send(ServerMessage::WhisperReceived {
            from_name: sender_name.clone(),
            to_name: target_name_canon.clone(),
            message: cleaned.clone(),
            outgoing: false,
        });
        let _ = sender_out.try_send(ServerMessage::WhisperReceived {
            from_name: sender_name,
            to_name: target_name_canon,
            message: cleaned,
            outgoing: true,
        });
    }

    async fn handle_friend_add(&self, entity_id: u64, target_name: String) {
        let Some((_, sender)) = self.find_player_by_entity_id(entity_id) else {
            return;
        };
        let caller_cid = sender.character_id;
        let outbound = sender.outbound.clone();

        let trimmed = target_name.trim().to_string();
        if trimmed.is_empty() {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::PlayerNotFound,
                "friend name cannot be empty",
            ));
            return;
        }

        let target = match self.store.find_character_by_name(trimmed.clone()).await {
            Ok(Some(t)) => t,
            Ok(None) => {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::PlayerNotFound,
                    format!("character '{trimmed}' does not exist"),
                ));
                return;
            }
            Err(_) => {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::BadMessage,
                    "failed to look up character",
                ));
                return;
            }
        };

        if target.id == caller_cid {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::CannotTargetSelf,
                "cannot add yourself as a friend",
            ));
            return;
        }

        if let Ok(existing) = self.store.list_friends(caller_cid).await {
            if existing.iter().any(|f| f.id == target.id) {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::AlreadyFriends,
                    format!("'{}' is already on your friend list", target.name),
                ));
                return;
            }
            if existing.len() >= MAX_FRIENDS {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::FriendListFull,
                    format!("friend list is full (max {MAX_FRIENDS})"),
                ));
                return;
            }
        }

        match self.store.add_friend(caller_cid, target.id).await {
            Ok(true) => {
                self.send_friend_list_sync(caller_cid).await;
            }
            Ok(false) => {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::AlreadyFriends,
                    format!("'{}' is already on your friend list", target.name),
                ));
            }
            Err(_) => {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::BadMessage,
                    "failed to add friend",
                ));
            }
        }
    }

    async fn handle_friend_remove(&self, entity_id: u64, target_name: String) {
        let Some((_, sender)) = self.find_player_by_entity_id(entity_id) else {
            return;
        };
        let caller_cid = sender.character_id;
        let outbound = sender.outbound.clone();

        let trimmed = target_name.trim().to_string();
        let target = match self.store.find_character_by_name(trimmed.clone()).await {
            Ok(Some(t)) => t,
            Ok(None) => {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::PlayerNotFound,
                    format!("character '{trimmed}' does not exist"),
                ));
                return;
            }
            Err(_) => {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::BadMessage,
                    "failed to look up character",
                ));
                return;
            }
        };

        match self.store.remove_friend(caller_cid, target.id).await {
            Ok(true) => {
                self.send_friend_list_sync(caller_cid).await;
            }
            Ok(false) => {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::NotFriends,
                    format!("'{}' is not on your friend list", target.name),
                ));
            }
            Err(_) => {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::BadMessage,
                    "failed to remove friend",
                ));
            }
        }
    }

    async fn handle_guild_create(&mut self, entity_id: u64, name: String) {
        let Some((zid, caller_cid, current_gold, existing_guild, outbound, base_rec)) =
            self.find_player_by_entity_id(entity_id).map(|(z, p)| {
                (
                    z,
                    p.character_id,
                    p.assets.gold(),
                    p.guild_id,
                    p.outbound.clone(),
                    p.to_character_record(z),
                )
            })
        else {
            return;
        };

        let Some(clean_name) = validate_guild_name(&name) else {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::InvalidGuildName,
                "guild name must be 3-24 ASCII letters, numbers, and single spaces",
            ));
            return;
        };

        if existing_guild.is_some() {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::AlreadyInGuild,
                "you are already in a guild",
            ));
            return;
        }
        if self.is_character_economy_in_flight(caller_cid) {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::EconomyConflict,
                "economy operation already in flight; retry the guild creation",
            ));
            return;
        }
        let Some(new_gold) = current_gold.checked_sub(GUILD_CREATE_COST_GOLD) else {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::InsufficientGold,
                format!("creating a guild costs {GUILD_CREATE_COST_GOLD} gold"),
            ));
            return;
        };

        let mut proposed_rec = base_rec;
        proposed_rec.gold = new_gold;
        let seq = self.store.next_save_seq(caller_cid);
        let guild_row = match self
            .store
            .commit_guild_create(clean_name, proposed_rec, seq)
            .await
        {
            Ok(g) => g,
            Err(GuildCreateError::NameTaken) => {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::GuildNameTaken,
                    "a guild with that name already exists",
                ));
                return;
            }
            Err(GuildCreateError::AlreadyInGuild) => {
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::AlreadyInGuild,
                    "you are already in a guild",
                ));
                return;
            }
            Err(GuildCreateError::Persistence(err)) => {
                tracing::error!(
                    character_id = caller_cid,
                    error = %err,
                    "guild creation commit failed"
                );
                let _ = outbound.try_send(ServerMessage::error(
                    ErrorCode::BadMessage,
                    "failed to create guild",
                ));
                return;
            }
        };

        if let Some(zone) = self.zones.get_mut(&zid) {
            if let Some(player) = zone.players.get_mut(&entity_id) {
                player.assets.set_gold(new_gold);
                player.guild_id = Some(guild_row.id);
                player.guild_name = Some(guild_row.name.clone());
                player.dirty.clear();
                player.send_inventory_sync();
            }
        }

        self.broadcast_guild_sync_row(&guild_row);
    }

    async fn handle_guild_invite(&mut self, entity_id: u64, target_name: String) {
        let Some((inviter_cid, inviter_name, inviter_guild_id, inviter_out)) =
            self.find_player_by_entity_id(entity_id).map(|(_, p)| {
                (
                    p.character_id,
                    p.name.clone(),
                    p.guild_id,
                    p.outbound.clone(),
                )
            })
        else {
            return;
        };

        let Some(guild_id) = inviter_guild_id else {
            let _ = inviter_out.try_send(ServerMessage::error(
                ErrorCode::NotInGuild,
                "you are not in a guild",
            ));
            return;
        };

        let Ok(Some(guild_row)) = self.store.load_guild_by_id(guild_id).await else {
            let _ = inviter_out.try_send(ServerMessage::error(
                ErrorCode::NotInGuild,
                "guild no longer exists",
            ));
            return;
        };

        let inviter_rank = guild_row
            .members
            .iter()
            .find(|m| m.character_id == inviter_cid)
            .map(|m| m.rank);
        if !matches!(inviter_rank, Some(GuildRank::Leader | GuildRank::Officer)) {
            let _ = inviter_out.try_send(ServerMessage::error(
                ErrorCode::InsufficientGuildRank,
                "only guild leaders and officers can invite players",
            ));
            return;
        }
        if guild_row.members.len() >= MAX_GUILD_MEMBERS {
            let _ = inviter_out.try_send(ServerMessage::error(
                ErrorCode::GuildFull,
                format!("guild is full (max {MAX_GUILD_MEMBERS} members)"),
            ));
            return;
        }

        let Some((target_cid, target_guild, target_out, target_canon)) =
            self.find_player_by_name(&target_name).map(|(_, p)| {
                (
                    p.character_id,
                    p.guild_id,
                    p.outbound.clone(),
                    p.name.clone(),
                )
            })
        else {
            let _ = inviter_out.try_send(ServerMessage::error(
                ErrorCode::PlayerNotFound,
                format!("player '{}' is not online", target_name.trim()),
            ));
            return;
        };

        if target_cid == inviter_cid {
            let _ = inviter_out.try_send(ServerMessage::error(
                ErrorCode::CannotTargetSelf,
                "cannot invite yourself to a guild",
            ));
            return;
        }
        if target_guild.is_some() {
            let _ = inviter_out.try_send(ServerMessage::error(
                ErrorCode::AlreadyInGuild,
                format!("'{target_canon}' is already in a guild"),
            ));
            return;
        }

        self.pending_guild_invites.insert(
            target_cid,
            PendingGuildInvite {
                guild_id: guild_row.id,
                inviter_character_id: inviter_cid,
                expires_at_tick: self.tick + GUILD_INVITE_TIMEOUT_TICKS,
            },
        );
        let _ = target_out.try_send(ServerMessage::GuildInviteReceived {
            guild_id: guild_row.id,
            guild_name: guild_row.name,
            inviter_name,
            timeout_secs: GUILD_INVITE_TIMEOUT_SECS,
        });
    }

    async fn handle_guild_invite_response(&mut self, entity_id: u64, guild_id: i64, accept: bool) {
        let Some((target_cid, target_name, existing_guild, target_out)) =
            self.find_player_by_entity_id(entity_id).map(|(_, p)| {
                (
                    p.character_id,
                    p.name.clone(),
                    p.guild_id,
                    p.outbound.clone(),
                )
            })
        else {
            return;
        };

        let Some(invite) = self.pending_guild_invites.remove(&target_cid) else {
            let _ = target_out.try_send(ServerMessage::error(
                ErrorCode::InviteNotFound,
                "no pending guild invite",
            ));
            return;
        };
        if invite.guild_id != guild_id || self.tick > invite.expires_at_tick {
            let _ = target_out.try_send(ServerMessage::error(
                ErrorCode::InviteNotFound,
                "guild invite expired or invalid",
            ));
            return;
        }

        if !accept {
            let _ = target_name;
            return;
        }

        if existing_guild.is_some() {
            let _ = target_out.try_send(ServerMessage::error(
                ErrorCode::AlreadyInGuild,
                "you are already in a guild",
            ));
            return;
        }

        let Ok(Some(guild_row)) = self.store.load_guild_by_id(guild_id).await else {
            let _ = target_out.try_send(ServerMessage::error(
                ErrorCode::NotInGuild,
                "guild no longer exists",
            ));
            return;
        };
        if guild_row.members.len() >= MAX_GUILD_MEMBERS {
            let _ =
                target_out.try_send(ServerMessage::error(ErrorCode::GuildFull, "guild is full"));
            return;
        }

        match self
            .store
            .add_guild_member(guild_id, target_cid, GuildRank::Member)
            .await
        {
            Ok(true) => {
                self.set_online_player_guild(
                    target_cid,
                    Some(guild_row.id),
                    Some(guild_row.name.clone()),
                );
                self.broadcast_guild_sync(guild_id).await;
            }
            Ok(false) => {
                let _ = target_out.try_send(ServerMessage::error(
                    ErrorCode::AlreadyInGuild,
                    "you are already in a guild",
                ));
            }
            Err(_) => {
                let _ = target_out.try_send(ServerMessage::error(
                    ErrorCode::BadMessage,
                    "failed to join guild",
                ));
            }
        }
    }

    async fn handle_guild_leave(&mut self, entity_id: u64) {
        let Some((caller_cid, guild_id_opt, outbound)) = self
            .find_player_by_entity_id(entity_id)
            .map(|(_, p)| (p.character_id, p.guild_id, p.outbound.clone()))
        else {
            return;
        };
        let Some(guild_id) = guild_id_opt else {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::NotInGuild,
                "you are not in a guild",
            ));
            return;
        };

        let Ok(Some(guild_row)) = self.store.load_guild_by_id(guild_id).await else {
            self.set_online_player_guild(caller_cid, None, None);
            let _ = outbound.try_send(ServerMessage::GuildSync { guild: None });
            return;
        };

        let is_leader = guild_row.leader_character_id == caller_cid;
        if is_leader {
            if let Some(successor) = guild_row
                .members
                .iter()
                .find(|m| m.character_id != caller_cid)
            {
                let _ = self
                    .store
                    .transfer_guild_leader(guild_id, caller_cid, successor.character_id, true)
                    .await;
                self.set_online_player_guild(caller_cid, None, None);
                let _ = outbound.try_send(ServerMessage::GuildSync { guild: None });
                self.broadcast_guild_sync(guild_id).await;
            } else {
                let _ = self.store.delete_guild(guild_id).await;
                self.set_online_player_guild(caller_cid, None, None);
                let _ = outbound.try_send(ServerMessage::GuildSync { guild: None });
            }
        } else {
            let _ = self.store.remove_guild_member(guild_id, caller_cid).await;
            self.set_online_player_guild(caller_cid, None, None);
            let _ = outbound.try_send(ServerMessage::GuildSync { guild: None });
            self.broadcast_guild_sync(guild_id).await;
        }
    }

    async fn handle_guild_kick(&mut self, entity_id: u64, target_name: String) {
        let Some((caller_cid, guild_id_opt, outbound)) = self
            .find_player_by_entity_id(entity_id)
            .map(|(_, p)| (p.character_id, p.guild_id, p.outbound.clone()))
        else {
            return;
        };
        let Some(guild_id) = guild_id_opt else {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::NotInGuild,
                "you are not in a guild",
            ));
            return;
        };

        let Ok(Some(guild_row)) = self.store.load_guild_by_id(guild_id).await else {
            return;
        };
        let caller_rank = guild_row
            .members
            .iter()
            .find(|m| m.character_id == caller_cid)
            .map(|m| m.rank);
        if !matches!(caller_rank, Some(GuildRank::Leader | GuildRank::Officer)) {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::InsufficientGuildRank,
                "only guild leaders and officers can kick members",
            ));
            return;
        }

        let target_lower = target_name.trim().to_ascii_lowercase();
        let Some(target) = guild_row
            .members
            .iter()
            .find(|m| m.name.to_ascii_lowercase() == target_lower)
        else {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::PlayerNotFound,
                format!("'{}' is not in your guild", target_name.trim()),
            ));
            return;
        };

        if target.character_id == caller_cid {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::CannotTargetSelf,
                "use GuildLeave to leave your own guild",
            ));
            return;
        }
        if target.rank == GuildRank::Leader
            || (caller_rank == Some(GuildRank::Officer) && target.rank != GuildRank::Member)
        {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::InsufficientGuildRank,
                "insufficient guild rank to kick that member",
            ));
            return;
        }

        let target_cid = target.character_id;
        let _ = self.store.remove_guild_member(guild_id, target_cid).await;
        self.set_online_player_guild(target_cid, None, None);
        if let Some((_, kicked)) = self.find_player_by_character_id(target_cid) {
            let _ = kicked
                .outbound
                .try_send(ServerMessage::GuildSync { guild: None });
        }
        self.broadcast_guild_sync(guild_id).await;
    }

    async fn handle_guild_promote(&mut self, entity_id: u64, target_name: String, rank: GuildRank) {
        let Some((caller_cid, guild_id_opt, outbound)) = self
            .find_player_by_entity_id(entity_id)
            .map(|(_, p)| (p.character_id, p.guild_id, p.outbound.clone()))
        else {
            return;
        };
        let Some(guild_id) = guild_id_opt else {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::NotInGuild,
                "you are not in a guild",
            ));
            return;
        };

        let Ok(Some(guild_row)) = self.store.load_guild_by_id(guild_id).await else {
            return;
        };
        if guild_row.leader_character_id != caller_cid {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::InsufficientGuildRank,
                "only the guild leader can change member ranks",
            ));
            return;
        }

        let target_lower = target_name.trim().to_ascii_lowercase();
        let Some(target) = guild_row
            .members
            .iter()
            .find(|m| m.name.to_ascii_lowercase() == target_lower)
        else {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::PlayerNotFound,
                format!("'{}' is not in your guild", target_name.trim()),
            ));
            return;
        };

        if target.character_id == caller_cid {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::CannotTargetSelf,
                "cannot change your own guild rank",
            ));
            return;
        }

        if rank == GuildRank::Leader {
            let _ = self
                .store
                .transfer_guild_leader(guild_id, caller_cid, target.character_id, false)
                .await;
        } else {
            let _ = self
                .store
                .update_guild_member_rank(guild_id, target.character_id, rank)
                .await;
        }
        self.broadcast_guild_sync(guild_id).await;
    }

    async fn handle_guild_set_motd(&self, entity_id: u64, motd: String) {
        let Some((caller_cid, guild_id_opt, outbound)) = self
            .find_player_by_entity_id(entity_id)
            .map(|(_, p)| (p.character_id, p.guild_id, p.outbound.clone()))
        else {
            return;
        };
        let Some(guild_id) = guild_id_opt else {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::NotInGuild,
                "you are not in a guild",
            ));
            return;
        };

        let Some(clean_motd) = validate_guild_motd(&motd) else {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::BadMessage,
                "guild MOTD must be <=200 characters without control characters",
            ));
            return;
        };

        let Ok(Some(guild_row)) = self.store.load_guild_by_id(guild_id).await else {
            return;
        };
        let caller_rank = guild_row
            .members
            .iter()
            .find(|m| m.character_id == caller_cid)
            .map(|m| m.rank);
        if !matches!(caller_rank, Some(GuildRank::Leader | GuildRank::Officer)) {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::InsufficientGuildRank,
                "only guild leaders and officers can update the MOTD",
            ));
            return;
        }

        let _ = self.store.update_guild_motd(guild_id, clean_motd).await;
        self.broadcast_guild_sync(guild_id).await;
    }

    async fn handle_guild_disband(&mut self, entity_id: u64) {
        let Some((caller_cid, guild_id_opt, outbound)) = self
            .find_player_by_entity_id(entity_id)
            .map(|(_, p)| (p.character_id, p.guild_id, p.outbound.clone()))
        else {
            return;
        };
        let Some(guild_id) = guild_id_opt else {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::NotInGuild,
                "you are not in a guild",
            ));
            return;
        };

        let Ok(Some(guild_row)) = self.store.load_guild_by_id(guild_id).await else {
            return;
        };
        if guild_row.leader_character_id != caller_cid {
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::InsufficientGuildRank,
                "only the guild leader can disband the guild",
            ));
            return;
        }

        let _ = self.store.delete_guild(guild_id).await;
        self.pending_guild_invites
            .retain(|_, inv| inv.guild_id != guild_id);
        for m in &guild_row.members {
            self.set_online_player_guild(m.character_id, None, None);
            if let Some((_, p)) = self.find_player_by_character_id(m.character_id) {
                let _ = p
                    .outbound
                    .try_send(ServerMessage::GuildSync { guild: None });
            }
        }
    }

    fn handle_guild_chat(&self, entity_id: u64, text: String) {
        let Some((_, sender)) = self.find_player_by_entity_id(entity_id) else {
            return;
        };
        let Some(guild_id) = sender.guild_id else {
            let _ = sender.outbound.try_send(ServerMessage::error(
                ErrorCode::NotInGuild,
                "you are not in a guild",
            ));
            return;
        };
        let broadcast = ServerMessage::ChatBroadcast {
            zone_epoch: None,
            channel: "guild".to_string(),
            from_entity_id: entity_id,
            from_name: sender.name.clone(),
            text,
            server_tick: self.tick,
            utterance_id: None,
        };
        for zone in self.zones.values() {
            for p in zone.players.values() {
                if p.guild_id == Some(guild_id) {
                    let _ = p.outbound.try_send(broadcast.clone());
                }
            }
        }
    }

    async fn handle_command(&mut self, mut cmd: ZoneCommand) {
        let mut context = None;
        if let ZoneCommand::WithInventoryRequestId {
            entity_id,
            request_id,
            inner,
        } = cmd
        {
            cmd = *inner;
            let Some(&zid) = self.entity_zones.get(&entity_id) else {
                return;
            };
            let Some(z) = self.zones.get_mut(&zid) else {
                return;
            };
            if !crate::protocol::is_valid_request_id(&request_id) {
                z.send_error_to(
                    entity_id,
                    ErrorCode::BadMessage,
                    "request_id must be 1..=64 non-control ASCII characters",
                );
                return;
            }
            z.inventory_error_request_id = Some(request_id);
            context = Some(zid);
        }
        self.handle_command_inner(cmd).await;
        if let Some(zid) = context {
            if let Some(z) = self.zones.get_mut(&zid) {
                z.inventory_error_request_id = None;
            }
        }
        for zone in self.zones.values_mut() {
            zone.flush_asset_notifications();
        }
    }

    async fn handle_command_inner(&mut self, cmd: ZoneCommand) {
        let (cmd, background) = cmd.into_leave_mode();
        if self.reject_if_zone_loading(&cmd) {
            return;
        }
        match cmd {
            ZoneCommand::RegisterConnection {
                entity_id,
                connection,
            } => {
                self.connections.insert(entity_id, connection);
            }
            ZoneCommand::Join {
                entity_id,
                name,
                record,
                is_new_character,
                outbound,
                reply,
            } => {
                if self.economy_worker.handle().has_failed() {
                    let _ = reply.send(Err(
                        "persistence_failed: economy persistence worker stopped",
                    ));
                } else if self.find_player_by_character_id(record.id).is_some() {
                    warn!(
                        character_id = record.id,
                        entity_id, "rejecting join: character already has a live entity in zone"
                    );
                    let _ = reply.send(Err("character already active in zone"));
                } else if self.save_barriers.contains_key(&record.id) {
                    warn!(
                        character_id = record.id,
                        entity_id, "rejecting join: character has pending save barrier"
                    );
                    let _ = reply.send(Err("character has pending save barrier"));
                } else {
                    debug!(
                        zone_id = record.zone_id,
                        entity_id,
                        %name,
                        "player joined zone manager"
                    );
                    self.handle_join(entity_id, name, *record, is_new_character, outbound)
                        .await;
                    let _ = reply.send(Ok(()));
                }
            }
            ZoneCommand::EnsureSaveBarrierCleared {
                character_id,
                reply,
            } => {
                if self.find_player_by_character_id(character_id).is_some() {
                    let _ = reply.send(Err("character still active in zone"));
                } else {
                    let result = self
                        .save_barriers
                        .ensure_cleared(&self.store, character_id)
                        .await;
                    let _ = reply.send(result);
                }
            }
            ZoneCommand::PortalUse {
                entity_id,
                portal_id,
            } => {
                let in_flight_cid = self
                    .find_player_by_entity_id(entity_id)
                    .map(|(_, p)| p.character_id)
                    .filter(|&cid| self.is_character_economy_in_flight(cid));
                if let Some(cid) = in_flight_cid {
                    self.pending_portal_transfers
                        .insert(cid, (entity_id, portal_id));
                } else {
                    self.handle_portal_use(entity_id, portal_id).await;
                }
            }
            ZoneCommand::MoveInput { entity_id, input } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_move_input(entity_id, input);
                    }
                }
            }
            ZoneCommand::TargetSelect {
                entity_id,
                target_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_target_select(entity_id, target_id);
                    }
                }
            }
            ZoneCommand::AbilityUse {
                entity_id,
                ability_id,
                target_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_ability_use_with_party(
                            entity_id,
                            ability_id,
                            target_id,
                            Some(&mut self.parties),
                        );
                    }
                }
            }
            ZoneCommand::WorldObjectInteract {
                entity_id,
                object_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_world_object_interact(entity_id, object_id);
                    }
                }
            }
            ZoneCommand::EmoteSit { entity_id } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_emote_sit(entity_id);
                    }
                }
            }
            ZoneCommand::PartyInvite {
                entity_id,
                target_name,
            } => {
                self.handle_party_invite(entity_id, target_name);
            }
            ZoneCommand::PartyInviteResponse {
                entity_id,
                invite_id,
                accept,
            } => {
                self.handle_party_invite_response(entity_id, invite_id, accept);
            }
            ZoneCommand::PartyLeave { entity_id } => {
                self.handle_party_leave(entity_id);
            }
            ZoneCommand::PartyKick {
                entity_id,
                target_character_id,
            } => {
                self.handle_party_kick(entity_id, target_character_id);
            }
            ZoneCommand::WhisperSend {
                entity_id,
                target_name,
                message,
            } => {
                self.handle_whisper_send(entity_id, target_name, message);
            }
            ZoneCommand::FriendAdd {
                entity_id,
                target_name,
            } => {
                self.handle_friend_add(entity_id, target_name).await;
            }
            ZoneCommand::FriendRemove {
                entity_id,
                target_name,
            } => {
                self.handle_friend_remove(entity_id, target_name).await;
            }
            ZoneCommand::FriendListRequest { entity_id } => {
                if let Some((_, p)) = self.find_player_by_entity_id(entity_id) {
                    let cid = p.character_id;
                    self.send_friend_list_sync(cid).await;
                }
            }
            ZoneCommand::GuildCreate { entity_id, name } => {
                self.handle_guild_create(entity_id, name).await;
            }
            ZoneCommand::GuildInvite {
                entity_id,
                target_name,
            } => {
                self.handle_guild_invite(entity_id, target_name).await;
            }
            ZoneCommand::GuildInviteResponse {
                entity_id,
                guild_id,
                accept,
            } => {
                self.handle_guild_invite_response(entity_id, guild_id, accept)
                    .await;
            }
            ZoneCommand::GuildLeave { entity_id } => {
                self.handle_guild_leave(entity_id).await;
            }
            ZoneCommand::GuildKick {
                entity_id,
                target_name,
            } => {
                self.handle_guild_kick(entity_id, target_name).await;
            }
            ZoneCommand::GuildPromote {
                entity_id,
                target_name,
                rank,
            } => {
                self.handle_guild_promote(entity_id, target_name, rank)
                    .await;
            }
            ZoneCommand::GuildSetMotd { entity_id, motd } => {
                self.handle_guild_set_motd(entity_id, motd).await;
            }
            ZoneCommand::GuildDisband { entity_id } => {
                self.handle_guild_disband(entity_id).await;
            }
            ZoneCommand::CraftRequest {
                entity_id,
                station_object_id,
                recipe_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_craft_request(entity_id, station_object_id, recipe_id);
                    }
                }
            }
            ZoneCommand::LootPickup { entity_id, loot_id } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_loot_pickup(entity_id, loot_id);
                    }
                }
            }
            ZoneCommand::ItemEquip {
                entity_id,
                bag_slot,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_item_equip(entity_id, bag_slot);
                    }
                }
            }
            ZoneCommand::ItemUnequip {
                entity_id,
                equip_slot,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_item_unequip(entity_id, equip_slot);
                    }
                }
            }
            ZoneCommand::ItemUse {
                entity_id,
                bag_slot,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_item_use(entity_id, bag_slot);
                    }
                }
            }
            ZoneCommand::ItemDrop {
                entity_id,
                bag_slot,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_item_drop(entity_id, bag_slot);
                    }
                }
            }
            ZoneCommand::QuestAccept {
                entity_id,
                npc_entity_id,
                quest_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_quest_accept(entity_id, npc_entity_id, quest_id);
                    }
                }
            }
            ZoneCommand::QuestAbandon {
                entity_id,
                quest_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_quest_abandon(entity_id, quest_id);
                    }
                }
            }
            ZoneCommand::QuestTurnIn {
                entity_id,
                npc_entity_id,
                quest_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_quest_turn_in(entity_id, npc_entity_id, quest_id);
                    }
                }
            }
            ZoneCommand::VendorCatalogRequest {
                entity_id,
                npc_entity_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get(&zid) {
                        z.handle_vendor_catalog_request(entity_id, npc_entity_id);
                    }
                }
            }
            ZoneCommand::VendorBuy {
                entity_id,
                npc_entity_id,
                item_id,
                quantity,
                request_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_vendor_buy(
                            entity_id,
                            npc_entity_id,
                            item_id,
                            quantity,
                            request_id,
                        );
                    }
                }
            }
            ZoneCommand::VendorSell {
                entity_id,
                npc_entity_id,
                bag_slot,
                quantity,
                request_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_vendor_sell(
                            entity_id,
                            npc_entity_id,
                            bag_slot,
                            quantity,
                            request_id,
                        );
                    }
                }
            }
            ZoneCommand::TradeRequest {
                entity_id,
                target_entity_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_trade_request(entity_id, target_entity_id);
                    }
                }
            }
            ZoneCommand::TradeRespond {
                entity_id,
                trade_id,
                accept,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_trade_respond(entity_id, trade_id, accept);
                    }
                }
            }
            ZoneCommand::TradeSetOffer {
                entity_id,
                trade_id,
                items,
                gold,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_trade_set_offer(entity_id, trade_id, items, gold);
                    }
                }
            }
            ZoneCommand::TradeConfirm {
                entity_id,
                trade_id,
                revision,
                request_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_trade_confirm(entity_id, trade_id, revision, request_id);
                    }
                }
            }
            ZoneCommand::TradeCancel {
                entity_id,
                trade_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_trade_cancel(entity_id, trade_id);
                    }
                }
            }
            ZoneCommand::MailList { entity_id, page } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_mail_list(entity_id, page);
                    }
                }
            }
            ZoneCommand::MailRead { entity_id, mail_id } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_mail_read(entity_id, mail_id);
                    }
                }
            }
            ZoneCommand::MailSend {
                entity_id,
                recipient_name,
                subject,
                body,
                items,
                gold,
                request_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_mail_send(
                            entity_id,
                            recipient_name,
                            subject,
                            body,
                            items,
                            gold,
                            request_id,
                        );
                    }
                }
            }
            ZoneCommand::MailClaim {
                entity_id,
                mail_id,
                request_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_mail_claim(entity_id, mail_id, request_id);
                    }
                }
            }
            ZoneCommand::MailReturn {
                entity_id,
                mail_id,
                request_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_mail_return(entity_id, mail_id, request_id);
                    }
                }
            }
            ZoneCommand::MailDelete {
                entity_id,
                mail_id,
                request_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_mail_delete(entity_id, mail_id, request_id);
                    }
                }
            }
            ZoneCommand::MailBlock {
                entity_id,
                character_name,
                blocked,
                request_id,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_mail_block(entity_id, character_name, blocked, request_id);
                    }
                }
            }
            ZoneCommand::ZoneTransferReady {
                entity_id,
                transfer_epoch,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(p) = self
                        .zones
                        .get_mut(&zid)
                        .and_then(|z| z.players.get_mut(&entity_id))
                    {
                        // Only the acknowledgement for the current transfer
                        // opens the gate; stale epochs are ignored.
                        if p.loading_deadline_tick.is_some() && p.zone_epoch == transfer_epoch {
                            p.loading_deadline_tick = None;
                        }
                    }
                }
                if let Some((_, p)) = self.find_player_by_entity_id(entity_id) {
                    debug!(
                        entity_id,
                        transfer_epoch,
                        current_epoch = p.zone_epoch,
                        "received ZoneTransferReady"
                    );
                }
            }
            ZoneCommand::DeleteCharacter {
                account_id,
                character_id,
                reply,
            } => {
                if self.is_character_economy_in_flight(character_id)
                    || self.pending_economy_leaves.contains_key(&character_id)
                {
                    self.pending_character_deletes
                        .entry(character_id)
                        .or_default()
                        .push((account_id, reply));
                } else {
                    let store = Arc::clone(&self.store);
                    let barriers = self.save_barriers.clone();
                    tokio::spawn(async move {
                        let _ = barriers.ensure_cleared(&store, character_id).await;
                        let res = store
                            .delete_character_checked(account_id, character_id)
                            .await;
                        let _ = reply.send(res);
                    });
                }
            }
            ZoneCommand::WithEpoch {
                entity_id,
                zone_epoch,
                inner,
            } => {
                if let Some((_, player)) = self.find_player_by_entity_id(entity_id) {
                    if player.zone_epoch != zone_epoch {
                        if !matches!(*inner, ZoneCommand::MoveInput { .. }) {
                            let _ = player.outbound.try_send(
                                ServerMessage::zone_error(
                                    ErrorCode::StaleState,
                                    "stale zone_epoch",
                                    player.zone_epoch,
                                )
                                .with_request_id(vendor_command_request_id(&inner)),
                            );
                        }
                        return;
                    }
                }
                Box::pin(self.handle_command(*inner)).await;
            }
            ZoneCommand::Chat {
                entity_id,
                channel,
                text,
            } => {
                if channel == "party" {
                    self.handle_party_chat(entity_id, text);
                } else if channel == "guild" {
                    self.handle_guild_chat(entity_id, text);
                } else if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_chat(entity_id, text);
                    }
                }
            }
            ZoneCommand::AiNpcReply(reply) => {
                if let Some(z) = self.zones.get_mut(&ZONE_2_ID) {
                    z.handle_ai_reply(reply);
                }
            }
            ZoneCommand::WithInventoryRequestId { .. } => {
                unreachable!("inventory request ID is unwrapped before dispatch")
            }
            ZoneCommand::LeaveInBackground { .. } => {
                unreachable!("background leave is normalized before dispatch")
            }
            ZoneCommand::Leave {
                entity_id,
                reason,
                mut reply,
            } => {
                self.portal_cooldown_until_tick.remove(&entity_id);
                self.connections.remove(&entity_id);
                let departing_info = self
                    .find_player_by_entity_id(entity_id)
                    .map(|(_, p)| (p.character_id, p.guild_id));
                let mut rec = if let Some(zid) = self.entity_zones.remove(&entity_id) {
                    debug!(zone_id = zid, entity_id, ?reason, "player left zone");
                    self.zones
                        .get_mut(&zid)
                        .and_then(|z| z.handle_leave(entity_id, reason, false))
                } else {
                    None
                };
                let in_flight_on_leave = rec
                    .as_ref()
                    .is_some_and(|r| self.is_character_economy_in_flight(r.id));
                if in_flight_on_leave {
                    if let Some(record) = rec.take() {
                        let cid = record.id;
                        let reserve_done = self.save_barriers.reserve_for_economy(record.clone());
                        let deferred_reply = if background {
                            if let Some(tx) = reply.take() {
                                let _ = tx.send(Ok(()));
                            }
                            None
                        } else {
                            reply.take()
                        };
                        self.pending_economy_leaves.insert(
                            cid,
                            PendingEconomyLeave {
                                record,
                                background,
                                reply: deferred_reply,
                                _reserve_done: reserve_done,
                            },
                        );
                    }
                } else if background {
                    if let Some(record) = rec {
                        self.save_barriers.start(&self.store, record);
                    }
                    if let Some(tx) = reply.take() {
                        let _ = tx.send(Ok(()));
                    }
                    rec = None;
                }
                if let Some((cid, gid)) = departing_info {
                    self.pending_guild_invites.remove(&cid);
                    self.pending_guild_invites
                        .retain(|_, inv| inv.inviter_character_id != cid);
                    let outcome = self.parties.handle_disconnect(cid);
                    self.apply_party_removal_outcome(outcome);
                    if let Some(guild_id) = gid {
                        self.broadcast_guild_sync(guild_id).await;
                    }
                    self.notify_reverse_friends(cid).await;
                }
                let save_outcome = if background {
                    // The final-save barrier was registered above; acknowledge now
                    // without waiting for SQLite.
                    Ok(())
                } else if let Some(record) = rec {
                    self.save_barriers.save_on_leave(&self.store, record).await
                } else {
                    Ok(())
                };
                if let Some(tx) = reply {
                    let _ = tx.send(save_outcome);
                }
            }
        }
    }

    fn current_world_time_hours(&self) -> f32 {
        match self.world_clock {
            WorldClockConfig::Realtime => current_local_time_hours(),
            WorldClockConfig::Synthetic { .. } => self.world_time_hours,
        }
    }

    fn is_character_economy_in_flight(&self, character_id: i64) -> bool {
        self.store.economy_in_flight(character_id)
            || self
                .zones
                .values()
                .any(|z| z.is_economy_in_flight(character_id))
    }

    fn apply_economy_results(&mut self) -> Vec<(u64, String)> {
        let results = self.economy_worker.drain_ready();
        if results.is_empty() {
            let waiting = self
                .pending_economy_leaves
                .keys()
                .chain(self.pending_character_deletes.keys())
                .chain(self.pending_portal_transfers.keys())
                .any(|&cid| !self.is_character_economy_in_flight(cid));
            if !waiting {
                return Vec::new();
            }
        }
        for res in results {
            let target_zone = match &res {
                economy_worker::EconomyJobResult::VendorBuy { zone_id, .. }
                | economy_worker::EconomyJobResult::VendorSell { zone_id, .. }
                | economy_worker::EconomyJobResult::TradeSettle { zone_id, .. }
                | economy_worker::EconomyJobResult::MailSend { zone_id, .. }
                | economy_worker::EconomyJobResult::MailClaim { zone_id, .. }
                | economy_worker::EconomyJobResult::MailReturn { zone_id, .. }
                | economy_worker::EconomyJobResult::MailDelete { zone_id, .. }
                | economy_worker::EconomyJobResult::PartyOverflow { zone_id, .. }
                | economy_worker::EconomyJobResult::IdempotencyFallback { zone_id, .. }
                | economy_worker::EconomyJobResult::MailList { zone_id, .. }
                | economy_worker::EconomyJobResult::MailRead { zone_id, .. }
                | economy_worker::EconomyJobResult::MailBlock { zone_id, .. } => Some(*zone_id),
                economy_worker::EconomyJobResult::MailCounts { zone_id, .. }
                | economy_worker::EconomyJobResult::MailBlockList { zone_id, .. } => *zone_id,
                economy_worker::EconomyJobResult::MailExpirySweep { .. }
                | economy_worker::EconomyJobResult::PurgeEconomyRecords { .. } => None,
            };
            let (offline_updates, notices) = if let Some(zid) = target_zone {
                if let Some(z) = self.zones.get_mut(&zid) {
                    z.apply_economy_result_local(res)
                } else {
                    (Vec::new(), Vec::new())
                }
            } else {
                match res {
                    economy_worker::EconomyJobResult::MailCounts {
                        character_id,
                        only_if_unread,
                        counts,
                        ..
                    } => {
                        if let Some(c) = counts {
                            for z in self.zones.values() {
                                z.deliver_mail_notice_for_character(
                                    character_id,
                                    c,
                                    only_if_unread,
                                );
                            }
                        }
                        (Vec::new(), Vec::new())
                    }
                    economy_worker::EconomyJobResult::MailBlockList {
                        entity_id,
                        character_id,
                        outcome,
                        ..
                    } => {
                        match outcome {
                            Ok(blocked_characters) => {
                                for z in self.zones.values() {
                                    let target = entity_id
                                        .and_then(|eid| z.players.get(&eid))
                                        .or_else(|| {
                                            z.players
                                                .values()
                                                .find(|p| p.character_id == character_id)
                                        });
                                    if let Some(p) = target {
                                        let _ = p.outbound.try_send(ServerMessage::MailBlockList {
                                            blocked_characters,
                                        });
                                        break;
                                    }
                                }
                            }
                            Err(err) => {
                                tracing::error!(character_id, error = %err, "failed to load mail block list on login");
                            }
                        }
                        (Vec::new(), Vec::new())
                    }
                    economy_worker::EconomyJobResult::MailExpirySweep {
                        outcome,
                        returned_counts,
                    } => {
                        if let Err(err) = outcome {
                            tracing::error!(error = %err, "expired mail sweep failed");
                        }
                        for (cid, c) in returned_counts {
                            for z in self.zones.values() {
                                z.deliver_mail_notice_for_character(cid, c, false);
                            }
                        }
                        (Vec::new(), Vec::new())
                    }
                    economy_worker::EconomyJobResult::PurgeEconomyRecords { outcome } => {
                        if let Err(err) = outcome {
                            tracing::error!(error = %err, "economy record purge failed");
                        }
                        (Vec::new(), Vec::new())
                    }
                    _ => (Vec::new(), Vec::new()),
                }
            };
            for (cid, counts, only_if_unread) in notices {
                for (&zid, z) in &self.zones {
                    if target_zone != Some(zid) {
                        z.deliver_mail_notice_for_character(cid, counts, only_if_unread);
                    }
                }
            }
            for (cid, new_gold, maybe_bag) in offline_updates {
                if let Some(pending) = self.pending_economy_leaves.get_mut(&cid) {
                    pending.record.gold = new_gold;
                    if let Some(bag) = maybe_bag {
                        pending.record.bag = bag
                            .iter()
                            .enumerate()
                            .filter_map(|(i, slot)| {
                                slot.as_ref().map(|s| BagSlotEntry {
                                    slot: i as u8,
                                    item_id: s.item_id.clone(),
                                    quantity: s.quantity,
                                })
                            })
                            .collect();
                    }
                }
            }
        }

        let ready_leaves: Vec<i64> = self
            .pending_economy_leaves
            .keys()
            .copied()
            .filter(|&cid| !self.is_character_economy_in_flight(cid))
            .collect();
        for cid in ready_leaves {
            if let Some(pending) = self.pending_economy_leaves.remove(&cid) {
                if pending.background {
                    self.save_barriers.start(&self.store, pending.record);
                    let _ = pending._reserve_done.send(true);
                } else {
                    let store = Arc::clone(&self.store);
                    let mut barriers = self.save_barriers.clone();
                    let record = pending.record;
                    let reply = pending.reply;
                    let reserve_done = pending._reserve_done;
                    tokio::spawn(async move {
                        let outcome = barriers.save_on_leave(&store, record).await;
                        let _ = reserve_done.send(true);
                        if let Some(tx) = reply {
                            let _ = tx.send(outcome);
                        }
                    });
                }
            }
        }

        let ready_deletes: Vec<i64> = self
            .pending_character_deletes
            .keys()
            .copied()
            .filter(|&cid| {
                !self.is_character_economy_in_flight(cid)
                    && !self.pending_economy_leaves.contains_key(&cid)
            })
            .collect();
        for cid in ready_deletes {
            if let Some(waiters) = self.pending_character_deletes.remove(&cid) {
                for (account_id, reply) in waiters {
                    let store = Arc::clone(&self.store);
                    let barriers = self.save_barriers.clone();
                    tokio::spawn(async move {
                        let _ = barriers.ensure_cleared(&store, cid).await;
                        let res = store.delete_character_checked(account_id, cid).await;
                        let _ = reply.send(res);
                    });
                }
            }
        }

        let ready_portals: Vec<i64> = self
            .pending_portal_transfers
            .keys()
            .copied()
            .filter(|&cid| !self.is_character_economy_in_flight(cid))
            .collect();
        let mut portals_to_run = Vec::new();
        for cid in ready_portals {
            if let Some(entry) = self.pending_portal_transfers.remove(&cid) {
                portals_to_run.push(entry);
            }
        }
        portals_to_run
    }

    fn step_tick(&mut self) {
        self.tick += 1;
        let _ = self.apply_economy_results();
        match self.world_clock {
            WorldClockConfig::Realtime => {
                self.world_time_hours = current_local_time_hours();
            }
            WorldClockConfig::Synthetic { .. } => {
                self.world_time_hours = (self.world_time_hours
                    + TICK_DT * 24.0 / self.day_length_seconds)
                    .rem_euclid(24.0);
            }
        }

        self.parties.expire_invites(self.tick);
        let now_tick = self.tick;
        self.pending_guild_invites
            .retain(|_, inv| now_tick <= inv.expires_at_tick);

        for zone in self.zones.values_mut() {
            zone.ai_talk.world_time_hours = self.world_time_hours;
            zone.step_tick_with_party(Some(&mut self.parties));
        }
        self.expire_loading_gates();

        #[allow(clippy::manual_is_multiple_of)]
        if self.tick % PARTY_SYNC_INTERVAL_TICKS == 0 {
            for pid in self.parties.party_ids() {
                self.broadcast_party_sync(pid);
            }
        }

        #[allow(clippy::manual_is_multiple_of)]
        if self.tick % 1_200 == 0 {
            let now_unix = chrono::Utc::now().timestamp();
            self.economy_worker
                .handle()
                .submit(economy_worker::EconomyJob::MailExpirySweep {
                    now_unix,
                    batch_limit: 20,
                });
        }
        #[allow(clippy::manual_is_multiple_of)]
        if self.tick % 12_000 == 0 {
            self.economy_worker
                .handle()
                .submit(economy_worker::EconomyJob::PurgeEconomyRecords {
                    now_unix: chrono::Utc::now().timestamp(),
                });
        }

        #[allow(clippy::manual_is_multiple_of)]
        if self.tick % WORLD_TIME_SYNC_INTERVAL_TICKS == 0 {
            let sync = ServerMessage::WorldTimeSync {
                time_of_day_hours: self.current_world_time_hours(),
                day_length_seconds: self.day_length_seconds,
                server_tick: self.tick,
            };
            for zone in self.zones.values() {
                zone.broadcast(&sync);
            }
        }

        if let Some(z2) = self.zones.get(&ZONE_2_ID) {
            z2.pace_ai_voice();
        }

        // Final step: all movement, status effects, NPC combat and other
        // damage sources in every zone have completed.
        self.process_border_crossings();
        for zone in self.zones.values_mut() {
            if std::mem::take(&mut zone.deferred_border_snapshot) {
                zone.broadcast_world_snapshot();
            }
        }
    }

    async fn flush_all_on_shutdown(&mut self) {
        self.economy_worker.shutdown().await;
        let _ = self.apply_economy_results();
        self.economy_worker.handle().process_closed_failures();
        let _ = self.apply_economy_results();
        for zone in self.zones.values_mut() {
            zone.flush_all_on_shutdown().await;
        }
        self.save_barriers.flush(&self.store).await;
    }
}

/// Spawns the multi-zone 20 Hz `ZoneManager` actor (Zone 1 + Zone 2) and returns its `ZoneHandle`.
pub fn spawn_zone_manager(
    respawn_scale: f32,
    world_clock: WorldClockConfig,
    store: Arc<dyn CharacterStore>,
    shutdown_rx: watch::Receiver<bool>,
) -> (ZoneHandle, tokio::task::JoinHandle<()>) {
    spawn_zone_manager_with_ai(respawn_scale, world_clock, store, shutdown_rx, |_| {
        crate::ai_npc::AiNpcHandle::default()
    })
}

/// Accumulates command and simulation time between emitted tick timings.
/// Idle time waiting for commands or the next interval is not included.
#[derive(Default)]
struct TickTiming {
    busy: Duration,
}

impl TickTiming {
    fn record(&mut self, elapsed: Duration) {
        self.busy += elapsed;
    }

    fn take_ms(&mut self) -> f64 {
        let busy = std::mem::take(&mut self.busy);
        busy.as_secs_f64() * 1000.0
    }
}

/// Like [`spawn_zone_manager`], attaching an AI NPC service to Zone 2.
pub fn spawn_zone_manager_with_ai(
    respawn_scale: f32,
    world_clock: WorldClockConfig,
    store: Arc<dyn CharacterStore>,
    mut shutdown_rx: watch::Receiver<bool>,
    make_ai: impl FnOnce(crate::ai_npc::ReplySink) -> crate::ai_npc::AiNpcHandle,
) -> (ZoneHandle, tokio::task::JoinHandle<()>) {
    let (tx, mut rx) = mpsc::channel::<ZoneCommand>(1024);
    let ai_handle = make_ai(ai_talk::ai_reply_sink(tx.downgrade()));
    let current_tick = Arc::new(AtomicU64::new(0));
    let tick_counter = Arc::clone(&current_tick);

    let handle = ZoneHandle {
        zone_id: STARTER_ZONE_ID,
        tx: tx.into(),
        current_tick,
        voice: ai_handle.voice().cloned(),
    };

    let task = tokio::spawn(async move {
        let z1_terrain: Arc<dyn TerrainSampler> = Arc::new(HeightmapTerrain::from_zone_1_spec());
        let z2_terrain: Arc<dyn TerrainSampler> = Arc::new(HeightmapTerrain::from_zone_2_spec());
        let mut manager =
            ZoneManager::new(respawn_scale, world_clock, store, z1_terrain, z2_terrain);
        if let Some(z2) = manager.zones.get_mut(&ZONE_2_ID) {
            z2.ai_talk = ai_talk::AiTalkState::new(ai_handle);
            z2.ai_talk.world_time_hours = manager.world_time_hours;
        }
        let mut interval = tokio::time::interval(Duration::from_millis(TICK_INTERVAL_MS));
        interval.set_missed_tick_behavior(MissedTickBehavior::Skip);
        let mut timing = TickTiming::default();

        info!(
            zones = manager.zones.len(),
            respawn_scale,
            world_clock = world_clock.mode_name(),
            day_length_seconds = manager.day_length_seconds,
            start_time_hours = manager.world_time_hours,
            "multi-zone simulation started at 20 Hz"
        );

        loop {
            tokio::select! {
                biased;
                _ = shutdown_rx.changed() => {
                    if *shutdown_rx.borrow() {
                        manager.flush_all_on_shutdown().await;
                        info!(tick = manager.tick, "multi-zone simulation shutting down");
                        break;
                    }
                }
                Some(cmd) = rx.recv() => {
                    let started = std::time::Instant::now();
                    manager.handle_command(cmd).await;
                    timing.record(started.elapsed());
                }
                _ = interval.tick() => {
                    let started = std::time::Instant::now();
                    let deferred_portals = manager.apply_economy_results();
                    for (eid, pid) in deferred_portals {
                        manager.handle_portal_use(eid, pid).await;
                    }
                    manager.step_tick();
                    manager.flush_zone_syncs().await;
                    timing.record(started.elapsed());
                    let busy_ms = timing.take_ms();
                    debug!(
                        target: "aethervale_server::tick_timing",
                        tick = manager.tick,
                        busy_ms = busy_ms,
                        "server tick timing"
                    );
                    tick_counter.store(manager.tick, Ordering::Relaxed);
                }
            }
        }
    });

    (handle, task)
}

#[cfg(test)]
mod tests {
    mod deferred_tests {
        include!("deferred_tests.rs");
    }

    fn next_test_req_id() -> String {
        static COUNTER: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(1);
        format!(
            "test-req-{}",
            COUNTER.fetch_add(1, std::sync::atomic::Ordering::Relaxed)
        )
    }
    use super::*;
    use crate::persistence::SqliteCharacterStore;
    use std::f32::consts::FRAC_PI_2;

    #[test]
    fn tick_timing_accumulates_commands_and_steps_and_resets_each_tick() {
        let mut timing = TickTiming::default();
        timing.record(Duration::from_micros(1500));
        timing.record(Duration::from_micros(2500));
        timing.record(Duration::from_micros(3000));
        assert_eq!(timing.take_ms(), 7.0);
        assert_eq!(timing.take_ms(), 0.0);
        timing.record(Duration::from_micros(500));
        assert_eq!(timing.take_ms(), 0.5);
    }

    #[test]
    fn forward_at_yaw_zero_moves_negative_z() {
        let mut pos = Vec3::ZERO;
        let mut yaw = 0.0;
        let mut speed = 0.0;
        let input = MoveInputData {
            seq: 1,
            forward: 1,
            strafe: 0,
            turn: 0,
            yaw: 0.0,
            run: true,
        };
        step_movement(&mut pos, &mut yaw, &mut speed, &input);
        assert!(pos.x.abs() < 1e-6);
        assert_eq!(pos.y, 0.0);
        assert!((pos.z + (RUN_SPEED * TICK_DT)).abs() < 1e-5);
        assert!((speed - RUN_SPEED).abs() < 1e-4);
    }

    #[test]
    fn forward_at_yaw_plus_90_deg_moves_negative_x() {
        let mut pos = Vec3::ZERO;
        let mut yaw = 0.0;
        let mut speed = 0.0;
        let input = MoveInputData {
            seq: 1,
            forward: 1,
            strafe: 0,
            turn: 0,
            yaw: FRAC_PI_2,
            run: true,
        };
        step_movement(&mut pos, &mut yaw, &mut speed, &input);
        assert!((pos.x + (RUN_SPEED * TICK_DT)).abs() < 1e-5);
        assert!(pos.z.abs() < 1e-5);
    }

    #[test]
    fn strafe_right_at_yaw_zero_moves_positive_x() {
        let mut pos = Vec3::ZERO;
        let mut yaw = 0.0;
        let mut speed = 0.0;
        let input = MoveInputData {
            seq: 1,
            forward: 0,
            strafe: 1,
            turn: 0,
            yaw: 0.0,
            run: true,
        };
        step_movement(&mut pos, &mut yaw, &mut speed, &input);
        assert!((pos.x - (RUN_SPEED * TICK_DT)).abs() < 1e-5);
        assert!(pos.z.abs() < 1e-6);
    }

    #[test]
    fn diagonal_movement_is_normalized() {
        let mut pos = Vec3::ZERO;
        let mut yaw = 0.0;
        let mut speed = 0.0;
        let input = MoveInputData {
            seq: 1,
            forward: 1,
            strafe: 1,
            turn: 0,
            yaw: 0.0,
            run: true,
        };
        step_movement(&mut pos, &mut yaw, &mut speed, &input);
        let dist = pos.x.hypot(pos.z);
        assert!((dist - (RUN_SPEED * TICK_DT)).abs() < 1e-5);
        assert!((speed - RUN_SPEED).abs() < 1e-4);
    }

    #[test]
    fn diagonal_backpedal_uses_backpedal_speed() {
        let mut pos = Vec3::ZERO;
        let mut yaw = 0.0;
        let mut speed = 0.0;
        let input = MoveInputData {
            seq: 1,
            forward: -1,
            strafe: 1,
            turn: 0,
            yaw: 0.0,
            run: true,
        };
        step_movement(&mut pos, &mut yaw, &mut speed, &input);
        let dist = pos.x.hypot(pos.z);
        assert!((dist - (BACKPEDAL_SPEED * TICK_DT)).abs() < 1e-5);
        assert!((speed - BACKPEDAL_SPEED).abs() < 1e-4);

        let mut pos2 = Vec3::ZERO;
        let walk_back = MoveInputData {
            run: false,
            ..input
        };
        step_movement(&mut pos2, &mut yaw, &mut speed, &walk_back);
        let dist2 = pos2.x.hypot(pos2.z);
        assert!((dist2 - (WALK_SPEED * TICK_DT)).abs() < 1e-5);
    }

    #[test]
    fn clamps_to_zone_bounds() {
        let mut pos = Vec3::new(99.9, 5.0, -99.9);
        let mut yaw = 0.0;
        let mut speed = 0.0;
        let input = MoveInputData {
            seq: 1,
            forward: 1,
            strafe: 1,
            turn: 0,
            yaw: 0.0,
            run: true,
        };
        step_movement(&mut pos, &mut yaw, &mut speed, &input);
        assert_eq!(pos.x, ZONE_MAX_X);
        assert_eq!(pos.y, 0.0);
        assert_eq!(pos.z, ZONE_MIN_Z);
    }

    #[test]
    fn spawn_offsets_stay_within_radius() {
        for id in 1..=25 {
            let p = spawn_position_for_entity(id);
            assert_eq!(p.y, 0.0);
            assert!(p.x.hypot(p.z) <= SPAWN_OFFSET_MAX_RADIUS + 1e-4);
        }
    }

    #[test]
    fn starter_npc_roster_is_deterministic() {
        let terrain = crate::terrain::HeightmapTerrain::from_zone_1_spec();
        let npcs = build_starter_npcs(1.0, &terrain);
        assert_eq!(npcs.len(), 9);
        assert_eq!(npcs[&1_000_000].archetype, ARCHETYPE_TRAINING_DUMMY);
        assert_eq!(npcs[&1_000_001].archetype, ARCHETYPE_TIMBER_WOLF);
        assert_eq!(npcs[&1_000_002].archetype, ARCHETYPE_TIMBER_WOLF);
        assert_eq!(npcs[&1_000_003].archetype, ARCHETYPE_TIMBER_WOLF);
        assert_eq!(npcs[&1_000_004].archetype, ARCHETYPE_WILD_BOAR);
        assert_eq!(npcs[&1_000_005].archetype, ARCHETYPE_WILD_BOAR);
        assert_eq!(npcs[&1_000_006].archetype, ARCHETYPE_QUEST_GIVER);
        assert_eq!(npcs[&1_000_006].name, "Captain Aldric");
        assert!(npcs[&1_000_006].is_friendly());
        assert_eq!(npcs[&1_000_007].archetype, ARCHETYPE_VENDOR);
        assert_eq!(npcs[&1_000_007].name, "Merchant Mara");
        assert!(npcs[&1_000_007].is_friendly());
        assert_eq!(npcs[&1_000_008].archetype, ARCHETYPE_GUARD);
        assert_eq!(npcs[&1_000_008].name, "Sanctuary Guard Rowan");
        assert!(npcs[&1_000_008].is_friendly());
    }

    #[tokio::test]
    async fn training_dummy_clamps_at_one_hp_and_regens() {
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> =
            Arc::new(crate::terrain::HeightmapTerrain::from_zone_1_spec());
        let mut world = WorldState::new(1, 1.0, store, terrain);
        let (tx, _rx) = mpsc::channel(256);
        let mut rec = CharacterRecord::new_starter(
            1,
            1,
            "Hero".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        rec.pos_x = 8.0;
        rec.pos_z = -7.0; // 1.0 m from Training Dummy at (8, 0, -8)
        world.handle_join(1, "Hero".to_string(), rec, false, tx);

        // Set dummy HP to 5 and hit it with melee_strike (15 dmg) -> must clamp at 1 HP.
        world.npcs.get_mut(&1_000_000).unwrap().hp = 5;
        world.handle_ability_use(1, ABILITY_HEROIC_STRIKE.to_string(), Some(1_000_000));
        let dummy = &world.npcs[&1_000_000];
        assert_eq!(dummy.hp, 1);
        assert_eq!(dummy.state, EntityState::Alive);

        // Advance 100 ticks (5.0 s) -> dummy regenerates to full 200 HP.
        for _ in 0..100 {
            world.step_tick();
        }
        assert_eq!(world.npcs[&1_000_000].hp, 200);
    }

    #[tokio::test]
    async fn killing_wolf_awards_xp_and_levels_up() {
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> =
            Arc::new(crate::terrain::HeightmapTerrain::from_zone_1_spec());
        let mut world = WorldState::new(1, 0.05, store, terrain);
        let (tx, mut rx) = mpsc::channel(256);
        let mut rec = CharacterRecord::new_starter(
            2,
            1,
            "Slayer".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        rec.pos_x = 20.0;
        rec.pos_z = -18.0; // 2.0 m from Timber Wolf 1_000_001 at (20, 0, -20)
        rec.xp = 80; // 80 + 35 = 115 -> Level 2 with 15 XP!
        world.handle_join(1, "Slayer".to_string(), rec, false, tx);
        while rx.try_recv().is_ok() {}

        world.npcs.get_mut(&1_000_001).unwrap().hp = 10;
        world.handle_ability_use(1, ABILITY_HEROIC_STRIKE.to_string(), Some(1_000_001));

        assert_eq!(world.npcs[&1_000_001].state, EntityState::Dead);
        let player = &world.players[&1];
        assert_eq!(player.level, 2);
        assert_eq!(player.xp, 15);
        assert_eq!(player.max_hp, 156);
        assert_eq!(player.hp, 156);

        let mut saw_progression = false;
        while let Ok(msg) = rx.try_recv() {
            if let ServerMessage::ProgressionUpdate {
                level,
                xp,
                leveled_up,
                ..
            } = msg
            {
                assert_eq!(level, 2);
                assert_eq!(xp, 15);
                assert!(leveled_up);
                saw_progression = true;
            }
        }
        assert!(saw_progression);
    }

    #[tokio::test]
    async fn m5_strict_ability_error_precedence_and_gcd() {
        let store: Arc<dyn CharacterStore> =
            Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);

        let (tx, mut rx) = mpsc::channel(64);
        let mut rec = CharacterRecord::new_starter(
            1,
            1,
            "Valen".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        rec.pos_x = 8.0;
        rec.pos_z = -6.0; // 2.0 m from Training Dummy 1_000_000
        world.handle_join(1, "Valen".to_string(), rec, false, tx);
        while rx.try_recv().is_ok() {}

        // 1. Unknown/wrong-class ability beats insufficient_resource/invalid_target.
        world.handle_ability_use(1, ABILITY_FIREBALL.to_string(), None);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::UnknownAbility,
                ..
            }
        ));

        // 2. Removed M2-M4 ability ID returns unknown_ability.
        world.handle_ability_use(1, "melee_strike".to_string(), Some(1_000_000));
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::UnknownAbility,
                ..
            }
        ));

        // 3. Insufficient resource (0 Rage < 30 Rage for whirlwind).
        world.handle_ability_use(1, ABILITY_WHIRLWIND.to_string(), None);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::InsufficientResource,
                ..
            }
        ));

        // 4. Cast heroic_strike -> gains 20 Rage and starts 1.0 s (20 tick) GCD.
        world.handle_ability_use(1, ABILITY_HEROIC_STRIKE.to_string(), Some(1_000_000));
        assert_eq!(world.players[&1].resource, 20);
        let cd_msg = rx.try_recv().unwrap();
        assert!(matches!(
            cd_msg,
            ServerMessage::AbilityCooldown {
                gcd_ms: 1000,
                gcd_ready_at_tick: 20,
                ..
            }
        ));
        while rx.try_recv().is_ok() {}

        // 5. Immediately casting whirlwind while GCD active -> on_cooldown beats insufficient_resource!
        world.handle_ability_use(1, ABILITY_WHIRLWIND.to_string(), None);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::OnCooldown,
                ..
            }
        ));

        // 6. Caster dead beats everything (even unknown_ability).
        world.players.get_mut(&1).unwrap().state = EntityState::Dead;
        world.handle_ability_use(1, "totally_fake".to_string(), None);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::CasterDead,
                ..
            }
        ));
    }

    #[tokio::test]
    async fn m5_empty_radius_aoe_and_shield_wall_dr_and_frozen_root() {
        let store: Arc<dyn CharacterStore> =
            Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);

        // Warrior far from all NPCs at (0, 0, 0) with 50 Rage.
        let (tx_w, mut rx_w) = mpsc::channel(64);
        let rec_w = CharacterRecord::new_starter(
            1,
            1,
            "Tank".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        world.handle_join(1, "Tank".to_string(), rec_w, false, tx_w);
        while rx_w.try_recv().is_ok() {}
        world.players.get_mut(&1).unwrap().resource = 50;

        // Empty-radius whirlwind spends 30 Rage, emits AbilityCooldown, 0 CombatEvents.
        world.handle_ability_use(1, ABILITY_WHIRLWIND.to_string(), None);
        assert_eq!(world.players[&1].resource, 20);
        assert!(matches!(
            rx_w.try_recv().unwrap(),
            ServerMessage::AbilityCooldown { .. }
        ));
        assert!(rx_w.try_recv().is_err());

        // Advance past GCD (20 ticks), cast shield_wall (costs 20 Rage) -> 50% DR floor.
        world.tick = 25;
        world.handle_ability_use(1, ABILITY_SHIELD_WALL.to_string(), None);
        assert_eq!(world.players[&1].resource, 0);
        assert!(world.players[&1].has_effect(EFFECT_SHIELD_WALL));
        assert_eq!(world.players[&1].mitigate_damage(11), 5);
        assert_eq!(world.players[&1].mitigate_damage(1), 1);

        // Mage casts frost_nova near Timber Wolf (20, -20) -> wolf gets frozen and cannot chase.
        let (tx_m, mut rx_m) = mpsc::channel(64);
        let mut rec_m = CharacterRecord::new_starter(
            2,
            2,
            "Frosty".to_string(),
            CharacterClass::Mage,
            CharacterAppearance::default(),
        );
        rec_m.pos_x = 20.0;
        rec_m.pos_z = -15.0; // 5.0 m from wolf (inside 6.0 m Frost Nova, outside 3.0 m melee)
        world.handle_join(2, "Frosty".to_string(), rec_m, false, tx_m);
        while rx_m.try_recv().is_ok() {}

        world.handle_ability_use(2, ABILITY_FROST_NOVA.to_string(), None);
        assert!(world.npcs[&1_000_001].has_effect(EFFECT_FROZEN));
        let wolf_pos_before = world.npcs[&1_000_001].position;
        for _ in 0..10 {
            world.step_tick();
        }
        assert_eq!(world.npcs[&1_000_001].position, wolf_pos_before);
    }

    #[tokio::test]
    async fn m5_cleric_holy_burn_dot_kill_awards_xp_and_friendly_heal_rules() {
        let store: Arc<dyn CharacterStore> =
            Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);

        let (tx_c, mut rx_c) = mpsc::channel(128);
        let mut rec_c = CharacterRecord::new_starter(
            1,
            1,
            "Healer".to_string(),
            CharacterClass::Cleric,
            CharacterAppearance::default(),
        );
        rec_c.pos_x = 20.0;
        rec_c.pos_z = -10.0; // 10 m from Wolf 1_000_001
        world.handle_join(1, "Healer".to_string(), rec_c, false, tx_c);

        let (tx_a, mut rx_a) = mpsc::channel(128);
        let mut rec_a = CharacterRecord::new_starter(
            2,
            2,
            "Ally".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        rec_a.pos_x = 20.0;
        rec_a.pos_z = -5.0; // 5 m from Cleric
        world.handle_join(2, "Ally".to_string(), rec_a, false, tx_a);
        while rx_c.try_recv().is_ok() {}
        while rx_a.try_recv().is_ok() {}

        // 1. Friendly heal targeting an NPC falls back to self.
        world.players.get_mut(&1).unwrap().hp = 50;
        world.handle_ability_use(1, ABILITY_FLASH_HEAL.to_string(), Some(1_000_001));
        assert_eq!(world.players[&1].hp, 85); // 50 + 35

        // 2. Friendly heal targeting a dead ally -> invalid_target (no self fallback).
        world.tick = 100;
        world.players.get_mut(&2).unwrap().state = EntityState::Dead;
        while rx_c.try_recv().is_ok() {}
        world.handle_ability_use(1, ABILITY_FLASH_HEAL.to_string(), Some(2));
        assert!(matches!(
            rx_c.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::InvalidTarget,
                ..
            }
        ));

        // 3. Friendly heal targeting an alive ally > 20 m -> out_of_range (no self fallback).
        world.players.get_mut(&2).unwrap().state = EntityState::Alive;
        world.players.get_mut(&2).unwrap().position.z = 25.0; // 35 m away
        world.handle_ability_use(1, ABILITY_FLASH_HEAL.to_string(), Some(2));
        assert!(matches!(
            rx_c.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::OutOfRange,
                ..
            }
        ));

        // 4. Holy Burn DoT kills Wolf -> awards 35 XP to Cleric!
        world.npcs.get_mut(&1_000_001).unwrap().hp = 12; // 8 instant -> 4 HP left; first 6-dmg DoT tick kills it!
        world.handle_ability_use(1, ABILITY_HOLY_BURN.to_string(), Some(1_000_001));
        assert_eq!(world.npcs[&1_000_001].hp, 4);
        for _ in 0..40 {
            world.step_tick();
        }
        assert_eq!(world.npcs[&1_000_001].state, EntityState::Dead);
        assert_eq!(world.players[&1].xp, 35);
    }

    #[tokio::test]
    async fn m7_loot_drop_exclusivity_range_partial_pickup_and_expiry() {
        let sqlite = Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let mut rec1 = create_test_persisted_character(
            &sqlite,
            "killer@test.invalid",
            "Killer",
            CharacterClass::Warrior,
        )
        .await;
        let mut rec2 = create_test_persisted_character(
            &sqlite,
            "bystander@test.invalid",
            "Bystander",
            CharacterClass::Mage,
        )
        .await;
        let store: Arc<dyn CharacterStore> = sqlite;
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);

        let (tx1, mut rx1) = mpsc::channel(128);
        rec1.pos_x = 20.0;
        rec1.pos_z = -18.0; // 2 m from Wolf 1_000_001 at (20, -20)
        world.handle_join(1, "Killer".to_string(), rec1, false, tx1);

        // First two messages on join must be LoginOk then InventorySync.
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::LoginOk { .. }
        ));
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::InventorySync {
                gold: 0,
                bag_capacity: 16,
                ..
            }
        ));

        let (tx2, mut rx2) = mpsc::channel(128);
        rec2.pos_x = 20.0;
        rec2.pos_z = -19.0; // 1 m from Wolf
        world.handle_join(2, "Bystander".to_string(), rec2, false, tx2);
        while rx1.try_recv().is_ok() {}
        while rx2.try_recv().is_ok() {}

        // Kill wolf -> LootSpawn broadcast with loot_id >= 2_000_000.
        world.npcs.get_mut(&1_000_001).unwrap().hp = 10;
        world.handle_ability_use(1, ABILITY_HEROIC_STRIKE.to_string(), Some(1_000_001));
        assert_eq!(world.loot_drops.len(), 1);
        let loot_id = *world.loot_drops.keys().next().unwrap();
        assert!(loot_id >= LOOT_ID_BASE);

        // Bystander cannot loot during 30 s exclusivity.
        while rx2.try_recv().is_ok() {}
        world.handle_loot_pickup(2, loot_id);
        assert!(matches!(
            rx2.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::NotLootOwner,
                ..
            }
        ));

        // Killer out of range (> 5 m) gets OutOfRange.
        while rx1.try_recv().is_ok() {}
        world.players.get_mut(&1).unwrap().position.z = -10.0;
        world.handle_loot_pickup(1, loot_id);
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::OutOfRange,
                ..
            }
        ));

        // Move killer back in range and loot everything.
        world.players.get_mut(&1).unwrap().position.z = -19.0;
        world.handle_loot_pickup(1, loot_id);
        assert!(world.loot_drops.is_empty());
        assert!(world.players[&1].assets.gold() > 0);
        assert!(!world.players[&1].bag_entries().is_empty());

        let mut saw_sync = false;
        let mut saw_despawn = false;
        while let Ok(msg) = rx1.try_recv() {
            match msg {
                ServerMessage::InventorySync { gold, .. } if gold > 0 => saw_sync = true,
                ServerMessage::LootDespawn {
                    loot_id: id,
                    reason: LootDespawnReason::Looted,
                    ..
                } if id == loot_id => saw_despawn = true,
                _ => {}
            }
        }
        assert!(saw_sync && saw_despawn);

        // Partial loot when bag is completely full: transfers gold, leaves items, returns InventoryFull.
        world.spawn_loot_for_npc(
            ARCHETYPE_TIMBER_WOLF,
            world.players[&1].position,
            1,
            1_000_002,
        );
        let full_loot_id = *world.loot_drops.keys().next().unwrap();
        let gold_before = world.players[&1].assets.gold();
        world
            .players
            .get_mut(&1)
            .unwrap()
            .assets
            .set_bag(std::array::from_fn(|_| {
                Some(BagSlot {
                    item_id: "iron_broadsword".to_string(),
                    quantity: 1,
                })
            }));
        while rx1.try_recv().is_ok() {}
        world.handle_loot_pickup(1, full_loot_id);
        assert!(world.players[&1].assets.gold() > gold_before);
        assert!(world.loot_drops.contains_key(&full_loot_id));
        let mut saw_full = false;
        while let Ok(msg) = rx1.try_recv() {
            if matches!(
                msg,
                ServerMessage::Error {
                    zone_epoch: None,
                    code: ErrorCode::InventoryFull,
                    ..
                }
            ) {
                saw_full = true;
            }
        }
        assert!(saw_full);

        // Expiry after 1200 ticks emits LootDespawn { reason: Expired }.
        world.tick += LOOT_DESPAWN_TICKS;
        while rx1.try_recv().is_ok() {}
        world.step_loot_drops();
        assert!(!world.loot_drops.contains_key(&full_loot_id));
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::LootDespawn {
                loot_id: id,
                reason: LootDespawnReason::Expired,
                ..
            } if id == full_loot_id
        ));
    }

    #[tokio::test]
    async fn m7_equipment_stat_scaling_and_consumables() {
        let sqlite = Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let mut rec = create_test_persisted_character(
            &sqlite,
            "geartank@test.invalid",
            "GearTank",
            CharacterClass::Warrior,
        )
        .await;
        let store: Arc<dyn CharacterStore> = sqlite;
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);

        let (tx, mut rx) = mpsc::channel(128);
        rec.pos_x = 8.0;
        rec.pos_z = -6.0; // 2 m from Training Dummy 1_000_000
        rec.bag = vec![
            BagSlotEntry {
                slot: 0,
                item_id: "iron_broadsword".to_string(), // +4 power, warrior weapon
                quantity: 1,
            },
            BagSlotEntry {
                slot: 1,
                item_id: "apprentice_ash_staff".to_string(), // mage only
                quantity: 1,
            },
            BagSlotEntry {
                slot: 2,
                item_id: "wolfhide_jerkin".to_string(), // +30 hp, +2 armor
                quantity: 1,
            },
            BagSlotEntry {
                slot: 3,
                item_id: "minor_healing_potion".to_string(),
                quantity: 2,
            },
            BagSlotEntry {
                slot: 4,
                item_id: "minor_mana_draught".to_string(),
                quantity: 1,
            },
        ];
        world.handle_join(1, "GearTank".to_string(), rec, false, tx);
        while rx.try_recv().is_ok() {}

        // Wrong class weapon -> CannotEquip.
        world.handle_item_equip(1, 1);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::CannotEquip,
                ..
            }
        ));

        // Equip Warrior weapon + Wolfhide Jerkin.
        world.handle_item_equip(1, 0);
        world.handle_item_equip(1, 2);
        let p = &world.players[&1];
        assert_eq!(p.bonus_power, 4);
        assert_eq!(p.bonus_hp, 30);
        assert_eq!(p.bonus_armor, 2);
        assert_eq!(p.max_hp, 160); // 130 + 30
        assert_eq!(p.hp, 130); // equipping preserves current hp

        // Direct damage includes +bonus_power (18 + 4 = 22).
        while rx.try_recv().is_ok() {}
        world.handle_ability_use(1, ABILITY_HEROIC_STRIKE.to_string(), Some(1_000_000));
        let mut saw_boosted_dmg = false;
        while let Ok(msg) = rx.try_recv() {
            if matches!(
                msg,
                ServerMessage::CombatEvent {
                    kind: CombatEventKind::Damage,
                    amount: 22,
                    ..
                }
            ) {
                saw_boosted_dmg = true;
            }
        }
        assert!(saw_boosted_dmg);

        // Armor applies before Shield Wall DR: raw 11 -> 11 - 2 = 9 -> 9 * 50 / 100 = 4.
        let p = world.players.get_mut(&1).unwrap();
        assert_eq!(p.mitigate_damage(11), 9);
        apply_or_refresh_effect(
            &mut p.effects,
            ActiveEffect {
                id: EFFECT_SHIELD_WALL,
                remaining_ticks: 100,
                tick_interval: 0,
                next_tick_in: 0,
                source_entity_id: 1,
                tick_amount: 0,
            },
        );
        assert_eq!(p.mitigate_damage(11), 4);

        // Mana potion on Warrior -> CannotUseItem.
        while rx.try_recv().is_ok() {}
        world.handle_item_use(1, 4);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::CannotUseItem,
                ..
            }
        ));

        // Healing potion restores +40 HP and starts 5 s consumable cooldown.
        world.players.get_mut(&1).unwrap().hp = 80;
        world.handle_item_use(1, 3);
        assert_eq!(world.players[&1].hp, 120);
        // Immediate second use -> OnCooldown.
        while rx.try_recv().is_ok() {}
        world.handle_item_use(1, 3);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::OnCooldown,
                ..
            }
        ));

        // Unequip chest when hp == 160 clamps hp down to 140 (130 base + 10 from iron_broadsword).
        world.players.get_mut(&1).unwrap().hp = 160;
        world.handle_item_unequip(1, "chest".to_string());
        assert_eq!(world.players[&1].max_hp, 140);
        assert_eq!(world.players[&1].hp, 140);
    }

    #[tokio::test]
    async fn m10_friendly_npcs_are_invulnerable_and_enforce_interact_range() {
        let store: Arc<dyn CharacterStore> =
            Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);

        let (tx, mut rx) = mpsc::channel(64);
        let mut rec = CharacterRecord::new_starter(
            1,
            1,
            "AldricTest".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        // Stand right next to Captain Aldric (-4.5, -3.5)
        rec.pos_x = -4.0;
        rec.pos_z = -3.5;
        world.handle_join(1, "AldricTest".to_string(), rec, false, tx);

        // Drain join messages and verify QuestSync is sent right after InventorySync.
        let mut saw_inv = false;
        let mut saw_quest_sync = false;
        while let Ok(msg) = rx.try_recv() {
            match msg {
                ServerMessage::InventorySync { .. } => saw_inv = true,
                ServerMessage::QuestSync { quests } => {
                    assert!(saw_inv, "QuestSync must arrive after InventorySync");
                    assert_eq!(quests.len(), 5);
                    assert!(quests.iter().all(|q| q.status == QuestStatus::Available));
                    saw_quest_sync = true;
                }
                _ => {}
            }
        }
        assert!(saw_quest_sync, "expected initial QuestSync on LoginOk");

        // Hostile single-target ability against Captain Aldric -> invalid_target.
        world.handle_ability_use(1, ABILITY_HEROIC_STRIKE.to_string(), Some(1_000_006));
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::InvalidTarget,
                ..
            }
        ));
        assert_eq!(world.npcs[&1_000_006].hp, 500);

        // Hostile AoE (Whirlwind) next to Captain Aldric must skip friendly NPCs.
        world.players.get_mut(&1).unwrap().resource = 100;
        world.handle_ability_use(1, ABILITY_WHIRLWIND.to_string(), None);
        assert_eq!(world.npcs[&1_000_006].hp, 500);
        while rx.try_recv().is_ok() {}

        // Merchant Mara is at (4.5, -3.5) -> 8.5 m away (> 5.0 m) -> out_of_range.
        world.handle_vendor_catalog_request(1, 1_000_007);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::OutOfRange,
                ..
            }
        ));

        // Wrong NPC archetype (QuestAccept targeting Merchant Mara at close range) -> invalid_target.
        world.players.get_mut(&1).unwrap().position = Vec3::new(4.5, 0.0, -3.5);
        world.handle_quest_accept(1, 1_000_007, "training_grounds".to_string());
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::InvalidTarget,
                ..
            }
        ));
    }

    #[tokio::test]
    async fn m10_quest_lifecycle_inventory_full_guard_and_abandon() {
        let sqlite = Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let mut rec = create_test_persisted_character(
            &sqlite,
            "questhero@test.invalid",
            "QuestHero",
            CharacterClass::Warrior,
        )
        .await;
        let store: Arc<dyn CharacterStore> = sqlite;
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);

        let (tx, mut rx) = mpsc::channel(128);
        rec.pos_x = -4.5;
        rec.pos_z = -3.5; // At Captain Aldric
        world.handle_join(1, "QuestHero".to_string(), rec, false, tx);
        while rx.try_recv().is_ok() {}

        // Accept training_grounds -> QuestSync with status in_progress, progress 0/3.
        world.handle_quest_accept(1, 1_000_006, "training_grounds".to_string());
        let msg = rx.try_recv().unwrap();
        match msg {
            ServerMessage::QuestSync { quests } => {
                let q = quests
                    .iter()
                    .find(|q| q.quest_id == "training_grounds")
                    .unwrap();
                assert_eq!(q.status, QuestStatus::InProgress);
                assert_eq!(q.progress, 0);
            }
            other => panic!("expected QuestSync, got {other:?}"),
        }

        // Duplicate accept -> quest_not_available.
        world.handle_quest_accept(1, 1_000_006, "training_grounds".to_string());
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::QuestNotAvailable,
                ..
            }
        ));

        // Move next to Training Dummy (8, -8) and land 3 Heroic Strikes.
        world.players.get_mut(&1).unwrap().position = Vec3::new(8.0, 0.0, -6.5);
        for hit in 1..=3 {
            world.tick += 40; // clear cooldown + GCD
            world.handle_ability_use(1, ABILITY_HEROIC_STRIKE.to_string(), Some(1_000_000));
            let mut saw_progress = None;
            while let Ok(m) = rx.try_recv() {
                if let ServerMessage::QuestSync { quests } = m {
                    let q = quests
                        .iter()
                        .find(|q| q.quest_id == "training_grounds")
                        .unwrap();
                    saw_progress = Some((q.status, q.progress));
                }
            }
            let expected_status = if hit == 3 {
                QuestStatus::Ready
            } else {
                QuestStatus::InProgress
            };
            assert_eq!(saw_progress, Some((expected_status, hit)));
        }

        // Return to Captain Aldric with a completely full bag of unstackable items -> inventory_full!
        {
            let p = world.players.get_mut(&1).unwrap();
            p.position = Vec3::new(-4.5, 0.0, -3.5);
            p.assets.set_bag(std::array::from_fn(|_| {
                Some(BagSlot {
                    item_id: "iron_broadsword".to_string(),
                    quantity: 1,
                })
            }));
        }
        world.handle_quest_turn_in(1, 1_000_006, "training_grounds".to_string());
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::InventoryFull,
                ..
            }
        ));
        // Quest must remain ready, gold and XP untouched.
        assert_eq!(
            world.players[&1].quests["training_grounds"].status,
            QuestStatus::Ready
        );
        assert_eq!(world.players[&1].assets.gold(), 0);
        assert_eq!(world.players[&1].xp, 0);

        // Free one bag slot and turn in -> ProgressionUpdate, InventorySync, QuestSync(completed).
        world
            .players
            .get_mut(&1)
            .unwrap()
            .assets
            .set_bag_slot(0, None);
        world.handle_quest_turn_in(1, 1_000_006, "training_grounds".to_string());
        let m1 = rx.try_recv().unwrap();
        let m2 = rx.try_recv().unwrap();
        let m3 = rx.try_recv().unwrap();
        assert!(matches!(
            m1,
            ServerMessage::ProgressionUpdate { xp: 40, .. }
        ));
        assert!(matches!(m2, ServerMessage::InventorySync { gold: 10, .. }));
        match m3 {
            ServerMessage::QuestSync { quests } => {
                let q = quests
                    .iter()
                    .find(|q| q.quest_id == "training_grounds")
                    .unwrap();
                assert_eq!(q.status, QuestStatus::Completed);
            }
            other => panic!("expected QuestSync, got {other:?}"),
        }
        assert_eq!(
            world.players[&1].assets.bag()[0].as_ref().unwrap().item_id,
            "minor_healing_potion"
        );
        assert_eq!(
            world.players[&1].assets.bag()[0].as_ref().unwrap().quantity,
            2
        );

        // Duplicate turn-in -> quest_not_ready; re-accept -> quest_not_available.
        world.handle_quest_turn_in(1, 1_000_006, "training_grounds".to_string());
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::QuestNotReady,
                ..
            }
        ));

        // Accept cull_the_pack, then abandon -> resets to available.
        world.handle_quest_accept(1, 1_000_006, "cull_the_pack".to_string());
        let _ = rx.try_recv().unwrap();
        world.handle_quest_abandon(1, "cull_the_pack".to_string());
        match rx.try_recv().unwrap() {
            ServerMessage::QuestSync { quests } => {
                let q = quests
                    .iter()
                    .find(|q| q.quest_id == "cull_the_pack")
                    .unwrap();
                assert_eq!(q.status, QuestStatus::Available);
                assert_eq!(q.progress, 0);
            }
            other => panic!("expected QuestSync, got {other:?}"),
        }
    }

    #[tokio::test]
    async fn m10_vendor_catalog_buy_sell_and_bounds() {
        let sqlite = Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let mut rec = create_test_persisted_character(
            &sqlite,
            "merchant@test.invalid",
            "MerchantTest",
            CharacterClass::Mage,
        )
        .await;
        let store: Arc<dyn CharacterStore> = sqlite;
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);

        let (tx, mut rx) = mpsc::channel(64);
        rec.pos_x = 4.5;
        rec.pos_z = -3.5; // At Merchant Mara
        rec.gold = 20;
        rec.bag = vec![BagSlotEntry {
            slot: 0,
            item_id: "wolf_pelt".to_string(),
            quantity: 3,
        }];
        world.handle_join(1, "MerchantTest".to_string(), rec, false, tx);
        while rx.try_recv().is_ok() {}

        // Catalog request returns 6 items.
        world.handle_vendor_catalog_request(1, 1_000_007);
        match rx.try_recv().unwrap() {
            ServerMessage::VendorCatalog {
                npc_entity_id,
                npc_name,
                items,
                ..
            } => {
                assert_eq!(npc_entity_id, 1_000_007);
                assert_eq!(npc_name, "Merchant Mara");
                assert_eq!(items.len(), 6);
            }
            other => panic!("expected VendorCatalog, got {other:?}"),
        }

        // Sell 2 of 3 wolf_pelts (4g each = +8g -> 28g).
        world.handle_vendor_sell(1, 1_000_007, 0, 2, next_test_req_id());
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::EconomyResult { status, .. } if status == "ok"
        ));
        match rx.try_recv().unwrap() {
            ServerMessage::InventorySync { gold, bag, .. } => {
                assert_eq!(gold, 28);
                assert_eq!(bag.len(), 1);
                assert_eq!(bag[0].quantity, 1);
            }
            other => panic!("expected InventorySync, got {other:?}"),
        }

        // Over-selling slot 0 (qty 2 > 1 remaining) -> bad_message.
        world.handle_vendor_sell(1, 1_000_007, 0, 2, next_test_req_id());
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: Some(0),
                code: ErrorCode::BadMessage,
                ..
            }
        ));

        // Selling empty slot 5 -> empty_slot.
        world.handle_vendor_sell(1, 1_000_007, 5, 1, next_test_req_id());
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: Some(0),
                code: ErrorCode::EmptySlot,
                ..
            }
        ));

        // Buy 2 minor_healing_potion (8g each = 16g -> 12g remaining).
        world.handle_vendor_buy(
            1,
            1_000_007,
            "minor_healing_potion".to_string(),
            2,
            next_test_req_id(),
        );
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::EconomyResult { status, .. } if status == "ok"
        ));
        match rx.try_recv().unwrap() {
            ServerMessage::InventorySync { gold, bag, .. } => {
                assert_eq!(gold, 12);
                assert_eq!(bag.len(), 2);
                assert_eq!(bag[1].item_id, "minor_healing_potion");
                assert_eq!(bag[1].quantity, 2);
            }
            other => panic!("expected InventorySync, got {other:?}"),
        }

        // Buy iron_broadsword (30g > 12g) -> insufficient_gold.
        world.handle_vendor_buy(
            1,
            1_000_007,
            "iron_broadsword".to_string(),
            1,
            next_test_req_id(),
        );
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: Some(0),
                code: ErrorCode::InsufficientGold,
                ..
            }
        ));

        // Buy unknown item -> unknown_item.
        world.handle_vendor_buy(1, 1_000_007, "wolf_pelt".to_string(), 1, next_test_req_id());
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: Some(0),
                code: ErrorCode::UnknownItem,
                ..
            }
        ));

        // Buy 2 iron_broadsword (max_stack 1): v0.11 spreads across slots, so the
        // quantity is valid and the buy fails on gold (60 > 12).
        world.handle_vendor_buy(
            1,
            1_000_007,
            "iron_broadsword".to_string(),
            2,
            next_test_req_id(),
        );
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: Some(0),
                code: ErrorCode::InsufficientGold,
                ..
            }
        ));
    }

    fn make_test_world_with_player() -> (WorldState, mpsc::Receiver<ServerMessage>) {
        let store: Arc<dyn CharacterStore> =
            Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);
        let (tx, rx) = mpsc::channel(128);
        let rec = CharacterRecord::new_starter(
            1,
            1,
            "Runner".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        world.handle_join(1, "Runner".to_string(), rec, false, tx);
        (world, rx)
    }

    fn forward_input(seq: u32) -> MoveInputData {
        MoveInputData {
            seq,
            forward: 1,
            strafe: 0,
            turn: 0,
            yaw: 0.0,
            run: true,
        }
    }

    #[tokio::test]
    async fn move_input_queue_preserves_coalesced_jitter_packets() {
        let (mut world, _rx) = make_test_world_with_player();
        let start_z = world.players.get(&1).unwrap().position.z;

        // Simulate two 20 Hz packets arriving inside the same 50 ms tick window.
        world.handle_move_input(1, forward_input(1));
        world.handle_move_input(1, forward_input(2));
        // Duplicate / stale seq must be ignored.
        world.handle_move_input(1, forward_input(2));
        world.handle_move_input(1, forward_input(1));

        world.step_tick();

        let p = world.players.get(&1).unwrap();
        assert_eq!(p.last_processed_seq, 2);
        let expected_z = start_z - 2.0 * RUN_SPEED * TICK_DT;
        assert!(
            (p.position.z - expected_z).abs() < 1e-4,
            "expected z={expected_z}, got {}",
            p.position.z
        );
        assert!(p.pending_inputs.is_empty());
    }

    #[tokio::test]
    async fn move_input_queue_drains_three_coalesced_packets_after_jitter_stall() {
        let (mut world, _rx) = make_test_world_with_player();
        let start_z = world.players.get(&1).unwrap().position.z;

        // Two idle ticks (100 ms Wi-Fi stall) accrue burst credits up to MAX_MOVE_CREDITS (3 steps).
        world.step_tick();
        world.step_tick();

        // Three 20 Hz packets arrive together on tick 3.
        for seq in 1..=3 {
            world.handle_move_input(1, forward_input(seq));
        }
        world.step_tick();

        let p = world.players.get(&1).unwrap();
        assert_eq!(p.last_processed_seq, 3);
        assert!(p.pending_inputs.is_empty());
        let expected_z = start_z - 3.0 * RUN_SPEED * TICK_DT;
        assert!((p.position.z - expected_z).abs() < 1e-4);
    }

    #[tokio::test]
    async fn move_input_queue_enforces_rate_cap_under_sustained_speed_hack() {
        let (mut world, _rx) = make_test_world_with_player();
        let start_z = world.players.get(&1).unwrap().position.z;

        // Attempt to speed-hack by sending 3 inputs every tick for 20 ticks (60 inputs in 1.0 s).
        let mut seq = 1u32;
        for _ in 0..20 {
            for _ in 0..3 {
                world.handle_move_input(1, forward_input(seq));
                seq += 1;
            }
            world.step_tick();
        }

        // Within any 20-tick (1.0 s) window, simulated distance never exceeds MAX_MOVE_STEPS_PER_WINDOW (24) steps.
        let p = world.players.get(&1).unwrap();
        let moved = start_z - p.position.z;
        let max_allowed = (MAX_MOVE_STEPS_PER_WINDOW as f32) * RUN_SPEED * TICK_DT + 1e-3;
        assert!(
            moved <= max_allowed,
            "sustained flood moved {moved:.3}m (max allowed {max_allowed:.3}m)"
        );
        assert!(p.recent_move_step_ticks.len() <= MAX_MOVE_STEPS_PER_WINDOW);
    }

    #[tokio::test]
    async fn move_input_queue_bounds_capacity_and_clears_when_dead() {
        let (mut world, _rx) = make_test_world_with_player();

        // Enqueue more than MAX_PENDING_MOVE_INPUTS without ticking.
        for seq in 1..=20 {
            world.handle_move_input(1, forward_input(seq));
        }
        {
            let p = world.players.get(&1).unwrap();
            assert_eq!(p.pending_inputs.len(), MAX_PENDING_MOVE_INPUTS);
            assert_eq!(
                p.pending_inputs.front().unwrap().seq,
                20 - MAX_PENDING_MOVE_INPUTS as u32 + 1
            );
            assert_eq!(p.pending_inputs.back().unwrap().seq, 20);
        }

        // While dead, queued inputs are acknowledged without moving the player.
        let pos_before = {
            let p = world.players.get_mut(&1).unwrap();
            p.state = EntityState::Dead;
            p.respawn_at_tick = 100;
            p.position
        };
        world.step_tick();
        let p = world.players.get(&1).unwrap();
        assert_eq!(p.last_processed_seq, 20);
        assert!(p.pending_inputs.is_empty());
        assert_eq!(p.position, pos_before);
    }

    #[tokio::test]
    async fn m12_spawn_equipment_and_equipment_update_broadcast() {
        let sqlite = Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let mut rec1 = create_test_persisted_character(
            &sqlite,
            "warriorone@test.invalid",
            "WarriorOne",
            CharacterClass::Warrior,
        )
        .await;
        let store: Arc<dyn CharacterStore> = sqlite;
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);
        world.tick = 42;

        // Player 1 joins already wearing a sword and carrying a helm + duplicate sword in bag.
        let (tx1, mut rx1) = mpsc::channel(128);
        rec1.equipment.weapon = Some("iron_broadsword".to_string());
        rec1.bag = vec![
            BagSlotEntry {
                slot: 0,
                item_id: "boarhide_helm".to_string(),
                quantity: 1,
            },
            BagSlotEntry {
                slot: 1,
                item_id: "iron_broadsword".to_string(),
                quantity: 1,
            },
        ];
        world.handle_join(1, "WarriorOne".to_string(), rec1, false, tx1);
        // Drain Player 1's initial messages and confirm NPC spawns omit equipment.
        let mut saw_npc_spawn = false;
        while let Ok(msg) = rx1.try_recv() {
            if let ServerMessage::Spawn {
                kind: EntityKind::Npc,
                equipment,
                ..
            } = msg
            {
                assert_eq!(equipment, None);
                saw_npc_spawn = true;
            }
        }
        assert!(saw_npc_spawn);

        // Player 2 joins with a staff equipped.
        let (tx2, mut rx2) = mpsc::channel(128);
        let mut rec2 = CharacterRecord::new_starter(
            2,
            2,
            "MageTwo".to_string(),
            CharacterClass::Mage,
            CharacterAppearance::default(),
        );
        rec2.equipment.weapon = Some("apprentice_ash_staff".to_string());
        world.handle_join(2, "MageTwo".to_string(), rec2, false, tx2);

        // Player 1 receives Player 2's Spawn with MageTwo's equipment.
        match rx1.try_recv().unwrap() {
            ServerMessage::Spawn {
                entity_id,
                kind,
                equipment,
                ..
            } => {
                assert_eq!(entity_id, 2);
                assert_eq!(kind, EntityKind::Player);
                assert_eq!(
                    equipment,
                    Some(EquipmentLoadout {
                        weapon: Some("apprentice_ash_staff".to_string()),
                        head: None,
                        chest: None,
                        trinket: None,
                    })
                );
            }
            other => panic!("expected Player 2 Spawn, got {other:?}"),
        }

        // Player 2 receives Player 1's Spawn with WarriorOne's equipment.
        let mut saw_p1_spawn = false;
        while let Ok(msg) = rx2.try_recv() {
            if let ServerMessage::Spawn {
                entity_id: 1,
                kind: EntityKind::Player,
                equipment,
                ..
            } = msg
            {
                assert_eq!(
                    equipment,
                    Some(EquipmentLoadout {
                        weapon: Some("iron_broadsword".to_string()),
                        head: None,
                        chest: None,
                        trinket: None,
                    })
                );
                saw_p1_spawn = true;
            }
        }
        assert!(saw_p1_spawn);

        // Player 1 equips boarhide_helm -> Player 1 gets InventorySync only; Player 2 gets EquipmentUpdate.
        world.tick = 100;
        world.handle_item_equip(1, 0);
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::InventorySync { .. }
        ));
        assert!(
            rx1.try_recv().is_err(),
            "owner must not receive EquipmentUpdate"
        );
        match rx2.try_recv().unwrap() {
            ServerMessage::EquipmentUpdate {
                entity_id,
                equipment,
                server_tick,
                ..
            } => {
                assert_eq!(entity_id, 1);
                assert_eq!(server_tick, 100);
                assert_eq!(equipment.weapon.as_deref(), Some("iron_broadsword"));
                assert_eq!(equipment.head.as_deref(), Some("boarhide_helm"));
            }
            other => panic!("expected EquipmentUpdate on equip, got {other:?}"),
        }

        // Swapping an identical item_id does not emit a redundant EquipmentUpdate.
        world.handle_item_equip(1, 1);
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::InventorySync { .. }
        ));
        assert!(
            rx2.try_recv().is_err(),
            "no-op equip swap must not broadcast EquipmentUpdate"
        );

        // Player 1 unequips weapon (bare hands) -> Player 2 gets EquipmentUpdate with weapon: None.
        world.tick = 105;
        world.handle_item_unequip(1, "weapon".to_string());
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::InventorySync { .. }
        ));
        assert!(
            rx1.try_recv().is_err(),
            "owner must not receive EquipmentUpdate on unequip"
        );
        match rx2.try_recv().unwrap() {
            ServerMessage::EquipmentUpdate {
                entity_id,
                equipment,
                server_tick,
                ..
            } => {
                assert_eq!(entity_id, 1);
                assert_eq!(server_tick, 105);
                assert_eq!(equipment.weapon, None);
                assert_eq!(equipment.head.as_deref(), Some("boarhide_helm"));
            }
            other => panic!("expected EquipmentUpdate on unequip, got {other:?}"),
        }
    }

    #[tokio::test]
    async fn m14_zone_2_npc_roster_quests_and_vendor_are_zone_scoped() {
        let terrain = HeightmapTerrain::from_zone_2_spec();
        let npcs = build_zone_2_npcs(1.0, &terrain);
        assert_eq!(npcs.len(), 9);
        assert_eq!(npcs[&1_000_108].name, "Outpost Scout Kael");
        assert_eq!(npcs[&1_000_108].archetype, ARCHETYPE_GUARD);
        assert_eq!(npcs[&1_000_100].name, "Ranger Lyra");
        assert_eq!(npcs[&1_000_100].archetype, ARCHETYPE_QUEST_GIVER);
        assert_eq!(npcs[&1_000_101].name, "Quartermaster Bram");
        assert_eq!(npcs[&1_000_101].archetype, ARCHETYPE_VENDOR);
        assert_eq!(npcs[&1_000_102].archetype, ARCHETYPE_ASHEN_STALKER);
        assert_eq!(npcs[&1_000_105].archetype, ARCHETYPE_MOSSBACK_GOLEM);
        assert_eq!(npcs[&1_000_107].archetype, ARCHETYPE_HOLLOW_RAVAGER);
        assert_eq!(npcs[&1_000_107].max_hp, 290);
        assert_eq!(npcs[&1_000_107].level, 5);

        let mut z2 = WorldState::new(
            ZONE_2_ID,
            1.0,
            Arc::new(SqliteCharacterStore::open(":memory:").unwrap()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let (tx, mut rx) = mpsc::channel(128);
        let mut rec = CharacterRecord::new_starter(
            1,
            1,
            "AshenHero".into(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        rec.zone_id = ZONE_2_ID;
        rec.pos_x = -4.0;
        rec.pos_z = -4.0;
        z2.handle_join(1, "AshenHero".into(), rec, false, tx);
        while rx.try_recv().is_ok() {}

        // Zone 1 quest cannot be accepted in Zone 2.
        z2.handle_quest_accept(1, 1_000_100, "cull_the_pack".into());
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::QuestNotAvailable,
                ..
            }
        ));

        // Zone 2 quest succeeds at Ranger Lyra.
        z2.handle_quest_accept(1, 1_000_100, "shadows_of_ashenwood".into());
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::QuestSync { .. }
        ));

        // Move near Quartermaster Bram and request vendor catalog -> Tier-2 stock.
        z2.players.get_mut(&1).unwrap().position.x = 5.0;
        z2.players.get_mut(&1).unwrap().position.z = -3.0;
        z2.handle_vendor_catalog_request(1, 1_000_101);
        match rx.try_recv().unwrap() {
            ServerMessage::VendorCatalog { items, .. } => {
                assert!(items.iter().any(|i| i.item_id == "ashen_greatsword"));
                assert!(!items.iter().any(|i| i.item_id == "iron_shortsword"));
            }
            other => panic!("expected VendorCatalog, got {other:?}"),
        }
    }

    #[tokio::test]
    async fn m14_bidirectional_portal_transfer_isolation_and_cooldown() {
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 18.5,
            },
            store.clone(),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );

        let (tx1, mut rx1) = mpsc::channel(256);
        let (tx2, mut rx2) = mpsc::channel(256);

        let mut r1 = create_test_persisted_character(
            &store,
            "traveler@test.invalid",
            "Traveler",
            CharacterClass::Warrior,
        )
        .await;
        r1.pos_x = 58.0;
        r1.pos_z = -52.0;
        let mut r2 = create_test_persisted_character(
            &store,
            "watcher@test.invalid",
            "Watcher",
            CharacterClass::Mage,
        )
        .await;
        r2.pos_x = 0.0;
        r2.pos_z = 0.0;

        mgr.handle_join(1, "Traveler".into(), r1, false, tx1).await;
        mgr.handle_join(2, "Watcher".into(), r2, false, tx2).await;

        // Traveler received WorldTimeSync on join.
        let mut saw_time = false;
        while let Ok(msg) = rx1.try_recv() {
            if let ServerMessage::WorldTimeSync {
                time_of_day_hours,
                day_length_seconds,
                ..
            } = msg
            {
                assert!((time_of_day_hours - 18.5).abs() < 1e-4);
                assert!((day_length_seconds - 1200.0).abs() < 1e-4);
                saw_time = true;
            }
        }
        assert!(saw_time, "expected WorldTimeSync on join");
        while rx2.try_recv().is_ok() {}

        // Wrong portal id -> InvalidPortal.
        mgr.handle_portal_use(1, PORTAL_Z2_TO_Z1.to_string()).await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::InvalidPortal,
                ..
            }
        ));

        // Out of range from Watcher -> OutOfRange.
        mgr.handle_portal_use(2, PORTAL_Z1_TO_Z2.to_string()).await;
        assert!(matches!(
            rx2.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::OutOfRange,
                ..
            }
        ));

        // A portal behind a wall cannot be used.
        {
            let data = serde_json::json!({
                "colliders_version": 1,
                "colliders": [{
                    "id": "portal_test_wall", "type": "obb",
                    "x": 56.5, "z": -52.0, "half_w": 0.2, "half_d": 4.0,
                    "yaw_deg": 0.0, "y_min": -100.0, "y_max": 100.0,
                    "blocks_los": true
                }]
            });
            let zone = mgr.zones.get_mut(&STARTER_ZONE_ID).unwrap();
            let original = std::mem::replace(
                &mut zone.collision,
                CollisionWorld::from_zone_json(&data.to_string()).unwrap(),
            );
            let player = zone.players.get_mut(&1).unwrap();
            let original_position = player.position;
            player.position.x = 55.0;
            player.position.z = -52.0;
            mgr.handle_portal_use(1, PORTAL_Z1_TO_Z2.to_string()).await;
            followup_assert_blocked(&drain(&mut rx1));
            assert_eq!(mgr.entity_zones[&1], STARTER_ZONE_ID);
            let zone = mgr.zones.get_mut(&STARTER_ZONE_ID).unwrap();
            zone.collision = original;
            zone.players.get_mut(&1).unwrap().position = original_position;
        }

        // Valid transfer Zone 1 -> Zone 2.
        mgr.handle_portal_use(1, PORTAL_Z1_TO_Z2.to_string()).await;
        assert_eq!(mgr.entity_zones[&1], ZONE_2_ID);
        assert_eq!(mgr.entity_zones[&2], STARTER_ZONE_ID);

        let mut saw_transfer = false;
        let mut saw_lyra = false;
        while let Ok(msg) = rx1.try_recv() {
            match msg {
                ServerMessage::ZoneTransfer {
                    from_zone_id,
                    to_zone_id,
                    zone_name,
                    position,
                    ..
                } => {
                    assert_eq!(from_zone_id, STARTER_ZONE_ID);
                    assert_eq!(to_zone_id, ZONE_2_ID);
                    assert_eq!(zone_name, "Ashenwood Hollow");
                    assert!((position.x - (-9.0)).abs() < 1e-4);
                    assert!((position.z - 9.0).abs() < 1e-4);
                    saw_transfer = true;
                }
                ServerMessage::Spawn {
                    entity_id: 1_000_100,
                    ..
                } => {
                    saw_lyra = true;
                }
                _ => {}
            }
        }
        assert!(saw_transfer, "expected ZoneTransfer");
        assert!(saw_lyra, "expected Zone 2 Ranger Lyra Spawn");

        // Watcher in Zone 1 got Despawn(ZoneTransfer) for Traveler.
        let mut watcher_saw_despawn = false;
        while let Ok(msg) = rx2.try_recv() {
            if matches!(
                msg,
                ServerMessage::Despawn {
                    entity_id: 1,
                    reason: DespawnReason::ZoneTransfer,
                    ..
                }
            ) {
                watcher_saw_despawn = true;
            }
        }
        assert!(watcher_saw_despawn);

        // Chat isolation: Traveler in Zone 2 chats; Watcher in Zone 1 must NOT receive it.
        mgr.handle_command(ZoneCommand::ZoneTransferReady {
            entity_id: 1,
            transfer_epoch: 1,
        })
        .await;
        mgr.handle_command(ZoneCommand::Chat {
            entity_id: 1,
            channel: "zone".into(),
            text: "hello ashenwood".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::ChatBroadcast { .. }
        ));
        assert!(
            rx2.try_recv().is_err(),
            "Zone 1 player must not see Zone 2 chat"
        );

        // Move Traveler to portal_z2_to_z1 immediately -> OnCooldown.
        {
            let p = mgr
                .zones
                .get_mut(&ZONE_2_ID)
                .unwrap()
                .players
                .get_mut(&1)
                .unwrap();
            p.position.x = -14.0;
            p.position.z = 12.0;
        }
        mgr.handle_portal_use(1, PORTAL_Z2_TO_Z1.to_string()).await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::OnCooldown,
                ..
            }
        ));

        // Advance past cooldown (40 ticks) and transfer back to Zone 1.
        for _ in 0..PORTAL_COOLDOWN_TICKS {
            mgr.step_tick();
        }
        while rx1.try_recv().is_ok() {}
        while rx2.try_recv().is_ok() {}

        mgr.handle_portal_use(1, PORTAL_Z2_TO_Z1.to_string()).await;
        assert_eq!(mgr.entity_zones[&1], STARTER_ZONE_ID);
        let mut saw_back = false;
        while let Ok(msg) = rx1.try_recv() {
            if let ServerMessage::ZoneTransfer {
                from_zone_id: ZONE_2_ID,
                to_zone_id: STARTER_ZONE_ID,
                position,
                ..
            } = msg
            {
                assert!((position.x - 54.0).abs() < 1e-4);
                assert!((position.z - (-48.0)).abs() < 1e-4);
                saw_back = true;
            }
        }
        assert!(saw_back, "expected Zone 2 -> Zone 1 transfer");
    }

    #[tokio::test]
    async fn m14_world_time_clock_advances_and_emits_periodic_sync() {
        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 60.0, // 1 full day per 60s -> 24h / 1200 ticks = 0.02h/tick
                start_time_hours: 23.5,
            },
            Arc::new(SqliteCharacterStore::open(":memory:").unwrap()),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let (tx, mut rx) = mpsc::channel(2048);
        let rec = CharacterRecord::new_starter(
            1,
            1,
            "ClockWatcher".into(),
            CharacterClass::Cleric,
            CharacterAppearance::default(),
        );
        mgr.handle_join(1, "ClockWatcher".into(), rec, false, tx)
            .await;
        while rx.try_recv().is_ok() {}

        for _ in 0..WORLD_TIME_SYNC_INTERVAL_TICKS {
            mgr.step_tick();
        }
        // After 1200 ticks (60s) with 60s day length, clock wraps back near 23.5.
        assert!((mgr.world_time_hours - 23.5).abs() < 0.01);
        let mut saw_periodic = false;
        while let Ok(msg) = rx.try_recv() {
            if matches!(
                msg,
                ServerMessage::WorldTimeSync {
                    server_tick: WORLD_TIME_SYNC_INTERVAL_TICKS,
                    ..
                }
            ) {
                saw_periodic = true;
            }
        }
        assert!(saw_periodic, "expected periodic WorldTimeSync at tick 1200");
    }

    #[tokio::test]
    async fn m14_realtime_world_clock_tracks_server_local_time() {
        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Realtime,
            Arc::new(SqliteCharacterStore::open(":memory:").unwrap()),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        assert!((mgr.day_length_seconds - crate::protocol::REALTIME_DAY_LENGTH_SECS).abs() < 1e-3);

        let before = current_local_time_hours();
        mgr.step_tick();
        let after = current_local_time_hours();

        let (tx, mut rx) = mpsc::channel(256);
        let rec = CharacterRecord::new_starter(
            1,
            1,
            "RealtimeWatcher".into(),
            CharacterClass::Cleric,
            CharacterAppearance::default(),
        );
        mgr.handle_join(1, "RealtimeWatcher".into(), rec, false, tx)
            .await;
        let mut saw_realtime_sync = false;
        while let Ok(msg) = rx.try_recv() {
            if let ServerMessage::WorldTimeSync {
                time_of_day_hours,
                day_length_seconds,
                ..
            } = msg
            {
                saw_realtime_sync = true;
                assert!((day_length_seconds - 86_400.0).abs() < 1e-3);
                assert!((0.0..24.0).contains(&time_of_day_hours));
                let delta_before = (time_of_day_hours - before + 24.0) % 24.0;
                let delta_after = (after - time_of_day_hours + 24.0) % 24.0;
                assert!(
                    delta_before < 0.01 || delta_before > 23.99 || delta_after < 0.01,
                    "time_of_day_hours={time_of_day_hours}, before={before}, after={after}"
                );
            }
        }
        assert!(saw_realtime_sync, "expected realtime WorldTimeSync on join");
    }

    #[tokio::test]
    async fn m17_world_objects_seats_doors_harvest_and_sit() {
        let sqlite = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let rec1 = create_test_persisted_character(
            &sqlite,
            "sittera@test.invalid",
            "SitterA",
            CharacterClass::Warrior,
        )
        .await;
        let rec2 = create_test_persisted_character(
            &sqlite,
            "sitterb@test.invalid",
            "SitterB",
            CharacterClass::Mage,
        )
        .await;
        let store: Arc<dyn CharacterStore> = sqlite;
        let terrain: Arc<dyn TerrainSampler> = Arc::new(HeightmapTerrain::from_zone_1_spec());
        // respawn_scale = 0.01 -> harvest node respawns in 9 ticks (450 ms) for fast testing.
        let mut world = WorldState::new(STARTER_ZONE_ID, 0.01, store, terrain);

        let (tx1, mut rx1) = mpsc::channel(256);
        let (tx2, mut rx2) = mpsc::channel(256);
        world.handle_join(1, "SitterA".into(), rec1, true, tx1);
        world.handle_join(2, "SitterB".into(), rec2, true, tx2);

        // Both players receive WorldObjectSync on join with seats, door, and harvest nodes.
        let mut saw_sync = false;
        while let Ok(msg) = rx1.try_recv() {
            if let ServerMessage::WorldObjectSync {
                zone_id, objects, ..
            } = msg
            {
                assert_eq!(zone_id, STARTER_ZONE_ID);
                assert!(objects.len() >= 7);
                saw_sync = true;
            }
        }
        assert!(saw_sync, "expected WorldObjectSync on join");
        while rx2.try_recv().is_ok() {}

        // 1. Seat interaction: move player 1 within 2.5 m of Sanctuary Bench (3_000_001).
        let bench_id = WORLD_OBJECT_ID_BASE + 1;
        let bench_pos = world.world_objects[&bench_id].position;
        world.players.get_mut(&1).unwrap().position =
            Vec3::new(bench_pos.x + 1.0, bench_pos.y, bench_pos.z);
        world.players.get_mut(&2).unwrap().position =
            Vec3::new(bench_pos.x + 1.2, bench_pos.y, bench_pos.z);

        world.handle_world_object_interact(1, bench_id);
        assert_eq!(world.players[&1].posture, EntityPosture::Seated);
        assert_eq!(world.players[&1].position, bench_pos);
        assert_eq!(world.world_objects[&bench_id].occupied_by, Some(1));

        // Player 2 tries the same occupied seat -> ObjectUnavailable.
        while rx2.try_recv().is_ok() {}
        world.handle_world_object_interact(2, bench_id);
        let err = rx2.try_recv().expect("expected error for occupied seat");
        assert!(matches!(
            err,
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::ObjectUnavailable,
                ..
            }
        ));

        // Non-zero MoveInput stands player 1 up and releases the seat.
        world.handle_move_input(
            1,
            MoveInputData {
                seq: 1,
                forward: 1,
                strafe: 0,
                turn: 0,
                yaw: 0.0,
                run: true,
            },
        );
        world.step_tick();
        assert_eq!(world.players[&1].posture, EntityPosture::Standing);
        assert_eq!(world.world_objects[&bench_id].occupied_by, None);

        // /sit (EmoteSit) near a free seat snaps to it; /sit again stands up.
        world.players.get_mut(&2).unwrap().position =
            Vec3::new(bench_pos.x + 1.0, bench_pos.y, bench_pos.z);
        world.handle_emote_sit(2);
        assert_eq!(world.players[&2].posture, EntityPosture::Seated);
        assert_eq!(world.world_objects[&bench_id].occupied_by, Some(2));
        world.handle_emote_sit(2);
        assert_eq!(world.players[&2].posture, EntityPosture::Standing);
        assert_eq!(world.world_objects[&bench_id].occupied_by, None);

        // /sit away from any seat enters ground-sit.
        world.players.get_mut(&1).unwrap().position = Vec3::new(40.0, 0.0, 40.0);
        world.handle_emote_sit(1);
        assert_eq!(world.players[&1].posture, EntityPosture::Seated);
        assert_eq!(world.players[&1].seated_object_id, None);
        // Using an ability stands them back up.
        world.handle_ability_use(1, ABILITY_SECOND_WIND.into(), None);
        assert_eq!(world.players[&1].posture, EntityPosture::Standing);

        // 2. Door toggle + 60 s auto-close.
        let gate_id = WORLD_OBJECT_ID_BASE + 4;
        let gate_pos = world.world_objects[&gate_id].position;
        world.players.get_mut(&1).unwrap().position =
            Vec3::new(gate_pos.x, gate_pos.y, gate_pos.z + 1.5);
        world.handle_world_object_interact(1, gate_id);
        assert_eq!(world.world_objects[&gate_id].state, "open");
        for _ in 0..DOOR_AUTO_CLOSE_TICKS {
            world.step_tick();
        }
        assert_eq!(world.world_objects[&gate_id].state, "closed");

        // 3. Harvest node: InventoryFull keeps node ready, then normal harvest depletes & respawns.
        let herb_id = WORLD_OBJECT_ID_BASE + 5;
        let herb_pos = world.world_objects[&herb_id].position;
        world.players.get_mut(&1).unwrap().position =
            Vec3::new(herb_pos.x + 1.0, herb_pos.y, herb_pos.z);
        world
            .players
            .get_mut(&1)
            .unwrap()
            .assets
            .set_bag(std::array::from_fn(|_| {
                Some(BagSlot {
                    item_id: "wolf_pelt".into(),
                    quantity: 20,
                })
            }));
        while rx1.try_recv().is_ok() {}
        world.handle_world_object_interact(1, herb_id);
        let full_err = rx1.try_recv().expect("expected InventoryFull");
        assert!(matches!(
            full_err,
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::InventoryFull,
                ..
            }
        ));
        assert_eq!(world.world_objects[&herb_id].state, "ready");

        // Free one bag slot and harvest -> depleted + InventorySync with silverleaf_herb.
        world
            .players
            .get_mut(&1)
            .unwrap()
            .assets
            .set_bag_slot(0, None);
        world.handle_world_object_interact(1, herb_id);
        assert_eq!(world.world_objects[&herb_id].state, "depleted");
        assert_eq!(
            world.players[&1].assets.bag()[0].as_ref().unwrap().item_id,
            "silverleaf_herb"
        );
        // Step scaled respawn ticks -> node returns to "ready".
        for _ in 0..15 {
            world.step_tick();
        }
        assert_eq!(world.world_objects[&herb_id].state, "ready");
    }

    #[tokio::test]
    async fn m17_authoritative_patrols_and_anchored_hub_npcs() {
        let store: Arc<dyn CharacterStore> =
            Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let t1: Arc<dyn TerrainSampler> = Arc::new(HeightmapTerrain::from_zone_1_spec());
        let mut z1 = WorldState::new(
            STARTER_ZONE_ID,
            1.0,
            Arc::clone(&store) as Arc<dyn CharacterStore>,
            Arc::clone(&t1),
        );

        let rowan_start = z1.npcs[&(NPC_ENTITY_ID_BASE + 8)].position;
        let aldric_start = z1.npcs[&(NPC_ENTITY_ID_BASE + 6)].position;
        let mara_start = z1.npcs[&(NPC_ENTITY_ID_BASE + 7)].position;
        let wolf_home = z1.npcs[&(NPC_ENTITY_ID_BASE + 1)].home_position;

        for _ in 0..120 {
            z1.step_tick();
        }

        // Guard Rowan moved along patrol loop and stays terrain-snapped.
        let rowan = &z1.npcs[&(NPC_ENTITY_ID_BASE + 8)];
        assert!(
            rowan.position.planar_distance(rowan_start) > 1.0,
            "Guard Rowan must patrol"
        );
        assert!(
            (rowan.position.y - t1.height_at(rowan.position.x, rowan.position.z)).abs() <= 0.002
        );

        // Idle Timber Wolf roamed within <= 8 m of home_position.
        let wolf = &z1.npcs[&(NPC_ENTITY_ID_BASE + 1)];
        let wolf_dist = wolf.position.planar_distance(wolf_home);
        assert!(wolf_dist > 0.5 && wolf_dist <= 8.0, "wolf dist={wolf_dist}");

        // Quest & Vendor NPCs remain strictly anchored.
        assert_eq!(z1.npcs[&(NPC_ENTITY_ID_BASE + 6)].position, aldric_start);
        assert_eq!(z1.npcs[&(NPC_ENTITY_ID_BASE + 7)].position, mara_start);
    }

    #[tokio::test]
    async fn m17_party_lifecycle_cross_zone_chat_and_shared_combat() {
        let store: Arc<dyn CharacterStore> =
            Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Realtime,
            store,
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );

        let (tx1, mut rx1) = mpsc::channel(256);
        let (tx2, mut rx2) = mpsc::channel(256);
        let (tx3, mut rx3) = mpsc::channel(256);
        let mut r1 = CharacterRecord::new_starter(
            1,
            1,
            "LeaderA".into(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        let mut r2 = CharacterRecord::new_starter(
            2,
            2,
            "BuddyB".into(),
            CharacterClass::Mage,
            CharacterAppearance::default(),
        );
        let r3 = CharacterRecord::new_starter(
            3,
            3,
            "OutsiderC".into(),
            CharacterClass::Cleric,
            CharacterAppearance::default(),
        );
        // Give both LeaderA and BuddyB the active wolf_cull quest.
        r1.quests.insert(
            "cull_the_pack".into(),
            PersistedQuestState {
                quest_id: "cull_the_pack".into(),
                status: QuestStatus::InProgress,
                progress: 0,
            },
        );
        r2.quests.insert(
            "cull_the_pack".into(),
            PersistedQuestState {
                quest_id: "cull_the_pack".into(),
                status: QuestStatus::InProgress,
                progress: 0,
            },
        );

        mgr.handle_join(1, "LeaderA".into(), r1, true, tx1).await;
        mgr.handle_join(2, "BuddyB".into(), r2, true, tx2).await;
        mgr.handle_join(3, "OutsiderC".into(), r3, true, tx3).await;
        while rx1.try_recv().is_ok() {}
        while rx2.try_recv().is_ok() {}
        while rx3.try_recv().is_ok() {}

        // Invite BuddyB and accept -> PartySync received by both.
        mgr.handle_command(ZoneCommand::PartyInvite {
            entity_id: 1,
            target_name: "buddyb".into(),
        })
        .await;
        let invite_id = match rx2.try_recv().expect("expected PartyInviteReceived") {
            ServerMessage::PartyInviteReceived {
                invite_id,
                from_name,
                ..
            } => {
                assert_eq!(from_name, "LeaderA");
                invite_id
            }
            other => panic!("unexpected msg: {other:?}"),
        };
        mgr.handle_command(ZoneCommand::PartyInviteResponse {
            entity_id: 2,
            invite_id,
            accept: true,
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::PartySync {
                party_id: Some(_),
                ..
            }
        ));
        assert!(matches!(
            rx2.try_recv().unwrap(),
            ServerMessage::PartySync {
                party_id: Some(_),
                ..
            }
        ));

        // Party chat reaches LeaderA & BuddyB, NOT OutsiderC.
        mgr.handle_command(ZoneCommand::Chat {
            entity_id: 1,
            channel: "party".into(),
            text: "pulling wolf".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::ChatBroadcast { channel, .. } if channel == "party"
        ));
        assert!(matches!(
            rx2.try_recv().unwrap(),
            ServerMessage::ChatBroadcast { channel, .. } if channel == "party"
        ));
        assert!(rx3.try_recv().is_err(), "non-party member must not see /p");

        // Shared kill within 40 m: both get quest credit, +10% split XP, and gold split.
        let wolf_id = NPC_ENTITY_ID_BASE + 1;
        let wolf_pos = mgr.zones[&STARTER_ZONE_ID].npcs[&wolf_id].position;
        {
            let z1 = mgr.zones.get_mut(&STARTER_ZONE_ID).unwrap();
            z1.players.get_mut(&1).unwrap().position =
                Vec3::new(wolf_pos.x + 1.5, wolf_pos.y, wolf_pos.z);
            z1.players.get_mut(&2).unwrap().position =
                Vec3::new(wolf_pos.x + 10.0, wolf_pos.y, wolf_pos.z);
            z1.npcs.get_mut(&wolf_id).unwrap().hp = 1;
        }
        mgr.handle_command(ZoneCommand::AbilityUse {
            entity_id: 1,
            ability_id: ABILITY_HEROIC_STRIKE.into(),
            target_id: Some(wolf_id),
        })
        .await;
        let z1 = &mgr.zones[&STARTER_ZONE_ID];
        assert_eq!(z1.players[&1].quests["cull_the_pack"].progress, 1);
        assert_eq!(z1.players[&2].quests["cull_the_pack"].progress, 1);
        // Wolf XP = 35; 2-player bonus = +10% -> 38 / 2 = 19 XP each.
        assert_eq!(z1.players[&1].xp, 19);
        assert_eq!(z1.players[&2].xp, 19);

        // Leave auto-disbands 2-player party and sends empty PartySync to both.
        while rx1.try_recv().is_ok() {}
        while rx2.try_recv().is_ok() {}
        mgr.handle_command(ZoneCommand::PartyLeave { entity_id: 1 })
            .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::PartySync { party_id: None, .. }
        ));
        assert!(matches!(
            rx2.try_recv().unwrap(),
            ServerMessage::PartySync { party_id: None, .. }
        ));
    }
    // ---- M19 Kingsmarket vendor tests (spec #197 E-series, server side) ----

    async fn km_world(
        email: &str,
        name: &str,
        x: f32,
        z: f32,
        gold: u32,
        bag: Vec<BagSlotEntry>,
    ) -> (
        WorldState,
        mpsc::Receiver<ServerMessage>,
        Arc<SqliteCharacterStore>,
        CharacterRecord,
    ) {
        let sqlite = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut rec =
            create_test_persisted_character(&sqlite, email, name, CharacterClass::Warrior).await;
        rec.zone_id = ZONE_3_ID;
        rec.pos_x = x;
        rec.pos_z = z;
        rec.gold = gold;
        rec.bag = bag;
        {
            use crate::persistence::CharacterStore;
            let seq = sqlite.next_save_seq(rec.id);
            sqlite.save_seq(rec.clone(), seq).await.unwrap();
        }
        let store: Arc<dyn CharacterStore> = sqlite.clone();
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(ZONE_3_ID, 1.0, store, terrain);
        let (tx, mut rx) = mpsc::channel(128);
        world.handle_join(1, name.to_string(), rec.clone(), false, tx);
        while rx.try_recv().is_ok() {}
        (world, rx, sqlite, rec)
    }

    fn drain(rx: &mut mpsc::Receiver<ServerMessage>) -> Vec<ServerMessage> {
        let mut out = Vec::new();
        while let Ok(m) = rx.try_recv() {
            out.push(m);
        }
        out
    }

    fn error_code(msgs: &[ServerMessage]) -> Option<(ErrorCode, Option<u32>)> {
        msgs.iter().find_map(|m| match m {
            ServerMessage::Error {
                code,
                restock_seconds,
                ..
            } => Some((*code, *restock_seconds)),
            _ => None,
        })
    }

    async fn reload(store: &Arc<SqliteCharacterStore>, rec: &CharacterRecord) -> CharacterRecord {
        use crate::persistence::CharacterStore;
        store
            .load_owned_character(rec.account_id, rec.id)
            .await
            .unwrap()
            .unwrap()
    }

    #[tokio::test]
    async fn km_zone_3_has_eight_npcs_named_kingsmarket() {
        let store: Arc<dyn CharacterStore> =
            Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let world = WorldState::new(ZONE_3_ID, 1.0, store, terrain);
        let ids: Vec<u64> = world.npcs.keys().copied().collect();
        assert_eq!(ids, (1_000_200..=1_000_207).collect::<Vec<u64>>());
        assert_eq!(zone_name(ZONE_3_ID), Some("Kingsmarket"));
        assert!(world.npcs.values().all(|n| n.passive));
        // Four Zone 3 portals: 1<->3 and 2<->3.
        let km: Vec<_> = PORTALS
            .iter()
            .filter(|p| p.from_zone_id == ZONE_3_ID || p.to_zone_id == ZONE_3_ID)
            .collect();
        assert_eq!(km.len(), 4);
    }

    #[tokio::test]
    async fn km_e2_quantity_bounds_are_bad_message() {
        let (mut world, mut rx, _s, _r) =
            km_world("q@test.invalid", "QtyTest", -33.0, -15.2, 100_000, vec![]).await;
        for q in [0u32, 201] {
            world.handle_vendor_buy(
                1,
                1_000_200,
                "copper_dagger".to_string(),
                q,
                next_test_req_id(),
            );
            assert_eq!(
                error_code(&drain(&mut rx)).map(|e| e.0),
                Some(ErrorCode::BadMessage)
            );
        }
        // 200 loaves (stack 20) spread across 10 slots.
        world.handle_vendor_buy(
            1,
            1_000_200,
            "copper_dagger".to_string(),
            1,
            next_test_req_id(),
        );
        assert!(error_code(&drain(&mut rx)).is_none());
    }

    #[tokio::test]
    async fn km_e17_partial_fit_fails_whole_trade_and_leaves_stock_rows_unchanged() {
        use crate::persistence::CharacterStore;
        // After the greatsword below takes slot 8, there is room for exactly 150
        // loaves: a partial stack of 10 plus 7 empty slots.
        let mut bag: Vec<BagSlotEntry> = (0..7)
            .map(|slot| BagSlotEntry {
                slot,
                item_id: "wolf_pelt".to_string(),
                quantity: 1,
            })
            .collect();
        bag.push(BagSlotEntry {
            slot: 7,
            item_id: "loaf_of_bread".to_string(),
            quantity: 10,
        });
        let (mut world, mut rx, store, rec) =
            km_world("fit@test.invalid", "FitTest", -33.0, -15.2, 5_000, bag).await;
        world.vendor_clock_unix = Some(1_900_000_000);
        // Part of a limited item already bought from Garrick.
        world.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".to_string(),
            1,
            next_test_req_id(),
        );
        assert!(error_code(&drain(&mut rx)).is_none());
        let row_before = store
            .load_vendor_stock(rec.id, 1_000_200, "ashen_iron_greatsword")
            .unwrap()
            .unwrap();
        assert_eq!(row_before.remaining, 2);
        let gold_before = world.players[&1].assets.gold();
        let bag_before = world.players[&1].assets.bag().clone();
        let db_before = reload(&store, &rec).await;

        // Walk to Hobb Barrelwick and try 200 loaves.
        world.players.get_mut(&1).unwrap().position = Vec3::new(20.0, 0.0, 37.0);
        world.handle_vendor_buy(
            1,
            1_000_205,
            "loaf_of_bread".to_string(),
            200,
            next_test_req_id(),
        );
        let msgs = drain(&mut rx);
        assert_eq!(
            error_code(&msgs).map(|e| e.0),
            Some(ErrorCode::InventoryFull)
        );
        assert!(!msgs
            .iter()
            .any(|m| matches!(m, ServerMessage::InventorySync { .. })));
        assert_eq!(world.players[&1].assets.gold(), gold_before);
        assert_eq!(*world.players[&1].assets.bag(), bag_before);
        let db = reload(&store, &rec).await;
        assert_eq!(db.gold, db_before.gold);
        assert_eq!(db.bag, db_before.bag);
        assert_eq!(
            store
                .load_vendor_stock(rec.id, 1_000_200, "ashen_iron_greatsword")
                .unwrap()
                .unwrap(),
            row_before
        );

        // Exactly 150 fits: the partial stack fills first, then empty slots.
        world.handle_vendor_buy(
            1,
            1_000_205,
            "loaf_of_bread".to_string(),
            150,
            next_test_req_id(),
        );
        let msgs = drain(&mut rx);
        assert!(error_code(&msgs).is_none(), "{msgs:?}");
        assert_eq!(world.players[&1].assets.gold(), gold_before - 600);
        let db = reload(&store, &rec).await;
        assert_eq!(db.gold, gold_before - 600);
        assert_eq!(db.bag.len(), 16);
        assert!(db
            .bag
            .iter()
            .filter(|s| s.item_id == "loaf_of_bread")
            .all(|s| s.quantity == 20));
    }

    #[tokio::test]
    async fn km_e3_full_200_buy_spreads_over_ten_slots() {
        let (mut world, mut rx, store, rec) = km_world(
            "spread@test.invalid",
            "SpreadTest",
            20.0,
            37.0,
            5_000,
            vec![],
        )
        .await;
        world.handle_vendor_buy(
            1,
            1_000_205,
            "loaf_of_bread".to_string(),
            200,
            next_test_req_id(),
        );
        assert!(error_code(&drain(&mut rx)).is_none());
        let db = reload(&store, &rec).await;
        assert_eq!(db.gold, 5_000 - 800);
        assert_eq!(db.bag.len(), 10);
        assert!(db
            .bag
            .iter()
            .all(|s| s.item_id == "loaf_of_bread" && s.quantity == 20));
    }

    #[tokio::test]
    async fn km_gold_cap_on_sell_and_insufficient_gold_on_buy() {
        let bag = vec![BagSlotEntry {
            slot: 0,
            item_id: "wolf_pelt".to_string(),
            quantity: 5,
        }];
        let (mut world, mut rx, store, rec) =
            km_world("cap@test.invalid", "CapTest", 42.0, 8.0, MAX_GOLD - 1, bag).await;
        // Odette buys anything back at its sell_value; 5 pelts would pass the cap.
        world.handle_vendor_sell(1, 1_000_203, 0, 5, next_test_req_id());
        assert_eq!(
            error_code(&drain(&mut rx)).map(|e| e.0),
            Some(ErrorCode::GoldCap)
        );
        assert_eq!(world.players[&1].assets.gold(), MAX_GOLD - 1);
        assert_eq!(reload(&store, &rec).await.bag[0].quantity, 5);
        // Buying 200 greater potions costs 4000g; spend down then fail on gold.
        world.players.get_mut(&1).unwrap().assets.set_gold(10);
        world.handle_vendor_buy(
            1,
            1_000_203,
            "greater_healing_potion".to_string(),
            1,
            next_test_req_id(),
        );
        assert_eq!(
            error_code(&drain(&mut rx)).map(|e| e.0),
            Some(ErrorCode::InsufficientGold)
        );
    }

    #[tokio::test]
    async fn km_player_walks_through_doors_to_garrick_and_hobb_and_trades() {
        struct Trip {
            npc: u64,
            item: &'static str,
            door: (f32, f32),
            // A point on the solid east/west wall, reached from outside.
            wall_start: (f32, f32),
            route: &'static [(f32, f32)],
        }
        let trips = [
            Trip {
                npc: 1_000_200, // Garrick Ironhand, Blacksmith, east door
                item: "copper_dagger",
                door: (-26.3, -18.92),
                wall_start: (-24.0, -15.5),
                route: &[
                    (0.0, 10.0),
                    (-10.0, 10.0),
                    (-10.0, -18.92),
                    (-24.0, -18.92),
                    (-28.0, -18.92),
                    (-29.0, -18.92),
                    (-29.0, -17.2), // customer point in front of the counter
                ],
            },
            Trip {
                npc: 1_000_205, // Hobb Barrelwick, Provisioner, west door
                item: "loaf_of_bread",
                door: (12.0, 38.54),
                wall_start: (10.0, 36.0),
                route: &[
                    (2.0, 39.0),
                    (10.0, 38.54),
                    (14.5, 38.54),
                    (16.0, 38.54),
                    (16.0, 39.0), // customer point in front of the counter
                ],
            },
        ];

        fn walk(
            world: &mut WorldState,
            rx: &mut mpsc::Receiver<ServerMessage>,
            seq: &mut u32,
            target: (f32, f32),
            max_ticks: u32,
        ) {
            for _ in 0..max_ticks {
                let pos = world.players[&1].position;
                let (dx, dz) = (target.0 - pos.x, target.1 - pos.z);
                let dist = dx.hypot(dz);
                if dist < 0.2 {
                    return;
                }
                *seq += 1;
                world.handle_move_input(
                    1,
                    MoveInputData {
                        seq: *seq,
                        forward: 1,
                        strafe: 0,
                        turn: 0,
                        yaw: (-dx).atan2(-dz),
                        run: dist > 1.0,
                    },
                );
                world.step_tick();
                drain(rx);
            }
        }

        for trip in trips {
            // Trying to cross the solid wall beside the door must fail.
            let (mut blocked, mut blocked_rx, _, _) = km_world(
                "blocked@test.invalid",
                "BlockedWalker",
                trip.wall_start.0,
                trip.wall_start.1,
                1_000,
                vec![],
            )
            .await;
            let mut seq = 0;
            let inward = if trip.door.0 < 0.0 { -4.0 } else { 4.0 };
            walk(
                &mut blocked,
                &mut blocked_rx,
                &mut seq,
                (trip.wall_start.0 + inward, trip.wall_start.1),
                80,
            );
            let p = blocked.players[&1].position;
            assert!(
                (p.x - trip.door.0) * inward < 0.0,
                "player crossed a solid wall near NPC {}: {p:?}",
                trip.npc
            );

            let (mut world, mut rx, _, _) = km_world(
                "door@test.invalid",
                "DoorWalker",
                ZONE_3_PLAYER_SPAWN.0,
                ZONE_3_PLAYER_SPAWN.1,
                1_000,
                vec![],
            )
            .await;
            world.handle_vendor_buy(1, trip.npc, trip.item.to_string(), 1, next_test_req_id());
            assert_eq!(
                error_code(&drain(&mut rx)).map(|e| e.0),
                Some(ErrorCode::OutOfRange)
            );

            let mut seq = 0;
            for &target in trip.route {
                walk(&mut world, &mut rx, &mut seq, target, 400);
                let p = world.players[&1].position;
                assert!(
                    (p.x - target.0).hypot(p.z - target.1) < 0.2,
                    "walk to NPC {} stopped at {p:?}, wanted {target:?}",
                    trip.npc
                );
            }

            let p = world.players[&1].position;
            let npc = world.npcs[&trip.npc].position;
            assert!((p.x - npc.x).hypot(p.z - npc.z) <= INTERACT_RANGE);
            world.handle_vendor_catalog_request(1, trip.npc);
            let msgs = drain(&mut rx);
            assert!(error_code(&msgs).is_none(), "{msgs:?}");
            world.handle_vendor_buy(1, trip.npc, trip.item.to_string(), 1, next_test_req_id());
            let msgs = drain(&mut rx);
            assert!(error_code(&msgs).is_none(), "{msgs:?}");
            assert!(
                world.players[&1].assets.gold() < 1_000,
                "purchase from {} failed",
                trip.npc
            );
        }
    }

    fn los_set_player(world: &mut WorldState, x: f32, z: f32) {
        world.players.get_mut(&1).unwrap().position = Vec3::new(x, 0.0, z);
    }

    fn los_walk(
        world: &mut WorldState,
        rx: &mut mpsc::Receiver<ServerMessage>,
        route: &[(f32, f32)],
    ) {
        let mut seq = 0;
        for &(x, z) in route {
            for _ in 0..400 {
                let p = world.players[&1].position;
                let (dx, dz) = (x - p.x, z - p.z);
                let dist = dx.hypot(dz);
                if dist < 0.2 {
                    break;
                }
                seq += 1;
                world.handle_move_input(
                    1,
                    MoveInputData {
                        seq,
                        forward: 1,
                        strafe: 0,
                        turn: 0,
                        yaw: (-dx).atan2(-dz),
                        run: dist > 1.0,
                    },
                );
                world.step_tick();
                drain(rx);
            }
            let p = world.players[&1].position;
            assert!(
                (p.x - x).hypot(p.z - z) < 0.2,
                "walk stopped at {p:?}, wanted ({x}, {z})"
            );
        }
    }

    fn los_assert_rejected(
        world: &mut WorldState,
        rx: &mut mpsc::Receiver<ServerMessage>,
        npc: u64,
        item: &str,
        reason: &str,
    ) {
        world.handle_vendor_catalog_request(1, npc);
        let catalog = drain(rx);
        world.handle_vendor_buy(1, npc, item.to_string(), 1, next_test_req_id());
        let buy = drain(rx);
        world.handle_vendor_sell(1, npc, 0, 1, next_test_req_id());
        let sell = drain(rx);
        for msgs in [catalog, buy, sell] {
            assert!(
                msgs.iter().any(|m| matches!(m, ServerMessage::Error {
                    code: ErrorCode::OutOfRange, message, ..
                } if message.contains(reason))),
                "{msgs:?}"
            );
            assert!(!msgs
                .iter()
                .any(|m| matches!(m, ServerMessage::VendorCatalog { .. })));
        }
        assert_eq!(world.players[&1].assets.gold(), 1_000);
    }

    fn los_assert_purchase(
        world: &mut WorldState,
        rx: &mut mpsc::Receiver<ServerMessage>,
        npc: u64,
        item: &str,
    ) {
        let p = world.players[&1].position;
        let n = world.npcs[&npc].position;
        assert!(p.planar_distance(n) <= INTERACT_RANGE);
        world.handle_vendor_catalog_request(1, npc);
        let msgs = drain(rx);
        assert!(error_code(&msgs).is_none(), "{msgs:?}");
        assert!(msgs
            .iter()
            .any(|m| matches!(m, ServerMessage::VendorCatalog { .. })));
        let gold = world.players[&1].assets.gold();
        world.handle_vendor_buy(1, npc, item.to_string(), 1, next_test_req_id());
        let msgs = drain(rx);
        assert!(error_code(&msgs).is_none(), "{msgs:?}");
        assert!(
            world.players[&1].assets.gold() < gold,
            "purchase from {npc} failed"
        );
    }

    #[tokio::test]
    async fn km_wren_through_north_wall_is_rejected() {
        let (mut world, mut rx, _, _) = km_world(
            "wren-wall@test.invalid",
            "WrenWall",
            -38.0,
            -50.4,
            1_000,
            vec![],
        )
        .await;
        los_set_player(&mut world, -38.0, -50.4);
        let p = world.players[&1].position;
        let n = world.npcs[&crate::vendors::KM_WREN].position;
        assert!((p.planar_distance(n) - 4.4).abs() < 0.01);
        los_assert_rejected(
            &mut world,
            &mut rx,
            crate::vendors::KM_WREN,
            "bowstring",
            "line of sight blocked",
        );
    }

    #[tokio::test]
    async fn km_wren_through_south_door_is_accepted() {
        let (mut world, mut rx, _, _) = km_world(
            "wren-door@test.invalid",
            "WrenDoor",
            -38.0,
            -29.0,
            1_000,
            vec![],
        )
        .await;
        los_set_player(&mut world, -38.0, -29.0);
        los_walk(
            &mut world,
            &mut rx,
            &[(-38.0, -32.3), (-38.0, -35.0), (-38.0, -42.0)],
        );
        los_assert_purchase(&mut world, &mut rx, crate::vendors::KM_WREN, "bowstring");
    }

    #[tokio::test]
    async fn km_garrick_through_east_door_is_accepted() {
        let (mut world, mut rx, _, _) = km_world(
            "gar-door@test.invalid",
            "GarDoor",
            -23.0,
            -18.92,
            1_000,
            vec![],
        )
        .await;
        los_set_player(&mut world, -23.0, -18.92);
        los_walk(
            &mut world,
            &mut rx,
            &[(-26.3, -18.92), (-28.5, -18.92), (-29.0, -17.2)],
        );
        los_assert_purchase(
            &mut world,
            &mut rx,
            crate::vendors::KM_GARRICK,
            "copper_dagger",
        );
    }

    #[tokio::test]
    async fn km_garrick_from_back_wall_is_rejected() {
        let (mut world, mut rx, _, _) = km_world(
            "gar-wall@test.invalid",
            "GarWall",
            -36.2,
            -17.2,
            1_000,
            vec![],
        )
        .await;
        los_set_player(&mut world, -36.2, -17.2);
        let npc = crate::vendors::KM_GARRICK;
        // Just outside the west (back) wall of the refitted smithy.
        assert!(
            world.players[&1]
                .position
                .planar_distance(world.npcs[&npc].position)
                <= INTERACT_RANGE
        );
        los_assert_rejected(
            &mut world,
            &mut rx,
            npc,
            "copper_dagger",
            "line of sight blocked",
        );
        // Move him closer to the same back wall in this test only.
        world.npcs.get_mut(&npc).unwrap().position = Vec3::new(-34.0, 0.0, -17.2);
        assert!(
            world.players[&1]
                .position
                .planar_distance(world.npcs[&npc].position)
                <= INTERACT_RANGE
        );
        los_assert_rejected(
            &mut world,
            &mut rx,
            npc,
            "copper_dagger",
            "line of sight blocked",
        );
    }

    #[tokio::test]
    async fn km_garrick_trades_across_his_counter() {
        let (mut world, mut rx, _, _) = km_world(
            "gar-counter@test.invalid",
            "GarCounter",
            -29.0,
            -17.2,
            1_000,
            vec![],
        )
        .await;
        los_set_player(&mut world, -29.0, -17.2);
        let npc = crate::vendors::KM_GARRICK;
        let crossing =
            world
                .collision
                .segment_hit([-29.0, 0.0, -17.2], [-33.0, 0.0, -17.2], Body::PLAYER);
        assert_eq!(
            crossing.map(|c| c.id.as_str()),
            Some("z3_blacksmith_counter")
        );
        los_assert_purchase(&mut world, &mut rx, npc, "copper_dagger");

        let slot = world.players[&1]
            .assets
            .bag()
            .iter()
            .position(|s| s.as_ref().is_some_and(|s| s.item_id == "copper_dagger"))
            .unwrap() as u8;
        let gold = world.players[&1].assets.gold();
        world.handle_vendor_sell(1, npc, slot, 1, next_test_req_id());
        let msgs = drain(&mut rx);
        assert!(error_code(&msgs).is_none(), "{msgs:?}");
        assert!(
            world.players[&1].assets.gold() > gold,
            "sale across the counter failed"
        );
    }

    #[tokio::test]
    async fn km_every_vendor_trades_across_counter() {
        let (mut world, mut rx, _, _) = km_world(
            "all-counters@test.invalid",
            "AllCounters",
            0.0,
            60.0,
            10_000,
            vec![],
        )
        .await;
        let customers = [
            (crate::vendors::KM_GARRICK, -29.0, -17.2),
            (crate::vendors::KM_BRUNHILD, 38.5, -14.0),
            (crate::vendors::KM_MIRELLE, -38.5, 10.0),
            (crate::vendors::KM_ODETTE, 38.5, 10.0),
            (crate::vendors::KM_TOBIN, -24.5, 39.0),
            (crate::vendors::KM_HOBB, 16.0, 39.0),
            (crate::vendors::KM_WREN, -38.0, -42.5),
        ];
        for (npc, x, z) in customers {
            los_set_player(&mut world, x, z);
            let item = crate::vendors::KINGSMARKET_VENDORS
                .iter()
                .find(|v| v.npc_entity_id == npc)
                .unwrap()
                .stock[0]
                .item_id;
            los_assert_purchase(&mut world, &mut rx, npc, item);
        }
    }

    #[tokio::test]
    async fn km_auctioneer_requires_line_of_sight() {
        let (mut world, mut rx, _, _) = km_world(
            "auction-los@test.invalid",
            "AuctionLos",
            0.0,
            -34.8,
            1_000,
            vec![],
        )
        .await;
        let npc = crate::vendors::KM_ALDOUS;
        // Test position near the north wall of the auction house.
        world.npcs.get_mut(&npc).unwrap().position = Vec3::new(0.0, 0.0, -32.4);
        los_set_player(&mut world, 0.0, -34.8);
        world.handle_vendor_catalog_request(1, npc);
        let msgs = drain(&mut rx);
        assert_eq!(error_code(&msgs).map(|e| e.0), Some(ErrorCode::OutOfRange));
        assert!(!msgs.iter().any(|m| matches!(
            m,
            ServerMessage::ChatBroadcast {
                from_entity_id: 1_000_207,
                ..
            }
        )));

        world.npcs.get_mut(&npc).unwrap().position = Vec3::new(0.0, 0.0, -31.5);
        los_set_player(&mut world, 0.0, -27.5);
        world.handle_vendor_catalog_request(1, npc);
        let msgs = drain(&mut rx);
        assert!(msgs.iter().any(|m| matches!(
            m,
            ServerMessage::ChatBroadcast {
                from_entity_id: 1_000_207,
                ..
            }
        )));
    }

    #[tokio::test]
    async fn world_object_requires_line_of_sight() {
        let (mut world, mut rx, _, _) = km_world(
            "object-los@test.invalid",
            "ObjectLos",
            -38.0,
            -50.4,
            1_000,
            vec![],
        )
        .await;
        world.collision = CollisionWorld::from_zone_json(
            r#"{"colliders_version":1,"colliders":[
              {"id":"wall","type":"obb","x":0,"z":0,"half_w":3,"half_d":0.3,"yaw_deg":0,
               "y_min":0,"y_max":4,"blocks_los":true}]}"#,
        )
        .unwrap();
        let object_id = 3_000_999;
        world.world_objects.insert(
            object_id,
            WorldObject {
                object_id,
                kind: WorldObjectKind::Seat,
                template_id: "sanctuary_bench",
                name: "Test Bench",
                position: Vec3::new(0.0, 0.0, 1.0),
                yaw: 0.0,
                state: "ready",
                occupied_by: None,
                harvest_item_id: None,
                station_kind: None,
                reset_at_tick: 0,
            },
        );
        los_set_player(&mut world, 0.0, -1.0);
        world.handle_world_object_interact(1, object_id);
        let msgs = drain(&mut rx);
        assert_eq!(error_code(&msgs).map(|e| e.0), Some(ErrorCode::OutOfRange));
        assert_eq!(world.world_objects[&object_id].occupied_by, None);

        los_set_player(&mut world, 0.0, 2.0);
        world.handle_world_object_interact(1, object_id);
        let msgs = drain(&mut rx);
        assert!(error_code(&msgs).is_none(), "{msgs:?}");
    }

    #[tokio::test]
    async fn mailboxes_reject_use_through_walls_and_accept_open_ground() {
        let cases = [
            (
                STARTER_ZONE_ID,
                3_000_010,
                include_str!("../../../protocol/terrain/zone_1.json"),
            ),
            (
                ZONE_2_ID,
                3_000_110,
                include_str!("../../../protocol/terrain/zone_2.json"),
            ),
            (
                ZONE_3_ID,
                3_000_201,
                include_str!("../../../protocol/terrain/zone_3.json"),
            ),
        ];
        for (zone, mailbox, json) in cases {
            let (_, _, sqlite, mut rec) = km_world(
                "mailbox-los@test.invalid",
                "MailboxLos",
                0.0,
                60.0,
                0,
                vec![],
            )
            .await;
            let mut data: serde_json::Value = serde_json::from_str(json).unwrap();
            let linked = data["colliders"]
                .as_array()
                .unwrap()
                .iter()
                .find(|c| c["world_object_id"].as_u64() == Some(mailbox))
                .unwrap()
                .clone();
            assert_eq!(linked["blocks_los"], false, "zone {zone} mailbox collider");

            rec.zone_id = zone;
            rec.pos_x = linked["x"].as_f64().unwrap() as f32;
            rec.pos_z = linked["z"].as_f64().unwrap() as f32 + 2.0;
            let store: Arc<dyn crate::persistence::CharacterStore> = sqlite;
            let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
            let mut world = WorldState::new(zone, 1.0, store, terrain);
            let (tx, mut rx) = mpsc::channel(128);
            world.handle_join(1, "MailboxLos".to_string(), rec, false, tx);
            drain(&mut rx);

            let obj = &world.world_objects[&mailbox];
            assert_eq!(obj.kind, WorldObjectKind::Mailbox);
            let m = obj.position;
            let player = Vec3::new(m.x, m.y, m.z + 2.0);
            world.players.get_mut(&1).unwrap().position = player;

            // Open ground: both interacting with the mailbox and listing mail work.
            world.handle_world_object_interact(1, mailbox);
            let msgs = drain(&mut rx);
            assert!(error_code(&msgs).is_none(), "zone {zone}: {msgs:?}");
            assert!(
                msgs.iter()
                    .any(|x| matches!(x, ServerMessage::MailNotice { .. })),
                "zone {zone}: {msgs:?}"
            );
            world.handle_mail_list(1, 0);
            let msgs = drain(&mut rx);
            assert!(
                msgs.iter()
                    .any(|x| matches!(x, ServerMessage::MailPage { .. })),
                "zone {zone}: {msgs:?}"
            );

            // Keep the zone's real colliders and add a wall between player and mailbox.
            data["colliders"]
                .as_array_mut()
                .unwrap()
                .push(serde_json::json!({
                    "id": "test_mailbox_wall",
                    "type": "obb",
                    "x": m.x,
                    "z": m.z + 1.0,
                    "half_w": 2.0,
                    "half_d": 0.2,
                    "yaw_deg": 0.0,
                    "y_min": m.y - 1.0,
                    "y_max": m.y + 4.0,
                    "blocks_los": true
                }));
            world.collision = CollisionWorld::from_zone_json(&data.to_string()).unwrap();
            assert!(player.planar_distance(m) <= crate::protocol::MAILBOX_INTERACT_RANGE);

            let assert_blocked = |action: &str, msgs: Vec<ServerMessage>| {
                assert!(
                    msgs.iter().any(|x| matches!(x, ServerMessage::Error {
                        code: ErrorCode::OutOfRange, message, ..
                    } if message.contains("line of sight blocked"))),
                    "zone {zone}, {action}: {msgs:?}"
                );
                assert!(
                    !msgs.iter().any(|x| matches!(
                        x,
                        ServerMessage::MailPage { .. }
                            | ServerMessage::MailNotice { .. }
                            | ServerMessage::MailDetail { .. }
                    )),
                    "zone {zone}, {action}: {msgs:?}"
                );
            };
            world.handle_world_object_interact(1, mailbox);
            assert_blocked("interact", drain(&mut rx));
            world.handle_mail_list(1, 0);
            assert_blocked("list", drain(&mut rx));
            world.handle_mail_read(1, 1);
            assert_blocked("read", drain(&mut rx));
            world.handle_mail_claim(1, 1, next_test_req_id());
            assert_blocked("claim", drain(&mut rx));
            world.handle_mail_return(1, 1, next_test_req_id());
            assert_blocked("return", drain(&mut rx));
            world.handle_mail_delete(1, 1, next_test_req_id());
            assert_blocked("delete", drain(&mut rx));
            world.handle_mail_send(
                1,
                "MailboxLos".to_string(),
                "subject".to_string(),
                "body".to_string(),
                vec![],
                0,
                next_test_req_id(),
            );
            assert_blocked("send", drain(&mut rx));

            // Moving back to the open side restores access.
            world.players.get_mut(&1).unwrap().position = Vec3::new(m.x - 2.0, m.y, m.z);
            world.handle_mail_list(1, 0);
            let msgs = drain(&mut rx);
            assert!(
                msgs.iter()
                    .any(|x| matches!(x, ServerMessage::MailPage { .. })),
                "zone {zone}: {msgs:?}"
            );
        }
    }

    async fn followup_world(
        zone: u32,
        bag: Vec<BagSlotEntry>,
    ) -> (WorldState, mpsc::Receiver<ServerMessage>) {
        let (_, _, sqlite, mut rec) =
            km_world("followup@test.invalid", "Followup", 0.0, 60.0, 0, bag).await;
        rec.zone_id = zone;
        rec.pos_x = 70.0;
        rec.pos_z = 0.0;
        let store: Arc<dyn crate::persistence::CharacterStore> = sqlite;
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(zone, 1.0, store, terrain);
        let (tx, mut rx) = mpsc::channel(128);
        world.handle_join(1, "Followup".to_string(), rec, false, tx);
        drain(&mut rx);
        world.collision = followup_room(0.0, 0.0);
        (world, rx)
    }

    /// A test room centered on (x, z), with a solid west wall and an east door.
    fn followup_room(x: f32, z: f32) -> CollisionWorld {
        let wall = |id: &str, dx: f32, dz: f32, hw: f32, hd: f32| {
            serde_json::json!({
                "id": id, "type": "obb", "x": x + dx, "z": z + dz,
                "half_w": hw, "half_d": hd, "yaw_deg": 0.0,
                "y_min": -1.0, "y_max": 4.0, "blocks_los": true
            })
        };
        let data = serde_json::json!({
            "colliders_version": 1,
            "colliders": [
                wall("west", -1.5, 0.0, 0.2, 4.0),
                wall("north", 1.0, -4.0, 2.7, 0.2),
                wall("south", 1.0, 4.0, 2.7, 0.2),
                wall("east_north", 3.5, -2.6, 0.2, 1.4),
                wall("east_south", 3.5, 2.6, 0.2, 1.4)
            ]
        });
        CollisionWorld::from_zone_json(&data.to_string()).unwrap()
    }

    fn followup_assert_blocked(msgs: &[ServerMessage]) {
        assert!(
            msgs.iter().any(|m| matches!(m, ServerMessage::Error {
                code: ErrorCode::OutOfRange, message, ..
            } if message.contains("line of sight blocked"))),
            "{msgs:?}"
        );
    }

    #[tokio::test]
    async fn quest_accept_and_turn_in_require_line_of_sight() {
        let (mut world, mut rx) = followup_world(STARTER_ZONE_ID, vec![]).await;
        let giver = 1_000_006; // Captain Aldric
        assert_eq!(world.npcs[&giver].archetype, ARCHETYPE_QUEST_GIVER);
        world.npcs.get_mut(&giver).unwrap().position = Vec3::new(0.0, 0.0, 0.0);
        let quest = "training_grounds".to_string();

        los_set_player(&mut world, -3.0, 0.0);
        world.handle_quest_accept(1, giver, quest.clone());
        followup_assert_blocked(&drain(&mut rx));
        assert!(!world.players[&1].quests.contains_key(&quest));

        los_set_player(&mut world, 3.5, 0.0);
        world.handle_quest_accept(1, giver, quest.clone());
        let msgs = drain(&mut rx);
        assert!(error_code(&msgs).is_none(), "{msgs:?}");
        assert_eq!(
            world.players[&1].quests[&quest].status,
            QuestStatus::InProgress
        );

        world
            .players
            .get_mut(&1)
            .unwrap()
            .quests
            .get_mut(&quest)
            .unwrap()
            .status = QuestStatus::Ready;
        let gold = world.players[&1].assets.gold();

        los_set_player(&mut world, -3.0, 0.0);
        world.handle_quest_turn_in(1, giver, quest.clone());
        followup_assert_blocked(&drain(&mut rx));
        assert_eq!(world.players[&1].quests[&quest].status, QuestStatus::Ready);
        assert_eq!(world.players[&1].assets.gold(), gold);

        los_set_player(&mut world, 3.5, 0.0);
        world.handle_quest_turn_in(1, giver, quest.clone());
        let msgs = drain(&mut rx);
        assert!(error_code(&msgs).is_none(), "{msgs:?}");
        assert_eq!(
            world.players[&1].quests[&quest].status,
            QuestStatus::Completed
        );
        assert!(world.players[&1].assets.gold() > gold);
    }

    #[tokio::test]
    async fn crafting_stations_require_line_of_sight() {
        let mut forge = crate::crafting::CRAFT_RECIPES
            .iter()
            .filter(|r| r.station_kind == STATION_BLACKSMITHING);
        let forge = forge.next().unwrap().recipe_id;
        for (zone, alchemy_id, forge_id) in [
            (STARTER_ZONE_ID, 3_000_008, 3_000_009),
            (ZONE_2_ID, 3_000_108, 3_000_109),
        ] {
            for (station_id, recipe_id) in [
                (alchemy_id, "craft_minor_healing_potion"),
                (forge_id, forge),
            ] {
                let recipe = crate::crafting::lookup_recipe(recipe_id).unwrap();
                let bag = recipe
                    .ingredients
                    .iter()
                    .enumerate()
                    .map(|(i, item)| BagSlotEntry {
                        slot: i as u8,
                        item_id: item.item_id.to_string(),
                        quantity: item.quantity,
                    })
                    .collect();
                let (mut world, mut rx) = followup_world(zone, bag).await;
                let station = &world.world_objects[&station_id];
                assert_eq!(station.kind, WorldObjectKind::CraftingStation);
                let pos = station.position;
                world.collision = followup_room(pos.x, pos.z);

                world.players.get_mut(&1).unwrap().position = Vec3::new(pos.x - 3.0, pos.y, pos.z);
                let before = world.players[&1].assets.bag().clone();
                world.handle_world_object_interact(1, station_id);
                let msgs = drain(&mut rx);
                followup_assert_blocked(&msgs);
                assert!(!msgs
                    .iter()
                    .any(|m| matches!(m, ServerMessage::CraftRecipesSync { .. })));

                world.handle_craft_request(1, station_id, recipe_id.to_string());
                let msgs = drain(&mut rx);
                followup_assert_blocked(&msgs);
                assert!(msgs
                    .iter()
                    .any(|m| matches!(m, ServerMessage::CraftResult { success: false, .. })));
                assert_eq!(*world.players[&1].assets.bag(), before);

                world.players.get_mut(&1).unwrap().position = Vec3::new(pos.x + 3.5, pos.y, pos.z);
                world.handle_world_object_interact(1, station_id);
                let msgs = drain(&mut rx);
                assert!(error_code(&msgs).is_none(), "{msgs:?}");
                assert!(msgs
                    .iter()
                    .any(|m| matches!(m, ServerMessage::CraftRecipesSync { .. })));

                world.handle_craft_request(1, station_id, recipe_id.to_string());
                let msgs = drain(&mut rx);
                assert!(error_code(&msgs).is_none(), "{msgs:?}");
                assert!(
                    msgs.iter()
                        .any(|m| matches!(m, ServerMessage::CraftResult { success: true, .. })),
                    "zone {zone}, {recipe_id}: {msgs:?}"
                );
            }
        }
    }

    #[tokio::test]
    async fn emote_sit_requires_line_of_sight() {
        let (mut world, mut rx) = followup_world(STARTER_ZONE_ID, vec![]).await;
        let seat = 3_000_001;
        let pos = Vec3::new(0.0, 0.0, 0.0);
        world.world_objects.get_mut(&seat).unwrap().position = pos;

        los_set_player(&mut world, -2.2, 0.0);
        world.handle_emote_sit(1);
        followup_assert_blocked(&drain(&mut rx));
        assert_eq!(world.world_objects[&seat].occupied_by, None);
        assert_eq!(world.players[&1].seated_object_id, None);
        assert_eq!(world.players[&1].posture, EntityPosture::Standing);

        // A farther visible seat is used instead of a nearer seat behind a wall.
        let visible = 3_000_002;
        world.world_objects.get_mut(&visible).unwrap().position = Vec3::new(-4.5, 0.0, 0.0);
        world.handle_emote_sit(1);
        let msgs = drain(&mut rx);
        assert!(error_code(&msgs).is_none(), "{msgs:?}");
        assert_eq!(world.players[&1].seated_object_id, Some(visible));
        assert_eq!(world.world_objects[&seat].occupied_by, None);
        world.handle_emote_sit(1);
        drain(&mut rx);

        los_set_player(&mut world, 1.0, 0.0);
        world.handle_emote_sit(1);
        let msgs = drain(&mut rx);
        assert!(error_code(&msgs).is_none(), "{msgs:?}");
        assert_eq!(world.players[&1].seated_object_id, Some(seat));
        assert_eq!(world.world_objects[&seat].occupied_by, Some(1));
    }

    #[tokio::test]
    async fn loot_pickup_requires_line_of_sight() {
        let (mut world, mut rx) = followup_world(STARTER_ZONE_ID, vec![]).await;
        let loot_id = 9_999_001;
        world.loot_drops.insert(
            loot_id,
            WorldLoot {
                loot_id,
                owner_entity_id: 1,
                position: Vec3::new(0.0, 0.0, 0.0),
                gold: 5,
                items: Vec::new(),
                exclusive_until_tick: 0,
                expires_at_tick: world.tick + 1000,
            },
        );
        los_set_player(&mut world, -3.0, 0.0);
        world.handle_loot_pickup(1, loot_id);
        followup_assert_blocked(&drain(&mut rx));
        assert!(world.loot_drops.contains_key(&loot_id));

        los_set_player(&mut world, 3.5, 0.0);
        world.handle_loot_pickup(1, loot_id);
        let msgs = drain(&mut rx);
        assert!(error_code(&msgs).is_none(), "{msgs:?}");
        assert!(!world.loot_drops.contains_key(&loot_id));
    }

    #[tokio::test]
    async fn km_out_of_range_vendor_is_rejected() {
        let (mut world, mut rx, _s, _r) =
            km_world("range@test.invalid", "RangeTest", 0.0, 60.0, 1_000, vec![]).await;
        world.handle_vendor_buy(
            1,
            1_000_200,
            "copper_dagger".to_string(),
            1,
            next_test_req_id(),
        );
        assert_eq!(
            error_code(&drain(&mut rx)).map(|e| e.0),
            Some(ErrorCode::OutOfRange)
        );
        assert_eq!(world.players[&1].assets.gold(), 1_000);

        // Same Z as the vendor, only X differs (toward the customer side, across
        // the counter): just beyond 5 m is out of range.
        let npc = world.npcs[&1_000_200].position;
        world.players.get_mut(&1).unwrap().position = Vec3::new(npc.x + 5.1, npc.y, npc.z);
        world.handle_vendor_catalog_request(1, 1_000_200);
        assert_eq!(
            error_code(&drain(&mut rx)).map(|e| e.0),
            Some(ErrorCode::OutOfRange)
        );
        world.handle_vendor_buy(
            1,
            1_000_200,
            "copper_dagger".to_string(),
            1,
            next_test_req_id(),
        );
        assert_eq!(
            error_code(&drain(&mut rx)).map(|e| e.0),
            Some(ErrorCode::OutOfRange)
        );
        assert_eq!(world.players[&1].assets.gold(), 1_000);

        // Within 5 m along X only, the same vendor trades across the counter.
        world.players.get_mut(&1).unwrap().position = Vec3::new(npc.x + 4.9, npc.y, npc.z);
        world.handle_vendor_buy(
            1,
            1_000_200,
            "copper_dagger".to_string(),
            1,
            next_test_req_id(),
        );
        assert!(error_code(&drain(&mut rx)).is_none());
        assert_eq!(world.players[&1].assets.gold(), 1_000 - 24);
    }

    #[tokio::test]
    async fn km_auctioneer_rejects_trades_and_says_his_line() {
        let bag = vec![BagSlotEntry {
            slot: 0,
            item_id: "wolf_pelt".to_string(),
            quantity: 1,
        }];
        let (mut world, mut rx, _s, _r) = km_world(
            "auction@test.invalid",
            "AuctionTest",
            0.0,
            -27.5,
            1_000,
            bag,
        )
        .await;
        let says_line = |msgs: &[ServerMessage]| {
            msgs.iter().any(|m| {
                matches!(m, ServerMessage::ChatBroadcast { from_entity_id, text, .. }
                    if *from_entity_id == 1_000_207 && text == "The Auction House opens soon.")
            })
        };
        world.handle_vendor_buy(
            1,
            1_000_207,
            "copper_dagger".to_string(),
            1,
            next_test_req_id(),
        );
        let msgs = drain(&mut rx);
        assert_eq!(
            error_code(&msgs).map(|e| e.0),
            Some(ErrorCode::InvalidTarget)
        );
        assert!(says_line(&msgs), "{msgs:?}");
        world.handle_vendor_sell(1, 1_000_207, 0, 1, next_test_req_id());
        let msgs = drain(&mut rx);
        assert_eq!(
            error_code(&msgs).map(|e| e.0),
            Some(ErrorCode::InvalidTarget)
        );
        assert!(says_line(&msgs), "{msgs:?}");
        world.handle_vendor_catalog_request(1, 1_000_207);
        let msgs = drain(&mut rx);
        assert_eq!(
            error_code(&msgs).map(|e| e.0),
            Some(ErrorCode::InvalidTarget)
        );
        assert_eq!(world.players[&1].assets.gold(), 1_000);
        assert!(world.players[&1].assets.bag()[0].is_some());
    }

    #[tokio::test]
    async fn km_limited_stock_survives_relog_and_zone_change_and_restocks_after_15_min() {
        let (mut world, mut rx, store, rec) = km_world(
            "ltd@test.invalid",
            "LimitedTest",
            -33.0,
            -15.2,
            10_000,
            vec![],
        )
        .await;
        let t0 = 1_900_000_000;
        world.vendor_clock_unix = Some(t0);
        world.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".to_string(),
            3,
            next_test_req_id(),
        );
        assert!(error_code(&drain(&mut rx)).is_none());
        world.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".to_string(),
            1,
            next_test_req_id(),
        );
        assert_eq!(
            error_code(&drain(&mut rx)),
            Some((ErrorCode::SoldOut, Some(900)))
        );
        // Unlimited goods from the same vendor still sell.
        world.handle_vendor_buy(
            1,
            1_000_200,
            "copper_dagger".to_string(),
            1,
            next_test_req_id(),
        );
        assert!(error_code(&drain(&mut rx)).is_none());

        // Logout + relog into a fresh zone instance (also covers zone change).
        world.handle_leave(1, DespawnReason::Disconnected, false);
        let mut rec2 = reload(&store, &rec).await;
        assert_eq!(rec2.gold, 10_000 - 3 * 208 - 24);
        rec2.pos_x = -33.0;
        rec2.pos_z = -15.2;
        let st: Arc<dyn CharacterStore> = store.clone();
        let mut world2 = WorldState::new(ZONE_3_ID, 1.0, st, Arc::new(FlatTerrain));
        world2.vendor_clock_unix = Some(t0 + 600);
        let (tx, mut rx2) = mpsc::channel(128);
        world2.handle_join(1, "LimitedTest".to_string(), rec2, false, tx);
        drain(&mut rx2);
        world2.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".to_string(),
            1,
            next_test_req_id(),
        );
        assert_eq!(
            error_code(&drain(&mut rx2)),
            Some((ErrorCode::SoldOut, Some(300)))
        );
        // Catalog shows the countdown.
        world2.handle_vendor_catalog_request(1, 1_000_200);
        let cat = drain(&mut rx2);
        let item = cat
            .iter()
            .find_map(|m| match m {
                ServerMessage::VendorCatalog { items, .. } => items
                    .iter()
                    .find(|i| i.item_id == "ashen_iron_greatsword")
                    .cloned(),
                _ => None,
            })
            .unwrap();
        assert_eq!(item.stock_remaining, Some(0));
        assert_eq!(item.restock_seconds, Some(300));

        // 15 minutes after the buy it refills to the full per-player count.
        world2.vendor_clock_unix = Some(t0 + 900);
        world2.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".to_string(),
            3,
            next_test_req_id(),
        );
        assert!(error_code(&drain(&mut rx2)).is_none());

        // Another player has their own count.
        let mut other = create_test_persisted_character(
            &store,
            "ltd2@test.invalid",
            "LimitedOther",
            CharacterClass::Warrior,
        )
        .await;
        other.pos_x = -33.0;
        other.pos_z = -15.2;
        other.gold = 1_000;
        let (tx, mut rx3) = mpsc::channel(128);
        world2.handle_join(2, "LimitedOther".to_string(), other, false, tx);
        drain(&mut rx3);
        world2.handle_vendor_buy(
            2,
            1_000_200,
            "ashen_iron_greatsword".to_string(),
            1,
            next_test_req_id(),
        );
        assert!(error_code(&drain(&mut rx3)).is_none());
    }

    #[tokio::test]
    async fn km_food_heals_over_time_only_out_of_combat() {
        let bag = vec![BagSlotEntry {
            slot: 0,
            item_id: "hearty_stew".to_string(),
            quantity: 2,
        }];
        let (mut world, mut rx, _s, _r) =
            km_world("food@test.invalid", "FoodTest", 0.0, 60.0, 0, bag).await;
        let max = world.players[&1].max_hp;
        world.players.get_mut(&1).unwrap().hp = 1;
        assert!(crate::items::food_hot_total("hearty_stew").is_some());
        world.handle_item_use(1, 0);
        drain(&mut rx);
        for _ in 0..(20 * 30) {
            world.step_tick();
        }
        let hp = world.players[&1].hp;
        assert!(hp > 1 && hp <= max, "hp {hp}");

        // Entering combat cancels the rest of a meal.
        world.players.get_mut(&1).unwrap().hp = 1;
        world.handle_item_use(1, 0);
        drain(&mut rx);
        assert!(world.players[&1].food_hot_remaining > 0);
        let t = world.tick;
        world.players.get_mut(&1).unwrap().last_combat_tick = t.max(1);
        world.step_tick();
        assert_eq!(world.players[&1].food_hot_remaining, 0);
    }

    fn km_slot(slot: u8, item_id: &str, quantity: u32) -> BagSlotEntry {
        BagSlotEntry {
            slot,
            item_id: item_id.to_string(),
            quantity,
        }
    }

    fn km_move(world: &mut WorldState, npc: u64) {
        let pos = world.npcs[&npc].position;
        world.players.get_mut(&1).unwrap().position = pos;
    }

    fn km_count(world: &WorldState, item: &str) -> u32 {
        world.players[&1]
            .assets
            .bag()
            .iter()
            .flatten()
            .filter(|s| s.item_id == item)
            .map(|s| s.quantity)
            .sum()
    }

    fn km_bag_slot(world: &WorldState, item: &str) -> u8 {
        world.players[&1]
            .assets
            .bag()
            .iter()
            .position(|s| s.as_ref().is_some_and(|s| s.item_id == item))
            .expect("item in bag") as u8
    }

    fn km_ok(rx: &mut mpsc::Receiver<ServerMessage>) -> Vec<ServerMessage> {
        let msgs = drain(rx);
        assert!(error_code(&msgs).is_none(), "{msgs:?}");
        assert!(
            msgs.iter()
                .any(|m| matches!(m, ServerMessage::InventorySync { .. })),
            "{msgs:?}"
        );
        msgs
    }

    #[tokio::test]
    async fn km_e2_buy_and_sell_back_fifty_times_never_gains_gold() {
        let (mut world, mut rx, store, rec) =
            km_world("e2@test.invalid", "E2Test", -33.0, -15.2, 10_000, vec![]).await;
        let mut previous = 10_000;
        for _ in 0..50 {
            world.handle_vendor_buy(
                1,
                1_000_200,
                "iron_broadsword".into(),
                1,
                next_test_req_id(),
            );
            km_ok(&mut rx);
            assert_eq!(world.players[&1].assets.gold(), previous - 30);
            let slot = km_bag_slot(&world, "iron_broadsword");
            world.handle_vendor_sell(1, 1_000_200, slot, 1, next_test_req_id());
            km_ok(&mut rx);
            let gold = world.players[&1].assets.gold();
            assert_eq!(gold, previous - 18);
            assert!(gold <= previous);
            previous = gold;
        }
        let db = reload(&store, &rec).await;
        assert_eq!(db.gold, 10_000 - 50 * 18);
        assert!(db.bag.is_empty());
    }

    #[tokio::test]
    async fn km_e3_cross_vendor_resale_never_profits() {
        let (mut world, mut rx, store, rec) =
            km_world("e3@test.invalid", "E3Test", 42.0, 8.0, 100_000, vec![]).await;
        let mara_price = crate::vendors::vendor_stock_for_npc(1, crate::vendors::VENDOR_MARA)
            .into_iter()
            .find(|e| e.item_id == "minor_healing_potion")
            .unwrap()
            .price;
        assert_eq!(
            crate::vendors::vendor_stock_for_npc(3, 1_000_203)
                .into_iter()
                .find(|e| e.item_id == "minor_healing_potion")
                .unwrap()
                .price,
            mara_price
        );
        world.handle_vendor_buy(
            1,
            1_000_203,
            "minor_healing_potion".into(),
            1,
            next_test_req_id(),
        );
        km_ok(&mut rx);
        km_move(&mut world, 1_000_205);
        world.handle_vendor_sell(1, 1_000_205, 0, 1, next_test_req_id());
        km_ok(&mut rx);
        assert!(world.players[&1].assets.gold() < 100_000);

        // Every item from every Kingsmarket vendor, resold to a different vendor.
        let mut trips = 0;
        for buyer in crate::vendors::KINGSMARKET_VENDORS {
            for entry in buyer.stock {
                for seller in crate::vendors::KINGSMARKET_VENDORS {
                    if seller.npc_entity_id == buyer.npc_entity_id {
                        continue;
                    }
                    let before = world.players[&1].assets.gold();
                    km_move(&mut world, buyer.npc_entity_id);
                    // Clear limited-stock limits between iterations via the test clock.
                    let clock = world.vendor_clock_unix.unwrap_or(1_900_000_000) + 901;
                    world.vendor_clock_unix = Some(clock);
                    world.handle_vendor_buy(
                        1,
                        buyer.npc_entity_id,
                        entry.item_id.into(),
                        1,
                        next_test_req_id(),
                    );
                    km_ok(&mut rx);
                    assert_eq!(world.players[&1].assets.gold(), before - entry.price);
                    km_move(&mut world, seller.npc_entity_id);
                    let slot = km_bag_slot(&world, entry.item_id);
                    world.handle_vendor_sell(1, seller.npc_entity_id, slot, 1, next_test_req_id());
                    km_ok(&mut rx);
                    assert!(
                        world.players[&1].assets.gold() < before,
                        "{} resold for a profit",
                        entry.item_id
                    );
                    trips += 1;
                }
            }
        }
        assert!(trips > 0);
        assert_eq!(
            reload(&store, &rec).await.gold,
            world.players[&1].assets.gold()
        );
    }

    #[tokio::test]
    async fn km_e4_wolf_pelt_pays_four_at_every_vendor_including_mara_and_bram() {
        let (mut world, mut rx, _store, _rec) = km_world(
            "e4@test.invalid",
            "E4Test",
            20.0,
            37.0,
            100,
            vec![km_slot(0, "wolf_pelt", 10)],
        )
        .await;
        for (i, npc) in (1_000_200..=1_000_206).enumerate() {
            km_move(&mut world, npc);
            world.handle_vendor_sell(1, npc, 0, 1, next_test_req_id());
            km_ok(&mut rx);
            assert_eq!(world.players[&1].assets.gold(), 100 + 4 * (i as u32 + 1));
        }

        for (zone, npc) in [
            (STARTER_ZONE_ID, crate::vendors::VENDOR_MARA),
            (ZONE_2_ID, crate::vendors::VENDOR_BRAM),
        ] {
            let sqlite = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
            let mut rec = create_test_persisted_character(
                &sqlite,
                "oldvendor@test.invalid",
                "OldVendor",
                CharacterClass::Warrior,
            )
            .await;
            let store: Arc<dyn CharacterStore> = sqlite.clone();
            let mut w = WorldState::new(zone, 1.0, store, Arc::new(FlatTerrain));
            let pos = w.npcs[&npc].position;
            rec.zone_id = zone;
            rec.pos_x = pos.x;
            rec.pos_z = pos.z;
            rec.gold = 10;
            rec.bag = vec![km_slot(0, "wolf_pelt", 1)];
            let (tx, mut rx) = mpsc::channel(128);
            w.handle_join(1, "OldVendor".into(), rec.clone(), false, tx);
            drain(&mut rx);
            w.handle_vendor_sell(1, npc, 0, 1, next_test_req_id());
            km_ok(&mut rx);
            assert_eq!(w.players[&1].assets.gold(), 14, "zone {zone}");
            assert_eq!(reload(&sqlite, &rec).await.gold, 14);
        }
    }

    #[tokio::test]
    async fn back_to_back_vendor_buys_have_no_false_economy_conflict() {
        use crate::persistence::{
            CharacterStore, EconomyCharacterWrite, EconomyCommit, EconomyCommitOutcome,
        };
        let (mut world, mut rx, store, rec) = km_world(
            "backbuy@test.invalid",
            "BackBuy",
            -33.0,
            -15.2,
            1_000,
            vec![],
        )
        .await;

        // An autosave has been snapshotted but has not yet been written.
        let auto = world.players[&1].to_character_record(ZONE_3_ID);
        let auto_seq = store.queue_background_save(auto.clone());

        for request in ["buy-first", "buy-second"] {
            world.handle_vendor_buy(
                1,
                1_000_200,
                "ashen_iron_greatsword".into(),
                1,
                request.into(),
            );
        }
        let messages = drain(&mut rx);
        assert!(
            !messages
                .iter()
                .any(|m| matches!(m, ServerMessage::Error { .. })),
            "{messages:?}"
        );
        assert_eq!(world.players[&1].assets.gold(), 1_000 - 416);
        store.save_seq(auto, auto_seq).await.unwrap();
        assert_eq!(reload(&store, &rec).await.gold, 1_000 - 416);

        // Prepare two successive economy commits before either one lands.
        let mut first = reload(&store, &rec).await;
        first.gold -= 1;
        let mut second = first.clone();
        second.gold -= 1;
        let make = |record: CharacterRecord, request: &str| {
            let seq = store.next_save_seq(record.id);
            EconomyCommit {
                actor_character_id: Some(record.id),
                request_id: Some(request.into()),
                kind: "vendor_buy".into(),
                payload: request.into(),
                result_json: "{}".into(),
                now_unix: 1_700_000_000,
                characters: vec![EconomyCharacterWrite {
                    base_seq: store.allocated_save_base(record.id, seq).unwrap(),
                    record,
                    seq,
                    vendor_stock: None,
                }],
                ledger: vec![],
            }
        };
        let first_commit = make(first, "queued-buy-1");
        let second_commit = make(second, "queued-buy-2");
        let expected = second_commit.characters[0].record.gold;
        let s2 = Arc::clone(&store);
        let waiting = std::thread::spawn(move || s2.commit_economy(&second_commit).unwrap());
        assert!(matches!(
            store.commit_economy(&first_commit).unwrap(),
            EconomyCommitOutcome::Committed { .. }
        ));
        assert!(matches!(
            waiting.join().unwrap(),
            EconomyCommitOutcome::Committed { .. }
        ));
        assert_eq!(reload(&store, &rec).await.gold, expected);
    }

    #[tokio::test]
    async fn vendor_buy_then_immediate_logout_keeps_purchase() {
        use crate::persistence::CharacterStore;
        let (mut world, mut rx, store, rec) = km_world(
            "buylogout@test.invalid",
            "BuyLogout",
            -33.0,
            -15.2,
            1_000,
            vec![],
        )
        .await;
        let auto = world.players[&1].to_character_record(ZONE_3_ID);
        let auto_seq = store.queue_background_save(auto.clone());

        world.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".into(),
            1,
            "buy-before-logout".into(),
        );
        assert!(!drain(&mut rx)
            .iter()
            .any(|m| matches!(m, ServerMessage::Error { .. })));

        let leaving = world
            .handle_leave(1, DespawnReason::Disconnected, false)
            .unwrap();
        let barriers = crate::zone::save_barrier::SaveBarriers::default();
        let dynamic: Arc<dyn CharacterStore> = store.clone();
        barriers.start(&dynamic, leaving);
        barriers.flush(&dynamic).await;
        assert!(!barriers.contains_key(&rec.id));
        store.save_seq(auto, auto_seq).await.unwrap();

        let db = reload(&store, &rec).await;
        assert_eq!(db.gold, 1_000 - 208);
        assert_eq!(
            db.bag
                .iter()
                .filter(|s| s.item_id == "ashen_iron_greatsword")
                .map(|s| s.quantity)
                .sum::<u32>(),
            1
        );
        let (tx, _rx) = mpsc::channel(128);
        world.handle_join(1, rec.name.clone(), db, false, tx);
        assert_eq!(world.players[&1].assets.gold(), 1_000 - 208);
    }

    fn losing_economy_commit(
        store: &SqliteCharacterStore,
        record: CharacterRecord,
    ) -> crate::persistence::EconomyCommit {
        use crate::persistence::CharacterStore;
        let seq = store.next_save_seq(record.id);
        crate::persistence::EconomyCommit {
            actor_character_id: Some(record.id),
            request_id: Some("losing-recovery-commit".into()),
            kind: "vendor_buy".into(),
            payload: "losing-recovery-commit".into(),
            result_json: "{}".into(),
            now_unix: 1_700_000_000,
            characters: vec![crate::persistence::EconomyCharacterWrite {
                base_seq: store.allocated_save_base(record.id, seq).unwrap(),
                record,
                seq,
                vendor_stock: None,
            }],
            ledger: vec![],
        }
    }

    #[tokio::test]
    async fn losing_economy_commit_drops_chained_autosave_and_restores_memory() {
        use crate::persistence::CharacterStore;

        let (mut world, _rx, store, rec) = km_world(
            "loserrecovery@test.invalid",
            "LoserRecovery",
            -33.0,
            -15.2,
            1_000,
            vec![],
        )
        .await;
        store.test_sql(
            "CREATE TABLE recovery_log (gold INTEGER, save_seq INTEGER, items INTEGER);
             CREATE TRIGGER recovery_log_insert AFTER UPDATE ON characters
             BEGIN
               INSERT INTO recovery_log(gold, save_seq, items)
               VALUES (NEW.gold, NEW.save_seq, 0);
             END;
             CREATE TRIGGER reject_losing_commit BEFORE UPDATE ON characters
             WHEN NEW.gold = 900
             BEGIN SELECT RAISE(ABORT, 'economy commit rejected'); END;",
        );

        let v = store.current_save_seq(rec.id).unwrap();
        let mut losing = world.players[&1].to_character_record(ZONE_3_ID);
        losing.gold = 900;
        losing.bag = vec![km_slot(0, "ashen_iron_greatsword", 1)];
        let commit = losing_economy_commit(&store, losing.clone());

        let auto = store.queue_tracked_save(losing.clone());
        assert_eq!(store.current_save_seq(rec.id).unwrap(), v + 2);
        {
            let player = world.players.get_mut(&1).unwrap();
            player.assets.set_gold(900);
            player.assets.set_bag_slot(
                0,
                Some(BagSlot {
                    item_id: "ashen_iron_greatsword".into(),
                    quantity: 1,
                }),
            );
        }

        assert!(store.commit_economy(&commit).is_err());

        // The dropped successor is already cancelled before its task runs.
        assert!(auto.replacement().is_some());
        assert_eq!(store.current_save_seq(rec.id).unwrap(), v + 1);
        assert_eq!(store.allocated_save_base(rec.id, v + 1), Some(v));
        world.restore_discarded_economy_memory();
        assert_eq!(world.players[&1].assets.gold(), 1_000);
        assert!(world.players[&1].bag_entries().is_empty());

        // Reuse the dropped autosave's sequence for a fresh autosave.
        let mut next = world.players[&1].to_character_record(ZONE_3_ID);
        world.players.get_mut(&1).unwrap().xp += 7;
        next.xp = world.players[&1].xp;
        let next_ticket = store.queue_tracked_save(next.clone());
        assert_eq!(next_ticket.seq(), auto.seq());

        let dropped = store.save_tracked(losing.clone(), auto).await.unwrap_err();
        assert!(matches!(
            dropped,
            crate::persistence::PersistenceError::DroppedSave { .. }
        ));
        store.save_tracked(next.clone(), next_ticket).await.unwrap();

        let saved = reload(&store, &rec).await;
        assert_eq!(saved.gold, 1_000);
        assert!(saved.bag.is_empty());
        assert_eq!(saved.xp, next.xp);

        let leaving = world
            .handle_leave(1, DespawnReason::Disconnected, false)
            .unwrap();
        let barriers = crate::zone::save_barrier::SaveBarriers::default();
        let dynamic: Arc<dyn CharacterStore> = store.clone();
        barriers.start(&dynamic, leaving);
        barriers.flush(&dynamic).await;
        assert!(!barriers.contains_key(&rec.id));

        let db = reload(&store, &rec).await;
        let (tx, _rx) = mpsc::channel(128);
        world.handle_join(1, rec.name.clone(), db, false, tx);
        assert_eq!(world.players[&1].assets.gold(), 1_000);
        assert!(world.players[&1].bag_entries().is_empty());
        assert_eq!(world.players[&1].xp, next.xp);
        assert_eq!(store.current_save_seq(rec.id).unwrap(), v + 3);

        let rows = store.test_recovery_rows();
        assert_eq!(
            rows.iter().map(|r| (r.0, r.1)).collect::<Vec<_>>(),
            vec![(1_000, v + 1), (1_000, v + 2), (1_000, v + 3)]
        );
        assert!(rows.iter().all(|r| r.0 != 900 && r.2 == 0));
    }

    #[tokio::test]
    async fn dropped_final_save_moves_barrier_to_restored_save() {
        use crate::persistence::CharacterStore;
        let (mut world, _rx, store, rec) = km_world(
            "loserbarrier@test.invalid",
            "LoserBarrier",
            -33.0,
            -15.2,
            1_000,
            vec![],
        )
        .await;
        let v = store.current_save_seq(rec.id).unwrap();
        let mut losing = world.players[&1].to_character_record(ZONE_3_ID);
        losing.gold = 800;
        let commit = losing_economy_commit(&store, losing.clone());

        world.players.get_mut(&1).unwrap().assets.set_gold(800);
        let leaving = world
            .handle_leave(1, DespawnReason::Disconnected, false)
            .unwrap();
        let barriers = crate::zone::save_barrier::SaveBarriers::default();
        let dynamic: Arc<dyn CharacterStore> = store.clone();
        barriers.start(&dynamic, leaving);

        store.test_sql(
            "CREATE TRIGGER fail_recovery BEFORE UPDATE ON characters
             BEGIN SELECT RAISE(ABORT, 'storage unavailable'); END;",
        );
        assert!(store.commit_economy(&commit).is_err());
        barriers.flush(&dynamic).await;
        assert!(
            barriers.contains_key(&rec.id),
            "barrier must remain while the restored save has not committed"
        );

        store.test_sql("DROP TRIGGER fail_recovery;");
        barriers.ensure_cleared(&dynamic, rec.id).await.unwrap();
        assert!(!barriers.contains_key(&rec.id));
        let db = reload(&store, &rec).await;
        assert_eq!(db.gold, 1_000);
        assert!(store.current_save_seq(rec.id).unwrap() > v);

        let (tx, _rx) = mpsc::channel(128);
        world.handle_join(1, rec.name.clone(), db, false, tx);
        assert_eq!(world.players[&1].assets.gold(), 1_000);
    }

    #[tokio::test]
    async fn autosave_overlapping_logout_persists_latest_state_in_order() {
        use crate::persistence::CharacterStore;
        let (mut world, _rx, store, rec) = km_world(
            "autologout@test.invalid",
            "AutoLogout",
            -33.0,
            -15.2,
            1_000,
            vec![],
        )
        .await;
        world.players.get_mut(&1).unwrap().assets.set_gold(222);
        let auto = world.players[&1].to_character_record(ZONE_3_ID);
        let auto_seq = store.queue_background_save(auto.clone());

        world.players.get_mut(&1).unwrap().assets.set_gold(333);
        let leaving = world
            .handle_leave(1, DespawnReason::Disconnected, false)
            .unwrap();
        let barriers = crate::zone::save_barrier::SaveBarriers::default();
        let dynamic: Arc<dyn CharacterStore> = store.clone();
        barriers.start(&dynamic, leaving);
        barriers.flush(&dynamic).await;
        assert!(!barriers.contains_key(&rec.id));

        // The delayed autosave task observes that its snapshot was applied first.
        store.save_seq(auto, auto_seq).await.unwrap();
        assert_eq!(reload(&store, &rec).await.gold, 333);
        assert_eq!(store.current_save_seq(rec.id).unwrap(), auto_seq + 1);
    }

    #[tokio::test]
    async fn km_e5_disconnect_around_a_purchase_keeps_gold_and_items_consistent() {
        use crate::persistence::CharacterStore;
        // Disconnect before processing the purchase: nothing changed.
        // Disconnect after processing it: the whole purchase is saved.
        for purchased in [false, true] {
            let (mut world, mut rx, store, rec) =
                km_world("e5@test.invalid", "E5Test", -33.0, -15.2, 1_000, vec![]).await;
            if purchased {
                world.handle_vendor_buy(
                    1,
                    1_000_200,
                    "ashen_iron_greatsword".into(),
                    1,
                    next_test_req_id(),
                );
                km_ok(&mut rx);
            }
            let mut disconnected = world
                .handle_leave(1, DespawnReason::Disconnected, false)
                .unwrap();
            // A disconnect save must agree with the committed database state.
            let seq = store.next_save_seq(disconnected.id);
            store.save_seq(disconnected.clone(), seq).await.unwrap();
            let db = reload(&store, &rec).await;
            let swords: u32 = db
                .bag
                .iter()
                .filter(|s| s.item_id == "ashen_iron_greatsword")
                .map(|s| s.quantity)
                .sum();
            let stock = store
                .load_vendor_stock(rec.id, 1_000_200, "ashen_iron_greatsword")
                .unwrap();
            if purchased {
                assert_eq!((db.gold, swords), (1_000 - 208, 1));
                assert_eq!(stock.unwrap().remaining, 2);
            } else {
                assert_eq!((db.gold, swords), (1_000, 0));
                assert!(stock.is_none());
            }
            disconnected = db;
            let (tx, mut rx2) = mpsc::channel(128);
            world.handle_join(1, "E5Test".into(), disconnected, false, tx);
            drain(&mut rx2);
            assert_eq!(
                world.players[&1].assets.gold(),
                if purchased { 1_000 - 208 } else { 1_000 }
            );
            assert_eq!(
                km_count(&world, "ashen_iron_greatsword"),
                u32::from(purchased)
            );
        }
    }

    #[tokio::test]
    async fn km_e6_failed_sqlite_commit_logs_error_and_changes_nothing() {
        use crate::persistence::CharacterStore;
        use std::sync::Mutex;

        #[derive(Clone, Default)]
        struct LogBuf(Arc<Mutex<Vec<u8>>>);
        impl std::io::Write for LogBuf {
            fn write(&mut self, data: &[u8]) -> std::io::Result<usize> {
                self.0.lock().unwrap().extend_from_slice(data);
                Ok(data.len())
            }
            fn flush(&mut self) -> std::io::Result<()> {
                Ok(())
            }
        }
        impl<'a> tracing_subscriber::fmt::MakeWriter<'a> for LogBuf {
            type Writer = LogBuf;
            fn make_writer(&'a self) -> Self::Writer {
                self.clone()
            }
        }

        let (mut world, mut rx, store, rec) = km_world(
            "e6@test.invalid",
            "E6Test",
            -33.0,
            -15.2,
            1_000,
            vec![km_slot(0, "wolf_pelt", 2)],
        )
        .await;
        world.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".into(),
            1,
            next_test_req_id(),
        );
        km_ok(&mut rx);

        let gold = world.players[&1].assets.gold();
        let bag = world.players[&1].assets.bag().clone();
        let db = reload(&store, &rec).await;
        let stock = store
            .load_vendor_stock(rec.id, 1_000_200, "ashen_iron_greatsword")
            .unwrap();
        assert!(stock.is_some());

        // A deferred foreign-key violation fails the COMMIT itself, after the
        // transaction's writes have run.
        store.test_sql(
            "CREATE TABLE km_parent (id INTEGER PRIMARY KEY);
             CREATE TABLE km_child (
                 pid INTEGER REFERENCES km_parent(id) DEFERRABLE INITIALLY DEFERRED
             );
             CREATE TRIGGER km_fail_commit AFTER UPDATE ON characters
             BEGIN
                 INSERT INTO km_child (pid) VALUES (999);
             END;",
        );

        let logs = LogBuf::default();
        let subscriber = tracing_subscriber::fmt()
            .with_ansi(false)
            .with_max_level(tracing::Level::TRACE)
            .with_writer(logs.clone())
            .finish();
        tracing::subscriber::with_default(subscriber, || {
            world.handle_vendor_buy(
                1,
                1_000_200,
                "ashen_iron_greatsword".into(),
                1,
                next_test_req_id(),
            );
            world.handle_vendor_buy(1, 1_000_200, "copper_dagger".into(), 1, next_test_req_id());
            world.handle_vendor_sell(1, 1_000_200, 0, 1, next_test_req_id());
        });
        store.test_sql("ALTER TABLE vendor_limited_stock RENAME TO km_hidden_stock;");
        tracing::subscriber::with_default(
            tracing_subscriber::fmt()
                .with_ansi(false)
                .with_writer(logs.clone())
                .finish(),
            || {
                world.handle_vendor_buy(
                    1,
                    1_000_200,
                    "ashen_iron_greatsword".into(),
                    1,
                    next_test_req_id(),
                );
                world.handle_vendor_catalog_request(1, 1_000_200);
            },
        );
        store.test_sql("ALTER TABLE km_hidden_stock RENAME TO vendor_limited_stock;");
        let msgs = drain(&mut rx);
        let errors: Vec<_> = msgs
            .iter()
            .filter_map(|m| match m {
                ServerMessage::Error { code, .. } => Some(*code),
                _ => None,
            })
            .collect();
        assert_eq!(
            errors,
            vec![
                ErrorCode::PersistenceFailed,
                ErrorCode::PersistenceFailed,
                ErrorCode::PersistenceFailed,
                ErrorCode::BadMessage,
            ],
            "{msgs:?}"
        );
        assert!(!msgs
            .iter()
            .any(|m| matches!(m, ServerMessage::InventorySync { .. })));
        assert_eq!(world.players[&1].assets.gold(), gold);
        assert_eq!(*world.players[&1].assets.bag(), bag);
        let after = reload(&store, &rec).await;
        assert_eq!(after.gold, db.gold);
        assert_eq!(after.bag, db.bag);
        assert_eq!(
            store
                .load_vendor_stock(rec.id, 1_000_200, "ashen_iron_greatsword")
                .unwrap(),
            stock
        );

        let text = String::from_utf8(logs.0.lock().unwrap().clone()).unwrap();
        let failures: Vec<_> = text
            .lines()
            .filter(|l| l.contains("vendor trade commit failed"))
            .collect();
        assert_eq!(failures.len(), 3, "{text}");
        for (line, item) in
            failures
                .iter()
                .zip(["ashen_iron_greatsword", "copper_dagger", "wolf_pelt"])
        {
            assert!(line.contains("ERROR"), "{line}");
            assert!(line.contains(&format!("character_id={}", rec.id)), "{line}");
            assert!(line.contains("vendor_npc_id=1000200"), "{line}");
            assert!(line.contains(&format!("item_id=\"{item}\"")), "{line}");
            assert!(line.contains("error="), "{line}");
            assert!(line.to_lowercase().contains("foreign key"), "{line}");
        }

        let read_failures: Vec<_> = text
            .lines()
            .filter(|l| l.contains("failed to load vendor stock"))
            .collect();
        assert_eq!(read_failures.len(), 2, "{text}");
        for line in read_failures {
            assert!(line.contains("ERROR"), "{line}");
            assert!(line.contains(&format!("character_id={}", rec.id)), "{line}");
            assert!(line.contains("vendor_npc_id=1000200"), "{line}");
            assert!(line.contains("item_id=\"ashen_iron_greatsword\""), "{line}");
            assert!(line.contains("error="), "{line}");
        }

        // Once the database works again, the same trade succeeds.
        store.test_sql("DROP TRIGGER km_fail_commit;");
        world.handle_vendor_sell(1, 1_000_200, 0, 1, next_test_req_id());
        km_ok(&mut rx);
        assert_eq!(world.players[&1].assets.gold(), gold + 4);
    }

    #[tokio::test]
    async fn km_e7_twenty_alternating_trades_match_sqlite_after_each() {
        let (mut world, mut rx, store, rec) =
            km_world("e7@test.invalid", "E7Test", 20.0, 37.0, 1_000, vec![]).await;
        for i in 0..20 {
            if i % 2 == 0 {
                world.handle_vendor_buy(
                    1,
                    1_000_205,
                    "loaf_of_bread".into(),
                    2,
                    next_test_req_id(),
                );
            } else {
                world.handle_vendor_sell(1, 1_000_205, 0, 1, next_test_req_id());
            }
            let msgs = km_ok(&mut rx);
            let (sync_gold, sync_bag) = msgs
                .iter()
                .find_map(|m| match m {
                    ServerMessage::InventorySync { gold, bag, .. } => Some((*gold, bag.clone())),
                    _ => None,
                })
                .unwrap();
            let db = reload(&store, &rec).await;
            assert_eq!(db.gold, sync_gold, "trade {i}");
            assert_eq!(db.bag, sync_bag, "trade {i}");
            assert_eq!(world.players[&1].assets.gold(), sync_gold);
        }
    }

    fn error_request_id(msgs: &[ServerMessage]) -> Option<Option<String>> {
        msgs.iter().find_map(|m| match m {
            ServerMessage::Error { request_id, .. } => Some(request_id.clone()),
            _ => None,
        })
    }

    #[tokio::test]
    async fn vendor_errors_echo_request_id() {
        let (mut world, mut rx, store, _rec) =
            km_world("echo@test.invalid", "EchoTest", -33.0, -15.2, 5_000, vec![]).await;
        world.vendor_clock_unix = Some(1_900_000_000);

        world.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".into(),
            3,
            "sold-setup".into(),
        );
        km_ok(&mut rx);
        world.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".into(),
            1,
            "sold-echo".into(),
        );
        let msgs = drain(&mut rx);
        assert_eq!(error_code(&msgs).map(|e| e.0), Some(ErrorCode::SoldOut));
        assert_eq!(error_request_id(&msgs), Some(Some("sold-echo".into())));

        world.handle_vendor_buy(1, 1_000_200, "copper_dagger".into(), 0, "bad-qty".into());
        let msgs = drain(&mut rx);
        assert_eq!(error_code(&msgs).map(|e| e.0), Some(ErrorCode::BadMessage));
        assert_eq!(error_request_id(&msgs), Some(Some("bad-qty".into())));

        world.players.get_mut(&1).unwrap().assets.set_gold(0);
        world.handle_vendor_buy(1, 1_000_200, "copper_dagger".into(), 1, "poor-echo".into());
        let msgs = drain(&mut rx);
        assert_eq!(
            error_code(&msgs).map(|e| e.0),
            Some(ErrorCode::InsufficientGold)
        );
        assert_eq!(error_request_id(&msgs), Some(Some("poor-echo".into())));

        world.handle_vendor_sell(1, 1_000_200, 15, 1, "empty-echo".into());
        let msgs = drain(&mut rx);
        assert_eq!(error_code(&msgs).map(|e| e.0), Some(ErrorCode::EmptySlot));
        assert_eq!(error_request_id(&msgs), Some(Some("empty-echo".into())));

        // A non-vendor error does not echo a request id.
        world.send_error_to(1, ErrorCode::LootNotFound, "no loot");
        let msgs = drain(&mut rx);
        assert_eq!(error_request_id(&msgs), Some(None));

        store.test_sql(
            "CREATE TRIGGER km_echo_fail BEFORE UPDATE ON characters
             BEGIN SELECT RAISE(ABORT, 'injected'); END;",
        );
        world.players.get_mut(&1).unwrap().assets.set_gold(5_000);
        world.handle_vendor_buy(
            1,
            1_000_200,
            "copper_dagger".into(),
            1,
            "persist-echo".into(),
        );
        let msgs = drain(&mut rx);
        assert_eq!(
            error_code(&msgs).map(|e| e.0),
            Some(ErrorCode::PersistenceFailed)
        );
        assert_eq!(error_request_id(&msgs), Some(Some("persist-echo".into())));
        store.test_sql("DROP TRIGGER km_echo_fail;");
    }

    #[tokio::test]
    async fn km_e9_e10_limited_stock_is_per_player_and_returns_after_fifteen_minutes() {
        let (mut world, mut rx, store, _rec) =
            km_world("e9a@test.invalid", "E9PlayerA", -33.0, -15.2, 5_000, vec![]).await;
        let t0 = 1_900_000_000;
        world.vendor_clock_unix = Some(t0);
        world.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".into(),
            3,
            next_test_req_id(),
        );
        km_ok(&mut rx);
        world.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".into(),
            1,
            next_test_req_id(),
        );
        let (code, secs) = error_code(&drain(&mut rx)).unwrap();
        assert_eq!(code, ErrorCode::SoldOut);
        assert!(secs.unwrap() > 0 && secs.unwrap() <= 900);

        let mut b = create_test_persisted_character(
            &store,
            "e9b@test.invalid",
            "E9PlayerB",
            CharacterClass::Warrior,
        )
        .await;
        b.zone_id = ZONE_3_ID;
        b.pos_x = -33.0;
        b.pos_z = -15.2;
        b.gold = 5_000;
        let (tx, mut rx_b) = mpsc::channel(128);
        world.handle_join(2, "E9PlayerB".into(), b, false, tx);
        drain(&mut rx_b);
        world.handle_vendor_buy(
            2,
            1_000_200,
            "ashen_iron_greatsword".into(),
            3,
            next_test_req_id(),
        );
        km_ok(&mut rx_b);

        world.vendor_clock_unix = Some(t0 + 899);
        world.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".into(),
            1,
            next_test_req_id(),
        );
        assert_eq!(
            error_code(&drain(&mut rx)),
            Some((ErrorCode::SoldOut, Some(1)))
        );
        world.vendor_clock_unix = Some(t0 + 900);
        world.handle_vendor_catalog_request(1, 1_000_200);
        let remaining = drain(&mut rx)
            .into_iter()
            .find_map(|m| match m {
                ServerMessage::VendorCatalog { items, .. } => items
                    .into_iter()
                    .find(|i| i.item_id == "ashen_iron_greatsword")
                    .and_then(|i| i.stock_remaining),
                _ => None,
            })
            .unwrap();
        assert_eq!(remaining, 3);
        world.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".into(),
            3,
            next_test_req_id(),
        );
        km_ok(&mut rx);
        assert_eq!(km_count(&world, "ashen_iron_greatsword"), 6);
    }

    #[tokio::test]
    async fn km_e11_unlimited_items_never_sell_out() {
        let (mut world, mut rx, store, rec) =
            km_world("e11@test.invalid", "E11Test", 20.0, 37.0, 5_000, vec![]).await;
        for i in 0..30u8 {
            world.handle_vendor_buy(1, 1_000_205, "loaf_of_bread".into(), 20, next_test_req_id());
            km_ok(&mut rx);
            assert_eq!(km_count(&world, "loaf_of_bread"), 20, "purchase {i}");
            world.handle_vendor_sell(1, 1_000_205, 0, 20, next_test_req_id());
            km_ok(&mut rx);
        }
        // Fill the bag with repeated full stacks, never sold out.
        for _ in 0..16 {
            world.handle_vendor_buy(1, 1_000_205, "loaf_of_bread".into(), 20, next_test_req_id());
            km_ok(&mut rx);
        }
        world.handle_vendor_buy(1, 1_000_205, "loaf_of_bread".into(), 20, next_test_req_id());
        assert_eq!(
            error_code(&drain(&mut rx)).map(|e| e.0),
            Some(ErrorCode::InventoryFull)
        );
        assert_eq!(reload(&store, &rec).await.bag.len(), 16);
    }

    #[tokio::test]
    async fn km_e12_buy_and_sell_quantities_zero_and_201_are_bad_message() {
        let (mut world, mut rx, store, rec) = km_world(
            "e12@test.invalid",
            "E12Test",
            20.0,
            37.0,
            5_000,
            vec![km_slot(0, "loaf_of_bread", 3)],
        )
        .await;
        let bag = world.players[&1].assets.bag().clone();
        let db = reload(&store, &rec).await;
        for q in [0u32, 201] {
            world.handle_vendor_buy(1, 1_000_205, "loaf_of_bread".into(), q, next_test_req_id());
            let msgs = drain(&mut rx);
            assert_eq!(
                error_code(&msgs).map(|e| e.0),
                Some(ErrorCode::BadMessage),
                "buy {q}"
            );
            world.handle_vendor_sell(1, 1_000_205, 0, q, next_test_req_id());
            let msgs = drain(&mut rx);
            assert_eq!(
                error_code(&msgs).map(|e| e.0),
                Some(ErrorCode::BadMessage),
                "sell {q}"
            );
        }
        assert_eq!(world.players[&1].assets.gold(), 5_000);
        assert_eq!(*world.players[&1].assets.bag(), bag);
        let after = reload(&store, &rec).await;
        assert_eq!(after.gold, db.gold);
        assert_eq!(after.bag, db.bag);

        // 200 is accepted for a buy and (spread over the purchased stacks) a sell.
        world.handle_vendor_buy(
            1,
            1_000_205,
            "loaf_of_bread".into(),
            200,
            next_test_req_id(),
        );
        km_ok(&mut rx);
        assert_eq!(km_count(&world, "loaf_of_bread"), 203);

        // 200 in one slot can be sold; normal stacks are smaller, so set one up.
        let player = world.players.get_mut(&1).unwrap();
        let mut slot = player.assets.bag()[0].clone().unwrap();
        slot.quantity = 200;
        player.assets.set_bag_slot(0, Some(slot));
        world.handle_vendor_sell(1, 1_000_205, 0, 200, next_test_req_id());
        km_ok(&mut rx);
        assert!(world.players[&1].assets.bag()[0].is_none());
    }

    fn km_bread_bag_with_room(room: u32) -> Vec<BagSlotEntry> {
        // 14 full filler slots, one partial bread stack, and one empty slot.
        assert!((20..=40).contains(&room));
        let mut bag: Vec<BagSlotEntry> = (0..14).map(|s| km_slot(s, "wolf_pelt", 20)).collect();
        bag.push(km_slot(14, "loaf_of_bread", 40 - room));
        bag
    }

    #[tokio::test]
    async fn km_e12b_buy_25_spreads_across_30_free_units_and_31_fails() {
        let (mut world, mut rx, store, rec) = km_world(
            "e12b@test.invalid",
            "E12bTest",
            20.0,
            37.0,
            5_000,
            km_bread_bag_with_room(30),
        )
        .await;
        let bag = world.players[&1].assets.bag().clone();
        let db = reload(&store, &rec).await;
        world.handle_vendor_buy(1, 1_000_205, "loaf_of_bread".into(), 31, next_test_req_id());
        assert_eq!(
            error_code(&drain(&mut rx)).map(|e| e.0),
            Some(ErrorCode::InventoryFull)
        );
        assert_eq!(world.players[&1].assets.gold(), 5_000);
        assert_eq!(*world.players[&1].assets.bag(), bag);
        let after = reload(&store, &rec).await;
        assert_eq!(after.gold, db.gold);
        assert_eq!(after.bag, db.bag);

        world.handle_vendor_buy(1, 1_000_205, "loaf_of_bread".into(), 25, next_test_req_id());
        km_ok(&mut rx);
        let p = &world.players[&1];
        assert_eq!(p.assets.bag()[14].as_ref().unwrap().quantity, 20);
        assert_eq!(p.assets.bag()[15].as_ref().unwrap().quantity, 15);
        assert_eq!(p.assets.gold(), 5_000 - 100);
        assert_eq!(reload(&store, &rec).await.bag.len(), 16);
    }

    #[tokio::test]
    async fn km_e12c_selling_more_than_the_slot_holds_is_bad_message() {
        let (mut world, mut rx, store, rec) = km_world(
            "e12c@test.invalid",
            "E12cTest",
            20.0,
            37.0,
            100,
            vec![
                km_slot(0, "loaf_of_bread", 2),
                km_slot(1, "loaf_of_bread", 20),
            ],
        )
        .await;
        let bag = world.players[&1].assets.bag().clone();
        world.handle_vendor_sell(1, 1_000_205, 0, 3, next_test_req_id());
        assert_eq!(
            error_code(&drain(&mut rx)).map(|e| e.0),
            Some(ErrorCode::BadMessage)
        );
        assert_eq!(world.players[&1].assets.gold(), 100);
        assert_eq!(*world.players[&1].assets.bag(), bag);
        assert_eq!(reload(&store, &rec).await.gold, 100);
    }

    #[tokio::test]
    async fn km_e13_client_supplied_price_is_ignored() {
        let (mut world, mut rx, store, rec) =
            km_world("e13@test.invalid", "E13Test", -33.0, -15.2, 100, vec![]).await;
        let payload = br#"{"type":"VendorBuy","npc_entity_id":1000200,"item_id":"iron_broadsword","quantity":1, "request_id": "req-ignore-price","price":0,"buy_price":0}"#;
        match crate::protocol::decode_client_payload(payload).expect("unknown fields are ignored") {
            crate::protocol::ClientMessage::VendorBuy {
                npc_entity_id,
                item_id,
                quantity,
                request_id,
            } => world.handle_vendor_buy(1, npc_entity_id, item_id, quantity, request_id),
            other => panic!("expected VendorBuy, got {other:?}"),
        }
        km_ok(&mut rx);
        assert_eq!(world.players[&1].assets.gold(), 70);
        assert_eq!(reload(&store, &rec).await.gold, 70);
    }

    #[tokio::test]
    async fn km_e14_gold_cap_rejects_overflow_and_allows_exactly_max_gold() {
        let (mut world, mut rx, store, rec) = km_world(
            "e14@test.invalid",
            "E14Test",
            20.0,
            37.0,
            MAX_GOLD - 1,
            vec![km_slot(0, "wolf_pelt", 1), km_slot(1, "empty_vial", 1)],
        )
        .await;
        assert!(crate::vendors::buyback_value("wolf_pelt") >= 2);
        assert_eq!(crate::vendors::buyback_value("empty_vial"), 1);
        let bag = world.players[&1].assets.bag().clone();

        world.handle_vendor_sell(1, 1_000_205, 0, 1, next_test_req_id());
        let msgs = drain(&mut rx);
        assert_eq!(error_code(&msgs).map(|e| e.0), Some(ErrorCode::GoldCap));
        assert!(!msgs
            .iter()
            .any(|m| matches!(m, ServerMessage::InventorySync { .. })));
        assert_eq!(world.players[&1].assets.gold(), MAX_GOLD - 1);
        assert_eq!(*world.players[&1].assets.bag(), bag);
        assert_eq!(reload(&store, &rec).await.gold, MAX_GOLD - 1);

        world.handle_vendor_sell(1, 1_000_205, 1, 1, next_test_req_id());
        km_ok(&mut rx);
        assert_eq!(world.players[&1].assets.gold(), MAX_GOLD);
        let db = reload(&store, &rec).await;
        assert_eq!(db.gold, MAX_GOLD);
        assert_eq!(db.bag, vec![km_slot(0, "wolf_pelt", 1)]);
    }

    #[tokio::test]
    async fn km_e15_sale_result_above_max_gold_or_overflowing_u32_is_gold_cap() {
        for gold in [MAX_GOLD - 3, MAX_GOLD, u32::MAX - 1, u32::MAX] {
            let db_gold = gold.min(MAX_GOLD);
            let (mut world, mut rx, store, rec) = km_world(
                "e15@test.invalid",
                "E15Test",
                20.0,
                37.0,
                db_gold,
                vec![km_slot(0, "wolf_pelt", 1)],
            )
            .await;
            world.players.get_mut(&1).unwrap().assets.set_gold(gold);
            world.handle_vendor_sell(1, 1_000_205, 0, 1, next_test_req_id());
            assert_eq!(
                error_code(&drain(&mut rx)).map(|e| e.0),
                Some(ErrorCode::GoldCap),
                "gold {gold}"
            );
            assert_eq!(world.players[&1].assets.gold(), gold);
            assert_eq!(km_count(&world, "wolf_pelt"), 1);
            assert_eq!(reload(&store, &rec).await.gold, db_gold);
        }
        assert_eq!(crate::vendors::checked_total(u32::MAX, 200), None);
    }

    #[tokio::test]
    async fn km_e16_limited_stock_survives_portal_travel_to_zone_1_and_back() {
        use crate::persistence::CharacterStore;
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut rec = create_test_persisted_character(
            &store,
            "e16@test.invalid",
            "E16Test",
            CharacterClass::Warrior,
        )
        .await;
        rec.zone_id = ZONE_3_ID;
        rec.pos_x = -33.0;
        rec.pos_z = -15.2;
        rec.gold = 5_000;
        let seq = store.next_save_seq(rec.id);
        store.save_seq(rec.clone(), seq).await.unwrap();

        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 18.5,
            },
            store.clone(),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let t0 = 1_900_000_000;
        mgr.zones.get_mut(&ZONE_3_ID).unwrap().vendor_clock_unix = Some(t0);
        let (tx, mut rx) = mpsc::channel(256);
        mgr.handle_join(1, "E16Test".into(), rec.clone(), false, tx)
            .await;
        drain(&mut rx);

        let z3 = mgr.zones.get_mut(&ZONE_3_ID).unwrap();
        z3.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".into(),
            3,
            next_test_req_id(),
        );
        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.apply_economy_results();
        km_ok(&mut rx);
        let row = store
            .load_vendor_stock(rec.id, 1_000_200, "ashen_iron_greatsword")
            .unwrap()
            .unwrap();
        assert_eq!((row.remaining, row.restock_at), (0, t0 + 900));

        for (portal_id, dest) in [
            (PORTAL_Z3_TO_Z1, STARTER_ZONE_ID),
            (PORTAL_Z1_TO_Z3, ZONE_3_ID),
            (PORTAL_Z3_TO_Z2, ZONE_2_ID),
            (PORTAL_Z2_TO_Z3, ZONE_3_ID),
        ] {
            let from = mgr.entity_zones[&1];
            let portal = lookup_portal(from, portal_id).unwrap();
            let w = mgr.zones.get_mut(&from).unwrap();
            let y = w.terrain.height_at(portal.portal_x, portal.portal_z);
            w.players.get_mut(&1).unwrap().position =
                Vec3::new(portal.portal_x, y, portal.portal_z);
            mgr.portal_cooldown_until_tick.remove(&1);
            mgr.handle_portal_use(1, portal_id.to_string()).await;
            assert_eq!(mgr.entity_zones[&1], dest, "portal {portal_id}");
            drain(&mut rx);
            assert_eq!(
                store
                    .load_vendor_stock(rec.id, 1_000_200, "ashen_iron_greatsword")
                    .unwrap()
                    .unwrap(),
                row
            );
        }

        let z3 = mgr.zones.get_mut(&ZONE_3_ID).unwrap();
        km_move(z3, 1_000_200);
        z3.vendor_clock_unix = Some(t0 + 300);
        z3.handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".into(),
            1,
            next_test_req_id(),
        );
        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.apply_economy_results();
        assert_eq!(
            error_code(&drain(&mut rx)),
            Some((ErrorCode::SoldOut, Some(600)))
        );
        assert_eq!(
            mgr.zones[&ZONE_3_ID]
                .limited_stock_state(rec.id, 1_000_200, "ashen_iron_greatsword", 3, t0 + 900)
                .unwrap(),
            (3, 0)
        );
    }

    #[tokio::test]
    async fn km_e17_limited_fixture_with_200_stock_fails_whole_buy_when_bag_is_too_small() {
        use crate::persistence::CharacterStore;
        let mut bag: Vec<BagSlotEntry> = (0..8).map(|s| km_slot(s, "wolf_pelt", 20)).collect();
        bag.push(km_slot(8, "loaf_of_bread", 10));
        let (mut world, mut rx, store, rec) = km_world(
            "e17limited@test.invalid",
            "E17Limited",
            20.0,
            37.0,
            5_000,
            bag,
        )
        .await;
        world.vendor_clock_unix = Some(1_900_000_000);
        crate::vendors::set_test_limited_stock(Some(("loaf_of_bread", 201)));
        world.handle_vendor_buy(1, 1_000_205, "loaf_of_bread".into(), 1, next_test_req_id());
        km_ok(&mut rx);
        store.test_sql(&format!(
            "UPDATE vendor_limited_stock SET remaining = 200 WHERE character_id = {};",
            rec.id
        ));
        let before_row = store
            .load_vendor_stock(rec.id, 1_000_205, "loaf_of_bread")
            .unwrap()
            .unwrap();
        assert_eq!(before_row.remaining, 200);
        let gold = world.players[&1].assets.gold();
        let bag = world.players[&1].assets.bag().clone();
        let db = reload(&store, &rec).await;

        world.handle_vendor_buy(
            1,
            1_000_205,
            "loaf_of_bread".into(),
            200,
            next_test_req_id(),
        );
        crate::vendors::set_test_limited_stock(None);
        let msgs = drain(&mut rx);
        assert_eq!(
            error_code(&msgs).map(|e| e.0),
            Some(ErrorCode::InventoryFull)
        );
        assert_eq!(world.players[&1].assets.gold(), gold);
        assert_eq!(*world.players[&1].assets.bag(), bag);
        let after = reload(&store, &rec).await;
        assert_eq!(after.gold, db.gold);
        assert_eq!(after.bag, db.bag);
        assert_eq!(
            store
                .load_vendor_stock(rec.id, 1_000_205, "loaf_of_bread")
                .unwrap()
                .unwrap(),
            before_row
        );
    }

    pub(super) async fn create_test_persisted_character(
        store: &Arc<SqliteCharacterStore>,
        email: &str,
        name: &str,
        class_id: CharacterClass,
    ) -> CharacterRecord {
        use crate::persistence::{AccountStore, CharacterStore};
        let acc = store
            .register_account(
                email.to_string(),
                email.to_ascii_lowercase(),
                "test_hash".to_string(),
            )
            .await
            .expect("register account");
        let summary = store
            .create_character(
                acc.id,
                name.to_string(),
                class_id,
                CharacterAppearance::default(),
            )
            .await
            .expect("create character");
        store
            .load_owned_character(acc.id, summary.character_id)
            .await
            .expect("load char")
            .expect("char exists")
    }

    #[tokio::test]
    async fn m18_cross_zone_whispers_offline_and_self_guard() {
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Realtime,
            Arc::clone(&store) as Arc<dyn CharacterStore>,
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let r1 = create_test_persisted_character(
            &store,
            "w1@test.dev",
            "WhisperA",
            CharacterClass::Warrior,
        )
        .await;
        let mut r2 = create_test_persisted_character(
            &store,
            "w2@test.dev",
            "WhisperB",
            CharacterClass::Mage,
        )
        .await;
        r2.zone_id = ZONE_2_ID;

        let (tx1, mut rx1) = mpsc::channel(256);
        let (tx2, mut rx2) = mpsc::channel(256);
        mgr.handle_join(1, "WhisperA".into(), r1, true, tx1).await;
        mgr.handle_join(2, "WhisperB".into(), r2, true, tx2).await;
        while rx1.try_recv().is_ok() {}
        while rx2.try_recv().is_ok() {}

        // Cross-zone whisper Zone 1 -> Zone 2
        mgr.handle_command(ZoneCommand::WhisperSend {
            entity_id: 1,
            target_name: "whisperb".into(),
            message: "Meet at Ashenwood?".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::WhisperReceived {
                from_name,
                to_name,
                message,
                outgoing: true
            } if from_name == "WhisperA" && to_name == "WhisperB" && message == "Meet at Ashenwood?"
        ));
        assert!(matches!(
            rx2.try_recv().unwrap(),
            ServerMessage::WhisperReceived {
                from_name,
                to_name,
                message,
                outgoing: false
            } if from_name == "WhisperA" && to_name == "WhisperB" && message == "Meet at Ashenwood?"
        ));

        // Self-whisper rejected
        mgr.handle_command(ZoneCommand::WhisperSend {
            entity_id: 1,
            target_name: "WhisperA".into(),
            message: "talking to myself".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::CannotTargetSelf,
                ..
            }
        ));

        // Offline target returns PlayerNotFound
        mgr.handle_command(ZoneCommand::WhisperSend {
            entity_id: 1,
            target_name: "NobodyOnline".into(),
            message: "hello?".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::PlayerNotFound,
                ..
            }
        ));
    }

    #[tokio::test]
    async fn m18_persistent_friends_live_presence_zone_sync_and_reconnect() {
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Realtime,
            Arc::clone(&store) as Arc<dyn CharacterStore>,
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let r1 = create_test_persisted_character(
            &store,
            "f1@test.dev",
            "FriendA",
            CharacterClass::Warrior,
        )
        .await;
        let r2 = create_test_persisted_character(
            &store,
            "f2@test.dev",
            "FriendB",
            CharacterClass::Cleric,
        )
        .await;

        let (tx1, mut rx1) = mpsc::channel(256);
        let (tx2, mut rx2) = mpsc::channel(256);
        mgr.handle_join(1, "FriendA".into(), r1.clone(), true, tx1)
            .await;
        mgr.handle_join(2, "FriendB".into(), r2.clone(), true, tx2)
            .await;
        while rx1.try_recv().is_ok() {}
        while rx2.try_recv().is_ok() {}

        // Self-friend & unknown-friend errors
        mgr.handle_command(ZoneCommand::FriendAdd {
            entity_id: 1,
            target_name: "FriendA".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::CannotTargetSelf,
                ..
            }
        ));
        mgr.handle_command(ZoneCommand::FriendAdd {
            entity_id: 1,
            target_name: "GhostPlayer".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::PlayerNotFound,
                ..
            }
        ));

        // Add FriendB -> FriendListSync with online=true, zone_id=1
        mgr.handle_command(ZoneCommand::FriendAdd {
            entity_id: 1,
            target_name: "friendb".into(),
        })
        .await;
        match rx1.try_recv().unwrap() {
            ServerMessage::FriendListSync { friends } => {
                assert_eq!(friends.len(), 1);
                assert_eq!(friends[0].name, "FriendB");
                assert!(friends[0].online);
                assert_eq!(friends[0].zone_id, STARTER_ZONE_ID);
            }
            other => panic!("expected FriendListSync, got {other:?}"),
        }

        // Duplicate add rejected
        mgr.handle_command(ZoneCommand::FriendAdd {
            entity_id: 1,
            target_name: "FriendB".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::AlreadyFriends,
                ..
            }
        ));

        // FriendB transfers to Zone 2 -> FriendA receives live FriendListSync with zone_id=2
        mgr.zones
            .get_mut(&STARTER_ZONE_ID)
            .unwrap()
            .players
            .get_mut(&2)
            .unwrap()
            .position = Vec3::new(58.0, 0.0, -52.0);
        let portal_id = PORTAL_Z1_TO_Z2.to_string();
        mgr.handle_command(ZoneCommand::PortalUse {
            entity_id: 2,
            portal_id,
        })
        .await;
        let mut saw_z2 = false;
        while let Ok(msg) = rx1.try_recv() {
            if let ServerMessage::FriendListSync { friends } = msg {
                if friends.len() == 1 && friends[0].online && friends[0].zone_id == ZONE_2_ID {
                    saw_z2 = true;
                }
            }
        }
        assert!(
            saw_z2,
            "expected live FriendListSync when friend moved to Zone 2"
        );

        // FriendB disconnects -> FriendA receives live FriendListSync with online=false
        mgr.handle_command(ZoneCommand::Leave {
            entity_id: 2,
            reason: DespawnReason::Disconnected,
            reply: None,
        })
        .await;
        let mut saw_offline = false;
        while let Ok(msg) = rx1.try_recv() {
            if let ServerMessage::FriendListSync { friends } = msg {
                if friends.len() == 1 && !friends[0].online {
                    saw_offline = true;
                }
            }
        }
        assert!(
            saw_offline,
            "expected live FriendListSync when friend logged off"
        );

        // FriendA disconnects and reconnects -> persisted friend list pushed on join
        mgr.handle_command(ZoneCommand::Leave {
            entity_id: 1,
            reason: DespawnReason::Disconnected,
            reply: None,
        })
        .await;
        let (tx1b, mut rx1b) = mpsc::channel(256);
        mgr.handle_join(10, "FriendA".into(), r1, true, tx1b).await;
        let mut saw_persisted = false;
        while let Ok(msg) = rx1b.try_recv() {
            if let ServerMessage::FriendListSync { friends } = msg {
                if friends.len() == 1 && friends[0].name == "FriendB" && !friends[0].online {
                    saw_persisted = true;
                }
            }
        }
        assert!(
            saw_persisted,
            "expected persisted FriendListSync on reconnect"
        );

        // Remove friend -> empty list, second remove returns NotFriends
        mgr.handle_command(ZoneCommand::FriendRemove {
            entity_id: 10,
            target_name: "FriendB".into(),
        })
        .await;
        assert!(matches!(
            rx1b.try_recv().unwrap(),
            ServerMessage::FriendListSync { friends } if friends.is_empty()
        ));
        mgr.handle_command(ZoneCommand::FriendRemove {
            entity_id: 10,
            target_name: "FriendB".into(),
        })
        .await;
        assert!(matches!(
            rx1b.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::NotFriends,
                ..
            }
        ));
    }

    #[tokio::test]
    async fn m18_persistent_guilds_charter_ranks_motd_kick_chat_snapshots_leave_disband() {
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Realtime,
            Arc::clone(&store) as Arc<dyn CharacterStore>,
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let mut r1 = create_test_persisted_character(
            &store,
            "g1@test.dev",
            "GuildLead",
            CharacterClass::Warrior,
        )
        .await;
        let mut r2 = create_test_persisted_character(
            &store,
            "g2@test.dev",
            "GuildOff",
            CharacterClass::Mage,
        )
        .await;
        let r3 = create_test_persisted_character(
            &store,
            "g3@test.dev",
            "GuildMem",
            CharacterClass::Cleric,
        )
        .await;
        r1.gold = 5; // below 10g charter cost
        r2.zone_id = ZONE_2_ID;

        let (tx1, mut rx1) = mpsc::channel(256);
        let (tx2, mut rx2) = mpsc::channel(256);
        let (tx3, mut rx3) = mpsc::channel(256);
        mgr.handle_join(1, "GuildLead".into(), r1.clone(), true, tx1)
            .await;
        mgr.handle_join(2, "GuildOff".into(), r2.clone(), true, tx2)
            .await;
        mgr.handle_join(3, "GuildMem".into(), r3.clone(), true, tx3)
            .await;
        while rx1.try_recv().is_ok() {}
        while rx2.try_recv().is_ok() {}
        while rx3.try_recv().is_ok() {}

        // Insufficient gold guard
        mgr.handle_command(ZoneCommand::GuildCreate {
            entity_id: 1,
            name: "Dawn Guard".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::InsufficientGold,
                ..
            }
        ));

        // Fund 15g and create guild -> deducts 10g, broadcasts GuildSync
        mgr.zones
            .get_mut(&STARTER_ZONE_ID)
            .unwrap()
            .players
            .get_mut(&1)
            .unwrap()
            .assets
            .set_gold(15);
        mgr.handle_command(ZoneCommand::GuildCreate {
            entity_id: 1,
            name: "Dawn Guard".into(),
        })
        .await;
        assert_eq!(mgr.zones[&STARTER_ZONE_ID].players[&1].assets.gold(), 5);
        let mut guild_id = 0i64;
        while let Ok(msg) = rx1.try_recv() {
            if let ServerMessage::GuildSync { guild: Some(info) } = msg {
                assert_eq!(info.name, "Dawn Guard");
                assert_eq!(info.members.len(), 1);
                assert_eq!(info.members[0].rank, GuildRank::Leader);
                guild_id = info.id;
            }
        }
        assert!(guild_id > 0);

        // Snapshot carries guild_name for player in guild
        mgr.step_tick();
        let mut saw_guild_tag = false;
        while let Ok(msg) = rx3.try_recv() {
            if let ServerMessage::WorldSnapshot { entities, .. } = msg {
                if entities
                    .iter()
                    .any(|e| e.entity_id == 1 && e.guild_name.as_deref() == Some("Dawn Guard"))
                {
                    saw_guild_tag = true;
                }
            }
        }
        assert!(
            saw_guild_tag,
            "expected EntitySnapshot.guild_name to be populated"
        );
        while rx1.try_recv().is_ok() {}
        while rx2.try_recv().is_ok() {}

        // Invite GuildOff (decline first, then re-invite & accept)
        mgr.handle_command(ZoneCommand::GuildInvite {
            entity_id: 1,
            target_name: "GuildOff".into(),
        })
        .await;
        assert!(matches!(
            rx2.try_recv().unwrap(),
            ServerMessage::GuildInviteReceived { guild_id: gid, .. } if gid == guild_id
        ));
        mgr.handle_command(ZoneCommand::GuildInviteResponse {
            entity_id: 2,
            guild_id,
            accept: false,
        })
        .await;
        mgr.handle_command(ZoneCommand::GuildInvite {
            entity_id: 1,
            target_name: "GuildOff".into(),
        })
        .await;
        let _ = rx2.try_recv().unwrap();
        mgr.handle_command(ZoneCommand::GuildInviteResponse {
            entity_id: 2,
            guild_id,
            accept: true,
        })
        .await;
        while rx1.try_recv().is_ok() {}
        while rx2.try_recv().is_ok() {}

        // Invite & accept GuildMem
        mgr.handle_command(ZoneCommand::GuildInvite {
            entity_id: 1,
            target_name: "GuildMem".into(),
        })
        .await;
        let _ = rx3.try_recv().unwrap();
        mgr.handle_command(ZoneCommand::GuildInviteResponse {
            entity_id: 3,
            guild_id,
            accept: true,
        })
        .await;
        while rx1.try_recv().is_ok() {}
        while rx2.try_recv().is_ok() {}
        while rx3.try_recv().is_ok() {}

        // Promote GuildOff to Officer; Member cannot set MOTD, Officer can
        mgr.handle_command(ZoneCommand::GuildPromote {
            entity_id: 1,
            target_name: "GuildOff".into(),
            rank: GuildRank::Officer,
        })
        .await;
        while rx1.try_recv().is_ok() {}
        while rx2.try_recv().is_ok() {}
        while rx3.try_recv().is_ok() {}

        mgr.handle_command(ZoneCommand::GuildSetMotd {
            entity_id: 3,
            motd: "sneaky".into(),
        })
        .await;
        assert!(matches!(
            rx3.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::InsufficientGuildRank,
                ..
            }
        ));

        mgr.handle_command(ZoneCommand::GuildSetMotd {
            entity_id: 2,
            motd: "Raid at 8pm CT!".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::GuildSync { guild: Some(g) } if g.motd == "Raid at 8pm CT!"
        ));
        while rx2.try_recv().is_ok() {}
        while rx3.try_recv().is_ok() {}

        // Cross-zone /g chat reaches Zone 1 & Zone 2 members
        mgr.handle_command(ZoneCommand::Chat {
            entity_id: 2,
            channel: "guild".into(),
            text: "Hello from Zone 2!".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::ChatBroadcast { channel, text, .. } if channel == "guild" && text == "Hello from Zone 2!"
        ));
        assert!(matches!(
            rx2.try_recv().unwrap(),
            ServerMessage::ChatBroadcast { channel, .. } if channel == "guild"
        ));
        assert!(matches!(
            rx3.try_recv().unwrap(),
            ServerMessage::ChatBroadcast { channel, .. } if channel == "guild"
        ));

        // Officer cannot kick Leader, but can kick Member
        mgr.handle_command(ZoneCommand::GuildKick {
            entity_id: 2,
            target_name: "GuildLead".into(),
        })
        .await;
        assert!(matches!(
            rx2.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::InsufficientGuildRank,
                ..
            }
        ));
        mgr.handle_command(ZoneCommand::GuildKick {
            entity_id: 2,
            target_name: "GuildMem".into(),
        })
        .await;
        assert!(matches!(
            rx3.try_recv().unwrap(),
            ServerMessage::GuildSync { guild: None }
        ));
        while rx1.try_recv().is_ok() {}
        while rx2.try_recv().is_ok() {}

        // Leader leaves -> leadership transfers to GuildOff; persistence across reconnect
        mgr.handle_command(ZoneCommand::GuildLeave { entity_id: 1 })
            .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::GuildSync { guild: None }
        ));
        match rx2.try_recv().unwrap() {
            ServerMessage::GuildSync { guild: Some(g) } => {
                assert_eq!(g.members.len(), 1);
                assert_eq!(g.members[0].name, "GuildOff");
                assert_eq!(g.members[0].rank, GuildRank::Leader);
            }
            other => panic!("expected leader transfer GuildSync, got {other:?}"),
        }

        // Reconnect GuildOff -> still leader of Dawn Guard
        mgr.handle_command(ZoneCommand::Leave {
            entity_id: 2,
            reason: DespawnReason::Disconnected,
            reply: None,
        })
        .await;
        let (tx2b, mut rx2b) = mpsc::channel(256);
        mgr.handle_join(20, "GuildOff".into(), r2, true, tx2b).await;
        let mut saw_persisted_guild = false;
        while let Ok(msg) = rx2b.try_recv() {
            if let ServerMessage::GuildSync { guild: Some(g) } = msg {
                if g.name == "Dawn Guard"
                    && g.members.len() == 1
                    && g.members[0].rank == GuildRank::Leader
                {
                    saw_persisted_guild = true;
                }
            }
        }
        assert!(
            saw_persisted_guild,
            "expected persisted GuildSync on reconnect"
        );

        // Disband clears guild
        mgr.handle_command(ZoneCommand::GuildDisband { entity_id: 20 })
            .await;
        assert!(matches!(
            rx2b.try_recv().unwrap(),
            ServerMessage::GuildSync { guild: None }
        ));
        assert!(store.load_guild_by_id(guild_id).await.unwrap().is_none());
    }

    #[tokio::test]
    async fn m18_crafting_stations_recipes_reagents_and_negative_guards() {
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Realtime,
            Arc::clone(&store) as Arc<dyn CharacterStore>,
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let mut r1 = create_test_persisted_character(
            &store,
            "c1@test.dev",
            "CrafterA",
            CharacterClass::Warrior,
        )
        .await;
        r1.bag.push(BagSlotEntry {
            slot: 0,
            item_id: "silverleaf_herb".into(),
            quantity: 2,
        });
        r1.bag.push(BagSlotEntry {
            slot: 1,
            item_id: "iron_ore".into(),
            quantity: 3,
        });

        let (tx1, mut rx1) = mpsc::channel(256);
        mgr.handle_join(1, "CrafterA".into(), r1, true, tx1).await;
        // Join pushes CraftRecipesSync with 8 recipes
        let mut saw_recipes_on_join = false;
        while let Ok(msg) = rx1.try_recv() {
            if let ServerMessage::CraftRecipesSync { recipes, .. } = msg {
                assert_eq!(recipes.len(), 8);
                saw_recipes_on_join = true;
            }
        }
        assert!(saw_recipes_on_join, "expected CraftRecipesSync on join");

        // Verify all 4 hub crafting stations exist across Zone 1 & Zone 2
        assert_eq!(
            mgr.zones[&STARTER_ZONE_ID].world_objects[&3_000_008].station_kind,
            Some("alchemy")
        );
        assert_eq!(
            mgr.zones[&STARTER_ZONE_ID].world_objects[&3_000_009].station_kind,
            Some("blacksmithing")
        );
        assert_eq!(
            mgr.zones[&ZONE_2_ID].world_objects[&3_000_108].station_kind,
            Some("alchemy")
        );
        assert_eq!(
            mgr.zones[&ZONE_2_ID].world_objects[&3_000_109].station_kind,
            Some("blacksmithing")
        );

        // OutOfRange guard when far from Sanctuary Alchemy Table
        let alchemy_pos = mgr.zones[&STARTER_ZONE_ID].world_objects[&3_000_008].position;
        mgr.zones
            .get_mut(&STARTER_ZONE_ID)
            .unwrap()
            .players
            .get_mut(&1)
            .unwrap()
            .position = Vec3::new(alchemy_pos.x + 25.0, alchemy_pos.y, alchemy_pos.z);
        mgr.handle_command(ZoneCommand::CraftRequest {
            entity_id: 1,
            station_object_id: 3_000_008,
            recipe_id: "craft_minor_healing_potion".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::CraftResult { success: false, .. }
        ));
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::OutOfRange,
                ..
            }
        ));

        // Move within range of Alchemy Table
        mgr.zones
            .get_mut(&STARTER_ZONE_ID)
            .unwrap()
            .players
            .get_mut(&1)
            .unwrap()
            .position = Vec3::new(alchemy_pos.x + 1.0, alchemy_pos.y, alchemy_pos.z);

        // Interact with CraftingStation sends CraftRecipesSync
        mgr.handle_command(ZoneCommand::WorldObjectInteract {
            entity_id: 1,
            object_id: 3_000_008,
        })
        .await;
        assert!(
            matches!(rx1.try_recv().unwrap(), ServerMessage::CraftRecipesSync { recipes, .. } if recipes.len() == 8)
        );

        // Invalid recipe guard
        mgr.handle_command(ZoneCommand::CraftRequest {
            entity_id: 1,
            station_object_id: 3_000_008,
            recipe_id: "nonexistent_recipe".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::CraftResult { success: false, .. }
        ));
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::RecipeNotFound,
                ..
            }
        ));

        // Wrong station guard (blacksmithing recipe at alchemy table)
        mgr.handle_command(ZoneCommand::CraftRequest {
            entity_id: 1,
            station_object_id: 3_000_008,
            recipe_id: "craft_forged_iron_blade".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::CraftResult { success: false, .. }
        ));
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::WrongStation,
                ..
            }
        ));

        // Valid craft consumes 2x silverleaf_herb and grants 2x minor_healing_potion + InventorySync
        mgr.handle_command(ZoneCommand::CraftRequest {
            entity_id: 1,
            station_object_id: 3_000_008,
            recipe_id: "craft_minor_healing_potion".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::CraftResult {
                success: true,
                output_item_id,
                output_quantity: 2,
                error: None,
                ..
            } if output_item_id == "minor_healing_potion"
        ));
        match rx1.try_recv().unwrap() {
            ServerMessage::InventorySync { bag, .. } => {
                assert!(!bag.iter().any(|s| s.item_id == "silverleaf_herb"));
                assert!(bag
                    .iter()
                    .any(|s| s.item_id == "minor_healing_potion" && s.quantity == 2));
            }
            other => panic!("expected InventorySync, got {other:?}"),
        }

        // MissingReagents guard now that silverleaf_herb is gone
        mgr.handle_command(ZoneCommand::CraftRequest {
            entity_id: 1,
            station_object_id: 3_000_008,
            recipe_id: "craft_minor_healing_potion".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::CraftResult { success: false, .. }
        ));
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::MissingReagents,
                ..
            }
        ));

        // InventoryFull guard: fill all remaining bag slots with non-stacking weapons, keep 3x iron_ore in slot 1 (partial consume leaves slot 1 empty only if all consumed; fill slot 1 with 4 iron_ore so slot 1 remains occupied!)
        let forge_pos = mgr.zones[&STARTER_ZONE_ID].world_objects[&3_000_009].position;
        {
            let p = mgr
                .zones
                .get_mut(&STARTER_ZONE_ID)
                .unwrap()
                .players
                .get_mut(&1)
                .unwrap();
            p.position = Vec3::new(forge_pos.x + 1.0, forge_pos.y, forge_pos.z);
            p.assets.set_bag(std::array::from_fn(|_| {
                Some(BagSlot {
                    item_id: "worn_shortsword".into(),
                    quantity: 1,
                })
            }));
            // Slot 0 holds 4 iron_ore -> crafting blade consumes 3, leaving 1 in slot 0 so 0 free slots remain!
            p.assets.set_bag_slot(
                0,
                Some(BagSlot {
                    item_id: "iron_ore".into(),
                    quantity: 4,
                }),
            );
        }
        mgr.handle_command(ZoneCommand::CraftRequest {
            entity_id: 1,
            station_object_id: 3_000_009,
            recipe_id: "craft_forged_iron_blade".into(),
        })
        .await;
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::CraftResult { success: false, .. }
        ));
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                zone_epoch: None,
                code: ErrorCode::InventoryFull,
                ..
            }
        ));
        // Verify atomic rollback: still has 4 iron_ore!
        assert_eq!(
            mgr.zones[&STARTER_ZONE_ID].players[&1].assets.bag()[0]
                .as_ref()
                .unwrap()
                .quantity,
            4
        );
    }

    mod transfer_order {
        use super::*;
        use std::collections::BTreeSet;

        const TRAVELER: u64 = 1;

        fn watcher(zone_id: u32) -> u64 {
            u64::from(zone_id) + 1
        }

        fn name(id: u64) -> String {
            if id == TRAVELER {
                "Traveler".into()
            } else {
                format!("Player{id}")
            }
        }

        #[derive(Default)]
        struct ZoneContents {
            entities: BTreeSet<u64>,
            loot: BTreeSet<u64>,
            objects: BTreeSet<u64>,
        }

        /// References carried by a zone-scoped server message.
        ///
        /// Zone-scoped variants checked here:
        /// - ADR-0023 §8.4: Spawn, Despawn, WorldSnapshot, CombatEvent,
        ///   LootSpawn, LootDespawn, WorldObjectSync, WorldObjectUpdate,
        ///   VendorCatalog and NpcVoice.
        /// - §8.4 Mixed class checked here: EquipmentUpdate for another entity
        ///   (checked by entity; the traveler's own gear is account-level), and
        ///   ChatBroadcast on say/yell/zone/npc channels, as well as any unknown
        ///   chat channel (checked by sender entity).
        ///
        /// Protocol v12 (ADR-0023 §8.4, #217):
        /// - Zone-scoped variants always carry `zone_epoch: u64`.
        /// - Mixed variants:
        ///   - `EquipmentUpdate` for another entity MUST carry `Some(epoch)`
        ///     (missing epoch panics / fails the check); traveler's own entity
        ///     carries `None` (account-level).
        ///   - `ChatBroadcast` on `say`/`yell`/`zone`/`npc` (or unknown) MUST
        ///     carry `Some(epoch)`; `party`/`guild`/`system` carry `None`
        ///     (account-level, N27).
        ///   - `CraftRecipesSync` and `Error` are zone-scoped when `zone_epoch`
        ///     is `Some(_)`, and account-level when `None` (N29).
        /// - Account-level variants (including `EconomyResult`) carry no epoch.
        fn zone_scoped_refs(msg: &ServerMessage) -> Option<ZoneContents> {
            let mut refs = ZoneContents::default();
            match msg {
                ServerMessage::EquipmentUpdate {
                    zone_epoch,
                    entity_id,
                    ..
                } => {
                    if *entity_id == TRAVELER {
                        assert!(
                            zone_epoch.is_none(),
                            "traveler's own EquipmentUpdate must carry no zone_epoch"
                        );
                        return None;
                    }
                    assert!(
                        zone_epoch.is_some(),
                        "other-entity EquipmentUpdate missing required zone_epoch (N19)"
                    );
                    refs.entities.insert(*entity_id);
                }
                ServerMessage::Spawn { entity_id, .. }
                | ServerMessage::Despawn { entity_id, .. } => {
                    refs.entities.insert(*entity_id);
                }
                ServerMessage::WorldSnapshot { entities, .. } => {
                    for e in entities {
                        refs.entities.insert(e.entity_id);
                        refs.entities.extend(e.target_id);
                    }
                }
                ServerMessage::CombatEvent {
                    source_id,
                    target_id,
                    ..
                } => {
                    refs.entities.insert(*source_id);
                    refs.entities.insert(*target_id);
                }
                ServerMessage::LootSpawn {
                    loot_id,
                    owner_entity_id,
                    ..
                } => {
                    refs.loot.insert(*loot_id);
                    refs.entities.insert(*owner_entity_id);
                }
                ServerMessage::LootDespawn { loot_id, .. } => {
                    refs.loot.insert(*loot_id);
                }
                ServerMessage::WorldObjectSync { objects, .. } => {
                    for o in objects {
                        refs.objects.insert(o.object_id);
                        refs.entities.extend(o.occupied_by);
                    }
                }
                ServerMessage::WorldObjectUpdate { object, .. } => {
                    refs.objects.insert(object.object_id);
                    refs.entities.extend(object.occupied_by);
                }
                ServerMessage::VendorCatalog { npc_entity_id, .. }
                | ServerMessage::NpcVoice { npc_entity_id, .. } => {
                    refs.entities.insert(*npc_entity_id);
                }
                ServerMessage::ChatBroadcast {
                    zone_epoch,
                    channel,
                    from_entity_id,
                    ..
                } => {
                    if !crate::protocol::is_zone_scoped_chat_channel(channel) {
                        assert!(
                            zone_epoch.is_none(),
                            "account-level chat channel '{channel}' must carry no zone_epoch"
                        );
                        return None;
                    }
                    assert!(
                        zone_epoch.is_some(),
                        "zone-scoped chat channel '{channel}' missing required zone_epoch (N19)"
                    );
                    refs.entities.insert(*from_entity_id);
                }
                ServerMessage::CraftRecipesSync { zone_epoch, .. }
                | ServerMessage::Error { zone_epoch, .. } => {
                    (*zone_epoch)?;
                }
                ServerMessage::HelloAck { .. }
                | ServerMessage::HelloReject { .. }
                | ServerMessage::AuthOk { .. }
                | ServerMessage::AuthReject { .. }
                | ServerMessage::AuthLoggedOut
                | ServerMessage::CharacterListOk { .. }
                | ServerMessage::CharacterCreated { .. }
                | ServerMessage::CharacterDeleted { .. }
                | ServerMessage::CharacterActionReject { .. }
                | ServerMessage::LoginOk { .. }
                | ServerMessage::ReturnedToCharacterSelect { .. }
                | ServerMessage::ProgressionUpdate { .. }
                | ServerMessage::AbilityCooldown { .. }
                | ServerMessage::InventorySync { .. }
                | ServerMessage::QuestSync { .. }
                | ServerMessage::ZoneTransfer { .. }
                | ServerMessage::WorldTimeSync { .. }
                | ServerMessage::PartyInviteReceived { .. }
                | ServerMessage::PartySync { .. }
                | ServerMessage::WhisperReceived { .. }
                | ServerMessage::FriendListSync { .. }
                | ServerMessage::GuildInviteReceived { .. }
                | ServerMessage::GuildSync { .. }
                | ServerMessage::CraftResult { .. }
                | ServerMessage::EconomyResult { .. }
                | ServerMessage::TradeInvited { .. }
                | ServerMessage::TradeState { .. }
                | ServerMessage::TradeClosed { .. }
                | ServerMessage::MailPage { .. }
                | ServerMessage::MailDetail { .. }
                | ServerMessage::MailNotice { .. }
                | ServerMessage::MailBlockList { .. }
                | ServerMessage::Pong { .. } => return None,
            }
            Some(refs)
        }

        fn assert_post_transfer_order(
            portal_id: &str,
            to: u32,
            after: &[ServerMessage],
            old: &ZoneContents,
            new: &ZoneContents,
        ) {
            for msg in after {
                if let ServerMessage::WorldObjectSync { zone_id, .. } = msg {
                    assert_eq!(*zone_id, to, "{portal_id}: stale WorldObjectSync");
                }
                let Some(refs) = zone_scoped_refs(msg) else {
                    continue;
                };
                for (kind, ids, old_ids, new_ids) in [
                    ("entity", &refs.entities, &old.entities, &new.entities),
                    ("loot", &refs.loot, &old.loot, &new.loot),
                    ("world object", &refs.objects, &old.objects, &new.objects),
                ] {
                    for id in ids {
                        assert!(
                            !(old_ids.contains(id) && !new_ids.contains(id)),
                            "{portal_id}: old-zone {kind} {id} after ZoneTransfer: {msg:?}"
                        );
                        assert!(
                            new_ids.contains(id),
                            "{portal_id}: {kind} {id} not in destination zone: {msg:?}"
                        );
                    }
                }
            }
        }

        fn contains(msg: &[ServerMessage], pred: impl Fn(&ServerMessage) -> bool) -> bool {
            msg.iter().any(pred)
        }

        fn is_chat(msg: &ServerMessage, wanted: &str) -> bool {
            matches!(msg, ServerMessage::ChatBroadcast { channel, text, .. }
                if channel == "zone" && text == wanted)
        }

        fn add_loot(world: &mut WorldState, loot_id: u64, owner: u64, expires_in: u64) {
            let position = world.players[&owner].position;
            world.loot_drops.insert(
                loot_id,
                WorldLoot {
                    loot_id,
                    owner_entity_id: owner,
                    position,
                    gold: 5,
                    items: Vec::new(),
                    exclusive_until_tick: 0,
                    expires_at_tick: world.tick + expires_in,
                },
            );
        }

        struct Fixture {
            sqlite: Arc<SqliteCharacterStore>,
            mgr: ZoneManager,
            rx: BTreeMap<u64, mpsc::Receiver<ServerMessage>>,
            seen: BTreeMap<u32, ZoneContents>,
            seq: u32,
            next_visitor: u64,
            next_loot: u64,
        }

        impl Fixture {
            async fn new(portal_id: &str) -> Self {
                let sqlite = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
                let mut mgr = ZoneManager::new(
                    1.0,
                    WorldClockConfig::Synthetic {
                        day_length_secs: 1200.0,
                        start_time_hours: 18.5,
                    },
                    sqlite.clone(),
                    Arc::new(HeightmapTerrain::from_zone_1_spec()),
                    Arc::new(HeightmapTerrain::from_zone_2_spec()),
                );
                // Keep hostile NPCs from interrupting the crossing.
                for world in mgr.zones.values_mut() {
                    for npc in world.npcs.values_mut() {
                        npc.passive = true;
                    }
                }
                let mut f = Self {
                    sqlite,
                    mgr,
                    rx: BTreeMap::new(),
                    seen: BTreeMap::new(),
                    seq: 0,
                    next_visitor: 10,
                    next_loot: LOOT_ID_BASE + 100,
                };
                let portal = lookup_portal(STARTER_ZONE_ID, portal_id).unwrap();
                f.join(TRAVELER, STARTER_ZONE_ID, portal.portal_x, portal.portal_z)
                    .await;
                let back = PORTALS
                    .iter()
                    .find(|p| {
                        p.from_zone_id == portal.to_zone_id && p.to_zone_id == STARTER_ZONE_ID
                    })
                    .unwrap();
                f.join(
                    watcher(STARTER_ZONE_ID),
                    STARTER_ZONE_ID,
                    portal.portal_x + 1.0,
                    portal.portal_z,
                )
                .await;
                f.join(
                    watcher(portal.to_zone_id),
                    portal.to_zone_id,
                    back.portal_x + 1.0,
                    back.portal_z,
                )
                .await;

                // Form a party so cross-zone party chat can be checked as well.
                let w = watcher(STARTER_ZONE_ID);
                f.mgr
                    .handle_command(ZoneCommand::PartyInvite {
                        entity_id: TRAVELER,
                        target_name: name(w),
                    })
                    .await;
                let invite_id = drain(f.rx.get_mut(&w).unwrap())
                    .iter()
                    .find_map(|m| match m {
                        ServerMessage::PartyInviteReceived { invite_id, .. } => Some(*invite_id),
                        _ => None,
                    })
                    .expect("party invite");
                f.mgr
                    .handle_command(ZoneCommand::PartyInviteResponse {
                        entity_id: w,
                        invite_id,
                        accept: true,
                    })
                    .await;

                f.record();
                for (&id, rx) in f.rx.iter_mut() {
                    if id != TRAVELER {
                        drain(rx);
                    }
                }
                f
            }

            async fn join(&mut self, id: u64, zone_id: u32, x: f32, z: f32) {
                let (tx, rx) = mpsc::channel(2048);
                let mut rec = create_test_persisted_character(
                    &self.sqlite,
                    &format!("transfer-{id}@test.invalid"),
                    &name(id),
                    CharacterClass::Mage,
                )
                .await;
                rec.zone_id = zone_id;
                rec.pos_x = x;
                rec.pos_z = z;
                rec.equipment.weapon = Some("apprentice_ash_staff".into());
                self.mgr.handle_join(id, name(id), rec, false, tx).await;
                assert_eq!(self.mgr.entity_zones[&id], zone_id);
                self.rx.insert(id, rx);
            }

            async fn leave(&mut self, id: u64) {
                self.mgr
                    .handle_command(ZoneCommand::Leave {
                        entity_id: id,
                        reason: DespawnReason::Disconnected,
                        reply: None,
                    })
                    .await;
                self.rx.remove(&id);
            }

            async fn chat(&mut self, id: u64, channel: &str, text: &str) {
                self.mgr
                    .handle_command(ZoneCommand::Chat {
                        entity_id: id,
                        channel: channel.into(),
                        text: text.into(),
                    })
                    .await;
            }

            /// Remember every entity, loot drop and object that existed in each zone.
            fn record(&mut self) {
                for (&zone_id, world) in &self.mgr.zones {
                    let seen = self.seen.entry(zone_id).or_default();
                    seen.entities.extend(world.players.keys());
                    seen.entities.extend(world.npcs.keys());
                    seen.loot.extend(world.loot_drops.keys());
                    seen.objects.extend(world.world_objects.keys());
                }
            }

            fn place_traveler(&mut self, zone_id: u32, x: f32, z: f32) {
                let world = self.mgr.zones.get_mut(&zone_id).unwrap();
                let y = world.terrain.height_at(x, z);
                world.players.get_mut(&TRAVELER).unwrap().position = Vec3::new(x, y, z);
            }

            /// Put a friendly patrolling NPC next to (x, z).
            fn start_patrol(&mut self, zone_id: u32, x: f32, z: f32) -> u64 {
                let world = self.mgr.zones.get_mut(&zone_id).unwrap();
                let id = *world
                    .npcs
                    .iter()
                    .find(|(_, n)| n.is_friendly())
                    .map(|(id, _)| id)
                    .expect("zone has a friendly NPC");
                let start = Vec3::new(x, world.terrain.height_at(x, z), z + 1.0);
                let far = Vec3::new(x + 6.0, world.terrain.height_at(x + 6.0, z), z + 1.0);
                let npc = world.npcs.get_mut(&id).unwrap();
                npc.home_position = start;
                npc.position = start;
                npc.patrol_waypoints = vec![far, start];
                npc.patrol_index = 0;
                npc.patrol_pause_until_tick = 0;
                npc.patrol_pause_ticks = 0;
                id
            }

            fn loot_id(&mut self) -> u64 {
                // Use distinct ids: each zone allocates loot ids independently.
                self.next_loot += 1;
                self.next_loot
            }

            async fn activity(&mut self, phase: &str, zones: &[u32], ticks: u64) {
                for &zone_id in zones {
                    let w = watcher(zone_id);
                    self.chat(w, "zone", &format!("{phase} chat in zone {zone_id}"))
                        .await;

                    let id = self.next_visitor;
                    self.next_visitor += 1;
                    let p = self.mgr.zones[&zone_id].players[&w].position;
                    self.join(id, zone_id, p.x, p.z).await;
                    self.record();
                    self.chat(id, "zone", &format!("{phase} visitor in zone {zone_id}"))
                        .await;

                    let loot = self.loot_id();
                    let world = self.mgr.zones.get_mut(&zone_id).unwrap();
                    let player = world.players.get_mut(&w).unwrap();
                    let mut equipment = player.assets.equipment().clone();
                    equipment.weapon = Some("apprentice_ash_staff".into());
                    player.assets.set_equipment(equipment);
                    world.handle_item_unequip(w, "weapon".into());
                    add_loot(world, loot, w, 2);
                    let msg = world.loot_drops[&loot].to_spawn_message(0);
                    world.broadcast(&msg);
                    self.record();
                    self.leave(id).await;
                }

                for t in 0..ticks {
                    // Walk forward briefly, then walk back.
                    if t < 4 {
                        self.seq += 1;
                        for &zone_id in zones {
                            self.mgr
                                .handle_command(ZoneCommand::MoveInput {
                                    entity_id: watcher(zone_id),
                                    input: MoveInputData {
                                        seq: self.seq,
                                        forward: if t < 2 { 1 } else { -1 },
                                        strafe: 0,
                                        turn: 0,
                                        yaw: 0.0,
                                        run: false,
                                    },
                                })
                                .await;
                        }
                    }
                    self.mgr.step_tick();
                    self.record();
                }
            }

            fn assert_single_location(&self, zone_id: u32) {
                assert_eq!(self.mgr.entity_zones[&TRAVELER], zone_id);
                let copies: Vec<u32> = self
                    .mgr
                    .zones
                    .iter()
                    .filter(|(_, w)| w.players.contains_key(&TRAVELER))
                    .map(|(&id, _)| id)
                    .collect();
                assert_eq!(
                    copies,
                    vec![zone_id],
                    "traveler must exist in exactly one zone"
                );
            }

            fn assert_watcher(&mut self, zone_id: u32, visible_before: bool) {
                let w = watcher(zone_id);
                let msgs = drain(self.rx.get_mut(&w).unwrap());
                let spawns: Vec<_> = msgs
                    .iter()
                    .filter(|m| {
                        matches!(
                            m,
                            ServerMessage::Spawn {
                                entity_id: TRAVELER,
                                ..
                            }
                        )
                    })
                    .collect();
                let despawns: Vec<_> = msgs
                    .iter()
                    .filter_map(|m| match m {
                        ServerMessage::Despawn {
                            entity_id: TRAVELER,
                            reason,
                            ..
                        } => Some(*reason),
                        _ => None,
                    })
                    .collect();
                if visible_before {
                    assert!(
                        spawns.is_empty(),
                        "zone {zone_id} watcher saw traveler respawn"
                    );
                    assert_eq!(despawns, vec![DespawnReason::ZoneTransfer]);
                } else {
                    assert_eq!(spawns.len(), 1, "zone {zone_id} watcher must see one Spawn");
                    assert!(
                        despawns.is_empty(),
                        "zone {zone_id} watcher lost the traveler"
                    );
                }

                let mut visible = visible_before;
                for m in &msgs {
                    match m {
                        ServerMessage::Spawn {
                            entity_id: TRAVELER,
                            ..
                        } => {
                            assert!(
                                !visible,
                                "zone {zone_id} watcher saw two copies of traveler"
                            );
                            visible = true;
                        }
                        ServerMessage::Despawn {
                            entity_id: TRAVELER,
                            ..
                        } => {
                            assert!(visible, "zone {zone_id} watcher got a duplicate Despawn");
                            visible = false;
                        }
                        ServerMessage::WorldSnapshot { entities, .. } => {
                            let count = entities.iter().filter(|e| e.entity_id == TRAVELER).count();
                            assert_eq!(
                                count,
                                usize::from(visible),
                                "zone {zone_id} snapshot disagrees with traveler visibility"
                            );
                        }
                        _ => {}
                    }
                }
                assert_eq!(visible, !visible_before);
            }

            /// Runs one crossing and checks the whole ordered stream.
            async fn cross(&mut self, portal_id: &str) {
                let from = self.mgr.entity_zones[&TRAVELER];
                let portal = *lookup_portal(from, portal_id).unwrap();
                let to = portal.to_zone_id;
                self.place_traveler(from, portal.portal_x, portal.portal_z);
                self.seen.clear();
                let old_patrol = self.start_patrol(from, portal.portal_x, portal.portal_z);
                let new_patrol = self.start_patrol(to, portal.arrival_x, portal.arrival_z);
                // Put both watchers near the traveler's portal or arrival point.
                for (zone_id, x, z) in [
                    (from, portal.portal_x, portal.portal_z),
                    (to, portal.arrival_x, portal.arrival_z),
                ] {
                    let world = self.mgr.zones.get_mut(&zone_id).unwrap();
                    let y = world.terrain.height_at(x + 1.0, z);
                    world.players.get_mut(&watcher(zone_id)).unwrap().position =
                        Vec3::new(x + 1.0, y, z);
                }

                let old_patrol_start = self.mgr.zones[&from].npcs[&old_patrol].position;
                let w = watcher(from);

                // Loot that expires after the crossing.
                let lingering = self.loot_id();
                let dest_loot = self.loot_id();
                {
                    let world = self.mgr.zones.get_mut(&from).unwrap();
                    add_loot(world, lingering, w, 12);
                    let msg = world.loot_drops[&lingering].to_spawn_message(0);
                    world.broadcast(&msg);
                }
                {
                    let world = self.mgr.zones.get_mut(&to).unwrap();
                    add_loot(world, dest_loot, watcher(to), 20);
                }
                self.record();

                self.activity(&format!("{portal_id} before"), &[from], 6)
                    .await;
                assert_ne!(
                    self.mgr.zones[&from].npcs[&old_patrol].position, old_patrol_start,
                    "NPC should patrol before the crossing"
                );

                self.mgr
                    .handle_command(ZoneCommand::PortalUse {
                        entity_id: TRAVELER,
                        portal_id: portal_id.into(),
                    })
                    .await;
                let epoch = self.mgr.zones[&to]
                    .players
                    .get(&TRAVELER)
                    .map(|p| p.zone_epoch)
                    .unwrap_or(0);
                self.mgr
                    .handle_command(ZoneCommand::ZoneTransferReady {
                        entity_id: TRAVELER,
                        transfer_epoch: epoch,
                    })
                    .await;
                self.assert_single_location(to);

                // Party chat is cross-zone and must still arrive.
                self.chat(
                    watcher(STARTER_ZONE_ID),
                    "party",
                    &format!("{portal_id} party"),
                )
                .await;

                // Talking to Lyra without a valid question produces a private
                // system hint, which is account-level.
                self.mgr
                    .zones
                    .get_mut(&to)
                    .unwrap()
                    .handle_talk(TRAVELER, "");

                let new_patrol_start = self.mgr.zones[&to].npcs[&new_patrol].position;
                self.activity(
                    &format!("{portal_id} after"),
                    &[from, to],
                    PORTAL_COOLDOWN_TICKS + 40,
                )
                .await;
                self.assert_single_location(to);
                assert!(!self.mgr.zones[&from].loot_drops.contains_key(&lingering));

                let msgs = drain(self.rx.get_mut(&TRAVELER).unwrap());
                assert!(
                    msgs.len() < 2048,
                    "traveler outbound queue must not overflow and drop messages"
                );
                assert!(
                    !msgs
                        .iter()
                        .any(|m| matches!(m, ServerMessage::Error { .. })),
                    "{portal_id}: unexpected error: {:?}",
                    msgs.iter()
                        .filter(|m| matches!(m, ServerMessage::Error { .. }))
                        .collect::<Vec<_>>()
                );
                let transfers: Vec<usize> = msgs
                    .iter()
                    .enumerate()
                    .filter_map(|(i, m)| {
                        matches!(m, ServerMessage::ZoneTransfer { .. }).then_some(i)
                    })
                    .collect();
                assert_eq!(
                    transfers.len(),
                    1,
                    "{portal_id}: expected exactly one ZoneTransfer"
                );
                let at = transfers[0];
                assert!(matches!(
                    msgs[at],
                    ServerMessage::ZoneTransfer { from_zone_id, to_zone_id, .. }
                        if from_zone_id == from && to_zone_id == to
                ));
                let (before, after) = (&msgs[..at], &msgs[at + 1..]);

                let old = &self.seen[&from];
                let new = &self.seen[&to];
                assert!(old.entities.contains(&old_patrol));
                assert!(!new.entities.contains(&old_patrol));

                // The pre-crossing stream must actually contain old-zone activity,
                // otherwise the post-crossing assertions would be vacuous.
                assert!(contains(before, |m| matches!(m,
                    ServerMessage::WorldSnapshot { entities, .. }
                        if entities.iter().any(|e| e.entity_id == old_patrol
                            && e.position != old_patrol_start))));
                assert!(contains(before, |m| is_chat(
                    m,
                    &format!("{portal_id} before chat in zone {from}")
                )));
                assert!(contains(before, |m| matches!(m,
                    ServerMessage::LootSpawn { loot_id, .. } if *loot_id == lingering)));
                assert!(contains(before, |m| matches!(m,
                    ServerMessage::WorldSnapshot { entities, .. }
                        if entities.iter().any(|e| e.entity_id == w))));

                assert_post_transfer_order(portal_id, to, after, old, new);

                let system = after
                    .iter()
                    .find(|m| {
                        matches!(m, ServerMessage::ChatBroadcast { channel, from_entity_id: 0, .. }
                            if channel == "system")
                    })
                    .expect("system hint after ZoneTransfer");
                assert!(
                    zone_scoped_refs(system).is_none(),
                    "system chat is account-level"
                );

                let equipment = |entity_id| ServerMessage::EquipmentUpdate {
                    zone_epoch: if entity_id == TRAVELER { None } else { Some(0) },
                    entity_id,
                    equipment: EquipmentLoadout::default(),
                    server_tick: 0,
                };
                let own_equipment = equipment(TRAVELER);
                assert!(
                    zone_scoped_refs(&own_equipment).is_none(),
                    "the traveler's own EquipmentUpdate is account-level"
                );
                // Even without the traveler among the recorded destination
                // entities, the traveler's own equipment must not be rejected.
                let destination_without_traveler = ZoneContents {
                    entities: new
                        .entities
                        .iter()
                        .copied()
                        .filter(|id| *id != TRAVELER)
                        .collect(),
                    loot: new.loot.clone(),
                    objects: new.objects.clone(),
                };
                assert_post_transfer_order(
                    portal_id,
                    to,
                    &[system.clone(), own_equipment],
                    old,
                    &destination_without_traveler,
                );

                // Stale zone-scoped messages from the source zone still fail.
                let stale_chat = |channel: &str| ServerMessage::ChatBroadcast {
                    zone_epoch: Some(0),
                    channel: channel.into(),
                    from_entity_id: w,
                    from_name: name(w),
                    text: "stale".into(),
                    server_tick: 0,
                    utterance_id: None,
                };
                let mut stale = vec![equipment(w)];
                stale.extend(["say", "yell", "zone", "npc"].map(stale_chat));
                for msg in &stale {
                    let refs = zone_scoped_refs(msg).expect("stale message is zone-scoped");
                    assert_eq!(refs.entities, BTreeSet::from([w]));
                    let result = std::panic::catch_unwind(|| {
                        assert_post_transfer_order(
                            portal_id,
                            to,
                            std::slice::from_ref(msg),
                            old,
                            new,
                        );
                    });
                    let panic = result.expect_err("stale message must fail the ordering check");
                    let text = panic
                        .downcast_ref::<String>()
                        .map(String::as_str)
                        .unwrap_or("");
                    assert!(
                        text.contains("old-zone entity") && text.contains("after ZoneTransfer"),
                        "unexpected panic for stale message: {text}"
                    );
                }

                // Destination activity reaches the traveler.
                assert!(contains(after, |m| matches!(m,
                    ServerMessage::Spawn { entity_id, .. } if *entity_id == new_patrol)));
                assert!(contains(after, |m| matches!(m,
                    ServerMessage::Spawn { entity_id, .. } if *entity_id == watcher(to))));
                assert!(contains(after, |m| matches!(m,
                    ServerMessage::LootSpawn { loot_id, .. } if *loot_id == dest_loot)));
                assert!(contains(after, |m| matches!(m,
                    ServerMessage::LootDespawn { loot_id, .. } if *loot_id == dest_loot)));
                assert!(contains(after, |m| is_chat(
                    m,
                    &format!("{portal_id} after chat in zone {to}")
                )));
                assert!(contains(after, |m| matches!(m,
                    ServerMessage::WorldObjectSync { zone_id, .. } if *zone_id == to)));
                assert!(contains(after, |m| matches!(m,
                    ServerMessage::WorldSnapshot { entities, .. }
                        if entities.iter().any(|e| e.entity_id == new_patrol
                            && e.position != new_patrol_start))));

                assert!(contains(after, |m| matches!(m,
                    ServerMessage::ChatBroadcast { channel, text, .. }
                        if channel == "party" && *text == format!("{portal_id} party"))));
                assert!(contains(after, |m| matches!(m,
                    ServerMessage::EquipmentUpdate { entity_id, .. }
                        if *entity_id == watcher(to))));
                assert!(contains(before, |m| matches!(m,
                    ServerMessage::EquipmentUpdate { entity_id, .. } if *entity_id == w)));

                // The destination watcher movements should be visible in snapshots.
                let moved: BTreeSet<String> = after
                    .iter()
                    .filter_map(|m| match m {
                        ServerMessage::WorldSnapshot { entities, .. } => entities
                            .iter()
                            .find(|e| e.entity_id == watcher(to))
                            .map(|e| format!("{:?}", e.position)),
                        _ => None,
                    })
                    .collect();
                assert!(moved.len() > 1, "destination watcher should move");
                let old_moved: BTreeSet<String> = before
                    .iter()
                    .filter_map(|m| match m {
                        ServerMessage::WorldSnapshot { entities, .. } => entities
                            .iter()
                            .find(|e| e.entity_id == w)
                            .map(|e| format!("{:?}", e.position)),
                        _ => None,
                    })
                    .collect();
                assert!(old_moved.len() > 1, "source watcher should move");

                // Nobody tells the traveler to despawn themselves.
                assert!(!contains(&msgs, |m| matches!(
                    m,
                    ServerMessage::Despawn {
                        entity_id: TRAVELER,
                        ..
                    }
                )));

                self.assert_watcher(from, true);
                self.assert_watcher(to, false);
            }
        }

        /// Checks the ordering safety net of ADR-0023 §8.4 for Zone 1 -> Zone 2.
        ///
        /// This ordering holds only because all zones share one manager task and
        /// each player has a single outbound queue. The v12 `zone_epoch` check
        /// is the real guarantee, including if zones are later split into
        /// separate tasks or processes.
        #[tokio::test]
        async fn zone_1_to_zone_2_portal_orders_zone_messages() {
            let mut f = Fixture::new(PORTAL_Z1_TO_Z2).await;
            f.cross(PORTAL_Z1_TO_Z2).await;
        }

        /// Checks the same ordering on a round trip through Kingsmarket (Zone 3).
        ///
        /// This ordering holds only because all zones share one manager task and
        /// each player has a single outbound queue. The v12 `zone_epoch` check
        /// is the real guarantee, including if zones are later split into
        /// separate tasks or processes.
        #[tokio::test]
        async fn zone_1_to_kingsmarket_and_back_orders_zone_messages() {
            let mut f = Fixture::new(PORTAL_Z1_TO_Z3).await;
            f.cross(PORTAL_Z1_TO_Z3).await;
            f.cross(PORTAL_Z3_TO_Z1).await;
        }
    }

    /// M20.1a Pre-trade hardening unit tests (#216 / F0):
    /// commit-first rollback on failure and checked MAX_GOLD across all gold sources.

    // ---- Issue #253: Off-tick economy persistence worker tests ----

    #[tokio::test]
    async fn issue_253_regular_save_during_in_flight_commit_keeps_post_buy_values() {
        use crate::persistence::CharacterStore;
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut rec = create_test_persisted_character(
            &store,
            "i253_regularsave@test.invalid",
            "RegularSave",
            CharacterClass::Warrior,
        )
        .await;
        rec.zone_id = ZONE_3_ID;
        rec.pos_x = -42.0;
        rec.pos_z = -12.0;
        rec.gold = 5_000;
        let seq = store.next_save_seq(rec.id);
        store.save_seq(rec.clone(), seq).await.unwrap();

        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 12.0,
            },
            store.clone(),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let (tx, mut rx) = mpsc::channel(256);
        mgr.handle_join(1, "RegularSave".into(), rec.clone(), false, tx)
            .await;
        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();
        drain(&mut rx);

        let before = reload(&store, &rec).await;
        assert_eq!(before.gold, 5_000);
        mgr.zones.get_mut(&ZONE_3_ID).unwrap().vendor_clock_unix = Some(1_900_000_000);
        mgr.economy_worker.handle().set_commit_delay_ms(200);
        let started = std::time::Instant::now();
        let req_id = next_test_req_id();
        mgr.zones.get_mut(&ZONE_3_ID).unwrap().handle_vendor_buy(
            1,
            1_000_200,
            "ashen_iron_greatsword".into(),
            1,
            req_id.clone(),
        );

        // Run the real periodic autosave path during the delayed commit.
        {
            let z = mgr.zones.get_mut(&ZONE_3_ID).unwrap();
            assert!(z.is_economy_in_flight(rec.id));
            z.players.get_mut(&1).unwrap().dirty.mark();
            z.players.get_mut(&1).unwrap().yaw = 0.75;
            z.tick = AUTOSAVE_INTERVAL_TICKS - 1;
            z.step_tick();
        }
        assert!(mgr.zones[&ZONE_3_ID].is_economy_in_flight(rec.id));
        assert_eq!(mgr.zones[&ZONE_3_ID].players[&1].assets.gold(), before.gold);

        mgr.economy_worker.handle().barrier().await.unwrap();
        assert!(started.elapsed() >= std::time::Duration::from_millis(200));

        // Another normal save after the DB commit but before the tick applies it
        // must also preserve the committed purchase.
        {
            let z = mgr.zones.get_mut(&ZONE_3_ID).unwrap();
            assert!(z.is_economy_in_flight(rec.id));
            z.players.get_mut(&1).unwrap().dirty.mark();
            z.tick = AUTOSAVE_INTERVAL_TICKS - 1;
            z.step_tick();
        }
        tokio::time::sleep(std::time::Duration::from_millis(100)).await;
        mgr.apply_economy_results();
        // Wait for any save that completes after the tick applies the purchase.
        tokio::time::sleep(std::time::Duration::from_millis(100)).await;
        let msgs = drain(&mut rx);
        assert!(
            msgs.iter().any(|m| matches!(
                m,
                ServerMessage::EconomyResult { request_id, status }
                    if request_id == &req_id && status == "ok"
            )),
            "{msgs:?}"
        );
        assert!(!mgr.is_character_economy_in_flight(rec.id));

        let db = reload(&store, &rec).await;
        let player = &mgr.zones[&ZONE_3_ID].players[&1];
        let expected = player.to_character_record(ZONE_3_ID);
        assert_eq!(expected.gold, 5_000 - 208);
        assert_eq!(
            expected
                .bag
                .iter()
                .filter(|e| e.item_id == "ashen_iron_greatsword")
                .map(|e| e.quantity)
                .sum::<u32>(),
            1
        );
        assert_eq!(db.gold, expected.gold, "DB must retain post-buy gold");
        assert_eq!(db.bag, expected.bag, "DB must retain post-buy bag");
        let stock = store
            .load_vendor_stock(rec.id, 1_000_200, "ashen_iron_greatsword")
            .unwrap()
            .expect("limited stock persisted");
        assert_eq!((stock.remaining, stock.restock_at), (2, 1_900_000_900));
        assert_eq!(db.yaw, 0.75, "non-economy changes must still be saved");
    }

    #[tokio::test]
    async fn issue_253_in_flight_marker_held_until_tick_applies_result() {
        use crate::persistence::CharacterStore;
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut rec = create_test_persisted_character(
            &store,
            "i253_marker@test.invalid",
            "MarkerTest",
            CharacterClass::Warrior,
        )
        .await;
        rec.zone_id = ZONE_3_ID;
        rec.pos_x = -42.0;
        rec.pos_z = -12.0;
        rec.gold = 5_000;
        let seq = store.next_save_seq(rec.id);
        store.save_seq(rec.clone(), seq).await.unwrap();

        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 12.0,
            },
            store.clone(),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let (tx, mut rx) = mpsc::channel(256);
        mgr.handle_join(1, "MarkerTest".into(), rec.clone(), false, tx)
            .await;
        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();
        drain(&mut rx);

        let req_id = next_test_req_id();
        mgr.zones.get_mut(&ZONE_3_ID).unwrap().handle_vendor_buy(
            1,
            1_000_200,
            "copper_dagger".into(),
            1,
            req_id.clone(),
        );

        mgr.economy_worker.handle().barrier().await.unwrap();

        assert!(
            store.economy_in_flight(rec.id),
            "store economy_in_flight must stay true until tick applies result"
        );
        assert!(
            mgr.zones[&ZONE_3_ID].is_economy_in_flight(rec.id),
            "zone economy_in_flight must stay true until tick applies result"
        );
        assert_eq!(
            mgr.zones[&ZONE_3_ID].players[&1].assets.gold(),
            5_000,
            "in-memory gold must stay unchanged until tick applies result"
        );
        assert!(
            drain(&mut rx).is_empty(),
            "no economy reply should be sent before tick applies result"
        );

        mgr.step_tick();
        assert!(!store.economy_in_flight(rec.id));
        assert!(!mgr.zones[&ZONE_3_ID].is_economy_in_flight(rec.id));
        assert!(mgr.zones[&ZONE_3_ID].players[&1].assets.gold() < 5_000);
        let msgs = drain(&mut rx);
        assert!(msgs.iter().any(|m| matches!(
            m,
            ServerMessage::EconomyResult { request_id, status }
                if request_id == &req_id && status == "ok"
        )));
        assert!(msgs
            .iter()
            .any(|m| matches!(m, ServerMessage::InventorySync { .. })));
    }

    #[tokio::test]
    async fn issue_253_concurrent_op_gets_economy_conflict_and_trade_locked_while_committing() {
        use crate::persistence::CharacterStore;
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut rec_a = create_test_persisted_character(
            &store,
            "i253_a@test.invalid",
            "ConcA",
            CharacterClass::Warrior,
        )
        .await;
        rec_a.zone_id = ZONE_3_ID;
        rec_a.pos_x = -42.0;
        rec_a.pos_z = -12.0;
        rec_a.gold = 5_000;
        let seq_a = store.next_save_seq(rec_a.id);
        store.save_seq(rec_a.clone(), seq_a).await.unwrap();

        let mut rec_b = create_test_persisted_character(
            &store,
            "i253_b@test.invalid",
            "ConcB",
            CharacterClass::Warrior,
        )
        .await;
        rec_b.zone_id = ZONE_3_ID;
        rec_b.pos_x = -42.0;
        rec_b.pos_z = -12.0;
        rec_b.gold = 2_000;
        let seq_b = store.next_save_seq(rec_b.id);
        store.save_seq(rec_b.clone(), seq_b).await.unwrap();

        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 12.0,
            },
            store.clone(),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let (tx_a, mut rx_a) = mpsc::channel(256);
        let (tx_b, mut rx_b) = mpsc::channel(256);
        mgr.handle_join(1, "ConcA".into(), rec_a.clone(), false, tx_a)
            .await;
        mgr.handle_join(2, "ConcB".into(), rec_b.clone(), false, tx_b)
            .await;
        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();
        drain(&mut rx_a);
        drain(&mut rx_b);

        mgr.economy_worker.handle().set_commit_delay_ms(120);
        let req1 = next_test_req_id();
        let req2 = next_test_req_id();
        let req3 = next_test_req_id();
        {
            let z3 = mgr.zones.get_mut(&ZONE_3_ID).unwrap();
            z3.handle_vendor_buy(1, 1_000_200, "copper_dagger".into(), 1, req1.clone());
            z3.handle_vendor_buy(1, 1_000_200, "copper_dagger".into(), 1, req2.clone());
            z3.handle_mail_send(
                1,
                "ConcB".into(),
                "hi".into(),
                "body".into(),
                vec![],
                10,
                req3.clone(),
            );
        }
        let immediate = drain(&mut rx_a);
        assert!(
            immediate.iter().any(|m| matches!(
                m,
                ServerMessage::Error { code: ErrorCode::EconomyConflict, request_id: Some(r), .. }
                    if r == &req2
            )),
            "second vendor buy must immediately get EconomyConflict: {immediate:?}"
        );
        assert!(
            immediate.iter().any(|m| matches!(
                m,
                ServerMessage::Error { code: ErrorCode::EconomyConflict, request_id: Some(r), .. }
                    if r == &req3
            )),
            "concurrent mail send must immediately get EconomyConflict: {immediate:?}"
        );
        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();
        let after_buy = drain(&mut rx_a);
        assert!(after_buy.iter().any(|m| matches!(
            m,
            ServerMessage::EconomyResult { request_id, status }
                if request_id == &req1 && status == "ok"
        )));

        let gold_a_before = mgr.zones[&ZONE_3_ID].players[&1].assets.gold();
        let gold_b_before = mgr.zones[&ZONE_3_ID].players[&2].assets.gold();
        let trade_id = {
            let z3 = mgr.zones.get_mut(&ZONE_3_ID).unwrap();
            z3.handle_trade_request(1, 2);
            let msgs_b = drain(&mut rx_b);
            let tid = msgs_b
                .iter()
                .find_map(|m| match m {
                    ServerMessage::TradeInvited { trade_id, .. } => Some(*trade_id),
                    _ => None,
                })
                .expect("trade invite");
            z3.handle_trade_respond(2, tid, true);
            drain(&mut rx_a);
            drain(&mut rx_b);
            z3.handle_trade_set_offer(1, tid, vec![], 100);
            z3.handle_trade_set_offer(2, tid, vec![], 50);
            let rev = z3.active_trades[&tid].revision;
            z3.handle_trade_confirm(1, tid, rev, next_test_req_id());
            z3.handle_trade_confirm(2, tid, rev, next_test_req_id());
            tid
        };

        assert_eq!(
            mgr.zones[&ZONE_3_ID].players[&1].assets.gold(),
            gold_a_before
        );
        assert_eq!(
            mgr.zones[&ZONE_3_ID].players[&2].assets.gold(),
            gold_b_before
        );
        assert!(mgr.zones[&ZONE_3_ID].is_economy_in_flight(rec_a.id));
        assert!(mgr.zones[&ZONE_3_ID].is_economy_in_flight(rec_b.id));
        {
            let z3 = mgr.zones.get_mut(&ZONE_3_ID).unwrap();
            z3.handle_trade_cancel(1, trade_id);
            z3.handle_trade_set_offer(2, trade_id, vec![], 10);
            z3.players.get_mut(&2).unwrap().position.x += 100.0;
            z3.tick_trades();
            assert!(
                z3.active_trades.contains_key(&trade_id),
                "committing trade must not auto-cancel on distance/timeout"
            );
        }
        let msgs_a = drain(&mut rx_a);
        assert!(msgs_a.iter().any(|m| matches!(
            m,
            ServerMessage::Error {
                code: ErrorCode::EconomyConflict,
                ..
            }
        )));
        let msgs_b = drain(&mut rx_b);
        assert!(msgs_b.iter().any(|m| matches!(
            m,
            ServerMessage::Error {
                code: ErrorCode::EconomyConflict,
                ..
            }
        )));

        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();
        assert_eq!(
            mgr.zones[&ZONE_3_ID].players[&1].assets.gold(),
            gold_a_before - 100 + 50
        );
        assert_eq!(
            mgr.zones[&ZONE_3_ID].players[&2].assets.gold(),
            gold_b_before - 50 + 100
        );
        assert!(!mgr.zones[&ZONE_3_ID].is_economy_in_flight(rec_a.id));
        assert!(!mgr.zones[&ZONE_3_ID].is_economy_in_flight(rec_b.id));
        assert!(!mgr.zones[&ZONE_3_ID].active_trades.contains_key(&trade_id));
        assert!(drain(&mut rx_a).iter().any(|m| matches!(
            m,
            ServerMessage::TradeClosed { result, .. } if result == "completed"
        )));
        assert!(drain(&mut rx_b).iter().any(|m| matches!(
            m,
            ServerMessage::TradeClosed { result, .. } if result == "completed"
        )));
    }

    #[tokio::test]
    async fn issue_253_commit_failure_leaves_memory_unchanged_and_clears_in_flight() {
        use crate::persistence::CharacterStore;
        let sqlite = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut rec = create_test_persisted_character(
            &sqlite,
            "i253_fail@test.invalid",
            "FailTest",
            CharacterClass::Warrior,
        )
        .await;
        rec.zone_id = ZONE_3_ID;
        rec.pos_x = -42.0;
        rec.pos_z = -12.0;
        rec.gold = 5_000;
        let seq = sqlite.next_save_seq(rec.id);
        sqlite.save_seq(rec.clone(), seq).await.unwrap();

        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 12.0,
            },
            sqlite.clone(),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let (tx, mut rx) = mpsc::channel(256);
        mgr.handle_join(1, "FailTest".into(), rec.clone(), false, tx)
            .await;
        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();
        drain(&mut rx);

        sqlite.test_sql(
            "CREATE TRIGGER fail_ledger_253 BEFORE INSERT ON economy_ledger
             BEGIN SELECT RAISE(ABORT, 'injected failure'); END;",
        );
        let req_fail = next_test_req_id();
        mgr.zones.get_mut(&ZONE_3_ID).unwrap().handle_vendor_buy(
            1,
            1_000_200,
            "copper_dagger".into(),
            1,
            req_fail.clone(),
        );
        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();

        assert_eq!(mgr.zones[&ZONE_3_ID].players[&1].assets.gold(), 5_000);
        assert!(!sqlite.economy_in_flight(rec.id));
        assert!(!mgr.zones[&ZONE_3_ID].is_economy_in_flight(rec.id));
        let msgs = drain(&mut rx);
        assert!(msgs.iter().any(|m| matches!(
            m,
            ServerMessage::Error {
                code: ErrorCode::PersistenceFailed,
                request_id: Some(r),
                ..
            } if r == &req_fail
        )));

        sqlite.test_sql("DROP TRIGGER fail_ledger_253;");
        let req_ok = next_test_req_id();
        mgr.zones.get_mut(&ZONE_3_ID).unwrap().handle_vendor_buy(
            1,
            1_000_200,
            "copper_dagger".into(),
            1,
            req_ok.clone(),
        );
        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();
        assert!(mgr.zones[&ZONE_3_ID].players[&1].assets.gold() < 5_000);
        assert!(drain(&mut rx).iter().any(|m| matches!(
            m,
            ServerMessage::EconomyResult { request_id, status }
                if request_id == &req_ok && status == "ok"
        )));
    }

    #[tokio::test]
    async fn issue_253_shutdown_drains_pending_economy_commits() {
        use crate::persistence::CharacterStore;
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut rec = create_test_persisted_character(
            &store,
            "i253_shut@test.invalid",
            "ShutTest",
            CharacterClass::Warrior,
        )
        .await;
        rec.zone_id = ZONE_3_ID;
        rec.pos_x = -42.0;
        rec.pos_z = -12.0;
        rec.gold = 5_000;
        let seq = store.next_save_seq(rec.id);
        store.save_seq(rec.clone(), seq).await.unwrap();

        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 12.0,
            },
            store.clone(),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let (tx, _rx) = mpsc::channel(256);
        mgr.handle_join(1, "ShutTest".into(), rec.clone(), false, tx)
            .await;
        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();

        mgr.economy_worker.handle().set_commit_delay_ms(80);
        mgr.zones.get_mut(&ZONE_3_ID).unwrap().handle_vendor_buy(
            1,
            1_000_200,
            "copper_dagger".into(),
            1,
            next_test_req_id(),
        );
        mgr.flush_all_on_shutdown().await;

        let reloaded = reload(&store, &rec).await;
        assert!(
            reloaded.gold < 5_000,
            "shutdown must drain pending economy commit and preserve its gold change (got {})",
            reloaded.gold
        );
        assert!(
            reloaded.bag.iter().any(|s| s.item_id == "copper_dagger"),
            "shutdown must preserve purchased item in SQLite"
        );
    }

    #[tokio::test]
    async fn issue_253_logout_and_delete_wait_for_in_flight_commit() {
        use crate::persistence::CharacterStore;
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mut rec = create_test_persisted_character(
            &store,
            "i253_leave@test.invalid",
            "LeaveTest",
            CharacterClass::Warrior,
        )
        .await;
        rec.zone_id = ZONE_3_ID;
        rec.pos_x = -42.0;
        rec.pos_z = -12.0;
        rec.gold = 5_000;
        let seq = store.next_save_seq(rec.id);
        store.save_seq(rec.clone(), seq).await.unwrap();

        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 12.0,
            },
            store.clone(),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let (tx, _rx) = mpsc::channel(256);
        mgr.handle_join(1, "LeaveTest".into(), rec.clone(), false, tx)
            .await;
        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();

        mgr.economy_worker.handle().set_commit_delay_ms(120);
        mgr.zones.get_mut(&ZONE_3_ID).unwrap().handle_vendor_buy(
            1,
            1_000_200,
            "copper_dagger".into(),
            1,
            next_test_req_id(),
        );

        let (leave_tx, leave_rx) = oneshot::channel();
        mgr.handle_command(ZoneCommand::LeaveInBackground {
            entity_id: 1,
            reason: DespawnReason::Disconnected,
            registered: leave_tx,
        })
        .await;
        leave_rx.await.unwrap().unwrap();

        assert!(
            mgr.save_barriers.is_saving(rec.id),
            "save barrier must be active while waiting on in-flight economy commit"
        );
        assert!(mgr.pending_economy_leaves.contains_key(&rec.id));

        let (del_tx, mut del_rx) = oneshot::channel();
        mgr.handle_command(ZoneCommand::DeleteCharacter {
            account_id: rec.account_id,
            character_id: rec.id,
            reply: del_tx,
        })
        .await;
        assert!(
            del_rx.try_recv().is_err(),
            "DeleteCharacter must wait until in-flight economy commit completes"
        );

        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();

        let del_res = del_rx.await.unwrap().unwrap();
        assert_eq!(del_res, crate::persistence::CharacterDeleteResult::Deleted);
    }

    #[tokio::test]
    async fn issue_253_mail_list_runs_off_tick_and_delivers_on_next_tick() {
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let rec = create_test_persisted_character(
            &store,
            "i253_mlist@test.invalid",
            "MListTest",
            CharacterClass::Warrior,
        )
        .await;
        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 12.0,
            },
            store.clone(),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        let (tx, mut rx) = mpsc::channel(256);
        mgr.handle_join(1, "MListTest".into(), rec.clone(), false, tx)
            .await;
        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();
        drain(&mut rx);

        mgr.zones
            .get_mut(&STARTER_ZONE_ID)
            .unwrap()
            .handle_mail_list(1, 0);
        assert!(drain(&mut rx).is_empty());

        mgr.economy_worker.handle().barrier().await.unwrap();
        mgr.step_tick();
        let msgs = drain(&mut rx);
        assert!(msgs
            .iter()
            .any(|m| matches!(m, ServerMessage::MailPage { page: 0, .. })));
    }

    mod pre_trade_hardening {
        use super::*;
        use crate::persistence::{
            BoxFuture as PersistFuture, CharacterCreateError, CharacterSocialProfile,
            GuildCreateError, PersistedGuildRow, PersistenceError, SqliteStore, VendorStockState,
            VendorStockWrite,
        };
        use crate::protocol::{CharacterSummary, GuildRank};
        use std::sync::atomic::{AtomicBool, Ordering};

        /// Test-only CharacterStore wrapper that injects failures on commit paths.
        struct FailingCommitStore {
            inner: Arc<SqliteStore>,
            fail_commits: Arc<AtomicBool>,
        }

        impl FailingCommitStore {
            fn new(inner: Arc<SqliteStore>) -> (Self, Arc<AtomicBool>) {
                let flag = Arc::new(AtomicBool::new(false));
                (
                    Self {
                        inner,
                        fail_commits: Arc::clone(&flag),
                    },
                    flag,
                )
            }
        }

        impl CharacterStore for FailingCommitStore {
            fn list_characters<'a>(
                &'a self,
                account_id: i64,
            ) -> PersistFuture<'a, Result<Vec<CharacterSummary>, PersistenceError>> {
                self.inner.list_characters(account_id)
            }

            fn create_character<'a>(
                &'a self,
                account_id: i64,
                name: String,
                class_id: CharacterClass,
                appearance: CharacterAppearance,
            ) -> PersistFuture<'a, Result<CharacterSummary, CharacterCreateError>> {
                self.inner
                    .create_character(account_id, name, class_id, appearance)
            }

            fn delete_character_checked<'a>(
                &'a self,
                account_id: i64,
                character_id: i64,
            ) -> PersistFuture<
                'a,
                Result<crate::persistence::CharacterDeleteResult, PersistenceError>,
            > {
                self.inner
                    .delete_character_checked(account_id, character_id)
            }

            fn load_owned_character<'a>(
                &'a self,
                account_id: i64,
                character_id: i64,
            ) -> PersistFuture<'a, Result<Option<CharacterRecord>, PersistenceError>> {
                self.inner.load_owned_character(account_id, character_id)
            }

            fn next_save_seq(&self, character_id: i64) -> i64 {
                self.inner.next_save_seq(character_id)
            }

            fn allocate_tracked_save(&self, character_id: i64) -> crate::persistence::SaveTicket {
                self.inner.allocate_tracked_save(character_id)
            }

            fn queue_tracked_save(
                &self,
                record: crate::persistence::CharacterRecord,
            ) -> crate::persistence::SaveTicket {
                self.inner.queue_tracked_save(record)
            }

            fn finish_recovered_save<'a>(
                &'a self,
                ticket: crate::persistence::SaveTicket,
            ) -> crate::persistence::BoxFuture<'a, Result<(), crate::persistence::PersistenceError>>
            {
                self.inner.finish_recovered_save(ticket)
            }

            fn economy_in_flight(&self, character_id: i64) -> bool {
                self.inner.economy_in_flight(character_id)
            }

            fn begin_economy_in_flight(
                &self,
                character_ids: &[i64],
            ) -> Option<crate::persistence::EconomyInFlight> {
                self.inner.begin_economy_in_flight(character_ids)
            }

            fn peek_restored_memory(
                &self,
                character_id: i64,
            ) -> Option<crate::persistence::RestoreMemory> {
                self.inner.peek_restored_memory(character_id)
            }

            fn take_restored_memory(
                &self,
                character_id: i64,
            ) -> Option<crate::persistence::RestoreMemory> {
                self.inner.take_restored_memory(character_id)
            }

            fn save_tracked<'a>(
                &'a self,
                record: CharacterRecord,
                ticket: crate::persistence::SaveTicket,
            ) -> PersistFuture<'a, Result<(), PersistenceError>> {
                if self.fail_commits.load(Ordering::SeqCst) {
                    if ticket.replacement().is_some() {
                        return self.inner.save_tracked(record, ticket);
                    }
                    self.inner.retain_failed_save(record, ticket.seq());
                    return Box::pin(async {
                        Err(PersistenceError::Join("injected save_seq failure".into()))
                    });
                }
                self.inner.save_tracked(record, ticket)
            }

            fn queue_background_save(&self, record: crate::persistence::CharacterRecord) -> i64 {
                self.inner.queue_background_save(record)
            }

            fn abort_save(&self, character_id: i64, seq: i64) {
                self.inner.abort_save(character_id, seq);
            }

            fn retain_failed_save(&self, record: crate::persistence::CharacterRecord, seq: i64) {
                self.inner.retain_failed_save(record, seq);
            }

            fn reset_save_chain(
                &self,
                character_id: i64,
            ) -> Result<(), crate::persistence::PersistenceError> {
                self.inner.reset_save_chain(character_id)
            }

            fn allocated_save_base(&self, character_id: i64, seq: i64) -> Option<i64> {
                self.inner.allocated_save_base(character_id, seq)
            }

            fn save_seq<'a>(
                &'a self,
                record: CharacterRecord,
                seq: i64,
            ) -> PersistFuture<'a, Result<(), PersistenceError>> {
                if self.fail_commits.load(Ordering::SeqCst) {
                    self.inner.retain_failed_save(record, seq);
                    return Box::pin(async {
                        Err(PersistenceError::Join("injected save_seq failure".into()))
                    });
                }
                self.inner.save_seq(record, seq)
            }

            fn commit_characters(
                &self,
                records: &[(CharacterRecord, i64)],
            ) -> Result<bool, PersistenceError> {
                if self.fail_commits.load(Ordering::SeqCst) {
                    for (record, seq) in records {
                        self.inner.abort_save(record.id, *seq);
                    }
                    return Err(PersistenceError::Join(
                        "injected commit_characters failure".into(),
                    ));
                }
                self.inner.commit_characters(records)
            }

            fn commit_vendor_trade(
                &self,
                record: &CharacterRecord,
                seq: i64,
                stock: Option<&VendorStockWrite>,
            ) -> Result<bool, PersistenceError> {
                if self.fail_commits.load(Ordering::SeqCst) {
                    if stock.is_none() {
                        self.inner.retain_failed_save(record.clone(), seq);
                    } else {
                        self.inner.abort_save(record.id, seq);
                    }
                    return Err(PersistenceError::Join("injected commit failure".into()));
                }
                self.inner.commit_vendor_trade(record, seq, stock)
            }

            fn commit_economy(
                &self,
                commit: &crate::persistence::EconomyCommit,
            ) -> Result<crate::persistence::EconomyCommitOutcome, PersistenceError> {
                if self.fail_commits.load(Ordering::SeqCst) {
                    for cw in &commit.characters {
                        self.inner.abort_save(cw.record.id, cw.seq);
                    }
                    return Err(PersistenceError::Join(
                        "injected commit_economy failure".into(),
                    ));
                }
                self.inner.commit_economy(commit)
            }

            fn commit_economy_extended(
                &self,
                commit: &crate::persistence::EconomyCommit,
                extra_operations: &[crate::persistence::EconomyExtraOperation],
                system_mails: &[crate::persistence::SystemMailInsert],
            ) -> Result<crate::persistence::EconomyCommitOutcome, PersistenceError> {
                if self.fail_commits.load(Ordering::SeqCst) {
                    for cw in &commit.characters {
                        self.inner.abort_save(cw.record.id, cw.seq);
                    }
                    return Err(PersistenceError::Join(
                        "injected commit_economy_extended failure".into(),
                    ));
                }
                self.inner
                    .commit_economy_extended(commit, extra_operations, system_mails)
            }

            fn load_vendor_stock(
                &self,
                character_id: i64,
                npc_entity_id: u64,
                item_id: &str,
            ) -> Result<Option<VendorStockState>, PersistenceError> {
                self.inner
                    .load_vendor_stock(character_id, npc_entity_id, item_id)
            }

            fn find_character_by_name<'a>(
                &'a self,
                name: String,
            ) -> PersistFuture<'a, Result<Option<CharacterSocialProfile>, PersistenceError>>
            {
                self.inner.find_character_by_name(name)
            }

            fn list_friends<'a>(
                &'a self,
                character_id: i64,
            ) -> PersistFuture<'a, Result<Vec<CharacterSocialProfile>, PersistenceError>>
            {
                self.inner.list_friends(character_id)
            }

            fn list_reverse_friend_ids<'a>(
                &'a self,
                target_character_id: i64,
            ) -> PersistFuture<'a, Result<Vec<i64>, PersistenceError>> {
                self.inner.list_reverse_friend_ids(target_character_id)
            }

            fn add_friend<'a>(
                &'a self,
                character_id: i64,
                friend_character_id: i64,
            ) -> PersistFuture<'a, Result<bool, PersistenceError>> {
                self.inner.add_friend(character_id, friend_character_id)
            }

            fn remove_friend<'a>(
                &'a self,
                character_id: i64,
                friend_character_id: i64,
            ) -> PersistFuture<'a, Result<bool, PersistenceError>> {
                self.inner.remove_friend(character_id, friend_character_id)
            }

            fn create_guild<'a>(
                &'a self,
                name: String,
                leader_character_id: i64,
            ) -> PersistFuture<'a, Result<PersistedGuildRow, GuildCreateError>> {
                self.inner.create_guild(name, leader_character_id)
            }

            fn commit_guild_create<'a>(
                &'a self,
                name: String,
                leader_record: CharacterRecord,
                seq: i64,
            ) -> PersistFuture<'a, Result<PersistedGuildRow, GuildCreateError>> {
                if self.fail_commits.load(Ordering::SeqCst) {
                    self.inner.abort_save(leader_record.id, seq);
                    return Box::pin(async {
                        Err(GuildCreateError::Persistence(PersistenceError::Join(
                            "injected guild commit failure".into(),
                        )))
                    });
                }
                self.inner.commit_guild_create(name, leader_record, seq)
            }

            fn load_guild_for_character<'a>(
                &'a self,
                character_id: i64,
            ) -> PersistFuture<'a, Result<Option<PersistedGuildRow>, PersistenceError>>
            {
                self.inner.load_guild_for_character(character_id)
            }

            fn load_guild_by_id<'a>(
                &'a self,
                guild_id: i64,
            ) -> PersistFuture<'a, Result<Option<PersistedGuildRow>, PersistenceError>>
            {
                self.inner.load_guild_by_id(guild_id)
            }

            fn add_guild_member<'a>(
                &'a self,
                guild_id: i64,
                character_id: i64,
                rank: GuildRank,
            ) -> PersistFuture<'a, Result<bool, PersistenceError>> {
                self.inner.add_guild_member(guild_id, character_id, rank)
            }

            fn remove_guild_member<'a>(
                &'a self,
                guild_id: i64,
                character_id: i64,
            ) -> PersistFuture<'a, Result<bool, PersistenceError>> {
                self.inner.remove_guild_member(guild_id, character_id)
            }

            fn update_guild_member_rank<'a>(
                &'a self,
                guild_id: i64,
                character_id: i64,
                rank: GuildRank,
            ) -> PersistFuture<'a, Result<bool, PersistenceError>> {
                self.inner
                    .update_guild_member_rank(guild_id, character_id, rank)
            }

            fn transfer_guild_leader<'a>(
                &'a self,
                guild_id: i64,
                old_leader_id: i64,
                new_leader_id: i64,
                remove_old_leader: bool,
            ) -> PersistFuture<'a, Result<(), PersistenceError>> {
                self.inner.transfer_guild_leader(
                    guild_id,
                    old_leader_id,
                    new_leader_id,
                    remove_old_leader,
                )
            }

            fn update_guild_motd<'a>(
                &'a self,
                guild_id: i64,
                motd: String,
            ) -> PersistFuture<'a, Result<bool, PersistenceError>> {
                self.inner.update_guild_motd(guild_id, motd)
            }

            fn delete_guild<'a>(
                &'a self,
                guild_id: i64,
            ) -> PersistFuture<'a, Result<bool, PersistenceError>> {
                self.inner.delete_guild(guild_id)
            }
        }

        async fn persist_seed(sqlite: &SqliteStore, rec: &CharacterRecord) {
            let seq = sqlite.next_save_seq(rec.id);
            sqlite.save_seq(rec.clone(), seq).await.unwrap();
        }

        #[tokio::test]
        async fn f0_loot_pickup_commit_failure_and_gold_cap_overflow() {
            let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
            let mut rec = create_test_persisted_character(
                &sqlite,
                "lootcap@test.invalid",
                "LootCap",
                CharacterClass::Warrior,
            )
            .await;
            rec.gold = MAX_GOLD - 5;
            rec.pos_x = 10.0;
            rec.pos_z = 10.0;
            persist_seed(&sqlite, &rec).await;

            let (failing, fail_flag) = FailingCommitStore::new(Arc::clone(&sqlite));
            let mut world = WorldState::new(1, 1.0, Arc::new(failing), Arc::new(FlatTerrain));
            let (tx, mut rx) = mpsc::channel(64);
            world.handle_join(1, "LootCap".into(), rec.clone(), false, tx);
            while rx.try_recv().is_ok() {}

            let loot_id = LOOT_ID_BASE + 1;
            world.loot_drops.insert(
                loot_id,
                WorldLoot {
                    loot_id,
                    owner_entity_id: 1,
                    position: Vec3::new(10.0, 0.0, 10.0),
                    gold: 20,
                    items: vec![LootItem {
                        item_id: "wolf_pelt".into(),
                        quantity: 1,
                    }],
                    exclusive_until_tick: 1000,
                    expires_at_tick: 5000,
                },
            );

            // 1. Commit failure leaves memory, loot drop, and SQLite completely unchanged.
            fail_flag.store(true, Ordering::SeqCst);
            world.handle_loot_pickup(1, loot_id);
            assert!(matches!(
                rx.try_recv().unwrap(),
                ServerMessage::Error {
                    zone_epoch: Some(0),
                    code: ErrorCode::PersistenceFailed,
                    ..
                }
            ));
            assert_eq!(world.players[&1].assets.gold(), MAX_GOLD - 5);
            assert!(world.players[&1].bag_entries().is_empty());
            assert_eq!(world.loot_drops[&loot_id].gold, 20);
            assert_eq!(world.loot_drops[&loot_id].items.len(), 1);
            let db = sqlite
                .load_owned_character(rec.account_id, rec.id)
                .await
                .unwrap()
                .unwrap();
            assert_eq!(db.gold, MAX_GOLD - 5);
            assert!(db.bag.is_empty());

            // 2. Commit succeeds: takes 5 gold to reach MAX_GOLD + item, leaves 15 gold in drop.
            fail_flag.store(false, Ordering::SeqCst);
            world.handle_loot_pickup(1, loot_id);
            assert_eq!(world.players[&1].assets.gold(), MAX_GOLD);
            assert_eq!(world.players[&1].bag_entries().len(), 1);
            assert_eq!(world.loot_drops[&loot_id].gold, 15);
            assert!(world.loot_drops[&loot_id].items.is_empty());
            let mut saw_gold_cap = false;
            while let Ok(msg) = rx.try_recv() {
                if matches!(
                    msg,
                    ServerMessage::Error {
                        zone_epoch: None,
                        code: ErrorCode::GoldCap,
                        ..
                    }
                ) {
                    saw_gold_cap = true;
                }
            }
            assert!(
                saw_gold_cap,
                "expected GoldCap notice when overflow stays in drop"
            );

            let db = sqlite
                .load_owned_character(rec.account_id, rec.id)
                .await
                .unwrap()
                .unwrap();
            assert_eq!(db.gold, MAX_GOLD);
            assert_eq!(db.bag.len(), 1);

            // 3. Looting again while at MAX_GOLD leaves 15 gold in drop and returns GoldCap.
            world.handle_loot_pickup(1, loot_id);
            assert_eq!(world.players[&1].assets.gold(), MAX_GOLD);
            assert_eq!(world.loot_drops[&loot_id].gold, 15);
            assert!(matches!(
                rx.try_recv().unwrap(),
                ServerMessage::Error {
                    zone_epoch: None,
                    code: ErrorCode::GoldCap,
                    ..
                }
            ));
        }

        #[tokio::test]
        async fn f0_party_gold_commit_failure_and_gold_cap_overflow() {
            let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
            let mut r1 = create_test_persisted_character(
                &sqlite,
                "pg1@test.invalid",
                "PartyRich",
                CharacterClass::Warrior,
            )
            .await;
            let mut r2 = create_test_persisted_character(
                &sqlite,
                "pg2@test.invalid",
                "PartyPoor",
                CharacterClass::Mage,
            )
            .await;
            r1.gold = MAX_GOLD - 1;
            r1.pos_x = 20.0;
            r1.pos_z = -18.0;
            r2.gold = 10;
            r2.pos_x = 20.0;
            r2.pos_z = -18.5;
            persist_seed(&sqlite, &r1).await;
            persist_seed(&sqlite, &r2).await;

            let (failing, fail_flag) = FailingCommitStore::new(Arc::clone(&sqlite));
            let mut world = WorldState::new(1, 1.0, Arc::new(failing), Arc::new(FlatTerrain));
            let (tx1, _rx1) = mpsc::channel(64);
            let (tx2, _rx2) = mpsc::channel(64);
            world.handle_join(1, "PartyRich".into(), r1.clone(), false, tx1);
            world.handle_join(2, "PartyPoor".into(), r2.clone(), false, tx2);

            let mut parties = PartyManager::new();
            let inv = parties
                .create_invite(r1.id, "PartyRich".into(), r2.id, 0)
                .unwrap();
            parties
                .respond_invite(r2.id, inv.invite_id, true, true, 0)
                .unwrap();

            // 1. Injected commit failure on party kill leaves both members' gold unchanged.
            fail_flag.store(true, Ordering::SeqCst);
            world.npcs.get_mut(&1_000_001).unwrap().hp = 1;
            world.handle_ability_use_with_party(
                1,
                ABILITY_HEROIC_STRIKE.to_string(),
                Some(1_000_001),
                Some(&mut parties),
            );
            assert_eq!(world.players[&1].assets.gold(), MAX_GOLD - 1);
            assert_eq!(world.players[&2].assets.gold(), 10);
            assert_eq!(
                sqlite
                    .load_owned_character(r1.account_id, r1.id)
                    .await
                    .unwrap()
                    .unwrap()
                    .gold,
                MAX_GOLD - 1
            );
            assert_eq!(
                sqlite
                    .load_owned_character(r2.account_id, r2.id)
                    .await
                    .unwrap()
                    .unwrap()
                    .gold,
                10
            );

            // 2. Clear failure, kill a second wolf: PartyRich caps at MAX_GOLD and excess stays in drop.
            fail_flag.store(false, Ordering::SeqCst);
            let npc2 = 1_000_002;
            let pos = world.npcs[&npc2].position;
            world.players.get_mut(&1).unwrap().position = Vec3::new(pos.x, pos.y, pos.z + 1.5);
            world.players.get_mut(&2).unwrap().position = Vec3::new(pos.x, pos.y, pos.z + 2.0);
            world.npcs.get_mut(&npc2).unwrap().hp = 1;
            world.loot_drops.clear();
            world.tick += 200; // clear ability cooldown
            world.handle_ability_use_with_party(
                1,
                ABILITY_HEROIC_STRIKE.to_string(),
                Some(npc2),
                Some(&mut parties),
            );
            assert_eq!(world.players[&1].assets.gold(), MAX_GOLD);
            assert!(world.players[&2].assets.gold() > 10);
            let db1 = sqlite
                .load_owned_character(r1.account_id, r1.id)
                .await
                .unwrap()
                .unwrap();
            let db2 = sqlite
                .load_owned_character(r2.account_id, r2.id)
                .await
                .unwrap()
                .unwrap();
            assert_eq!(db1.gold, MAX_GOLD);
            assert_eq!(db2.gold, world.players[&2].assets.gold());
            // PartyRich had headroom 1 while wolf gold_share >= 2, so excess > 0 is delivered as
            // system mail in the same transaction (#218).
            let page = sqlite.list_mail(r1.id, 0).unwrap();
            assert_eq!(
                page.total_count, 1,
                "excess party gold above MAX_GOLD must go to system mail"
            );
            assert_eq!(page.mails[0].kind, "system");
            assert!(
                page.mails[0].gold > 0,
                "system mail must carry the overflow gold"
            );
            let drop_gold: u32 = world.loot_drops.values().map(|d| d.gold).sum();
            assert_eq!(
                drop_gold, 0,
                "overflow gold goes to system mail, not world loot"
            );
        }

        #[tokio::test]
        async fn f0_quest_turn_in_commit_failure_and_gold_cap() {
            let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
            let mut rec = create_test_persisted_character(
                &sqlite,
                "qcap@test.invalid",
                "QuestCap",
                CharacterClass::Warrior,
            )
            .await;
            rec.pos_x = -4.5;
            rec.pos_z = -3.5; // Captain Aldric (1_000_006)
            rec.gold = MAX_GOLD;
            rec.quests.insert(
                "training_grounds".to_string(),
                PersistedQuestState {
                    quest_id: "training_grounds".to_string(),
                    status: QuestStatus::Ready,
                    progress: 3,
                },
            );
            persist_seed(&sqlite, &rec).await;

            let (failing, fail_flag) = FailingCommitStore::new(Arc::clone(&sqlite));
            let mut world = WorldState::new(1, 1.0, Arc::new(failing), Arc::new(FlatTerrain));
            let (tx, mut rx) = mpsc::channel(64);
            world.handle_join(1, "QuestCap".into(), rec.clone(), false, tx);
            while rx.try_recv().is_ok() {}

            // 1. At MAX_GOLD: quest turn-in fails with GoldCap and changes nothing.
            world.handle_quest_turn_in(1, 1_000_006, "training_grounds".into());
            assert!(matches!(
                rx.try_recv().unwrap(),
                ServerMessage::Error {
                    zone_epoch: None,
                    code: ErrorCode::GoldCap,
                    ..
                }
            ));
            assert_eq!(
                world.players[&1].quests["training_grounds"].status,
                QuestStatus::Ready
            );
            assert_eq!(world.players[&1].assets.gold(), MAX_GOLD);
            assert!(world.players[&1].bag_entries().is_empty());

            // 2. Lower gold below cap, inject commit failure -> BadMessage and nothing changed.
            world.players.get_mut(&1).unwrap().assets.set_gold(100);
            let mut seeded = world.players[&1].to_character_record(1);
            seeded.gold = 100;
            persist_seed(&sqlite, &seeded).await;

            fail_flag.store(true, Ordering::SeqCst);
            world.handle_quest_turn_in(1, 1_000_006, "training_grounds".into());
            assert!(matches!(
                rx.try_recv().unwrap(),
                ServerMessage::Error {
                    zone_epoch: Some(0),
                    code: ErrorCode::PersistenceFailed,
                    ..
                }
            ));
            assert_eq!(
                world.players[&1].quests["training_grounds"].status,
                QuestStatus::Ready
            );
            assert_eq!(world.players[&1].assets.gold(), 100);
            assert!(world.players[&1].bag_entries().is_empty());
            let db = sqlite
                .load_owned_character(rec.account_id, rec.id)
                .await
                .unwrap()
                .unwrap();
            assert_eq!(db.gold, 100);
            assert_eq!(db.quests["training_grounds"].status, QuestStatus::Ready);

            // 3. Clear failure -> turn-in commits and updates both memory and SQLite.
            fail_flag.store(false, Ordering::SeqCst);
            world.handle_quest_turn_in(1, 1_000_006, "training_grounds".into());
            assert_eq!(
                world.players[&1].quests["training_grounds"].status,
                QuestStatus::Completed
            );
            assert!(world.players[&1].assets.gold() > 100);
            let db = sqlite
                .load_owned_character(rec.account_id, rec.id)
                .await
                .unwrap()
                .unwrap();
            assert_eq!(db.gold, world.players[&1].assets.gold());
            assert_eq!(db.quests["training_grounds"].status, QuestStatus::Completed);
        }

        #[tokio::test]
        async fn f0_harvest_and_craft_commit_failure_leaves_memory_and_sqlite_unchanged() {
            let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
            let mut rec = create_test_persisted_character(
                &sqlite,
                "hc@test.invalid",
                "Crafter",
                CharacterClass::Warrior,
            )
            .await;
            let (failing, fail_flag) = FailingCommitStore::new(Arc::clone(&sqlite));
            let mut world = WorldState::new(
                STARTER_ZONE_ID,
                1.0,
                Arc::new(failing),
                Arc::new(HeightmapTerrain::from_zone_1_spec()),
            );

            let (harvest_id, harvest_pos) = world
                .world_objects
                .values()
                .find(|o| o.kind == WorldObjectKind::HarvestNode)
                .map(|o| (o.object_id, o.position))
                .expect("zone 1 harvest node");
            let (station_id, station_pos) = world
                .world_objects
                .values()
                .find(|o| {
                    o.kind == WorldObjectKind::CraftingStation
                        && o.station_kind == Some(STATION_ALCHEMY)
                })
                .map(|o| (o.object_id, o.position))
                .expect("zone 1 alchemy table");

            rec.pos_x = harvest_pos.x;
            rec.pos_z = harvest_pos.z;
            rec.bag = vec![BagSlotEntry {
                slot: 0,
                item_id: "silverleaf_herb".into(),
                quantity: 2,
            }];
            persist_seed(&sqlite, &rec).await;

            let (tx, mut rx) = mpsc::channel(64);
            world.handle_join(1, "Crafter".into(), rec.clone(), false, tx);
            while rx.try_recv().is_ok() {}

            // 1. Harvest commit failure leaves bag and node state ("ready") unchanged.
            fail_flag.store(true, Ordering::SeqCst);
            world.handle_world_object_interact(1, harvest_id);
            assert!(matches!(
                rx.try_recv().unwrap(),
                ServerMessage::Error {
                    zone_epoch: Some(0),
                    code: ErrorCode::PersistenceFailed,
                    ..
                }
            ));
            assert_eq!(world.world_objects[&harvest_id].state, "ready");
            assert_eq!(
                world.players[&1].assets.bag()[0].as_ref().unwrap().quantity,
                2
            );

            // 2. Craft commit failure leaves reagents and bag unchanged.
            world.players.get_mut(&1).unwrap().position = station_pos;
            world.handle_craft_request(1, station_id, "craft_minor_healing_potion".into());
            let mut saw_craft_fail = false;
            while let Ok(msg) = rx.try_recv() {
                if matches!(msg, ServerMessage::CraftResult { success: false, .. }) {
                    saw_craft_fail = true;
                }
            }
            assert!(saw_craft_fail);
            assert_eq!(
                world.players[&1].assets.bag()[0].as_ref().unwrap().item_id,
                "silverleaf_herb"
            );
            assert_eq!(
                world.players[&1].assets.bag()[0].as_ref().unwrap().quantity,
                2
            );
            let db = sqlite
                .load_owned_character(rec.account_id, rec.id)
                .await
                .unwrap()
                .unwrap();
            assert_eq!(db.bag.len(), 1);
            assert_eq!(db.bag[0].item_id, "silverleaf_herb");
            assert_eq!(db.bag[0].quantity, 2);

            // 3. Clear failure -> craft commits and persists.
            fail_flag.store(false, Ordering::SeqCst);
            world.handle_craft_request(1, station_id, "craft_minor_healing_potion".into());
            let db = sqlite
                .load_owned_character(rec.account_id, rec.id)
                .await
                .unwrap()
                .unwrap();
            assert!(db.bag.iter().any(|s| s.item_id == "minor_healing_potion"));
        }

        #[tokio::test]
        async fn f0_item_use_drop_equip_unequip_commit_failure_leaves_state_unchanged() {
            let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
            let mut rec = create_test_persisted_character(
                &sqlite,
                "items@test.invalid",
                "ItemGuard",
                CharacterClass::Warrior,
            )
            .await;
            rec.hp = 50;
            rec.equipment.weapon = Some("iron_broadsword".into());
            rec.bag = vec![
                BagSlotEntry {
                    slot: 0,
                    item_id: "minor_healing_potion".into(),
                    quantity: 2,
                },
                BagSlotEntry {
                    slot: 1,
                    item_id: "boarhide_helm".into(),
                    quantity: 1,
                },
            ];
            persist_seed(&sqlite, &rec).await;

            let (failing, fail_flag) = FailingCommitStore::new(Arc::clone(&sqlite));
            let mut world = WorldState::new(1, 1.0, Arc::new(failing), Arc::new(FlatTerrain));
            let (tx, mut rx) = mpsc::channel(64);
            world.handle_join(1, "ItemGuard".into(), rec.clone(), false, tx);
            while rx.try_recv().is_ok() {}

            fail_flag.store(true, Ordering::SeqCst);

            // ItemUse failure
            world.handle_item_use(1, 0);
            assert_eq!(
                world.players[&1].assets.bag()[0].as_ref().unwrap().quantity,
                2
            );
            assert_eq!(world.players[&1].hp, 50);
            assert_eq!(world.players[&1].consumable_ready_at_tick, 0);

            // ItemDrop failure
            world.handle_item_drop(1, 0);
            assert!(world.players[&1].assets.bag()[0].is_some());

            // ItemEquip failure
            world.handle_item_equip(1, 1);
            assert!(world.players[&1].assets.equipment().head.is_none());
            assert!(world.players[&1].assets.bag()[1].is_some());

            // ItemUnequip failure
            world.handle_item_unequip(1, "weapon".into());
            assert_eq!(
                world.players[&1].assets.equipment().weapon.as_deref(),
                Some("iron_broadsword")
            );

            // SQLite is still identical to seed.
            let db = sqlite
                .load_owned_character(rec.account_id, rec.id)
                .await
                .unwrap()
                .unwrap();
            assert_eq!(db.bag.len(), 2);
            assert_eq!(db.bag[0].quantity, 2);
            assert_eq!(db.equipment.weapon.as_deref(), Some("iron_broadsword"));
            assert!(db.equipment.head.is_none());
        }

        #[tokio::test]
        async fn f0_guild_create_commit_failure_leaves_memory_and_sqlite_unchanged() {
            let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
            let mut rec = create_test_persisted_character(
                &sqlite,
                "gfail@test.invalid",
                "GuildBoss",
                CharacterClass::Warrior,
            )
            .await;
            rec.gold = 250;
            persist_seed(&sqlite, &rec).await;

            let (failing, fail_flag) = FailingCommitStore::new(Arc::clone(&sqlite));
            let mut mgr = ZoneManager::new(
                1.0,
                WorldClockConfig::Synthetic {
                    day_length_secs: 1200.0,
                    start_time_hours: 12.0,
                },
                Arc::new(failing),
                Arc::new(FlatTerrain),
                Arc::new(FlatTerrain),
            );
            let (tx, mut rx) = mpsc::channel(64);
            mgr.handle_join(1, "GuildBoss".into(), rec.clone(), false, tx)
                .await;
            while rx.try_recv().is_ok() {}

            // 1. Injected commit failure leaves gold, guild_id, and SQLite untouched.
            fail_flag.store(true, Ordering::SeqCst);
            mgr.handle_guild_create(1, "Iron Banner".into()).await;
            assert!(matches!(
                rx.try_recv().unwrap(),
                ServerMessage::Error {
                    zone_epoch: None,
                    code: ErrorCode::BadMessage,
                    ..
                }
            ));
            let p = &mgr.zones[&STARTER_ZONE_ID].players[&1];
            assert_eq!(p.assets.gold(), 250);
            assert!(p.guild_id.is_none());
            assert!(sqlite
                .load_guild_for_character(rec.id)
                .await
                .unwrap()
                .is_none());

            // 2. Clear failure -> commits guild + gold deduction atomically.
            fail_flag.store(false, Ordering::SeqCst);
            mgr.handle_guild_create(1, "Iron Banner".into()).await;
            let p = &mgr.zones[&STARTER_ZONE_ID].players[&1];
            assert_eq!(p.assets.gold(), 250 - GUILD_CREATE_COST_GOLD);
            assert!(p.guild_id.is_some());
            assert_eq!(
                sqlite
                    .load_owned_character(rec.account_id, rec.id)
                    .await
                    .unwrap()
                    .unwrap()
                    .gold,
                250 - GUILD_CREATE_COST_GOLD
            );
        }

        #[tokio::test]
        async fn f0_save_barrier_blocks_load_until_final_save_commits() {
            let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
            let mut rec = create_test_persisted_character(
                &sqlite,
                "barrier@test.invalid",
                "BarrierHero",
                CharacterClass::Warrior,
            )
            .await;
            rec.pos_x = 1.0;
            rec.pos_z = 2.0;
            rec.gold = 50;
            persist_seed(&sqlite, &rec).await;

            let (failing, fail_flag) = FailingCommitStore::new(Arc::clone(&sqlite));
            let mut mgr = ZoneManager::new(
                1.0,
                WorldClockConfig::Synthetic {
                    day_length_secs: 1200.0,
                    start_time_hours: 12.0,
                },
                Arc::new(failing),
                Arc::new(FlatTerrain),
                Arc::new(FlatTerrain),
            );
            let (tx, _rx) = mpsc::channel(64);
            let (join_tx, join_rx) = oneshot::channel();
            mgr.handle_command(ZoneCommand::Join {
                entity_id: 1,
                name: "BarrierHero".into(),
                record: Box::new(rec.clone()),
                is_new_character: false,
                outbound: tx,
                reply: join_tx,
            })
            .await;
            join_rx.await.unwrap().unwrap();

            // Mutate live position in memory (simulating movement before disconnect).
            let p = mgr
                .zones
                .get_mut(&STARTER_ZONE_ID)
                .unwrap()
                .players
                .get_mut(&1)
                .unwrap();
            p.position.x = 14.5;
            p.position.z = -9.25;

            // Inject final-save failure during disconnect -> barrier is held.
            fail_flag.store(true, Ordering::SeqCst);
            let (leave_tx, leave_rx) = oneshot::channel();
            mgr.handle_command(ZoneCommand::Leave {
                entity_id: 1,
                reason: DespawnReason::Disconnected,
                reply: Some(leave_tx),
            })
            .await;
            assert!(
                leave_rx.await.unwrap().is_err(),
                "leave must report save failure when final save fails"
            );
            assert!(mgr.save_barriers.contains_key(&rec.id));

            // While failure persists, EnsureSaveBarrierCleared rejects loading stale SQLite state.
            let (bar_tx, bar_rx) = oneshot::channel();
            mgr.handle_command(ZoneCommand::EnsureSaveBarrierCleared {
                character_id: rec.id,
                reply: bar_tx,
            })
            .await;
            assert!(bar_rx.await.unwrap().is_err());

            // A direct Join while the barrier is held is also rejected.
            let (tx2, _rx2) = mpsc::channel(64);
            let (join2_tx, join2_rx) = oneshot::channel();
            mgr.handle_command(ZoneCommand::Join {
                entity_id: 2,
                name: "BarrierHero".into(),
                record: Box::new(rec.clone()),
                is_new_character: false,
                outbound: tx2,
                reply: join2_tx,
            })
            .await;
            assert!(join2_rx.await.unwrap().is_err());

            // Clear injected failure -> EnsureSaveBarrierCleared retries and commits final state!
            fail_flag.store(false, Ordering::SeqCst);
            let (bar2_tx, bar2_rx) = oneshot::channel();
            mgr.handle_command(ZoneCommand::EnsureSaveBarrierCleared {
                character_id: rec.id,
                reply: bar2_tx,
            })
            .await;
            bar2_rx.await.unwrap().unwrap();
            assert!(!mgr.save_barriers.contains_key(&rec.id));

            let loaded = sqlite
                .load_owned_character(rec.account_id, rec.id)
                .await
                .unwrap()
                .unwrap();
            assert!((loaded.pos_x - 14.5).abs() < 1e-4);
            assert!((loaded.pos_z - (-9.25)).abs() < 1e-4);

            // Now Join succeeds with the fresh record.
            let (tx3, _rx3) = mpsc::channel(64);
            let (join3_tx, join3_rx) = oneshot::channel();
            mgr.handle_command(ZoneCommand::Join {
                entity_id: 3,
                name: "BarrierHero".into(),
                record: Box::new(loaded),
                is_new_character: false,
                outbound: tx3,
                reply: join3_tx,
            })
            .await;
            join3_rx.await.unwrap().unwrap();
        }

        #[tokio::test]
        async fn f0_duplicate_live_entity_join_is_rejected() {
            let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
            let rec = create_test_persisted_character(
                &sqlite,
                "dupjoin@test.invalid",
                "DupHero",
                CharacterClass::Warrior,
            )
            .await;

            let mut mgr = ZoneManager::new(
                1.0,
                WorldClockConfig::Synthetic {
                    day_length_secs: 1200.0,
                    start_time_hours: 12.0,
                },
                sqlite,
                Arc::new(FlatTerrain),
                Arc::new(FlatTerrain),
            );
            let (tx1, _rx1) = mpsc::channel(64);
            let (j1_tx, j1_rx) = oneshot::channel();
            mgr.handle_command(ZoneCommand::Join {
                entity_id: 1,
                name: "DupHero".into(),
                record: Box::new(rec.clone()),
                is_new_character: false,
                outbound: tx1,
                reply: j1_tx,
            })
            .await;
            j1_rx.await.unwrap().unwrap();

            // Barrier check fails while character has a live entity.
            let (b_tx, b_rx) = oneshot::channel();
            mgr.handle_command(ZoneCommand::EnsureSaveBarrierCleared {
                character_id: rec.id,
                reply: b_tx,
            })
            .await;
            assert!(b_rx.await.unwrap().is_err());

            // Second Join for the same character_id is rejected.
            let (tx2, _rx2) = mpsc::channel(64);
            let (j2_tx, j2_rx) = oneshot::channel();
            mgr.handle_command(ZoneCommand::Join {
                entity_id: 2,
                name: "DupHero".into(),
                record: Box::new(rec),
                is_new_character: false,
                outbound: tx2,
                reply: j2_tx,
            })
            .await;
            assert!(j2_rx.await.unwrap().is_err());
            assert_eq!(mgr.zones[&STARTER_ZONE_ID].players.len(), 1);
        }

        #[tokio::test]
        async fn f0_party_gold_failed_commit_restores_original_drop_for_single_pickup() {
            for stale in [false, true] {
                let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
                let mut r1 = create_test_persisted_character(
                    &sqlite,
                    "restore1@test.invalid",
                    "RestoreOne",
                    CharacterClass::Warrior,
                )
                .await;
                let mut r2 = create_test_persisted_character(
                    &sqlite,
                    "restore2@test.invalid",
                    "RestoreTwo",
                    CharacterClass::Mage,
                )
                .await;
                r1.gold = 20;
                r2.gold = 10;
                let position = Vec3::new(20.0, 0.0, -18.0);
                r1.pos_x = position.x;
                r1.pos_z = position.z;
                r2.pos_x = position.x;
                r2.pos_z = position.z;
                persist_seed(&sqlite, &r1).await;
                persist_seed(&sqlite, &r2).await;

                let (failing, fail_flag) = FailingCommitStore::new(Arc::clone(&sqlite));
                let mut world = WorldState::new(1, 1.0, Arc::new(failing), Arc::new(FlatTerrain));
                let (tx1, mut rx1) = mpsc::channel(256);
                let (tx2, mut rx2) = mpsc::channel(256);
                world.handle_join(1, "RestoreOne".into(), r1.clone(), false, tx1);
                world.handle_join(2, "RestoreTwo".into(), r2.clone(), false, tx2);
                world.players.get_mut(&1).unwrap().position = position;
                world.players.get_mut(&2).unwrap().position = position;

                let mut parties = PartyManager::new();
                let inv = parties
                    .create_invite(r1.id, "RestoreOne".into(), r2.id, 0)
                    .unwrap();
                parties
                    .respond_invite(r2.id, inv.invite_id, true, true, 0)
                    .unwrap();
                while rx1.try_recv().is_ok() {}
                while rx2.try_recv().is_ok() {}

                // Choose a tick with an odd gold amount so the original drop
                // includes a division remainder.
                let npc = 1_000_001;
                world.tick = (0..10)
                    .find(|tick| {
                        roll_mob_loot(ARCHETYPE_WILD_BOAR, CharacterClass::Warrior, *tick, npc)
                            .unwrap()
                            .0
                            % 2
                            == 1
                    })
                    .unwrap();
                let (gold, items) = roll_mob_loot(
                    ARCHETYPE_WILD_BOAR,
                    CharacterClass::Warrior,
                    world.tick,
                    npc,
                )
                .unwrap();
                assert!(gold > 0);
                assert_eq!(gold % 2, 1);

                if stale {
                    sqlite.test_sql(&format!(
                        "CREATE TRIGGER ignore_stale_party BEFORE UPDATE ON characters
                         WHEN NEW.id = {} BEGIN SELECT RAISE(IGNORE); END;",
                        r2.id
                    ));
                } else {
                    fail_flag.store(true, Ordering::SeqCst);
                }
                world.pending_npc_kills.push(NpcKillRecord {
                    killer_entity_id: 1,
                    npc_entity_id: npc,
                    archetype: ARCHETYPE_WILD_BOAR,
                    position,
                    xp_reward: 0,
                });
                world.drain_pending_kills(Some(&mut parties));

                assert_eq!(world.players[&1].assets.gold(), 20);
                assert_eq!(world.players[&2].assets.gold(), 10);
                assert_eq!(world.loot_drops.len(), 1);
                let drop = world.loot_drops.values().next().unwrap().clone();
                assert_eq!(drop.gold, gold);
                assert_eq!(drop.items, items);
                assert_eq!(drop.position, position);
                assert_eq!(drop.owner_entity_id, 1);
                assert_eq!(
                    drop.exclusive_until_tick,
                    world.tick + LOOT_OWNER_EXCLUSIVITY_TICKS
                );
                assert_eq!(drop.expires_at_tick, world.tick + LOOT_DESPAWN_TICKS);

                for rx in [&mut rx1, &mut rx2] {
                    let mut spawns = 0;
                    while let Ok(msg) = rx.try_recv() {
                        if let ServerMessage::LootSpawn {
                            loot_id,
                            gold: announced,
                            items: announced_items,
                            ..
                        } = msg
                        {
                            spawns += 1;
                            assert_eq!(loot_id, drop.loot_id);
                            assert_eq!(announced, gold);
                            assert_eq!(announced_items, items);
                        }
                    }
                    assert_eq!(spawns, 1);
                }
                let db1 = sqlite
                    .load_owned_character(r1.account_id, r1.id)
                    .await
                    .unwrap()
                    .unwrap();
                let db2 = sqlite
                    .load_owned_character(r2.account_id, r2.id)
                    .await
                    .unwrap()
                    .unwrap();
                assert_eq!(db1.gold, 20);
                assert_eq!(db2.gold, 10);

                // A failed pickup must leave the restored drop intact as well.
                if !stale {
                    world.handle_loot_pickup(1, drop.loot_id);
                    assert_eq!(world.loot_drops.len(), 1);
                    assert_eq!(world.loot_drops[&drop.loot_id].gold, gold);
                    assert_eq!(world.loot_drops[&drop.loot_id].items, items);
                    assert_eq!(world.players[&1].assets.gold(), 20);
                    assert_eq!(world.players[&2].assets.gold(), 10);
                }

                fail_flag.store(false, Ordering::SeqCst);
                if stale {
                    sqlite.test_sql("DROP TRIGGER ignore_stale_party;");
                }
                world.handle_loot_pickup(1, drop.loot_id);
                assert!(world.loot_drops.is_empty());
                assert_eq!(world.players[&1].assets.gold(), 20 + gold);

                // Neither member can collect the same drop a second time.
                world.tick = drop.exclusive_until_tick;
                world.handle_loot_pickup(1, drop.loot_id);
                world.handle_loot_pickup(2, drop.loot_id);
                let db1 = sqlite
                    .load_owned_character(r1.account_id, r1.id)
                    .await
                    .unwrap()
                    .unwrap();
                let db2 = sqlite
                    .load_owned_character(r2.account_id, r2.id)
                    .await
                    .unwrap()
                    .unwrap();
                assert_eq!(world.players[&1].assets.gold(), 20 + gold);
                assert_eq!(world.players[&2].assets.gold(), 10);
                assert_eq!(db1.gold + db2.gold, 30 + gold);
                assert_eq!(db2.gold, 10);
                assert!(!db1.bag.is_empty());
            }
        }

        async fn wait_until_barrier_finished(
            barriers: &crate::zone::save_barrier::SaveBarriers,
            id: i64,
        ) {
            tokio::time::timeout(std::time::Duration::from_secs(2), async {
                while barriers.contains_key(&id) {
                    tokio::time::sleep(std::time::Duration::from_millis(5)).await;
                }
            })
            .await
            .expect("stale final save must release its barrier");
        }

        #[tokio::test]
        async fn f0_stale_final_saves_release_barriers_and_preserve_newer_state() {
            use crate::zone::save_barrier::{final_save_error_level, SaveBarriers};

            let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
            let mut original = create_test_persisted_character(
                &sqlite,
                "stalebarrier@test.invalid",
                "StaleHero",
                CharacterClass::Warrior,
            )
            .await;
            original.gold = 100;
            let current_seq = sqlite.next_save_seq(original.id);
            let mut newer = original.clone();
            newer.gold = 250;
            sqlite.save_seq(newer.clone(), current_seq).await.unwrap();

            let store: Arc<dyn CharacterStore> = sqlite.clone();
            let barriers = SaveBarriers::default();

            // Stored sequence advanced beyond the version held in memory.
            sqlite.test_sql("UPDATE characters SET save_seq = 1000;");
            let newer_result = {
                let seq = sqlite.next_save_seq(original.id);
                let err = sqlite.save_seq(original.clone(), seq).await.unwrap_err();
                assert!(matches!(
                    err,
                    PersistenceError::StaleSave {
                        base_seq: Some(base),
                        stored_seq: Some(1000),
                        ..
                    } if base == current_seq
                ));
                err
            };
            assert_eq!(final_save_error_level(&newer_result), tracing::Level::WARN);

            barriers.start(&store, original.clone());
            wait_until_barrier_finished(&barriers, original.id).await;
            barriers.flush(&store).await;
            assert!(!barriers.contains_key(&original.id));

            // Reloading adopts the stored version. A subsequent synchronous
            // final leave whose storage was rewound must also discard itself.
            sqlite.test_sql("UPDATE characters SET save_seq = 1000;");
            let mut mgr = ZoneManager::new(
                1.0,
                WorldClockConfig::Synthetic {
                    day_length_secs: 1200.0,
                    start_time_hours: 12.0,
                },
                Arc::clone(&store),
                Arc::new(FlatTerrain),
                Arc::new(FlatTerrain),
            );
            let (tx, _rx) = mpsc::channel(64);
            let (join_tx, join_rx) = oneshot::channel();
            mgr.handle_command(ZoneCommand::Join {
                entity_id: 1,
                name: "StaleHero".into(),
                record: Box::new(newer.clone()),
                is_new_character: false,
                outbound: tx,
                reply: join_tx,
            })
            .await;
            join_rx.await.unwrap().unwrap();
            mgr.zones
                .values_mut()
                .find_map(|z| z.players.get_mut(&1))
                .unwrap()
                .assets
                .set_gold(100);

            sqlite.test_sql("UPDATE characters SET save_seq = 0;");
            let (leave_tx, leave_rx) = oneshot::channel();
            mgr.handle_command(ZoneCommand::Leave {
                entity_id: 1,
                reason: DespawnReason::Disconnected,
                reply: Some(leave_tx),
            })
            .await;
            leave_rx.await.unwrap().unwrap();
            assert!(!mgr.save_barriers.contains_key(&original.id));

            mgr.save_barriers.flush(&store).await;
            assert_eq!(
                sqlite
                    .load_owned_character(original.account_id, original.id)
                    .await
                    .unwrap()
                    .unwrap()
                    .gold,
                250
            );
            let storage = PersistenceError::Io(std::io::Error::other("storage unavailable"));
            assert_eq!(final_save_error_level(&storage), tracing::Level::ERROR);
        }

        #[tokio::test]
        async fn f0_storage_failure_keeps_final_save_barrier_until_retry_commits() {
            let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
            let mut rec = create_test_persisted_character(
                &sqlite,
                "retrybarrier@test.invalid",
                "RetryHero",
                CharacterClass::Warrior,
            )
            .await;
            rec.gold = 123;
            let barriers = crate::zone::save_barrier::SaveBarriers::default();
            let store: Arc<dyn CharacterStore> = sqlite.clone();
            sqlite.test_sql(
                "CREATE TRIGGER fail_final BEFORE UPDATE ON characters
                 BEGIN SELECT RAISE(ABORT, 'storage unavailable'); END;",
            );
            barriers.start(&store, rec.clone());
            tokio::time::timeout(std::time::Duration::from_secs(2), async {
                loop {
                    if barriers.ensure_cleared(&store, rec.id).await
                        == Err("pending final save could not be committed")
                    {
                        break;
                    }
                    tokio::time::sleep(std::time::Duration::from_millis(5)).await;
                }
            })
            .await
            .expect("storage failure must retain its barrier");
            assert!(barriers.contains_key(&rec.id));

            sqlite.test_sql("DROP TRIGGER fail_final;");
            barriers.ensure_cleared(&store, rec.id).await.unwrap();
            assert!(!barriers.contains_key(&rec.id));
            assert_eq!(
                sqlite
                    .load_owned_character(rec.account_id, rec.id)
                    .await
                    .unwrap()
                    .unwrap()
                    .gold,
                123
            );
        }

        #[tokio::test]
        async fn f0_stale_commit_first_mutations_leave_memory_and_database_unchanged() {
            let sqlite = Arc::new(SqliteStore::open(":memory:").unwrap());
            let mut rec = create_test_persisted_character(
                &sqlite,
                "stalecommit@test.invalid",
                "StaleCommit",
                CharacterClass::Warrior,
            )
            .await;
            rec.gold = 40;
            rec.pos_x = 10.0;
            rec.pos_z = 10.0;
            persist_seed(&sqlite, &rec).await;
            let mut world = WorldState::new(
                1,
                1.0,
                Arc::clone(&sqlite) as Arc<dyn CharacterStore>,
                Arc::new(FlatTerrain),
            );
            let (tx, mut rx) = mpsc::channel(64);
            world.handle_join(1, "StaleCommit".into(), rec.clone(), false, tx);
            world.players.get_mut(&1).unwrap().position = Vec3::new(10.0, 0.0, 10.0);
            let loot_id = LOOT_ID_BASE + 1;
            world.next_loot_id = loot_id + 1;
            world.loot_drops.insert(
                loot_id,
                WorldLoot {
                    loot_id,
                    owner_entity_id: 1,
                    position: Vec3::new(10.0, 0.0, 10.0),
                    gold: 15,
                    items: vec![],
                    exclusive_until_tick: 1000,
                    expires_at_tick: 5000,
                },
            );
            while rx.try_recv().is_ok() {}

            sqlite.test_sql("UPDATE characters SET save_seq = 1000, gold = 90;");
            world.handle_loot_pickup(1, loot_id);
            assert_eq!(world.players[&1].assets.gold(), 40);
            assert_eq!(world.loot_drops[&loot_id].gold, 15);
            assert!(matches!(
                rx.try_recv().unwrap(),
                ServerMessage::Error {
                    zone_epoch: Some(0),
                    code: ErrorCode::PersistenceFailed,
                    ..
                }
            ));

            let mut proposed = rec.clone();
            proposed.gold = 30;
            assert!(!world.commit_character_mutation(&proposed, "vendor_buy"));
            let seq = sqlite.next_save_seq(rec.id);
            assert!(sqlite
                .commit_guild_create("Stale Guild".into(), proposed.clone(), seq)
                .await
                .is_err());
            let seq = sqlite.next_save_seq(rec.id);
            assert!(!sqlite.commit_characters(&[(proposed, seq)]).unwrap());
            assert!(sqlite
                .load_guild_for_character(rec.id)
                .await
                .unwrap()
                .is_none());
            let db = sqlite
                .load_owned_character(rec.account_id, rec.id)
                .await
                .unwrap()
                .unwrap();
            assert_eq!(db.gold, 90);

            sqlite.test_sql("UPDATE characters SET save_seq = 0, gold = 40;");
            sqlite.reset_save_chain(rec.id).unwrap();
            world.handle_loot_pickup(1, loot_id);
            assert_eq!(world.players[&1].assets.gold(), 55);
            assert!(world.loot_drops.is_empty());
        }
    }

    // ----- M20 #221 walkable borders -----

    async fn border_mgr() -> (ZoneManager, Arc<SqliteCharacterStore>) {
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 12.0,
            },
            store.clone(),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        (mgr, store)
    }

    async fn border_join(
        mgr: &mut ZoneManager,
        store: &Arc<SqliteCharacterStore>,
        entity: u64,
        name: &str,
        zone: u32,
        x: f32,
        z: f32,
    ) -> mpsc::Receiver<ServerMessage> {
        border_join_rec(mgr, store, entity, name, zone, x, z)
            .await
            .0
    }

    async fn border_join_rec(
        mgr: &mut ZoneManager,
        store: &Arc<SqliteCharacterStore>,
        entity: u64,
        name: &str,
        zone: u32,
        x: f32,
        z: f32,
    ) -> (mpsc::Receiver<ServerMessage>, i64, i64) {
        let mut rec = create_test_persisted_character(
            store,
            &format!("{name}@test.invalid"),
            name,
            CharacterClass::Warrior,
        )
        .await;
        rec.zone_id = zone;
        rec.pos_x = x;
        rec.pos_z = z;
        let (tx, rx) = mpsc::channel(4096);
        let ids = (rec.account_id, rec.id);
        mgr.handle_join(entity, name.into(), rec, false, tx).await;
        (rx, ids.0, ids.1)
    }

    fn drain_msgs(rx: &mut mpsc::Receiver<ServerMessage>) -> Vec<ServerMessage> {
        let mut out = Vec::new();
        while let Ok(m) = rx.try_recv() {
            out.push(m);
        }
        out
    }

    async fn walk_steps(
        mgr: &mut ZoneManager,
        entity: u64,
        seq: &mut u32,
        yaw: f32,
        n: usize,
        run: bool,
    ) {
        for _ in 0..n {
            *seq += 1;
            mgr.handle_command(ZoneCommand::MoveInput {
                entity_id: entity,
                input: MoveInputData {
                    seq: *seq,
                    forward: 1,
                    strafe: 0,
                    turn: 0,
                    yaw,
                    run,
                },
            })
            .await;
            mgr.step_tick();
        }
    }

    fn border_transfers(
        msgs: &[ServerMessage],
    ) -> Vec<(String, Option<String>, u64, u32, Vec3, f32)> {
        msgs.iter()
            .filter_map(|m| match m {
                ServerMessage::ZoneTransfer {
                    transfer_reason,
                    link_id,
                    transfer_epoch,
                    to_zone_id,
                    position,
                    yaw,
                    ..
                } => Some((
                    transfer_reason.clone(),
                    link_id.clone(),
                    *transfer_epoch,
                    *to_zone_id,
                    *position,
                    *yaw,
                )),
                _ => None,
            })
            .collect()
    }

    const YAW_POS_X: f32 = -std::f32::consts::FRAC_PI_2;
    const YAW_NEG_X: f32 = std::f32::consts::FRAC_PI_2;
    const YAW_NEG_Z: f32 = 0.0;
    const YAW_POS_Z: f32 = std::f32::consts::PI;

    #[tokio::test]
    async fn m20_221_border_crossing_transfers_with_reason_border_and_continuity() {
        let (mut mgr, store) = border_mgr().await;
        let mut rx = border_join(&mut mgr, &store, 1, "Walker", 1, 96.0, 0.0).await;
        drain_msgs(&mut rx);
        let mut seq = 0;
        // Walk east through the z1_z2 corridor.
        for _ in 0..200 {
            if mgr.entity_zones[&1] != 1 {
                break;
            }
            walk_steps(&mut mgr, 1, &mut seq, YAW_POS_X, 1, false).await;
        }
        assert_eq!(mgr.entity_zones[&1], 2, "walker should reach zone 2");
        let msgs = drain_msgs(&mut rx);
        let transfers = border_transfers(&msgs);
        assert_eq!(transfers.len(), 1, "{transfers:?}");
        let (reason, link, epoch, to, pos, yaw) = transfers[0].clone();
        assert_eq!(reason, "border");
        assert_eq!(link.as_deref(), Some("z1_z2"));
        assert_eq!(epoch, 1);
        assert_eq!(to, 2);
        // World X preserved: zone 2 local x = world - 240. Seam at world 120.
        let world_x = pos.x + 240.0;
        assert!((120.0..120.2).contains(&world_x), "world x {world_x}");
        assert!(pos.z.abs() < 0.01);
        assert!((yaw - YAW_POS_X).abs() < 1e-4, "yaw {yaw}");
        // Destination terrain height.
        let expect_y = HeightmapTerrain::from_zone_2_spec().height_at(pos.x, pos.z);
        assert!((pos.y - expect_y).abs() < 1e-3);
    }

    #[tokio::test]
    async fn m20_221_no_ping_pong_when_standing_past_seam_and_walk_back() {
        let (mut mgr, store) = border_mgr().await;
        let mut rx = border_join(&mut mgr, &store, 1, "Pong", 1, 96.0, 0.0).await;
        let mut seq = 0;
        for _ in 0..200 {
            if mgr.entity_zones[&1] != 1 {
                break;
            }
            walk_steps(&mut mgr, 1, &mut seq, YAW_POS_X, 1, true).await;
        }
        assert_eq!(mgr.entity_zones[&1], 2);
        mgr.handle_command(ZoneCommand::ZoneTransferReady {
            entity_id: 1,
            transfer_epoch: 1,
        })
        .await;
        // Stand still for many ticks: no reverse transfer.
        for _ in 0..40 {
            mgr.step_tick();
        }
        assert_eq!(mgr.entity_zones[&1], 2);
        let msgs = drain_msgs(&mut rx);
        assert_eq!(border_transfers(&msgs).len(), 1);
        // Walk back west: exactly one transfer back to zone 1.
        for _ in 0..200 {
            if mgr.entity_zones[&1] != 2 {
                break;
            }
            walk_steps(&mut mgr, 1, &mut seq, YAW_NEG_X, 1, false).await;
        }
        assert_eq!(mgr.entity_zones[&1], 1);
        let msgs = drain_msgs(&mut rx);
        let t = border_transfers(&msgs);
        assert_eq!(t.len(), 1, "{t:?}");
        assert_eq!(t[0].3, 1);
        assert_eq!(t[0].2, 2);
    }

    #[tokio::test]
    async fn m20_221_loading_gate_blocks_moves_until_matching_ready() {
        let (mut mgr, store) = border_mgr().await;
        let mut rx = border_join(&mut mgr, &store, 1, "Gate", 1, 96.0, 0.0).await;
        let mut seq = 0;
        for _ in 0..200 {
            if mgr.entity_zones[&1] != 1 {
                break;
            }
            walk_steps(&mut mgr, 1, &mut seq, YAW_POS_X, 1, false).await;
        }
        assert_eq!(mgr.entity_zones[&1], 2);
        let before = mgr.zones[&2].players[&1].position;
        drain_msgs(&mut rx);
        // Movement during the gate is not applied.
        walk_steps(&mut mgr, 1, &mut seq, YAW_NEG_X, 10, true).await;
        let during = mgr.zones[&2].players[&1].position;
        assert_eq!(before, during);
        // Interaction during the gate is rejected with zone_loading.
        mgr.handle_command(ZoneCommand::EmoteSit { entity_id: 1 })
            .await;
        let msgs = drain_msgs(&mut rx);
        assert!(
            msgs.iter().any(|m| matches!(
                m,
                ServerMessage::Error {
                    code: ErrorCode::ZoneLoading,
                    ..
                }
            )),
            "{msgs:?}"
        );
        // Stale epoch Ready is ignored.
        mgr.handle_command(ZoneCommand::ZoneTransferReady {
            entity_id: 1,
            transfer_epoch: 0,
        })
        .await;
        assert!(mgr.zones[&2].players[&1].loading_deadline_tick.is_some());
        // Matching Ready opens the gate.
        mgr.handle_command(ZoneCommand::ZoneTransferReady {
            entity_id: 1,
            transfer_epoch: 1,
        })
        .await;
        assert!(mgr.zones[&2].players[&1].loading_deadline_tick.is_none());
        walk_steps(&mut mgr, 1, &mut seq, YAW_POS_X, 3, false).await;
        assert_eq!(mgr.entity_zones[&1], 2);
        let after = mgr.zones[&2].players[&1].position;
        assert!(after.x > during.x, "movement resumes after Ready");
    }

    #[tokio::test]
    async fn m20_221_loading_gate_timeout_and_disconnect_during_gate() {
        let (mut mgr, store) = border_mgr().await;
        let _rx = border_join(&mut mgr, &store, 1, "Timeout", 1, 96.0, 0.0).await;
        let conn = Arc::new(crate::session::SessionConnection::new());
        mgr.connections.insert(1, Arc::clone(&conn));
        let mut seq = 0;
        for _ in 0..200 {
            if mgr.entity_zones[&1] != 1 {
                break;
            }
            walk_steps(&mut mgr, 1, &mut seq, YAW_POS_X, 1, false).await;
        }
        assert_eq!(mgr.entity_zones[&1], 2);
        for _ in 0..599 {
            mgr.step_tick();
        }
        assert!(!conn.is_superseded(), "no disconnect before 30 s");
        for _ in 0..3 {
            mgr.step_tick();
        }
        assert!(conn.is_superseded(), "disconnect after 30 s without Ready");

        // Disconnect during the gate: saved character is in the destination.
        let (mut mgr, store) = border_mgr().await;
        let (_rx, drop_account, drop_char) =
            border_join_rec(&mut mgr, &store, 1, "Drop", 1, 96.0, 0.0).await;
        let mut seq = 0;
        for _ in 0..200 {
            if mgr.entity_zones[&1] != 1 {
                break;
            }
            walk_steps(&mut mgr, 1, &mut seq, YAW_POS_X, 1, false).await;
        }
        assert_eq!(mgr.entity_zones[&1], 2);
        let (tx, rx) = oneshot::channel();
        mgr.handle_command(ZoneCommand::Leave {
            entity_id: 1,
            reason: DespawnReason::Disconnected,
            reply: Some(tx),
        })
        .await;
        let _ = rx.await;
        assert!(!mgr.entity_zones.contains_key(&1));
        use crate::persistence::CharacterStore;
        let saved = store
            .load_owned_character(drop_account, drop_char)
            .await
            .unwrap()
            .unwrap();
        assert_eq!(saved.zone_id, 2, "disconnect during gate keeps destination");
        assert!(
            saved.pos_x < -100.0,
            "saved in destination corridor: {}",
            saved.pos_x
        );
    }

    #[tokio::test]
    async fn m20_221_corridor_sides_block_and_combat_blocks_crossing() {
        let (mut mgr, store) = border_mgr().await;
        let _rx = border_join(&mut mgr, &store, 1, "Side", 1, 104.0, 0.0).await;
        // Place directly in the corridor.
        {
            let z = mgr.zones.get_mut(&1).unwrap();
            let p = z.players.get_mut(&1).unwrap();
            p.position = Vec3::new(104.0, 0.0, 0.0);
        }
        let mut seq = 0;
        walk_steps(&mut mgr, 1, &mut seq, YAW_POS_Z, 40, true).await;
        let p = mgr.zones[&1].players[&1].position;
        assert!(p.z <= 3.6 + 1e-3, "side blocked at {}", p.z);
        assert_eq!(mgr.entity_zones[&1], 1);

        // In combat: crossing is refused.
        let (mut mgr, store) = border_mgr().await;
        let mut rx = border_join(&mut mgr, &store, 1, "Fight", 1, 118.0, 0.0).await;
        {
            let z = mgr.zones.get_mut(&1).unwrap();
            let p = z.players.get_mut(&1).unwrap();
            p.position.x = 119.5;
            p.last_combat_tick = z.tick.max(1);
        }
        drain_msgs(&mut rx);
        let mut seq = 0;
        walk_steps(&mut mgr, 1, &mut seq, YAW_POS_X, 20, false).await;
        assert_eq!(mgr.entity_zones[&1], 1);
        let p = mgr.zones[&1].players[&1].position;
        assert!(p.x < 120.0, "kept in source half: {}", p.x);
        let msgs = drain_msgs(&mut rx);
        assert!(
            border_transfers(&msgs).is_empty(),
            "refused crossing must not send ZoneTransfer"
        );
        assert!(msgs.iter().any(|m| matches!(
            m,
            ServerMessage::WorldSnapshot { entities, .. }
                if entities.iter().any(|e| e.entity_id == 1 && e.position.x < 120.0)
        )));
        assert!(msgs.iter().any(|m| matches!(
            m,
            ServerMessage::Error {
                code: ErrorCode::InCombat,
                ..
            }
        )));
    }

    #[tokio::test]
    async fn m20_221_interest_management_across_border() {
        let (mut mgr, store) = border_mgr().await;
        let mut rx_a = border_join(&mut mgr, &store, 1, "Crosser", 1, 96.0, 0.0).await;
        let mut rx_src = border_join(&mut mgr, &store, 2, "SrcWatch", 1, 97.0, 1.0).await;
        let mut rx_dst = border_join(&mut mgr, &store, 3, "DstWatch", 2, -97.0, 1.0).await;
        drain_msgs(&mut rx_a);
        drain_msgs(&mut rx_src);
        drain_msgs(&mut rx_dst);
        let mut seq = 0;
        for _ in 0..200 {
            if mgr.entity_zones[&1] != 1 {
                break;
            }
            walk_steps(&mut mgr, 1, &mut seq, YAW_POS_X, 1, false).await;
        }
        assert_eq!(mgr.entity_zones[&1], 2);
        let src = drain_msgs(&mut rx_src);
        let dst = drain_msgs(&mut rx_dst);
        let despawns = src
            .iter()
            .filter(|m| {
                matches!(
                    m,
                    ServerMessage::Despawn {
                        entity_id: 1,
                        reason: DespawnReason::ZoneTransfer,
                        ..
                    }
                )
            })
            .count();
        assert_eq!(despawns, 1);
        let spawns = dst
            .iter()
            .filter(|m| matches!(m, ServerMessage::Spawn { entity_id: 1, .. }))
            .count();
        assert_eq!(spawns, 1);
        assert!(!mgr.zones[&1].players.contains_key(&1));
        assert!(mgr.zones[&2].players.contains_key(&1));
    }

    #[tokio::test]
    async fn m20_221_city_roads_both_directions() {
        for (zone, x, z, yaw, dest, link) in [
            (1u32, 35.0f32, -96.0f32, YAW_NEG_Z, 3u32, "z1_z3"),
            (2, -30.0, -96.0, YAW_NEG_Z, 3, "z2_z3"),
            (3, -85.0, 96.0, YAW_POS_Z, 1, "z1_z3"),
            (3, 90.0, 96.0, YAW_POS_Z, 2, "z2_z3"),
        ] {
            let (mut mgr, store) = border_mgr().await;
            let mut rx = border_join(&mut mgr, &store, 1, "City", zone, x, z).await;
            drain_msgs(&mut rx);
            let mut seq = 0;
            for _ in 0..300 {
                if mgr.entity_zones[&1] != zone {
                    break;
                }
                walk_steps(&mut mgr, 1, &mut seq, yaw, 1, true).await;
            }
            assert_eq!(mgr.entity_zones[&1], dest, "from {zone} via {link}");
            let t = border_transfers(&drain_msgs(&mut rx));
            assert_eq!(t.len(), 1, "{link}: {t:?}");
            assert_eq!(t[0].0, "border");
            assert_eq!(t[0].1.as_deref(), Some(link));
        }
    }

    #[tokio::test]
    async fn m20_221_failed_handoff_commit_keeps_source_position() {
        let (mut mgr, store) = border_mgr().await;
        let mut rx = border_join(&mut mgr, &store, 1, "Fail", 1, 118.0, 0.0).await;
        store.test_sql(
            "CREATE TRIGGER fail_border BEFORE UPDATE ON characters
             BEGIN SELECT RAISE(ABORT, 'storage unavailable'); END;",
        );
        drain_msgs(&mut rx);
        let mut seq = 0;
        let mut saw_failure = false;
        for _ in 0..60 {
            walk_steps(&mut mgr, 1, &mut seq, YAW_POS_X, 1, false).await;
            let msgs = drain_msgs(&mut rx);
            if msgs.iter().any(|m| {
                matches!(
                    m,
                    ServerMessage::Error {
                        code: ErrorCode::PersistenceFailed,
                        ..
                    }
                )
            }) {
                saw_failure = true;
                break;
            }
        }
        assert!(saw_failure, "expected persistence_failed");
        assert_eq!(mgr.entity_zones[&1], 1);
        let p = &mgr.zones[&1].players[&1];
        assert!(
            p.position.x < 120.0,
            "kept source position: {}",
            p.position.x
        );
        assert!(p.border_source_pos.is_none());
        store.test_sql("DROP TRIGGER fail_border;");
    }

    fn watcher_events(msgs: &[ServerMessage], player: u64) -> (usize, usize) {
        let spawns = msgs
            .iter()
            .filter(|m| matches!(m, ServerMessage::Spawn { entity_id, .. } if *entity_id == player))
            .count();
        let despawns = msgs
            .iter()
            .filter(
                |m| matches!(m, ServerMessage::Despawn { entity_id, .. } if *entity_id == player),
            )
            .count();
        (spawns, despawns)
    }

    async fn border_watchers(
        mgr: &mut ZoneManager,
        store: &Arc<SqliteCharacterStore>,
        source_zone: u32,
    ) -> (mpsc::Receiver<ServerMessage>, mpsc::Receiver<ServerMessage>) {
        let dest_zone = 3 - source_zone;
        let mut source =
            border_join(mgr, store, 2, "BorderSourceWatch", source_zone, 0.0, 0.0).await;
        let mut dest = border_join(mgr, store, 3, "BorderDestWatch", dest_zone, 0.0, 0.0).await;
        for (zid, eid) in [(source_zone, 2_u64), (dest_zone, 3_u64)] {
            let z = mgr.zones.get_mut(&zid).unwrap();
            let x = if zid == 1 { 119.0 } else { -119.0 };
            let y = z.terrain.height_at(x, 2.0);
            z.players.get_mut(&eid).unwrap().position = Vec3::new(x, y, 2.0);
        }
        assert_eq!(watcher_events(&drain_msgs(&mut source), 1), (1, 0));
        assert_eq!(watcher_events(&drain_msgs(&mut dest), 1), (0, 0));
        (source, dest)
    }

    async fn assert_refused_crossing_at_seam(reason: ErrorCode, mode: &str) {
        for (zone, start, seam, yaw) in [
            (1_u32, 119.98_f32, 120.0_f32, YAW_POS_X),
            (2_u32, -119.98_f32, -120.0_f32, YAW_NEG_X),
        ] {
            let (mut mgr, store) = border_mgr().await;
            let (mut rx, _account, character) =
                border_join_rec(&mut mgr, &store, 1, "Refused", zone, 0.0, 0.0).await;
            let initial;
            {
                let z = mgr.zones.get_mut(&zone).unwrap();
                initial = Vec3::new(start, z.terrain.height_at(start, 0.0), 0.0);
                let p = z.players.get_mut(&1).unwrap();
                p.position = initial;
                p.hp = p.max_hp;
                p.last_combat_tick = 0;
                if mode == "npc" {
                    let hostile = z
                        .npcs
                        .iter()
                        .find(|(_, n)| !n.is_friendly() && n.melee_damage > 0)
                        .map(|(id, _)| *id)
                        .expect("hostile npc");
                    z.npcs.retain(|id, _| *id == hostile);
                    let n = z.npcs.get_mut(&hostile).unwrap();
                    n.position = initial;
                    n.home_position = initial;
                    n.state = EntityState::Alive;
                    n.hp = n.max_hp;
                    n.ai = NpcAiState::Chasing;
                    n.target_id = Some(1);
                    n.next_attack_tick = 0;
                    n.melee_damage = if reason == ErrorCode::Dead {
                        100_000
                    } else {
                        30
                    };
                    n.effects.clear();
                } else {
                    z.npcs.clear();
                    if mode == "combat" {
                        z.tick = z.tick.max(1);
                        z.players.get_mut(&1).unwrap().last_combat_tick = z.tick;
                    }
                }
            }
            let mut watchers = None;
            if mode == "npc" || mode == "economy" {
                mgr.zones.get_mut(&(3 - zone)).unwrap().npcs.clear();
                watchers = Some(border_watchers(&mut mgr, &store, zone).await);
            }
            let economy = (reason == ErrorCode::EconomyConflict)
                .then(|| store.test_economy_in_flight(character));
            drain_msgs(&mut rx);

            if mode == "dead_pending" {
                // A dead player no longer moves. Exercise the final decision
                // for a player who crossed during movement and then died.
                let z = mgr.zones.get_mut(&zone).unwrap();
                let p = z.players.get_mut(&1).unwrap();
                p.border_source_pos = Some(initial);
                p.position.x = if zone == 1 { seam + 0.1 } else { seam - 0.1 };
                p.state = EntityState::Dead;
                p.hp = 0;
                p.respawn_at_tick = z.tick + 10_000;
                z.pending_border_crossings.push(1);
                mgr.step_tick();
            } else {
                let mut seq = 0;
                walk_steps(&mut mgr, 1, &mut seq, yaw, 1, true).await;
            }

            let msgs = drain_msgs(&mut rx);
            assert_eq!(mgr.entity_zones[&1], zone, "{mode}: {msgs:?}");
            let p = &mgr.zones[&zone].players[&1];
            assert_eq!(
                p.position, initial,
                "{mode}: restored to last source position"
            );
            if zone == 1 {
                assert!(p.position.x < seam);
            } else {
                assert!(p.position.x >= seam);
            }
            assert_eq!(p.zone_epoch, 0);
            assert!(p.loading_deadline_tick.is_none());
            assert!(
                msgs.iter()
                    .all(|m| !matches!(m, ServerMessage::ZoneTransfer { .. })),
                "{mode}: refused crossing must not send ZoneTransfer: {msgs:?}"
            );
            assert!(
                msgs.iter()
                    .any(|m| matches!(m, ServerMessage::Error { code, .. } if *code == reason)),
                "{mode}: expected {reason:?}: {msgs:?}"
            );
            let corrections: Vec<Vec3> = msgs
                .iter()
                .filter_map(|m| match m {
                    ServerMessage::WorldSnapshot { entities, .. } => Some(entities),
                    _ => None,
                })
                .flatten()
                .filter(|e| e.entity_id == 1)
                .map(|e| e.position)
                .collect();
            assert_eq!(corrections, vec![initial], "{mode}: normal seam correction");
            if mode == "npc" {
                assert!(
                    msgs.iter().any(|m| matches!(
                        m,
                        ServerMessage::CombatEvent {
                            target_id: 1,
                            kind: CombatEventKind::Damage,
                            ..
                        }
                    )),
                    "NPC must hit the player on the crossing tick"
                );
                assert_eq!(p.last_combat_tick, mgr.zones[&zone].tick);
            }
            if reason == ErrorCode::Dead {
                assert_eq!(p.state, EntityState::Dead);
                assert_eq!(p.hp, 0);
            }
            for (other, z) in &mgr.zones {
                if *other != zone {
                    assert!(!z.players.contains_key(&1));
                }
            }
            if let Some((source, dest)) = watchers.as_mut() {
                let source_msgs = drain_msgs(source);
                let dest_msgs = drain_msgs(dest);
                assert_eq!(
                    watcher_events(&source_msgs, 1),
                    (0, 0),
                    "{mode}: source watcher must see no Spawn or Despawn: {source_msgs:?}"
                );
                assert_eq!(
                    watcher_events(&dest_msgs, 1),
                    (0, 0),
                    "{mode}: destination watcher must see no Spawn or Despawn: {dest_msgs:?}"
                );
            }
            if economy.is_some() {
                drop(economy);
                let mut seq = 1;
                walk_steps(&mut mgr, 1, &mut seq, yaw, 1, true).await;
                assert_ne!(
                    mgr.entity_zones[&1], zone,
                    "crosses after economy commit ends"
                );
                assert_eq!(border_transfers(&drain_msgs(&mut rx)).len(), 1);
                let (source, dest) = watchers.as_mut().unwrap();
                assert_eq!(watcher_events(&drain_msgs(source), 1), (0, 1));
                assert_eq!(watcher_events(&drain_msgs(dest), 1), (1, 0));
            }
        }
    }

    #[tokio::test]
    async fn m20_221_same_tick_npc_hit_refuses_crossing() {
        assert_refused_crossing_at_seam(ErrorCode::InCombat, "npc").await;
    }

    #[tokio::test]
    async fn m20_221_same_tick_npc_kill_keeps_corpse_in_source_zone() {
        assert_refused_crossing_at_seam(ErrorCode::Dead, "npc").await;
    }

    #[tokio::test]
    async fn m20_221_existing_combat_refuses_crossing_in_both_directions() {
        assert_refused_crossing_at_seam(ErrorCode::InCombat, "combat").await;
    }

    #[tokio::test]
    async fn m20_221_dead_pending_crossing_restores_corpse_position() {
        assert_refused_crossing_at_seam(ErrorCode::Dead, "dead_pending").await;
    }

    #[tokio::test]
    async fn m20_221_in_flight_economy_refuses_crossing_until_complete() {
        assert_refused_crossing_at_seam(ErrorCode::EconomyConflict, "economy").await;
    }

    #[tokio::test]
    async fn m20_221_successful_crossing_notifies_watchers_in_both_zones() {
        for (zone, start, yaw) in [
            (1_u32, 119.98_f32, YAW_POS_X),
            (2_u32, -119.98_f32, YAW_NEG_X),
        ] {
            let (mut mgr, store) = border_mgr().await;
            let mut rx = border_join(&mut mgr, &store, 1, "WatcherCrosser", zone, 0.0, 0.0).await;
            for z in mgr.zones.values_mut() {
                z.npcs.clear();
            }
            {
                let z = mgr.zones.get_mut(&zone).unwrap();
                let y = z.terrain.height_at(start, 0.0);
                let p = z.players.get_mut(&1).unwrap();
                p.position = Vec3::new(start, y, 0.0);
                p.last_combat_tick = 0;
            }
            let (mut source, mut dest) = border_watchers(&mut mgr, &store, zone).await;
            drain_msgs(&mut rx);

            let mut seq = 0;
            walk_steps(&mut mgr, 1, &mut seq, yaw, 1, true).await;
            assert_eq!(mgr.entity_zones[&1], 3 - zone);
            assert_eq!(border_transfers(&drain_msgs(&mut rx)).len(), 1);

            let source_msgs = drain_msgs(&mut source);
            let dest_msgs = drain_msgs(&mut dest);
            assert_eq!(watcher_events(&source_msgs, 1), (0, 1), "{source_msgs:?}");
            assert_eq!(watcher_events(&dest_msgs, 1), (1, 0), "{dest_msgs:?}");
            assert!(source_msgs.iter().any(|m| matches!(
                m,
                ServerMessage::Despawn {
                    entity_id: 1,
                    reason: DespawnReason::ZoneTransfer,
                    ..
                }
            )));

            // Staying on the destination side must not send duplicate events.
            mgr.step_tick();
            assert_eq!(watcher_events(&drain_msgs(&mut source), 1), (0, 0));
            assert_eq!(watcher_events(&drain_msgs(&mut dest), 1), (0, 0));
            assert_eq!(mgr.entity_zones[&2], zone);
            assert_eq!(mgr.entity_zones[&3], 3 - zone);
        }
    }

    #[tokio::test]
    async fn m20_221_border_handoff_cancels_trade_for_either_participant() {
        for crossing in [1_u64, 2_u64] {
            for refused in [false, true] {
                let (mut mgr, store) = border_mgr().await;
                let (mut rx1, _, c1) =
                    border_join_rec(&mut mgr, &store, 1, "TraderOne", 1, 0.0, 0.0).await;
                let (mut rx2, _, c2) =
                    border_join_rec(&mut mgr, &store, 2, "TraderTwo", 1, 0.0, 0.0).await;
                let partner = 3 - crossing;
                let trade_id;
                let before;
                {
                    let z = mgr.zones.get_mut(&1).unwrap();
                    z.npcs.clear();
                    for id in [1_u64, 2_u64] {
                        let x = if id == crossing { 119.98 } else { 119.0 };
                        let y = z.terrain.height_at(x, 0.0);
                        let p = z.players.get_mut(&id).unwrap();
                        p.position = Vec3::new(x, y, 0.0);
                        p.assets.set_gold(100);
                        p.last_combat_tick = 0;
                    }
                    z.flush_asset_notifications();
                    z.handle_trade_request(1, 2);
                    trade_id = *z.active_trades.keys().next().expect("trade invitation");
                    z.handle_trade_respond(2, trade_id, true);
                    z.handle_trade_set_offer(1, trade_id, vec![], 10);
                    z.handle_trade_set_offer(2, trade_id, vec![], 20);
                    let revision = z.active_trades[&trade_id].revision;
                    z.handle_trade_confirm(1, trade_id, revision, "border-confirm-a".into());
                    assert!(z.active_trades[&trade_id].confirm_a.is_some());
                    before = [1_u64, 2_u64].map(|id| {
                        let p = &z.players[&id];
                        (
                            p.assets.gold(),
                            p.assets.bag().to_vec(),
                            p.assets.asset_rev(),
                        )
                    });
                }
                drain_msgs(&mut rx1);
                drain_msgs(&mut rx2);
                let character = if crossing == 1 { c1 } else { c2 };
                let guard = refused.then(|| store.test_economy_in_flight(character));
                let mut seq = 0;
                walk_steps(&mut mgr, crossing, &mut seq, YAW_POS_X, 1, true).await;
                let m1 = drain_msgs(&mut rx1);
                let m2 = drain_msgs(&mut rx2);
                let closed = |msgs: &[ServerMessage]| {
                    msgs.iter()
                        .enumerate()
                        .filter_map(|(i, m)| match m {
                            ServerMessage::TradeClosed {
                                zone_epoch,
                                trade_id: id,
                                result,
                                reason,
                            } if *id == trade_id => {
                                Some((i, *zone_epoch, result.clone(), reason.clone()))
                            }
                            _ => None,
                        })
                        .collect::<Vec<_>>()
                };
                let (cross_msgs, partner_msgs) = if crossing == 1 {
                    (&m1, &m2)
                } else {
                    (&m2, &m1)
                };

                if refused {
                    assert_eq!(mgr.entity_zones[&crossing], 1);
                    assert!(border_transfers(cross_msgs).is_empty());
                    assert!(mgr.zones[&1].active_trades.contains_key(&trade_id));
                    assert!(closed(&m1).is_empty() && closed(&m2).is_empty());
                    // The stale/in-flight trade must not settle. The existing
                    // #251 rule resets confirmations instead.
                    let z = mgr.zones.get_mut(&1).unwrap();
                    let revision = z.active_trades[&trade_id].revision;
                    z.handle_trade_confirm(2, trade_id, revision, "border-confirm-b".into());
                    assert!(z.active_trades.contains_key(&trade_id));
                } else {
                    assert_eq!(mgr.entity_zones[&crossing], 2);
                    assert_eq!(mgr.entity_zones[&partner], 1);
                    let transferred = cross_msgs
                        .iter()
                        .position(|m| matches!(m, ServerMessage::ZoneTransfer { .. }))
                        .expect("crossing player receives ZoneTransfer");
                    for msgs in [cross_msgs, partner_msgs] {
                        let c = closed(msgs);
                        assert_eq!(c.len(), 1, "{msgs:?}");
                        assert_eq!(c[0].1, 0, "cancel is sent in the source zone epoch");
                        assert_eq!(c[0].2, "cancelled");
                        assert_eq!(c[0].3.as_deref(), Some("zone_transfer"));
                    }
                    assert!(closed(cross_msgs)[0].0 < transferred);
                    assert!(mgr
                        .zones
                        .values()
                        .all(|z| !z.active_trades.contains_key(&trade_id)));

                    // A late confirmation in either zone cannot settle the trade.
                    for zid in [1_u32, 2_u32] {
                        mgr.zones.get_mut(&zid).unwrap().settle_trade(
                            trade_id,
                            if zid == 2 { crossing } else { partner },
                            "border-late-confirm".into(),
                        );
                    }
                }
                drop(guard);
                for (idx, id) in [1_u64, 2_u64].into_iter().enumerate() {
                    let p = &mgr.zones[&mgr.entity_zones[&id]].players[&id];
                    assert_eq!(
                        (
                            p.assets.gold(),
                            p.assets.bag().to_vec(),
                            p.assets.asset_rev()
                        ),
                        before[idx],
                        "cancelling or refusing transfer must not change assets"
                    );
                }
            }
        }
    }

    #[tokio::test]
    async fn m20_221_dead_player_and_other_edges_do_not_cross() {
        let (mut mgr, store) = border_mgr().await;
        let mut rx = border_join(&mut mgr, &store, 1, "Dead", 1, 119.0, 0.0).await;
        {
            let z = mgr.zones.get_mut(&1).unwrap();
            let p = z.players.get_mut(&1).unwrap();
            p.position.x = 119.5;
            p.state = EntityState::Dead;
            p.respawn_at_tick = z.tick + 10_000;
        }
        let mut seq = 0;
        walk_steps(&mut mgr, 1, &mut seq, YAW_POS_X, 20, true).await;
        assert_eq!(mgr.entity_zones[&1], 1);
        let msgs = drain_msgs(&mut rx);
        assert!(border_transfers(&msgs).is_empty());
        assert!(msgs.iter().any(|m| matches!(
            m,
            ServerMessage::WorldSnapshot { entities, .. }
                if entities.iter().any(|e| e.entity_id == 1 && e.position.x < 120.0)
        )));

        // Walking north at the east edge, away from the corridor, stays in the core.
        let (mut mgr, store) = border_mgr().await;
        let _rx = border_join(&mut mgr, &store, 1, "Edge", 1, 99.0, 40.0).await;
        {
            let z = mgr.zones.get_mut(&1).unwrap();
            z.players.get_mut(&1).unwrap().position.x = 99.0;
            z.players.get_mut(&1).unwrap().position.z = 40.0;
        }
        let mut seq = 0;
        walk_steps(&mut mgr, 1, &mut seq, YAW_POS_X, 60, true).await;
        assert_eq!(mgr.entity_zones[&1], 1);
        let p = mgr.zones[&1].players[&1].position;
        assert!(p.x <= 100.0 + 1e-3, "closed edge at {}", p.x);
    }

    #[tokio::test]
    async fn m20_221_tick_budget_unaffected_by_border_crossings() {
        let (mut mgr, store) = border_mgr().await;
        let mut rxs = Vec::new();
        for i in 0..8u64 {
            rxs.push(border_join(&mut mgr, &store, i + 1, &format!("Tick{i}"), 1, 90.0, 0.0).await);
        }
        let mut seqs = [0u32; 8];
        let mut worst = std::time::Duration::ZERO;
        let mut crossings = 0;
        for step in 0..400 {
            for i in 0..8u64 {
                let zone = mgr.entity_zones[&(i + 1)];
                // Walk back and forth across the seam once the gate is open.
                let yaw = if zone == 1 { YAW_POS_X } else { YAW_NEG_X };
                seqs[i as usize] += 1;
                mgr.handle_command(ZoneCommand::MoveInput {
                    entity_id: i + 1,
                    input: MoveInputData {
                        seq: seqs[i as usize],
                        forward: 1,
                        strafe: 0,
                        turn: 0,
                        yaw,
                        run: true,
                    },
                })
                .await;
                let epoch = mgr.zones[&zone].players[&(i + 1)].zone_epoch;
                if mgr.zones[&zone].players[&(i + 1)]
                    .loading_deadline_tick
                    .is_some()
                {
                    mgr.handle_command(ZoneCommand::ZoneTransferReady {
                        entity_id: i + 1,
                        transfer_epoch: epoch,
                    })
                    .await;
                }
            }
            let before: Vec<u32> = (1..=8).map(|e| mgr.entity_zones[&e]).collect();
            let start = std::time::Instant::now();
            mgr.step_tick();
            worst = worst.max(start.elapsed());
            for e in 1..=8u64 {
                if mgr.entity_zones[&e] != before[(e - 1) as usize] {
                    crossings += 1;
                }
            }
            for rx in rxs.iter_mut() {
                drain_msgs(rx);
            }
            let _ = step;
        }
        assert!(crossings >= 8, "crossings {crossings}");
        assert!(
            worst < std::time::Duration::from_millis(50),
            "worst tick {worst:?}"
        );
    }
}

#[cfg(test)]
mod m20_217_transfer_and_competition_tests {
    use super::*;
    use crate::persistence::SqliteCharacterStore;
    use crate::persistence::{
        CharacterStore, EconomyCharacterWrite, EconomyCommit, EconomyCommitOutcome,
        EconomyLedgerEntry,
    };

    struct TempDb(std::path::PathBuf);
    impl TempDb {
        fn new(label: &str) -> Self {
            let dir = std::env::temp_dir().join(format!(
                "aethervale-217-{label}-{}-{}",
                std::process::id(),
                std::time::SystemTime::now()
                    .duration_since(std::time::UNIX_EPOCH)
                    .unwrap()
                    .as_nanos()
            ));
            std::fs::create_dir_all(&dir).unwrap();
            Self(dir)
        }
        fn path(&self) -> std::path::PathBuf {
            self.0.join("test.db")
        }
        fn conn(&self) -> rusqlite::Connection {
            rusqlite::Connection::open(self.path()).unwrap()
        }
    }
    impl Drop for TempDb {
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.0);
        }
    }

    fn manager(store: &Arc<SqliteCharacterStore>) -> ZoneManager {
        ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 18.5,
            },
            store.clone(),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        )
    }

    async fn create(
        store: &Arc<SqliteCharacterStore>,
        name: &str,
        gold: u32,
        items: u32,
    ) -> CharacterRecord {
        let mut rec = super::tests::create_test_persisted_character(
            store,
            &format!("{}@test.invalid", name.to_lowercase()),
            name,
            CharacterClass::Warrior,
        )
        .await;
        rec.gold = gold;
        rec.bag = if items > 0 {
            vec![BagSlotEntry {
                slot: 0,
                item_id: "wolf_pelt".into(),
                quantity: items,
            }]
        } else {
            vec![]
        };
        rec.zone_id = STARTER_ZONE_ID;
        rec.pos_x = 58.0;
        rec.pos_z = -52.0;
        let seq = store.next_save_seq(rec.id);
        store.save_seq(rec.clone(), seq).await.unwrap();
        store
            .load_owned_character(rec.account_id, rec.id)
            .await
            .unwrap()
            .unwrap()
    }

    fn db_state(db: &TempDb) -> Vec<String> {
        let conn = db.conn();
        let mut out = Vec::new();
        for sql in [
            "SELECT id || ':' || zone_id || ':' || pos_x || ':' || pos_y || ':' || pos_z || ':' || yaw || ':' || gold || ':' || save_seq FROM characters ORDER BY id",
            "SELECT character_id || ':' || slot || ':' || item_id || ':' || quantity FROM character_inventory ORDER BY character_id, slot",
            "SELECT id || ':' || kind FROM economy_operations ORDER BY id",
            "SELECT id || ':' || from_location || ':' || to_location || ':' || asset || ':' || quantity FROM economy_ledger ORDER BY id",
        ] {
            let mut stmt = conn.prepare(sql).unwrap();
            let rows = stmt.query_map([], |r| r.get::<_, String>(0)).unwrap();
            out.push(sql.to_string());
            out.extend(rows.map(|r| r.unwrap()));
        }
        out
    }

    fn drain(rx: &mut mpsc::Receiver<ServerMessage>) -> Vec<ServerMessage> {
        let mut out = Vec::new();
        while let Ok(m) = rx.try_recv() {
            out.push(m);
        }
        out
    }

    #[tokio::test]
    async fn f4_failed_portal_commit_leaves_memory_sqlite_and_player_unchanged() {
        for commit_time in [false, true] {
            let db = TempDb::new("portal-failure");
            let store = Arc::new(SqliteCharacterStore::open(db.path().to_str().unwrap()).unwrap());
            let traveler = create(&store, "Traveler", 75, 2).await;
            let watcher = create(&store, "Watcher", 0, 0).await;
            let mut mgr = manager(&store);
            let (tx1, mut rx1) = mpsc::channel(512);
            let (tx2, mut rx2) = mpsc::channel(512);
            mgr.handle_join(1, traveler.name.clone(), traveler.clone(), false, tx1)
                .await;
            mgr.handle_join(2, watcher.name.clone(), watcher.clone(), false, tx2)
                .await;
            drain(&mut rx1);
            drain(&mut rx2);

            let before_db = db_state(&db);
            let before_player =
                mgr.zones[&STARTER_ZONE_ID].players[&1].to_character_record(STARTER_ZONE_ID);
            let fault = if commit_time {
                "CREATE TABLE fail_parent (id INTEGER PRIMARY KEY);
                 CREATE TABLE fail_child (pid INTEGER REFERENCES fail_parent(id) DEFERRABLE INITIALLY DEFERRED);
                 CREATE TRIGGER fail_portal AFTER UPDATE ON characters
                 WHEN NEW.zone_id <> OLD.zone_id
                 BEGIN INSERT INTO fail_child (pid) VALUES (999); END;"
            } else {
                "CREATE TRIGGER fail_portal BEFORE UPDATE ON characters
                 WHEN NEW.zone_id <> OLD.zone_id
                 BEGIN SELECT RAISE(ABORT, 'injected portal failure'); END;"
            };
            store.test_sql(fault);

            mgr.handle_command(ZoneCommand::PortalUse {
                entity_id: 1,
                portal_id: PORTAL_Z1_TO_Z2.to_string(),
            })
            .await;

            assert_eq!(db_state(&db), before_db, "commit_time={commit_time}");
            assert_eq!(
                store
                    .load_owned_character(traveler.account_id, traveler.id)
                    .await
                    .unwrap()
                    .unwrap(),
                traveler
            );
            assert_eq!(mgr.entity_zones[&1], STARTER_ZONE_ID);
            assert!(!mgr.zones[&ZONE_2_ID].players.contains_key(&1));
            let player = &mgr.zones[&STARTER_ZONE_ID].players[&1];
            assert_eq!(player.to_character_record(STARTER_ZONE_ID), before_player);
            assert_eq!(player.zone_epoch, 0);
            assert!(!mgr.portal_cooldown_until_tick.contains_key(&1));

            let sent = drain(&mut rx1);
            assert_eq!(sent.len(), 1, "{sent:?}");
            assert!(matches!(
                &sent[0],
                ServerMessage::Error {
                    zone_epoch: Some(0),
                    code: ErrorCode::PersistenceFailed,
                    ..
                }
            ));
            let observed = drain(&mut rx2);
            assert!(
                !observed.iter().any(|m| matches!(
                    m,
                    ServerMessage::Despawn { entity_id: 1, .. }
                        | ServerMessage::Spawn { entity_id: 1, .. }
                )),
                "watcher saw a transfer: {observed:?}"
            );

            // Once storage recovers, an immediate retry succeeds.
            store.test_sql("DROP TRIGGER fail_portal;");
            mgr.handle_command(ZoneCommand::PortalUse {
                entity_id: 1,
                portal_id: PORTAL_Z1_TO_Z2.to_string(),
            })
            .await;
            assert_eq!(mgr.entity_zones[&1], ZONE_2_ID);
            assert!(!mgr.zones[&STARTER_ZONE_ID].players.contains_key(&1));
            assert_eq!(mgr.zones[&ZONE_2_ID].players[&1].zone_epoch, 1);
            assert!(drain(&mut rx1).iter().any(|m| matches!(
                m,
                ServerMessage::ZoneTransfer {
                    transfer_epoch: 1,
                    ..
                }
            )));
            let saved = store
                .load_owned_character(traveler.account_id, traveler.id)
                .await
                .unwrap()
                .unwrap();
            assert_eq!(saved.zone_id, ZONE_2_ID);
            assert_eq!(saved.gold, 75);
            assert_eq!(saved.bag, traveler.bag);
        }
    }

    #[tokio::test]
    async fn d1_two_players_competing_for_same_loot_have_exactly_one_winner() {
        for order in [[1_u64, 2_u64], [2_u64, 1_u64]] {
            let db = TempDb::new("loot-race");
            let store = Arc::new(SqliteCharacterStore::open(db.path().to_str().unwrap()).unwrap());
            let a = create(&store, "LooterA", 10, 0).await;
            let b = create(&store, "LooterB", 10, 0).await;
            let mut mgr = manager(&store);
            let (tx1, mut rx1) = mpsc::channel(512);
            let (tx2, mut rx2) = mpsc::channel(512);
            mgr.handle_join(1, a.name.clone(), a.clone(), false, tx1)
                .await;
            mgr.handle_join(2, b.name.clone(), b.clone(), false, tx2)
                .await;
            drain(&mut rx1);
            drain(&mut rx2);

            let loot_id = LOOT_ID_BASE + 1;
            let zone = mgr.zones.get_mut(&STARTER_ZONE_ID).unwrap();
            let position = zone.players[&1].position;
            zone.loot_drops.insert(
                loot_id,
                WorldLoot {
                    loot_id,
                    owner_entity_id: 1,
                    position,
                    gold: 25,
                    items: vec![LootItem {
                        item_id: "wolf_pelt".into(),
                        quantity: 3,
                    }],
                    exclusive_until_tick: 0,
                    expires_at_tick: 5000,
                },
            );

            for entity_id in order {
                mgr.handle_command(ZoneCommand::LootPickup { entity_id, loot_id })
                    .await;
            }

            assert!(!mgr.zones[&STARTER_ZONE_ID]
                .loot_drops
                .contains_key(&loot_id));
            let messages = [drain(&mut rx1), drain(&mut rx2)];
            let mut total_gold = 0;
            let mut total_items = 0;
            for (i, rec) in [&a, &b].iter().enumerate() {
                let entity = (i + 1) as u64;
                let p = &mgr.zones[&STARTER_ZONE_ID].players[&entity];
                let saved = store
                    .load_owned_character(rec.account_id, rec.id)
                    .await
                    .unwrap()
                    .unwrap();
                assert_eq!(p.assets.gold(), saved.gold);
                assert_eq!(p.bag_entries(), saved.bag);
                let syncs = messages[i]
                    .iter()
                    .filter(|m| matches!(m, ServerMessage::InventorySync { .. }))
                    .count();
                if entity == order[0] {
                    assert_eq!(saved.gold, 35);
                    assert_eq!(saved.bag.len(), 1);
                    assert_eq!(saved.bag[0].item_id, "wolf_pelt");
                    assert_eq!(saved.bag[0].quantity, 3);
                    assert_eq!(syncs, 1);
                } else {
                    assert_eq!(saved.gold, 10);
                    assert!(saved.bag.is_empty());
                    assert_eq!(syncs, 0);
                    assert!(messages[i].iter().any(|m| matches!(
                        m,
                        ServerMessage::Error {
                            code: ErrorCode::LootNotFound,
                            ..
                        }
                    )));
                }
                total_gold += saved.gold;
                total_items += saved.bag.iter().map(|s| s.quantity).sum::<u32>();
            }
            assert_eq!(total_gold, 45);
            assert_eq!(total_items, 3);
            let pickups: i64 = db
                .conn()
                .query_row(
                    "SELECT COUNT(*) FROM economy_operations WHERE kind = 'loot_pickup'",
                    [],
                    |r| r.get(0),
                )
                .unwrap();
            assert_eq!(pickups, 1);
        }
    }

    fn transfer_commit(
        store: &SqliteCharacterStore,
        from: &CharacterRecord,
        to: &CharacterRecord,
        request: &str,
        snapshot: (i64, i64),
    ) -> EconomyCommit {
        let mut sender = from.clone();
        let mut receiver = to.clone();
        sender.gold = 0;
        sender.bag.clear();
        receiver.gold += from.gold;
        receiver.bag = from.bag.clone();
        // Both competing transfers are built from the same in-memory snapshot.
        let source_seq = store.next_save_seq_from(sender.id, snapshot.0).unwrap();
        let receiver_seq = store.next_save_seq_from(receiver.id, snapshot.1).unwrap();
        EconomyCommit {
            actor_character_id: Some(from.id),
            request_id: Some(request.to_string()),
            kind: "test_transfer".into(),
            payload: format!("{}", to.id),
            result_json: r#"{"status":"ok"}"#.into(),
            now_unix: 1_700_000_000,
            characters: vec![
                EconomyCharacterWrite {
                    seq: source_seq,
                    base_seq: store
                        .allocated_save_base(sender.id, source_seq)
                        .expect("source base"),
                    record: sender,
                    vendor_stock: None,
                },
                EconomyCharacterWrite {
                    seq: receiver_seq,
                    base_seq: store
                        .allocated_save_base(receiver.id, receiver_seq)
                        .expect("receiver base"),
                    record: receiver,
                    vendor_stock: None,
                },
            ],
            ledger: vec![
                EconomyLedgerEntry {
                    from_location: format!("character:{}", from.id),
                    to_location: format!("character:{}", to.id),
                    asset: "gold".into(),
                    quantity: from.gold,
                },
                EconomyLedgerEntry {
                    from_location: format!("character:{}", from.id),
                    to_location: format!("character:{}", to.id),
                    asset: "item:wolf_pelt".into(),
                    quantity: 1,
                },
            ],
        }
    }

    #[tokio::test]
    async fn d1_ordered_economy_commits_transfer_same_assets_only_once() {
        let db = TempDb::new("commit-order");
        let store = Arc::new(SqliteCharacterStore::open(db.path().to_str().unwrap()).unwrap());
        let source = create(&store, "Source", 50, 1).await;
        let a = create(&store, "ReceiverA", 0, 0).await;
        let b = create(&store, "ReceiverB", 0, 0).await;

        let snapshot = (
            store.current_save_seq(source.id).unwrap(),
            store.current_save_seq(a.id).unwrap(),
        );
        let first = transfer_commit(&store, &source, &a, "transfer-a", snapshot);
        let second = transfer_commit(
            &store,
            &source,
            &b,
            "transfer-b",
            (snapshot.0, store.current_save_seq(b.id).unwrap()),
        );
        assert_eq!(first.characters[0].seq, first.characters[0].base_seq + 1);
        assert_eq!(first.characters[0].seq, second.characters[0].seq);
        assert_eq!(first.characters[0].base_seq, second.characters[0].base_seq);

        let first_outcome = store.commit_economy(&first).unwrap();
        let second_outcome = store.commit_economy(&second).unwrap();
        assert!(
            matches!(first_outcome, EconomyCommitOutcome::Committed { .. }),
            "{first_outcome:?}"
        );
        assert_eq!(second_outcome, EconomyCommitOutcome::StaleSave);

        let saved_source = store
            .load_owned_character(source.account_id, source.id)
            .await
            .unwrap()
            .unwrap();
        assert_eq!(saved_source.gold, 0);
        assert!(saved_source.bag.is_empty());
        let saved_a = store
            .load_owned_character(a.account_id, a.id)
            .await
            .unwrap()
            .unwrap();
        let saved_b = store
            .load_owned_character(b.account_id, b.id)
            .await
            .unwrap()
            .unwrap();
        assert_eq!(saved_a.gold, 50);
        assert_eq!(saved_a.bag, source.bag);
        assert_eq!(saved_b, b);

        let conn = db.conn();
        let ops: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM economy_operations WHERE kind = 'test_transfer'",
                [],
                |r| r.get(0),
            )
            .unwrap();
        let loser: i64 = conn
            .query_row(
                "SELECT COUNT(*) FROM economy_operations WHERE request_id = 'transfer-b'",
                [],
                |r| r.get(0),
            )
            .unwrap();
        assert_eq!(ops, 1);
        assert_eq!(loser, 0);
    }

    #[tokio::test]
    async fn d1_concurrent_economy_commits_transfer_same_assets_only_once() {
        for _ in 0..100 {
            let db = TempDb::new("commit-race");
            let store = Arc::new(SqliteCharacterStore::open(db.path().to_str().unwrap()).unwrap());
            let source = create(&store, "Source", 50, 1).await;
            let a = create(&store, "ReceiverA", 0, 0).await;
            let b = create(&store, "ReceiverB", 0, 0).await;

            // Both commits are built from the same pre-transfer snapshot, so the
            // two commits share the same base.
            // An earlier snapshot of the source is still pending. Both competing
            // transfers are built after it and must wait until it has committed.
            let earlier_seq = store.next_save_seq(source.id);
            let snapshot = (
                store.current_save_seq(source.id).unwrap(),
                store.current_save_seq(a.id).unwrap(),
            );
            let first = transfer_commit(&store, &source, &a, "transfer-a", snapshot);
            let second = transfer_commit(
                &store,
                &source,
                &b,
                "transfer-b",
                (snapshot.0, store.current_save_seq(b.id).unwrap()),
            );
            for commit in [&first, &second] {
                assert_eq!(commit.characters[0].base_seq, earlier_seq);
                assert_eq!(commit.characters[0].seq, earlier_seq + 1);
            }
            let barrier = Arc::new(std::sync::Barrier::new(2));
            let (done_tx, done_rx) = std::sync::mpsc::channel();
            let handles: Vec<_> = [first, second]
                .into_iter()
                .map(|commit| {
                    let store = Arc::clone(&store);
                    let barrier = Arc::clone(&barrier);
                    let done_tx = done_tx.clone();
                    std::thread::spawn(move || {
                        barrier.wait();
                        let outcome = store.commit_economy(&commit).unwrap();
                        done_tx.send(()).unwrap();
                        outcome
                    })
                })
                .collect();
            assert!(done_rx
                .recv_timeout(std::time::Duration::from_millis(2))
                .is_err());
            assert!(store.commit_character(&source, earlier_seq).unwrap());
            let outcomes: Vec<_> = handles.into_iter().map(|h| h.join().unwrap()).collect();

            let winners: Vec<usize> = outcomes
                .iter()
                .enumerate()
                .filter_map(|(i, o)| {
                    matches!(o, EconomyCommitOutcome::Committed { .. }).then_some(i)
                })
                .collect();
            assert_eq!(winners.len(), 1, "{outcomes:?}");
            let winner = winners[0];
            assert_eq!(outcomes[1 - winner], EconomyCommitOutcome::StaleSave);

            drop(store);
            let reopened = SqliteCharacterStore::open(db.path().to_str().unwrap()).unwrap();
            let load = |rec: &CharacterRecord| {
                let (account, id) = (rec.account_id, rec.id);
                reopened.load_owned_character(account, id)
            };
            let saved_source = load(&source).await.unwrap().unwrap();
            assert_eq!(saved_source.gold, 0);
            assert!(saved_source.bag.is_empty());
            for (i, rec) in [&a, &b].iter().enumerate() {
                let saved = load(rec).await.unwrap().unwrap();
                if i == winner {
                    assert_eq!(saved.gold, 50);
                    assert_eq!(saved.bag, source.bag);
                } else {
                    assert_eq!(&saved, *rec);
                }
            }
            let conn = db.conn();
            let ops: i64 = conn
                .query_row(
                    "SELECT COUNT(*) FROM economy_operations WHERE kind = 'test_transfer'",
                    [],
                    |r| r.get(0),
                )
                .unwrap();
            let ledger: i64 = conn
                .query_row("SELECT COUNT(*) FROM economy_ledger", [], |r| r.get(0))
                .unwrap();
            assert_eq!((ops, ledger), (1, 2));
        }
    }
}
