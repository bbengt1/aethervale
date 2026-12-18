//! Isolated Zone Simulation actor (ADR-0001).
//!
//! Owns `WorldState` and the fixed 20 Hz tick loop (`TICK_DT = 0.05 s`).
//! Communicates with the Gateway exclusively through typed bounded channels
//! (`ZoneCommand` in, `ServerMessage` outbound channels out) and never touches
//! sockets directly.

use crate::protocol::{
    normalize_yaw, DespawnReason, EntityKind, EntitySnapshot, MoveInputData, ServerMessage, Vec3,
    BACKPEDAL_SPEED, RUN_SPEED, SPAWN_OFFSET_MAX_RADIUS, TICK_DT, TICK_INTERVAL_MS, WALK_SPEED,
    ZONE_MAX_X, ZONE_MAX_Z, ZONE_MIN_X, ZONE_MIN_Z,
};
use std::collections::BTreeMap;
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
        outbound: mpsc::Sender<ServerMessage>,
        reply: oneshot::Sender<()>,
    },
    MoveInput {
        entity_id: u64,
        input: MoveInputData,
    },
    Chat {
        entity_id: u64,
        text: String,
    },
    Leave {
        entity_id: u64,
        reason: DespawnReason,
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
        outbound: mpsc::Sender<ServerMessage>,
    ) -> Result<(), &'static str> {
        let (reply_tx, reply_rx) = oneshot::channel();
        self.tx
            .send(ZoneCommand::Join {
                entity_id,
                name,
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
        let _ = self.tx.send(ZoneCommand::Leave { entity_id, reason }).await;
    }
}

/// Authoritative per-player state inside a zone.
#[derive(Debug)]
struct ZonePlayer {
    entity_id: u64,
    name: String,
    position: Vec3,
    yaw: f32,
    speed: f32,
    last_processed_seq: u32,
    pending_input: Option<MoveInputData>,
    outbound: mpsc::Sender<ServerMessage>,
}

/// Computes a deterministic spawn point within `SPAWN_OFFSET_MAX_RADIUS` (2.0 m)
/// of the origin so simultaneous logins do not stack directly on top of each other.
pub fn spawn_position_for_entity(entity_id: u64) -> Vec3 {
    if entity_id <= 1 {
        return Vec3::ZERO;
    }
    let idx = entity_id - 1;
    // Golden-angle spiral within [0.8 m, 2.0 m].
    let angle = ((idx as f32) * 2.399_963_2) % TAU;
    let frac = ((idx % 5) as f32 + 1.0) / 5.0;
    let radius = 0.8 + frac * (SPAWN_OFFSET_MAX_RADIUS - 0.8);
    Vec3::new(
        (angle.cos() * radius).clamp(ZONE_MIN_X, ZONE_MAX_X),
        0.0,
        (angle.sin() * radius).clamp(ZONE_MIN_Z, ZONE_MAX_Z),
    )
}

