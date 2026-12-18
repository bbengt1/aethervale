class_name PlayerAvatar
extends Node3D

## Stylized low-poly placeholder character & NPC mesh with clear -Z facing,
## billboarded nameplate + overhead HP bar, target selection ring, dead state,
## and speed/combat feedback animations.

var entity_id: int = 0
var display_name: String = "Adventurer"
var is_local: bool = false
var kind: String = "player"
var archetype: String = "player"
var level: int = 1
var hp: int = 100
var max_hp: int = 100
var is_dead: bool = false
var is_targeted: bool = false
var current_speed: float = 0.0

var _visual_root: Node3D
var _nameplate: Label3D
var _hp_label: Label3D
var _target_ring: MeshInstance3D
var _bob_phase: float = 0.0
var _flash_timer: float = 0.0
var _lunge_timer: float = 0.0
var _visual_meshes: Array[MeshInstance3D] = []
var _base_colors: Array[Color] = []
var _flash_color: Color = Color(1.0, 0.35, 0.35)


func setup(
	p_entity_id: int,
	p_name: String,
	p_is_local: bool,
	p_kind: String = "player",
	p_archetype: String = "player",
	p_level: int = 1,
	p_hp: int = 100,
	p_max_hp: int = 100,
	p_state: String = "alive"
) -> void:
	entity_id = p_entity_id
	display_name = p_name
	is_local = p_is_local
	kind = p_kind
	archetype = p_archetype if not p_archetype.is_empty() else p_kind
	level = maxi(1, p_level)
	max_hp = maxi(1, p_max_hp)
	hp = clampi(p_hp, 0, max_hp)
	is_dead = (p_state == "dead")
	_refresh_labels()
	_refresh_dead_pose()


func update_stats(p_hp: int, p_max_hp: int, p_state: String, p_level: int = -1) -> void:
	if p_level > 0:
		level = p_level
	max_hp = maxi(1, p_max_hp)
	hp = clampi(p_hp, 0, max_hp)
	var now_dead: bool = (p_state == "dead")
	if now_dead != is_dead:
		is_dead = now_dead
		_refresh_dead_pose()
	_refresh_labels()


func set_targeted(targeted: bool) -> void:
	is_targeted = targeted
	if _target_ring != null:
		_target_ring.visible = is_targeted
	_refresh_labels()


func play_hit_flash(is_heal: bool = false) -> void:
	_flash_color = Color(0.35, 1.0, 0.45) if is_heal else Color(1.0, 0.35, 0.30)
	_flash_timer = 0.18


func play_attack_lunge() -> void:
	if is_dead:
		return
	_lunge_timer = 0.18


func get_nameplate_height() -> float:
	match archetype:
		"timber_wolf":
			return 1.55
		"wild_boar":
			return 1.45
		"training_dummy":
			return 2.25
		_:
			return 2.20


func _ready() -> void:
	_build_visual()
	_refresh_labels()
	_refresh_dead_pose()


func _process(delta: float) -> void:
	if _visual_root == null:
		return

	if _flash_timer > 0.0:
		_flash_timer = maxf(0.0, _flash_timer - delta)
		var weight: float = clampf(_flash_timer / 0.18, 0.0, 1.0)
		for i in range(_visual_meshes.size()):
			var mi: MeshInstance3D = _visual_meshes[i]
			if mi.material_override is StandardMaterial3D:
				var mat: StandardMaterial3D = mi.material_override as StandardMaterial3D
				mat.albedo_color = _base_colors[i].lerp(_flash_color, weight * 0.65)
				mat.emission_enabled = weight > 0.01
				mat.emission = _flash_color
				mat.emission_energy_multiplier = weight * 0.45

	if is_dead:
		_visual_root.position.y = lerpf(_visual_root.position.y, 0.25, minf(1.0, delta * 8.0))
		_visual_root.rotation.z = lerpf(_visual_root.rotation.z, PI * 0.48, minf(1.0, delta * 8.0))
		_visual_root.position.z = lerpf(_visual_root.position.z, 0.0, minf(1.0, delta * 10.0))
		return

	var lunge_z: float = 0.0
	if _lunge_timer > 0.0:
		_lunge_timer = maxf(0.0, _lunge_timer - delta)
		lunge_z = -sin((_lunge_timer / 0.18) * PI) * 0.35
	_visual_root.position.z = lunge_z

	if current_speed > 0.15:
		var freq: float = clampf(current_speed * 1.45, 4.0, 12.0)
		_bob_phase += delta * freq
		_visual_root.position.y = absf(sin(_bob_phase)) * 0.08
		_visual_root.rotation.z = sin(_bob_phase) * 0.035
	else:
		_bob_phase = 0.0
		_visual_root.position.y = lerpf(_visual_root.position.y, 0.0, minf(1.0, delta * 12.0))
		_visual_root.rotation.z = lerpf(_visual_root.rotation.z, 0.0, minf(1.0, delta * 12.0))


