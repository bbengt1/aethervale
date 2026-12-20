class_name CharacterSelectScreen
extends Control

## Full-rect lobby overlay for 5-slot Character Select and Character Creation,
## leaving the left/center viewport open for the live 3D rotating Knight preview.

signal enter_world_requested(character_id: int)
signal create_character_requested(char_name: String, class_id: String, primary_color: int, accent_color: int)
signal delete_character_requested(character_id: int)
signal logout_requested()
signal preview_character_changed(char_name: String, level: int, appearance: Dictionary, class_id: String)

var _account_email: String = ""
var _max_characters: int = Protocol.MAX_CHARACTERS_PER_ACCOUNT
var _characters: Array[Dictionary] = []
var _selected_character_id: int = 0
var _pending_delete_id: int = 0
var _in_create_mode: bool = false
var _create_class_id: String = Protocol.DEFAULT_CLASS_ID
var _create_primary: int = 0
var _create_accent: int = 3
var _busy: bool = false

var _account_label: Label
var _slot_count_label: Label
var _hero_banner_name: Label
var _hero_banner_sub: Label

# Select mode widgets
var _select_box: VBoxContainer
var _roster_list: VBoxContainer
var _enter_btn: Button
var _new_char_btn: Button
var _delete_btn: Button
var _delete_confirm_box: PanelContainer
var _delete_confirm_label: Label
var _delete_confirm_yes_btn: Button
var _delete_confirm_cancel_btn: Button
var _logout_btn: Button

# Create mode widgets
var _create_box: VBoxContainer
var _name_edit: LineEdit
var _class_btns: Dictionary = {}
var _class_details_label: Label
var _primary_btns: Array[Button] = []
var _accent_btns: Array[Button] = []
var _create_submit_btn: Button
var _create_back_btn: Button

var _status_label: Label


func _ready() -> void:
	set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	mouse_filter = Control.MOUSE_FILTER_STOP
	_build_ui()
	_refresh_view()


func set_account_state(email: String, max_chars: int, characters: Array, select_char_id: int = -1) -> void:
	_account_email = email
	_max_characters = maxi(1, max_chars)
	_characters.clear()
	for entry in characters:
		if entry is Dictionary:
			_characters.append(entry)
	_pending_delete_id = 0
	if select_char_id > 0:
		_selected_character_id = select_char_id
	elif _find_character(_selected_character_id).is_empty():
		_selected_character_id = int(_characters[0].get("character_id", 0)) if not _characters.is_empty() else 0
	_in_create_mode = _characters.is_empty()
	_busy = false
	_refresh_view()


func update_roster(max_chars: int, characters: Array, select_char_id: int = -1) -> void:
	_max_characters = maxi(1, max_chars)
	_characters.clear()
	for entry in characters:
		if entry is Dictionary:
			_characters.append(entry)
	_pending_delete_id = 0
	if select_char_id > 0:
		_selected_character_id = select_char_id
	elif _find_character(_selected_character_id).is_empty():
		_selected_character_id = int(_characters[0].get("character_id", 0)) if not _characters.is_empty() else 0
	_in_create_mode = _characters.is_empty()
	_busy = false
	_refresh_view()


func add_created_character(ch: Dictionary) -> void:
	_characters.append(ch)
	_selected_character_id = int(ch.get("character_id", 0))
	_pending_delete_id = 0
	_in_create_mode = false
	_busy = false
	if _name_edit != null:
		_name_edit.text = ""
	_refresh_view()
	set_status("Created %s! Ready to enter Aethervale." % str(ch.get("name", "Hero")), false)


func remove_deleted_character(character_id: int) -> void:
	var kept: Array[Dictionary] = []
	for ch in _characters:
		if int(ch.get("character_id", 0)) != character_id:
			kept.append(ch)
	_characters = kept
	_pending_delete_id = 0
	if _selected_character_id == character_id:
		_selected_character_id = int(_characters[0].get("character_id", 0)) if not _characters.is_empty() else 0
	_in_create_mode = _characters.is_empty()
	_busy = false
	_refresh_view()
	set_status("Character deleted.", false)


func set_busy(busy: bool, message: String = "") -> void:
	_busy = busy
	_refresh_buttons()
	if not message.is_empty():
		set_status(message, false)


