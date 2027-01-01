# Zone 3: Kingsmarket (City Spec, Draft)

- **Status:** Draft for Brent's review. Docs and data only; no server or client code changes in this PR.
- **Date:** 2026-12-29
- **Owner:** Aethervale Architect
- **Base:** `main` @ `2a9a471`
- **Protocol:** `protocol_version = 10` today. Vendor trading in Kingsmarket needs a small bump to **11** (§8).

Brent asked for "a small medieval city, complete with 7 buildings, each building will have an NPC for certain types of goods to sell and trade. The 8th building will be the auction house."

Kingsmarket is **Zone 3** (`zone_id = 3`), a walled market town around a central square with a fountain. The Auction House is the largest building, on the north side of the square. The 7 shops sit on the west and east sides of the square and along the main street. The main gate is in the **south** wall, facing Zone 1 and Zone 2 on the World map layout (§10).

Vendor trading is in scope for this city. The Auction House backend, mail and player-to-player trade stay in M20. The Auctioneer is a placeholder in this pass: talking to him gives "The Auction House opens soon." The real Auction House comes in M20.

## 1. Files in this PR

| File | What it is |
| --- | --- |
| `docs/ZONE-3-KINGSMARKET.md` | This spec. |
| `protocol/terrain/zone_3.json` | Draft terrain descriptor. Same keys, in the same order, as `zone_2.json` (`schema_version: 2`), plus `colliders_version` and `colliders`. |
| `protocol/terrain/zone_3_heightmap.r16` | Draft flat heightmap, 256 × 256 `u16_le`, every sample 10000 (= 0.0 m). Referenced by `zone_3.json` with its SHA-256. |
| `protocol/terrain/zone_3_kingsmarket_draft.json` | Draft gameplay data that the zone schema cannot hold today: player spawn, arrivals, portals, buildings, NPC spawns, greetings, vendor stock, proposed new items, and the World map layout. **Not loaded by any code.** |

No code reads `zone_3.json` today. The server embeds only the Zone 1 and Zone 2 terrain files (`server/src/terrain/mod.rs`), and the client maps any zone id other than 2 to Zone 1 (`ClampedZone = (ZoneId == 2) ? 2 : 1` in `AethervaleTerrainActor.cpp` and `AethervaleWorldMap.cpp`).

## 2. What the code does today (read on `main` @ `2a9a471`)

- **Zone ids.** `STARTER_ZONE_ID = 1` ("Aethervale Starter Valley") and `ZONE_2_ID = 2` ("Ashenwood Hollow") in `server/src/protocol/mod.rs`. `zone_name()` knows only 1 and 2. `ZoneManager::new` creates only those two zones. On login, a saved `zone_id` that is not loaded falls back to Zone 1.
- **Zone files hold terrain only.** `zone_1.json` is the legacy analytical descriptor (`schema_version: 1`); `zone_1_heightmap.json` and `zone_2.json` are heightmap descriptors (`schema_version: 2`). None of them has NPC spawns, a player spawn, vendors or colliders.
- **NPCs are defined in Rust**, in `build_starter_npcs` (Zone 1) and `build_zone_2_npcs` (Zone 2) in `server/src/zone/mod.rs`. `build_zone_npcs` returns Zone 2 for `ZONE_2_ID` and **Zone 1 for anything else**.
- **Entity ids.** `NPC_ENTITY_ID_BASE = 1_000_000`. Zone 1 uses `1000000`–`1000008` (Training Dummy, wolves, boars, Captain Aldric `1000006`, Merchant Mara `1000007`, Sanctuary Guard Rowan `1000008`). Zone 2 uses `1000100`–`1000108` (Ranger Lyra `1000100`, Quartermaster Bram `1000101`, …, Outpost Scout Kael `1000108`). Kingsmarket therefore uses **`1000200`–`1000207`**.
- **World objects.** `WORLD_OBJECT_ID_BASE = 3_000_000`; Zone 1 uses `3000001`–`3000009`, Zone 2 uses `3000101`–`3000109`. Kingsmarket would use `3000201`+.
- **Zone travel is Runestone Portals** (ADR-0015, Protocol v0.7). The client sends `PortalUse { portal_id }` while within `PORTAL_INTERACT_RANGE = 4.5` m of the portal. The server looks the portal up in the static `PORTALS` table in `server/src/zone/mod.rs`, checks range, a 2 s cooldown and that the player is alive, then moves the player and sends `ZoneTransfer` with `zone_name`. Today: `portal_z1_to_z2` at Zone 1 `(58, -52)` → Zone 2 `(−9, 9)`, and `portal_z2_to_z1` at Zone 2 `(−14, 12)` → Zone 1 `(54, −48)`.
- **Vendors already exist on the wire** (Protocol v0.6, ADR-0011): `VendorCatalogRequest`, `VendorCatalog`, `VendorBuy`, `VendorSell`. Merchant Mara (`1000007`) and Quartermaster Bram (`1000101`) are `archetype: "vendor"`. `INTERACT_RANGE = 5.0` m.
- **Vendor stock is per zone, not per NPC.** `vendor_stock_for_zone(zone_id)` in `server/src/quests/mod.rs` returns `ZONE_2_VENDOR_STOCK` for Zone 2 and `VENDOR_STOCK` (Mara) otherwise, so a Zone 3 vendor would serve Mara's stock today.
- **Buyback today** pays the item's `sell_value` from `ITEM_CATALOG`, for any item in the bag. Mara's and Bram's `sell_price` is 40% of `buy_price` (for example 12 of 30, 8 of 20).
- **Gold** is a `u32` in `ZonePlayer` and `CharacterRecord`, stored as SQLite `INTEGER`. It is a single gold unit; the wire field is `"gold"`.
- **Saves are asynchronous.** `VendorBuy` / `VendorSell` change memory, send `InventorySync`, then call `spawn_save`, which saves in a spawned task and only logs a failure.
- **Quantity.** `VendorBuy` rejects `quantity == 0 || quantity > MAX_VENDOR_QUANTITY` (`MAX_VENDOR_QUANTITY = 20`) and also `quantity > item_def.max_stack`. `VendorSell` rejects `quantity > MAX_VENDOR_QUANTITY`.
- **One session per account.** `authenticate_account` rejects a second login with `AccountAlreadyLoggedIn`.
- **Player spawn.** New characters spawn within `SPAWN_OFFSET_MAX_RADIUS = 2.0` m of the origin (`spawn_position_for_entity`). This matters only if a character is ever created directly in Zone 3; arrivals use the portal arrival points.

