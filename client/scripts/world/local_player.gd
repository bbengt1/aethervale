class_name LocalPlayer
extends Node3D

## Local player controller with WoW-style third-person camera, fixed 20 Hz MoveInput
## streaming, client-side prediction, and authoritative server reconciliation.

signal move_input_ready(seq: int, forward: int, strafe: int, turn: int, yaw: float, run: bool)
signal run_mode_changed(is_running: bool)

const MIN_ZOOM: float = 3.5
const MAX_ZOOM: float = 18.0
const DEFAULT_ZOOM: float = 8.5
const ZOOM_STEP: float = 1.0

const MIN_PITCH: float = -1.25
const MAX_PITCH: float = 0.35
const MOUSE_SENSITIVITY: float = 0.0055

const RECONCILE_SNAP_DIST: float = 2.5
const RECONCILE_EPSILON: float = 0.02
const RECONCILE_BLEND: float = 0.35

var entity_id: int = 0
var display_name: String = "Player"
var input_blocked: bool = false
var run_enabled: bool = true

var _avatar: PlayerAvatar
var _camera_pivot: Node3D
var _camera: Camera3D

var _char_yaw: float = 0.0
var _cam_yaw: float = 0.0
var _cam_pitch: float = -0.35
var _cam_zoom: float = DEFAULT_ZOOM

var _lmb_down: bool = false
var _rmb_down: bool = false

var _tick_accum: float = 0.0
var _seq: int = 0
var _prev_sim_pos: Vector3 = Vector3.ZERO
var _sim_pos: Vector3 = Vector3.ZERO
var _last_sent_moving: bool = false
var _pending_inputs: Array[Dictionary] = []


func setup(p_entity_id: int, p_name: String, spawn_pos: Vector3, spawn_yaw: float) -> void:
	entity_id = p_entity_id
	display_name = p_name
	_sim_pos = Protocol.clamp_to_zone(spawn_pos)
	_prev_sim_pos = _sim_pos
	_char_yaw = Protocol.normalize_yaw(spawn_yaw)
	_cam_yaw = _char_yaw
	_seq = 0
	_tick_accum = 0.0
	_pending_inputs.clear()
	_last_sent_moving = false

	position = _sim_pos

	_avatar = PlayerAvatar.new()
	_avatar.setup(entity_id, display_name, true)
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


func reconcile_from_snapshot(server_pos: Vector3, server_yaw: float, last_processed_seq: int) -> void:
	# Drop all inputs already processed by the server
	var remaining: Array[Dictionary] = []
	for inp in _pending_inputs:
		if int(inp["seq"]) > last_processed_seq:
			remaining.append(inp)
	_pending_inputs = remaining

	# Replay unacknowledged inputs on top of authoritative server position
	var reconciled_pos: Vector3 = Protocol.clamp_to_zone(server_pos)
	for inp in _pending_inputs:
		var stepped: Dictionary = Protocol.step_movement(
			reconciled_pos,
			float(inp["yaw"]),
			int(inp["forward"]),
			int(inp["strafe"]),
			bool(inp["run"]),
			Protocol.TICK_DT
		)
		reconciled_pos = stepped["position"]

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
			_lmb_down = mb.pressed
			_sync_mouse_capture()
		elif mb.button_index == MOUSE_BUTTON_RIGHT:
			_rmb_down = mb.pressed
			if _rmb_down:
				# Right-click aligns character facing to camera orbit yaw (WoW style)
				_char_yaw = _cam_yaw
			_sync_mouse_capture()
		elif mb.button_index == MOUSE_BUTTON_WHEEL_UP and mb.pressed:
			_cam_zoom = clampf(_cam_zoom - ZOOM_STEP, MIN_ZOOM, MAX_ZOOM)
		elif mb.button_index == MOUSE_BUTTON_WHEEL_DOWN and mb.pressed:
			_cam_zoom = clampf(_cam_zoom + ZOOM_STEP, MIN_ZOOM, MAX_ZOOM)
	elif event is InputEventMouseMotion:
		if _lmb_down or _rmb_down:
			var mm: InputEventMouseMotion = event
			_cam_yaw = Protocol.normalize_yaw(_cam_yaw - mm.relative.x * MOUSE_SENSITIVITY)
			_cam_pitch = clampf(_cam_pitch - mm.relative.y * MOUSE_SENSITIVITY, MIN_PITCH, MAX_PITCH)
			if _rmb_down:
				_char_yaw = _cam_yaw
	elif event is InputEventKey and event.pressed and not event.echo:
		if event.is_action_pressed("toggle_walk"):
			run_enabled = not run_enabled
			run_mode_changed.emit(run_enabled)


func _process(delta: float) -> void:
	# Smoothly rotate visual character & camera every render frame
	if not input_blocked and not _rmb_down:
		var turn_dir: int = _read_turn_input()
		if turn_dir != 0:
			var yaw_delta: float = -float(turn_dir) * Protocol.TURN_RATE * delta
			_char_yaw = Protocol.normalize_yaw(_char_yaw + yaw_delta)
			if not _lmb_down:
				_cam_yaw = _char_yaw

	_tick_accum += delta
	# Cap accumulator so tab-out / hitch doesn't burst ticks
	if _tick_accum > Protocol.TICK_DT * 4.0:
		_tick_accum = Protocol.TICK_DT * 4.0

	while _tick_accum >= Protocol.TICK_DT:
		_tick_accum -= Protocol.TICK_DT
		_step_fixed_tick()

	# Smoothly interpolate visual position between 20 Hz simulation ticks
	var alpha: float = clampf(_tick_accum / Protocol.TICK_DT, 0.0, 1.0)
	position = _prev_sim_pos.lerp(_sim_pos, alpha)
	if _avatar != null:
		_avatar.rotation.y = _char_yaw
	_update_camera_transform()


func _step_fixed_tick() -> void:
	_prev_sim_pos = _sim_pos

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
			# Holding RMB turns A/D into strafe (classic WoW controls)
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
	_sim_pos = stepped["position"]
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


func _sync_mouse_capture() -> void:
	if _lmb_down or _rmb_down:
		Input.set_mouse_mode(Input.MOUSE_MODE_CAPTURED)
	else:
		Input.set_mouse_mode(Input.MOUSE_MODE_VISIBLE)


func _release_mouse_buttons() -> void:
	if _lmb_down or _rmb_down:
		_lmb_down = false
		_rmb_down = false
		Input.set_mouse_mode(Input.MOUSE_MODE_VISIBLE)


func _notification(what: int) -> void:
	if what == NOTIFICATION_WM_WINDOW_FOCUS_OUT:
		_release_mouse_buttons()
