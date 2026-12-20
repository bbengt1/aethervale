class_name GameHUD
extends Control

## In-world HUD: status bar, Player & Target unit frames (with class badge,
## Rage/Mana resource bar, and status-effect timer pills), dynamic 4-slot
## class Action Bar with individual CD + 1.0s GCD, XP bar, controls legend,
## and Zone Chat.

signal chat_submitted(text: String)
signal chat_focus_changed(is_focused: bool)
signal ability_clicked(ability_id: String)
signal return_to_characters_requested
signal disconnect_requested
signal loot_nearest_requested
signal equip_requested(bag_slot: int)
signal unequip_requested(equip_slot: String)
signal use_requested(bag_slot: int)
signal drop_requested(bag_slot: int)

var _status_label: Label
var _controls_panel: PanelContainer
var _inventory_panel: InventoryPanel
var _bag_btn: Button
var _chat_log: RichTextLabel
var _chat_input: LineEdit

# Player unit frame
var _player_name_lbl: Label
var _player_hp_bar: ProgressBar
var _player_hp_lbl: Label
var _player_res_bar: ProgressBar
var _player_res_lbl: Label
var _player_effects_row: HBoxContainer
var _death_banner: PanelContainer

# Target unit frame
var _target_panel: PanelContainer
var _target_name_lbl: Label
var _target_meta_lbl: Label
var _target_hp_bar: ProgressBar
var _target_hp_lbl: Label
var _target_res_bar: ProgressBar
var _target_res_lbl: Label
var _target_effects_row: HBoxContainer

# Action bar & XP bar
var _action_btn_row: HBoxContainer
var _action_class_id: String = ""
var _ability_buttons: Dictionary = {} # ability_id -> Button
var _ability_cd_ends_ms: Dictionary = {} # ability_id -> int (Time.get_ticks_msec)
var _gcd_end_ms: int = 0
var _xp_bar: ProgressBar
var _xp_lbl: Label

var _host_label: String = ""
var _rtt_ms: int = 0
var _player_count: int = 1
var _run_enabled: bool = true
var _pos: Vector3 = Vector3.ZERO
var _local_dead: bool = false
var _local_class_id: String = Protocol.DEFAULT_CLASS_ID
var _local_resource_type: String = "rage"
var _local_resource: int = 0
var _local_max_resource: int = Protocol.MAX_RESOURCE
var _current_target: Dictionary = {}


func _ready() -> void:
	set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	_build_ui()


func _process(_delta: float) -> void:
	if visible:
		_refresh_action_bar()


func set_connection_info(host: String, port: int) -> void:
	_host_label = "%s:%d" % [host, port]
	_refresh_status()


func set_rtt(rtt_ms: int) -> void:
	_rtt_ms = rtt_ms
	_refresh_status()


func set_player_count(count: int) -> void:
	_player_count = count
	_refresh_status()


func set_run_mode(is_running: bool) -> void:
	_run_enabled = is_running
	_refresh_status()


func set_player_position(pos: Vector3) -> void:
	_pos = pos
	_refresh_status()




func update_inventory(inv: Dictionary) -> void:
	if _inventory_panel != null:
		_inventory_panel.update_inventory(inv)
	if _bag_btn != null:
		var g: int = int(inv.get("gold", 0))
		var used: int = (inv.get("bag", []) as Array).size() if inv.get("bag", []) is Array else 0
		_bag_btn.text = "Bag %d/16 (%dg) [I]" % [used, g]


func toggle_inventory() -> void:
	if _inventory_panel != null:
		_inventory_panel.visible = not _inventory_panel.visible


func reset_inventory() -> void:
	if _inventory_panel != null:
		_inventory_panel.reset_inventory()
	if _bag_btn != null:
		_bag_btn.text = "Bag 0/16 (0g) [I]"