## 3. Layout

Coordinates are wire meters, Y-up. **North is −Z, south is +Z.** The city walls run along ±70. The main gate is in the south wall at `x = 0, z = 70`, 8 m wide. The main street runs north from the gate to the square. The fountain is at the origin.

```text
                         NORTH (−Z)
   x=-70 ┌──────────────────────────────────────────────┐ x=+70
         │                                              │
  z=-52  │   ┌──────────────┐  ┌────────────────────┐   │
         │   │ 7 BOWYER &   │  │ 8 AUCTION HOUSE    │   │
         │   │   FLETCHER   │  │   (largest)        │   │
  z=-32  │   └──────╥───────┘  └─────────╥──────────┘   │
         │          ║ south door         ║ south door   │
  z=-22  │  ┌───────────────┐      ▒▒      ┌───────────────┐
         │  │ 1 BLACKSMITH  ▐      ▒▒      ▌ 2 ARMORER     │
         │  │               ▐ east  (fountain) west        │
  z=-6   │  └───────────────┘      ▒▒      └───────────────┘
         │                    MARKET SQUARE             │
  z=2    │  ┌───────────────┐              ┌───────────────┐
         │  │ 3 TAILOR &    ▐              ▌ 4 ALCHEMIST   │
         │  │   LEATHERWKR  ▐ east      west               │
  z=18   │  └───────────────┘              └───────────────┘
         │                  │ MAIN │                    │
  z=30   │     ┌────────────┤STREET├────────────┐       │
         │     │ 5 GENERAL ▐│      │▌ 6 PROVISIONER     │
         │     │   GOODS   ▐│      │▌ (INN & TAVERN)    │
  z=48   │     └───────────┘│      │└───────────┘       │
         │        [well]    │      │   [notice board]   │
  z=60   │          arrival Z1 ● spawn ● arrival Z2     │
         │        (portal to Z1) ◈  │  ◈ (portal to Z2) │
  z=70   │ ═══════════════╗        ╔═══════════════      │
         └────────────────╨ GATE   ╨────────────────────┘
                         SOUTH (+Z), toward Zones 1 and 2
```

`▐`/`▌` mark shop doors; `╥`/`║` mark south-facing doors.

```mermaid
graph TD
  G["Main gate (south, z=70)"] --> S["Main street"]
  S --> GG["5 General Goods (west)"]
  S --> PR["6 Provisioner, inn and tavern (east)"]
  S --> SQ["Market square with fountain (0, 0)"]
  SQ --> BS["1 Blacksmith (west)"]
  SQ --> AR["2 Armorer (east)"]
  SQ --> TL["3 Tailor and Leatherworker (west)"]
  SQ --> AL["4 Alchemist (east)"]
  SQ --> BW["7 Bowyer and Fletcher (north-west)"]
  SQ --> AH["8 Auction House (north, largest)"]
  Z1["Zone 1 portal"] -.-> G
  Z2["Zone 2 portal"] -.-> G
```

### 3.1 Buildings

Each building is a simple single room. Walls are 0.6 m thick; the Blacksmith, Provisioner and Auction House use the measured HD kit door widths (2.34 m for the Blacksmith, 1.68 m for the Provisioner and Auction House), and the other five shops keep **2.4 m** doorways. Doorways have no door leaf, so players walk straight in. The vendor stands behind a counter inside.

