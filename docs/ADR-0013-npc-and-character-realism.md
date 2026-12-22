# ADR-0013: NPC & Character Realism — Skeletal Animation, Server-Driven Equipment Visuals & Behavior Polish

- **Status:** Accepted (Milestone 12 — approved by Brent on 2026-12-21)
- **Date:** 2026-12-21
- **Owner:** Aethervale Architect
- **Builds on:** [ADR-0006](ADR-0006-character-classes-and-abilities.md), [ADR-0008](ADR-0008-loot-inventory-and-equipment.md), [ADR-0009](ADR-0009-unreal-engine-5-9-client-migration.md), [ADR-0010](ADR-0010-ue5-realistic-world-and-character-pipeline.md), [ADR-0011](ADR-0011-quests-friendly-npcs-vendors-and-economy.md), [ADR-0012](ADR-0012-ue5-high-fidelity-world-streaming-and-assets.md)

## Context

Milestone 11 brought Zone 1 to high-fidelity world presentation: CC0 PBR terrain and water, real
3D foliage/rocks/camp props with LODs, volumetric atmosphere, and the external asset-pack pipeline
(`client-ue/Content/asset_manifest.json` + `scripts/fetch_assets.py`). The post-M11 movement
polish (client interpolation/camera smoothing, server FIFO input queue) is merged on `main` @
`cc3e130`.

The characters and NPCs standing in that world, however, are still the Milestone 9/10 procedural
articulated rigs:

- `UAethervaleCharacterRigComponent` builds every player and NPC from
  `/Engine/BasicShapes/{Cube,Cylinder,Sphere,Cone}` primitives attached to a small joint hierarchy
  (`PelvisPivot`, `TorsoPivot`, `HeadPivot`, `CapeOrTailPivot`, shoulder/hip pivots, quadruped leg
  pivots) and animates them procedurally with `ApplyHumanoidPose`, `ApplyQuadrupedPose`, and
  `ApplyTrainingDummyPose`. The animation state machine (`EAethervaleAnimState`) has only
  `Idle`, `Walk`, `Run`, `Attack`, `Cast`, and `Death`.
- The component already resolves one optional cooked skeletal mesh per visual archetype via
  `GetOptionalSkeletalMeshAssetPath(EAethervaleVisualArchetype)`:
  `/Game/Characters/SK_Warrior`, `SK_Mage`, `SK_Cleric`, `SK_TrainingDummy`, `SK_TimberWolf`,
  `SK_WildBoar`, `SK_QuestGiver` (Captain Aldric), and `SK_Vendor` (Merchant Mara). **None of
  these meshes exist in the repository yet** (`client-ue/Content/Characters/` is absent), so the
  path always falls back to the primitive rig, and even when a mesh is present it is displayed in
  its reference pose with no Animation Blueprint or animation playback.
- The eight visual archetypes are `PlayerWarrior`, `PlayerMage`, `PlayerCleric`,
  `NpcTrainingDummy`, `NpcTimberWolf`, `NpcWildBoar`, `NpcQuestGiver`, and `NpcVendor`. The
  three playable classes are `warrior`, `mage`, and `cleric` (there is no Ranger class).
- Equipped gear is authoritative on the server (ADR-0008: 4 slots `weapon`, `head`, `chest`,
  `trinket`; 9 equipment items) and is shown in the Character Sheet and stats, but **never on the
  3D model**. ADR-0008 explicitly deferred "visual 3D weapon/armor mesh swaps per equipped item"
  to a future art pass. Every character always shows its class-default gear (Warrior sword +
  shield + helm, Mage staff, Cleric mace) regardless of what is actually equipped.
- Characters idle in a single looping pose, friendly NPCs (Captain Aldric at `(-4.5, -3.5)`,
  Merchant Mara at `(+4.5, -3.5)`) stand motionless, and there are no player emotes.

Milestone 12 makes NPCs and characters feel alive and believable while keeping headless Linux
UE 5.9 CI fast and deterministic, the public repository lean, and the wire protocol stable.

### What the server already tells the client about equipment