func update_local_stats(stats: Dictionary) -> void:
	var dname: String = str(stats.get("name", "Player"))
	var class_id: String = Protocol.normalize_class_id(stats.get("class_id", _local_class_id))
	var cinfo: Dictionary = Protocol.get_class_info(class_id)
	var lvl: int = maxi(1, int(stats.get("level", 1)))
	var hp: int = maxi(0, int(stats.get("hp", 100)))
	var max_hp: int = maxi(1, int(stats.get("max_hp", 100)))
	var res_type: String = str(stats.get("resource_type", cinfo["resource_type"]))
	var max_res: int = maxi(1, int(stats.get("max_resource", cinfo["max_resource"])))
	var res_val: int = clampi(int(stats.get("resource", 0)), 0, max_res)
	var xp: int = maxi(0, int(stats.get("xp", 0)))
	var xp_next: int = maxi(1, int(stats.get("xp_to_next", Protocol.xp_to_next(lvl))))
	var fx_list: Array[Dictionary] = Protocol.normalize_effects(stats.get("effects", []))
	_local_dead = str(stats.get("state", "alive")) == "dead"
	_local_class_id = class_id
	if _inventory_panel != null:
		_inventory_panel.set_player_class(class_id)
	_local_resource_type = res_type
	_local_resource = res_val
	_local_max_resource = max_res

	if _action_class_id != class_id:
		_rebuild_action_bar_for_class(class_id)

	if _player_name_lbl != null:
		_player_name_lbl.text = "%s  (Lv. %d %s)" % [dname, lvl, str(cinfo["name"])]
		_player_name_lbl.add_theme_color_override("font_color", Protocol.get_class_color(class_id).lightened(0.25))
	if _player_hp_bar != null:
		_player_hp_bar.max_value = float(max_hp)
		_player_hp_bar.value = float(hp)
	if _player_hp_lbl != null:
		_player_hp_lbl.text = "%d / %d HP" % [hp, max_hp]
	if _player_res_bar != null:
		_player_res_bar.max_value = float(max_res)
		_player_res_bar.value = float(res_val)
		var res_col: Color = Color(0.84, 0.24, 0.20) if res_type == "rage" else Color(0.22, 0.50, 0.94)
		_player_res_bar.add_theme_stylebox_override("fill", _make_bar_fill(res_col))
	if _player_res_lbl != null:
		var res_name: String = "Rage" if res_type == "rage" else "Mana"
		_player_res_lbl.text = "%d / %d %s" % [res_val, max_res, res_name]
	_render_effect_pills(_player_effects_row, fx_list)

	if _death_banner != null:
		_death_banner.visible = _local_dead
	if _xp_bar != null:
		_xp_bar.max_value = float(xp_next)
		_xp_bar.value = float(xp)
	if _xp_lbl != null:
		var pct: int = int(round((float(xp) / float(xp_next)) * 100.0))
		_xp_lbl.text = "XP: %d / %d (%d%%)" % [xp, xp_next, pct]


func update_target_info(info: Dictionary) -> void:
	_current_target = info
	if _target_panel == null:
		return
	if info.is_empty():
		_target_panel.visible = false
		return
	_target_panel.visible = true
	var tname: String = str(info.get("name", "Target"))
	var lvl: int = maxi(1, int(info.get("level", 1)))
	var kind: String = str(info.get("kind", "npc"))
	var arch: String = str(info.get("archetype", ""))
	var class_id: String = str(info.get("class_id", ""))
	var hp: int = maxi(0, int(info.get("hp", 0)))
	var max_hp: int = maxi(1, int(info.get("max_hp", 1)))
	var dist: float = float(info.get("distance", 0.0))
	var dead: bool = str(info.get("state", "alive")) == "dead"
	var fx_list: Array[Dictionary] = Protocol.normalize_effects(info.get("effects", []))

	var tag: String = "Hostile NPC"
	if kind == "player":
		tag = "Ally %s" % Protocol.get_class_display_name(class_id)
		_target_panel.add_theme_stylebox_override("panel", _make_panel_style(Color(0.30, 0.86, 0.56, 0.85)))
	elif arch == "training_dummy":
		tag = "Dummy"
		_target_panel.add_theme_stylebox_override("panel", _make_panel_style(Color(0.92, 0.78, 0.28, 0.85)))
	else:
		_target_panel.add_theme_stylebox_override("panel", _make_panel_style(Color(0.88, 0.32, 0.28, 0.85)))

	_target_name_lbl.text = "%s  (Lv. %d)" % [tname, lvl]
	_target_meta_lbl.text = "%s  •  %.1f m%s" % [tag, dist, "  •  DEAD" if dead else ""]
	_target_hp_bar.max_value = float(max_hp)
	_target_hp_bar.value = float(hp)
	_target_hp_lbl.text = "%d / %d HP" % [hp, max_hp]

	var show_res: bool = (kind == "player") and int(info.get("max_resource", 0)) > 0
	if _target_res_bar != null and _target_res_lbl != null:
		_target_res_bar.visible = show_res
		_target_res_lbl.visible = show_res
		if show_res:
			var tr_type: String = str(info.get("resource_type", "mana"))
			var tr_val: int = int(info.get("resource", 0))
			var tr_max: int = maxi(1, int(info.get("max_resource", 100)))
			var tr_col: Color = Color(0.84, 0.24, 0.20) if tr_type == "rage" else Color(0.22, 0.50, 0.94)
			_target_res_bar.max_value = float(tr_max)
			_target_res_bar.value = float(tr_val)
			_target_res_bar.add_theme_stylebox_override("fill", _make_bar_fill(tr_col))
			_target_res_lbl.text = "%d / %d %s" % [tr_val, tr_max, "Rage" if tr_type == "rage" else "Mana"]

	_render_effect_pills(_target_effects_row, fx_list)