func _build_visual() -> void:
	_visual_root = Node3D.new()
	_visual_root.name = "VisualRoot"
	add_child(_visual_root)

	_visual_meshes.clear()
	_base_colors.clear()

	match archetype:
		"training_dummy":
			_build_training_dummy()
		"timber_wolf":
			_build_timber_wolf()
		"wild_boar":
			_build_wild_boar()
		_:
			_build_humanoid_player()

	# Ground target selection ring
	_target_ring = MeshInstance3D.new()
	_target_ring.name = "TargetRing"
	var ring_mesh := TorusMesh.new()
	ring_mesh.inner_radius = 0.72
	ring_mesh.outer_radius = 0.88
	ring_mesh.rings = 24
	ring_mesh.ring_segments = 8
	_target_ring.mesh = ring_mesh
	_target_ring.position = Vector3(0.0, 0.06, 0.0)
	_target_ring.scale = Vector3(1.0, 0.25, 1.0)
	var ring_mat := StandardMaterial3D.new()
	var ring_col: Color = _pick_ring_color()
	ring_mat.albedo_color = ring_col
	ring_mat.emission_enabled = true
	ring_mat.emission = ring_col
	ring_mat.emission_energy_multiplier = 1.25
	ring_mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	_target_ring.material_override = ring_mat
	_target_ring.visible = is_targeted
	add_child(_target_ring)

	# Nameplate
	var h: float = get_nameplate_height()
	_nameplate = Label3D.new()
	_nameplate.name = "Nameplate"
	_nameplate.position = Vector3(0.0, h, 0.0)
	_nameplate.billboard = BaseMaterial3D.BILLBOARD_ENABLED
	_nameplate.no_depth_test = false
	_nameplate.font_size = 30
	_nameplate.outline_size = 8
	add_child(_nameplate)

	# Overhead compact HP readout for NPCs / damaged units
	_hp_label = Label3D.new()
	_hp_label.name = "HPLabel"
	_hp_label.position = Vector3(0.0, h - 0.24, 0.0)
	_hp_label.billboard = BaseMaterial3D.BILLBOARD_ENABLED
	_hp_label.no_depth_test = false
	_hp_label.font_size = 22
	_hp_label.outline_size = 6
	add_child(_hp_label)


func _add_part(mesh: Mesh, color: Color, pos: Vector3, rot: Vector3 = Vector3.ZERO, roughness: float = 0.78) -> MeshInstance3D:
	var mi := MeshInstance3D.new()
	mi.mesh = mesh
	var mat := StandardMaterial3D.new()
	mat.albedo_color = color
	mat.roughness = roughness
	mi.material_override = mat
	mi.position = pos
	mi.rotation = rot
	_visual_root.add_child(mi)
	_visual_meshes.append(mi)
	_base_colors.append(color)
	return mi


func _build_humanoid_player() -> void:
	var tunic_color: Color = _pick_tunic_color()
	var accent_color: Color = tunic_color.darkened(0.35)
	var skin_color := Color(0.92, 0.77, 0.64)
	var visor_color := Color(0.12, 0.15, 0.22)
	var steel_color := Color(0.76, 0.80, 0.86)

	var body_mesh := CapsuleMesh.new()
	body_mesh.radius = 0.34
	body_mesh.height = 1.25
	_add_part(body_mesh, tunic_color, Vector3(0.0, 0.72, 0.0), Vector3.ZERO, 0.7)

	for side in [-1.0, 1.0]:
		var p_mesh := SphereMesh.new()
		p_mesh.radius = 0.18
		p_mesh.height = 0.28
		_add_part(p_mesh, accent_color, Vector3(side * 0.38, 1.15, 0.0), Vector3.ZERO, 0.8)

	var head_mesh := SphereMesh.new()
	head_mesh.radius = 0.25
	head_mesh.height = 0.5
	_add_part(head_mesh, skin_color, Vector3(0.0, 1.58, 0.0), Vector3.ZERO, 0.6)

	var visor_mesh := BoxMesh.new()
	visor_mesh.size = Vector3(0.28, 0.08, 0.1)
	_add_part(visor_mesh, visor_color, Vector3(0.0, 1.60, -0.21), Vector3.ZERO, 0.3)

	var cloak_mesh := BoxMesh.new()
	cloak_mesh.size = Vector3(0.46, 0.85, 0.08)
	_add_part(cloak_mesh, accent_color, Vector3(0.0, 0.80, 0.32), Vector3(0.12, 0.0, 0.0), 0.85)

	# Stylized short blade at right hip/hand facing forward (-Z)
	var blade_mesh := BoxMesh.new()
	blade_mesh.size = Vector3(0.06, 0.08, 0.85)
	_add_part(blade_mesh, steel_color, Vector3(0.42, 0.90, -0.35), Vector3(-0.18, 0.0, 0.0), 0.35)


