# Milestone 13: World of Warcraft-Style UI & UX Overhaul

- **Status:** Complete (signed off by Brent on 2026-12-25; `main` @ `e999017`)
- **Prerequisite:** Milestone 12 complete (`main` @ `d54c4d0`)
- **Architecture:** [ADR-0014](ADR-0014-wow-style-ui-and-ux-overhaul.md)
- **Protocol / Server:** Unchanged (`protocol_version = 6`, SQLite `v4`)

## Overview & Goals

Replace the functional Milestone 9/10 placeholder boxes in `SAethervaleZoneChatWidget` with a cohesive, ornate, World of Warcraft-inspired pure C++ Slate UI across the entire in-world experience: unit frames, action bar with cooldown sweeps, cast bar, buff/debuff timers, minimap, world map, quest tracker, tooltips, nameplates, tabbed chat, character sheet, bag grid, styled quest/vendor dialogs, and movable frames with saved layout.

## Phased Delivery Plan

### Phase 13A — Theme Foundation, Unit Frames & Action Bar
- Introduce `FAethervaleUITheme` (fantasy color palette, class colors, item rarity colors, ornate Slate borders, typography hierarchy) and `SAethervaleDraggableFrame` + layout persistence (`AethervaleHudLayout.json`, viewport clamping, `/resetui`).
- Build ornate `SAethervaleUnitFrame` for **Player** (class badge, level, HP, mana/resource, XP bar) and **Target** (name, level, hostility tint, HP bar, clear-target control).
- Add a dedicated **Cast Bar** (spell name + fill progress) and **Buff / Debuff Timer Strip** (active DoT/HoT/status icons with remaining seconds).
- Upgrade the **Action Bar** (`SAethervaleActionBar`) with ornate end-caps, keybind badges (`1`–`5`), `OnPaint` cooldown sweeps driven by `FCooldownTracker`, out-of-mana/range tinting, and hover ability tooltips.

### Phase 13B — Minimap, World Map, Quest Tracker & Nameplates
- Build `SAethervaleMinimap` (top-right Zone 1 radar with terrain/pond/camp landmarks, player facing arrow, friendly NPC `!`/`?` quest markers, hostile/remote player blips, and zoom controls).
- Add toggleable full-zone **World Map** (`M` key) showing Zone 1 landmarks, player position, and active quest NPC markers.
- Upgrade `SAethervaleQuestTracker` into a collapsible, clean right-side HUD tracker with objective progress counts and ready-to-turn-in highlights.
- Polish 3D overhead **Nameplates** (readability, hostility/friendly color hierarchy, clean background/outline contrast).

### Phase 13C — Character Sheet, Bags, Tooltips, Chat & Dialog Windows
- Split inventory into a WoW-style **Character Sheet** (`C` key: paper-doll equipment slots for `weapon`, `head`, `chest`, `trinket` + character stats & gold) and **Bag Grid** (`B` key: slot grid with item icons/badges, rich hover tooltips, and click/right-click equip, use, drop, and sell).
- Upgrade **Chat** (`SAethervaleChatPanel`) with `All` / `Zone` / `Combat` / `System` tabs, scrollback, idle background fade, and preserved `IsChatInputFocused()` input guards.
- Restyle **Quest Dialog** and **Vendor Window** with ornate fantasy headers, item tooltips, and clear gold/quantity controls.
- Polish **Login** and **Character Select** screens to share `FAethervaleUITheme` styling.

## Explicit Non-Goals / Out of Scope

- Protocol or Rust server changes (`protocol_version = 6` and SQLite `v4` stay unchanged).
- UMG Blueprint `.uasset` migration or external paid UI art packs (all assets stay MIT/CC0/CC-BY 4.0 and `< 50 MB` repo budget).
- Zone 2, day/night cycle, or audio/SFX (tracked for future Milestone 14 in `docs/ROADMAP.md`).
- Interactive world props (`/sit` chairs), server-side NPC patrols, or player parties/groups (tracked for future Milestone 15 in `docs/ROADMAP.md`).
- Auction house, mail, guild UI, or talent trees.

## Acceptance Criteria

Milestone 13 is done when all of the following are true:

