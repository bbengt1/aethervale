# ADR-0014: World of Warcraft-Style UI & UX Overhaul (Pure C++ Slate)

- **Status:** Accepted & Implemented (Milestone 13 completed 2026-12-25 on `main` @ `e999017`)
- **Date:** 2026-12-25
- **Supersedes / Extends:** Extends [ADR-0009](ADR-0009-unreal-engine-5-9-client-migration.md) Slate UI layer and [ADR-0011](ADR-0011-quests-friendly-npcs-vendors-and-economy.md) Quest/Vendor UI
- **Protocol / Server Impact:** None (`protocol_version = 6` and SQLite `v4` unchanged)

## 1. Context

Through Milestone 12, Aethervale's UE 5.9 client (`client-ue/`) renders all in-world HUD elements inside a single monolithic Slate widget (`SAethervaleZoneChatWidget` in `AethervaleSlateWidgets.cpp`). While functional for verifying combat, loot, quests, vendors, and character realism, the current HUD uses plain dark boxes and flat text rows rather than the cohesive, readable, fantasy MMO interface expected of a World of Warcraft-inspired game.

With Milestone 12 complete (character packs published and play mechanics verified), the prerequisites in `docs/ROADMAP.md` for the UI overhaul are satisfied.

## 2. Architectural Decisions

### 2.1 Stay Pure C++ Slate (No UMG Blueprint `.uasset` Dependencies)
All Milestone 13 UI remains pure C++ Slate (`SCompoundWidget` + `OnPaint` custom vector/brush rendering) inside `AethervaleClient`, with pure math/layout/formatting helpers in `AethervaleCore` where appropriate:
- Preserves zero-asset-dependency compilation and headless UE 5.9 automation testing on the self-hosted Linux CI runner.
- Keeps committed binary assets well under the `< 50 MB` repo budget (optional CC0/MIT ornate border/icon textures can be tiny `< 2 MB` or procedural Slate brushes).
- Avoids Blueprint merge conflicts across parallel PRs.

### 2.2 Decompose `SAethervaleZoneChatWidget` into Modular Slate Widgets
Split the monolithic HUD into focused, testable widgets under `client-ue/Source/AethervaleClient/Public/UI/` and `Private/UI/`, coordinated by a thin `SAethervaleHudRoot` (keeping `SAethervaleZoneChatWidget` as a compatibility facade or replacing its wiring cleanly in `AAethervalePlayerController`):
- **`FAethervaleUITheme`**: Centralized fantasy palette (parchment gold trim, deep obsidian panels, class colors for Warrior/Mage/Cleric, rarity colors, typography scale, reusable `FSlateBrush` ornate borders).
- **`SAethervaleDraggableFrame`**: Reusable movable frame container with title/drag handle, snap-to-viewport clamping, and z-order focus on click.
- **`SAethervaleUnitFrame`**: Ornate Player & Target unit frames with class crest/level badge, smooth HP/Resource/XP bars with numeric overlays, active Cast Bar, and Buff/Debuff timer icon strip.
- **`SAethervaleActionBar`**: Bottom-center WoW-style action bar with ornate frame caps, keybind badges (`1`–`5`), custom `OnPaint` radial/vertical cooldown sweeps driven by `aethervale::FCooldownTracker`, out-of-mana/out-of-range tinting, and rich ability tooltips.
- **`SAethervaleMinimap` & `SAethervaleWorldMap`**: Top-right circular/framed Zone 1 minimap drawn via Slate `OnPaint` (terrain elevation tint, pond/camp landmarks, player facing arrow, friendly NPC `!`/`?` quest markers, hostile/remote player blips, zoom `+`/`-`), plus a toggleable full-zone World Map (`M`).
- **`SAethervaleQuestTracker`**: Collapsible right-side HUD quest tracker showing active quest titles, objective counters, and completion badges.
- **`SAethervaleCharacterSheet` (`C`) & `SAethervaleBagPanel` (`B`)**: Separated paper-doll Character Sheet (equipped `weapon`, `head`, `chest`, `trinket` slots + character stats/gold) and grid-based Bag panel with rich hover tooltips and click/right-click equip, use, and vendor-sell actions.
- **`SAethervaleChatPanel`**: Tabbed (`All`, `Zone`, `Combat`, `System`) scrollable chat window with subtle background fade when unfocused and clean emote/system color coding.
- **Styled Quest & Vendor Dialogs**: Parchment-accented Quest Accept/Turn-In and Vendor Buy/Sell windows replacing the current plain list overlays.
- **Polished 3D Nameplates**: Clean readable styling for player, friendly NPC, and hostile mob overhead nameplates (building on PR #84's offset/clamping logic).

### 2.3 Movable Frame Layout Persistence
- Store user-adjusted frame offsets in a local JSON file (`FPaths::ProjectSavedDir() / "Config" / "AethervaleHudLayout.json"`).
- Clamp every restored frame position into the current viewport bounds on load and viewport resize so no window can disappear off-screen across display resolutions (e.g., MacBook display vs external monitor).
- Provide a `/resetui` chat command to restore default WoW-style anchor positions immediately. **Reset UI Layout** (with confirmation) is also available in F10 → Interface; the former top-bar reset button was removed.

### 2.4 Zero Protocol or Server Changes
- `protocol_version = 6` and SQLite `user_version = 4` remain unchanged.
- All HUD state comes from existing client-side state in `AAethervalePlayerController` (`FAethervaleEntityState`, `CooldownTracker`, `CachedInventory`, `CachedQuests`, `CachedVendorCatalog`, active remote/NPC actor positions, and `AAethervaleTerrainActor` Zone 1 bounds).

## 3. Performance & Quality Budgets
- Maintain `>= 60 FPS` on M-series macOS (Metal) at 1080p and 1440p; HUD Slate paint + tick overhead `<= 1.5 ms` per frame.
- Zero per-frame widget tree rebuilds (`ClearChildren()` / `AddSlot()` only on state change, never inside `Tick()`).
- Input focus isolation preserved: typing in chat never triggers movement or hotkeys (`C`, `B`, `M`, `E`, `1`–`5`), and clicking HUD frames never leaks clicks into 3D camera drag.

## 4. Consequences
- **Positive:** Dramatic leap in game feel and readability for demos and playtests; clean modular C++ UI architecture; zero server risk; full headless CI coverage.
- **Trade-offs:** Custom Slate `OnPaint` (cooldown sweeps, minimap blips) takes slightly more care than UMG Blueprints, mitigated by putting projection/sweep/clamping math in unit-tested pure C++ helpers.
