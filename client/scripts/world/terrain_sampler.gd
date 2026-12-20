class_name TerrainSampler
extends RefCounted

## Deterministic shared terrain height sampler for Zone 1.
## Primary format (Milestone 6 / ADR-0007): 256x256 u16_le bilinear heightmap
## loaded from zone_1_heightmap.json + zone_1_heightmap.r16 (1 mm vertical precision),
## bit-for-bit identical in algorithm to the Rust server and QA crates.
## Also retains schema_version = 1 analytical fallback when given zone_1.json.

const CLIENT_HEIGHTMAP_SPEC_PATH := "res://data/zone_1_heightmap.json"
const PROTOCOL_HEIGHTMAP_SPEC_REL := "res://../protocol/terrain/zone_1_heightmap.json"
const CLIENT_SPEC_PATH := "res://data/zone_1.json"
const PROTOCOL_SPEC_REL := "res://../protocol/terrain/zone_1.json"

var schema_version: int = 2
var zone_id: int = 1
var zone_name: String = "Aethervale Starter Valley"
var min_x: float = -100.0
var max_x: float = 100.0
var min_z: float = -100.0
var max_z: float = 100.0
var water_level: float = -0.35

# Heightmap parameters (schema_version == 2)
var hm_width: int = 256
var hm_height: int = 256
var hm_vertex_spacing: float = 1.0
var hm_origin_x: float = -128.0
var hm_origin_z: float = -128.0
var hm_min_height: float = -10.0
var hm_height_scale: float = 0.001
var _heights: PackedFloat32Array = PackedFloat32Array()

# Analytical fallback parameters (schema_version == 1)
var _camp_cx: float = 0.0
var _camp_cz: float = 0.0
var _camp_flat_r: float = 12.0
var _camp_blend_r: float = 22.0
var _rim_start_r: float = 68.0
var _rim_end_r: float = 100.0
var _rim_height: float = 8.5
var _waves: Array[Dictionary] = []
var _gaussians: Array[Dictionary] = []

var _paths: Array[Dictionary] = []
var _golden_samples: Array[Dictionary] = []


static func load_zone_1(path: String = CLIENT_HEIGHTMAP_SPEC_PATH) -> TerrainSampler:
	var sampler := TerrainSampler.new()
	var resolved_path: String = path
	var text := _read_spec_text(resolved_path)
	if text.is_empty():
		resolved_path = ProjectSettings.globalize_path(PROTOCOL_HEIGHTMAP_SPEC_REL)
		text = _read_spec_text(resolved_path)
	if text.is_empty():
		resolved_path = CLIENT_SPEC_PATH
		text = _read_spec_text(resolved_path)
	if text.is_empty():
		resolved_path = ProjectSettings.globalize_path(PROTOCOL_SPEC_REL)
		text = _read_spec_text(resolved_path)
	if text.is_empty():
		push_error("TerrainSampler: failed to load terrain spec from %s" % path)
		return sampler
	var parsed: Variant = JSON.parse_string(text)
	if typeof(parsed) != TYPE_DICTIONARY:
		push_error("TerrainSampler: invalid JSON in %s" % resolved_path)
		return sampler
	sampler.load_from_dict(parsed, resolved_path.get_base_dir())
	return sampler


static func _read_spec_text(path: String) -> String:
	if not FileAccess.file_exists(path):
		return ""
	var f := FileAccess.open(path, FileAccess.READ)
	if f == null:
		return ""
	return f.get_as_text()


