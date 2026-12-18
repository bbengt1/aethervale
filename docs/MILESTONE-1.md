# Milestone 1 — Vertical Slice: Walking & Chatting

## Goal

Two Godot 4 clients on M-series Macs connect to an authoritative Rust server running on
**Rocky Linux 9**, spawn into a starter 3D zone, walk around with WoW-style controls, see each
other move smoothly, and exchange zone chat.

This milestone exists to prove the foundation: transport, protocol, server tick loop,
server-validated movement, client interpolation, chat, and clean horizontal-scaling boundaries.
Everything later builds on it.

## Scope

**In scope**

- Client connects to server, performs a handshake, and logs in with a display name.
- Server spawns the player in a simple starter zone (flat ground plane + a few placeholder props).
- WoW-style controls: W/S forward/back, A/D turn (or strafe), right-mouse-drag camera orbit,
  left+right mouse to run forward, mouse wheel zoom, jump optional.
- Other players appear, move smoothly, and disappear when they disconnect.
- Zone chat: type a message, everyone in the zone sees `[Name]: message`.
- Keep-alive (ping/pong) and clean disconnect handling.
- Rocky Linux 9 deployment path (configurable bind address, structured logs, graceful shutdown,
  systemd/container recipe).

**Out of scope (later milestones)**

- Combat, NPCs, quests, inventory, persistence/database, accounts/passwords, multiple zones,
  interest management beyond the single starter zone, multi-node cluster orchestration (boundaries
  are defined in [ADR-0001](ADR-0001-horizontal-scaling.md), implemented in-process for M1).

## Architecture decisions (Signed off — v0.1)

Full wire details are locked in [protocol/messages.md](../protocol/messages.md) and service
boundaries in [docs/ADR-0001-horizontal-scaling.md](ADR-0001-horizontal-scaling.md).

| Decision | Locked for M1 (v0.1) | Rationale |
| --- | --- | --- |
| Server tick rate | **20 Hz** (`TICK_DT = 0.05 s`) | Smooth movement with interpolation; low CPU; easy to raise later. |
| Snapshot rate | 20 Hz (every tick) to all clients in the zone | Tiny player counts in M1; interest management arrives in M2+. |
| Transport | **TCP** with `TCP_NODELAY`, default `0.0.0.0:7777` | Simple, reliable, ordered; framing is transport-agnostic for UDP/WebSocket later. |
| Framing | **4-byte big-endian length prefix + payload** (max 64 KiB) | Trivial in Rust and GDScript; rejects `0` or `> 65536` byte frames cleanly. |
| Encoding | **UTF-8 JSON** with a `"type"` field per message | Built-in to Rust (`serde_json`) and GDScript (`JSON`), zero Mac GDExtension friction; swappable later via `protocol_version`. |
| Protocol version | `protocol_version: 1`; server rejects mismatches with `HelloReject` | Prevents silent incompatibilities while the protocol evolves. |
| Movement | **Client sends intent** (`MoveInput`: `seq`, `forward`, `strafe`, `turn`, `yaw`, `run` — no client timestamp); **server simulates and validates** at fixed `TICK_DT` (max 1 step/tick) | Authoritative server; prevents speed hacks; `seq` + `server_tick` support reconciliation. |
| Movement constants & bounds | `RUN = 7.0`, `WALK = 2.5`, `BACKPEDAL = 4.5` m/s; `TURN_RATE = π` rad/s; zone `x, z ∈ [-100, 100]`, `y = 0` | Shared deterministic math across server, client, and QA tests. |
| Remote players | **Client interpolation** between recent snapshots, rendered ~100 ms (2 ticks) behind | Smooth motion despite jitter and 50 ms snapshot interval. |
| Local player | Render immediately from local input; reconcile toward server position using `last_processed_seq` | Responsive feel without giving up server authority. |
| Coordinates | Right-handed, Y-up, meters (Godot default); `yaw = 0` faces `-Z`, radians in `[-π, π]` | Identical convention on both sides. |
| Concurrency & scaling | Tokio async runtime; strict `gateway` / `session` / `zone` boundaries over typed channels (ADR-0001) | Deterministic single-zone loop in M1; horizontal scaling to multi-node Rocky Linux 9 in M2+ without a rewrite. |

