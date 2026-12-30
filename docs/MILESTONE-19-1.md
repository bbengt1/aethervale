# Milestone 19.1: Playtest Fixes — Interaction, Animation, Collision, NPC Behavior, Zone Banner & World Map

- **Status:** Proposed (awaiting Brent's review)
- **Prerequisite:** Milestone 19 complete; PRs #184, #185 and #187 merged (19.1C animation work depends on #187)
- **Architecture:** [ADR-0022](ADR-0022-collision-and-interaction.md)
- **Protocol / DB:** `protocol_version = 10` and SQLite `user_version = 5` (**both unchanged**; collision is data-only)
- **Zones:** every item applies to **Zone 1 (Aethervale Meadow)** and **Zone 2 (Ashenwood Hollow)** (Brent's item 6).

## Overview & Goals
Fix the issues Brent raised in his Dec 29, 2026 playtest: interaction should happen on click or with a target instead of by proximity, feet should match ground speed, players and NPCs should not walk through solid props, Lyra and Bram should not look like they are talking to themselves, entering a zone should show its name, and the map should gain a World view.

## Phased Delivery Plan

### Phase 19.1A — ADR & Data Schema (Architect, Server Dev)
- ADR-0022 and this plan reviewed and accepted.
- `colliders` array added to `protocol/terrain/zone_1.json` and `zone_2.json`, with `colliders_version: 1`, using the agreed format: `{type:"circle", x, z, r, y_min, y_max}` or `{type:"obb", x, z, half_w, half_d, yaw_deg, y_min, y_max}`. It holds hub props and solid client scenery (tree trunks, boulders, tents, crates, campfires, signposts).
- `world_origin` added: Zone 1 `[0, 0]`, Zone 2 `[240, 0]`; Zone 3 `[120, -240]` is reserved for M20.
- Zone 1 display name changed to "Aethervale Meadow" in the zone data files, `ZONE_1_NAME` and `protocol/messages.md` (zone id unchanged).
- New authoring script `protocol/terrain/generate_zone_colliders.py`.
- New shared golden cases `protocol/terrain/collision_golden.json`, with the binding constants (capsule radius 0.4 m, height 1.8 m, strict height overlap, shapes grown by 0.4 m, sub-steps of at most 0.25 m) in its header.
- New CI data lint `scripts/qa/lint_zone_colliders.py` (new, from QA's #192; runs in the `UE Core C++ & Python` check): schema check, spawn/respawn/NPC/quest giver/portal placement check, interactable reachability check, patrol segment check, world-object drift check against the server's `WorldObjectSync`, a check that every linked `world_object_id` exists in that zone's world objects, and the same checks for scenery colliders.

### Phase 19.1B — Server Collision & NPC Pathing (Server Dev)
- Load colliders per zone into a spatial grid; resolve player movement with slide-along-edge and swept tests in `step_movement_on_terrain`.
- Push out movers that start inside a shape (standing up from a seat, old saved positions).
- Door-linked shapes follow gate open/closed state. A gate never closes onto a player or NPC: a close that would overlap a capsule is postponed until the gateway is clear.
- Patrols and NPC movement resolve against the same shapes; detour waypoints where needed.
- Startup check: the server refuses to boot if any patrol segment crosses a collider.
- Rust side of the golden-case tests.

### Phase 19.1C — Client Interaction, Animation, Banner, Prediction & Map (Client Dev)
- Right-click (without drag) / targeted `E` interaction on NPCs, seats, gates, harvest nodes and crafting stations; `F` stays as a world-object alias; untargeted `E` only selects the nearest interactable within 5 m (focus and highlight) and never interacts; remove the NPC proximity prompt.
- Locomotion play-rate scaling (after #187).
- Client prediction against the same collider data; C++ core side of the golden-case tests; collision debug draw.
- Quest giver / vendor idle and engaged talking, with facing; update the `Idle_Talking_Loop` tests for Aldric, Mara, Lyra and Bram.
- Zone entry banner.
- World view on the `M` map.

### Phase 19.1D — QA (QA)
- `docs/qa/m19_1_acceptance.md` (QA's acceptance plan, #192), headless scenarios in `qa/`, and a playtest pass in both zones.
- Brent's in-game check and sign-off.

## Acceptance Criteria

Each criterion is checked in **both zones**.

1. **Interaction (item 1).**
   - Right-clicking (without a drag) a usable target in range, or pressing `E` with that target selected while in range, interacts with it: an NPC opens its quest dialog or vendor panel; a seat, gate, harvest node or crafting station does what `F` does today.
   - `F` follows the same rule as `E`: untargeted, the first press selects and highlights the nearest seat, gate or station; a second press uses it. An untargeted `F` never interacts.
   - With nothing targeted, `E` selects the nearest interactable within 5 m as the target, putting it in focus and highlighting it, but does not interact. A second `E`, or a right-click, then interacts.
   - An untargeted `E` never opens a conversation, vendor window or object use.
   - Being close never interacts.
   - Doing either out of range shows a "too far away" message and opens nothing.
   - Walking close to an NPC shows no proximity prompt.
   - A headless client that sends an NPC request from out of range is still rejected by the server with `OutOfRange`.
   - Right-drag camera steering still works.
2. **Foot sliding (item 2).**
   - An automated test compares locomotion play rate with ground speed for walk, run, strafe and backpedal, and each is within tolerance of the clip's authored speed (within the 0.5–1.5 clamp).
   - Brent confirms in game that feet no longer slide.
3. **Prop collision (item 3).**
   - Headless clients walk into **every** blocker in both zones, including solid scenery (tree trunks, boulders, tents, crates, campfires, signposts), including at run speed and with large dt; none passes through (swept sub-steps of at most 0.25 m prevent tunneling).
   - A scripted wall-hugging path produces **zero server corrections** on the client.
   - Sliding along edges works: walking into a bench at an angle slides along it.
   - Gates block while closed and let players through while open.
   - Standing up from a seat never leaves the player stuck.
   - A gate never closes onto a player or NPC: with someone in the gateway when the auto-close fires, the gate stays open and closes after they step out.
   - Players and NPCs walk through grass, flowers and small ground clutter.
   - A CI data lint fails if any spawn, respawn, NPC, quest giver or portal is inside a shape.
   - No tick-time regression beyond the budget in ADR-0022 §4.7 (at most 0.2 ms per tick with 50 players).
   - The Rust and C++ core tests both pass every case in `protocol/terrain/collision_golden.json` with matching results, and the header constants match ADR-0022 §4.1a.
4. **NPC pathing (item 4).**
   - A CI lint fails if any patrol segment crosses a shape, and the server refuses to start in that case.
   - A 10-minute live run shows no NPC overlapping a shape.
   - Scout Kael (Zone 2) and Guard Rowan (Zone 1) complete their loops without walking through props.
5. **NPC talking (item 5).**
   - Lyra, Bram, Captain Aldric and Merchant Mara are idle when nobody is engaged, and the updated `Idle_Talking_Loop` tests assert it.
   - They gesture and face only the engaged player, while that player's dialog or vendor panel is open or a `/talk` reply is playing.
   - With two players nearby, only the player who engaged the NPC sees it gesture and face them.
6. **Zone banner (item 9).**
   - The banner shows on login, on reconnect (any login counts as entering a zone), and on every zone change, in both directions.
   - It fades out at about 3 s.
   - It never stacks: a new banner replaces the old one.
   - It never covers the speech bubble or the target frame.
   - Zone 1's banner reads "Aethervale Meadow", the same name as the data, server and client UI.
7. **World map (item 10).**
   - The `M` map has a World view next to the existing Zone view, switched by a tab or toggle, and switches either way.
   - Both zones appear in the right places, labeled with their names, and the player's current zone is highlighted: Aethervale Meadow at the origin, Ashenwood Hollow directly east, no overlap. The reserved Kingsmarket spot is north, between and above the two.
   - The player marker is correct in both zones.
   - The layout comes from the zone data files, not hand-placed positions.
8. **CI & playtest.** All CI checks pass on every PR, and Brent signs off after playing both zones.

## Test Plan
- **Server unit tests:** slide resolution, swept no-tunneling, push-out, door state and postponed gate close, grid queries, startup patrol check, golden cases.
- **UE automation / core tests:** interaction inputs, play rate vs ground speed, golden cases, NPC idle/engaged state, banner timing and replacement, map view switching.
- **QA harness (`qa/`):** new headless scenarios for walking into each blocker, out-of-range NPC interaction, and the 10-minute patrol run.
- **CI lint:** `scripts/qa/lint_zone_colliders.py` checks the collider schema, placement and patrols, in the `UE Core C++ & Python` check.
- **Manual:** Brent's playtest in both zones.

## Work Breakdown by Role
- **Aethervale Architect:** ADR-0022, this plan, reviews and merges.
- **Aethervale Server Dev:** 19.1A data and lint (with Architect), 19.1B collision, pathing, startup check.
- **Aethervale Client Dev:** 19.1C, including item 10.
- **Aethervale QA:** 19.1D checklist, harness scenarios, verification in both zones.

## Merge Order
1. #187 (walk/run animation fix), plus #184 and #185 if still open.
2. This docs PR (ADR-0022 and this plan).
3. 19.1A data schema, generator, golden cases and lint.
4. 19.1B server collision and pathing.
5. 19.1C client work (can start interaction, banner, talking and map in parallel; prediction waits for 19.1A data).
6. 19.1D QA checklist and scenarios, then Brent's sign-off.

## Risks
- **Client/server mismatch:** if prediction and validation differ, players rubber-band. Mitigated by the shared golden cases.
- **Trapped players:** shapes over seats, spawns or saved positions. Mitigated by the push-out rule and the placement lint.
- **Right-click conflict:** right-click also steers the camera; the click-vs-drag tolerance must keep steering smooth.
- **Patrol dead ends:** detours may need hand tuning; the startup check catches crossings but not ugly paths.
- **Decisions:** the Zone 1 name, interaction targets, scenery, world layout, NPC capsule and talking-idle test are decided in ADR-0022 §10; Brent can override them.

## Standing Rules
- Nothing merges unless every CI check passes.
- No weekend work: pause Saturday and Sunday, resume Monday.

## Not in M19.1
Goes to the M20 draft:
- **Player Economy:** direct trade, mail and the Auction House (item 7).
- **A new city zone (Zone 3).**
- **Linking zones by walkable borders** with server handoff, so players can walk or run between zones (item 8). The World map view gains the city and the border links in M20.
- Fully seamless streaming later.
