class_name StarterZone
extends Node3D

## Starter Zone (zone_id = 1): 200m x 200m flat ground plane at y = 0.0
## with stylized fantasy camp/props, NPCs, targeting, floating combat text, and entity management.

signal local_move_input(seq: int, forward: int, strafe: int, turn: int, yaw: float, run: bool)
signal local_run_mode_changed(is_running: bool)
signal player_count_changed(count: int)
signal target_selected(entity_id: int)
signal target_info_updated(info: Dictionary)
signal local_stats_updated(stats: Dictionary)
signal ability_requested(ability_id: String)

const TAB_TARGET_RANGE: float = 35.0

var local_player: LocalPlayer = null
var selected_target_id: int = 0

var _entities: Dictionary = {} # entity_id (int) -> RemotePlayer (other players & NPCs)
var _entities_root: Node3D
var _fx_root: Node3D
var _preview_camera: Camera3D
var _active_bolts: Array[Dictionary] = []


func _ready() -> void:
	_entities_root = Node3D.new()
	_entities_root.name = "Entities"
	add_child(_entities_root)

	_fx_root = Node3D.new()
	_fx_root.name = "CombatFX"
	add_child(_fx_root)

	_build_environment()
	_build_ground()
	_build_props()
	_build_preview_camera()


func _process(delta: float) -> void:
	if not _active_bolts.is_empty():
		var remaining: Array[Dictionary] = []
		for b in _active_bolts:
			b["elapsed"] = float(b["elapsed"]) + delta
			var t: float = clampf(float(b["elapsed"]) / float(b["duration"]), 0.0, 1.0)
			var node: Node3D = b["node"]
			if is_instance_valid(node):
				var from_p: Vector3 = b["from"]
				var to_p: Vector3 = b["to"]
				node.position = from_p.lerp(to_p, t)
				if t >= 1.0:
					node.queue_free()
				else:
					remaining.append(b)
		_active_bolts = remaining

	if selected_target_id > 0:
		_emit_target_info()


func set_input_blocked(blocked: bool) -> void:
	if local_player != null:
		local_player.input_blocked = blocked


func get_local_position() -> Vector3:
	if local_player != null:
		return local_player.get_sim_position()
	return Vector3.ZERO


func get_selected_target_id() -> int:
	return selected_target_id


func spawn_local_player(
	entity_id: int,
	display_name: String,
	pos: Vector3,
	yaw: float,
	stats: Dictionary = {}
) -> void:
	clear_entities()
	local_player = LocalPlayer.new()
	local_player.name = "LocalPlayer_%d" % entity_id
	local_player.setup(entity_id, display_name, pos, yaw, stats)
	local_player.move_input_ready.connect(
		func(seq: int, fwd: int, strf: int, turn: int, y: float, run: bool) -> void:
			local_move_input.emit(seq, fwd, strf, turn, y, run)
	)
	local_player.run_mode_changed.connect(
		func(is_running: bool) -> void:
			local_run_mode_changed.emit(is_running)
	)
	local_player.world_clicked.connect(_on_world_clicked)
	local_player.tab_target_requested.connect(tab_target_next)
	local_player.clear_target_requested.connect(func() -> void: select_target(0))
	local_player.ability_requested.connect(func(aid: String) -> void: ability_requested.emit(aid))
	_entities_root.add_child(local_player)
	if _preview_camera != null:
		_preview_camera.current = false
	_emit_player_count()
	_emit_local_stats()


func spawn_remote_entity(
	entity_id: int,
	kind: String,
	archetype: String,
	display_name: String,
	pos: Vector3,
	yaw: float,
	stats: Dictionary = {}
) -> void:
	if local_player != null and local_player.entity_id == entity_id:
		return
	if _entities.has(entity_id):
		var existing: RemotePlayer = _entities[entity_id]
		existing.update_combat_state(
			int(stats.get("hp", existing.hp)),
			int(stats.get("max_hp", existing.max_hp)),
			str(stats.get("state", existing.state)),
			existing.target_id
		)
		return
	var rp := RemotePlayer.new()
	rp.name = "%s_%d" % ["NPC" if kind == "npc" else "RemotePlayer", entity_id]
	rp.setup(entity_id, display_name, pos, yaw, kind, archetype, stats)
	_entities_root.add_child(rp)
	_entities[entity_id] = rp
	_emit_player_count()


