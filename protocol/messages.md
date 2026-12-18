# Protocol Messages — v0.1 (Locked)

> **Status:** Locked for Milestone 1. Changes require Architect review and must land with
> matching server/client/test updates.

All messages are UTF-8 JSON objects framed per [README.md](README.md) (`[u32 BE length][JSON]`).
Numeric types below indicate wire precision and bounds (`u32`, `u64`, `f32`, `i8`).

---

## Coordinates, Movement & Zone Constants (v0.1)

Both server and client MUST share these exact conventions:

- **Coordinate system:** Right-handed, Y-up, units in **meters** (Godot 4 default).
  - `+X` = right, `+Y` = up, `-Z` = forward at `yaw = 0.0`.
- **Position:** `{ "x": f32, "y": f32, "z": f32 }`. Non-finite floats (`NaN`, `Infinity`) are invalid.
- **Yaw:** Radians (`f32`), normalized to `[-π, π]`.
  - `yaw = 0.0` faces `-Z`.
  - Positive `yaw` rotates counter-clockwise around `+Y` (turning left, matching Godot `rotation.y`).
  - Forward unit vector: `(-sin(yaw), 0.0, -cos(yaw))`.
  - Right (`strafe = +1`) unit vector: `(cos(yaw), 0.0, -sin(yaw))`.
- **Server tick rate:** **20 Hz** (`TICK_DT = 0.05` seconds per tick).
- **Movement speeds (authoritative server constants):**
  - `RUN_SPEED = 7.0` m/s (`run = true`, moving forward or strafing)
  - `WALK_SPEED = 2.5` m/s (`run = false`)
  - `BACKPEDAL_SPEED = 4.5` m/s (any input with `forward = -1` — including diagonal backpedal `forward = -1 && strafe != 0` — when `run = true`; capped at `WALK_SPEED` when `run = false`)
  - `TURN_RATE = π` rad/s (`3.14159265` rad/s, 180°/s for keyboard turning)
  - Diagonal movement (`forward != 0 && strafe != 0`) MUST be normalized by `1 / √2` so total
    planar speed never exceeds the allowed speed.
- **Starter Zone (`zone_id = 1`) bounds:**
  - Flat ground plane at `y = 0.0`.
  - Playable area: `x ∈ [-100.0, 100.0]`, `z ∈ [-100.0, 100.0]` (200 m × 200 m).
  - Default spawn: `{ "x": 0.0, "y": 0.0, "z": 0.0 }`, `yaw = 0.0` (server may apply a small
    deterministic/random offset within a 2.0 m radius of the origin so simultaneous logins do not
    overlap).
  - Out-of-bounds movement is **clamped** by the server to `x ∈ [-100.0, 100.0]`,
    `z ∈ [-100.0, 100.0]`, `y = 0.0`.

---

## Session State Machine

Each TCP connection moves linearly through three states:

1. **`Connected`** — Expects `Hello` within **5 seconds**. Any other message returns
   `Error { "code": "not_logged_in" }` and closes the connection.
2. **`Handshaked`** — Expects `Login` (or `Ping`). Any gameplay/chat message returns
   `Error { "code": "not_logged_in" }`. Duplicate `Hello` returns `Error { "code": "bad_message" }`.
3. **`InWorld`** — Accepts `MoveInput`, `ChatSend`, and `Ping`. Duplicate `Hello` or `Login`
   returns `Error { "code": "bad_message" }`.

---

## Connection & Login

### `Hello` — C -> S
First message after connecting.

```json
{ "type": "Hello", "protocol_version": 1, "client_version": "0.1.0" }
```

- `protocol_version`: `u32` (must be `1` for v0.1).
- `client_version`: non-empty string (max 32 chars).

### `HelloAck` — S -> C
```json
{ "type": "HelloAck", "protocol_version": 1, "server_tick_rate": 20 }
```

### `HelloReject` — S -> C
Sent immediately before closing the connection.

```json
{ "type": "HelloReject", "reason": "unsupported_protocol_version", "supported_version": 1 }
```

- `reason`: `"unsupported_protocol_version"`.
- `supported_version`: `u32` (`1`).

### `Login` — C -> S
Milestone 1 has no accounts or passwords; `name` is the player's display name for chat and nameplates.

```json
{ "type": "Login", "name": "Brent" }
```

- **Name rules:**
  - Length: **3 to 20 characters** inclusive.
  - Allowed characters: ASCII letters, digits, underscore, hyphen — regex `^[A-Za-z0-9_-]{3,20}$`.
    No spaces or control characters.
  - **Uniqueness:** Case-insensitive unique among currently connected players in the zone
    (e.g., `"Brent"` and `"brent"` collide).

