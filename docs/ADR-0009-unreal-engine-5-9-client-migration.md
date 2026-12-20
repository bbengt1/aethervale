# ADR-0009: Unreal Engine 5.9 Client Migration & Two-Tier CI Architecture

- **Status:** Accepted (Milestone 8)
- **Date:** 2026-12-20
- **Owner:** Aethervale Architect

## Context

Milestones 1–7 built a complete, playable MMO vertical slice on **Godot 4.8** (`/client`) backed by
an authoritative 20 Hz **Rust Linux server** (`/server`), **SQLite `user_version = 3`**, a shared
**`protocol_version = 5`** length-prefixed JSON TCP wire protocol (`/protocol`), and a 17-scenario
**Rust QA E2E harness** (`/qa`).

On December 10, 2026, Epic Games released **Unreal Engine 5.9**, introducing first-class AI-agent
workflows directly in the editor (**Unreal MCP**, **Unreal Assistant**, **FabToolset**, expanded
**Editor Python APIs** across materials/Blueprints/PCG/UI/animation) alongside **MetaHuman 5.9**
and an updated EULA. Moving the client to **Unreal Engine 5.9** solves both our realistic
character/world visual bar and our agent-assisted worldbuilding workflow.

Because Aethervale's backend and wire protocol are strictly engine-agnostic, we can swap the game
client with **zero changes to `/server`, `/protocol` (`v0.5`), `zone_1_heightmap.{r16,json}`,
SQLite persistence, or `/qa`**.

## Decision

### 1. Parallel Bring-Up & Archive Tag (`godot-m7`)
- The complete Milestone 7 Godot 4.8 state on `main` (`fe89220`) is permanently preserved under
  annotated git tag **`godot-m7`**.
- The new Unreal Engine 5.9 client is built in **`/client-ue`** (`client-ue/Aethervale.uproject`)
  while `/client` (Godot 4.8) remains playable on `main` until `/client-ue` reaches full Milestone 7
  feature parity. Once Brent signs off on live UE 5.9 play, `/client` will be retired cleanly in a
  follow-up PR.

### 2. Zero-Change Backend & Exact Coordinate Conversion Contract (`FAethervaleCoords`)
The wire protocol (`protocol/messages.md` v0.5) and `zone_1_heightmap.{r16,json}` stay in
**right-handed, Y-up meters** (`yaw = 0` faces `-Z`, `+yaw` rotates counter-clockwise / left).
Unreal Engine 5.9 uses **left-handed, Z-up centimeters** (`1.0 m = 100.0 cm`, `Yaw = 0°` faces
`+X`, `+Yaw` rotates clockwise / right when viewed from `+Z`).

All conversion happens strictly at the UE 5.9 client boundary in `FAethervaleCoords`:

| Axis / Angle | Aethervale Wire (RH, Y-up, meters) | Unreal Engine 5.9 (LH, Z-up, cm) |
| --- | --- | --- |
| Forward at `yaw = 0` | `(0, 0, -1)` (`-Z`) | `(1, 0, 0)` (`+X`) |
| Right at `yaw = 0` | `(1, 0, 0)` (`+X`) | `(0, 1, 0)` (`+Y`) |
| Up | `(0, 1, 0)` (`+Y`) | `(0, 0, 1)` (`+Z`) |
| Position `(x, y, z)` → `FVector` | `(wx, wy, wz)` m | `X = -wz * 100.0`, `Y = wx * 100.0`, `Z = wy * 100.0` |
| `FVector` → Position `(x, y, z)` | `wx = Y / 100.0`, `wy = Z / 100.0`, `wz = -X / 100.0` | `(X, Y, Z)` cm |
| Yaw | `wire_yaw` rad (`[-π, π]`, `+` = left) | `UE_Yaw_deg = -rad_to_deg(wire_yaw)` (`[-180, 180]`) |
| Inverse Yaw | `wire_yaw = normalize_rad(-deg_to_rad(UE_Yaw_deg))` | `UE_Yaw_deg` |

**Verification invariant:** `ToWire(ToUnreal(p, yaw)) == (p, yaw)` to floating-point precision,
turning left (`+wire_yaw`) maps to `-Y` (`UE_Yaw = -90°`), and strafing right (`+wx`) maps to `+Y`
with zero mirroring.

### 3. Shared Heightmap Parity (`zone_1_heightmap.r16` → UE 5.9 Landscape)
- `AethervaleCore` implements a pure-C++ `FHeightmapSampler` using the exact ADR-0007 bilinear
  formula on `protocol/terrain/zone_1_heightmap.{r16,json}`, verified against all 14
  `golden_samples` within **`0.002 m` (2 mm)** in CI.
