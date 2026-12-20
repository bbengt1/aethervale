class_name PlayerAvatar
extends Node3D

## Animated CC0 stylized fantasy character & NPC avatar with -Z forward alignment,
## AnimationPlayer state machine (Idle / Walk / Run / Attack / Spell / Hit / Death),
## player appearance palette tinting (primary + accent), billboarded nameplate +
## overhead HP readout, target selection ring, and hit flash.

const MODEL_PATHS := {
	"player": "res://assets/models/characters/knight.glb",
	"timber_wolf": "res://assets/models/creatures/wolf.glb",
	"wild_boar": "res://assets/models/creatures/boar.glb",
	"training_dummy": "res://assets/models/props/training_dummy.glb",
}

const MODEL_SCALES := {
	"player": 0.75,
	"timber_wolf": 0.36,
	"wild_boar": 0.21,
	"training_dummy": 1.65,
}

# Standard glTF characters face +Z; rotate PI around Y so they face Godot's -Z forward.
const MODEL_YAW_OFFSET := {
	"player": PI,
	"timber_wolf": PI,
	"wild_boar": PI,
	"training_dummy": PI,
}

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
var class_id: String = Protocol.DEFAULT_CLASS_ID
var appearance: Dictionary = {"primary_color": 0, "accent_color": 3}
var show_nameplate: bool = true

var _visual_root: Node3D
var _model_instance: Node3D
var _anim_player: AnimationPlayer
var _nameplate: Label3D
var _hp_label: Label3D
var _target_ring: MeshInstance3D
var _class_props_root: Node3D
var _attached_props: Array[Node] = []
var _glb_gear_meshes: Dictionary = {}
var _bone_hand_r: Node3D
var _bone_hand_l: Node3D
var _bone_head: Node3D

var _bob_phase: float = 0.0
var _flash_timer: float = 0.0
var _lunge_timer: float = 0.0
var _action_lock_timer: float = 0.0
var _current_anim: String = ""
var _uses_glb: bool = false

var _visual_meshes: Array[MeshInstance3D] = []
var _flash_materials: Array[StandardMaterial3D] = []
var _orig_colors: Array[Color] = []
var _material_roles: Array[String] = [] # "primary" | "accent" | "default"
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
	p_state: String = "alive",
	p_appearance: Variant = null,
	p_class_id: String = Protocol.DEFAULT_CLASS_ID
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
	class_id = Protocol.normalize_class_id(p_class_id)
	appearance = Protocol.normalize_appearance(p_appearance)
	_apply_appearance_colors()
	_rebuild_class_props()
	_refresh_labels()
	_refresh_dead_pose()


func set_appearance(p_appearance: Variant) -> void:
	appearance = Protocol.normalize_appearance(p_appearance)
	_apply_appearance_colors()
	_rebuild_class_props()


func set_class_id(p_class_id: String) -> void:
	class_id = Protocol.normalize_class_id(p_class_id)
	_rebuild_class_props()
	_refresh_labels()


func set_nameplate_visible(visible_flag: bool) -> void:
	show_nameplate = visible_flag
	_refresh_labels()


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
	_flash_timer = 0.20
	if not is_heal and not is_dead and _action_lock_timer <= 0.0:
		var hit_clip: String = _pick_anim(["Hit_A", "AnimalArmature|Idle_HitReact_Left"])
		if not hit_clip.is_empty():
			_play_one_shot(hit_clip, 0.28)


func play_attack_lunge(ability_id: String = "") -> void:
	if is_dead:
		return
	_lunge_timer = 0.18
	var candidates: Array[String] = []
	match ability_id:
		Protocol.ABILITY_FIREBALL, Protocol.ABILITY_ARCANE_BARRAGE, Protocol.ABILITY_SMITE, Protocol.ABILITY_HOLY_BURN:
			candidates = ["Spellcast_Shoot", "1H_Melee_Attack_Slice_Diagonal", "AnimalArmature|Attack", "Jump"]
		Protocol.ABILITY_SHIELD_WALL, Protocol.ABILITY_SECOND_WIND, Protocol.ABILITY_FROST_NOVA, Protocol.ABILITY_ARCANE_BARRIER, Protocol.ABILITY_FLASH_HEAL, Protocol.ABILITY_BLESSING_OF_LIGHT:
			candidates = ["Spellcast_Raise", "Spellcasting", "Idle"]
		_:
			candidates = [
				"1H_Melee_Attack_Slice_Diagonal",
				"1H_Melee_Attack_Chop",
				"AnimalArmature|Attack",
				"Jump",
			]
	var clip: String = _pick_anim(candidates)
	if not clip.is_empty():
		_play_one_shot(clip, 0.50)


