class_name LoginScreen
extends Control

## Connect & Login overlay shown before entering the starter zone.

signal connect_requested(host: String, port: int, display_name: String)

var _host_edit: LineEdit
var _port_edit: LineEdit
var _name_edit: LineEdit
var _connect_btn: Button
var _status_label: Label

## Last-used login fields, persisted locally in user:// so the login screen can
## prefill them on the next launch. Never stores secrets (login is name-only).
const DEFAULT_CONFIG_PATH: String = "user://login_prefs.cfg"
const PREFS_SECTION: String = "login"

var _prefs_path: String = DEFAULT_CONFIG_PATH


static func default_login_prefs() -> Dictionary:
	return {
		"host": Protocol.DEFAULT_HOST,
		"port": Protocol.DEFAULT_PORT,
		"display_name": "",
	}


## Returns {"host": String, "port": int, "display_name": String}.
## Falls back to defaults when the file is missing, unreadable, or holds invalid values.
static func load_login_prefs(config_path: String = DEFAULT_CONFIG_PATH) -> Dictionary:
	var prefs: Dictionary = default_login_prefs()
	if not FileAccess.file_exists(config_path):
		return prefs
	var cfg := ConfigFile.new()
	if cfg.load(config_path) != OK:
		return prefs

	var host: Variant = cfg.get_value(PREFS_SECTION, "host", prefs["host"])
	if host is String and not (host as String).strip_edges().is_empty():
		prefs["host"] = (host as String).strip_edges()

	var port: Variant = cfg.get_value(PREFS_SECTION, "port", prefs["port"])
	if (port is int or port is float) and int(port) >= 1 and int(port) <= 65535:
		prefs["port"] = int(port)
	elif port is String and (port as String).is_valid_int():
		var p: int = (port as String).to_int()
		if p >= 1 and p <= 65535:
			prefs["port"] = p

	var dname: Variant = cfg.get_value(PREFS_SECTION, "display_name", prefs["display_name"])
	if dname is String:
		prefs["display_name"] = (dname as String).strip_edges()
	return prefs


## Saves the last-used login fields. Returns the ConfigFile save error code.
static func save_login_prefs(
	host: String, port: int, display_name: String, config_path: String = DEFAULT_CONFIG_PATH
) -> Error:
	var cfg := ConfigFile.new()
	cfg.set_value(PREFS_SECTION, "host", host.strip_edges())
	cfg.set_value(PREFS_SECTION, "port", port)
	cfg.set_value(PREFS_SECTION, "display_name", display_name.strip_edges())
	return cfg.save(config_path)


## Override the prefs file (used by tests to avoid touching the real user:// file).
func set_prefs_path(path: String) -> void:
	_prefs_path = path


func get_login_fields() -> Dictionary:
	return {
		"host": _host_edit.text if _host_edit != null else "",
		"port": _port_edit.text if _port_edit != null else "",
		"display_name": _name_edit.text if _name_edit != null else "",
	}


func _apply_saved_prefs() -> void:
	var prefs: Dictionary = load_login_prefs(_prefs_path)
	_host_edit.text = str(prefs["host"])
	_port_edit.text = str(int(prefs["port"]))
	_name_edit.text = str(prefs["display_name"])


func _ready() -> void:
	# Use anchors AND offsets: set_anchors_preset() keeps the initial 0x0 rect,
	# which under a CanvasLayer leaves the root collapsed (dark patch in fullscreen).
	set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	mouse_filter = Control.MOUSE_FILTER_STOP
	_build_ui()
	_apply_saved_prefs()


func set_status(text: String, is_error: bool = false) -> void:
	if _status_label == null:
		return
	_status_label.text = text
	_status_label.add_theme_color_override(
		"font_color",
		Color(1.0, 0.45, 0.45) if is_error else Color(0.75, 0.88, 1.0)
	)


func set_busy(busy: bool) -> void:
	if _connect_btn != null:
		_connect_btn.disabled = busy
		_connect_btn.text = "Connecting..." if busy else "Enter Aethervale"
	if _host_edit != null:
		_host_edit.editable = not busy
	if _port_edit != null:
		_port_edit.editable = not busy
	if _name_edit != null:
		_name_edit.editable = not busy


func focus_name_input() -> void:
	if _name_edit != null:
		_name_edit.grab_focus()


