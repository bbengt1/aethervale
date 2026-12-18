class_name Main
extends Node

## Top-level orchestrator wiring NetworkClient, StarterZone, LoginScreen, and GameHUD.

var _net: NetworkClient
var _zone: StarterZone
var _login_screen: LoginScreen
var _hud: GameHUD
var _pending_name: String = ""


func _ready() -> void:
	_net = NetworkClient.new()
	_net.name = "NetworkClient"
	add_child(_net)

	_zone = StarterZone.new()
	_zone.name = "StarterZone"
	add_child(_zone)

	var ui_layer := CanvasLayer.new()
	ui_layer.name = "UILayer"
	add_child(ui_layer)

	_hud = GameHUD.new()
	_hud.name = "GameHUD"
	_hud.visible = false
	ui_layer.add_child(_hud)

	_login_screen = LoginScreen.new()
	_login_screen.name = "LoginScreen"
	_login_screen.visible = true
	ui_layer.add_child(_login_screen)

	_wire_signals()
	_login_screen.focus_name_input()


func _process(_delta: float) -> void:
	if _hud != null and _hud.visible and _zone != null:
		_hud.set_player_position(_zone.get_local_position())


func _wire_signals() -> void:
	_login_screen.connect_requested.connect(_on_connect_requested)

	_net.connection_state_changed.connect(_on_connection_state_changed)
	_net.hello_rejected.connect(_on_hello_rejected)
	_net.login_succeeded.connect(_on_login_succeeded)
	_net.login_rejected.connect(_on_login_rejected)
	_net.entity_spawned.connect(_on_entity_spawned)
	_net.entity_despawned.connect(_on_entity_despawned)
	_net.world_snapshot_received.connect(_on_world_snapshot_received)
	_net.ability_cooldown_received.connect(_on_ability_cooldown_received)
	_net.combat_event_received.connect(_on_combat_event_received)
	_net.progression_updated.connect(_on_progression_updated)
	_net.chat_received.connect(_on_chat_received)
	_net.server_error_received.connect(_on_server_error_received)
	_net.rtt_updated.connect(func(ms: int) -> void: _hud.set_rtt(ms))
	_net.disconnected.connect(_on_disconnected)

	_zone.local_move_input.connect(
		func(seq: int, fwd: int, strf: int, turn: int, yaw: float, run: bool) -> void:
			_net.send_move_input(seq, fwd, strf, turn, yaw, run)
	)
	_zone.local_run_mode_changed.connect(func(is_running: bool) -> void: _hud.set_run_mode(is_running))
	_zone.player_count_changed.connect(func(count: int) -> void: _hud.set_player_count(count))
	_zone.target_selected.connect(func(tid: int) -> void: _net.send_target_select(tid))
	_zone.target_info_updated.connect(func(info: Dictionary) -> void: _hud.update_target_info(info))
	_zone.local_stats_updated.connect(func(stats: Dictionary) -> void: _hud.update_local_stats(stats))
	_zone.ability_requested.connect(_on_ability_requested)

	_hud.chat_submitted.connect(func(text: String) -> void: _net.send_chat(text))
	_hud.chat_focus_changed.connect(func(focused: bool) -> void: _zone.set_input_blocked(focused))
	_hud.ability_clicked.connect(_on_ability_requested)
	_hud.disconnect_requested.connect(_on_disconnect_requested)


func _on_connect_requested(host: String, port: int, display_name: String) -> void:
	_pending_name = display_name
	if _net.state == NetworkClient.State.HANDSHAKED and _net.current_host == host and _net.current_port == port:
		_net.retry_login(display_name)
	else:
		_net.connect_to_server(host, port, display_name)


func _on_connection_state_changed(_state: int, detail: String) -> void:
	if _login_screen.visible and not detail.is_empty():
		_login_screen.set_status(detail, false)


func _on_hello_rejected(reason: String, supported_version: int) -> void:
	_login_screen.set_busy(false)
	_login_screen.set_status(
		"Protocol mismatch (%s). Server requires v%d." % [reason, supported_version],
		true
	)


func _on_login_succeeded(
	entity_id: int,
	zone_id: int,
	_server_tick: int,
	pos: Vector3,
	yaw: float,
	stats: Dictionary
) -> void:
	_login_screen.visible = false
	_login_screen.set_busy(false)
	_hud.visible = true
	_hud.clear_chat()
	_hud.clear_cooldowns()
	_hud.set_connection_info(_net.current_host, _net.current_port)
	_hud.set_run_mode(true)
	_zone.spawn_local_player(entity_id, _pending_name, pos, yaw, stats)
	var lvl: int = int(stats.get("level", 1))
	_hud.append_system_message(
		"Welcome to Aethervale (Zone %d), %s (Lv. %d)! Press Tab or click an NPC to target, 1/2/3 to cast." % [zone_id, _pending_name, lvl]
	)