func start_ability_cooldown(ability_id: String, cooldown_ms: int, gcd_ms: int = Protocol.GCD_MS) -> void:
	var now_ms: int = Time.get_ticks_msec()
	if cooldown_ms > 0:
		_ability_cd_ends_ms[ability_id] = now_ms + cooldown_ms
	else:
		_ability_cd_ends_ms.erase(ability_id)
	if gcd_ms > 0:
		_gcd_end_ms = maxi(_gcd_end_ms, now_ms + gcd_ms)
	_refresh_action_bar()


func clear_cooldowns() -> void:
	_ability_cd_ends_ms.clear()
	_gcd_end_ms = 0
	_refresh_action_bar()


func is_chat_focused() -> bool:
	return _chat_input != null and _chat_input.has_focus()


func clear_chat() -> void:
	if _chat_log != null:
		_chat_log.clear()


func append_chat_message(from_name: String, text: String) -> void:
	if _chat_log == null:
		return
	_chat_log.push_color(Color(0.95, 0.95, 0.95))
	_chat_log.add_text("[%s]: %s\n" % [from_name, text])
	_chat_log.pop()


func append_system_message(text: String, is_error: bool = false) -> void:
	if _chat_log == null:
		return
	_chat_log.push_color(Color(1.0, 0.55, 0.50) if is_error else Color(0.95, 0.85, 0.50))
	_chat_log.add_text("* %s\n" % text)
	_chat_log.pop()


func _unhandled_input(event: InputEvent) -> void:
	if not visible:
		return
	if event is InputEventKey and event.pressed and not event.echo:
		var ke: InputEventKey = event
		if ke.keycode == KEY_ENTER or ke.keycode == KEY_KP_ENTER:
			if not is_chat_focused():
				_chat_input.grab_focus()
				get_viewport().set_input_as_handled()
		elif ke.keycode == KEY_ESCAPE:
			if is_chat_focused():
				_chat_input.release_focus()
				get_viewport().set_input_as_handled()
		elif ke.keycode == KEY_H and not is_chat_focused():
			if _controls_panel != null:
				_controls_panel.visible = not _controls_panel.visible
		elif (ke.keycode == KEY_I or ke.keycode == KEY_B) and not is_chat_focused():
			toggle_inventory()
			get_viewport().set_input_as_handled()
		elif (ke.keycode == KEY_F or ke.keycode == KEY_E) and not is_chat_focused():
			loot_nearest_requested.emit()
			if ke.keycode == KEY_F:
				get_viewport().set_input_as_handled()


func _make_panel_style(border_col: Color = Color(0.35, 0.44, 0.58, 0.70)) -> StyleBoxFlat:
	var s := StyleBoxFlat.new()
	s.bg_color = Color(0.06, 0.08, 0.12, 0.82)
	s.border_color = border_col
	s.set_border_width_all(1)
	s.set_corner_radius_all(6)
	s.set_content_margin_all(10)
	return s