### `LoginOk` — S -> C
```json
{
  "type": "LoginOk",
  "entity_id": 42,
  "zone_id": 1,
  "server_tick": 1000,
  "position": { "x": 0.0, "y": 0.0, "z": 0.0 },
  "yaw": 0.0
}
```

- Immediately after `LoginOk`, the server sends one `Spawn` message to the new client for every
  **other** player currently in the zone, and broadcasts a `Spawn` message for the new player to
  all **other** players in the zone.

### `LoginReject` — S -> C
```json
{ "type": "LoginReject", "reason": "name_invalid" }
```

- `reason`: one of:
  - `"name_invalid"` — failed length or character rules
  - `"name_taken"` — case-insensitive collision with an active player
  - `"zone_full"` — zone reached configured `max_players` capacity

The server keeps the connection open in `Handshaked` state (or closes after repeated failures) so
the client can prompt for a different name.

---

## World Presence

### `Spawn` — S -> C
An entity (in M1: another player) has entered the client's zone/view.

```json
{
  "type": "Spawn",
  "entity_id": 43,
  "kind": "player",
  "name": "Stacey",
  "position": { "x": 0.0, "y": 0.0, "z": 0.0 },
  "yaw": 0.0
}
```

- `entity_id`: `u64` unique server-assigned entity identifier.
- `kind`: `"player"` (only kind in M1).

### `Despawn` — S -> C
```json
{ "type": "Despawn", "entity_id": 43, "reason": "disconnected" }
```

- `reason`: `"disconnected"` (clean close / socket error) or `"timeout"` (idle timeout exceeded).

---

## Movement

### `MoveInput` — C -> S
Client **intent**, sent at up to the server tick rate (20 Hz). The server is strictly authoritative
and computes displacement using fixed `TICK_DT = 0.05 s`.

```json
{
  "type": "MoveInput",
  "seq": 17,
  "forward": 1,
  "strafe": 0,
  "turn": 0,
  "yaw": 1.57,
  "run": true
}
```

- `seq`: `u32` strictly monotonically increasing sequence number per session (starts at `1`).
  Inputs with `seq <= last_processed_seq` are ignored.
- `forward`: `i8` in `{-1, 0, 1}` (`-1` back, `0` idle, `1` forward).
- `strafe`: `i8` in `{-1, 0, 1}` (`-1` left, `0` idle, `1` right).
- `turn`: `i8` in `{-1, 0, 1}` (`-1` turning left, `0` none, `1` turning right) — intent/animation
  hint; facing angle comes from `yaw`.
- `yaw`: `f32` finite radians (client computes desired facing from mouse orbit or keyboard A/D turn
  at `TURN_RATE`; server normalizes to `[-π, π]`).
- `run`: `bool` (`true` = run speed, `false` = walk speed).
- **Validation:**
  - Any `forward`/`strafe`/`turn` outside `{-1, 0, 1}` or non-finite `yaw` MUST be rejected with
    `Error { "code": "bad_message" }` and not applied.
  - **Tick consumption & anti-speed-hack rule:** Each valid `MoveInput` is **consumed on the tick**
    it is processed. The server applies **at most one `TICK_DT` (50 ms) movement step per server
    tick** per entity, using the latest valid `MoveInput` received since the previous tick. If no
    new `MoveInput` arrived for a tick, the entity does not move on that tick (`speed = 0.0`).
    Flooding `MoveInput` frames cannot accelerate a player.

### `WorldSnapshot` — S -> C
Broadcast every server tick (20 Hz) to every `InWorld` client in the zone.

```json
{
  "type": "WorldSnapshot",
  "server_tick": 1001,
  "last_processed_seq": 17,
  "entities": [
    { "entity_id": 42, "position": { "x": 1.2, "y": 0.0, "z": -3.4 }, "yaw": 1.57, "speed": 7.0 },
    { "entity_id": 43, "position": { "x": 5.0, "y": 0.0, "z": 2.0 }, "yaw": 0.0, "speed": 0.0 }
  ]
}
```

- `server_tick`: `u64` monotonically increasing zone tick counter.
- `last_processed_seq`: `u32` the latest `MoveInput.seq` from **this** client applied by the server
  (`0` if none yet), enabling client-side prediction reconciliation.
- `entities`: all active entities in the zone (including the receiving player). `speed` is the
  entity's current planar speed in m/s (`f32 >= 0.0`) for animation blending.
- Clients render remote players interpolated ~100 ms (2 ticks) behind the latest snapshot.

---

## Chat

### `ChatSend` — C -> S
```json
{ "type": "ChatSend", "channel": "zone", "text": "Hello, Aethervale!" }
```

