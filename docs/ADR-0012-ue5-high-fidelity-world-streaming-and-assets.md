# ADR-0012: Unreal Engine 5.9 High-Fidelity World, Streaming & External Asset-Pack Pipeline

- **Status:** Accepted (Milestone 11)
- **Date:** 2026-12-21
- **Owner:** Aethervale Architect
- **Builds on:** [ADR-0004](ADR-0004-shared-terrain-height.md), [ADR-0007](ADR-0007-terrain3d-and-realistic-world-pipeline.md), [ADR-0009](ADR-0009-unreal-engine-5-9-client-migration.md), [ADR-0010](ADR-0010-ue5-realistic-world-and-character-pipeline.md)

## Context

Milestone 9 gave Zone 1 an atmospheric UE 5.9 presentation (multi-layer PBR terrain colors, an
animated pond water surface, deterministic trees/boulders/camp dressing in
`AAethervaleZonePropsActor`, twilight Lumen lighting), and Milestone 10 completed the starter-zone
gameplay loop with quests, friendly NPCs (Captain Aldric, Merchant Mara), vendors, and the gold
economy (`protocol_version = 6`, SQLite `v4`, `main` @ `91b8997`).

However, the world is still built almost entirely from procedural C++ geometry and runtime
vertex-color shading:

- `AAethervaleTerrainActor` generates its `256 × 256` `UProceduralMeshComponent` from
  `protocol/terrain/zone_1_heightmap.r16` and blends the four surface layers (shoreline/pond bed,
  dirt paths, valley meadow, highland cliff rock) into **per-vertex colors**. When no authored
  `/Game/Materials/M_Zone1_Terrain.M_Zone1_Terrain` exists, it builds a transient lit vertex-color
  material in the Editor, falling back to `/Engine/BasicShapes/BasicShapeMaterial`. There are no
  image-based Albedo/Normal/Roughness textures, so the ground reads as smooth colored gradients
  rather than real grass, soil, sand, or rock.
- `AAethervaleWaterActor` renders a `17 × 17` vertex animated water grid with a constant-color
  translucent material (or authored `/Game/Materials/M_Zone1_Water.M_Zone1_Water` if present), with
  no normal-mapped ripples and no depth-based shoreline foam or absorption.
- `AAethervaleZonePropsActor` already has soft-asset override slots
  (`/Game/Props/SM_TreeTrunk`, `SM_PineCanopy`, `SM_FoliageCluster`, `SM_Boulder`, `SM_WoodCrate`)
  resolved through the null-safe `LoadOptionalMeshOrFallback(...)` helper, but **none of those
  meshes exist yet**, so every tree, boulder, crate, tent, and signpost is still an
  `/Engine/BasicShapes/{Cylinder,Cone,Sphere,Cube}` primitive.
- Zone 1 is a single `256 × 256` tile covering `128 m × 128 m` (`origin (-128, -128)`,
  `vertex_spacing = 1.0 m`). There is no chunked terrain format, no streaming, and no defined way to
  grow the world without loading everything at once.
- ADR-0010 set a `< 50 MB` committed-asset budget. Real 2K PBR texture sets and 3D meshes with LODs
  would blow past that budget if committed directly to git.

Milestone 11 pushes UE 5.9 world fidelity substantially further while keeping the wire protocol
(`protocol_version = 6`), Rust server (`/server`), and SQLite schema (`v4`) **completely
unchanged**, and keeping headless Linux UE 5.9 CI fast and deterministic.

## Decision

### 1. Real CC0 PBR Terrain & Water Pipeline (Phase 11A)

**1.1 CC0 PBR texture sets.** Use 2K CC0 PBR texture sets (Albedo, OpenGL Normal, ORM packed
Occlusion/Roughness/Metallic — or separate Roughness) sourced from **Poly Haven** and/or
**ambientCG**. Four canonical surface layers map 1:1 to the existing layer weights in
`AAethervaleTerrainActor`:

| Layer | Surface | Source preference | Texture set prefix |
| --- | --- | --- | --- |
| L0 | Valley meadow grass | Poly Haven / ambientCG grass | `T_Terrain_Grass_*` |
| L1 | Worn dirt paths (4 polylines in `zone_1_heightmap.json`) | Poly Haven / ambientCG dirt/soil | `T_Terrain_Dirt_*` |
| L2 | Wet shoreline sand & pond bed (`< water_level + 0.4 m`) | ambientCG sand | `T_Terrain_Sand_*` |
| L3 | Highland cliff rock (steep slopes, rim peaks) | Poly Haven / ambientCG rock | `T_Terrain_Rock_*` |

Each set is delivered as `_BC` (sRGB Base Color), `_N` (Normal, BC5), and `_ORM` (linear packed
Occlusion/Roughness/Metallic) textures under `/Game/Environment/Terrain/Textures/`.

