# ADR-0022: Prop Collision, Targeted Interaction, NPC Behavior & Zone Presentation (Milestone 19.1)

- **Status:** Proposed (awaiting Brent's review)
- **Date:** 2026-12-29
- **Owner:** Aethervale Architect
- **Protocol / DB:** `protocol_version = 10` (**unchanged**, §4.4); SQLite `user_version = 5` (**unchanged**). Collision is data-only, added to the zone data files.
- **Scope doc:** [MILESTONE-19-1.md](MILESTONE-19-1.md)

## Context

After signing off Milestone 19 and the AI-voiced NPC side quest ([ADR-0021](ADR-0021-ai-voiced-npc.md)), Brent listed fixes from his playtest on Dec 29, 2026. This ADR covers the design for the fix pass, **Milestone 19.1**, which applies to **both Zone 1 (Aethervale Starter Valley) and Zone 2 (Ashenwood Hollow)**.

| # | Brent's request | Section |
| --- | --- | --- |
| 1 | Interact when clicked on or put into focus, not when close | §2 |
| 2 | Move animations look a little fast compared to the ground | §3 |
| 3 | Players walk through objects (gate, bench, stool, table, …); real physics should apply | §4 |
| 4 | Scout Kael walks through objects | §5 |
| 5 | Lyra and Bram look like they are talking to themselves | §6 |
| 6 | Everything done here should also apply to Zone 1 | Every section says "both zones" |
| 9 | A temporary header showing the zone name when entering a zone | §7 |
| 10 | The map gets a World view next to the Zone view (added by the Architect's task) | §8 |

(Items 7 and 8, the Player Economy, the city zone and walkable zone borders, go to the M20 draft; see §9.)

### What the code does today (read on `main` @ `ad6e0e7`)

- **Zones.** `protocol/terrain/zone_1.json` (`schema_version: 1`) and `zone_2.json` (`schema_version: 2`) describe terrain only: `name`, `bounds` (both zones `-100..100` on X and Z), `water_level`, `paths`, `golden_samples`, plus heightmap fields. **Neither file has props or collision.** The server embeds them at compile time (`include_str!` in `server/src/terrain/mod.rs`). The client reads zone files from `../protocol/terrain/` relative to `client-ue/` (for example `AAethervaleTerrainActor`).
- **Props.** The solid hub props Brent named are **server world objects**, defined in code, not data: `build_zone_1_world_objects` and `build_zone_2_world_objects` in `server/src/zone/mod.rs`, sent to clients in `WorldObjectSync` (Protocol v8, [ADR-0018](ADR-0018-living-world-and-social.md)).
  - Zone 1: Sanctuary Bench (`sanctuary_bench`, `(-3.0, -7.5)`), Campfire Stool (`campfire_stool`, `(3.0, -7.5)`), Oak Chair (`tavern_chair`, `(0.0, -9.0)`), Sanctuary Gate (`sanctuary_gate`, `(0.0, -14.0)`), Sanctuary Alchemy Table (`station_alchemy`, `(-7.5, -7.0)`), Sanctuary Forge (`station_forge`, `(7.5, -7.0)`), and 3 Silverleaf Herb nodes.
  - Zone 2: Outpost Bench (`outpost_bench`, `(-3.5, -7.5)`), Camp Stool (`campfire_stool`, `(3.5, -7.5)`), Outpost Gate (`outpost_gate`, `(0.0, -13.5)`), Outpost Alchemy Table (`(-8.0, -7.0)`), Outpost Forge (`(8.0, -7.0)`), Ashen Cap Mushroom and Iron Vein nodes.
  - The client builds their meshes in `AAethervaleWorldObjectActor` (`client-ue/Source/AethervaleClient/Private/AethervaleWorldObjectActor.cpp`). Some parts turn on UE collision (gate posts, gate leaf when closed, table top, forge base), but the player pawn does not use UE physics: `AAethervalePlayerCharacter` sets `MOVE_None` and moves itself with `SetActorLocation`. So UE collision on props never stops the player.
- **Movement.** The server moves players in `step_movement_on_terrain` (`server/src/zone/mod.rs`): one 50 ms step (`TICK_DT = 0.05`), clamped only to `ZONE_MIN_X..ZONE_MAX_X` / `ZONE_MIN_Z..ZONE_MAX_Z` (`-100..100`), with `y` snapped to terrain. Speeds: `WALK_SPEED = 2.5`, `RUN_SPEED = 7.0`, `BACKPEDAL_SPEED = 4.5` m/s (`server/src/protocol/mod.rs`). The client predicts with the matching `FMovementSim` (`client-ue/Source/AethervaleCore/Public/MovementSim.h`, same three speeds) and reconciles against the server. **Nothing blocks horizontal movement except the zone bounds.**
- **Interaction.** `E` runs `AAethervalePlayerController::HandleLootNearby`: nearest loot within 6 m, else the **nearest friendly NPC within 5.0 m** (`FindNearestFriendlyNpc(5.0)`), else a nearby portal, else the nearest world object. `F` (`FAethervaleHotkeys::Interact()`) interacts with the nearest world object. While a friendly NPC is within 5 m, a proximity prompt shows "Talk to <name> (Quests)" or "Browse <name> (Vendor)" next to an **"[E] Interact"** button (`SAethervaleZoneChatWidget`, `client-ue/Source/AethervaleClient/Private/AethervaleSlateWidgets.cpp`). Left-click selects a target (`HandleClickTarget`, a ray pick with `PickRadiusCm = 110`). **Right-click is used for camera steering** (`AAethervalePlayerCharacter`) and does not interact.
- **Server range checks.** NPC requests are checked by `validate_friendly_npc` (`server/src/zone/mod.rs`), which returns `OutOfRange` "NPC is out of range (… m > 5.00 m)" beyond `INTERACT_RANGE = 5.0` m. `/talk` to Lyra uses `planar_distance <= INTERACT_RANGE` in `can_talk_to_lyra` (`server/src/zone/ai_talk.rs`). World objects have their own ranges: `SEAT_INTERACT_RANGE = 2.5`, `DOOR_INTERACT_RANGE = 3.0`, `HARVEST_INTERACT_RANGE = 2.5`, `CRAFT_INTERACT_RANGE = 4.0`.
- **Patrols.** NPCs walk straight from waypoint to waypoint in the idle branch of the NPC AI (`server/src/zone/mod.rs`, around the `patrol_waypoints` step) using `step_towards` at `NPC_PATROL_SPEED = 1.8` m/s. Patrol loops: **Outpost Scout Kael** (Zone 2, `1_000_108`, `ARCHETYPE_GUARD`) `(-8,-8) → (8,-8) → (8,5) → (-8,5)`; **Sanctuary Guard Rowan** (Zone 1) `(-8,-8) → (8,-8) → (8,6) → (-8,6)`; plus small idle loops for Timber Wolves and Wild Boars (Zone 1) and Ashen Stalkers (Zone 2).
- **NPC idle animation.** `UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath` returns `UAL1_StandardIdle_Talking_Loop` as the **idle clip** for `NpcQuestGiver` and `NpcVendor` archetypes. That covers Ranger Lyra (`1_000_100`) and Quartermaster Bram (`1_000_101`) in Zone 2, and Captain Aldric and Merchant Mara in Zone 1. The existing test "Friendly NPC idle loops Idle_Talking_Loop" (`AethervaleClientTests.cpp`) asserts this. So the NPCs gesture as if talking all the time. Facing already exists client-side: `BeginNpcInteraction` calls `NpcRig->BeginFaceTarget(...)`, and `UpdateNpcInteraction` calls `UpdateFaceTarget` until the dialog closes or the player is more than 5 m away.
- **Locomotion play rate.** The rig sets `SetPlayRate(1.0f)` (or `-1.0f` for reverse backpedal) for locomotion, so clips always play at authored speed. Locomotion state uses `WalkSpeedThresholdCm = 10` and `RunSpeedThresholdCm = 300` in `AethervaleCharacterRigComponent.cpp`. The walk-mode fix is PR #187 (`f698499`, open).
- **Zone entry.** On login the client appends "[System] Entered Zone %d: %s. …" to chat, and on `ZoneTransfer` "[System] Entered Zone %d: %s.". `ZoneTransfer` carries `zone_name`. There is no on-screen banner.
- **Zone names differ.** The server (`ZONE_1_NAME`) and the data files call Zone 1 **"Aethervale Starter Valley"**, but the client UI calls it **"Aethervale Meadow"** (`FAethervaleMapProjection::GetZoneDisplayName` in `AethervaleMinimap.cpp`, `AethervaleSocialWidget.cpp`, `AethervaleZonePropsActor::GetActivePortalDestinationName`).
- **Map.** A map already exists: the `M` key toggles the full-zone world map overlay `SAethervaleWorldMap` (`client-ue/Source/AethervaleClient/Private/UI/AethervaleWorldMap.cpp`, ADR-0014 Phase 13B), which shows the current zone's bounds, landmarks, roads, player marker and blips, and there is a top-right minimap. There is no view of all zones together. **No data places zones relative to each other in the world**: each zone uses its own local coordinates.

## Decisions

| # | Topic | Decision |
| --- | --- | --- |
| D1 | Interaction | WoW model: right-click a friendly NPC, or press `E` while that NPC is the current target. Still requires server range. The proximity-only prompt goes away. Client-only. |
| D2 | Foot sliding | Locomotion clip play rate scales with measured ground speed relative to the clip's authored speed, clamped to 0.5–1.5. Depends on #187. |
| D3 | Collision | Server-authoritative 2D circles and oriented boxes on XZ with a Y height band, stored in each zone's data file. Resolution **slides along edges** (not a hard stop). Client predicts against the same shapes. |
| D4 | Collision data | Machine-checkable JSON in the zone file, loaded by the server, the client and the lint scripts. **No protocol version bump.** |
| D5 | Shared math | One golden test-case file, `protocol/terrain/collision_golden.json` (new), whose header holds the binding constants below, run by both the Rust server tests and the UE/C++ core tests. |
| D6 | NPC pathing | Patrols route around the same shapes through detour waypoints. **Server startup fails** if any patrol segment crosses a collider. CI lint does the same check. No navmesh. |
| D7 | NPC talking | Quest givers and vendors idle normally; the talking loop plays only while engaged with a player, and the NPC faces that player. Facing is **client-only cosmetic** in M19.1. |
| D8 | Zone banner | Large zone name near top-center, fades out at about 3 s, on login (including reconnect), respawn into the world and every zone change. |
| D9 | World map | Add a **World** view beside the existing **Zone** view of the `M` map, built from zone data. |

## Design

### 1. Both zones

Every decision below applies to Zone 1 and Zone 2. Data, tests and QA checks are written per zone, and a check that passes in only one zone does not count.

### 2. Interaction: click or target, not proximity (item 1) — Client Dev

- **Right-click** on a friendly NPC (quest giver or vendor): selects it as the target and interacts, if the player is within the NPC's interact range. A right-click **drag** still steers the camera as today; only a right-click released within the same small movement tolerance the left-click uses (8 px in `PlayerTick`) counts as a click. The pick uses the same ray test as `HandleClickTarget`.
- **`E`** interacts with the **current target** (`CurrentTargetId`) if it is a friendly NPC. If the current target is not a friendly NPC, `E` keeps today's loot / portal behavior, but **no longer picks the nearest friendly NPC by proximity**.
- **Range:** the client uses the same 5.0 m as the server's `INTERACT_RANGE`. Out of range, the client shows a "too far away" message and sends nothing. The server checks stay exactly as they are (`validate_friendly_npc`, `can_talk_to_lyra`), so a modified client is still rejected with `OutOfRange`.
- **Remove** the proximity prompt for friendly NPCs ("Talk to … (Quests)" / "Browse … (Vendor)" and its "[E] Interact" button). Loot, portal and world-object (`F`) prompts are unchanged.
- **Hover feedback (optional polish):** hovering a friendly NPC in range may change the cursor. Not required for acceptance.
- **Protocol:** no change. Quest dialogs open locally today, and vendor requests already carry the NPC id and are range-checked by the server.
- World objects (seats, gates, harvest nodes, stations) stay on `F` in M19.1 (see open questions).

### 3. Foot sliding (item 2) — Client Dev

- For each locomotion clip, measure (or author) its **ground speed** `v_clip`: the speed at which the feet stay planted at play rate 1.0.
- Play rate = `clamp(v_ground / v_clip, 0.5, 1.5)`, where `v_ground` is the measured horizontal speed the rig already receives (`SetHorizontalSpeedCmPerSec` / `CurrentSpeedCmPerSec`). Backpedal keeps its negative sign.
- Applies to the local player, remote players and patrolling NPCs, in both zones.
- Depends on **#187** landing first, so walk mode selects the walk clip before the rate is matched.

### 4. Static-prop collision (item 3) — Server Dev (validation + data), Client Dev (prediction + debug draw), QA

#### 4.1 Shapes

Each collider is a 2D shape on the **XZ plane** (wire coordinates are Y-up, meters) with a vertical band:

- `circle`: `center: [x, z]`, `radius`.
- `box`: `center: [x, z]`, `half_extents: [hx, hz]`, `yaw` (radians, same convention as world-object `yaw`).
- Both: `y_min`, `y_max` (world Y). A mover is blocked only if its body overlaps the band. Ground-level props use the terrain height at the prop as the base.
- Optional `world_object_id`: links the shape to a server world object so its state can switch the shape (§4.6).
- The data stores the prop's own footprint. Shapes are grown by the player radius before the test (§4.1a).

#### 4.1a Binding constants (agreed with Server Dev)

These are the binding spec for server validation, client prediction and the lint scripts:

| Constant | Value |
| --- | --- |
| Player shape | Capsule, **radius 0.4 m**, **height 1.8 m**, feet at `position.y` |
| Height overlap | A collider blocks only when the heights overlap **strictly**: `pos.y < y_max && pos.y + 1.8 > y_min`. Standing on top of a shape, or passing under it, does not block. |
| Shape growth | Shapes are grown by 0.4 m before the test: a circle uses `r + 0.4`; a box adds 0.4 to each half size, with **rounded corners**. |
| Sweep | Movement is swept in **sub-steps of at most 0.25 m**, and slides along edges. |

NPCs use the same capsule and constants for M19.1, so players and NPCs share one resolution function.

#### 4.2 Data schema (new `colliders` array in each zone file)

```json
{
  "colliders_version": 1,
  "colliders": [
    {
      "id": "z1_sanctuary_bench",
      "shape": "box",
      "center": [-3.0, -7.5],
      "half_extents": [0.26, 0.85],
      "yaw": 0.0,
      "y_min": 0.0,
      "y_max": 1.0,
      "world_object_id": 3000001,
      "source": "sanctuary_bench"
    },
    {
      "id": "z1_campfire_stool",
      "shape": "circle",
      "center": [3.0, -7.5],
      "radius": 0.28,
      "y_min": 0.0,
      "y_max": 0.46,
      "world_object_id": 3000002,
      "source": "campfire_stool"
    }
  ]
}
```

The numbers above are illustrative, taken from the mesh sizes in `AethervaleWorldObjectActor.cpp` (bench seat about 0.52 × 1.70 m); Server Dev sets final values from the meshes. Unknown fields are rejected by the lint. `colliders_version` versions the collider schema on its own, separate from the terrain `schema_version` (1 for Zone 1, 2 for Zone 2).

#### 4.3 Authoring

- A new script, `protocol/terrain/generate_zone_colliders.py` (new), writes the `colliders` array for a zone from a small per-zone table of prop footprints keyed by `template_id`, placed at the world-object positions and yaws. Because the world objects are defined in Rust today, the script's table is checked against the server's `WorldObjectSync` output by the lint (same ids, positions and yaws), so the two cannot drift apart silently.
- Client-only scenery from `AAethervaleZonePropsActor` (trees, boulders, tents, crates, campfires, signposts) and Fab placements can be added to the same array by hand or by extending the script. Which scenery blocks is an open question (§10).

#### 4.4 Versioning: data-only, no protocol bump

**Decision: no `protocol_version` bump.** The shapes never travel over the wire. Server, client and lint scripts all load the same JSON from the repository, and the server embeds it at compile time. A protocol bump would force every client to update for a change that no message carries. The risk is a client built from a different checkout than the server; that already exists for terrain heights (ADR-0004), and the same rule applies: client and server are built from the same commit. `colliders_version` lets loaders reject a schema they do not understand.

#### 4.5 Resolution: slide along edges

- Movement stays a sequence of fixed 50 ms steps. Each step's move is resolved against nearby shapes: if the straight move ends inside an inflated shape, the remaining motion is projected onto the shape's edge (tangent for a circle, the box edge for a box) and applied, then resolved again against other shapes (up to 3 iterations). Head-on motion stops at the surface; angled motion slides.
- **No tunneling:** a run step is 7.0 × 0.05 = 0.35 m, and several queued inputs can be simulated in one tick (`MAX_MOVE_INPUTS_PER_TICK = 3`). Each move is swept in **sub-steps of at most 0.25 m** (§4.1a), and each sub-step slides along edges.
- The server never "corrects" a client that predicted correctly: because both sides run the same math on the same data, a client hugging a wall gets zero corrections.
- **Starting inside a shape:** a seated player stands up at the seat's position (`stand_up_player`), and a saved position from before M19.1 could be inside a new shape. A mover that starts inside a shape is pushed out along the shortest direction instead of being stuck.
- **Shared golden cases:** `protocol/terrain/collision_golden.json` (new) has a header holding the binding constants from §4.1a and lists cases of `{ zone or inline shapes, start, inputs or delta, expected resolved position }`, covering head-on stops, slides along box edges and circles, corners, gate openings, starting inside a shape, height-band misses, and swept fast moves. The Rust server tests and the UE/C++ core tests both run every case and must match within 1 mm.

#### 4.6 Doors and seats

- **Gates** are doors that toggle between `"closed"` and `"open"` (`WorldObjectInteract`, auto-close after 60 s). The gate leaf blocks only while closed; the gate posts and side fences always block. Shapes with `world_object_id` pointing at a door are active only while that door is closed. The client already knows door state from `WorldObjectSync` / `WorldObjectUpdate`.
- **Seats:** sitting snaps the player onto the seat, which is allowed because sitting is an interaction, not movement. Standing up puts the player inside the seat shape, handled by the push-out rule above.
- Interacting with a prop must still be possible from outside its shape: the lint checks that each interactable prop has a reachable point within its interact range outside all shapes.

#### 4.7 Performance budget

- Shapes are stored in a **uniform spatial grid** (proposed 4 m cells) per zone, built at load. Each movement step queries only the cells the swept move touches.
- Budget: collision adds at most **0.2 ms per server tick** with 50 players moving in one zone, measured before and after. Client prediction cost is negligible at the same shape counts (tens of shapes per zone).

#### 4.8 Debug draw

Client Dev adds a console toggle (new, e.g. `aethervale.Collision.Debug 1`) that draws the loaded shapes in the world.

### 5. NPC pathing (item 4) — Server Dev

- Patrol movement (`step_towards` toward the next `patrol_waypoints` entry) resolves against the same shapes with the same slide function, using the same 0.4 m radius (§4.1a).
- **Simple avoidance:** where a straight segment between waypoints crosses a shape, the patrol gets **detour waypoints** around it, forming a small waypoint graph. No navmesh in M19.1.
- **Startup check (Server Dev proposal, accepted):** when the server builds each zone, it checks every patrol segment (including the closing segment back to the first waypoint, and detours) against that zone's colliders, inflated by the NPC radius. If any segment crosses a collider, **the server logs the NPC, segment and collider id and refuses to start.**
- Applies to Scout Kael, Guard Rowan, and the wolf, boar and stalker idle loops, in both zones. Chasing and leashing mobs also resolve against shapes so they cannot walk through props; if a chase gets stuck, the existing leash rules still apply.

### 6. Lyra and Bram "talking to themselves" (item 5) — Client Dev

- Quest givers and vendors (`NpcQuestGiver`, `NpcVendor`) use the normal `UAL1_StandardIdle_Loop` when idle. The existing test that expects `Idle_Talking_Loop` as their idle is updated.
- `UAL1_StandardIdle_Talking_Loop` plays only while the NPC is **engaged with the local player**: its quest dialog or vendor panel is open for this player (`InteractingNpcId`), or, for Lyra, a `/talk` reply is being shown or spoken (speech bubble or voice playback).
- While engaged, the NPC turns smoothly (yaw interpolation) to face the engaged player, reusing `BeginFaceTarget` / `UpdateFaceTarget`, and turns back to its home facing afterwards.
- **Facing is client-only cosmetic in M19.1.** The server does not send NPC facing changes for conversations, so other players may see the NPC facing a different way. Server-driven facing can come later if needed.
- With two players nearby, only the player who engaged the NPC sees it gesture and face them; a bystander's client keeps it idle.
- Applies to Lyra and Bram in Zone 2 and to Captain Aldric and Merchant Mara in Zone 1.

### 7. Zone entry banner (item 9) — Client Dev

- On entering a zone, the zone name fades in near top-center, holds, and fades out at about **3 s** total, WoW-style.
- Shown on **login, reconnect** (any login counts as entering a zone), respawn into the world, and every `ZoneTransfer`.
- A new banner **replaces** one still showing; banners never stack.
- It never covers the Lyra speech bubble or the target frame.
- Name source: the same name the client shows elsewhere for that zone. Because the client says "Aethervale Meadow" while the data and server say "Aethervale Starter Valley", Brent picks one (§10).

### 8. World map view (item 10) — Client Dev

- The existing `M` map (`SAethervaleWorldMap`) gets two views, **Zone** (today's view) and **World**, switched by a tab or toggle.
- The World view draws every zone at its place in the world, labeled with its name, highlights the player's current zone, and shows the player marker.
- Built from zone data, not hand-placed. Since no world placement exists today, each zone file gets a new optional `world_origin: [x, z]` (and optional `world_rotation`), defaulting to a layout proposed in M19.1 and confirmed by Brent.
- M20 adds the city zone and the border links between zones to this view.

### 9. Not in M19.1 (goes to the M20 draft)

- **Player Economy:** direct trade, mail and the Auction House.
- **A new city zone (Zone 3)**, where the Auction House naturally lives.
- **Linking zones by walkable borders** with server handoff between zones, so players can walk or run from one zone into the next. Zone 1, Zone 2 and the city will all connect this way. Fully seamless streaming, with no loading at the border, comes later.
- Navmesh pathing, server-driven NPC conversation facing, and collision for moving objects other than doors.

### 10. Open questions for Brent

1. **Zone 1 name:** "Aethervale Starter Valley" (data, server) or "Aethervale Meadow" (client UI)?
2. **World objects:** should right-click / targeted `E` also work on seats, gates, harvest nodes and crafting stations, or do they stay on `F`?
3. **Scenery:** should client-only scenery (trees, boulders, tents, crates, campfires, signposts) also block movement, or only the hub props?
4. **World map layout:** where does Ashenwood Hollow sit relative to the Starter Valley?

## Consequences

- `protocol_version` stays 10 and SQLite stays `user_version = 5`. Zone files gain `colliders` (and later `world_origin`), and a new shared file `protocol/terrain/collision_golden.json` is added.
- Players and NPCs can no longer walk through solid props. Props placed over spawn points, portals or patrol routes would now trap or block, so the CI data lint and the startup check guard against that.
- Server startup becomes stricter: bad patrol data stops the boot instead of letting an NPC clip through a prop.
- Interaction takes one extra step (target or click), which is the WoW behavior Brent asked for.
