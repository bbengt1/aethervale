# Protocol Messages — v0.2 (Locked)

> **Status:** Locked for Milestone 2 (Combat, NPCs & Character Persistence). Changes require
> Architect review and must land with matching server/client/test updates.

All messages are UTF-8 JSON objects framed per [README.md](README.md) (`[u32 BE length][JSON]`).
Numeric types below indicate wire precision and bounds (`u32`, `u64`, `f32`, `i8`).

---

## Coordinates, Movement & Zone Constants (v0.2)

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
  - `BACKPEDAL_SPEED = 4.5` m/s (any input with `forward = -1` — including diagonal backpedal
    `forward = -1 && strafe != 0` — when `run = true`; capped at `WALK_SPEED` when `run = false`)
  - `TURN_RATE = π` rad/s (`3.14159265` rad/s, 180°/s for keyboard turning)
  - Diagonal movement (`forward != 0 && strafe != 0`) MUST be normalized by `1 / √2` so total
    planar speed never exceeds the allowed speed.
- **Starter Zone (`zone_id = 1`) bounds:**
  - Authoritative ground elevation: `y = terrain_height(x, z)` defined in
    [protocol/terrain/zone_1.json](terrain/zone_1.json) (see ADR-0004). The camp clearing around
    `(0.0, 0.0)` (`r <= 12.0 m`, including the Training Dummy) is level at `y = 0.0`.
  - Playable area: `x ∈ [-100.0, 100.0]`, `z ∈ [-100.0, 100.0]` (200 m × 200 m).
  - Default spawn for brand-new characters: `{ "x": 0.0, "y": 0.0, "z": 0.0 }`, `yaw = 0.0` (with
    up to 2.0 m offset radius so simultaneous new logins do not overlap). Returning characters spawn
    at their last persisted `(x, z)` clamped to zone bounds with `y = terrain_height(x, z)`.
  - Out-of-bounds movement is **clamped** by the server to `x ∈ [-100.0, 100.0]`,
    `z ∈ [-100.0, 100.0]`, and `y = terrain_height(x, z)`.

---

## Combat, Progression & Starter NPC Constants (v0.2)

- **Player starting stats:** `level = 1`, `xp = 0`, `max_hp = 100`, `hp = 100`.
- **Leveling formula:**
  - `xp_to_next(level) = level * 100` (e.g., L1 → L2 requires 100 XP; L2 → L3 requires 200 XP).
  - `max_hp(level) = 100 + (level - 1) * 20`.
  - On level-up: carry over excess XP, raise `max_hp`, and restore `hp = max_hp`.
- **Out-of-combat player regeneration:** After `5.0 s` (`100 ticks`) without taking or dealing
  damage, alive players regenerate `5 HP` per second (1 HP every 4 ticks) up to `max_hp`.
- **Player death & respawn:** At `hp == 0`, player enters `state = "dead"` (cannot move or cast).
  After `5.0 s` (`100 ticks`), server automatically respawns the player at `(0.0, 0.0, 0.0)` with
  full HP and emits `CombatEvent { "kind": "respawn" }`.
- **PvP:** Disabled in Milestone 2. Damage abilities targeting another player or self return
  `Error { "code": "invalid_target" }`.
- **Starter Abilities (`AbilityUse.ability_id`):**

| `ability_id` | Kind | Range (m) | Cooldown (ms) | Amount | Target Rule |
| --- | --- | --- | --- | --- | --- |
| `"melee_strike"` | Damage | `3.5` | `1500` | `15 + (level - 1) * 3` | Alive NPC within planar range |
| `"arcane_bolt"` | Damage | `20.0` | `2500` | `12 + (level - 1) * 2` | Alive NPC within planar range |
| `"mend"` | Heal | Self (`0.0`) | `6000` | `25 + (level - 1) * 5` | Alive caster (ignores non-self target) |

- **Starter Zone NPC Roster (deterministic on zone boot):**
  - Entity IDs for zone-spawned NPCs start at `1_000_000` (keeping player IDs cleanly separated).
  - `Training Dummy` (`archetype: "training_dummy"`, L1, `max_hp: 200`, stationary at `(8.0, 0.0, -8.0)`,
    passive / never aggros, unkillable — clamps at `1 HP` on lethal hits, never enters `dead`,
    regenerates to full HP 5 s after last hit, `0 XP`).
  - 3× `Timber Wolf` (`archetype: "timber_wolf"`, L1, `max_hp: 60`, melee damage `8` every `2000 ms`
    at `3.0 m`, speed `5.0 m/s`, aggro radius `10.0 m`, leash `25.0 m`, respawn `15 s`, `35 XP`) at
    `(20.0, 0.0, -20.0)`, `(-22.0, 0.0, -18.0)`, and `(15.0, 0.0, 24.0)`.
  - 2× `Wild Boar` (`archetype: "wild_boar"`, L2, `max_hp: 90`, melee damage `11` every `2200 ms`
    at `3.0 m`, speed `4.5 m/s`, aggro radius `10.0 m`, leash `25.0 m`, respawn `20 s`, `50 XP`) at
    `(-28.0, 0.0, 22.0)` and `(32.0, 0.0, -30.0)`.
  - Returning/leashing NPCs move back to home at `7.0 m/s` and restore full HP on arrival.
  - **NPC death & respawn lifecycle:** At `hp == 0`, the NPC **stays spawned** (no `Despawn` /
    re-`Spawn` churn) and remains in `WorldSnapshot` with `state = "dead"`, `hp = 0`, `speed = 0.0`,
    and `target_id = null`, emitting `CombatEvent { "kind": "death" }`. Casting damage abilities at
    a dead NPC returns `Error { "code": "invalid_target" }`. When its respawn timer expires, the
    server resets it at its home position (`hp = max_hp`, `state = "alive"`, `target_id = null`)
    and broadcasts `CombatEvent { "kind": "respawn" }` — matching player respawn.
  - **Respawn timer scale (CI/testing):** Server SHOULD expose `--respawn-scale <f32>` /
    `AETHERVALE_RESPAWN_SCALE` (default `1.0`, minimum `0.01`) scaling both player and NPC respawn
    timers so automated tests can verify respawn without a 15–20 s wait.

