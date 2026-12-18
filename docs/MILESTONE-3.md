# Milestone 3 — Stylized Fantasy Valley & Terrain Upgrade

## Goal

Test Godot 4.8's real stylized fantasy (WoW-inspired) visual and terrain ceiling on M-series Macs
by transforming Aethervale's flat placeholder starter zone and primitive capsules into a sculpted,
atmospheric fantasy valley with shared server/client ground height and real CC0/MIT animated models
— while keeping `bbengt1/aethervale` lean, pure MIT/CC0, on `protocol_version = 2`, and 4/4 green
in CI (including headless Godot 4.8).

Shared terrain height design is locked in [docs/ADR-0004-shared-terrain-height.md](ADR-0004-shared-terrain-height.md)
and [protocol/terrain/zone_1.json](../protocol/terrain/zone_1.json).

## Scope

**In scope**
- **Shared Sculpted 3D Terrain (`protocol/terrain/zone_1.json`):**
  - Rolling hills, flat camp clearing around `(0, 0)` (including Training Dummy at `(8, -8)`),
    sunken pond basin at `(-22, 8)` (`water_level = -0.35 m`), dirt paths radiating from camp, and
    a natural valley rim framing the `[-100, 100]` zone.
  - `TerrainSampler` trait in Rust (`server/src/terrain/`) and matching `TerrainSampler` in GDScript
    (`client/scripts/world/terrain_sampler.gd`), verified against the 12 golden vectors in
    `protocol/terrain/zone_1.json` within `0.002 m`.
  - No `protocol_version` bump (`protocol_version = 2` stays compatible; `Position.y` now reflects
    authoritative terrain height).
- **Atmosphere, Lighting & Stylized Shaders (Forward+ tuned for M-series Mac):**
  - Stylized golden-hour sky (`ProceduralSkyMaterial` / `WorldEnvironment`), warm directional sun
    with soft shadows, distance/height fog, ACES/AgX tonemapping, and subtle bloom.
  - Custom `.gdshader` terrain splat shader (lush grass, warm dirt paths from `zone_1.json`, rocky
    steep slopes via normal slope, sandy pond banks).
  - Instanced wind-swaying stylized grass (`MultiMeshInstance3D`) and translucent animated water
    plane for the pond.
- **CC0 / MIT Animated Fantasy Models & Environment Props:**
  - Replace primitive capsules/blocks with open-source CC0/MIT `.glb` models (e.g. Quaternius,
    KayKit, Kenney) for player characters, Timber Wolves, Wild Boars, Training Dummy, stylized trees,
    rocks, and camp props (tents, banners, campfire, barrels).
  - Wired `Idle`, `Run`, `Attack`, and `Death` animations via `AnimationPlayer` (with clean graceful
    fallback if a clip name differs).
  - Every third-party asset logged in root [ASSETS.md](../ASSETS.md) with author, source URL, and
    CC0/MIT license; total added binary assets kept under **25 MB**.

**Out of scope (Milestone 4+)**
- Jumping/vertical physics, swimming/drowning, overhangs/caves, NavMesh obstacle pathfinding,
  multiple zones/portals, quests/loot/inventory, or audio/music.

## Acceptance Criteria

Milestone 3 is done when all of the following are true:

1. `server/`, `client/`, and `qa/` all sample `protocol/terrain/zone_1.json` and pass golden-vector
   parity tests within `0.002 m` across all 12 sample points.
2. Server sets authoritative `Position.y = terrain.height_at(x, z)` on spawn, every movement tick,
   respawn, and character load (automatically snapping existing M2 saved characters onto hills).
3. Client renders the sculpted 3D valley mesh with terrain splat shader (grass, dirt paths, rocky
   slopes, pond shoreline), animated pond water, instanced stylized grass, and warm WoW-inspired
   sky/lighting/fog running smoothly on M-series Macs.
4. Players, Timber Wolves, Wild Boars, Training Dummy, trees, rocks, and camp props use CC0/MIT
   stylized fantasy `.glb` assets with working `Idle`/`Run`/`Attack`/`Death` animations and stay
   planted cleanly on hills without floating or sinking.
5. All third-party assets are documented in `ASSETS.md` (pure CC0/MIT, total binary additions
   `< 25 MB`).
6. Headless Godot 4.8 (`--headless --import`, `test_protocol.gd`, `--quit-after 3`) and all 4
   GitHub CI jobs (`Rust server`, `Rust QA harness`, `Godot client`, `End-to-end server + QA suite`)
   pass green on `main`, including a new QA live assertion that players and NPCs sit on
   `terrain_height(x, z)`.

## Work Breakdown by Role

### Architect
- [x] Lock `protocol/terrain/zone_1.json` (formula + 12 golden samples), `docs/ADR-0004-shared-terrain-height.md`, `docs/MILESTONE-3.md`, and `ASSETS.md`.
- [ ] Review Server, Client, and QA PRs for terrain parity, asset licensing/size discipline, headless CI stability, and visual quality.

### Server Dev
- Add `server/src/terrain/mod.rs` with `TerrainSampler` trait + `AnalyticalTerrain` loaded from `protocol/terrain/zone_1.json`.
- Wire `TerrainSampler` into `zone/` (player & NPC spawn, 20 Hz movement, respawn) and `persistence/` (snap loaded `pos_y` to terrain height).
- Add unit tests asserting all 12 `golden_samples` match within `0.002 m` and integration tests confirming non-zero `Position.y` on hills.

### Client Dev
- Add `client/scripts/world/terrain_sampler.gd` matching `protocol/terrain/zone_1.json` (tested against all 12 `golden_samples` in `test_protocol.gd`).
- Build sculpted Zone 1 terrain mesh (`ArrayMesh`/`SurfaceTool`) with terrain splat `.gdshader`, animated pond water shader, `MultiMeshInstance3D` wind-swaying grass, and WoW-inspired `WorldEnvironment` (sky, sun, shadows, fog, tonemapping).
- Integrate CC0/MIT stylized fantasy `.glb` models + `AnimationPlayer` (`Idle`/`Run`/`Attack`/`Death`) for players, wolves, boars, training dummy, trees, rocks, and camp props; document every pack in `ASSETS.md` (keeping total binaries `< 25 MB`) and verify headless Godot 4.8 CI stays green.

### QA
- Update `qa/` live E2E scenarios to sample `protocol/terrain/zone_1.json` and assert authoritative `Position.y` matches `terrain_height(x, z)` within `0.01 m` for all 6 spawned NPCs and moving players across hills/pond.
- Add `docs/QA-MILESTONE-3-CHECKLIST.md` covering visual/FPS spot-checks on M-series Mac (hills, pond, animations, lighting, zero floating/sinking).
