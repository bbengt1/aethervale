# Milestone 14 QA Verification Checklist — World Expansion & Atmosphere

Mapped 1:1 to [docs/MILESTONE-14.md](MILESTONE-14.md) Acceptance Criteria (#1–#14) and [docs/ADR-0015-world-expansion-and-atmosphere.md](ADR-0015-world-expansion-and-atmosphere.md). Protocol bumps to **`protocol_version = 7`** (v0.7); SQLite `user_version = 4` remains **unchanged**.

## Acceptance Criteria Checks

- [ ] **AC #1 — Protocol v0.7 & Clean Negotiation:**
  - `protocol/messages.md` locks `protocol_version = 7` with `PortalUse` (C -> S), `ZoneTransfer` (S -> C), and `WorldTimeSync` (S -> C).
  - Clients presenting a mismatched protocol version receive `HelloReject { "supported_version": 7 }`.
- [ ] **AC #2 — Zone 2 Terrain & Determinism:**
  - `protocol/terrain/zone_2.json`, `protocol/terrain/zone_2_heightmap.r16`, and `protocol/terrain/zone_2_tiles.json` pass `python3 scripts/validate_tile_manifest.py`.
  - Rust server height sampling and UE 5.9 `aethervale::HeightmapSampler` match deterministically across Zone 2 (*Ashenwood Hollow*) coordinates.
- [ ] **AC #3 — Authoritative Bidirectional Portals:**
  - Zone 1 -> Zone 2 (`portal_z1_to_z2` at `(58.0, y, -52.0)` -> Zone 2 arrival `(-9.0, y, 9.0)`, `5.83 m` from `portal_z2_to_z1`) and Zone 2 -> Zone 1 (`portal_z2_to_z1` at `(-14.0, y, 12.0)` -> Zone 1 arrival `(54.0, y, -48.0)`, `5.66 m` from `portal_z1_to_z2`) both transfer cleanly via `[E]` / `PortalUse`.
  - Server rejects invalid requests with `Error { "code": "invalid_portal" | "out_of_range" | "on_cooldown" | "dead" }` (`4.5 m` interact radius, `2000 ms` anti-spam cooldown).
  - Arrival coordinates sit strictly outside the `4.5 m` interact radius (`>= 5.5 m`) so transfers never trigger bounce loops.
- [ ] **AC #4 — Strict Zone Isolation:**
  - Players in Zone 1 never receive Zone 2 `StateSnapshot`, `Spawn`, `Despawn`, `CombatEvent`, `ChatBroadcast`, `EmoteBroadcast`, `LootSpawn`, `LootDespawn`, or `EquipmentUpdate` broadcasts (and vice versa).
  - Transferring out of a zone broadcasts `Despawn` to remaining source-zone players and `Spawn` to destination-zone players, followed by destination-zone entity/NPC/loot `Spawn`s plus `InventorySync` and `QuestSync`.
- [ ] **AC #5 — Zone 2 Content & Persistence:**
  - Zone 2 (*Ashenwood Hollow*) hosts *Ranger Lyra* (2 working L3–L5 quests: *"Shadows of Ashenwood"* and *"Heart of the Basalt"*), *Quartermaster Bram* (working Tier-2 vendor), and hostile mobs (*Ashen Stalker* L3, *Mossback Golem* L4, *Hollow Ravager* L5 named mini-boss) with loot drops and XP.
  - Logging out in Zone 2 and logging back in restores the character in Zone 2 (`characters.zone_id = 2`) with SQLite `user_version = 4` unchanged.
- [ ] **AC #6 — Zone-Local Respawn:**
  - Dying (`hp == 0`) in Zone 2 respawns the player at Zone 2's sanctuary pad `(0, terrain_height_z2(0, 0), 0)` with full HP/resource after `5.0 s` (and Zone 1 death continues to respawn at Zone 1 sanctuary `(0, 0, 0)`).
- [ ] **AC #7 — Client Seamless Zone Swap:**
  - On `ZoneTransfer`, the UE 5.9 client atomically clears old remote actors, loot actors, props, target selection, and active cast bar before loading the destination zone's terrain, water, props, and biome visuals—zero ghost actors from the prior zone.
  - `SAethervaleMinimap` and `M` `SAethervaleWorldMap` update landmarks and Runestone Portal icons for the active zone, and a brief zone-title banner (*"Entering Ashenwood Hollow"* / *"Entering Aethervale Starter Valley"*) displays.
- [ ] **AC #8 — Synchronized Day/Night Cycle:**
  - Server advances `world_time_hours ∈ [0.0, 24.0)` using `day_length_seconds` (default `1200.0`, configurable via `--day-length-secs` / `AETHERVALE_DAY_LENGTH_SECS` and `--start-time-hours`) and sends `WorldTimeSync` on `Welcome`, `ZoneTransfer`, and every `60 s` (1200 ticks).
  - `AAethervaleAtmosphereActor` smoothly transitions across Dawn (`05:30–08:00`), Day (`08:00–17:00`), Dusk (`17:00–20:00`), and Night (`20:00–05:30`) with per-zone biome tints, and `SAethervaleMinimap` displays a compact `HH:MM` + phase badge with zero per-frame widget rebuilds.
- [ ] **AC #9 — Nighttime Practical Lights:**
  - Campfires, camp lanterns, torches, and Runestone Portal lights ramp up smoothly at dusk/night (`hours >= 18.0 || hours <= 6.5`) with subtle warm flicker and dim down at midday.
  - Dynamic practical lights per zone stay bounded (`<= 12`, shadow-casting disabled on small lanterns/campfires, tight attenuation radii) to protect Metal FPS.
- [ ] **AC #10 — Audio, Music & SFX (`UAethervaleAudioSubsystem`):**
  - Zone- and time-of-day-aware music/ambient tracks crossfade smoothly (`1.5–2.0 s`) across Zone 1 <-> Zone 2 transfers and dawn/dusk transitions.
  - Core SFX play cleanly on macOS for footsteps, melee/spell combat, level-up, loot pickup, quest accept/turn-in, vendor buy/sell, portal activation, and UI clicks.
  - Walking and running use the six recorded Kenney CC0 footsteps (`client-ue/Content/Footsteps/sfx_footstep_01.wav` through `sfx_footstep_06.wav`): soft, varied steps with no immediate repeat, slightly louder when running and quieter than melee. The retired synthesized `sfx_footstep_walk` and `sfx_footstep_run` sounds must not play, even with the original `assets-audio-v1` pack installed.
  - Master, Music, SFX, and Ambient volume buses, `/mute`, `/volume <bus> <0-100>`, and F10 → Sound → **Mute All Sound** persist across restarts in `FPaths::ProjectSavedDir() / "Config" / "AethervaleAudioSettings.json"`.
- [ ] **AC #11 — Headless Automation & E2E Tests:**
  - Rust server unit & integration tests pass for `ZoneManager`, Zone 2 portals/isolation/respawn, and `WorldTimeSync`.
  - Rust QA harness (`qa/`) v0.7 unit tests and live E2E scenarios pass for bidirectional portal travel, rejection error codes (`invalid_portal`/`out_of_range`/`on_cooldown`/`dead`), strict zone broadcast isolation, Zone 2 quests/vendor/combat, `zone_id = 2` relogin persistence, and `WorldTimeSync`.
  - UE 5.9 headless automation tests pass on the self-hosted Linux runner without GPU or external audio packs (Zone 2 heightmap sampling, `ZoneTransfer` cleanup, 24-hour `EvaluateTimeOfDayPreset` curve continuity, nighttime light curve math, minimap clock formatting, audio settings JSON round-trip, bus clamping/mute, track selection, and null-safe headless playback).
- [ ] **AC #12 — CI, Binary Budget & License Audit:**
  - Every Milestone 14 PR passes all applicable CI checks (full 5/5 on code PRs) before merge:
    1. `Rust server`
    2. `Rust QA harness`
    3. `UE Core C++ & Python`
    4. `End-to-end server + QA suite`
    5. `UE 5.9 Compile & Automation Tests`
  - Total committed binary assets under `client-ue/Content` remain strictly **`< 50 MB`**.
  - All audio assets in `assets-audio-v1` (`client-ue/Content/asset_manifest.json`) are licensed **CC0**, **MIT**, or **CC-BY 4.0** and documented in `client-ue/Content/THIRD_PARTY_LICENSES.md`; zero private LAN IPs, hostnames, credentials, or secrets committed.
- [ ] **AC #13 — M-Series macOS Metal Performance:**
  - Both Zone 1 and Zone 2 sustain `>= 60 FPS` on M-series macOS (Metal) across midday and nighttime lighting with active audio.
- [ ] **AC #14 — Live M-Series macOS Playtest (Brent):**
  - Fresh `git pull origin main` and `Build.sh` rebuild of `AethervaleEditor` on M-series macOS against the live Rust server.
  - Brent verifies Zone 1 <-> Zone 2 Runestone Portal travel, Zone 2 combat/quests/vendor and relogin persistence, dynamic day/night cycle + nighttime practical lights + minimap clock, and zone/time music crossfades + SFX + `/mute`/`/volume` persistence.

## Automated Verification Commands

```bash
# 1. Repo binary budget check (< 50 MB committed under client-ue/Content)
du -sh client-ue/Content

# 2. Terrain tile manifest validation (Zone 1 & Zone 2)
python3 scripts/validate_tile_manifest.py

# 3. Asset-pack fetcher safety check (no network)
python3 scripts/fetch_assets.py --ci-skip

# 4. Rust server lint & tests
cargo clippy --manifest-path server/Cargo.toml --all-targets -- -D warnings
cargo test --manifest-path server/Cargo.toml

# 5. Rust QA harness lint & unit tests
cargo clippy --manifest-path qa/Cargo.toml --all-targets -- -D warnings
cargo test --manifest-path qa/Cargo.toml
```

## Phase Sign-Off Gates

- [ ] **Phase 14A Gate (Protocol v0.7, Multi-Zone Rust Server, Zone 2 Terrain/Content & QA E2E):** `protocol_version = 7`, `protocol/terrain/zone_2.*`, `ZoneManager` strict zone isolation, bidirectional portals (`(-9.0, y, 9.0)` / `(54.0, y, -48.0)`), Zone 2 NPCs/quests/vendor/mobs, zone-local respawn, `WorldTimeSync` (`--day-length-secs` / `--start-time-hours`), and v0.7 QA E2E suite verified green (5/5 CI).
- [ ] **Phase 14B Gate (UE 5.9 Multi-Zone Swap, Runestone Portals & Day/Night Cycle):** Client v0.7 protocol, atomic `ZoneTransfer` runtime swap with zero ghost actors, glowing Runestone Portals with `[E]` interact, 24-hour `AAethervaleAtmosphereActor` + per-zone tints + nighttime practical lights, minimap `HH:MM` + phase badge, and headless UE 5.9 automation tests verified green (5/5 CI).
- [ ] **Phase 14C Gate (Audio, Music & SFX):** `UAethervaleAudioSubsystem`, 4 volume buses + `AethervaleAudioSettings.json` + `/mute`/`/volume` + F10 → Sound → **Mute All Sound**, zone/time crossfades, core SFX, CC0/MIT/CC-BY 4.0 `assets-audio-v1` license audit, and null-safe headless UE 5.9 automation tests verified green (5/5 CI).
- [ ] **Final Milestone 14 Sign-Off:** All 14 acceptance criteria checked off, M-series macOS Metal `>= 60 FPS` across Zone 1 & Zone 2 (day + night + audio), and Brent's live end-to-end playtest confirmed green.
