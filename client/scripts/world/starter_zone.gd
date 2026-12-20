class_name StarterZone
extends Node3D

## Starter Zone (zone_id = 1): 200m x 200m sculpted alpine valley rendered with
## MIT Terrain3D v1.1.0-stable from the shared ADR-0007 zone_1_heightmap.r16,
## 4 CC0 1K PBR terrain materials (Grass / Cliff Rock / Dirt Path / Riverbed),
## Forward+ PhysicalSky & shadows, animated pond water, instanced wind-swaying
## grass, CC0 fantasy camp/nature props, NPCs, targeting, and combat FX.

signal local_move_input(seq: int, forward: int, strafe: int, turn: int, yaw: float, run: bool)
signal local_run_mode_changed(is_running: bool)
signal player_count_changed(count: int)
signal target_selected(entity_id: int)
signal target_info_updated(info: Dictionary)
signal local_stats_updated(stats: Dictionary)
signal ability_requested(ability_id: String)

const TAB_TARGET_RANGE: float = 35.0
const TERRAIN_GRID_RES: int = 128
const GRASS_TUFT_COUNT: int = 3600

# Keep trees/rocks clear of starter NPC spawn points (wolf/boar/dummy homes).
const NPC_CLEAR_ZONES := [
	Vector2(6.5, -5.0),
	Vector2(22.0, -18.0),
	Vector2(30.0, -12.0),
	Vector2(-24.0, -20.0),
	Vector2(-28.0, 18.0),
	Vector2(18.0, 26.0),
]

var local_player: LocalPlayer = null
var selected_target_id: int = 0
var terrain: TerrainSampler = null

var _entities: Dictionary = {} # entity_id (int) -> RemotePlayer (other players & NPCs)
var _entities_root: Node3D
var _fx_root: Node3D
var _preview_camera: Camera3D
var _lobby_preview_avatar: PlayerAvatar = null
var _lobby_preview_yaw: float = 0.0
var _campfire_light: OmniLight3D
var _campfire_time: float = 0.0
var _active_bolts: Array[Dictionary] = []
var _active_rings: Array[Dictionary] = []
var _model_cache: Dictionary = {}
var _terrain_3d: Node3D = null


func _ready() -> void:
	terrain = TerrainSampler.load_zone_1()

	_entities_root = Node3D.new()
	_entities_root.name = "Entities"
	add_child(_entities_root)

	_fx_root = Node3D.new()
	_fx_root.name = "CombatFX"
	add_child(_fx_root)

	_build_preview_camera()
	_build_environment()
	_build_ground()
	_build_pond()
	_build_grass()
	_build_props()


