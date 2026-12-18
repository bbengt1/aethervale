class_name PlayerAvatar
extends Node3D

## Stylized low-poly placeholder character mesh with clear -Z facing,
## billboarded nameplate, and speed-driven walk/run bob animation.

var entity_id: int = 0
var display_name: String = "Adventurer"
var is_local: bool = false
var current_speed: float = 0.0

var _visual_root: Node3D
var _nameplate: Label3D
var _bob_phase: float = 0.0


func setup(p_entity_id: int, p_name: String, p_is_local: bool) -> void:
	entity_id = p_entity_id
	display_name = p_name
	is_local = p_is_local
	if _nameplate != null:
		_nameplate.text = display_name


func _ready() -> void:
	_build_visual()


func _process(delta: float) -> void:
	if _visual_root == null:
		return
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

	var tunic_color: Color = _pick_tunic_color()
	var tunic_mat: StandardMaterial3D = StandardMaterial3D.new()
	tunic_mat.albedo_color = tunic_color
	tunic_mat.roughness = 0.7

	var skin_mat: StandardMaterial3D = StandardMaterial3D.new()
	skin_mat.albedo_color = Color(0.92, 0.77, 0.64)
	skin_mat.roughness = 0.6

	var accent_mat: StandardMaterial3D = StandardMaterial3D.new()
	accent_mat.albedo_color = tunic_color.darkened(0.35)
	accent_mat.roughness = 0.8

	var visor_mat: StandardMaterial3D = StandardMaterial3D.new()
	visor_mat.albedo_color = Color(0.12, 0.15, 0.22)
	visor_mat.roughness = 0.3

	# Torso / tunic
	var body := MeshInstance3D.new()
	var body_mesh := CapsuleMesh.new()
	body_mesh.radius = 0.34
	body_mesh.height = 1.25
	body.mesh = body_mesh
	body.material_override = tunic_mat
	body.position = Vector3(0.0, 0.72, 0.0)
	_visual_root.add_child(body)

	# Shoulder pauldrons
	for side in [-1.0, 1.0]:
		var pauldron := MeshInstance3D.new()
		var p_mesh := SphereMesh.new()
		p_mesh.radius = 0.18
		p_mesh.height = 0.28
		pauldron.mesh = p_mesh
		pauldron.material_override = accent_mat
		pauldron.position = Vector3(side * 0.38, 1.15, 0.0)
		_visual_root.add_child(pauldron)

	# Head
	var head := MeshInstance3D.new()
	var head_mesh := SphereMesh.new()
	head_mesh.radius = 0.25
	head_mesh.height = 0.5
	head.mesh = head_mesh
	head.material_override = skin_mat
	head.position = Vector3(0.0, 1.58, 0.0)
	_visual_root.add_child(head)

	# Visor / eyes facing -Z so facing direction is unmistakable
	var visor := MeshInstance3D.new()
	var visor_mesh := BoxMesh.new()
	visor_mesh.size = Vector3(0.28, 0.08, 0.1)
	visor.mesh = visor_mesh
	visor.material_override = visor_mat
	visor.position = Vector3(0.0, 1.60, -0.21)
	_visual_root.add_child(visor)

	# Cloak on +Z (back)
	var cloak := MeshInstance3D.new()
	var cloak_mesh := BoxMesh.new()
	cloak_mesh.size = Vector3(0.46, 0.85, 0.08)
	cloak.mesh = cloak_mesh
	cloak.material_override = accent_mat
	cloak.position = Vector3(0.0, 0.80, 0.32)
	cloak.rotation.x = 0.12
	_visual_root.add_child(cloak)

	# Nameplate
	_nameplate = Label3D.new()
	_nameplate.name = "Nameplate"
	_nameplate.text = display_name
	_nameplate.position = Vector3(0.0, 2.15, 0.0)
	_nameplate.billboard = BaseMaterial3D.BILLBOARD_ENABLED
	_nameplate.no_depth_test = false
	_nameplate.font_size = 32
	_nameplate.outline_size = 8
	_nameplate.modulate = Color(0.75, 0.96, 1.0) if is_local else Color(1.0, 0.95, 0.75)
	add_child(_nameplate)


func _pick_tunic_color() -> Color:
	if is_local:
		return Color(0.20, 0.52, 0.86)
	var hue: float = fmod(float(absi(entity_id) * 137 + 41), 360.0) / 360.0
	return Color.from_hsv(hue, 0.58, 0.82)
