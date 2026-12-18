//! Pure v0.1 wire protocol types, framing, constants, and validation.
//!
//! Matches `protocol/README.md` and `protocol/messages.md` (v0.1 locked).
//! Intentionally independent of Tokio sockets and zone internals so headless
//! QA clients and tests can reuse this module directly.

use serde::{Deserialize, Serialize};
use std::f32::consts::PI;

/// Locked v0.1 protocol version.
pub const PROTOCOL_VERSION: u32 = 1;

/// Default TCP listen address.
pub const DEFAULT_BIND_ADDR: &str = "0.0.0.0:7777";

/// Default TCP port.
pub const DEFAULT_PORT: u16 = 7777;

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

/// Starter zone identifier.
pub const STARTER_ZONE_ID: u32 = 1;

/// Movement speeds (m/s).
pub const RUN_SPEED: f32 = 7.0;
pub const WALK_SPEED: f32 = 2.5;
pub const BACKPEDAL_SPEED: f32 = 4.5;
pub const TURN_RATE: f32 = PI;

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
}

/// Entity kind in `Spawn` messages.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum EntityKind {
    Player,
}

/// Reason for `HelloReject`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum HelloRejectReason {
    UnsupportedProtocolVersion,
}

/// Reason for `LoginReject`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum LoginRejectReason {
    NameInvalid,
    NameTaken,
    ZoneFull,
}

/// Reason for `Despawn`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum DespawnReason {
    Disconnected,
    Timeout,
}

/// Canonical v0.1 error codes.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ErrorCode {
    BadMessage,
    NotLoggedIn,
    RateLimited,
    ChatTooLong,
}

/// Entity transform snapshot inside `WorldSnapshot`.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct EntitySnapshot {
    pub entity_id: u64,
    pub position: Vec3,
    pub yaw: f32,
    pub speed: f32,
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

/// Messages sent from client to server (`C -> S`).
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
    LoginOk {
        entity_id: u64,
        zone_id: u32,
        server_tick: u64,
        position: Vec3,
        yaw: f32,
    },
    LoginReject {
        reason: LoginRejectReason,
    },
    Spawn {
        entity_id: u64,
        kind: EntityKind,
        name: String,
        position: Vec3,
        yaw: f32,
    },
    Despawn {
        entity_id: u64,
        reason: DespawnReason,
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
        code: ErrorCode,
        message: String,
    },
}

impl ServerMessage {
    pub fn error(code: ErrorCode, message: impl Into<String>) -> Self {
        Self::Error {
            code,
            message: message.into(),
        }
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

/// Decodes a raw frame payload into a `ClientMessage`, distinguishing malformed
/// UTF-8/JSON (fatal, closes connection) from valid JSON with unknown/invalid
/// message fields (non-fatal `bad_message` in `Handshaked`/`InWorld` states).
pub fn decode_client_payload(payload: &[u8]) -> Result<ClientMessage, FrameError> {
    let text = std::str::from_utf8(payload)
        .map_err(|e| FrameError::MalformedJson(format!("invalid UTF-8: {e}")))?;
    let value: serde_json::Value =
        serde_json::from_str(text).map_err(|e| FrameError::MalformedJson(e.to_string()))?;
    if !value.is_object() {
        return Err(FrameError::MalformedJson(
            "expected JSON object".to_string(),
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

/// Validates `MoveInput` fields per v0.1 spec.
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

/// Chat validation error mapped directly to canonical v0.1 `ErrorCode`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ChatValidationError {
    BadChannel,
    EmptyOrControlChars,
    TooLong,
}

impl ChatValidationError {
    pub fn error_code(&self) -> ErrorCode {
        match self {
            Self::BadChannel | Self::EmptyOrControlChars => ErrorCode::BadMessage,
            Self::TooLong => ErrorCode::ChatTooLong,
        }
    }

    pub fn message(&self) -> &'static str {
        match self {
            Self::BadChannel => "unsupported chat channel (only 'zone' is supported in v0.1)",
            Self::EmptyOrControlChars => "chat text must be non-empty and contain no control chars",
            Self::TooLong => "chat text exceeds 256 characters",
        }
    }
}

/// Validates `ChatSend` channel and text, returning the trimmed text on success.
pub fn validate_chat(channel: &str, text: &str) -> Result<String, ChatValidationError> {
    if channel != "zone" {
        return Err(ChatValidationError::BadChannel);
    }
    if text.chars().any(|c| c.is_ascii_control()) {
        return Err(ChatValidationError::EmptyOrControlChars);
    }
    let trimmed = text.trim();
    let char_count = trimmed.chars().count();
    if char_count == 0 {
        return Err(ChatValidationError::EmptyOrControlChars);
    }
    if char_count > MAX_CHAT_CHARS {
        return Err(ChatValidationError::TooLong);
    }
    Ok(trimmed.to_string())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn roundtrip_client_and_server_frames() {
        let msg = ClientMessage::MoveInput {
            seq: 17,
            forward: 1,
            strafe: -1,
            turn: 0,
            yaw: 1.5,
            run: true,
        };
        let frame = encode_frame(&msg).expect("encode");
        let len = u32::from_be_bytes(frame[..4].try_into().unwrap());
        assert_eq!(validate_frame_length(len).unwrap(), frame.len() - 4);
        let decoded = decode_client_payload(&frame[4..]).expect("decode");
        assert_eq!(decoded, msg);

        let srv = ServerMessage::LoginOk {
            entity_id: 42,
            zone_id: STARTER_ZONE_ID,
            server_tick: 100,
            position: Vec3::ZERO,
            yaw: 0.0,
        };
        let srv_frame = encode_frame(&srv).expect("encode server");
        let decoded_srv = decode_server_payload(&srv_frame[4..]).expect("decode server");
        assert_eq!(decoded_srv, srv);
    }

    #[test]
    fn frame_length_bounds() {
        assert_eq!(validate_frame_length(0), Err(FrameError::InvalidLength(0)));
        assert_eq!(validate_frame_length(1), Ok(1));
        assert_eq!(validate_frame_length(65_536), Ok(65_536));
        assert_eq!(
            validate_frame_length(65_537),
            Err(FrameError::InvalidLength(65_537))
        );
    }

    #[test]
    fn malformed_json_vs_unknown_type() {
        assert!(matches!(
            decode_client_payload(b"{not json"),
            Err(FrameError::MalformedJson(_))
        ));
        assert!(matches!(
            decode_client_payload(&[0xff, 0xfe]),
            Err(FrameError::MalformedJson(_))
        ));
        assert!(matches!(
            decode_client_payload(br#"{"type":"DoesNotExist"}"#),
            Err(FrameError::InvalidMessage(_))
        ));
    }

    #[test]
    fn display_name_rules() {
        assert!(validate_display_name("Brent"));
        assert!(validate_display_name("a_1"));
        assert!(validate_display_name("Player-Name_12345678"));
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
            validate_chat("global", "hi"),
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
}
