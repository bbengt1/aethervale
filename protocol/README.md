# Aethervale Protocol

This folder holds the **shared client/server protocol** definition. Both the Rust server
(`server/`) and the Godot client (`client/`) implement what is written here, so protocol
changes should land in the same PR as the code that uses them.

- [messages.md](messages.md) — v0.1 draft message catalog (for the Architect to refine).

## Conventions (draft)

- **Transport:** TCP (Milestone 1), default port `7777`, `TCP_NODELAY` enabled.
- **Framing:** each message is `[u32 big-endian payload length][payload bytes]`.
  Maximum payload size for Milestone 1: 64 KiB; larger frames close the connection.
- **Encoding:** UTF-8 JSON object with a `"type"` string field naming the message.
- **Versioning:** the client sends `protocol_version` in `Hello`; the server rejects
  unsupported versions.
- **Directions:** `C -> S` client to server, `S -> C` server to client.