**1.2 Multi-layer terrain material `M_Zone1_Terrain`.** Author
`/Game/Materials/M_Zone1_Terrain` (already the first choice in
`AAethervaleTerrainActor::ResolveTerrainMaterial()`), so the existing C++ override slot picks it up
automatically:

- **Layer weights from vertex colors:** The mesh's existing per-vertex layer blending continues to
  drive material blending, so the gameplay-relevant placement of paths, shoreline, and cliffs stays
  exactly as Milestone 9 computed it.
- **World-aligned UVs:** Each layer is sampled in world space (e.g. `2–4 m` per texture repeat)
  rather than mesh UVs, so texture scale stays consistent across slopes.
- **Macro noise breakup (anti-tiling):** Blend each layer's sample with a low-frequency world-space
  macro noise, and optionally a second sample at a non-integer UV scale (e.g. `× 0.37`, rotated),
  to hide visible repetition across the `128 m` tile.
- **Triplanar cliff rock:** On steep slopes (`Normal.Z < 0.78` — the same threshold Milestone 9 uses
  for the highland cliff rock layer), project the rock set triplanar (blend weights from
  `abs(Normal)^Sharpness`, default sharpness `4–8`) so cliffs do not show vertical texture
  stretching.
- **Roughness from ORM:** Use the ORM Roughness channel per layer, modulated by the existing
  per-vertex roughness stored in `VertexColor.A` (wet shoreline stays glossier; grass/dirt/rock stay
  matte).

**1.3 Upgraded pond water `M_Zone1_Water`.** Author `/Game/Materials/M_Zone1_Water` (already the
first choice in `AAethervaleWaterActor::ResolveWaterMaterial()`):

- **Dual scrolling normal-mapped ripples:** Two CC0 water normal samples scrolling in different
  directions at different speeds and scales, blended, with the existing CPU vertex-wave animation
  retained for large-scale motion.
- **Depth-based absorption:** Use `SceneDepth` minus pixel depth to lerp from shallow,
  see-through shoreline water to deeper, darker blue-green water (Beer–Lambert style extinction).
- **Shoreline foam:** A soft foam band where the water-to-geometry depth difference is small
  (e.g. `< 0.25–0.4 m`), optionally broken up with a scrolling noise texture.
- Remains at `water_level = -0.35 m` (`Z = -35.0 cm`) over the western pond basin `(-22, 8)`.

**1.4 Height parity unchanged.** Neither the terrain mesh topology nor height sampling changes:
`AAethervaleTerrainActor` still builds from `protocol/terrain/zone_1_heightmap.r16` via
`aethervale::FHeightmapSampler` and `FAethervaleCoords::WireToUnrealPos`, preserving exact
`<= 0.002 m` elevation parity with the authoritative Rust server. Materials only change shading.

### 2. Real 3D Foliage, Rocks, Camp Props, LODs & Volumetric Atmosphere (Phase 11B)

**2.1 Open-license 3D meshes.** Replace the `/Engine/BasicShapes/*` HISM primitives in
`AAethervaleZonePropsActor` with open-license (**CC0 / MIT / CC-BY 4.0**) 3D meshes delivered
through the existing override slots (extended as needed):

| Category | Override mesh slot | Replaces | Notes |
| --- | --- | --- | --- |
| Conifers (pines) | `/Game/Props/SM_TreeTrunk` + `SM_PineCanopy`, or single `SM_PineTree` | Cylinder + Cone | Pines across mid-slopes and valley rim |
| Broadleaf trees (oaks) | `/Game/Props/SM_TreeTrunk` + `SM_FoliageCluster`, or single `SM_OakTree` | Cylinder + Sphere | Valley glades |
| Grass clumps / cards | `/Game/Props/SM_GrassClump` (new) | — (new dressing) | Dense near-field detail, short cull distance |
| Mossy boulders | `/Game/Props/SM_Boulder` | Sphere | Slopes, shoreline banks, rim outcrops |
| Camp tent | `/Game/Props/SM_Tent` (new) | Cube/plane canvas | Starter camp near `(0, 0)` |
| Wooden crates | `/Game/Props/SM_WoodCrate` | Cube | Stacked camp crates |
| Signpost | `/Game/Props/SM_Signpost` (new) | Cylinder + boards | Starter camp |
| Campfire | `/Game/Props/SM_Campfire` + `SM_CampfireLogs` (new) | Cone flame + cylinders | Keeps warm point light |