func despawn_entity(entity_id: int) -> Dictionary:
	if not _entities.has(entity_id):
		return {}
	var rp: RemotePlayer = _entities[entity_id]
	var result: Dictionary = {"name": rp.display_name, "kind": rp.kind}
	if selected_target_id == entity_id:
		select_target(0, false)
	_entities.erase(entity_id)
	rp.queue_free()
	_emit_player_count()
	return result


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
		var hp: int = int(ed.get("hp", Protocol.PLAYER_BASE_MAX_HP))
		var max_hp: int = int(ed.get("max_hp", Protocol.PLAYER_BASE_MAX_HP))
		var st: String = str(ed.get("state", "alive"))
		var tid_var: Variant = ed.get("target_id", null)
		var tid: int = 0 if tid_var == null else int(tid_var)

		if local_player != null and eid == local_player.entity_id:
			local_player.update_combat_state(hp, max_hp, st)
			local_player.reconcile_from_snapshot(pos, yaw, last_processed_seq)
			_emit_local_stats()
		elif _entities.has(eid):
			var rp: RemotePlayer = _entities[eid]
			rp.push_snapshot(pos, yaw, spd, now_ms)
			rp.update_combat_state(hp, max_hp, st, tid)

	if selected_target_id > 0:
		_emit_target_info()


func apply_progression_update(entity_id: int, level: int, xp: int, xp_to_next: int, max_hp: int, leveled_up: bool) -> void:
	if local_player == null or local_player.entity_id != entity_id:
		return
	local_player.update_progression(level, xp, xp_to_next, max_hp, leveled_up)
	_emit_local_stats()
	if leveled_up:
		_spawn_floating_text(
			"LEVEL %d!" % level,
			Color(1.0, 0.88, 0.28),
			local_player.get_overhead_pos() + Vector3(0.0, 0.35, 0.0),
			48,
			1.6
		)
		local_player.play_hit_flash(true)


func handle_combat_event(ev: Dictionary) -> void:
	var source_id: int = int(ev.get("source_id", 0))
	var target_id: int = int(ev.get("target_id", 0))
	var ability_id: String = str(ev.get("ability_id", ""))
	var kind: String = str(ev.get("kind", ""))
	var amount: int = int(ev.get("amount", 0))
	var target_hp: int = int(ev.get("target_hp", 0))
	var target_max_hp: int = int(ev.get("target_max_hp", 100))

	# Play caster lunge / bolt FX
	if kind == "damage":
		_play_attack_lunge(source_id)
		if ability_id == Protocol.ABILITY_ARCANE_BOLT:
			var from_pos: Vector3 = _get_entity_center(source_id)
			var to_pos: Vector3 = _get_entity_center(target_id)
			if from_pos != Vector3.ZERO or to_pos != Vector3.ZERO:
				_spawn_arcane_bolt(from_pos, to_pos)

	# Update target visuals + floating combat text
	var overhead: Vector3 = _get_entity_overhead(target_id)
	var is_local_target: bool = local_player != null and target_id == local_player.entity_id
	var is_local_source: bool = local_player != null and source_id == local_player.entity_id

	match kind:
		"damage":
			_play_hit_flash(target_id, false)
			var col: Color = Color(1.0, 0.30, 0.28) if is_local_target else (Color(1.0, 0.92, 0.36) if is_local_source else Color(1.0, 0.65, 0.35))
			_spawn_floating_text("-%d" % amount, col, overhead, 42 if (is_local_source or is_local_target) else 34)
		"heal":
			_play_hit_flash(target_id, true)
			_spawn_floating_text("+%d" % amount, Color(0.32, 0.98, 0.45), overhead, 40)
		"death":
			if is_local_target:
				local_player.update_combat_state(0, target_max_hp, "dead")
				_emit_local_stats()
			elif _entities.has(target_id):
				var rp: RemotePlayer = _entities[target_id]
				rp.update_combat_state(0, target_max_hp, "dead", 0)
			_spawn_floating_text("DEFEATED", Color(0.95, 0.32, 0.32), overhead + Vector3(0.0, 0.25, 0.0), 38, 1.4)
		"respawn":
			if is_local_target:
				local_player.update_combat_state(target_hp, target_max_hp, "alive")
				_emit_local_stats()
			elif _entities.has(target_id):
				var rp: RemotePlayer = _entities[target_id]
				rp.update_combat_state(target_hp, target_max_hp, "alive", 0)
			_spawn_floating_text("RESPAWNED", Color(0.55, 0.90, 1.0), overhead + Vector3(0.0, 0.25, 0.0), 34, 1.25)

	if selected_target_id == target_id:
		_emit_target_info()


