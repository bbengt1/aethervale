# Milestone 7 — Loot, Inventory & Equipment

## Goal

Close the core classic-MMO combat-to-progression loop: defeating hostile NPCs in Zone 1 drops
**authoritative loot bags** containing **gold, consumables, trophy items, and class-appropriate
equipment**, which players can loot within range, manage in a **16-slot bag**, equip across **4 gear
slots** (`weapon`, `head`, `chest`, `trinket`) for immediate server-authoritative combat stat
bonuses (`+HP`, `+Power`, `+Armor`), use as consumables, and persist across sessions in SQLite.

Architectural decisions, item catalog, stat formulas, loot tables, and SQLite schema migration are
locked in [docs/ADR-0008-loot-inventory-and-equipment.md](ADR-0008-loot-inventory-and-equipment.md)
and [protocol/messages.md](../protocol/messages.md) (v0.5).

## Scope

**In scope**
- **Protocol v0.5 (`protocol_version = 5`):**
  - Bump handshake to `protocol_version = 5` (`HelloReject { supported_version: 5 }` for v1–v4).
  - New `S -> C` messages: `InventorySync`, `LootSpawn`, `LootDespawn`.
  - New `C -> S` messages (valid in `InWorld`): `LootPickup`, `ItemEquip`, `ItemUnequip`,
    `ItemUse`, `ItemDrop`.
  - Canonical error codes: `loot_not_found`, `not_loot_owner`, `inventory_full`, `empty_slot`,
    `cannot_equip`, `cannot_use_item`.
- **Authoritative Server (`server/`):**
  - Static 13-item catalog (`server/src/items/mod.rs`) matching ADR-0008.
  - Additive SQLite migration `PRAGMA user_version = 2 -> 3` (`characters.gold`,
    `character_inventory`, `character_equipment` with `ON DELETE CASCADE`) and transactional save/load
    in `server/src/persistence/mod.rs`.
  - Authoritative loot drop spawning on `timber_wolf` and `wild_boar` death (`loot_id >= 2_000_000`),
    30 s killer exclusivity, 60 s despawn timer, and `5.0 m` pickup range check.
  - Full bag stacking (`max_stack`), equip/unequip with atomic slot swap, class restriction
    validation, consumable use (`5000 ms` potion cooldown, no ability GCD), and item discard.
  - Live combat integration: `effective_max_hp`, `+bonus_power` scaling on direct hits/heals and
    `bonus_power / 2` on DoT/HoT ticks, and flat `bonus_armor` NPC melee mitigation before DR buffs.
  - Unit + integration tests covering migration v2→v3, loot spawn/ownership/range/pickup/partial
    loot/expiry, equip/swap/unequip/class restriction, stat scaling in combat, consumables, and
    cross-reconnect persistence.
- **Godot 4.8 Client (`client/`):**
  - Bump `protocol.gd` and `network_client.gd` to `protocol_version = 5` (`client_version = "0.7.0"`).
  - Mirror the 13-item catalog (`client/scripts/net/item_catalog.gd`) for names, rarity colors,
    descriptions, and stat tooltips.
  - Render glowing world **Loot Bag** pickups at `LootSpawn.position` (removed on `LootDespawn`),
    lootable by clicking or pressing **`E`** / **`F`** within 5 m, with loot notification text.
  - Add a WoW-style **Inventory & Equipment panel** (toggle with **`I`** / **`B`** or HUD button)
    showing:
    - 4 Equipment slots (`Weapon`, `Head`, `Chest`, `Trinket`) with rarity borders & click-to-unequip.
    - Effective stats summary (`Max HP`, `+Power`, `+Armor`) and Gold display.
    - 16-slot Bag grid (`4×4`) with stack counts, hover tooltips, click-to-equip/use, and Discard.
  - Update `client/tests/test_protocol.gd` to cover v0.5 message encoding/decoding and item catalog
    parity.
