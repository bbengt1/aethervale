# ADR-0020: Mac-First Performance, Visual Clarity & Settings (Milestone 19)

- **Status:** Accepted (approved by Brent 2026-12-29)
- **Date:** 2026-12-29
- **Owner:** Aethervale Architect
- **Protocol / DB:** `protocol_version = 9` (**unchanged**); SQLite `user_version = 5` (**unchanged**). Client-only milestone.

## Context

Brent's playtests on an M5 Pro MacBook Pro show:

1. **Frame rate is too low** for the amount of detail we render. Milestones 14–16 stacked expensive features on top of each other in `client-ue/Config/DefaultEngine.ini`: Lumen GI and Lumen reflections (`r.DynamicGlobalIlluminationMethod=1`, `r.ReflectionMethod=1`), Virtual Shadow Maps (`r.Shadow.Virtual.Enable=1`, 4 directional SMRT rays), Nanite with masked foliage materials (`r.Nanite.AllowMaskedMaterials=1`), mesh distance fields, volumetric atmosphere, and dense Megascans/ProcThreeTree foliage with wind (world position offset) out to 35–50 m.
2. **The picture gets blurry while moving.** Nothing in the project turns off UE's default motion blur, and Temporal Super Resolution (TSR) reconstructs from history, so a low or unsteady frame rate makes it smear and ghost during camera turns and running.
3. **Settings only has mouse sensitivity.** There are no graphics, audio, or UI reset options.
4. **Login needs a mouse click** — pressing Enter does nothing.
5. **Server host and port reset to `127.0.0.1:7777`** every launch.

## Decisions

### 1. Scalability presets built for Apple Silicon
- Drive all quality through `UGameUserSettings` scalability groups plus a small set of Aethervale-specific console variables, exposed as **Low / Medium / High / Epic** presets and a **Custom** state.
- **First-launch default on macOS is Medium**, not Epic, chosen via a one-time hardware benchmark (`RunHardwareBenchmark`) clamped to a Mac-safe ceiling. Brent can raise it manually.
- Preset contents (targets, tuned against `stat unit` / `stat gpu` captures in both hubs):
  - **Low:** Lumen off (screen-space GI + reflections), regular shadow maps instead of VSM, foliage density 40%, grass/groundcover cull 25 m, shadow distance 40 m, 50% screen percentage + TSR.
  - **Medium (Mac default):** Lumen software GI at reduced quality (`r.Lumen.*` scene detail / final gather lowered), screen-space reflections, VSM with 1 directional SMRT ray, foliage density 70%, groundcover cull 35 m, wind animation stops at 25 m, 75% screen percentage + TSR.
  - **High:** Lumen GI + Lumen reflections at medium quality, VSM 2 rays, foliage 100%, groundcover cull 45 m, 75% screen percentage.
  - **Epic:** today's look for scene detail.
    - **Note:** "Epic parity" means scene detail only. Epic keeps motion blur off and sharpening at 0.5.
- Hardware ray tracing stays **off** on Mac in every preset.

### 2. Frame pacing
- Frame rate cap setting: **30 / 60 / 120 / Unlimited** (default 60; 120 offered for ProMotion displays), plus a VSync toggle (default on) so frames come at an even pace.
- Optional **Dynamic Resolution** toggle (default on for Medium/Low) that lowers screen percentage when the GPU frame time exceeds the cap's budget.
- Add an in-game FPS / frame-time overlay toggle (`Show FPS` in Graphics settings, also `F11`) so Brent can measure before/after without opening the console.

### 3. Fixing blur while moving
- **Motion blur off by default** (`r.MotionBlurQuality=0`, plus the post-process volume amount set to 0), with a slider in Graphics settings for anyone who wants it.
- **Anti-aliasing choice:** TSR (default), TAA, FXAA, or Off. When the frame rate is low, TSR history is the main cause of smearing; FXAA gives a sharper (if more aliased) image.
- **Sharpening slider** (`r.Tonemapper.Sharpen`, default 0.5) to restore crispness when the screen percentage is below 100%.
- Camera smoothing from Milestone 11 stays, but its lag is checked so it never adds to perceived blur.

### 4. Mac-specific optimizations (client-only)
- Distance culling on every foliage/props HISM (`InstanceEndCullDistance` per preset) and stopping wind animation sooner (`WorldPositionOffsetDisableDistance` per preset).
- Cap Nanite masked foliage: on Low/Medium, swap far canopy to opaque impostor or lower-detail cards where the asset provides them.
- Lower the VSM page pool and Lumen scene detail on Medium/Low to reduce GPU memory pressure on unified memory.
- Turn off Lumen/VSM features in Low completely, so Low is guaranteed to run well on any M-series Mac (M1 and up).
- Shader pre-warm: run a pipeline state cache (PSO) gather during the first zone load so first-time hitches don't happen mid-play.
- Slower tick rates for things far away: remote characters and wildlife outside 40 m update animation at a lower rate (`URO`, update rate optimizations) and skip cloth/fur sim.
- Audio: limit concurrent ambient voices to cut CPU use.
- Investigate (not committed): Apple MetalFX upscaling if UE 5.9 exposes it on Mac; adopt in a follow-up if available.

### 5. Settings panel expansion
Tabbed WoW-style Settings window (still `F10`):
- **Graphics:** quality preset, resolution/window mode, screen percentage, frame rate cap, VSync, dynamic resolution, anti-aliasing method, motion blur, sharpening, view distance, foliage density, shadow quality, global illumination quality, Show FPS. `Apply` / `Revert` with a 15-second "Keep these settings?" confirm for display mode changes.
- **Sound:** Master, Music, Ambient, Effects, and UI volume sliders plus "Mute when game is in background", wired to the existing `UAethervaleAudioSubsystem` sound classes.
- **Interface:** mouse sensitivity (moved here), UI scale, and **Reset UI layout** (puts every draggable frame — unit, party, quest tracker, minimap, chat, bags, action bars — back to its default position, with a confirm dialog).
- All settings persist in `GameUserSettings.ini` (per-machine, never committed).

### 6. Login quality of life
- **Enter submits login** from the email or password field (`ETextCommit::OnEnter`); Tab moves between fields; Register keeps its own button.
- **Saved server connections:** remember the last host, port, and email in `GameUserSettings.ini`, plus a small dropdown of up to 5 saved servers (name, host, port) with Save / Delete.
- **Passwords are never saved to disk.** If an auto-login is wanted later, it should use a server-issued session token stored in the macOS Keychain, which is a separate decision.

## Consequences
- No protocol or database changes; the live server stays on `8c0076f`-era code.
- Epic preset keeps today's scene detail, so no scene detail is lost for anyone with a stronger GPU. Post-processing differs: motion blur is off and sharpening is 0.5.
- New UE automation tests cover preset application, settings persistence round-trips, UI layout reset, Enter-to-login, and saved-server persistence.
