# Milestone 19 Performance Baseline & Results

- **Status:** optional/deferred
- **Spec:** [ADR-0020](ADR-0020-mac-performance-and-game-feel.md), [MILESTONE-19](MILESTONE-19.md)
- **Procedure source:** the *Performance Capture Procedure* in `docs/QA-MILESTONE-19-CHECKLIST.md` (PR #144).

No measurements or screenshots have been taken yet. Every results cell below is intentionally empty.

> **Closeout note (Dec 29, 2026):** Brent signed off on Milestone 19 based on playtest feel. Formal performance captures and Epic parity screenshots are optional/deferred and do not block closeout.

## Fixed capture spots

Pin each spot once, during the baseline capture, and reuse it for every later capture. The suggested position is only a starting point, given as HUD `Pos` (x, z) in meters.

| ID | Spot | Viewpoint | Suggested start (x, z) | Pinned position | Camera yaw | Camera pitch | Zoom distance | Time of day |
|---|---|---|---|---|---|---|---|---|
| `Z1-HUB` | Zone 1 Sanctuary hub | Standing in the hub, camera facing the densest cluster of props/foliage and NPCs | (0, 0) | | | | | |
| `Z2-HUB` | Zone 2 Outpost hub | Standing in the outpost, camera facing the hub structures and foliage | (0, 0) | | | | | |
| `Z2-FOREST` | Densest Zone 2 forest | The densest Nanite foliage/canopy area, camera looking into the trees | (-45, 40) | | | | | |

(-45, 40) has the most canopy trees within 20 m in the deterministic `BiomeScatter` layout for Zone 2.

- Before and after captures must use the **same spot, position, camera angle, zoom, and time of day**. A capture from a different viewpoint is not comparable and must be redone.
- Use the same character and the same server (local `127.0.0.1:7777`) for before and after, with no other players moving in view if possible.
- On the M19 build, `/gfx spot` prints the position, camera yaw/pitch, zoom, and time of day. The pre-M19 build `4cb0c66` has no such command: record the HUD position and clock there, keep the default camera zoom and pitch, and use the reference screenshot to line the view up again.

## Capture procedure

1. **Setup.** Build the client and bind Fab assets as usual. Plug in power and turn Low Power Mode off. Use the same launch mode (PIE or Standalone) throughout, at a 1920x1080 window/output resolution (or the nearest native-scaled mode).
2. **Baseline.** Capture on `main` @ `4cb0c66` ("today's look") with editor scalability on Epic, before moving to the M19 build.
3. Open the console and turn on `stat fps`, `stat unit`, and `stat gpu`.
4. **Warm-up.** Wait at least **10 s** after arriving at the spot, or after changing preset, before measuring. Note separately whether the first zone load hitched.
5. **Stationary sample.** Stand still for **30 s**. On the M19 build, start the window with `/gfx capture`, which reports average FPS, 1% low, p99 and worst frame time. `4cb0c66` has no such command, so use `csvprofile start` / `csvprofile stop` there. Record the `stat unit` values at the end of the window, or their average if available, and state which below.
6. **Moving sample.** Run forward and turn the camera for **30 s** at the same spot and record the same fields.
7. **Repeat.** Take each sample **twice**. If the two runs differ by more than about 10%, take a third and record all runs.
8. **Reference screenshots.** During the baseline, take a screenshot at each spot with the stat overlays off.
9. **After.** Repeat steps 3-7 on the M19 build for Epic, Medium, Low, and High (`/gfx epic`, `/gfx medium`, `/gfx low`, `/gfx high`). `F11` toggles the FPS overlay, which also shows the current screen percentage.
   - **Pass/fail captures (Medium and Low) run with the frame cap on Unlimited and VSync off.** After selecting the preset, type `/gfx cap unlimited` and `/gfx vsync off`. Leave dynamic resolution at the preset's default; with no cap it still targets the 60 FPS frame budget. Re-apply both commands after every preset change.
   - For the Epic comparison, match the baseline's frame cap, VSync, and dynamic resolution. The pre-M19 engine defaults were no cap and VSync off: `/gfx cap unlimited`, `/gfx vsync off`, `/gfx dynres off`.
   - Selecting a preset resets every individual graphics setting to its default, so choose the preset first. Changing a single setting afterwards relabels it Custom; in that case record the base preset and what was changed (for example "Medium, uncapped" or "Epic, uncapped").
10. **Low traversal run.** After both zones have been loaded once, go back to `Z1-HUB` on Low with the frame cap on Unlimited and VSync off, type `/gfx capture run`, run through the portal at (58, -52) to `Z2-HUB` without stopping, then type `/gfx capture stop`. Do this twice.
11. **Back to normal play.** Normal play keeps the default 60 FPS cap. When the captures are done, select your usual preset again (for example `/gfx medium`), which restores the 60 FPS cap and VSync on.

| Session detail | Value |
|---|---|
| Character used | |
| Launch mode (PIE / Standalone) | |
| Sampling method (end of window / average) | |

## Results

Status: **optional/deferred** (Milestone 19 signed off by Brent on playtest feel, Dec 29, 2026).

Record the window/output resolution and the screen percentage actually rendered. With dynamic resolution on, record the percentage it settled at. `stat gpu` top passes are optional but recommended.

### Baseline: today's look (`4cb0c66`)

| Spot ID | Sample | Run | Commit SHA | Date/time | Position | Cam yaw/pitch/zoom | Time of day | Preset | Resolution | Screen % | Dynamic res | Frame cap | VSync | Avg FPS | 1% low FPS | p99 ms | Frame ms | Game ms | Draw ms | GPU ms | RHIT ms | Top `stat gpu` passes | Mac model/chip | macOS | Power state |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `Z1-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |

### Epic

| Spot ID | Sample | Run | Commit SHA | Date/time | Position | Cam yaw/pitch/zoom | Time of day | Preset | Resolution | Screen % | Dynamic res | Frame cap | VSync | Avg FPS | 1% low FPS | p99 ms | Frame ms | Game ms | Draw ms | GPU ms | RHIT ms | Top `stat gpu` passes | Mac model/chip | macOS | Power state |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `Z1-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |

### Medium

| Spot ID | Sample | Run | Commit SHA | Date/time | Position | Cam yaw/pitch/zoom | Time of day | Preset | Resolution | Screen % | Dynamic res | Frame cap | VSync | Avg FPS | 1% low FPS | p99 ms | Frame ms | Game ms | Draw ms | GPU ms | RHIT ms | Top `stat gpu` passes | Mac model/chip | macOS | Power state |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `Z1-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |

### Low

| Spot ID | Sample | Run | Commit SHA | Date/time | Position | Cam yaw/pitch/zoom | Time of day | Preset | Resolution | Screen % | Dynamic res | Frame cap | VSync | Avg FPS | 1% low FPS | p99 ms | Frame ms | Game ms | Draw ms | GPU ms | RHIT ms | Top `stat gpu` passes | Mac model/chip | macOS | Power state |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `Z1-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |

### High

| Spot ID | Sample | Run | Commit SHA | Date/time | Position | Cam yaw/pitch/zoom | Time of day | Preset | Resolution | Screen % | Dynamic res | Frame cap | VSync | Avg FPS | 1% low FPS | p99 ms | Frame ms | Game ms | Draw ms | GPU ms | RHIT ms | Top `stat gpu` passes | Mac model/chip | macOS | Power state |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `Z1-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | | | |

### Before/after comparison

| Spot ID | Preset | Sample | Baseline FPS | After FPS | Change | Baseline frame ms | After frame ms | Pass/fail |
|---|---|---|---|---|---|---|---|---|
| `Z1-HUB` | Epic | Stationary | | | | | | |
| `Z1-HUB` | Epic | Moving | | | | | | |
| `Z1-HUB` | Medium | Stationary | | | | | | |
| `Z1-HUB` | Medium | Moving | | | | | | |
| `Z1-HUB` | Low | Stationary | | | | | | |
| `Z1-HUB` | Low | Moving | | | | | | |
| `Z1-HUB` | High | Stationary | | | | | | |
| `Z1-HUB` | High | Moving | | | | | | |
| `Z2-HUB` | Epic | Stationary | | | | | | |
| `Z2-HUB` | Epic | Moving | | | | | | |
| `Z2-HUB` | Medium | Stationary | | | | | | |
| `Z2-HUB` | Medium | Moving | | | | | | |
| `Z2-HUB` | Low | Stationary | | | | | | |
| `Z2-HUB` | Low | Moving | | | | | | |
| `Z2-HUB` | High | Stationary | | | | | | |
| `Z2-HUB` | High | Moving | | | | | | |
| `Z2-FOREST` | Epic | Stationary | | | | | | |
| `Z2-FOREST` | Epic | Moving | | | | | | |
| `Z2-FOREST` | Medium | Stationary | | | | | | |
| `Z2-FOREST` | Medium | Moving | | | | | | |
| `Z2-FOREST` | Low | Stationary | | | | | | |
| `Z2-FOREST` | Low | Moving | | | | | | |
| `Z2-FOREST` | High | Stationary | | | | | | |
| `Z2-FOREST` | High | Moving | | | | | | |

### First zone load (PSO pre-warm check)

| Build | First-load time | Hitched on first load? | Mid-play first-time hitches? |
|---|---|---|---|
| Baseline (`4cb0c66`) | | | |
| M19 | | | |

### Low: continuous traversal run

| Run | Commit SHA | Date/time | Resolution | Screen % | Dynamic res | Frame cap | VSync | Avg FPS | 1% low FPS | p99 ms | Worst frame ms | Hitches > 100 ms | Mac model/chip | Pass/fail |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 1 | | | | | | | | | | | | | | |
| 2 | | | | | | | | | | | | | | |

## Comparison rules

These follow the *Spec Clarifications* in [MILESTONE-19](MILESTONE-19.md) and take precedence over the earlier defaults in the QA checklist.

- **Steady 60 FPS:** in each 30 s sample, stationary and moving, average >= 60 FPS **and** 1% low >= 50 FPS (p99 frame time <= 20 ms).
- **Uncapped measurement, no tolerance:** pass/fail captures are taken with the frame cap on Unlimited and VSync off. The thresholds above apply exactly as written, with no tolerance added, so an average of 59.8 FPS fails.
- **1080p-class:** a 1920x1080 window/output resolution, or the nearest native-scaled mode. Each preset's screen percentage sets the render resolution, plus dynamic resolution where it is on.
- **Medium:** passes only if every stationary and moving sample at all three spots meets steady 60 FPS. Report the change from baseline as well.
- **Low:** passes only if it meets steady 60 FPS "everywhere": all three spots plus a continuous run from the Zone 1 hub through the portal to the Zone 2 hub, with no hitch over 100 ms after the first load.
- **High:** non-gating reference target of average >= 45 FPS in the moving samples.
- **Epic:** must match the baseline within capture noise (the spread between the repeated baseline runs). It is not expected to get faster, and must not get slower or look different.
- Compare **like with like**: same spot, same preset, same resolution, same frame cap/VSync, same dynamic-resolution state. The baseline "today's look" is the reference for **Epic**.
- Note any 60 FPS result that dynamic resolution reached by dropping well below the preset's screen percentage.
- Game, Draw, GPU, and RHIT times explain where time went. They are not pass/fail numbers.

## Epic visual parity screenshots

Status: **optional/deferred** (Milestone 19 signed off by Brent on playtest feel, Dec 29, 2026).

Take the baseline screenshots on `main` @ `4cb0c66` alongside the baseline numbers, then repeat on the M19 build at Epic with the same position, camera, and time of day. Compare side by side: lighting/GI, reflections, shadows, foliage density and wind, draw distance, and sharpness must look the same.

Motion blur and sharpening are independent of the preset. To match the pre-M19 image exactly, use `/gfx epic`, `/gfx aa tsr`, `/gfx blur 0.5`, and `/gfx sharpen 0` for the parity shots.

| Spot ID | Baseline screenshot (`4cb0c66`) | M19 Epic screenshot | Lighting/GI | Reflections | Shadows | Foliage & wind | Draw distance | Sharpness | Match? |
|---|---|---|---|---|---|---|---|---|---|
| `Z1-HUB` | | | | | | | | | |
| `Z2-HUB` | | | | | | | | | |
| `Z2-FOREST` | | | | | | | | | |

## Preset reference

Defined in `client-ue/Source/AethervaleCore/Public/GraphicsPresets.h`. These are starting targets to be tuned against the captures above.

| Setting | Low | Medium (Mac default) | High | Epic |
|---|---|---|---|---|
| Global illumination | SSGI | Lumen, reduced detail | Lumen, medium quality | Pre-M19 (Lumen) |
| Reflections | SSR | SSR | Lumen | Pre-M19 (Lumen) |
| Shadows | CSM, 40 m | VSM, 1 ray, 1024 pages | VSM, 2 rays, 2048 pages | Pre-M19 (VSM, 4 rays) |
| Foliage density | 40% | 70% | 100% | 100% |
| Groundcover cull | 25 m | 35 m | 45 m | 45 m |
| Other cull distances | 60% | 80% | 100% | 100% |
| Wind cutoff | 15 m | 25 m | 35 m | Pre-M19 (35-45 m) |
| Screen percentage | 50% | 75% | 75% | Pre-M19 (engine auto) |
| Dynamic resolution default | On | On | Off | Off |
| Animation beyond 40 m | 10 Hz | 15 Hz | 20 Hz | Full rate |

Defaults shared by all presets: 60 FPS cap, VSync on, TSR, motion blur off, sharpening 0.5. On macOS the first-launch benchmark picks only Low or Medium; High and Epic are manual-only. Hardware ray tracing is off on macOS in every preset.

## Controls

Use the Graphics tab of the `F10` Settings window, or type `/gfx` in chat for the command list. Settings are saved in `GameUserSettings.ini`.
