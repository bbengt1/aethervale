extends SceneTree

## Headless unit tests for Aethervale Godot 4 client protocol v0.5, framing,
## account/email/password/appearance validation, movement math, combat/progression formulas,
## Tab targeting, remote interpolation, login preference persistence (never saving passwords),
## terrain golden vectors, and full-rect UI roots.
## Run: godot4 --headless --path client --script res://tests/test_protocol.gd

var _failures: int = 0


func _init() -> void:
	_test_protocol_version()
	_test_name_validation()
	_test_email_password_and_appearance_validation()
	_test_frame_roundtrip_and_splitting()
	_test_frame_error_cases()
	_test_message_builders()
	_test_combat_and_progression_helpers()
	_test_classes_and_abilities()
	_test_m7_loot_inventory_and_catalog()
	_test_movement_math()
	_test_tab_target_cycling()
	_test_remote_interpolation()
	_test_login_prefs_roundtrip_and_no_password()
	_test_terrain_sampler_golden_vectors()
	await _test_ui_full_rect_roots()

	if _failures > 0:
		printerr("FAILED: %d assertion(s) failed." % _failures)
		quit(1)
	else:
		print("OK: All Aethervale client unit tests passed.")
		quit(0)


func _assert(cond: bool, msg: String) -> void:
	if not cond:
		_failures += 1
		printerr("ASSERTION FAILED: %s" % msg)


func _assert_near(actual: float, expected: float, eps: float, msg: String) -> void:
	if absf(actual - expected) > eps:
		_failures += 1
		printerr("ASSERTION FAILED: %s (expected %.6f, got %.6f)" % [msg, expected, actual])


func _test_protocol_version() -> void:
	_assert(Protocol.PROTOCOL_VERSION == 5, "protocol_version is 5 for v0.5")
	var hello: Dictionary = Protocol.make_hello()
	_assert(int(hello["protocol_version"]) == 5, "Hello carries protocol_version 5")
	_assert(str(hello["client_version"]) == "0.7.0", "Hello carries client_version 0.7.0")


func _test_name_validation() -> void:
	_assert(Protocol.is_valid_name("Brent"), "valid simple name")
	_assert(Protocol.is_valid_name("A_b-123"), "valid mixed name")
	_assert(Protocol.is_valid_name("abc"), "valid min len 3")
	_assert(Protocol.is_valid_name("12345678901234567890"), "valid max len 20")
	_assert(not Protocol.is_valid_name("ab"), "reject len 2")
	_assert(not Protocol.is_valid_name("123456789012345678901"), "reject len 21")
	_assert(not Protocol.is_valid_name("Brent B"), "reject space")
	_assert(not Protocol.is_valid_name("Brent!"), "reject punctuation")


func _test_email_password_and_appearance_validation() -> void:
	_assert(Protocol.is_valid_email("hero@example.com"), "valid standard email")
	_assert(Protocol.is_valid_email("  brent+m4@aethervale.org  "), "trimmed valid email")
	_assert(not Protocol.is_valid_email("bad"), "reject email without @")
	_assert(not Protocol.is_valid_email("a@b"), "reject email without dotted domain")
	_assert(not Protocol.is_valid_email("a@b..com"), "reject email with double dot")
	_assert(not Protocol.is_valid_email("a b@example.com"), "reject email with inner space")
	_assert(not Protocol.is_valid_email("a@b@c.com"), "reject email with two @")

	_assert(Protocol.is_valid_password("12345678"), "valid 8-char password")
	_assert(Protocol.is_valid_password("  spaced8  "), "passwords are not trimmed")
	_assert(not Protocol.is_valid_password("1234567"), "reject 7-char password")
	_assert(not Protocol.is_valid_password("x".repeat(129)), "reject 129-char password")

	_assert(Protocol.APPEARANCE_PALETTES.size() == 6, "6 Knight appearance palettes defined")
	_assert(Protocol.is_valid_appearance({"primary_color": 0, "accent_color": 5}), "valid appearance bounds 0..5")
	_assert(not Protocol.is_valid_appearance({"primary_color": -1, "accent_color": 2}), "reject negative palette index")
	_assert(not Protocol.is_valid_appearance({"primary_color": 2, "accent_color": 6}), "reject out-of-range palette index")
	var norm: Dictionary = Protocol.normalize_appearance({"primary_color": 99, "accent_color": -5})
	_assert(int(norm["primary_color"]) == 5 and int(norm["accent_color"]) == 0, "normalize_appearance clamps to 0..5")


