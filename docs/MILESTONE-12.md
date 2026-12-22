# Milestone 12: NPC & Character Realism — Skeletal Animation, Equipment Visuals & Behavior Polish

- **Status:** Approved (spec approved by Brent on 2026-12-21; implementation not yet started)
- **Prerequisite:** Milestone 11 complete, including post-M11 movement polish (`main` @ `cc3e130`)
- **Architecture:** [ADR-0013](ADR-0013-npc-and-character-realism.md)
- **Protocol / Server:** `protocol_version = 6` unchanged, with the approved minimal additive v0.6.1
  extension (optional `equipment` on player `Spawn`, new S -> C `EquipmentUpdate`) so other players'
  equipped gear is visible; SQLite `v4` unchanged

## Overview & Goals

Move Aethervale's players, friendly NPCs, and hostile mobs from the Milestone 9/10 procedural
primitive rigs in `UAethervaleCharacterRigComponent` to real open-license skeletal meshes driven by
UE 5.9 Animation Blueprints / a C++ `UAnimInstance`; show authoritative equipped gear on the 3D
model (the visual equipment pass deferred in ADR-0008); and add life and behavior polish — idle
variations, player emotes, friendly-NPC ambient behavior, and combat/interaction reactions — while
keeping strict null-safe fallback to the existing procedural rigs so headless Linux UE 5.9 CI
passes without external asset packs.

Classes and NPCs in scope: `warrior` (Warrior), `mage` (Mage), `cleric` (Cleric); Captain Aldric
(`quest_giver`, `1_000_006`) and Merchant Mara (`vendor`, `1_000_007`); Training Dummy, Timber
Wolf, and Wild Boar.

## Phased Delivery Plan

### Phase 12A — Skeletal Meshes & Animation Blueprints
- Source open-license (CC0/MIT/CC-BY 4.0) rigged skeletal meshes for all eight
  `EAethervaleVisualArchetype` values, delivered to the existing slots
  `/Game/Characters/SK_Warrior`, `SK_Mage`, `SK_Cleric`, `SK_QuestGiver`, `SK_Vendor`,
  `SK_TrainingDummy`, `SK_TimberWolf`, `SK_WildBoar`.
- Share one humanoid skeleton (`/Game/Characters/SKEL_Humanoid`) across the three player classes
  and both friendly NPCs; retarget source assets offline where needed.
- Add C++ `UAethervaleAnimInstance` plus Animation Blueprints per skeleton family
  (`ABP_Humanoid`, `ABP_TimberWolf`, `ABP_WildBoar`) with an `Idle`/`Walk`/`Run` locomotion state
  machine and speed blend space (`2.5 m/s` walk, `7.0 m/s` run), plus `Attack`, `Cast`, and
  `Death` states driven by the existing rig triggers.
- Preserve `primary_color` / `accent_color` palette tinting on skeletal meshes via dynamic
  material instances.
- Add character LODs and animation update-rate optimization for distant characters.
- Strict null-safe fallback: skeletal path only when mesh **and** animation assets load; otherwise
  (including partial packs) use the Milestone 9/10 procedural rig unchanged.
- Character assets ship as fetched packs in `asset_manifest.json` (proposed
  `characters-humanoid-anims`), never committed beyond the `< 50 MB` budget.

### Phase 12B — Server-Driven 3D Equipment & Armor Visual Swaps
- Add sockets `socket_hand_r`, `socket_head`, `socket_trinket` to `SKEL_Humanoid`; chest armor
  uses a leader-pose skeletal component. Map matching anchors on the procedural rig for fallback.
- Add the item → visual mapping for all 9 equipment items: `iron_broadsword`,
  `direwolf_fang_blade`, `apprentice_ash_staff`, `runed_frost_staff`, `sanctified_mace`,
  `sunsteel_warhammer` (`weapon`); `boarhide_helm` (`head`); `wolfhide_jerkin` (`chest`);
  `aether_charm` (`trinket`). Empty slots show nothing; unknown `item_id`s are ignored safely.
