class_name LoginScreen
extends Control

## Account login & registration overlay with saved host/port/email preferences.
## Passwords are NEVER persisted to disk.

signal auth_requested(host: String, port: int, email: String, password: String, is_register: bool)

const PREFS_PATH: String = "user://login_prefs.cfg"

var _prefs_path: String = PREFS_PATH

var _is_register_mode: bool = false

var _login_tab_btn: Button
var _register_tab_btn: Button
var _host_edit: LineEdit
var _port_edit: LineEdit
var _email_edit: LineEdit
var _password_edit: LineEdit
var _confirm_row: VBoxContainer
var _confirm_edit: LineEdit
var _submit_btn: Button
var _status_label: Label


func _ready() -> void:
	set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	mouse_filter = Control.MOUSE_FILTER_STOP
	_build_ui()
	_apply_saved_prefs()
	_set_mode(false)


func set_busy(busy: bool, message: String = "") -> void:
	if _submit_btn != null:
		_submit_btn.disabled = busy
		if busy:
			_submit_btn.text = "Creating Account..." if _is_register_mode else "Signing In..."
		else:
			_submit_btn.text = "Create Account" if _is_register_mode else "Log In"
	if _login_tab_btn != null:
		_login_tab_btn.disabled = busy
	if _register_tab_btn != null:
		_register_tab_btn.disabled = busy
	if _host_edit != null:
		_host_edit.editable = not busy
	if _port_edit != null:
		_port_edit.editable = not busy
	if _email_edit != null:
		_email_edit.editable = not busy
	if _password_edit != null:
		_password_edit.editable = not busy
	if _confirm_edit != null:
		_confirm_edit.editable = not busy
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


func clear_passwords() -> void:
	if _password_edit != null:
		_password_edit.text = ""
	if _confirm_edit != null:
		_confirm_edit.text = ""


func focus_email_or_password() -> void:
	if _email_edit != null and _email_edit.text.strip_edges().is_empty():
		_email_edit.grab_focus()
	elif _password_edit != null:
		_password_edit.grab_focus()


func set_prefs_path(path: String) -> void:
	_prefs_path = path


func get_login_fields() -> Dictionary:
	return {
		"host": _host_edit.text if _host_edit != null else "",
		"port": _port_edit.text if _port_edit != null else "",
		"email": _email_edit.text if _email_edit != null else "",
		"password": _password_edit.text if _password_edit != null else "",
	}


static func save_login_prefs(path: String, host: String, port: int, email: String) -> Error:
	var cfg := ConfigFile.new()
	cfg.set_value("connection", "host", host.strip_edges())
	cfg.set_value("connection", "port", port)
	cfg.set_value("account", "email", email.strip_edges())
	return cfg.save(path)


static func load_login_prefs(path: String) -> Dictionary:
	var out: Dictionary = {
		"host": Protocol.DEFAULT_HOST,
		"port": Protocol.DEFAULT_PORT,
		"email": "",
	}
	var cfg := ConfigFile.new()
	if cfg.load(path) == OK:
		var saved_host: String = str(cfg.get_value("connection", "host", Protocol.DEFAULT_HOST)).strip_edges()
		if not saved_host.is_empty():
			out["host"] = saved_host
		var saved_port: int = int(cfg.get_value("connection", "port", Protocol.DEFAULT_PORT))
		if saved_port >= 1 and saved_port <= 65535:
			out["port"] = saved_port
		out["email"] = str(cfg.get_value("account", "email", "")).strip_edges()
	return out


