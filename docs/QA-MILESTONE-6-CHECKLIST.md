# Milestone 6 QA Checklist — Terrain3D Worldbuilding & Realistic/Heroic Characters

Tracks automated and manual verification against [docs/MILESTONE-6.md](./MILESTONE-6.md) and [docs/ADR-0007-terrain3d-and-realistic-world-pipeline.md](./ADR-0007-terrain3d-and-realistic-world-pipeline.md). Wire protocol remains `protocol_version = 4` with zero DB migrations (`PRAGMA user_version = 2`).

## Acceptance Criteria Coverage

| AC # | Acceptance Criterion | Verification Method | Status |
|---|---|---|---|
| **AC #1** | `server/`, `qa/`, and `client/` all sample `protocol/terrain/zone_1_heightmap.{r16,json}` using the exact ADR-0007 bilinear formula and pass all 14 `golden_samples` (including sub-texel coordinates) within `0.002 m` (2 mm) | `qa::terrain::tests::heightmap_zone_1_golden_samples_match_within_2mm`, Server `HeightmapTerrain` unit tests, Client `test_protocol.gd` | QA implemented (awaiting lockstep Server + Client PRs) |
| **AC #2** | Existing M5 SQLite accounts & characters (`PRAGMA user_version = 2`) log in seamlessly on `protocol_version = 4` with ground elevation re-snapped to `HeightmapTerrain` across camp (`y = 0.0`), eastern hill (`y > 0.5 m`), sunken pond bank (`y < 0.0 m`), and NPC spawns | `terrain_elevation_sync` (`--suite terrain`), `persistence_across_reconnect`, full 16-scenario `--suite all` | QA implemented (awaiting lockstep Server PR) |
| **AC #3** | Zone 1 renders in Godot 4.8 via MIT **Terrain3D `v1.1.0-stable`** backed by `zone_1_heightmap.r16` with multi-layer CC0 PBR textures (grass, dirt trails, cliff rock, riverbed), realistic water, and Forward+ lighting on M-series macOS | Client PR review + `Godot client` headless Linux CI + Brent macOS playtest | Pending Client PR |
| **AC #4** | Heroic/realistic-proportioned (~1.8 m) CC0/MIT humanoid rigged characters with distinct Warrior, Mage, and Cleric silhouettes & bone-attached gear across Character Select, Character Creation, and in-world avatars (no clipping, no tinted skin, no chibi KayKit Knight) | Client PR review + Brent macOS visual playtest | Pending Client PR |
| **AC #5** | All third-party binaries, addons, PBR textures, and models are CC0-1.0 or MIT, documented in `ASSETS.md`, and total binary assets stay under 100 MB | Repo asset audit on Client PR | Pending Client PR |
| **AC #6** | All 4 GitHub CI jobs (`Rust server`, `Rust QA harness`, `Godot client` with Terrain3D headless import + GDScript tests, and live `End-to-end server + QA suite`) pass green on `main` | GitHub Actions on PRs & `main` | Pending PRs |

## Run Commands

```bash
# QA unit tests & lint (verifies all 14 ADR-0007 heightmap golden samples + 12 legacy samples)
cd qa && cargo fmt --check && cargo clippy --all-targets -- -D warnings && cargo test

# Full live E2E suite (16 scenarios including heightmap terrain_elevation_sync)
cd qa && cargo run -- --addr 127.0.0.1:7777 --suite all
```
