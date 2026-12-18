class_name Protocol
extends RefCounted

## Protocol v0.2 constants and helpers matching /protocol/messages.md.

const PROTOCOL_VERSION: int = 2
const CLIENT_VERSION: String = "0.2.0"
const DEFAULT_HOST: String = "127.0.0.1"
const DEFAULT_PORT: int = 7777

const SERVER_TICK_RATE: int = 20
const TICK_DT: float = 0.05

const MAX_FRAME_BYTES: int = 65536
const PING_INTERVAL_SEC: float = 1.5
const CHAT_MAX_LEN: int = 256

# Authoritative movement constants (meters / second, radians / second)
const RUN_SPEED: float = 7.0
const WALK_SPEED: float = 2.5
const BACKPEDAL_SPEED: float = 4.5
const TURN_RATE: float = PI

# Starter zone (zone_id = 1) bounds
const ZONE_MIN_X: float = -100.0
const ZONE_MAX_X: float = 100.0
const ZONE_MIN_Z: float = -100.0
const ZONE_MAX_Z: float = 100.0

const INV_SQRT2: float = 0.7071067811865475

# Combat & progression constants (v0.2)
const PLAYER_BASE_MAX_HP: int = 100
const PLAYER_HP_PER_LEVEL: int = 20

const ABILITY_MELEE_STRIKE: String = "melee_strike"
const ABILITY_ARCANE_BOLT: String = "arcane_bolt"
const ABILITY_MEND: String = "mend"

const ABILITY_ORDER: Array[String] = [
	ABILITY_MELEE_STRIKE,
	ABILITY_ARCANE_BOLT,
	ABILITY_MEND,
]

const ABILITIES: Dictionary = {
	ABILITY_MELEE_STRIKE: {
		"id": ABILITY_MELEE_STRIKE,
		"label": "Melee Strike",
		"hotkey": "1",
		"kind": "damage",
		"range": 3.5,
		"cooldown_ms": 1500,
	},
	ABILITY_ARCANE_BOLT: {
		"id": ABILITY_ARCANE_BOLT,
		"label": "Arcane Bolt",
		"hotkey": "2",
		"kind": "damage",
		"range": 20.0,
		"cooldown_ms": 2500,
	},
	ABILITY_MEND: {
		"id": ABILITY_MEND,
		"label": "Mend",
		"hotkey": "3",
		"kind": "heal",
		"range": 0.0,
		"cooldown_ms": 6000,
	},
}


static func xp_to_next(level: int) -> int:
	return maxi(1, level) * 100


static func max_hp_for_level(level: int) -> int:
	return PLAYER_BASE_MAX_HP + (maxi(1, level) - 1) * PLAYER_HP_PER_LEVEL


static func planar_distance(a: Vector3, b: Vector3) -> float:
	var dx: float = a.x - b.x
	var dz: float = a.z - b.z
	return sqrt(dx * dx + dz * dz)


static func is_valid_name(display_name: String) -> bool:
	var length: int = display_name.length()
	if length < 3 or length > 20:
		return false
	for i in range(length):
		var c: int = display_name.unicode_at(i)
		var is_upper: bool = c >= 65 and c <= 90
		var is_lower: bool = c >= 97 and c <= 122
		var is_digit: bool = c >= 48 and c <= 57
		var is_dash_or_underscore: bool = c == 45 or c == 95
		if not (is_upper or is_lower or is_digit or is_dash_or_underscore):
			return false
	return true


static func normalize_yaw(yaw: float) -> float:
	if not is_finite(yaw):
		return 0.0
	var wrapped: float = fmod(yaw + PI, TAU)
	if wrapped < 0.0:
		wrapped += TAU
	return wrapped - PI


static func forward_vector(yaw: float) -> Vector3:
	return Vector3(-sin(yaw), 0.0, -cos(yaw))


static func right_vector(yaw: float) -> Vector3:
	return Vector3(cos(yaw), 0.0, -sin(yaw))


static func clamp_to_zone(pos: Vector3) -> Vector3:
	return Vector3(
		clampf(pos.x, ZONE_MIN_X, ZONE_MAX_X),
		0.0,
		clampf(pos.z, ZONE_MIN_Z, ZONE_MAX_Z)
	)


static func step_movement(
	pos: Vector3,
	yaw: float,
	forward: int,
	strafe: int,
	run: bool,
	dt: float = TICK_DT
) -> Dictionary:
	var clean_yaw: float = normalize_yaw(yaw)
	var fwd: int = clampi(forward, -1, 1)
	var strf: int = clampi(strafe, -1, 1)

	if fwd == 0 and strf == 0:
		return {
			"position": clamp_to_zone(pos),
			"yaw": clean_yaw,
			"speed": 0.0,
		}

	var speed: float = WALK_SPEED
	if run:
		if fwd == -1:
			speed = BACKPEDAL_SPEED
		else:
			speed = RUN_SPEED

	var f_vec: Vector3 = forward_vector(clean_yaw)
	var r_vec: Vector3 = right_vector(clean_yaw)
	var move_dir: Vector3 = f_vec * float(fwd) + r_vec * float(strf)
	if fwd != 0 and strf != 0:
		move_dir *= INV_SQRT2

	var next_pos: Vector3 = clamp_to_zone(pos + move_dir * speed * dt)
	return {
		"position": next_pos,
		"yaw": clean_yaw,
		"speed": speed,
	}


