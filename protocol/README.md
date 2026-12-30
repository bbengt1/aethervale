# Aethervale Protocol

This folder holds the **shared client/server protocol** specification. Both the Rust server
(`server/`) and the Godot 4 client (`client/`) implement what is written here. Any protocol
change must update `protocol/messages.md` in the same PR as the code that uses it.

- [messages.md](messages.md) — **v0.4 locked specification** for Milestone 5 (Character Classes & Expanded Abilities).
- [collision.md](collision.md) — prop collision data and movement rules (ADR-0022, M19.1).

## Wire Conventions (v0.4 — Locked)

- **Transport:** TCP with `TCP_NODELAY` enabled, default listen address `0.0.0.0:7777` (configurable).
  Framing and message schemas are transport-agnostic so UDP or WebSocket can be introduced later.
- **Framing:** Length-prefixed binary frames:
  `[u32 big-endian payload length][payload bytes]`
  - Minimum payload length: `1` byte (a `0`-length frame is invalid).
  - Maximum payload length: `65536` bytes (64 KiB).
  - Any frame with length `0` or `> 65536` MUST cause the server to close the connection cleanly
    without crashing or allocating unbounded memory.
- **Encoding:** UTF-8 JSON object with a required `"type"` string field naming the message variant.
  Unknown fields may be ignored or rejected at the codec's discretion; missing required fields or
  wrong types MUST be rejected with `Error { "code": "bad_message", ... }`.
- **Versioning:** `protocol_version = 4` (integer `u32`). The client sends `protocol_version` in
  `Hello`; the server rejects unsupported versions with `HelloReject { "supported_version": 4 }`
  and closes the connection.
- **Directions:** `C -> S` (client to server), `S -> C` (server to client).