func get_nameplate_height() -> float:
	match archetype:
		"timber_wolf":
			return 1.55
		"wild_boar":
			return 1.50
		"training_dummy":
			return 2.30
		_:
			return 2.35


func _ready() -> void:
	_build_visual()
	_apply_appearance_colors()
	_rebuild_class_props()
	_refresh_labels()
	_refresh_dead_pose()


func _process(delta: float) -> void:
	if _visual_root == null:
		return

	if _flash_timer > 0.0:
		_flash_timer = maxf(0.0, _flash_timer - delta)
		var weight: float = clampf(_flash_timer / 0.20, 0.0, 1.0)
		for i in range(_flash_materials.size()):
			var mat: StandardMaterial3D = _flash_materials[i]
			mat.albedo_color = _base_colors[i].lerp(_flash_color, weight * 0.60)
			mat.emission_enabled = weight > 0.01
			mat.emission = _flash_color
			mat.emission_energy_multiplier = weight * 0.55

	if _action_lock_timer > 0.0:
		_action_lock_timer = maxf(0.0, _action_lock_timer - delta)

	if is_dead:
		if not _uses_glb or _anim_player == null:
			_visual_root.rotation.z = lerpf(_visual_root.rotation.z, PI * 0.48, minf(1.0, delta * 10.0))
			_visual_root.position.y = lerpf(_visual_root.position.y, 0.22, minf(1.0, delta * 10.0))
		return

	# Restore upright pose when alive
	_visual_root.rotation.z = lerpf(_visual_root.rotation.z, 0.0, minf(1.0, delta * 12.0))

	# Subtle physical lunge for un-animated dummies or extra punch on attacks
	var lunge_z: float = 0.0
	if _lunge_timer > 0.0:
		_lunge_timer = maxf(0.0, _lunge_timer - delta)
		var factor: float = sin((_lunge_timer / 0.18) * PI)
		lunge_z = -0.22 * factor if not _uses_glb else -0.10 * factor
	_visual_root.position.z = lunge_z

	if _uses_glb and _anim_player != null:
		_visual_root.position.y = 0.0
		if _action_lock_timer <= 0.0:
			_update_locomotion_anim()
	else:
		if current_speed > 0.25:
			_bob_phase += delta * (current_speed * 2.0)
			_visual_root.position.y = absf(sin(_bob_phase)) * 0.08
		else:
			_bob_phase = 0.0
			_visual_root.position.y = lerpf(_visual_root.position.y, 0.0, minf(1.0, delta * 12.0))


func _update_locomotion_anim() -> void:
	var clip: String = ""
	if current_speed > 4.2:
		clip = _pick_anim(["Running_A", "AnimalArmature|Gallop", "Run", "Walking_A", "AnimalArmature|Walk", "Walk"])
	elif current_speed > 0.25:
		clip = _pick_anim(["Walking_A", "AnimalArmature|Walk", "Walk", "Running_A", "Run"])
	else:
		clip = _pick_anim(["Idle", "AnimalArmature|Idle"])
	if not clip.is_empty() and _current_anim != clip:
		_play_loop(clip, 0.15)


func _play_loop(clip: String, blend: float = 0.15) -> void:
	if _anim_player == null or not _anim_player.has_animation(clip):
		return
	var anim: Animation = _anim_player.get_animation(clip)
	if anim != null:
		anim.loop_mode = Animation.LOOP_LINEAR
	_anim_player.play(clip, blend)
	_current_anim = clip


