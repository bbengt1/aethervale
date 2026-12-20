class_name PlayerAvatar
extends Node3D

## Animated CC0 heroic-proportioned fantasy character & NPC avatar with -Z forward
## alignment, dedicated per-class Quaternius RPG rigs (Warrior / Mage / Cleric),
## AnimationPlayer state machine (Idle / Walk / Run / Attack / Spell / Hit / Death),
## appearance palette tinting (primary + accent while preserving natural skin),
## billboarded nameplate + overhead HP readout, target selection ring, and hit flash.

const PBR_METAL_ALBEDO := "res://assets/textures/characters/metal_albedo.png"
const PBR_METAL_NORMAL := "res://assets/textures/characters/metal_normal.png"
const PBR_METAL_ROUGH := "res://assets/textures/characters/metal_roughness.png"

const PBR_LEATHER_ALBEDO := "res://assets/textures/characters/leather_albedo.png"
const PBR_LEATHER_NORMAL := "res://assets/textures/characters/leather_normal.png"
const PBR_LEATHER_ROUGH := "res://assets/textures/characters/leather_roughness.png"

const PBR_FABRIC_ALBEDO := "res://assets/textures/characters/fabric_albedo.png"
const PBR_FABRIC_NORMAL := "res://assets/textures/characters/fabric_normal.png"
const PBR_FABRIC_ROUGH := "res://assets/textures/characters/fabric_roughness.png"

const PBR_FUR_ALBEDO := "res://assets/textures/characters/fur_albedo.png"
const PBR_FUR_NORMAL := "res://assets/textures/characters/fur_normal.png"
const PBR_FUR_ROUGH := "res://assets/textures/characters/fur_roughness.png"

const PBR_WOOD_NORMAL := "res://assets/textures/world/wood_normal.png"
const PBR_WOOD_ROUGH := "res://assets/textures/world/wood_roughness.png"

static var _pbr_tex_cache: Dictionary = {}

const CLASS_MODEL_PATHS := {
	Protocol.CLASS_WARRIOR: "res://assets/models/characters/warrior.glb",
	Protocol.CLASS_MAGE: "res://assets/models/characters/mage.glb",
	Protocol.CLASS_CLERIC: "res://assets/models/characters/cleric.glb",
}

const CLASS_MODEL_SCALES := {
	Protocol.CLASS_WARRIOR: 0.62,
	Protocol.CLASS_MAGE: 0.60,
	Protocol.CLASS_CLERIC: 0.61,
}

const MODEL_PATHS := {
	"player": "res://assets/models/characters/warrior.glb",
	"timber_wolf": "res://assets/models/creatures/wolf.glb",
	"wild_boar": "res://assets/models/creatures/boar.glb",
	"training_dummy": "res://assets/models/props/training_dummy.glb",
}