func set_status(message: String, is_error: bool = false) -> void:
	if _status_label == null:
		return
	_status_label.text = message
	_status_label.add_theme_color_override(
		"font_color",
		Color(1.0, 0.45, 0.45) if is_error else Color(0.84, 0.90, 0.98)
	)


func get_selected_character() -> Dictionary:
	return _find_character(_selected_character_id)


func _find_character(character_id: int) -> Dictionary:
	for ch in _characters:
		if int(ch.get("character_id", 0)) == character_id:
			return ch
	return {}


func _build_ui() -> void:
	# Bottom-left nameplate badge for the live 3D Knight turntable
	var hero_badge := PanelContainer.new()
	hero_badge.anchor_left = 0.0
	hero_badge.anchor_top = 1.0
	hero_badge.anchor_right = 0.0
	hero_badge.anchor_bottom = 1.0
	hero_badge.offset_left = 24
	hero_badge.offset_top = -104
	hero_badge.offset_right = 380
	hero_badge.offset_bottom = -24
	var badge_style := StyleBoxFlat.new()
	badge_style.bg_color = Color(0.08, 0.11, 0.17, 0.78)
	badge_style.border_color = Color(0.45, 0.58, 0.78, 0.60)
	badge_style.set_border_width_all(1)
	badge_style.set_corner_radius_all(8)
	badge_style.content_margin_left = 16
	badge_style.content_margin_right = 16
	badge_style.content_margin_top = 10
	badge_style.content_margin_bottom = 10
	hero_badge.add_theme_stylebox_override("panel", badge_style)
	add_child(hero_badge)

	var hero_v := VBoxContainer.new()
	hero_v.add_theme_constant_override("separation", 2)
	hero_badge.add_child(hero_v)

	_hero_banner_name = Label.new()
	_hero_banner_name.text = "New Knight"
	_hero_banner_name.add_theme_font_size_override("font_size", 22)
	_hero_banner_name.add_theme_color_override("font_color", Color(0.96, 0.89, 0.68))
	hero_v.add_child(_hero_banner_name)

	_hero_banner_sub = Label.new()
	_hero_banner_sub.text = "Level 1 Knight — Starter Valley"
	_hero_banner_sub.add_theme_font_size_override("font_size", 13)
	_hero_banner_sub.add_theme_color_override("font_color", Color(0.76, 0.84, 0.94))
	hero_v.add_child(_hero_banner_sub)

	# Right-anchored panel for Character Roster & Character Creation
	var side_panel := PanelContainer.new()
	side_panel.anchor_left = 1.0
	side_panel.anchor_top = 0.0
	side_panel.anchor_right = 1.0
	side_panel.anchor_bottom = 1.0
	side_panel.offset_left = -404
	side_panel.offset_top = 20
	side_panel.offset_right = -20
	side_panel.offset_bottom = -20
	side_panel.grow_horizontal = Control.GROW_DIRECTION_BEGIN
	side_panel.clip_contents = true
	var style := StyleBoxFlat.new()
	style.bg_color = Color(0.09, 0.12, 0.18, 0.93)
	style.border_color = Color(0.42, 0.58, 0.80, 0.85)
	style.set_border_width_all(2)
	style.set_corner_radius_all(10)
	style.content_margin_left = 20
	style.content_margin_right = 20
	style.content_margin_top = 18
	style.content_margin_bottom = 18
	side_panel.add_theme_stylebox_override("panel", style)
	add_child(side_panel)

	var root_v := VBoxContainer.new()
	root_v.add_theme_constant_override("separation", 10)
	side_panel.add_child(root_v)

	var title := Label.new()
	title.text = "CHARACTER SELECT"
	title.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	title.add_theme_font_size_override("font_size", 22)
	title.add_theme_color_override("font_color", Color(0.95, 0.88, 0.65))
	root_v.add_child(title)

	_account_label = Label.new()
	_account_label.text = ""
	_account_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_account_label.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	_account_label.add_theme_font_size_override("font_size", 12)
	_account_label.add_theme_color_override("font_color", Color(0.70, 0.78, 0.90))
	root_v.add_child(_account_label)

	_slot_count_label = Label.new()
	_slot_count_label.text = "Characters (0 / 5)"
	_slot_count_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_slot_count_label.add_theme_font_size_override("font_size", 13)
	_slot_count_label.add_theme_color_override("font_color", Color(0.84, 0.90, 0.98))
	root_v.add_child(_slot_count_label)

	# --- SELECT MODE ---
	_select_box = VBoxContainer.new()
	_select_box.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_select_box.add_theme_constant_override("separation", 10)
	root_v.add_child(_select_box)

	var scroll := ScrollContainer.new()
	scroll.size_flags_vertical = Control.SIZE_EXPAND_FILL
	scroll.horizontal_scroll_mode = ScrollContainer.SCROLL_MODE_DISABLED
	_select_box.add_child(scroll)

	_roster_list = VBoxContainer.new()
	_roster_list.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_roster_list.add_theme_constant_override("separation", 8)
	scroll.add_child(_roster_list)

	# Inline delete confirmation box (hidden until Delete is clicked)
	_delete_confirm_box = PanelContainer.new()
	_delete_confirm_box.visible = false
	var del_sb := StyleBoxFlat.new()
	del_sb.bg_color = Color(0.30, 0.10, 0.12, 0.92)
	del_sb.border_color = Color(0.92, 0.36, 0.36, 0.90)
	del_sb.set_border_width_all(1)
	del_sb.set_corner_radius_all(6)
	del_sb.content_margin_left = 10
	del_sb.content_margin_right = 10
	del_sb.content_margin_top = 8
	del_sb.content_margin_bottom = 8
	_delete_confirm_box.add_theme_stylebox_override("panel", del_sb)
	_select_box.add_child(_delete_confirm_box)

	var del_v := VBoxContainer.new()
	del_v.add_theme_constant_override("separation", 6)
	_delete_confirm_box.add_child(del_v)

	_delete_confirm_label = Label.new()
	_delete_confirm_label.text = "Delete character permanently?"
	_delete_confirm_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	_delete_confirm_label.add_theme_color_override("font_color", Color(1.0, 0.85, 0.85))
	del_v.add_child(_delete_confirm_label)

	var del_btns := HBoxContainer.new()
	del_btns.add_theme_constant_override("separation", 8)
	del_v.add_child(del_btns)

	_delete_confirm_yes_btn = Button.new()
	_delete_confirm_yes_btn.text = "Confirm Delete"
	_delete_confirm_yes_btn.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_delete_confirm_yes_btn.pressed.connect(_on_confirm_delete_pressed)
	del_btns.add_child(_delete_confirm_yes_btn)

	_delete_confirm_cancel_btn = Button.new()
	_delete_confirm_cancel_btn.text = "Cancel"
	_delete_confirm_cancel_btn.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_delete_confirm_cancel_btn.pressed.connect(_on_cancel_delete_pressed)
	del_btns.add_child(_delete_confirm_cancel_btn)

	_enter_btn = Button.new()
	_enter_btn.text = "Enter World"
	_enter_btn.custom_minimum_size = Vector2(0, 42)
	_enter_btn.pressed.connect(_on_enter_world_pressed)
	_select_box.add_child(_enter_btn)

	var action_row := HBoxContainer.new()
	action_row.add_theme_constant_override("separation", 8)
	_select_box.add_child(action_row)

	_new_char_btn = Button.new()
	_new_char_btn.text = "Create Character"
	_new_char_btn.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_new_char_btn.custom_minimum_size = Vector2(0, 36)
	_new_char_btn.pressed.connect(_on_open_create_pressed)
	action_row.add_child(_new_char_btn)

	_delete_btn = Button.new()
	_delete_btn.text = "Delete"
	_delete_btn.custom_minimum_size = Vector2(96, 36)
	_delete_btn.pressed.connect(_on_delete_pressed)
	action_row.add_child(_delete_btn)

	_logout_btn = Button.new()
	_logout_btn.text = "Log Out"
	_logout_btn.custom_minimum_size = Vector2(0, 34)
	_logout_btn.pressed.connect(_on_logout_pressed)
	_select_box.add_child(_logout_btn)

	# --- CREATE MODE ---
	_create_box = VBoxContainer.new()
	_create_box.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_create_box.add_theme_constant_override("separation", 10)
	_create_box.visible = false
	root_v.add_child(_create_box)

	var create_hdr := Label.new()
	create_hdr.text = "Create New Hero"
	create_hdr.add_theme_font_size_override("font_size", 16)
	create_hdr.add_theme_color_override("font_color", Color(0.95, 0.88, 0.65))
	_create_box.add_child(create_hdr)

	var name_lbl := Label.new()
	name_lbl.text = "Character Name (3–20 chars: A-Z, 0-9, _, -)"
	name_lbl.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	name_lbl.add_theme_color_override("font_color", Color(0.80, 0.86, 0.94))
	_create_box.add_child(name_lbl)

	_name_edit = LineEdit.new()
	_name_edit.placeholder_text = "Aldric"
	_name_edit.max_length = 20
	_name_edit.text_changed.connect(func(_t: String) -> void: _emit_preview())
	_name_edit.text_submitted.connect(func(_t: String) -> void: _on_create_submit_pressed())
	_create_box.add_child(_name_edit)

	var class_lbl := Label.new()
	class_lbl.text = "Character Class"
	class_lbl.add_theme_color_override("font_color", Color(0.80, 0.86, 0.94))
	_create_box.add_child(class_lbl)

	var class_row := HBoxContainer.new()
	class_row.add_theme_constant_override("separation", 6)
	_create_box.add_child(class_row)

	_class_btns.clear()
	for cid in Protocol.CLASS_ORDER:
		var cinfo: Dictionary = Protocol.get_class_info(cid)
		var cbtn := Button.new()
		cbtn.text = str(cinfo["name"])
		cbtn.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		cbtn.custom_minimum_size = Vector2(0, 34)
		var captured_cid: String = cid
		cbtn.pressed.connect(func() -> void: _select_class(captured_cid))
		class_row.add_child(cbtn)
		_class_btns[cid] = cbtn

	var details_panel := PanelContainer.new()
	var dsb := StyleBoxFlat.new()
	dsb.bg_color = Color(0.11, 0.15, 0.22, 0.90)
	dsb.border_color = Color(0.32, 0.44, 0.62, 0.70)
	dsb.set_border_width_all(1)
	dsb.set_corner_radius_all(6)
	dsb.content_margin_left = 10
	dsb.content_margin_right = 10
	dsb.content_margin_top = 8
	dsb.content_margin_bottom = 8
	details_panel.add_theme_stylebox_override("panel", dsb)
	_create_box.add_child(details_panel)

	_class_details_label = Label.new()
	_class_details_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	_class_details_label.add_theme_font_size_override("font_size", 12)
	_class_details_label.add_theme_color_override("font_color", Color(0.84, 0.90, 0.98))
	details_panel.add_child(_class_details_label)

	var prim_lbl := Label.new()
	prim_lbl.text = "Primary Armor Color"
	prim_lbl.add_theme_color_override("font_color", Color(0.80, 0.86, 0.94))
	_create_box.add_child(prim_lbl)

	var prim_grid := GridContainer.new()
	prim_grid.columns = 3
	prim_grid.add_theme_constant_override("h_separation", 6)
	prim_grid.add_theme_constant_override("v_separation", 6)
	_create_box.add_child(prim_grid)

	_primary_btns.clear()
	for idx in range(Protocol.APPEARANCE_PALETTES.size()):
		var pal: Dictionary = Protocol.APPEARANCE_PALETTES[idx]
		var btn := Button.new()
		btn.text = str(pal["name"])
		btn.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		btn.custom_minimum_size = Vector2(0, 32)
		var captured_idx: int = idx
		btn.pressed.connect(func() -> void: _select_primary_color(captured_idx))
		prim_grid.add_child(btn)
		_primary_btns.append(btn)

	var acc_lbl := Label.new()
	acc_lbl.text = "Accent / Cape Color"
	acc_lbl.add_theme_color_override("font_color", Color(0.80, 0.86, 0.94))
	_create_box.add_child(acc_lbl)

	var acc_grid := GridContainer.new()
	acc_grid.columns = 3
	acc_grid.add_theme_constant_override("h_separation", 6)
	acc_grid.add_theme_constant_override("v_separation", 6)
	_create_box.add_child(acc_grid)

	_accent_btns.clear()
	for idx in range(Protocol.APPEARANCE_PALETTES.size()):
		var pal: Dictionary = Protocol.APPEARANCE_PALETTES[idx]
		var btn := Button.new()
		btn.text = str(pal["name"])
		btn.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		btn.custom_minimum_size = Vector2(0, 32)
		var captured_idx: int = idx
		btn.pressed.connect(func() -> void: _select_accent_color(captured_idx))
		acc_grid.add_child(btn)
		_accent_btns.append(btn)

	var spacer := Control.new()
	spacer.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_create_box.add_child(spacer)

	_create_submit_btn = Button.new()
	_create_submit_btn.text = "Create Character"
	_create_submit_btn.custom_minimum_size = Vector2(0, 42)
	_create_submit_btn.pressed.connect(_on_create_submit_pressed)
	_create_box.add_child(_create_submit_btn)

	_create_back_btn = Button.new()
	_create_back_btn.text = "Back to Character Select"
	_create_back_btn.custom_minimum_size = Vector2(0, 34)
	_create_back_btn.pressed.connect(_on_create_back_pressed)
	_create_box.add_child(_create_back_btn)

	_status_label = Label.new()
	_status_label.text = ""
	_status_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_status_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	_status_label.add_theme_font_size_override("font_size", 12)
	_status_label.add_theme_color_override("font_color", Color(0.84, 0.90, 0.98))
	root_v.add_child(_status_label)