/// Applies one fixed `TICK_DT` (50 ms) authoritative movement step.
///
/// Follows v0.1 conventions in `protocol/messages.md`:
/// - `yaw = 0.0` faces `-Z`, `+yaw` rotates CCW around `+Y`.
/// - Forward unit vector: `(-sin(yaw), 0.0, -cos(yaw))`.
/// - Right (`strafe = +1`) unit vector: `(cos(yaw), 0.0, -sin(yaw))`.
/// - Diagonal movement normalized by `1 / sqrt(2)`.
/// - Any input with `forward == -1` uses `BACKPEDAL_SPEED` (4.5 m/s) when `run == true`,
///   capped at `WALK_SPEED` (2.5 m/s) when `run == false`.
/// - Position clamped to `[-100, 100]` on X and Z, `y = 0.0`.
pub fn step_movement(position: &mut Vec3, yaw: &mut f32, speed: &mut f32, input: &MoveInputData) {
    let clamped_yaw = normalize_yaw(input.yaw);
    *yaw = clamped_yaw;

    if input.forward == 0 && input.strafe == 0 {
        position.y = 0.0;
        *speed = 0.0;
        return;
    }

    let max_speed = if !input.run {
        WALK_SPEED
    } else if input.forward == -1 {
        BACKPEDAL_SPEED
    } else {
        RUN_SPEED
    };

    let sin_y = clamped_yaw.sin();
    let cos_y = clamped_yaw.cos();

    // Forward: (-sin(yaw), -cos(yaw)); Right: (cos(yaw), -sin(yaw)).
    let fwd = f32::from(input.forward);
    let strafe = f32::from(input.strafe);
    let raw_dx = fwd * (-sin_y) + strafe * cos_y;
    let raw_dz = fwd * (-cos_y) + strafe * (-sin_y);

    let mag = raw_dx.hypot(raw_dz);
    let (nx, nz) = if mag > 0.0 {
        (raw_dx / mag, raw_dz / mag)
    } else {
        (0.0, 0.0)
    };

    let old_x = position.x;
    let old_z = position.z;
    let new_x = (old_x + nx * max_speed * TICK_DT).clamp(ZONE_MIN_X, ZONE_MAX_X);
    let new_z = (old_z + nz * max_speed * TICK_DT).clamp(ZONE_MIN_Z, ZONE_MAX_Z);

    position.x = new_x;
    position.y = 0.0;
    position.z = new_z;

    let actual_dist = (new_x - old_x).hypot(new_z - old_z);
    *speed = actual_dist / TICK_DT;
}

/// Spawns a zone worker task and returns its `ZoneHandle` and join handle.
pub fn spawn_zone(
    zone_id: u32,
    mut shutdown: watch::Receiver<bool>,
) -> (ZoneHandle, tokio::task::JoinHandle<()>) {
    let (tx, mut rx) = mpsc::channel::<ZoneCommand>(1024);
    let current_tick = Arc::new(AtomicU64::new(0));
    let tick_ref = Arc::clone(&current_tick);

    let join_handle = tokio::spawn(async move {
        let mut players: BTreeMap<u64, ZonePlayer> = BTreeMap::new();
        let mut server_tick: u64 = 0;

        let mut ticker = tokio::time::interval(Duration::from_millis(TICK_INTERVAL_MS));
        ticker.set_missed_tick_behavior(MissedTickBehavior::Skip);

        info!(zone_id, "zone simulation loop started at 20 Hz");

        loop {
            tokio::select! {
                biased;

                _ = shutdown.changed() => {
                    if *shutdown.borrow() {
                        info!(zone_id, server_tick, "zone simulation loop shutting down");
                        break;
                    }
                }

                maybe_cmd = rx.recv() => {
                    let Some(cmd) = maybe_cmd else {
                        info!(zone_id, "zone command channel closed; exiting");
                        break;
                    };
                    handle_command(zone_id, server_tick, &mut players, cmd);
                }

                _ = ticker.tick() => {
                    server_tick += 1;
                    tick_ref.store(server_tick, Ordering::Relaxed);
                    step_zone_tick(server_tick, &mut players);
                }
            }
        }
    });

    (
        ZoneHandle {
            zone_id,
            tx,
            current_tick,
        },
        join_handle,
    )
}

