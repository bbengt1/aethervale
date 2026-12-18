# Milestone 2 — Combat, NPCs & Character Persistence

## Goal

Turn Aethervale's Milestone 1 vertical slice into a playable fantasy MMO loop: players log in on
M-series Macs (Godot 4.8) to the Ubuntu Rust server, explore a richer starter zone populated with
authoritative NPCs (training dummy, wolves, boars), tab-target enemies, fight with WoW-style
abilities and floating combat numbers, gain XP and levels, and keep their character position and
progress across disconnects and server restarts.

Full wire details are locked in [protocol/messages.md](../protocol/messages.md) (`v0.2`,
`protocol_version = 2`) and persistence boundaries in
[docs/ADR-0003-character-persistence.md](ADR-0003-character-persistence.md).

## Scope

**In scope**
- **Protocol v0.2 (`protocol_version = 2`):** Extended `LoginOk`, `Spawn`, and `WorldSnapshot`
  with HP/max_hp/level/state/target, plus `TargetSelect`, `AbilityUse`, `AbilityCooldown`,
  `CombatEvent`, and `ProgressionUpdate`.
- **Authoritative NPCs & AI:** Deterministic starter roster (1 Training Dummy, 3 Timber Wolves,
  2 Wild Boars) running inside the 20 Hz zone loop with idle, aggro, chase, melee attack, leash,
  death, and respawn states.
- **WoW-style Tab-Target Combat:** Click or `Tab` to target nearby NPCs, target unit frame,
  action bar with 3 starter abilities (`1`: Melee Strike, `2`: Arcane Bolt, `3`: Mend),
  server-enforced range & cooldowns, out-of-combat regen, death/respawn, and floating combat text.
- **Character Persistence:** Embedded SQLite behind `CharacterStore` trait (ADR-0003), saving
  position, HP, level, and XP across disconnects and server restarts.
- **Starter Zone Polish:** Fantasy props/landmarks (trees, rocks, camp/banners, distinct NPC/player
  visual silhouettes and attack/hit feedback) using clean procedural or CC0 assets.

**Out of scope (Milestone 3+)**
- Accounts/passwords, character select screen, inventory/loot/equipment, quests, multiple zones,
  PvP, PostgreSQL migration, party/guild chat.

## Acceptance Criteria

Milestone 2 is done when all of the following are true:

1. Server boots with `protocol_version = 2`, spawns the deterministic starter NPC roster (1 Training Dummy, 3 Timber Wolves, 2 Wild Boars), and rejects `protocol_version = 1` clients with `HelloReject { supported_version: 2 }`.
2. Client can select/clear targets by clicking or pressing `Tab`, and displays a target unit frame with name, level, and live HP bar.
3. Player can cast `melee_strike` (1), `arcane_bolt` (2), and `mend` (3) from the action bar; server enforces range, cooldowns, alive state, and non-PvP rules, returning exact error codes on invalid casts.
4. Hostile NPCs aggro players within 10 m (or when attacked), chase, deal melee damage, leash and reset to full HP past 25 m from home, die at 0 HP, award XP to the killer, and respawn after their respawn timer.
5. Gaining enough XP levels the player up (`xp_to_next = level * 100`), increases `max_hp`, heals to full, and sends `ProgressionUpdate`.
6. When a player reaches 0 HP, they enter `dead` state (movement and abilities blocked) and automatically respawn at origin with full HP after 5 s.
7. Floating combat numbers and a player/target HUD reflect `CombatEvent` and `WorldSnapshot` updates live on both clients.
8. Character position, level, XP, and HP persist in SQLite across disconnects and full server restarts (and disk I/O never blocks the 20 Hz tick loop).
9. Headless `aethervale-qa` suite covers all M2 combat, targeting, cooldown/range negative tests, NPC kill/XP/level-up, and persistence across reconnect, running green in GitHub CI alongside `Rust server`, `Rust QA harness`, and `Godot client`.
10. CI is green on `main`.

## Work Breakdown by Role

### Architect
- [x] Lock `protocol/messages.md` v0.2 (`protocol_version = 2`) with combat, targeting, NPC, and progression schemas.
- [x] Write `docs/ADR-0003-character-persistence.md` (`CharacterStore` trait + SQLite M2 / Postgres M3+ seam) and `docs/MILESTONE-2.md`.
- [ ] Review all Milestone 2 PRs for protocol compliance, tick-loop non-blocking I/O, and horizontal-scaling cleanliness.

### Server Dev
- Bump `server/src/protocol/` to v0.2 (`protocol_version = 2`, new messages, error codes, combat constants).
- Add `server/src/persistence/` with `CharacterStore` trait + `SqliteCharacterStore` (`--db-path` / `AETHERVALE_DB_PATH`, WAL mode, `spawn_blocking` off the tick loop, autosave + leave + level-up + shutdown saves).
- Extend `server/src/zone/` with NPC entities, 20 Hz AI state machine (idle/chase/attack/leash/dead/respawn), targeting, ability execution (range, cooldowns, damage/heal, PvP rejection), out-of-combat regen, player death/respawn, and XP/leveling.
- Unit + integration tests for combat math, cooldowns, leashing, leveling, and SQLite persistence across restarts.

### Client Dev
- Bump `client/scripts/net/protocol.gd` and `network_client.gd` to `protocol_version = 2` and handle `TargetSelect`, `AbilityUse`, `AbilityCooldown`, `CombatEvent`, and `ProgressionUpdate`.
- Render NPCs (distinct visuals for Training Dummy, Timber Wolf, Wild Boar) with nameplates, health bars, dead visuals, and interpolation.
- Add click + `Tab` targeting, target selection ring, Player + Target unit frames, XP bar, and 3-slot action bar (`1` Melee Strike, `2` Arcane Bolt, `3` Mend) with cooldown overlays and floating combat numbers.
- Polish starter zone environment (camp/trees/rocks/landmarks) and update `client/tests/test_protocol.gd` for v0.2.

### QA
- Upgrade `qa/` to `protocol_version = 2` and add automated live M2 scenarios:
  - `combat`: target NPC, cast melee/ranged/heal, verify `AbilityCooldown` + `CombatEvent` + HP changes, kill wolf, verify XP + level-up.
  - `combat_negative`: `out_of_range`, `on_cooldown`, `invalid_target` (PvP + bogus ID), `unknown_ability`.
  - `persistence`: move + gain XP, disconnect, reconnect, verify saved position/XP/level restored.
- Keep all M1 suites green under v0.2 and verify live E2E CI job passes on PRs.