func _refresh_view() -> void:
	if _account_label != null:
		_account_label.text = _account_email
	if _slot_count_label != null:
		_slot_count_label.text = "Characters (%d / %d)" % [_characters.size(), _max_characters]

	if _select_box != null:
		_select_box.visible = not _in_create_mode
	if _create_box != null:
		_create_box.visible = _in_create_mode

	_rebuild_roster_list()
	_refresh_swatch_styles()
	_refresh_buttons()
	_emit_preview()


func _rebuild_roster_list() -> void:
	if _roster_list == null:
		return
	for child in _roster_list.get_children():
		child.queue_free()

	if _characters.is_empty():
		var empty_lbl := Label.new()
		empty_lbl.text = "No characters yet. Create your first Knight!"
		empty_lbl.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
		empty_lbl.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
		empty_lbl.add_theme_color_override("font_color", Color(0.72, 0.78, 0.88))
		_roster_list.add_child(empty_lbl)
		return

	for ch in _characters:
		var cid: int = int(ch.get("character_id", 0))
		var cname: String = str(ch.get("name", "Hero"))
		var lvl: int = maxi(1, int(ch.get("level", 1)))
		var class_id: String = Protocol.normalize_class_id(ch.get("class_id", Protocol.DEFAULT_CLASS_ID))
		var class_name_str: String = Protocol.get_class_display_name(class_id)
		var app: Dictionary = Protocol.normalize_appearance(ch.get("appearance", null))
		var is_sel: bool = (cid == _selected_character_id)

		var btn := Button.new()
		btn.alignment = HORIZONTAL_ALIGNMENT_LEFT
		btn.custom_minimum_size = Vector2(0, 56)
		btn.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		btn.clip_text = true
		btn.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
		btn.add_theme_font_size_override("font_size", 13)
		btn.text = "  %s  [%s]\n  Lv. %d %s · %s / %s" % [
			cname,
			class_name_str.to_upper(),
			lvl,
			class_name_str,
			Protocol.get_palette_name(int(app["primary_color"])),
			Protocol.get_palette_name(int(app["accent_color"])),
		]
		var sb := StyleBoxFlat.new()
		sb.bg_color = Color(0.20, 0.34, 0.54, 0.95) if is_sel else Color(0.13, 0.17, 0.24, 0.88)
		sb.border_color = Protocol.get_palette_color(int(app["primary_color"])) if is_sel else Color(0.28, 0.36, 0.48, 0.65)
		sb.set_border_width_all(2 if is_sel else 1)
		sb.set_corner_radius_all(7)
		sb.content_margin_left = 10
		sb.content_margin_right = 10
		btn.add_theme_stylebox_override("normal", sb)
		btn.add_theme_stylebox_override("hover", sb)
		btn.add_theme_stylebox_override("pressed", sb)
		var captured_cid: int = cid
		btn.pressed.connect(func() -> void: _on_select_character(captured_cid))
		_roster_list.add_child(btn)


