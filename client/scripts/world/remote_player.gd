class_name RemotePlayer
extends Node3D

## Remote entity (other player or authoritative NPC) with 100 ms snapshot
## interpolation buffer, combat state, and click-target hitbox.

const INTERP_DELAY_MS: float = 100.0
const MAX_BUFFER_SNAPSHOTS: int = 24

var entity_id: int = 0
var display_name: String = "Entity"
var kind: String = "player"
var archetype: String = "player"
var class_id: String = Protocol.DEFAULT_CLASS_ID
var level: int = 1
var hp: int = 100
var max_hp: int = 100
var resource_type: String = ""
var resource: int = 0
var max_resource: int = 0
var state: String = "alive"
var target_id: int = 0
var effects: Array[Dictionary] = []

var _avatar: PlayerAvatar
var _terrain: TerrainSampler
var _hitbox: StaticBody3D
var _snapshots: Array[Dictionary] = []


func setup(
	p_entity_id: int,
	p_name: String,
	initial_pos: Vector3,
	initial_yaw: float,
	p_kind: String = "player",
	p_archetype: String = "player",
	p_stats: Dictionary = {},
	p_terrain: TerrainSampler = null
) -> void:
	_terrain = p_terrain
	entity_id = p_entity_id
	display_name = p_name
	kind = p_kind
	archetype = p_archetype if not p_archetype.is_empty() else p_kind
	class_id = Protocol.normalize_class_id(p_stats.get("class_id", Protocol.DEFAULT_CLASS_ID))
	level = maxi(1, int(p_stats.get("level", 1)))
	max_hp = maxi(1, int(p_stats.get("max_hp", Protocol.PLAYER_BASE_MAX_HP)))
	hp = clampi(int(p_stats.get("hp", max_hp)), 0, max_hp)
	if kind == "player":
		var cinfo: Dictionary = Protocol.get_class_info(class_id)
		resource_type = str(p_stats.get("resource_type", cinfo["resource_type"]))
		max_resource = maxi(1, int(p_stats.get("max_resource", cinfo["max_resource"])))
		resource = clampi(int(p_stats.get("resource", cinfo["start_resource"])), 0, max_resource)
	else:
		resource_type = ""
		resource = 0
		max_resource = 0
	state = str(p_stats.get("state", "alive"))
	effects = Protocol.normalize_effects(p_stats.get("effects", []))

	position = initial_pos
	rotation.y = Protocol.normalize_yaw(initial_yaw)

	_avatar = PlayerAvatar.new()
	_avatar.setup(entity_id, display_name, false, kind, archetype, level, hp, max_hp, state, p_stats.get("appearance", null), class_id)
	add_child(_avatar)

	# Click-target collision hitbox
	_hitbox = StaticBody3D.new()
	_hitbox.name = "ClickHitbox"
	_hitbox.set_meta("entity_id", entity_id)
	var shape_node := CollisionShape3D.new()
	var cap := CapsuleShape3D.new()
	if archetype == "timber_wolf" or archetype == "wild_boar":
		cap.radius = 0.65
		cap.height = 1.4
		shape_node.position = Vector3(0.0, 0.70, 0.0)
	else:
		cap.radius = 0.60
		cap.height = 2.0
		shape_node.position = Vector3(0.0, 1.0, 0.0)
	shape_node.shape = cap
	_hitbox.add_child(shape_node)
	add_child(_hitbox)

	_snapshots.clear()
	push_snapshot(initial_pos, initial_yaw, 0.0, float(Time.get_ticks_msec()))


func push_snapshot(pos: Vector3, yaw: float, speed: float, recv_time_ms: float = -1.0) -> void:
	var t_ms: float = recv_time_ms if recv_time_ms >= 0.0 else float(Time.get_ticks_msec())
	_snapshots.append({
		"time_ms": t_ms,
		"position": pos,
		"yaw": Protocol.normalize_yaw(yaw),
		"speed": speed,
	})
	while _snapshots.size() > MAX_BUFFER_SNAPSHOTS:
		_snapshots.pop_front()