func _process(delta: float) -> void:
	if _campfire_light != null:
		_campfire_time += delta
		_campfire_light.light_energy = 2.6 + sin(_campfire_time * 7.3) * 0.28 + cos(_campfire_time * 13.1) * 0.14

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

	if not _active_rings.is_empty():
		var kept_rings: Array[Dictionary] = []
		for r in _active_rings:
			r["elapsed"] = float(r["elapsed"]) + delta
			var t: float = clampf(float(r["elapsed"]) / float(r["duration"]), 0.0, 1.0)
			var node: MeshInstance3D = r["node"]
			if is_instance_valid(node):
				var max_r: float = float(r["radius"])
				var cur_s: float = lerpf(0.25, max_r, t)
				node.scale = Vector3(cur_s, 1.0, cur_s)
				var mat: StandardMaterial3D = node.material_override as StandardMaterial3D
				if mat != null:
					mat.albedo_color.a = (1.0 - t) * 0.85
				if t >= 1.0:
					node.queue_free()
				else:
					kept_rings.append(r)
		_active_rings = kept_rings

	if _lobby_preview_avatar != null and is_instance_valid(_lobby_preview_avatar):
		_lobby_preview_yaw = Protocol.normalize_yaw(_lobby_preview_yaw + delta * 0.55)
		_lobby_preview_avatar.rotation.y = _lobby_preview_yaw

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
	hide_lobby_preview()
	clear_entities()
	local_player = LocalPlayer.new()
	local_player.name = "LocalPlayer_%d" % entity_id
	local_player.setup(entity_id, display_name, pos, yaw, stats, terrain)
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
	if _terrain_3d != null and is_instance_valid(_terrain_3d):
		var active_cam: Camera3D = get_viewport().get_camera_3d()
		if active_cam != null:
			_terrain_3d.call("set_camera", active_cam)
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
	var spawn_pos: Vector3 = pos
	if terrain != null:
		spawn_pos.y = terrain.height_at(pos.x, pos.z)
	var rp := RemotePlayer.new()
	rp.name = "%s_%d" % ["NPC" if kind == "npc" else "RemotePlayer", entity_id]
	rp.setup(entity_id, display_name, spawn_pos, yaw, kind, archetype, stats, terrain)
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
		var res_var: Variant = ed.get("resource", null)
		var max_res_var: Variant = ed.get("max_resource", null)
		var res_val: int = -1 if res_var == null else int(res_var)
		var max_res_val: int = -1 if max_res_var == null else int(max_res_var)
		var fx_var: Variant = ed.get("effects", [])

		if local_player != null and eid == local_player.entity_id:
			local_player.update_combat_state(hp, max_hp, st, res_val, max_res_val, fx_var)
			local_player.reconcile_from_snapshot(pos, yaw, last_processed_seq)
			_emit_local_stats()
		elif _entities.has(eid):
			var rp: RemotePlayer = _entities[eid]
			rp.push_snapshot(pos, yaw, spd, now_ms)
			rp.update_combat_state(hp, max_hp, st, tid, res_val, max_res_val, fx_var)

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

	if kind == "damage":
		_play_attack_lunge(source_id, ability_id)
		if ability_id in [Protocol.ABILITY_FIREBALL, Protocol.ABILITY_ARCANE_BARRAGE, Protocol.ABILITY_SMITE, Protocol.ABILITY_HOLY_BURN]:
			var from_pos: Vector3 = _get_entity_center(source_id)
			var to_pos: Vector3 = _get_entity_center(target_id)
			if from_pos != Vector3.ZERO or to_pos != Vector3.ZERO:
				_spawn_spell_bolt(from_pos, to_pos, ability_id)
		elif ability_id == Protocol.ABILITY_WHIRLWIND:
			_spawn_aoe_ring(_get_entity_ground(source_id), 5.0, Color(0.95, 0.48, 0.26))
		elif ability_id == Protocol.ABILITY_FROST_NOVA:
			_spawn_aoe_ring(_get_entity_ground(source_id), 6.0, Color(0.45, 0.88, 1.0))
	elif kind == "heal" or kind == "effect_applied":
		_play_attack_lunge(source_id, ability_id)

	var overhead: Vector3 = _get_entity_overhead(target_id)
	var is_local_target: bool = local_player != null and target_id == local_player.entity_id
	var is_local_source: bool = local_player != null and source_id == local_player.entity_id

	match kind:
		"damage":
			_play_hit_flash(target_id, false)
			var col: Color = Color(1.0, 0.30, 0.28) if is_local_target else (Color(1.0, 0.92, 0.36) if is_local_source else Color(1.0, 0.65, 0.35))
			_spawn_floating_text("-%d" % amount, col, overhead, 42 if (is_local_source or is_local_target) else 34)
		"dot_tick":
			_play_hit_flash(target_id, false)
			_spawn_floating_text("-%d" % amount, Color(1.0, 0.56, 0.20), overhead, 34)
		"heal":
			_play_hit_flash(target_id, true)
			_spawn_floating_text("+%d" % amount, Color(0.32, 0.98, 0.45), overhead, 40)
		"hot_tick":
			_play_hit_flash(target_id, true)
			_spawn_floating_text("+%d" % amount, Color(0.48, 0.98, 0.64), overhead, 34)
		"effect_applied":
			var einfo: Dictionary = Protocol.get_effect_info(ability_id)
			var ecol: Color = einfo.get("color", Color(0.80, 0.90, 1.0)) as Color
			_spawn_floating_text("+%s" % str(einfo.get("label", ability_id)), ecol, overhead + Vector3(0.0, 0.22, 0.0), 32, 1.2)
		"effect_expired":
			var einfo_exp: Dictionary = Protocol.get_effect_info(ability_id)
			_spawn_floating_text("-%s" % str(einfo_exp.get("label", ability_id)), Color(0.76, 0.80, 0.88), overhead + Vector3(0.0, 0.18, 0.0), 26, 0.95)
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
	for r in _active_rings:
		var rnode: Node3D = r["node"]
		if is_instance_valid(rnode):
			rnode.queue_free()
	_active_rings.clear()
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
		"class_id": local_player.class_id,
		"level": local_player.level,
		"hp": local_player.hp,
		"max_hp": local_player.max_hp,
		"resource_type": local_player.resource_type,
		"resource": local_player.resource,
		"max_resource": local_player.max_resource,
		"effects": local_player.effects,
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


func _play_attack_lunge(entity_id: int, ability_id: String = "") -> void:
	if local_player != null and local_player.entity_id == entity_id:
		local_player.play_attack_lunge(ability_id)
	elif _entities.has(entity_id):
		(_entities[entity_id] as RemotePlayer).play_attack_lunge(ability_id)


func _spawn_floating_text(text: String, color: Color, world_pos: Vector3, font_size: int = 40, duration: float = 1.15) -> void:
	if _fx_root == null:
		return
	var ft := FloatingCombatText.new()
	ft.setup(text, color, world_pos, font_size, duration)
	_fx_root.add_child(ft)


