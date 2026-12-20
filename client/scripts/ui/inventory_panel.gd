class_name InventoryPanel
extends PanelContainer

## WoW-style Inventory & Equipment Panel (toggled with I / B or HUD Bag button).
## Displays 4 Equipment slots (Weapon, Head, Chest, Trinket), effective combat stats,
## Gold counter, and a 4x4 16-slot Bag grid with rarity borders, tooltips, and
## left-click (equip/use) / right-click (discard) actions.

signal equip_requested(bag_slot: int)
signal unequip_requested(equip_slot: String)
signal use_requested(bag_slot: int)
signal drop_requested(bag_slot: int)
signal close_requested()

var _gold_label: Label
var _stats_label: Label
var _hint_label: Label
var _equip_buttons: Dictionary = {} # equip_slot -> Button
var _bag_buttons: Array[Button] = []

var _gold: int = 0
var _bag_slots: Dictionary = {} # slot_index (int) -> {"item_id": String, "quantity": int}
var _equipment: Dictionary = {} # equip_slot -> String (or "")
var _stats: Dictionary = {}
var _player_class_id: String = Protocol.DEFAULT_CLASS_ID


func _ready() -> void:
	name = "InventoryPanel"
	custom_minimum_size = Vector2(690, 430)
	visible = false
	_apply_frame_style()
	_build_ui()
	_refresh_ui()


func set_player_class(class_id: String) -> void:
	_player_class_id = Protocol.normalize_class_id(class_id)
	_refresh_ui()


func update_inventory(inv: Dictionary) -> void:
	_gold = int(inv.get("gold", 0))
	_bag_slots.clear()
	var bag_arr: Variant = inv.get("bag", [])
	if bag_arr is Array:
		for entry in bag_arr:
			if entry is Dictionary:
				var slot_idx: int = int(entry.get("slot", -1))
				if slot_idx >= 0 and slot_idx < ItemCatalog.BAG_CAPACITY:
					_bag_slots[slot_idx] = {
						"item_id": str(entry.get("item_id", "")),
						"quantity": int(entry.get("quantity", 1)),
					}
	_equipment.clear()
	var eq_raw: Variant = inv.get("equipment", {})
	if eq_raw is Dictionary:
		for eslot in ItemCatalog.EQUIP_SLOTS:
			var val: Variant = eq_raw.get(eslot, null)
			_equipment[eslot] = str(val) if val != null else ""
	_stats = inv.get("stats", {}) if inv.get("stats", {}) is Dictionary else {}
	_refresh_ui()


func reset_inventory() -> void:
	_gold = 0
	_bag_slots.clear()
	_equipment.clear()
	_stats.clear()
	visible = false
	_refresh_ui()


func _apply_frame_style() -> void:
	var sb := StyleBoxFlat.new()
	sb.bg_color = Color(0.08, 0.09, 0.13, 0.95)
	sb.border_color = Color(0.76, 0.62, 0.30, 0.95)
	sb.set_border_width_all(2)
	sb.set_corner_radius_all(8)
	sb.set_content_margin_all(12)
	add_theme_stylebox_override("panel", sb)


