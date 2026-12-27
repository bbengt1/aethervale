# Milestone 15 QA Verification Checklist — Forest Visuals & Nanite Foliage

Mapped 1:1 to [docs/MILESTONE-15.md](MILESTONE-15.md) Acceptance Criteria (#1–#9) and [docs/ADR-0016-forest-visuals-and-nanite-foliage.md](ADR-0016-forest-visuals-and-nanite-foliage.md). Protocol and database stay frozen (**`protocol_version = 7`**, SQLite **`user_version = 4`**).

## Acceptance Criteria Checks

- [ ] **AC #1 — Zero Protocol / Server Regression:**
  - `protocol_version = 7` and SQLite `user_version = 4` remain unchanged across all Milestone 15 PRs.
  - All Rust server unit/integration tests and the 22/22 live E2E QA suite remain green with live Central Time (`America/Chicago`) world clock intact.
- [ ] **AC #2 — Nanite Foliage & Zero VSM Overflow:**
  - All Zone 1 and Zone 2 forest meshes (trees, rocks, logs, understory) use Nanite `UInstancedStaticMeshComponent`s (plain ISM, not HISM) with `WorldPositionOffsetDisableDistance` clamped in `3500–5000 cm` on wind-enabled foliage and dynamic shadows disabled on tiny groundcover (grass/ferns/shrubs).
  - UE 5.9 macOS Metal verification spike locks either Nanite Foliage Voxels or standard Nanite geometry-modeled foliage in `client-ue/Config/DefaultEngine.ini` (`r.Nanite=1`, `r.Shadow.Virtual.Enable=1`).
  - Explicit `~/Library/Logs/Unreal Engine/AethervaleEditor/Aethervale.log` audit on Brent's Mac confirms **zero** Virtual Shadow Map (`VirtualShadowMap`) non-Nanite queue overflow warnings during Zone 1 and Zone 2 playtesting.
- [ ] **AC #3 — Normalized Asset Scales & Open Licenses:**
  - `SM_Z2_Basalt_River` (raw FBX ~`6.6 × 5.4 × 3.5 cm`) and all Zone 1/Zone 2 forest pack meshes import with verified metric bounds.
  - Any new forest assets ship via GitHub Release archive `assets-forest-v1`, declared in `client-ue/Content/asset_manifest.json` with verified SHA-256 checksums for `scripts/fetch_assets.py` and licensed strictly **CC0**, **MIT**, or **CC-BY 4.0** in `client-ue/Content/THIRD_PARTY_LICENSES.md`.
  - Committed binary assets under `client-ue/Content` remain strictly **`< 50 MB`**; zero private LAN IPs, hostnames, credentials, or secrets committed.
- [ ] **AC #4 — Deterministic Four-Layer Biomes (`AethervaleCore::BiomeScatter`):**
  - Pure-C++ `AethervaleCore::BiomeScatter` generates byte-for-byte identical Zone 1 (*Aethervale Starter Valley*) and Zone 2 (*Ashenwood Hollow*) layouts per `zone_id` across runs and machines.
  - Both zones render four distinct ecological layers: canopy (`6–10 m` Poisson spacing, slope `<= 32°`), understory (`1.5–4.5 m` trunk/outcrop affinity), ground cover/boulders/fallen logs, and gameplay clearing masks.
- [ ] **AC #5 — Zero Floating Props & Clean Sightlines:**
  - Every scattered tree, fern, rock, and log across Zone 1 and Zone 2 is grounded to the ADR-0004 terrain heightmap (`ComputeGroundedZOffset` + slope embed margin) with `<= 1 cm` float tolerance.
  - Mandatory deterministic exclusion radii hold cleanly: sanctuary spawn pads `>= 12 m`, friendly NPCs/hubs `>= 8 m`, Runestone Portals `>= 9 m`, main travel trails `>= 5 m`, and above waterline (`z > water_level + margin`), with canopy trunk clearance `>= 2.8 m` for clean third-person camera sightlines.
- [ ] **AC #6 — Volumetric Clouds & Canopy Lighting:**
  - `AAethervaleAtmosphereActor` renders `UVolumetricCloudComponent`, directional light shafts (`bEnableLightShaftOcclusion`, `bEnableLightShaftBloom`), volumetric height fog scattering, distance-clamped wind sway, and woodland ACES tone mapping synchronized to live Central Time `WorldTimeSync` across dawn, midday, dusk, and night.
  - Player/NPC nameplates, target rings, and Slate HUD elements remain crisp and legible under dense canopy shade at all hours.
- [ ] **AC #7 — Headless CI & Automation Tests:**
  - Every Milestone 15 code PR passes all **5/5 CI checks** without GPU or external asset packs:
    1. `Rust server`
    2. `Rust QA harness`
    3. `UE Core C++ & Python` (including `BiomeScatter` determinism, slope/waterline, and clearing exclusion unit tests plus importer `--dry-run` checks)
    4. `End-to-end server + QA suite` (22/22 live E2E)
    5. `UE 5.9 Compile & Automation Tests` (plain ISM & WPO clamp, Zone 1+2 prop grounding `<= 1 cm`, scatter exclusions, 24-hour volumetric cloud parameter continuity, and null-safe headless execution)
- [ ] **AC #8 — M-Series macOS Metal Performance:**
  - Both Zone 1 and Zone 2 sustain **`>= 60 FPS`** on M-series macOS (Metal) across midday, golden hour, and night with volumetric clouds, canopy lighting, and dense four-layer Nanite foliage active.
- [ ] **AC #9 — Live M-Series macOS Playtest (Brent):**
  - Fresh `git pull origin main`, re-import of Nanite forest meshes (without `-NullRHI`), and `Build.sh` rebuild of `AethervaleEditor` on Brent's MacBook Pro against the live Rust server.
  - Brent verifies upgraded Zone 1 & Zone 2 forest density, zero floating props, clean camera sightlines along trails/hubs, volumetric clouds & dappled canopy lighting, zero VSM warnings in `Aethervale.log`, and `>= 60 FPS`.

## Automated Verification Commands

```bash
# 1. Repo binary budget check (< 50 MB committed under client-ue/Content)
du -sh client-ue/Content

# 2. Importer offline validation (Nanite-by-default + SM_Z2_Basalt_River scale check)
python3 client-ue/Scripts/build_zone1_props_and_lods.py --dry-run
python3 client-ue/Scripts/build_zone2_foliage_and_lods.py --dry-run

# 3. Terrain tile manifest & asset-pack fetcher safety check (no network)
python3 scripts/validate_tile_manifest.py
python3 scripts/fetch_assets.py --ci-skip

# 4. Rust server & QA harness regression checks
cargo test --manifest-path server/Cargo.toml
cargo test --manifest-path qa/Cargo.toml

# 5. macOS playtest VSM log audit (run on Brent's MacBook Pro after playtest)
grep -i "VirtualShadowMap" ~/Library/Logs/Unreal\ Engine/AethervaleEditor/Aethervale.log || echo "Zero VSM warnings"
```

## Phase Sign-Off Gates

- [ ] **Phase 15A Gate (Nanite Foliage Pipeline, Metal Spike & VSM Cleanliness):** Plain ISM migration (`AAethervaleZonePropsActor`), `WorldPositionOffsetDisableDistance` clamping (`3500–5000 cm`), Nanite-by-default Zone 1 & Zone 2 importers, `SM_Z2_Basalt_River` metric scale normalization (`25x`), `DefaultEngine.ini` Nanite/VSM config, `assets-forest-v1` license & SHA-256 audit (if added), `Aethervale.Phase15A.NaniteIsmAndVsmConfig` green (5/5 CI), and zero VSM queue overflow warnings in `Aethervale.log` on Mac Metal spike.
- [ ] **Phase 15B Gate (Deterministic Four-Layer Biome Scattering):** Pure-C++ `AethervaleCore::BiomeScatter` (seed determinism, Poisson spacing, slope `<= 32°`, waterline, affinity, clearing masks), Zone 1 + Zone 2 four-layer ISM spawning with `<= 1 cm` grounding and `>= 2.8 m` canopy clearance, and headless C++ + UE automation tests green (5/5 CI).
- [ ] **Phase 15C Gate (Volumetric Clouds, Canopy Lighting & Atmospheric Polish):** Live Central Time `UVolumetricCloudComponent`, directional light shafts, volumetric height fog, distance-clamped wind sway, readable woodland ACES grading/HUD, headless cloud-curve automation tests green (5/5 CI), and `>= 60 FPS` on M-series macOS across midday, golden hour, and night.
- [ ] **Final Milestone 15 Sign-Off:** All 9 acceptance criteria checked off, `Aethervale.log` VSM audit clean, `< 50 MB` binary budget verified, and Brent's live Mac playtest confirmed green.