func load_from_dict(data: Dictionary, base_dir: String = "res://data") -> void:
	schema_version = int(data.get("schema_version", 1))
	zone_id = int(data.get("zone_id", 1))
	zone_name = str(data.get("name", "Aethervale Starter Valley"))
	water_level = float(data.get("water_level", -0.35))

	var b: Dictionary = data.get("bounds", {})
	min_x = float(b.get("min_x", -100.0))
	max_x = float(b.get("max_x", 100.0))
	min_z = float(b.get("min_z", -100.0))
	max_z = float(b.get("max_z", 100.0))

	_paths.clear()
	for p in data.get("paths", []):
		if typeof(p) == TYPE_DICTIONARY:
			var pts: Array[Vector2] = []
			for pt in p.get("points", []):
				if typeof(pt) == TYPE_ARRAY and pt.size() >= 2:
					pts.append(Vector2(float(pt[0]), float(pt[1])))
			_paths.append({
				"name": str(p.get("name", "")),
				"width": float(p.get("width", 2.8)),
				"points": pts,
			})

	_golden_samples.clear()
	for s in data.get("golden_samples", []):
		if typeof(s) == TYPE_DICTIONARY:
			_golden_samples.append({
				"label": str(s.get("label", "")),
				"x": float(s.get("x", 0.0)),
				"z": float(s.get("z", 0.0)),
				"y": float(s.get("y", 0.0)),
			})

	if data.has("heightmap_file"):
		hm_width = int(data.get("width", 256))
		hm_height = int(data.get("height", 256))
		hm_vertex_spacing = float(data.get("vertex_spacing", 1.0))
		hm_origin_x = float(data.get("origin_x", -128.0))
		hm_origin_z = float(data.get("origin_z", -128.0))
		hm_min_height = float(data.get("min_height", -10.0))
		hm_height_scale = float(data.get("height_scale", 0.001))
		var file_name: String = str(data.get("heightmap_file", "zone_1_heightmap.r16"))
		_load_r16(base_dir.path_join(file_name), file_name)
		return

	# Analytical v1 fallback
	var camp: Dictionary = data.get("camp_clearing", {})
	_camp_cx = float(camp.get("center_x", 0.0))
	_camp_cz = float(camp.get("center_z", 0.0))
	_camp_flat_r = float(camp.get("flat_radius", 12.0))
	_camp_blend_r = float(camp.get("blend_radius", 22.0))

	var rim: Dictionary = data.get("valley_rim", {})
	_rim_start_r = float(rim.get("start_radius", 68.0))
	_rim_end_r = float(rim.get("end_radius", 100.0))
	_rim_height = float(rim.get("height", 8.5))

	_waves.clear()
	for w in data.get("waves", []):
		if typeof(w) == TYPE_DICTIONARY:
			_waves.append({
				"amp": float(w.get("amp", 0.0)),
				"freq_x": float(w.get("freq_x", 0.0)),
				"phase_x": float(w.get("phase_x", 0.0)),
				"freq_z": float(w.get("freq_z", 0.0)),
				"phase_z": float(w.get("phase_z", 0.0)),
			})

	_gaussians.clear()
	for g in data.get("gaussians", []):
		if typeof(g) == TYPE_DICTIONARY:
			_gaussians.append({
				"name": str(g.get("name", "")),
				"cx": float(g.get("cx", 0.0)),
				"cz": float(g.get("cz", 0.0)),
				"rx": maxf(0.001, float(g.get("rx", 1.0))),
				"rz": maxf(0.001, float(g.get("rz", 1.0))),
				"height": float(g.get("height", 0.0)),
			})


func _load_r16(primary_path: String, file_name: String) -> void:
	var raw: PackedByteArray = PackedByteArray()
	if FileAccess.file_exists(primary_path):
		raw = FileAccess.get_file_as_bytes(primary_path)
	if raw.is_empty():
		var fallback: String = ProjectSettings.globalize_path("res://../protocol/terrain/" + file_name)
		if FileAccess.file_exists(fallback):
			raw = FileAccess.get_file_as_bytes(fallback)
	var expected_count: int = hm_width * hm_height
	if raw.size() != expected_count * 2:
		push_error("TerrainSampler: expected %d bytes in %s, got %d" % [expected_count * 2, primary_path, raw.size()])
		_heights.clear()
		return
	_heights.resize(expected_count)
	for i in range(expected_count):
		var lo: int = raw[i * 2]
		var hi: int = raw[i * 2 + 1]
		var u16_val: int = lo | (hi << 8)
		_heights[i] = hm_min_height + float(u16_val) * hm_height_scale


func has_heightmap() -> bool:
	return _heights.size() == hm_width * hm_height and hm_width > 1 and hm_height > 1


func build_heightmap_image() -> Image:
	if not has_heightmap():
		return null
	var img := Image.create(hm_width, hm_height, false, Image.FORMAT_RF)
	for iz in range(hm_height):
		var row_off: int = iz * hm_width
		for ix in range(hm_width):
			var h: float = _heights[row_off + ix]
			img.set_pixel(ix, iz, Color(h, 0.0, 0.0, 1.0))
	return img


func get_golden_samples() -> Array[Dictionary]:
	return _golden_samples


func get_paths() -> Array[Dictionary]:
	return _paths


