# Milestone 19 Performance Baseline & Results

- **Status:** pending Brent's Mac capture
- **Spec:** [ADR-0020](ADR-0020-mac-performance-and-game-feel.md), [MILESTONE-19](MILESTONE-19.md)
- **Procedure source:** the *Performance Capture Procedure* in `docs/QA-MILESTONE-19-CHECKLIST.md` (PR #144).

No measurements or screenshots have been taken yet. Every results cell below is intentionally empty.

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

1. **Setup.** Build the client and bind Fab assets as usual. Plug in power and turn Low Power Mode off. Use the same launch mode (PIE or Standalone) and window size throughout.
2. **Baseline.** Capture on `main` @ `4cb0c66` ("today's look") with editor scalability on Epic, before moving to the M19 build.
3. Open the console and turn on `stat fps`, `stat unit`, and `stat gpu`.
4. **Warm-up.** Wait at least **10 s** after arriving at the spot, or after changing preset, before measuring. Note separately whether the first zone load hitched.
5. **Stationary sample.** Stand still for **30 s** and record the values at the end of the window, or the average over it if the overlay shows one. State which method was used below.
6. **Moving sample.** Run forward and turn the camera for **30 s** at the same spot and record the same fields.
7. **Repeat.** Take each sample **twice**. If the two runs differ by more than about 10%, take a third and record all runs.
8. **Reference screenshots.** During the baseline, take a screenshot at each spot with the stat overlays off.
9. **After.** Repeat steps 3-7 on the M19 build for Epic, Medium, Low, and High (`/gfx epic`, `/gfx medium`, `/gfx low`, `/gfx high`). `F11` toggles the FPS overlay, which also shows the current screen percentage.
   - For the Epic comparison, match the baseline's frame cap, VSync, and dynamic resolution. The pre-M19 engine defaults were no cap and VSync off: `/gfx cap unlimited`, `/gfx vsync off`, `/gfx dynres off`.
   - Selecting a preset resets dynamic resolution to that preset's default, so set `/gfx dynres` after choosing the preset.

| Session detail | Value |
|---|---|
| Character used | |
| Launch mode (PIE / Standalone) | |
| Sampling method (end of window / average) | |

## Results

Status: **pending Brent's Mac capture**.

Record the window/output resolution and the screen percentage actually rendered. With dynamic resolution on, record the percentage it settled at. `stat gpu` top passes are optional but recommended.

### Baseline: today's look (`4cb0c66`)

| Spot ID | Sample | Run | Commit SHA | Date/time | Position | Cam yaw/pitch/zoom | Time of day | Preset | Resolution | Screen % | Dynamic res | Frame cap | VSync | FPS | Frame ms | Game ms | Draw ms | GPU ms | RHIT ms | Top `stat gpu` passes | Mac model/chip | macOS | Power state |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `Z1-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |

### Epic

| Spot ID | Sample | Run | Commit SHA | Date/time | Position | Cam yaw/pitch/zoom | Time of day | Preset | Resolution | Screen % | Dynamic res | Frame cap | VSync | FPS | Frame ms | Game ms | Draw ms | GPU ms | RHIT ms | Top `stat gpu` passes | Mac model/chip | macOS | Power state |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `Z1-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |

### Medium

| Spot ID | Sample | Run | Commit SHA | Date/time | Position | Cam yaw/pitch/zoom | Time of day | Preset | Resolution | Screen % | Dynamic res | Frame cap | VSync | FPS | Frame ms | Game ms | Draw ms | GPU ms | RHIT ms | Top `stat gpu` passes | Mac model/chip | macOS | Power state |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `Z1-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |

### Low

| Spot ID | Sample | Run | Commit SHA | Date/time | Position | Cam yaw/pitch/zoom | Time of day | Preset | Resolution | Screen % | Dynamic res | Frame cap | VSync | FPS | Frame ms | Game ms | Draw ms | GPU ms | RHIT ms | Top `stat gpu` passes | Mac model/chip | macOS | Power state |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `Z1-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |

### High

| Spot ID | Sample | Run | Commit SHA | Date/time | Position | Cam yaw/pitch/zoom | Time of day | Preset | Resolution | Screen % | Dynamic res | Frame cap | VSync | FPS | Frame ms | Game ms | Draw ms | GPU ms | RHIT ms | Top `stat gpu` passes | Mac model/chip | macOS | Power state |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| `Z1-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z1-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-HUB` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Stationary | 2 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 1 | | | | | | | | | | | | | | | | | | | | | |
| `Z2-FOREST` | Moving | 2 | | | | | | | | | | | | | | | | | | | | | |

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

## Comparison rules

- Compare **like with like**: same spot, same preset, same resolution, same frame cap/VSync, same dynamic-resolution state. The baseline "today's look" is the reference for **Epic**.
- **Epic:** must match the baseline within capture noise (the spread between the repeated baseline runs). It is not expected to get faster, and must not get slower or look different.
- **Medium:** passes only if frame time is <= 16.7 ms (steady 60 FPS) at every spot, stationary, at 1080p-class render resolution. Report the change from baseline as well.
- **Low:** passes only if it holds 60 FPS (<= 16.7 ms) at every spot.
- **High:** no FPS target. Record it for information and compare it against the baseline only.
- Note any 60 FPS result that dynamic resolution reached by dropping well below the preset's screen percentage.
- Game, Draw, GPU, and RHIT times explain where time went. They are not pass/fail numbers.

## Epic visual parity screenshots

Status: **pending Brent's Mac capture**.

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
| Screen percentage | 50% | 67% | 75% | Pre-M19 (engine auto) |
| Dynamic resolution default | On | On | Off | Off |
| Animation beyond 40 m | 10 Hz | 15 Hz | 20 Hz | Full rate |

Defaults shared by all presets: 60 FPS cap, VSync on, TSR, motion blur off, sharpening 0.5. Hardware ray tracing is off on macOS in every preset.

## Controls

Use the Graphics section of the `F10` Settings panel, or type `/gfx` in chat for the command list. Settings are saved in `GameUserSettings.ini`.
