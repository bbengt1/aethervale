# Milestone 1 — Vertical Slice: Walking & Chatting

## Goal

Two Godot 4 clients on M-series Macs connect to an authoritative Rust server running on
Linux, spawn into a starter 3D zone, walk around with WoW-style controls, see each other
move smoothly, and exchange zone chat.

This milestone exists to prove the foundation: transport, protocol, server tick loop,
server-validated movement, client interpolation, and chat. Everything later builds on it.

## Scope

**In scope**

- Client connects to server, performs a handshake, and logs in with a display name.
- Server spawns the player in a simple starter zone (flat ground plane + a few placeholder props).
- WoW-style controls: W/S forward/back, A/D turn (or strafe), right-mouse-drag camera orbit,
  left+right mouse to run forward, mouse wheel zoom, jump optional.
- Other players appear, move smoothly, and disappear when they disconnect.
- Zone chat: type a message, everyone in the zone sees `[Name]: message`.
- Keep-alive (ping/pong) and clean disconnect handling.

**Out of scope (later milestones)**

- Combat, NPCs, quests, inventory, persistence/database, accounts/passwords, multiple zones,
  interest management beyond the single starter zone, production hosting.

## Architecture decisions (proposed for Architect sign-off)

| Decision | Proposal for M1 | Rationale |
| --- | --- | --- |
| Server tick rate | **20 Hz** (50 ms per tick) | Enough for smooth movement with interpolation; cheap on CPU; easy to raise later. |
| Snapshot rate | 20 Hz (every tick) to all clients in the zone | Tiny player counts in M1; interest management later. |
| Transport | **TCP** with `TCP_NODELAY` | Simple, reliable, ordered; fine for a small slice. Keep the framing transport-agnostic so UDP or WebSocket can be added later. |
| Framing | **4-byte big-endian length prefix + payload** | Trivial to implement in Rust and GDScript; avoids stream-splitting bugs. |
| Encoding | **JSON** with a `"type"` field per message | Human-readable, debuggable, supported natively by both Rust (`serde_json`) and GDScript (`JSON`). Evolve to MessagePack/Protobuf when bandwidth matters. |
| Protocol version | `protocol_version: 1`; server rejects mismatches in `Hello` | Prevents silent incompatibilities while the protocol evolves. |
| Movement | **Client sends intent** (`MoveInput`: forward/back/turn/strafe + yaw + sequence number); **server simulates and validates** position/speed per tick | Authoritative server; prevents speed hacks; client can do prediction later. |
| Remote players | **Client interpolation** between the last two snapshots, rendered ~100 ms behind | Smooth motion despite jitter and 50 ms snapshot interval. |
| Local player | Render immediately from local input; reconcile toward server position when it drifts | Responsive feel without giving up authority. |
| Coordinates | Right-handed, Y-up, meters (Godot default); yaw in radians | Same convention on both sides. |
| Concurrency (server) | Tokio async runtime; one task per connection; a single zone loop owns world state and receives inputs over channels | Simple, deterministic tick; avoids shared-state locking. |

## Acceptance criteria

Milestone 1 is done when all of the following are true:

1. The Rust server starts on Linux, listens on a configurable port (default `7777`), and logs connections.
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
- Finalize and version the protocol in `protocol/messages.md` (message shapes, field types, error codes).
- Confirm tick rate, transport, framing, and encoding decisions above; record any changes here.
- Define coordinate conventions, movement constants (walk/run speed, turn rate), and zone bounds.
- Review all PRs for protocol consistency and scope.

### Server Dev
- TCP listener, length-prefixed framing, JSON codec.
- Handshake (`Hello`/`HelloAck`) and `Login` → `LoginOk` with assigned entity id.
- Fixed 20 Hz zone tick loop; apply `MoveInput`; validate speed and bounds.
- Broadcast `WorldSnapshot`; `Spawn`/`Despawn` on join/leave.
- `ChatSend` → `ChatBroadcast` to the zone, with basic length/rate limits.
- `Ping`/`Pong` keep-alive and idle timeout.
- Unit tests for codec, framing, and movement validation.

### Client Dev
- Starter zone scene: ground plane, lighting, placeholder character models (e.g., CC0 assets from Kenney or Quaternius).
- Network client: TCP connection, framing, JSON codec, message dispatch.
- WoW-style camera and movement controls; send `MoveInput` each frame/tick.
- Spawn/despawn remote players; interpolate remote movement from snapshots.
- Chat UI: input box and message log.
- Connection status / disconnect handling.

### QA
- Headless test client (Rust or GDScript) that can connect, log in, move, and chat.
- Integration test: start server, connect two headless clients, verify spawn, movement snapshots, chat relay, and despawn.
- Negative tests: malformed frames, oversized frames, bad protocol version, chat spam.
- Two-Mac manual test checklist against the acceptance criteria.
- Extend CI to run integration tests once the headless client exists.
