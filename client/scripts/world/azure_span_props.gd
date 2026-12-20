class_name AzureSpanProps
extends RefCounted

## High-detail CC0 PBR world architecture, towering layered alpha-card conifers
## (evergreen + autumn rust-orange), distant alpine mountain spires, weathered
## timber-and-stone outpost lodge, carved runestone obelisks, trail lantern posts,
## and pond rope suspension bridge inspired by painterly high-fantasy zones.

const BARK_ALBEDO := "res://assets/textures/world/bark_albedo.png"
const BARK_NORMAL := "res://assets/textures/world/bark_normal.png"
const BARK_ROUGH := "res://assets/textures/world/bark_roughness.png"

const WOOD_ALBEDO := "res://assets/textures/world/wood_albedo.png"
const WOOD_NORMAL := "res://assets/textures/world/wood_normal.png"
const WOOD_ROUGH := "res://assets/textures/world/wood_roughness.png"

const ROOF_ALBEDO := "res://assets/textures/world/roof_albedo.png"
const ROOF_NORMAL := "res://assets/textures/world/roof_normal.png"
const ROOF_ROUGH := "res://assets/textures/world/roof_roughness.png"

const PINE_EVERGREEN := "res://assets/textures/world/pine_bough_evergreen.png"
const PINE_AUTUMN := "res://assets/textures/world/pine_bough_autumn.png"

const STONE_ALBEDO := "res://assets/textures/terrain/cliff_rock_albedo_height.png"
const STONE_NORMAL := "res://assets/textures/terrain/cliff_rock_normal_roughness.png"


static func make_pbr_material(
	albedo_path: String,
	normal_path: String,
	rough_path: String,
	tint: Color = Color.WHITE,
	uv_scale: Vector3 = Vector3.ONE,
	roughness_val: float = 0.88
) -> StandardMaterial3D:
	var mat := StandardMaterial3D.new()
	mat.albedo_color = tint
	mat.roughness = roughness_val
	mat.uv1_scale = uv_scale
	if ResourceLoader.exists(albedo_path):
		mat.albedo_texture = load(albedo_path) as Texture2D
	if not normal_path.is_empty() and ResourceLoader.exists(normal_path):
		mat.normal_enabled = true
		mat.normal_texture = load(normal_path) as Texture2D
		mat.normal_scale = 1.15
	if not rough_path.is_empty() and ResourceLoader.exists(rough_path):
		mat.roughness_texture = load(rough_path) as Texture2D
	return mat