func select_target(entity_id: int, notify_server: bool = true) -> void:
	var clean_id: int = entity_id if _entities.has(entity_id) else 0
	if selected_target_id == clean_id and clean_id != 0:
		_emit_target_info()
		return
	if selected_target_id > 0 and _entities.has(selected_target_id):
		(_entities[selected_target_id] as RemotePlayer).set_targeted(false)
	selected_target_id = clean_id
	if selected_target_id > 0 and _entities.has(selected_target_id):
		(_entities[selected_target_id] as RemotePlayer).set_targeted(true)
	if notify_server:
		target_selected.emit(selected_target_id)
	_emit_target_info()


func tab_target_next() -> void:
	if local_player == null:
		return
	var local_pos: Vector3 = local_player.get_sim_position()
	var candidates: Array[Dictionary] = []
	for eid in _entities.keys():
		var rp: RemotePlayer = _entities[eid]
		if rp.kind != "npc" or rp.state != "alive":
			continue
		var dist: float = Protocol.planar_distance(local_pos, rp.position)
		if dist <= TAB_TARGET_RANGE:
			candidates.append({"entity_id": int(eid), "distance": dist})
	var next_id: int = pick_next_tab_target(candidates, selected_target_id)
	select_target(next_id)


## Pure helper for Tab-target cycling (unit-tested headless).
static func pick_next_tab_target(candidates: Array, current_target_id: int) -> int:
	if candidates.is_empty():
		return 0
	var sorted: Array = candidates.duplicate()
	sorted.sort_custom(
		func(a: Dictionary, b: Dictionary) -> bool:
			var da: float = float(a["distance"])
			var db: float = float(b["distance"])
			if absf(da - db) > 0.001:
				return da < db
			return int(a["entity_id"]) < int(b["entity_id"])
	)
	for i in range(sorted.size()):
		if int(sorted[i]["entity_id"]) == current_target_id:
			return int(sorted[(i + 1) % sorted.size()]["entity_id"])
	return int(sorted[0]["entity_id"])


func get_entity_name(entity_id: int) -> String:
	if local_player != null and local_player.entity_id == entity_id:
		return local_player.display_name
	if _entities.has(entity_id):
		return (_entities[entity_id] as RemotePlayer).display_name
	return "Entity #%d" % entity_id


func clear_entities() -> void:
	selected_target_id = 0
	if local_player != null:
		local_player.queue_free()
		local_player = null
	for rp in _entities.values():
		rp.queue_free()
	_entities.clear()
	for b in _active_bolts:
		var node: Node3D = b["node"]
		if is_instance_valid(node):
			node.queue_free()
	_active_bolts.clear()
	if _preview_camera != null:
		_preview_camera.current = true
	_emit_player_count()
	target_info_updated.emit({})


func _on_world_clicked(screen_pos: Vector2) -> void:
	if local_player == null:
		return
	var cam: Camera3D = local_player.get_camera()
	if cam == null:
		return
	var from_p: Vector3 = cam.project_ray_origin(screen_pos)
	var to_p: Vector3 = from_p + cam.project_ray_normal(screen_pos) * 120.0
	var space: PhysicsDirectSpaceState3D = get_world_3d().direct_space_state
	var query := PhysicsRayQueryParameters3D.create(from_p, to_p)
	query.collide_with_bodies = true
	query.collide_with_areas = false
	var hit: Dictionary = space.intersect_ray(query)
	if not hit.is_empty():
		var collider: Object = hit.get("collider")
		if collider != null and collider.has_meta("entity_id"):
			select_target(int(collider.get_meta("entity_id")))
			return
	# Clicking empty ground clears target
	select_target(0)