func _make_bar_fill(color: Color) -> StyleBoxFlat:
	var s := StyleBoxFlat.new()
	s.bg_color = color
	s.set_corner_radius_all(3)
	return s


func _make_bar_bg() -> StyleBoxFlat:
	var s := StyleBoxFlat.new()
	s.bg_color = Color(0.12, 0.14, 0.18, 0.90)
	s.set_corner_radius_all(3)
	return s


func _render_effect_pills(container: HBoxContainer, effects: Array[Dictionary]) -> void:
	if container == null:
		return
	for child in container.get_children():
		child.queue_free()
	container.visible = not effects.is_empty()
	for eff in effects:
		var eid: String = str(eff.get("id", ""))
		var rem_ms: int = int(eff.get("remaining_ms", 0))
		if eid.is_empty() or rem_ms <= 0:
			continue
		var einfo: Dictionary = Protocol.get_effect_info(eid)
		var col: Color = einfo.get("color", Color(0.80, 0.85, 0.95)) as Color
		var pill := PanelContainer.new()
		var sb := StyleBoxFlat.new()
		sb.bg_color = col.darkened(0.72)
		sb.border_color = col
		sb.set_border_width_all(1)
		sb.set_corner_radius_all(4)
		sb.content_margin_left = 6
		sb.content_margin_right = 6
		sb.content_margin_top = 2
		sb.content_margin_bottom = 2
		pill.add_theme_stylebox_override("panel", sb)
		var lbl := Label.new()
		lbl.text = "%s %.1fs" % [str(einfo.get("short", eid.to_upper())), float(rem_ms) / 1000.0]
		lbl.add_theme_font_size_override("font_size", 10)
		lbl.add_theme_color_override("font_color", col.lightened(0.35))
		pill.add_child(lbl)
		container.add_child(pill)