| # | Building | Footprint (x, z) | Door | Wall height |
| --- | --- | --- | --- | --- |
| 1 | Blacksmith | x −35.30..−26, z −20.505..−13.895 | east, onto the square; 2.34 m, center (−26.30, −18.92) | 6.91 m |
| 2 | Armorer | x 26..48, z −22..−6 | west, onto the square | 6 m |
| 3 | Tailor and Leatherworker | x −48..−26, z 2..18 | east, onto the square | 6 m |
| 4 | Alchemist | x 26..48, z 2..18 | west, onto the square | 6 m |
| 5 | General Goods | x −34..−12, z 30..48 | east, onto the main street | 6 m |
| 6 | Provisioner (inn and tavern) | x 12..21.823, z 34.41..43.59 | west, onto the main street; 1.68 m, center (12.30, 38.54) | 8.43 m |
| 7 | Bowyer and Fletcher | x −48..−28, z −50..−32 | south, toward the square | 6 m |
| 8 | Auction House | x −4.59..4.59, z −33.823..−24 | south, onto the square; 1.68 m, center (−0.46, −24.30) | 8.43 m |

Solid props inside: Blacksmith forge and anvil; Alchemist table; Bowyer bow racks; two tables and two stools in the Provisioner. Outside: four market stalls on the square, a well, a notice board, four lamp posts and eight braziers along the walls. All are in `colliders`.

The Blacksmith, Provisioner and Auction House doors are placed where the HD kit doors are when each kit mesh is centered on its outline. Players walk straight through the center of each door, then turn inside toward the customer point. Garrick's customer point is (−29, −17.2), Hobb's is (16, 39), and Aldous's is (0, −27.5), each 4.0 m from the NPC across the counter.

Mailbox 3000201 at (8, −32) is now **outside the Auction House**, east of its east wall (x 4.59), and is reached from outside the building.

### 3.2 Collision (ADR-0022)

`zone_3.json` carries 84 colliders. Each entry uses the shape the Architect posted for ADR-0022:

- circle: `{ "type": "circle", "x", "z", "r", "y_min", "y_max" }`
- oriented box: `{ "type": "obb", "x", "z", "half_w", "half_d", "yaw_deg", "y_min", "y_max" }`

