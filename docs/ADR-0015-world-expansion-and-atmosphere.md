# ADR-0015: World Expansion & Atmosphere (Multi-Zone, Day/Night Cycle & Audio)

- **Status:** Accepted (Milestone 14 — approved by Brent on 2026-12-25)
- **Date:** 2026-12-25
- **Supersedes / Extends:** Extends [ADR-0004](ADR-0004-authoritative-terrain-heightmap.md) (shared terrain schema), [ADR-0005](ADR-0005-persistence-and-accounts.md) (`characters.zone_id` persistence), [ADR-0012](ADR-0012-ue59-world-and-atmosphere-upgrade.md) (`AAethervaleAtmosphereActor`), and [ADR-0014](ADR-0014-wow-style-ui-and-ux-overhaul.md) (HUD/minimap)
- **Protocol / Server Impact:** Protocol bump to **`protocol_version = 7`** (v0.7); SQLite `user_version = 4` remains **unchanged** (`characters.zone_id` already exists).

## 1. Context

With Milestone 12 (character realism) and Milestone 13 (WoW-style Slate UI overhaul) complete on `main` (`271d78c`), Aethervale plays cleanly end-to-end inside Zone 1 (*Aethervale Starter Valley*), but the world is still a single static-twilight zone with no soundscape. Milestone 14 expands Aethervale into a multi-zone world with living atmosphere:

1. **Zone 2 (*Ashenwood Hollow*) & Authoritative Multi-Zone Portals** — proves the server and client can host, isolate, and seamlessly transition players between distinct zones.
2. **Synchronized Dynamic Day/Night Cycle** — brings `AAethervaleAtmosphereActor` to life from a server-authoritative world clock, with practical nighttime campfires/torches/portals.
3. **Audio, Music & SFX** — adds zone-aware ambient/music crossfades and responsive combat, locomotion, quest, loot, portal, and UI audio without breaking headless Linux CI or the `< 50 MB` repo binary budget.

## 2. Architectural Decisions

### 2.1 Protocol v0.7 (`protocol_version = 7`) — Additive Multi-Zone & World Clock
Bump `protocol_version` from `6` to `7` so server and client negotiate multi-zone and world-time messages cleanly (rejecting mismatched clients with `HelloReject { "supported_version": 7 }`):

- **C -> S `PortalUse`:**
  ```json
  { "type": "PortalUse", "portal_id": "portal_z1_to_z2" }
  ```
  Authoritative server checks: session is `InWorld`, character is alive (`state != "dead"`), character is within `4.5 m` of the named portal in their current `zone_id`, and not on a `2000 ms` portal anti-spam cooldown. Invalid requests return `Error { "code": "invalid_portal" | "out_of_range" | "on_cooldown" | "dead" }`.
- **S -> C `ZoneTransfer`:**
  ```json
  {
    "type": "ZoneTransfer",
    "from_zone_id": 1,
    "to_zone_id": 2,
    "zone_name": "Ashenwood Hollow",
    "position": { "x": -9.0, "y": 0.0, "z": 9.0 },
    "yaw": 0.0,
    "world_time_hours": 18.5,
    "day_length_seconds": 1200.0
  }
  ```
  Sent to the transferring player after server removes them from the source zone (broadcasting `Despawn` to remaining source-zone players), persists their new `(zone_id, x, y, z, yaw)` to SQLite, and inserts them into the destination zone (broadcasting `Spawn` to destination-zone players). Immediately followed by destination-zone `Spawn` messages for nearby entities/NPCs/loot plus `InventorySync` and `QuestSync` confirmation.
- **S -> C `WorldTimeSync`:**
  ```json
  {
    "type": "WorldTimeSync",
    "time_of_day_hours": 18.5,
    "day_length_seconds": 1200.0,
    "server_tick": 4200
  }
  ```
  Sent right after `Welcome` and `ZoneTransfer`, and periodically every `60 s` (1200 ticks) so all clients across all zones stay synchronized on the exact same sun/moon/twilight curve without clock drift.
- **SQLite `user_version = 4` unchanged:** `characters.zone_id` is already stored and restored on login (`CharacterEnterWorld`), so logging out in Zone 2 cleanly returns the player to Zone 2 on next login.

### 2.2 Multi-Zone Authoritative Rust Server (`ZoneManager`)
Refactor single-zone ownership in `server/src/zone/` into a `ZoneManager` hosting a map of `zone_id -> ZoneState` (`1` = *Aethervale Starter Valley*, `2` = *Ashenwood Hollow*), both stepped on the shared 20 Hz simulation loop:

