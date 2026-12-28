# Milestone 17 QA Verification Checklist — Living World & Social

Mapped 1:1 to [docs/MILESTONE-17.md](MILESTONE-17.md) Acceptance Criteria (#1–#6) and [docs/ADR-0018-living-world-and-social.md](ADR-0018-living-world-and-social.md). Protocol bumps to **`protocol_version = 8`**; SQLite **`user_version = 4`** stays unchanged.

## Acceptance Criteria Checks

- [ ] **AC #1 — Protocol v8 & CI Green:**
  - `PROTOCOL_VERSION = 8` is enforced across `server/`, `client-ue/`, `protocol/messages.md`, and `qa/`; legacy `protocol_version = 7` clients receive a clean version-mismatch rejection.
  - SQLite `user_version` remains `4` with zero schema migrations and zero regression on existing character/inventory/quest persistence.
  - All **5/5 CI checks** pass headlessly on every Milestone 17 code PR (`Rust server`, `Rust QA harness`, `UE Core C++ & Python`, `End-to-end server + QA suite`, `UE 5.9 Compile & Automation Tests`), and `scripts/check_fab_leakage.py` remains clean.
- [ ] **AC #2 — Interactive Seats & `/sit`:**
  - On `LoginOk` and `ZoneTransfer`, server sends `WorldObjectSync` with every zone `seat`, `door`, and `harvest_node` snapped cleanly to `sample_terrain_height(zone_id, x, z)`.
  - Interacting with an unoccupied seat within `2.5 m` (via `[F]`/click or `/sit`) snaps the player to seat position + `seat_yaw`, sets authoritative `posture = "seated"`, and broadcasts `WorldObjectUpdate` (`occupied_by = Some(player_id)`) plus `WorldSnapshot` `posture = "seated"` to all zone clients.
  - Typing `/sit` away from any seat enters ground-sit (`posture = "seated"` in place, no seat occupied).
  - **Contention invariant:** Simultaneous `WorldObjectInteract` by two players for the same seat succeeds for at most one; the second client receives a clean rejection and does not overwrite `occupied_by`.
  - **Auto-stand & cleanup invariant:** Non-zero `MoveInput`, `AbilityUse`, combat damage taken, death, re-invoking `/sit` / interacting, `ZoneTransfer`, and abrupt TCP disconnect all transition `posture` back to `"standing"` and release `occupied_by = None` immediately.
- [ ] **AC #3 — Interactive Doors & Harvestable Nodes:**
  - Interacting with a `door` within `3.0 m` toggles `state` (`"closed" <-> "open"`) and broadcasts `WorldObjectUpdate` to all `InWorld` clients in the zone; optional auto-close timer returns it to `"closed"` cleanly.
  - Interacting with a `"ready"` `harvest_node` (*Silverleaf Herb* in Zone 1, *Ashen Cap Mushroom* & *Iron Vein* in Zone 2) within `2.5 m` grants 1–2 stackable resource items via `InventorySync`, marks the node `"depleted"` via `WorldObjectUpdate`, and respawns it to `"ready"` after `45 s`.
  - **Harvest race & bag-full invariants:** Two clients harvesting the same node on the same tick grant loot to only one player; harvesting with a full inventory fails cleanly without depleting the node.
  - Harvested herbs/mushrooms/ore are sellable at existing sanctuary vendors (*Merchant Mara*, *Quartermaster Bram*) with correct gold payout.
- [ ] **AC #4 — Authoritative 20 Hz Patrols & Living Wildlife:**
  - Friendly guards (*Sanctuary Guard Rowan* in Zone 1, *Outpost Scout Kael* in Zone 2) advance smoothly along closed waypoint loops (`~1.8 m/s`) with 4–6 s pauses on the authoritative 20 Hz server tick and match `sample_terrain_height` across clients.
  - **Hub NPC stability invariant:** Quest and vendor NPCs (*Captain Aldric*, *Merchant Mara*, *Ranger Lyra*, *Quartermaster Bram*) remain anchored at their hub coordinates so quest accept/turn-in and vendor trade never drift out of range.
  - Idle wildlife (*Timber Wolf*, *Wild Boar*, *Ashen Stalker*) roam deterministic loops (`<= 8 m` radius around `home_position` at `~1.8 m/s`), transition immediately to run-speed chase on aggro, leash cleanly back to `home_position` and resume patrol, and preserve Milestone 16 `-90°` ForestAnimals forward yaw and side-collapse death.
  - Client `AAethervaleRemoteCharacter` blends walk (`0.1..3.0 m/s`) vs. run (`> 3.0 m/s`) cleanly from server-reported speed.
- [ ] **AC #5 — 5-Player Parties & Social:**
  - Party lifecycle works end-to-end across up to 5 players (`PartyInvite`, `PartyInviteReceived`, `PartyInviteResponse`, `PartyLeave`, `PartyKick`, `PartySync`):
    - 6th invite rejected cleanly; duplicate/self/already-in-party invites rejected cleanly.
    - Unanswered invite expires automatically after `30 s` (or on inviter/invitee disconnect).
    - Leader leaving or disconnecting promotes the next member to leader; dropping to 1 member disbands the party and clears `PartySync` on remaining client.
    - Only the party leader can kick; kicked member is removed and receives cleared `PartySync`.
  - Cross-zone `/p` party chat (`ChatSend { channel: "party" }` → `ChatBroadcast`) delivers to all party members across Zone 1 ↔ Zone 2 (styled `#AAABFE` in UE client) and never leaks to non-party players.
  - **Combat credit & loot invariants (40 m radius, same zone):**
    - Killing a quest mob grants shared quest-kill credit to alive party members within `40 m` (and excludes members beyond `40 m` or in the other zone).
    - Party XP applies `+10%`/extra member bonus split; gold splits evenly; item loot follows round-robin ownership across eligible members.
  - UE 5.9 Party Unit Frames show up to 4 teammates (leader crown, class color, level, HP/resource bars, out-of-zone indicator, click-to-target) and Party Invite modal displays Accept/Decline + countdown.
- [ ] **AC #6 — Live M-Series macOS Playtest (Brent):**
  - Brent pulls `main`, rebuilds `AethervaleEditor` (and deploys/connects to updated Protocol v8 Rust server), and verifies:
    1. Sitting on sanctuary benches/stools (`[F]` and `/sit`), ground-sit, and auto-stand on movement/combat.
    2. Opening/closing sanctuary gates and gathering *Silverleaf Herb* / *Ashen Cap Mushroom* / *Iron Vein* (plus selling at vendor and 45 s respawn).
    3. Observing *Sanctuary Guard Rowan* (Zone 1), *Outpost Scout Kael* (Zone 2), and roaming wildlife patrolling smoothly while hub quest/vendor NPCs stay anchored.
    4. Party invite modal, Party Unit Frames, `/p` party chat, and shared combat credit/loot.

## Automated Verification Commands

```bash
# 1. Rust server unit tests (WorldObject, patrols, PartyManager, Protocol v8)
cargo test --manifest-path server/Cargo.toml

# 2. Rust QA harness unit & Protocol v8 integration tests
cargo test --manifest-path qa/Cargo.toml

# 3. Full live E2E server + multi-client QA harness suite
cargo run --manifest-path qa/Cargo.toml -- --addr 127.0.0.1:7777

# 4. UE core C++ & Python checks + Fab leakage guard
python3 scripts/test_fab_pipeline.py
python3 scripts/check_fab_leakage.py
```

## Phase Sign-Off Gates

- [ ] **Phase 17A Gate (Protocol v8 & Authoritative Rust Server):** `PROTOCOL_VERSION = 8`, `WorldObject` system (seats/doors/harvest nodes), 20 Hz guard & wildlife patrols, `PartyManager` (invite/accept/decline/leave/kick, `/p` chat, 40 m quest/XP/gold/round-robin loot), headless multi-client QA integration tests, and 5/5 CI green.
- [ ] **Phase 17B Gate (UE 5.9 Client — World Objects & `/sit`):** Protocol v8 client net layer, `AAethervaleWorldObjectActor` with interact prompts & state transitions, `/sit` seat snap + ground-sit + auto-stand, UE 5.9 automation tests, and 5/5 CI green.
- [ ] **Phase 17C Gate (UE 5.9 Client — Patrols & Party Social UI):** Patrol walk/run blending, WoW-style Party Unit Frames, invite modal, `/p` chat & slash commands, full headless multi-client QA pass, 5/5 CI green, and Brent's live MacBook Pro playtest sign-off.
