class_name StarterZone
extends Node3D

## Starter Zone (zone_id = 1): 200m x 200m flat ground plane at y = 0.0
## with stylized fantasy props, zone boundary markers, and entity management.

signal local_move_input(seq: int, forward: int, strafe: int, turn: int, yaw: float, run: bool)
signal local_run_mode_changed(is_running: bool)
signal player_count_changed(count: int)

var local_player: LocalPlayer = null
var _remote_players: Dictionary = {} # entity_id (int) -> RemotePlayer
var _entities_root: Node3D
var _preview_camera: Camera3D


func _ready() -> void:
	_entities_root = Node3D.new()
	_entities_root.name = "Entities"
	add_child(_entities_root)

	_build_environment()
	_build_ground()
	_build_props()
	_build_preview_camera()


func set_input_blocked(blocked: bool) -> void:
	if local_player != null:
		local_player.input_blocked = blocked


func get_local_position() -> Vector3:
	if local_player != null:
		return local_player.get_sim_position()
	return Vector3.ZERO


func spawn_local_player(entity_id: int, display_name: String, pos: Vector3, yaw: float) -> void:
	clear_entities()
	local_player = LocalPlayer.new()
	local_player.name = "LocalPlayer_%d" % entity_id
	local_player.setup(entity_id, display_name, pos, yaw)
	local_player.move_input_ready.connect(
		func(seq: int, fwd: int, strf: int, turn: int, y: float, run: bool) -> void:
			local_move_input.emit(seq, fwd, strf, turn, y, run)
	)
	local_player.run_mode_changed.connect(
		func(is_running: bool) -> void:
			local_run_mode_changed.emit(is_running)
	)
	_entities_root.add_child(local_player)
	if _preview_camera != null:
		_preview_camera.current = false
	_emit_player_count()


func spawn_remote_player(entity_id: int, display_name: String, pos: Vector3, yaw: float) -> void:
	if local_player != null and local_player.entity_id == entity_id:
		return
	if _remote_players.has(entity_id):
		return
	var rp := RemotePlayer.new()
	rp.name = "RemotePlayer_%d" % entity_id
	rp.setup(entity_id, display_name, pos, yaw)
	_entities_root.add_child(rp)
	_remote_players[entity_id] = rp
	_emit_player_count()


func despawn_entity(entity_id: int) -> String:
	if not _remote_players.has(entity_id):
		return ""
	var rp: RemotePlayer = _remote_players[entity_id]
	var dname: String = rp.display_name
	_remote_players.erase(entity_id)
	rp.queue_free()
	_emit_player_count()
	return dname


func apply_world_snapshot(last_processed_seq: int, entities: Array) -> void:
	var now_ms: float = float(Time.get_ticks_msec())
	for entry in entities:
		if typeof(entry) != TYPE_DICTIONARY:
			continue
		var ed: Dictionary = entry
		var eid: int = int(ed.get("entity_id", 0))
		var pos: Vector3 = Protocol.vec3_from_dict(ed.get("position", {}))
		var yaw: float = float(ed.get("yaw", 0.0))
		var spd: float = float(ed.get("speed", 0.0))

		if local_player != null and eid == local_player.entity_id:
			local_player.reconcile_from_snapshot(pos, yaw, last_processed_seq)
		elif _remote_players.has(eid):
			var rp: RemotePlayer = _remote_players[eid]
			rp.push_snapshot(pos, yaw, spd, now_ms)


func clear_entities() -> void:
	if local_player != null:
		local_player.queue_free()
		local_player = null
	for rp in _remote_players.values():
		rp.queue_free()
	_remote_players.clear()
	if _preview_camera != null:
		_preview_camera.current = true
	_emit_player_count()


func _emit_player_count() -> void:
	var count: int = _remote_players.size() + (1 if local_player != null else 0)
	player_count_changed.emit(count)


func _build_environment() -> void:
	var sky_mat := ProceduralSkyMaterial.new()
	sky_mat.sky_top_color = Color(0.22, 0.48, 0.82)
	sky_mat.sky_horizon_color = Color(0.68, 0.82, 0.94)
	sky_mat.ground_bottom_color = Color(0.18, 0.24, 0.16)
	sky_mat.ground_horizon_color = Color(0.54, 0.65, 0.56)

	var sky := Sky.new()
	sky.sky_material = sky_mat

	var env := Environment.new()
	env.background_mode = Environment.BG_SKY
	env.sky = sky
	env.ambient_light_source = Environment.AMBIENT_SOURCE_SKY
	env.ambient_light_energy = 0.75
	env.tonemap_mode = Environment.TONE_MAPPER_FILMIC

	var world_env := WorldEnvironment.new()
	world_env.name = "WorldEnvironment"
	world_env.environment = env
	add_child(world_env)

	var sun := DirectionalLight3D.new()
	sun.name = "SunLight"
	sun.rotation_degrees = Vector3(-48.0, 35.0, 0.0)
	sun.light_energy = 1.15
	sun.light_color = Color(1.0, 0.96, 0.88)
	sun.shadow_enabled = true
	add_child(sun)


func _build_ground() -> void:
	var ground := MeshInstance3D.new()
	ground.name = "StarterGround"
	var plane := PlaneMesh.new()
	plane.size = Vector2(200.0, 200.0)
	ground.mesh = plane

	# Subtle 4x4 meadow tile texture so speed and distance are easy to read
	var img := Image.create(64, 64, false, Image.FORMAT_RGB8)
	var c1 := Color(0.27, 0.47, 0.24)
	var c2 := Color(0.24, 0.43, 0.21)
	for y in range(64):
		for x in range(64):
			var tile: bool = ((x / 32) + (y / 32)) % 2 == 0
			img.set_pixel(x, y, c1 if tile else c2)
	var tex := ImageTexture.create_from_image(img)

	var mat := StandardMaterial3D.new()
	mat.albedo_texture = tex
	mat.uv1_scale = Vector3(25.0, 25.0, 1.0)
	mat.roughness = 0.95
	mat.texture_filter = BaseMaterial3D.TEXTURE_FILTER_NEAREST
	ground.material_override = mat
	add_child(ground)