func _get_entity_ground(entity_id: int) -> Vector3:
	if local_player != null and local_player.entity_id == entity_id:
		return local_player.position + Vector3(0.0, 0.12, 0.0)
	if _entities.has(entity_id):
		return (_entities[entity_id] as RemotePlayer).position + Vector3(0.0, 0.12, 0.0)
	return Vector3(0.0, 0.12, 0.0)


func _spawn_spell_bolt(from_pos: Vector3, to_pos: Vector3, ability_id: String) -> void:
	if _fx_root == null:
		return
	var bolt_col: Color = Color(0.55, 0.82, 1.0)
	match ability_id:
		Protocol.ABILITY_FIREBALL:
			bolt_col = Color(1.0, 0.46, 0.18)
		Protocol.ABILITY_ARCANE_BARRAGE:
			bolt_col = Color(0.68, 0.46, 1.0)
		Protocol.ABILITY_SMITE:
			bolt_col = Color(1.0, 0.90, 0.48)
		Protocol.ABILITY_HOLY_BURN:
			bolt_col = Color(1.0, 0.68, 0.24)
	var orb := MeshInstance3D.new()
	var sphere := SphereMesh.new()
	sphere.radius = 0.24
	sphere.height = 0.48
	orb.mesh = sphere
	var mat := StandardMaterial3D.new()
	mat.albedo_color = bolt_col
	mat.emission_enabled = true
	mat.emission = bolt_col
	mat.emission_energy_multiplier = 2.6
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	orb.material_override = mat
	orb.position = from_pos
	_fx_root.add_child(orb)
	_active_bolts.append({
		"node": orb,
		"from": from_pos,
		"to": to_pos,
		"elapsed": 0.0,
		"duration": 0.24,
	})


func _spawn_aoe_ring(center: Vector3, radius: float, ring_col: Color) -> void:
	if _fx_root == null:
		return
	var ring := MeshInstance3D.new()
	var torus := TorusMesh.new()
	torus.inner_radius = 0.86
	torus.outer_radius = 1.0
	ring.mesh = torus
	var mat := StandardMaterial3D.new()
	mat.albedo_color = Color(ring_col.r, ring_col.g, ring_col.b, 0.85)
	mat.emission_enabled = true
	mat.emission = ring_col
	mat.emission_energy_multiplier = 2.2
	mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	ring.material_override = mat
	ring.position = center
	ring.scale = Vector3(0.25, 1.0, 0.25)
	_fx_root.add_child(ring)
	_active_rings.append({
		"node": ring,
		"radius": radius,
		"elapsed": 0.0,
		"duration": 0.36,
	})


func _build_environment() -> void:
	var env := Environment.new()
	var sky := Sky.new()
	var sky_mat := PhysicalSkyMaterial.new()
	sky_mat.rayleigh_coefficient = 2.0
	sky_mat.rayleigh_color = Color(0.28, 0.52, 0.88)
	sky_mat.mie_coefficient = 0.006
	sky_mat.mie_eccentricity = 0.82
	sky_mat.mie_color = Color(0.95, 0.84, 0.68)
	sky_mat.turbidity = 4.5
	sky_mat.sun_disk_scale = 1.4
	sky_mat.ground_color = Color(0.18, 0.24, 0.16)
	sky_mat.energy_multiplier = 1.05
	sky.sky_material = sky_mat

	env.background_mode = Environment.BG_SKY
	env.sky = sky
	env.ambient_light_source = Environment.AMBIENT_SOURCE_SKY
	env.ambient_light_energy = 0.78
	env.tonemap_mode = Environment.TONE_MAPPER_ACES
	env.tonemap_exposure = 1.02
	env.ssao_enabled = true
	env.ssao_radius = 1.2
	env.ssao_intensity = 1.15
	env.fog_enabled = true
	env.fog_mode = Environment.FOG_MODE_EXPONENTIAL
	env.fog_light_color = Color(0.76, 0.82, 0.88)
	env.fog_light_energy = 0.90
	env.fog_density = 0.0028
	env.fog_aerial_perspective = 0.45
	env.fog_sky_affect = 0.22
	env.glow_enabled = true
	env.glow_intensity = 0.28
	env.glow_bloom = 0.06
	env.glow_hdr_threshold = 1.15

	var world_env := WorldEnvironment.new()
	world_env.name = "WorldEnvironment"
	world_env.environment = env
	add_child(world_env)

	# Crisp late-afternoon sun casting 4-split directional valley shadows
	var sun := DirectionalLight3D.new()
	sun.name = "Sun"
	sun.rotation_degrees = Vector3(-32.0, 36.0, 0.0)
	sun.light_color = Color(1.0, 0.93, 0.82)
	sun.light_energy = 1.55
	sun.shadow_enabled = true
	sun.shadow_bias = 0.03
	sun.shadow_blur = 1.35
	sun.directional_shadow_mode = DirectionalLight3D.SHADOW_PARALLEL_4_SPLITS
	sun.directional_shadow_max_distance = 180.0
	add_child(sun)

	# Soft cool sky-bounce fill from opposite direction so shadows stay vibrant
	var fill := DirectionalLight3D.new()
	fill.name = "SkyFill"
	fill.rotation_degrees = Vector3(-22.0, -142.0, 0.0)
	fill.light_color = Color(0.65, 0.80, 1.0)
	fill.light_energy = 0.28
	fill.shadow_enabled = false
	add_child(fill)


