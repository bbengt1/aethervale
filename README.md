# Aethervale

**Aethervale** is an open-source, open-world fantasy MMORPG, modeled in spirit on classic
MMOs such as World of Warcraft. The project starts small on purpose: a basic, solid
foundation (authoritative server loop, smooth player movement, chat) that later systems
(combat, quests, zones, classes) can be built on.

> Status: early scaffolding. See [docs/MILESTONE-1.md](docs/MILESTONE-1.md) for the first milestone.

## Architecture

Aethervale uses a classic **client / authoritative server** architecture:

| Component | Technology | Runs on |
| --- | --- | --- |
| Game server (engine) | Rust | Linux |
| Game client | Godot 4 (GDScript), 4.3+ | M-series macOS first; Windows/Linux later |
| Protocol | Shared message definitions | `protocol/` |

- The **server is authoritative**: it owns world state, validates movement and actions, and
  broadcasts state to clients.
- The **client** renders the 3D world, handles input and camera, interpolates other players,
  and displays UI/chat. It never decides game outcomes.
- The **protocol** is defined once in `protocol/` so client and server stay in lockstep.
  Milestone 1 uses length-prefixed JSON for simplicity, with a path to a compact binary
  format (e.g., MessagePack or Protobuf) later.

## Repository layout

```
aethervale/
├── server/      # Rust authoritative game server (Cargo crate: aethervale-server)
├── client/      # Godot 4 project (GDScript)
├── protocol/    # Client/server protocol spec (messages.md) shared by both sides
├── docs/        # Design docs, milestones, architecture decisions
├── .github/     # CI workflows
├── LICENSE      # MIT
└── README.md
```

## Running locally

### Server (Linux, or any machine with Rust)

Requires a recent stable Rust toolchain (https://rustup.rs).

```bash
cd server
cargo run            # prints the startup banner
cargo test           # run unit tests
cargo fmt --check    # formatting
cargo clippy --all-targets -- -D warnings
```

### Client (M-series macOS)

1. Install Godot 4.3 or newer (Apple Silicon build), e.g. from https://godotengine.org/download
   or `brew install --cask godot`.
2. Open the Godot Project Manager, choose **Import**, and select `client/project.godot`.
3. Press **Run** (F5). The client is a stub for now; networking arrives in Milestone 1.

Headless import check:

```bash
godot --headless --path client --import
```

## Milestone 1

The first milestone is a vertical slice: **two Mac clients connect to the Linux server, spawn
into a starter 3D zone, walk around with WoW-style controls, see each other move smoothly,
and exchange zone chat.** Details, acceptance criteria, and the work breakdown are in
[docs/MILESTONE-1.md](docs/MILESTONE-1.md).

## Contributing

Work happens on branches with pull requests. CI must pass (`cargo fmt`, `cargo clippy`,
`cargo test`) before merging. Protocol changes should update `protocol/messages.md` in the
same PR as the client/server code that uses them.

## License

[MIT](LICENSE) © 2026 Brent Bengtson
