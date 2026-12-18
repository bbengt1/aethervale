# ADR-0004: Deterministic Shared Terrain Height (`TerrainSampler` + `protocol/terrain/zone_1.json`)

- **Status:** Accepted (Milestone 3)
- **Date:** 2026-12-18
- **Owner:** Aethervale Architect

## Context

Milestones 1 and 2 used a flat ground plane (`y = 0.0`). In Milestone 3, we are upgrading Zone 1
("Aethervale Starter Valley") into a sculpted 3D fantasy valley with rolling hills, a flat camp
clearing, a pond basin, dirt paths, and a natural valley rim — while keeping:

1. **Authoritative server elevation:** The Rust server remains the single source of truth for
   `Position.y` so players and NPCs cannot float or clip through terrain.
2. **Zero protocol break:** `protocol_version = 2` already carries `{ x, y, z }` in `LoginOk`,
   `Spawn`, and `WorldSnapshot`, so no wire version bump is needed.
3. **Sub-millimeter client/server agreement:** Client-side prediction and remote interpolation must
   sample the exact same ground height as the server so local players do not visibly snap vertically
   on hills.
4. **Lean repository & zero heavy Rust deps:** The public repo should avoid multi-megabyte binary
   heightmap blobs and avoid pulling image-decoding crates into `server/`.

## Decision

1. **Single JSON terrain descriptor (`protocol/terrain/zone_1.json`):**
   Zone 1's heightfield is defined by a small, human-readable analytical descriptor containing:
   - `bounds` (`[-100, 100]` on X and Z)
   - `water_level` (`-0.35 m`)
   - `waves`: low-frequency `amp * sin(freq_x * x + phase_x) * cos(freq_z * z + phase_z)` terms
   - `gaussians`: hills, ridges, and the sunken pond basin (`height * exp(-((dx^2)/(2*rx^2) + (dz^2)/(2*rz^2)))`)
   - `valley_rim`: radial `smoothstep(start_radius, end_radius, hypot(x, z)) * height`
   - `camp_clearing`: radial `smoothstep(flat_radius, blend_radius, hypot(x - cx, z - cz))` multiplier
     so the camp (`r <= 12 m`, including origin `(0, 0)` and the Training Dummy at `(8, -8)`) stays
     perfectly level at `y = 0.0`
   - `paths`: visual polyline waypoints for dirt road splatting in the client terrain shader (no
     effect on height)
   - `golden_samples`: 12 precomputed `(x, z, y)` test vectors

2. **Exact shared evaluation formula:**
   Both Rust (`server/src/terrain/mod.rs` and `qa/`) and GDScript (`client/scripts/world/terrain_sampler.gd`)
   clamp `(x, z)` to `bounds`, evaluate the sum `(h_waves + h_gaussians + h_rim) * w_camp` in
   floating point (`f64` cast to `f32` in Rust; `float` in GDScript), and assert agreement with every
   entry in `golden_samples` within **`0.002 m` (2 mm)** in CI unit tests.

3. **Pluggable `TerrainSampler` trait in Rust:**
   ```rust
   pub trait TerrainSampler: Send + Sync {
       fn height_at(&self, x: f32, z: f32) -> f32;
   }
   ```
   Zone 1 uses `AnalyticalTerrain::from_zone_1_spec()` (embedded at compile time via
   `include_str!("../../../protocol/terrain/zone_1.json")`). Future zones (Milestone 4+) can swap in
   chunked `.r16` heightmaps or NavMesh/collision samplers behind the same trait without touching
   `zone/` or `protocol/`.

4. **Persistence & movement integration:**
   - Every movement tick on the server sets `entity.pos.y = terrain.height_at(pos.x, pos.z)` for both
     players and NPCs.
   - On character load (`CharacterRecord::sanitized`), the server recomputes `pos_y` from
     `terrain.height_at(pos_x, pos_z)`, seamlessly lifting any existing Milestone 2 saved characters
     onto the new Milestone 3 terrain on first login.
   - Combat range and aggro/leash checks remain planar (`dx`, `dz`) as specified in `protocol v0.2`,
     so hill slopes do not break ability ranges or AI tuning.

## Consequences

- **Pros:** Zero binary heightmap bloat (~3 KB JSON), zero new Rust crates (`serde_json` is already
  present), instant procedural terrain mesh + normal + splat-weight generation in Godot, guaranteed
  cross-language parity via CI golden vectors, and no `protocol_version` bump.
- **Cons:** Analytical terrain cannot represent caves or overhangs; those belong to dedicated mesh
  colliders or chunked terrain in Milestone 4+ behind `TerrainSampler`.
