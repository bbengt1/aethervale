# Milestone 19: Performance & Game Feel (Mac-First)

- **Status:** Complete (signed off by Brent Dec 29, 2026 on `main` @ `add4741`; PRs #143–#155)
- **Prerequisite:** Milestone 18 complete (`main` @ `2d4ad33`)
- **Architecture:** [ADR-0020](ADR-0020-mac-performance-and-game-feel.md)
- **Protocol / DB:** `protocol_version = 9` and SQLite `user_version = 5` (**both unchanged**; client-only)

## Overview & Goals
Make Aethervale run smoothly and look sharp on M-series MacBooks (M5 Pro first), stop the blur while moving, expand Settings into Graphics / Sound / Interface tabs with UI reset, and smooth out login (Enter to submit, saved server connections).

## Phased Delivery Plan

### Phase 19A — Measure & Fix Frame Rate (`client-ue/`)
- Capture a baseline: `stat fps`, `stat unit`, `stat gpu` at fixed camera spots in the Zone 1 sanctuary hub, the Zone 2 outpost hub, and the densest Zone 2 forest. Record in `docs/PERF-BASELINE-M19.md`.
- Implement Low / Medium / High / Epic scalability presets from ADR-0020, Mac first-launch default of Medium via clamped hardware benchmark, frame rate cap (30/60/120/Unlimited), VSync, dynamic resolution, and the FPS overlay (`F11`).
- Per-preset foliage density, cull distances, wind cutoff, shadow distance, Lumen/VSM quality; animation update-rate optimization for far characters/wildlife; PSO pre-warm on first zone load.
- **Blur fix:** motion blur off by default, AA method choice (TSR/TAA/FXAA/Off), sharpening.
- Re-capture the same spots and record the after numbers next to the baseline.

### Phase 19B — Settings Panel Expansion (`client-ue/`)
- Tabbed Settings window (`F10`): **Graphics**, **Sound** (Master/Music/Ambient/Effects/UI + mute in background), **Interface** (mouse sensitivity, UI scale, **Reset UI layout** with confirm).
- Red **Quit Game** button to the left of **Close [Esc]** in Settings, with a **Quit Aethervale?** confirmation (**Quit** / **Cancel**; Esc cancels). Confirming logs out and disconnects before quitting.
- Apply / Revert, 15-second keep-settings confirm for display changes, persistence in `GameUserSettings.ini`.

### Phase 19C — Login Quality of Life (`client-ue/`)
- Enter submits login from the email/password fields; Tab order fixed.
- Red **Quit Game** button under **Enter Realm (Login)** on the login screen; quits immediately without confirmation. Enter and Tab behavior are unchanged.
- Remember last host/port/email; saved servers dropdown (up to 5, name/host/port, Save/Delete). Passwords are never written to disk.
- Brent's MacBook Pro playtest and sign-off.

## Explicit Non-Goals
- Server, protocol, or database changes.
- Saving passwords or auto-login (a Keychain session-token approach can be a later decision).
- Removing any Epic-level visuals; Epic stays today's look.
- Windows/Linux-specific tuning (presets must still work there, but tuning targets the Mac).

## Acceptance Criteria
1. **Frame rate:** On Brent's M5 Pro, Medium holds a steady 60 FPS (frame time ≤ 16.7 ms) in both hubs and the Zone 2 forest at 1080p-class render resolution; Low holds 60 FPS everywhere. Before/after numbers are recorded in `docs/PERF-BASELINE-M19.md`.
2. **No blur while moving:** Running and turning the camera on Medium looks sharp, with motion blur off by default and no visible TSR smearing.
3. **Settings:** Graphics, Sound, and Interface tabs work, persist across restarts, and Reset UI layout puts every frame back to its default spot.
4. **Login:** Enter submits login, and the last host/port/email plus saved servers come back after relaunch; no password is stored on disk.
5. **CI & playtest:** All 5 CI checks pass and Brent signs off on his MacBook Pro.

## Work Breakdown by Role
- **Aethervale Architect:** ADR-0020, this spec, preset numbers review, PR reviews & merges.
- **Aethervale Client Dev:** Phases 19A–19C.
- **Aethervale QA:** `docs/QA-MILESTONE-19-CHECKLIST.md`, perf capture procedure, UE automation for settings persistence/UI reset/login, and making sure the M17/M18 E2E suites stay green.
- **Aethervale Server Dev:** No server work planned; on call if a "game feel" issue turns out to be server tick/movement related.

## Spec Clarifications (2026-12-29)
1. **"Steady 60 FPS"** means, in each 30 s *moving* sample: average ≥ 60 FPS **and** 1% low ≥ 50 FPS (99th-percentile frame time ≤ 20 ms). Stationary samples must also meet this.
2. **"Everywhere" for Low** means the three capture spots (`Z1-HUB`, `Z2-HUB`, `Z2-FOREST`) plus a continuous run from the Zone 1 hub through the portal to the Zone 2 hub, with no hitch over 100 ms after the first load.
3. **"1080p-class"** means the *window/output* resolution (1920×1080, or Brent's nearest native-scaled mode such as 1728×1117). Render resolution is set by each preset's screen percentage, plus dynamic resolution where it's on.
4. **High** has a non-gating target of average ≥ 45 FPS in the moving samples, recorded for reference. **Mac-safe ceiling:** on macOS the first-launch benchmark can auto-pick Low or Medium, never High or Epic. Higher presets are only ever chosen manually.
5. **Saved servers cap:** adding a 6th saved server is refused with a "Saved servers full, delete one first." message. Nothing is ever overwritten silently. Updating an existing entry with the same name is allowed.
6. **Custom preset:** in scope. Changing any individual graphics setting switches the preset label to **Custom** and persists those values. Picking a named preset overwrites them.

## Results & Closeout

Brent signed off on Milestone 19 on Dec 29, 2026 after playtesting, on `main` @ `add4741`. QA also signed off.

The sign-off was based on playtest feel. The formal performance captures and Epic parity screenshots in [PERF-BASELINE-M19.md](PERF-BASELINE-M19.md) were not recorded and are optional/deferred.

Protocol stays at `protocol_version = 9` and SQLite stays at `user_version = 5` (both unchanged).

### Merged PRs

| PR | Change |
|---|---|
| [#143](https://github.com/bbengt1/aethervale/pull/143) | Milestone spec and ADR-0020 proposal. |
| [#144](https://github.com/bbengt1/aethervale/pull/144) | QA verification checklist. |
| [#146](https://github.com/bbengt1/aethervale/pull/146) | ADR-0020 accepted, plus spec clarifications. |
| [#145](https://github.com/bbengt1/aethervale/pull/145) | Phase 19A: Mac performance presets and blur fix. |
| [#147](https://github.com/bbengt1/aethervale/pull/147) | QA checklist updated with spec clarifications. |
| [#148](https://github.com/bbengt1/aethervale/pull/148) | Phase 19C: login — Enter submits login, remembered login, and saved servers. |
| [#149](https://github.com/bbengt1/aethervale/pull/149) | Phase 19B: tabbed Settings (Graphics / Sound / Interface) and Reset UI layout. |
| [#150](https://github.com/bbengt1/aethervale/pull/150) | QA checklist updated with capture conditions, Epic parity scope, and Custom scope. |
| [#151](https://github.com/bbengt1/aethervale/pull/151) | QA follow-ups for port validation and config tests. |

### Playtest fixes

| PR | Change |
|---|---|
| [#152](https://github.com/bbengt1/aethervale/pull/152) | Crafting window auto-close used the stale spawn position; it now uses the live predicted position. |
| [#153](https://github.com/bbengt1/aethervale/pull/153) | Nameplates, labels, and damage numbers moved to screen space after TSR; non-TSR anti-aliasing renders at 100%; Medium screen percentage raised from 67% to 75%. |
| [#154](https://github.com/bbengt1/aethervale/pull/154) | Restored the remote character body rig accidentally removed in #153, and added a regression test. |
| [#155](https://github.com/bbengt1/aethervale/pull/155) | Removed Sound/Reset UI from the top bar; added **Quit Game** to F10 Settings (with confirmation and clean logout) and to the login screen (no confirmation). |