static func build_conifer_meshes(is_autumn: bool) -> Dictionary:
	# Returns {"trunk_mesh": ArrayMesh, "foliage_mesh": ArrayMesh} for MultiMesh instancing.
	# Unit tree height = ~16.5 m (scaled 0.85..1.65 -> 14 m .. 27 m towering conifers!).
	var trunk_st := SurfaceTool.new()
	trunk_st.begin(Mesh.PRIMITIVE_TRIANGLES)
	var segs: int = 8
	var rings: int = 6
	var trunk_h: float = 15.8
	for r in range(rings):
		var t0: float = float(r) / float(rings)
		var t1: float = float(r + 1) / float(rings)
		var y0: float = t0 * trunk_h
		var y1: float = t1 * trunk_h
		var rad0: float = lerpf(0.46, 0.07, pow(t0, 0.85))
		var rad1: float = lerpf(0.46, 0.07, pow(t1, 0.85))
		for s in range(segs):
			var a0: float = (float(s) / float(segs)) * TAU
			var a1: float = (float(s + 1) / float(segs)) * TAU
			var u0: float = float(s) / float(segs) * 2.0
			var u1: float = float(s + 1) / float(segs) * 2.0
			var p00 := Vector3(cos(a0) * rad0, y0, sin(a0) * rad0)
			var p10 := Vector3(cos(a1) * rad0, y0, sin(a1) * rad0)
			var p01 := Vector3(cos(a0) * rad1, y1, sin(a0) * rad1)
			var p11 := Vector3(cos(a1) * rad1, y1, sin(a1) * rad1)
			var n0 := Vector3(cos(a0), 0.12, sin(a0)).normalized()
			var n1 := Vector3(cos(a1), 0.12, sin(a1)).normalized()

			trunk_st.set_normal(n0); trunk_st.set_uv(Vector2(u0, t0 * 6.0)); trunk_st.add_vertex(p00)
			trunk_st.set_normal(n1); trunk_st.set_uv(Vector2(u1, t0 * 6.0)); trunk_st.add_vertex(p10)
			trunk_st.set_normal(n1); trunk_st.set_uv(Vector2(u1, t1 * 6.0)); trunk_st.add_vertex(p11)

			trunk_st.set_normal(n0); trunk_st.set_uv(Vector2(u0, t0 * 6.0)); trunk_st.add_vertex(p00)
			trunk_st.set_normal(n1); trunk_st.set_uv(Vector2(u1, t1 * 6.0)); trunk_st.add_vertex(p11)
			trunk_st.set_normal(n0); trunk_st.set_uv(Vector2(u0, t1 * 6.0)); trunk_st.add_vertex(p01)

	var trunk_mesh: ArrayMesh = trunk_st.commit()
	var bark_mat: StandardMaterial3D = make_pbr_material(
		BARK_ALBEDO, BARK_NORMAL, BARK_ROUGH, Color(0.76, 0.70, 0.66), Vector3.ONE, 0.94
	)
	trunk_mesh.surface_set_material(0, bark_mat)

	# Layered drooping pine-needle bough cards (10 tiers from y=3.6 m up to crown at 16.8 m)
	var fol_st := SurfaceTool.new()
	fol_st.begin(Mesh.PRIMITIVE_TRIANGLES)
	var tiers: int = 10
	for tier in range(tiers):
		var tf: float = float(tier) / float(tiers - 1)
		var base_y: float = lerpf(3.4, 15.2, tf)
		var bough_count: int = int(round(lerpf(7.0, 4.0, tf)))
		var bough_len: float = lerpf(3.9, 1.05, pow(tf, 0.85))
		var bough_w: float = bough_len * 0.68
		var droop: float = lerpf(-1.05, 0.35, tf)
		var angle_offset: float = float(tier) * 0.78
		for b in range(bough_count):
			var ang: float = angle_offset + (float(b) / float(bough_count)) * TAU
			var dir := Vector3(cos(ang), 0.0, sin(ang))
			var right := Vector3(-sin(ang), 0.0, cos(ang))
			var root_p := Vector3(0.0, base_y, 0.0) + dir * 0.14
			var tip_p := root_p + dir * bough_len + Vector3(0.0, droop, 0.0)
			var mid_p := root_p.lerp(tip_p, 0.5) + Vector3(0.0, 0.32, 0.0)

			# Slightly tented double-card bough so it looks full from both side and above
			var n_up := (Vector3.UP * 0.75 + dir * 0.25).normalized()
			var p_bl := root_p - right * (bough_w * 0.42)
			var p_br := root_p + right * (bough_w * 0.42)
			var p_tl := tip_p - right * (bough_w * 0.55)
			var p_tr := tip_p + right * (bough_w * 0.55)

			fol_st.set_normal(n_up); fol_st.set_uv(Vector2(0.0, 1.0)); fol_st.add_vertex(p_bl)
			fol_st.set_normal(n_up); fol_st.set_uv(Vector2(1.0, 1.0)); fol_st.add_vertex(p_br)
			fol_st.set_normal(n_up); fol_st.set_uv(Vector2(1.0, 0.0)); fol_st.add_vertex(p_tr)

			fol_st.set_normal(n_up); fol_st.set_uv(Vector2(0.0, 1.0)); fol_st.add_vertex(p_bl)
			fol_st.set_normal(n_up); fol_st.set_uv(Vector2(1.0, 0.0)); fol_st.add_vertex(p_tr)
			fol_st.set_normal(n_up); fol_st.set_uv(Vector2(0.0, 0.0)); fol_st.add_vertex(p_tl)

			# Cross-fin vertical card along the bough spine for rich silhouette from eye level
			var v_top := mid_p + Vector3(0.0, bough_w * 0.42, 0.0)
			var v_bot := mid_p - Vector3(0.0, bough_w * 0.28, 0.0)
			fol_st.set_normal(right); fol_st.set_uv(Vector2(0.15, 1.0)); fol_st.add_vertex(root_p)
			fol_st.set_normal(right); fol_st.set_uv(Vector2(0.85, 0.0)); fol_st.add_vertex(tip_p)
			fol_st.set_normal(right); fol_st.set_uv(Vector2(0.50, 0.2)); fol_st.add_vertex(v_top)

			fol_st.set_normal(-right); fol_st.set_uv(Vector2(0.15, 1.0)); fol_st.add_vertex(root_p)
			fol_st.set_normal(-right); fol_st.set_uv(Vector2(0.50, 0.8)); fol_st.add_vertex(v_bot)
			fol_st.set_normal(-right); fol_st.set_uv(Vector2(0.85, 0.0)); fol_st.add_vertex(tip_p)

	# Crown spire cross-cards at top
	for c_ang: float in [0.0, PI * 0.5]:
		var cr := Vector3(cos(c_ang), 0.0, sin(c_ang)) * 0.95
		var c_base := Vector3(0.0, 14.8, 0.0)
		var c_top := Vector3(0.0, 17.2, 0.0)
		fol_st.set_normal(Vector3.UP); fol_st.set_uv(Vector2(0.0, 1.0)); fol_st.add_vertex(c_base - cr)
		fol_st.set_normal(Vector3.UP); fol_st.set_uv(Vector2(1.0, 1.0)); fol_st.add_vertex(c_base + cr)
		fol_st.set_normal(Vector3.UP); fol_st.set_uv(Vector2(0.5, 0.0)); fol_st.add_vertex(c_top)

	var fol_mesh: ArrayMesh = fol_st.commit()
	var fol_mat := StandardMaterial3D.new()
	var tex_path: String = PINE_AUTUMN if is_autumn else PINE_EVERGREEN
	if ResourceLoader.exists(tex_path):
		fol_mat.albedo_texture = load(tex_path) as Texture2D
	fol_mat.albedo_color = Color(1.02, 0.94, 0.88) if is_autumn else Color(0.86, 0.95, 0.88)
	fol_mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA_SCISSOR
	fol_mat.alpha_scissor_threshold = 0.35
	fol_mat.cull_mode = BaseMaterial3D.CULL_DISABLED
	fol_mat.roughness = 0.86
	fol_mesh.surface_set_material(0, fol_mat)

	return {"trunk_mesh": trunk_mesh, "foliage_mesh": fol_mesh}