func _refresh_swatch_styles() -> void:
	_refresh_class_styles()
	for i in range(_primary_btns.size()):
		_style_swatch(_primary_btns[i], i, i == _create_primary)
	for i in range(_accent_btns.size()):
		_style_swatch(_accent_btns[i], i, i == _create_accent)


func _style_swatch(btn: Button, palette_idx: int, selected: bool) -> void:
	var col: Color = Protocol.get_palette_color(palette_idx)
	var sb := StyleBoxFlat.new()
	sb.bg_color = col.darkened(0.25 if selected else 0.55)
	sb.border_color = Color(1.0, 0.95, 0.75) if selected else col
	sb.set_border_width_all(3 if selected else 1)
	sb.set_corner_radius_all(5)
	btn.add_theme_stylebox_override("normal", sb)
	btn.add_theme_stylebox_override("hover", sb)
	btn.add_theme_stylebox_override("pressed", sb)


func _refresh_buttons() -> void:
	var has_sel: bool = not _find_character(_selected_character_id).is_empty()
	var at_cap: bool = _characters.size() >= _max_characters
	if _enter_btn != null:
		_enter_btn.disabled = _busy or not has_sel
	if _new_char_btn != null:
		_new_char_btn.disabled = _busy or at_cap
		_new_char_btn.text = "Slots Full (%d/%d)" % [_characters.size(), _max_characters] if at_cap else "Create Character"
	if _delete_btn != null:
		_delete_btn.disabled = _busy or not has_sel
	if _delete_confirm_box != null:
		_delete_confirm_box.visible = (_pending_delete_id > 0) and not _in_create_mode
	if _delete_confirm_yes_btn != null:
		_delete_confirm_yes_btn.disabled = _busy
	if _delete_confirm_cancel_btn != null:
		_delete_confirm_cancel_btn.disabled = _busy
	if _logout_btn != null:
		_logout_btn.disabled = _busy
	if _create_submit_btn != null:
		_create_submit_btn.disabled = _busy
	if _create_back_btn != null:
		_create_back_btn.disabled = _busy or _characters.is_empty()
		_create_back_btn.visible = not _characters.is_empty()


