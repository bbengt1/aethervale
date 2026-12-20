# Milestone 8 — Unreal Engine 5.9 Client Swap

## Goal

Migrate Aethervale's game client from Godot 4.8 (`/client`) to **Unreal Engine 5.9** (`/client-ue`)
while keeping the authoritative **Rust server (`/server`), `protocol_version = 5`, SQLite `v3`,
`zone_1_heightmap.{r16,json}`, and 17/17 QA E2E suite 100% unchanged**. Reach full Milestone 7
feature parity in three clean vertical slices (**8A → 8B → 8C**), backed by our new two-tier CI
gate (fast GitHub-hosted `UE Core C++ & Python` + self-hosted `ue59` runner VM).

Architectural decisions, exact coordinate conversion formulas (`FAethervaleCoords`), module layout,
and two-tier CI security guards are locked in
[docs/ADR-0009-unreal-engine-5-9-client-migration.md](ADR-0009-unreal-engine-5-9-client-migration.md).
Runner VM & macOS setup steps live in [docs/UE59-RUNNER-SETUP.md](UE59-RUNNER-SETUP.md).

## Phased Delivery Plan

### Phase 8A — UE 5.9 Scaffold, `AethervaleCore` C++20 Library & Two-Tier CI
- Scaffold `/client-ue`: `Aethervale.uproject` (`EngineAssociation: "5.9"`), `Config/*.ini`,
  `Source/Aethervale.Target.cs`, `Source/AethervaleEditor.Target.cs`, and module build files.
- Implement **`AethervaleCore`** (pure C++20, zero UE headers):
  - `FAethervaleCoords` (RH Y-up meters ↔ LH Z-up cm + yaw conversion with roundtrip unit tests).
  - `FHeightmapSampler` reading `protocol/terrain/zone_1_heightmap.{r16,json}` with exact ADR-0007
    bilinear interpolation (all 14 `golden_samples` verified within `0.002 m`).
  - Length-prefixed TCP framing & `protocol_version = 5` JSON message encoder/decoder.
  - Canonical 13-item `ItemCatalog` matching ADR-0008.
- Add **Tier 1 CI job** (`UE Core C++ & Python` on `ubuntu-latest`) in `.github/workflows/ci.yml`
  and **Tier 2 CI workflow** (`.github/workflows/ue59-self-hosted.yml` on `[self-hosted, linux, ue59]`,
  gated strictly to same-repo PRs and `main` pushes, enabled once Brent's `ue59` VM is online).
- Add `docs/QA-MILESTONE-8-CHECKLIST.md`.

### Phase 8B — Auth, Character Select, Zone 1 Landscape & Core Movement/Chat
- Implement `AethervaleClient` TCP networking (`FSocket` non-blocking framed transport wired to
  `AethervaleCore` protocol v0.5) connecting cleanly to `10.0.1.139:7777` (and `127.0.0.1:7777`).
- UMG Login / Register screen and 5-slot Character Select / Character Creation screen (Warrior,
  Mage, Cleric + 6 appearance palettes).
- UE 5.9 Editor Python script `client-ue/Scripts/setup_zone1_landscape.py` that imports
  `protocol/terrain/zone_1_heightmap.r16` into Zone 1's UE 5.9 Landscape actor with matching
  elevation (`<= 2 mm`), water plane, and twilight Forward/Lumen lighting.
- WoW-style third-person spring-arm camera (right-drag steer, left-drag orbit, scroll zoom),
  WASD/mouse `MoveInput` at 20 Hz, client-side prediction & server reconciliation, smooth remote
  player interpolation, and Zone Chat HUD.

### Phase 8C — Full Milestone 7 Feature Parity (Classes, Combat, Loot & Inventory)
- Distinct Warrior, Mage, and Cleric avatars (UE Mannequin / MetaHuman 5.9-ready rig + class gear
  and appearance tinting) and Timber Wolf, Wild Boar, and Training Dummy NPCs.
- Tab/click targeting, Player & Target unit frames (HP, Rage/Mana bar, status-effect pills with
  timers), dynamic 4-slot class action bar (`1`–`4`) with 1.0 s GCD + cooldown sweeps, and floating
  combat text (`damage`, `heal`, `dot_tick`, `hot_tick`).
- Glowing 3D world **Loot Bags** (`LootSpawn` / `LootDespawn`, click or `E`/`F` within 5 m) and
  the `I`/`B` **Inventory & Equipment** UMG panel (4 gear slots, derived stats `Max HP`/`Power`/
  `Armor`, Gold counter, 16-slot bag grid with tooltips, equip/unequip/use/discard).
- Live end-to-end verification by Brent on M-series macOS against `10.0.1.139:7777`, followed by
  retiring `/client` (Godot 4.8 remains preserved at tag `godot-m7`).

## Acceptance Criteria

Milestone 8 is done when all of the following are true:

1. Annotated tag `godot-m7` preserves the Milestone 7 Godot 4.8 client; `/server`, `/protocol` v0.5,
   SQLite `v3`, and all 17/17 QA E2E scenarios remain untouched and green.
2. `AethervaleCore` C++20 unit tests pass in GitHub-hosted CI (`ubuntu-latest`), including
   `FAethervaleCoords` bijection tests, all 14 `zone_1_heightmap` golden samples within `0.002 m`,
   v0.5 framing/JSON roundtrips, and all 13 `ItemCatalog` entries.
3. Self-hosted `[self-hosted, linux, ue59]` CI workflow compiles `AethervaleClient` via
   `UnrealBuildTool` and passes headless UE 5.9 Automation Tests (strictly gated to same-repo PRs).
4. UE 5.9 client opens and runs cleanly on Brent's M-series Mac against the live `10.0.1.139:7777`
   server with full Milestone 7 parity: Auth, Character Select/Create, Zone 1 heightmap Landscape,
   WoW movement/camera, Zone Chat, 3-class combat & status effects, and Loot/Inventory/Equipment.
5. All CI jobs pass green on `main`.

## Work Breakdown by Role

### Architect
- Tag `godot-m7`, author `docs/ADR-0009-unreal-engine-5-9-client-migration.md`,
  `docs/MILESTONE-8.md`, and `docs/UE59-RUNNER-SETUP.md`.
- Review and merge Phase 8A, 8B, and 8C PRs once all CI checks pass.

### Client Dev
- Deliver Phase 8A (`/client-ue` scaffold, `AethervaleCore` C++20 library + unit tests, Tier 1 &
  Tier 2 CI workflows), Phase 8B (networking, Auth/CharSelect, Zone 1 Landscape Python script,
  movement/camera/chat), and Phase 8C (combat, classes, NPCs, loot bags, inventory/equipment UMG).

### QA
- Author `docs/QA-MILESTONE-8-CHECKLIST.md`, verify `AethervaleCore` coordinate/heightmap/protocol
  parity against Rust `server/` and `qa/`, validate Tier 2 self-hosted `ue59` workflow security
  guards, and sign off on Phases 8A, 8B, and 8C.

### Server Dev
- Confirm zero regressions on `/server` and live `10.0.1.139:7777`; assist with any live packet
  traces during UE 5.9 client bring-up.