func _play_one_shot(clip: String, lock_sec: float) -> void:
	if _anim_player == null or not _anim_player.has_animation(clip):
		return
	var anim: Animation = _anim_player.get_animation(clip)
	if anim != null:
		anim.loop_mode = Animation.LOOP_NONE
	_anim_player.play(clip, 0.08)
	_current_anim = clip
	_action_lock_timer = lock_sec


func _pick_anim(candidates: Array[String]) -> String:
	if _anim_player == null:
		return ""
	for name_str in candidates:
		if _anim_player.has_animation(name_str):
			return name_str
	return ""


func _build_visual() -> void:
	_visual_root = Node3D.new()
	_visual_root.name = "VisualRoot"
	add_child(_visual_root)

	_visual_meshes.clear()
	_flash_materials.clear()
	_orig_colors.clear()
	_material_roles.clear()
	_base_colors.clear()
	_glb_gear_meshes.clear()
	_bone_hand_r = null
	_bone_hand_l = null
	_bone_head = null
	_anim_player = null
	_uses_glb = false

	var model_path: String = str(MODEL_PATHS.get(archetype, MODEL_PATHS["player"]))
	if ResourceLoader.exists(model_path):
		var scene: PackedScene = load(model_path) as PackedScene
		if scene != null:
			_model_instance = scene.instantiate() as Node3D
			if _model_instance != null:
				var s: float = float(MODEL_SCALES.get(archetype, 0.75))
				_model_instance.scale = Vector3(s, s, s)
				_model_instance.rotation.y = float(MODEL_YAW_OFFSET.get(archetype, PI))
				_visual_root.add_child(_model_instance)
				_uses_glb = true
				_setup_glb_internals(_model_instance)

	if not _uses_glb:
		_build_fallback_mesh()

	# Ground target selection ring (raised slightly so it never z-fights hills)
	_target_ring = MeshInstance3D.new()
	_target_ring.name = "TargetRing"
	var ring_mesh := TorusMesh.new()
	ring_mesh.inner_radius = 0.72
	ring_mesh.outer_radius = 0.90
	ring_mesh.rings = 24
	ring_mesh.ring_segments = 8
	_target_ring.mesh = ring_mesh
	_target_ring.position = Vector3(0.0, 0.08, 0.0)
	_target_ring.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	var ring_mat := StandardMaterial3D.new()
	var is_hostile: bool = (kind == "npc" and archetype != "training_dummy")
	if is_hostile:
		ring_mat.albedo_color = Color(0.96, 0.25, 0.22)
	elif kind == "player":
		ring_mat.albedo_color = Color(0.30, 0.90, 0.56)
	else:
		ring_mat.albedo_color = Color(0.98, 0.84, 0.22)
	ring_mat.emission_enabled = true
	ring_mat.emission = ring_mat.albedo_color
	ring_mat.emission_energy_multiplier = 1.2
	ring_mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	_target_ring.material_override = ring_mat
	_target_ring.visible = is_targeted
	add_child(_target_ring)

	var label_y: float = get_nameplate_height()
	_nameplate = Label3D.new()
	_nameplate.name = "Nameplate"
	_nameplate.position = Vector3(0.0, label_y, 0.0)
	_nameplate.billboard = BaseMaterial3D.BILLBOARD_ENABLED
	_nameplate.no_depth_test = false
	_nameplate.font_size = 34
	_nameplate.outline_size = 8
	_nameplate.pixel_size = 0.0046
	add_child(_nameplate)

	_hp_label = Label3D.new()
	_hp_label.name = "HpLabel"
	_hp_label.position = Vector3(0.0, label_y - 0.19, 0.0)
	_hp_label.billboard = BaseMaterial3D.BILLBOARD_ENABLED
	_hp_label.no_depth_test = false
	_hp_label.font_size = 26
	_hp_label.outline_size = 6
	_hp_label.pixel_size = 0.0042
	add_child(_hp_label)


