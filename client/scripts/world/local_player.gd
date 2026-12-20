class_name LocalPlayer
extends Node3D

## Local player controller with WoW-style third-person camera, fixed 20 Hz MoveInput
## streaming, client-side prediction, authoritative server reconciliation,
## click/Tab targeting, and combat ability hotkeys.

signal move_input_ready(seq: int, forward: int, strafe: int, turn: int, yaw: float, run: bool)
signal run_mode_changed(is_running: bool)
signal world_clicked(screen_pos: Vector2)
signal tab_target_requested
signal clear_target_requested
signal ability_requested(ability_id: String)

const MIN_ZOOM: float = 3.5
const MAX_ZOOM: float = 18.0
const DEFAULT_ZOOM: float = 8.5
const ZOOM_STEP: float = 1.0

const MIN_PITCH: float = -1.25
const MAX_PITCH: float = 0.35
const MOUSE_SENSITIVITY: float = 0.0055
const CLICK_MAX_DRAG_PX: float = 6.0
const CLICK_MAX_HOLD_MS: int = 350

const RECONCILE_SNAP_DIST: float = 2.5
const RECONCILE_EPSILON: float = 0.02
const RECONCILE_BLEND: float = 0.35

var entity_id: int = 0
var display_name: String = "Player"
var input_blocked: bool = false
var run_enabled: bool = true

var class_id: String = Protocol.DEFAULT_CLASS_ID
var level: int = 1
var hp: int = 130
var max_hp: int = 130
var resource_type: String = "rage"
var resource: int = 0
var max_resource: int = Protocol.MAX_RESOURCE
var xp: int = 0
var xp_to_next: int = 100
var state: String = "alive"
var effects: Array[Dictionary] = []

var _avatar: PlayerAvatar
var _terrain: TerrainSampler
var _camera_pivot: Node3D
var _camera: Camera3D

var _char_yaw: float = 0.0
var _cam_yaw: float = 0.0
var _cam_pitch: float = -0.35
var _cam_zoom: float = DEFAULT_ZOOM

var _lmb_down: bool = false
var _rmb_down: bool = false
var _lmb_press_pos: Vector2 = Vector2.ZERO
var _lmb_press_time_ms: int = 0
var _lmb_dragged: bool = false

var _tick_accum: float = 0.0
var _seq: int = 0
var _prev_sim_pos: Vector3 = Vector3.ZERO
var _sim_pos: Vector3 = Vector3.ZERO
var _last_sent_moving: bool = false
var _pending_inputs: Array[Dictionary] = []


func setup(
	p_entity_id: int,
	p_name: String,
	spawn_pos: Vector3,
	spawn_yaw: float,
	p_stats: Dictionary = {},
	p_terrain: TerrainSampler = null
) -> void:
	_terrain = p_terrain
	entity_id = p_entity_id
	display_name = p_name
	class_id = Protocol.normalize_class_id(p_stats.get("class_id", Protocol.DEFAULT_CLASS_ID))
	var cinfo: Dictionary = Protocol.get_class_info(class_id)
	level = maxi(1, int(p_stats.get("level", 1)))
	max_hp = maxi(1, int(p_stats.get("max_hp", Protocol.max_hp_for_level(level, class_id))))
	hp = clampi(int(p_stats.get("hp", max_hp)), 0, max_hp)
	resource_type = str(p_stats.get("resource_type", cinfo["resource_type"]))
	max_resource = maxi(1, int(p_stats.get("max_resource", cinfo["max_resource"])))
	resource = clampi(int(p_stats.get("resource", cinfo["start_resource"])), 0, max_resource)
	xp = maxi(0, int(p_stats.get("xp", 0)))
	xp_to_next = maxi(1, int(p_stats.get("xp_to_next", Protocol.xp_to_next(level))))
	state = str(p_stats.get("state", "alive"))
	effects = Protocol.normalize_effects(p_stats.get("effects", []))

	_sim_pos = _snap_to_terrain(Protocol.clamp_to_zone(spawn_pos))
	_prev_sim_pos = _sim_pos
	_char_yaw = Protocol.normalize_yaw(spawn_yaw)
	_cam_yaw = _char_yaw
	_seq = 0
	_tick_accum = 0.0
	_pending_inputs.clear()
	_last_sent_moving = false

	position = _sim_pos

	_avatar = PlayerAvatar.new()
	_avatar.setup(entity_id, display_name, true, "player", "player", level, hp, max_hp, state, p_stats.get("appearance", null), class_id)
	_avatar.rotation.y = _char_yaw
	add_child(_avatar)

	_camera_pivot = Node3D.new()
	_camera_pivot.name = "CameraPivot"
	_camera_pivot.position = Vector3(0.0, 1.55, 0.0)
	add_child(_camera_pivot)

	_camera = Camera3D.new()
	_camera.name = "ThirdPersonCamera"
	_camera.fov = 65.0
	_camera.near = 0.1
	_camera.far = 350.0
	_camera.current = true
	_camera_pivot.add_child(_camera)

	_update_camera_transform()