func height_at(raw_x: float, raw_z: float) -> float:
	if is_nan(raw_x) or is_inf(raw_x) or is_nan(raw_z) or is_inf(raw_z):
		return 0.0
	var x: float = clampf(raw_x, min_x, max_x)
	var z: float = clampf(raw_z, min_z, max_z)

	if has_heightmap():
		var u: float = clampf((x - hm_origin_x) / hm_vertex_spacing, 0.0, float(hm_width - 1))
		var v: float = clampf((z - hm_origin_z) / hm_vertex_spacing, 0.0, float(hm_height - 1))
		var ix: int = mini(int(floor(u)), hm_width - 2)
		var iz: int = mini(int(floor(v)), hm_height - 2)
		var fx: float = u - float(ix)
		var fz: float = v - float(iz)

		var h00: float = _heights[iz * hm_width + ix]
		var h10: float = _heights[iz * hm_width + (ix + 1)]
		var h01: float = _heights[(iz + 1) * hm_width + ix]
		var h11: float = _heights[(iz + 1) * hm_width + (ix + 1)]

		var hx0: float = h00 + (h10 - h00) * fx
		var hx1: float = h01 + (h11 - h01) * fx
		return hx0 + (hx1 - hx0) * fz

	# Analytical fallback (schema_version == 1)
	var h_waves: float = 0.0
	for w in _waves:
		h_waves += float(w["amp"]) * sin(float(w["freq_x"]) * x + float(w["phase_x"])) * cos(float(w["freq_z"]) * z + float(w["phase_z"]))

	var h_gauss: float = 0.0
	for g in _gaussians:
		var dx: float = x - float(g["cx"])
		var dz: float = z - float(g["cz"])
		var rx: float = float(g["rx"])
		var rz: float = float(g["rz"])
		var exponent: float = -((dx * dx) / (2.0 * rx * rx) + (dz * dz) / (2.0 * rz * rz))
		h_gauss += float(g["height"]) * exp(exponent)

	var dist_origin: float = sqrt(x * x + z * z)
	var h_rim: float = _smoothstep(_rim_start_r, _rim_end_r, dist_origin) * _rim_height

	var camp_dx: float = x - _camp_cx
	var camp_dz: float = z - _camp_cz
	var dist_camp: float = sqrt(camp_dx * camp_dx + camp_dz * camp_dz)
	var w_camp: float = _smoothstep(_camp_flat_r, _camp_blend_r, dist_camp)

	return (h_waves + h_gauss + h_rim) * w_camp


func normal_at(x: float, z: float, eps: float = 0.35) -> Vector3:
	var h_l: float = height_at(x - eps, z)
	var h_r: float = height_at(x + eps, z)
	var h_d: float = height_at(x, z - eps)
	var h_u: float = height_at(x, z + eps)
	return Vector3(h_l - h_r, 2.0 * eps, h_d - h_u).normalized()


func path_weight_at(x: float, z: float) -> float:
	var p := Vector2(x, z)
	var weight: float = 0.0
	for path in _paths:
		var pts: Array = path["points"]
		var half_w: float = float(path["width"]) * 0.5
		for i in range(pts.size() - 1):
			var a: Vector2 = pts[i]
			var b: Vector2 = pts[i + 1]
			var d: float = _point_segment_distance(p, a, b)
			var seg_w: float = 1.0 - _smoothstep(half_w * 0.55, half_w * 1.35, d)
			weight = maxf(weight, seg_w)
	# Also lightly dust the central camp clearing dirt around the campfire/plaza.
	var camp_d: float = sqrt((x - _camp_cx) * (x - _camp_cx) + (z - _camp_cz) * (z - _camp_cz))
	var camp_dirt: float = (1.0 - _smoothstep(4.5, 11.5, camp_d)) * 0.68
	return clampf(maxf(weight, camp_dirt), 0.0, 1.0)


func is_underwater(x: float, z: float, margin: float = 0.0) -> bool:
	return height_at(x, z) < (water_level + margin)


static func _smoothstep(edge0: float, edge1: float, x: float) -> float:
	if edge1 <= edge0:
		return 1.0 if x >= edge1 else 0.0
	var t: float = clampf((x - edge0) / (edge1 - edge0), 0.0, 1.0)
	return t * t * (3.0 - 2.0 * t)


static func _point_segment_distance(p: Vector2, a: Vector2, b: Vector2) -> float:
	var ab: Vector2 = b - a
	var len_sq: float = ab.length_squared()
	if len_sq <= 0.00001:
		return p.distance_to(a)
	var t: float = clampf((p - a).dot(ab) / len_sq, 0.0, 1.0)
	return p.distance_to(a + ab * t)