func _build_ui() -> void:
	var root_vbox := VBoxContainer.new()
	root_vbox.add_theme_constant_override("separation", 10)
	add_child(root_vbox)

	# Header bar
	var header := HBoxContainer.new()
	root_vbox.add_child(header)

	var title := Label.new()
	title.text = "Inventory & Equipment"
	title.add_theme_font_size_override("font_size", 18)
	title.add_theme_color_override("font_color", Color(0.98, 0.88, 0.54))
	title.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	header.add_child(title)

	_gold_label = Label.new()
	_gold_label.text = "Gold: 0g"
	_gold_label.add_theme_font_size_override("font_size", 16)
	_gold_label.add_theme_color_override("font_color", Color(1.0, 0.86, 0.30))
	header.add_child(_gold_label)

	var spacer := Control.new()
	spacer.custom_minimum_size = Vector2(14, 1)
	header.add_child(spacer)

	var close_btn := Button.new()
	close_btn.text = "X"
	close_btn.custom_minimum_size = Vector2(30, 28)
	close_btn.pressed.connect(func() -> void: close_requested.emit())
	header.add_child(close_btn)

	# Main split: Left = Equipment + Stats, Right = 4x4 16-slot Bag
	var body := HBoxContainer.new()
	body.add_theme_constant_override("separation", 16)
	body.size_flags_vertical = Control.SIZE_EXPAND_FILL
	root_vbox.add_child(body)

	# Left Column: Equipment & Stats
	var left_col := VBoxContainer.new()
	left_col.custom_minimum_size = Vector2(235, 0)
	left_col.add_theme_constant_override("separation", 8)
	body.add_child(left_col)

	var eq_hdr := Label.new()
	eq_hdr.text = "Equipped Gear (Click to Unequip)"
	eq_hdr.add_theme_font_size_override("font_size", 13)
	eq_hdr.add_theme_color_override("font_color", Color(0.80, 0.84, 0.92))
	left_col.add_child(eq_hdr)

	for eslot in ItemCatalog.EQUIP_SLOTS:
		var btn := Button.new()
		btn.custom_minimum_size = Vector2(230, 48)
		btn.alignment = HORIZONTAL_ALIGNMENT_LEFT
		btn.pressed.connect(_on_equip_slot_pressed.bind(eslot))
		left_col.add_child(btn)
		_equip_buttons[eslot] = btn

	var stats_panel := PanelContainer.new()
	var ssb := StyleBoxFlat.new()
	ssb.bg_color = Color(0.11, 0.13, 0.18, 0.90)
	ssb.border_color = Color(0.35, 0.40, 0.52, 0.85)
	ssb.set_border_width_all(1)
	ssb.set_corner_radius_all(6)
	ssb.set_content_margin_all(8)
	stats_panel.add_theme_stylebox_override("panel", ssb)
	left_col.add_child(stats_panel)

	_stats_label = Label.new()
	_stats_label.add_theme_font_size_override("font_size", 13)
	_stats_label.add_theme_color_override("font_color", Color(0.84, 0.94, 0.88))
	stats_panel.add_child(_stats_label)

	# Right Column: 16-Slot Bag Grid (4x4)
	var right_col := VBoxContainer.new()
	right_col.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	right_col.add_theme_constant_override("separation", 8)
	body.add_child(right_col)

	var bag_hdr := Label.new()
	bag_hdr.text = "Backpack (16 Slots)"
	bag_hdr.add_theme_font_size_override("font_size", 13)
	bag_hdr.add_theme_color_override("font_color", Color(0.80, 0.84, 0.92))
	right_col.add_child(bag_hdr)

	var grid := GridContainer.new()
	grid.columns = 4
	grid.add_theme_constant_override("h_separation", 8)
	grid.add_theme_constant_override("v_separation", 8)
	right_col.add_child(grid)

	_bag_buttons.clear()
	for slot_idx in range(ItemCatalog.BAG_CAPACITY):
		var b := Button.new()
		b.custom_minimum_size = Vector2(98, 70)
		b.clip_text = true
		b.gui_input.connect(_on_bag_slot_gui_input.bind(slot_idx))
		grid.add_child(b)
		_bag_buttons.append(b)

	_hint_label = Label.new()
	_hint_label.text = "Left-click: Equip Gear / Use Potion  |  Right-click: Discard  |  E or F: Loot nearby bag"
	_hint_label.add_theme_font_size_override("font_size", 12)
	_hint_label.add_theme_color_override("font_color", Color(0.68, 0.72, 0.82))
	root_vbox.add_child(_hint_label)


