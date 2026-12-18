//! Isolated Zone Simulation actor (ADR-0001).
//!
//! Owns `WorldState` and the fixed 20 Hz tick loop (`TICK_DT = 0.05 s`).
//! Communicates with the Gateway exclusively through typed bounded channels
//! (`ZoneCommand` in, `ServerMessage` outbound channels out), persists
//! character state asynchronously through `CharacterStore` off the tick loop,
//! and never touches sockets directly.

use crate::persistence::{CharacterRecord, CharacterStore};
use crate::protocol::{
    max_hp_for_level, normalize_yaw, xp_to_next, CharacterAppearance, CombatEventKind,
    DespawnReason, EntityKind, EntitySnapshot, EntityState, ErrorCode, MoveInputData,
    ServerMessage, Vec3, ABILITY_ARCANE_BOLT, ABILITY_MELEE_STRIKE, ABILITY_MEND,
    ABILITY_NPC_ATTACK, ARCHETYPE_PLAYER, ARCHETYPE_TIMBER_WOLF, ARCHETYPE_TRAINING_DUMMY,
    ARCHETYPE_WILD_BOAR, AUTOSAVE_INTERVAL_TICKS, BACKPEDAL_SPEED, NPC_AGGRO_RADIUS,
    NPC_ENTITY_ID_BASE, NPC_LEASH_RADIUS, NPC_LEASH_SPEED, NPC_MELEE_RANGE,
    OUT_OF_COMBAT_DELAY_TICKS, PLAYER_RESPAWN_TICKS, REGEN_INTERVAL_TICKS, RUN_SPEED,
    SPAWN_OFFSET_MAX_RADIUS, TICK_DT, TICK_INTERVAL_MS, TRAINING_DUMMY_REGEN_DELAY_TICKS,
    WALK_SPEED, ZONE_MAX_X, ZONE_MAX_Z, ZONE_MIN_X, ZONE_MIN_Z,
};
use crate::terrain::{FlatTerrain, TerrainSampler};
use std::collections::{BTreeMap, HashMap};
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
        record: CharacterRecord,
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
                record,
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

/// Authoritative per-player state inside a zone.
#[derive(Debug)]
struct ZonePlayer {
    entity_id: u64,
    character_id: i64,
    account_id: i64,
    name: String,
    appearance: CharacterAppearance,
    position: Vec3,
    yaw: f32,
    speed: f32,
    hp: u32,
    max_hp: u32,
    level: u32,
    xp: u32,
    state: EntityState,
    target_id: Option<u64>,
    last_processed_seq: u32,
    pending_input: Option<MoveInputData>,
    cooldowns: HashMap<&'static str, u64>,
    last_combat_tick: u64,
    respawn_at_tick: u64,
    dirty: bool,
    outbound: mpsc::Sender<ServerMessage>,
}

impl ZonePlayer {
    fn to_character_record(&self, zone_id: u32) -> CharacterRecord {
        CharacterRecord {
            id: self.character_id,
            account_id: self.account_id,
            name: self.name.clone(),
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
            state: self.state,
            target_id: self.target_id,
        }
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
}

impl ZoneNpc {
    fn to_snapshot(&self) -> EntitySnapshot {
        EntitySnapshot {
            entity_id: self.entity_id,
            position: self.position,
            yaw: self.yaw,
            speed: self.speed,
            hp: self.hp,
            max_hp: self.max_hp,
            state: self.state,
            target_id: self.target_id,
        }
    }