func _emit_preview() -> void:
	if _in_create_mode:
		var class_name_str: String = Protocol.get_class_display_name(_create_class_id)
		var preview_name: String = _name_edit.text.strip_edges() if _name_edit != null else ""
		if preview_name.is_empty():
			preview_name = "New %s" % class_name_str
		var app: Dictionary = {
			"primary_color": _create_primary,
			"accent_color": _create_accent,
		}
		if _hero_banner_name != null:
			_hero_banner_name.text = preview_name
		if _hero_banner_sub != null:
			_hero_banner_sub.text = "Level 1 %s — %s / %s" % [
				class_name_str,
				Protocol.get_palette_name(_create_primary),
				Protocol.get_palette_name(_create_accent),
			]
		preview_character_changed.emit(preview_name, 1, app, _create_class_id)
		return

	var ch: Dictionary = _find_character(_selected_character_id)
	if ch.is_empty():
		var fallback_app: Dictionary = {"primary_color": 0, "accent_color": 3}
		if _hero_banner_name != null:
			_hero_banner_name.text = "No Character Selected"
		if _hero_banner_sub != null:
			_hero_banner_sub.text = "Create a Hero to begin your journey"
		preview_character_changed.emit("Hero", 1, fallback_app, Protocol.DEFAULT_CLASS_ID)
		return

	var cname: String = str(ch.get("name", "Hero"))
	var lvl: int = maxi(1, int(ch.get("level", 1)))
	var class_id: String = Protocol.normalize_class_id(ch.get("class_id", Protocol.DEFAULT_CLASS_ID))
	var class_name_str: String = Protocol.get_class_display_name(class_id)
	var app: Dictionary = Protocol.normalize_appearance(ch.get("appearance", null))
	if _hero_banner_name != null:
		_hero_banner_name.text = cname
	if _hero_banner_sub != null:
		_hero_banner_sub.text = "Level %d %s — Starter Valley" % [lvl, class_name_str]
	preview_character_changed.emit(cname, lvl, app, class_id)