func _test_frame_roundtrip_and_splitting() -> void:
	var m1: Dictionary = Protocol.make_hello()
	var m2: Dictionary = Protocol.make_auth_login("hero@example.com", "supersecret99")
	var m3: Dictionary = Protocol.make_character_enter_world(42)
	var m4: Dictionary = Protocol.make_ability_use(Protocol.ABILITY_FIREBALL, 1000001)
	var f1: PackedByteArray = Protocol.encode_frame(m1)
	var f2: PackedByteArray = Protocol.encode_frame(m2)
	var f3: PackedByteArray = Protocol.encode_frame(m3)
	var f4: PackedByteArray = Protocol.encode_frame(m4)
	_assert(f1.size() > 4, "hello frame encoded")

	var combined := PackedByteArray()
	combined.append_array(f1)
	combined.append_array(f2)
	combined.append_array(f3)
	combined.append_array(f4)

	# Split mid-way through second frame to verify partial TCP read handling
	var split_idx: int = f1.size() + 5
	var part1: PackedByteArray = combined.slice(0, split_idx)
	var part2: PackedByteArray = combined.slice(split_idx, combined.size())

	var r1: Dictionary = Protocol.decode_frames(part1)
	_assert(str(r1["error"]).is_empty(), "part1 no error")
	_assert((r1["messages"] as Array).size() == 1, "part1 yields 1 complete message")
	_assert(str((r1["messages"] as Array)[0]["type"]) == "Hello", "part1 msg is Hello")

	var buf2: PackedByteArray = r1["remaining"]
	buf2.append_array(part2)
	var r2: Dictionary = Protocol.decode_frames(buf2)
	_assert(str(r2["error"]).is_empty(), "part2 no error")
	var msgs2: Array = r2["messages"]
	_assert(msgs2.size() == 3, "part2 yields remaining 3 messages")
	_assert(str(msgs2[0]["type"]) == "AuthLogin" and str(msgs2[0]["email"]) == "hero@example.com", "msg 2 is AuthLogin")
	_assert(str(msgs2[1]["type"]) == "CharacterEnterWorld" and int(msgs2[1]["character_id"]) == 42, "msg 3 is CharacterEnterWorld")
	_assert(str(msgs2[2]["type"]) == "AbilityUse" and str(msgs2[2]["ability_id"]) == "fireball", "msg 4 is AbilityUse")
	_assert((r2["remaining"] as PackedByteArray).is_empty(), "no trailing bytes")


func _test_frame_error_cases() -> void:
	var zero_frame := PackedByteArray([0, 0, 0, 0])
	var rz: Dictionary = Protocol.decode_frames(zero_frame)
	_assert(not str(rz["error"]).is_empty(), "0-length frame rejected")

	var big_frame := PackedByteArray([0, 1, 0, 1]) # 65537
	var rb: Dictionary = Protocol.decode_frames(big_frame)
	_assert(not str(rb["error"]).is_empty(), "oversized frame rejected")


