# Milestone 5 QA Checklist — Character Classes & Expanded Abilities (`protocol_version = 4`)

Tracks automated and manual verification against [docs/MILESTONE-5.md](./MILESTONE-5.md), [docs/ADR-0006-character-classes-and-abilities.md](./ADR-0006-character-classes-and-abilities.md), and [protocol/messages.md](../protocol/messages.md) (`v0.4`).

## Automated E2E Coverage (`qa/`)

| AC # | Acceptance Criterion | Automated Scenario(s) | Status |
|---|---|---|---|
| **AC #1** | Protocol `v0.4` (`protocol_version = 4`): legacy `1`/`2`/`3` rejected with `HelloReject { supported_version: 4 }`; `class_id`, `resource_type`, `resource`, `max_resource`, `effects`, `gcd_ms` serialized cleanly | `negative_protocol_and_framing`, `handshake_login_ping`, `protocol::tests::*` | Implemented (awaiting lockstep server) |
| **AC #2** | Class creation validation (`invalid_class` rejected), Warrior / Mage / Cleric `LoginOk` & remote `Spawn` HP/resource curves | `classes_creation_validation_and_resources` (`--suite classes`) | Implemented (awaiting lockstep server) |
| **AC #3** | Resource mechanics: Warrior 0 Rage -> `insufficient_resource` -> `heroic_strike` builds Rage -> `whirlwind` spends 30 Rage; Mage/Cleric start at 100 Mana | `classes_creation_validation_and_resources`, `combat_negative_rules` | Implemented (awaiting lockstep server) |
| **AC #4** | 1.0 s Global Cooldown (`gcd_ms = 1000`) & strict error precedence (`caster_dead` → `unknown_ability` → `on_cooldown` → `insufficient_resource` → `invalid_target` → `out_of_range`); removed M2–M4 legacy & cross-class abilities return `unknown_ability` | `combat_negative_rules`, `classes_creation_validation_and_resources` | Implemented (awaiting lockstep server) |
| **AC #5** | Status effects, AoE, root, DoT, and co-op healing: `shield_wall` buff in `WorldSnapshot.effects`, `frost_nova` AoE + `"frozen"` root on NPC, `holy_burn` `"burning"` `dot_tick`s, `flash_heal` >20 m `out_of_range` + in-range ally heal, `blessing_of_light` `"blessed"` `hot_tick`s | `combat_effects_aoe_root_dot_and_coop_heal` (`--suite combat_effects`) | Implemented (awaiting lockstep server) |
| **AC #6** | Combat progression & persistence: Warrior kills 3 Timber Wolves → Level 2 (`max_hp = 156`), `second_wind` self-heal, SQLite `PRAGMA user_version = 1 -> 2` migration preserves existing characters as `"warrior"` | `npc_roster_and_combat_progression`, `character_persistence_across_reconnect`, Server migration unit tests | Implemented (awaiting lockstep server) |
| **AC #7** | Client 3-class creator, class badges, procedural class props (sword+shield / staff / mace+tome), 4-slot dynamic action bar (`1`–`4`) with GCD sweep & Rage/Mana bar, ally click-targeting, buff/debuff timers | Godot headless CI (`--headless --quit`) + manual client smoke | Pending Client PR |

## Run Commands

```bash
# Unit tests & lint
cd qa && cargo fmt --check && cargo clippy --all-targets -- -D warnings && cargo test

# Full live E2E suite (16 scenarios) against running v0.4 server
cd qa && cargo run -- --addr 127.0.0.1:7777 --suite all
```
