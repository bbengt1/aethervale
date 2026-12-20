class_name Main
extends Node

## Top-level orchestrator wiring NetworkClient, StarterZone, LoginScreen,
## CharacterSelectScreen, and GameHUD across the v0.5 4-state session flow.

var _net: NetworkClient
var _zone: StarterZone
var _login_screen: LoginScreen
var _char_select_screen: CharacterSelectScreen
var _hud: GameHUD
var _active_char_name: String = ""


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

	_char_select_screen = CharacterSelectScreen.new()
	_char_select_screen.name = "CharacterSelectScreen"
	_char_select_screen.visible = false
	ui_layer.add_child(_char_select_screen)

	_login_screen = LoginScreen.new()
	_login_screen.name = "LoginScreen"
	_login_screen.visible = true
	ui_layer.add_child(_login_screen)

	_wire_signals()
	_login_screen.focus_email_or_password()


func _process(_delta: float) -> void:
	if _hud != null and _hud.visible and _zone != null:
		_hud.set_player_position(_zone.get_local_position())


func _wire_signals() -> void:
	_login_screen.auth_requested.connect(_on_auth_requested)

	_char_select_screen.enter_world_requested.connect(_on_enter_world_requested)
	_char_select_screen.create_character_requested.connect(_on_create_character_requested)
	_char_select_screen.delete_character_requested.connect(_on_delete_character_requested)
	_char_select_screen.logout_requested.connect(_on_logout_requested)
	_char_select_screen.preview_character_changed.connect(_on_preview_character_changed)

	_net.connection_state_changed.connect(_on_connection_state_changed)
	_net.hello_rejected.connect(_on_hello_rejected)
	_net.auth_succeeded.connect(_on_auth_succeeded)
	_net.auth_rejected.connect(_on_auth_rejected)
	_net.auth_logged_out.connect(_on_auth_logged_out)
	_net.character_list_received.connect(_on_character_list_received)
	_net.character_created.connect(_on_character_created)
	_net.character_deleted.connect(_on_character_deleted)
	_net.character_action_rejected.connect(_on_character_action_rejected)
	_net.returned_to_character_select.connect(_on_returned_to_character_select)
	_net.login_succeeded.connect(_on_login_succeeded)
	_net.entity_spawned.connect(_on_entity_spawned)
	_net.entity_despawned.connect(_on_entity_despawned)
	_net.world_snapshot_received.connect(_on_world_snapshot_received)
	_net.ability_cooldown_received.connect(_on_ability_cooldown_received)
	_net.combat_event_received.connect(_on_combat_event_received)
	_net.progression_updated.connect(_on_progression_updated)
	_net.chat_received.connect(_on_chat_received)
	_net.inventory_synced.connect(_on_inventory_synced)
	_net.loot_spawned.connect(_on_loot_spawned)
	_net.loot_despawned.connect(_on_loot_despawned)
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
	_zone.loot_clicked.connect(_on_loot_clicked)

	_hud.chat_submitted.connect(func(text: String) -> void: _net.send_chat(text))
	_hud.chat_focus_changed.connect(func(focused: bool) -> void: _zone.set_input_blocked(focused))
	_hud.ability_clicked.connect(_on_ability_requested)
	_hud.return_to_characters_requested.connect(_on_return_to_characters_requested)
	_hud.disconnect_requested.connect(_on_disconnect_requested)
	_hud.loot_nearest_requested.connect(_on_loot_nearest_requested)
	_hud.equip_requested.connect(func(slot: int) -> void: _net.send_item_equip(slot))
	_hud.unequip_requested.connect(func(eslot: String) -> void: _net.send_item_unequip(eslot))
	_hud.use_requested.connect(func(slot: int) -> void: _net.send_item_use(slot))
	_hud.drop_requested.connect(func(slot: int) -> void: _net.send_item_drop(slot))


func _on_auth_requested(host: String, port: int, email: String, password: String, is_register: bool) -> void:
	_net.connect_and_auth(host, port, email, password, is_register)


func _on_connection_state_changed(_state: int, detail: String) -> void:
	if _login_screen.visible and not detail.is_empty():
		_login_screen.set_status(detail, false)


func _on_hello_rejected(reason: String, supported_version: int) -> void:
	_login_screen.set_busy(false)
	_login_screen.set_status(
		"Protocol mismatch (%s). Server requires v%d." % [reason, supported_version],
		true
	)


func _on_auth_succeeded(_account_id: int, email: String, max_characters: int, characters: Array) -> void:
	_login_screen.clear_passwords()
	_login_screen.set_busy(false)
	_login_screen.visible = false
	_hud.visible = false
	_char_select_screen.visible = true
	_char_select_screen.set_account_state(email, max_characters, characters)