- Local player: apply `equipment` from every `InventorySync` to `AAethervalePlayerCharacter`
  (idempotent; server-confirmed only).
- Other players (approved additive Option B, `protocol_version = 6` stays): server adds optional
  `equipment` to `Spawn` for `kind == "player"` and broadcasts new S -> C `EquipmentUpdate`
  to other players in the zone when a player's equipment changes; client applies it to
  `AAethervaleRemoteCharacter`. Missing data → class-default gear.
- Empty slot = show nothing: an empty `weapon` slot shows bare hands with no weapon mesh.
- Fallback mode: procedural rig toggles its existing primitive gear parts per equipped item.

### Phase 12C — Behavior & Life Polish
- Idle variations after `6–12 s` of idle (seeded per entity): breathing, weight shift,
  look-around, stretch; creature sniff/head-shake/ear-flick.
- Player emotes `/wave`, `/cheer`, `/bow`, `/sit`, `/dance`, carried as normal `ChatSend` /
  `ChatBroadcast` zone chat text; clients play the emote on `from_entity_id` and show a
  WoW-style emote line. Persistent emotes cancel on movement or combat. No new protocol message.
- Friendly-NPC ambient loops: Captain Aldric guard idle/salute/look-around; Merchant Mara
  tending-wares loop. Cosmetic and client-side; NPCs stay at their authoritative positions and
  quest markers stay visible.
- Reactions: hit flinch on damage, cast windup/release, death collapse, loot/interact gesture, and
  friendly NPCs turning to face the player with a greeting nod on `E` interact (returning to spawn
  yaw when the player leaves `5.0 m` or closes the dialog).
- Procedural-rig approximations for emotes and reactions so fallback mode remains testable.

## Explicit Non-Goals / Out of Scope

- Facial mocap, facial rigs, lip-sync, or voiced NPC dialog.
- Cloth, hair, or flesh physics simulation beyond simple bone or vertex animation.
- Full character creator (body/face sliders, hair styles); existing palette colors only.
- New classes, races, body types, or a Ranger class.
- Zone 2 / multi-zone world expansion and the dynamic day/night cycle.
- Server-side NPC movement/patrol AI or NPC schedule changes.
- New equipment items, slots, or stat changes.
- Bumping `protocol_version` to `7`, and new client → server messages (e.g. a dedicated emote
  message).
- TLS hardening, PostgreSQL migration, or horizontal scaling.

## Acceptance Criteria

Milestone 12 is done when all of the following are true:

1. **Skeletal characters:** With character packs fetched, all players (Warrior, Mage, Cleric),
   Captain Aldric, Merchant Mara, Timber Wolf, and Wild Boar render skeletal meshes with animated
   locomotion (no primitive rig parts or frozen reference poses visible).
2. **Animation states:** Idle/Walk/Run transitions follow speed; Attack, Cast, and Death play on
   the existing combat triggers; respawn returns to Idle.
3. **Equipment visuals (local):** The local player's model reflects `InventorySync.equipment` for
   all 9 equipment items across `weapon`, `head`, `chest`, and `trinket`, updating on equip,
   unequip, swap, loot, vendor purchase, quest reward, and login.
4. **Equipment visuals (remote):** Other players see each other's equipped gear on `Spawn` and live
   via `EquipmentUpdate`; a client missing the data shows class-default gear. An empty `weapon`
   slot shows bare hands (no weapon mesh) on both local and remote characters.
5. **Behavior polish:** Idle variations, all five emotes (visible to other clients), friendly-NPC
   ambient loops, hit flinch, cast windup, death collapse, loot gesture, and NPC turn-to-face on
   `E` interact are all observable in play.
6. **Fallback mode:** Without character packs (and with a partial pack), every archetype renders
   and animates with the Milestone 9/10 procedural rig; no null dereferences or missing-asset
   errors in logs.