    fn to_spawn_message(&self) -> ServerMessage {
        ServerMessage::Spawn {
            entity_id: self.entity_id,
            kind: EntityKind::Npc,
            archetype: self.archetype.to_string(),
            name: self.name.to_string(),
            appearance: None,
            position: self.position,
            yaw: self.yaw,
            hp: self.hp,
            max_hp: self.max_hp,
            level: self.level,
            state: self.state,
        }
    }
}

/// Ability definition matching `protocol/messages.md` v0.2.
#[derive(Debug, Clone, Copy)]
struct AbilitySpec {
    id: &'static str,
    range: f32,
    cooldown_ms: u64,
    cooldown_ticks: u64,
    is_heal: bool,
}

fn lookup_ability(id: &str) -> Option<AbilitySpec> {
    match id {
        ABILITY_MELEE_STRIKE => Some(AbilitySpec {
            id: ABILITY_MELEE_STRIKE,
            range: 3.5,
            cooldown_ms: 1500,
            cooldown_ticks: 30,
            is_heal: false,
        }),
        ABILITY_ARCANE_BOLT => Some(AbilitySpec {
            id: ABILITY_ARCANE_BOLT,
            range: 20.0,
            cooldown_ms: 2500,
            cooldown_ticks: 50,
            is_heal: false,
        }),
        ABILITY_MEND => Some(AbilitySpec {
            id: ABILITY_MEND,
            range: 0.0,
            cooldown_ms: 6000,
            cooldown_ticks: 120,
            is_heal: true,
        }),
        _ => None,
    }
}

fn ability_amount(ability_id: &str, level: u32) -> u32 {
    let bonus = level.saturating_sub(1);
    match ability_id {
        ABILITY_MELEE_STRIKE => 15 + bonus * 3,
        ABILITY_ARCANE_BOLT => 12 + bonus * 2,
        ABILITY_MEND => 25 + bonus * 5,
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

/// Authoritative in-memory world state for a single zone.
struct WorldState {
    zone_id: u32,
    tick: u64,
    player_respawn_ticks: u64,
    players: BTreeMap<u64, ZonePlayer>,
    npcs: BTreeMap<u64, ZoneNpc>,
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
        let npcs = build_starter_npcs(respawn_scale, terrain.as_ref());
        Self {
            zone_id,
            tick: 0,
            player_respawn_ticks: scale_ticks(PLAYER_RESPAWN_TICKS, respawn_scale),
            players: BTreeMap::new(),
            npcs,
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
        let level = record.level.max(1);
        let max_hp = max_hp_for_level(level);
        let hp = if record.hp == 0 || record.hp > max_hp {
            max_hp
        } else {
            record.hp
        };
        let xp = record.xp;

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
            appearance,
            position,
            yaw,
            hp,
            max_hp,
            level,
            xp,
            xp_to_next: xp_to_next(level),
        });

        // 2. Send Spawn for every existing player to the newcomer.
        for existing in self.players.values() {
            let _ = outbound.try_send(ServerMessage::Spawn {
                entity_id: existing.entity_id,
                kind: EntityKind::Player,
                archetype: ARCHETYPE_PLAYER.to_string(),
                name: existing.name.clone(),
                appearance: Some(existing.appearance),
                position: existing.position,
                yaw: existing.yaw,
                hp: existing.hp,
                max_hp: existing.max_hp,
                level: existing.level,
                state: existing.state,
            });
        }

        // 3. Send Spawn for every zone NPC to the newcomer.
        for npc in self.npcs.values() {
            let _ = outbound.try_send(npc.to_spawn_message());
        }

        // 4. Broadcast newcomer's Spawn to all existing players.
        let newcomer_spawn = ServerMessage::Spawn {
            entity_id,
            kind: EntityKind::Player,
            archetype: ARCHETYPE_PLAYER.to_string(),
            name: name.clone(),
            appearance: Some(appearance),
            position,
            yaw,
            hp,
            max_hp,
            level,
            state: EntityState::Alive,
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
                appearance,
                position,
                yaw,
                speed: 0.0,
                hp,
                max_hp,
                level,
                xp,
                state: EntityState::Alive,
                target_id: None,
                last_processed_seq: 0,
                pending_input: None,
                cooldowns: HashMap::new(),
                last_combat_tick: 0,
                respawn_at_tick: 0,
                dirty: is_new_character,
                outbound,
            },
        );
    }

