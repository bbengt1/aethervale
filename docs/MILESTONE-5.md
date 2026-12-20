# Milestone 5 — Character Classes & Expanded Abilities

## Goal

Give Aethervale true RPG class identity and deeper MMO combat: players choose between **Warrior**,
**Mage**, and **Cleric** at character creation, each with its own HP scaling, resource pool
(**Rage** or **Mana**), **4 class-specific abilities** (`1`–`4`), a **1.0 s Global Cooldown (GCD)**,
**AoE** spells, **co-op friendly healing**, and server-authoritative **status effects** (damage
reduction buffs, roots, DoTs, and HoTs).

Wire details are locked in [protocol/messages.md](../protocol/messages.md) (`v0.4`,
`protocol_version = 4`) and design decisions in
[docs/ADR-0006-character-classes-and-abilities.md](ADR-0006-character-classes-and-abilities.md).

## Scope

**In scope**
- **Protocol v0.4 (`protocol_version = 4`):**
  - `class_id` (`"warrior"` | `"mage"` | `"cleric"`) in `CharacterCreate`, `CharacterSummary`,
    `LoginOk`, and player `Spawn` (plus `CharacterActionReject` reason `"invalid_class"`).
  - Resource fields (`resource_type`, `resource`, `max_resource`) in `LoginOk`, player `Spawn`, and
    `WorldSnapshot` player entries.
  - Active `effects` array (`[{ "id": String, "remaining_ms": u32 }]`) in `WorldSnapshot` entity
    entries, plus new `CombatEvent` kinds (`"effect_applied"`, `"effect_expired"`, `"dot_tick"`,
    `"hot_tick"`) and `Error` code `"insufficient_resource"`.
- **Server Class & Combat Engine (`server/`):**
  - `PRAGMA user_version = 1 -> 2` additive SQLite migration adding `class_id TEXT NOT NULL DEFAULT 'warrior'`.
  - Class stat scaling (`warrior`, `mage`, `cleric`), Rage generation/decay & Mana in/out-of-combat
    regeneration on the 20 Hz tick loop.
  - 12 class-bound abilities (4 per class), 1.0 s GCD + per-ability cooldowns, AoE radius checks
    (`whirlwind`, `frost_nova`), friendly-target healing (`flash_heal`, `blessing_of_light`), and
    status-effect ticking (`shield_wall`, `arcane_barrier`, `frozen` root on NPCs, `burning` DoT with
    kill-XP credit, `blessed` HoT).
  - Unit + integration tests covering migration v1→v2, all 3 classes, GCD, resource spend/reject,
    AoE, friendly heal, root, DoT kill credit, and HoT ticks.
- **Godot 4.8 Client (`client/`):**
  - Bump `protocol.gd` and `network_client.gd` to `protocol_version = 4` (`client_version = "0.5.0"`).
  - **Character Creation:** 3-class selector (**Warrior**, **Mage**, **Cleric**) displaying role,
    resource type, base HP, and the 4 abilities, updating the live 3D character preview with class
    visual cues (procedural sword/shield for Warrior, glowing arcane staff for Mage, golden holy
    mace/halo for Cleric).
  - **Character Select:** Show class badge beside each character in the 5-slot roster and on the 3D
    turntable.
  - **In-World HUD & Visuals:**
    - Player & target unit frames display class badge, **Resource bar** (red Rage / blue Mana), and
      active **status-effect pills** with countdown timers (`shield_wall`, `arcane_barrier`, `frozen`,
      `burning`, `blessed`).
    - Dynamic **4-slot action bar (`1`–`4`)** populated per class with ability names, resource cost,
      individual cooldown + GCD sweep, and out-of-resource dimming.
    - Class visual props on local & remote avatars, plus floating combat text for DoT/HoT ticks and
      effect applications.
