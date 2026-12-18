class_name GameHUD
extends Control

## In-world HUD: connection/RTT/position status bar, controls help, and Zone Chat.

signal chat_submitted(text: String)
signal chat_focus_changed(is_focused: bool)
signal disconnect_requested

var _status_label: Label
var _controls_panel: PanelContainer
var _chat_log: RichTextLabel
var _chat_input: LineEdit

var _host_label: String = ""
var _rtt_ms: int = 0
var _player_count: int = 1
var _run_enabled: bool = true
var _pos: Vector3 = Vector3.ZERO


func _ready() -> void:
	set_anchors_preset(Control.PRESET_FULL_RECT)
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	_build_ui()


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


func _build_ui() -> void:
	var panel_style := StyleBoxFlat.new()
	panel_style.bg_color = Color(0.06, 0.08, 0.12, 0.78)
	panel_style.border_color = Color(0.35, 0.44, 0.58, 0.70)
	panel_style.set_border_width_all(1)
	panel_style.set_corner_radius_all(6)
	panel_style.set_content_margin_all(10)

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

	# Top-right disconnect + controls legend
	var top_right := VBoxContainer.new()
	top_right.set_anchors_preset(Control.PRESET_TOP_RIGHT)
	top_right.offset_left = -290.0
	top_right.offset_top = 14.0
	top_right.offset_right = -14.0
	top_right.offset_bottom = 260.0
	top_right.add_theme_constant_override("separation", 8)
	top_right.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(top_right)

	var disc_btn := Button.new()
	disc_btn.text = "Disconnect"
	disc_btn.size_flags_horizontal = Control.SIZE_SHRINK_END
	disc_btn.pressed.connect(func() -> void: disconnect_requested.emit())
	top_right.add_child(disc_btn)

	_controls_panel = PanelContainer.new()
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
		+ "LMB+RMB: Run Forward\n"
		+ "Wheel: Zoom | /: Walk\n"
		+ "Enter: Zone Chat"
	)
	_controls_panel.add_child(controls_lbl)

	# Bottom-left Zone Chat box
	var chat_panel := PanelContainer.new()
	chat_panel.add_theme_stylebox_override("panel", panel_style)
	chat_panel.set_anchors_preset(Control.PRESET_BOTTOM_LEFT)
	chat_panel.offset_left = 14.0
	chat_panel.offset_top = -244.0
	chat_panel.offset_right = 454.0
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