    fn handle_move_input(&mut self, entity_id: u64, input: MoveInputData) {
        if let Some(player) = self.players.get_mut(&entity_id) {
            if input.seq <= player.last_processed_seq {
                return;
            }
            if let Some(existing) = player.pending_input {
                if input.seq <= existing.seq {
                    return;
                }
            }
            player.pending_input = Some(input);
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

    fn handle_ability_use(&mut self, entity_id: u64, ability_id: String, target_id: Option<u64>) {
        let Some(player) = self.players.get(&entity_id) else {
            return;
        };

        if player.state != EntityState::Alive {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::CasterDead,
                "cannot cast abilities while dead",
            ));
            return;
        }

        let Some(spec) = lookup_ability(&ability_id) else {
            let _ = player.outbound.try_send(ServerMessage::error(
                ErrorCode::UnknownAbility,
                format!("unknown ability: {ability_id}"),
            ));
            return;
        };

        if let Some(&ready_at) = player.cooldowns.get(spec.id) {
            if self.tick < ready_at {
                let _ = player.outbound.try_send(ServerMessage::error(
                    ErrorCode::OnCooldown,
                    format!("ability '{}' is on cooldown", spec.id),
                ));
                return;
            }
        }

        let caster_level = player.level;
        let caster_pos = player.position;
        let caster_target = player.target_id;
        let amount = ability_amount(spec.id, caster_level);
        let ready_at_tick = self.tick + spec.cooldown_ticks;

        if spec.is_heal {
            let player = self.players.get_mut(&entity_id).unwrap();
            player.hp = (player.hp + amount).min(player.max_hp);
            player.cooldowns.insert(spec.id, ready_at_tick);
            player.dirty = true;
            let new_hp = player.hp;
            let max_hp = player.max_hp;
            let _ = player.outbound.try_send(ServerMessage::AbilityCooldown {
                ability_id: spec.id.to_string(),
                cooldown_ms: spec.cooldown_ms,
                ready_at_tick,
            });
            let event = ServerMessage::CombatEvent {
                server_tick: self.tick,
                source_id: entity_id,
                target_id: entity_id,
                ability_id: spec.id.to_string(),
                kind: CombatEventKind::Heal,
                amount,
                target_hp: new_hp,
                target_max_hp: max_hp,
            };
            self.broadcast(&event);
            return;
        }

        // Damage ability: must target an alive NPC (PvP disabled in M2).
        let Some(effective_target_id) = target_id.or(caster_target) else {
            let _ = self
                .players
                .get(&entity_id)
                .unwrap()
                .outbound
                .try_send(ServerMessage::error(
                    ErrorCode::InvalidTarget,
                    "no target selected",
                ));
            return;
        };

        let Some(npc) = self.npcs.get(&effective_target_id) else {
            let _ = self
                .players
                .get(&entity_id)
                .unwrap()
                .outbound
                .try_send(ServerMessage::error(
                    ErrorCode::InvalidTarget,
                    "damage abilities may only target alive NPCs",
                ));
            return;
        };

        if npc.state != EntityState::Alive {
            let _ = self
                .players
                .get(&entity_id)
                .unwrap()
                .outbound
                .try_send(ServerMessage::error(
                    ErrorCode::InvalidTarget,
                    "target NPC is dead",
                ));
            return;
        }

        let dist = caster_pos.planar_distance(npc.position);
        if dist > spec.range {
            let _ = self
                .players
                .get(&entity_id)
                .unwrap()
                .outbound
                .try_send(ServerMessage::error(
                    ErrorCode::OutOfRange,
                    format!("target is out of range ({dist:.2} m > {:.2} m)", spec.range),
                ));
            return;
        }

        // Commit cooldown and combat timestamp on caster.
        {
            let player = self.players.get_mut(&entity_id).unwrap();
            player.cooldowns.insert(spec.id, ready_at_tick);
            player.last_combat_tick = self.tick;
            player.dirty = true;
            let _ = player.outbound.try_send(ServerMessage::AbilityCooldown {
                ability_id: spec.id.to_string(),
                cooldown_ms: spec.cooldown_ms,
                ready_at_tick,
            });
        }

        // Apply damage to target NPC.
        let mut killed_xp = 0u32;
        let mut npc_died = false;
        let (target_hp, target_max_hp) = {
            let npc = self.npcs.get_mut(&effective_target_id).unwrap();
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
                    npc.respawn_at_tick = self.tick + npc.respawn_ticks;
                    killed_xp = npc.xp_reward;
                    npc_died = true;
                } else if !npc.passive && npc.ai == NpcAiState::Idle {
                    npc.ai = NpcAiState::Chasing;
                    npc.target_id = Some(entity_id);
                }
            }
            (npc.hp, npc.max_hp)
        };

        self.broadcast(&ServerMessage::CombatEvent {
            server_tick: self.tick,
            source_id: entity_id,
            target_id: effective_target_id,
            ability_id: spec.id.to_string(),
            kind: CombatEventKind::Damage,
            amount,
            target_hp,
            target_max_hp,
        });

        if npc_died {
            self.broadcast(&ServerMessage::CombatEvent {
                server_tick: self.tick,
                source_id: entity_id,
                target_id: effective_target_id,
                ability_id: String::new(),
                kind: CombatEventKind::Death,
                amount: 0,
                target_hp: 0,
                target_max_hp,
            });

            if killed_xp > 0 {
                self.award_xp(entity_id, killed_xp);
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
                player.max_hp = max_hp_for_level(player.level);
                player.hp = player.max_hp;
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
                save_record = Some(player.to_character_record(self.zone_id));
                player.dirty = false;
            }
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
                        npc.speed = step_towards(
                            &mut npc.position,
                            target_pos,
                            npc.move_speed * TICK_DT,
                            NPC_MELEE_RANGE * 0.9,
                            self.terrain.as_ref(),
                        );
                    } else {
                        npc.speed = 0.0;
                        if tick >= npc.next_attack_tick {
                            npc.next_attack_tick = tick + npc.attack_interval_ticks;
                            let dmg = npc.melee_damage;
                            let npc_entity_id = npc.entity_id;

                            if let Some(player) = self.players.get_mut(&target_pid) {
                                player.hp = player.hp.saturating_sub(dmg);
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
                                    player.pending_input = None;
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
                if let Some(input) = player.pending_input.take() {
                    player.last_processed_seq = input.seq;
                }
                if tick >= player.respawn_at_tick {
                    player.position = Vec3::new(0.0, self.terrain.height_at(0.0, 0.0), 0.0);
                    player.yaw = 0.0;
                    player.hp = player.max_hp;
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

            if let Some(input) = player.pending_input.take() {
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
                if player.position != prev_pos || (player.yaw - prev_yaw).abs() > 1e-4 {
                    player.dirty = true;
                }
            } else {
                player.speed = 0.0;
            }

            // Out-of-combat regeneration: 5 HP/s (1 HP every 4 ticks) after 5 s (100 ticks).
            #[allow(clippy::manual_is_multiple_of)]
            let regen_due = (tick - player.last_combat_tick) % REGEN_INTERVAL_TICKS == 0;
            if player.hp < player.max_hp
                && tick >= player.last_combat_tick + OUT_OF_COMBAT_DELAY_TICKS
                && regen_due
            {
                player.hp = (player.hp + 1).min(player.max_hp);
                player.dirty = true;
            }
        }

        for ev in respawn_events {
            self.broadcast(&ev);
        }

        // 2. Step NPC AI, combat, leashing, and respawns.
        self.step_npcs();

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
                            world.handle_join(entity_id, name, record, is_new_character, outbound);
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
        let terrain = crate::terrain::AnalyticalTerrain::from_zone_1_spec();
        let npcs = build_starter_npcs(1.0, &terrain);
        assert_eq!(npcs.len(), 6);
        assert_eq!(npcs[&1_000_000].archetype, ARCHETYPE_TRAINING_DUMMY);
        assert_eq!(npcs[&1_000_001].archetype, ARCHETYPE_TIMBER_WOLF);
        assert_eq!(npcs[&1_000_002].archetype, ARCHETYPE_TIMBER_WOLF);
        assert_eq!(npcs[&1_000_003].archetype, ARCHETYPE_TIMBER_WOLF);
        assert_eq!(npcs[&1_000_004].archetype, ARCHETYPE_WILD_BOAR);
        assert_eq!(npcs[&1_000_005].archetype, ARCHETYPE_WILD_BOAR);
    }

    #[tokio::test]
    async fn training_dummy_clamps_at_one_hp_and_regens() {
        let store = Arc::new(SqliteCharacterStore::open(":memory:").unwrap());
        let terrain: Arc<dyn TerrainSampler> =
            Arc::new(crate::terrain::AnalyticalTerrain::from_zone_1_spec());
        let mut world = WorldState::new(1, 1.0, store, terrain);
        let (tx, _rx) = mpsc::channel(256);
        let mut rec =
            CharacterRecord::new_starter(1, 1, "Hero".to_string(), CharacterAppearance::default());
        rec.pos_x = 8.0;
        rec.pos_z = -7.0; // 1.0 m from Training Dummy at (8, 0, -8)
        world.handle_join(1, "Hero".to_string(), rec, false, tx);

        // Set dummy HP to 5 and hit it with melee_strike (15 dmg) -> must clamp at 1 HP.
        world.npcs.get_mut(&1_000_000).unwrap().hp = 5;
        world.handle_ability_use(1, ABILITY_MELEE_STRIKE.to_string(), Some(1_000_000));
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
            Arc::new(crate::terrain::AnalyticalTerrain::from_zone_1_spec());
        let mut world = WorldState::new(1, 0.05, store, terrain);
        let (tx, mut rx) = mpsc::channel(256);
        let mut rec = CharacterRecord::new_starter(
            2,
            1,
            "Slayer".to_string(),
            CharacterAppearance::default(),
        );
        rec.pos_x = 20.0;
        rec.pos_z = -18.0; // 2.0 m from Timber Wolf 1_000_001 at (20, 0, -20)
        rec.xp = 80; // 80 + 35 = 115 -> Level 2 with 15 XP!
        world.handle_join(1, "Slayer".to_string(), rec, false, tx);
        while rx.try_recv().is_ok() {}

        world.npcs.get_mut(&1_000_001).unwrap().hp = 10;
        world.handle_ability_use(1, ABILITY_MELEE_STRIKE.to_string(), Some(1_000_001));

        assert_eq!(world.npcs[&1_000_001].state, EntityState::Dead);
        let player = &world.players[&1];
        assert_eq!(player.level, 2);
        assert_eq!(player.xp, 15);
        assert_eq!(player.max_hp, 120);
        assert_eq!(player.hp, 120);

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
}