func _setup_glb_internals(root_node: Node) -> void:
	var stack: Array[Node] = [root_node]
	while not stack.is_empty():
		var n: Node = stack.pop_back()
		for child in n.get_children():
			stack.append(child)
		if n is AnimationPlayer and _anim_player == null:
			_anim_player = n as AnimationPlayer
		elif n is BoneAttachment3D:
			var ba: Node3D = n as Node3D
			match ba.name:
				"handslot_r":
					_bone_hand_r = ba
				"handslot_l":
					_bone_hand_l = ba
				"head":
					_bone_head = ba
		elif n is MeshInstance3D:
			var mi: MeshInstance3D = n as MeshInstance3D
			mi.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_ON
			_visual_meshes.append(mi)
			if archetype == "player":
				_glb_gear_meshes[mi.name] = mi
			var lower_name: String = mi.name.to_lower()
			var role: String = "default"
			if archetype == "player":
				if lower_name == "knight_head":
					role = "skin"
				elif (
					lower_name.contains("cape")
					or lower_name.contains("cloak")
					or lower_name.contains("shield")
					or lower_name.contains("helmet")
					or lower_name.contains("visor")
					or lower_name.contains("plume")
					or lower_name.contains("sword")
					or lower_name.contains("axe")
					or lower_name.contains("shoulder")
				):
					role = "accent"
				else:
					role = "primary"
			if mi.mesh != null:
				for surf_idx in range(mi.mesh.get_surface_count()):
					var orig: Material = mi.get_active_material(surf_idx)
					if orig is StandardMaterial3D:
						var dup: StandardMaterial3D = orig.duplicate() as StandardMaterial3D
						var orig_col: Color = dup.albedo_color
						if archetype == "wild_boar":
							orig_col = orig_col * Color(0.56, 0.40, 0.30)
							dup.albedo_color = orig_col
						mi.set_surface_override_material(surf_idx, dup)
						_flash_materials.append(dup)
						_orig_colors.append(orig_col)
						_material_roles.append(role)
						_base_colors.append(dup.albedo_color)

	if _anim_player != null:
		var idle_clip: String = _pick_anim(["Idle", "AnimalArmature|Idle"])
		if not idle_clip.is_empty():
			_play_loop(idle_clip, 0.0)


func _apply_appearance_colors() -> void:
	if _flash_materials.is_empty() or archetype != "player":
		return
	var primary_col: Color = Protocol.get_palette_color(int(appearance.get("primary_color", 0)))
	var accent_col: Color = Protocol.get_palette_color(int(appearance.get("accent_color", 3)))
	for i in range(_flash_materials.size()):
		var mat: StandardMaterial3D = _flash_materials[i]
		var orig_col: Color = _orig_colors[i]
		var role: String = _material_roles[i]
		var tinted: Color = orig_col
		if role == "accent":
			tinted = orig_col.lerp(accent_col, 0.52)
		elif role == "primary":
			tinted = orig_col.lerp(primary_col, 0.42)
		_base_colors[i] = tinted
		if _flash_timer <= 0.0:
			mat.albedo_color = tinted


func _build_fallback_mesh() -> void:
	var mi := MeshInstance3D.new()
	var cap := CapsuleMesh.new()
	cap.radius = 0.38
	cap.height = 1.15
	mi.mesh = cap
	mi.position = Vector3(0.0, 0.95, 0.0)
	var mat := StandardMaterial3D.new()
	mat.albedo_color = Color(0.88, 0.90, 0.94)
	mat.roughness = 0.72
	mi.material_override = mat
	_visual_root.add_child(mi)
	_visual_meshes.append(mi)
	_flash_materials.append(mat)
	_orig_colors.append(mat.albedo_color)
	_material_roles.append("primary" if archetype == "player" else "default")
	_base_colors.append(mat.albedo_color)


