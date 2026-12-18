//! Wire protocol v0.1 types, constants, and framing helpers matching `protocol/messages.md`.

use serde::{Deserialize, Serialize};

pub const PROTOCOL_VERSION: u32 = 1;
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
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(tag = "type")]
pub enum ClientMessage {
    Hello {
        protocol_version: u32,
        client_version: String,
    },
    Login {
        name: String,
    },
    MoveInput {
        seq: u32,
        forward: i8,
        strafe: i8,
        turn: i8,
        yaw: f32,
        run: bool,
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
}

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
    LoginOk {
        entity_id: u64,
        zone_id: u32,
        server_tick: u64,
        position: Vec3,
        yaw: f32,
    },
    LoginReject {
        reason: String,
    },
    Spawn {
        entity_id: u64,
        kind: String,
        name: String,
        position: Vec3,
        yaw: f32,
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

/// Expected planar displacement per tick per `protocol/messages.md` v0.1.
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
            client_version: "0.1.0-qa".into(),
        };
        let frame = encode_client_message(&msg).expect("encode Hello");
        let len = u32::from_be_bytes([frame[0], frame[1], frame[2], frame[3]]) as usize;
        assert_eq!(len, frame.len() - 4);
        let decoded: ClientMessage = serde_json::from_slice(&frame[4..]).expect("decode Hello");
        assert_eq!(decoded, msg);
    }

    #[test]
    fn server_messages_deserialize_from_spec_examples() {
        let samples = [
            r#"{ "type": "HelloAck", "protocol_version": 1, "server_tick_rate": 20 }"#,
            r#"{ "type": "HelloReject", "reason": "unsupported_protocol_version", "supported_version": 1 }"#,
            r#"{ "type": "LoginOk", "entity_id": 42, "zone_id": 1, "server_tick": 1000, "position": { "x": 0.0, "y": 0.0, "z": 0.0 }, "yaw": 0.0 }"#,
            r#"{ "type": "LoginReject", "reason": "name_taken" }"#,
            r#"{ "type": "Spawn", "entity_id": 43, "kind": "player", "name": "Stacey", "position": { "x": 0.0, "y": 0.0, "z": 0.0 }, "yaw": 0.0 }"#,
            r#"{ "type": "Despawn", "entity_id": 43, "reason": "disconnected" }"#,
            r#"{ "type": "WorldSnapshot", "server_tick": 1001, "last_processed_seq": 17, "entities": [ { "entity_id": 42, "position": { "x": 1.2, "y": 0.0, "z": -3.4 }, "yaw": 1.57, "speed": 7.0 } ] }"#,
            r#"{ "type": "ChatBroadcast", "channel": "zone", "from_entity_id": 42, "from_name": "Brent", "text": "Hello, Aethervale!", "server_tick": 1002 }"#,
            r#"{ "type": "Pong", "nonce": 9, "client_time_ms": 1734530000000, "server_tick": 1003 }"#,
            r#"{ "type": "Error", "code": "bad_message", "message": "unknown message type" }"#,
        ];

        for raw in samples {
            let parsed: ServerMessage =
                serde_json::from_str(raw).unwrap_or_else(|e| panic!("failed on {raw}: {e}"));
            let reencoded = serde_json::to_string(&parsed).expect("re-serialize");
            let reparsed: ServerMessage = serde_json::from_str(&reencoded).expect("re-parse");
            assert_eq!(parsed, reparsed);
        }
    }

    #[test]
    fn movement_math_matches_v01_spec() {
        // Forward at yaw = 0 faces -Z at RUN_SPEED (7.0 m/s -> 0.35 m/tick).
        let (dx, dz, speed) = expected_step(1, 0, 0.0, true);
        assert!(dx.abs() < 1e-5);
        assert!((dz - (-0.35)).abs() < 1e-5);
        assert!((speed - RUN_SPEED).abs() < 1e-5);

        // Diagonal run is normalized so planar step length == RUN_SPEED * TICK_DT.
        let (dx, dz, speed) = expected_step(1, 1, 0.0, true);
        let dist = (dx * dx + dz * dz).sqrt();
        assert!((dist - RUN_SPEED * TICK_DT).abs() < 1e-5);
        assert!((speed - RUN_SPEED).abs() < 1e-5);

        // Diagonal backpedal uses BACKPEDAL_SPEED (4.5 m/s) normalized.
        let (dx, dz, speed) = expected_step(-1, 1, 0.0, true);
        let dist = (dx * dx + dz * dz).sqrt();
        assert!((dist - BACKPEDAL_SPEED * TICK_DT).abs() < 1e-5);
        assert!((speed - BACKPEDAL_SPEED).abs() < 1e-5);

        // Walk backpedal caps at WALK_SPEED (2.5 m/s).
        let (_, _, speed) = expected_step(-1, 0, 0.0, false);
        assert!((speed - WALK_SPEED).abs() < 1e-5);
    }
}
