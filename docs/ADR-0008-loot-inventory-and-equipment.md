# ADR-0008: Authoritative Loot, Inventory & Equipment System

- **Status:** Accepted (Milestone 7)
- **Date:** 2026-12-20
- **Owner:** Aethervale Architect

## Context

Milestones 1–6 established the authoritative 20 Hz Rust server, SQLite account/character
persistence, 3 playable classes (`warrior`, `mage`, `cleric`) with 12 abilities and status effects,
and the Terrain3D Zone 1 world. Combat currently awards XP only: defeating a Timber Wolf or Wild
Boar drops no loot, characters have no inventory or gold, and stats scale solely from class + level.

Milestone 7 introduces the core MMO reward loop: **authoritative mob loot drops, gold, a 16-slot
character bag, 4 equippable gear slots with real combat stat bonuses, consumables, and additive
SQLite persistence (`PRAGMA user_version = 3`)**.

## Decision

### 1. Canonical Static Item Catalog (13 Starter Items)
Items are defined by a deterministic, read-only catalog shared by `server/`, `qa/`, and `client/`
(documented in `protocol/messages.md` v0.5). Every item has a stable string `item_id`, display
`name`, `kind` (`"equipment"` | `"consumable"` | `"junk"`), `rarity` (`"common"` | `"uncommon"` |
`"rare"`), `max_stack` (`1` for equipment, `20` for consumables/junk), `sell_value` (gold, reserved
for future vendors), optional `slot` (`"weapon"` | `"head"` | `"chest"` | `"trinket"`), optional
`class_restriction` (`null` or `"warrior"` | `"mage"` | `"cleric"`), and integer stat/effect fields.

| `item_id` | Name | Kind | Rarity | Slot | Class | Stack | Stats / Effect |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `minor_healing_potion` | Minor Healing Potion | `consumable` | `common` | — | Any | 20 | Restores `40` HP (`5000 ms` consumable CD) |
| `minor_mana_draught` | Minor Mana Draught | `consumable` | `common` | — | Mana classes | 20 | Restores `35` Mana (`5000 ms` consumable CD) |
| `wolf_pelt` | Timber Wolf Pelt | `junk` | `common` | — | Any | 20 | Trophy / vendor item (`sell_value: 4`) |
| `boar_tusk` | Cracked Boar Tusk | `junk` | `common` | — | Any | 20 | Trophy / vendor item (`sell_value: 6`) |
| `iron_broadsword` | Iron Broadsword | `equipment` | `common` | `weapon` | `warrior` | 1 | `+10 HP`, `+4 Power` |
| `apprentice_ash_staff` | Apprentice Ash Staff | `equipment` | `common` | `weapon` | `mage` | 1 | `+5 HP`, `+5 Power` |
| `sanctified_mace` | Sanctified Mace | `equipment` | `common` | `weapon` | `cleric` | 1 | `+10 HP`, `+4 Power` |
| `direwolf_fang_blade` | Direwolf Fang Blade | `equipment` | `uncommon` | `weapon` | `warrior` | 1 | `+15 HP`, `+8 Power` |
| `runed_frost_staff` | Runed Frost Staff | `equipment` | `uncommon` | `weapon` | `mage` | 1 | `+10 HP`, `+9 Power` |
| `sunsteel_warhammer` | Sunsteel Warhammer | `equipment` | `uncommon` | `weapon` | `cleric` | 1 | `+15 HP`, `+7 Power`, `+2 Armor` |
| `wolfhide_jerkin` | Wolfhide Jerkin | `equipment` | `common` | `chest` | Any | 1 | `+20 HP`, `+2 Armor` |
| `boarhide_helm` | Boarhide Helm | `equipment` | `uncommon` | `head` | Any | 1 | `+18 HP`, `+3 Armor` |
| `aether_charm` | Aethervale Charm | `equipment` | `rare` | `trinket` | Any | 1 | `+15 HP`, `+5 Power`, `+2 Armor` |

### 2. Authoritative Derived Stat Formulas (Integer Arithmetic)
Equipping or unequipping gear immediately recomputes the player's effective combat stats on the
20 Hz server:

- **`bonus_hp`** = `sum(equipped.bonus_hp)`
- **`bonus_power`** = `sum(equipped.bonus_power)`
- **`bonus_armor`** = `sum(equipped.bonus_armor)`
- **`effective_max_hp`** = `class_max_hp(class_id, level) + bonus_hp`
  - On **unequip** (when `effective_max_hp` decreases): clamp `hp = min(hp, effective_max_hp)`.
  - On **equip** (when `effective_max_hp` increases): preserve current `hp` (prevents equip-swap
    heal exploits).
  - On **level-up / respawn**: restore `hp = effective_max_hp`.
- **Outgoing ability scaling (`bonus_power`):**
  - Added directly (`+bonus_power`) to every direct damage and direct heal ability
    (`heroic_strike`, `whirlwind`, `second_wind`, `fireball`, `frost_nova`, `arcane_barrage`,
    `arcane_barrier` heal, `smite`, `holy_burn` instant hit, `flash_heal`).
  - Half (`bonus_power / 2`, integer floor) added to each DoT/HoT tick (`burning`, `blessed`).
- **Incoming NPC melee mitigation (`bonus_armor`):**
  - Applied **before** percentage damage-reduction buffs (`shield_wall` 50%, `arcane_barrier` 35%),
    always keeping at least `1` damage on any non-zero hit:
    1. `after_armor = raw_damage.saturating_sub(bonus_armor).max(1)`
    2. Apply active DR buff (integer floor, `.max(1)`).

