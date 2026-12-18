extends SceneTree

## Headless unit tests for Aethervale Godot 4 client protocol, framing,
## movement math, and remote player interpolation.
## Run: godot4 --headless --path client --script res://tests/test_protocol.gd

var _failures: int = 0


func _init() -> void:
	_test_name_validation()
	_test_frame_roundtrip_and_splitting()
	_test_frame_error_cases()
	_test_message_builders()
	_test_movement_math()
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
	var f1: PackedByteArray = Protocol.encode_frame(m1)
	var f2: PackedByteArray = Protocol.encode_frame(m2)
	_assert(f1.size() > 4, "hello frame encoded")

	var combined := PackedByteArray()
	combined.append_array(f1)
	combined.append_array(f2)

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
	_assert((r2["messages"] as Array).size() == 1, "part2 yields second message")
	_assert(str((r2["messages"] as Array)[0]["name"]) == "Brent", "part2 msg is Login Brent")
	_assert((r2["remaining"] as PackedByteArray).is_empty(), "no trailing bytes")


func _test_frame_error_cases() -> void:
	# 0-length frame must error
	var zero_frame := PackedByteArray([0, 0, 0, 0])
	var rz: Dictionary = Protocol.decode_frames(zero_frame)
	_assert(not str(rz["error"]).is_empty(), "0-length frame rejected")

	# Oversized frame (> 65536) must error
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


func _test_movement_math() -> void:
	# Forward at yaw = 0 moves along -Z at RUN_SPEED (7.0 m/s * 0.05 s = 0.35 m)
	var s1: Dictionary = Protocol.step_movement(Vector3.ZERO, 0.0, 1, 0, true, Protocol.TICK_DT)
	var p1: Vector3 = s1["position"]
	_assert_near(p1.x, 0.0, 0.0001, "forward yaw=0 x=0")
	_assert_near(p1.z, -0.35, 0.0001, "forward yaw=0 z=-0.35")
	_assert_near(float(s1["speed"]), Protocol.RUN_SPEED, 0.0001, "run speed")

	# Diagonal forward+right normalized by 1/sqrt(2)
	var s2: Dictionary = Protocol.step_movement(Vector3.ZERO, 0.0, 1, 1, true, Protocol.TICK_DT)
	var p2: Vector3 = s2["position"]
	var dist2: float = p2.length()
	_assert_near(dist2, Protocol.RUN_SPEED * Protocol.TICK_DT, 0.0001, "diagonal run normalized")

	# Diagonal backpedal uses BACKPEDAL_SPEED (4.5 m/s) normalized
	var s3: Dictionary = Protocol.step_movement(Vector3.ZERO, 0.0, -1, 1, true, Protocol.TICK_DT)
	var p3: Vector3 = s3["position"]
	_assert_near(p3.length(), Protocol.BACKPEDAL_SPEED * Protocol.TICK_DT, 0.0001, "diagonal backpedal normalized")
	_assert_near(float(s3["speed"]), Protocol.BACKPEDAL_SPEED, 0.0001, "backpedal speed")

	# Walk mode caps at WALK_SPEED (2.5 m/s) even when backpedaling
	var s4: Dictionary = Protocol.step_movement(Vector3.ZERO, 0.0, -1, 0, false, Protocol.TICK_DT)
	_assert_near(float(s4["speed"]), Protocol.WALK_SPEED, 0.0001, "walk speed cap")

	# Zone bounds clamping at +/-100
	var s5: Dictionary = Protocol.step_movement(Vector3(99.9, 5.0, -99.9), 0.0, 1, 1, true, Protocol.TICK_DT)
	var p5: Vector3 = s5["position"]
	_assert_near(p5.x, 100.0, 0.0001, "clamp +X to 100")
	_assert_near(p5.z, -100.0, 0.0001, "clamp -Z to -100")
	_assert_near(p5.y, 0.0, 0.0001, "clamp Y to 0")


func _test_remote_interpolation() -> void:
	var snaps: Array = [
		{"time_ms": 1000.0, "position": Vector3(0.0, 0.0, 0.0), "yaw": 0.0, "speed": 7.0},
		{"time_ms": 1100.0, "position": Vector3(10.0, 0.0, 0.0), "yaw": 1.0, "speed": 7.0},
	]
	var mid: Dictionary = RemotePlayer.sample_snapshot_buffer(snaps, 1050.0)
	var mid_pos: Vector3 = mid["position"]
	_assert_near(mid_pos.x, 5.0, 0.001, "remote interp midpoint x")
	_assert_near(float(mid["yaw"]), 0.5, 0.001, "remote interp midpoint yaw")