func _build_ui() -> void:
	var backdrop := ColorRect.new()
	backdrop.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	backdrop.color = Color(0.04, 0.06, 0.10, 0.45)
	add_child(backdrop)

	var center := CenterContainer.new()
	center.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	add_child(center)

	var panel := PanelContainer.new()
	panel.custom_minimum_size = Vector2(400.0, 0.0)
	var style := StyleBoxFlat.new()
	style.bg_color = Color(0.08, 0.10, 0.15, 0.92)
	style.border_color = Color(0.45, 0.56, 0.72, 0.85)
	style.set_border_width_all(2)
	style.set_corner_radius_all(8)
	style.set_content_margin_all(24)
	panel.add_theme_stylebox_override("panel", style)
	center.add_child(panel)

	var vbox := VBoxContainer.new()
	vbox.add_theme_constant_override("separation", 12)
	panel.add_child(vbox)

	var title := Label.new()
	title.text = "AETHERVALE"
	title.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	title.add_theme_font_size_override("font_size", 28)
	title.add_theme_color_override("font_color", Color(0.95, 0.88, 0.65))
	vbox.add_child(title)

	var subtitle := Label.new()
	subtitle.text = "Milestone 1 — Starter Zone"
	subtitle.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	subtitle.add_theme_font_size_override("font_size", 13)
	subtitle.add_theme_color_override("font_color", Color(0.70, 0.76, 0.84))
	vbox.add_child(subtitle)

	var host_row := HBoxContainer.new()
	host_row.add_theme_constant_override("separation", 8)
	vbox.add_child(host_row)

	var host_box := VBoxContainer.new()
	host_box.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	host_row.add_child(host_box)

	var host_lbl := Label.new()
	host_lbl.text = "Server Host"
	host_box.add_child(host_lbl)

	_host_edit = LineEdit.new()
	_host_edit.text = Protocol.DEFAULT_HOST
	_host_edit.placeholder_text = "127.0.0.1"
	host_box.add_child(_host_edit)

	var port_box := VBoxContainer.new()
	port_box.custom_minimum_size = Vector2(96.0, 0.0)
	host_row.add_child(port_box)

	var port_lbl := Label.new()
	port_lbl.text = "Port"
	port_box.add_child(port_lbl)

	_port_edit = LineEdit.new()
	_port_edit.text = str(Protocol.DEFAULT_PORT)
	_port_edit.placeholder_text = "7777"
	port_box.add_child(_port_edit)

	var name_lbl := Label.new()
	name_lbl.text = "Character Name (3–20 chars: A-Z, 0-9, _, -)"
	vbox.add_child(name_lbl)

	_name_edit = LineEdit.new()
	_name_edit.placeholder_text = "Adventurer"
	_name_edit.max_length = 20
	_name_edit.text_submitted.connect(_on_submit_text)
	vbox.add_child(_name_edit)

	_connect_btn = Button.new()
	_connect_btn.text = "Enter Aethervale"
	_connect_btn.custom_minimum_size = Vector2(0.0, 40.0)
	_connect_btn.pressed.connect(_attempt_connect)
	vbox.add_child(_connect_btn)

	_status_label = Label.new()
	_status_label.text = "Enter your server address and name to join."
	_status_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	_status_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_status_label.add_theme_font_size_override("font_size", 13)
	_status_label.add_theme_color_override("font_color", Color(0.75, 0.85, 0.95))
	vbox.add_child(_status_label)


func _on_submit_text(_text: String) -> void:
	_attempt_connect()


func _attempt_connect() -> void:
	var host: String = _host_edit.text.strip_edges()
	var port_str: String = _port_edit.text.strip_edges()
	var dname: String = _name_edit.text.strip_edges()

	if host.is_empty():
		set_status("Please enter a server host.", true)
		return
	if not port_str.is_valid_int():
		set_status("Port must be a valid number.", true)
		return
	var port: int = port_str.to_int()
	if port < 1 or port > 65535:
		set_status("Port must be between 1 and 65535.", true)
		return
	if not Protocol.is_valid_name(dname):
		set_status("Name must be 3–20 characters (letters, digits, _ or -).", true)
		return

	# Remember what the player entered, even if this connection attempt fails.
	save_login_prefs(host, port, dname, _prefs_path)

	set_busy(true)
	set_status("Connecting to %s:%d..." % [host, port], false)
	connect_requested.emit(host, port, dname)