func _build_ground() -> void:
	var using_terrain_3d: bool = _build_terrain_3d()
	_build_ground_collision_or_fallback(not using_terrain_3d)


func _build_terrain_3d() -> bool:
	if not ClassDB.class_exists(&"Terrain3D") or not terrain.has_heightmap():
		return false

	var t3d: Node3D = ClassDB.instantiate(&"Terrain3D") as Node3D
	if t3d == null:
		return false
	t3d.name = "Terrain3D"
	t3d.set("free_editor_textures", false)
	t3d.set("region_size", 256)
	t3d.set("vertex_spacing", terrain.hm_vertex_spacing)
	add_child(t3d)
	_terrain_3d = t3d
	if _preview_camera != null:
		t3d.call("set_camera", _preview_camera)

	var data: Object = t3d.get("data")
	if data == null:
		return false

	var hm_img: Image = terrain.build_heightmap_image()
	if hm_img == null:
		return false
	var images: Array[Image] = [hm_img, null, null]
	data.call("import_images", images, Vector3(terrain.hm_origin_x, 0.0, terrain.hm_origin_z), 0.0, 1.0)

	# Configure 4 CC0 1K PBR terrain materials (Grass, Cliff Rock, Dirt Path, Riverbed)
	var assets: Object = t3d.get("assets")
	if assets != null:
		var tex_list: Array = []
		var defs := [
			[0, "Grass", "res://assets/textures/terrain/grass_albedo_height.png", "res://assets/textures/terrain/grass_normal_roughness.png", 0.14],
			[1, "CliffRock", "res://assets/textures/terrain/cliff_rock_albedo_height.png", "res://assets/textures/terrain/cliff_rock_normal_roughness.png", 0.10],
			[2, "DirtPath", "res://assets/textures/terrain/dirt_path_albedo_height.png", "res://assets/textures/terrain/dirt_path_normal_roughness.png", 0.18],
			[3, "Riverbed", "res://assets/textures/terrain/riverbed_albedo_height.png", "res://assets/textures/terrain/riverbed_normal_roughness.png", 0.16],
		]
		for d in defs:
			var ta: Object = ClassDB.instantiate(&"Terrain3DTextureAsset")
			ta.set("id", int(d[0]))
			ta.set("name", str(d[1]))
			if ResourceLoader.exists(str(d[2])):
				ta.set("albedo_texture", load(str(d[2])))
			if ResourceLoader.exists(str(d[3])):
				ta.set("normal_texture", load(str(d[3])))
			ta.set("uv_scale", float(d[4]))
			tex_list.append(ta)
		assets.call("set_texture_list", tex_list)

	var mat: Object = t3d.get("material")
	if mat != null:
		mat.set("auto_shader", true)

	# Paint dirt trails, camp plaza, and sandy pond bed into Terrain3D's control map;
	# steep alpine slopes stay on auto_shader so CliffRock blends organically.
	var water_y: float = terrain.water_level
	for iz in range(-104, 105):
		var wz: float = float(iz)
		for ix in range(-104, 105):
			var wx: float = float(ix)
			var wy: float = terrain.height_at(wx, wz)
			var pos := Vector3(wx, 0.0, wz)
			if wy < water_y + 0.85:
				var st: float = clampf((water_y + 0.85 - wy) / 1.05, 0.0, 1.0)
				data.call("set_control_auto", pos, false)
				data.call("set_control_base_id", pos, 0)
				data.call("set_control_overlay_id", pos, 3)
				data.call("set_control_blend", pos, st)
			else:
				var pw: float = terrain.path_weight_at(wx, wz)
				if pw > 0.10:
					data.call("set_control_auto", pos, false)
					data.call("set_control_base_id", pos, 0)
					data.call("set_control_overlay_id", pos, 2)
					data.call("set_control_blend", pos, clampf(pw, 0.0, 1.0))

	data.call("update_maps")
	return true


