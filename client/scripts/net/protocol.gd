class_name Protocol
extends RefCounted

## Protocol v0.5 constants and helpers matching /protocol/messages.md.

const PROTOCOL_VERSION: int = 5
const CLIENT_VERSION: String = "0.7.0"
const DEFAULT_HOST: String = "127.0.0.1"
const DEFAULT_PORT: int = 7777

const SERVER_TICK_RATE: int = 20
const TICK_DT: float = 0.05

const MAX_FRAME_BYTES: int = 65536
const PING_INTERVAL_SEC: float = 1.5
const CHAT_MAX_LEN: int = 256

# Account & character constants (v0.3+)
const MAX_CHARACTERS_PER_ACCOUNT: int = 5
const PASSWORD_MIN_LEN: int = 8
const PASSWORD_MAX_LEN: int = 128
const EMAIL_MIN_LEN: int = 5
const EMAIL_MAX_LEN: int = 254

# 6 stylized Knight armor/cape palettes (indices 0..=5)
const APPEARANCE_PALETTES: Array[Dictionary] = [
	{"id": 0, "name": "Royal Blue", "color": Color(0.24, 0.46, 0.86)},
	{"id": 1, "name": "Crimson", "color": Color(0.80, 0.22, 0.24)},
	{"id": 2, "name": "Emerald", "color": Color(0.20, 0.66, 0.36)},
	{"id": 3, "name": "Gold", "color": Color(0.88, 0.72, 0.24)},
	{"id": 4, "name": "Violet", "color": Color(0.56, 0.34, 0.82)},
	{"id": 5, "name": "Obsidian", "color": Color(0.24, 0.26, 0.32)},
]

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

# Classes, resources, GCD & combat constants (v0.4)
const CLASS_WARRIOR: String = "warrior"
const CLASS_MAGE: String = "mage"
const CLASS_CLERIC: String = "cleric"
const DEFAULT_CLASS_ID: String = CLASS_WARRIOR

const CLASS_ORDER: Array[String] = [
	CLASS_WARRIOR,
	CLASS_MAGE,
	CLASS_CLERIC,
]

const GCD_MS: int = 1000
const MAX_RESOURCE: int = 100
const PLAYER_BASE_MAX_HP: int = 130
const PLAYER_HP_PER_LEVEL: int = 26

# Warrior abilities
const ABILITY_HEROIC_STRIKE: String = "heroic_strike"
const ABILITY_WHIRLWIND: String = "whirlwind"
const ABILITY_SHIELD_WALL: String = "shield_wall"
const ABILITY_SECOND_WIND: String = "second_wind"

# Mage abilities
const ABILITY_FIREBALL: String = "fireball"
const ABILITY_FROST_NOVA: String = "frost_nova"
const ABILITY_ARCANE_BARRAGE: String = "arcane_barrage"
const ABILITY_ARCANE_BARRIER: String = "arcane_barrier"

# Cleric abilities
const ABILITY_SMITE: String = "smite"
const ABILITY_HOLY_BURN: String = "holy_burn"
const ABILITY_FLASH_HEAL: String = "flash_heal"
const ABILITY_BLESSING_OF_LIGHT: String = "blessing_of_light"

const CLASSES: Dictionary = {
	CLASS_WARRIOR: {
		"id": CLASS_WARRIOR,
		"name": "Warrior",
		"role": "Melee Bruiser / Tank",
		"resource_type": "rage",
		"resource_label": "Rage",
		"start_resource": 0,
		"max_resource": 100,
		"base_hp": 130,
		"hp_per_level": 26,
		"color": Color(0.88, 0.38, 0.30),
		"abilities": [
			ABILITY_HEROIC_STRIKE,
			ABILITY_WHIRLWIND,
			ABILITY_SHIELD_WALL,
			ABILITY_SECOND_WIND,
		],
	},
	CLASS_MAGE: {
		"id": CLASS_MAGE,
		"name": "Mage",
		"role": "Ranged Arcane DPS",
		"resource_type": "mana",
		"resource_label": "Mana",
		"start_resource": 100,
		"max_resource": 100,
		"base_hp": 85,
		"hp_per_level": 16,
		"color": Color(0.36, 0.72, 1.0),
		"abilities": [
			ABILITY_FIREBALL,
			ABILITY_FROST_NOVA,
			ABILITY_ARCANE_BARRAGE,
			ABILITY_ARCANE_BARRIER,
		],
	},
	CLASS_CLERIC: {
		"id": CLASS_CLERIC,
		"name": "Cleric",
		"role": "Holy Healer / Support",
		"resource_type": "mana",
		"resource_label": "Mana",
		"start_resource": 100,
		"max_resource": 100,
		"base_hp": 105,
		"hp_per_level": 20,
		"color": Color(0.96, 0.84, 0.38),
		"abilities": [
			ABILITY_SMITE,
			ABILITY_HOLY_BURN,
			ABILITY_FLASH_HEAL,
			ABILITY_BLESSING_OF_LIGHT,
		],
	},
}