- **Strict Zone Isolation:** All broadcasts (`StateSnapshot`, `Spawn`, `Despawn`, `CombatEvent`, `ChatBroadcast`, `EmoteBroadcast`, `LootSpawn`, `LootDespawn`, `EquipmentUpdate`) are scoped strictly to sessions currently inside that `zone_id`.
- **Zone-Local Respawn:** On player death (`hp == 0`), the player respawns after `5.0 s` at their current zone's sanctuary pad (Zone 1 `(0, 0, 0)`, Zone 2 `(0, terrain_height_z2(0, 0), 0)`).
- **Shared Deterministic Terrain Pipeline:** Zone 2 uses the exact same schema as Zone 1 (`protocol/terrain/zone_2.json`, `zone_2_heightmap.r16`, `zone_2_tiles.json`, validated by `validate_tile_manifest.py` and sampled by `aethervale::HeightmapSampler` on both server and client).
- **Zone 2 Content Roster (*Ashenwood Hollow*, levels 3–5):**
  - **Bidirectional Runestone Portals:**
    - `portal_z1_to_z2` in Zone 1 northeast road `(58.0, y, -52.0)` -> arrives in Zone 2 at `(-9.0, y, 9.0)` (`5.83 m` from `portal_z2_to_z1`, safely outside the `4.5 m` interact radius).
    - `portal_z2_to_z1` in Zone 2 sanctuary `(-14.0, y, 12.0)` -> arrives in Zone 1 at `(54.0, y, -48.0)` (outside the 4.5 m trigger radius to prevent bounce loops).
  - **Friendly Sanctuary NPCs:** *Ranger Lyra* (2 new Zone 2 quests: *"Shadows of Ashenwood"* and *"Heart of the Basalt"*) and *Quartermaster Bram* (Zone 2 vendor stocking Tier-2 consumables & gear).
  - **Hostile Mobs:** *Ashen Stalker* (L3), *Mossback Golem* (L4), and *Hollow Ravager* (L5 named mini-boss in the northern ruins) with Zone 2 loot drops and XP rewards.

### 2.3 Dynamic Day/Night Cycle & Nighttime Practical Lights
- **Server Clock:** Authoritative `world_time_hours ∈ [0.0, 24.0)` defaults to **real-time server local wall clock** (`--world-clock realtime`, `day_length_seconds = 86400.0`, `TZ=America/Chicago` in Docker), read directly on each `WorldTimeSync` emission for zero tick drift. Overridable to synthetic accelerated cycles via `--world-clock synthetic` / `--day-length-secs` (`AETHERVALE_DAY_LENGTH_SECS`, synthetic default `1200.0`) and `--start-time-hours` for demos and QA.
- **Client Atmosphere (`AAethervaleAtmosphereActor`):** Extends the existing `EvaluateTimeOfDayPreset(float TimeOfDayHours)` into a continuous 24-hour curve across **Dawn (05:30–08:00)**, **Day (08:00–17:00)**, **Dusk (17:00–20:00)**, and **Night (20:00–05:30)**, with per-zone biome tint profiles (warm sunlit valley in Zone 1; cooler mist-shrouded basalt highlands in Zone 2).
- **Nighttime Practical Lights:** Campfires, camp lanterns, torches, and the Runestone Portal light smoothly ramp intensity up at dusk (`hours >= 18.0 || hours <= 6.5`) with subtle warm flicker, and dim down during midday to keep Metal GPU cost minimal.
- **Minimap Clock Badge:** Compact `HH:MM` + phase label (`Dawn`/`Day`/`Dusk`/`Night`) in the minimap header (pure Slate, updated only when the displayed minute changes — zero per-frame rebuilds).

### 2.4 Client Audio, Music & SFX (`UAethervaleAudioSubsystem`)
- **Subsystem Architecture:** Dedicated `UAethervaleAudioSubsystem` (GameInstance subsystem) managing 4 buses (`Master`, `Music`, `SFX`, `Ambient`), persisted in `FPaths::ProjectSavedDir() / "Config" / "AethervaleAudioSettings.json"`, with `/mute` and `/volume <bus> <0-100>` chat commands plus muting in F10 → Sound → **Mute All Sound** (the former compact mute toggle on the HUD's top bar was removed).
- **Zone & Time-of-Day Crossfades:** Smooth 1.5–2.0 s crossfade when transitioning between Zone 1 and Zone 2 or crossing dawn/dusk boundaries.
- **Core SFX Coverage:** Footsteps (walk/run cadence; six Kenney CC0 recordings in committed `client-ue/Content/Footsteps/`, selected without immediate repeats and with small pitch and volume variations), melee swing/hit, spell cast/impact (`Fireball`, `Frost Nova`, `Arcane Barrage`, `Smite`, `Heal`), level-up chime, loot pickup, quest accept/complete, vendor buy/sell, portal activation, and subtle UI click/toggle feedback.
- **Asset Delivery & Headless CI Safety:** All audio assets must be **CC0**, **MIT**, or **CC-BY 4.0** (recorded in `client-ue/Content/THIRD_PARTY_LICENSES.md`) and delivered via an external GitHub Release archive (`assets-audio-v1` in `client-ue/Content/asset_manifest.json` fetched by `scripts/fetch_assets.py`) so committed repo binaries stay strictly `< 50 MB`. When audio assets are absent (such as headless Linux CI), `UAethervaleAudioSubsystem` degrades gracefully to no-op playback while still executing all routing, volume-clamping, crossfade-state, and settings-persistence logic for automation tests.

## 3. Risks & Mitigations

- **Zone-transfer race conditions (in-flight `MoveInput` or `CombatEvent` from old zone):** Server stamps/drops stale pre-transfer inputs on zone change; client clears remote actors, loot actors, target selection, and active cast bar atomically on `ZoneTransfer` before applying the new zone's spawns.
- **Portal bounce loops:** Arrival coordinates are placed `>= 5.5 m` from the destination portal (outside the `4.5 m` interact radius) and gated by a `2000 ms` cooldown.
- **Metal FPS regression from nighttime point lights:** Cap dynamic practical lights per zone (`<= 12` shadow-casting disabled on small lanterns/campfires, attenuation radius tightly bounded) so M-series macOS sustains `>= 60 FPS` at 1080p/1440p.
- **Audio license or repo bloat:** Enforce CC0/MIT/CC-BY 4.0 license audit and external release archive (`assets-audio-v1`), keeping `du -sh client-ue/Content` `< 50 MB`.
