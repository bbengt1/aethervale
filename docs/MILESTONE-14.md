# Milestone 14: World Expansion & Atmosphere

- **Status:** Complete (signed off by Brent on 2026-12-27 on `main` @ `f02e266`, including live Central Time server clock [#107] and audio voice persistence [#109])
- **Prerequisite:** Milestone 13 complete (`main` @ `271d78c`)
- **Architecture:** [ADR-0015](ADR-0015-world-expansion-and-atmosphere.md)
- **Protocol / Server:** Protocol bump to **`protocol_version = 7`** (v0.7); SQLite `user_version = 4` unchanged

## Overview & Goals

Expand Aethervale from a single static-twilight starter valley into a multi-zone living world with atmosphere and sound:
1. **Zone 2 (*Ashenwood Hollow*) & Authoritative Zone Portals** — a distinct second playable biome with its own terrain heightmap, friendly sanctuary NPCs, quests, vendor, level 3–5 mobs, and seamless bidirectional portal travel from Zone 1.
2. **Synchronized Dynamic Day/Night Cycle** — server-authoritative world time driving continuous dawn/day/dusk/night lighting, sky, volumetric fog, and nighttime campfires/torches/portals.
3. **Audio, Music & SFX** — zone- and time-aware ambient/music crossfades plus locomotion, combat, quest, loot, portal, and UI sound effects with persistent volume controls.

## Phased Delivery Plan

### Phase 14A — Protocol v0.7, Multi-Zone Rust Server & Zone 2 Terrain/Content
- Update `protocol/messages.md` to v0.7 (`protocol_version = 7`): add `PortalUse`, `ZoneTransfer`, `WorldTimeSync`, and Zone 2 constants/roster.
- Author deterministic Zone 2 terrain (`protocol/terrain/zone_2.json`, `zone_2_heightmap.r16`, `zone_2_tiles.json`) using the shared ADR-0004 heightmap & tile-manifest pipeline.
- Refactor `server/src/zone/` into a multi-zone `ZoneManager` hosting Zone 1 and Zone 2 on the 20 Hz tick loop with strict per-zone broadcast isolation, bidirectional portal validation (`portal_z1_to_z2`, `portal_z2_to_z1`), zone-local respawn, and `world_time_hours` ticking (`--day-length-secs`, `--start-time-hours`).
- Populate Zone 2 (*Ashenwood Hollow*): *Ranger Lyra* (2 quests), *Quartermaster Bram* (vendor), and L3–L5 mobs (*Ashen Stalker*, *Mossback Golem*, *Hollow Ravager* mini-boss).
- Update Rust QA harness (`qa/`) to v0.7 with E2E tests covering portal transfer both ways, zone broadcast isolation, Zone 2 combat/quests/vendor, persistence of `zone_id = 2` across relogin, and `WorldTimeSync`.

### Phase 14B — UE 5.9 Client Multi-Zone, Portal UX & Dynamic Day/Night Cycle
- Update `AethervaleCore` & `AethervaleClient` networking to `protocol_version = 7` (`PortalUse`, `ZoneTransfer`, `WorldTimeSync`).
- Support runtime zone swapping on `ZoneTransfer`: cleanly despawn old remote actors/loot/props, load Zone 1 or Zone 2 terrain/water/props/biome materials, update `SAethervaleMinimap` and `SAethervaleWorldMap` landmarks & portal icons, and show a brief zone-title banner (*"Entering Ashenwood Hollow"*).
- Add glowing 3D Runestone Portal actors in Zone 1 and Zone 2 with `[E]` interact prompt (and interactable portal nameplate).
- Wire `WorldTimeSync` into `AAethervaleAtmosphereActor` for smooth 24-hour dawn/day/dusk/night progression, per-zone biome lighting tints, nighttime campfire/lantern/portal light ramp + flicker, and a compact `HH:MM` + phase clock badge on the minimap.
- Add headless UE 5.9 automation tests for Zone 2 heightmap sampling, `ZoneTransfer` state cleanup, 24-hour `EvaluateTimeOfDayPreset` curve continuity, nighttime light curve math, and minimap clock formatting.

### Phase 14C — Audio, Music & SFX (`UAethervaleAudioSubsystem`)
- Build `UAethervaleAudioSubsystem` with Master / Music / SFX / Ambient volume buses, `AethervaleAudioSettings.json` persistence, `/mute` and `/volume` commands, and muting in F10 → Sound → **Mute All Sound** (replacing the former compact HUD mute toggle).
- Implement zone-aware & dawn/dusk music/ambient crossfades (1.5–2.0 s) and SFX hooks for footsteps, melee/spell combat, level-up, loot pickup, quest accept/turn-in, vendor buy/sell, portal activation, and UI clicks.
- Source and package open-license (**CC0 / MIT / CC-BY 4.0**) audio assets into an external GitHub Release archive (`assets-audio-v1` in `client-ue/Content/asset_manifest.json`, documented in `THIRD_PARTY_LICENSES.md`), with graceful no-op fallback when assets aren't downloaded on headless CI.
- Add headless UE 5.9 automation tests covering audio settings JSON round-trip, bus volume clamping/mute state, zone/time track selection, and null-safe headless playback.

## Explicit Non-Goals / Out of Scope

- Interactive world props (`/sit` chairs, doors, harvest nodes), server-side NPC patrols, or player parties/groups (tracked for Milestone 15 in `docs/ROADMAP.md`).
- Voice chat, spatial VoIP, or custom DAW-composed proprietary music (all audio remains CC0/MIT/CC-BY 4.0).
- Dynamic weather storms (rain/snow particles) or Zone 3+ (can build on Milestone 14's biome/atmosphere hooks later).
- SQLite schema migration beyond `user_version = 4` (`characters.zone_id` is already persisted).

## Acceptance Criteria

Milestone 14 is done when all of the following are true:

1. **Protocol v0.7 & Clean Negotiation:** `protocol_version = 7` is locked in `protocol/messages.md` with `PortalUse`, `ZoneTransfer`, and `WorldTimeSync`; mismatched clients receive `HelloReject { "supported_version": 7 }`.
2. **Zone 2 Terrain & Determinism:** `protocol/terrain/zone_2.json`, `zone_2_heightmap.r16`, and `zone_2_tiles.json` pass `validate_tile_manifest.py` and match byte-for-byte between Rust server and UE 5.9 `HeightmapSampler`.
3. **Authoritative Bidirectional Portals:** Players can travel Zone 1 -> Zone 2 and Zone 2 -> Zone 1 via `[E]` at each Runestone Portal; out-of-range, dead, and cooldown-spam requests are rejected server-side; arrival never triggers a bounce loop.
4. **Strict Zone Isolation:** Players in Zone 1 never receive Zone 2 entity spawns, snapshots, combat events, loot, emotes, or zone chat (and vice versa).
5. **Zone 2 Content & Persistence:** Zone 2 hosts *Ranger Lyra* (2 working quests), *Quartermaster Bram* (working vendor), and L3–L5 hostile mobs (*Ashen Stalker*, *Mossback Golem*, *Hollow Ravager*) with loot/XP; logging out in Zone 2 and logging back in spawns the character back in Zone 2 (`SQLite user_version = 4` unchanged).
6. **Zone-Local Respawn:** Dying in Zone 2 respawns the player at Zone 2's sanctuary pad with full HP/resource after 5 s.
7. **Client Seamless Zone Swap:** `ZoneTransfer` cleanly swaps terrain, water, props, biome visuals, minimap, and `M` world map with zero ghost actors from the prior zone and displays the new zone banner.
8. **Synchronized Day/Night Cycle:** Server ticks `world_time_hours` and broadcasts `WorldTimeSync`; all connected clients observe synchronized dawn, day, dusk, and night lighting transitions via `AAethervaleAtmosphereActor`, with a minimap `HH:MM` + phase indicator.
9. **Nighttime Practical Lights:** Campfires, lanterns, torches, and Runestone Portals smoothly illuminate at dusk/night and dim at midday without hurting frame rate.
10. **Audio, Music & SFX:** Zone- and time-aware ambient/music crossfades plus combat, footstep (recorded variants `client-ue/Content/Footsteps/sfx_footstep_01..06.wav`), quest, loot, vendor, portal, and UI SFX play cleanly on macOS; Master/Music/SFX/Ambient volumes and `/mute` persist across restarts in `AethervaleAudioSettings.json`.
11. **Headless Automation & E2E Tests:** Rust server tests, Rust QA harness + live E2E multi-zone scenarios, and UE 5.9 headless automation tests (including null-safe audio and 24-hour atmosphere math) all pass on CI without GPU or external asset packs.
12. **CI, Binary Budget & License Audit:** All 5/5 CI checks green on every PR; committed binaries under `client-ue/Content` stay `< 50 MB`; all audio assets are CC0/MIT/CC-BY 4.0 in `THIRD_PARTY_LICENSES.md` via `assets-audio-v1`.
13. **M-Series macOS Performance:** Both Zone 1 and Zone 2 sustain `>= 60 FPS` on M-series macOS (Metal) across midday and nighttime lighting with active audio.
14. **Live Playtest (Brent):** Brent verifies Zone 1 <-> Zone 2 portal travel, Zone 2 combat/quests/vendor, day/night cycle + nighttime lights, and music/SFX live on M-series macOS against the Rust server.

## Work Breakdown by Role

### Architect
- Author `docs/ADR-0015-world-expansion-and-atmosphere.md`, `docs/MILESTONE-14.md`, and update `docs/ROADMAP.md`.
- Lock `protocol/messages.md` v0.7 additions and review Server, Client, and QA PRs before merging only once all CI checks pass and QA signs off.

### Server Dev
- Implement Phase 14A: `protocol_version = 7`, `ZoneManager` (Zone 1 + Zone 2), `protocol/terrain/zone_2.*`, `PortalUse`/`ZoneTransfer`/`WorldTimeSync`, Zone 2 NPCs/mobs/quests/vendor, and Rust server unit/integration tests.

### Client Dev
- Implement Phases 14B & 14C: UE 5.9 v0.7 client protocol, runtime Zone 1 <-> Zone 2 swap (terrain/props/minimap/world map/portal actor), live `WorldTimeSync` day/night cycle + nighttime lights + minimap clock, `UAethervaleAudioSubsystem` + `assets-audio-v1` (CC0/CC-BY 4.0), and headless UE 5.9 automation tests.

### QA
- Author `docs/QA-MILESTONE-14-CHECKLIST.md`.
- Extend Rust QA harness (`qa/`) to v0.7 with multi-zone E2E tests (portal transitions, zone isolation, Zone 2 quests/combat/persistence, `WorldTimeSync`) and verify all 14 acceptance criteria across Phases 14A–14C.