func _build_training_dummy() -> void:
	var wood := Color(0.45, 0.30, 0.16)
	var straw := Color(0.80, 0.68, 0.36)
	var ring_red := Color(0.82, 0.18, 0.18)
	var white := Color(0.95, 0.94, 0.90)

	# Center post + base
	var base := CylinderMesh.new()
	base.top_radius = 0.45
	base.bottom_radius = 0.55
	base.height = 0.16
	_add_part(base, wood, Vector3(0.0, 0.08, 0.0))

	var post := CylinderMesh.new()
	post.top_radius = 0.10
	post.bottom_radius = 0.12
	post.height = 1.85
	_add_part(post, wood, Vector3(0.0, 0.95, 0.0))

	# Crossbeam arms
	var arms := BoxMesh.new()
	arms.size = Vector3(1.35, 0.14, 0.14)
	_add_part(arms, wood, Vector3(0.0, 1.32, 0.0))

	# Straw torso & head sack
	var torso := CylinderMesh.new()
	torso.top_radius = 0.34
	torso.bottom_radius = 0.30
	torso.height = 0.78
	_add_part(torso, straw, Vector3(0.0, 1.15, 0.0))

	var head := SphereMesh.new()
	head.radius = 0.24
	head.height = 0.48
	_add_part(head, straw, Vector3(0.0, 1.78, 0.0))

	# Bullseye target on front (-Z)
	var outer := CylinderMesh.new()
	outer.top_radius = 0.22
	outer.bottom_radius = 0.22
	outer.height = 0.04
	_add_part(outer, white, Vector3(0.0, 1.18, -0.34), Vector3(PI * 0.5, 0.0, 0.0))

	var bull := CylinderMesh.new()
	bull.top_radius = 0.11
	bull.bottom_radius = 0.11
	bull.height = 0.05
	_add_part(bull, ring_red, Vector3(0.0, 1.18, -0.35), Vector3(PI * 0.5, 0.0, 0.0))


func _build_timber_wolf() -> void:
	var fur := Color(0.46, 0.48, 0.52)
	var dark_fur := Color(0.28, 0.30, 0.34)
	var eye_col := Color(0.95, 0.78, 0.20)

	# Torso (elongated along Z)
	var torso := BoxMesh.new()
	torso.size = Vector3(0.48, 0.46, 1.15)
	_add_part(torso, fur, Vector3(0.0, 0.62, 0.0))

	# Head & snout facing -Z
	var head := BoxMesh.new()
	head.size = Vector3(0.36, 0.34, 0.42)
	_add_part(head, dark_fur, Vector3(0.0, 0.80, -0.66))

	var snout := BoxMesh.new()
	snout.size = Vector3(0.20, 0.18, 0.28)
	_add_part(snout, fur, Vector3(0.0, 0.74, -0.94))

	# Pointed ears & glowing eyes
	for side in [-1.0, 1.0]:
		var ear := BoxMesh.new()
		ear.size = Vector3(0.09, 0.20, 0.09)
		_add_part(ear, dark_fur, Vector3(side * 0.12, 1.04, -0.62))

		var eye := BoxMesh.new()
		eye.size = Vector3(0.06, 0.05, 0.05)
		_add_part(eye, eye_col, Vector3(side * 0.10, 0.86, -0.87), Vector3.ZERO, 0.2)

	# 4 Legs
	var leg := BoxMesh.new()
	leg.size = Vector3(0.13, 0.48, 0.13)
	for lx in [-0.16, 0.16]:
		for lz in [-0.40, 0.40]:
			_add_part(leg, dark_fur, Vector3(lx, 0.24, lz))

	# Tail on +Z
	var tail := BoxMesh.new()
	tail.size = Vector3(0.12, 0.12, 0.48)
	_add_part(tail, dark_fur, Vector3(0.0, 0.68, 0.74), Vector3(0.35, 0.0, 0.0))


