//! Wire protocol v0.3 types, constants, and framing helpers matching `protocol/messages.md`.

use serde::{Deserialize, Serialize};

pub const PROTOCOL_VERSION: u32 = 3;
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

// Combat, progression, and starter NPC constants (v0.2+)
pub const NPC_ENTITY_ID_START: u64 = 1_000_000;
pub const PLAYER_START_LEVEL: u32 = 1;
pub const PLAYER_START_XP: u32 = 0;
pub const PLAYER_START_HP: u32 = 100;

pub const MELEE_STRIKE_COOLDOWN_MS: u32 = 1500;
pub const ARCANE_BOLT_COOLDOWN_MS: u32 = 2500;
pub const MEND_COOLDOWN_MS: u32 = 6000;

pub const STARTER_NPC_COUNT: usize = 6;
pub const TIMBER_WOLF_XP: u32 = 35;

// Account, character, and appearance constants (v0.3)
pub const MAX_CHARACTERS_PER_ACCOUNT: usize = 5;

pub fn xp_to_next(level: u32) -> u32 {
    level * 100
}

pub fn max_hp_for_level(level: u32) -> u32 {
    100 + (level.saturating_sub(1)) * 20
}

pub fn melee_strike_damage(level: u32) -> u32 {
    15 + (level.saturating_sub(1)) * 3
}

