# Milestone 11: High-Fidelity UE 5.9 World, Real 3D Assets, Streaming & Asset-Pack Pipeline

- **Status:** In Progress (Kicked off 2026-12-21)
- **Prerequisite:** Milestone 10 complete (`main` @ `91b8997`)
- **Architecture:** [ADR-0012](ADR-0012-ue5-high-fidelity-world-streaming-and-assets.md)
- **Protocol / Server:** Unchanged (`protocol_version = 6`, SQLite `v4`)

## Goal

Push the Unreal Engine 5.9 client (`/client-ue`) from Milestone 9's procedural vertex-color terrain,
constant-color pond water, and `/Engine/BasicShapes/*` primitive trees/rocks/camp props to a
high-fidelity world: real CC0 PBR terrain and water textures, real open-license 3D foliage, rocks,
and camp props with LODs, volumetric atmosphere, and a foundation for chunked world streaming plus
an external asset-pack / CDN pipeline that keeps the public git repository lean.

## Phased Delivery Plan

### Phase 11A — CC0 PBR Terrain & Water
- Source 2K CC0 PBR texture sets (Albedo, Normal, ORM/Roughness) from Poly Haven / ambientCG for
  grass, dirt paths, wet shoreline sand, and cliff rock.
- Author `/Game/Materials/M_Zone1_Terrain` as a multi-layer material driven by the existing
  per-vertex layer weights in `AAethervaleTerrainActor`, with world-aligned UVs, world-space macro
  noise breakup (anti-tiling), triplanar cliff rock on steep slopes (`Normal.Z < 0.78`), and
  per-layer roughness modulated by `VertexColor.A`.
- Author `/Game/Materials/M_Zone1_Water` for `AAethervaleWaterActor` with dual scrolling
  normal-mapped ripples, depth-based shoreline absorption, and shoreline foam, keeping the existing
  vertex-wave animation and `water_level = -0.35 m`.
- Keep the terrain mesh built from `protocol/terrain/zone_1_heightmap.r16` unchanged so
  `<= 0.002 m` server-client elevation parity holds.
- Keep the existing fallback chain (authored material → transient vertex-color material →
  `BasicShapeMaterial`) so missing textures never break headless CI.

### Phase 11B — Real 3D Foliage, Props, LODs & Volumetric Atmosphere
- Replace `/Engine/BasicShapes/*` HISM primitives in `AAethervaleZonePropsActor` with open-license
  (CC0/MIT/CC-BY 4.0) meshes: conifers, broadleaf trees, grass clumps/cards, mossy boulders, and
  camp tent/crates/signpost/campfire, via the existing `/Game/Props/SM_*` override slots plus new
  slots (`SM_GrassClump`, `SM_Tent`, `SM_Signpost`, `SM_Campfire`, `SM_CampfireLogs`).
- Provide explicit LOD0–LOD3 per mesh and per-category HISM cull distances (trees `~180 m`,
  boulders `~150 m`, camp props `~120 m`, grass `35–50 m`).
- Evaluate Nanite for static rocks/props on M-series Metal; keep a clean non-Nanite LOD fallback.
- Add Volumetric Clouds, Exponential Height Fog with volumetric fog, and tuned twilight Lumen
  lighting, parameterized for a future day/night cycle.
- Preserve seeded deterministic placement, clear dirt paths and the `(0, 0)` spawn clearing, and
  ground sampling from `FHeightmapSampler` (zero floating or sunken props).
- Every new reference loads through `TSoftObjectPtr` / `LoadOptionalMeshOrFallback` with null-safe
  fallback to the Milestone 9 primitives.

### Phase 11C — External Asset-Pack/CDN Pipeline & Chunked World Streaming Foundation
- Add `client-ue/Content/asset_manifest.json` declaring versioned, content-addressed CC0/MIT/CC-BY
  4.0 asset packs (`.tar.zst` or `.zip`, SHA-256, byte size, `extract_to`, license) hosted as GitHub
  Release assets.
- Add cross-platform `scripts/fetch_assets.py` (stdlib only) with default fetch+verify+extract,
  `--verify`, and `--ci-skip` modes, SHA-256 verification before extraction, and rejection of
  absolute/`..` archive paths.
- Extend `client-ue/Content/THIRD_PARTY_LICENSES.md` with an entry for every packed or committed
  asset; add fetched packs/binaries to `.gitignore`; keep committed binaries `< 50 MB`.
- Define the canonical chunked heightmap grid in `/protocol/terrain/`
  (`zone_<id>_tile_<cx>_<cz>.r16` + `zone_<id>_tiles.json` manifest) with shared boundary vertices
  across seams; document it and add validation that neighboring tiles' shared edges are identical.