| Data | Message | Recipients | Equipment included? |
| --- | --- | --- | --- |
| Local player's bag, gold, 4 equipment slots, derived stats | `InventorySync` (S -> C) | Owning player only; after `LoginOk` and every inventory/equipment/gold change | **Yes** — `equipment.weapon`, `head`, `chest`, `trinket` (`item_id` or `null`) |
| Other players and NPCs entering view | `Spawn` (S -> C) | Every player in the zone | **No** — carries `kind`, `archetype`, `class_id`, `appearance`, vitals, `state` |
| Per-tick state | `WorldSnapshot` (S -> C, 20 Hz) | Every player in the zone | **No** — position, yaw, speed, vitals, `state`, `target_id`, `effects` |
| Zone chat | `ChatSend` (C -> S) / `ChatBroadcast` (S -> C) | Sender / all players in zone | Text only (`"zone"` channel, trimmed 1..=256 chars, max 5 msgs / 5 s) |

So the local player's equipped gear is fully available to the client today, but **no client can
learn what another player has equipped**, and there is no emote message. Both gaps are analyzed in
Decision §2.4 and §3.2.

## Decision

### 1. Skeletal Meshes & Animation Blueprints (Phase 12A)

**1.1 Real skeletal meshes.** Deliver open-license (CC0 / MIT / CC-BY 4.0) rigged skeletal meshes
for all eight visual archetypes, using the existing `/Game/Characters/SK_*` slot names so the
current resolver keeps working:

| `EAethervaleVisualArchetype` | Entity / `class_id` or `archetype` | Skeletal mesh slot | Skeleton family |
| --- | --- | --- | --- |
| `PlayerWarrior` | `"warrior"` | `/Game/Characters/SK_Warrior` | Shared humanoid |
| `PlayerMage` | `"mage"` | `/Game/Characters/SK_Mage` | Shared humanoid |
| `PlayerCleric` | `"cleric"` | `/Game/Characters/SK_Cleric` | Shared humanoid |
| `NpcQuestGiver` | Captain Aldric (`"quest_giver"`) | `/Game/Characters/SK_QuestGiver` | Shared humanoid |
| `NpcVendor` | Merchant Mara (`"vendor"`) | `/Game/Characters/SK_Vendor` | Shared humanoid |
| `NpcTrainingDummy` | Training Dummy (`"training_dummy"`) | `/Game/Characters/SK_TrainingDummy` | Prop skeleton (or keep procedural) |
| `NpcTimberWolf` | Timber Wolf (`"timber_wolf"`) | `/Game/Characters/SK_TimberWolf` | Quadruped canid |
| `NpcWildBoar` | Wild Boar (`"wild_boar"`) | `/Game/Characters/SK_WildBoar` | Quadruped boar |

- **Shared humanoid skeleton.** The three player classes and both friendly NPCs share one humanoid
  skeleton (`/Game/Characters/SKEL_Humanoid`), so locomotion, idle, emote, and reaction animations
  are authored once and reused. Class and NPC identity comes from the mesh, materials, and
  modular gear (Phase 12B). If source assets use different skeletons, they are retargeted to
  `SKEL_Humanoid` offline with an IK Rig / IK Retargeter before packing.
- **Candidate sources:** Quaternius (CC0 character/creature packs and animation libraries),
  Kenney (CC0), and other CC0 / MIT / CC-BY 4.0 sources with verifiable provenance. No Fab /
  Marketplace EULA-restricted content, and no Epic-licensed engine content (e.g. UE Mannequin-
  derived assets) whose license restricts redistribution outside Unreal Engine projects.
- **Palette tinting preserved.** The server-persisted `appearance.primary_color` /
  `accent_color` palette indices continue to drive `UMaterialInstanceDynamic` tinting on the
  skeletal meshes (primary/accent material slots or masks), matching Milestone 9 behavior.

**1.2 Animation layer.** Drive skeletal meshes with a C++ `UAnimInstance` subclass,
`UAethervaleAnimInstance`, plus one Animation Blueprint per skeleton family
(`/Game/Characters/ABP_Humanoid`, `ABP_TimberWolf`, `ABP_WildBoar`) whose AnimGraph contains the
state machine. Keeping the logic in C++ means headless automation tests can construct and step the
state deterministically without cooked Blueprint assets.

