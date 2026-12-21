# ADR-0010: Unreal Engine 5.9 Realistic World, Character & Combat VFX Pipeline

- **Status:** Accepted (Milestone 9)
- **Date:** 2026-12-20
- **Owner:** Aethervale Architect
- **Builds on:** [ADR-0007](ADR-0007-terrain3d-and-realistic-world-pipeline.md), [ADR-0009](ADR-0009-unreal-engine-5-9-client-migration.md)

## Context

Milestone 8 completed the Unreal Engine 5.9 client swap (`/client-ue`) with full v0.5 gameplay
parity verified live on M-series macOS against the authoritative Rust server (Auth, Character
Select/Create, Zone 1 procedural heightfield terrain, WoW-style movement & camera, LMB/`Tab`
targeting, 3-class combat & status effects, Loot Bags, and Inventory/Equipment).

To keep Milestone 8 focused on architecture and end-to-end parity, the UE 5.9 client used:
- Colored `Cylinder`/`Sphere` placeholder bodies for players and NPCs,
- A flat green `BasicShapeMaterial` on `AAethervaleTerrainActor` with no water plane, dirt paths,
  trees, rocks, or camp landmarks,
- Text-only combat feedback in the chat log with no 3D spell projectiles, hit effects, or floating
  combat numbers, and
- The retired Godot `/client` directory still sitting in the repository alongside `/client-ue`.

Milestone 9 upgrades Aethervale's visual presentation and combat feel in UE 5.9 while keeping the
wire protocol (`protocol_version = 5`), Rust server (`/server`), and SQLite schema (`v3`)
**completely unchanged** and keeping all CI jobs fast and headless-friendly.

## Decision

### 1. Open-License Asset & Procedural Fallback Policy

Every art asset committed to `/client-ue/Content/` must satisfy all of the following:
1. **License:** Explicitly MIT, CC0, or CC-BY 4.0 (recorded in `client-ue/Content/THIRD_PARTY_LICENSES.md`
   with source URL and author). No Fab/Marketplace EULA-restricted assets in the public MIT repo.
2. **Repo size discipline:** Keep committed binary assets lightweight (prefer modular low/mid-poly
   glTF/FBX meshes + compressed 1K/2K PBR textures, target `< 50 MB` total added in M9; no multi-GB
   Megascans packs in git).
3. **Graceful fallback & headless CI safety:** All C++ actor classes (`AAethervalePlayerCharacter`,
   `AAethervaleRemoteCharacter`, `AAethervaleTerrainActor`, `AAethervaleLootActor`) must load assets
   softly (`TSoftObjectPtr` / `LoadObject` with null-safe fallback to existing placeholder geometry
   and materials) so headless Linux UE 5.9 Automation Tests never crash if a visual asset is absent
   or still cooking.

### 2. Character & NPC Visual Pipeline (Phase 9A)

- **Heroic-proportioned player characters:** Replace the cylinder/sphere placeholder on
  `AAethervalePlayerCharacter` and remote player `AAethervaleRemoteCharacter` instances with a
  rigged humanoid skeletal mesh (or modular articulated fantasy hero rig) featuring:
  - Distinct per-class silhouettes/gear cues for **Warrior** (plate/shield/sword), **Mage**
    (robes/staff), and **Cleric** (vestments/mace or staff),
  - Dynamic `UMaterialInstanceDynamic` tinting driven by the character's server-persisted
    `primary_color` and `accent_color` palette indices,
  - Driven animation state machine (`Idle`, `Walk`/`Run` scaled by horizontal speed, `Attack`/`Cast`
    triggered by `CombatEvent`, and `Death` when `state == "dead"`).
- **Distinct Zone 1 NPC visuals:** Map server NPC display names/archetypes to distinct meshes and
  materials:
  - **Training Dummy** (`(8, -8)`): wooden post + straw torso + crossbar arms with hit-shake
    feedback on damage,
  - **Timber Wolf**: quadruped wolf mesh/rig with idle/run/bite/death poses,
  - **Wild Boar**: quadruped boar mesh/rig with idle/charge/death poses.