func _refresh_labels() -> void:
	if _nameplate == null or _hp_label == null:
		return

	if not show_nameplate:
		_nameplate.visible = false
		_hp_label.visible = false
		return

	_nameplate.visible = true
	if archetype == "training_dummy":
		_nameplate.text = display_name
	elif kind == "player":
		_nameplate.text = "[Lv.%d %s] %s" % [level, Protocol.get_class_display_name(class_id), display_name]
	else:
		_nameplate.text = "[Lv.%d] %s" % [level, display_name]

	if is_dead:
		_nameplate.modulate = Color(0.65, 0.65, 0.68)
	elif is_local:
		_nameplate.modulate = Color(0.95, 0.98, 1.0)
	elif kind == "npc":
		if archetype == "training_dummy":
			_nameplate.modulate = Color(1.0, 0.90, 0.48)
		else:
			_nameplate.modulate = Color(1.0, 0.46, 0.42)
	else:
		_nameplate.modulate = Color(0.78, 0.96, 0.82)

	var show_hp: bool = (kind == "npc" and archetype != "training_dummy") or is_targeted or hp < max_hp or is_dead
	_hp_label.visible = show_hp
	if is_dead:
		_hp_label.text = "DEAD"
		_hp_label.modulate = Color(0.85, 0.35, 0.35)
	else:
		var pct: float = float(hp) / float(maxi(1, max_hp))
		_hp_label.text = "%d / %d" % [hp, max_hp]
		if pct > 0.6:
			_hp_label.modulate = Color(0.45, 0.95, 0.50)
		elif pct > 0.3:
			_hp_label.modulate = Color(0.98, 0.85, 0.35)
		else:
			_hp_label.modulate = Color(1.0, 0.40, 0.35)


func _refresh_dead_pose() -> void:
	if _visual_root == null:
		return
	if is_dead:
		_action_lock_timer = 0.0
		if _uses_glb and _anim_player != null:
			var death_clip: String = _pick_anim(["Death_A", "AnimalArmature|Death", "Death"])
			if not death_clip.is_empty():
				var anim: Animation = _anim_player.get_animation(death_clip)
				if anim != null:
					anim.loop_mode = Animation.LOOP_NONE
				_anim_player.play(death_clip, 0.12)
				_current_anim = death_clip
	else:
		_visual_root.rotation.z = 0.0
		_visual_root.position.y = 0.0
		if _uses_glb and _anim_player != null:
			var idle_clip: String = _pick_anim(["Idle", "AnimalArmature|Idle"])
			if not idle_clip.is_empty():
				_play_loop(idle_clip, 0.15)


func _set_glb_gear_visible(mesh_name: String, is_visible: bool) -> void:
	if _glb_gear_meshes.has(mesh_name):
		var mi: MeshInstance3D = _glb_gear_meshes[mesh_name] as MeshInstance3D
		if mi != null and is_instance_valid(mi):
			mi.visible = is_visible


func _attach_prop(parent_node: Node3D, prop: Node3D) -> void:
	if parent_node == null:
		return
	parent_node.add_child(prop)
	_attached_props.append(prop)


func _rebuild_class_props() -> void:
	if _visual_root == null:
		return
	for node in _attached_props:
		if node != null and is_instance_valid(node):
			node.queue_free()
	_attached_props.clear()
	if _class_props_root != null and is_instance_valid(_class_props_root):
		_class_props_root.queue_free()
		_class_props_root = null
	if archetype != "player":
		return

	# Hide all built-in KayKit Knight weapon/shield variants first so none ever overlap
	for weapon_name in [
		"1H_Sword",
		"2H_Sword",
		"1H_Sword_Offhand",
		"Badge_Shield",
		"Rectangle_Shield",
		"Round_Shield",
		"Spike_Shield",
	]:
		_set_glb_gear_visible(weapon_name, false)

	var primary_col: Color = Protocol.get_palette_color(int(appearance.get("primary_color", 0)))
	var accent_col: Color = Protocol.get_palette_color(int(appearance.get("accent_color", 3)))

	if _uses_glb:
		match class_id:
			Protocol.CLASS_WARRIOR:
				_set_glb_gear_visible("1H_Sword", true)
				_set_glb_gear_visible("Badge_Shield", true)
				_set_glb_gear_visible("Knight_Helmet", true)
				_set_glb_gear_visible("Knight_Cape", true)
			Protocol.CLASS_MAGE:
				_set_glb_gear_visible("Knight_Helmet", false)
				_set_glb_gear_visible("Knight_Cape", true)
				_build_mage_bone_props(primary_col, accent_col)
			Protocol.CLASS_CLERIC:
				_set_glb_gear_visible("Round_Shield", true)
				_set_glb_gear_visible("Knight_Helmet", false)
				_set_glb_gear_visible("Knight_Cape", true)
				_build_cleric_bone_props()
		return

	# Fallback capsule-only props if GLB is unavailable
	_class_props_root = Node3D.new()
	_class_props_root.name = "ClassProps"
	_visual_root.add_child(_class_props_root)
	match class_id:
		Protocol.CLASS_MAGE:
			_build_mage_bone_props(primary_col, accent_col)
		Protocol.CLASS_CLERIC:
			_build_cleric_bone_props()