- **Locomotion state machine:** `Idle` ↔ `Walk` ↔ `Run`, driven by horizontal speed from the
  existing `SetHorizontalSpeedCmPerSec` input (server `WorldSnapshot.speed` for remote entities,
  the local smoother for the local player), with a 1D blend space across
  `WALK_SPEED = 2.5 m/s` and `RUN_SPEED = 7.0 m/s`, plus backpedal and strafe clips where the
  source library provides them.
- **Action states:** `Attack`, `Cast`, `Death` (existing `EAethervaleAnimState` values) and the
  new Phase 12C states (idle variations, emotes, reactions) are added as enum values and AnimGraph
  states/slots.
- **Triggers:** The existing `AAethervalePlayerCharacter` / `AAethervaleRemoteCharacter` calls
  (`TriggerCombatAnimation`, `TriggerHitReact`, `UpdateAliveState` / `UpdateVitals`) keep their
  signatures and are forwarded to whichever visual path is active.
- **Death:** `state == "dead"` plays a death clip and holds the final pose; `"respawn"`
  (`CombatEvent.kind == "respawn"`) blends back to `Idle`.

**1.3 Strict null-safe fallback.** `UAethervaleCharacterRigComponent` remains the single visual
owner for all actors. Per archetype it chooses:

1. **Skeletal path:** the `SK_*` mesh **and** its skeleton's Animation Blueprint / anim assets all
   load successfully → show the `USkeletalMeshComponent`, hide the procedural parts.
2. **Procedural path (Milestone 9/10 rig):** any required asset is missing, fails to load, or has
   no skeleton → build and animate the existing primitive rig exactly as today.

All references load softly (`TSoftObjectPtr` / `LoadObject` with null checks), mirroring the
Milestone 11 `LoadOptionalMeshOrFallback` pattern. A partially installed pack (mesh present but
AnimBP missing) must degrade to the procedural rig rather than show a frozen reference pose.
Headless Linux UE 5.9 CI must compile and pass **with or without** the character asset pack.

### 2. Server-Driven 3D Equipment & Armor Visual Swaps (Phase 12B)

