# Milestone 3 QA Verification Checklist — Stylized Fantasy Valley & Terrain Upgrade

Mapped 1:1 to [docs/MILESTONE-3.md](MILESTONE-3.md) Acceptance Criteria #1–#6 and [docs/ADR-0004-shared-terrain-height.md](ADR-0004-shared-terrain-height.md).

## Automated Gates (CI + Local)

- [ ] **AC #1 — Shared Terrain Golden-Vector Parity (`<= 0.002 m`):**
  - `cd server && cargo test` passes all 12 `golden_samples` in `protocol/terrain/zone_1.json`.
  - `cd qa && cargo test` passes all 12 `golden_samples` (`zone_1_golden_samples_match_within_2mm`), flat camp clearing (`r <= 12 m`), pond basin (`y < water_level`), and bounds clamping.
  - Headless Godot 4.8 `test_protocol.gd` passes all 12 `golden_samples` in `client/scripts/world/terrain_sampler.gd` (and any in-tree client copy matches `protocol/terrain/zone_1.json`).
- [ ] **AC #2 — Authoritative Server Elevation Sync:**
  - `aethervale-qa --suite terrain` passes against `aethervale-server` (`Position.y` within `0.01 m` of `terrain_height(x, z)` for player spawn, all 6 starter NPCs, live `WorldSnapshot`s, player movement across hills and pond bank, and persisted reconnect).
  - Existing Milestone 2 saved characters in SQLite automatically snap `pos_y` to `terrain_height(x, z)` on first login without error.
- [ ] **AC #5 — Asset Licensing & Repo Size Discipline:**
  - Every third-party asset in `client/assets/` is logged in root [ASSETS.md](../ASSETS.md) with author, source URL, and pure **CC0** or **MIT** license.
  - Total binary asset additions under `client/assets/` stay **< 25 MB** (`du -sh client/assets`).
- [ ] **AC #6 — 4/4 Green CI & Container Builds:**
  - GitHub Actions CI passes all 4 jobs: `Rust server`, `Rust QA harness`, `Godot client` (Godot 4.8 `--headless --import`, `test_protocol.gd`, `--quit-after 3`), and `End-to-end server + QA suite` (11/11 live scenarios).
  - `docker build -f server/deploy/Containerfile -t aethervale-server:latest .` and `docker build -f qa/Containerfile -t aethervale-qa:latest .` succeed from repo root `.`.

## Manual Visual & Feel Spot-Check (Brent — M-Series Mac, Godot 4.8)

- [ ] **AC #3 — Sculpted Valley, Shaders & Atmosphere:**
  - Launch Godot 4.8 client on M-series Mac against the Ubuntu 24.04 server (`aethervale-server`).
  - Confirm golden-hour sky, warm directional sun with soft shadows, distance/height fog, and tonemapping look crisp with smooth FPS (no stutter or shader compile hitches after initial load).
  - Walk from camp clearing `(0, 0)` (flat grass + dirt paths) out onto the NE/NW hills (rocky steep slopes) and down to the pond at `(-22, 8)` (sandy banks + translucent animated water plane at `y = -0.35 m`).
  - Confirm instanced stylized grass (`MultiMeshInstance3D`) sways smoothly without clipping through dirt paths or floating above hills.
- [ ] **AC #4 — Animated CC0/MIT Models & Grounding:**
  - Confirm players, Timber Wolves, Wild Boars, Training Dummy, trees, rocks, and camp props render with stylized fantasy `.glb` models (no leftover placeholder capsules/blocks).
  - Confirm `Idle`, `Run`, `Attack`, and `Death` animations play cleanly during movement and combat on sloped terrain.
  - Confirm neither local player, remote players, NPCs, nor props float above or sink into hillsides (no vertical snapping during server reconciliation).
  - Spot-check combat on a hill slope: `melee_strike` (`<= 3 m`), `arcane_bolt` (`<= 18 m`), and wolf aggro/leash still feel natural (planar XZ range).
