# ADR-0007: Terrain3D v1.1.0 Heightmap Pipeline & Realistic/Heroic Character Direction

- **Status:** Accepted (Milestone 6)
- **Date:** 2026-12-19
- **Owner:** Aethervale Architect
- **Supersedes (for Zone 1 heightfield):** [ADR-0004](ADR-0004-shared-terrain-height.md) (`AnalyticalTerrain` remains supported behind `TerrainSampler` for tests/fallback)

## Context

Milestones 3–5 proved out our end-to-end authoritative 3D MMO loop using a procedural analytical
terrain mesh (`protocol/terrain/zone_1.json`) and chibi-proportioned KayKit/Quaternius low-poly
placeholder models (`knight.glb`, flat-shaded trees). While great for validating movement, accounts,
and class combat, the resulting world reads like a toy diorama rather than a grounded open-world
fantasy RPG.

In Milestone 6, Brent directed the team to move Aethervale onto:
1. **[Terrain3D (`v1.1.0-stable`)](https://github.com/TokisanGames/Terrain3D)** — an MIT-licensed
   C++ GDExtension terrain system for Godot 4.5–4.8+ (macOS, Linux, Windows) supporting clipmap LOD
   regions up to 65.5 × 65.5 km, 32 blended PBR materials (albedo/normal/roughness/AO/height),
   10-LOD foliage instancing, and an ocean/water mesh.
2. **Heroic/realistic-proportioned characters and PBR world assets** — replacing the chibi KayKit
   Knight with adult-proportioned fantasy humanoid rigs and cohesive CC0 PBR terrain/environment
   materials under Godot 4.8's Forward+ renderer.

We must adopt this visual and worldbuilding pipeline **without** breaking:
- **Authoritative server elevation:** The Rust server must sample the exact same ground height as
  Terrain3D on the client so players and NPCs never float or sink.
- **Zero wire-protocol break:** `protocol_version = 4` already transmits `{ x, y, z }` in `LoginOk`,
  `Spawn`, and `WorldSnapshot`, and existing SQLite characters (`PRAGMA user_version = 2`) recompute
  `pos_y` on load. No wire version bump or DB migration is required.
- **Zero heavy Rust dependencies & fast CI:** The Rust server and QA harness should remain lean
  (no image-decoding crates) and all 4 GitHub Actions CI jobs must continue passing headless on Linux.

## Decision

### 1. Shared Deterministic Heightmap Contract (`protocol/terrain/zone_1_heightmap.{r16,json}`)

Zone 1's authoritative heightfield is stored as two tiny files in `/protocol/terrain/`:

- **`protocol/terrain/zone_1_heightmap.r16`** (131,072 bytes = 128 KB):
  - Row-major (`z` outer, `x` inner) `256 × 256` grid of unsigned 16-bit little-endian integers
    (`u16_le`).
  - Matches a single native Terrain3D `256 × 256` region at `vertex_spacing = 1.0 m`, anchored at
    `origin_x = -128.0`, `origin_z = -128.0` (centering `(0, 0)` in the Starter Valley).
  - Height decoding: `y_meters = min_height + (u16_value * height_scale)`, with `min_height = -10.0`
    and `height_scale = 0.001` (exact **1 mm** vertical resolution across `[-10.0, 55.535] m`).
- **`protocol/terrain/zone_1_heightmap.json`** (`schema_version = 2`):
  - Metadata (`width`, `height`, `origin_x`, `origin_z`, `vertex_spacing`, `min_height`,
    `height_scale`, `bounds`, `water_level`, `paths`, `heightmap_sha256`) and **14 `golden_samples`**
    including sub-texel coordinates (`subtexel_mid`, `subtexel_pond_slope`).
- **Deterministic generator & Terrain3D export sync (`protocol/terrain/generate_zone_1_heightmap.py`):**
  - Stdlib-only Python tool that produces the initial sculpted alpine valley heightmap (preserving
    the flat camp clearing at `y = 0.0` around `(0, 0)` and `(8, -8)`, the sunken pond basin at
    `(-22, 8)` below `water_level = -0.35 m`, and natural mountain ridges framing `[-100, 100]`).
  - Running `--refresh-golden` after sculpting in Terrain3D and exporting an updated `.r16`
    recomputes `golden_samples` and `heightmap_sha256` automatically so server, client, and QA stay
    in 100% lockstep.

### 2. Exact Shared Bilinear Sampling Formula

Rust (`server/src/terrain/mod.rs` and `qa/src/terrain.rs`) and GDScript
(`client/scripts/world/terrain_sampler.gd`) implement the exact same bilinear height lookup behind
`TerrainSampler`:

1. Non-finite inputs (`NaN` / `±Inf`) default to `0.0`.
2. Clamp `(x, z)` to playable `bounds` (`[-100.0, 100.0]`).
3. Convert to grid space:
   - `gx = clamp((x - origin_x) / vertex_spacing, 0.0, width - 1)`
   - `gz = clamp((z - origin_z) / vertex_spacing, 0.0, height - 1)`
4. Sample the 4 surrounding texels `(x0, z0), (x1, z0), (x0, z1), (x1, z1)` where
   `x0 = floor(gx)`, `x1 = min(x0 + 1, width - 1)` (same for `z`), `tx = gx - x0`, `tz = gz - z0`.
5. Bilinearly interpolate decoded heights in `f64` and cast to `f32`:
   - `hx0 = h00 + (h10 - h00) * tx`
   - `hx1 = h01 + (h11 - h01) * tx`
   - `y   = hx0 + (hx1 - hx0) * tz`

All three implementations (Rust server, Rust QA, GDScript client) assert agreement with every entry
in `golden_samples` within **`0.002 m` (2 mm)** in CI, and the client verifies Terrain3D's imported
heightfield matches `TerrainSampler` within **`0.01 m` (1 cm)** at playable sample points.

### 3. Terrain3D Integration & Headless Linux CI

- Install the official MIT **Terrain3D `v1.1.0-stable`** GDExtension under `client/addons/terrain_3d/`
  with macOS (universal Apple Silicon/Intel), Linux x86_64, and Windows x86_64 runtime libraries so
  contributors on all three desktop platforms can open `client/project.godot` out of the box.
- In headless Linux CI (`godot4 --headless --path client --import` and `--script`), Terrain3D must
  load cleanly without GPU crashes; `starter_zone.gd` imports `zone_1_heightmap.r16` into
  `Terrain3DData` (or loads a pre-baked Terrain3D data directory generated from that exact `.r16`)
  and falls back gracefully only if running in a headless test environment without a rendering device.

### 4. Heroic/Realistic Characters & Updated Asset Policy

- Replace the chibi KayKit `knight.glb` with **adult, heroic-proportioned (~1.8 m tall) CC0/MIT
  humanoid rigged `.glb` model(s)** with standard skeletal animations (`Idle`, `Walk`/`Run`,
  `Attack`/`Cast`, `Death`), natural skin shading, and distinct class silhouettes & gear for
  **Warrior** (plate/brigandine + sword & shield), **Mage** (hooded/collared robes + arcane staff),
  and **Cleric** (armored vestments + holy mace & shield).
- Pair Terrain3D with **CC0 PBR terrain textures** (grass, dirt path, cliff rock, riverbed sand —
  1024×1024 compressed PNG/WebP albedo + normal + roughness/height) and realistic Forward+ lighting
  (physical sky, directional sun shadows, atmospheric/volumetric fog, water shader).
- Raise the `ASSETS.md` third-party binary budget from 25 MB to **100 MB** to accommodate Terrain3D
  cross-platform GDExtension binaries, compressed 1K PBR textures, and realistic humanoid rigs, while
  keeping strict **CC0-1.0 / MIT-only** licensing and runtime-only `.glb`/compressed texture rules.

## Consequences

- **Pros:**
  - Unlocks true MMO-scale worldbuilding (sculpting, 32-material PBR blending, LOD foliage, ocean
    water, multi-region expansion) in Godot 4.8.
  - Zero wire protocol changes (`protocol_version = 4`), zero DB migrations, zero new Rust crates,
    and only 128 KB added to `/protocol/terrain/`.
  - Guaranteed server/client/QA elevation parity via shared `.r16` + bilinear formula + CI golden
    vectors.
- **Cons:**
  - Adding Terrain3D GDExtension native libraries and 1K PBR textures increases repo clone size
    (capped at 100 MB in `ASSETS.md`; if future zones exceed 100 MB we will introduce Git LFS or
    versioned GitHub Release asset packs).
