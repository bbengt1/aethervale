# Milestone 19 QA Verification Checklist — Performance & Game Feel (Mac-First)

Mapped 1:1 to [docs/MILESTONE-19.md](MILESTONE-19.md) Acceptance Criteria (#1–#5) and [docs/ADR-0020-mac-performance-and-game-feel.md](ADR-0020-mac-performance-and-game-feel.md). Milestone 19 is **client-only**: Protocol stays at **`protocol_version = 9`** and SQLite stays at **`user_version = 5`** (both unchanged). Baseline commit: `main` @ `4cb0c66`.

**Legend:** **[CI]** runs headlessly in CI (`UE 5.9 Compile & Automation Tests` runs `-nullrhi` on the Linux self-hosted runner; the E2E job runs the Rust QA harness). **[Mac]** is manual on Brent's MacBook Pro, because CI cannot measure Metal frame times, render the Mac image, or exercise macOS input.

## Acceptance Criteria Checks

- [ ] **AC #1 — Frame Rate (Medium/Low hold 60 FPS) & Protocol/DB Unchanged:**
  - **[Mac]** Baseline and after captures follow the *Performance Capture Procedure* below at all fixed spots, and the numbers are recorded in `docs/PERF-BASELINE-M19.md` (written by Client Dev in the 19A PR; QA does not create or fill it).
  - **[Mac]** On Brent's M5 Pro, **Medium** holds a steady 60 FPS (frame time ≤ 16.7 ms) in the Zone 1 Sanctuary hub, the Zone 2 Outpost hub, and the densest Zone 2 forest at 1080p-class render resolution; **Low** holds 60 FPS everywhere (MILESTONE-19 AC #1).
  - **[CI]** Protocol/DB unchanged: `git diff 4cb0c66...<pr-head> -- server/ protocol/ qa/` is empty, and these still hold:
    - `server/src/protocol/mod.rs`: `PROTOCOL_VERSION: u32 = 9`
    - `client-ue/Source/AethervaleCore/Public/ProtocolV5.h`: `PROTOCOL_VERSION = 9`
    - `qa/src/protocol.rs`: `PROTOCOL_VERSION: u32 = 9`
    - `server/src/persistence/mod.rs`: highest `PRAGMA user_version` is `5`, with no new migration.
  - **[CI]** All **5/5 CI checks** pass on every Milestone 19 PR (`Rust server`, `Rust QA harness`, `UE Core C++ & Python`, `End-to-end server + QA suite`, `UE 5.9 Compile & Automation Tests`), and `scripts/check_fab_leakage.py` stays clean.
- [ ] **AC #2 — No Blur While Moving:**
  - **[CI]** On a fresh config, motion blur is off by default (`r.MotionBlurQuality=0` and post-process motion blur amount 0), the AA default is TSR, and the sharpening default is `r.Tonemapper.Sharpen = 0.5` (ADR-0020 §3).
  - **[Mac]** Running and turning the camera on Medium looks sharp, with no motion-blur streaks and no visible TSR smearing or ghosting behind the character or on foliage edges.
  - **[Mac]** The Graphics AA choice (TSR / TAA / FXAA / Off) and the sharpening and motion-blur sliders each visibly change the image, and the choice survives a restart.
  - **[Mac]** Milestone 11 camera smoothing still works and does not add perceived blur during turns (ADR-0020 §3).
- [ ] **AC #3 — Settings (Graphics / Sound / Interface), Persistence & Reset UI Layout:**
  - **[Mac]** `F10` opens the tabbed WoW-style Settings window with **Graphics**, **Sound**, and **Interface** tabs.
  - **Graphics** has: quality preset, resolution/window mode, screen percentage, frame rate cap, VSync, dynamic resolution, AA method, motion blur, sharpening, view distance, foliage density, shadow quality, global illumination quality, and Show FPS, plus **Apply** / **Revert**. A display-mode change shows the 15-second "Keep these settings?" confirm, and it reverts when the timer runs out or Revert is chosen.
  - **Sound** has Master, Music, Ambient, Effects, and UI volume sliders plus "Mute when game is in background", wired to the existing `UAethervaleAudioSubsystem` sound classes. Each slider audibly changes only its own bus.
  - **Interface** has mouse sensitivity (moved here from the old single-option panel), UI scale, and **Reset UI layout** with a confirm dialog.
  - **[Mac]** Every changed setting persists across a full quit and relaunch (stored in `GameUserSettings.ini`, per machine, never committed; `git status` shows no settings file staged).
  - **[Mac]** After dragging unit, party, quest tracker, minimap, chat, bags, and action bar frames away from their defaults, **Reset UI layout** → confirm puts every frame back at its default spot. Cancel leaves them where they were. The reset survives a relaunch (`client-ue/Saved/Config/AethervaleHudLayout.json`).
  - **[Mac]** Keybind check: `O` still opens the Social window, `F` still interacts/crafts, `F10` opens Settings, and `F11` toggles the FPS overlay. No key does two things, and pressing `F10`/`F11`/`O` while typing in chat does not trigger them.
- [ ] **AC #4 — Login Quality of Life:**
  - **[Mac]** Pressing **Enter** in the email field or the password field submits login (`ETextCommit::OnEnter`). **Tab** moves Host → Port → Email → Password. **Register** still needs its own button, and Enter does not trigger Register.
  - **[Mac]** After a successful login and a relaunch, the last **host, port, and email** come back pre-filled instead of resetting to `127.0.0.1:7777`.
  - **[Mac]** The saved-servers dropdown stores name/host/port entries with Save / Delete. It holds **at most 5**: saving a 6th is refused or replaces an entry in a defined way, and never silently grows past 5. Saved servers survive a relaunch, and Delete removes only the selected entry.
  - **[Mac]** **No password on disk** (see *Password-on-Disk Verification* below).
- [ ] **AC #5 — CI & Playtest:**
  - All 5 CI checks pass on the final M19 PRs, and Brent signs off on his MacBook Pro after running the *Brent's End-of-Milestone Playtest Script* below.

## Performance Capture Procedure (QA acceptance requirements)

All perf captures are **[Mac]**, manual on Brent's Mac. Client Dev is adding the capture steps and an empty results table to `docs/PERF-BASELINE-M19.md` in the 19A PR. QA does not create or fill that file. Whatever procedure it ends up with **must meet the requirements in this section**, and QA checks it against them before the baseline is accepted.

### Fixed capture spots
The spec names three spots (MILESTONE-19 Phase 19A) but gives no coordinates. Each spot must be pinned once, in the baseline, by recording the character position, camera yaw/pitch, camera zoom distance, and time of day, so every later capture can be repeated exactly:

| ID | Spot | Notes |
|----|------|-------|
| `Z1-HUB` | Zone 1 Sanctuary hub (Ashenwood Sanctuary) | Standing in the hub, camera facing the densest cluster of props/foliage and NPCs. |
| `Z2-HUB` | Zone 2 Outpost hub | Standing in the outpost, camera facing the hub structures and foliage. |
| `Z2-FOREST` | Densest Zone 2 forest | The densest Nanite foliage/canopy area, camera looking into the trees. |

- Before/after captures must use the **same spot, position, camera angle, zoom, and time of day**. A capture taken from a different viewpoint is not comparable and must be redone.
- Use the same character and the same server (local `127.0.0.1:7777`) for before and after, with no other players moving in view if possible.

### Standard capture duration
The spec does not set a duration. QA requires:
1. **Warm-up:** wait at least **10 s** after arriving at the spot (or after changing preset) before measuring, so PSO/streaming hitches from loading are excluded. Also note separately whether the first zone load hitched (PSO pre-warm check).
2. **Stationary sample:** stand still for **30 s** with `stat fps`, `stat unit`, and `stat gpu` on, and record the values at the end of the window (or the average over it, if the overlay shows one; state which).
3. **Moving sample:** for the blur/AC #2 check, run forward and turn the camera for **30 s** at the same spot and record the same fields.
4. Repeat each capture **twice**. If the two runs differ by more than about 10%, take a third and record all runs.

### Required fields per capture row
Each row in `docs/PERF-BASELINE-M19.md` must record:
- Build commit SHA and date/time of capture
- Spot ID (`Z1-HUB` / `Z2-HUB` / `Z2-FOREST`), position, camera yaw/pitch/zoom, time of day
- Stationary or moving
- **Preset** (baseline "today's look", Low, Medium, High, Epic, or Custom)
- **Resolution** (window/output resolution) and **screen percentage** actually rendered, plus whether **dynamic resolution** was on
- Frame cap setting and VSync on/off
- **FPS**
- `stat unit`: **Frame**, **Game**, **Draw**, **GPU**, and **RHIT (RHI)** ms
- `stat gpu` top passes, if they point to the bottleneck (optional but recommended)
- **Mac model / chip** (e.g. M5 Pro MacBook Pro), macOS version, and power state (plugged in, Low Power Mode off)

### Before/after comparison rules
- Compare **like with like**: same spot, same preset, same resolution, same frame cap/VSync, same dynamic-resolution state. The baseline "today's look" is the reference for **Epic**.
- **Epic parity:** Epic must match the baseline within capture noise (the spread between the repeated baseline runs). Epic is not expected to get faster; it must not get slower or look different.
- **Medium (Mac default):** passes AC #1 only if the frame time is ≤ 16.7 ms (steady 60 FPS) at every spot, stationary, at 1080p-class render resolution. Report the after-vs-baseline change as well.
- **Low:** passes only if it holds 60 FPS (≤ 16.7 ms) at every spot.
- **High:** the spec sets no FPS target. Record it for information and compare it against the baseline only.
- If dynamic resolution is on, record the screen percentage it settled at. A 60 FPS result reached by dropping well below the preset's screen percentage should be noted, because it affects sharpness (AC #2).
- The spec gives no targets for game/draw/GPU/RHI ms individually. Use them to explain where time went, not as pass/fail numbers.

## Phase 19A — Presets, Frame Pacing & Blur Fix

- [ ] **Presets:** Low / Medium / High / Epic are selectable, and changing any individual Graphics option switches the preset state to **Custom** (ADR-0020 §1). Each preset applies the ADR-0020 §1 values:
  - **Low:** Lumen off (screen-space GI + reflections), regular shadow maps instead of VSM, foliage density 40%, groundcover cull 25 m, shadow distance 40 m, 50% screen percentage + TSR.
  - **Medium:** Lumen software GI at reduced quality, screen-space reflections, VSM with 1 directional SMRT ray, foliage density 70%, groundcover cull 35 m, wind stops at 25 m, 67% screen percentage + TSR.
  - **High:** Lumen GI + Lumen reflections at medium quality, VSM 2 rays, foliage 100%, groundcover cull 45 m, 75% screen percentage.
  - **Epic:** today's `client-ue/Config/DefaultEngine.ini` values (Lumen GI + reflections, VSM with 4 directional SMRT rays, Nanite masked foliage).
  - Hardware ray tracing stays **off** on Mac in every preset.
- [ ] **Mac first-launch default:** **[Mac]** With no existing `GameUserSettings.ini`, the first launch picks **Medium** through the one-time clamped hardware benchmark (`RunHardwareBenchmark`), never above the Mac-safe ceiling. A later manual change to another preset is kept on the next launch and the benchmark does not run again.
- [ ] **Frame cap:** 30 / 60 / 120 / Unlimited are offered, default **60**. **[Mac]** The `F11` overlay shows the FPS held at the chosen cap (120 only meaningful on a ProMotion display).
- [ ] **VSync:** toggle present, default **on**; **[Mac]** turning it off is reflected in pacing.
- [ ] **Dynamic resolution:** toggle present, default **on** for Medium/Low; **[Mac]** under GPU load it lowers screen percentage, and the overlay/console shows the change.
- [ ] **FPS overlay:** `F11` and the Graphics "Show FPS" checkbox both toggle the same FPS / frame-time overlay, and the two stay in sync.
- [ ] **Per-preset foliage & shadows:** **[Mac]** foliage density, groundcover cull distance (`InstanceEndCullDistance`), wind cutoff (`WorldPositionOffsetDisableDistance`), and shadow distance visibly step down from Epic → Low as listed above. On Low/Medium, far canopy uses opaque impostors or lower-detail cards where the asset provides them.
- [ ] **Animation update-rate optimization:** remote characters and wildlife beyond **40 m** update animation at a lower rate and skip cloth/fur sim, with no visible popping when they come closer. Nearby actors animate at full rate.
- [ ] **PSO pre-warm:** pipeline state cache gather runs during the first zone load. **[Mac]** Note first-load time and whether mid-play first-time hitches still happen, compared with the baseline build.
- [ ] **Epic visual parity:** **[Mac]** At `Z1-HUB`, `Z2-HUB`, and `Z2-FOREST`, take screenshots on Epic with the same position, camera, and time of day as reference screenshots of `main` @ `4cb0c66` ("today"). Compare side by side: lighting/GI, reflections, shadows, foliage density and wind, draw distance, and sharpness must look the same. The repo has no committed reference screenshots today, so the baseline screenshots must be captured alongside the baseline perf numbers.
- [ ] **Blur fix:** motion blur off by default, AA choice TSR/TAA/FXAA/Off, sharpening slider (default 0.5), as in AC #2.

## Phase 19B — Settings Panel Expansion

- [ ] Tabbed Settings on `F10` with Graphics, Sound, and Interface tabs, as listed in AC #3.
- [ ] Apply / Revert behave correctly; Revert restores the values from before the panel was opened.
- [ ] 15-second "Keep these settings?" confirm for display-mode changes; timeout reverts.
- [ ] Settings persist across restart in `GameUserSettings.ini`.
- [ ] Mouse sensitivity moved to Interface and keeps its previously saved value.
- [ ] UI scale changes HUD size and persists.
- [ ] Reset UI layout with confirm restores every draggable frame; cancel does nothing.
- [ ] Keybind conflict check (`O`, `F`, `F10`, `F11`, `Esc`) as in AC #3. `Esc` still closes open panels in its current order and opens Settings when nothing is open.

## Phase 19C — Login Quality of Life

- [ ] Enter submits login from the email or password field; Tab order fixed; Register unaffected.
- [ ] Last host, port, and email remembered across relaunch.
- [ ] Saved-servers dropdown: up to 5 entries (name, host, port), Save / Delete, persists across relaunch.
- [ ] Selecting a saved server fills host and port.
- [ ] No password written to disk.

### Password-on-Disk Verification ([Mac])
1. Quit the client. Note the saved-config folder. For the editor/source build this is `client-ue/Saved/Config/` (including platform subfolders such as `MacEditor/`); for a packaged Mac build also check the app's saved folder under `~/Library/`. Include `GameUserSettings.ini`, `Engine.ini`, and any new Aethervale `.json`/`.ini` files.
2. Log in with a distinctive test password that appears nowhere else, e.g. `QaM19-Pw-7f3kZ9`. Optionally tick "save"/saved-server if such an option exists, then quit the client fully so settings are flushed.
3. Search every saved file for the password, plain and case-insensitive:
   ```bash
   grep -rniI 'QaM19-Pw-7f3kZ9' client-ue/Saved/ ~/Library/Application\ Support/ 2>/dev/null
   grep -rniI 'password' client-ue/Saved/Config/ 2>/dev/null
   ```
   Also search the client log folder (`client-ue/Saved/Logs/`) the same way.
4. **Pass:** the distinctive password is not found anywhere, and no `password` key with a value exists in the saved config. The email, host, and port may be present.
5. Repeat after saving a server entry and after a failed login attempt.

## Proposed UE Automation Tests

New tests follow the existing convention in `client-ue/Source/AethervaleClient/Private/AethervaleClientTests.cpp`: `IMPLEMENT_SIMPLE_AUTOMATION_TEST` with a name under `Aethervale.` and flags `EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter`. CI picks them up automatically because the `UE 5.9 Compile & Automation Tests` job runs `-ExecCmds="Automation RunTests Aethervale;Quit"` with `-nullrhi`. Tests must use temporary files (not the developer's real `GameUserSettings.ini` or `AethervaleHudLayout.json`) and restore any CVars they change.

| Proposed test | Covers | Where it runs |
|---|---|---|
| `Aethervale.Phase19A.ScalabilityPresets` | Applying Low/Medium/High/Epic sets the expected scalability groups and CVars (Lumen GI/reflection method, `r.Shadow.Virtual.Enable`, `r.Shadow.Virtual.SMRT.RayCountDirectional`, foliage density, cull/wind distances, screen percentage); ray tracing off; changing one option yields Custom. | **[CI]** |
| `Aethervale.Phase19A.MacDefaultPresetClamp` | The benchmark result is clamped so the first-launch Mac default is Medium (or lower), never above the ceiling. | **[CI]** (logic only; real benchmark on **[Mac]**) |
| `Aethervale.Phase19A.FramePacingAndBlurDefaults` | Frame cap choices 30/60/120/Unlimited with default 60, VSync default on, dynamic resolution default on for Medium/Low, motion blur off by default, AA default TSR, sharpening default 0.5. | **[CI]** |
| `Aethervale.Phase19B.SettingsPersistenceRoundTrip` | Save then reload Graphics/Sound/Interface values (preset, cap, VSync, dynres, AA, motion blur, sharpening, volumes, mute in background, mouse sensitivity, UI scale, Show FPS) from a temp `GameUserSettings.ini`; values match exactly. | **[CI]** |
| `Aethervale.Phase19B.UiLayoutReset` | Move every draggable frame, reset, and check all offsets are back to default and the saved `AethervaleHudLayout.json` reflects it; extends `Aethervale.UI.HudLayoutPersistenceAndClamping`. | **[CI]** |
| `Aethervale.Phase19B.SettingsKeybinds` | `F10` toggles Settings, `F11` toggles the FPS overlay, `O` toggles Social, and none of them share a key. | **[CI]** if the bindings are exposed as testable data; otherwise **[Mac]** |
| `Aethervale.Phase19C.LoginEnterSubmit` | Committing the email or password field with Enter (`OnEnter`) fires the login submit once; a non-Enter commit does not. | **[CI]** |
| `Aethervale.Phase19C.RememberedLoginFields` | Host/port/email saved and reloaded from a temp config; password is not part of the saved data. | **[CI]** |
| `Aethervale.Phase19C.SavedServersCap` | Saving up to 5 servers works; a 6th is refused or handled as defined; delete removes one; reload keeps the list and order. | **[CI]** |
| `Aethervale.Phase19C.NoPasswordPersisted` | After a login/save cycle against a temp config dir, no written file contains the test password. | **[CI]** (plus the **[Mac]** grep above on real files) |
| Perf captures, Epic visual parity, blur while moving, audio sliders, display-mode confirm | Visual/Metal/audio behavior | **[Mac]** only |

## Regression (every M19 PR)

- [ ] **[CI]** `End-to-end server + QA suite` runs `--suite all` and stays green. Last known result: **28/28** passed.
- [ ] **[CI]** `--suite m18_social_crafting` passes, and `--suite m17_living_world` passes:
  ```bash
  cargo run --manifest-path qa/Cargo.toml -- --addr 127.0.0.1:7777 --suite m18_social_crafting
  cargo run --manifest-path qa/Cargo.toml -- --addr 127.0.0.1:7777 --suite m17_living_world
  cargo run --manifest-path qa/Cargo.toml -- --addr 127.0.0.1:7777 --suite all
  ```
- [ ] **[CI]** Existing UE automation tests stay green, including `Aethervale.Phase18.SocialAndCrafting`, `Aethervale.Phase17B.ProtocolV8WorldObjectsAndSit`, `Aethervale.Phase17C.PartyUiAndPatrolWalk`, `Aethervale.Phase14B.PropGrounding`, `Aethervale.UI.HudLayoutPersistenceAndClamping`, and `Aethervale.Phase14C.AudioSettings`.
- [ ] **[Mac]** Sitting on a **Camp Stool** (`[F]` and `/sit`) still seats the character correctly and cancels cleanly on movement (PR #136 fix).
- [ ] **[Mac]** Props stay grounded: Megascans boulders and world objects show no floating (the -6 cm embed from PR #136), on every preset including Low.
- [ ] **[Mac]** `O` still opens the Social window (Friends/Guild tabs), and `[F]` at an Alchemy Table or Forge still opens the crafting window.
- [ ] **[Mac]** Whispers, guild chat, party frames, chat, bags, minimap, and world map still work, and dragged HUD frames keep their positions across relaunch (until Reset UI layout is used).
- [ ] **[CI]** `python3 scripts/check_fab_leakage.py` stays clean, and no `GameUserSettings.ini` or other per-machine settings file is committed.

## Automated Verification Commands

```bash
# 1. Rust server unit tests (unchanged in M19; must stay green)
cargo test --manifest-path server/Cargo.toml

# 2. Rust QA harness unit & Protocol v9 wire tests
cargo test --manifest-path qa/Cargo.toml

# 3. Full live E2E server + multi-client QA harness suite
cargo run --manifest-path qa/Cargo.toml -- --addr 127.0.0.1:7777 --suite all

# 4. UE core C++ & Python checks + Fab leakage guard
python3 scripts/test_fab_pipeline.py
python3 scripts/check_fab_leakage.py

# 5. Protocol / DB unchanged check against the M19 baseline
git diff 4cb0c66...HEAD -- server/ protocol/ qa/
grep -rn 'PROTOCOL_VERSION' server/src/protocol/mod.rs client-ue/Source/AethervaleCore/Public/ProtocolV5.h qa/src/protocol.rs
```

## Phase Sign-Off Gates

- [ ] **Phase 19A Gate (Measure & Fix Frame Rate):** Baseline captured on Brent's Mac per the procedure above and recorded in `docs/PERF-BASELINE-M19.md`; Low/Medium/High/Epic presets, clamped Medium Mac default, frame cap, VSync, dynamic resolution, `F11` overlay, per-preset foliage/wind/shadow/Lumen/VSM tuning, URO for far actors, PSO pre-warm, motion blur off by default, AA choice and sharpening; after captures recorded next to the baseline; Epic visual parity confirmed; Protocol v9 / SQLite v5 unchanged; proposed 19A automation tests in CI; M17/M18 E2E green; 5/5 CI green.
- [ ] **Phase 19B Gate (Settings Panel Expansion):** Tabbed `F10` Settings (Graphics / Sound / Interface), Apply/Revert and 15 s display confirm, persistence across restart, Reset UI layout with confirm, no keybind conflicts; settings persistence and UI reset automation in CI; regressions green; 5/5 CI green.
- [ ] **Phase 19C Gate (Login Quality of Life):** Enter submits login, Tab order fixed, last host/port/email remembered, saved servers capped at 5, no password on disk (grep verified on Brent's Mac); login automation in CI; full regression pass; 5/5 CI green; Brent's MacBook Pro playtest and sign-off.

## Brent's End-of-Milestone Playtest Script ([Mac])

1. Start from a clean config (back up, then move aside `GameUserSettings.ini`) and launch. Confirm the preset defaults to **Medium**.
2. Press `F11` and check the FPS overlay. At `Z1-HUB`, `Z2-HUB`, and `Z2-FOREST`, capture the after numbers for Low, Medium, High, and Epic using the procedure above.
3. On Medium, run and turn the camera at each spot. Confirm the image stays sharp. Try TAA, FXAA, and Off, and move the sharpening slider.
4. Switch to **Epic** and compare screenshots at the three spots with the baseline "today" screenshots.
5. Press `F10`. Go through the Graphics, Sound, and Interface tabs, change several options, quit, relaunch, and confirm they were kept.
6. Drag several HUD frames, then use **Reset UI layout**: cancel once (nothing moves), then confirm (everything returns to default).
7. Press `O` (Social), `F` at a crafting station, `F10`, and `F11`, and confirm each opens only its own window. Sit on a Camp Stool and check that props are grounded.
8. At login, type email and password and press **Enter**. Quit and relaunch, and confirm host, port, and email are remembered.
9. Save servers until there are 5, try a 6th, delete one, and relaunch to confirm the list.
10. Quit and run the password grep. Confirm the test password is nowhere on disk.
11. Sign off, or list what failed.