static func encode_frame(message: Dictionary) -> PackedByteArray:
	var json_text: String = JSON.stringify(message)
	var payload: PackedByteArray = json_text.to_utf8_buffer()
	var payload_len: int = payload.size()
	if payload_len < 1 or payload_len > MAX_FRAME_BYTES:
		push_error("Protocol.encode_frame: invalid payload size %d" % payload_len)
		return PackedByteArray()

	var frame: PackedByteArray = PackedByteArray()
	frame.resize(4 + payload_len)
	frame[0] = (payload_len >> 24) & 0xFF
	frame[1] = (payload_len >> 16) & 0xFF
	frame[2] = (payload_len >> 8) & 0xFF
	frame[3] = payload_len & 0xFF
	for i in range(payload_len):
		frame[4 + i] = payload[i]
	return frame


## Decodes all complete frames from `buffer`.
## Returns { "messages": Array[Dictionary], "remaining": PackedByteArray, "error": String }
static func decode_frames(buffer: PackedByteArray) -> Dictionary:
	var messages: Array[Dictionary] = []
	var offset: int = 0
	var total: int = buffer.size()

	while total - offset >= 4:
		var payload_len: int = (
			(int(buffer[offset]) << 24)
			| (int(buffer[offset + 1]) << 16)
			| (int(buffer[offset + 2]) << 8)
			| int(buffer[offset + 3])
		)
		if payload_len < 1 or payload_len > MAX_FRAME_BYTES:
			return {
				"messages": messages,
				"remaining": PackedByteArray(),
				"error": "invalid_frame_length:%d" % payload_len,
			}

		if total - offset < 4 + payload_len:
			break

		var payload: PackedByteArray = buffer.slice(offset + 4, offset + 4 + payload_len)
		offset += 4 + payload_len

		var text: String = payload.get_string_from_utf8()
		var parsed: Variant = JSON.parse_string(text)
		if typeof(parsed) != TYPE_DICTIONARY:
			return {
				"messages": messages,
				"remaining": PackedByteArray(),
				"error": "invalid_json_object",
			}
		var msg_dict: Dictionary = parsed
		if not msg_dict.has("type") or typeof(msg_dict["type"]) != TYPE_STRING:
			return {
				"messages": messages,
				"remaining": PackedByteArray(),
				"error": "missing_message_type",
			}
		messages.append(msg_dict)

	var remaining: PackedByteArray = PackedByteArray()
	if offset < total:
		remaining = buffer.slice(offset, total)

	return {
		"messages": messages,
		"remaining": remaining,
		"error": "",
	}


static func vec3_from_dict(d: Dictionary) -> Vector3:
	return Vector3(
		float(d.get("x", 0.0)),
		float(d.get("y", 0.0)),
		float(d.get("z", 0.0))
	)


static func make_hello() -> Dictionary:
	return {
		"type": "Hello",
		"protocol_version": PROTOCOL_VERSION,
		"client_version": CLIENT_VERSION,
	}


static func make_login(display_name: String) -> Dictionary:
	return {
		"type": "Login",
		"name": display_name,
	}


static func make_move_input(
	seq: int,
	forward: int,
	strafe: int,
	turn: int,
	yaw: float,
	run: bool
) -> Dictionary:
	return {
		"type": "MoveInput",
		"seq": seq,
		"forward": clampi(forward, -1, 1),
		"strafe": clampi(strafe, -1, 1),
		"turn": clampi(turn, -1, 1),
		"yaw": normalize_yaw(yaw),
		"run": run,
	}


static func make_target_select(target_id: int) -> Dictionary:
	return {
		"type": "TargetSelect",
		"target_id": target_id if target_id > 0 else null,
	}


static func make_ability_use(ability_id: String, target_id: int = 0) -> Dictionary:
	return {
		"type": "AbilityUse",
		"ability_id": ability_id,
		"target_id": target_id if target_id > 0 else null,
	}


static func make_chat_send(text: String, channel: String = "zone") -> Dictionary:
	return {
		"type": "ChatSend",
		"channel": channel,
		"text": text,
	}


static func make_ping(nonce: int, client_time_ms: int) -> Dictionary:
	return {
		"type": "Ping",
		"nonce": nonce,
		"client_time_ms": client_time_ms,
	}
