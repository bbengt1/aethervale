# Milestone 6 — Terrain3D Worldbuilding & Realistic/Heroic Characters

## Goal

Elevate Aethervale from low-poly placeholder visuals to a grounded, MMO-scale open-world fantasy
experience: migrate Zone 1 ("Aethervale Starter Valley") onto **Terrain3D (`v1.1.0-stable`)** backed
by a **shared deterministic 16-bit heightmap** (`protocol/terrain/zone_1_heightmap.{r16,json}`),
layer **CC0 PBR terrain materials, atmospheric Forward+ lighting, and water**, and replace the
cartoonish chibi KayKit Knight with **heroic/realistic-proportioned humanoid characters** for
Warrior, Mage, and Cleric — all with **zero wire-protocol changes** (`protocol_version = 4` stays
unchanged) and full server-authoritative elevation parity.

Architectural decisions and exact heightmap math are locked in
[docs/ADR-0007-terrain3d-and-realistic-world-pipeline.md](ADR-0007-terrain3d-and-realistic-world-pipeline.md).

## Scope

**In scope**
- **Shared Heightmap Contract (`protocol/terrain/`):**
  - `protocol/terrain/zone_1_heightmap.r16` (128 KB, `256 × 256` `u16_le`, `1.0 m` vertex spacing,
    `origin = (-128, -128)`, `min_height = -10.0 m`, `height_scale = 0.001 m`).
  - `protocol/terrain/zone_1_heightmap.json` (`schema_version = 2`, metadata, SHA-256, paths, and
    14 bilinear `golden_samples` including sub-texel coordinates).
  - `protocol/terrain/generate_zone_1_heightmap.py` (`--refresh-golden` workflow for Terrain3D
    sculpt/export sync).
- **Authoritative Server & QA Heightmap Sampler (`server/` + `qa/`):**
  - Implement `HeightmapTerrain` behind the existing `TerrainSampler` trait in
    `server/src/terrain/mod.rs` (zero new crates; `include_bytes!` + `u16::from_le_bytes` + exact
    ADR-0007 bilinear interpolation) and switch Zone 1 to `HeightmapTerrain::zone_1()`.
  - Mirror `HeightmapTerrain` in `qa/src/terrain.rs` and assert all 14 `golden_samples` match within
    `0.002 m` (2 mm), flat camp clearing (`(0, 0)` and `(8, -8)` at `y = 0.0`), pond basin below
    `water_level`, bounds clamping, and live E2E authoritative `Position.y` verification on Zone 1.
  - Existing SQLite databases (`PRAGMA user_version = 2`) load with zero migration and automatically
    re-snap saved characters to the new heightmap on login.
- **Godot 4.8 Client — Terrain3D v1.1.0 & Realistic PBR World (`client/`):**
  - Install official MIT **Terrain3D `v1.1.0-stable`** GDExtension (`client/addons/terrain_3d/`)
    supporting macOS (Apple Silicon + Intel), Linux x86_64, and Windows x86_64.
  - Update `client/scripts/world/terrain_sampler.gd` to read `zone_1_heightmap.{r16,json}` with the
    exact ADR-0007 bilinear formula and verify all 14 `golden_samples` in `client/tests/test_protocol.gd`.
  - Replace the procedural Zone 1 ground mesh in `starter_zone.gd` with **Terrain3D** populated from
    `zone_1_heightmap.r16`, textured with **CC0 PBR ground materials** (grass, dirt trail, cliff
    rock, riverbed sand — albedo/normal/roughness/height) + Terrain3D foliage/prop scatter +
    realistic water plane and Godot 4.8 Forward+ atmosphere (physical sky, directional sun shadows,
    SSAO/SDFGI/volumetric fog tuned for smooth M-series Mac performance).
  - Verify `godot4 --headless --path client --import` and unit tests pass cleanly in Linux CI with
    the Terrain3D addon installed.