func _build_ground_collision_or_fallback(render_fallback_mesh: bool) -> void:
	var res: int = TERRAIN_GRID_RES
	var vert_count: int = (res + 1) * (res + 1)
	var min_x: float = terrain.min_x
	var max_x: float = terrain.max_x
	var min_z: float = terrain.min_z
	var max_z: float = terrain.max_z
	var water_y: float = terrain.water_level

	var verts := PackedVector3Array()
	var normals := PackedVector3Array()
	var colors := PackedColorArray()
	var uvs := PackedVector2Array()
	verts.resize(vert_count)
	normals.resize(vert_count)
	colors.resize(vert_count)
	uvs.resize(vert_count)

	var idx: int = 0
	for iz in range(res + 1):
		var tz: float = float(iz) / float(res)
		var wz: float = lerpf(min_z, max_z, tz)
		for ix in range(res + 1):
			var tx: float = float(ix) / float(res)
			var wx: float = lerpf(min_x, max_x, tx)
			var wy: float = terrain.height_at(wx, wz)
			var nrm: Vector3 = terrain.normal_at(wx, wz)

			# R = dirt path + worn camp plaza
			var pw: float = terrain.path_weight_at(wx, wz)
			var camp_r: float = Vector2(wx, wz).length()
			var camp_plaza: float = 0.0
			if camp_r < 11.5:
				var ct: float = clampf((11.5 - camp_r) / 4.5, 0.0, 1.0)
				camp_plaza = ct * ct * (3.0 - 2.0 * ct) * 0.72
			var dirt_w: float = clampf(maxf(pw, camp_plaza), 0.0, 1.0)

			# G = sandy shoreline / wet pond bed
			var shore_w: float = 0.0
			if wy < water_y + 0.95:
				var st: float = clampf((water_y + 0.95 - wy) / 1.15, 0.0, 1.0)
				shore_w = st * st * (3.0 - 2.0 * st)

			# B = meadow hue tint
			var tint: float = clampf(0.5 + 0.5 * sin(wx * 0.055 + 0.4) * cos(wz * 0.055 - 0.3), 0.0, 1.0)

			verts[idx] = Vector3(wx, wy, wz)
			normals[idx] = nrm
			colors[idx] = Color(dirt_w, shore_w, tint, 1.0)
			uvs[idx] = Vector2(tx, tz)
			idx += 1

	var indices := PackedInt32Array()
	indices.resize(res * res * 6)
	var ii: int = 0
	var stride: int = res + 1
	for iz in range(res):
		for ix in range(res):
			var i00: int = iz * stride + ix
			var i10: int = i00 + 1
			var i01: int = i00 + stride
			var i11: int = i01 + 1
			indices[ii] = i00
			indices[ii + 1] = i10
			indices[ii + 2] = i11
			indices[ii + 3] = i00
			indices[ii + 4] = i11
			indices[ii + 5] = i01
			ii += 6

	var arrays := []
	arrays.resize(Mesh.ARRAY_MAX)
	arrays[Mesh.ARRAY_VERTEX] = verts
	arrays[Mesh.ARRAY_NORMAL] = normals
	arrays[Mesh.ARRAY_COLOR] = colors
	arrays[Mesh.ARRAY_TEX_UV] = uvs
	arrays[Mesh.ARRAY_INDEX] = indices

	var ground_body := StaticBody3D.new()
	ground_body.name = "Ground"
	add_child(ground_body)

	if render_fallback_mesh:
		var terrain_mesh := ArrayMesh.new()
		terrain_mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, arrays)
		var ground_mesh_inst := MeshInstance3D.new()
		ground_mesh_inst.name = "TerrainMesh"
		ground_mesh_inst.mesh = terrain_mesh
		ground_mesh_inst.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_ON

		var shader_path: String = "res://shaders/terrain_valley.gdshader"
		if ResourceLoader.exists(shader_path):
			var sh: Shader = load(shader_path) as Shader
			var smat := ShaderMaterial.new()
			smat.shader = sh
			ground_mesh_inst.material_override = smat
		else:
			var fallback_mat := StandardMaterial3D.new()
			fallback_mat.albedo_color = Color(0.28, 0.48, 0.22)
			fallback_mat.roughness = 0.90
			ground_mesh_inst.material_override = fallback_mat
		ground_body.add_child(ground_mesh_inst)

	# Build matching triangle collision shape for mouse picking & ground queries
	var faces := PackedVector3Array()
	faces.resize(indices.size())
	for k in range(indices.size()):
		faces[k] = verts[indices[k]]
	var col := CollisionShape3D.new()
	var shape := ConcavePolygonShape3D.new()
	shape.set_faces(faces)
	col.shape = shape
	ground_body.add_child(col)


func _build_pond() -> void:
	var pond := MeshInstance3D.new()
	pond.name = "ValleyPond"
	var plane := PlaneMesh.new()
	plane.size = Vector2(30.0, 30.0)
	plane.subdivide_width = 24
	plane.subdivide_depth = 24
	pond.mesh = plane
	pond.position = Vector3(-22.0, terrain.water_level, 8.0)
	pond.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF

	var shader_path: String = "res://shaders/pond_water.gdshader"
	if ResourceLoader.exists(shader_path):
		var sh: Shader = load(shader_path) as Shader
		var wmat := ShaderMaterial.new()
		wmat.shader = sh
		pond.material_override = wmat
	else:
		var wmat := StandardMaterial3D.new()
		wmat.albedo_color = Color(0.14, 0.56, 0.68, 0.80)
		wmat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
		wmat.roughness = 0.12
		pond.material_override = wmat
	add_child(pond)