func get_sim_position() -> Vector3:
	return _sim_pos


func get_camera() -> Camera3D:
	return _camera


func is_dead() -> bool:
	return state == "dead"


func get_overhead_pos() -> Vector3:
	var h: float = _avatar.get_nameplate_height() if _avatar != null else 2.2
	return position + Vector3(0.0, h + 0.15, 0.0)


func update_combat_state(
	p_hp: int,
	p_max_hp: int,
	p_state: String,
	p_resource: int = -1,
	p_max_resource: int = -1,
	p_effects: Variant = null
) -> void:
	max_hp = maxi(1, p_max_hp)
	hp = clampi(p_hp, 0, max_hp)
	if p_max_resource > 0:
		max_resource = p_max_resource
	if p_resource >= 0:
		resource = clampi(p_resource, 0, max_resource)
	if p_effects != null:
		effects = Protocol.normalize_effects(p_effects)
	var prev_state: String = state
	state = p_state if not p_state.is_empty() else "alive"
	if state == "dead" and prev_state != "dead":
		_pending_inputs.clear()
		_last_sent_moving = false
		effects.clear()
	if _avatar != null:
		_avatar.update_stats(hp, max_hp, state, level)


func update_progression(p_level: int, p_xp: int, p_xp_to_next: int, p_max_hp: int, leveled_up: bool) -> void:
	level = maxi(1, p_level)
	xp = maxi(0, p_xp)
	xp_to_next = maxi(1, p_xp_to_next)
	max_hp = maxi(1, p_max_hp)
	if leveled_up:
		hp = max_hp
		if resource_type == "mana":
			resource = max_resource
	if _avatar != null:
		_avatar.update_stats(hp, max_hp, state, level)


func play_hit_flash(is_heal: bool = false) -> void:
	if _avatar != null:
		_avatar.play_hit_flash(is_heal)


func play_attack_lunge(ability_id: String = "") -> void:
	if _avatar != null:
		_avatar.play_attack_lunge(ability_id)


func reconcile_from_snapshot(server_pos: Vector3, server_yaw: float, last_processed_seq: int) -> void:
	if is_dead():
		_pending_inputs.clear()
		_sim_pos = _snap_to_terrain(Protocol.clamp_to_zone(server_pos))
		_prev_sim_pos = _sim_pos
		return

	# Drop all inputs already processed by the server
	var remaining: Array[Dictionary] = []
	for inp in _pending_inputs:
		if int(inp["seq"]) > last_processed_seq:
			remaining.append(inp)
	_pending_inputs = remaining

	# Replay unacknowledged inputs on top of authoritative server position
	var reconciled_pos: Vector3 = _snap_to_terrain(Protocol.clamp_to_zone(server_pos))
	for inp in _pending_inputs:
		var stepped: Dictionary = Protocol.step_movement(
			reconciled_pos,
			float(inp["yaw"]),
			int(inp["forward"]),
			int(inp["strafe"]),
			bool(inp["run"]),
			Protocol.TICK_DT
		)
		reconciled_pos = _snap_to_terrain(stepped["position"])

	var err_dist: float = reconciled_pos.distance_to(_sim_pos)
	if err_dist > RECONCILE_SNAP_DIST:
		_sim_pos = reconciled_pos
		_prev_sim_pos = reconciled_pos
		_char_yaw = Protocol.normalize_yaw(server_yaw)
	elif err_dist > RECONCILE_EPSILON:
		_sim_pos = _sim_pos.lerp(reconciled_pos, RECONCILE_BLEND)