func _on_login_rejected(reason: String) -> void:
	_login_screen.set_busy(false)
	var friendly: String = reason
	match reason:
		"name_taken":
			friendly = "That character name is already online. Pick another name."
		"name_invalid":
			friendly = "Invalid name. Use 3–20 characters (A-Z, 0-9, _, -)."
		"zone_full":
			friendly = "The starter zone is currently full. Try again shortly."
	_login_screen.set_status(friendly, true)


func _on_entity_spawned(
	entity_id: int,
	kind: String,
	archetype: String,
	display_name: String,
	pos: Vector3,
	yaw: float,
	stats: Dictionary
) -> void:
	_zone.spawn_remote_entity(entity_id, kind, archetype, display_name, pos, yaw, stats)
	if kind == "player":
		_hud.append_system_message("%s entered the zone." % display_name)


func _on_entity_despawned(entity_id: int, reason: String) -> void:
	var departed: Dictionary = _zone.despawn_entity(entity_id)
	if not departed.is_empty() and str(departed.get("kind", "")) == "player":
		var suffix: String = " (timed out)" if reason == "timeout" else ""
		_hud.append_system_message("%s left the zone%s." % [str(departed.get("name", "")), suffix])


func _on_world_snapshot_received(_server_tick: int, last_seq: int, entities: Array) -> void:
	_zone.apply_world_snapshot(last_seq, entities)


func _on_ability_requested(ability_id: String) -> void:
	if _net.state != NetworkClient.State.IN_WORLD:
		return
	var target_id: int = 0 if ability_id == Protocol.ABILITY_MEND else _zone.get_selected_target_id()
	_net.send_ability_use(ability_id, target_id)


func _on_ability_cooldown_received(ability_id: String, cooldown_ms: int, _ready_at_tick: int) -> void:
	_hud.start_ability_cooldown(ability_id, cooldown_ms)


func _on_combat_event_received(ev: Dictionary) -> void:
	_zone.handle_combat_event(ev)
	var kind: String = str(ev.get("kind", ""))
	var target_id: int = int(ev.get("target_id", 0))
	var source_id: int = int(ev.get("source_id", 0))
	var local_id: int = _net.local_entity_id
	if kind == "death" and target_id == local_id:
		_hud.append_system_message("You were defeated by %s! Respawning in 5 seconds..." % _zone.get_entity_name(source_id), true)
	elif kind == "death" and source_id == local_id:
		_hud.append_system_message("You defeated %s!" % _zone.get_entity_name(target_id))
	elif kind == "respawn" and target_id == local_id:
		_hud.append_system_message("You have respawned at camp with full health.")


func _on_progression_updated(
	entity_id: int,
	level: int,
	xp: int,
	xp_to_next: int,
	max_hp: int,
	leveled_up: bool
) -> void:
	_zone.apply_progression_update(entity_id, level, xp, xp_to_next, max_hp, leveled_up)
	if entity_id == _net.local_entity_id:
		if leveled_up:
			_hud.append_system_message("Level up! You reached Level %d (Max HP: %d)." % [level, max_hp])
		else:
			_hud.append_system_message("Gained XP (%d / %d toward Lv. %d)." % [xp, xp_to_next, level + 1])


func _on_chat_received(
	_channel: String,
	_from_entity_id: int,
	from_name: String,
	text: String,
	_server_tick: int
) -> void:
	_hud.append_chat_message(from_name, text)


func _on_server_error_received(code: String, message: String) -> void:
	if _hud.visible:
		var friendly: String = message
		match code:
			"out_of_range":
				friendly = "Target is out of range."
			"on_cooldown":
				friendly = "That ability is still on cooldown."
			"invalid_target":
				friendly = "Invalid target (select a living NPC)."
			"caster_dead":
				friendly = "You cannot cast abilities while dead."
			"unknown_ability":
				friendly = "Unknown ability."
		_hud.append_system_message(friendly if not friendly.is_empty() else "Server error [%s]" % code, true)
	else:
		_login_screen.set_busy(false)
		_login_screen.set_status("Server error [%s]: %s" % [code, message], true)


func _on_disconnect_requested() -> void:
	_net.disconnect_from_server("Disconnected.")


func _on_disconnected(reason: String) -> void:
	Input.set_mouse_mode(Input.MOUSE_MODE_VISIBLE)
	_zone.clear_entities()
	_hud.clear_cooldowns()
	_hud.visible = false
	_login_screen.visible = true
	_login_screen.set_busy(false)
	_login_screen.set_status(reason, reason != "Disconnected.")