---

## Session State Machine

Each TCP connection moves linearly through three states:

1. **`Connected`** — Expects `Hello` within **5 seconds**. Any other message returns
   `Error { "code": "not_logged_in" }` and closes the connection.
2. **`Handshaked`** — Expects `Login` (or `Ping`). Any gameplay/chat message returns
   `Error { "code": "not_logged_in" }`. Duplicate `Hello` returns `Error { "code": "bad_message" }`.
3. **`InWorld`** — Accepts `MoveInput`, `TargetSelect`, `AbilityUse`, `ChatSend`, and `Ping`.
   Duplicate `Hello` or `Login` returns `Error { "code": "bad_message" }`.

---

## Connection & Login

### `Hello` — C -> S
```json
{ "type": "Hello", "protocol_version": 2, "client_version": "0.2.0" }
```

### `HelloAck` — S -> C
```json
{ "type": "HelloAck", "protocol_version": 2, "server_tick_rate": 20 }
```

### `HelloReject` — S -> C
Sent immediately before closing the connection.
```json
{ "type": "HelloReject", "reason": "unsupported_protocol_version", "supported_version": 2 }
```

### `Login` — C -> S
```json
{ "type": "Login", "name": "Brent" }
```

- **Name rules:** `^[A-Za-z0-9_-]{3,20}$`, case-insensitive unique among currently connected players.
- Character lookup in `CharacterStore` is also case-insensitive on `name`; if a saved character
  exists, its saved position, level, XP, and HP (if `0`, restored to full HP) are loaded.

### `LoginOk` — S -> C
```json
{
  "type": "LoginOk",
  "entity_id": 42,
  "zone_id": 1,
  "server_tick": 1000,
  "position": { "x": 0.0, "y": 0.0, "z": 0.0 },
  "yaw": 0.0,
  "hp": 100,
  "max_hp": 100,
  "level": 1,
  "xp": 0,
  "xp_to_next": 100
}
```

- Immediately after `LoginOk`, the server sends one `Spawn` message to the new client for every
  other active player **and** every active NPC in the zone, and broadcasts a `Spawn` message for
  the new player to all other players in the zone.

### `LoginReject` — S -> C
```json
{ "type": "LoginReject", "reason": "name_invalid" }
```
- `reason`: `"name_invalid"` | `"name_taken"` | `"zone_full"`. Connection remains open in `Handshaked`.

---

## World Presence

### `Spawn` — S -> C
An entity (another player or an NPC) has entered the zone/view.

```json
{
  "type": "Spawn",
  "entity_id": 1000001,
  "kind": "npc",
  "archetype": "timber_wolf",
  "name": "Timber Wolf",
  "position": { "x": 20.0, "y": 0.0, "z": -20.0 },
  "yaw": 0.0,
  "hp": 60,
  "max_hp": 60,
  "level": 1,
  "state": "alive"
}
```

- `kind`: `"player"` | `"npc"`.
- `archetype`: `"player"` for players; `"training_dummy"` | `"timber_wolf"` | `"wild_boar"` for M2 NPCs.
- `state`: `"alive"` | `"dead"`.

### `Despawn` — S -> C
```json
{ "type": "Despawn", "entity_id": 43, "reason": "disconnected" }
```
- `reason`: `"disconnected"` | `"timeout"`.

---

## Movement & Snapshots

### `MoveInput` — C -> S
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

- Identical validation and anti-speed-hack rules as v0.1: `forward`/`strafe`/`turn` in `{-1, 0, 1}`,
  finite `yaw` normalized to `[-π, π]`, strictly increasing `seq`, consumed per tick (no new input
  on a tick = `speed = 0.0`), max 1 `TICK_DT` (50 ms) step per server tick.
- While a player is in `state = "dead"`, `MoveInput` is ignored (position does not change, `speed = 0.0`).

### `WorldSnapshot` — S -> C
Broadcast every server tick (20 Hz) to every `InWorld` client in the zone.

