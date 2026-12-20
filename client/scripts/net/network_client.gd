class_name NetworkClient
extends Node

## Authoritative v0.5 TCP network client with length-prefixed JSON framing,
## 4-state session flow (Hello -> AuthRegister/AuthLogin -> Character Select -> InWorld),
## combat/targeting messages, and 1.5s Ping/Pong keep-alive.

enum State {
	DISCONNECTED,
	CONNECTING,
	CONNECTED,
	HANDSHAKED,
	AUTHENTICATED,
	IN_WORLD,
}

signal connection_state_changed(state: int, detail: String)
signal hello_rejected(reason: String, supported_version: int)
signal auth_succeeded(account_id: int, email: String, max_characters: int, characters: Array)
signal auth_rejected(reason: String)
signal auth_logged_out()
signal character_list_received(max_characters: int, characters: Array)
signal character_created(character: Dictionary)
signal character_deleted(character_id: int)
signal character_action_rejected(action: String, reason: String)
signal returned_to_character_select(max_characters: int, characters: Array)
signal login_succeeded(
	entity_id: int,
	zone_id: int,
	server_tick: int,
	position: Vector3,
	yaw: float,
	stats: Dictionary
)
signal entity_spawned(
	entity_id: int,
	kind: String,
	archetype: String,
	display_name: String,
	position: Vector3,
	yaw: float,
	stats: Dictionary
)
signal entity_despawned(entity_id: int, reason: String)
signal world_snapshot_received(server_tick: int, last_processed_seq: int, entities: Array)
signal ability_cooldown_received(ability_id: String, cooldown_ms: int, ready_at_tick: int, gcd_ms: int, gcd_ready_at_tick: int)
signal combat_event_received(event: Dictionary)
signal progression_updated(
	entity_id: int,
	level: int,
	xp: int,
	xp_to_next: int,
	max_hp: int,
	leveled_up: bool
)
signal chat_received(channel: String, from_entity_id: int, from_name: String, text: String, server_tick: int)
signal inventory_synced(inventory: Dictionary)
signal loot_spawned(loot: Dictionary)
signal loot_despawned(loot_id: int, reason: String)
signal server_error_received(code: String, message: String)
signal rtt_updated(rtt_ms: int)
signal disconnected(reason: String)

var state: int = State.DISCONNECTED
var server_tick_rate: int = Protocol.SERVER_TICK_RATE
var account_id: int = 0
var account_email: String = ""
var local_entity_id: int = 0
var local_character_id: int = 0
var local_name: String = ""
var current_host: String = Protocol.DEFAULT_HOST
var current_port: int = Protocol.DEFAULT_PORT
var rtt_ms: int = 0

var _peer: StreamPeerTCP = StreamPeerTCP.new()
var _read_buf: PackedByteArray = PackedByteArray()
var _write_buf: PackedByteArray = PackedByteArray()
var _pending_auth_email: String = ""
var _pending_auth_password: String = ""
var _pending_auth_is_register: bool = false
var _has_pending_auth: bool = false
var _ping_timer: float = 0.0
var _ping_nonce: int = 0
var _connect_elapsed: float = 0.0

const CONNECT_TIMEOUT_SEC: float = 8.0


func connect_and_auth(host: String, port: int, email: String, password: String, is_register: bool) -> void:
	var clean_host: String = host.strip_edges()
	var clean_email: String = email.strip_edges()

	# Reuse an already-handshaked TCP connection to the same server (e.g. after AuthReject or AuthLogout).
	if state == State.HANDSHAKED and current_host == clean_host and current_port == port:
		submit_auth(clean_email, password, is_register)
		return

	disconnect_from_server("")
	current_host = clean_host
	current_port = port
	_pending_auth_email = clean_email
	_pending_auth_password = password
	_pending_auth_is_register = is_register
	_has_pending_auth = true
	_read_buf = PackedByteArray()
	_write_buf = PackedByteArray()
	_ping_timer = 0.0
	_ping_nonce = 0
	_connect_elapsed = 0.0

	_peer = StreamPeerTCP.new()
	var err: int = _peer.connect_to_host(current_host, current_port)
	if err != OK:
		_clear_pending_auth()
		_set_state(State.DISCONNECTED, "Failed to initiate TCP connection (err %d)" % err)
		disconnected.emit("Could not connect to %s:%d" % [current_host, current_port])
		return

	_set_state(State.CONNECTING, "Connecting to %s:%d..." % [current_host, current_port])


