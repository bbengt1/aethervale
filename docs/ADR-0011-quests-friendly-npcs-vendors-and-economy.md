# ADR-0011: Quests, Friendly NPCs, Vendors & Gold Economy (Protocol v0.6 / SQLite v4)

- **Status:** Accepted
- **Date:** 2026-12-21
- **Milestone:** Milestone 10
- **Author:** Aethervale Architect
- **Supersedes / Extends:** [ADR-0008](ADR-0008-loot-inventory-and-equipment.md), [ADR-0010](ADR-0010-ue5-realistic-world-and-character-pipeline.md)

## Context

With Milestone 9 complete, Aethervale has an atmospheric UE 5.9 Zone 1 world with articulated
character/NPC visuals, PBR terrain, pond water, starter camp props, 3D combat VFX, Floating Combat
Text, and a full loot/inventory/equipment backend (`protocol_version = 5`, SQLite `v3`).

However, Zone 1 still lacks the classic MMORPG progression loop that ties the starter camp,
hostile mobs, loot drops, and gold together:
1. Players have no friendly quest givers or vendors at the `(0, 0)` starter camp.
2. Persisted `gold` and `junk` trophies (`wolf_pelt`, `boar_tusk`) have no sink or trade outlet.
3. Combat and leveling have no structured objectives or quest rewards.

## Decision

Introduce **Friendly Camp NPCs**, an **Authoritative Quest System**, and a **Vendor Buy/Sell
Economy** in **Protocol v0.6** (`protocol_version = 6`) and **SQLite schema v4**, while keeping
the server 100% authoritative over quest state, reward grants, and gold transactions.

### 1. Friendly Starter Camp NPCs
Append two deterministic, stationary, non-hostile NPCs to Zone 1's NPC roster (keeping existing
entity IDs `1_000_000`–`1_000_005` untouched so existing tests and spawn behavior do not shift):

| Entity ID | Name | `archetype` | Position `(x, z)` | Role |
| --- | --- | --- | --- | --- |
| `1_000_006` | `Captain Aldric` | `quest_giver` | `(-4.5, -3.5)` | Zone 1 Quest Giver |
| `1_000_007` | `Merchant Mara` | `vendor` | `(4.5, -3.5)` | Zone 1 General Goods Vendor |

- Both spawn grounded to `zone_1_heightmap.r16` at `level = 10`, `hp = max_hp = 500`, `state = "alive"`.
- Friendly NPCs never aggro, never take damage, and reject hostile `AbilityUse` with
  `Error { code: "invalid_target" }`.
- All quest and vendor interactions require the player to be `alive` and within **`5.0 m` planar
  distance** (`dx² + dz² <= 25.0`) of the corresponding NPC.

### 2. Authoritative Quest System
Three starter Zone 1 quests are defined canonically in `/server` and documented in
`protocol/messages.md`:

| `quest_id` | Title | Objective | Rewards |
| --- | --- | --- | --- |
| `training_grounds` | Training Grounds | Land `3` ability hits on `training_dummy` | `40 XP`, `10 gold`, `2 × minor_healing_potion` |
| `cull_the_pack` | Cull the Pack | Slay `3` `timber_wolf` | `75 XP`, `20 gold`, `1 × wolfhide_jerkin` |
| `tusk_trouble` | Tusk Trouble | Slay `2` `wild_boar` | `110 XP`, `30 gold`, `1 × boarhide_helm` |

- **State machine per `(character_id, quest_id)`:**
  - `available` (not in `character_quests`, or deleted on `QuestAbandon`)
  - `in_progress` (`progress < required`)
  - `ready` (`progress >= required`)
  - `completed` (turned in; one-time per character)
- **Progress tracking:**
  - `hit_npc` increments on each successful player ability damage hit against a matching NPC
    archetype (`training_dummy` counts hits even though it is unkillable).
  - `kill_npc` increments when the player lands the killing blow (including DoT tick kill) on a
    matching NPC archetype.
  - Every state transition persists immediately to SQLite and pushes a full `QuestSync` snapshot
    to the owning player.
- **Atomic turn-in:** `QuestTurnIn` verifies bag space for all reward items **before** mutating
  quest status or awarding XP/gold. If the bag cannot hold the reward items, the server returns
  `Error { code: "inventory_full" }` and leaves the quest in `ready` state.

### 3. Vendor Economy & Anti-Exploit Pricing
Merchant Mara sells 6 starter items from the canonical M7 item catalog, with every `buy_price`
strictly greater than `2 × sell_price` so no buy/sell gold duplication is possible:

| `item_id` | Buy Price | Sell Price |
| --- | --- | --- |
| `minor_healing_potion` | `8` | `3` |
| `minor_mana_draught` | `8` | `3` |
| `iron_broadsword` | `30` | `12` |
| `apprentice_ash_staff` | `30` | `12` |
| `sanctified_mace` | `30` | `12` |
| `wolfhide_jerkin` | `36` | `15` |

- Players may sell any occupied bag slot (`0..=15`) to Merchant Mara for `sell_value × quantity`
  gold (using the canonical M7 sell table).
- Integer arithmetic only; `quantity` must be `1..=20` and `<= stack_size` on sell or
  `<= max_stack` on buy. Both `VendorBuy` and `VendorSell` persist to SQLite and emit
  `InventorySync`.

### 4. SQLite Schema Migration (`user_version` 3 → 4)
`characters.gold` already exists from SQLite `v3`. Schema `v4` adds:

```sql
CREATE TABLE IF NOT EXISTS character_quests (
    character_id INTEGER NOT NULL,
    quest_id     TEXT    NOT NULL,
    status       TEXT    NOT NULL,
    progress     INTEGER NOT NULL DEFAULT 0,
    updated_at   TEXT    NOT NULL,
    PRIMARY KEY (character_id, quest_id),
    FOREIGN KEY (character_id) REFERENCES characters(id) ON DELETE CASCADE
);
```

Migration runs idempotently inside a transaction on server boot without data loss for existing
M4–M9 accounts and characters.

### 5. UE 5.9 Client UX & World Markers
- **Friendly NPC Visuals:** Extend `UAethervaleCharacterRigComponent` with `NpcQuestGiver`
  (Captain Aldric — armored guard silhouette with tabard) and `NpcVendor` (Merchant Mara —
  traveler's cloak & pack silhouette).
- **Floating Overhead Quest Markers:** Render a billboarded gold `!` above Captain Aldric when
  any quest is `available`, silver `?` when quests are `in_progress`, and gold `?` when any quest
  is `ready` (priority: gold `?` > gold `!` > silver `?`).
- **Interact (`E` / Click):** Pressing `E` near Captain Aldric opens the **Quest Dialog**
  (Accept / Turn In / Abandon); pressing `E` near Merchant Mara sends `VendorCatalogRequest` and
  opens the **Vendor Buy/Sell Panel** (alongside the Bag).
- **HUD Quest Tracker:** Compact top-right Slate overlay displaying active `in_progress` and
  `ready` quests with live `progress / required` counters.

## Consequences

- **Positive:** Completes the core WoW-style starter-zone loop (accept quest → fight mobs → loot
  & sell junk → buy potions/gear → turn in quest for XP & gear) with full SQLite persistence.
- **Protocol Bump:** `protocol_version` bumps from `5` to `6`. Server and UE 5.9 client must be
  updated together, and the live Linux server will be redeployed once the Server Dev PR merges.
