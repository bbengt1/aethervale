# Milestone 13 QA Verification Checklist — World of Warcraft-Style UI & UX Overhaul

Mapped 1:1 to [docs/MILESTONE-13.md](MILESTONE-13.md) Acceptance Criteria (#1–#14) and [docs/ADR-0014-wow-style-ui-and-ux-overhaul.md](ADR-0014-wow-style-ui-and-ux-overhaul.md). Pure client-side C++ Slate overhaul: `protocol_version = 6` and SQLite `user_version = 4` remain unchanged.

## Acceptance Criteria Checks

- [x] **AC #1 — Theme & Modular Architecture (`FAethervaleUITheme` & Modular Slate Widgets):**
  - `FAethervaleUITheme` centralizes the fantasy palette (parchment gold trim, deep obsidian panels, Warrior/Mage/Cleric class colors, item rarity colors, typography scale, reusable `FSlateBrush` ornate borders).
  - Monolithic `SAethervaleZoneChatWidget` layout is decomposed into modular widgets under `client-ue/Source/AethervaleClient/Public/UI/` and `Private/UI/`, coordinated by `SAethervaleHudRoot` (with clean wiring in `AAethervalePlayerController`).
  - Zero UMG Blueprint `.uasset` dependencies are introduced; all UI remains pure C++ Slate (`SCompoundWidget` + `OnPaint`).
- [x] **AC #2 — Unit Frames, Cast Bar & Buff/Debuff Timers:**
  - `SAethervaleUnitFrame` renders ornate **Player** (class crest/badge, level, HP, mana/resource, XP bar with numeric overlays) and **Target** (name, level, hostility tint, HP bar, clear-target control) unit frames with accurate live updates.
  - Dedicated **Cast Bar** displays active spell name and smooth fill progress, clearing cleanly on completion, cancel, or death.
  - **Buff / Debuff Timer Strip** renders active DoT/HoT/status icons with accurate remaining-second countdowns and removes expired effects cleanly.
- [x] **AC #3 — Action Bar & Cooldown Sweeps (`SAethervaleActionBar`):**
  - Bottom-center WoW-style action bar renders ornate end-caps, class abilities, and keybind badges (`1`–`5`).
  - Custom `OnPaint` radial/vertical cooldown sweeps and numeric countdowns track `aethervale::FCooldownTracker` accurately.
  - Out-of-mana and out-of-range states visually tint/indicate unavailability, and hovering an ability shows a rich ability tooltip (name, cost, cooldown, range/description).
- [x] **AC #4 — Minimap & World Map (`SAethervaleMinimap` & `SAethervaleWorldMap`):**
  - Top-right Zone 1 `SAethervaleMinimap` accurately projects player position and facing arrow, terrain/pond/camp landmarks, friendly NPC `!`/`?` quest markers, and hostile/remote player blips, with working `+`/`-` zoom controls.
  - Pressing `M` toggles the full-zone Zone 1 `SAethervaleWorldMap` showing landmarks, live player position, and active quest NPC markers (and `Esc` / `M` closes it cleanly).
- [x] **AC #5 — Quest Tracker & 3D Overhead Nameplates:**
  - Collapsible right-side `SAethervaleQuestTracker` updates live from `QuestSync` with active quest titles, objective progress counters, and ready-to-turn-in completion highlights.
  - 3D overhead **Nameplates** remain upright, viewport/offset clamped, and clearly readable across players, friendly NPCs, and hostile mobs with clean hostility/friendly color hierarchy and contrast.
- [x] **AC #6 — Character Sheet, Bag Grid & Rich Tooltips:**
  - Pressing `C` toggles `SAethervaleCharacterSheet` showing paper-doll equipment slots (`weapon`, `head`, `chest`, `trinket`), character stats, and current gold.
  - Pressing `B` toggles `SAethervaleBagPanel` showing a slot grid with item icons/badges, rich hover tooltips (name, rarity, slot/type, stats/description, value), and working click/right-click equip, unequip, use, drop, and vendor-sell actions synced authoritatively with `InventorySync`.
- [x] **AC #7 — Tabbed Chat, Styled Dialogs & Login/Character Select:**
  - `SAethervaleChatPanel` supports `All`, `Zone`, `Combat`, and `System` tabs with accurate filtering, scrollback, idle background fade when unfocused, and emote/system color coding.
  - Styled **Quest Dialog** (accept, abandon, turn-in) and **Vendor Window** (buy, sell, gold/quantity controls, item tooltips) replace plain overlays with full functional parity.
  - **Login** and **Character Select** screens share `FAethervaleUITheme` styling cleanly without regressing auth or character creation/selection flows.
- [x] **AC #8 — Movable Frames & Layout Persistence (`AethervaleHudLayout.json` & `/resetui`):**
  - Core HUD frames wrapped in `SAethervaleDraggableFrame` can be dragged smoothly with z-order focus on click.
  - Every restored frame position clamps safely inside the current viewport bounds on load and on viewport resize (including MacBook display vs external monitor resolution changes).
  - Frame offsets persist across client restarts in `FPaths::ProjectSavedDir() / "Config" / "AethervaleHudLayout.json"`, and `/resetui` restores default WoW-style anchor positions immediately (also available with confirmation in F10 → Interface → **Reset UI Layout**).
- [x] **AC #9 — Input Isolation:**
  - Clicking, hovering, or dragging any HUD frame, button, or dialog never leaks clicks into 3D camera rotation or world targeting.
  - While chat input is focused (`IsChatInputFocused()`), movement keys (`WASD`/arrows/Space) and UI/ability hotkeys (`C`, `B`, `M`, `E`, `1`–`5`) never fire.
- [x] **AC #10 — Headless UE 5.9 Automation Tests:**
  - New UE 5.9 Automation Tests pass on the self-hosted Linux runner without GPU or external asset packs, covering:
    - Minimap / World Map coordinate projection & zoom clamping
    - Cooldown sweep math & numeric countdown formatting
    - Draggable frame viewport clamping (load & resize edge cases)
    - `AethervaleHudLayout.json` serialization / deserialization round-trip & corrupt/missing file fallback
    - Chat tab filtering (`All` / `Zone` / `Combat` / `System`)
    - Rich item & ability tooltip formatting
    - Modular Slate widget construction without null dereferences
- [x] **AC #11 — Zero Server / Protocol Regression:**
  - `protocol_version = 6` and SQLite `user_version = 4` remain unchanged.
  - All Rust server unit/integration tests, Rust QA harness unit tests, and live E2E scenarios remain green with zero regressions.
- [x] **AC #12 — Full 5/5 CI Merge Gate, Binary Budget & License Audit:**
  - Every Milestone 13 PR passes all applicable CI checks (full 5/5 on client PRs) before merge:
    1. `Rust server`
    2. `Rust QA harness`
    3. `UE Core C++ & Python`
    4. `End-to-end server + QA suite`
    5. `UE 5.9 Compile & Automation Tests`
  - Total committed binary assets remain strictly **`< 50 MB`** (any optional ornate borders/icons stay tiny `< 2 MB` or procedural Slate brushes).
  - Any third-party icons/textures are licensed **CC0**, **MIT**, or **CC-BY 4.0** and recorded in `client-ue/Content/THIRD_PARTY_LICENSES.md`; zero private LAN IPs, hostnames, credentials, or secrets committed.
- [x] **AC #13 — M-Series macOS Metal Performance & Slate Budget:**
  - Zone 1 sustains `>= 60 FPS` on M-series macOS (Metal) at both 1080p and 1440p.
  - HUD Slate paint + tick overhead stays `<= 1.5 ms` per frame.
  - **Zero per-frame widget-tree rebuilds:** `ClearChildren()` / `AddSlot()` are called only on actual state changes, never unconditionally inside `Tick()`.
- [x] **AC #14 — Live M-Series macOS Playtest (Brent):**
  - Fresh `git pull origin main` and `Build.sh` rebuild of `AethervaleEditor` on M-series macOS against the live Rust server.
  - Visual and functional verification across unit frames, cast bar, buff/debuff timers, action bar cooldown sweeps, minimap & `M` world map, collapsible quest tracker, nameplates, `C` character sheet, `B` bag grid + tooltips, tabbed chat, quest/vendor dialogs, login/char-select, frame dragging, restart persistence, and `/resetui`.

## Automated Verification Commands

```bash
# 1. Repo binary budget check (< 50 MB committed under client-ue/Content)
du -sh client-ue/Content

# 2. Asset-pack fetcher safety check (no network)
python3 scripts/fetch_assets.py --ci-skip

# 3. Rust server unit & integration tests (zero protocol/server regression)
cargo clippy --manifest-path server/Cargo.toml --all-targets -- -D warnings
cargo test --manifest-path server/Cargo.toml

# 4. Rust QA harness + full live E2E suite
cargo clippy --manifest-path qa/Cargo.toml --all-targets -- -D warnings
cargo test --manifest-path qa/Cargo.toml
```

## Phase Sign-Off Gates

- [x] **Phase 13A Gate (Theme, Movable Layout, Unit Frames & Action Bar):** `FAethervaleUITheme`, `SAethervaleDraggableFrame` + `AethervaleHudLayout.json` clamping/`/resetui`, Player/Target `SAethervaleUnitFrame`, Cast Bar, Buff/Debuff Timer Strip, and `SAethervaleActionBar` with `OnPaint` cooldown sweeps & tooltips verified via headless automation tests + offscreen captures, zero per-frame widget rebuilds, 5/5 CI green.
- [x] **Phase 13B Gate (Minimap, World Map, Quest Tracker & Nameplates):** `SAethervaleMinimap` (landmarks, facing, `!`/`?` markers, blips, zoom), `M` `SAethervaleWorldMap`, collapsible `SAethervaleQuestTracker`, and polished 3D Nameplates verified via headless automation tests + offscreen captures, 5/5 CI green.
- [x] **Phase 13C Gate (Character Sheet, Bags, Tooltips, Chat & Dialogs):** `C` `SAethervaleCharacterSheet`, `B` `SAethervaleBagPanel` + rich tooltips, tabbed `SAethervaleChatPanel` with preserved input isolation, styled Quest/Vendor dialogs, and themed Login/Character Select verified via headless automation tests + offscreen captures, 5/5 CI green.
- [x] **Final Milestone 13 Sign-Off:** All 14 acceptance criteria checked off, M-series macOS Metal `>= 60 FPS` and `<= 1.5 ms` HUD overhead verified, and Brent's live end-to-end playtest confirmed green.

## Sign-Off Record

- **Verified Commit:** `main` @ `e999017` (PRs #92, #93, #94, #95, #96, #97 — all 5/5 CI checks green)
- **Headless UE 5.9 Tests:** 36/36 `Aethervale.*` tests passing
- **Repo Binary Budget:** `client-ue/Content` = `16 KB` (`< 50 MB`)
- **Live Playtest Sign-Off:** Approved by Brent on M-series macOS (2026-12-25)