func _make_prop_mat(
	col: Color,
	metallic: float = 0.25,
	roughness: float = 0.45,
	emit: Color = Color.BLACK,
	emit_energy: float = 0.0
) -> StandardMaterial3D:
	var mat := StandardMaterial3D.new()
	mat.albedo_color = col
	mat.metallic = metallic
	mat.roughness = roughness
	if emit_energy > 0.0:
		mat.emission_enabled = true
		mat.emission = emit
		mat.emission_energy_multiplier = emit_energy
	return mat


func _build_mage_bone_props(primary_col: Color, accent_col: Color) -> void:
	# Arcane staff attached directly to right hand grip (handslot_r +Y = out of hand)
	if _bone_hand_r != null:
		var staff := Node3D.new()
		staff.name = "MageStaff"
		_attach_prop(_bone_hand_r, staff)

		var shaft := MeshInstance3D.new()
		var shaft_mesh := CylinderMesh.new()
		shaft_mesh.top_radius = 0.045
		shaft_mesh.bottom_radius = 0.052
		shaft_mesh.height = 2.25
		shaft.mesh = shaft_mesh
		shaft.position = Vector3(0.0, 0.58, 0.0)
		shaft.material_override = _make_prop_mat(Color(0.24, 0.16, 0.36), 0.20, 0.65)
		staff.add_child(shaft)

		var ferrule := MeshInstance3D.new()
		var ferrule_mesh := CylinderMesh.new()
		ferrule_mesh.top_radius = 0.09
		ferrule_mesh.bottom_radius = 0.055
		ferrule_mesh.height = 0.16
		ferrule.mesh = ferrule_mesh
		ferrule.position = Vector3(0.0, 1.66, 0.0)
		ferrule.material_override = _make_prop_mat(Color(0.88, 0.74, 0.32), 0.78, 0.28)
		staff.add_child(ferrule)

		var orb := MeshInstance3D.new()
		var orb_mesh := SphereMesh.new()
		orb_mesh.radius = 0.18
		orb_mesh.height = 0.36
		orb.mesh = orb_mesh
		orb.position = Vector3(0.0, 1.90, 0.0)
		orb.material_override = _make_prop_mat(
			Color(0.42, 0.86, 1.0),
			0.10,
			0.16,
			Color(0.28, 0.74, 1.0),
			2.2
		)
		staff.add_child(orb)

		var ring := MeshInstance3D.new()
		var ring_mesh := TorusMesh.new()
		ring_mesh.inner_radius = 0.22
		ring_mesh.outer_radius = 0.27
		ring.mesh = ring_mesh
		ring.position = Vector3(0.0, 1.90, 0.0)
		ring.rotation_degrees = Vector3(68.0, 0.0, 18.0)
		ring.material_override = _make_prop_mat(
			Color(0.74, 0.90, 1.0),
			0.50,
			0.25,
			Color(0.40, 0.78, 1.0),
			1.4
		)
		staff.add_child(ring)

	# Pointed wizard hat attached directly to head bone
	if _bone_head != null:
		var hat := Node3D.new()
		hat.name = "MageHat"
		hat.position = Vector3(0.0, 0.86, 0.0)
		_attach_prop(_bone_head, hat)

		var brim := MeshInstance3D.new()
		var brim_mesh := CylinderMesh.new()
		brim_mesh.top_radius = 0.82
		brim_mesh.bottom_radius = 0.88
		brim_mesh.height = 0.08
		brim.mesh = brim_mesh
		brim.material_override = _make_prop_mat(primary_col.darkened(0.22), 0.12, 0.72)
		hat.add_child(brim)

		var band := MeshInstance3D.new()
		var band_mesh := CylinderMesh.new()
		band_mesh.top_radius = 0.48
		band_mesh.bottom_radius = 0.54
		band_mesh.height = 0.16
		band.mesh = band_mesh
		band.position = Vector3(0.0, 0.10, 0.0)
		band.material_override = _make_prop_mat(accent_col, 0.35, 0.45)
		hat.add_child(band)

		var cone := MeshInstance3D.new()
		var cone_mesh := CylinderMesh.new()
		cone_mesh.top_radius = 0.03
		cone_mesh.bottom_radius = 0.48
		cone_mesh.height = 0.96
		cone.mesh = cone_mesh
		cone.position = Vector3(0.0, 0.62, -0.06)
		cone.rotation_degrees = Vector3(-10.0, 0.0, 0.0)
		cone.material_override = _make_prop_mat(primary_col.darkened(0.16), 0.12, 0.72)
		hat.add_child(cone)