- **QA & Automated E2E (`qa/`):**
  - Lockstep `protocol_version = 5` bump with Server Dev (`HelloReject { supported_version: 5 }` for
    v1–v4 clients).
  - New live M7 E2E suite (`--suite loot_inventory`) verifying:
    - Killing a `timber_wolf` / `wild_boar` spawns a `LootSpawn` with gold + guaranteed drop + bonus
      item.
    - Another player cannot steal loot during the 30 s exclusivity window (`not_loot_owner`).
    - Out-of-range `LootPickup` returns `out_of_range`; in-range `LootPickup` transfers gold &
      items, emits `InventorySync` + `LootDespawn("looted")`.
    - Equipping valid gear updates `stats` & `WorldSnapshot.max_hp` and boosts combat damage/reduces
      damage taken; equipping wrong-class gear returns `cannot_equip`; unequipping returns item to
      bag and clamps `hp`.
    - Using `minor_healing_potion` restores HP and enforces the 5 s consumable cooldown.
    - Gold, bag items, and equipped gear survive `ReturnToCharacterSelect` + re-enter world (and
      full reconnect).
  - Add `docs/QA-MILESTONE-7-CHECKLIST.md`.

**Out of scope (Milestone 8+)**
- Quests & friendly quest-giver NPCs, NPC vendors (buying/selling `sell_value` items), player-to-player
  trading, auction house, bank storage, or per-item 3D equipped weapon/armor mesh swaps.

## Acceptance Criteria

Milestone 7 is done when all of the following are true:

1. Server boots on `protocol_version = 5` and rejects `protocol_version <= 4` clients with
   `HelloReject { supported_version: 5 }`.
2. Existing M5/M6 SQLite databases migrate cleanly from `user_version = 2` to `3` with zero data
   loss; deleting a character cascades to `character_inventory` and `character_equipment`.
3. Killing a `timber_wolf` or `wild_boar` spawns an authoritative `LootSpawn` at the corpse;
   `LootPickup` enforces alive state, 30 s owner exclusivity, `5.0 m` range, and 16-slot bag
   capacity, emitting `InventorySync` and `LootDespawn`.
4. `ItemEquip`, `ItemUnequip`, `ItemUse`, and `ItemDrop` enforce class restrictions, slot swapping,
   5 s consumable cooldown, and immediate derived stat recalculation (`effective_max_hp`,
   `bonus_power`, `bonus_armor`) reflected in both `InventorySync` and live combat math.
5. Gold, bag contents, and equipped gear persist across `ReturnToCharacterSelect` and reconnects.
6. Godot 4.8 client renders world loot bags (click or `E`/`F` to loot), the `I`/`B` Inventory &
   Equipment panel with tooltips/stats/gold, and passes headless import + GDScript tests in CI.
7. All 4 GitHub CI jobs (`Rust server`, `Rust QA harness`, `Godot client`, and live
   `End-to-end server + QA suite` covering M1–M7) pass green on `main`.

## Work Breakdown by Role

### Architect
- Author `docs/ADR-0008-loot-inventory-and-equipment.md`, `docs/MILESTONE-7.md`, and
  `protocol/messages.md` v0.5 (`protocol_version = 5`).
- Review and merge the Server/QA lockstep PR and the Client PR once all 4 CI checks pass.

### Server Dev & QA (Lockstep PR)
- Implement `protocol_version = 5`, item catalog (`server/src/items/mod.rs`), SQLite `v2 -> v3`
  migration, loot drops, inventory/equipment/consumable handlers, and derived combat stat scaling.
- Update `qa/` in lockstep to `protocol_version = 5`, add `--suite loot_inventory` live E2E tests
  and `docs/QA-MILESTONE-7-CHECKLIST.md`, and ensure all M1–M7 tests pass green.
- Deploy to the live Ubuntu server after merge and run QA smoke against the live endpoint.

### Client Dev
- Update `client/` to `protocol_version = 5` (`client_version = "0.7.0"`), add `item_catalog.gd`,
  world loot bag visuals + `E`/`F`/click pickup, and the `I`/`B` Inventory & Equipment panel with
  rarity colors, tooltips, stats, gold, equip/unequip/use/discard actions, and GDScript tests.