static func build_mountain_backdrop(parent: Node3D) -> void:
	var root := Node3D.new()
	root.name = "AlpineMountainBackdrop"
	parent.add_child(root)

	var rock_mat: StandardMaterial3D = make_pbr_material(
		STONE_ALBEDO, STONE_NORMAL, "", Color(0.46, 0.45, 0.54), Vector3(6.0, 6.0, 1.0), 0.95
	)
	var rng := RandomNumberGenerator.new()
	rng.seed = 6102026

	var peak_count: int = 22
	for i in range(peak_count):
		var ang: float = (float(i) / float(peak_count)) * TAU + rng.randf_range(-0.08, 0.08)
		var dist: float = rng.randf_range(148.0, 215.0)
		var height: float = rng.randf_range(58.0, 118.0)
		var base_r: float = rng.randf_range(36.0, 68.0)

		var st := SurfaceTool.new()
		st.begin(Mesh.PRIMITIVE_TRIANGLES)
		var sides: int = 7
		var apex := Vector3(rng.randf_range(-6.0, 6.0), height, rng.randf_range(-6.0, 6.0))
		var ring_pts: Array[Vector3] = []
		var mid_pts: Array[Vector3] = []
		for s in range(sides):
			var sa: float = (float(s) / float(sides)) * TAU
			var jr: float = base_r * rng.randf_range(0.76, 1.24)
			ring_pts.append(Vector3(cos(sa) * jr, -12.0, sin(sa) * jr))
			var mr: float = jr * rng.randf_range(0.40, 0.58)
			mid_pts.append(Vector3(cos(sa) * mr, height * rng.randf_range(0.42, 0.58), sin(sa) * mr))

		for s in range(sides):
			var ns: int = (s + 1) % sides
			var b0 := ring_pts[s]
			var b1 := ring_pts[ns]
			var m0 := mid_pts[s]
			var m1 := mid_pts[ns]
			# Lower ridge quad
			st.set_uv(Vector2(0.0, 1.0)); st.add_vertex(b0)
			st.set_uv(Vector2(1.0, 1.0)); st.add_vertex(b1)
			st.set_uv(Vector2(1.0, 0.5)); st.add_vertex(m1)
			st.set_uv(Vector2(0.0, 1.0)); st.add_vertex(b0)
			st.set_uv(Vector2(1.0, 0.5)); st.add_vertex(m1)
			st.set_uv(Vector2(0.0, 0.5)); st.add_vertex(m0)
			# Upper jagged peak triangle
			st.set_uv(Vector2(0.0, 0.5)); st.add_vertex(m0)
			st.set_uv(Vector2(1.0, 0.5)); st.add_vertex(m1)
			st.set_uv(Vector2(0.5, 0.0)); st.add_vertex(apex)

		st.generate_normals()
		var mi := MeshInstance3D.new()
		mi.name = "MountainPeak_%d" % i
		mi.mesh = st.commit()
		mi.material_override = rock_mat
		mi.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
		mi.position = Vector3(cos(ang) * dist, 0.0, sin(ang) * dist)
		root.add_child(mi)