func _build_ui() -> void:
	var backdrop := ColorRect.new()
	backdrop.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	backdrop.color = Color(0.05, 0.08, 0.14, 0.50)
	add_child(backdrop)

	var center := CenterContainer.new()
	center.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	add_child(center)

	var panel := PanelContainer.new()
	panel.custom_minimum_size = Vector2(440, 0)
	var style := StyleBoxFlat.new()
	style.bg_color = Color(0.10, 0.13, 0.19, 0.94)
	style.border_color = Color(0.42, 0.58, 0.80, 0.88)
	style.set_border_width_all(2)
	style.set_corner_radius_all(10)
	style.content_margin_left = 26
	style.content_margin_right = 26
	style.content_margin_top = 24
	style.content_margin_bottom = 24
	panel.add_theme_stylebox_override("panel", style)
	center.add_child(panel)

	var vbox := VBoxContainer.new()
	vbox.add_theme_constant_override("separation", 10)
	panel.add_child(vbox)

	var title := Label.new()
	title.text = "AETHERVALE"
	title.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	title.add_theme_font_size_override("font_size", 30)
	title.add_theme_color_override("font_color", Color(0.95, 0.88, 0.65))
	vbox.add_child(title)

	var subtitle := Label.new()
	subtitle.text = "Milestone 4 — Accounts & Character Select"
	subtitle.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	subtitle.add_theme_font_size_override("font_size", 13)
	subtitle.add_theme_color_override("font_color", Color(0.72, 0.80, 0.92))
	vbox.add_child(subtitle)

	# Mode toggle tabs (Log In | Create Account)
	var tab_row := HBoxContainer.new()
	tab_row.add_theme_constant_override("separation", 8)
	vbox.add_child(tab_row)

	_login_tab_btn = Button.new()
	_login_tab_btn.text = "Log In"
	_login_tab_btn.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_login_tab_btn.custom_minimum_size = Vector2(0, 34)
	_login_tab_btn.pressed.connect(func() -> void: _set_mode(false))
	tab_row.add_child(_login_tab_btn)

	_register_tab_btn = Button.new()
	_register_tab_btn.text = "Create Account"
	_register_tab_btn.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_register_tab_btn.custom_minimum_size = Vector2(0, 34)
	_register_tab_btn.pressed.connect(func() -> void: _set_mode(true))
	tab_row.add_child(_register_tab_btn)

	# Server Host + Port row
	var srv_lbl := Label.new()
	srv_lbl.text = "Server (Host & Port)"
	srv_lbl.add_theme_color_override("font_color", Color(0.80, 0.86, 0.94))
	vbox.add_child(srv_lbl)

	var srv_row := HBoxContainer.new()
	srv_row.add_theme_constant_override("separation", 8)
	vbox.add_child(srv_row)

	_host_edit = LineEdit.new()
	_host_edit.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_host_edit.placeholder_text = Protocol.DEFAULT_HOST
	_host_edit.text = Protocol.DEFAULT_HOST
	srv_row.add_child(_host_edit)

	_port_edit = LineEdit.new()
	_port_edit.custom_minimum_size = Vector2(96, 0)
	_port_edit.placeholder_text = str(Protocol.DEFAULT_PORT)
	_port_edit.text = str(Protocol.DEFAULT_PORT)
	srv_row.add_child(_port_edit)

	# Email
	var email_lbl := Label.new()
	email_lbl.text = "Email"
	email_lbl.add_theme_color_override("font_color", Color(0.80, 0.86, 0.94))
	vbox.add_child(email_lbl)

	_email_edit = LineEdit.new()
	_email_edit.placeholder_text = "hero@example.com"
	_email_edit.max_length = Protocol.EMAIL_MAX_LEN
	_email_edit.text_submitted.connect(func(_t: String) -> void: _password_edit.grab_focus())
	vbox.add_child(_email_edit)

	# Password
	var pw_lbl := Label.new()
	pw_lbl.text = "Password (8+ characters)"
	pw_lbl.add_theme_color_override("font_color", Color(0.80, 0.86, 0.94))
	vbox.add_child(pw_lbl)

	_password_edit = LineEdit.new()
	_password_edit.placeholder_text = "Enter password"
	_password_edit.secret = true
	_password_edit.max_length = Protocol.PASSWORD_MAX_LEN
	_password_edit.text_submitted.connect(_on_password_submitted)
	vbox.add_child(_password_edit)

	# Confirm Password (Create Account mode only)
	_confirm_row = VBoxContainer.new()
	_confirm_row.add_theme_constant_override("separation", 6)
	vbox.add_child(_confirm_row)

	var confirm_lbl := Label.new()
	confirm_lbl.text = "Confirm Password"
	confirm_lbl.add_theme_color_override("font_color", Color(0.80, 0.86, 0.94))
	_confirm_row.add_child(confirm_lbl)

	_confirm_edit = LineEdit.new()
	_confirm_edit.placeholder_text = "Re-enter password"
	_confirm_edit.secret = true
	_confirm_edit.max_length = Protocol.PASSWORD_MAX_LEN
	_confirm_edit.text_submitted.connect(func(_t: String) -> void: _on_submit_pressed())
	_confirm_row.add_child(_confirm_edit)

	_submit_btn = Button.new()
	_submit_btn.text = "Log In"
	_submit_btn.custom_minimum_size = Vector2(0, 42)
	_submit_btn.pressed.connect(_on_submit_pressed)
	vbox.add_child(_submit_btn)

	_status_label = Label.new()
	_status_label.text = "Sign in or create an account to enter Aethervale."
	_status_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_status_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	_status_label.add_theme_color_override("font_color", Color(0.76, 0.84, 0.94))
	vbox.add_child(_status_label)


