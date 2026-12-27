# ADR-0016: Forest Visuals, Nanite Foliage & Atmospheric Canopy Lighting

- **Status:** Proposed (Milestone 15 — drafted 2026-12-27 for Brent's sign-off)
- **Date:** 2026-12-27
- **Supersedes / Extends:** Extends [ADR-0010](ADR-0010-ue5-realistic-world-and-character-pipeline.md) (UE 5.9 world pipeline), [ADR-0012](ADR-0012-ue5-high-fidelity-world-streaming-and-assets.md) (`AAethervaleAtmosphereActor`, external asset packs), and [ADR-0015](ADR-0015-world-expansion-and-atmosphere.md) (Zone 2 *Ashenwood Hollow* & live Central Time day/night cycle).
- **Protocol / Server Impact:** **None.** `protocol_version = 7` and SQLite `user_version = 4` remain **unchanged**. Authoritative terrain heightmaps (`protocol/terrain/zone_1.*`, `zone_2.*`) remain the single source of truth for movement, collision, and prop grounding.

## 1. Context

With Milestone 14 complete on `main` (`f02e266`), Aethervale has two playable zones (*Aethervale Starter Valley* and *Ashenwood Hollow*), bidirectional Runestone Portals, a live Central Time 24-hour day/night cycle, and continuous zone/time-aware audio.

However, the forest presentation still reads as sparse, hand-placed prototype props, and the non-Nanite foliage/prop meshes trigger Unreal Engine's **Virtual Shadow Map (VSM) non-Nanite queue overflow warning** at runtime. Brent selected the **Chlorophyll Engine forest demo** (`https://www.youtube.com/watch?v=VC_NUxbeA0E`) as Aethervale's visual north star: dense, multi-layered fantasy woodland with towering canopy trees, rich understory ferns/moss/rocks, volumetric clouds, dappled sunlight through the canopy, and smooth 60+ FPS performance on Apple Silicon macOS (Metal).

Milestone 15 delivers this visual leap purely on the UE 5.9 client without touching the Rust server protocol or breaking headless Linux CI.

## 2. Architectural Decisions

### 2.1 UE 5.9 Nanite Foliage Pipeline & Apple Silicon Metal Verification
- **Nanite for All Static Forest Geometry:** Enable Nanite (`NaniteSettings.bEnabled = true`) on all Zone 1 and Zone 2 trees, rocks, logs, and understory static meshes imported via our Python build scripts (`build_zone1_props_and_lods.py`, `build_zone2_foliage_and_lods.py`, and the new forest pack importer).
- **ISM over HISM for Nanite Meshes:** Place scattered Nanite forest instances via `UInstancedStaticMeshComponent` (ISM) rather than `UHierarchicalInstancedStaticMeshComponent` (HISM). In UE 5.9, Nanite performs GPU cluster LOD and culling natively, so ISM avoids unnecessary CPU HISM LOD-tree overhead.
- **Nanite Voxels / PVE Metal Gate (Phase 15A Spike):** UE 5.9 introduces experimental Nanite Foliage Voxels and Procedural Vegetation Editor (PVE) workflows. Because our primary playtest target is **M-series macOS (Metal SM6)**, Phase 15A begins with a short, explicit verification spike on Brent's Mac:
  - If UE 5.9 Nanite Foliage Voxels (`r.Nanite.Foliage` / assembly voxelization) compile and sustain `>= 60 FPS` cleanly on Metal without visual artifacts, we adopt them for canopy needles/leaves.
  - If any experimental voxel CVar is unsupported or regresses Metal frame time, we use **standard Nanite geometry-modeled foliage** (low-overdraw opaque/two-sided clusters without heavy alpha-masked cards) as our locked baseline—delivering the same dense forest look and eliminating VSM overflow with zero Metal instability.
- **Eliminate VSM Non-Nanite Queue Overflow:** Converting forest trees, rocks, and props to Nanite removes them from the non-Nanite VSM page draw queue. For any foliage material with wind World Position Offset (WPO), set `WorldPositionOffsetDisableDistance` (default `3500–5000 cm`) on the ISM component so distant trees stop invalidating VSM shadow pages every frame.
- **Scale Normalization Audit:** Fix known source-mesh scale outliers during import (e.g. `SM_Z2_Basalt_River.fbx`, whose raw bounds are ~`6.6 × 5.4 × 3.5 cm`) so every forest mesh has realistic metric bounds before scatter placement.

### 2.2 Deterministic Layered Forest Biome Scattering (`AethervaleCore::BiomeScatter` + UE 5.9 PCG)
To achieve Chlorophyll-level woodland density while preserving gameplay readability and deterministic headless CI testing:

- **Pure-C++ Core Scatter Engine (`AethervaleCore::BiomeScatter`):** Implement the deterministic placement rules, spatial hashing / minimum-spacing checks, slope/elevation/waterline filters, clearing exclusion masks, and ecological affinity rules in `AethervaleCore` (zero Unreal/GPU dependency). This guarantees:
  1. Byte-for-byte identical forest layouts across runs and machines (seeded per `zone_id`).
  2. Fast, headless unit testing on Linux CI (`UE Core C++ & Python`) and UE automation tests without needing a GPU.
- **UE 5.9 PCG Integration (Optional Editor Authoring / Runtime Bridge):** Enable the built-in `PCG` plugin in `client-ue/Aethervale.uproject` only if needed for editor-side biome graph iteration; runtime spawning in `AAethervaleZonePropsActor` consumes deterministic scatter transforms directly into batched Nanite ISMs so both `-game` standalone launches and headless CI tests stay fast and self-contained.
- **Four Ecological Layers (Grounded to ADR-0004 Heightmaps):**
  1. **Canopy Layer:** Tall conifers (Zone 2 *Ashenwood Hollow* Scots & Subalpine pines) and ancient valley oaks/pines (Zone 1 *Aethervale Starter Valley*) with Poisson-disk minimum spacing (`6–10 m`), max slope filtering (`<= 32°`), and natural scale/yaw variance.
  2. **Understory Layer:** Saplings, woodland shrubs, and sword ferns (`SM_Z2_Fern_Sword`) placed with ecological affinity around canopy trunks and rocky outcrops (`1.5–4.5 m` ring) plus shaded hollows.
  3. **Ground Cover & Micro-Detail:** Mossy boulders, columnar/river basalt outcrops, fallen logs, and dense ground fern/grass tufts clustered along terrain contours and stream banks.
  4. **Gameplay Clearing & Sightline Masks:** Mandatory deterministic exclusion radii around:
     - Sanctuary spawn pads (`>= 12 m` clear canopy, light edge framing)
     - Friendly NPCs & quest/vendor hubs (`>= 8 m`)
     - Runestone Portals (`>= 9 m`)
     - Main travel trails/roads (`>= 5 m` corridor)
     - Water surface / below waterline (`z <= water_level + margin`)
     Every scattered instance uses bounds-based grounding (`ComputeGroundedZOffset` + slope embed margin from PR #106) so zero trees, rocks, or ferns ever float.

### 2.3 Volumetric Clouds, Canopy Lighting & Atmospheric Depth
Upgrade `AAethervaleAtmosphereActor` while keeping the live Central Time `WorldTimeSync` clock (PR #107) as the single driver:

- **Volumetric Clouds (`UVolumetricCloudComponent`):** Add a lightweight, Metal-tuned volumetric cloud layer with time-of-day cloud albedo, ambient scattering, and horizon tint synchronized to `EvaluateTimeOfDayPreset(world_time_hours)` (warm golden-hour sunrise/sunset, crisp midday cumulus, subtle moonlit night clouds).
- **Dappled Canopy Light & God-Rays:** Enable directional light shaft occlusion & bloom (`bEnableLightShaftOcclusion`, `bEnableLightShaftBloom`) paired with `UExponentialHeightFogComponent` volumetric fog scattering so morning and afternoon sunlight streams through tree canopies without washing out foreground readability.
- **Wind Sway with VSM Budget Control:** Subtle vertex-shader canopy/fern wind motion driven by world position + time, automatically clamped by `WorldPositionOffsetDisableDistance` so VSM page caches stay warm.
- **Woodland Post-Process & HUD Legibility:** Subtle ACES filmic grading and exposure clamp tuning so dense canopy shade feels rich and moody while player/NPC nameplates, target rings, and Slate HUD elements remain crisp at every hour of the 24-hour Central Time cycle.

### 2.4 Open-License Asset Packaging & Repository Budget
- Committed binaries under `client-ue/Content` remain strictly **`< 50 MB`** (currently `13.9 KB`).
- Any newly generated or curated open-license (**CC0 / MIT / CC-BY 4.0**) forest assets (expanded ProcThreeTree / TreeGen Studio species, mossy boulders, fallen logs, understory ferns/shrubs, seamless bark/moss/forest-floor PBR textures) are packaged into an external GitHub Release archive **`assets-forest-v1`**, declared in `client-ue/Content/asset_manifest.json` with SHA-256 verification via `scripts/fetch_assets.py`, and attributed in `client-ue/Content/THIRD_PARTY_LICENSES.md`.
- Headless Linux CI continues to compile and pass all 5 checks without downloading `assets-forest-v1` (graceful fallback when optional forest `.uasset` files are absent).

## 3. Consequences

### Positive
- Transforms Zone 1 and Zone 2 from prototype clearings into a dense, atmospheric fantasy forest aligned with the Chlorophyll Engine visual north star.
- Eliminates the runtime VSM non-Nanite queue overflow warning by moving forest geometry onto UE 5.9 Nanite ISMs with bounded WPO distance.
- Zero server/protocol/database risk (`protocol_version = 7`, SQLite `user_version = 4` untouched).
- Deterministic `AethervaleCore::BiomeScatter` keeps biome rules fast, repeatable, and 100% unit-testable on headless CI.

### Trade-offs & Risks
- **Apple Silicon Metal Shader / Nanite Voxel Edge Cases:** Experimental UE 5.9 Nanite Foliage Voxels may have Metal SM6 quirks; mitigated by the Phase 15A Metal verification spike and clean fallback to standard Nanite geometry-modeled foliage.
- **Frame-Rate Pressure from Volumetric Clouds + Dense Canopy:** High-density shadows and volumetric clouds can cost GPU milliseconds on M-series Macs; mitigated by explicit `>= 60 FPS` performance gates, tuned cloud raymarch step counts, `WorldPositionOffsetDisableDistance`, and TSR scaling budgets.
- **Camera Occlusion in Dense Woods:** Too many low-hanging branches near paths can block third-person camera sightlines; mitigated by explicit trail/hub clearing masks and canopy trunk clearance (`>= 2.8 m` before lowest branches).