static func build_outpost_lodge(parent: Node3D, terrain: TerrainSampler, lantern_scene: PackedScene) -> void:
	# Grand two-story timber-and-stone Hunter's Lodge on the north rim of the camp plaza
	var lodge := Node3D.new()
	lodge.name = "HuntersOutpostLodge"
	var lx: float = -2.0
	var lz: float = -13.8
	var ly: float = terrain.height_at(lx, lz)
	lodge.position = Vector3(lx, ly, lz)
	lodge.rotation.y = 0.08
	parent.add_child(lodge)

	var stone_mat: StandardMaterial3D = make_pbr_material(
		STONE_ALBEDO, STONE_NORMAL, "", Color(0.52, 0.50, 0.52), Vector3(3.0, 2.0, 1.0), 0.94
	)
	var wood_mat: StandardMaterial3D = make_pbr_material(
		WOOD_ALBEDO, WOOD_NORMAL, WOOD_ROUGH, Color(0.76, 0.64, 0.54), Vector3(3.0, 2.0, 1.0), 0.88
	)
	var beam_mat: StandardMaterial3D = make_pbr_material(
		BARK_ALBEDO, BARK_NORMAL, BARK_ROUGH, Color(0.45, 0.36, 0.30), Vector3(1.5, 3.0, 1.0), 0.92
	)
	var roof_mat: StandardMaterial3D = make_pbr_material(
		ROOF_ALBEDO, ROOF_NORMAL, ROOF_ROUGH, Color(0.56, 0.66, 0.50), Vector3(4.0, 3.0, 1.0), 0.90
	)
	var glow_mat := StandardMaterial3D.new()
	glow_mat.albedo_color = Color(1.0, 0.84, 0.48)
	glow_mat.emission_enabled = true
	glow_mat.emission = Color(1.0, 0.72, 0.30)
	glow_mat.emission_energy_multiplier = 2.4
	glow_mat.roughness = 0.3

	# Raised stone foundation & front timber porch
	_add_box(lodge, "StoneFoundation", Vector3(10.8, 1.4, 7.6), Vector3(0.0, 0.5, 0.0), stone_mat)
	_add_box(lodge, "FrontPorch", Vector3(6.8, 0.32, 2.8), Vector3(0.0, 1.12, 4.9), wood_mat)
	for step_i in range(3):
		_add_box(lodge, "Step_%d" % step_i, Vector3(3.2, 0.28, 0.55), Vector3(0.0, 0.20 + step_i * 0.32, 6.45 - step_i * 0.42), stone_mat)

	# Main timber hall body + upper loft
	_add_box(lodge, "LowerHall", Vector3(9.6, 3.8, 6.6), Vector3(0.0, 3.05, 0.0), wood_mat)
	_add_box(lodge, "UpperLoft", Vector3(7.4, 2.5, 5.2), Vector3(0.0, 5.85, -0.3), wood_mat)

	# Heavy corner timber columns + porch posts
	for cx: float in [-4.75, 4.75]:
		for cz: float in [-3.25, 3.25]:
			_add_box(lodge, "CornerPost", Vector3(0.45, 4.2, 0.45), Vector3(cx, 3.1, cz), beam_mat)
	for px: float in [-3.1, -1.35, 1.35, 3.1]:
		_add_box(lodge, "PorchPost", Vector3(0.28, 3.1, 0.28), Vector3(px, 2.75, 6.0), beam_mat)

	# Steep pitched mossy roofs (left/right slopes + front gable overhang)
	var left_roof := _add_box(lodge, "RoofLeft", Vector3(11.6, 0.35, 5.4), Vector3(0.0, 6.2, -2.1), roof_mat)
	left_roof.rotation.x = -0.62
	var right_roof := _add_box(lodge, "RoofRight", Vector3(11.6, 0.35, 5.4), Vector3(0.0, 6.2, 2.1), roof_mat)
	right_roof.rotation.x = 0.62
	var porch_roof := _add_box(lodge, "PorchRoof", Vector3(7.4, 0.26, 3.4), Vector3(0.0, 4.45, 4.85), roof_mat)
	porch_roof.rotation.x = 0.32
	_add_box(lodge, "RidgeBeam", Vector3(12.4, 0.42, 0.42), Vector3(0.0, 7.75, 0.0), beam_mat)

	# Stone chimney on east wall
	_add_box(lodge, "Chimney", Vector3(1.5, 8.6, 1.5), Vector3(5.1, 4.4, -1.1), stone_mat)

	# Heavy oak doorway & glowing warm amber windows
	_add_box(lodge, "FrontDoor", Vector3(1.7, 2.6, 0.22), Vector3(0.0, 2.5, 3.35), beam_mat)
	for wx: float in [-2.9, 2.9]:
		_add_box(lodge, "WindowGlow", Vector3(1.35, 1.35, 0.16), Vector3(wx, 3.05, 3.35), glow_mat)
	_add_box(lodge, "LoftWindowGlow", Vector3(1.8, 1.15, 0.16), Vector3(0.0, 5.95, 2.35), glow_mat)

	# Warm glowing porch lantern + OmniLight3D spilling amber light onto the cobblestone plaza
	if lantern_scene != null:
		var lant: Node3D = lantern_scene.instantiate() as Node3D
		if lant != null:
			lant.position = Vector3(1.65, 3.72, 5.85)
			lant.scale = Vector3(1.8, 1.8, 1.8)
			lodge.add_child(lant)
	var porch_light := OmniLight3D.new()
	porch_light.position = Vector3(0.0, 3.55, 5.95)
	porch_light.light_color = Color(1.0, 0.68, 0.30)
	porch_light.light_energy = 3.2
	porch_light.omni_range = 16.0
	porch_light.omni_attenuation = 1.4
	lodge.add_child(porch_light)