**2.1 Socket & attachment model.** Add sockets to `SKEL_Humanoid` (and matching attachment points
on the procedural rig's joint pivots for fallback mode):

| Slot | Attachment | Skeletal socket | Procedural-rig fallback anchor |
| --- | --- | --- | --- |
| `weapon` | `UStaticMeshComponent` attached to socket | `socket_hand_r` | `RightShoulderPivot` (existing weapon parts) |
| `head` | `UStaticMeshComponent` (or leader-pose skeletal piece) | `socket_head` | `HeadPivot` (existing `HelmDome`/`HelmVisor`/`HelmCrest`) |
| `chest` | Leader-pose `USkeletalMeshComponent` (`SetLeaderPoseComponent`) or material-section swap | — (skinned to `SKEL_Humanoid`) | Torso parts on `TorsoPivot` |
| `trinket` | Small `UStaticMeshComponent` | `socket_trinket` (belt/hip) | Hip/belt anchor on `PelvisPivot` |

Leader pose keeps chest armor deforming with the body animation without a second AnimBP.

**2.2 Item → visual mapping.** A client-side data table
(`/Game/Characters/Equipment/DT_EquipmentVisuals`, or a C++ table when the asset is absent) maps
each canonical `item_id` to its visual. All 9 equipment items from ADR-0008:

| `item_id` | Slot | Class | Visual |
| --- | --- | --- | --- |
| `iron_broadsword` | `weapon` | `warrior` | Iron broadsword mesh |
| `direwolf_fang_blade` | `weapon` | `warrior` | Fang blade mesh (uncommon tint/accent) |
| `apprentice_ash_staff` | `weapon` | `mage` | Ash staff mesh |
| `runed_frost_staff` | `weapon` | `mage` | Frost staff mesh with cool emissive crystal |
| `sanctified_mace` | `weapon` | `cleric` | Sanctified mace mesh |
| `sunsteel_warhammer` | `weapon` | `cleric` | Sunsteel warhammer mesh |
| `wolfhide_jerkin` | `chest` | Any | Wolfhide jerkin torso piece |
| `boarhide_helm` | `head` | Any | Boarhide helm |
| `aether_charm` | `trinket` | Any | Aethervale Charm pendant/amulet on belt |

- **Empty slot behavior:** an empty `weapon`, `head`, `chest`, or `trinket` slot shows **nothing**
  in that slot, so the model always matches the Character Sheet. In particular, an empty
  `weapon` slot shows bare hands with no weapon mesh (decided by Brent on 2026-12-21).
  Class-default body clothing (robes, vestments, under-armor) stays.
- **Unknown `item_id`:** ignored with a warning log; the slot keeps its previous visual or shows
  nothing. Never a null dereference.
- **Fallback mode:** in the procedural rig, equipment swaps toggle visibility/material of the
  existing primitive gear parts (e.g. sword parts vs. staff parts, helm parts on/off, chest tint),
  so the feature is testable in headless CI without any asset pack.

**2.3 Local player: driven by `InventorySync`.** The local `AAethervalePlayerCharacter` applies
`equipment` from every `InventorySync` (already parsed by `UAethervaleNetSubsystem` into
`Inv.Equipment.Weapon/Head/Chest/Trinket`). Because `InventorySync` is a full authoritative
snapshot, the visuals are idempotent: equip, unequip, swap, vendor buy/sell, quest reward, loot,
and login all converge to the same result. Visuals update only after the server confirms; the
client never predicts equipment.

**2.4 Other players: protocol analysis and decision.**

Showing another player's gear requires the server to send that player's equipment. Options:

| Option | Change | Version | Pros | Cons |
| --- | --- | --- | --- | --- |
| **A. No wire change** | None | `6` | Zero server risk; no redeploy coupling | Remote players always show class-default gear; other players' equipment is unknowable |
| **B. Minimal additive extension (accepted)** | Optional `equipment` object on `Spawn` for `kind == "player"`; new S -> C `EquipmentUpdate { entity_id, equipment }` broadcast to the zone when a player's equipment changes | **stays `6`** | Remote gear visible and live-updated; purely additive; old clients ignore unknown fields/messages; new clients treat a missing field as "unknown → class default" | Small server + QA change; `protocol/messages.md` gains an additive v0.6.1 note |
| **C. Version bump to `7`** | Same as B | `7` | Formally versioned | Breaks all existing clients (`HelloReject`) and forces lockstep redeploy for a cosmetic, ignorable field — disproportionate |

**Decision: Option B, keeping `protocol_version = 6`** (approved by Brent on 2026-12-21). The change is additive and
backward/forward compatible in both directions:

- **Existing client behavior:** `UAethervaleNetSubsystem` dispatches on known `type` strings and
  returns `true` for anything else, so an unknown `EquipmentUpdate` is ignored; unknown JSON
  fields on `Spawn` are likewise ignored.
- **Existing server behavior:** unchanged for old clients; a new client connected to an old server
  simply never receives `equipment` for remote players and renders class-default gear.
- An unsupported **client → server** message type in `InWorld` gets
  `Error { code: "bad_message" }`, so Option B deliberately adds **no** new client → server
  messages.

Wire shapes (to be locked in `protocol/messages.md` as an additive v0.6.1 addendum when
Phase 12B server work starts):

```json
{
  "type": "Spawn",
  "entity_id": 43,
  "kind": "player",
  "equipment": { "weapon": "runed_frost_staff", "head": null, "chest": "wolfhide_jerkin", "trinket": null }
}
```

```json
{
  "type": "EquipmentUpdate",
  "entity_id": 43,
  "equipment": { "weapon": null, "head": "boarhide_helm", "chest": "wolfhide_jerkin", "trinket": "aether_charm" },
  "server_tick": 1042
}
```

- `equipment` uses exactly the same four keys and `item_id`/`null` values as
  `InventorySync.equipment`.
- The server sends `EquipmentUpdate` only when a player's equipment actually changes (after
  `ItemEquip`, `ItemUnequip`, and any other path that changes equipment), to all **other**
  players in the zone; the owner already receives `InventorySync`.
