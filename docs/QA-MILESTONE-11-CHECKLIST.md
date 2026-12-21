# Milestone 11 QA Verification Checklist — High-Fidelity UE 5.9 World, Streaming & Asset-Pack Pipeline

Mapped 1:1 to [docs/MILESTONE-11.md](MILESTONE-11.md) Acceptance Criteria (#1–#15) and [docs/ADR-0012-ue5-high-fidelity-world-streaming-and-assets.md](ADR-0012-ue5-high-fidelity-world-streaming-and-assets.md). Protocol and server persistence remain unchanged (`protocol_version = 6`, SQLite `v4`).

## Acceptance Criteria Checks

- [ ] **AC #1 — CC0 PBR Terrain (`M_Zone1_Terrain`):**
  - 2K CC0 PBR texture sets (`_BC` sRGB, `_N` BC5 Normal, `_ORM` linear packed) exist under `/Game/Environment/Terrain/Textures/` for all 4 canonical layers (`T_Terrain_Grass_*`, `T_Terrain_Dirt_*`, `T_Terrain_Sand_*`, `T_Terrain_Rock_*`).
  - `/Game/Materials/M_Zone1_Terrain` is resolved automatically by `AAethervaleTerrainActor::ResolveTerrainMaterial()`, driven by existing per-vertex layer weights.
  - World-aligned UVs (`2–4 m` repeat) + world-space macro noise breakup eliminate obvious tiling across the `128 m` tile at normal camera distance.
  - Triplanar cliff rock projection activates on steep slopes (`Normal.Z < 0.78`) with zero vertical texture stretching.
  - Per-layer ORM roughness is modulated by `VertexColor.A` (wet shoreline glossier; grass/dirt/rock matte).
- [ ] **AC #2 — CC0 PBR Pond Water (`M_Zone1_Water`):**
  - `/Game/Materials/M_Zone1_Water` is resolved automatically by `AAethervaleWaterActor::ResolveWaterMaterial()` over the western pond basin `(-22, 8)` at `water_level = -0.35 m` (`Z = -35.0 cm`).
  - Renders dual scrolling normal-mapped ripples alongside the existing CPU vertex-wave animation.
  - Displays visible depth-based shoreline absorption (`SceneDepth` minus pixel depth) and a soft shoreline foam band (`< 0.25–0.4 m` depth delta).
- [ ] **AC #3 — Real Open-License 3D Foliage, Rocks & Camp Props with LODs:**
  - With asset packs fetched, zero `/Engine/BasicShapes/*` primitives are visible in Zone 1; all HISM slots render real CC0 / MIT / CC-BY 4.0 meshes:
    - Conifers (`/Game/Props/SM_TreeTrunk` + `SM_PineCanopy`, or `SM_PineTree`)
    - Broadleaf trees (`/Game/Props/SM_TreeTrunk` + `SM_FoliageCluster`, or `SM_OakTree`)
    - Grass clumps/cards (`/Game/Props/SM_GrassClump`)
    - Mossy boulders (`/Game/Props/SM_Boulder`)
    - Starter camp props (`/Game/Props/SM_Tent`, `SM_WoodCrate`, `SM_Signpost`, `SM_Campfire`, `SM_CampfireLogs`)
  - Every replacement mesh has explicit **LOD0–LOD3** with monotonically decreasing triangle counts meeting ADR-0012 targets:
    - Trees: LOD0 `<= 6,000` tris, LOD3 `<= 300` tris, HISM cull end `~180 m`
    - Boulders: LOD0 `<= 2,000` tris, LOD3 `<= 150` tris, HISM cull end `~150 m`
    - Camp props: LOD0 `<= 3,000` tris, LOD3 `<= 250` tris, HISM cull end `~120 m`
    - Grass clumps/cards: LOD0 `<= 400` tris, LOD3 `<= 40` tris, HISM cull end `35–50 m`
  - If Nanite is enabled for static rocks/props on M-series Metal, verify it is strictly opt-in with a clean non-Nanite LOD0–LOD3 fallback and no frame-time regression or visual artifacts.
- [ ] **AC #4 — Volumetric Atmosphere & Twilight Lumen Lighting:**
  - `AVolumetricCloud`, Exponential Height Fog (with volumetric fog enabled), and tuned twilight Lumen lighting are active in Zone 1 and parameterized for a future single time-of-day driver.
  - Atmosphere actors spawn null-safely and never crash or stall headless Linux automation.
- [ ] **AC #5 — Terrain Heightmap & Chunk-Seam Parity (`<= 0.002 m`):**
  - Client terrain elevation still matches `protocol/terrain/zone_1_heightmap.r16` (and chunked tile files where used) within **`<= 0.002 m`** against the Rust server's `FHeightmapSampler`.
  - Chunked tile manifest (`protocol/terrain/zone_<id>_tiles.json`) and tiles (`zone_<id>_tile_<cx>_<cz>.r16`, `256 × 256` `u16_le`, `1.0 m` spacing, `255` unique cells per edge) share **byte-identical** `u16` boundary vertices across every adjacent seam, validated by automated tests that fail on any seam mismatch.
  - Single-tile Zone 1 (`zone_1_heightmap.r16` as tile `(0, 0)`) behaves identically on both Rust server and UE 5.9 `AAethervaleTerrainActor`.
  - World Partition cell mapping (`255 m × 255 m` per tile) and HLOD proxy setup remain purely client-side visual concerns with zero server interest-management regression.
- [ ] **AC #6 — Zero Floating or Sunken Props & Clear Paths/Spawn:**
  - Automated grounding assertions and visual inspection confirm zero trees, boulders, grass clumps, or camp props float above or sink below terrain beyond intended embed tolerance.
  - Deterministic seeded scatter keeps all 4 `zone_1_heightmap.json` dirt paths and the `(0, 0)` starter spawn clearing unobstructed (0 path/spawn violations).
- [ ] **AC #7 — Headless Linux UE 5.9 CI Fallback Safety & Automation Tests:**
  - All new mesh/material/texture references load softly (`TSoftObjectPtr` / `LoadOptionalMeshOrFallback`) and fall back cleanly (`authored material → transient vertex-color material → BasicShapeMaterial`; real meshes → Milestone 9 primitives) when external asset packs are absent.
  - Headless UE 5.9 Automation Tests pass on the self-hosted Linux runner **without** asset packs (`--ci-skip` fallback mode) and, where runnable, **with** packs fetched — with zero null dereferences, zero `ensure`/check failures, and zero missing-asset errors in logs.
- [ ] **AC #8 — SHA-256 Asset Manifest & `scripts/fetch_assets.py` Safety:**
  - `client-ue/Content/asset_manifest.json` declares `schema_version`, pack `id`, `version`, `url`, `sha256`, `bytes`, `extract_to`, and `license`.
  - `scripts/fetch_assets.py` uses Python 3 standard library only and runs cleanly on macOS, Linux, and Windows.
  - Default mode downloads missing/outdated packs, verifies SHA-256 **before** extraction, extracts into `extract_to`, and skips already-verified packs idempotently.
  - `--verify` exits `0` for intact installed packs and exits **non-zero** on any missing or tampered file.
  - `--ci-skip` exits `0` immediately with zero network access.
  - Automated Python unit tests verify archive entries with absolute paths (`/etc/...`, `C:\...`), `..` path traversal (Zip Slip), or destinations outside `client-ue/Content/` are strictly rejected before writing to disk.
- [ ] **AC #9 — Repository Size Budget (`< 50 MB` Committed Binaries):**
  - Total committed binary assets remain strictly **`< 50 MB`**; zero multi-GB asset packs are tracked in git.
  - `.gitignore` excludes fetched pack archives, extracted third-party source binaries, and derived `.uasset` binaries outside the intentional committed subset.
- [ ] **AC #10 — Third-Party License Audit (`THIRD_PARTY_LICENSES.md`):**
  - Every asset committed to `client-ue/Content/` or distributed in an external asset pack is licensed **CC0**, **MIT**, or **CC-BY 4.0** (zero Fab / Unreal Marketplace EULA-restricted assets).
  - `client-ue/Content/THIRD_PARTY_LICENSES.md` records path, description, author/source URL, license, and pack `id`/version for every asset.
- [ ] **AC #11 — Protocol & Server Unchanged:**
  - `protocol_version = 6` and SQLite `user_version = 4` are unchanged; no wire-protocol regressions.
  - All Rust server unit tests (including new Phase 11C chunked tile-manifest & seam-validation unit tests), Rust QA harness unit tests (`16/16`), and all live E2E scenarios (**20/20**, including M10 Scenarios 18–20) remain green.
- [ ] **AC #12 — Full 5/5 CI Merge Gate:**
  - Every Milestone 11 PR passes all 5 CI checks before merge:
    1. `Rust server`
    2. `Rust QA harness`
    3. `UE Core C++ & Python` (including `fetch_assets.py` safety unit tests)
    4. `End-to-end server + QA suite` (all 20/20 scenarios)
    5. `UE 5.9 Compile & Automation Tests` (self-hosted Linux runner in fallback mode)
- [ ] **AC #13 — M-Series macOS Metal Performance Budgets:**
  - Zone 1 sustains ADR-0012 budgets on M-series macOS (Metal):

    | Metric | 1080p Target | 1440p Target |
    | --- | --- | --- |
    | Frame rate | `>= 60 FPS` | `>= 60 FPS` |
    | Draw calls (Zone 1 view) | `<= 1,500` | `<= 1,500` |
    | Visible triangles | `<= 6 M` | `<= 8 M` |
    | GPU memory (textures + meshes) | `<= 2.0 GB` | `<= 2.5 GB` |
    | Game-thread frame time | `<= 8 ms` | `<= 8 ms` |

- [ ] **AC #14 — Live M-Series macOS Playtest (Brent):**
  - Fresh `git pull origin main`, `python3 scripts/fetch_assets.py`, and `Build.sh` rebuild of `AethervaleEditor` on M-series macOS against the live Rust server.
  - Visual verification of PBR terrain (no tiling, no cliff stretching), animated normal-mapped pond water with shoreline foam, real 3D trees/grass/boulders/camp props with smooth LOD transitions and zero floating props, volumetric clouds/fog, and full Milestone 10 gameplay (Captain Aldric quests, Merchant Mara vendor buy/sell, combat, loot, persistence).
- [ ] **AC #15 — No Private Data or Secrets:**
  - Zero private LAN IPs, hostnames, SSH keys, credentials, or tokens in any committed file, manifest, script, or PR description.

## Automated Verification Commands

```bash
# 1. Asset-pack fetcher & safety checks (Phase 11C)
python3 scripts/fetch_assets.py --ci-skip
python3 scripts/fetch_assets.py --verify   # after fetching packs locally

# 2. Repo binary budget check (< 50 MB committed under client-ue/Content)
du -sh client-ue/Content

# 3. Rust server + chunked heightmap seam parity tests
cargo clippy --manifest-path server/Cargo.toml --all-targets -- -D warnings
cargo test --manifest-path server/Cargo.toml

# 4. Rust QA harness + full 20-scenario live E2E suite
cargo clippy --manifest-path qa/Cargo.toml --all-targets -- -D warnings
cargo test --manifest-path qa/Cargo.toml
```

## Phase Sign-Off Gates

- [ ] **Phase 11A Gate (PBR Terrain & Water):** `M_Zone1_Terrain` & `M_Zone1_Water` verified with CC0 2K PBR textures, fallback chain verified in headless CI, heightmap parity `<= 0.002 m`, `THIRD_PARTY_LICENSES.md` updated, 5/5 CI green.
- [ ] **Phase 11B Gate (3D Foliage, Props, LODs & Atmosphere):** All prop override slots populated with open-license LOD0–LOD3 meshes and HISM cull distances, volumetric clouds/fog + Lumen active, zero floating props, 0 path/spawn violations, null-safe fallback verified in headless CI, 5/5 CI green.
- [ ] **Phase 11C Gate (Asset Pipeline & Chunked Streaming):** `asset_manifest.json` + `scripts/fetch_assets.py` (SHA-256 + traversal rejection + `--verify` + `--ci-skip`), `.gitignore` + `< 50 MB` repo budget, `zone_<id>_tiles.json` + seam-parity validation in Rust server and UE 5.9 `AAethervaleTerrainActor`, World Partition / HLOD foundation, 5/5 CI green.
- [ ] **Final Milestone 11 Sign-Off:** License audit complete, ADR-0012 M-series macOS performance budgets met, and Brent's live end-to-end playtest confirmed green.
