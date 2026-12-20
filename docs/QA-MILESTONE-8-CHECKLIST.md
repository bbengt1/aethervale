# Milestone 8 QA Verification Checklist — Unreal Engine 5.9 Client Swap

Mapped 1:1 to [docs/MILESTONE-8.md](MILESTONE-8.md) Acceptance Criteria, [docs/ADR-0009-unreal-engine-5-9-client-migration.md](ADR-0009-unreal-engine-5-9-client-migration.md), and [docs/UE59-RUNNER-SETUP.md](UE59-RUNNER-SETUP.md).

## Acceptance Criteria Checks

- [ ] **AC #1 — Zero Backend/Protocol Drift & `godot-m7` Archive:** Annotated git tag `godot-m7` points to the complete Milestone 7 Godot 4.8 state (`fe89220`); `/server`, `/protocol` (`v0.5`), SQLite `user_version = 3`, `protocol/terrain/zone_1_heightmap.{r16,json}`, and all **17/17** Rust QA E2E scenarios remain untouched and green.
- [ ] **AC #2 — `AethervaleCore` Pure C++20 Parity & Tier 1 CI (`ubuntu-latest`):** `UE Core C++ & Python` CI job compiles and passes standalone `clang++` C++20 unit tests with zero UE header dependencies, verifying:
  - `FAethervaleCoords` bijection (`ToWire(ToUnreal(p, yaw)) == (p, yaw)`), right-handed Y-up meters ↔ left-handed Z-up cm (`X = -wz*100`, `Y = wx*100`, `Z = wy*100`, `UE_Yaw_deg = -rad_to_deg(wire_yaw)`), left-turn `+wire_yaw -> -90°`, and right-strafe `+wx -> +Y` with zero mirroring.
  - `FHeightmapSampler` bilinear interpolation on `protocol/terrain/zone_1_heightmap.{r16,json}` matching all **14 `golden_samples`** within **`0.002 m` (2 mm)** plus out-of-bounds clamping and non-finite safety.
  - `protocol_version = 5` length-prefixed TCP framing (max frame bounds, split-frame reassembly) and JSON encode/decode roundtrips for M1–M7 messages.
  - Canonical **13-item `ItemCatalog`** matching ADR-0008 and `server/src/items/mod.rs` 1:1 (IDs, slots, rarity, class restrictions, stats).
  - `client-ue/Scripts/*.py` Python syntax validation (`py_compile`).
- [ ] **AC #3 — Tier 2 Self-Hosted `ue59` CI & Public-Repo Security Guard:** `.github/workflows/ue59-self-hosted.yml` targets `[self-hosted, linux, ue59]`, enforces `github.event_name == 'push' || github.event.pull_request.head.repo.full_name == github.repository` so untrusted fork PRs cannot execute on Brent's LAN VM, compiles `AethervaleClient` headlessly via `UnrealBuildTool`, and passes `UnrealEditor-Cmd -nullrhi -unattended -ExecCmds="Automation RunTests Aethervale;Quit"`.
- [ ] **AC #4 — Live M-Series macOS Parity Against `10.0.1.139:7777`:** UE 5.9 client opens cleanly on Brent's M-series Mac and passes full Milestone 7 feature parity against the live Rust server:
  - **Phase 8B:** Auth (`AuthRegister` / `AuthLogin`), 5-slot Character Select & Creation (Warrior/Mage/Cleric + 6 palettes), Zone 1 UE 5.9 Landscape (`setup_zone1_landscape.py`, `<= 2 mm` elevation match), WoW spring-arm camera (RMB steer, LMB orbit, scroll zoom), 20 Hz `MoveInput` prediction/reconciliation, remote player interpolation, and Zone Chat HUD.
  - **Phase 8C:** Distinct class avatars & starter NPCs (`timber_wolf`, `wild_boar`, `training_dummy`), Tab/click targeting, Player & Target unit frames (HP, Rage/Mana, status-effect pills), 4-slot class action bar (`1`–`4`) with 1.0 s GCD & cooldown sweeps, floating combat text, glowing 3D Loot Bags (click / `E` / `F` within 5 m), and `I` / `B` Inventory & Equipment UMG panel (4 gear slots, derived stats, Gold, 16-slot bag, equip/unequip/use/discard).
- [ ] **AC #5 — Full CI Green & Clean Godot Retirement:** All required CI jobs pass green on `main` across Phases 8A, 8B, and 8C; `/client` (Godot 4.8) is retired only after Brent's live UE 5.9 sign-off, with `ASSETS.md` and Epic EULA hygiene verified (no engine binaries or non-redistributable Fab/MetaHuman packs committed).

## Phase Sign-Off Gates

- [ ] **Phase 8A Gate:** `/client-ue` scaffold, `AethervaleCore` C++20 unit tests green locally (`clang++`) and in Tier 1 CI, Tier 2 `ue59` workflow fork-security guard audited, zero regressions in Rust server / QA / Godot client CI.
- [ ] **Phase 8B Gate:** `AethervaleClient` compiles and passes Automation Tests on `ue59` runner; live Auth → CharSelect → Zone 1 Landscape → Movement/Chat verified against `10.0.1.139:7777`.
- [ ] **Phase 8C Gate:** Full M7 combat, classes, loot bags, and inventory/equipment parity verified live on M-series Mac against `10.0.1.139:7777`; `/client` retirement PR green across all remaining CI jobs.