- **Godot 4.8 Client — Heroic/Realistic-Proportioned Characters (`client/`):**
  - Replace chibi `knight.glb` with **adult, heroic-proportioned (~1.8 m tall) CC0/MIT humanoid
    rigged `.glb` model(s)** with skeletal animations (`Idle`, `Walk`/`Run`, `Attack`/`Cast`,
    `Death`) and natural skin/PBR armor materials.
  - Distinct class silhouettes & properly bone-attached gear for **Warrior**, **Mage**, and
    **Cleric** (visible in Character Select turntable, Character Creation preview, and in-world
    local/remote avatars).
  - Log every new addon, texture set, and `.glb` model with license & source URL in `ASSETS.md`
    within the updated 100 MB budget.
- **QA Checklist & Live Verification:**
  - Add `docs/QA-MILESTONE-6-CHECKLIST.md` covering heightmap parity, Terrain3D headless CI, visual
    and functional sign-off for all 3 classes and Zone 1 terrain.

**Out of scope (Milestone 7+)**
- Multi-zone streaming / zone transitions (Zone 2+), dynamic weather/day-night server sync,
  equipment loot/inventory visual swapping, character face/hair mesh customization sliders, or
  wire-protocol changes (`protocol_version` stays `4`).

## Acceptance Criteria

Milestone 6 is done when all of the following are true:

1. `server/`, `qa/`, and `client/` all evaluate Zone 1 elevation from
   `protocol/terrain/zone_1_heightmap.{r16,json}` and pass all 14 `golden_samples` within
   **`0.002 m` (2 mm)** in CI unit tests (including sub-texel coordinates).
2. Existing M5 SQLite accounts and characters log in seamlessly on `protocol_version = 4`, with
   ground elevation snapped cleanly to the new heightmap and zero floating/sinking across camp,
   pond bank, hills, and valley rim.
3. Zone 1 in Godot 4.8 renders via **Terrain3D `v1.1.0-stable`** using `zone_1_heightmap.r16` with
   multi-layer CC0 PBR ground textures (grass, dirt paths, cliff rock, riverbed), realistic water,
   and atmospheric Forward+ lighting on M-series macOS.
4. Player characters use **heroic/realistic adult proportions** (~1.8 m) with clean skeletal
   animations and distinct Warrior, Mage, and Cleric gear/silhouettes on Character Select, Character
   Creation, and in-world avatars (no clipping, no tinted skin, no chibi KayKit Knight).
5. All third-party binaries, addons, PBR textures, and models are CC0-1.0 or MIT, tracked in
   `ASSETS.md`, and keep total binary assets under 100 MB.
6. All 4 GitHub CI jobs (`Rust server`, `Rust QA harness`, `Godot client` with Terrain3D headless
   import + GDScript tests, and live `End-to-end server + QA suite`) pass green on `main`.

## Work Breakdown by Role

### Architect
- Author `docs/ADR-0007-terrain3d-and-realistic-world-pipeline.md`, `docs/MILESTONE-6.md`, updated
  `ASSETS.md` policy, and the shared Zone 1 heightmap artifacts
  (`protocol/terrain/zone_1_heightmap.{r16,json}` + `generate_zone_1_heightmap.py`).
- Review and merge Server/QA lockstep PR and Client Terrain3D + Heroic Characters PR once all CI
  checks pass.

### Server Dev & QA (Lockstep PR)
- Implement `HeightmapTerrain` behind `TerrainSampler` in `server/src/terrain/mod.rs` and mirror it
  in `qa/src/terrain.rs` against `protocol/terrain/zone_1_heightmap.{r16,json}`.
- Switch Zone 1 to `HeightmapTerrain::zone_1()`, keep `AnalyticalTerrain` available for legacy unit
  tests, and ensure all existing M1–M5 E2E scenarios plus new heightmap elevation parity assertions
  pass green.
- Add `docs/QA-MILESTONE-6-CHECKLIST.md`.

### Client Dev
- Integrate official MIT **Terrain3D `v1.1.0-stable`** GDExtension (`client/addons/terrain_3d/`)
  and confirm headless Linux CI compatibility.
- Implement `HeightmapTerrain` in `client/scripts/world/terrain_sampler.gd` (with golden-sample
  tests in `client/tests/test_protocol.gd`) and render Zone 1 through Terrain3D with CC0 PBR ground
  textures, foliage/props, water, and Forward+ lighting.
- Replace chibi KayKit characters with heroic/realistic-proportioned CC0/MIT humanoid rigged
  characters and class gear for Warrior, Mage, and Cleric; update `ASSETS.md`.