func _test_message_builders() -> void:
	var reg: Dictionary = Protocol.make_auth_register("  hero@example.com ", "MyPass123!")
	_assert(str(reg["type"]) == "AuthRegister" and str(reg["email"]) == "hero@example.com" and str(reg["password"]) == "MyPass123!", "AuthRegister shape")

	var lgn: Dictionary = Protocol.make_auth_login("hero@example.com", "MyPass123!")
	_assert(str(lgn["type"]) == "AuthLogin" and str(lgn["email"]) == "hero@example.com", "AuthLogin shape")

	var lgo: Dictionary = Protocol.make_auth_logout()
	_assert(str(lgo["type"]) == "AuthLogout", "AuthLogout shape")

	var clist: Dictionary = Protocol.make_character_list()
	_assert(str(clist["type"]) == "CharacterList", "CharacterList shape")

	var ccr: Dictionary = Protocol.make_character_create("Aldric", Protocol.CLASS_MAGE, 1, 3)
	_assert(str(ccr["type"]) == "CharacterCreate" and str(ccr["name"]) == "Aldric" and str(ccr["class_id"]) == "mage", "CharacterCreate shape with class_id")
	var app: Dictionary = ccr["appearance"]
	_assert(int(app["primary_color"]) == 1 and int(app["accent_color"]) == 3, "CharacterCreate appearance indices")

	var cdel: Dictionary = Protocol.make_character_delete(9)
	_assert(str(cdel["type"]) == "CharacterDelete" and int(cdel["character_id"]) == 9, "CharacterDelete shape")

	var cent: Dictionary = Protocol.make_character_enter_world(9)
	_assert(str(cent["type"]) == "CharacterEnterWorld" and int(cent["character_id"]) == 9, "CharacterEnterWorld shape")

	var ret: Dictionary = Protocol.make_return_to_character_select()
	_assert(str(ret["type"]) == "ReturnToCharacterSelect", "ReturnToCharacterSelect shape")

	var mv: Dictionary = Protocol.make_move_input(7, 1, -1, 0, 0.5, true)
	_assert(str(mv["type"]) == "MoveInput", "MoveInput type")
	_assert(int(mv["seq"]) == 7, "MoveInput seq")
	_assert(int(mv["forward"]) == 1 and int(mv["strafe"]) == -1, "MoveInput axes")
	_assert(bool(mv["run"]) == true, "MoveInput run")

	var ch: Dictionary = Protocol.make_chat_send("Hello!")
	_assert(str(ch["type"]) == "ChatSend" and str(ch["channel"]) == "zone", "ChatSend shape")

	var ts_set: Dictionary = Protocol.make_target_select(1000002)
	_assert(str(ts_set["type"]) == "TargetSelect" and int(ts_set["target_id"]) == 1000002, "TargetSelect set")

	var ts_clear: Dictionary = Protocol.make_target_select(0)
	_assert(str(ts_clear["type"]) == "TargetSelect" and ts_clear["target_id"] == null, "TargetSelect clear uses null")

	var ab_heal: Dictionary = Protocol.make_ability_use(Protocol.ABILITY_FLASH_HEAL, 0)
	_assert(str(ab_heal["type"]) == "AbilityUse" and str(ab_heal["ability_id"]) == "flash_heal" and ab_heal["target_id"] == null, "AbilityUse Flash Heal self-fallback uses null target")


func _test_combat_and_progression_helpers() -> void:
	_assert(Protocol.xp_to_next(1) == 100, "L1 xp_to_next = 100")
	_assert(Protocol.xp_to_next(2) == 200, "L2 xp_to_next = 200")
	_assert(Protocol.max_hp_for_level(1, Protocol.CLASS_WARRIOR) == 130, "Warrior L1 max_hp = 130")
	_assert(Protocol.max_hp_for_level(3, Protocol.CLASS_WARRIOR) == 182, "Warrior L3 max_hp = 182")
	_assert_near(Protocol.planar_distance(Vector3(0.0, 5.0, 0.0), Vector3(3.0, 0.0, 4.0)), 5.0, 0.0001, "planar distance ignores Y")
	_assert(Protocol.ABILITIES.size() == 12, "12 class abilities defined")