func _build_grass() -> void:
	var tuft_mesh := _create_grass_tuft_mesh()
	var mm := MultiMesh.new()
	mm.transform_format = MultiMesh.TRANSFORM_3D
	mm.use_colors = true
	mm.mesh = tuft_mesh

	var rng := RandomNumberGenerator.new()
	rng.seed = 20261218

	var transforms: Array[Transform3D] = []
	var tints: Array[Color] = []
	var attempts: int = 0
	var max_attempts: int = GRASS_TUFT_COUNT * 4

	while transforms.size() < GRASS_TUFT_COUNT and attempts < max_attempts:
		attempts += 1
		var wx: float = rng.randf_range(-92.0, 92.0)
		var wz: float = rng.randf_range(-92.0, 92.0)
		if Vector2(wx, wz).length() < 11.2:
			continue
		if terrain.path_weight_at(wx, wz) > 0.25:
			continue
		var wy: float = terrain.height_at(wx, wz)
		if wy < terrain.water_level + 0.38:
			continue
		var nrm: Vector3 = terrain.normal_at(wx, wz)
		if nrm.y < 0.84:
			continue

		var rot_y: float = rng.randf_range(0.0, TAU)
		var sx: float = rng.randf_range(0.75, 1.35)
		var sy: float = rng.randf_range(0.70, 1.40)
		var basis := Basis(Vector3.UP, rot_y).scaled(Vector3(sx, sy, sx))
		transforms.append(Transform3D(basis, Vector3(wx, wy - 0.03, wz)))

		var warm: float = rng.randf_range(-0.08, 0.08)
		tints.append(Color(0.95 + warm, 1.0 + warm * 0.5, 0.90 - warm * 0.5, 1.0))

	mm.instance_count = transforms.size()
	for i in range(transforms.size()):
		mm.set_instance_transform(i, transforms[i])
		mm.set_instance_color(i, tints[i])

	var mmi := MultiMeshInstance3D.new()
	mmi.name = "StylizedGrass"
	mmi.multimesh = mm
	mmi.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF

	var shader_path: String = "res://shaders/stylized_grass.gdshader"
	if ResourceLoader.exists(shader_path):
		var sh: Shader = load(shader_path) as Shader
		var gmat := ShaderMaterial.new()
		gmat.shader = sh
		mmi.material_override = gmat
	else:
		var gmat := StandardMaterial3D.new()
		gmat.albedo_color = Color(0.28, 0.58, 0.22)
		gmat.cull_mode = BaseMaterial3D.CULL_DISABLED
		mmi.material_override = gmat
	add_child(mmi)


func _create_grass_tuft_mesh() -> ArrayMesh:
	var st := SurfaceTool.new()
	st.begin(Mesh.PRIMITIVE_TRIANGLES)

	# Three crossed tapered blades per tuft for lush volume from every camera angle
	var angles := [0.0, PI / 3.0, 2.0 * PI / 3.0]
	for ang in angles:
		var dx: float = cos(ang) * 0.16
		var dz: float = sin(ang) * 0.16
		var lean_x: float = -sin(ang) * 0.05
		var lean_z: float = cos(ang) * 0.05
		var h: float = 0.52

		var b0 := Vector3(-dx, 0.0, -dz)
		var b1 := Vector3(dx, 0.0, dz)
		var tip := Vector3(lean_x, h, lean_z)
		var nrm := Vector3(0.0, 1.0, 0.0)

		st.set_normal(nrm)
		st.set_uv(Vector2(0.0, 1.0))
		st.add_vertex(b0)

		st.set_normal(nrm)
		st.set_uv(Vector2(1.0, 1.0))
		st.add_vertex(b1)

		st.set_normal(nrm)
		st.set_uv(Vector2(0.5, 0.0))
		st.add_vertex(tip)

	return st.commit()