func _on_auth_rejected(reason: String) -> void:
	_login_screen.set_busy(false)
	var friendly: String = reason
	match reason:
		"invalid_email":
			friendly = "Enter a valid email address."
		"weak_password":
			friendly = "Password must be 8–128 characters long."
		"email_taken":
			friendly = "An account with that email already exists. Try Log In instead."
		"invalid_credentials":
			friendly = "Incorrect email or password."
		"account_already_logged_in":
			friendly = "This account is already signed in elsewhere."
		"rate_limited":
			friendly = "Too many attempts. Please wait a moment and try again."
	_login_screen.set_status(friendly, true)


func _on_auth_logged_out() -> void:
	Input.set_mouse_mode(Input.MOUSE_MODE_VISIBLE)
	_zone.clear_entities()
	_hud.reset_inventory()
	_zone.hide_lobby_preview()
	_hud.visible = false
	_char_select_screen.visible = false
	_char_select_screen.set_busy(false)
	_login_screen.clear_passwords()
	_login_screen.visible = true
	_login_screen.set_busy(false)
	_login_screen.set_status("Signed out.", false)
	_login_screen.focus_email_or_password()


func _on_preview_character_changed(char_name: String, level: int, appearance: Dictionary, class_id: String) -> void:
	if _char_select_screen.visible:
		_zone.show_lobby_preview(char_name, level, appearance, class_id)


func _on_enter_world_requested(character_id: int) -> void:
	var sel: Dictionary = _char_select_screen.get_selected_character()
	_active_char_name = str(sel.get("name", "Adventurer"))
	_net.local_name = _active_char_name
	_net.send_character_enter_world(character_id)


func _on_create_character_requested(char_name: String, class_id: String, primary_color: int, accent_color: int) -> void:
	_net.send_character_create(char_name, class_id, primary_color, accent_color)


func _on_delete_character_requested(character_id: int) -> void:
	_net.send_character_delete(character_id)


func _on_logout_requested() -> void:
	_net.send_auth_logout()


func _on_character_list_received(max_characters: int, characters: Array) -> void:
	_char_select_screen.update_roster(max_characters, characters)


func _on_character_created(character: Dictionary) -> void:
	_char_select_screen.add_created_character(character)


func _on_character_deleted(character_id: int) -> void:
	_char_select_screen.remove_deleted_character(character_id)


func _on_character_action_rejected(action: String, reason: String) -> void:
	_char_select_screen.set_busy(false)
	var friendly: String = "%s failed (%s)." % [action, reason]
	match reason:
		"name_invalid":
			friendly = "Invalid name. Use 3–20 characters (A-Z, 0-9, _, -)."
		"name_taken":
			friendly = "That character name is already taken. Choose another."
		"invalid_class":
			friendly = "Please choose a valid class (Warrior, Mage, or Cleric)."
		"max_characters_reached":
			friendly = "Character limit reached (max %d per account)." % Protocol.MAX_CHARACTERS_PER_ACCOUNT
		"character_not_found":
			friendly = "Character not found. Refreshing roster..."
			_net.send_character_list()
		"character_in_world":
			friendly = "That character is currently in-world."
		"zone_full":
			friendly = "Starter Valley is currently full. Try again shortly."
	_char_select_screen.set_status(friendly, true)


func _on_return_to_characters_requested() -> void:
	if _net.state != NetworkClient.State.IN_WORLD:
		return
	Input.set_mouse_mode(Input.MOUSE_MODE_VISIBLE)
	_net.send_return_to_character_select()


func _on_returned_to_character_select(max_characters: int, characters: Array) -> void:
	Input.set_mouse_mode(Input.MOUSE_MODE_VISIBLE)
	_zone.clear_entities()
	_hud.reset_inventory()
	_hud.clear_cooldowns()
	_hud.visible = false
	_char_select_screen.visible = true
	_char_select_screen.update_roster(max_characters, characters)
	_char_select_screen.set_status("Returned to Character Select.", false)


func _on_login_succeeded(
	entity_id: int,
	zone_id: int,
	_server_tick: int,
	pos: Vector3,
	yaw: float,
	stats: Dictionary
) -> void:
	var char_name: String = str(stats.get("name", _active_char_name))
	if char_name.is_empty():
		char_name = "Adventurer"
	_active_char_name = char_name
	_login_screen.visible = false
	_char_select_screen.visible = false
	_char_select_screen.set_busy(false)
	_hud.visible = true
	_hud.clear_chat()
	_hud.clear_cooldowns()
	_hud.set_connection_info(_net.current_host, _net.current_port)
	_hud.set_run_mode(true)
	_zone.spawn_local_player(entity_id, char_name, pos, yaw, stats)
	var lvl: int = int(stats.get("level", 1))
	_hud.append_system_message(
		"Welcome to Aethervale (Zone %d), %s (Lv. %d %s)! Press Tab or click to target, 1–4 to cast." % [zone_id, char_name, lvl, Protocol.get_class_display_name(str(stats.get("class_id", Protocol.DEFAULT_CLASS_ID)))]
	)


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
		var suffix: String = ""
		if reason == "timeout":
			suffix = " (timed out)"
		elif reason == "returned_to_character_select":
			suffix = " (character select)"
		_hud.append_system_message("%s left the zone%s." % [str(departed.get("name", "")), suffix])