func _test_movement_math() -> void:
	var s1: Dictionary = Protocol.step_movement(Vector3.ZERO, 0.0, 1, 0, true, Protocol.TICK_DT)
	var p1: Vector3 = s1["position"]
	_assert_near(p1.x, 0.0, 0.0001, "forward yaw=0 x=0")
	_assert_near(p1.z, -0.35, 0.0001, "forward yaw=0 z=-0.35")
	_assert_near(float(s1["speed"]), Protocol.RUN_SPEED, 0.0001, "run speed")

	var s2: Dictionary = Protocol.step_movement(Vector3.ZERO, 0.0, 1, 1, true, Protocol.TICK_DT)
	var p2: Vector3 = s2["position"]
	_assert_near(p2.length(), Protocol.RUN_SPEED * Protocol.TICK_DT, 0.0001, "diagonal run normalized")

	var s3: Dictionary = Protocol.step_movement(Vector3.ZERO, 0.0, -1, 1, true, Protocol.TICK_DT)
	var p3: Vector3 = s3["position"]
	_assert_near(p3.length(), Protocol.BACKPEDAL_SPEED * Protocol.TICK_DT, 0.0001, "diagonal backpedal normalized")
	_assert_near(float(s3["speed"]), Protocol.BACKPEDAL_SPEED, 0.0001, "backpedal speed")

	var s4: Dictionary = Protocol.step_movement(Vector3.ZERO, 0.0, -1, 0, false, Protocol.TICK_DT)
	_assert_near(float(s4["speed"]), Protocol.WALK_SPEED, 0.0001, "walk speed cap")

	var s5: Dictionary = Protocol.step_movement(Vector3(99.9, 5.0, -99.9), 0.0, 1, 1, true, Protocol.TICK_DT)
	var p5: Vector3 = s5["position"]
	_assert_near(p5.x, 100.0, 0.0001, "clamp +X to 100")
	_assert_near(p5.z, -100.0, 0.0001, "clamp -Z to -100")
	_assert_near(p5.y, 0.0, 0.0001, "clamp Y to 0")


func _test_tab_target_cycling() -> void:
	var cands: Array = [
		{"entity_id": 1000002, "distance": 18.0},
		{"entity_id": 1000000, "distance": 6.5},
		{"entity_id": 1000001, "distance": 11.2},
	]
	_assert(StarterZone.pick_next_tab_target(cands, 0) == 1000000, "Tab picks nearest NPC first")
	_assert(StarterZone.pick_next_tab_target(cands, 1000000) == 1000001, "Tab cycles to second nearest")
	_assert(StarterZone.pick_next_tab_target(cands, 1000001) == 1000002, "Tab cycles to third nearest")
	_assert(StarterZone.pick_next_tab_target(cands, 1000002) == 1000000, "Tab wraps around to nearest")
	_assert(StarterZone.pick_next_tab_target([], 0) == 0, "Tab with no NPCs returns 0")


func _test_remote_interpolation() -> void:
	var snaps: Array = [
		{"time_ms": 1000.0, "position": Vector3(0.0, 0.0, 0.0), "yaw": 0.0, "speed": 7.0},
		{"time_ms": 1100.0, "position": Vector3(10.0, 0.0, 0.0), "yaw": 1.0, "speed": 7.0},
	]
	var mid: Dictionary = RemotePlayer.sample_snapshot_buffer(snaps, 1050.0)
	var mid_pos: Vector3 = mid["position"]
	_assert_near(mid_pos.x, 5.0, 0.001, "remote interp midpoint x")
	_assert_near(float(mid["yaw"]), 0.5, 0.001, "remote interp midpoint yaw")


