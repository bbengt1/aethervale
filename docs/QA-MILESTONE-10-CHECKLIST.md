# Milestone 10 QA Verification Checklist — Quests, Friendly NPCs, Vendors & Gold Economy

Mapped 1:1 to [docs/MILESTONE-10.md](MILESTONE-10.md) Acceptance Criteria, [docs/ADR-0011-quests-friendly-npcs-vendors-and-economy.md](ADR-0011-quests-friendly-npcs-vendors-and-economy.md), and `protocol/messages.md` (`protocol_version = 6`).

## Acceptance Criteria Checks

- [ ] **AC #1 — Protocol v0.6 & SQLite v4 Migration:**
  - `protocol_version` bumps cleanly from `5` to `6` across `/server`, `/qa`, and `/client-ue`, rejecting mismatched handshake versions.
  - SQLite migration `user_version` `3 → 4` creates `character_quests` (`PRIMARY KEY (character_id, quest_id)`, `ON DELETE CASCADE`) idempotently inside a transaction on boot without losing existing `v3` accounts, characters, inventory, equipment, or `gold`.
  - All new v0.6 messages (`QuestSync`, `QuestAccept`, `QuestAbandon`, `QuestTurnIn`, `VendorCatalogRequest`, `VendorCatalog`, `VendorBuy`, `VendorSell`) and canonical error codes (`quest_not_found`, `quest_not_available`, `quest_not_active`, `quest_not_ready`, `insufficient_gold`, `unknown_item`) match `protocol/messages.md` 1:1.
- [ ] **AC #2 — Friendly Starter Camp NPCs, Invulnerability & Range Enforcement:**
  - **Captain Aldric** (`1_000_006`, archetype `quest_giver`, `(-4.5, -3.5)`) and **Merchant Mara** (`1_000_007`, archetype `vendor`, `(4.5, -3.5)`) spawn grounded on `zone_1_heightmap.r16` at `level = 10`, `hp = max_hp = 500`, `state = "alive"`, without shifting existing hostile NPC IDs `1_000_000`–`1_000_005`.
  - Friendly NPCs never aggro, never take damage, and reject hostile `AbilityUse` with `Error { code: "invalid_target" }`.
  - Quest and vendor interactions require the player to be `alive` and within **`5.0 m` planar distance** (`dx² + dz² <= 25.0`), rejecting farther requests with `out_of_range`.
- [ ] **AC #3 — Authoritative Quest Lifecycle, Rewards & Persistence:**
  - All 3 canonical Zone 1 quests work end-to-end:
    - `training_grounds`: `3` ability hits on `training_dummy` → `40 XP`, `10 gold`, `2 × minor_healing_potion`.
    - `cull_the_pack`: slay `3` `timber_wolf` (including DoT tick kills) → `75 XP`, `20 gold`, `1 × wolfhide_jerkin`.
    - `tusk_trouble`: slay `2` `wild_boar` → `110 XP`, `30 gold`, `1 × boarhide_helm`.
  - `QuestSync` is pushed on `LoginOk` and on every state/progress transition (`available` → `in_progress` → `ready` → `completed`).
  - `QuestAbandon` resets an active quest to `available`, duplicate `QuestTurnIn` is rejected (`quest_not_ready` / `quest_not_available`), and quest progress + completion persist cleanly across logout/re-login.
  - **Atomic Turn-In Guard:** `QuestTurnIn` checks bag space for reward items **before** mutating status, XP, or gold — returning `Error { code: "inventory_full" }` and leaving the quest in `ready` state if the bag is full.
- [ ] **AC #4 — Vendor Buy/Sell Economy & Anti-Exploit Bounds:**
  - Merchant Mara's 6-item catalog (`minor_healing_potion` 8g/3g, `minor_mana_draught` 8g/3g, `iron_broadsword` 30g/12g, `apprentice_ash_staff` 30g/12g, `sanctified_mace` 30g/12g, `wolfhide_jerkin` 36g/15g) enforces `buy_price > 2 × sell_price` so no buy/sell gold duplication is possible.
  - `VendorBuy` validates integer bounds (`quantity` in `1..=20`, `<= max_stack`), gold balance (`insufficient_gold`), bag space (`inventory_full`), and unknown item IDs (`unknown_item`).
  - `VendorSell` sells occupied bag slots (`0..=15`) for `sell_value × quantity`, validates `1 <= quantity <= stack_size`, persists updated gold & inventory to SQLite, and emits `InventorySync`.
  - Purchased `minor_healing_potion` / `minor_mana_draught` can be used from the bag in combat.
