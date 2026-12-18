class_name RemotePlayer
extends Node3D

## Remote player entity with 100 ms snapshot interpolation buffer.

const INTERP_DELAY_MS: float = 100.0
const MAX_BUFFER_SNAPSHOTS: int = 24

var entity_id: int = 0
var display_name: String = "Player"

var _avatar: PlayerAvatar
var _snapshots: Array[Dictionary] = []


func setup(p_entity_id: int, p_name: String, initial_pos: Vector3, initial_yaw: float) -> void:
	entity_id = p_entity_id
	display_name = p_name
	position = initial_pos
	rotation.y = Protocol.normalize_yaw(initial_yaw)

	_avatar = PlayerAvatar.new()
	_avatar.setup(entity_id, display_name, false)
	add_child(_avatar)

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


func _process(_delta: float) -> void:
	if _snapshots.is_empty():
		return
	var render_time_ms: float = float(Time.get_ticks_msec()) - INTERP_DELAY_MS
	var sampled: Dictionary = sample_snapshot_buffer(_snapshots, render_time_ms)
	position = sampled["position"]
	rotation.y = float(sampled["yaw"])
	if _avatar != null:
		_avatar.current_speed = float(sampled["speed"])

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