### 3. Authoritative Loot Drops & Deterministic Loot Tables
- **Loot ID space:** Zone-spawned loot drops allocate IDs starting at **`2_000_000`** (cleanly
  separated from players `< 1_000_000` and NPCs `1_000_000..1_999_999`).
- **Trigger:** When a hostile NPC (`timber_wolf` or `wild_boar`) transitions to `dead` (including
  via `burning` DoT kill credit), the server spawns a loot drop at the NPC's `(x, y, z)` position
  owned by the killing player (`owner_entity_id`). `training_dummy` never dies and never drops loot.
- **Ownership & lifetime:**
  - Exclusive to `owner_entity_id` for **30 s (600 ticks)**; afterwards any alive player within
    **5.0 m** planar distance may loot it.
  - Despawns automatically after **60 s (1200 ticks)** with `LootDespawn { reason: "expired" }`.
  - Note: `--respawn-scale` / `AETHERVALE_RESPAWN_SCALE` scales NPC respawn timers only, **not**
    loot drop despawn timers, so fast E2E test runs never race against vanishing loot bags.
- **Guaranteed + Deterministic Bonus Rolls:**
  Every kill guarantees gold + trophy + 1 bonus item using a deterministic roll from
  `(server_tick, npc_entity_id)` so gameplay always feels rewarding and QA assertions never flake:
  - **`timber_wolf`:** `3..=6` gold (`3 + ((tick + npc_id) % 4)`), `1× wolf_pelt`, plus 1 bonus
    item by `roll = ((tick ^ npc_id) % 100)`:
    - `0..40` → `minor_healing_potion`
    - `40..65` → `wolfhide_jerkin`
    - `65..90` → class-matched common weapon (`iron_broadsword` / `apprentice_ash_staff` / `sanctified_mace`)
    - `90..100` → class-matched uncommon weapon (`direwolf_fang_blade` / `runed_frost_staff` / `sunsteel_warhammer`)
  - **`wild_boar`:** `6..=12` gold (`6 + ((tick + npc_id) % 7)`), `1× boar_tusk`, plus 1 bonus
    item by `roll = ((tick ^ npc_id) % 100)`:
    - `0..15` → `minor_healing_potion`
    - `15..30` → `minor_mana_draught`
    - `30..60` → `boarhide_helm`
    - `60..90` → class-matched uncommon weapon (`direwolf_fang_blade` / `runed_frost_staff` / `sunsteel_warhammer`)
    - `90..100` → `aether_charm`

### 4. Inventory State Sync (`InventorySync`)
Rather than error-prone incremental slot-delta messages, the server sends a compact, authoritative
`InventorySync` snapshot (gold, 16-slot bag, 4 equipment slots, and derived stats) to the owning
player immediately after `LoginOk` and after every inventory/equipment/gold mutation. Full
snapshots are under 1 KB and make client UI state completely idempotent.

### 5. Additive SQLite Migration (`PRAGMA user_version = 2 -> 3`)
In `server/src/persistence/mod.rs`, add an idempotent migration transaction when
`user_version == 2`:

```sql
ALTER TABLE characters ADD COLUMN gold INTEGER NOT NULL DEFAULT 0;

CREATE TABLE IF NOT EXISTS character_inventory (
    character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
    slot_index   INTEGER NOT NULL CHECK (slot_index >= 0 AND slot_index < 16),
    item_id      TEXT    NOT NULL,
    quantity     INTEGER NOT NULL CHECK (quantity > 0),
    PRIMARY KEY (character_id, slot_index)
);

CREATE TABLE IF NOT EXISTS character_equipment (
    character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
    equip_slot   TEXT    NOT NULL CHECK (equip_slot IN ('weapon', 'head', 'chest', 'trinket')),
    item_id      TEXT    NOT NULL,
    PRIMARY KEY (character_id, equip_slot)
);

PRAGMA user_version = 3;
```

- Existing Milestone 5/6 characters migrate cleanly with `gold = 0`, empty bag, and empty equipment.
- `ON DELETE CASCADE` (with `PRAGMA foreign_keys = ON`) automatically cleans up inventory and
  equipment rows whenever a character is deleted.
- On `load_owned_character`, unknown `item_id` rows (if any) are skipped defensively and
  `max_hp = class_max_hp(class_id, level) + bonus_hp` is recomputed before clamping `hp`.
- Inventory, equipment, and gold persist atomically alongside character position/level/XP on
  `ReturnToCharacterSelect`, disconnect, periodic save, and graceful shutdown.

### 6. Protocol Version Bump (`protocol_version = 5`)
Wire changes are locked in `protocol/messages.md` v0.5 (`protocol_version = 5`,
`client_version = "0.7.0"`). As in Milestones 2, 4, and 5, `server/` and `qa/` MUST land
`protocol_version = 5` in lockstep on the same PR so the live `End-to-end server + QA suite` CI
job remains green on every merge.

## Consequences

- **Pros:** Closes the core MMO combat-to-reward loop with meaningful gear upgrades, consumables,
  and persistent character progression; full `InventorySync` eliminates client-server bag desync;
  additive `user_version = 2 -> 3` migration preserves all existing live accounts and characters;
  100% deterministic server math and loot tables keep CI fast and flake-free.
- **Cons:** Existing M5/M6 clients must update to `protocol_version = 5` (`HelloReject {
  supported_version: 5 }`). Visual 3D weapon/armor mesh swaps per equipped item are deferred to a
  future art pass (equipped gear already reflects in the Character Sheet, stats, and combat output).
