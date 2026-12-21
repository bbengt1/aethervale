# Milestone 10: Quests, Friendly NPCs, Vendors & Gold Economy

- **Status:** In Progress (Kicked off 2026-12-21)
- **Prerequisite:** Milestone 9 complete (`main` @ `b8f3993`, verified live on M-series macOS)
- **Architecture:** [ADR-0011](ADR-0011-quests-friendly-npcs-vendors-and-economy.md)
- **Protocol / Persistence:** `protocol_version = 6`, SQLite `user_version = 4`

## Goal

Complete the classic Zone 1 MMORPG progression loop by adding friendly starter-camp NPCs
(**Captain Aldric** and **Merchant Mara**), an authoritative SQLite-persisted quest system with
live kill/hit tracking and rewards, a vendor buy/sell gold economy, and clean UE 5.9 quest &
vendor UI with floating `!` / `?` world markers.

## Scope & Deliverables

### 1. Protocol v0.6 (`protocol/messages.md`)
- Bump `protocol_version` from `5` to `6`.
- Add `QuestSync`, `QuestAccept`, `QuestAbandon`, `QuestTurnIn`, `VendorCatalogRequest`,
  `VendorCatalog`, `VendorBuy`, and `VendorSell`.
- Add canonical error codes: `quest_not_found`, `quest_not_available`, `quest_not_active`,
  `quest_not_ready`, `insufficient_gold`, `unknown_item`.
- Document friendly NPC archetypes (`quest_giver`, `vendor`), the 3 starter quests, and Merchant
  Mara's 6-item vendor stock.

### 2. Authoritative Rust Server (`/server`)
- **SQLite `v4` migration:** Add `character_quests` table with `ON DELETE CASCADE` while keeping
  existing `v3` accounts, characters, inventory, and gold intact.
- **Friendly Camp NPCs:** Spawn **Captain Aldric** (`1_000_006`, `(-4.5, -3.5)`) and **Merchant
  Mara** (`1_000_007`, `(4.5, -3.5)`) grounded on `zone_1_heightmap.r16`; reject hostile
  `AbilityUse` against friendly NPCs with `invalid_target`.
- **Quest Engine:** Implement `training_grounds`, `cull_the_pack`, and `tusk_trouble` with
  `QuestSync` on `LoginOk` and on every state/progress change, `5.0 m` interact range validation,
  and atomic bag-space check before `QuestTurnIn` rewards.
- **Vendor Engine:** Implement `VendorCatalogRequest`, `VendorBuy`, and `VendorSell` with `5.0 m`
  range validation, `buy_price > 2 * sell_price` anti-exploit catalog, integer gold bounds, and
  SQLite persistence.
- **Live Server Redeploy:** Redeploy the live Linux server after the Server PR merges to `main`.

### 3. UE 5.9 Client (`/client-ue`)
- Update `AethervaleCore` & `AethervaleNetSubsystem` to `protocol_version = 6` and parse/send all
  new Quest and Vendor messages (`QuestSync`, `VendorCatalog`, etc.).
- Extend `UAethervaleCharacterRigComponent` with distinct `NpcQuestGiver` (**Captain Aldric**)
  and `NpcVendor` (**Merchant Mara**) articulated rigs.
- Add billboarded overhead quest status markers above Captain Aldric (gold `!`, silver `?`,
  gold `?`) updated live from `QuestSync`.
- Add Slate UI panels:
  - Compact top-right **Quest Tracker** overlay showing active quests & live progress.
  - **Quest Dialog** (`E` near Captain Aldric) to Accept, Abandon, or Turn In quests.
  - **Vendor Buy/Sell Panel** (`E` near Merchant Mara) showing stock, gold balance, Buy buttons,
    and Sell buttons for occupied bag slots.
- Add UE 5.9 headless Automation Tests covering `v0.6` protocol parsing, friendly NPC archetype
  resolution, quest marker priority logic, and Quest/Vendor state transitions.

### 4. QA & Automated Verification (`/qa`, `docs/QA-MILESTONE-10-CHECKLIST.md`)
- Author `docs/QA-MILESTONE-10-CHECKLIST.md` mapped 1:1 to M10 acceptance criteria.
- Update the Rust QA harness to `protocol_version = 6` and add automated E2E scenarios covering:
  - Friendly NPC invulnerability (`AbilityUse` → `invalid_target`) and range enforcement
    (`out_of_range` beyond `5.0 m`).
  - Full quest lifecycle: `QuestAccept` → hit/kill progress updates → logout/re-login persistence
    → `QuestTurnIn` XP + Gold + item rewards → duplicate turn-in rejection.
  - `QuestAbandon` reset and `inventory_full` atomic turn-in guard.
  - Vendor `VendorCatalogRequest`, `VendorBuy` (including `insufficient_gold` and
    `inventory_full`), and `VendorSell` gold persistence across reconnect.

## Acceptance Criteria

Milestone 10 is done when all of the following are true:

1. `protocol_version = 6` and SQLite `v4` migration pass all server unit tests and preserve
   existing `v3` character data cleanly.
2. Captain Aldric and Merchant Mara spawn at the `(0, 0)` camp, reject combat attacks, and enforce
   `5.0 m` interaction range.
3. Players can accept, progress, abandon, and turn in all 3 Zone 1 quests with XP, gold, and item
   rewards persisting across logout/re-login.
4. Players can open Merchant Mara's catalog, sell bag items for gold, buy potions/gear, and use
   purchased potions in combat — with full server-side exploit validation.
5. UE 5.9 client displays distinct friendly NPC visuals, live overhead `!`/`?` markers, Quest
   Tracker, Quest Dialog, and Vendor Buy/Sell panel, with all 5/5 CI checks green (including
   self-hosted `UE 5.9 Compile & Automation Tests` and all Rust QA E2E scenarios).
6. Live end-to-end playtest verified by Brent on M-series macOS against the redeployed live Rust
   server.

## Work Breakdown by Role

### Architect
- Author `docs/ADR-0011-quests-friendly-npcs-vendors-and-economy.md`, `docs/MILESTONE-10.md`, and
  `protocol/messages.md` (`v0.6`).
- Review and merge Server, QA, and Client PRs once CI + QA sign-off are green.

### Server Dev
- Implement `protocol_version = 6`, SQLite `v4` (`character_quests`), friendly NPCs, quest engine,
  vendor buy/sell, and server unit tests; redeploy live server once merged.

### Client Dev
- Implement `protocol_version = 6` networking, friendly NPC rigs, overhead `!`/`?` markers, Quest
  Tracker, Quest Dialog, Vendor panel, and UE 5.9 Automation Tests.

### QA
- Author `docs/QA-MILESTONE-10-CHECKLIST.md`, update QA harness to `v0.6`, add M10 E2E scenarios,
  and verify all acceptance criteria across Server and Client PRs.