func _emit_player_count() -> void:
	var count: int = 1 if local_player != null else 0
	for rp in _entities.values():
		if (rp as RemotePlayer).kind == "player":
			count += 1
	player_count_changed.emit(count)


func _emit_local_stats() -> void:
	if local_player == null:
		return
	local_stats_updated.emit({
		"name": local_player.display_name,
		"level": local_player.level,
		"hp": local_player.hp,
		"max_hp": local_player.max_hp,
		"xp": local_player.xp,
		"xp_to_next": local_player.xp_to_next,
		"state": local_player.state,
	})


func _emit_target_info() -> void:
	if selected_target_id <= 0 or not _entities.has(selected_target_id):
		target_info_updated.emit({})
		return
	var rp: RemotePlayer = _entities[selected_target_id]
	target_info_updated.emit(rp.to_target_info(get_local_position()))


func _get_entity_overhead(entity_id: int) -> Vector3:
	if local_player != null and local_player.entity_id == entity_id:
		return local_player.get_overhead_pos()
	if _entities.has(entity_id):
		return (_entities[entity_id] as RemotePlayer).get_overhead_pos()
	return Vector3(0.0, 2.0, 0.0)


func _get_entity_center(entity_id: int) -> Vector3:
	if local_player != null and local_player.entity_id == entity_id:
		return local_player.position + Vector3(0.0, 1.15, 0.0)
	if _entities.has(entity_id):
		return (_entities[entity_id] as RemotePlayer).position + Vector3(0.0, 0.9, 0.0)
	return Vector3.ZERO


func _play_hit_flash(entity_id: int, is_heal: bool) -> void:
	if local_player != null and local_player.entity_id == entity_id:
		local_player.play_hit_flash(is_heal)
	elif _entities.has(entity_id):
		(_entities[entity_id] as RemotePlayer).play_hit_flash(is_heal)


func _play_attack_lunge(entity_id: int) -> void:
	if local_player != null and local_player.entity_id == entity_id:
		local_player.play_attack_lunge()
	elif _entities.has(entity_id):
		(_entities[entity_id] as RemotePlayer).play_attack_lunge()


func _spawn_floating_text(text: String, color: Color, world_pos: Vector3, font_size: int = 40, duration: float = 1.15) -> void:
	if _fx_root == null:
		return
	var ft := FloatingCombatText.new()
	ft.setup(text, color, world_pos, font_size, duration)
	_fx_root.add_child(ft)


