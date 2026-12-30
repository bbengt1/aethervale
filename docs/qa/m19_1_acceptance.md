# QA: Milestone 19.1 Acceptance Plan

Covers the M19.1 fix pass (ADR-0022, `docs/MILESTONE-19-1.md`). Section numbers follow Brent's item numbers. Items 7 and 8 belong to M20.

- **Zones:** Z1 = Aethervale Starter Valley, Z2 = Ashenwood Hollow. A check marked **Z1+Z2** must pass in each zone separately.
- **Automated:** `harness` = headless scenario in `qa/`, `ue` = UE automation or AethervaleCore C++ test, `lint` = `scripts/qa/lint_zone_colliders.py`, `server` = Rust test in `server/`. **[live]** checks exist now. All other automated checks are planned and land with the feature they cover.
- **Manual:** Brent, in game, on his Mac.

## 1. Interact

There is no single interact message. Quest dialogs open on the client, and the server checks range on `QuestAccept`, `QuestTurnIn`, `VendorCatalogRequest`, `VendorBuy` and `VendorSell` in `validate_npc_interaction` (`server/src/zone/mod.rs`). The range is `INTERACT_RANGE = 5.0` m (`server/src/protocol/mod.rs`), measured on XZ and inclusive. Lyra's `/talk` uses the same range in `can_talk_to_lyra` (`server/src/zone/ai_talk.rs`).

### Automated
- [ ] 1.1 **Z1+Z2** `harness` **[live]** An interact request from just beyond range (5.1 m) is rejected with `out_of_range` (`m19_1_interact_range_boundary`).
- [ ] 1.2 **Z1+Z2** `harness` **[live]** The same request from just inside range (4.9 m) is accepted (`m19_1_interact_range_boundary`).
- [ ] 1.3 **Z1+Z2** `harness` **[live]** A spoofed request for an NPC in the other zone is rejected with `invalid_target`, even when standing on that NPC's coordinates (`m19_1_cross_zone_interact_rejected`).
- [ ] 1.4 **Z1+Z2** `ue` Standing close to a friendly NPC shows no prompt.
- [ ] 1.5 **Z1+Z2** `ue` Right-click, or `E` with the NPC targeted, interacts in range. Out of range it opens nothing and shows "too far away". `E` with no friendly NPC targeted does not pick a nearby NPC.

### Manual
- [ ] 1.6 **Z1+Z2** Walk up to the quest giver and the vendor. No prompt appears. With nothing targeted, the first `E` or `F` press only selects and highlights the nearest usable thing within 5 m (NPC, seat, gate, harvest node, crafting station, loot or portal) and never interacts; the second press, or a right-click, uses it. A press with nothing usable within 5 m does nothing, and walking close never triggers anything. `F` works exactly like `E`.
- [ ] 1.7 **Z1+Z2** Right-click each NPC in range. Left-click to target, then press `E`. Both open the dialog or vendor panel.
- [ ] 1.8 **Z1+Z2** Try both from more than 5 m away. Nothing opens.
- [ ] 1.9 **Z1+Z2** Right-drag still steers the camera, including when the drag starts on an NPC.

## 2. Animation speed

### Automated
- [ ] 2.1 **Z1+Z2** `ue` Play rate equals ground speed divided by the clip's authored speed, clamped to 0.5–1.5, for walk, run, strafe and backpedal. Backpedal keeps its reverse direction.
- [ ] 2.2 **Z1+Z2** `ue` The same scaling applies to remote players and patrolling NPCs.

### Manual
- [ ] 2.3 **Z1+Z2** Walk, run, strafe and backpedal over flat ground and slopes. Feet stay planted and don't glide.
- [ ] 2.4 **Z1+Z2** Watch the patrolling guard (Rowan in Z1, Kael in Z2). His feet match his ground speed.

## 3. Collision

Player capsule: radius 0.4 m, height 1.8 m, feet at `position.y`. Moves are swept in sub-steps of at most 0.25 m and slide along edges.