const MODEL_SCALES := {
	"player": 0.62,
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
var _loaded_class_id: String = ""
var _anim_player: AnimationPlayer
var _nameplate: Label3D
var _hp_label: Label3D
var _target_ring: MeshInstance3D

var _bob_phase: float = 0.0
var _flash_timer: float = 0.0
var _lunge_timer: float = 0.0
var _action_lock_timer: float = 0.0
var _current_anim: String = ""
var _uses_glb: bool = false

var _visual_meshes: Array[MeshInstance3D] = []
var _flash_materials: Array[StandardMaterial3D] = []
var _orig_colors: Array[Color] = []
var _material_roles: Array[String] = [] # "primary" | "accent" | "skin" | "default"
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
	if _visual_root != null and archetype == "player" and _loaded_class_id != class_id:
		_load_model()
	_apply_appearance_colors()
	_refresh_labels()
	_refresh_dead_pose()


func set_appearance(p_appearance: Variant) -> void:
	appearance = Protocol.normalize_appearance(p_appearance)
	_apply_appearance_colors()


func set_class_id(p_class_id: String) -> void:
	var normalized: String = Protocol.normalize_class_id(p_class_id)
	var changed: bool = (normalized != class_id)
	class_id = normalized
	if _visual_root != null and archetype == "player" and (changed or _loaded_class_id != class_id):
		_load_model()
		_apply_appearance_colors()
		_refresh_dead_pose()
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
		var hit_clip: String = _pick_anim(["RecieveHit", "RecieveHit_2", "AnimalArmature|Idle_HitReact_Left", "Hit_A"])
		if not hit_clip.is_empty():
			_play_one_shot(hit_clip, 0.28)


func play_attack_lunge(ability_id: String = "") -> void:
	if is_dead:
		return
	_lunge_timer = 0.18
	var candidates: Array[String] = []
	match ability_id:
		Protocol.ABILITY_FIREBALL, Protocol.ABILITY_ARCANE_BARRAGE, Protocol.ABILITY_SMITE, Protocol.ABILITY_HOLY_BURN:
			candidates = ["Spell1", "Spell2", "Staff_Attack", "Sword_Attack", "AnimalArmature|Attack"]
		Protocol.ABILITY_SHIELD_WALL, Protocol.ABILITY_SECOND_WIND, Protocol.ABILITY_FROST_NOVA, Protocol.ABILITY_ARCANE_BARRIER, Protocol.ABILITY_FLASH_HEAL, Protocol.ABILITY_BLESSING_OF_LIGHT:
			candidates = ["Spell2", "Spell1", "Idle_Weapon", "Idle"]
		_:
			candidates = [
				"Sword_Attack",
				"Sword_AttackFast",
				"Staff_Attack",
				"Punch",
				"AnimalArmature|Attack",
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
			return 2.25


func _ready() -> void:
	_build_visual()
	_apply_appearance_colors()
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
		clip = _pick_anim(["Run_Weapon", "Run", "AnimalArmature|Gallop", "Walk", "AnimalArmature|Walk"])
	elif current_speed > 0.25:
		clip = _pick_anim(["Walk", "AnimalArmature|Walk", "Run_Weapon", "Run"])
	else:
		clip = _pick_anim(["Idle_Weapon", "Idle", "AnimalArmature|Idle"])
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


func _resolve_model_path() -> String:
	if archetype == "player":
		return str(CLASS_MODEL_PATHS.get(class_id, MODEL_PATHS["player"]))
	return str(MODEL_PATHS.get(archetype, MODEL_PATHS["player"]))


func _resolve_model_scale() -> float:
	if archetype == "player":
		return float(CLASS_MODEL_SCALES.get(class_id, MODEL_SCALES["player"]))
	return float(MODEL_SCALES.get(archetype, 0.62))


func _build_visual() -> void:
	_visual_root = Node3D.new()
	_visual_root.name = "VisualRoot"
	add_child(_visual_root)

	_load_model()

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


func _load_model() -> void:
	if _model_instance != null and is_instance_valid(_model_instance):
		_model_instance.queue_free()
		_model_instance = null
	for child in _visual_root.get_children():
		child.queue_free()

	_visual_meshes.clear()
	_flash_materials.clear()
	_orig_colors.clear()
	_material_roles.clear()
	_base_colors.clear()
	_anim_player = null
	_current_anim = ""
	_uses_glb = false
	_loaded_class_id = class_id

	var model_path: String = _resolve_model_path()
	if ResourceLoader.exists(model_path):
		var scene: PackedScene = load(model_path) as PackedScene
		if scene != null:
			_model_instance = scene.instantiate() as Node3D
			if _model_instance != null:
				var s: float = _resolve_model_scale()
				_model_instance.scale = Vector3(s, s, s)
				_model_instance.rotation.y = float(MODEL_YAW_OFFSET.get(archetype, PI))
				_visual_root.add_child(_model_instance)
				_uses_glb = true
				_setup_glb_internals(_model_instance)

	if not _uses_glb:
		_build_fallback_mesh()


func _setup_glb_internals(root_node: Node) -> void:
	var stack: Array[Node] = [root_node]
	while not stack.is_empty():
		var n: Node = stack.pop_back()
		for child in n.get_children():
			stack.append(child)
		if n is AnimationPlayer and _anim_player == null:
			_anim_player = n as AnimationPlayer
		elif n is MeshInstance3D:
			var mi: MeshInstance3D = n as MeshInstance3D
			mi.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_ON
			_visual_meshes.append(mi)
			var lower_name: String = mi.name.to_lower()
			var role: String = "default"
			if archetype == "player":
				if lower_name == "face" or lower_name == "head":
					role = "skin"
				elif (
					lower_name.contains("shoulder")
					or lower_name.contains("sword")
					or lower_name.contains("staff")
					or lower_name.contains("pouch")
					or lower_name.contains("shield")
					or lower_name.contains("cape")
					or lower_name.contains("cloak")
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
						_enhance_pbr_material(dup, role, lower_name)
						mi.set_surface_override_material(surf_idx, dup)
						_flash_materials.append(dup)
						_orig_colors.append(orig_col)
						_material_roles.append(role)
						_base_colors.append(dup.albedo_color)

	if _anim_player != null:
		var idle_clip: String = _pick_anim(["Idle_Weapon", "Idle", "AnimalArmature|Idle"])
		if not idle_clip.is_empty():
			_play_loop(idle_clip, 0.0)



static func _load_pbr_tex(path: String) -> Texture2D:
	if _pbr_tex_cache.has(path):
		return _pbr_tex_cache[path] as Texture2D
	if ResourceLoader.exists(path):
		var tex: Texture2D = load(path) as Texture2D
		_pbr_tex_cache[path] = tex
		return tex
	return null


func _enhance_pbr_material(mat: StandardMaterial3D, role: String, lower_mesh_name: String) -> void:
	# Preserve eyes/nose dark glossy accents on creatures
	var mat_name: String = mat.resource_name.to_lower()
	if mat_name.contains("eye") or mat_name.contains("nose"):
		mat.roughness = 0.18
		mat.metallic = 0.10
		return

	if archetype == "timber_wolf" or archetype == "wild_boar":
		var fur_norm: Texture2D = _load_pbr_tex(PBR_FUR_NORMAL)
		var fur_rough: Texture2D = _load_pbr_tex(PBR_FUR_ROUGH)
		var fur_alb: Texture2D = _load_pbr_tex(PBR_FUR_ALBEDO)
		mat.uv1_triplanar = true
		mat.uv1_scale = Vector3(1.8, 1.8, 1.8)
		if fur_norm != null:
			mat.normal_enabled = true
			mat.normal_texture = fur_norm
			mat.normal_scale = 1.25
		if fur_rough != null:
			mat.roughness_texture = fur_rough
		mat.roughness = 0.88
		mat.metallic = 0.04
		if fur_alb != null:
			mat.detail_enabled = true
			mat.detail_blend_mode = BaseMaterial3D.BLEND_MODE_MUL
			mat.detail_albedo = fur_alb
		mat.rim_enabled = true
		mat.rim = 0.42
		mat.rim_tint = 0.50
		return

	if archetype == "training_dummy":
		var wood_norm: Texture2D = _load_pbr_tex(PBR_WOOD_NORMAL)
		var wood_rough: Texture2D = _load_pbr_tex(PBR_WOOD_ROUGH)
		mat.uv1_triplanar = true
		mat.uv1_scale = Vector3(1.4, 1.4, 1.4)
		if wood_norm != null:
			mat.normal_enabled = true
			mat.normal_texture = wood_norm
			mat.normal_scale = 1.1
		if wood_rough != null:
			mat.roughness_texture = wood_rough
		mat.roughness = 0.86
		return

	# Player class rigs (Warrior: brushed steel + leather; Mage: woven robes; Cleric: gilded steel + woven cloth)
	if role == "skin":
		mat.roughness = 0.68
		mat.metallic = 0.0
		mat.rim_enabled = true
		mat.rim = 0.16
		mat.rim_tint = 0.35
		return

	var norm_path: String = PBR_LEATHER_NORMAL
	var rough_path: String = PBR_LEATHER_ROUGH
	var detail_path: String = PBR_LEATHER_ALBEDO
	var metal_val: float = 0.15
	var rough_val: float = 0.68
	var rim_val: float = 0.28

	if class_id == Protocol.CLASS_WARRIOR:
		if role == "accent" or lower_mesh_name.contains("cyl") or lower_mesh_name.contains("ncl"):
			norm_path = PBR_METAL_NORMAL
			rough_path = PBR_METAL_ROUGH
			detail_path = PBR_METAL_ALBEDO
			metal_val = 0.58 if role == "accent" else 0.42
			rough_val = 0.42 if role == "accent" else 0.52
			rim_val = 0.32
	elif class_id == Protocol.CLASS_MAGE:
		norm_path = PBR_FABRIC_NORMAL
		rough_path = PBR_FABRIC_ROUGH
		detail_path = PBR_FABRIC_ALBEDO
		metal_val = 0.22 if role == "accent" else 0.06
		rough_val = 0.58 if role == "accent" else 0.82
		rim_val = 0.36
	elif class_id == Protocol.CLASS_CLERIC:
		if role == "accent":
			norm_path = PBR_METAL_NORMAL
			rough_path = PBR_METAL_ROUGH
			detail_path = PBR_METAL_ALBEDO
			metal_val = 0.54
			rough_val = 0.38
			rim_val = 0.34
		else:
			norm_path = PBR_FABRIC_NORMAL
			rough_path = PBR_FABRIC_ROUGH
			detail_path = PBR_FABRIC_ALBEDO
			metal_val = 0.18
			rough_val = 0.72
			rim_val = 0.30

	var n_tex: Texture2D = _load_pbr_tex(norm_path)
	var r_tex: Texture2D = _load_pbr_tex(rough_path)
	var d_tex: Texture2D = _load_pbr_tex(detail_path)
	if n_tex != null:
		mat.normal_enabled = true
		mat.normal_texture = n_tex
		mat.normal_scale = 0.85
	if r_tex != null:
		mat.roughness_texture = r_tex
	if d_tex != null:
		mat.detail_enabled = true
		mat.detail_blend_mode = BaseMaterial3D.BLEND_MODE_MUL
		mat.detail_albedo = d_tex
	mat.metallic = metal_val
	mat.roughness = rough_val
	mat.rim_enabled = true
	mat.rim = rim_val
	mat.rim_tint = 0.50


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
			tinted = orig_col.lerp(accent_col, 0.46)
		elif role == "primary":
			tinted = orig_col.lerp(primary_col, 0.38)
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
			var death_clip: String = _pick_anim(["Death", "AnimalArmature|Death", "Death_A"])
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
			var idle_clip: String = _pick_anim(["Idle_Weapon", "Idle", "AnimalArmature|Idle"])
			if not idle_clip.is_empty():
				_play_loop(idle_clip, 0.15)