func _test_login_prefs_roundtrip_and_no_password() -> void:
	var path: String = "user://test_login_prefs_%d.cfg" % Time.get_ticks_usec()
	_remove_user_file(path)

	# Missing file -> defaults.
	var missing: Dictionary = LoginScreen.load_login_prefs(path)
	_assert(str(missing["host"]) == Protocol.DEFAULT_HOST, "missing prefs fall back to default host")
	_assert(int(missing["port"]) == Protocol.DEFAULT_PORT, "missing prefs fall back to default port")
	_assert(str(missing["email"]) == "", "missing prefs fall back to empty email")

	# Round-trip save/load (host, port, email only — never password!).
	var err: Error = LoginScreen.save_login_prefs(path, "10.0.1.50", 7778, "brent@example.com")
	_assert(err == OK, "login prefs save succeeds")
	_assert(FileAccess.file_exists(path), "login prefs file written to user://")
	var loaded: Dictionary = LoginScreen.load_login_prefs(path)
	_assert(str(loaded["host"]) == "10.0.1.50", "login prefs round-trip host")
	_assert(int(loaded["port"]) == 7778, "login prefs round-trip port")
	_assert(str(loaded["email"]) == "brent@example.com", "login prefs round-trip email")

	# Verify raw file contents never contain any password key.
	var raw_text: String = FileAccess.get_file_as_string(path).to_lower()
	_assert(not raw_text.contains("password"), "login_prefs.cfg must NEVER store password")

	# Invalid stored port -> default port, other fields kept.
	var cfg := ConfigFile.new()
	cfg.set_value("connection", "host", "10.0.1.51")
	cfg.set_value("connection", "port", 99999)
	cfg.set_value("account", "email", "kael@example.com")
	cfg.save(path)
	loaded = LoginScreen.load_login_prefs(path)
	_assert(int(loaded["port"]) == Protocol.DEFAULT_PORT, "invalid stored port falls back to default")
	_assert(str(loaded["host"]) == "10.0.1.51" and str(loaded["email"]) == "kael@example.com", "valid fields kept alongside invalid port")

	_remove_user_file(path)
	_assert(not FileAccess.file_exists(path), "temp login prefs file cleaned up")


func _remove_user_file(path: String) -> void:
	if FileAccess.file_exists(path):
		DirAccess.remove_absolute(ProjectSettings.globalize_path(path))


func _assert_full_rect(c: Control, label: String, check_size: bool = true) -> void:
	_assert(
		is_equal_approx(c.anchor_left, 0.0) and is_equal_approx(c.anchor_top, 0.0)
		and is_equal_approx(c.anchor_right, 1.0) and is_equal_approx(c.anchor_bottom, 1.0),
		"%s has full-rect anchors (0,0,1,1)" % label
	)
	_assert(
		is_zero_approx(c.offset_left) and is_zero_approx(c.offset_top)
		and is_zero_approx(c.offset_right) and is_zero_approx(c.offset_bottom),
		"%s has zeroed offsets (got %.1f, %.1f, %.1f, %.1f)" % [label, c.offset_left, c.offset_top, c.offset_right, c.offset_bottom]
	)
	if not check_size:
		return
	var vp: Vector2 = c.get_viewport_rect().size
	_assert(c.size.is_equal_approx(vp), "%s fills the viewport (%s vs %s)" % [label, c.size, vp])


func _test_ui_full_rect_roots() -> void:
	var prefs_path: String = "user://test_login_prefs_ui_%d.cfg" % Time.get_ticks_usec()
	_remove_user_file(prefs_path)

	var ui_layer := CanvasLayer.new()
	root.add_child(ui_layer)

	var login := LoginScreen.new()
	login.set_prefs_path(prefs_path)
	ui_layer.add_child(login)

	var char_select := CharacterSelectScreen.new()
	ui_layer.add_child(char_select)

	var hud := GameHUD.new()
	ui_layer.add_child(hud)

	await process_frame
	await process_frame

	_assert_full_rect(login, "LoginScreen root")
	_assert_full_rect(char_select, "CharacterSelectScreen root")
	_assert_full_rect(hud, "GameHUD root")
	for child in login.get_children():
		if child is ColorRect or child is CenterContainer:
			_assert_full_rect(child, "LoginScreen child %s" % child.get_class(), false)

	var fields: Dictionary = login.get_login_fields()
	_assert(
		str(fields["host"]) == Protocol.DEFAULT_HOST and str(fields["port"]) == str(Protocol.DEFAULT_PORT)
		and str(fields["email"]) == "" and str(fields["password"]) == "",
		"LoginScreen shows defaults and blank password when no prefs saved"
	)
	login.queue_free()

	# Saved prefs prefill a fresh LoginScreen on "next launch" (email yes, password blank).
	LoginScreen.save_login_prefs(prefs_path, "10.0.1.77", 7780, "remembered@example.com")
	var login2 := LoginScreen.new()
	login2.set_prefs_path(prefs_path)
	ui_layer.add_child(login2)
	await process_frame
	fields = login2.get_login_fields()
	_assert(
		str(fields["host"]) == "10.0.1.77" and str(fields["port"]) == "7780"
		and str(fields["email"]) == "remembered@example.com" and str(fields["password"]) == "",
		"LoginScreen prefills saved host, port, and email with empty password"
	)

	login2.queue_free()
	char_select.queue_free()
	var top_right: Control = hud.get_node_or_null("TopRightHUD") as Control
	_assert(top_right != null and top_right.grow_horizontal == Control.GROW_DIRECTION_BEGIN and top_right.offset_right <= -14.0, "TopRightHUD grows left and stays inside right edge")
	hud.queue_free()
	ui_layer.queue_free()
	await process_frame
	_remove_user_file(prefs_path)