fn handle_command(
    zone_id: u32,
    server_tick: u64,
    players: &mut BTreeMap<u64, ZonePlayer>,
    cmd: ZoneCommand,
) {
    match cmd {
        ZoneCommand::Join {
            entity_id,
            name,
            outbound,
            reply,
        } => {
            let position = spawn_position_for_entity(entity_id);
            let yaw = 0.0;

            // 1. Send LoginOk first so it is strictly ordered before Spawn/WorldSnapshot.
            let _ = outbound.try_send(ServerMessage::LoginOk {
                entity_id,
                zone_id,
                server_tick,
                position,
                yaw,
            });

            // 2. Send Spawn for every existing player to the newcomer, and broadcast
            //    the newcomer's Spawn to every existing player.
            let newcomer_spawn = ServerMessage::Spawn {
                entity_id,
                kind: EntityKind::Player,
                name: name.clone(),
                position,
                yaw,
            };

            for existing in players.values() {
                let _ = outbound.try_send(ServerMessage::Spawn {
                    entity_id: existing.entity_id,
                    kind: EntityKind::Player,
                    name: existing.name.clone(),
                    position: existing.position,
                    yaw: existing.yaw,
                });
                let _ = existing.outbound.try_send(newcomer_spawn.clone());
            }

            players.insert(
                entity_id,
                ZonePlayer {
                    entity_id,
                    name: name.clone(),
                    position,
                    yaw,
                    speed: 0.0,
                    last_processed_seq: 0,
                    pending_input: None,
                    outbound,
                },
            );

            debug!(zone_id, entity_id, %name, players = players.len(), "player joined zone");
            let _ = reply.send(());
        }

        ZoneCommand::MoveInput { entity_id, input } => {
            if let Some(player) = players.get_mut(&entity_id) {
                if input.seq <= player.last_processed_seq {
                    return;
                }
                if let Some(prev) = player.pending_input {
                    if input.seq <= prev.seq {
                        return;
                    }
                }
                player.pending_input = Some(input);
            }
        }

        ZoneCommand::Chat { entity_id, text } => {
            let Some(sender_name) = players.get(&entity_id).map(|p| p.name.clone()) else {
                return;
            };
            let broadcast = ServerMessage::ChatBroadcast {
                channel: "zone".to_string(),
                from_entity_id: entity_id,
                from_name: sender_name,
                text,
                server_tick,
            };
            for player in players.values() {
                let _ = player.outbound.try_send(broadcast.clone());
            }
        }

        ZoneCommand::Leave { entity_id, reason } => {
            if let Some(removed) = players.remove(&entity_id) {
                debug!(
                    zone_id,
                    entity_id,
                    name = %removed.name,
                    ?reason,
                    remaining = players.len(),
                    "player left zone"
                );
                let despawn = ServerMessage::Despawn { entity_id, reason };
                for player in players.values() {
                    let _ = player.outbound.try_send(despawn.clone());
                }
            }
        }
    }
}

fn step_zone_tick(server_tick: u64, players: &mut BTreeMap<u64, ZonePlayer>) {
    if players.is_empty() {
        return;
    }

    for player in players.values_mut() {
        if let Some(input) = player.pending_input.take() {
            step_movement(
                &mut player.position,
                &mut player.yaw,
                &mut player.speed,
                &input,
            );
            player.last_processed_seq = input.seq;
        } else {
            player.speed = 0.0;
        }
    }

    let entities: Vec<EntitySnapshot> = players
        .values()
        .map(|p| EntitySnapshot {
            entity_id: p.entity_id,
            position: p.position,
            yaw: p.yaw,
            speed: p.speed,
        })
        .collect();

    for player in players.values() {
        let snapshot = ServerMessage::WorldSnapshot {
            server_tick,
            last_processed_seq: player.last_processed_seq,
            entities: entities.clone(),
        };
        let _ = player.outbound.try_send(snapshot);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::f32::consts::FRAC_PI_2;

    #[test]
    fn forward_run_moves_along_negative_z_at_yaw_zero() {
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
        assert!(pos.x.abs() < 1e-5);
        assert_eq!(pos.y, 0.0);
        assert!((pos.z - (-RUN_SPEED * TICK_DT)).abs() < 1e-5);
        assert!((speed - RUN_SPEED).abs() < 1e-4);
    }

    #[test]
    fn strafe_right_moves_along_positive_x_at_yaw_zero() {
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
        assert!(pos.z.abs() < 1e-5);
    }

    #[test]
    fn yaw_plus_half_pi_turns_left_facing_negative_x() {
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
        assert!((pos.x - (-RUN_SPEED * TICK_DT)).abs() < 1e-5);
        assert!(pos.z.abs() < 1e-5);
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
    fn backpedal_and_diagonal_backpedal_use_backpedal_speed() {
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

        // When run == false, backpedal is capped at WALK_SPEED.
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
}