Candidate sources: **Kenney** (CC0), **Quaternius** (CC0), **Poly Haven** models (CC0). All
placements stay driven by the existing seeded, deterministic scatter, keep the 4 dirt paths and
the `(0, 0)` spawn clearing unobstructed, sample ground height from `FHeightmapSampler`, and keep
boulders slightly embedded so **zero props float or sink**.

**2.2 LODs & cull distances.** Every replacement mesh ships explicit **LOD0–LOD3** (authored in the
source asset or generated at import) with monotonically decreasing triangle counts, plus
per-category `UHierarchicalInstancedStaticMeshComponent` cull distances
(`SetCullDistances(Start, End)`):

| Category | LOD0 target | LOD3 target | Cull end (approx.) |
| --- | --- | --- | --- |
| Trees (conifer/broadleaf) | `<= 6,000` tris | `<= 300` tris (billboard/impostor OK) | `180 m` |
| Boulders | `<= 2,000` tris | `<= 150` tris | `150 m` |
| Camp props | `<= 3,000` tris | `<= 250` tris | `120 m` |
| Grass clumps / cards | `<= 400` tris | `<= 40` tris | `35–50 m` |

**2.3 Nanite evaluation (optional).** Evaluate Nanite for static rocks and camp props on M-series
Metal (UE 5 supports Nanite on Apple Silicon via Metal). Nanite is **opt-in**: if it regresses
frame time, shows artifacts, or is unavailable, the project falls back cleanly to the non-Nanite
LOD0–LOD3 meshes above. Foliage cards with masked materials are expected to stay non-Nanite unless
measurement shows a clear win.

**2.4 Volumetric atmosphere.** Add **Volumetric Clouds** (`AVolumetricCloud`), **Exponential Height
Fog** with volumetric fog enabled, and tuned **Lumen** lighting for the twilight look, with
parameters structured so a future day/night cycle can drive sun angle, fog density, and cloud
coverage from a single time-of-day value. Atmosphere actors are spawned null-safely and never block
headless automation.

**2.5 Strict null-safe fallback.** All new mesh/material/texture references load softly
(`TSoftObjectPtr` / `LoadObject` through `LoadOptionalMeshOrFallback(OptionalPath, FallbackPath)`),
falling back to the current Milestone 9 procedural primitives, vertex-color terrain material, and
constant-color water material when an asset is missing. Headless Linux UE 5.9 CI must compile and
pass **with or without** the external asset packs fetched.

### 3. Chunked World Streaming / World Partition & External Asset-Pack / CDN Architecture (Phase 11C)

**3.1 Canonical chunked heightmap grid.** Extend `/protocol/terrain/` with a chunked tile layout so
terrain can scale beyond the single `256 × 256` (`128 m × 128 m`) Zone 1 tile:

```text
protocol/terrain/
  zone_1_heightmap.r16            # existing Zone 1 tile (kept as-is for compatibility)
  zone_1_heightmap.json
  zone_<id>_tiles.json            # tile manifest (new)
  zone_<id>_tile_<cx>_<cz>.r16    # one tile per chunk (new)
```

- **Tile size:** Each tile is `256 × 256` samples at `vertex_spacing = 1.0 m`, `u16_le`, with the
  same `min_height` / `height_scale` encoding as `zone_1_heightmap.r16`. Adjacent tiles **share
  their boundary row/column of vertices** (255 unique cells per tile edge), so tile `(cx, cz)`
  starts where tile `(cx - 1, cz)` ends.
- **Seam parity:** Shared boundary vertices must contain byte-identical `u16` heights in both
  neighboring tiles. Generators write them once and copy; validation fails on any mismatch.
- **Tile manifest (`zone_<id>_tiles.json`):**

```json
{
  "schema_version": 1,
  "zone_id": 1,
  "tile_samples": 256,
  "vertex_spacing": 1.0,
  "format": "u16_le",
  "min_height": -10.0,
  "height_scale": 0.001,
  "water_level": -0.35,
  "origin_x": -128.0,
  "origin_z": -128.0,
  "tiles": [
    { "cx": 0, "cz": 0, "file": "zone_1_tile_0_0.r16", "sha256": "<hex>" }
  ]
}
```

- **Consumers:** The authoritative Rust server loads the manifest + tiles into one logical
  heightfield (bilinear sampling across seams uses the shared boundary vertices). The UE 5.9
  `AAethervaleTerrainActor` builds one `UProceduralMeshComponent` section per tile from the **same**
  files, keeping `<= 0.002 m` server-client elevation parity everywhere, including across chunk
  seams.
- **Backward compatibility:** For Milestone 11, Zone 1 remains the existing single tile. The
  chunked format is introduced as a foundation, with `zone_1_heightmap.r16` treated as the
  equivalent of tile `(0, 0)` (copied or referenced) so existing parity tests keep passing.