func _test_terrain_sampler_golden_vectors() -> void:
	# Verify client/data/zone_1.json stays byte-for-byte identical to protocol/terrain/zone_1.json.
	var client_json_path: String = ProjectSettings.globalize_path("res://data/zone_1.json")
	var repo_root_dir: String = client_json_path.get_base_dir().get_base_dir().get_base_dir()
	for pair in [
		["res://data/zone_1_heightmap.json", "protocol/terrain/zone_1_heightmap.json"],
		["res://data/zone_1_heightmap.r16", "protocol/terrain/zone_1_heightmap.r16"],
	]:
		var c_path: String = ProjectSettings.globalize_path(str(pair[0]))
		var r_path: String = repo_root_dir.path_join(str(pair[1]))
		_assert(FileAccess.file_exists(c_path), "%s exists" % str(pair[0]))
		if FileAccess.file_exists(r_path):
			_assert(FileAccess.get_file_as_bytes(c_path) == FileAccess.get_file_as_bytes(r_path), "%s matches %s byte-for-byte" % [str(pair[0]), str(pair[1])])

	var terrain: TerrainSampler = TerrainSampler.load_zone_1()
	_assert(terrain != null, "TerrainSampler.load_zone_1() loads cleanly")
	_assert(terrain.schema_version == 2, "Zone 1 terrain uses schema_version 2 heightmap")
	_assert(terrain.has_heightmap(), "Zone 1 heightmap .r16 loaded into sampler")
	_assert_near(terrain.water_level, -0.35, 0.0001, "water_level is -0.35 m")

	var goldens: Array = terrain.get_golden_samples()
	_assert(goldens.size() == 14, "zone_1_heightmap.json has 14 golden terrain samples (got %d)" % goldens.size())
	for sample in goldens:
		var sx: float = float(sample["x"])
		var sz: float = float(sample["z"])
		var expected_y: float = float(sample["y"])
		var actual_y: float = terrain.height_at(sx, sz)
		_assert_near(actual_y, expected_y, 0.002, "golden terrain sample (%s) at (%.2f, %.2f)" % [str(sample.get("label", "")), sx, sz])

	# Non-finite coordinate safety
	_assert_near(terrain.height_at(NAN, 0.0), 0.0, 0.0001, "NaN x returns 0.0")
	_assert_near(terrain.height_at(0.0, INF), 0.0, 0.0001, "INF z returns 0.0")

	# Flat camp clearing check (r <= 12 m)
	_assert_near(terrain.height_at(0.0, 0.0), 0.0, 0.002, "origin height is 0.0")
	_assert_near(terrain.height_at(6.5, -5.0), 0.0, 0.002, "training dummy camp clearing height is 0.0")
	_assert_near(terrain.height_at(11.0, 0.0), 0.0, 0.002, "inner camp clearing edge height is 0.0")

	# Heroic class character models present
	for cid in Protocol.CLASS_ORDER:
		var mp: String = str(PlayerAvatar.CLASS_MODEL_PATHS.get(cid, ""))
		_assert(not mp.is_empty() and FileAccess.file_exists(mp), "class %s model exists (%s)" % [cid, mp])

	# Pond basin underwater check
	_assert(terrain.is_underwater(-22.0, 8.0), "pond center (-22, 8) is below water_level")
	_assert(not terrain.is_underwater(0.0, 0.0), "camp origin is above water_level")

	# Bounds clamping check
	_assert_near(terrain.height_at(500.0, 500.0), terrain.height_at(100.0, 100.0), 0.0001, "terrain clamps +x/+z outside bounds")
	_assert_near(terrain.height_at(-500.0, -500.0), terrain.height_at(-100.0, -100.0), 0.0001, "terrain clamps -x/-z outside bounds")

	# Analytical normal & path weight checks
	var n_flat: Vector3 = terrain.normal_at(0.0, 0.0)
	_assert_near(n_flat.length(), 1.0, 0.001, "terrain normal at origin is unit length")
	_assert(n_flat.y > 0.99, "terrain normal at flat camp origin points straight up")
	var n_hill: Vector3 = terrain.normal_at(45.0, -35.0)
	_assert_near(n_hill.length(), 1.0, 0.001, "terrain normal on hill is unit length")
	_assert(n_hill.y > 0.5, "terrain normal on hill points upward")
	_assert(terrain.path_weight_at(15.0, -15.0) > 0.8, "NE wolf trail center has high dirt path weight")
	_assert(terrain.path_weight_at(60.0, 60.0) < 0.05, "far meadow has near-zero dirt path weight")