func _build_wild_boar() -> void:
	var hide := Color(0.36, 0.24, 0.16)
	var bristle := Color(0.20, 0.14, 0.10)
	var tusk_col := Color(0.94, 0.90, 0.78)

	# Stocky barrel body
	var torso := BoxMesh.new()
	torso.size = Vector3(0.68, 0.56, 1.05)
	_add_part(torso, hide, Vector3(0.0, 0.54, 0.0))

	# Spine bristle crest
	var crest := BoxMesh.new()
	crest.size = Vector3(0.14, 0.18, 0.88)
	_add_part(crest, bristle, Vector3(0.0, 0.86, 0.0))

	# Head & snout facing -Z
	var head := BoxMesh.new()
	head.size = Vector3(0.46, 0.42, 0.42)
	_add_part(head, hide, Vector3(0.0, 0.58, -0.64))

	var snout := CylinderMesh.new()
	snout.top_radius = 0.13
	snout.bottom_radius = 0.16
	snout.height = 0.20
	_add_part(snout, Color(0.55, 0.38, 0.32), Vector3(0.0, 0.50, -0.90), Vector3(PI * 0.5, 0.0, 0.0))

	# Ivory tusks
	for side in [-1.0, 1.0]:
		var tusk := BoxMesh.new()
		tusk.size = Vector3(0.06, 0.18, 0.06)
		_add_part(tusk, tusk_col, Vector3(side * 0.18, 0.52, -0.88), Vector3(0.35, 0.0, -side * 0.25))

	# 4 short legs
	var leg := BoxMesh.new()
	leg.size = Vector3(0.15, 0.34, 0.15)
	for lx in [-0.22, 0.22]:
		for lz in [-0.34, 0.34]:
			_add_part(leg, bristle, Vector3(lx, 0.17, lz))


func _refresh_labels() -> void:
	if _nameplate != null:
		var suffix: String = " [DEAD]" if is_dead else ""
		_nameplate.text = "[Lv.%d] %s%s" % [level, display_name, suffix]
		if is_dead:
			_nameplate.modulate = Color(0.62, 0.62, 0.65)
		elif is_local:
			_nameplate.modulate = Color(0.75, 0.96, 1.0)
		elif kind == "npc":
			if archetype == "training_dummy":
				_nameplate.modulate = Color(1.0, 0.90, 0.45)
			else:
				_nameplate.modulate = Color(1.0, 0.48, 0.42)
		else:
			_nameplate.modulate = Color(0.95, 0.95, 0.78)

	if _hp_label != null:
		var show_hp: bool = (kind == "npc" or is_targeted or hp < max_hp) and not is_local
		_hp_label.visible = show_hp
		if show_hp:
			var pct: float = float(hp) / float(maxi(1, max_hp))
			_hp_label.text = "%d / %d HP" % [hp, max_hp]
			if is_dead:
				_hp_label.modulate = Color(0.65, 0.40, 0.40)
			elif pct > 0.5:
				_hp_label.modulate = Color(0.45, 0.95, 0.45)
			elif pct > 0.25:
				_hp_label.modulate = Color(1.0, 0.82, 0.30)
			else:
				_hp_label.modulate = Color(1.0, 0.35, 0.35)


func _refresh_dead_pose() -> void:
	if _visual_root == null:
		return
	for i in range(_visual_meshes.size()):
		var mi: MeshInstance3D = _visual_meshes[i]
		if mi.material_override is StandardMaterial3D:
			var mat: StandardMaterial3D = mi.material_override as StandardMaterial3D
			mat.albedo_color = _base_colors[i].darkened(0.55) if is_dead else _base_colors[i]


func _pick_tunic_color() -> Color:
	if is_local:
		return Color(0.20, 0.52, 0.86)
	var hue: float = fmod(float(absi(entity_id) * 137 + 41), 360.0) / 360.0
	return Color.from_hsv(hue, 0.58, 0.82)


func _pick_ring_color() -> Color:
	if kind == "npc":
		return Color(1.0, 0.82, 0.25) if archetype == "training_dummy" else Color(0.95, 0.22, 0.22)
	return Color(0.30, 0.92, 0.55)