- **QA & Automated E2E (`qa/`):**
  - Lockstep `protocol_version = 4` bump with Server Dev (`HelloReject { supported_version: 4 }` for
    v1–v3 clients).
  - New live M5 E2E scenarios (`--suite classes`, `--suite combat_effects`) covering Warrior Rage
    build/spend + AoE Whirlwind + Shield Wall, Mage Mana + Frost Nova root + insufficient resource,
    and Cleric Holy Burn DoT kill + Flash Heal / Blessing of Light co-op ally healing, plus
    `docs/QA-MILESTONE-5-CHECKLIST.md`.

**Out of scope (Milestone 6+)**
- Talent trees / spec switching, cast-time bars (all M5 abilities remain instant-cast with GCD),
  weapon/armor loot & inventory, quests, or PvP combat.

## Acceptance Criteria

Milestone 5 is done when all of the following are true:

1. Server boots on `protocol_version = 4` and rejects `protocol_version = 3` clients with
   `HelloReject { supported_version: 4 }`.
2. Players can create characters as **Warrior**, **Mage**, or **Cleric**; invalid `class_id` is
   rejected with `CharacterActionReject { action: "create", reason: "invalid_class" }`.
3. Existing M4 SQLite databases migrate cleanly from `user_version = 1` to `2` with existing
   characters assigned `"warrior"` and zero data loss.
4. Each class has its distinct `max_hp(level)`, resource pool (`rage` or `mana`), and 4 exclusive
   abilities; casting another class's ability returns `Error { code: "unknown_ability" }`, casting
   within the 1.0 s GCD returns `"on_cooldown"`, and casting without enough resource returns
   `"insufficient_resource"`.
5. AoE (`whirlwind`, `frost_nova`), NPC root (`frozen`), DoT (`burning` with XP on kill), damage
   reduction buffs (`shield_wall`, `arcane_barrier`), and co-op ally healing (`flash_heal`,
   `blessing_of_light`) all execute deterministically on the 20 Hz server and sync via
   `WorldSnapshot` + `CombatEvent`.
6. Godot 4.8 client renders the class selector, class roster badges, class-specific 4-slot action
   bar (`1`–`4`), Rage/Mana bar, active effect timers, and distinct class props on local and remote
   avatars with zero headless errors/warnings.
7. All 4 GitHub CI jobs (`Rust server`, `Rust QA harness`, `Godot client`, and live
   `End-to-end server + QA suite` covering M1–M5 scenarios) pass green on `main`.

## Work Breakdown by Role

### Architect
- [x] Lock `protocol/messages.md` v0.4 (`protocol_version = 4`), `docs/ADR-0006-character-classes-and-abilities.md`, and `docs/MILESTONE-5.md`.
- [ ] Review Server + QA lockstep PR and Client PR against ADR-0006 and v0.4 wire parity.

### Server Dev
- Bump `server/src/protocol/` to v0.4 (`protocol_version = 4`, `class_id`, resources, `effects`, new `CombatEvent` kinds, `insufficient_resource`, `invalid_class`).
- Add `PRAGMA user_version = 2` migration in `server/src/persistence/mod.rs`.
- Implement the 3-class stat/resource/ability/GCD/status-effect engine in `server/src/zone/` with full unit + integration tests.

### Client Dev
- Bump `client/scripts/net/protocol.gd` and `network_client.gd` to `protocol_version = 4`.
- Add 3-class picker to Character Creation, class badges to Character Select, procedural class props on `player_avatar.gd`, 4-slot dynamic action bar (`1`–`4`) with GCD/resource feedback, Rage/Mana bar, and effect pills on HUD + unit frames.
- Expand `client/tests/test_protocol.gd` for v0.4 class/ability/effect helpers.

### QA
- Coordinate lockstep `protocol_version = 4` bump in `qa/` with Server Dev's PR so E2E CI stays 4/4 green.
- Add live M5 E2E scenarios (`classes`, `combat_effects`) and `docs/QA-MILESTONE-5-CHECKLIST.md`.