func _build_cleric_bone_props() -> void:
	# Golden holy mace attached directly to right hand grip (handslot_r +Y = out of hand)
	if _bone_hand_r != null:
		var mace := Node3D.new()
		mace.name = "ClericMace"
		_attach_prop(_bone_hand_r, mace)

		var shaft := MeshInstance3D.new()
		var shaft_mesh := CylinderMesh.new()
		shaft_mesh.top_radius = 0.045
		shaft_mesh.bottom_radius = 0.050
		shaft_mesh.height = 1.25
		shaft.mesh = shaft_mesh
		shaft.position = Vector3(0.0, 0.42, 0.0)
		shaft.material_override = _make_prop_mat(Color(0.76, 0.62, 0.28), 0.72, 0.32)
		mace.add_child(shaft)

		var head_orb := MeshInstance3D.new()
		var head_mesh := SphereMesh.new()
		head_mesh.radius = 0.18
		head_mesh.height = 0.36
		head_orb.mesh = head_mesh
		head_orb.position = Vector3(0.0, 1.12, 0.0)
		head_orb.material_override = _make_prop_mat(
			Color(1.0, 0.88, 0.44),
			0.78,
			0.22,
			Color(1.0, 0.84, 0.34),
			1.5
		)
		mace.add_child(head_orb)

		var flange := MeshInstance3D.new()
		var flange_mesh := TorusMesh.new()
		flange_mesh.inner_radius = 0.14
		flange_mesh.outer_radius = 0.22
		flange.mesh = flange_mesh
		flange.position = Vector3(0.0, 1.12, 0.0)
		flange.rotation_degrees = Vector3(90.0, 0.0, 0.0)
		flange.material_override = _make_prop_mat(Color(0.95, 0.82, 0.36), 0.85, 0.24)
		mace.add_child(flange)

	# Golden circlet + floating holy halo attached directly to head bone
	if _bone_head != null:
		var head_ornament := Node3D.new()
		head_ornament.name = "ClericHalo"
		_attach_prop(_bone_head, head_ornament)

		var circlet := MeshInstance3D.new()
		var circlet_mesh := TorusMesh.new()
		circlet_mesh.inner_radius = 0.49
		circlet_mesh.outer_radius = 0.55
		circlet.mesh = circlet_mesh
		circlet.position = Vector3(0.0, 0.86, 0.0)
		circlet.material_override = _make_prop_mat(Color(0.96, 0.82, 0.34), 0.85, 0.24)
		head_ornament.add_child(circlet)

		var halo := MeshInstance3D.new()
		var halo_mesh := TorusMesh.new()
		halo_mesh.inner_radius = 0.34
		halo_mesh.outer_radius = 0.41
		halo.mesh = halo_mesh
		halo.position = Vector3(0.0, 1.32, 0.0)
		halo.material_override = _make_prop_mat(
			Color(1.0, 0.90, 0.50),
			0.30,
			0.20,
			Color(1.0, 0.86, 0.36),
			2.0
		)
		head_ornament.add_child(halo)