- `client-ue/Scripts/setup_zone1_landscape.py` (UE 5.9 Editor Python) imports `zone_1_heightmap.r16`
  remapped to UE coordinates (`X = -z`, `Y = x`, `100 cm` vertex spacing, `0.1 cm` height scale)
  into the Zone 1 Landscape actor so rendered ground matches authoritative server elevation within
  2 mm.

### 4. Two-Module C++ + Editor Python Architecture (`/client-ue`)
```
client-ue/
├── Aethervale.uproject          # UE 5.9 project descriptor (EngineAssociation: "5.9")
├── Config/                      # DefaultEngine.ini, DefaultGame.ini, DefaultInput.ini
├── Content/                     # UE assets (kept lean; no engine binaries or paid Fab packs)
├── Scripts/                     # UE 5.9 Editor Python automation (Landscape, materials, MCP helpers)
└── Source/
    ├── Aethervale.Target.cs
    ├── AethervaleEditor.Target.cs
    ├── AethervaleCore/          # Pure C++20 (zero UE headers): Coords, Heightmap, Protocol v0.5, ItemCatalog
    │   └── tests/               # Standalone C++ unit tests runnable on ubuntu-latest with clang++
    └── AethervaleClient/        # UE 5.9 game module: TCP client, GameInstance, Pawns, Camera, UMG HUD
```

Separating `AethervaleCore` (pure standard C++20, zero Unreal Engine header dependencies) from
`AethervaleClient` (UE 5.9 Actors/Components/UMG) gives us instant `< 15 s` unit-test feedback on
GitHub-hosted runners and guarantees exact wire/math parity even before a full UE build runs.

### 5. Two-Tier CI Gate & Self-Hosted `ue59` Runner
To preserve our standing rule ("nothing merges unless every CI check passes") with Unreal Engine 5.9:

1. **Tier 1 — GitHub-Hosted (`ubuntu-latest`, always required on every PR):**
   - `Rust server` (`cargo fmt`, `cargo clippy`, unit + integration tests)
   - `Rust QA harness` (`cargo fmt`, `cargo clippy`, unit tests)
   - `End-to-end server + QA suite` (17/17 live E2E scenarios)
   - `Godot client` (kept active until `/client` is retired)
   - `UE Core C++ & Python` — compiles and runs `AethervaleCore` C++20 unit tests (`FAethervaleCoords`,
     14-point `FHeightmapSampler`, v0.5 framing/JSON protocol, 13-item `ItemCatalog`) via `clang++`
     and validates `client-ue/Scripts/*.py` syntax.
2. **Tier 2 — Self-Hosted VM (`[self-hosted, linux, ue59]`, same-repo PRs only):**
   - Dedicated Ubuntu 24.04 x86_64 VM (**8+ vCPU, 32 GB RAM, 150–200 GB SSD**) running UE 5.9 Linux
     toolchain.
   - Runs headless `UnrealBuildTool` C++ compile and `UnrealEditor-Cmd -nullrhi -unattended
     -ExecCmds="Automation RunTests Aethervale;Quit"`.
   - **Security guard (public repo):** Workflow job strictly enforces
     `github.event_name == 'push' || github.event.pull_request.head.repo.full_name == github.repository`
     so untrusted fork PRs can never execute on Brent's LAN runner VM.
   - See [docs/UE59-RUNNER-SETUP.md](UE59-RUNNER-SETUP.md) for VM provisioning and runner setup.

### 6. Licensing & Asset Hygiene
- All Aethervale source code (`/server`, `/protocol`, `/qa`, `/client-ue/Source`,
  `/client-ue/Scripts`) remains **MIT-licensed** (`LICENSE`).
- Unreal Engine 5.9 runtime/editor binaries and Epic/Fab/MetaHuman assets are governed by Epic's
  December 10, 2026 EULA and MUST NOT be committed to the public repository unless redistributable
  (CC0/MIT or explicitly allowed); all committed third-party assets remain tracked in `ASSETS.md`.

## Consequences

- **Pros:** Unlocks Unreal Engine 5.9's native AI-agent ecosystem (Unreal MCP, Unreal Assistant,
  FabToolset, expanded Editor Python APIs) and MetaHuman 5.9 / Nanite / Lumen realism while keeping
  100% of our proven Rust server, SQLite `v3` DB, `protocol_version = 5`, and 17/17 QA E2E suite
  intact.
- **Cons:** Adds a dedicated self-hosted `ue59` runner VM for full UE C++ CI and requires a
  phased client rebuild (Phases 8A → 8B → 8C) to reach Milestone 7 parity before retiring `/client`.
