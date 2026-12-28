# Milestone 17: Living World & Social

- **Status:** Complete (signed off by Brent on 2026-12-28 on `main` @ `3d9f036`; PRs #129–#136)
- **Prerequisite:** Milestone 16 complete (`main` @ `c1138a7`)
- **Architecture:** [ADR-0018](ADR-0018-living-world-and-social.md)
- **Protocol / DB:** `protocol_version = 8` (bumped from `7`); SQLite `user_version = 4` (**unchanged**)

## Overview & Goals

Bring Aethervale's two zones to life with **interactive world objects** (sit-able sanctuary chairs/benches/stools unlocking `/sit`, toggleable sanctuary gates, and harvestable herb/ore nodes), **authoritative server-side NPC & wildlife patrols**, and **classic WoW-style 5-player parties** with party unit frames, `/p` party chat, shared quest-kill credit, and round-robin loot.

## Phased Delivery Plan

### Phase 17A — Protocol v8 & Authoritative Rust Server (`server/`, `protocol/`, `qa/`)
- Bump `PROTOCOL_VERSION` from `7` to `8` and document all v0.8 messages in `protocol/messages.md`:
  - `WorldObjectSync`, `WorldObjectInteract`, `WorldObjectUpdate`, `EmoteSit` (or `/sit` action), and `posture` on `WorldSnapshot` entities.
  - `PartyInvite`, `PartyInviteReceived`, `PartyInviteResponse`, `PartyLeave`, `PartyKick`, `PartySync`, and `channel: "party"` on `ChatSend` / `ChatBroadcast`.
- Implement zone `WorldObject` registries in Zone 1 & Zone 2 (seats near campfires/hubs, toggleable sanctuary gates, and harvestable *Silverleaf Herb* / *Ashen Cap Mushroom* / *Iron Vein* nodes with 45 s respawn and new vendor-sellable items in `server/src/items/`).
- Implement authoritative 20 Hz patrol loops for new friendly guards (*Sanctuary Guard Rowan* in Zone 1, *Outpost Scout Kael* in Zone 2) and idle roaming loops (`<= 8 m` radius) for wildlife (*Timber Wolf*, *Wild Boar*, *Ashen Stalker*), while keeping quest/vendor NPCs anchored and reliable.
- Implement server-wide in-memory `PartyManager` (max 5 players, 30 s invite timeout, leader transfer/auto-disband, cross-zone `/p` party chat, 40 m shared quest-kill credit, `+10%`/member party XP bonus split, even gold split, and round-robin item loot ownership).
- Add Rust unit tests and update the headless `qa/` harness for Protocol v8, interactive object seat/door/harvest invariants, patrol movement, and multi-client party flows.

### Phase 17B — UE 5.9 Client: Interactive World Objects & `/sit` (`client-ue/`)
- Update `UAethervaleNetSubsystem` and `AethervaleClientTypes` for Protocol v8 (`WorldObjectSync`, `WorldObjectUpdate`, `WorldObjectInteract`, `posture`).
- Implement `AAethervaleWorldObjectActor` with 3-tier Fab/CC0/engine fallback visuals, hover/proximity interact prompt (`[F] Sit`, `[F] Open Gate`, `[F] Gather Silverleaf`), and smooth state updates (door swing, depleted/respawned node visibility).
- Implement `/sit` emote and seat snap/stand-up transitions on both local and remote characters (`posture == "seated"`), verifying clean seat alignment and automatic stand-up on movement/combat.
- Add UE 5.9 headless automation tests for Protocol v8 serialization, seat occupancy/stand-up state, and harvest node state transitions.

### Phase 17C — UE 5.9 Client: Living Patrols & WoW-Style Party Social UI (`client-ue/`)
- Ensure smooth walk/run locomotion blending on `AAethervaleRemoteCharacter` for patrolling guards and roaming wildlife (preserving Milestone 16's `+Y` / `-90°` ForestAnimals yaw and side-collapse death).
- Build classic WoW-style **Party Unit Frames** on the left HUD (up to 4 teammates below the player frame: name, leader crown, class color, level, HP/resource bars, out-of-zone indicator, click-to-target).
- Build the **Party Invite modal** (`Accept` / `Decline` with countdown), target-frame "Invite to Party" button, slash commands (`/invite <name>`, `/leave`, `/kick <name>`, `/p <msg>`, `/sit`), and blue party chat styling (`#AAABFE`).
- Run full multi-client headless QA + Brent's live MacBook Pro playtest across both zones and deploy the updated Rust server on sign-off.

## Explicit Non-Goals / Out of Scope

- Persistent guilds, friend lists, whispers (`/w`), or player-to-player direct item trading (future Social milestone).
- Crafting stations / profession skill trees (harvested herbs/ore are stackable loot sellable to vendors for now).
- SQLite schema migrations (`user_version` stays `4`).
- Committing any Fab Standard License binaries (Milestone 16 MIT hygiene rules remain strictly enforced).

## Acceptance Criteria

Milestone 17 is done when all of the following are true:

1. **Protocol v8 & CI Green:** `PROTOCOL_VERSION = 8` is enforced across server, UE 5.9 client, and QA harness; all CI checks pass with zero regressions and `user_version` remains `4`.
2. **Interactive Seats & `/sit`:** Players can sit on sanctuary benches/stools via `F`/click or `/sit` (and ground-sit away from seats), other clients see them seated at the right facing angle, only one player can occupy a seat at a time, and moving/attacking/taking damage cleanly stands them up.
3. **Doors & Harvestable Nodes:** Interactive gates toggle open/closed across all clients in the zone; harvestable herbs/ore grant stackable items to inventory (sellable at vendors) and respawn after 45 s.
4. **Living Patrols:** Friendly guards patrol Zone 1 and Zone 2 smoothly, idle wildlife roam naturally and still aggro/chase/leash/die cleanly, and quest/vendor NPCs remain reliably interactable.
5. **5-Player Parties & Social:** Two+ clients can invite, accept, decline, leave, kick, chat via `/p` (even across Zone 1 ↔ Zone 2), see live Party Unit Frames, and share quest-kill credit, XP, gold, and round-robin loot within 40 m.
6. **Live Playtest (Brent):** Brent verifies interactive objects (`/sit`, gate, harvest), patrolling guards/wildlife, and party UI/chat live on his MacBook Pro and signs off Milestone 17.

## Work Breakdown by Role

- **Aethervale Architect:** ADR-0018, Milestone 17 spec, Protocol v8 contract review, PR reviews & merges.
- **Aethervale Server Dev:** Phase 17A (Protocol v8 wire types, `WorldObject` system, NPC/wildlife patrols, `PartyManager`, shared quest/XP/loot, Rust unit tests).
- **Aethervale Client Dev:** Phases 17B & 17C (Protocol v8 client net layer, `AAethervaleWorldObjectActor`, `/sit` posture, patrol walk/run blending, Party Unit Frames, invite modal, `/p` chat & slash commands).
- **Aethervale QA:** `docs/QA-MILESTONE-17-CHECKLIST.md`, Protocol v8 headless integration tests (multi-client party, seat contention, harvest cooldown, patrol motion), and Mac acceptance verification.