static func build_runestone_obelisk(parent: Node3D, pos: Vector3, yaw: float, scale_y: float = 1.0) -> void:
	var ob := Node3D.new()
	ob.name = "RunestoneObelisk"
	ob.position = pos
	ob.rotation.y = yaw
	parent.add_child(ob)

	var stone_mat: StandardMaterial3D = make_pbr_material(
		STONE_ALBEDO, STONE_NORMAL, "", Color(0.50, 0.52, 0.56), Vector3(1.5, 2.5, 1.0), 0.92
	)
	var rune_mat := StandardMaterial3D.new()
	rune_mat.albedo_color = Color(0.38, 0.88, 0.96)
	rune_mat.emission_enabled = true
	rune_mat.emission = Color(0.28, 0.82, 0.98)
	rune_mat.emission_energy_multiplier = 2.0

	var cyl := CylinderMesh.new()
	cyl.top_radius = 0.28
	cyl.bottom_radius = 0.72
	cyl.height = 4.6 * scale_y
	cyl.radial_segments = 6
	var body := MeshInstance3D.new()
	body.mesh = cyl
	body.material_override = stone_mat
	body.position = Vector3(0.0, 2.2 * scale_y, 0.0)
	body.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_ON
	ob.add_child(body)

	_add_box(ob, "Plinth", Vector3(1.85, 0.55, 1.85), Vector3(0.0, 0.22, 0.0), stone_mat)
	_add_box(ob, "RuneBand", Vector3(0.16, 1.55 * scale_y, 0.86), Vector3(0.0, 2.25 * scale_y, 0.0), rune_mat)


static func build_lantern_post(parent: Node3D, pos: Vector3, yaw: float, lantern_scene: PackedScene) -> void:
	var post := Node3D.new()
	post.name = "TrailLanternPost"
	post.position = pos
	post.rotation.y = yaw
	parent.add_child(post)

	var beam_mat: StandardMaterial3D = make_pbr_material(
		BARK_ALBEDO, BARK_NORMAL, BARK_ROUGH, Color(0.46, 0.36, 0.28), Vector3(1.0, 2.5, 1.0), 0.92
	)
	_add_box(post, "Post", Vector3(0.22, 3.4, 0.22), Vector3(0.0, 1.65, 0.0), beam_mat)
	_add_box(post, "Arm", Vector3(0.16, 0.16, 1.05), Vector3(0.0, 3.22, 0.44), beam_mat)

	if lantern_scene != null:
		var lant: Node3D = lantern_scene.instantiate() as Node3D
		if lant != null:
			lant.position = Vector3(0.0, 2.66, 0.86)
			lant.scale = Vector3(1.75, 1.75, 1.75)
			post.add_child(lant)

	var bulb := MeshInstance3D.new()
	var sph := SphereMesh.new()
	sph.radius = 0.09
	sph.height = 0.18
	bulb.mesh = sph
	var bmat := StandardMaterial3D.new()
	bmat.albedo_color = Color(1.0, 0.85, 0.42)
	bmat.emission_enabled = true
	bmat.emission = Color(1.0, 0.72, 0.28)
	bmat.emission_energy_multiplier = 3.2
	bulb.material_override = bmat
	bulb.position = Vector3(0.0, 2.86, 0.86)
	post.add_child(bulb)

	var light := OmniLight3D.new()
	light.position = Vector3(0.0, 2.82, 0.86)
	light.light_color = Color(1.0, 0.68, 0.30)
	light.light_energy = 2.4
	light.omni_range = 12.5
	light.omni_attenuation = 1.45
	post.add_child(light)