func _test_classes_and_abilities() -> void:
	_assert(Protocol.CLASS_ORDER.size() == 3, "Three playable classes")
	_assert(Protocol.is_valid_class_id("warrior"), "warrior is valid class")
	_assert(Protocol.is_valid_class_id("mage"), "mage is valid class")
	_assert(Protocol.is_valid_class_id("cleric"), "cleric is valid class")
	_assert(not Protocol.is_valid_class_id("rogue"), "rogue is invalid class")
	_assert(Protocol.normalize_class_id("invalid") == "warrior", "Unknown class normalizes to warrior")

	# Class HP scaling per ADR-0006
	_assert(Protocol.max_hp_for_level(1, "warrior") == 130, "Warrior Lv1 HP")
	_assert(Protocol.max_hp_for_level(2, "warrior") == 156, "Warrior Lv2 HP")
	_assert(Protocol.max_hp_for_level(1, "mage") == 85, "Mage Lv1 HP")
	_assert(Protocol.max_hp_for_level(2, "mage") == 101, "Mage Lv2 HP")
	_assert(Protocol.max_hp_for_level(1, "cleric") == 105, "Cleric Lv1 HP")
	_assert(Protocol.max_hp_for_level(2, "cleric") == 125, "Cleric Lv2 HP")

	# 12 abilities, 4 per class
	for cid in Protocol.CLASS_ORDER:
		var list: Array[String] = Protocol.get_class_abilities(cid)
		_assert(list.size() == 4, "%s has 4 abilities" % cid)
		for slot in range(4):
			var aid: String = Protocol.get_ability_for_slot(cid, slot)
			_assert(aid == list[slot], "%s slot %d matches" % [cid, slot])
			var meta: Dictionary = Protocol.get_ability_info(aid)
			_assert(str(meta.get("class_id", "")) == cid, "%s ability class_id" % aid)

	_assert(Protocol.get_ability_for_slot("warrior", 0) == "heroic_strike", "Warrior slot 1")
	_assert(Protocol.get_ability_for_slot("mage", 1) == "frost_nova", "Mage slot 2")
	_assert(Protocol.get_ability_for_slot("cleric", 2) == "flash_heal", "Cleric slot 3")

	# Status effects normalization
	var raw_fx: Array = [
		{"id": "shield_wall", "remaining_ms": 4200},
		{"id": "burning", "remaining_ms": -100},
		{"id": "", "remaining_ms": 500},
	]
	var norm_fx: Array[Dictionary] = Protocol.normalize_effects(raw_fx)
	_assert(norm_fx.size() == 2, "Empty effect ids filtered out")
	_assert(str(norm_fx[0]["id"]) == "shield_wall", "First effect id")
	_assert(int(norm_fx[0]["remaining_ms"]) == 4200, "First effect remaining_ms")
	_assert(int(norm_fx[1]["remaining_ms"]) == 0, "Negative remaining_ms clamped to 0")

