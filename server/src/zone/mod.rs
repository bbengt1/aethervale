//! Isolated Zone Simulation actor (ADR-0001).
//!
//! Owns `WorldState` and the fixed 20 Hz tick loop (`TICK_DT = 0.05 s`).
//! Communicates with the Gateway exclusively through typed bounded channels
//! (`ZoneCommand` in, `ServerMessage` outbound channels out), persists
//! character state asynchronously through `CharacterStore` off the tick loop,
//! and never touches sockets directly.

use crate::config::{current_local_time_hours, WorldClockConfig};
use crate::items::{compute_character_stats, lookup_item, roll_mob_loot, ItemKind};
use crate::persistence::{CharacterRecord, CharacterStore};
use crate::protocol::{
    normalize_yaw, xp_to_next, zone_name, BagSlotEntry, CharacterAppearance, CharacterClass,
    CharacterStats, CombatEventKind, DespawnReason, EntityKind, EntitySnapshot, EntityState,
    EquipSlot, EquipmentLoadout, ErrorCode, LootDespawnReason, LootItem, MoveInputData,
    QuestStatus, ResourceType, ServerMessage, StatusEffectSnapshot, Vec3, ABILITY_ARCANE_BARRAGE,
    ABILITY_ARCANE_BARRIER, ABILITY_BLESSING_OF_LIGHT, ABILITY_FIREBALL, ABILITY_FLASH_HEAL,
    ABILITY_FROST_NOVA, ABILITY_HEROIC_STRIKE, ABILITY_HOLY_BURN, ABILITY_NPC_ATTACK,
    ABILITY_SECOND_WIND, ABILITY_SHIELD_WALL, ABILITY_SMITE, ABILITY_WHIRLWIND,
    ARCHETYPE_ASHEN_STALKER, ARCHETYPE_HOLLOW_RAVAGER, ARCHETYPE_MOSSBACK_GOLEM, ARCHETYPE_PLAYER,
    ARCHETYPE_QUEST_GIVER, ARCHETYPE_TIMBER_WOLF, ARCHETYPE_TRAINING_DUMMY, ARCHETYPE_VENDOR,
    ARCHETYPE_WILD_BOAR, AUTOSAVE_INTERVAL_TICKS, BACKPEDAL_SPEED, BAG_CAPACITY,
    CONSUMABLE_COOLDOWN_TICKS, EFFECT_ARCANE_BARRIER, EFFECT_BLESSED, EFFECT_BURNING,
    EFFECT_FROZEN, EFFECT_SHIELD_WALL, GCD_MS, GCD_TICKS, INTERACT_RANGE, LOOT_DESPAWN_TICKS,
    LOOT_ID_BASE, LOOT_OWNER_EXCLUSIVITY_TICKS, LOOT_PICKUP_RANGE, MAX_RESOURCE,
    MAX_VENDOR_QUANTITY, NPC_AGGRO_RADIUS, NPC_ENTITY_ID_BASE, NPC_LEASH_RADIUS, NPC_LEASH_SPEED,
    NPC_MELEE_RANGE, OUT_OF_COMBAT_DELAY_TICKS, PLAYER_RESPAWN_TICKS, PORTAL_COOLDOWN_TICKS,
    PORTAL_INTERACT_RANGE, PORTAL_Z1_TO_Z2, PORTAL_Z2_TO_Z1, REGEN_INTERVAL_TICKS, RUN_SPEED,
    SPAWN_OFFSET_MAX_RADIUS, STARTER_ZONE_ID, TICK_DT, TICK_INTERVAL_MS,
    TRAINING_DUMMY_REGEN_DELAY_TICKS, WALK_SPEED, WORLD_TIME_SYNC_INTERVAL_TICKS, ZONE_2_ID,
    ZONE_MAX_X, ZONE_MAX_Z, ZONE_MIN_X, ZONE_MIN_Z,
};
use crate::quests::{
    build_quest_sync_entries, build_vendor_catalog_items_for_zone, lookup_quest,
    lookup_vendor_item_for_zone, PersistedQuestState, QuestObjectiveKind, QUEST_CATALOG,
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
    Join {
        entity_id: u64,
        name: String,
        record: Box<CharacterRecord>,
        is_new_character: bool,
        outbound: mpsc::Sender<ServerMessage>,
        reply: oneshot::Sender<()>,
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
    },
    VendorSell {
        entity_id: u64,
        npc_entity_id: u64,
        bag_slot: u8,
        quantity: u32,
    },
    PortalUse {
        entity_id: u64,
        portal_id: String,
    },
    Chat {
        entity_id: u64,
        text: String,
    },
    Leave {
        entity_id: u64,
        reason: DespawnReason,
        reply: Option<oneshot::Sender<Option<CharacterRecord>>>,
    },
}

/// Cloneable handle used by the Gateway to talk to a Zone worker.
#[derive(Clone)]
pub struct ZoneHandle {
    zone_id: u32,
    tx: mpsc::Sender<ZoneCommand>,
    current_tick: Arc<AtomicU64>,
}

impl ZoneHandle {
    pub fn zone_id(&self) -> u32 {
        self.zone_id
    }