### 3. Realistic PBR Zone 1 Terrain, Water & Environment (Phase 9B)

- **Single source of truth preserved:** `AAethervaleTerrainActor` continues generating its
  `256 × 256` mesh directly from `protocol/terrain/zone_1_heightmap.r16` + `FAethervaleCoords::WireToUnrealPos`,
  preserving exact `<= 0.002 m` elevation parity with the Rust server.
- **Multi-layer PBR Terrain Material (`M_Zone1_Terrain`):** Replace the flat green
  `BasicShapeMaterial` with a PBR terrain material (or procedural UE material graph created via
  Editor Python / C++ material parameters) blending 4 surface layers using vertex attributes and
  world-space normal/height:
  - **Shoreline / Pond Bed:** wet sand & pebbles below `water_level + 0.4 m`,
  - **Dirt Paths:** worn earth along the 4 polylines defined in `protocol/terrain/zone_1_heightmap.json`
    (`camp_to_wolves_ne`, `camp_to_wolves_nw`, `camp_to_pond_and_boars`, `camp_to_south_glade`),
  - **Valley Meadow:** rich grass with micro-variation on gentle slopes,
  - **Highland Cliff Rock:** exposed stone on steep slopes (`Normal.Z < 0.78`) and valley rim peaks.
- **Pond Water Plane (`AAethervaleWaterActor`):** Spawn a translucent, subtly animated water surface
  at `water_level = -0.35 m` (`Z = -35.0 cm`) covering the western pond basin `(-22, 8)` with
  specular twilight reflections.
- **Deterministic Environment Dressing (`AAethervaleZonePropsActor` or Editor script):** Scatter
  seeded, deterministic instanced static meshes (`UHierarchicalInstancedStaticMeshComponent`) for
  pine/oak trees, boulders, shrubs, and starter camp props (campfire with warm point light, wooden
  signpost, tent/crates near `(0, 0)`), keeping all 4 dirt paths and the `(0, 0)` spawn clearing
  unobstructed and sampling ground height from `FHeightmapSampler` so zero props float or sink.

### 4. Combat VFX, Floating Combat Text & Legacy Godot Retirement (Phase 9C)

- **3D Spell & Combat VFX (`AAethervaleCombatVfxActor`):** On each S→C `CombatEvent` (`damage`,
  `heal`, `dot_tick`, `hot_tick`), spawn lightweight pooled/self-destroying visual effects:
  - Projectile/impact bursts for ranged casts (**Fireball**, **Arcane Barrage**, **Smite**),
  - Expanding ground ring for AoE (**Frost Nova**),
  - Upward golden/emerald aura for heals & shields (**Flash Heal**, **Renew**, **Arcane Barrier**,
    **Battle Shout**),
  - Slash/impact flash for melee hits (**Heroic Strike**, **Shield Slam**, **Whirlwind**, NPC
    attacks).
- **Floating Combat Text (FCT):** Billboarded rising/fading damage, heal, and crit numbers anchored
  above the target actor's world position (yellow/white for player damage, red for incoming NPC
  hits, green for heals, purple/orange for DoT/HoT ticks).
- **Retire `/client` (Godot 4.8):** Remove the legacy `/client` folder and the `Godot client` CI job
  from `.github/workflows/ci.yml` (Godot Milestone 7 remains permanently preserved at annotated tag
  `godot-m7`), making `/client-ue` the sole active client in the repository.

## Consequences

- **Positive:** Zone 1 transforms from colored primitives on a flat green mesh into a cohesive,
  recognizable fantasy RPG valley with animated characters, distinct creatures, readable combat
  feedback, and a cleaner monorepo/CI pipeline.
- **Trade-offs:** Adding open-license 3D meshes and textures increases repo size modestly; keeping
  assets modular, documented in `THIRD_PARTY_LICENSES.md`, and backed by C++ null-safe fallbacks
  keeps clones fast and headless Linux UE 5.9 CI deterministic.
- **Unchanged:** `/server`, `/protocol` (`protocol_version = 5`), SQLite `v3`, and all 17/17 Rust
  QA E2E scenarios remain untouched and green.