- NPCs never carry `equipment`.
- `WorldSnapshot` stays unchanged (no per-tick equipment bandwidth).
- No gameplay, validation, or persistence change; SQLite `v4` unchanged.

**Alternatives considered and not chosen:**

- **Option A (no wire change):** rejected because remote players would always show class-default
  gear, so other players' equipment would never be visible.
- **Option C (bump `protocol_version` to `7`):** rejected because it would break existing clients
  (`HelloReject`) and force a lockstep redeploy for a cosmetic, ignorable field.
- **Empty `weapon` slot keeps the class-default weapon visible:** rejected in favor of showing bare
  hands, so the model always matches the Character Sheet.

### 3. Behavior & Life Polish (Phase 12C)

**3.1 Idle variations.** After a randomized `6–12 s` of continuous `Idle` (seeded per entity so
tests are deterministic), play one idle variation and return to the base idle:

- Humanoids: breathing (always-on subtle additive), weight shift, look-around (head/upper-body
  turn), stretch/adjust gear.
- Timber Wolf / Wild Boar: sniff, head shake, ear flick, tail motion.
- Training Dummy: unchanged apart from existing hit-shake.

**3.2 Player emotes — synced over existing zone chat (no new protocol message).**

| Command | Emote | Type |
| --- | --- | --- |
| `/wave` | Wave | One-shot |
| `/cheer` | Cheer | One-shot |
| `/bow` | Bow | One-shot |
| `/sit` | Sit down and stay seated | Persistent until movement/jump/combat |
| `/dance` | Dance loop | Persistent until movement/jump/combat |

- The client recognizes these commands in the chat input. For a recognized emote it sends the
  command text as a normal `ChatSend { channel: "zone", text: "/wave" }`; the server validates,
  rate-limits, and broadcasts it unchanged as `ChatBroadcast` (existing behavior).
- Every client receiving a `ChatBroadcast` whose trimmed, case-insensitive text is a known emote
  command plays that emote on the entity `from_entity_id` and renders a WoW-style emote line in the
  chat log (e.g. "Brent waves.") instead of the raw command. Unknown `/...` text is shown as
  ordinary chat.
- The sender plays the emote on receipt of its own `ChatBroadcast`, so all clients stay in sync
  and a rejected emote (e.g. `rate_limited`) never plays.
- Emotes play only while `alive` and not in `Attack`/`Cast`; any movement input or combat action
  cancels persistent emotes locally. Emotes are cosmetic and never affect server state.
- Trade-off: emotes share the chat rate limit (5 messages / 5 s) and appear as slash text to any
  client that does not implement emote parsing. A dedicated `Emote` message would avoid both but
  needs a new client → server message and server work; deferred unless Brent wants it.
- Fallback mode: the procedural rig approximates emotes with joint rotations (arm raise for wave,
  bow torso pitch, seated pelvis drop), so behavior is testable without assets.

**3.3 NPC ambient behavior (client-side, cosmetic).**

- **Captain Aldric (`quest_giver`):** guard idle with occasional salute/inspect-weapon loop and
  look-around. The server keeps him stationary; Milestone 12 does **not** add server-side NPC
  patrol movement (that would change authoritative positions).
- **Merchant Mara (`vendor`):** tending-wares loop (arranging goods, checking pack), occasional
  look-around.
- Friendly NPC ambient loops never move the actor from its authoritative position and never hide
  the overhead quest marker (`!` / `?`).

**3.4 Reaction animations.**

| Trigger (existing data) | Reaction |
| --- | --- |
| `CombatEvent.kind == "damage"` / `"dot_tick"` on entity (existing `TriggerHitReact`) | Short additive hit flinch; Training Dummy keeps its damped wobble |
| `AbilityUse` success → `CombatEvent` with a spell `ability_id` (`TriggerCombatAnimation(true)`) | Cast windup/release instead of a single generic cast |
| `CombatEvent.kind == "death"` / `state == "dead"` | Death collapse, hold final pose |
| `LootPickup` success / `E` on a loot bag | Brief loot/kneel gesture on the local player |
| `E` interact with Captain Aldric or Merchant Mara (`AAethervalePlayerController::HandleLootNearby`) | NPC turns to face the interacting player (smooth yaw blend, clamped) and plays a greeting nod; returns to its spawn yaw when the player moves beyond `5.0 m` or closes the dialog. The local player plays a short interact gesture. |

