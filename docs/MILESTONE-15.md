# Milestone 15: Forest Visuals & Nanite Foliage

- **Status:** Complete (signed off by Brent on 2026-12-27 on `main` @ `9c82114` — PRs #110–#117)
- **Prerequisite:** Milestone 14 complete (`main` @ `f02e266`)
- **Architecture:** [ADR-0016](ADR-0016-forest-visuals-and-nanite-foliage.md)
- **Visual North Star:** Chlorophyll Engine forest demo (`https://www.youtube.com/watch?v=VC_NUxbeA0E`)
- **Protocol / Server:** **No changes** (`protocol_version = 7`, SQLite `user_version = 4` unchanged)

## Overview & Goals

Elevate Aethervale's Zone 1 (*Aethervale Starter Valley*) and Zone 2 (*Ashenwood Hollow*) into lush, high-density fantasy forests that look rich and atmospheric while running smoothly at `>= 60 FPS` on M-series macOS (Metal):

1. **UE 5.9 Nanite Foliage & Zero VSM Overflow** — migrate forest trees, rocks, logs, and understory meshes onto Nanite `UInstancedStaticMeshComponent`s (verifying UE 5.9 Nanite Foliage Voxels / PVE support on Apple Silicon Metal with clean Nanite geometry fallback), eliminating the non-Nanite VSM queue overflow warning.
2. **Deterministic Layered Forest Biomes** — populate both zones with four ecologically layered strata (canopy, understory, ground cover/micro-detail, and gameplay clearing masks) grounded strictly to ADR-0004 terrain heightmaps so nothing floats and trails/hubs stay readable.
3. **Volumetric Clouds & Canopy Lighting** — upgrade `AAethervaleAtmosphereActor` with live Central Time volumetric clouds, dappled sun-shafts / volumetric fog scattering, bounded wind sway, and balanced woodland tone mapping.

## Phased Delivery Plan

### Phase 15A — Nanite Foliage Pipeline, Metal Spike & VSM Cleanliness
- Run a focused UE 5.9 macOS Metal verification spike for Nanite Foliage Voxels / PVE vs standard Nanite geometry-modeled foliage and lock the winning Metal-clean configuration in `client-ue/Config/DefaultEngine.ini`.
- Update mesh import scripts (`build_zone1_props_and_lods.py`, `build_zone2_foliage_and_lods.py`) to enable Nanite on all forest static meshes, fix `SM_Z2_Basalt_River` scale normalization, and apply low-overdraw Nanite-friendly foliage/bark/moss materials.
- Switch scattered forest props in `AAethervaleZonePropsActor` to Nanite `UInstancedStaticMeshComponent`s with `WorldPositionOffsetDisableDistance` configured to prevent VSM page thrashing.
- Package any new open-license (**CC0 / MIT / CC-BY 4.0**) forest species, boulders, fallen logs, and PBR forest-floor/bark textures into `assets-forest-v1` (GitHub Release + `asset_manifest.json` + `THIRD_PARTY_LICENSES.md`), keeping committed `client-ue/Content` binaries `< 50 MB`.
- Verify zero non-Nanite VSM queue overflow warnings in UE 5.9 runtime logs.

### Phase 15B — Deterministic Layered Biome Scattering (`AethervaleCore::BiomeScatter`)
- Implement pure-C++ `AethervaleCore::BiomeScatter` (`BiomeScatter.h/.cpp`) with seeded per-zone generation, Poisson-disk minimum spacing, slope/elevation/waterline constraints, ecological understory affinity (ferns/shrubs/rocks clustering near trunks and outcrops), and explicit exclusion masks for sanctuaries, NPC hubs, portals, and travel trails.
- Wire `AAethervaleZonePropsActor` to spawn all four biome layers for both Zone 1 (temperate fantasy valley woodland) and Zone 2 (*Ashenwood Hollow* misty highland pine forest) using bounds-based grounding (`ComputeGroundedZOffset` + slope embed margin).
- Ensure canopy trunk clearance (`>= 2.8 m`) and trail/hub clearings preserve clean third-person camera sightlines.
- Add `AethervaleCore` C++ unit tests and UE 5.9 headless automation tests covering scatter determinism, clearing/trail exclusion guarantees, waterline & slope filtering, and zero floating props across both zones.

### Phase 15C — Volumetric Clouds, Canopy Lighting & Atmospheric Polish
- Add `UVolumetricCloudComponent` to `AAethervaleAtmosphereActor`, synchronized to the live Central Time `WorldTimeSync` 24-hour curve (`EvaluateTimeOfDayPreset`) with Metal-tuned raymarch budgets.
- Tune directional light shafts (`bEnableLightShaftOcclusion`, `bEnableLightShaftBloom`), volumetric height fog scattering, subtle distance-clamped foliage wind sway, and woodland ACES tone mapping while keeping nameplates, target rings, and HUD crisp at dawn, midday, dusk, and night.
- Add UE 5.9 headless automation tests verifying 24-hour volumetric cloud parameter continuity, WPO disable-distance enforcement, and null-safe headless execution.
- Verify `>= 60 FPS` on M-series macOS (Metal) across midday, golden hour, and night in both Zone 1 and Zone 2.

## Explicit Non-Goals / Out of Scope

- Protocol changes, Rust server gameplay changes, or SQLite schema migrations (`protocol_version = 7`, `user_version = 4` stay frozen).
- Dynamic rain/snow weather storms or Zone 3+ (can build on Milestone 15's volumetric cloud & biome hooks later).
- Interactive world props (`/sit` chairs, doors, harvest nodes), NPC patrols, or player parties (tracked as **Milestone 16 — Living World & Social** in `docs/ROADMAP.md`).
- Proprietary or paid marketplace assets (all assets remain CC0 / MIT / CC-BY 4.0 via external release archives).

## Acceptance Criteria

Milestone 15 is done when all of the following are true:

1. **Zero Protocol / Server Regression:** `protocol_version = 7` and SQLite `user_version = 4` are unchanged; all Rust server tests and the 22/22 E2E QA suite remain green.
2. **Nanite Foliage & Zero VSM Overflow:** All Zone 1 and Zone 2 forest meshes use Nanite `UInstancedStaticMeshComponent`s with bounded `WorldPositionOffsetDisableDistance`; runtime UE 5.9 logs show **zero** non-Nanite VSM queue overflow warnings.
3. **Normalized Asset Scales & Open Licenses:** `SM_Z2_Basalt_River` and all forest pack meshes have verified metric bounds; any new assets ship via `assets-forest-v1` (CC0 / MIT / CC-BY 4.0) in `asset_manifest.json` & `THIRD_PARTY_LICENSES.md`, with committed `client-ue/Content` binaries `< 50 MB`.
4. **Deterministic Four-Layer Biomes:** Zone 1 and Zone 2 both render distinct, dense four-layer forests (canopy, understory, ground cover/boulders/logs, and clean trails/hubs) driven by `AethervaleCore::BiomeScatter`.
5. **Zero Floating Props & Clean Sightlines:** Every scattered tree, fern, rock, and log is grounded to the ADR-0004 terrain heightmap with slope embed margin; sanctuary pads, NPCs, Runestone Portals, and main paths remain unobstructed for movement and third-person camera.
6. **Volumetric Clouds & Canopy Lighting:** `AAethervaleAtmosphereActor` renders live Central Time volumetric clouds, dappled sun-shafts, and volumetric fog across dawn, midday, dusk, and night without hurting nameplate or HUD readability.
7. **Headless CI & Automation Tests:** All 5/5 CI checks pass without GPU or external asset packs, including new `BiomeScatter` unit tests and UE 5.9 automation tests for scatter exclusions, grounding, WPO disable-distance, and 24-hour cloud curves.
8. **M-Series macOS Performance:** Both Zone 1 and Zone 2 sustain `>= 60 FPS` on M-series macOS (Metal) across midday, golden hour, and night.
9. **Live Playtest (Brent):** Brent verifies the upgraded Zone 1 & Zone 2 forest visuals, volumetric clouds, canopy lighting, camera sightlines, and frame rate live on M-series macOS.

## Work Breakdown by Role

### Architect
- Author `docs/ADR-0016-forest-visuals-and-nanite-foliage.md`, `docs/MILESTONE-15.md`, close out `docs/MILESTONE-14.md`, and update `docs/ROADMAP.md`.
- Review Phase 15A–15C PRs (including the Phase 15A Metal Nanite spike) and squash-merge only once all CI checks pass and QA signs off.

### Client Dev
- Implement Phases 15A, 15B, and 15C: Metal Nanite Foliage spike, Nanite ISM forest pipeline & `assets-forest-v1` packaging, `AethervaleCore::BiomeScatter` four-layer biome placement, `AAethervaleAtmosphereActor` volumetric clouds/canopy lighting/wind WPO clamping, and headless UE 5.9 automation tests.

### QA
- Author `docs/QA-MILESTONE-15-CHECKLIST.md`.
- Verify all 9 acceptance criteria across Phases 15A–15C: VSM log audit, binary budget & license audit, deterministic scatter & exclusion test coverage, and macOS live playtest verification notes.

### Server Dev
- Standby only (no server or protocol changes required for Milestone 15; keep live Central Time server healthy for Brent's playtests).