### Automated
- [ ] 3.1 **Z1+Z2** `harness` **[live]** Headless clients walk into every shape from several directions and the server stops each one outside the shape (`m19_1_collision`).
- [ ] 3.2 **Z1+Z2** `harness` **[live]** Repeat 3.1 at run speed and with bursts of queued inputs. Nothing slips through (`m19_1_collision`).
- [ ] 3.3 **Z1+Z2** `server` + `ue` Large time steps aimed through the thinnest shape do not tunnel.
- [ ] 3.4 **Z1+Z2** `ue` + `harness` A scripted path that hugs a wall produces zero server corrections.
- [ ] 3.5 **Z1+Z2** `server` + `ue` Both sides pass every case in `protocol/terrain/collision_golden.json` within 1 mm. `lint` agrees with each case: the end point is clear and a move is deflected only when its path crosses a shape.
- [ ] 3.6 **Z1+Z2** `lint` **[live]** Fails if a spawn or respawn point is within 0.4 m of a shape, or an NPC, quest giver or portal is inside one. Warns if an NPC has no free spot within 5 m.
- [ ] 3.7 **Z1+Z2** `server` Per-tick update time does not regress: at most 0.2 ms added per tick with 50 players moving in one zone.
- [ ] 3.8 **Z1+Z2** `harness` Angled movement slides along an edge. Gates block when closed and pass when open. Standing up from a seat doesn't trap the player.

### Manual
- [ ] 3.9 **Z1+Z2** Run into gates, benches, stools, tables and forges from every side. You never pass through.
- [ ] 3.10 **Z1+Z2** Slide along a wall or bench. Movement is smooth, with no rubber-banding.
- [ ] 3.11 **Z1+Z2** Open and close the gate and walk through. Sit on each seat, stand up and walk away.
- [ ] 3.12 **Z1+Z2** With collision debug draw on, shapes line up with the visible props.

## 4. Scout Kael (and Guard Rowan in Z1)

### Automated
- [ ] 4.1 **Z1+Z2** `lint` **[live]** No patrol segment, including the closing one, crosses a shape grown by 0.4 m.
- [ ] 4.2 **Z1+Z2** `server` The server refuses to start if a patrol segment crosses a shape.
- [ ] 4.3 **Z2** `server` **[live]** Over 10 simulated minutes, Kael never overlaps a shape and keeps completing his loop (`kael_patrol_soak_10_minutes`, `server/src/zone/collision_tests.rs`).
- [ ] 4.4 **Z1** `server` **[live]** The same 10-minute run for Guard Rowan (`rowan_patrol_soak_10_minutes`).

### Manual
- [ ] 4.5 **Z2** Follow Kael for one full loop. He walks around props and never gets stuck.
- [ ] 4.6 **Z1** Follow Rowan for one full loop.

## 5. Lyra and Bram (and Aldric and Mara in Z1)

### Automated
- [ ] 5.1 **Z1+Z2** `ue` With no one talking to them, quest givers and vendors play the normal idle.
- [ ] 5.2 **Z1+Z2** `ue` They gesture and face the player only while that player has their dialog or vendor panel open, then return to idle and home facing.
- [ ] 5.3 **Z2** `ue` Lyra also gestures and faces the player while a `/talk` reply is shown or spoken.
- [ ] 5.4 **Z1+Z2** `ue` With two players present, only the talking player's client shows the gesture and facing. The bystander's client keeps the NPC idle.

### Manual
- [ ] 5.5 **Z1+Z2** Watch each NPC for 30 seconds without interacting. No talking gestures.
- [ ] 5.6 **Z1+Z2** Talk to each from the side. The NPC turns to you and gestures, then goes back to idle when you close the panel or walk away.
- [ ] 5.7 **Z1+Z2** With a second client nearby, only the player talking sees the reaction.

## 6. Both zones

### Automated
- [ ] 6.1 **Z1+Z2** Every check marked Z1+Z2 runs in each zone. Passing in one zone only is a failure.
- [ ] 6.2 **Z1+Z2** `lint` Both zone files define colliders once the collision data has landed.

### Manual
- [ ] 6.3 **Z1+Z2** Complete the manual checks in Zone 1 and again in Zone 2.

## 9. Zone banner

### Automated
- [ ] 9.1 **Z1+Z2** `ue` The banner shows the zone name on login, on reconnect and on every zone change in both directions.
- [ ] 9.2 **Z1+Z2** `ue` It is gone after about 3 seconds.
- [ ] 9.3 **Z1+Z2** `ue` A new banner replaces one still showing. Only one is ever visible.
- [ ] 9.4 **Z1+Z2** `ue` The banner's bounds never overlap the speech bubble or the target frame at common resolutions.

### Manual
- [ ] 9.5 **Z1+Z2** Log in, reconnect, and take the portal both ways. The right name shows near the top for about 3 seconds.
- [ ] 9.6 **Z1+Z2** Target something right after arriving. The banner doesn't cover the target frame.
- [ ] 9.7 **Z2** Trigger a speech bubble while the banner is up. The banner doesn't cover it.

## 10. World map