func submit_auth(email: String, password: String, is_register: bool) -> void:
	if state != State.HANDSHAKED:
		connect_and_auth(current_host, current_port, email, password, is_register)
		return
	var clean_email: String = email.strip_edges()
	_clear_pending_auth()
	if is_register:
		send_message(Protocol.make_auth_register(clean_email, password))
	else:
		send_message(Protocol.make_auth_login(clean_email, password))


func disconnect_from_server(reason: String = "Disconnected") -> void:
	var was_active: bool = state != State.DISCONNECTED
	if _peer != null:
		_peer.disconnect_from_host()
	_clear_pending_auth()
	_read_buf = PackedByteArray()
	_write_buf = PackedByteArray()
	account_id = 0
	account_email = ""
	local_entity_id = 0
	local_character_id = 0
	local_name = ""
	_ping_timer = 0.0
	_set_state(State.DISCONNECTED, reason)
	if was_active and not reason.is_empty():
		disconnected.emit(reason)


func send_message(message: Dictionary) -> bool:
	if state == State.DISCONNECTED or state == State.CONNECTING:
		return false
	var frame: PackedByteArray = Protocol.encode_frame(message)
	if frame.is_empty():
		return false
	_write_buf.append_array(frame)
	_flush_writes()
	return true


func send_auth_logout() -> void:
	if state != State.AUTHENTICATED:
		return
	send_message(Protocol.make_auth_logout())


func send_character_list() -> void:
	if state != State.AUTHENTICATED:
		return
	send_message(Protocol.make_character_list())


func send_character_create(char_name: String, class_id: String, primary_color: int, accent_color: int) -> void:
	if state != State.AUTHENTICATED:
		return
	send_message(Protocol.make_character_create(char_name, class_id, primary_color, accent_color))


func send_character_delete(character_id: int) -> void:
	if state != State.AUTHENTICATED:
		return
	send_message(Protocol.make_character_delete(character_id))


func send_character_enter_world(character_id: int) -> void:
	if state != State.AUTHENTICATED:
		return
	send_message(Protocol.make_character_enter_world(character_id))


func send_return_to_character_select() -> void:
	if state != State.IN_WORLD:
		return
	send_message(Protocol.make_return_to_character_select())


func send_move_input(seq: int, forward: int, strafe: int, turn: int, yaw: float, run: bool) -> void:
	if state != State.IN_WORLD:
		return
	send_message(Protocol.make_move_input(seq, forward, strafe, turn, yaw, run))


func send_target_select(target_id: int) -> void:
	if state != State.IN_WORLD:
		return
	send_message(Protocol.make_target_select(target_id))


func send_ability_use(ability_id: String, target_id: int = 0) -> void:
	if state != State.IN_WORLD:
		return
	send_message(Protocol.make_ability_use(ability_id, target_id))


func send_chat(text: String) -> void:
	if state != State.IN_WORLD:
		return
	send_message(Protocol.make_chat_send(text, "zone"))

func send_loot_pickup(loot_id: int) -> void:
	if state != State.IN_WORLD:
		return
	send_message(Protocol.make_loot_pickup(loot_id))


func send_item_equip(bag_slot: int) -> void:
	if state != State.IN_WORLD:
		return
	send_message(Protocol.make_item_equip(bag_slot))


func send_item_unequip(equip_slot: String) -> void:
	if state != State.IN_WORLD:
		return
	send_message(Protocol.make_item_unequip(equip_slot))


func send_item_use(bag_slot: int) -> void:
	if state != State.IN_WORLD:
		return
	send_message(Protocol.make_item_use(bag_slot))


func send_item_drop(bag_slot: int) -> void:
	if state != State.IN_WORLD:
		return
	send_message(Protocol.make_item_drop(bag_slot))


func _clear_pending_auth() -> void:
	_pending_auth_email = ""
	_pending_auth_password = ""
	_pending_auth_is_register = false
	_has_pending_auth = false