```json
{
  "type": "WorldSnapshot",
  "server_tick": 1001,
  "last_processed_seq": 17,
  "entities": [
    {
      "entity_id": 42,
      "position": { "x": 1.2, "y": 0.0, "z": -3.4 },
      "yaw": 1.57,
      "speed": 7.0,
      "hp": 92,
      "max_hp": 100,
      "state": "alive",
      "target_id": 1000001
    }
  ]
}
```

- Includes all active players and NPCs in the zone. `target_id` is `u64` or `null`.

---

## Targeting, Combat & Progression

### `TargetSelect` — C -> S
```json
{ "type": "TargetSelect", "target_id": 1000001 }
```
- `target_id`: `u64` or `null` (clears target).
- If non-null `target_id` does not exist in the zone, server responds with `Error { "code": "invalid_target" }` and leaves current target unchanged.

### `AbilityUse` — C -> S
```json
{ "type": "AbilityUse", "ability_id": "melee_strike", "target_id": 1000001 }
```
- `ability_id`: `"melee_strike"` | `"arcane_bolt"` | `"mend"`.
- `target_id`: `u64` or `null` (if `null`, server uses the player's currently selected target; `"mend"` always heals the caster).
- Server validates caster is alive, ability exists, cooldown elapsed, target is valid & alive, and target is within planar range. Failures return the matching `Error` code and keep the connection open.

### `AbilityCooldown` — S -> C
Sent to the caster immediately when an ability succeeds.
```json
{
  "type": "AbilityCooldown",
  "ability_id": "melee_strike",
  "cooldown_ms": 1500,
  "ready_at_tick": 1050
}
```

### `CombatEvent` — S -> C
Broadcast to all `InWorld` clients in the zone when damage, healing, death, or respawn occurs.
```json
{
  "type": "CombatEvent",
  "server_tick": 1020,
  "source_id": 42,
  "target_id": 1000001,
  "ability_id": "melee_strike",
  "kind": "damage",
  "amount": 15,
  "target_hp": 45,
  "target_max_hp": 60
}
```
- `kind`: `"damage"` | `"heal"` | `"death"` | `"respawn"`.
- For NPC melee hits, `ability_id` is `"npc_attack"`. For `"death"` and `"respawn"`, `ability_id` is `""` and `amount` is `0`.

### `ProgressionUpdate` — S -> C
Sent to the player whenever they gain XP or level up.
```json
{
  "type": "ProgressionUpdate",
  "entity_id": 42,
  "level": 2,
  "xp": 10,
  "xp_to_next": 200,
  "max_hp": 120,
  "leveled_up": true
}
```

---

## Chat

### `ChatSend` — C -> S
```json
{ "type": "ChatSend", "channel": "zone", "text": "Hello, Aethervale!" }
```
- Same validation & rate limit as v0.1 (`"zone"` channel only, trimmed 1..=256 chars, no ASCII control chars, max 5 messages / 5 s rolling window).

### `ChatBroadcast` — S -> C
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

### `Pong` — S -> C
```json
{ "type": "Pong", "nonce": 9, "client_time_ms": 1734530000000, "server_tick": 1003 }
```
- Clients SHOULD send `Ping` every **1.5 seconds**.
- **Idle timeout:** Default **5 seconds** (`--idle-timeout-ms` / `AETHERVALE_IDLE_TIMEOUT_MS`, default `5000`).

---

## Errors

### `Error` — S -> C
```json
{ "type": "Error", "code": "bad_message", "message": "unknown message type" }
```

Canonical v0.2 error codes and connection behavior:

| Condition / Code | Server Action | Connection |
| --- | --- | --- |
| Frame length `0` or `> 65536` bytes | Drop without allocating payload | **Close** |
| Invalid UTF-8 or malformed JSON | Optional `Error("bad_message")` | **Close** |
| Unsupported `protocol_version` | Send `HelloReject` (`supported_version: 2`) | **Close** |
| Handshake timeout (`5 s` without `Hello`) | Close silently | **Close** |
| Idle timeout (`5 s` without valid frame) | Broadcast `Despawn("timeout")` | **Close** |
| Any non-`Hello` frame in `Connected` state | Send `Error("not_logged_in")` | **Close** |
| `LoginReject` (`name_invalid` / `name_taken` / `zone_full`) | Stay in `Handshaked` | **Keep open** |
| `Error("not_logged_in")` in `Handshaked` state | Ignore message | **Keep open** |
| `Error("bad_message")` | Ignore message | **Keep open** |
| `Error("chat_too_long")` (> 256 chars) | Ignore message | **Keep open** |
| `Error("rate_limited")` (> 5 chat msgs / 5 s) | Ignore message | **Keep open** |
| `Error("invalid_target")` | Ignore action | **Keep open** |
| `Error("out_of_range")` | Ignore action | **Keep open** |
| `Error("on_cooldown")` | Ignore action | **Keep open** |
| `Error("caster_dead")` | Ignore action | **Keep open** |
| `Error("unknown_ability")` | Ignore action | **Keep open** |
| Out-of-bounds movement, stale `MoveInput.seq`, or `MoveInput` while dead | Clamp / ignore silently (no `Error`) | **Keep open** |