func update_combat_state(
	p_hp: int,
	p_max_hp: int,
	p_state: String,
	p_target_id: int,
	p_resource: int = -1,
	p_max_resource: int = -1,
	p_effects: Variant = null
) -> void:
	max_hp = maxi(1, p_max_hp)
	hp = clampi(p_hp, 0, max_hp)
	if kind == "player":
		if p_max_resource > 0:
			max_resource = p_max_resource
		if p_resource >= 0:
			resource = clampi(p_resource, 0, maxi(1, max_resource))
	if p_effects != null:
		effects = Protocol.normalize_effects(p_effects)
	state = p_state if not p_state.is_empty() else "alive"
	if state == "dead":
		effects.clear()
	target_id = p_target_id
	if _avatar != null:
		_avatar.update_stats(hp, max_hp, state)


func set_targeted(targeted: bool) -> void:
	if _avatar != null:
		_avatar.set_targeted(targeted)


func play_hit_flash(is_heal: bool = false) -> void:
	if _avatar != null:
		_avatar.play_hit_flash(is_heal)


func play_attack_lunge(ability_id: String = "") -> void:
	if _avatar != null:
		_avatar.play_attack_lunge(ability_id)


func get_overhead_pos() -> Vector3:
	var h: float = _avatar.get_nameplate_height() if _avatar != null else 2.0
	return position + Vector3(0.0, h + 0.15, 0.0)


func to_target_info(local_pos: Vector3) -> Dictionary:
	return {
		"entity_id": entity_id,
		"name": display_name,
		"kind": kind,
		"archetype": archetype,
		"class_id": class_id if kind == "player" else "",
		"level": level,
		"hp": hp,
		"max_hp": max_hp,
		"resource_type": resource_type,
		"resource": resource,
		"max_resource": max_resource,
		"effects": effects,
		"state": state,
		"distance": Protocol.planar_distance(local_pos, position),
	}


func _process(_delta: float) -> void:
	if _snapshots.is_empty():
		return
	var render_time_ms: float = float(Time.get_ticks_msec()) - INTERP_DELAY_MS
	var sampled: Dictionary = sample_snapshot_buffer(_snapshots, render_time_ms)
	var interp_pos: Vector3 = sampled["position"]
	if _terrain != null:
		interp_pos.y = _terrain.height_at(interp_pos.x, interp_pos.z)
	position = interp_pos
	rotation.y = float(sampled["yaw"])
	if _avatar != null:
		_avatar.current_speed = 0.0 if state == "dead" else float(sampled["speed"])

	# Prune snapshots well behind render time while keeping at least 2 entries
	while _snapshots.size() > 2 and float(_snapshots[1]["time_ms"]) < render_time_ms:
		_snapshots.pop_front()


## Pure helper for snapshot interpolation (unit-tested headless).
static func sample_snapshot_buffer(snapshots: Array, render_time_ms: float) -> Dictionary:
	var count: int = snapshots.size()
	if count == 0:
		return {
			"position": Vector3.ZERO,
			"yaw": 0.0,
			"speed": 0.0,
		}
	if count == 1 or render_time_ms <= float(snapshots[0]["time_ms"]):
		var first: Dictionary = snapshots[0]
		return {
			"position": first["position"],
			"yaw": float(first["yaw"]),
			"speed": float(first["speed"]),
		}
	var last: Dictionary = snapshots[count - 1]
	if render_time_ms >= float(last["time_ms"]):
		return {
			"position": last["position"],
			"yaw": float(last["yaw"]),
			"speed": float(last["speed"]),
		}

	for i in range(count - 1):
		var a: Dictionary = snapshots[i]
		var b: Dictionary = snapshots[i + 1]
		var ta: float = float(a["time_ms"])
		var tb: float = float(b["time_ms"])
		if render_time_ms >= ta and render_time_ms <= tb:
			var span: float = tb - ta
			var alpha: float = 0.0 if span <= 0.0001 else clampf((render_time_ms - ta) / span, 0.0, 1.0)
			var pos: Vector3 = (a["position"] as Vector3).lerp(b["position"] as Vector3, alpha)
			var yaw: float = Protocol.normalize_yaw(lerp_angle(float(a["yaw"]), float(b["yaw"]), alpha))
			var spd: float = lerpf(float(a["speed"]), float(b["speed"]), alpha)
			return {
				"position": pos,
				"yaw": yaw,
				"speed": spd,
			}

	return {
		"position": last["position"],
		"yaw": float(last["yaw"]),
		"speed": float(last["speed"]),
	}