func _build_props() -> void:
	var props := Node3D.new()
	props.name = "Props"
	add_child(props)

	# --- Starter Camp Clearing ---
	_place_model(props, "res://assets/models/props/campfire.glb", Vector2(0.0, -4.2), 0.65, 0.4, 0.02)
	_campfire_light = OmniLight3D.new()
	_campfire_light.name = "CampfireLight"
	_campfire_light.position = Vector3(0.0, terrain.height_at(0.0, -4.2) + 1.15, -4.2)
	_campfire_light.light_color = Color(1.0, 0.62, 0.28)
	_campfire_light.light_energy = 2.6
	_campfire_light.omni_range = 16.0
	_campfire_light.shadow_enabled = false
	props.add_child(_campfire_light)

	# Camp log benches around the fire
	_place_model(props, "res://assets/models/props/wood_log.glb", Vector2(-2.7, -3.5), 0.44, 1.25, 0.03)
	_place_model(props, "res://assets/models/props/wood_log.glb", Vector2(2.6, -4.8), 0.44, -1.15, 0.03)

	# Adventurer tents
	_place_model(props, "res://assets/models/props/tent.glb", Vector2(-7.5, -6.2), 0.24, 0.65, 0.05)
	_place_model(props, "res://assets/models/props/tent.glb", Vector2(7.8, -5.8), 0.24, -0.75, 0.05)

	# Supply barrels & crates near tents
	_place_model(props, "res://assets/models/props/barrel.glb", Vector2(-4.8, -7.2), 0.92, 0.2, 0.02)
	_place_model(props, "res://assets/models/props/barrel.glb", Vector2(-5.5, -8.1), 0.85, 1.4, 0.02)
	_place_model(props, "res://assets/models/props/crate.glb", Vector2(-4.1, -8.0), 5.2, 0.5, 0.02)
	_place_model(props, "res://assets/models/props/crate.glb", Vector2(5.2, -7.8), 5.5, -0.35, 0.02)
	_place_model(props, "res://assets/models/props/barrel.glb", Vector2(6.3, -8.4), 0.90, 0.9, 0.02)

	# Trailhead banners flanking the camp exits
	_place_model(props, "res://assets/models/props/banner.glb", Vector2(-2.6, -12.2), 2.8, 0.15, 0.02)
	_place_model(props, "res://assets/models/props/banner.glb", Vector2(2.6, -12.2), 2.8, -0.15, 0.02)
	_place_model(props, "res://assets/models/props/banner.glb", Vector2(12.2, -2.5), 2.6, -1.45, 0.02)

	# Lakeside wooden dock extending from east shore into the pond
	var dock_x: float = -15.2
	var dock_z: float = 6.2
	var dock_y: float = terrain.water_level + 0.25
	_place_model_at_y(props, "res://assets/models/props/pond_dock.glb", Vector3(dock_x, dock_y, dock_z), 0.26, 1.35)

	# --- Valley Forest, Bushes, Wildflowers & Boulders ---
	var rng := RandomNumberGenerator.new()
	rng.seed = 42031

	var tree_models := [
		"res://assets/models/nature/big_tree.glb",
		"res://assets/models/nature/big_tree_2.glb",
		"res://assets/models/nature/tree.glb",
		"res://assets/models/nature/small_tree.glb",
	]
	var bush_models := [
		"res://assets/models/nature/big_bush.glb",
		"res://assets/models/nature/bush.glb",
	]
	var flower_models := [
		"res://assets/models/nature/flower.glb",
		"res://assets/models/nature/flower_2.glb",
	]
	var rock_models := [
		"res://assets/models/nature/rock_1.glb",
		"res://assets/models/nature/rock_2.glb",
		"res://assets/models/nature/rock_3.glb",
	]

	var placed_trees: Array[Vector2] = []
	var tree_attempts: int = 0
	while placed_trees.size() < 68 and tree_attempts < 600:
		tree_attempts += 1
		var px: float = rng.randf_range(-90.0, 90.0)
		var pz: float = rng.randf_range(-90.0, 90.0)
		var p2 := Vector2(px, pz)
		if p2.length() < 15.0:
			continue
		if not _is_clear_for_prop(p2, 5.5):
			continue
		if terrain.height_at(px, pz) < terrain.water_level + 0.55:
			continue
		var too_close: bool = false
		for existing in placed_trees:
			if existing.distance_to(p2) < 6.8:
				too_close = true
				break
		if too_close:
			continue
		placed_trees.append(p2)
		var model_path: String = tree_models[rng.randi_range(0, tree_models.size() - 1)]
		var scale_v: float = rng.randf_range(0.95, 1.55)
		_place_model(props, model_path, p2, scale_v, rng.randf_range(0.0, TAU), 0.14)

	# Bushes nestled near trees and pond shore
	var bush_count: int = 0
	for _i in range(240):
		if bush_count >= 46:
			break
		var px: float = rng.randf_range(-88.0, 88.0)
		var pz: float = rng.randf_range(-88.0, 88.0)
		var p2 := Vector2(px, pz)
		if p2.length() < 13.0 or not _is_clear_for_prop(p2, 3.2):
			continue
		if terrain.height_at(px, pz) < terrain.water_level + 0.25:
			continue
		bush_count += 1
		var b_path: String = bush_models[rng.randi_range(0, bush_models.size() - 1)]
		_place_model(props, b_path, p2, rng.randf_range(0.55, 1.05), rng.randf_range(0.0, TAU), 0.10)

	# Wildflower clusters in open meadows
	var flower_count: int = 0
	for _i in range(260):
		if flower_count >= 64:
			break
		var px: float = rng.randf_range(-80.0, 80.0)
		var pz: float = rng.randf_range(-80.0, 80.0)
		var p2 := Vector2(px, pz)
		if p2.length() < 11.5 or terrain.path_weight_at(px, pz) > 0.22:
			continue
		if terrain.height_at(px, pz) < terrain.water_level + 0.45:
			continue
		flower_count += 1
		var f_path: String = flower_models[rng.randi_range(0, flower_models.size() - 1)]
		_place_model(props, f_path, p2, rng.randf_range(0.45, 0.85), rng.randf_range(0.0, TAU), 0.04)

	# Valley boulders & rocky outcrops along hills and pond edge
	var rock_count: int = 0
	for _i in range(220):
		if rock_count >= 34:
			break
		var px: float = rng.randf_range(-88.0, 88.0)
		var pz: float = rng.randf_range(-88.0, 88.0)
		var p2 := Vector2(px, pz)
		if p2.length() < 14.5 or not _is_clear_for_prop(p2, 4.0):
			continue
		rock_count += 1
		var r_path: String = rock_models[rng.randi_range(0, rock_models.size() - 1)]
		var r_scale: float = rng.randf_range(5.5, 13.0)
		_place_model(props, r_path, p2, r_scale, rng.randf_range(0.0, TAU), 0.16)