    pub fn current_tick(&self) -> u64 {
        self.current_tick.load(Ordering::Relaxed)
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
        reply_rx.await.map_err(|_| "zone join reply dropped")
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
    ) {
        if self
            .tx
            .send(ZoneCommand::VendorBuy {
                entity_id,
                npc_entity_id,
                item_id,
                quantity,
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
    ) {
        if self
            .tx
            .send(ZoneCommand::VendorSell {
                entity_id,
                npc_entity_id,
                bag_slot,
                quantity,
            })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward VendorSell: zone closed");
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

    pub async fn send_chat(&self, entity_id: u64, text: String) {
        if self
            .tx
            .send(ZoneCommand::Chat { entity_id, text })
            .await
            .is_err()
        {
            warn!(entity_id, "failed to forward Chat: zone closed");
        }
    }

    pub async fn leave(&self, entity_id: u64, reason: DespawnReason) {
        let _ = self
            .tx
            .send(ZoneCommand::Leave {
                entity_id,
                reason,
                reply: None,
            })
            .await;
    }

    /// Removes the player from the zone and returns their final `CharacterRecord`
    /// so the caller can `await store.save(...)` off the 20 Hz tick loop before
    /// refreshing the character select roster.
    pub async fn leave_and_take_record(
        &self,
        entity_id: u64,
        reason: DespawnReason,
    ) -> Option<CharacterRecord> {
        let (reply_tx, reply_rx) = oneshot::channel();
        self.tx
            .send(ZoneCommand::Leave {
                entity_id,
                reason,
                reply: Some(reply_tx),
            })
            .await
            .ok()?;
        reply_rx.await.ok().flatten()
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
    fn to_spawn_message(&self) -> ServerMessage {
        ServerMessage::LootSpawn {
            loot_id: self.loot_id,
            owner_entity_id: self.owner_entity_id,
            position: self.position,
            gold: self.gold,
            items: self.items.clone(),
        }
    }
}

/// Maximum number of queued `MoveInput` frames buffered per player (150 ms jitter buffer at 20 Hz).
const MAX_PENDING_MOVE_INPUTS: usize = 3;
/// Maximum number of queued `MoveInput` frames simulated in a single 50 ms server tick
/// to absorb TCP/Wi-Fi packet coalescing without rubber-banding.
const MAX_MOVE_INPUTS_PER_TICK: usize = 3;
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
    target_id: Option<u64>,
    last_processed_seq: u32,
    pending_inputs: VecDeque<MoveInputData>,
    move_credits: u8,
    move_input_overflowed: bool,
    recent_move_step_ticks: VecDeque<u64>,
    cooldowns: HashMap<&'static str, u64>,
    gcd_ready_at_tick: u64,
    effects: Vec<ActiveEffect>,
    gold: u32,
    bag: [Option<BagSlot>; BAG_CAPACITY],
    equipment: EquipmentLoadout,
    quests: BTreeMap<String, PersistedQuestState>,
    bonus_hp: u32,
    bonus_power: u32,
    bonus_armor: u32,
    consumable_ready_at_tick: u64,
    last_combat_tick: u64,
    respawn_at_tick: u64,
    dirty: bool,
    outbound: mpsc::Sender<ServerMessage>,
}

impl ZonePlayer {
    fn bag_entries(&self) -> Vec<BagSlotEntry> {
        self.bag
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
        let stats = compute_character_stats(self.class_id, self.level, &self.equipment);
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
            gold: self.gold,
            bag_capacity: BAG_CAPACITY as u8,
            bag: self.bag_entries(),
            equipment: self.equipment.clone(),
            stats: self.stats(),
        });
    }

    fn send_quest_sync(&self) {
        let _ = self.outbound.try_send(ServerMessage::QuestSync {
            quests: build_quest_sync_entries(&self.quests),
        });
    }

    /// Atomic dry-run check verifying whether all `(item_id, quantity)` pairs fit
    /// into the player's bag without mutating `self.bag`.
    fn can_fit_items(&self, items: &[(&str, u32)]) -> bool {
        let mut simulated = self.bag.clone();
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

    /// Adds `quantity` of `item_id` into the player's bag (stacking onto existing
    /// matching stacks first, then placing into the lowest empty slots).
    /// Returns the remaining quantity that could not fit.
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
            gold: self.gold,
            bag: self.bag_entries(),
            equipment: self.equipment.clone(),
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
            target_id: self.target_id,
            effects: self.effects.iter().map(ActiveEffect::to_snapshot).collect(),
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
}

impl ZoneNpc {
    fn is_friendly(&self) -> bool {
        self.archetype == ARCHETYPE_QUEST_GIVER || self.archetype == ARCHETYPE_VENDOR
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
            target_id: self.target_id,
            effects: self.effects.iter().map(ActiveEffect::to_snapshot).collect(),
        }
    }

    fn to_spawn_message(&self) -> ServerMessage {
        ServerMessage::Spawn {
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
        },
    ];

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

    position.x = (position.x + dir_x * step).clamp(ZONE_MIN_X, ZONE_MAX_X);
    position.z = (position.z + dir_z * step).clamp(ZONE_MIN_Z, ZONE_MAX_Z);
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
        },
    ];

    specs.into_iter().map(|n| (n.entity_id, n)).collect()
}

fn build_zone_npcs(
    zone_id: u32,
    respawn_scale: f32,
    terrain: &dyn TerrainSampler,
) -> BTreeMap<u64, ZoneNpc> {
    match zone_id {
        ZONE_2_ID => build_zone_2_npcs(respawn_scale, terrain),
        _ => build_starter_npcs(respawn_scale, terrain),
    }
}

/// Authoritative in-memory world state for a single zone.
struct WorldState {
    zone_id: u32,
    tick: u64,
    player_respawn_ticks: u64,
    players: BTreeMap<u64, ZonePlayer>,
    npcs: BTreeMap<u64, ZoneNpc>,
    loot_drops: BTreeMap<u64, WorldLoot>,
    next_loot_id: u64,
    store: Arc<dyn CharacterStore>,
    terrain: Arc<dyn TerrainSampler>,
}

impl WorldState {
    fn new(
        zone_id: u32,
        respawn_scale: f32,
        store: Arc<dyn CharacterStore>,
        terrain: Arc<dyn TerrainSampler>,
    ) -> Self {
        let npcs = build_zone_npcs(zone_id, respawn_scale, terrain.as_ref());
        Self {
            zone_id,
            tick: 0,
            player_respawn_ticks: scale_ticks(PLAYER_RESPAWN_TICKS, respawn_scale),
            players: BTreeMap::new(),
            npcs,
            loot_drops: BTreeMap::new(),
            next_loot_id: LOOT_ID_BASE + 1,
            store,
            terrain,
        }
    }

    fn spawn_save(&self, record: CharacterRecord) {
        let store = Arc::clone(&self.store);
        tokio::spawn(async move {
            if let Err(err) = store.save(record).await {
                warn!("failed to persist character record: {err}");
            }
        });
    }

