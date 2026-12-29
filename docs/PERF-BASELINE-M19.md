# Milestone 19 Performance Baseline & Results

- **Status:** pending Brent's Mac capture
- **Spec:** [ADR-0020](ADR-0020-mac-performance-and-game-feel.md), [MILESTONE-19](MILESTONE-19.md)
- **Target:** M-series macOS (Brent's M5 Pro), Metal. Medium holds a steady 60 FPS (frame time <= 16.7 ms) at every spot; Low holds 60 FPS everywhere.

No measurements have been taken yet. Every results cell below is intentionally empty.

## Test environment (fill in at capture)

| Field | Value |
|---|---|
| Date | |
| Mac model / chip / memory | |
| macOS version | |
| UE 5.9 version | |
| Launch mode (PIE / Standalone) | |
| Window resolution | |
| Fab assets bound (yes/no) | |
| Power (plugged in / battery) | |

## Fixed capture spots

Coordinates are the `Pos (x, y, z)` values shown in the HUD status bar (wire meters).

| Spot | Zone | Position (x, z) | Facing |
|---|---|---|---|
| Zone 1 Sanctuary hub | 1 | (0, 0), the spawn pad | Toward Captain Aldric and Merchant Mara (negative z) |
| Zone 2 Outpost hub | 2 | (0, 0), the spawn pad | Toward Ranger Lyra and Quartermaster Bram (negative z) |
| Zone 2 forest (densest canopy) | 2 | (-45, 40) | Toward the outpost at (0, 0) |

The forest spot is the point with the most canopy trees within 20 m in the deterministic `BiomeScatter` layout for Zone 2.

## Capture procedure

1. Build the client and bind Fab assets as usual. Plug in power, close other heavy apps, and use the same launch mode and window size for every run.
2. **Baseline (before).** Preferred: run the pre-M19 commit `4cb0c66` with editor scalability on Epic. On an M19 build, approximate it with these chat commands:
   `/gfx epic`, `/gfx cap unlimited`, `/gfx vsync off`, `/gfx aa tsr`, `/gfx blur 0.5`, `/gfx sharpen 0`.
3. Open the console and run `stat fps`, `stat unit`, and `stat gpu`.
4. Stand at the spot, face the listed direction, and keep the default camera zoom and pitch. Note the in-game clock and reuse a similar time of day for later runs.
5. Wait about 15 seconds for shaders and streaming to settle, then record the readings and take a screenshot.
6. Repeat for all three spots.
7. **After.** On the M19 build run `/gfx blur 0`, `/gfx sharpen 0.5`, `/gfx cap 60`, `/gfx vsync on`, then capture `/gfx medium` and `/gfx low` at the same spots. Also capture Medium uncapped (`/gfx cap unlimited`, `/gfx vsync off`, `/gfx dynres off`) to show headroom. `F11` toggles the in-game FPS overlay.
8. Fill in the tables and replace `pending` with the capture date.

## Baseline: Epic (pre-M19 look)

| Spot | Config | FPS | Frame (ms) | Game (ms) | Draw (ms) | RHIT (ms) | GPU (ms) | Top 3 `stat gpu` passes | Status |
|---|---|---|---|---|---|---|---|---|---|
| Zone 1 Sanctuary | Epic (before) | | | | | | | | pending |
| Zone 2 Outpost | Epic (before) | | | | | | | | pending |
| Zone 2 forest | Epic (before) | | | | | | | | pending |

## After: Phase 19A presets

| Spot | Config | FPS | Frame (ms) | Game (ms) | Draw (ms) | RHIT (ms) | GPU (ms) | Top 3 `stat gpu` passes | Status |
|---|---|---|---|---|---|---|---|---|---|
| Zone 1 Sanctuary | Medium, cap 60 | | | | | | | | pending |
| Zone 1 Sanctuary | Medium, uncapped | | | | | | | | pending |
| Zone 1 Sanctuary | Low, cap 60 | | | | | | | | pending |
| Zone 2 Outpost | Medium, cap 60 | | | | | | | | pending |
| Zone 2 Outpost | Medium, uncapped | | | | | | | | pending |
| Zone 2 Outpost | Low, cap 60 | | | | | | | | pending |
| Zone 2 forest | Medium, cap 60 | | | | | | | | pending |
| Zone 2 forest | Medium, uncapped | | | | | | | | pending |
| Zone 2 forest | Low, cap 60 | | | | | | | | pending |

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