pub fn arcane_bolt_damage(level: u32) -> u32 {
    12 + (level.saturating_sub(1)) * 2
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
    pub level: u32,
    pub zone_id: u32,
    pub appearance: CharacterAppearance,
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
    ChatSend {
        channel: String,
        text: String,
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
    pub state: String,
    pub target_id: Option<u64>,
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
    },
    LoginOk {
        character_id: u64,
        entity_id: u64,
        zone_id: u32,
        server_tick: u64,
        name: String,
        appearance: CharacterAppearance,
        position: Vec3,
        yaw: f32,
        hp: u32,
        max_hp: u32,
        level: u32,
        xp: u32,
        xp_to_next: u32,
    },
    ReturnedToCharacterSelect {
        max_characters: u32,
        characters: Vec<CharacterSummary>,
    },
    Spawn {
        entity_id: u64,
        kind: String,
        archetype: String,
        name: String,
        #[serde(default)]
        appearance: Option<CharacterAppearance>,
        position: Vec3,
        yaw: f32,
        hp: u32,
        max_hp: u32,
        level: u32,
        state: String,
    },
    Despawn {
        entity_id: u64,
        reason: String,
    },
    WorldSnapshot {
        server_tick: u64,
        last_processed_seq: u32,
        entities: Vec<EntitySnapshot>,
    },
    AbilityCooldown {
        ability_id: String,
        cooldown_ms: u32,
        ready_at_tick: u64,
    },
    CombatEvent {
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
    ChatBroadcast {
        channel: String,
        from_entity_id: u64,
        from_name: String,
        text: String,
        server_tick: u64,
    },
    Pong {
        nonce: u64,
        client_time_ms: u64,
        server_tick: u64,
    },
    Error {
        code: String,
        message: String,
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

/// Expected planar displacement per tick per `protocol/messages.md` v0.3.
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
            client_version: "0.4.0-qa".into(),
        };
        let frame = encode_client_message(&msg).expect("encode Hello");
        let len = u32::from_be_bytes([frame[0], frame[1], frame[2], frame[3]]) as usize;
        assert_eq!(len, frame.len() - 4);
        let decoded: ClientMessage = serde_json::from_slice(&frame[4..]).expect("decode Hello");
        assert_eq!(decoded, msg);
    }

    #[test]
    fn client_v03_messages_roundtrip() {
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
                ability_id: "melee_strike".into(),
                target_id: Some(1_000_001),
            },
            ClientMessage::AbilityUse {
                ability_id: "mend".into(),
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
    fn server_messages_deserialize_from_v03_spec_examples() {
        let samples = [
            r#"{ "type": "HelloAck", "protocol_version": 3, "server_tick_rate": 20 }"#,
            r#"{ "type": "HelloReject", "reason": "unsupported_protocol_version", "supported_version": 3 }"#,
            r#"{ "type": "AuthOk", "account_id": 1, "email": "brent@example.com", "max_characters": 5, "characters": [ { "character_id": 7, "name": "Brent", "level": 1, "zone_id": 1, "appearance": { "primary_color": 0, "accent_color": 3 } } ] }"#,
            r#"{ "type": "AuthReject", "reason": "invalid_credentials" }"#,
            r#"{ "type": "AuthLoggedOut" }"#,
            r#"{ "type": "CharacterListOk", "max_characters": 5, "characters": [] }"#,
            r#"{ "type": "CharacterCreated", "character": { "character_id": 7, "name": "Brent", "level": 1, "zone_id": 1, "appearance": { "primary_color": 0, "accent_color": 3 } } }"#,
            r#"{ "type": "CharacterDeleted", "character_id": 7 }"#,
            r#"{ "type": "CharacterActionReject", "action": "create", "reason": "max_characters_reached" }"#,
            r#"{ "type": "LoginOk", "character_id": 7, "entity_id": 42, "zone_id": 1, "server_tick": 1000, "name": "Brent", "appearance": { "primary_color": 0, "accent_color": 3 }, "position": { "x": 0.0, "y": 0.0, "z": 0.0 }, "yaw": 0.0, "hp": 100, "max_hp": 100, "level": 1, "xp": 0, "xp_to_next": 100 }"#,
            r#"{ "type": "ReturnedToCharacterSelect", "max_characters": 5, "characters": [] }"#,
            r#"{ "type": "Spawn", "entity_id": 43, "kind": "player", "archetype": "player", "name": "Arthas", "appearance": { "primary_color": 1, "accent_color": 3 }, "position": { "x": 2.0, "y": 0.0, "z": -1.5 }, "yaw": 0.0, "hp": 100, "max_hp": 100, "level": 1, "state": "alive" }"#,
            r#"{ "type": "Spawn", "entity_id": 1000001, "kind": "npc", "archetype": "timber_wolf", "name": "Timber Wolf", "position": { "x": 20.0, "y": 6.605, "z": -20.0 }, "yaw": 0.0, "hp": 60, "max_hp": 60, "level": 1, "state": "alive" }"#,
            r#"{ "type": "Despawn", "entity_id": 43, "reason": "returned_to_character_select" }"#,
            r#"{ "type": "WorldSnapshot", "server_tick": 1001, "last_processed_seq": 17, "entities": [ { "entity_id": 42, "position": { "x": 1.2, "y": 0.0, "z": -3.4 }, "yaw": 1.57, "speed": 7.0, "hp": 92, "max_hp": 100, "state": "alive", "target_id": 1000001 } ] }"#,
            r#"{ "type": "AbilityCooldown", "ability_id": "melee_strike", "cooldown_ms": 1500, "ready_at_tick": 1050 }"#,
            r#"{ "type": "CombatEvent", "server_tick": 1020, "source_id": 42, "target_id": 1000001, "ability_id": "melee_strike", "kind": "damage", "amount": 15, "target_hp": 45, "target_max_hp": 60 }"#,
            r#"{ "type": "ProgressionUpdate", "entity_id": 42, "level": 2, "xp": 10, "xp_to_next": 200, "max_hp": 120, "leveled_up": true }"#,
            r#"{ "type": "ChatBroadcast", "channel": "zone", "from_entity_id": 42, "from_name": "Brent", "text": "Hello, Aethervale!", "server_tick": 1002 }"#,
            r#"{ "type": "Pong", "nonce": 9, "client_time_ms": 1734530000000, "server_tick": 1003 }"#,
            r#"{ "type": "Error", "code": "bad_message", "message": "unknown message type" }"#,
        ];
        for raw in samples {
            let parsed: Result<ServerMessage, _> = serde_json::from_str(raw);
            assert!(parsed.is_ok(), "failed to parse spec sample: {raw}");
        }
    }

    #[test]
    fn movement_and_yaw_math_matches_v03_spec() {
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
    fn combat_and_progression_formulas_match_v03_spec() {
        assert_eq!(xp_to_next(1), 100);
        assert_eq!(xp_to_next(2), 200);
        assert_eq!(max_hp_for_level(1), 100);
        assert_eq!(max_hp_for_level(2), 120);
        assert_eq!(melee_strike_damage(1), 15);
        assert_eq!(melee_strike_damage(2), 18);
        assert_eq!(arcane_bolt_damage(1), 12);
        assert_eq!(arcane_bolt_damage(2), 14);
    }
}