func _unhandled_input(event: InputEvent) -> void:
	if input_blocked:
		_release_mouse_buttons()
		return

	if event is InputEventMouseButton:
		var mb: InputEventMouseButton = event
		if mb.button_index == MOUSE_BUTTON_LEFT:
			if mb.pressed:
				_lmb_down = true
				_lmb_press_pos = mb.position
				_lmb_press_time_ms = Time.get_ticks_msec()
				_lmb_dragged = false
			else:
				var was_click: bool = _lmb_down and not _lmb_dragged and (Time.get_ticks_msec() - _lmb_press_time_ms) <= CLICK_MAX_HOLD_MS
				_lmb_down = false
				_sync_mouse_capture()
				if was_click:
					world_clicked.emit(_lmb_press_pos)
		elif mb.button_index == MOUSE_BUTTON_RIGHT:
			_rmb_down = mb.pressed
			if _rmb_down and not is_dead():
				_char_yaw = _cam_yaw
			_sync_mouse_capture()
		elif mb.button_index == MOUSE_BUTTON_WHEEL_UP and mb.pressed:
			_cam_zoom = clampf(_cam_zoom - ZOOM_STEP, MIN_ZOOM, MAX_ZOOM)
		elif mb.button_index == MOUSE_BUTTON_WHEEL_DOWN and mb.pressed:
			_cam_zoom = clampf(_cam_zoom + ZOOM_STEP, MIN_ZOOM, MAX_ZOOM)
	elif event is InputEventMouseMotion:
		var mm: InputEventMouseMotion = event
		if _lmb_down and not _lmb_dragged:
			if mm.position.distance_to(_lmb_press_pos) >= CLICK_MAX_DRAG_PX:
				_lmb_dragged = true
				_sync_mouse_capture()
		if (_lmb_down and _lmb_dragged) or _rmb_down:
			_cam_yaw = Protocol.normalize_yaw(_cam_yaw - mm.relative.x * MOUSE_SENSITIVITY)
			_cam_pitch = clampf(_cam_pitch - mm.relative.y * MOUSE_SENSITIVITY, MIN_PITCH, MAX_PITCH)
			if _rmb_down and not is_dead():
				_char_yaw = _cam_yaw
	elif event is InputEventKey and event.pressed and not event.echo:
		var ke: InputEventKey = event
		if ke.is_action_pressed("toggle_walk"):
			run_enabled = not run_enabled
			run_mode_changed.emit(run_enabled)
		elif ke.keycode == KEY_TAB:
			tab_target_requested.emit()
			get_viewport().set_input_as_handled()
		elif ke.keycode == KEY_ESCAPE:
			clear_target_requested.emit()
			get_viewport().set_input_as_handled()
		elif ke.keycode == KEY_1 or ke.is_action_pressed("ability_1"):
			_emit_slot_ability(0)
			get_viewport().set_input_as_handled()
		elif ke.keycode == KEY_2 or ke.is_action_pressed("ability_2"):
			_emit_slot_ability(1)
			get_viewport().set_input_as_handled()
		elif ke.keycode == KEY_3 or ke.is_action_pressed("ability_3"):
			_emit_slot_ability(2)
			get_viewport().set_input_as_handled()
		elif ke.keycode == KEY_4 or ke.is_action_pressed("ability_4"):
			_emit_slot_ability(3)
			get_viewport().set_input_as_handled()


func _process(delta: float) -> void:
	# Smoothly rotate visual character & camera every render frame
	if not input_blocked and not _rmb_down and not is_dead():
		var turn_dir: int = _read_turn_input()
		if turn_dir != 0:
			var yaw_delta: float = -float(turn_dir) * Protocol.TURN_RATE * delta
			_char_yaw = Protocol.normalize_yaw(_char_yaw + yaw_delta)
			if not _lmb_down:
				_cam_yaw = _char_yaw

	_tick_accum += delta
	if _tick_accum > Protocol.TICK_DT * 4.0:
		_tick_accum = Protocol.TICK_DT * 4.0

	while _tick_accum >= Protocol.TICK_DT:
		_tick_accum -= Protocol.TICK_DT
		_step_fixed_tick()

	var alpha: float = clampf(_tick_accum / Protocol.TICK_DT, 0.0, 1.0)
	position = _prev_sim_pos.lerp(_sim_pos, alpha)
	if _avatar != null:
		_avatar.rotation.y = _char_yaw
	_update_camera_transform()