7. **Headless UE 5.9 Automation Tests:** New tests pass on the self-hosted Linux UE 5.9 runner both
   **without** asset packs and, where runnable, **with** packs fetched.
8. **Protocol/server:** `protocol_version = 6` unchanged; SQLite `v4` unchanged; all existing
   Rust server, QA harness, and E2E scenarios remain green; old clients ignore the additive
   `Spawn.equipment` field and `EquipmentUpdate`, and new QA E2E scenarios cover both.
9. **Asset pipeline:** `scripts/fetch_assets.py --verify` passes for installed character packs,
   fails on missing/tampered packs, and `--ci-skip` exits `0` without network access.
10. **Repo size:** Total committed binary assets remain `< 50 MB`.
11. **License audit:** Every character, animation, and equipment asset is CC0, MIT, or CC-BY 4.0
    and listed in `client-ue/Content/THIRD_PARTY_LICENSES.md`; no Fab/Marketplace EULA-restricted
    assets.
12. **CI:** All 5 CI checks green on every Milestone 12 PR before merge.
13. **Performance:** On M-series macOS (Metal), Zone 1 sustains `>= 60 FPS` at 1080p and 1440p
    within the ADR-0013 budgets.
14. **Live playtest:** Brent verifies character realism live on M-series macOS against the live
    Rust server, including equipping/unequipping gear, emotes, NPC interaction, quests, and combat.
15. **No private data:** No private IPs, hostnames, SSH keys, or secrets appear in committed files
    or PR descriptions.

## Work Breakdown by Role

### Architect
- Author `docs/ADR-0013-npc-and-character-realism.md` and `docs/MILESTONE-12.md`.
- Record the additive v0.6.1 note in `protocol/messages.md` (optional `equipment` on player
  `Spawn`, S -> C `EquipmentUpdate`), keeping `protocol_version = 6`.
- Review Server, Client, and QA PRs for ADR-0013 compliance (fallbacks, licensing, repo size,
  protocol compatibility) and merge only once every CI check is green and QA has signed off.

### Client Dev
- Phase 12A: skeletal mesh integration in `UAethervaleCharacterRigComponent`,
  `UAethervaleAnimInstance`, Animation Blueprints, LODs, palette tinting, fallback/partial-pack
  handling, character asset packs in `asset_manifest.json`.
- Phase 12B: sockets, equipment mapping, local `InventorySync`-driven visuals, remote
  `Spawn`/`EquipmentUpdate` visuals on `AAethervaleRemoteCharacter`, procedural-rig gear toggles.
- Phase 12C: idle variations, emote command parsing and chat-line rendering, NPC ambient loops,
  reaction animations, NPC turn-to-face.
- Add UE 5.9 Automation Tests for fallback, equipment mapping, emote parsing, and reactions.

### Server Dev
- Phase 12B: add the optional `equipment` object to player `Spawn` messages and broadcast the new
  S -> C `EquipmentUpdate { entity_id, equipment, server_tick }` to other zone players whenever a
  player's equipment changes; keep `protocol_version = 6` and SQLite `v4` unchanged; add unit
  tests.
- Phase 12C: no server changes expected (emotes ride existing zone chat).

### QA
- Author `docs/QA-MILESTONE-12-CHECKLIST.md`.
- Verify skeletal rendering and fallback/partial-pack behavior, equipment visuals for all 9 items,
  emote sync between two clients, NPC ambient and reactions, protocol compatibility with older
  clients, `fetch_assets.py` verification, license audit, repo-size
  budget, and performance on M-series macOS.
- E2E-verify the additive extension: player `Spawn` carries `equipment`, `EquipmentUpdate` reaches
  other zone players (not the owner) when equipment changes, remote gear renders correctly, an
  empty `weapon` slot shows bare hands, and `protocol_version = 6` clients that ignore the new
  data stay compatible.