    fn broadcast(&self, msg: &ServerMessage) {
        for player in self.players.values() {
            let _ = player.outbound.try_send(msg.clone());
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

        // 2. Send Spawn for every existing player to the newcomer.
        for existing in self.players.values() {
            let _ = outbound.try_send(ServerMessage::Spawn {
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
                equipment: Some(existing.equipment.clone()),
            });
        }

        // 3. Send Spawn for every zone NPC to the newcomer.
        for npc in self.npcs.values() {
            let _ = outbound.try_send(npc.to_spawn_message());
        }

        // 3b. Send LootSpawn for every active world loot drop to the newcomer.
        for drop in self.loot_drops.values() {
            let _ = outbound.try_send(drop.to_spawn_message());
        }

        // 4. Broadcast newcomer's Spawn to all existing players.
        let newcomer_spawn = ServerMessage::Spawn {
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
                target_id: None,
                last_processed_seq: 0,
                pending_inputs: VecDeque::with_capacity(MAX_PENDING_MOVE_INPUTS),
                move_credits: MOVE_CREDIT_SCALE,
                move_input_overflowed: false,
                recent_move_step_ticks: VecDeque::with_capacity(MAX_MOVE_STEPS_PER_WINDOW),
                cooldowns: HashMap::new(),
                gcd_ready_at_tick: 0,
                effects: Vec::new(),
                gold,
                bag,
                equipment,
                quests: record.quests,
                bonus_hp: stats.bonus_hp,
                bonus_power: stats.bonus_power,
                bonus_armor: stats.bonus_armor,
                consumable_ready_at_tick: 0,
                last_combat_tick: 0,
                respawn_at_tick: 0,
                dirty: is_new_character,
                outbound,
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
            player.dirty = true;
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
                server_tick: self.tick,
                source_id,
                target_id: npc_id,
                ability_id: String::new(),
                kind: CombatEventKind::Death,
                amount: 0,
                target_hp: 0,
                target_max_hp,
            });

            if killed_xp > 0 {
                self.award_xp(source_id, killed_xp);
            }
            if let Some((archetype, position)) = killed_loot_info {
                self.spawn_loot_for_npc(archetype, position, source_id, npc_id);
            }
            self.advance_quests(source_id, QuestObjectiveKind::KillNpc, npc_archetype);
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

    fn handle_ability_use(&mut self, entity_id: u64, ability_id: String, target_id: Option<u64>) {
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
                            target.dirty = true;
                            (target.hp, target.max_hp)
                        };
                        self.broadcast(&ServerMessage::CombatEvent {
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
            player.dirty = true;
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
                player.dirty = false;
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
                            player.dirty = true;
                            events.push(ServerMessage::CombatEvent {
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
        let msg = drop.to_spawn_message();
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
                loot_id,
                reason: LootDespawnReason::Expired,
            });
        }
    }

    /// Handles `LootPickup` (`protocol/messages.md` v0.5):
    /// `caster_dead` -> `loot_not_found` -> `not_loot_owner` -> `out_of_range`.
    fn handle_loot_pickup(&mut self, entity_id: u64, loot_id: u64) {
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

        // Transfer gold and as many items as fit into the 16-slot bag.
        let mut remaining_items: Vec<LootItem> = Vec::new();
        let mut any_transferred = false;
        let mut drop = self.loot_drops.remove(&loot_id).unwrap();

        if let Some(player) = self.players.get_mut(&entity_id) {
            if drop.gold > 0 {
                player.gold = player.gold.saturating_add(drop.gold);
                drop.gold = 0;
                any_transferred = true;
            }

            for item in drop.items.drain(..) {
                let leftover = player.try_add_item(&item.item_id, item.quantity);
                if leftover < item.quantity {
                    any_transferred = true;
                }
                if leftover > 0 {
                    remaining_items.push(LootItem {
                        item_id: item.item_id,
                        quantity: leftover,
                    });
                }
            }

            if any_transferred {
                player.dirty = true;
                player.send_inventory_sync();
            }
        }

        if remaining_items.is_empty() && drop.gold == 0 {
            self.broadcast(&ServerMessage::LootDespawn {
                loot_id,
                reason: LootDespawnReason::Looted,
            });
        } else {
            drop.items = remaining_items;
            self.loot_drops.insert(loot_id, drop);
            let _ = outbound.try_send(ServerMessage::error(
                ErrorCode::InventoryFull,
                "bag is full; remaining loot stays on the ground",
            ));
        }
    }

    /// Handles `ItemEquip` (`protocol/messages.md` v0.5):
    /// `caster_dead` -> `bad_message` -> `empty_slot` -> `cannot_equip`.
    fn handle_item_equip(&mut self, entity_id: u64, bag_slot: u8) {
        let Some(player) = self.players.get_mut(&entity_id) else {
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

        let Some(slot_entry) = player.bag[idx].as_ref() else {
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

        // Atomically swap any currently equipped item back into `bag_slot`.
        let new_item_id = def.id.to_string();
        let previous = player.equipment.set(equip_slot, Some(new_item_id.clone()));
        let equipment_changed = previous.as_deref() != Some(new_item_id.as_str());
        player.bag[idx] = previous.map(|prev_id| BagSlot {
            item_id: prev_id,
            quantity: 1,
        });
        player.recompute_stats();
        player.dirty = true;
        player.send_inventory_sync();
        let updated_equipment = player.equipment.clone();

        if equipment_changed {
            self.broadcast_equipment_update(entity_id, updated_equipment);
        }
    }

    fn broadcast_equipment_update(&self, entity_id: u64, equipment: EquipmentLoadout) {
        let msg = ServerMessage::EquipmentUpdate {
            entity_id,
            equipment,
            server_tick: self.tick,
        };
        for (&other_id, other) in &self.players {
            if other_id != entity_id {
                let _ = other.outbound.try_send(msg.clone());
            }
        }
    }

    /// Handles `ItemUnequip` (`protocol/messages.md` v0.5):
    /// `caster_dead` -> `bad_message` -> `empty_slot` -> `inventory_full`.
    fn handle_item_unequip(&mut self, entity_id: u64, equip_slot_raw: String) {
        let Some(player) = self.players.get_mut(&entity_id) else {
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

        if player.equipment.get(equip_slot).is_none() {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::EmptySlot,
                format!("equipment slot '{}' is empty", equip_slot.as_str()),
            ));
            return;
        }

        let Some(empty_idx) = player.bag.iter().position(Option::is_none) else {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::InventoryFull,
                "bag is full; cannot unequip item",
            ));
            return;
        };

        let removed_id = player.equipment.set(equip_slot, None).unwrap();
        player.bag[empty_idx] = Some(BagSlot {
            item_id: removed_id,
            quantity: 1,
        });
        player.recompute_stats();
        player.dirty = true;
        player.send_inventory_sync();
        let updated_equipment = player.equipment.clone();

        self.broadcast_equipment_update(entity_id, updated_equipment);
    }