## Acceptance criteria

Milestone 1 is done when all of the following are true:

1. The Rust server starts on Rocky Linux 9 (and any Linux host), listens on a configurable port (default `7777`), and logs connections.
2. Two Godot 4 clients on M-series macOS connect to the server and each spawn a character in the starter zone.
3. Each client can move its character with WoW-style controls at a server-enforced speed.
4. Each client sees the other player's character move **smoothly** (no visible stutter at normal network conditions).
5. Movement that exceeds allowed speed or goes outside zone bounds is rejected/clamped by the server.
6. A chat message typed in one client appears in both clients as `[Name]: message` within ~250 ms on a LAN.
7. When a client disconnects (quit or network drop), the other client sees that character despawn within ~5 s.
8. Clients that send malformed frames or unsupported protocol versions are disconnected cleanly without crashing the server.
9. Automated tests cover protocol encoding/decoding, framing, and movement validation; a headless test client can connect, move, and chat.
10. CI is green on `main`.

## Work breakdown by role

### Architect
- [x] Finalize and lock v0.1 protocol in `protocol/messages.md` (message shapes, field types, error codes, name rules, movement constants, zone bounds).
- [x] Confirm tick rate, transport, framing, and encoding decisions; document horizontal-scaling boundaries and Rocky Linux 9 target in `docs/ADR-0001-horizontal-scaling.md`.
- [ ] Review all Milestone 1 PRs for protocol consistency, horizontal-scaling boundaries, and scope.

### Server Dev
- TCP listener (`gateway`), length-prefixed framing, JSON codec, 64 KiB frame limit.
- Handshake (`Hello`/`HelloAck`/`HelloReject`) and `Login` → `LoginOk`/`LoginReject` via `SessionStore` trait (`session`).
- Fixed 20 Hz zone tick loop (`zone`); apply `MoveInput` (max 1 step/tick); validate speed and clamp bounds.
- Broadcast `WorldSnapshot`; `Spawn`/`Despawn` on join/leave/timeout.
- `ChatSend` → `ChatBroadcast` to the zone, with length/control-char validation and 5 msg / 5 s rate limit.
- `Ping`/`Pong` keep-alive and 5 s idle timeout (configurable).
- Rocky Linux 9 systemd unit / Containerfile recipe and graceful shutdown (`SIGTERM`/`SIGINT`).
- Unit tests for codec, framing, session rules, and movement validation.

### Client Dev
- Starter zone scene: 200 m × 200 m ground plane (`[-100, 100]`), lighting, placeholder character models (e.g., CC0 assets from Kenney or Quaternius).
- Network client: TCP connection, framing, JSON codec, message dispatch, 1.5 s `Ping` keep-alive.
- WoW-style camera and movement controls; send `MoveInput` at up to 20 Hz; local prediction + reconciliation via `last_processed_seq`.
- Spawn/despawn remote players; interpolate remote movement ~100 ms behind snapshots.
- Login screen (host/port/display name) and Chat UI (input box + message log).
- Connection status / disconnect handling.

### QA
- Headless test client (Rust or GDScript) that can connect, log in, move, and chat.
- Integration test: start server, connect two headless clients, verify spawn, movement snapshots, chat relay, and despawn.
- Negative tests: malformed frames, `0`-byte / oversized (>64 KiB) frames, bad protocol version, invalid/duplicate names, invalid `MoveInput` values, speed-hack flood, out-of-bounds clamping, chat spam & >256-char chat.
- Two-Mac manual test checklist against the acceptance criteria.
- Extend CI to run integration tests once the headless client exists.