func _on_select_character(character_id: int) -> void:
	if _busy:
		return
	_selected_character_id = character_id
	_pending_delete_id = 0
	_rebuild_roster_list()
	_refresh_buttons()
	_emit_preview()


func _on_enter_world_pressed() -> void:
	if _busy or _selected_character_id <= 0:
		return
	_pending_delete_id = 0
	set_busy(true, "Entering Starter Valley...")
	enter_world_requested.emit(_selected_character_id)


func _on_open_create_pressed() -> void:
	if _busy or _characters.size() >= _max_characters:
		return
	_pending_delete_id = 0
	_in_create_mode = true
	set_status("Choose a name and armor colors for your Knight.", false)
	_refresh_view()
	if _name_edit != null:
		_name_edit.grab_focus()


func _on_create_back_pressed() -> void:
	if _busy or _characters.is_empty():
		return
	_in_create_mode = false
	set_status("", false)
	_refresh_view()


func _select_primary_color(idx: int) -> void:
	_create_primary = clampi(idx, 0, Protocol.APPEARANCE_PALETTES.size() - 1)
	_refresh_swatch_styles()
	_emit_preview()


func _select_accent_color(idx: int) -> void:
	_create_accent = clampi(idx, 0, Protocol.APPEARANCE_PALETTES.size() - 1)
	_refresh_swatch_styles()
	_emit_preview()