func _refresh_ui() -> void:
	if _gold_label == null:
		return
	_gold_label.text = "Gold: %dg" % _gold

	var max_hp: int = int(_stats.get("max_hp", Protocol.PLAYER_BASE_MAX_HP))
	var bhp: int = int(_stats.get("bonus_hp", 0))
	var bpow: int = int(_stats.get("bonus_power", 0))
	var barm: int = int(_stats.get("bonus_armor", 0))
	_stats_label.text = "Effective Stats\nMax HP: %d (+%d gear)\nPower: +%d   |   Armor: +%d" % [
		max_hp, bhp, bpow, barm
	]

	for eslot in ItemCatalog.EQUIP_SLOTS:
		var btn: Button = _equip_buttons.get(eslot, null) as Button
		if btn == null:
			continue
		var slot_title: String = str(ItemCatalog.SLOT_LABELS.get(eslot, eslot.capitalize()))
		var item_id: String = str(_equipment.get(eslot, ""))
		if item_id.is_empty():
			btn.text = "%s: [Empty]" % slot_title
			btn.tooltip_text = "%s slot (Empty)" % slot_title
			_style_slot_button(btn, Color(0.28, 0.30, 0.38), Color(0.12, 0.13, 0.18), Color(0.56, 0.60, 0.68))
		else:
			btn.text = "%s: %s" % [slot_title, ItemCatalog.get_item_name(item_id)]
			btn.tooltip_text = ItemCatalog.format_tooltip(item_id, 1, _player_class_id) + "\n\nClick to unequip"
			_style_slot_button(btn, ItemCatalog.get_border_color(item_id), Color(0.14, 0.17, 0.24), ItemCatalog.get_rarity_color(item_id))

	for slot_idx in range(_bag_buttons.size()):
		var btn: Button = _bag_buttons[slot_idx]
		if _bag_slots.has(slot_idx):
			var entry: Dictionary = _bag_slots[slot_idx]
			var item_id: String = str(entry.get("item_id", ""))
			var qty: int = int(entry.get("quantity", 1))
			var short_lbl: String = ItemCatalog.get_short_label(item_id)
			var info: Dictionary = ItemCatalog.get_item(item_id)
			var kind_tag: String = str(info.get("slot", info.get("kind", ""))).to_upper()
			if qty > 1:
				btn.text = "%s\n[%s] x%d" % [short_lbl, kind_tag.left(4), qty]
			else:
				btn.text = "%s\n[%s]" % [short_lbl, kind_tag.left(6)]
			var action_hint: String = ""
			var kind_str: String = str(info.get("kind", ""))
			if kind_str == "equipment":
				action_hint = "\n\nLeft-click: Equip  |  Right-click: Discard"
			elif kind_str == "consumable":
				action_hint = "\n\nLeft-click: Use  |  Right-click: Discard"
			else:
				action_hint = "\n\nRight-click: Discard"
			btn.tooltip_text = ItemCatalog.format_tooltip(item_id, qty, _player_class_id) + action_hint
			_style_slot_button(btn, ItemCatalog.get_border_color(item_id), Color(0.14, 0.16, 0.22), ItemCatalog.get_rarity_color(item_id))
		else:
			btn.text = "%d" % (slot_idx + 1)
			btn.tooltip_text = "Empty Bag Slot %d" % (slot_idx + 1)
			_style_slot_button(btn, Color(0.24, 0.26, 0.34), Color(0.10, 0.11, 0.15), Color(0.42, 0.45, 0.54))


func _style_slot_button(btn: Button, border_col: Color, bg_col: Color, text_col: Color) -> void:
	var sb := StyleBoxFlat.new()
	sb.bg_color = bg_col
	sb.border_color = border_col
	sb.set_border_width_all(2)
	sb.set_corner_radius_all(5)
	sb.set_content_margin_all(5)
	btn.add_theme_stylebox_override("normal", sb)
	var hsb := sb.duplicate() as StyleBoxFlat
	hsb.bg_color = bg_col.lightened(0.10)
	btn.add_theme_stylebox_override("hover", hsb)
	btn.add_theme_stylebox_override("pressed", hsb)
	btn.add_theme_color_override("font_color", text_col)
	btn.add_theme_color_override("font_hover_color", text_col.lightened(0.12))


func _on_equip_slot_pressed(equip_slot: String) -> void:
	if not str(_equipment.get(equip_slot, "")).is_empty():
		unequip_requested.emit(equip_slot)


func _on_bag_slot_gui_input(event: InputEvent, slot_idx: int) -> void:
	if not _bag_slots.has(slot_idx):
		return
	if event is InputEventMouseButton:
		var mb: InputEventMouseButton = event as InputEventMouseButton
		if not mb.pressed:
			return
		if mb.button_index == MOUSE_BUTTON_RIGHT:
			drop_requested.emit(slot_idx)
			accept_event()
		elif mb.button_index == MOUSE_BUTTON_LEFT:
			var item_id: String = str(_bag_slots[slot_idx].get("item_id", ""))
			var info: Dictionary = ItemCatalog.get_item(item_id)
			var kind_str: String = str(info.get("kind", ""))
			if kind_str == "equipment":
				equip_requested.emit(slot_idx)
			elif kind_str == "consumable":
				use_requested.emit(slot_idx)
			accept_event()