    /// Handles `ItemUse` (`protocol/messages.md` v0.5):
    /// `caster_dead` -> `bad_message` -> `empty_slot` -> `cannot_use_item` -> `on_cooldown`.
    fn handle_item_use(&mut self, entity_id: u64, bag_slot: u8) {
        let mut heal_event: Option<ServerMessage> = None;

        {
            let Some(player) = self.players.get_mut(&entity_id) else {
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

            let Some(slot_entry) = player.bag[idx].as_ref() else {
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

            // Consume 1 unit and set 5 s consumable cooldown.
            let should_clear = if let Some(entry) = player.bag[idx].as_mut() {
                entry.quantity = entry.quantity.saturating_sub(1);
                entry.quantity == 0
            } else {
                false
            };
            if should_clear {
                player.bag[idx] = None;
            }
            player.consumable_ready_at_tick = self.tick + CONSUMABLE_COOLDOWN_TICKS;

            if def.heal_hp > 0 {
                player.hp = (player.hp + def.heal_hp).min(player.max_hp);
                heal_event = Some(ServerMessage::CombatEvent {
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
                player.resource = (player.resource + def.restore_mana).min(player.max_resource);
            }

            player.dirty = true;
            player.send_inventory_sync();
        }

        if let Some(ev) = heal_event {
            self.broadcast(&ev);
        }
    }

    /// Handles `ItemDrop` (`protocol/messages.md` v0.5):
    /// `caster_dead` -> `bad_message` -> `empty_slot`.
    fn handle_item_drop(&mut self, entity_id: u64, bag_slot: u8) {
        let Some(player) = self.players.get_mut(&entity_id) else {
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

        if player.bag[idx].is_none() {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::EmptySlot,
                format!("bag slot {bag_slot} is empty"),
            ));
            return;
        }

        player.bag[idx] = None;
        player.dirty = true;
        player.send_inventory_sync();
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
                player.dirty = false;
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
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::CasterDead,
                "cannot interact with NPCs while dead",
            ));
            return Err(());
        }
        let Some(npc) = self.npcs.get(&npc_entity_id) else {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::InvalidTarget,
                "NPC not found",
            ));
            return Err(());
        };
        if npc.state != EntityState::Alive || npc.archetype != expected_archetype {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::InvalidTarget,
                format!("target NPC is not a {expected_archetype}"),
            ));
            return Err(());
        }
        let dx = player.position.x - npc.position.x;
        let dz = player.position.z - npc.position.z;
        if dx * dx + dz * dz > INTERACT_RANGE * INTERACT_RANGE {
            let dist = (dx * dx + dz * dz).sqrt();
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::OutOfRange,
                format!("NPC is out of range ({dist:.2} m > {INTERACT_RANGE:.2} m)"),
            ));
            return Err(());
        }
        Ok(npc.name)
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
            player.dirty = false;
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
            player.dirty = false;
        }
        if let Some(rec) = save_record {
            self.spawn_save(rec);
        }
    }

    /// Handles `QuestTurnIn` (`protocol/messages.md` v0.6):
    /// `caster_dead` -> `invalid_target` -> `out_of_range` -> `quest_not_found` -> `quest_not_ready` -> `inventory_full`.
    fn handle_quest_turn_in(&mut self, entity_id: u64, npc_entity_id: u64, quest_id: String) {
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

        // Atomic validation before mutating quest status, XP, gold, or bag.
        {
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
        }

        // Apply quest completion, gold, items, and XP atomically.
        let mut save_record = None;
        if let Some(player) = self.players.get_mut(&entity_id) {
            player.quests.insert(
                def.id.to_string(),
                PersistedQuestState {
                    quest_id: def.id.to_string(),
                    status: QuestStatus::Completed,
                    progress: def.required,
                },
            );
            for &(item_id, qty) in def.reward_items {
                let rem = player.try_add_item(item_id, qty);
                debug_assert_eq!(rem, 0, "can_fit_items guaranteed space");
            }
            player.gold = player.gold.saturating_add(def.reward_gold);

            // Award XP inline so ProgressionUpdate -> InventorySync -> QuestSync arrive in spec order.
            player.xp = player.xp.saturating_add(def.reward_xp);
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
            save_record = Some(player.to_character_record(self.zone_id));
            player.dirty = false;
        }
        if let Some(rec) = save_record {
            self.spawn_save(rec);
        }
    }

    /// Handles `VendorCatalogRequest` (`protocol/messages.md` v0.6):
    /// `caster_dead` -> `invalid_target` -> `out_of_range`.
    fn handle_vendor_catalog_request(&self, entity_id: u64, npc_entity_id: u64) {
        let Ok(npc_name) =
            self.validate_npc_interaction(entity_id, npc_entity_id, ARCHETYPE_VENDOR)
        else {
            return;
        };
        if let Some(player) = self.players.get(&entity_id) {
            let _ = player.outbound.try_send(ServerMessage::VendorCatalog {
                npc_entity_id,
                npc_name: npc_name.to_string(),
                items: build_vendor_catalog_items_for_zone(self.zone_id),
            });
        }
    }

    /// Handles `VendorBuy` (`protocol/messages.md` v0.6):
    /// `caster_dead` -> `invalid_target` -> `out_of_range` -> `bad_message` -> `unknown_item` -> `insufficient_gold` -> `inventory_full`.
    fn handle_vendor_buy(
        &mut self,
        entity_id: u64,
        npc_entity_id: u64,
        item_id: String,
        quantity: u32,
    ) {
        if self
            .validate_npc_interaction(entity_id, npc_entity_id, ARCHETYPE_VENDOR)
            .is_err()
        {
            return;
        }

        if quantity == 0 || quantity > MAX_VENDOR_QUANTITY {
            if let Some(player) = self.players.get(&entity_id) {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::BadMessage,
                    format!("quantity must be 1..={MAX_VENDOR_QUANTITY}"),
                ));
            }
            return;
        }

        let Some(stock) = lookup_vendor_item_for_zone(self.zone_id, &item_id) else {
            if let Some(player) = self.players.get(&entity_id) {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::UnknownItem,
                    format!("vendor does not sell '{item_id}'"),
                ));
            }
            return;
        };

        let Some(item_def) = lookup_item(stock.item_id) else {
            return;
        };
        if quantity > item_def.max_stack {
            if let Some(player) = self.players.get(&entity_id) {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::BadMessage,
                    format!(
                        "quantity {quantity} exceeds max stack {} for '{}'",
                        item_def.max_stack, stock.item_id
                    ),
                ));
            }
            return;
        }

        let total_cost = (stock.buy_price as u64).saturating_mul(quantity as u64);
        let mut save_record = None;
        if let Some(player) = self.players.get_mut(&entity_id) {
            if (player.gold as u64) < total_cost {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::InsufficientGold,
                    format!("need {total_cost} gold, have {}", player.gold),
                ));
                return;
            }
            if !player.can_fit_items(&[(stock.item_id, quantity)]) {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::InventoryFull,
                    "not enough bag space for vendor purchase",
                ));
                return;
            }
            player.gold -= total_cost as u32;
            let rem = player.try_add_item(stock.item_id, quantity);
            debug_assert_eq!(rem, 0, "can_fit_items guaranteed space");
            player.send_inventory_sync();
            save_record = Some(player.to_character_record(self.zone_id));
            player.dirty = false;
        }
        if let Some(rec) = save_record {
            self.spawn_save(rec);
        }
    }

    /// Handles `VendorSell` (`protocol/messages.md` v0.6):
    /// `caster_dead` -> `invalid_target` -> `out_of_range` -> `bad_message` -> `empty_slot` -> `bad_message`.
    fn handle_vendor_sell(
        &mut self,
        entity_id: u64,
        npc_entity_id: u64,
        bag_slot: u8,
        quantity: u32,
    ) {
        if self
            .validate_npc_interaction(entity_id, npc_entity_id, ARCHETYPE_VENDOR)
            .is_err()
        {
            return;
        }

        let idx = bag_slot as usize;
        if idx >= BAG_CAPACITY || quantity == 0 || quantity > MAX_VENDOR_QUANTITY {
            if let Some(player) = self.players.get(&entity_id) {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::BadMessage,
                    "invalid bag_slot or quantity for VendorSell",
                ));
            }
            return;
        }

        let mut save_record = None;
        if let Some(player) = self.players.get_mut(&entity_id) {
            let Some(slot) = player.bag[idx].as_mut() else {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::EmptySlot,
                    format!("bag slot {bag_slot} is empty"),
                ));
                return;
            };
            if quantity > slot.quantity {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::BadMessage,
                    format!(
                        "cannot sell {quantity} from bag slot {bag_slot} (only {} present)",
                        slot.quantity
                    ),
                ));
                return;
            }
            let sell_value = lookup_item(&slot.item_id)
                .map(|d| d.sell_value)
                .unwrap_or(0);
            let credit = sell_value.saturating_mul(quantity);
            slot.quantity -= quantity;
            if slot.quantity == 0 {
                player.bag[idx] = None;
            }
            player.gold = player.gold.saturating_add(credit);
            player.send_inventory_sync();
            save_record = Some(player.to_character_record(self.zone_id));
            player.dirty = false;
        }
        if let Some(rec) = save_record {
            self.spawn_save(rec);
        }
    }

    fn handle_chat(&self, entity_id: u64, text: String) {
        let Some(sender) = self.players.get(&entity_id) else {
            return;
        };
        let broadcast = ServerMessage::ChatBroadcast {
            channel: "zone".to_string(),
            from_entity_id: sender.entity_id,
            from_name: sender.name.clone(),
            text,
            server_tick: self.tick,
        };
        self.broadcast(&broadcast);
    }

    fn handle_leave(
        &mut self,
        entity_id: u64,
        reason: DespawnReason,
        spawn_async_save: bool,
    ) -> Option<CharacterRecord> {
        if let Some(player) = self.players.remove(&entity_id) {
            let record = player.to_character_record(self.zone_id);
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

            let despawn = ServerMessage::Despawn { entity_id, reason };
            self.broadcast(&despawn);
            return Some(record);
        }
        None
    }

    fn step_npcs(&mut self) {
        let mut events: Vec<ServerMessage> = Vec::new();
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
                        events.push(ServerMessage::CombatEvent {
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
                    npc.speed = 0.0;
                    npc.target_id = None;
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
                            npc.speed = step_towards(
                                &mut npc.position,
                                target_pos,
                                npc.move_speed * TICK_DT,
                                NPC_MELEE_RANGE * 0.9,
                                self.terrain.as_ref(),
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
                                player.dirty = true;
                                let p_hp = player.hp;
                                let p_max_hp = player.max_hp;

                                events.push(ServerMessage::CombatEvent {
                                    server_tick: tick,
                                    source_id: npc_entity_id,
                                    target_id: target_pid,
                                    ability_id: ABILITY_NPC_ATTACK.to_string(),
                                    kind: CombatEventKind::Damage,
                                    amount: dmg,
                                    target_hp: p_hp,
                                    target_max_hp: p_max_hp,
                                });

                                if player.hp == 0 {
                                    player.state = EntityState::Dead;
                                    player.speed = 0.0;
                                    player.pending_inputs.clear();
                                    player.move_input_overflowed = false;
                                    player.effects.clear();
                                    player.respawn_at_tick = tick + player_respawn_ticks;
                                    events.push(ServerMessage::CombatEvent {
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
                    if dist <= step {
                        npc.position = npc.home_position;
                        npc.speed = 0.0;
                        npc.hp = npc.max_hp;
                        npc.ai = NpcAiState::Idle;
                    } else {
                        npc.yaw = yaw_towards(npc.position, npc.home_position);
                        npc.speed = step_towards(
                            &mut npc.position,
                            npc.home_position,
                            step,
                            0.0,
                            self.terrain.as_ref(),
                        );
                    }
                }
            }
        }

        for ev in events {
            self.broadcast(&ev);
        }
    }

    fn step_tick(&mut self) {
        self.tick += 1;
        let tick = self.tick;
        let mut respawn_events: Vec<ServerMessage> = Vec::new();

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
                    player.yaw = 0.0;
                    player.hp = player.max_hp;
                    player.resource = player.class_id.starting_resource();
                    player.effects.clear();
                    player.state = EntityState::Alive;
                    player.dirty = true;
                    respawn_events.push(ServerMessage::CombatEvent {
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

            let mut steps_this_tick = 0usize;
            while steps_this_tick < MAX_MOVE_INPUTS_PER_TICK
                && player.move_credits >= MOVE_CREDIT_SCALE
                && player.recent_move_step_ticks.len() < MAX_MOVE_STEPS_PER_WINDOW
            {
                let Some(input) = player.pending_inputs.pop_front() else {
                    break;
                };
                let prev_pos = player.position;
                let prev_yaw = player.yaw;
                step_movement_on_terrain(
                    &mut player.position,
                    &mut player.yaw,
                    &mut player.speed,
                    &input,
                    self.terrain.as_ref(),
                );
                player.last_processed_seq = input.seq;
                player.move_credits -= MOVE_CREDIT_SCALE;
                player.recent_move_step_ticks.push_back(tick);
                steps_this_tick += 1;
                if player.position != prev_pos || (player.yaw - prev_yaw).abs() > 1e-4 {
                    player.dirty = true;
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
                player.dirty = true;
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

        for ev in respawn_events {
            self.broadcast(&ev);
        }

        // 2. Step active status effects (HoTs, DoTs, buffs, roots).
        self.step_status_effects();

        // 3. Step NPC AI, combat, leashing, and respawns.
        self.step_npcs();

        // 3b. Expire unlooted world loot drops.
        self.step_loot_drops();

        // 3. Periodic 30-second autosave for dirty characters (non-blocking).
        #[allow(clippy::manual_is_multiple_of)]
        if tick % AUTOSAVE_INTERVAL_TICKS == 0 {
            let mut to_save = Vec::new();
            for player in self.players.values_mut() {
                if player.dirty {
                    to_save.push(player.to_character_record(self.zone_id));
                    player.dirty = false;
                }
            }
            for rec in to_save {
                self.spawn_save(rec);
            }
        }

        // 4. Broadcast WorldSnapshot to every connected player.
        if self.players.is_empty() {
            return;
        }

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
        player.dirty = false;

        let rec = player.to_character_record(self.zone_id);
        self.spawn_save(rec);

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
        });
        let _ = player.outbound.try_send(ServerMessage::WorldTimeSync {
            time_of_day_hours: world_time_hours,
            day_length_seconds,
            server_tick: self.tick,
        });

        // 2. Send Spawn for every existing player in destination zone.
        for existing in self.players.values() {
            let _ = player.outbound.try_send(ServerMessage::Spawn {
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
                equipment: Some(existing.equipment.clone()),
            });
        }

        // 3. Send Spawn for every NPC in destination zone.
        for npc in self.npcs.values() {
            let _ = player.outbound.try_send(npc.to_spawn_message());
        }

        // 4. Send LootSpawn for every active loot drop in destination zone.
        for drop in self.loot_drops.values() {
            let _ = player.outbound.try_send(drop.to_spawn_message());
        }

        // 5. Confirm InventorySync and QuestSync after transfer (ADR-0015).
        player.send_inventory_sync();
        player.send_quest_sync();

        // 6. Broadcast transferring player's Spawn to existing players in destination zone.
        let newcomer_spawn = ServerMessage::Spawn {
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
            equipment: Some(player.equipment.clone()),
        };
        self.broadcast(&newcomer_spawn);

        self.players.insert(player.entity_id, player);
    }

    /// Flushes all active player records synchronously on graceful server shutdown.
    async fn flush_all_on_shutdown(&mut self) {
        for player in self.players.values() {
            let rec = player.to_character_record(self.zone_id);
            if let Err(err) = self.store.save(rec).await {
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
        tx,
        current_tick,
    };

    let task = tokio::spawn(async move {
        let mut world = WorldState::new(zone_id, respawn_scale, store, terrain);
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
                        world.flush_all_on_shutdown().await;
                        info!(zone_id, tick = world.tick, "zone simulation shutting down");
                        break;
                    }
                }
                Some(cmd) = rx.recv() => {
                    match cmd {
                        ZoneCommand::Join { entity_id, name, record, is_new_character, outbound, reply } => {
                            debug!(zone_id, entity_id, %name, "player joined zone");
                            world.handle_join(entity_id, name, *record, is_new_character, outbound);
                            let _ = reply.send(());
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
                        } => {
                            world.handle_vendor_buy(entity_id, npc_entity_id, item_id, quantity);
                        }
                        ZoneCommand::VendorSell {
                            entity_id,
                            npc_entity_id,
                            bag_slot,
                            quantity,
                        } => {
                            world.handle_vendor_sell(entity_id, npc_entity_id, bag_slot, quantity);
                        }
                        ZoneCommand::PortalUse { entity_id, .. } => {
                            if let Some(player) = world.players.get(&entity_id) {
                                let _ = player.outbound.try_send(ServerMessage::error(
                                    ErrorCode::InvalidPortal,
                                    "portals require multi-zone manager",
                                ));
                            }
                        }
                        ZoneCommand::Chat { entity_id, text } => {
                            world.handle_chat(entity_id, text);
                        }
                        ZoneCommand::Leave {
                            entity_id,
                            reason,
                            reply,
                        } => {
                            debug!(zone_id, entity_id, ?reason, "player left zone");
                            let spawn_save = reply.is_none();
                            let rec = world.handle_leave(entity_id, reason, spawn_save);
                            if let Some(tx) = reply {
                                let _ = tx.send(rec);
                            }
                        }
                    }
                }
                _ = interval.tick() => {
                    world.step_tick();
                    tick_counter.store(world.tick, Ordering::Relaxed);
                }
            }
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
];

fn lookup_portal(from_zone_id: u32, portal_id: &str) -> Option<&'static PortalDef> {
    PORTALS
        .iter()
        .find(|p| p.from_zone_id == from_zone_id && p.portal_id == portal_id)
}

/// Multi-zone authoritative coordinator (ADR-0015, Phase 14A).
///
/// Owns `zone_id -> WorldState` for all active zones (Zone 1: *Aethervale
/// Starter Valley*, Zone 2: *Ashenwood Hollow*), enforces strict per-zone
/// broadcast isolation, handles atomic bidirectional portal transfers, and
/// ticks the shared 24-hour `world_time_hours` clock.
struct ZoneManager {
    zones: BTreeMap<u32, WorldState>,
    entity_zones: HashMap<u64, u32>,
    portal_cooldown_until_tick: HashMap<u64, u64>,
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
        let mut zones = BTreeMap::new();
        zones.insert(
            STARTER_ZONE_ID,
            WorldState::new(
                STARTER_ZONE_ID,
                respawn_scale,
                Arc::clone(&store),
                zone_1_terrain,
            ),
        );
        zones.insert(
            ZONE_2_ID,
            WorldState::new(ZONE_2_ID, respawn_scale, store, zone_2_terrain),
        );
        Self {
            zones,
            entity_zones: HashMap::new(),
            portal_cooldown_until_tick: HashMap::new(),
            tick: 0,
            world_clock,
            world_time_hours: world_clock.initial_time_hours(),
            day_length_seconds: world_clock.day_length_secs(),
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
            self.entity_zones.insert(entity_id, target_zone_id);
        }
    }

    fn handle_portal_use(&mut self, entity_id: u64, portal_id: String) {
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
            );
            self.entity_zones.insert(entity_id, portal.to_zone_id);
            self.portal_cooldown_until_tick
                .insert(entity_id, self.tick + PORTAL_COOLDOWN_TICKS);
            debug!(
                entity_id,
                from_zone_id,
                to_zone_id = portal.to_zone_id,
                portal_id = portal.portal_id,
                "player transferred across zones"
            );
        }
    }

    fn handle_command(&mut self, cmd: ZoneCommand) {
        match cmd {
            ZoneCommand::Join {
                entity_id,
                name,
                record,
                is_new_character,
                outbound,
                reply,
            } => {
                debug!(
                    zone_id = record.zone_id,
                    entity_id,
                    %name,
                    "player joined zone manager"
                );
                self.handle_join(entity_id, name, *record, is_new_character, outbound);
                let _ = reply.send(());
            }
            ZoneCommand::PortalUse {
                entity_id,
                portal_id,
            } => {
                self.handle_portal_use(entity_id, portal_id);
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
                        z.handle_ability_use(entity_id, ability_id, target_id);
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
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_vendor_buy(entity_id, npc_entity_id, item_id, quantity);
                    }
                }
            }
            ZoneCommand::VendorSell {
                entity_id,
                npc_entity_id,
                bag_slot,
                quantity,
            } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get_mut(&zid) {
                        z.handle_vendor_sell(entity_id, npc_entity_id, bag_slot, quantity);
                    }
                }
            }
            ZoneCommand::Chat { entity_id, text } => {
                if let Some(&zid) = self.entity_zones.get(&entity_id) {
                    if let Some(z) = self.zones.get(&zid) {
                        z.handle_chat(entity_id, text);
                    }
                }
            }
            ZoneCommand::Leave {
                entity_id,
                reason,
                reply,
            } => {
                self.portal_cooldown_until_tick.remove(&entity_id);
                let rec = if let Some(zid) = self.entity_zones.remove(&entity_id) {
                    debug!(zone_id = zid, entity_id, ?reason, "player left zone");
                    let spawn_save = reply.is_none();
                    self.zones
                        .get_mut(&zid)
                        .and_then(|z| z.handle_leave(entity_id, reason, spawn_save))
                } else {
                    None
                };
                if let Some(tx) = reply {
                    let _ = tx.send(rec);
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

    fn step_tick(&mut self) {
        self.tick += 1;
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

        for zone in self.zones.values_mut() {
            zone.step_tick();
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
    }

    async fn flush_all_on_shutdown(&mut self) {
        for zone in self.zones.values_mut() {
            zone.flush_all_on_shutdown().await;
        }
    }
}

/// Spawns the multi-zone 20 Hz `ZoneManager` actor (Zone 1 + Zone 2) and returns its `ZoneHandle`.
pub fn spawn_zone_manager(
    respawn_scale: f32,
    world_clock: WorldClockConfig,
    store: Arc<dyn CharacterStore>,
    mut shutdown_rx: watch::Receiver<bool>,
) -> (ZoneHandle, tokio::task::JoinHandle<()>) {
    let (tx, mut rx) = mpsc::channel::<ZoneCommand>(1024);
    let current_tick = Arc::new(AtomicU64::new(0));
    let tick_counter = Arc::clone(&current_tick);

    let handle = ZoneHandle {
        zone_id: STARTER_ZONE_ID,
        tx,
        current_tick,
    };

    let task = tokio::spawn(async move {
        let z1_terrain: Arc<dyn TerrainSampler> = Arc::new(HeightmapTerrain::from_zone_1_spec());
        let z2_terrain: Arc<dyn TerrainSampler> = Arc::new(HeightmapTerrain::from_zone_2_spec());
        let mut manager = ZoneManager::new(
            respawn_scale,
            world_clock,
            store,
            z1_terrain,
            z2_terrain,
        );
        let mut interval = tokio::time::interval(Duration::from_millis(TICK_INTERVAL_MS));
        interval.set_missed_tick_behavior(MissedTickBehavior::Skip);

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
                    manager.handle_command(cmd);
                }
                _ = interval.tick() => {
                    manager.step_tick();
                    tick_counter.store(manager.tick, Ordering::Relaxed);
                }
            }
        }
    });

    (handle, task)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::persistence::SqliteCharacterStore;
    use std::f32::consts::FRAC_PI_2;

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
        assert_eq!(npcs.len(), 8);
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
                code: ErrorCode::UnknownAbility,
                ..
            }
        ));

        // 2. Removed M2-M4 ability ID returns unknown_ability.
        world.handle_ability_use(1, "melee_strike".to_string(), Some(1_000_000));
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                code: ErrorCode::UnknownAbility,
                ..
            }
        ));

        // 3. Insufficient resource (0 Rage < 30 Rage for whirlwind).
        world.handle_ability_use(1, ABILITY_WHIRLWIND.to_string(), None);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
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
        let store: Arc<dyn CharacterStore> =
            Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);

        let (tx1, mut rx1) = mpsc::channel(128);
        let mut rec1 = CharacterRecord::new_starter(
            1,
            1,
            "Killer".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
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
        let mut rec2 = CharacterRecord::new_starter(
            2,
            2,
            "Bystander".to_string(),
            CharacterClass::Mage,
            CharacterAppearance::default(),
        );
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
                code: ErrorCode::OutOfRange,
                ..
            }
        ));

        // Move killer back in range and loot everything.
        world.players.get_mut(&1).unwrap().position.z = -19.0;
        world.handle_loot_pickup(1, loot_id);
        assert!(world.loot_drops.is_empty());
        assert!(world.players[&1].gold > 0);
        assert!(!world.players[&1].bag_entries().is_empty());

        let mut saw_sync = false;
        let mut saw_despawn = false;
        while let Ok(msg) = rx1.try_recv() {
            match msg {
                ServerMessage::InventorySync { gold, .. } if gold > 0 => saw_sync = true,
                ServerMessage::LootDespawn {
                    loot_id: id,
                    reason: LootDespawnReason::Looted,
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
        let gold_before = world.players[&1].gold;
        for slot in &mut world.players.get_mut(&1).unwrap().bag {
            *slot = Some(BagSlot {
                item_id: "iron_broadsword".to_string(),
                quantity: 1,
            });
        }
        while rx1.try_recv().is_ok() {}
        world.handle_loot_pickup(1, full_loot_id);
        assert!(world.players[&1].gold > gold_before);
        assert!(world.loot_drops.contains_key(&full_loot_id));
        let mut saw_full = false;
        while let Ok(msg) = rx1.try_recv() {
            if matches!(
                msg,
                ServerMessage::Error {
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
            } if id == full_loot_id
        ));
    }

    #[tokio::test]
    async fn m7_equipment_stat_scaling_and_consumables() {
        let store: Arc<dyn CharacterStore> =
            Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);

        let (tx, mut rx) = mpsc::channel(128);
        let mut rec = CharacterRecord::new_starter(
            1,
            1,
            "GearTank".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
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
                code: ErrorCode::InvalidTarget,
                ..
            }
        ));
    }

    #[tokio::test]
    async fn m10_quest_lifecycle_inventory_full_guard_and_abandon() {
        let store: Arc<dyn CharacterStore> =
            Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);

        let (tx, mut rx) = mpsc::channel(128);
        let mut rec = CharacterRecord::new_starter(
            1,
            1,
            "QuestHero".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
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
            for slot in &mut p.bag {
                *slot = Some(BagSlot {
                    item_id: "iron_broadsword".to_string(),
                    quantity: 1,
                });
            }
        }
        world.handle_quest_turn_in(1, 1_000_006, "training_grounds".to_string());
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                code: ErrorCode::InventoryFull,
                ..
            }
        ));
        // Quest must remain ready, gold and XP untouched.
        assert_eq!(
            world.players[&1].quests["training_grounds"].status,
            QuestStatus::Ready
        );
        assert_eq!(world.players[&1].gold, 0);
        assert_eq!(world.players[&1].xp, 0);

        // Free one bag slot and turn in -> ProgressionUpdate, InventorySync, QuestSync(completed).
        world.players.get_mut(&1).unwrap().bag[0] = None;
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
            world.players[&1].bag[0].as_ref().unwrap().item_id,
            "minor_healing_potion"
        );
        assert_eq!(world.players[&1].bag[0].as_ref().unwrap().quantity, 2);

        // Duplicate turn-in -> quest_not_ready; re-accept -> quest_not_available.
        world.handle_quest_turn_in(1, 1_000_006, "training_grounds".to_string());
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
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
        let store: Arc<dyn CharacterStore> =
            Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);

        let (tx, mut rx) = mpsc::channel(64);
        let mut rec = CharacterRecord::new_starter(
            1,
            1,
            "MerchantTest".to_string(),
            CharacterClass::Mage,
            CharacterAppearance::default(),
        );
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
            } => {
                assert_eq!(npc_entity_id, 1_000_007);
                assert_eq!(npc_name, "Merchant Mara");
                assert_eq!(items.len(), 6);
            }
            other => panic!("expected VendorCatalog, got {other:?}"),
        }

        // Sell 2 of 3 wolf_pelts (4g each = +8g -> 28g).
        world.handle_vendor_sell(1, 1_000_007, 0, 2);
        match rx.try_recv().unwrap() {
            ServerMessage::InventorySync { gold, bag, .. } => {
                assert_eq!(gold, 28);
                assert_eq!(bag.len(), 1);
                assert_eq!(bag[0].quantity, 1);
            }
            other => panic!("expected InventorySync, got {other:?}"),
        }

        // Over-selling slot 0 (qty 2 > 1 remaining) -> bad_message.
        world.handle_vendor_sell(1, 1_000_007, 0, 2);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                code: ErrorCode::BadMessage,
                ..
            }
        ));

        // Selling empty slot 5 -> empty_slot.
        world.handle_vendor_sell(1, 1_000_007, 5, 1);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                code: ErrorCode::EmptySlot,
                ..
            }
        ));

        // Buy 2 minor_healing_potion (8g each = 16g -> 12g remaining).
        world.handle_vendor_buy(1, 1_000_007, "minor_healing_potion".to_string(), 2);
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
        world.handle_vendor_buy(1, 1_000_007, "iron_broadsword".to_string(), 1);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                code: ErrorCode::InsufficientGold,
                ..
            }
        ));

        // Buy unknown item -> unknown_item.
        world.handle_vendor_buy(1, 1_000_007, "wolf_pelt".to_string(), 1);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                code: ErrorCode::UnknownItem,
                ..
            }
        ));

        // Buy 2 iron_broadsword (max_stack 1) -> bad_message.
        world.handle_vendor_buy(1, 1_000_007, "iron_broadsword".to_string(), 2);
        assert!(matches!(
            rx.try_recv().unwrap(),
            ServerMessage::Error {
                code: ErrorCode::BadMessage,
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
        let store: Arc<dyn CharacterStore> =
            Arc::new(crate::persistence::SqliteStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> = Arc::new(FlatTerrain);
        let mut world = WorldState::new(1, 1.0, store, terrain);
        world.tick = 42;

        // Player 1 joins already wearing a sword and carrying a helm + duplicate sword in bag.
        let (tx1, mut rx1) = mpsc::channel(128);
        let mut rec1 = CharacterRecord::new_starter(
            1,
            1,
            "WarriorOne".to_string(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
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
        assert_eq!(npcs.len(), 8);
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
        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Synthetic {
                day_length_secs: 1200.0,
                start_time_hours: 18.5,
            },
            Arc::new(SqliteCharacterStore::open(":memory:").unwrap()),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );

        let (tx1, mut rx1) = mpsc::channel(256);
        let (tx2, mut rx2) = mpsc::channel(256);

        let mut r1 = CharacterRecord::new_starter(
            1,
            1,
            "Traveler".into(),
            CharacterClass::Warrior,
            CharacterAppearance::default(),
        );
        r1.pos_x = 58.0;
        r1.pos_z = -52.0;
        let mut r2 = CharacterRecord::new_starter(
            2,
            2,
            "Watcher".into(),
            CharacterClass::Mage,
            CharacterAppearance::default(),
        );
        r2.pos_x = 0.0;
        r2.pos_z = 0.0;

        mgr.handle_join(1, "Traveler".into(), r1, false, tx1);
        mgr.handle_join(2, "Watcher".into(), r2, false, tx2);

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
        mgr.handle_portal_use(1, PORTAL_Z2_TO_Z1.to_string());
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
                code: ErrorCode::InvalidPortal,
                ..
            }
        ));

        // Out of range from Watcher -> OutOfRange.
        mgr.handle_portal_use(2, PORTAL_Z1_TO_Z2.to_string());
        assert!(matches!(
            rx2.try_recv().unwrap(),
            ServerMessage::Error {
                code: ErrorCode::OutOfRange,
                ..
            }
        ));

        // Valid transfer Zone 1 -> Zone 2.
        mgr.handle_portal_use(1, PORTAL_Z1_TO_Z2.to_string());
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
                    reason: DespawnReason::ZoneTransfer
                }
            ) {
                watcher_saw_despawn = true;
            }
        }
        assert!(watcher_saw_despawn);

        // Chat isolation: Traveler in Zone 2 chats; Watcher in Zone 1 must NOT receive it.
        mgr.handle_command(ZoneCommand::Chat {
            entity_id: 1,
            text: "hello ashenwood".into(),
        });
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
        mgr.handle_portal_use(1, PORTAL_Z2_TO_Z1.to_string());
        assert!(matches!(
            rx1.try_recv().unwrap(),
            ServerMessage::Error {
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

        mgr.handle_portal_use(1, PORTAL_Z2_TO_Z1.to_string());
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

    #[test]
    fn m14_world_time_clock_advances_and_emits_periodic_sync() {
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
        mgr.handle_join(1, "ClockWatcher".into(), rec, false, tx);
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

    #[test]
    fn m14_realtime_world_clock_tracks_server_local_time() {
        let mut mgr = ZoneManager::new(
            1.0,
            WorldClockConfig::Realtime,
            Arc::new(SqliteCharacterStore::open(":memory:").unwrap()),
            Arc::new(HeightmapTerrain::from_zone_1_spec()),
            Arc::new(HeightmapTerrain::from_zone_2_spec()),
        );
        assert!(
            (mgr.day_length_seconds - crate::protocol::REALTIME_DAY_LENGTH_SECS).abs() < 1e-3
        );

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
        mgr.handle_join(1, "RealtimeWatcher".into(), rec, false, tx);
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
}