Each entry also has `id` and `source` for debugging and lint output. This matches the collider format in ADR-0022 (PR #188).

Binding constants (ADR-0022 §4.1a): player capsule radius 0.4 m, height 1.8 m, feet at `position.y`; a collider blocks only when `pos.y < y_max && pos.y + 1.8 > y_min`; shapes grow by 0.4 m before the test.

Checked with a script over the draft data:

- The Blacksmith doorway is 2.34 m wide, the Provisioner and Auction House doorways are 1.68 m wide, the other five shops' doorways are 2.4 m wide, and the main gate is 8 m wide; all are at least 1.6 m.
- Every gap between colliders that is not a shared wall corner is either under 0.8 m (closed by the 0.4 m growth, for example stools pushed against tables) or at least 2.24 m. No gap falls between 0.8 m and 1.6 m.
- The player spawn `(0, 60)`, both arrival points, both city portals, and every NPC and customer point are at least 0.8 m from the nearest raw shape (that is, at least 0.4 m outside the grown shape). The spawn's 2 m offset disk stays at least 5.2 m clear.
- A flood fill on a 0.25 m grid, treating cells within 0.4 m of a raw shape as blocked, reaches every interior, every customer point and the road outside the gate from the spawn, with no sealed pockets.
- Every vendor is 4.0 m from its customer point, within the 5.0 m `INTERACT_RANGE`, with the counter between them.

### 3.3 Spawns and travel

| Point | Position | Facing |
| --- | --- |
| Player spawn | `(0, 0, 60)` | yaw 0° (facing north, into the city) |
| Arrival from Zone 1 | `(−6, 0, 60)` | yaw 0° |
| Arrival from Zone 2 | `(6, 0, 60)` | yaw 0° |
| `portal_z3_to_z1` | `(−14, 62)` | |
| `portal_z3_to_z2` | `(14, 62)` | |

Until M20's walkable borders land, travel uses the existing **Runestone Portal** mechanism (`PortalUse` → `ZoneTransfer`). Proposed new portals, added to the static `PORTALS` table:

| `portal_id` | From | Portal position | To | Arrival |
| --- | --- | --- | --- | --- |
| `portal_z1_to_z3` | 1 | `(−61, −52)` | 3 | `(−6, 60)`, yaw 0° |
| `portal_z3_to_z1` | 3 | `(−14, 62)` | 1 | `(−57, −48)`, yaw 0° |
| `portal_z2_to_z3` | 2 | `(14, 12)` | 3 | `(6, 60)`, yaw 0° |
| `portal_z3_to_z2` | 3 | `(14, 62)` | 2 | `(−9, 9)`, yaw 0° |

The Zone 1 and Zone 2 portal spots mirror the existing portals and are proposals; Server Dev confirms they are clear of props and colliders.

## 4. NPCs

All eight are stationary and passive. Entity ids continue the per-zone blocks (`+200`).

| Entity id | Name | Building / role | Position (x, z) | Greeting |
| --- | --- | --- | --- | --- |
| `1000200` | Garrick Ironhand | 1 Blacksmith (weapons) | (−33, −17.2) | "Steel hot from the forge, traveler. Mind the sparks." |
| `1000201` | Brunhild Stoneguard | 2 Armorer (plate and mail) | (42, −14) | "Plate or mail? Either way, you'll walk out harder to kill." |
| `1000202` | Mirelle Threadwhistle | 3 Tailor and Leatherworker (cloth and leather armor) | (−42, 10) | "Cloth and leather, cut and stitched to last." |
| `1000203` | Odette Vialbright | 4 Alchemist (potions and herbs) | (42, 10) | "Potions, salves, and fresh herbs. Don't shake the blue ones." |
| `1000204` | Tobin Copperkettle | 5 General Goods (tools, reagents, trade goods) | (−28, 39) | "Tools, reagents, thread and ore. If you need it, it's probably here." |
| `1000205` | Hobb Barrelwick | 6 Provisioner, inn and tavern (food and drink) | (20, 39) | "Warm bread, cold ale, and a stool by the fire. What'll it be?" |
| `1000206` | Wren Quickfletch | 7 Bowyer and Fletcher (bows) | (−38, −46) | "Straight shafts and true bows. Try the draw before you buy." |
| `1000207` | Aldous Goldquill | 8 Auctioneer (placeholder) | (0, −31.5) | "The Auction House opens soon." |

The seven vendors use `archetype: "vendor"`. The Auctioneer is a placeholder in this pass: he is a passive friendly NPC (for example `guard`), and talking to him gives "The Auction House opens soon." Vendor messages sent to him return `invalid_target`. The real Auction House comes in M20.

Greetings: the vendor window shows the greeting when it opens, taken from client-side data keyed by entity id. No greeting message exists today except Lyra's AI lines, and none is added.

## 5. Vendor stock

Prices are in the single currency unit, **gold** (the wire field `gold`, stored as `u32`). The vendor price is what a vendor charges. Buyback is the item's `sell_value` from `ITEM_CATALOG`, about 40% of the vendor price, the same as Mara and Bram pay today. Items marked *(new)* are not in `ITEM_CATALOG` yet; their `sell_value` is set to 40% of the vendor price, rounded down. "Limited" items have per-player stock (§7.3).

**Future work:** ammunition (arrows) and bags are deferred and are not sold in this pass.

### 5.1 Garrick Ironhand, Blacksmith

| item_id | Item | Vendor price | Buyback (`sell_value`) | Stock |
| --- | --- | --- | --- | --- |
| `copper_dagger` | Copper Dagger *(new)* | 24 | 9 | unlimited |
| `hunting_knife` | Hunting Knife *(new)* | 40 | 16 | unlimited |
| `iron_broadsword` | Iron Broadsword | 30 | 12 | unlimited |
| `apprentice_ash_staff` | Apprentice Ash Staff | 30 | 12 | unlimited |
| `sanctified_mace` | Sanctified Mace | 30 | 12 | unlimited |
| `forged_iron_blade` | Forged Iron Blade | 100 | 25 | unlimited |
| `ashen_greatsword` | Ashen Greatsword | 70 | 28 | unlimited |
| `ashen_iron_greatsword` | Ashen Iron Greatsword | 208 | 52 | limited, 3 per player |

### 5.2 Brunhild Stoneguard, Armorer

| item_id | Item | Vendor price | Buyback (`sell_value`) | Stock |
| --- | --- | --- | --- | --- |
| `iron_chain_coif` | Iron Chain Coif *(new)* | 44 | 17 | unlimited |
| `iron_chain_hauberk` | Iron Chain Hauberk *(new)* | 96 | 38 | unlimited |
| `iron_plate_helm` | Iron Plate Helm *(new)* | 72 | 28 | unlimited |
| `iron_plate_cuirass` | Iron Plate Cuirass *(new)* | 140 | 56 | unlimited |
| `forged_iron_helm` | Forged Iron Helm | 96 | 24 | unlimited |
| `forged_iron_chestplate` | Forged Iron Chestplate | 128 | 32 | unlimited |
| `ashen_scale_cuirass` | Ashen Scale Cuirass | 80 | 32 | unlimited |
| `basalt_warden_helm` | Basalt Warden Helm | 160 | 40 | limited, 3 per player |

### 5.3 Mirelle Threadwhistle, Tailor and Leatherworker

| item_id | Item | Vendor price | Buyback (`sell_value`) | Stock |
| --- | --- | --- | --- | --- |
| `linen_cap` | Linen Cap *(new)* | 16 | 6 | unlimited |
| `linen_tunic` | Linen Tunic *(new)* | 20 | 8 | unlimited |
| `wolfhide_jerkin` | Wolfhide Jerkin | 36 | 15 | unlimited |
| `cured_leather_tunic` | Cured Leather Tunic *(new)* | 48 | 19 | unlimited |
| `boarhide_helm` | Boarhide Helm | 88 | 22 | unlimited |

### 5.4 Odette Vialbright, Alchemist

| item_id | Item | Vendor price | Buyback (`sell_value`) | Stock |
| --- | --- | --- | --- | --- |
| `minor_healing_potion` | Minor Healing Potion | 8 | 3 | unlimited |
| `minor_mana_draught` | Minor Mana Draught | 8 | 3 | unlimited |
| `greater_healing_potion` | Greater Healing Potion | 20 | 8 | unlimited |
| `greater_mana_draught` | Greater Mana Draught | 20 | 8 | unlimited |
| `silverleaf_salve` | Silverleaf Salve | 48 | 12 | limited, 3 per player |
| `weak_antidote` | Weak Antidote *(new)* | 12 | 4 | unlimited |
| `silverleaf_herb` | Silverleaf Herb | 8 | 5 | unlimited |
| `empty_vial` | Empty Vial *(new)* | 4 | 1 | unlimited |

### 5.5 Tobin Copperkettle, General Goods

| item_id | Item | Vendor price | Buyback (`sell_value`) | Stock |
| --- | --- | --- | --- | --- |
| `mining_pick` | Mining Pick *(new)* | 20 | 8 | unlimited |
| `skinning_knife` | Skinning Knife *(new)* | 16 | 6 | unlimited |
| `simple_torch` | Simple Torch *(new)* | 4 | 1 | unlimited |
| `empty_vial` | Empty Vial *(new)* | 4 | 1 | unlimited |
| `crystal_vial` | Crystal Vial *(new)* | 12 | 4 | unlimited |
| `linen_cloth` | Linen Cloth *(new)* | 6 | 2 | unlimited |
| `coarse_thread` | Coarse Thread *(new)* | 4 | 1 | unlimited |
| `iron_ore` | Iron Ore | 16 | 10 | unlimited |

### 5.6 Hobb Barrelwick, Provisioner

| item_id | Item | Vendor price | Buyback (`sell_value`) | Stock |
| --- | --- | --- | --- | --- |
| `loaf_of_bread` | Loaf of Bread *(new)* | 4 | 1 | unlimited |
| `cheese_wedge` | Cheese Wedge *(new)* | 6 | 2 | unlimited |
| `smoked_boar_sausage` | Smoked Boar Sausage *(new)* | 10 | 4 | unlimited |
| `mug_of_ale` | Mug of Ale *(new)* | 4 | 1 | unlimited |
| `apple_cider` | Apple Cider *(new)* | 6 | 2 | unlimited |
| `hearty_stew` | Hearty Stew *(new)* | 16 | 6 | unlimited |

### 5.7 Wren Quickfletch, Bowyer and Fletcher

| item_id | Item | Vendor price | Buyback (`sell_value`) | Stock |
| --- | --- | --- | --- | --- |
| `short_bow` | Short Bow *(new)* | 36 | 14 | unlimited |
| `hunting_bow` | Hunting Bow *(new)* | 60 | 24 | unlimited |
| `long_bow` | Long Bow *(new)* | 90 | 36 | unlimited |
| `yew_longbow` | Yew Longbow *(new)* | 130 | 52 | unlimited |
| `ash_recurve_bow` | Ash Recurve Bow *(new)* | 180 | 72 | limited, 3 per player |
| `bowstring` | Bowstring *(new)* | 8 | 3 | unlimited |

### 5.8 Drop and quest items (buyback only)

No vendor sells these, so the buyback is their only price. Buyback is the existing `sell_value`, unchanged.

| item_id | `sell_value` (buyback) |
| --- | --- |
| `wolf_pelt` | 4 |
| `boar_tusk` | 6 |
| `ashen_fang` | 10 |
| `mossy_core` | 14 |
| `basalt_shard` | 24 |
| `ashen_cap_mushroom` | 8 |

## 6. Vendor buy and sell rules

These follow Merchant Mara's existing flow and validation order.

- **Open the shop.** `VendorCatalogRequest { npc_entity_id }` within 5.0 m of a vendor. The server replies with `VendorCatalog` listing **that NPC's** stock.
- **Buy.** `VendorBuy { npc_entity_id, item_id, quantity }`. Validation order: `caster_dead` → `invalid_target` (not a vendor, or the Auctioneer) → `out_of_range` → `bad_message` (quantity out of range) → `unknown_item` (not in this vendor's stock) → `sold_out` → `insufficient_gold` → `inventory_full`.
- **Sell.** `VendorSell { npc_entity_id, bag_slot, quantity }`. Any vendor buys any item. Validation order: `caster_dead` → `invalid_target` → `out_of_range` → `bad_message` → `empty_slot` → `bad_message` (quantity more than the slot holds) → `gold_cap`.
- **Interaction model.** Right-click the vendor, or press `E` with the vendor targeted (ADR-0022 §2). The server range check stays 5.0 m.

## 7. Economy rules (binding)

### 7.1 No profit loops

Buyback keeps each item's existing `sell_value` (about 40% of the vendor price), so Mara and Bram do not change. A vendor never sells an item below its own vendor price for that item. For drop and quest items, the buyback (`sell_value`) is the only price. A CI check over the item data fails if any vendor's sell price for an item is at or below that item's `sell_value`.

QA tests:
- **E1.** CI: for every vendor stock entry, including Mara's and Bram's, `vendor_price > sell_value` of that item. Passes on the draft data; fails if a test fixture sets a vendor price equal to or below the item's `sell_value`.
- **E2.** Buy one `iron_broadsword` (30) and sell it back: gold drops by 30 − 12 = 18. Repeat buy → sell 50 times; gold never increases.
- **E3.** Buy `minor_healing_potion` from Mara's list price in Kingsmarket and sell to a different Kingsmarket vendor: the player loses gold. Cross-vendor resale never profits.
- **E4.** Sell a `wolf_pelt`: gold rises by exactly its `sell_value`, 4. Selling to Mara or Bram pays the same 4 as before this change.

### 7.2 Every trade is all or nothing

Each buy or sell runs on the zone's single tick thread as one SQLite transaction that writes the gold and the bag together, plus the character's limited stock when the item is limited (§7.3). This replaces `spawn_save` for trades. Memory is updated only after the commit, and `InventorySync` is sent only after that. One account can have only one session (`AccountAlreadyLoggedIn`), so no request id or item lock is needed. A disconnect means the trade either fully committed or never happened.

QA tests:
- **E5.** Disconnect the client right after sending `VendorBuy`, then log in again: gold and bag show either the full purchase or no change, never gold spent without the item or the item without payment.
- **E6.** Make the SQLite commit fail (for example a read-only database in a test): the server returns an error, memory is unchanged, and no `InventorySync` reports a change.
- **E7.** Send 20 alternating buys and sells quickly; after each, the saved row in SQLite matches the `InventorySync` gold and bag.

### 7.3 Stock

Basic goods are unlimited. Each vendor may have up to 2 limited items, with stock tracked per player and refilling 15 minutes after purchase, so one player can't sell out the shop for everyone. When a player is out, the server rejects the buy with `sold_out` and the restock seconds, which the client shows as "sold out, restocks in Xm".

Limited stock is persisted in SQLite, so logging out, changing zones or restarting the server does not refill it:

```sql
CREATE TABLE IF NOT EXISTS vendor_limited_stock (
    character_id     INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
    vendor_id        INTEGER NOT NULL,
    item_id          TEXT    NOT NULL,
    remaining        INTEGER NOT NULL,
    restock_at_unix  INTEGER NOT NULL,
    PRIMARY KEY (character_id, vendor_id, item_id)
);
```

- `vendor_id` is the vendor's NPC entity id. `restock_at_unix` is an absolute unix time, 900 seconds after the purchase, not a countdown. The client still receives `restock_seconds`, computed from that time.
- The server writes the row in the **same SQLite transaction** as the trade. If the trade fails, the row does not change.
- On load, and whenever the stock is read or bought, if `restock_at_unix` has passed, the row resets to full. No row means full stock.

QA tests:
- **E8.** CI: no vendor has more than 2 limited items.
- **E9.** Player A buys all 3 `ashen_iron_greatsword` from Garrick; the next buy returns `sold_out` with `restock_seconds` ≤ 900. Player B can still buy 3.
- **E10.** After 15 minutes (or a scaled test clock), A's stock is back.
- **E11.** Unlimited items: buy 20 `loaf_of_bread` repeatedly; never `sold_out`.

### 7.4 Limits

Quantity is from 1 to 200 per trade. Bought items spread across bag slots (topping up partial stacks first, then empty slots). If the whole quantity won't fit, the whole trade fails with `inventory_full` and nothing changes. The server works out every price itself and ignores any price the client sends. Gold stays a `u32`, capped at `MAX_GOLD` = 9,999,999, using checked arithmetic. A sale that would go over the cap is rejected with `gold_cap`, and coin never wraps around.

QA tests:
- **E12.** `VendorBuy` with quantity 0, or 201, returns `bad_message`. Same for `VendorSell`. Quantity 200 is accepted when it fits.
- **E12b.** With bag space for 30 `loaf_of_bread`, buy 25: they spread across slots and the buy succeeds. Buy 31: `inventory_full`, and gold and bags are unchanged.
- **E12c.** `VendorSell` names one `bag_slot`; a quantity above that slot's count returns `bad_message`, as Mara's code does today.
- **E13.** Send `VendorBuy` with an extra `"price": 0` field: the server charges the real price (unknown fields are ignored) or rejects the message; gold never drops by 0 for a paid item.
- **E14.** Set gold to `MAX_GOLD − 1` and sell an item with buyback ≥ 2: `gold_cap`, gold unchanged, item still in the bag. Selling an item with buyback 1 succeeds and gold equals `MAX_GOLD`.
- **E15.** Unit test: checked multiplication of price × quantity that would exceed `u32::MAX` returns an error instead of wrapping, and a result above `MAX_GOLD` is rejected with `gold_cap`.

### 7.5 Additional tests from QA review

- **E16.** A player buys all 3 `ashen_iron_greatsword` from Garrick, and the server stores the row in `vendor_limited_stock`. Before `restock_at_unix`, the player logs out and back in: the remaining stock is still 0 and the restock time is unchanged, and another buy returns `sold_out` with that same time. The player then travels to Zone 1 and returns to Zone 3: again no refill and the same restock time. After `restock_at_unix`, loading the character resets the row to full (3).
- **E17.** A player with enough gold has room for only 150 of 200 `loaf_of_bread`, including a partial stack, and has already bought part of a limited item. `VendorBuy` for 200 `loaf_of_bread` returns `inventory_full`. Gold, every bag slot (including the partial stack) and all of the character's vendor stock rows are unchanged, in memory and in SQLite. Repeat with a test-fixture limited item that has at least 200 units in stock: the buy still returns `inventory_full`, and its `vendor_limited_stock` row is unchanged.
- **E18.** Stand within 5 m of the Auctioneer (`1000207`). `VendorCatalogRequest` (the request for `VendorCatalog`), `VendorBuy` and `VendorSell` sent to him each return `invalid_target`, and gold and bags do not change. Talking to him still gives "The Auction House opens soon."


## 8. Protocol changes (spec only, Protocol v0.11)

No new messages. Kingsmarket uses the existing `VendorCatalogRequest`, `VendorCatalog`, `VendorBuy` and `VendorSell`. `protocol_version` goes from 10 to 11 because of the new error codes and the new catalog fields.

### 8.1 `VendorCatalog` (S → C), additive fields

```json
{
  "type": "VendorCatalog",
  "npc_entity_id": 1000200,
  "npc_name": "Garrick Ironhand",
  "items": [
    { "item_id": "iron_broadsword", "buy_price": 30, "sell_price": 12 },
    { "item_id": "ashen_iron_greatsword", "buy_price": 208, "sell_price": 52,
      "stock_remaining": 3, "restock_seconds": 0 }
  ]
}
```

- The catalog is the stock of `npc_entity_id`, not the zone's.
- `buy_price` is the vendor price. `sell_price` is the buyback, the item's `sell_value`, as in Mara's catalog today.
- `stock_remaining` and `restock_seconds` appear only on limited items and are for this player. `restock_seconds` is 0 unless the item is sold out for this player.

### 8.2 `VendorBuy` / `VendorSell` (C → S), unchanged shape

```json
{ "type": "VendorBuy", "npc_entity_id": 1000200, "item_id": "iron_broadsword", "quantity": 1 }
{ "type": "VendorSell", "npc_entity_id": 1000203, "bag_slot": 0, "quantity": 2 }
```

Quantity must be `1..=200`. Bought items spread across bag slots; if they won't all fit, the whole trade fails with `inventory_full`. Any price field from the client is ignored.

### 8.3 Error codes and client messages

Failures keep using `Error { code, message }`. `sold_out` adds `restock_seconds`:

```json
{ "type": "Error", "code": "sold_out", "message": "sold out", "restock_seconds": 540 }
```

| Code | New? | Client message |
| --- | --- |
| `caster_dead` | existing | "You can't trade while dead." |
| `invalid_target` | existing | "You can't trade with that." |
| `out_of_range` | existing | "You are too far away." |
| `bad_message` | existing | "That quantity isn't allowed." |
| `unknown_item` | existing | "That vendor doesn't sell that item." |
| `sold_out` | **new** | "Sold out, restocks in {ceil(restock_seconds / 60)}m." |
| `insufficient_gold` | existing | "You don't have enough gold." |
| `gold_cap` | **new** | "You can't carry any more gold." |
| `inventory_full` | existing | "Your bags are full." |
| `empty_slot` | existing | "That bag slot is empty." |

The client shows the server's code and never changes gold or bags until the server confirms with `InventorySync`.

## 9. Build phases and owners

| Phase | Owner | Work |
| --- | --- |
| C1 Zone data | Server Dev | Register Zone 3: `ZONE_3_ID = 3`, `ZONE_3_NAME = "Kingsmarket"`, `zone_name()`, embed `zone_3` terrain, `build_zone_3_npcs` and `build_zone_3_world_objects` (today the builders return Zone 1 for any zone other than 2), register the zone in `ZoneManager`, add the four portals to `PORTALS`, add the placeholder Auctioneer. Load `colliders` once ADR-0022's loader exists. |
| C2 Vendor service | Server Dev | Vendor stock becomes per NPC: `vendor_stock_for_zone` is replaced by a per-vendor lookup keyed by NPC entity id. Buyback stays each item's `sell_value`. Add the 29 new items (§5) to `ITEM_CATALOG`; bows use the existing weapon kind and slot; food gets a simple out-of-combat heal over time. Limited stock per player with 15 min restock, persisted in the SQLite `vendor_limited_stock` table (§7.3). Each trade is one SQLite transaction, with memory updated only after the commit, replacing `spawn_save` for trades. `MAX_GOLD` = 9,999,999 on the existing `u32` gold. Quantity `1..=200` with buys spread across bag slots (all or nothing). `sold_out` and `gold_cap`. CI price check. |
| C3 Protocol | Server Dev | Protocol v0.11 text in `protocol/messages.md` per §8. |
| C4 Buildings | Client Dev | Kingsmarket terrain, walls, gate, fountain, 8 buildings with open doorways, props; client prediction against `zone_3.json` colliders; remove the zone clamp so zone 3 is no longer shown as zone 1 (`AethervaleTerrainActor`, `AethervaleWorldMap` and other `ClampedZone` sites). |
| C5 Vendor UI and presentation | Client Dev | Vendor window shows that vendor's stock, prices, buyback, limited stock and restock time, the greeting, and the §8.3 messages; zone banner text "Kingsmarket"; Kingsmarket on the World map (§10). |
| C6 Checks | QA | Headless tests for E1–E18, portal travel to and from Zone 3, range checks at each vendor, collider clearance lint for Zone 3, and an in-game pass. |

## 10. Zone banner and World map

- **Zone banner:** "Kingsmarket", shown on login in Zone 3 and on every `ZoneTransfer` into it. `ZoneTransfer.zone_name` comes from `zone_name()`, which needs the Zone 3 entry.
- **World map:** layout matches ADR-0022 (PR #188), which adds `world_origin: [x, z]` to each zone file. North is −Z.

| Zone | Name | `world_origin` |
| --- | --- |
| 1 | Aethervale Starter Valley | `[0, 0]` |
| 2 | Ashenwood Hollow | `[240, 0]` |
| 3 | Kingsmarket | `[120, −240]` |

Kingsmarket sits north, between and above the two zones, so its south gate faces them. Links: 1–2, 1–3, 2–3. `zone_3.json` carries `world_origin: [120.0, -240.0]`.

## 11. Acceptance criteria

1. A player uses a portal in Zone 1 or Zone 2 and arrives inside Kingsmarket's south gate; the banner reads "Kingsmarket". Return portals take the player back.
2. The player walks through the main gate, along the main street, into the square, and into each of the 8 buildings through its doorway. Walls, counters, the fountain and props block movement; nothing lets the player walk through them, and there is no rubber-banding.
3. Each of the 7 vendors can be reached from the customer side of its counter and opens its own stock list on right-click or targeted `E` within 5 m.
4. Each vendor sells only its listed stock at the listed prices and buys any item for the listed buyback.
5. Talking to the Auctioneer gives "The Auction House opens soon." and does not open a vendor window.
6. Economy tests E1–E18 pass.
7. The World map shows Kingsmarket with its name, and highlights it when the player is there.
8. All CI checks pass.

## 12. Where the code differs from these decisions, and code changes needed

1. **Currency.** Ruled: currency stays a single gold unit stored as `u32`, with `MAX_GOLD` = 9,999,999 and checked arithmetic. No change to the gold type.
2. **Buyback.** Ruled: buyback keeps each item's existing `sell_value`, so Mara and Bram do not change.
3. **Quantity.** `VendorBuy` caps quantity at `MAX_VENDOR_QUANTITY = 20` as well as `max_stack`; the rule says 1 to 200 per trade, spreading across bag slots. `MAX_VENDOR_QUANTITY` must rise from 20 to 200, and the `max_stack` check on `VendorBuy` must go, with placement across slots instead.
4. **Atomic saves.** Saves are asynchronous (`spawn_save`) and happen after memory changes. Ruled: trades become one SQLite transaction, with memory updated only after the commit, replacing `spawn_save` for trades.
5. **Stock per zone.** Ruled: vendor stock becomes per NPC; `vendor_stock_for_zone` is replaced by a per-vendor lookup (Server Dev, C2).
6. **Zone 3 unknown.** `zone_name`, `build_zone_npcs`, `build_zone_world_objects`, `ZoneManager` and the client's zone clamp know only zones 1 and 2. An unknown zone falls back to Zone 1 content. Ruled: Zone 3 registration goes in Server Dev's phase (C1) and the client clamp in Client Dev's phase (C4).
7. **Zone schema.** Zone files hold terrain only. NPC spawns, player spawn, portals and vendors live in Rust, so they are in `zone_3_kingsmarket_draft.json`. Code must either read that file or copy its values into Rust. Either way, the CI lint must be given the Zone 3 spawn and NPC placements, so it checks them against colliders instead of only checking the schema.
8. **New items.** 29 stock items are not in `ITEM_CATALOG`; Server Dev adds them in C2. Bows use the existing weapon kind and slot. Food gets a simple out-of-combat heal over time. Ammunition and bags are deferred to future work.
9. **Auctioneer.** A placeholder in this pass; talking to him gives "The Auction House opens soon." M20 adds the real Auction House.

## 13. Risks

- Making trades wait for the SQLite commit adds latency to the tick if the database is slow; measure it.
- Placeholder buildings and props depend on the asset pipeline; interiors need lighting.
- Portal positions in Zones 1 and 2 are proposals and must be checked against M19.1 colliders.