func _on_create_submit_pressed() -> void:
	if _busy:
		return
	var char_name: String = _name_edit.text.strip_edges()
	if not Protocol.is_valid_name(char_name):
		set_status("Name must be 3–20 chars (letters, digits, _ or -).", true)
		return
	set_busy(true, "Creating %s..." % char_name)
	create_character_requested.emit(char_name, _create_class_id, _create_primary, _create_accent)


func _on_delete_pressed() -> void:
	var ch: Dictionary = _find_character(_selected_character_id)
	if _busy or ch.is_empty():
		return
	_pending_delete_id = _selected_character_id
	if _delete_confirm_label != null:
		_delete_confirm_label.text = "Permanently delete %s (Lv. %d)?" % [
			str(ch.get("name", "Hero")),
			maxi(1, int(ch.get("level", 1))),
		]
	_refresh_buttons()


func _on_confirm_delete_pressed() -> void:
	if _busy or _pending_delete_id <= 0:
		return
	var cid: int = _pending_delete_id
	set_busy(true, "Deleting character...")
	delete_character_requested.emit(cid)


func _on_cancel_delete_pressed() -> void:
	_pending_delete_id = 0
	_refresh_buttons()


func _on_logout_pressed() -> void:
	if _busy:
		return
	_pending_delete_id = 0
	set_busy(true, "Logging out...")
	logout_requested.emit()


func _select_class(class_id: String) -> void:
	_create_class_id = Protocol.normalize_class_id(class_id)
	_refresh_class_styles()
	_emit_preview()


func _refresh_class_styles() -> void:
	for cid in _class_btns.keys():
		var btn: Button = _class_btns[cid]
		var is_sel: bool = (cid == _create_class_id)
		var col: Color = Protocol.get_class_color(cid)
		var sb := StyleBoxFlat.new()
		sb.bg_color = col.darkened(0.40 if is_sel else 0.72)
		sb.border_color = Color(1.0, 0.95, 0.75) if is_sel else col.darkened(0.25)
		sb.set_border_width_all(3 if is_sel else 1)
		sb.set_corner_radius_all(6)
		btn.add_theme_stylebox_override("normal", sb)
		btn.add_theme_stylebox_override("hover", sb)
		btn.add_theme_stylebox_override("pressed", sb)

	if _class_details_label != null:
		var info: Dictionary = Protocol.get_class_info(_create_class_id)
		var ab_lines: PackedStringArray = []
		for aid in Protocol.get_class_abilities(_create_class_id):
			var ainfo: Dictionary = Protocol.get_ability_info(aid)
			ab_lines.append("[%s] %s — %s" % [
				str(ainfo.get("hotkey", "")),
				str(ainfo.get("label", aid)),
				str(ainfo.get("desc", "")),
			])
		_class_details_label.text = "%s (%s) • %s • Base HP: %d\n%s" % [
			str(info["name"]),
			str(info["role"]),
			str(info["resource_label"]),
			int(info["base_hp"]),
			"\n".join(ab_lines),
		]