func _process(delta: float) -> void:
	if state == State.DISCONNECTED:
		return

	_peer.poll()
	var status: int = _peer.get_status()

	if state == State.CONNECTING:
		_connect_elapsed += delta
		if status == StreamPeerTCP.STATUS_CONNECTED:
			_peer.set_no_delay(true)
			_set_state(State.CONNECTED, "Connected; handshaking...")
			send_message(Protocol.make_hello())
		elif status == StreamPeerTCP.STATUS_ERROR or status == StreamPeerTCP.STATUS_NONE:
			disconnect_from_server("Could not reach server at %s:%d" % [current_host, current_port])
			return
		elif _connect_elapsed >= CONNECT_TIMEOUT_SEC:
			disconnect_from_server("Connection timed out (%s:%d)" % [current_host, current_port])
			return
		return

	if status != StreamPeerTCP.STATUS_CONNECTED:
		disconnect_from_server("Connection closed by server")
		return

	_flush_writes()
	_poll_reads()

	if state == State.HANDSHAKED or state == State.AUTHENTICATED or state == State.IN_WORLD:
		_ping_timer += delta
		if _ping_timer >= Protocol.PING_INTERVAL_SEC:
			_ping_timer = 0.0
			_ping_nonce += 1
			send_message(Protocol.make_ping(_ping_nonce, Time.get_ticks_msec()))


func _flush_writes() -> void:
	if _write_buf.is_empty():
		return
	var res: Array = _peer.put_partial_data(_write_buf)
	var err: int = int(res[0])
	var sent: int = int(res[1])
	if err != OK:
		disconnect_from_server("Write error (code %d)" % err)
		return
	if sent > 0:
		if sent >= _write_buf.size():
			_write_buf = PackedByteArray()
		else:
			_write_buf = _write_buf.slice(sent, _write_buf.size())


func _poll_reads() -> void:
	var avail: int = _peer.get_available_bytes()
	while avail > 0:
		var chunk_size: int = mini(avail, Protocol.MAX_FRAME_BYTES)
		var res: Array = _peer.get_partial_data(chunk_size)
		var err: int = int(res[0])
		var data: PackedByteArray = res[1]
		if err != OK:
			disconnect_from_server("Read error (code %d)" % err)
			return
		if data.is_empty():
			break
		_read_buf.append_array(data)
		avail = _peer.get_available_bytes()

	if _read_buf.is_empty():
		return

	var decoded: Dictionary = Protocol.decode_frames(_read_buf)
	var decode_err: String = str(decoded["error"])
	_read_buf = decoded["remaining"]

	var messages: Array = decoded["messages"]
	for msg in messages:
		_handle_message(msg)

	if not decode_err.is_empty():
		disconnect_from_server("Protocol framing error: %s" % decode_err)