func _test_m7_loot_inventory_and_catalog() -> void:
	# 5 new v0.5 C->S message builders
	var lp: Dictionary = Protocol.make_loot_pickup(2000001)
	_assert(str(lp["type"]) == "LootPickup" and int(lp["loot_id"]) == 2000001, "LootPickup builder")
	var eq: Dictionary = Protocol.make_item_equip(3)
	_assert(str(eq["type"]) == "ItemEquip" and int(eq["bag_slot"]) == 3, "ItemEquip builder")
	var ueq: Dictionary = Protocol.make_item_unequip("weapon")
	_assert(str(ueq["type"]) == "ItemUnequip" and str(ueq["equip_slot"]) == "weapon", "ItemUnequip builder")
	var iu: Dictionary = Protocol.make_item_use(0)
	_assert(str(iu["type"]) == "ItemUse" and int(iu["bag_slot"]) == 0, "ItemUse builder")
	var idrop: Dictionary = Protocol.make_item_drop(15)
	_assert(str(idrop["type"]) == "ItemDrop" and int(idrop["bag_slot"]) == 15, "ItemDrop builder")

	# 13-item ADR-0008 catalog parity
	_assert(ItemCatalog.ITEMS.size() == 13, "ADR-0008 catalog contains exactly 13 items")
	_assert(ItemCatalog.BAG_CAPACITY == 16, "bag capacity is 16")
	_assert(ItemCatalog.EQUIP_SLOTS.size() == 4, "4 equipment slots")
	_assert(ItemCatalog.can_class_equip("iron_broadsword", "warrior"), "warrior can equip iron_broadsword")
	_assert(not ItemCatalog.can_class_equip("iron_broadsword", "mage"), "mage cannot equip iron_broadsword")
	_assert(ItemCatalog.can_class_equip("runed_frost_staff", "mage"), "mage can equip runed_frost_staff")
	_assert(ItemCatalog.can_class_equip("sunsteel_warhammer", "cleric"), "cleric can equip sunsteel_warhammer")
	_assert(ItemCatalog.can_class_equip("wolfhide_jerkin", "mage"), "universal armor equippable by any class")
	_assert(ItemCatalog.can_class_equip("aether_charm", "warrior"), "rare trinket equippable by any class")
	_assert(ItemCatalog.can_class_use("minor_healing_potion", "warrior"), "minor_healing_potion is usable")
	_assert(ItemCatalog.can_class_use("minor_mana_draught", "mage") and not ItemCatalog.can_class_use("minor_mana_draught", "warrior"), "minor_mana_draught is usable")
	_assert(not ItemCatalog.can_class_use("wolf_pelt", "warrior"), "trophy wolf_pelt is not usable")
	_assert(str(ItemCatalog.get_item("aether_charm").get("rarity", "")) == "rare", "aether_charm is rare")
	var tt: String = ItemCatalog.format_tooltip("direwolf_fang_blade", 1, "warrior")
	_assert(tt.contains("Direwolf Fang Blade") and tt.contains("+8 Power") and tt.contains("+15 HP"), "tooltip includes name and stats")
	_assert(str(Protocol.get_ability_info("minor_healing_potion").get("label", "")) == "Minor Healing Potion", "potion heal combat event label")
