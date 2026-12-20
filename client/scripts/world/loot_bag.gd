class_name LootBag
extends Node3D

## Glowing 3D world loot pickup spawned at LootSpawn.position and removed on LootDespawn.
## Supports both 3D left-click (via LootClickBody metadata) and E/F proximity looting.

var loot_id: int = 0
var owner_entity_id: int = 0
var gold: int = 0
var items: Array = []

var _pouch_root: Node3D
var _beacon: MeshInstance3D
var _label: Label3D
var _base_y: float = 0.0
var _time: float = 0.0


func setup(p_loot_id: int, p_owner_id: int, p_pos: Vector3, p_gold: int, p_items: Array) -> void:
	loot_id = p_loot_id
	owner_entity_id = p_owner_id
	gold = p_gold
	items = p_items.duplicate(true)
	position = p_pos
	_base_y = p_pos.y
	if _label != null:
		_refresh_label()


func _ready() -> void:
	name = "LootBag_%d" % loot_id
	_base_y = position.y

	_pouch_root = Node3D.new()
	_pouch_root.name = "PouchVisual"
	add_child(_pouch_root)

	# Rich leather + gold-banded loot coffer/pouch
	var leather_mat := StandardMaterial3D.new()
	leather_mat.albedo_color = Color(0.56, 0.34, 0.16)
	leather_mat.roughness = 0.72
	leather_mat.metallic = 0.08

	var gold_mat := StandardMaterial3D.new()
	gold_mat.albedo_color = Color(1.0, 0.82, 0.28)
	gold_mat.metallic = 0.78
	gold_mat.roughness = 0.28
	gold_mat.emission_enabled = true
	gold_mat.emission = Color(1.0, 0.76, 0.22)
	gold_mat.emission_energy_multiplier = 0.9

	var base_box := MeshInstance3D.new()
	var bm := BoxMesh.new()
	bm.size = Vector3(0.56, 0.36, 0.42)
	base_box.mesh = bm
	base_box.material_override = leather_mat
	base_box.position = Vector3(0.0, 0.24, 0.0)
	base_box.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_ON
	_pouch_root.add_child(base_box)

	var clasp := MeshInstance3D.new()
	var cm := BoxMesh.new()
	cm.size = Vector3(0.60, 0.10, 0.46)
	clasp.mesh = cm
	clasp.material_override = gold_mat
	clasp.position = Vector3(0.0, 0.34, 0.0)
	_pouch_root.add_child(clasp)

	# Subtle translucent golden loot sparkle pillar so drops pop in twilight mist
	_beacon = MeshInstance3D.new()
	var cyl := CylinderMesh.new()
	cyl.top_radius = 0.04
	cyl.bottom_radius = 0.28
	cyl.height = 2.4
	_beacon.mesh = cyl
	var bmat := StandardMaterial3D.new()
	bmat.albedo_color = Color(1.0, 0.86, 0.35, 0.24)
	bmat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	bmat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	bmat.cull_mode = BaseMaterial3D.CULL_DISABLED
	_beacon.material_override = bmat
	_beacon.position = Vector3(0.0, 1.25, 0.0)
	_beacon.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	add_child(_beacon)

	var glow := OmniLight3D.new()
	glow.position = Vector3(0.0, 0.65, 0.0)
	glow.light_color = Color(1.0, 0.80, 0.32)
	glow.light_energy = 1.6
	glow.omni_range = 5.5
	add_child(glow)

	# Clickable collider for mouse raycast looting
	var body := StaticBody3D.new()
	body.name = "LootClickBody"
	body.set_meta("loot_id", loot_id)
	var col := CollisionShape3D.new()
	var shape := SphereShape3D.new()
	shape.radius = 0.85
	col.shape = shape
	col.position = Vector3(0.0, 0.45, 0.0)
	body.add_child(col)
	add_child(body)

	# Billboarded nameplate showing gold + item count
	_label = Label3D.new()
	_label.name = "LootLabel"
	_label.position = Vector3(0.0, 1.25, 0.0)
	_label.billboard = BaseMaterial3D.BILLBOARD_ENABLED
	_label.font_size = 28
	_label.outline_size = 7
	_label.pixel_size = 0.0044
	_label.modulate = Color(1.0, 0.90, 0.42)
	add_child(_label)
	_refresh_label()


func _refresh_label() -> void:
	var parts: PackedStringArray = PackedStringArray()
	if gold > 0:
		parts.append("%dg" % gold)
	if items.size() == 1:
		var it: Dictionary = items[0]
		parts.append(ItemCatalog.get_item_name(str(it.get("item_id", ""))))
	elif items.size() > 1:
		parts.append("%d items" % items.size())
	var summary: String = ", ".join(parts) if not parts.is_empty() else "Loot"
	_label.text = "[E] %s" % summary


func _process(delta: float) -> void:
	_time += delta
	if _pouch_root != null:
		_pouch_root.rotation.y = _time * 0.9
		_pouch_root.position.y = sin(_time * 2.6) * 0.06