- [ ] **AC #5 — UE 5.9 Client UX, Headless Automation Tests & Full CI Green:**
  - `UAethervaleCharacterRigComponent` renders distinct articulated rigs for `NpcQuestGiver` (**Captain Aldric**) and `NpcVendor` (**Merchant Mara**).
  - Billboarded, upright overhead quest markers above Captain Aldric update live from `QuestSync` with priority **gold `?` > gold `!` > silver `?`**.
  - Pressing `E` near Captain Aldric opens the **Quest Dialog** (Accept / Turn In / Abandon); pressing `E` near Merchant Mara requests `VendorCatalogRequest` and opens the **Vendor Buy/Sell Panel**; top-right **HUD Quest Tracker** displays active quest progress live.
  - All **5/5 CI checks** (`Rust server`, `Rust QA harness`, `UE Core C++ & Python`, `End-to-end server + QA suite` including M10 E2E scenarios, and Self-Hosted `UE 5.9 Compile & Automation Tests` including new v0.6 protocol, NPC archetype, quest marker priority, and Quest/Vendor state tests) pass green on `main`, with zero private IPs or secrets.
- [ ] **AC #6 — Live Server Redeploy & M-Series macOS End-to-End Playtest (Brent):**
  - Redeployed live Linux Rust server runs `protocol_version = 6` + SQLite `v4` with existing character data intact.
  - Fresh `git pull` + `Build.sh` rebuild on M-series macOS verifies Captain Aldric & Merchant Mara visuals and `!`/`?` markers, accepting/progressing/turning in Zone 1 quests, selling loot and buying/using potions, HUD Quest Tracker, and persistence across re-login.

## Automated QA E2E Scenarios (`/qa`)

- [ ] **Scenario 18 — Friendly NPC Invulnerability & Range Enforcement:** Verify Captain Aldric (`1_000_006`) and Merchant Mara (`1_000_007`) reject hostile `AbilityUse` with `invalid_target` and reject `QuestAccept` / `VendorCatalogRequest` beyond `5.0 m` with `out_of_range`.
- [ ] **Scenario 19 — Quest Lifecycle, Abandon, `inventory_full` Guard & Persistence:** Accept `training_grounds`, verify hit progress on `training_dummy`, test `QuestAbandon` reset, re-accept and progress to `ready`, verify persistence across reconnect, verify `inventory_full` leaves quest `ready` with no duplicate XP/gold, free a slot, turn in for `40 XP` + `10 gold` + `2 × minor_healing_potion`, and reject duplicate turn-in.
- [ ] **Scenario 20 — Vendor Catalog, Buy/Sell Anti-Exploit Bounds & Persistence:** Fetch `VendorCatalog`, verify `insufficient_gold` and invalid quantity/item rejection, sell bag loot for gold, buy `minor_healing_potion` and verify gold deduction + `InventorySync`, use potion, and verify gold + inventory persist across reconnect.

## Phase Sign-Off Gates

- [ ] **Server Gate:** `protocol_version = 6`, SQLite `v4` migration, friendly NPCs, quest engine, vendor buy/sell, and server unit tests green across CI; live Linux server redeployed after merge.
- [ ] **QA E2E Gate:** Scenarios 18–20 added to `/qa`, passing locally and in `End-to-end server + QA suite` CI.
- [ ] **Client Gate:** UE 5.9 `v0.6` networking, friendly NPC rigs, overhead `!`/`?` markers, Quest Tracker, Quest Dialog, Vendor panel, and UE 5.9 Automation Tests green across all 5/5 CI checks; Brent's live macOS playtest sign-off.