const ABILITIES: Dictionary = {
	# Warrior
	ABILITY_HEROIC_STRIKE: {
		"id": ABILITY_HEROIC_STRIKE,
		"class_id": CLASS_WARRIOR,
		"label": "Heroic Strike",
		"hotkey": "1",
		"kind": "damage",
		"target_mode": "enemy",
		"range": 3.5,
		"cooldown_ms": 1500,
		"resource_type": "rage",
		"resource_cost": 0,
		"resource_gain": 20,
		"desc": "Melee strike (+20 Rage)",
	},
	ABILITY_WHIRLWIND: {
		"id": ABILITY_WHIRLWIND,
		"class_id": CLASS_WARRIOR,
		"label": "Whirlwind",
		"hotkey": "2",
		"kind": "aoe",
		"target_mode": "aoe",
		"range": 5.0,
		"cooldown_ms": 5000,
		"resource_type": "rage",
		"resource_cost": 30,
		"resource_gain": 0,
		"desc": "5m melee AoE (30 Rage)",
	},
	ABILITY_SHIELD_WALL: {
		"id": ABILITY_SHIELD_WALL,
		"class_id": CLASS_WARRIOR,
		"label": "Shield Wall",
		"hotkey": "3",
		"kind": "buff",
		"target_mode": "self",
		"range": 0.0,
		"cooldown_ms": 15000,
		"resource_type": "rage",
		"resource_cost": 20,
		"resource_gain": 0,
		"desc": "50% DR for 6s (20 Rage)",
	},
	ABILITY_SECOND_WIND: {
		"id": ABILITY_SECOND_WIND,
		"class_id": CLASS_WARRIOR,
		"label": "Second Wind",
		"hotkey": "4",
		"kind": "heal",
		"target_mode": "self",
		"range": 0.0,
		"cooldown_ms": 12000,
		"resource_type": "rage",
		"resource_cost": 0,
		"resource_gain": 15,
		"desc": "Self heal (+15 Rage)",
	},
	# Mage
	ABILITY_FIREBALL: {
		"id": ABILITY_FIREBALL,
		"class_id": CLASS_MAGE,
		"label": "Fireball",
		"hotkey": "1",
		"kind": "damage",
		"target_mode": "enemy",
		"range": 22.0,
		"cooldown_ms": 2000,
		"resource_type": "mana",
		"resource_cost": 15,
		"resource_gain": 0,
		"desc": "Ranged fire bolt (15 Mana)",
	},
	ABILITY_FROST_NOVA: {
		"id": ABILITY_FROST_NOVA,
		"class_id": CLASS_MAGE,
		"label": "Frost Nova",
		"hotkey": "2",
		"kind": "aoe",
		"target_mode": "aoe",
		"range": 6.0,
		"cooldown_ms": 10000,
		"resource_type": "mana",
		"resource_cost": 25,
		"resource_gain": 0,
		"desc": "6m AoE + 4s Root (25 Mana)",
	},
	ABILITY_ARCANE_BARRAGE: {
		"id": ABILITY_ARCANE_BARRAGE,
		"class_id": CLASS_MAGE,
		"label": "Arcane Barrage",
		"hotkey": "3",
		"kind": "damage",
		"target_mode": "enemy",
		"range": 20.0,
		"cooldown_ms": 4000,
		"resource_type": "mana",
		"resource_cost": 20,
		"resource_gain": 0,
		"desc": "Ranged arcane burst (20 Mana)",
	},
	ABILITY_ARCANE_BARRIER: {
		"id": ABILITY_ARCANE_BARRIER,
		"class_id": CLASS_MAGE,
		"label": "Arcane Barrier",
		"hotkey": "4",
		"kind": "buff",
		"target_mode": "self",
		"range": 0.0,
		"cooldown_ms": 12000,
		"resource_type": "mana",
		"resource_cost": 20,
		"resource_gain": 0,
		"desc": "35% DR 6s + heal (20 Mana)",
	},
	# Cleric
	ABILITY_SMITE: {
		"id": ABILITY_SMITE,
		"class_id": CLASS_CLERIC,
		"label": "Smite",
		"hotkey": "1",
		"kind": "damage",
		"target_mode": "enemy",
		"range": 18.0,
		"cooldown_ms": 1800,
		"resource_type": "mana",
		"resource_cost": 12,
		"resource_gain": 0,
		"desc": "Ranged holy damage (12 Mana)",
	},
	ABILITY_HOLY_BURN: {
		"id": ABILITY_HOLY_BURN,
		"class_id": CLASS_CLERIC,
		"label": "Holy Burn",
		"hotkey": "2",
		"kind": "damage",
		"target_mode": "enemy",
		"range": 18.0,
		"cooldown_ms": 6000,
		"resource_type": "mana",
		"resource_cost": 20,
		"resource_gain": 0,
		"desc": "Damage + 6s Burn DoT (20 Mana)",
	},
	ABILITY_FLASH_HEAL: {
		"id": ABILITY_FLASH_HEAL,
		"class_id": CLASS_CLERIC,
		"label": "Flash Heal",
		"hotkey": "3",
		"kind": "heal",
		"target_mode": "friendly",
		"range": 20.0,
		"cooldown_ms": 3000,
		"resource_type": "mana",
		"resource_cost": 20,
		"resource_gain": 0,
		"desc": "Heal ally or self (20 Mana)",
	},
	ABILITY_BLESSING_OF_LIGHT: {
		"id": ABILITY_BLESSING_OF_LIGHT,
		"class_id": CLASS_CLERIC,
		"label": "Blessing",
		"hotkey": "4",
		"kind": "heal",
		"target_mode": "friendly",
		"range": 20.0,
		"cooldown_ms": 10000,
		"resource_type": "mana",
		"resource_cost": 25,
		"resource_gain": 0,
		"desc": "8s HoT on ally/self (25 Mana)",
	},
}

