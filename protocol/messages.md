# Protocol Messages — v0.1 (draft)

> Draft for Milestone 1. The Architect owns and refines this document.

All messages are JSON objects framed as described in [README.md](README.md).
Field types below are JSON types. Positions are `{ "x": f32, "y": f32, "z": f32 }` in meters;
`yaw` is in radians.

## Connection & login

### `Hello` — C -> S
First message after connecting.

```json
{ "type": "Hello", "protocol_version": 1, "client_version": "0.1.0" }
```

### `HelloAck` — S -> C
```json
{ "type": "HelloAck", "protocol_version": 1, "server_tick_rate": 20 }
```

### `HelloReject` — S -> C
Sent before closing the connection.
```json
{ "type": "HelloReject", "reason": "unsupported_protocol_version", "supported_version": 1 }
```

### `Login` — C -> S
Milestone 1 has no passwords; the display name is used for chat and nameplates.
```json
{ "type": "Login", "name": "Brent" }
```

### `LoginOk` — S -> C
```json
{ "type": "LoginOk", "entity_id": 42, "zone_id": 1, "server_tick": 1000 }
```

### `LoginReject` — S -> C
```json
{ "type": "LoginReject", "reason": "name_invalid" }
```

## World presence

### `Spawn` — S -> C
An entity (initially: another player) has entered the client's view.
```json
{ "type": "Spawn", "entity_id": 43, "kind": "player", "name": "Stacey",
  "position": { "x": 0.0, "y": 0.0, "z": 0.0 }, "yaw": 0.0 }
```

### `Despawn` — S -> C
```json
{ "type": "Despawn", "entity_id": 43, "reason": "disconnected" }
```

## Movement

### `MoveInput` — C -> S
Client **intent**, sent up to once per server tick. The server simulates and validates.
- `seq`: monotonically increasing client sequence number (for reconciliation).
- `forward`: -1 (back), 0, 1 (forward).
- `strafe`: -1 (left), 0, 1 (right).
- `turn`: -1 (left), 0, 1 (right), for keyboard turning.
- `yaw`: the client's desired facing, in radians (used when turning with the mouse).
- `run`: whether run speed is requested.

```json
{ "type": "MoveInput", "seq": 17, "forward": 1, "strafe": 0, "turn": 0,
  "yaw": 1.57, "run": true }
```

### `WorldSnapshot` — S -> C
Sent every server tick to each client in the zone.
- `last_processed_seq`: the latest `MoveInput.seq` from this client applied by the server
  (lets the client reconcile its own predicted position).

```json
{ "type": "WorldSnapshot", "server_tick": 1001, "last_processed_seq": 17,
  "entities": [
    { "entity_id": 42, "position": { "x": 1.2, "y": 0.0, "z": -3.4 }, "yaw": 1.57, "speed": 7.0 },
    { "entity_id": 43, "position": { "x": 5.0, "y": 0.0, "z": 2.0 }, "yaw": 0.0, "speed": 0.0 }
  ] }
```

## Chat

### `ChatSend` — C -> S
```json
{ "type": "ChatSend", "channel": "zone", "text": "Hello, Aethervale!" }
```

### `ChatBroadcast` — S -> C
```json
{ "type": "ChatBroadcast", "channel": "zone", "from_entity_id": 42, "from_name": "Brent",
  "text": "Hello, Aethervale!", "server_tick": 1002 }
```

Milestone 1 limits: `text` max 256 characters; simple per-client rate limit (e.g., 5 messages
per 5 seconds). Only the `zone` channel exists in Milestone 1.

## Keep-alive

### `Ping` — C -> S
```json
{ "type": "Ping", "nonce": 9, "client_time_ms": 1734530000000 }
```

### `Pong` — S -> C
```json
{ "type": "Pong", "nonce": 9, "client_time_ms": 1734530000000, "server_tick": 1003 }
```

Clients send `Ping` every few seconds; a connection with no traffic for the idle timeout
(e.g., 15 s) is closed and the player despawned.

## Errors

### `Error` — S -> C
```json
{ "type": "Error", "code": "bad_message", "message": "unknown message type" }
```

Suggested codes: `bad_message`, `not_logged_in`, `rate_limited`, `chat_too_long`.

## Open questions for the Architect

- Keep JSON for Milestone 1, or move to MessagePack now?
- Should `MoveInput` carry a client timestamp for lag compensation?
- Name rules (length, allowed characters, uniqueness within a zone).
