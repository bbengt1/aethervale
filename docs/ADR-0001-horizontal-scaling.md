# ADR-0001: Horizontal Scaling Boundaries & Rocky Linux 9 Deployment Target

- **Status:** Accepted (Milestone 1)
- **Date:** 2026-12-18
- **Owner:** Aethervale Architect

## Context

Aethervale starts on a single **Rocky Linux 9** VM in Brent's home lab for Milestone 1, but is
intended to grow into a multi-zone, multi-node open-world MMO. If Milestone 1 couples TCP socket
handling, authentication/session state, and zone simulation into one shared-memory monolith, later
horizontal scaling (adding Gateway nodes, sharding Zones across Linux hosts, or moving persistence
to Postgres/Redis) will require a painful rewrite.

At the same time, Milestone 1 must stay lean: **no external infrastructure dependencies** (no
Redis, Postgres, NATS, or Kubernetes required to run M1).

## Decision

Milestone 1 ships as a **single Rust binary (`aethervale-server`)** targeting Rocky Linux 9, but
internally enforces **strict logical service boundaries** with message-passing interfaces and zero
shared mutable world state across layers:

```
┌──────────────────────────────────────────────────────────────────────┐
│                     aethervale-server (M1 binary)                    │
│                                                                      │
│  ┌────────────────────┐      ZoneCommand       ┌──────────────────┐  │
│  │  Gateway / Edge    │ ─────────────────────► │   Zone Worker    │  │
│  │  (stateless I/O)   │                        │  (zone_id = 1)   │  │
│  │  - TCP + framing   │ ◄───────────────────── │  - 20 Hz loop    │  │
│  │  - JSON codec      │       ZoneEvent        │  - Entities      │  │
│  │  - Hello/Ping/Rate │                        │  - Move validate │  │
│  └─────────┬──────────┘                        │  - Snapshots     │  │
│            │                                   └──────────────────┘  │
│            ▼                                                         │
│  ┌────────────────────┐                                              │
│  │  Session / Auth    │  (Trait: SessionStore)                       │
│  │  - Login & names   │  M1: InMemorySessionStore                    │
│  │  - Session -> Zone │  M2+: Postgres / Redis backed                │
│  └────────────────────┘                                              │
└──────────────────────────────────────────────────────────────────────┘
```

### 1. Protocol Module (`server/src/protocol/`)
- Pure wire types (`ClientMessage`, `ServerMessage`), framing (`[u32 BE][bytes]`), and input
  validation constants matching `protocol/messages.md`.
- Zero dependency on Tokio sockets or zone internals. Reusable by headless QA test clients.

### 2. Gateway / Edge Layer (`server/src/gateway/`)
- Owns TCP listener, `TCP_NODELAY`, per-connection Tokio read/write tasks, 64 KiB frame cap,
  `Hello` handshake timeout (5 s), idle timeout (default 5 s, configurable), `Ping`/`Pong`, and per-session chat rate
  limiting.
- Holds **no game world state**. Translates validated client messages into `ZoneCommand`s and
  forwards `ZoneEvent`s back to the socket.
- **M2+ scaling path:** Gateway becomes a standalone stateless process; multiple Gateway nodes sit
  behind an L4 load balancer and route commands to Zone nodes over an internal RPC/bus.

### 3. Auth / Session Directory (`server/src/session/`)
- Owns `Login` validation, case-insensitive display-name uniqueness, `EntityId` allocation, and
  `SessionId -> (EntityId, ZoneId)` routing behind an async-friendly Rust trait (`SessionStore`).
- **M1 implementation:** In-memory store (`InMemorySessionStore`).
- **M2+ scaling path:** Swap in Postgres (accounts/characters) + Redis (active session directory &
  cross-zone presence) without touching Gateway or Zone logic.

### 4. Zone Simulation (`server/src/zone/`)
- Each zone runs as an isolated actor/task owning its own `WorldState` and fixed **20 Hz** tick
  loop (`tokio::time::interval(Duration::from_millis(50))`, missed tick behavior `Skip` or `Delay`
  with fixed `TICK_DT = 0.05` so simulation never warps).
- Communicates with Gateway **exclusively** via typed bounded channels (`ZoneCommand` in,
  `ZoneEvent` / broadcast channel out). Never touches sockets directly.
- Every message and entity is already scoped by `zone_id: u32`.
- **M2+ scaling path:** Zones can be sharded across multiple OS processes or Rocky Linux 9 hosts
  by replacing the in-process mpsc/broadcast channel with a network transport (e.g., gRPC/QUIC or
  NATS), plus a Zone Transfer handshake when a player crosses a zone boundary.

## Rocky Linux 9 Operational Requirements

To make M1 smooth to run on Brent's Rocky Linux 9 VM:
- **Configuration via CLI flags and environment variables** (with sane defaults):
  - `--bind` / `AETHERVALE_BIND` (default `0.0.0.0:7777`)
  - `--max-players` / `AETHERVALE_MAX_PLAYERS` (default `100`)
  - `--idle-timeout-ms` / `AETHERVALE_IDLE_TIMEOUT_MS` (default `5000`)
  - `RUST_LOG` (default `info`) for structured logging (`tracing`).
- **Graceful shutdown:** Handle `SIGTERM` and `SIGINT` cleanly (stop accepting connections, notify/close
  sessions, exit `0`).
- **Packaging:** Provide a simple `systemd` unit example and/or Rocky Linux 9 compatible
  `Containerfile` (Podman/Docker) under `server/deploy/` so running on Rocky 9 takes one command.

## Consequences

- **Positive:** M1 remains fast to build, single-binary, and zero-dependency for local dev and CI,
  while keeping every seam needed for multi-node horizontal scaling clean and testable.
- **Trade-off:** Slightly more internal module boilerplate (`ZoneCommand`/`ZoneEvent`, `SessionStore`
  trait) than a single-file prototype — well worth it to avoid an M2 rewrite.