- Teach `AAethervaleTerrainActor` (and, as needed, the Rust server's heightmap loader) to read the
  tile manifest, treating Zone 1's existing `zone_1_heightmap.r16` as tile `(0, 0)` so behavior is
  unchanged; map tiles to World Partition streaming cells with HLOD proxies for far views.

## Acceptance Criteria

Milestone 11 is done when all of the following are true:

1. **PBR terrain:** With asset packs fetched, Zone 1 terrain renders image-based CC0 PBR
   grass, dirt, sand, and rock through `M_Zone1_Terrain`, with no obvious tiling at normal camera
   distance and no stretched rock textures on steep slopes (`Normal.Z < 0.78`).
2. **PBR water:** The pond renders `M_Zone1_Water` with animated dual-normal ripples and visible
   depth-based shoreline absorption/foam at `water_level = -0.35 m`.
3. **Real 3D props:** Trees, grass, boulders, and camp props render as real open-license 3D meshes
   (no `/Engine/BasicShapes/*` primitives visible when packs are fetched), each with LOD0–LOD3 and
   configured cull distances.
4. **Atmosphere:** Volumetric clouds, exponential height fog, and tuned Lumen lighting are active
   in the Zone 1 level.
5. **Terrain parity:** Existing heightmap parity checks still pass; client terrain elevation matches
   `protocol/terrain/zone_1_heightmap.r16` (and chunked tiles, where used) within `<= 0.002 m`,
   including across chunk seams (shared boundary vertices byte-identical).
6. **Zero floating props:** Automated and visual checks confirm no tree, boulder, grass clump, or
   camp prop floats above or sinks below the terrain beyond its intended embed tolerance.
7. **Headless UE 5.9 Automation Tests:** New tests pass on the self-hosted Linux UE 5.9 runner both
   **without** asset packs (fallback path: primitives + vertex-color/constant materials) and, where
   runnable, **with** packs fetched; no null dereferences or missing-asset errors in logs.
8. **SHA-256 manifest verification:** `scripts/fetch_assets.py --verify` passes for correctly
   installed packs, fails non-zero on a missing or tampered pack, and `--ci-skip` exits `0` with no
   network access; traversal/absolute archive entries are rejected (covered by unit tests).
9. **Repo size:** Total committed binary assets remain `< 50 MB`; no multi-GB asset packs are
   committed to git.
10. **License audit:** Every asset in packs or committed to `client-ue/Content/` is CC0, MIT, or
    CC-BY 4.0 and listed in `client-ue/Content/THIRD_PARTY_LICENSES.md` with author/source and
    license; no Fab/Marketplace EULA-restricted assets.
11. **Protocol/server unchanged:** `protocol_version = 6` and SQLite `v4` unchanged; all Rust server,
    QA harness, and E2E scenarios remain green.
12. **CI:** All 5 CI checks green on every Milestone 11 PR before merge.
13. **Performance:** On M-series macOS (Metal), Zone 1 sustains `>= 60 FPS` at 1080p and 1440p within
    the ADR-0012 draw-call, triangle, and GPU-memory budgets.
14. **Live playtest:** Brent verifies the high-fidelity Zone 1 live on M-series macOS against the
    live Rust server, including quests, vendors, and combat from Milestone 10.
15. **No private data:** No private IPs, hostnames, SSH keys, or secrets appear in committed files
    or PR descriptions.

## Work Breakdown by Role

### Architect
- Author `docs/ADR-0012-ue5-high-fidelity-world-streaming-and-assets.md` and
  `docs/MILESTONE-11.md`.
- Review Server, Client, and QA PRs for ADR-0012 compliance (fallbacks, licensing, repo size,
  parity) and merge only once every CI check is green and QA has signed off.

### Client Dev
- Phase 11A: `M_Zone1_Terrain` and `M_Zone1_Water` materials and texture import settings.
- Phase 11B: real 3D meshes in `AAethervaleZonePropsActor`, LODs, cull distances, Nanite
  evaluation, volumetric clouds/fog, Lumen tuning, and fallback handling.
- Phase 11C: `asset_manifest.json`, `scripts/fetch_assets.py`, `.gitignore` updates,
  `THIRD_PARTY_LICENSES.md` entries, tile-manifest loading in `AAethervaleTerrainActor`, and World
  Partition / HLOD setup.
- Add UE 5.9 Automation Tests for fallback and asset-present behavior.

### Server Dev
- Phase 11C: support loading the chunked tile manifest (`zone_<id>_tiles.json` +
  `zone_<id>_tile_<cx>_<cz>.r16`) in the Rust heightmap loader with shared-boundary-vertex
  validation, keeping single-tile Zone 1 behavior and `protocol_version = 6` / SQLite `v4`
  unchanged; add unit tests.

### QA
- Author `docs/QA-MILESTONE-11-CHECKLIST.md`.
- Verify fallback-mode headless CI, asset-present runs, `fetch_assets.py` verification and safety,
  terrain parity and seam checks, zero floating props, license audit, repo-size budget, and
  performance on M-series macOS.