func _set_mode(is_register: bool) -> void:
	_is_register_mode = is_register
	if _confirm_row != null:
		_confirm_row.visible = _is_register_mode
	if _submit_btn != null:
		_submit_btn.text = "Create Account" if _is_register_mode else "Log In"
	_style_tab(_login_tab_btn, not _is_register_mode)
	_style_tab(_register_tab_btn, _is_register_mode)
	set_status(
		"Create a new Aethervale account (password 8–128 chars)."
		if _is_register_mode
		else "Sign in with your Aethervale account.",
		false
	)


func _style_tab(btn: Button, active: bool) -> void:
	if btn == null:
		return
	var sb := StyleBoxFlat.new()
	sb.bg_color = Color(0.24, 0.42, 0.68, 0.95) if active else Color(0.14, 0.18, 0.26, 0.85)
	sb.border_color = Color(0.68, 0.84, 1.0, 0.95) if active else Color(0.28, 0.36, 0.48, 0.65)
	sb.set_border_width_all(2 if active else 1)
	sb.set_corner_radius_all(6)
	btn.add_theme_stylebox_override("normal", sb)
	btn.add_theme_stylebox_override("hover", sb)
	btn.add_theme_stylebox_override("pressed", sb)


func _on_password_submitted(_text: String) -> void:
	if _is_register_mode:
		_confirm_edit.grab_focus()
	else:
		_on_submit_pressed()


func _on_submit_pressed() -> void:
	var host: String = _host_edit.text.strip_edges()
	var port_text: String = _port_edit.text.strip_edges()
	var email: String = _email_edit.text.strip_edges()
	var password: String = _password_edit.text

	if host.is_empty():
		set_status("Server host cannot be empty.", true)
		return
	if not port_text.is_valid_int():
		set_status("Port must be a valid integer (1–65535).", true)
		return
	var port: int = int(port_text)
	if port < 1 or port > 65535:
		set_status("Port must be between 1 and 65535.", true)
		return
	if not Protocol.is_valid_email(email):
		set_status("Enter a valid email address (e.g. hero@example.com).", true)
		return
	if not Protocol.is_valid_password(password):
		set_status("Password must be 8–128 characters long.", true)
		return
	if _is_register_mode and password != _confirm_edit.text:
		set_status("Passwords do not match.", true)
		return

	save_login_prefs(_prefs_path, host, port, email)
	set_busy(true, "Connecting to %s:%d..." % [host, port])
	auth_requested.emit(host, port, email, password, _is_register_mode)


func _apply_saved_prefs() -> void:
	var prefs: Dictionary = load_login_prefs(_prefs_path)
	_host_edit.text = str(prefs["host"])
	_port_edit.text = str(prefs["port"])
	_email_edit.text = str(prefs["email"])