All reactions are driven by data the client already receives; no protocol change.

### 4. Asset Pipeline, Licensing & Budgets

- **Pipeline reuse:** Character meshes, skeletons, animations, and equipment meshes ship as new
  packs in the Milestone 11 `client-ue/Content/asset_manifest.json`, fetched and verified by
  `scripts/fetch_assets.py` (SHA-256 before extraction, `--verify`, `--ci-skip`, traversal
  rejection). Proposed pack ids: `characters-humanoid-anims` (extract to
  `client-ue/Content/Characters`) and `characters-creatures-equipment` (extract to
  `client-ue/Content/Characters`). Release tag `assets-m12-v1`.
- **Licensing:** CC0 / MIT / CC-BY 4.0 only, listed in `allowed_licenses`; every asset recorded in
  `client-ue/Content/THIRD_PARTY_LICENSES.md` with author/source and pack id. No Fab/Marketplace
  EULA-restricted assets.
- **Repo size:** committed binary assets stay `< 50 MB` in total; character packs are fetched, not
  committed (small derived `.uasset` files follow the same rule as Milestone 11).
- **Performance budget (M-series macOS, Metal):** `>= 60 FPS` at 1080p and 1440p, within the
  ADR-0012 budgets (draw calls `<= 1,500`, visible triangles `<= 6 M` / `8 M`, GPU memory
  `<= 2.0 GB` / `2.5 GB`, game thread `<= 8 ms`). Character targets: humanoid LOD0 `<= 15,000`
  tris with LOD1–LOD3; creatures LOD0 `<= 8,000` tris; each attached equipment mesh
  `<= 1,500` tris; animation update-rate optimization / `OnlyTickPoseWhenRendered` for distant
  characters.

| Metric | 1080p | 1440p |
| --- | --- | --- |
| Frame rate | `>= 60 FPS` | `>= 60 FPS` |
| Humanoid LOD0 | `<= 15,000` tris | `<= 15,000` tris |
| Creature LOD0 | `<= 8,000` tris | `<= 8,000` tris |
| Equipment mesh | `<= 1,500` tris each | `<= 1,500` tris each |
| Game-thread frame time | `<= 8 ms` | `<= 8 ms` |

- **CI:** The 5 checks (Rust server, Rust QA harness, End-to-end server + QA suite, UE Core C++ &
  Python, UE 5.9 Compile & Automation Tests) remain the merge gate, run without fetched packs
  (fallback mode). New headless UE 5.9 Automation Tests cover skeletal-vs-procedural selection,
  partial-pack degradation, equipment mapping (all 9 items, empty and unknown ids), emote command
  parsing, and reaction triggers.

## Consequences

- **Positive:** Players, friendly NPCs, and mobs move from primitive articulated rigs to real
  skeletal characters with proper animation; equipped gear finally shows on the model, completing
  the ADR-0008 deferral; idle variation, emotes, NPC ambient behavior, and reactions make Zone 1
  feel inhabited.
- **Trade-offs:** Adds another optional asset-fetch pack; skeletal animation adds authoring and
  retargeting work; Option B touches the server and protocol docs with a small additive change;
  chat-carried emotes share the chat rate limit.
- **Risks & mitigations:** Missing or partial packs must never break CI (strict fallback to the
  procedural rig, including partial-pack detection); retargeting artifacts are checked visually on
  M-series macOS; leader-pose chest armor must not add noticeable game-thread cost.
- **Unchanged:** `protocol_version = 6` (Option B adds only optional/ignorable data), SQLite
  `v4`, server gameplay rules, authoritative movement, and all existing Rust QA E2E scenarios
  (which must keep passing; new scenarios cover `EquipmentUpdate` if Option B is approved).