func _handle_message(msg: Dictionary) -> void:
	var msg_type: String = str(msg.get("type", ""))
	match msg_type:
		"HelloAck":
			server_tick_rate = int(msg.get("server_tick_rate", Protocol.SERVER_TICK_RATE))
			_set_state(State.HANDSHAKED, "Handshake OK; authenticating...")
			if _has_pending_auth:
				var email: String = _pending_auth_email
				var pw: String = _pending_auth_password
				var is_reg: bool = _pending_auth_is_register
				_clear_pending_auth()
				submit_auth(email, pw, is_reg)
		"HelloReject":
			var reason: String = str(msg.get("reason", "unsupported_protocol_version"))
			var supported: int = int(msg.get("supported_version", 0))
			hello_rejected.emit(reason, supported)
			disconnect_from_server("Protocol rejected: %s (server supports v%d)" % [reason, supported])
		"AuthOk":
			account_id = int(msg.get("account_id", 0))
			account_email = str(msg.get("email", ""))
			var max_chars: int = int(msg.get("max_characters", Protocol.MAX_CHARACTERS_PER_ACCOUNT))
			var chars: Array = msg.get("characters", [])
			_set_state(State.AUTHENTICATED, "Signed in as %s" % account_email)
			auth_succeeded.emit(account_id, account_email, max_chars, chars)
		"AuthReject":
			var reason: String = str(msg.get("reason", "invalid_credentials"))
			auth_rejected.emit(reason)
		"AuthLoggedOut":
			account_id = 0
			account_email = ""
			local_entity_id = 0
			local_character_id = 0
			local_name = ""
			_set_state(State.HANDSHAKED, "Logged out")
			auth_logged_out.emit()
		"CharacterListOk":
			var max_chars: int = int(msg.get("max_characters", Protocol.MAX_CHARACTERS_PER_ACCOUNT))
			var chars: Array = msg.get("characters", [])
			character_list_received.emit(max_chars, chars)
		"CharacterCreated":
			var ch: Dictionary = msg.get("character", {})
			character_created.emit(ch)
		"CharacterDeleted":
			var cid: int = int(msg.get("character_id", 0))
			character_deleted.emit(cid)
		"CharacterActionReject":
			var action: String = str(msg.get("action", ""))
			var reason: String = str(msg.get("reason", ""))
			character_action_rejected.emit(action, reason)
		"ReturnedToCharacterSelect":
			local_entity_id = 0
			local_character_id = 0
			local_name = ""
			var max_chars: int = int(msg.get("max_characters", Protocol.MAX_CHARACTERS_PER_ACCOUNT))
			var chars: Array = msg.get("characters", [])
			_set_state(State.AUTHENTICATED, "Character Select")
			returned_to_character_select.emit(max_chars, chars)
		"LoginOk":
			local_entity_id = int(msg.get("entity_id", 0))
			local_character_id = int(msg.get("character_id", 0))
			var zone_id: int = int(msg.get("zone_id", 1))
			var server_tick: int = int(msg.get("server_tick", 0))
			var pos: Vector3 = Protocol.vec3_from_dict(msg.get("position", {}))
			var yaw: float = float(msg.get("yaw", 0.0))
			var level: int = int(msg.get("level", 1))
			var class_id: String = Protocol.normalize_class_id(msg.get("class_id", Protocol.DEFAULT_CLASS_ID))
			var cinfo: Dictionary = Protocol.get_class_info(class_id)
			var max_hp: int = int(msg.get("max_hp", Protocol.max_hp_for_level(level, class_id)))
			var res_type: String = str(msg.get("resource_type", cinfo["resource_type"]))
			var max_res: int = int(msg.get("max_resource", cinfo["max_resource"]))
			var res_val: int = int(msg.get("resource", cinfo["start_resource"]))
			var char_name: String = str(msg.get("name", local_name))
			if not char_name.is_empty():
				local_name = char_name
			var stats: Dictionary = {
				"character_id": local_character_id,
				"name": local_name,
				"class_id": class_id,
				"hp": int(msg.get("hp", max_hp)),
				"max_hp": max_hp,
				"resource_type": res_type,
				"resource": res_val,
				"max_resource": max_res,
				"level": level,
				"xp": int(msg.get("xp", 0)),
				"xp_to_next": int(msg.get("xp_to_next", Protocol.xp_to_next(level))),
				"appearance": Protocol.normalize_appearance(msg.get("appearance", null)),
				"state": "alive",
				"effects": [],
			}
			_set_state(State.IN_WORLD, "In world (zone %d)" % zone_id)
			login_succeeded.emit(local_entity_id, zone_id, server_tick, pos, yaw, stats)
		"Spawn":
			var eid: int = int(msg.get("entity_id", 0))
			var kind: String = str(msg.get("kind", "player"))
			var archetype: String = str(msg.get("archetype", kind))
			var dname: String = str(msg.get("name", "Entity"))
			var pos: Vector3 = Protocol.vec3_from_dict(msg.get("position", {}))
			var yaw: float = float(msg.get("yaw", 0.0))
			var level: int = int(msg.get("level", 1))
			var max_hp: int = int(msg.get("max_hp", Protocol.PLAYER_BASE_MAX_HP))
			var stats: Dictionary = {
				"hp": int(msg.get("hp", max_hp)),
				"max_hp": max_hp,
				"level": level,
				"state": str(msg.get("state", "alive")),
			}
			stats["effects"] = []
			if kind == "player":
				var p_class: String = Protocol.normalize_class_id(msg.get("class_id", Protocol.DEFAULT_CLASS_ID))
				var p_cinfo: Dictionary = Protocol.get_class_info(p_class)
				stats["class_id"] = p_class
				stats["appearance"] = Protocol.normalize_appearance(msg.get("appearance", null))
				stats["resource_type"] = str(msg.get("resource_type", p_cinfo["resource_type"]))
				stats["max_resource"] = int(msg.get("max_resource", p_cinfo["max_resource"]))
				stats["resource"] = int(msg.get("resource", p_cinfo["start_resource"]))
			entity_spawned.emit(eid, kind, archetype, dname, pos, yaw, stats)
		"Despawn":
			var eid: int = int(msg.get("entity_id", 0))
			var reason: String = str(msg.get("reason", "disconnected"))
			entity_despawned.emit(eid, reason)
		"WorldSnapshot":
			var server_tick: int = int(msg.get("server_tick", 0))
			var last_seq: int = int(msg.get("last_processed_seq", 0))
			var entities: Array = msg.get("entities", [])
			world_snapshot_received.emit(server_tick, last_seq, entities)
		"AbilityCooldown":
			var ability_id: String = str(msg.get("ability_id", ""))
			var cooldown_ms: int = int(msg.get("cooldown_ms", 0))
			var ready_at_tick: int = int(msg.get("ready_at_tick", 0))
			var gcd_ms: int = int(msg.get("gcd_ms", Protocol.GCD_MS))
			var gcd_ready_at_tick: int = int(msg.get("gcd_ready_at_tick", 0))
			ability_cooldown_received.emit(ability_id, cooldown_ms, ready_at_tick, gcd_ms, gcd_ready_at_tick)
		"CombatEvent":
			var ev: Dictionary = {
				"server_tick": int(msg.get("server_tick", 0)),
				"source_id": int(msg.get("source_id", 0)),
				"target_id": int(msg.get("target_id", 0)),
				"ability_id": str(msg.get("ability_id", "")),
				"kind": str(msg.get("kind", "")),
				"amount": int(msg.get("amount", 0)),
				"target_hp": int(msg.get("target_hp", 0)),
				"target_max_hp": int(msg.get("target_max_hp", 0)),
			}
			combat_event_received.emit(ev)
		"ProgressionUpdate":
			var eid: int = int(msg.get("entity_id", 0))
			var level: int = int(msg.get("level", 1))
			var xp: int = int(msg.get("xp", 0))
			var xp_next: int = int(msg.get("xp_to_next", Protocol.xp_to_next(level)))
			var max_hp: int = int(msg.get("max_hp", Protocol.max_hp_for_level(level)))
			var leveled_up: bool = bool(msg.get("leveled_up", false))
			progression_updated.emit(eid, level, xp, xp_next, max_hp, leveled_up)
		"InventorySync":
			var inv: Dictionary = {
				"gold": int(msg.get("gold", 0)),
				"bag_capacity": int(msg.get("bag_capacity", ItemCatalog.BAG_CAPACITY)),
				"bag": msg.get("bag", []),
				"equipment": msg.get("equipment", {}),
				"stats": msg.get("stats", {}),
			}
			inventory_synced.emit(inv)
		"LootSpawn":
			var loot: Dictionary = {
				"loot_id": int(msg.get("loot_id", 0)),
				"owner_entity_id": int(msg.get("owner_entity_id", 0)),
				"position": Protocol.vec3_from_dict(msg.get("position", {})),
				"gold": int(msg.get("gold", 0)),
				"items": msg.get("items", []),
			}
			loot_spawned.emit(loot)
		"LootDespawn":
			var lid: int = int(msg.get("loot_id", 0))
			var reason: String = str(msg.get("reason", "looted"))
			loot_despawned.emit(lid, reason)
		"ChatBroadcast":
			var channel: String = str(msg.get("channel", "zone"))
			var from_id: int = int(msg.get("from_entity_id", 0))
			var from_name: String = str(msg.get("from_name", ""))
			var text: String = str(msg.get("text", ""))
			var server_tick: int = int(msg.get("server_tick", 0))
			chat_received.emit(channel, from_id, from_name, text, server_tick)
		"Pong":
			var sent_ms: int = int(msg.get("client_time_ms", 0))
			var now_ms: int = Time.get_ticks_msec()
			if sent_ms > 0 and now_ms >= sent_ms:
				rtt_ms = now_ms - sent_ms
				rtt_updated.emit(rtt_ms)
		"Error":
			var code: String = str(msg.get("code", "bad_message"))
			var message: String = str(msg.get("message", ""))
			server_error_received.emit(code, message)
		_:
			push_warning("NetworkClient: ignoring unknown message type '%s'" % msg_type)


func _set_state(new_state: int, detail: String) -> void:
	state = new_state
	connection_state_changed.emit(state, detail)


func _notification(what: int) -> void:
	if what == NOTIFICATION_WM_CLOSE_REQUEST or what == NOTIFICATION_PREDELETE:
		if _peer != null and state != State.DISCONNECTED:
			_peer.disconnect_from_host()