const STATUS_EFFECTS: Dictionary = {
	"shield_wall": {
		"id": "shield_wall",
		"label": "Shield Wall",
		"short": "SHIELD",
		"kind": "buff",
		"color": Color(0.92, 0.72, 0.28),
	},
	"arcane_barrier": {
		"id": "arcane_barrier",
		"label": "Arcane Barrier",
		"short": "BARRIER",
		"kind": "buff",
		"color": Color(0.42, 0.78, 1.0),
	},
	"frozen": {
		"id": "frozen",
		"label": "Frozen",
		"short": "FROZEN",
		"kind": "debuff",
		"color": Color(0.55, 0.90, 1.0),
	},
	"burning": {
		"id": "burning",
		"label": "Burning",
		"short": "BURN",
		"kind": "debuff",
		"color": Color(1.0, 0.52, 0.22),
	},
	"blessed": {
		"id": "blessed",
		"label": "Blessed",
		"short": "BLESSED",
		"kind": "buff",
		"color": Color(0.46, 0.96, 0.56),
	},
}


static func xp_to_next(level: int) -> int:
	return maxi(1, level) * 100


static func is_valid_class_id(class_id: String) -> bool:
	return CLASSES.has(class_id)


static func normalize_class_id(class_id: Variant) -> String:
	if class_id is String and CLASSES.has(class_id):
		return class_id
	return DEFAULT_CLASS_ID


static func get_class_info(class_id: String) -> Dictionary:
	return CLASSES[normalize_class_id(class_id)]


static func get_class_display_name(class_id: String) -> String:
	return str(get_class_info(class_id)["name"])


static func get_class_color(class_id: String) -> Color:
	return get_class_info(class_id)["color"] as Color


static func get_class_abilities(class_id: String) -> Array[String]:
	var raw: Array = get_class_info(class_id)["abilities"]
	var out: Array[String] = []
	for aid in raw:
		out.append(str(aid))
	return out


static func get_ability_for_slot(class_id: String, slot_index: int) -> String:
	var list: Array[String] = get_class_abilities(class_id)
	if slot_index >= 0 and slot_index < list.size():
		return list[slot_index]
	return ""


static func get_ability_info(ability_id: String) -> Dictionary:
	if ABILITIES.has(ability_id):
		return ABILITIES[ability_id]
	if ItemCatalog.has_item(ability_id):
		return {"id": ability_id, "label": ItemCatalog.get_item_name(ability_id), "kind": "heal"}
	return {}


static func get_effect_info(effect_id: String) -> Dictionary:
	if STATUS_EFFECTS.has(effect_id):
		return STATUS_EFFECTS[effect_id]
	return {
		"id": effect_id,
		"label": effect_id.capitalize(),
		"short": effect_id.to_upper(),
		"kind": "buff",
		"color": Color(0.80, 0.85, 0.95),
	}


static func normalize_effects(raw_effects: Variant) -> Array[Dictionary]:
	var out: Array[Dictionary] = []
	if not (raw_effects is Array):
		return out
	for entry in raw_effects:
		if entry is Dictionary:
			var eid: String = str(entry.get("id", ""))
			var rem: int = maxi(0, int(entry.get("remaining_ms", 0)))
			if not eid.is_empty():
				out.append({
					"id": eid,
					"remaining_ms": rem,
				})
	return out


