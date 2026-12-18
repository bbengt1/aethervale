extends SceneTree

## Headless unit tests for Aethervale Godot 4 client protocol v0.2, framing,
## movement math, combat/progression formulas, Tab targeting, and remote interpolation.
## Run: godot4 --headless --path client --script res://tests/test_protocol.gd

var _failures: int = 0


func _init() -> void:
	_test_protocol_version()
	_test_name_validation()
	_test_frame_roundtrip_and_splitting()
	_test_frame_error_cases()
	_test_message_builders()
	_test_combat_and_progression_helpers()
	_test_movement_math()
	_test_tab_target_cycling()
	_test_remote_interpolation()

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
	_assert(Protocol.PROTOCOL_VERSION == 2, "protocol_version is 2 for v0.2")
	var hello: Dictionary = Protocol.make_hello()
	_assert(int(hello["protocol_version"]) == 2, "Hello carries protocol_version 2")
	_assert(str(hello["client_version"]) == "0.2.0", "Hello carries client_version 0.2.0")


func _test_name_validation() -> void:
	_assert(Protocol.is_valid_name("Brent"), "valid simple name")
	_assert(Protocol.is_valid_name("A_b-123"), "valid mixed name")
	_assert(Protocol.is_valid_name("abc"), "valid min len 3")
	_assert(Protocol.is_valid_name("12345678901234567890"), "valid max len 20")
	_assert(not Protocol.is_valid_name("ab"), "reject len 2")
	_assert(not Protocol.is_valid_name("123456789012345678901"), "reject len 21")
	_assert(not Protocol.is_valid_name("Brent B"), "reject space")
	_assert(not Protocol.is_valid_name("Brent!"), "reject punctuation")


func _test_frame_roundtrip_and_splitting() -> void:
	var m1: Dictionary = Protocol.make_hello()
	var m2: Dictionary = Protocol.make_login("Brent")
	var m3: Dictionary = Protocol.make_target_select(1000001)
	var m4: Dictionary = Protocol.make_ability_use(Protocol.ABILITY_ARCANE_BOLT, 1000001)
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
	_assert(str(msgs2[0]["name"]) == "Brent", "msg 2 is Login Brent")
	_assert(str(msgs2[1]["type"]) == "TargetSelect" and int(msgs2[1]["target_id"]) == 1000001, "msg 3 is TargetSelect")
	_assert(str(msgs2[2]["type"]) == "AbilityUse" and str(msgs2[2]["ability_id"]) == "arcane_bolt", "msg 4 is AbilityUse")
	_assert((r2["remaining"] as PackedByteArray).is_empty(), "no trailing bytes")


func _test_frame_error_cases() -> void:
	var zero_frame := PackedByteArray([0, 0, 0, 0])
	var rz: Dictionary = Protocol.decode_frames(zero_frame)
	_assert(not str(rz["error"]).is_empty(), "0-length frame rejected")

	var big_frame := PackedByteArray([0, 1, 0, 1]) # 65537
	var rb: Dictionary = Protocol.decode_frames(big_frame)
	_assert(not str(rb["error"]).is_empty(), "oversized frame rejected")


func _test_message_builders() -> void:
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

	var ab_mend: Dictionary = Protocol.make_ability_use(Protocol.ABILITY_MEND, 0)
	_assert(str(ab_mend["type"]) == "AbilityUse" and str(ab_mend["ability_id"]) == "mend" and ab_mend["target_id"] == null, "AbilityUse Mend uses null target")


func _test_combat_and_progression_helpers() -> void:
	_assert(Protocol.xp_to_next(1) == 100, "L1 xp_to_next = 100")
	_assert(Protocol.xp_to_next(2) == 200, "L2 xp_to_next = 200")
	_assert(Protocol.max_hp_for_level(1) == 100, "L1 max_hp = 100")
	_assert(Protocol.max_hp_for_level(3) == 140, "L3 max_hp = 140")
	_assert_near(Protocol.planar_distance(Vector3(0.0, 5.0, 0.0), Vector3(3.0, 0.0, 4.0)), 5.0, 0.0001, "planar distance ignores Y")
	_assert(Protocol.ABILITIES.has("melee_strike") and Protocol.ABILITIES.has("arcane_bolt") and Protocol.ABILITIES.has("mend"), "3 starter abilities defined")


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