func _build_props() -> void:
	var props_root := Node3D.new()
	props_root.name = "Props"
	add_child(props_root)

	var stone_mat := StandardMaterial3D.new()
	stone_mat.albedo_color = Color(0.56, 0.56, 0.54)
	stone_mat.roughness = 0.9

	var wood_mat := StandardMaterial3D.new()
	wood_mat.albedo_color = Color(0.38, 0.25, 0.14)
	wood_mat.roughness = 0.9

	var foliage_mat := StandardMaterial3D.new()
	foliage_mat.albedo_color = Color(0.14, 0.36, 0.18)
	foliage_mat.roughness = 0.85

	var rune_mat := StandardMaterial3D.new()
	rune_mat.albedo_color = Color(0.42, 0.62, 0.85)
	rune_mat.emission_enabled = true
	rune_mat.emission = Color(0.22, 0.46, 0.80)
	rune_mat.emission_energy_multiplier = 0.8

	# Central spawn plaza disc at (0, 0, 0)
	var plaza := MeshInstance3D.new()
	var plaza_mesh := CylinderMesh.new()
	plaza_mesh.top_radius = 6.5
	plaza_mesh.bottom_radius = 7.0
	plaza_mesh.height = 0.08
	plaza.mesh = plaza_mesh
	plaza.material_override = stone_mat
	plaza.position = Vector3(0.0, 0.02, 0.0)
	props_root.add_child(plaza)

	# North-pointing compass obelisk at (0, 0, -14) to orient -Z
	var obelisk := MeshInstance3D.new()
	var ob_mesh := BoxMesh.new()
	ob_mesh.size = Vector3(1.2, 4.2, 1.2)
	obelisk.mesh = ob_mesh
	obelisk.material_override = stone_mat
	obelisk.position = Vector3(0.0, 2.1, -14.0)
	props_root.add_child(obelisk)

	var north_crystal := MeshInstance3D.new()
	var crys_mesh := SphereMesh.new()
	crys_mesh.radius = 0.42
	north_crystal.mesh = crys_mesh
	north_crystal.material_override = rune_mat
	north_crystal.position = Vector3(0.0, 4.8, -14.0)
	props_root.add_child(north_crystal)

	# Stylized pine trees scattered around the starter clearing
	var tree_positions: Array[Vector3] = [
		Vector3(-14.0, 0.0, -10.0),
		Vector3(-22.0, 0.0, -24.0),
		Vector3(16.0, 0.0, -12.0),
		Vector3(26.0, 0.0, -28.0),
		Vector3(-18.0, 0.0, 14.0),
		Vector3(18.0, 0.0, 18.0),
		Vector3(-35.0, 0.0, 6.0),
		Vector3(34.0, 0.0, -4.0),
		Vector3(-10.0, 0.0, -34.0),
		Vector3(12.0, 0.0, 34.0),
		Vector3(-48.0, 0.0, -42.0),
		Vector3(46.0, 0.0, 44.0),
	]
	for tpos in tree_positions:
		var tree := Node3D.new()
		tree.position = tpos

		var trunk := MeshInstance3D.new()
		var trunk_mesh := CylinderMesh.new()
		trunk_mesh.top_radius = 0.25
		trunk_mesh.bottom_radius = 0.38
		trunk_mesh.height = 2.6
		trunk.mesh = trunk_mesh
		trunk.material_override = wood_mat
		trunk.position = Vector3(0.0, 1.3, 0.0)
		tree.add_child(trunk)

		var crown := MeshInstance3D.new()
		var crown_mesh := CylinderMesh.new()
		crown_mesh.top_radius = 0.05
		crown_mesh.bottom_radius = 1.9
		crown_mesh.height = 4.2
		crown.mesh = crown_mesh
		crown.material_override = foliage_mat
		crown.position = Vector3(0.0, 4.1, 0.0)
		tree.add_child(crown)

		props_root.add_child(tree)

	# Perimeter boundary pillars along x = +/-100, z = +/-100 (every 25m)
	var pillar_mesh := BoxMesh.new()
	pillar_mesh.size = Vector3(1.1, 3.2, 1.1)
	for coord in range(-100, 101, 25):
		var edge_points: Array[Vector3] = [
			Vector3(float(coord), 1.6, -100.0),
			Vector3(float(coord), 1.6, 100.0),
		]
		if coord > -100 and coord < 100:
			edge_points.append(Vector3(-100.0, 1.6, float(coord)))
			edge_points.append(Vector3(100.0, 1.6, float(coord)))
		for pt in edge_points:
			var pillar := MeshInstance3D.new()
			pillar.mesh = pillar_mesh
			pillar.material_override = stone_mat
			pillar.position = pt
			props_root.add_child(pillar)


func _build_preview_camera() -> void:
	_preview_camera = Camera3D.new()
	_preview_camera.name = "LoginPreviewCamera"
	_preview_camera.position = Vector3(0.0, 10.0, 16.0)
	_preview_camera.look_at_from_position(Vector3(0.0, 10.0, 16.0), Vector3(0.0, 1.0, -4.0), Vector3.UP)
	_preview_camera.current = true
	add_child(_preview_camera)