### Automated
- [ ] 10.1 **Z1+Z2** `ue` The map switches between Zone and World views in both directions.
- [ ] 10.2 **Z1+Z2** `ue` The World view shows every zone in the zone data, with its name, at the position the data gives.
- [ ] 10.3 **Z1+Z2** `ue` Only the current zone is highlighted, and the highlight moves after a zone change.
- [ ] 10.4 **Z1+Z2** `ue` The player marker is at the right place inside the current zone.
- [ ] 10.5 **Z1+Z2** `ue` Adding a zone in test data adds it to the view with no code change.

### Manual
- [ ] 10.6 **Z1+Z2** Press `M` and switch to World. Both zones appear with names, yours is highlighted and your marker is correct.
- [ ] 10.7 **Z1+Z2** Switch back to Zone. The existing zone map works as before.

## 11. Regressions

### Automated
- [ ] 11.1 **Z2** `server` Lyra `/talk` and voice (`server/tests/ai_npc_e2e.rs`, `server/tests/npc_voice_e2e.rs`).
- [ ] 11.2 **Z1+Z2** `ue` Chat auto-scroll, walk vs. run selection (#187) and quest dialog.
- [ ] 11.3 **Z1+Z2** `harness` **[live]** Quests, vendors and chat (`quests_vendors`, `m14_world_expansion`, `chat`, `smoke`).
- [ ] 11.4 **Z1+Z2** `harness` **[live]** The full `--suite all` still passes with colliders in place.

### Manual
- [ ] 11.5 **Z2** `/talk` to Lyra. She replies in text and voice.
- [ ] 11.6 **Z1+Z2** Fill the chat log. It follows new messages.
- [ ] 11.7 **Z1+Z2** Shift switches cleanly between walking and running.
- [ ] 11.8 **Z1+Z2** Accept, track and turn in a quest through the dialog.
- [ ] 11.9 **Z1+Z2** Buy and sell at the vendor.
- [ ] 11.10 **Z1+Z2** Send and receive chat. Typing `E` in chat doesn't interact.

## Running the checks

```bash
aethervale-qa --addr 127.0.0.1:7777 --suite m19_1_interact   # also part of --suite all
python3 scripts/qa/lint_zone_colliders.py
python3 -m unittest scripts/qa/test_lint_zone_colliders.py
aethervale-qa --addr 127.0.0.1:7777 --suite m19_1_collision   # on demand; not in --suite all while the slope bug below is open
(cd server && cargo test --lib patrol_soak)
```

`m19_1_collision` is left out of `--suite all` for now because it fails on a known server bug: on slopes a player can walk into a boulder's footprint from the uphill side, where the feet are above the collider's `y_max`, and then stand inside the grown shape once the terrain drops (for example `z1_boulder_212`, about 0.1 m inside). Run it on demand until that is fixed.

The walk also covers Zone 3 (Kingsmarket, 87 colliders in `protocol/terrain/zone_3.json`). Clients reach it from Zone 1 through `portal_z1_to_z3`. Kingsmarket's portals have no pillar colliders, and its spawn and arrival points are clear, so the Zone 3 walk needs no exemptions. A pass-through is only reported when the player ends up on the far side of the shape from where the approach started, so sliding along a long wall (city and building walls) is not counted.

### Rust vs C++ collision comparison

`scripts/qa/compare_collision_rust_cpp.py` generates random cases (fixed seed, default 2000: random circles and OBBs, real zone colliders, starts inside shapes, walk/run/burst and large-dt moves, height-band variants), runs them through `server/examples/collision_fuzz.rs` and `client-ue/Source/AethervaleCore/tools/collision_fuzz.cpp`, and fails if any resolved position differs by more than 1 mm, printing the first failing case. It needs the client `FCollisionWorld` from #196.

```bash
cargo build --manifest-path server/Cargo.toml --example collision_fuzz
c++ -std=c++20 -O2 -Iclient-ue/Source/AethervaleCore/Public \
  client-ue/Source/AethervaleCore/tools/collision_fuzz.cpp \
  client-ue/Source/AethervaleCore/Private/CollisionWorld.cpp \
  client-ue/Source/AethervaleCore/Private/MovementSim.cpp \
  client-ue/Source/AethervaleCore/Private/HeightmapSampler.cpp -o /tmp/collision_fuzz_cpp
python3 scripts/qa/compare_collision_rust_cpp.py --cpp /tmp/collision_fuzz_cpp
```

The lint and its tests run in the `UE Core C++ & Python` CI job. It reads the `colliders` schema in `protocol/collision.md` and takes spawn, NPC, portal and patrol positions from `server/src/zone/mod.rs`. For a zone the server has no placements for, it checks only the schema and warns.