static func max_hp_for_level(level: int, class_id: String = DEFAULT_CLASS_ID) -> int:
	var info: Dictionary = get_class_info(class_id)
	var base_hp: int = int(info["base_hp"])
	var per_lvl: int = int(info["hp_per_level"])
	return base_hp + (maxi(1, level) - 1) * per_lvl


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


static func is_valid_email(raw_email: String) -> bool:
	var trimmed: String = raw_email.strip_edges()
	var length: int = trimmed.length()
	if length < EMAIL_MIN_LEN or length > EMAIL_MAX_LEN:
		return false
	var at_count: int = 0
	var at_idx: int = -1
	for i in range(length):
		var c: int = trimmed.unicode_at(i)
		if c <= 32 or c == 127:
			return false
		if c == 64: # '@'
			at_count += 1
			at_idx = i
	if at_count != 1 or at_idx <= 0 or at_idx >= length - 1:
		return false
	var domain: String = trimmed.substr(at_idx + 1)
	var dot_idx: int = domain.find(".")
	if dot_idx <= 0 or dot_idx >= domain.length() - 1:
		return false
	if domain.begins_with(".") or domain.ends_with(".") or domain.contains(".."):
		return false
	return true


static func is_valid_password(password: String) -> bool:
	var length: int = password.length()
	return length >= PASSWORD_MIN_LEN and length <= PASSWORD_MAX_LEN


static func is_valid_appearance(appearance: Dictionary) -> bool:
	if not appearance.has("primary_color") or not appearance.has("accent_color"):
		return false
	var p: int = int(appearance["primary_color"])
	var a: int = int(appearance["accent_color"])
	return p >= 0 and p < APPEARANCE_PALETTES.size() and a >= 0 and a < APPEARANCE_PALETTES.size()


static func normalize_appearance(appearance: Variant) -> Dictionary:
	var primary: int = 0
	var accent: int = 3
	if appearance is Dictionary:
		var d: Dictionary = appearance
		primary = clampi(int(d.get("primary_color", 0)), 0, APPEARANCE_PALETTES.size() - 1)
		accent = clampi(int(d.get("accent_color", 3)), 0, APPEARANCE_PALETTES.size() - 1)
	return {
		"primary_color": primary,
		"accent_color": accent,
	}


static func get_palette_color(index: int) -> Color:
	var clamped: int = clampi(index, 0, APPEARANCE_PALETTES.size() - 1)
	return APPEARANCE_PALETTES[clamped]["color"] as Color


static func get_palette_name(index: int) -> String:
	var clamped: int = clampi(index, 0, APPEARANCE_PALETTES.size() - 1)
	return str(APPEARANCE_PALETTES[clamped]["name"])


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


static func make_auth_register(email: String, password: String) -> Dictionary:
	return {
		"type": "AuthRegister",
		"email": email.strip_edges(),
		"password": password,
	}


static func make_auth_login(email: String, password: String) -> Dictionary:
	return {
		"type": "AuthLogin",
		"email": email.strip_edges(),
		"password": password,
	}


static func make_auth_logout() -> Dictionary:
	return {
		"type": "AuthLogout",
	}


static func make_character_list() -> Dictionary:
	return {
		"type": "CharacterList",
	}


static func make_character_create(
	char_name: String,
	class_id: String = DEFAULT_CLASS_ID,
	primary_color: int = 0,
	accent_color: int = 3
) -> Dictionary:
	return {
		"type": "CharacterCreate",
		"name": char_name.strip_edges(),
		"class_id": normalize_class_id(class_id),
		"appearance": normalize_appearance({
			"primary_color": primary_color,
			"accent_color": accent_color,
		}),
	}


static func make_character_delete(character_id: int) -> Dictionary:
	return {
		"type": "CharacterDelete",
		"character_id": character_id,
	}


static func make_character_enter_world(character_id: int) -> Dictionary:
	return {
		"type": "CharacterEnterWorld",
		"character_id": character_id,
	}


static func make_return_to_character_select() -> Dictionary:
	return {
		"type": "ReturnToCharacterSelect",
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

static func make_loot_pickup(loot_id: int) -> Dictionary:
	return {
		"type": "LootPickup",
		"loot_id": loot_id,
	}


static func make_item_equip(bag_slot: int) -> Dictionary:
	return {
		"type": "ItemEquip",
		"bag_slot": bag_slot,
	}


static func make_item_unequip(equip_slot: String) -> Dictionary:
	return {
		"type": "ItemUnequip",
		"equip_slot": equip_slot,
	}


static func make_item_use(bag_slot: int) -> Dictionary:
	return {
		"type": "ItemUse",
		"bag_slot": bag_slot,
	}


static func make_item_drop(bag_slot: int) -> Dictionary:
	return {
		"type": "ItemDrop",
		"bag_slot": bag_slot,
	}