func _on_world_snapshot_received(_server_tick: int, last_seq: int, entities: Array) -> void:
	_zone.apply_world_snapshot(last_seq, entities)


func _on_ability_requested(ability_id: String) -> void:
	if _net.state != NetworkClient.State.IN_WORLD:
		return
	var meta: Dictionary = Protocol.get_ability_info(ability_id)
	var mode: String = str(meta.get("target_mode", "enemy"))
	var target_id: int = 0 if (mode == "self" or mode == "aoe") else _zone.get_selected_target_id()
	_net.send_ability_use(ability_id, target_id)


func _on_ability_cooldown_received(
	ability_id: String,
	cooldown_ms: int,
	_ready_at_tick: int,
	gcd_ms: int,
	_gcd_ready_at_tick: int
) -> void:
	_hud.start_ability_cooldown(ability_id, cooldown_ms, gcd_ms)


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
			"insufficient_resource":
				friendly = "Not enough Rage/Mana to cast that ability."
			"invalid_target":
				friendly = "Invalid target for that ability."
			"caster_dead":
				friendly = "You cannot cast abilities while dead."
			"unknown_ability":
				friendly = "Unknown ability."
		_hud.append_system_message(friendly if not friendly.is_empty() else "Server error [%s]" % code, true)
	elif _char_select_screen.visible:
		_char_select_screen.set_busy(false)
		_char_select_screen.set_status("Server error [%s]: %s" % [code, message], true)
	else:
		_login_screen.set_busy(false)
		_login_screen.set_status("Server error [%s]: %s" % [code, message], true)


func _on_disconnect_requested() -> void:
	_net.disconnect_from_server("Disconnected.")


func _on_disconnected(reason: String) -> void:
	Input.set_mouse_mode(Input.MOUSE_MODE_VISIBLE)
	_zone.clear_entities()
	_hud.reset_inventory()
	_zone.hide_lobby_preview()
	_hud.clear_cooldowns()
	_hud.visible = false
	_char_select_screen.visible = false
	_char_select_screen.set_busy(false)
	_login_screen.clear_passwords()
	_login_screen.visible = true
	_login_screen.set_busy(false)
	_login_screen.set_status(reason, reason != "Disconnected.")

func _on_inventory_synced(inv: Dictionary) -> void:
	_hud.update_inventory(inv)


func _on_loot_spawned(loot: Dictionary) -> void:
	_zone.spawn_loot_bag(loot)
	if int(loot.get("owner_entity_id", 0)) == _net.local_entity_id:
		var parts: PackedStringArray = PackedStringArray()
		var g: int = int(loot.get("gold", 0))
		if g > 0:
			parts.append("%dg" % g)
		for it in (loot.get("items", []) as Array):
			if it is Dictionary:
				var nm: String = ItemCatalog.get_item_name(str(it.get("item_id", "")))
				var q: int = int(it.get("quantity", 1))
				parts.append("%s x%d" % [nm, q] if q > 1 else nm)
		if not parts.is_empty():
			_hud.append_system_message("Loot dropped: %s (click or press F/E within 5m)" % ", ".join(parts))


func _on_loot_despawned(loot_id: int, reason: String) -> void:
	var info: Dictionary = _zone.despawn_loot_bag(loot_id)
	if reason == "looted" and not info.is_empty():
		var parts: PackedStringArray = PackedStringArray()
		var g: int = int(info.get("gold", 0))
		if g > 0:
			parts.append("%dg" % g)
		for it in (info.get("items", []) as Array):
			if it is Dictionary:
				parts.append(ItemCatalog.get_item_name(str(it.get("item_id", ""))))
		if not parts.is_empty():
			_hud.append_system_message("Loot picked up: %s" % ", ".join(parts))


func _on_loot_clicked(loot_id: int) -> void:
	_net.send_loot_pickup(loot_id)


func _on_loot_nearest_requested() -> void:
	var lid: int = _zone.find_nearest_loot_id(ItemCatalog.LOOT_PICKUP_RANGE)
	if lid > 0:
		_net.send_loot_pickup(lid)