func _build_ui() -> void:
	var panel_style := _make_panel_style()

	# Top-left status bar
	var status_panel := PanelContainer.new()
	status_panel.add_theme_stylebox_override("panel", panel_style)
	status_panel.position = Vector2(14.0, 14.0)
	status_panel.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(status_panel)

	_status_label = Label.new()
	_status_label.add_theme_font_size_override("font_size", 13)
	_status_label.add_theme_color_override("font_color", Color(0.88, 0.94, 1.0))
	status_panel.add_child(_status_label)
	_refresh_status()

	# Unit Frames row (Player + Target) below status bar
	var frames_row := HBoxContainer.new()
	frames_row.position = Vector2(14.0, 56.0)
	frames_row.add_theme_constant_override("separation", 12)
	frames_row.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(frames_row)

	# Player Unit Frame
	var player_panel := PanelContainer.new()
	player_panel.custom_minimum_size = Vector2(246.0, 0.0)
	player_panel.add_theme_stylebox_override("panel", _make_panel_style(Color(0.30, 0.65, 0.95, 0.80)))
	player_panel.mouse_filter = Control.MOUSE_FILTER_IGNORE
	frames_row.add_child(player_panel)

	var pvbox := VBoxContainer.new()
	pvbox.add_theme_constant_override("separation", 3)
	player_panel.add_child(pvbox)

	_player_name_lbl = Label.new()
	_player_name_lbl.text = "Player (Lv. 1 Warrior)"
	_player_name_lbl.add_theme_font_size_override("font_size", 14)
	_player_name_lbl.add_theme_color_override("font_color", Color(0.80, 0.95, 1.0))
	pvbox.add_child(_player_name_lbl)

	_player_hp_bar = ProgressBar.new()
	_player_hp_bar.custom_minimum_size = Vector2(220.0, 16.0)
	_player_hp_bar.show_percentage = false
	_player_hp_bar.max_value = 130.0
	_player_hp_bar.value = 130.0
	_player_hp_bar.add_theme_stylebox_override("background", _make_bar_bg())
	_player_hp_bar.add_theme_stylebox_override("fill", _make_bar_fill(Color(0.20, 0.72, 0.34)))
	pvbox.add_child(_player_hp_bar)

	_player_hp_lbl = Label.new()
	_player_hp_lbl.text = "130 / 130 HP"
	_player_hp_lbl.add_theme_font_size_override("font_size", 11)
	_player_hp_lbl.add_theme_color_override("font_color", Color(0.90, 0.95, 0.92))
	pvbox.add_child(_player_hp_lbl)

	_player_res_bar = ProgressBar.new()
	_player_res_bar.custom_minimum_size = Vector2(220.0, 12.0)
	_player_res_bar.show_percentage = false
	_player_res_bar.max_value = 100.0
	_player_res_bar.value = 0.0
	_player_res_bar.add_theme_stylebox_override("background", _make_bar_bg())
	_player_res_bar.add_theme_stylebox_override("fill", _make_bar_fill(Color(0.84, 0.24, 0.20)))
	pvbox.add_child(_player_res_bar)

	_player_res_lbl = Label.new()
	_player_res_lbl.text = "0 / 100 Rage"
	_player_res_lbl.add_theme_font_size_override("font_size", 11)
	_player_res_lbl.add_theme_color_override("font_color", Color(0.88, 0.88, 0.96))
	pvbox.add_child(_player_res_lbl)

	_player_effects_row = HBoxContainer.new()
	_player_effects_row.add_theme_constant_override("separation", 4)
	_player_effects_row.visible = false
	pvbox.add_child(_player_effects_row)

	# Target Unit Frame
	_target_panel = PanelContainer.new()
	_target_panel.custom_minimum_size = Vector2(246.0, 0.0)
	_target_panel.add_theme_stylebox_override("panel", _make_panel_style(Color(0.88, 0.32, 0.28, 0.85)))
	_target_panel.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_target_panel.visible = false
	frames_row.add_child(_target_panel)

	var tvbox := VBoxContainer.new()
	tvbox.add_theme_constant_override("separation", 3)
	_target_panel.add_child(tvbox)

	_target_name_lbl = Label.new()
	_target_name_lbl.add_theme_font_size_override("font_size", 14)
	_target_name_lbl.add_theme_color_override("font_color", Color(1.0, 0.86, 0.75))
	tvbox.add_child(_target_name_lbl)

	_target_meta_lbl = Label.new()
	_target_meta_lbl.add_theme_font_size_override("font_size", 11)
	_target_meta_lbl.add_theme_color_override("font_color", Color(0.76, 0.80, 0.88))
	tvbox.add_child(_target_meta_lbl)

	_target_hp_bar = ProgressBar.new()
	_target_hp_bar.custom_minimum_size = Vector2(220.0, 15.0)
	_target_hp_bar.show_percentage = false
	_target_hp_bar.add_theme_stylebox_override("background", _make_bar_bg())
	_target_hp_bar.add_theme_stylebox_override("fill", _make_bar_fill(Color(0.84, 0.24, 0.22)))
	tvbox.add_child(_target_hp_bar)

	_target_hp_lbl = Label.new()
	_target_hp_lbl.add_theme_font_size_override("font_size", 11)
	_target_hp_lbl.add_theme_color_override("font_color", Color(0.96, 0.88, 0.88))
	tvbox.add_child(_target_hp_lbl)

	_target_res_bar = ProgressBar.new()
	_target_res_bar.custom_minimum_size = Vector2(220.0, 10.0)
	_target_res_bar.show_percentage = false
	_target_res_bar.add_theme_stylebox_override("background", _make_bar_bg())
	_target_res_bar.add_theme_stylebox_override("fill", _make_bar_fill(Color(0.22, 0.50, 0.94)))
	_target_res_bar.visible = false
	tvbox.add_child(_target_res_bar)

	_target_res_lbl = Label.new()
	_target_res_lbl.add_theme_font_size_override("font_size", 10)
	_target_res_lbl.add_theme_color_override("font_color", Color(0.82, 0.88, 0.98))
	_target_res_lbl.visible = false
	tvbox.add_child(_target_res_lbl)

	_target_effects_row = HBoxContainer.new()
	_target_effects_row.add_theme_constant_override("separation", 4)
	_target_effects_row.visible = false
	tvbox.add_child(_target_effects_row)

	# Center Death Banner
	_death_banner = PanelContainer.new()
	_death_banner.add_theme_stylebox_override("panel", _make_panel_style(Color(0.92, 0.25, 0.25, 0.90)))
	_death_banner.set_anchors_preset(Control.PRESET_CENTER_TOP)
	_death_banner.offset_left = -180.0
	_death_banner.offset_top = 80.0
	_death_banner.offset_right = 180.0
	_death_banner.offset_bottom = 132.0
	_death_banner.visible = false
	add_child(_death_banner)

	var death_lbl := Label.new()
	death_lbl.text = "YOU HAVE FALLEN — Respawning at camp..."
	death_lbl.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	death_lbl.add_theme_font_size_override("font_size", 15)
	death_lbl.add_theme_color_override("font_color", Color(1.0, 0.45, 0.42))
	_death_banner.add_child(death_lbl)

	# Top-right buttons + controls legend (grow_horizontal = BEGIN so wider rows expand left, never off-screen right)
	var top_right := VBoxContainer.new()
	top_right.name = "TopRightHUD"
	top_right.set_anchors_preset(Control.PRESET_TOP_RIGHT)
	top_right.grow_horizontal = Control.GROW_DIRECTION_BEGIN
	top_right.offset_left = -380.0
	top_right.offset_top = 14.0
	top_right.offset_right = -14.0
	top_right.offset_bottom = 340.0
	top_right.add_theme_constant_override("separation", 8)
	top_right.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(top_right)

	var top_btn_row := HBoxContainer.new()
	top_btn_row.size_flags_horizontal = Control.SIZE_SHRINK_END
	top_btn_row.add_theme_constant_override("separation", 8)
	top_right.add_child(top_btn_row)

	var chars_btn := Button.new()
	chars_btn.text = "Characters"
	chars_btn.pressed.connect(func() -> void: return_to_characters_requested.emit())
	top_btn_row.add_child(chars_btn)

	_bag_btn = Button.new()
	_bag_btn.text = "Bag 0/16 (0g) [I]"
	_bag_btn.pressed.connect(toggle_inventory)
	top_btn_row.add_child(_bag_btn)

	var disc_btn := Button.new()
	disc_btn.text = "Disconnect"
	disc_btn.pressed.connect(func() -> void: disconnect_requested.emit())
	top_btn_row.add_child(disc_btn)

	_controls_panel = PanelContainer.new()
	_controls_panel.size_flags_horizontal = Control.SIZE_SHRINK_END
	_controls_panel.add_theme_stylebox_override("panel", panel_style)
	_controls_panel.mouse_filter = Control.MOUSE_FILTER_IGNORE
	top_right.add_child(_controls_panel)

	var controls_lbl := Label.new()
	controls_lbl.add_theme_font_size_override("font_size", 12)
	controls_lbl.add_theme_color_override("font_color", Color(0.80, 0.86, 0.94))
	controls_lbl.text = (
		"Controls (H to hide)\n"
		+ "W/S: Forward / Back\n"
		+ "A/D: Turn (Strafe w/ RMB)\n"
		+ "Q/E: Strafe Left / Right\n"
		+ "RMB Drag: Steer & Orbit\n"
		+ "LMB Drag: Free Orbit\n"
		+ "Click: Target NPC or Ally\n"
		+ "Tab: Cycle Hostile NPCs\n"
		+ "1 / 2 / 3 / 4: Class Abilities\n"
		+ "I / B: Inventory & Gear\n"
		+ "F / E / Click: Loot Bag\n"
		+ "Esc: Clear Target | /: Walk\n"
		+ "Enter: Zone Chat"
	)
	_controls_panel.add_child(controls_lbl)

	# Bottom-left Zone Chat box
	var chat_panel := PanelContainer.new()
	chat_panel.add_theme_stylebox_override("panel", panel_style)
	chat_panel.set_anchors_preset(Control.PRESET_BOTTOM_LEFT)
	chat_panel.offset_left = 14.0
	chat_panel.offset_top = -236.0
	chat_panel.offset_right = 390.0
	chat_panel.offset_bottom = -14.0
	add_child(chat_panel)

	var chat_vbox := VBoxContainer.new()
	chat_vbox.add_theme_constant_override("separation", 6)
	chat_panel.add_child(chat_vbox)

	_chat_log = RichTextLabel.new()
	_chat_log.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_chat_log.scroll_following = true
	_chat_log.bbcode_enabled = false
	_chat_log.selection_enabled = true
	_chat_log.add_theme_font_size_override("normal_font_size", 13)
	chat_vbox.add_child(_chat_log)

	_chat_input = LineEdit.new()
	_chat_input.placeholder_text = "Press Enter to chat in [Zone]..."
	_chat_input.max_length = Protocol.CHAT_MAX_LEN
	_chat_input.focus_entered.connect(func() -> void: chat_focus_changed.emit(true))
	_chat_input.focus_exited.connect(func() -> void: chat_focus_changed.emit(false))
	_chat_input.text_submitted.connect(_on_chat_submitted)
	chat_vbox.add_child(_chat_input)

	# Bottom-center 4-slot Action Bar + XP Bar
	var action_panel := PanelContainer.new()
	action_panel.add_theme_stylebox_override("panel", panel_style)
	action_panel.set_anchors_preset(Control.PRESET_BOTTOM_WIDE)
	action_panel.anchor_left = 0.5
	action_panel.anchor_right = 0.5
	action_panel.offset_left = -280.0
	action_panel.offset_top = -118.0
	action_panel.offset_right = 280.0
	action_panel.offset_bottom = -14.0
	add_child(action_panel)

	var action_vbox := VBoxContainer.new()
	action_vbox.add_theme_constant_override("separation", 6)
	action_panel.add_child(action_vbox)

	_action_btn_row = HBoxContainer.new()
	_action_btn_row.alignment = BoxContainer.ALIGNMENT_CENTER
	_action_btn_row.add_theme_constant_override("separation", 8)
	action_vbox.add_child(_action_btn_row)

	_rebuild_action_bar_for_class(_local_class_id)

	# Centered Inventory & Equipment Panel (toggled with I / B or Bag button)
	var inv_center := CenterContainer.new()
	inv_center.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	inv_center.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(inv_center)
	_inventory_panel = InventoryPanel.new()
	_inventory_panel.equip_requested.connect(func(slot: int) -> void: equip_requested.emit(slot))
	_inventory_panel.unequip_requested.connect(func(eslot: String) -> void: unequip_requested.emit(eslot))
	_inventory_panel.use_requested.connect(func(slot: int) -> void: use_requested.emit(slot))
	_inventory_panel.drop_requested.connect(func(slot: int) -> void: drop_requested.emit(slot))
	_inventory_panel.close_requested.connect(func() -> void: _inventory_panel.visible = false)
	inv_center.add_child(_inventory_panel)

	var xp_box := VBoxContainer.new()
	xp_box.add_theme_constant_override("separation", 2)
	action_vbox.add_child(xp_box)

	_xp_bar = ProgressBar.new()
	_xp_bar.custom_minimum_size = Vector2(520.0, 12.0)
	_xp_bar.show_percentage = false
	_xp_bar.max_value = 100.0
	_xp_bar.value = 0.0
	_xp_bar.add_theme_stylebox_override("background", _make_bar_bg())
	_xp_bar.add_theme_stylebox_override("fill", _make_bar_fill(Color(0.56, 0.34, 0.88)))
	xp_box.add_child(_xp_bar)

	_xp_lbl = Label.new()
	_xp_lbl.text = "XP: 0 / 100 (0%)"
	_xp_lbl.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_xp_lbl.add_theme_font_size_override("font_size", 11)
	_xp_lbl.add_theme_color_override("font_color", Color(0.84, 0.78, 0.98))
	xp_box.add_child(_xp_lbl)