- **World Partition mapping:** Each terrain tile maps to one World Partition streaming cell
  (`255 m × 255 m`), with foliage/props instanced per cell. Distance-based **HLOD** proxies
  (merged/simplified terrain + impostor foliage) are generated per cell for far views. Streaming
  is a **client-side visual** concern only; the Rust server's authoritative zone state and interest
  management are unchanged.

**3.2 External Asset-Pack / CDN pipeline.** Keep git lightweight (target `< 50 MB` total committed
binary assets; **zero multi-GB packs in git**) by publishing large art as external packs:

- **Pack format:** Versioned, content-addressed archives (`.tar.zst` preferred, `.zip` accepted)
  containing only **CC0 / MIT / CC-BY 4.0** assets, published as **GitHub Release** assets (the
  initial CDN) under tags like `assets-m11-v1`. Each pack records a SHA-256 checksum and byte size.
- **Manifest:** `client-ue/Content/asset_manifest.json` declares every pack:

```json
{
  "schema_version": 1,
  "packs": [
    {
      "id": "zone1-terrain-pbr-2k",
      "version": "1.0.0",
      "url": "https://github.com/bbengt1/aethervale/releases/download/assets-m11-v1/zone1-terrain-pbr-2k-1.0.0.tar.zst",
      "sha256": "<hex>",
      "bytes": 0,
      "extract_to": "client-ue/Content/Environment/Terrain",
      "license": "CC0-1.0"
    }
  ]
}
```

- **Fetcher:** `scripts/fetch_assets.py` (Python 3 standard library only, cross-platform macOS /
  Linux / Windows):
  - Default: download missing/outdated packs, verify SHA-256 **before** extraction, extract to the
    declared `extract_to`, and skip packs already present and verified.
  - `--verify`: verify installed packs against the manifest without downloading; exit non-zero on
    missing or mismatched files.
  - `--ci-skip`: exit `0` immediately without network access, so CI never depends on external
    downloads.
  - Rejects archive entries with absolute paths or `..` traversal, and never writes outside
    `client-ue/Content/`.
- **Licensing:** Every asset delivered by a pack (and any committed asset) gets an entry in
  `client-ue/Content/THIRD_PARTY_LICENSES.md` with path, description, author/source URL, license,
  and the pack `id`/version it came from.
- **Repo hygiene:** Fetched packs and extracted third-party binaries are added to `.gitignore`
  (unless a small subset is intentionally committed under the `< 50 MB` budget); `.uasset` files
  derived from fetched sources follow the same rule.

### 4. Protocol, Server & CI Impact

- **Wire protocol:** Zero change. `protocol_version = 6` stays as-is; no new messages.
- **Server / persistence:** SQLite `v4` unchanged. The Rust server only gains the ability to read
  the chunked tile manifest (Phase 11C); with a single Zone 1 tile its behavior is identical.
- **CI:** The existing 5 checks (Rust server, Rust QA harness, End-to-end server + QA suite, UE Core
  C++ & Python, UE 5.9 Compile & Automation Tests) remain the merge gate. CI runs with asset packs
  **not** fetched (`--ci-skip` / fallbacks), so it must stay green in fallback mode. New headless
  UE 5.9 Automation Tests cover fallback behavior, LOD/HISM setup, and (when assets are present)
  asset resolution.

**Performance budget targets (M-series macOS, Metal):**

| Metric | 1080p | 1440p |
| --- | --- | --- |
| Frame rate | `>= 60 FPS` | `>= 60 FPS` |
| Draw calls (Zone 1 view) | `<= 1,500` | `<= 1,500` |
| Visible triangles | `<= 6 M` | `<= 8 M` |
| GPU memory (textures + meshes) | `<= 2.0 GB` | `<= 2.5 GB` |
| Game-thread frame time | `<= 8 ms` | `<= 8 ms` |

## Consequences

- **Positive:** Zone 1 moves from procedurally shaded primitives to real image-based PBR ground
  and water, real 3D trees/rocks/camp props with LODs, and volumetric atmosphere, while the
  chunked terrain format and asset-pack pipeline give the project a path to a larger open world
  without bloating the public git repository.
- **Trade-offs:** Adds an optional asset-fetch step for developers who want full visuals (the game
  still runs on fallbacks), requires license tracking per pack, and adds streaming/HLOD complexity
  that must be validated visually on M-series macOS.
- **Risks & mitigations:** Asset downloads must not become a CI dependency (mitigated by
  `--ci-skip` and null-safe fallbacks); downloaded archives are verified by SHA-256 and extracted
  safely; Nanite on Metal is evaluated, not assumed.
- **Unchanged:** `/server` gameplay, `/protocol` (`protocol_version = 6`), SQLite `v4`, and all
  existing Rust QA E2E scenarios.
