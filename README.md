# Aethervale

**Aethervale** is an open-source, open-world fantasy MMORPG, modeled in spirit on classic
MMOs such as World of Warcraft. It pairs an authoritative Rust game server on Linux with a
C++20 Unreal Engine 5.9 client built for Apple Silicon macOS (and cross-platform Windows/Linux).

> Status: **Milestone 9** — Realistic UE 5.9 World, Animated Characters, PBR Zone 1, Combat VFX & HUD Polish.
> See [docs/MILESTONE-9.md](docs/MILESTONE-9.md) and [docs/ADR-0010-ue5-realistic-world-and-character-pipeline.md](docs/ADR-0010-ue5-realistic-world-and-character-pipeline.md).

## Architecture

Aethervale uses a classic **client / authoritative server** architecture:

| Component | Technology | Runs on |
| --- | --- | --- |
| Game server (engine) | Rust (`tokio`, SQLite v3) | Linux |
| Game client | Unreal Engine 5.9 (C++20, Slate HUD) | M-series macOS first; Windows/Linux |
| QA harness | Rust headless protocol & load suite | Linux / macOS |
| Protocol | Length-prefixed JSON (`protocol_version = 5`) | `protocol/` |

- The **server is authoritative**: it owns world state, validates movement, combat, cooldowns,
  loot, and persistence, and broadcasts snapshots to clients at 20 Hz.
- The **client** (`client-ue/`) renders the 3D world, drives WoW-style third-person movement &
  prediction, interpolates remote entities, renders combat VFX & floating combat text, and
  displays the Slate HUD/inventory/chat.
- The **protocol** is defined once in `protocol/messages.md` so client and server stay in lockstep.
- The legacy Godot 4 prototype was retired in Milestone 9 and preserved at git tag `godot-m7`.

## Repository layout

```text
aethervale/
├── server/      # Rust authoritative game server (Cargo crate: aethervale-server)
├── client-ue/   # Unreal Engine 5.9 C++20 game client (AethervaleCore + AethervaleClient)
├── qa/          # Rust headless QA harness & E2E verification suite
├── protocol/    # Shared protocol spec (messages.md) and canonical Zone 1 heightmap
├── docs/        # Design docs, ADRs, milestone specs, QA checklists
├── .github/     # CI workflows (Rust server/QA, E2E, UE Core C++20, UE 5.9 build & tests)
├── LICENSE      # MIT
└── README.md
```

## Running locally

### Server (Linux or macOS with Rust)

Requires a recent stable Rust toolchain (https://rustup.rs).

```bash
cd server
cargo run -- --bind 127.0.0.1:7777
cargo test
cargo fmt --check
cargo clippy --all-targets -- -D warnings
```

### Client (Unreal Engine 5.9 on Apple Silicon macOS)

1. Install **Unreal Engine 5.9** (e.g. `/Users/Shared/Epic Games/UE_5.9`).
2. Build and launch `client-ue/AethervaleClient.uproject` from the UE 5.9 Editor or via UnrealBuildTool.
3. Run the pure C++20 core tests & heightmap checks locally without UE:

```bash
clang++ -std=c++20 -Wall -Wextra -Werror \
  -Iclient-ue/Source/AethervaleCore/Public \
  client-ue/Source/AethervaleCore/Private/*.cpp \
  client-ue/Source/AethervaleCore/tests/test_aethervale_core.cpp \
  -o /tmp/test_aethervale_core && /tmp/test_aethervale_core protocol/terrain/zone_1_heightmap.r16
```

## Contributing

Work happens on branches with pull requests. All CI checks (Rust server, Rust QA, E2E suite,
UE Core C++20 & Python, and UE 5.9 Compile & Automation Tests) must pass before merging.
Protocol changes should update `protocol/messages.md` in the same PR as the client/server code
that uses them.

## License

[MIT](LICENSE) © 2026 Brent Bengtson