func _rebuild_action_bar_for_class(class_id: String) -> void:
	_action_class_id = Protocol.normalize_class_id(class_id)
	if _action_btn_row == null:
		return
	for child in _action_btn_row.get_children():
		child.queue_free()
	_ability_buttons.clear()

	for aid in Protocol.get_class_abilities(_action_class_id):
		var meta: Dictionary = Protocol.get_ability_info(aid)
		var btn := Button.new()
		btn.custom_minimum_size = Vector2(126.0, 54.0)
		btn.focus_mode = Control.FOCUS_NONE
		btn.tooltip_text = str(meta.get("desc", ""))
		btn.text = "[%s] %s" % [str(meta.get("hotkey", "")), str(meta.get("label", aid))]
		var captured_id: String = aid
		btn.pressed.connect(func() -> void: ability_clicked.emit(captured_id))
		_action_btn_row.add_child(btn)
		_ability_buttons[aid] = btn
	_refresh_action_bar()


func _refresh_action_bar() -> void:
	var now_ms: int = Time.get_ticks_msec()
	var gcd_rem_ms: int = maxi(0, _gcd_end_ms - now_ms)
	var has_target: bool = not _current_target.is_empty()
	var target_dist: float = float(_current_target.get("distance", 999.0)) if has_target else 999.0
	var target_kind: String = str(_current_target.get("kind", "")) if has_target else ""
	var target_alive: bool = has_target and str(_current_target.get("state", "alive")) == "alive"
	var target_is_alive_npc: bool = target_alive and target_kind == "npc"

	for aid in Protocol.get_class_abilities(_local_class_id):
		if not _ability_buttons.has(aid):
			continue
		var btn: Button = _ability_buttons[aid]
		var meta: Dictionary = Protocol.get_ability_info(aid)
		var cd_end: int = int(_ability_cd_ends_ms.get(aid, 0))
		var cd_rem_ms: int = maxi(0, cd_end - now_ms)
		if cd_rem_ms == 0 and _ability_cd_ends_ms.has(aid):
			_ability_cd_ends_ms.erase(aid)

		var effective_rem_ms: int = maxi(cd_rem_ms, gcd_rem_ms)
		var mode: String = str(meta.get("target_mode", "enemy"))
		var rng: float = float(meta.get("range", 0.0))
		var cost: int = int(meta.get("resource_cost", 0))
		var gain: int = int(meta.get("resource_gain", 0))
		var res_abbr: String = "R" if str(meta.get("resource_type", "mana")) == "rage" else "M"
		var cost_str: String = ("+%d%s" % [gain, res_abbr]) if gain > 0 else ("%d%s" % [cost, res_abbr] if cost > 0 else "Free")

		if effective_rem_ms > 0:
			var tag: String = "GCD" if (gcd_rem_ms > cd_rem_ms) else "CD"
			btn.text = "[%s] %s\n%s %.1fs" % [
				str(meta.get("hotkey", "")),
				str(meta.get("label", aid)),
				tag,
				float(effective_rem_ms) / 1000.0,
			]
			btn.modulate = Color(0.62, 0.64, 0.72)
		else:
			var hint: String = cost_str
			if mode == "enemy":
				hint = "%.0fm • %s" % [rng, cost_str]
			elif mode == "aoe":
				hint = "%.0fm AoE • %s" % [rng, cost_str]
			elif mode == "friendly":
				hint = "Ally/Self • %s" % cost_str
			else:
				hint = "Self • %s" % cost_str
			btn.text = "[%s] %s\n%s" % [str(meta.get("hotkey", "")), str(meta.get("label", aid)), hint]

			if _local_dead:
				btn.modulate = Color(0.55, 0.45, 0.45)
			elif cost > 0 and _local_resource < cost:
				btn.modulate = Color(0.52, 0.62, 0.88)
			elif mode == "enemy" and (not target_is_alive_npc or target_dist > rng):
				btn.modulate = Color(0.95, 0.65, 0.65)
			elif mode == "friendly" and has_target and target_kind == "player" and (not target_alive or target_dist > rng):
				btn.modulate = Color(0.95, 0.65, 0.65)
			else:
				btn.modulate = Color.WHITE


func _on_chat_submitted(raw_text: String) -> void:
	var trimmed: String = raw_text.strip_edges()
	_chat_input.clear()
	_chat_input.release_focus()
	if not trimmed.is_empty():
		chat_submitted.emit(trimmed)


func _refresh_status() -> void:
	if _status_label == null:
		return
	var mode_str: String = "Run" if _run_enabled else "Walk"
	_status_label.text = "%s  |  RTT: %d ms  |  Players: %d  |  Pos: (%.1f, %.1f)  |  %s" % [
		_host_label,
		_rtt_ms,
		_player_count,
		_pos.x,
		_pos.z,
		mode_str,
	]