1. **Theme & Modular Architecture:** `FAethervaleUITheme` and modular Slate widgets replace the monolithic `SAethervaleZoneChatWidget` layout with zero UMG `.uasset` dependencies.
2. **Unit Frames, Cast Bar & Timers:** Player and Target unit frames display accurate live HP, resource, XP, level, and hostility; cast bar tracks spell casts; active buff/debuff timers count down accurately.
3. **Action Bar & Cooldown Sweeps:** All class abilities render with keybind labels, live cooldown sweeps + numeric countdowns, mana/range state, and hover tooltips.
4. **Minimap & World Map:** Minimap accurately projects player position/facing, Zone 1 landmarks, friendly NPC `!`/`?` markers, and nearby entities; `M` toggles the full Zone 1 World Map.
5. **Quest Tracker & Nameplates:** Collapsible Quest Tracker updates live from `QuestSync`; 3D overhead nameplates remain upright, clamped, and readable across players, friendly NPCs, and hostile mobs.
6. **Character Sheet, Bags & Tooltips:** `C` toggles Character Sheet with all 4 equipment slots + stats/gold; `B` toggles Bag Grid with rich tooltips and working equip/unequip/use/drop actions synced with `InventorySync`.
7. **Chat & Dialogs:** Tabbed Chat (`All`/`Zone`/`Combat`/`System`) filters cleanly and preserves movement/hotkey input guards while typing; Quest and Vendor windows support full accept/abandon/turn-in and buy/sell flows.
8. **Movable Frames & Persistence:** Core HUD frames can be dragged, clamp safely inside the viewport on load/resize, persist across client restarts in `AethervaleHudLayout.json`, and reset cleanly via `/resetui`.
9. **Input Isolation:** Clicking or dragging HUD elements never leaks clicks into 3D camera rotation; hotkeys (`C`, `B`, `M`, `E`, `1`–`5`) do not fire while chat input is focused.
10. **Headless UE 5.9 Automation Tests:** New automation tests pass on the self-hosted Linux runner covering minimap projection, cooldown sweep math, frame clamping, layout JSON round-trip, chat tab filtering, tooltip formatting, and widget construction without GPU/asset packs.
11. **Zero Server/Protocol Regression:** `protocol_version = 6` and SQLite `v4` unchanged; all Rust server tests, QA harness tests, and live E2E scenarios remain green.
12. **CI & Budget:** All 5 CI checks green on every Milestone 13 PR; committed binary assets remain `< 50 MB`; any third-party icons/textures are CC0/MIT/CC-BY 4.0 and listed in `THIRD_PARTY_LICENSES.md`.
13. **Performance:** M-series macOS (Metal) sustains `>= 60 FPS` at 1080p and 1440p with `<= 1.5 ms` HUD Slate overhead and zero per-frame widget-tree rebuilds.
14. **Live Playtest:** Brent verifies the full UI overhaul live on M-series macOS against the Rust server.

## Work Breakdown by Role

### Architect
- Author `docs/ADR-0014-wow-style-ui-and-ux-overhaul.md` and `docs/MILESTONE-13.md`, and update `docs/ROADMAP.md` with future Milestone 14 & 15 candidates.
- Review Client and QA PRs for ADR-0014 compliance (pure C++ Slate, zero per-frame rebuilds, input isolation, `< 50 MB` budget) and merge only once all 5 CI checks pass and QA signs off.

### Client Dev
- Implement Phases 13A, 13B, and 13C in pure C++ Slate with unit-tested layout, projection, cooldown-sweep, and tooltip helpers plus offscreen visual captures for each phase.

### Server Dev
- No server changes expected (`protocol_version = 6` unchanged); advise if any client HUD field needs clarification from existing protocol messages.

### QA
- Author `docs/QA-MILESTONE-13-CHECKLIST.md`.
- Verify all 14 acceptance criteria across Phases 13A–13C (automation tests, visual captures, input isolation, layout persistence/clamping, and zero regression on Rust/E2E suites).

## Completion Summary (2026-12-25)

All 14 acceptance criteria verified and signed off by Architect, QA, and Brent on live M-series macOS playtests (`main` @ `e999017`, 36/36 headless `Aethervale.*` tests passing, `client-ue/Content` binary size `16 KB`, `protocol_version = 6` and SQLite `v4` unchanged):

- **Spec & QA Checklist:** PR #92 (`d20f4d1`), PR #93 (`8b8291e`)
- **Phase 13A — Theme, Draggable Layout, Unit Frames, Cast Bar & Action Bar:** PR #94 (`40f721a`)
- **Phase 13B — Minimap, World Map (`M`), Quest Tracker & 3D Nameplates:** PR #95 (`876c1c1`)
- **Phase 13C — Character Sheet (`C`), Bag Grid (`B`/`I`), Tabbed Chat & Themed Dialogs:** PR #96 (`6e64512`)
- **Phase 13C Polish — Drag Bubbling & Full Obsidian/Gold Theme on Login, CharSelect, Quest & Vendor:** PR #97 (`e999017`)