func _spawn_arcane_bolt(from_pos: Vector3, to_pos: Vector3) -> void:
	if _fx_root == null:
		return
	var orb := MeshInstance3D.new()
	var sphere := SphereMesh.new()
	sphere.radius = 0.22
	sphere.height = 0.44
	orb.mesh = sphere
	var mat := StandardMaterial3D.new()
	mat.albedo_color = Color(0.55, 0.80, 1.0)
	mat.emission_enabled = true
	mat.emission = Color(0.35, 0.65, 1.0)
	mat.emission_energy_multiplier = 2.2
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	orb.material_override = mat
	orb.position = from_pos
	_fx_root.add_child(orb)
	_active_bolts.append({
		"node": orb,
		"from": from_pos,
		"to": to_pos,
		"elapsed": 0.0,
		"duration": 0.22,
	})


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
	env.ambient_light_energy = 0.78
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

	var dark_stone_mat := StandardMaterial3D.new()
	dark_stone_mat.albedo_color = Color(0.42, 0.43, 0.44)
	dark_stone_mat.roughness = 0.92

	var wood_mat := StandardMaterial3D.new()
	wood_mat.albedo_color = Color(0.38, 0.25, 0.14)
	wood_mat.roughness = 0.9

	var foliage_mat := StandardMaterial3D.new()
	foliage_mat.albedo_color = Color(0.14, 0.36, 0.18)
	foliage_mat.roughness = 0.85

	var banner_mat := StandardMaterial3D.new()
	banner_mat.albedo_color = Color(0.18, 0.38, 0.72)
	banner_mat.roughness = 0.8

	var rune_mat := StandardMaterial3D.new()
	rune_mat.albedo_color = Color(0.42, 0.62, 0.85)
	rune_mat.emission_enabled = true
	rune_mat.emission = Color(0.22, 0.46, 0.80)
	rune_mat.emission_energy_multiplier = 0.8

	var ember_mat := StandardMaterial3D.new()
	ember_mat.albedo_color = Color(1.0, 0.52, 0.14)
	ember_mat.emission_enabled = true
	ember_mat.emission = Color(1.0, 0.45, 0.10)
	ember_mat.emission_energy_multiplier = 2.0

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

	# Campfire at (-5.5, 0, -4.5) with warm glow
	var fire_pos := Vector3(-5.5, 0.0, -4.5)
	var fire_ring := MeshInstance3D.new()
	var fr_mesh := TorusMesh.new()
	fr_mesh.inner_radius = 0.55
	fr_mesh.outer_radius = 0.82
	fire_ring.mesh = fr_mesh
	fire_ring.material_override = dark_stone_mat
	fire_ring.position = fire_pos + Vector3(0.0, 0.12, 0.0)
	props_root.add_child(fire_ring)

	var embers := MeshInstance3D.new()
	var emb_mesh := SphereMesh.new()
	emb_mesh.radius = 0.36
	emb_mesh.height = 0.45
	embers.mesh = emb_mesh
	embers.material_override = ember_mat
	embers.position = fire_pos + Vector3(0.0, 0.20, 0.0)
	props_root.add_child(embers)

	var fire_light := OmniLight3D.new()
	fire_light.light_color = Color(1.0, 0.62, 0.25)
	fire_light.light_energy = 1.6
	fire_light.omni_range = 10.0
	fire_light.position = fire_pos + Vector3(0.0, 1.1, 0.0)
	props_root.add_child(fire_light)

	# Camp banners flanking the north path toward the obelisk
	for bx in [-3.2, 3.2]:
		var pole := MeshInstance3D.new()
		var pole_mesh := CylinderMesh.new()
		pole_mesh.top_radius = 0.07
		pole_mesh.bottom_radius = 0.09
		pole_mesh.height = 3.8
		pole.mesh = pole_mesh
		pole.material_override = wood_mat
		pole.position = Vector3(bx, 1.9, -7.2)
		props_root.add_child(pole)

		var cloth := MeshInstance3D.new()
		var cloth_mesh := BoxMesh.new()
		cloth_mesh.size = Vector3(0.95, 1.5, 0.06)
		cloth.mesh = cloth_mesh
		cloth.material_override = banner_mat
		cloth.position = Vector3(bx + (0.45 if bx < 0.0 else -0.45), 2.85, -7.2)
		props_root.add_child(cloth)

	# Stone stepping stones leading toward Training Dummy (8, 0, -8)
	for step_p in [Vector3(4.2, 0.02, -4.2), Vector3(6.0, 0.02, -6.0)]:
		var slab := MeshInstance3D.new()
		var slab_mesh := CylinderMesh.new()
		slab_mesh.top_radius = 0.9
		slab_mesh.bottom_radius = 1.0
		slab_mesh.height = 0.05
		slab.mesh = slab_mesh
		slab.material_override = stone_mat
		slab.position = step_p
		props_root.add_child(slab)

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

	# Mossy boulder clusters around the meadow (clear of NPC spawns)
	var rock_positions: Array[Vector3] = [
		Vector3(-12.0, 0.55, -6.0),
		Vector3(13.0, 0.65, -4.0),
		Vector3(-16.0, 0.70, 20.0),
		Vector3(24.0, 0.80, 12.0),
		Vector3(-30.0, 0.90, -14.0),
		Vector3(28.0, 0.75, -16.0),
	]
	for rpos in rock_positions:
		var rock := MeshInstance3D.new()
		var rmesh := SphereMesh.new()
		rmesh.radius = 1.15
		rmesh.height = 1.35
		rmesh.radial_segments = 8
		rmesh.rings = 4
		rock.mesh = rmesh
		rock.material_override = dark_stone_mat
		rock.position = rpos
		rock.scale = Vector3(1.2, 0.75, 1.0)
		props_root.add_child(rock)

	# Stylized pine trees scattered around the starter clearing
	var tree_positions: Array[Vector3] = [
		Vector3(-14.0, 0.0, -10.0),
		Vector3(-25.0, 0.0, -26.0),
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
		Vector3(-40.0, 0.0, 32.0),
		Vector3(40.0, 0.0, -36.0),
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