func _step_fixed_tick() -> void:
	_prev_sim_pos = _sim_pos

	if is_dead():
		if _avatar != null:
			_avatar.current_speed = 0.0
		return

	var forward: int = 0
	var strafe: int = 0
	var turn: int = 0

	if not input_blocked:
		if Input.is_action_pressed("move_forward") or (_lmb_down and _rmb_down):
			forward += 1
		if Input.is_action_pressed("move_back"):
			forward -= 1

		if Input.is_action_pressed("strafe_left"):
			strafe -= 1
		if Input.is_action_pressed("strafe_right"):
			strafe += 1

		if _rmb_down:
			if Input.is_action_pressed("turn_left"):
				strafe -= 1
			if Input.is_action_pressed("turn_right"):
				strafe += 1
		else:
			turn = _read_turn_input()

	forward = clampi(forward, -1, 1)
	strafe = clampi(strafe, -1, 1)
	turn = clampi(turn, -1, 1)

	var is_active: bool = (forward != 0) or (strafe != 0) or (turn != 0) or _rmb_down
	var stepped: Dictionary = Protocol.step_movement(
		_sim_pos,
		_char_yaw,
		forward,
		strafe,
		run_enabled,
		Protocol.TICK_DT
	)
	_sim_pos = _snap_to_terrain(stepped["position"])
	if _avatar != null:
		_avatar.current_speed = float(stepped["speed"])

	if is_active or _last_sent_moving:
		_seq += 1
		var record: Dictionary = {
			"seq": _seq,
			"forward": forward,
			"strafe": strafe,
			"turn": turn,
			"yaw": _char_yaw,
			"run": run_enabled,
		}
		_pending_inputs.append(record)
		if _pending_inputs.size() > 64:
			_pending_inputs.pop_front()
		move_input_ready.emit(_seq, forward, strafe, turn, _char_yaw, run_enabled)
		_last_sent_moving = is_active


func _read_turn_input() -> int:
	var t: int = 0
	if Input.is_action_pressed("turn_left"):
		t -= 1
	if Input.is_action_pressed("turn_right"):
		t += 1
	return t


func _update_camera_transform() -> void:
	if _camera_pivot == null or _camera == null:
		return
	_camera_pivot.rotation = Vector3(_cam_pitch, _cam_yaw, 0.0)
	_camera.position = Vector3(0.0, 0.0, _cam_zoom)
	if _terrain != null:
		var cam_world: Vector3 = _camera_pivot.to_global(_camera.position)
		var min_y: float = _terrain.height_at(cam_world.x, cam_world.z) + 0.45
		if cam_world.y < min_y:
			cam_world.y = min_y
			_camera.position = _camera_pivot.to_local(cam_world)


func _sync_mouse_capture() -> void:
	if (_lmb_down and _lmb_dragged) or _rmb_down:
		Input.set_mouse_mode(Input.MOUSE_MODE_CAPTURED)
	else:
		Input.set_mouse_mode(Input.MOUSE_MODE_VISIBLE)


func _release_mouse_buttons() -> void:
	if _lmb_down or _rmb_down:
		_lmb_down = false
		_rmb_down = false
		_lmb_dragged = false
		Input.set_mouse_mode(Input.MOUSE_MODE_VISIBLE)


func _notification(what: int) -> void:
	if what == NOTIFICATION_WM_WINDOW_FOCUS_OUT:
		_release_mouse_buttons()


func _snap_to_terrain(pos: Vector3) -> Vector3:
	if _terrain != null:
		return Vector3(pos.x, _terrain.height_at(pos.x, pos.z), pos.z)
	return pos


func _emit_slot_ability(slot_index: int) -> void:
	var aid: String = Protocol.get_ability_for_slot(class_id, slot_index)
	if not aid.is_empty():
		ability_requested.emit(aid)
