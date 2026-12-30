# Player asset mutation audit (ADR-0023 §4 item 4)

Live character gold, inventory and equipment are stored in `server/src/zone/assets.rs` (`PlayerAssets`). Its fields are private to that module. Each setter advances the character's in-memory `asset_rev` when the value changes. Autosaves and other saves do not advance it.

## Live character mutations

| Location | Function | Fields | Routed through setter | Notes |
| --- | --- | --- | --- | --- |
| `server/src/zone/mail.rs` | `handle_mail_send` | player gold, player bag | Yes | Existing UI hook retained. |
| `server/src/zone/mail.rs` | `handle_mail_claim` | player gold, player bag | Yes | Existing UI hook retained. |
| `server/src/zone/mod.rs` | `restore_discarded_economy_memory` | player gold, player bag, player equipment | Yes | Previously changed live assets without notifying trades. |
| `server/src/zone/mod.rs` | `handle_world_object_interact` | player bag | Yes | Existing UI hook retained. |
| `server/src/zone/mod.rs` | `handle_craft_request` | player bag | Yes | Previously missing UI notification (B1). |
| `server/src/zone/mod.rs` | `drain_pending_kills` | member gold | Yes | Existing UI hook retained. |
| `server/src/zone/mod.rs` | `handle_loot_pickup` | player gold, player bag | Yes | Previously missing UI notification (B1). |
| `server/src/zone/mod.rs` | `handle_item_equip` | player equipment, player bag | Yes | Existing UI hook retained. |
| `server/src/zone/mod.rs` | `handle_item_unequip` | player equipment, player bag | Yes | Previously missing UI notification (B1). |
| `server/src/zone/mod.rs` | `handle_item_use` | player bag | Yes | Existing UI hook retained. |
| `server/src/zone/mod.rs` | `handle_item_drop` | player bag | Yes | Existing UI hook retained. |
| `server/src/zone/mod.rs` | `handle_quest_turn_in` | player bag, player gold | Yes | Previously missing UI notification (B1). |
| `server/src/zone/mod.rs` | `handle_vendor_buy_inner` | player gold, player bag | Yes | Existing UI hook retained. |
| `server/src/zone/mod.rs` | `handle_vendor_sell_inner` | player gold, player bag | Yes | Existing UI hook retained. |
| `server/src/zone/mod.rs` | `handle_guild_create` | player gold | Yes | Previously missing UI notification (B2). |
| `server/src/zone/trade.rs` | `settle_trade` | pa gold, pa bag, pb gold, pb bag | Yes | The completed trade is removed before applying its settlement, so no UI reset is sent. |

Unit tests that modify live player assets also use these setters.

## Writes that do not mutate live character assets

| Location | Purpose | Routed through live setter |
| --- | --- | --- |
| `zone/mod.rs` `handle_join` | Initializes a character from storage when entering the world. Trade cannot exist for that character yet. | Initializes `PlayerAssets::new` |
| `zone/mod.rs` `take_player_for_transfer`, `accept_transferred_player` | Moves the whole live player to another zone; transfer cancels its trade. | No asset write; preserves `asset_rev` |
| `zone/mod.rs` `TradeState::try_add_item`, `TradeState::try_remove_item`; `ZonePlayer::can_fit_items`, `ZonePlayer::simulate_craft_items` | Simulated inventory changes on copies. | No; committed result is applied by the handlers above |
| `zone/mod.rs` harvest, craft, loot, equip, unequip, use, drop, quest turn-in, vendor buy/sell; `zone/mail.rs` send/claim; `zone/trade.rs` settlement | Proposed `next` / `next_a` / `next_b` copies, dropped if persistence fails. | No; live result uses setters |
| `zone/mod.rs` `to_record_like`, party gold, equip, unequip; `ZoneManager::handle_guild_create` | Proposed persistence records. | No; live result uses setters |
| `zone/mod.rs` `spawn_save` | Adjusts a background save snapshot after discarded writes. Live restoration is routed through the setters in `restore_discarded_economy_memory`. | No |
| `zone/mod.rs` `handle_loot_pickup` | Updates the gold remaining in a world loot drop. | No; player's assets use setters |
| `persistence/mod.rs` `sanitized_with_terrain`, database character creation/saving and deletion; `persistence/mail.rs` | Database records and stored mail. Offline database changes are read when the character next enters the world. | No |
| Test fixtures and persistence/gateway tests | Seed database records or modify saved snapshots. | No, unless modifying a live player |