func _is_clear_for_prop(p2: Vector2, npc_margin: float) -> bool:
	if terrain.path_weight_at(p2.x, p2.y) > 0.22:
		return false
	for npc_pos in NPC_CLEAR_ZONES:
		if p2.distance_to(npc_pos) < npc_margin:
			return false
	return true


func _place_model(parent: Node3D, path: String, xz: Vector2, uniform_scale: float, yaw: float, sink: float = 0.05) -> void:
	var wy: float = terrain.height_at(xz.x, xz.y) - sink
	_place_model_at_y(parent, path, Vector3(xz.x, wy, xz.y), uniform_scale, yaw)


func _place_model_at_y(parent: Node3D, path: String, world_pos: Vector3, uniform_scale: float, yaw: float) -> void:
	var scene: PackedScene = _load_cached_scene(path)
	if scene == null:
		return
	var inst: Node3D = scene.instantiate() as Node3D
	if inst == null:
		return
	inst.position = world_pos
	inst.rotation.y = yaw
	inst.scale = Vector3(uniform_scale, uniform_scale, uniform_scale)
	parent.add_child(inst)


func _load_cached_scene(path: String) -> PackedScene:
	if _model_cache.has(path):
		return _model_cache[path] as PackedScene
	if not ResourceLoader.exists(path):
		return null
	var scene: PackedScene = load(path) as PackedScene
	_model_cache[path] = scene
	return scene


func _build_preview_camera() -> void:
	_preview_camera = Camera3D.new()
	_preview_camera.name = "PreviewCamera"
	_preview_camera.position = Vector3(-13.5, 8.8, 16.5)
	_preview_camera.current = true
	_preview_camera.fov = 60.0
	add_child(_preview_camera)
	_preview_camera.look_at(Vector3(0.0, 1.5, -5.0), Vector3.UP)


func show_lobby_preview(
	char_name: String,
	level: int,
	appearance: Variant,
	class_id: String = Protocol.DEFAULT_CLASS_ID
) -> void:
	if _preview_camera == null:
		return
	var clean_class: String = Protocol.normalize_class_id(class_id)
	var stand_x: float = 0.0
	var stand_z: float = 2.5
	var ground_y: float = terrain.height_at(stand_x, stand_z) if terrain != null else 0.0
	if _lobby_preview_avatar == null or not is_instance_valid(_lobby_preview_avatar):
		_lobby_preview_avatar = PlayerAvatar.new()
		_lobby_preview_avatar.name = "LobbyPreviewAvatar"
		_lobby_preview_avatar.setup(0, char_name, true, "player", "player", maxi(1, level), 100, 100, "alive", appearance, clean_class)
		_lobby_preview_avatar.set_nameplate_visible(false)
		_lobby_preview_avatar.position = Vector3(stand_x, ground_y, stand_z)
		_lobby_preview_yaw = PI * 0.85
		_lobby_preview_avatar.rotation.y = _lobby_preview_yaw
		add_child(_lobby_preview_avatar)
	else:
		_lobby_preview_avatar.display_name = char_name
		_lobby_preview_avatar.level = maxi(1, level)
		_lobby_preview_avatar.set_class_id(clean_class)
		_lobby_preview_avatar.set_appearance(appearance)
		_lobby_preview_avatar.visible = true

	_preview_camera.position = Vector3(stand_x, ground_y + 1.85, stand_z + 4.35)
	_preview_camera.fov = 52.0
	_preview_camera.current = true
	_preview_camera.look_at(Vector3(stand_x, ground_y + 1.15, stand_z), Vector3.UP)


func hide_lobby_preview() -> void:
	if _lobby_preview_avatar != null and is_instance_valid(_lobby_preview_avatar):
		_lobby_preview_avatar.queue_free()
	_lobby_preview_avatar = null
	if _preview_camera != null:
		_preview_camera.position = Vector3(-13.5, 8.8, 16.5)
		_preview_camera.fov = 60.0
		_preview_camera.look_at(Vector3(0.0, 1.5, -5.0), Vector3.UP)