- `channel`: must be `"zone"` in Milestone 1 (any other value → `Error { "code": "bad_message" }`).
- `text`: trimmed of leading/trailing whitespace, must be **1 to 256 Unicode scalar values (`chars().count()`)**,
  and must not contain ASCII control characters (`0x00..=0x1F`, `0x7F`).
  - Empty after trim or invalid control chars → `Error { "code": "bad_message" }`.
  - Length > 256 → `Error { "code": "chat_too_long" }`.
- **Rate limit:** Maximum **5 messages per 5-second rolling window** per client. Exceeding the
  limit returns `Error { "code": "rate_limited" }` without broadcasting.

### `ChatBroadcast` — S -> C
Delivered to all `InWorld` clients in the zone (including the sender).

```json
{
  "type": "ChatBroadcast",
  "channel": "zone",
  "from_entity_id": 42,
  "from_name": "Brent",
  "text": "Hello, Aethervale!",
  "server_tick": 1002
}
```

---

## Keep-Alive

### `Ping` — C -> S
```json
{ "type": "Ping", "nonce": 9, "client_time_ms": 1734530000000 }
```

- `nonce`: `u64` echoed back in `Pong`.
- `client_time_ms`: `u64` client monotonic/epoch ms echoed back unchanged so the client can compute RTT.

### `Pong` — S -> C
```json
{ "type": "Pong", "nonce": 9, "client_time_ms": 1734530000000, "server_tick": 1003 }
```

- Clients SHOULD send `Ping` every **1.5 seconds**.
- **Idle timeout:** Default **5 seconds** (configurable via `--idle-timeout-ms` /
  `AETHERVALE_IDLE_TIMEOUT_MS`, default `5000`) to satisfy Milestone 1 AC #7 (~5 s despawn on
  hard network drop). If the server receives no valid frame from a client within the idle timeout,
  it closes the connection and broadcasts `Despawn { "entity_id": ..., "reason": "timeout" }`.

---

## Errors

### `Error` — S -> C
```json
{ "type": "Error", "code": "bad_message", "message": "unknown message type" }
```

Canonical v0.1 error codes and connection behavior:

| Condition / Code | Server Action | Connection |
| --- | --- | --- |
| Frame length `0` or `> 65536` bytes | Drop without allocating payload | **Close** |
| Invalid UTF-8 or malformed JSON | Optional `Error("bad_message")` | **Close** |
| Unsupported `protocol_version` | Send `HelloReject` | **Close** |
| Handshake timeout (`5 s` without `Hello`) | Close silently | **Close** |
| Idle timeout (`5 s` without valid frame) | Broadcast `Despawn("timeout")` | **Close** |
| Any non-`Hello` frame in `Connected` state | Send `Error("not_logged_in")` | **Close** |
| `LoginReject` (`name_invalid` / `name_taken` / `zone_full`) | Stay in `Handshaked` | **Keep open** |
| `Error("not_logged_in")` in `Handshaked` state | Ignore message | **Keep open** |
| `Error("bad_message")` (unknown type, bad `MoveInput` fields, bad channel/empty chat, duplicate `Hello`/`Login`) | Ignore message | **Keep open** |
| `Error("chat_too_long")` (> 256 chars) | Ignore message | **Keep open** |
| `Error("rate_limited")` (> 5 chat msgs / 5 s) | Ignore message | **Keep open** |
| Out-of-bounds movement or stale `MoveInput.seq` | Clamp bounds / ignore stale `seq` silently (no `Error`) | **Keep open** |

---

## Resolved Design Decisions (v0.1)

1. **JSON vs. MessagePack for Milestone 1 → Keep JSON.**
   JSON is built into both Rust (`serde_json`) and Godot 4 GDScript (`JSON`) with zero native
   plugin overhead on M-series macOS, makes wire debugging trivial, and easily handles M1
   bandwidth. Because framing is `[u32 BE length][payload]`, switching to MessagePack or Protobuf
   in M2+ is a localized codec swap gated by `protocol_version`.
2. **Client timestamp on `MoveInput` → Omit in v0.1.**
   The authoritative server steps movement at a fixed `TICK_DT = 0.05 s` and must never trust
   client-supplied `dt` (a classic speed-hack vector). Reconciliation uses `seq` + `server_tick`,
   and RTT diagnostics use `Ping`/`Pong`. Future combat lag compensation (M2+) will reference
   `server_tick` / client render tick rather than client wall-clock time.
3. **Display name rules → `^[A-Za-z0-9_-]{3,20}$`, case-insensitive unique per zone.**
   Prevents whitespace/control-character spoofing in chat and keeps collision handling deterministic.