static func build_rope_bridge(parent: Node3D, terrain: TerrainSampler) -> void:
	var bridge := Node3D.new()
	bridge.name = "PondRopeBridge"
	parent.add_child(bridge)

	var start_xz := Vector2(-15.5, 3.5)
	var end_xz := Vector2(-14.2, 13.5)
	var start_y: float = maxf(terrain.height_at(start_xz.x, start_xz.y), terrain.water_level + 0.45)
	var end_y: float = maxf(terrain.height_at(end_xz.x, end_xz.y), terrain.water_level + 0.45)

	var wood_mat: StandardMaterial3D = make_pbr_material(
		WOOD_ALBEDO, WOOD_NORMAL, WOOD_ROUGH, Color(0.68, 0.56, 0.44), Vector3(1.5, 1.0, 1.0), 0.90
	)
	var rope_mat: StandardMaterial3D = make_pbr_material(
		BARK_ALBEDO, BARK_NORMAL, BARK_ROUGH, Color(0.62, 0.52, 0.36), Vector3(2.0, 1.0, 1.0), 0.95
	)

	var dir2: Vector2 = (end_xz - start_xz).normalized()
	var bridge_yaw: float = atan2(dir2.x, dir2.y)
	var span_len: float = start_xz.distance_to(end_xz)
	var planks: int = 20
	for i in range(planks):
		var t: float = float(i) / float(planks - 1)
		var p2: Vector2 = start_xz.lerp(end_xz, t)
		var arch: float = sin(t * PI) * 0.65
		var py: float = lerpf(start_y, end_y, t) + arch
		var plank := _add_box(bridge, "Plank_%d" % i, Vector3(2.0, 0.10, 0.38), Vector3(p2.x, py, p2.y), wood_mat)
		plank.rotation.y = bridge_yaw

	# Anchor stanchions at both ends + side rope rails
	for end_pt in [[start_xz, start_y], [end_xz, end_y]]:
		var p2: Vector2 = end_pt[0]
		var py: float = float(end_pt[1])
		var right2 := Vector2(dir2.y, -dir2.x) * 1.05
		for side: float in [-1.0, 1.0]:
			var sp := p2 + right2 * side
			_add_box(bridge, "Stanchion", Vector3(0.24, 1.8, 0.24), Vector3(sp.x, py + 0.55, sp.y), rope_mat)

	var right3 := Vector3(dir2.y, 0.0, -dir2.x) * 1.05
	for side: float in [-1.0, 1.0]:
		var segs: int = 8
		for s in range(segs):
			var t0: float = float(s) / float(segs)
			var t1: float = float(s + 1) / float(segs)
			var p0_2 := start_xz.lerp(end_xz, t0)
			var p1_2 := start_xz.lerp(end_xz, t1)
			var y0: float = lerpf(start_y, end_y, t0) + sin(t0 * PI) * 0.38 + 1.15
			var y1: float = lerpf(start_y, end_y, t1) + sin(t1 * PI) * 0.38 + 1.15
			var a := Vector3(p0_2.x, y0, p0_2.y) + right3 * side
			var b := Vector3(p1_2.x, y1, p1_2.y) + right3 * side
			var mid := (a + b) * 0.5
			var seg_len := a.distance_to(b)
			var rail := _add_box(bridge, "RopeRail", Vector3(0.08, 0.08, seg_len), mid, rope_mat)
			rail.look_at(b, Vector3.UP)


static func _add_box(parent: Node3D, node_name: String, sz: Vector3, pos: Vector3, mat: Material) -> MeshInstance3D:
	var mi := MeshInstance3D.new()
	mi.name = node_name
	var bm := BoxMesh.new()
	bm.size = sz
	mi.mesh = bm
	mi.material_override = mat
	mi.position = pos
	mi.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_ON
	parent.add_child(mi)
	return mi
