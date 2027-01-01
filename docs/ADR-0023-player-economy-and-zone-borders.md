# ADR-0023: Player Economy and Walkable Zone Borders (Milestone 20)

- **Status:** Proposed (awaiting Brent's review and QA approval)
- **Date:** 2026-12-29
- **Owner:** Aethervale Architect
- **Base:** `main` @ `cee76db`; pending Kingsmarket server [PR #202](https://github.com/bbengt1/aethervale/pull/202) @ `240377d`
- **Extends:** [ADR-0008](ADR-0008-loot-inventory-and-equipment.md), [ADR-0011](ADR-0011-quests-friendly-npcs-vendors-and-economy.md), [ADR-0015](ADR-0015-world-expansion-and-atmosphere.md), [ADR-0019](ADR-0019-guilds-whispers-and-crafting.md), [ADR-0022](ADR-0022-collision-and-interaction.md), [Zone 3 Kingsmarket](ZONE-3-KINGSMARKET.md)
- **Plan:** [MILESTONE-20.md](MILESTONE-20.md)
- **Protocol / DB:** `protocol_version` 11 → **12**; SQLite `user_version` 6 → **7**, after the current Kingsmarket work (#202) lands.

## 1. Context

[ROADMAP.md](ROADMAP.md) lists M20 as Player Economy: a two-party trade window with mutual confirmation, asynchronous item and gold mail, cross-zone Auction House listings with buyouts, the city zone, and walkable borders between zones. ADR-0019 and ADR-0022 deferred the same work. No earlier document defines its details. Kingsmarket's seven vendors are being built from the Zone 3 spec; M20 finishes the city by opening its eighth building. Aldous Goldquill (`1000207`, Zone 3 `(0.00, -31.50)`, inside the Auction House) stops saying "The Auction House opens soon" and runs bids and buyouts.

| Area | Current behavior | Consequence for M20 |
| --- | --- | --- |
| Tick | `server/src/protocol/mod.rs`: `TICK_RATE_HZ = 20`, `TICK_INTERVAL_MS = 50`, `TICK_DT = 0.05`. `spawn_zone_manager_with_ai` uses that interval. Client `FMovementSim::TICK_DT` is also `0.05`. | The Architect decided to keep 20 Hz / 50 ms. See §2. |
| Gold | `ZonePlayer.gold` and `CharacterRecord.gold` are `u32`. On `main` there is no 9,999,999 cap; loot, party shares, quest rewards and vendor sales use `saturating_add`. | #202 adds `MAX_GOLD = 9_999_999` and checked vendor sales. Its loot and quest paths still use `saturating_add`. |
| Saves | On `main`, vendor buy and sell change memory, send `InventorySync`, then call `spawn_save`, which only logs failures. | #202 adds `commit_vendor_trade`, SQLite v6 and `characters.save_seq`. M20 generalizes that commit. |
| Quantity | `MAX_VENDOR_QUANTITY = 20` on `main`; #202 raises it to 200. | Stacks are 1 or 20, so a 200-item offer must gather items across several bag slots. |
| Sessions | `InMemorySessionStore` allows one session per account and one per character (`AccountAlreadyLoggedIn`, `AlreadyInWorld`). | Compliant for simultaneous sessions. Disconnect still leaves a reconnect race (§3.3). |
| Zones | One `ZoneManager` actor steps all zones. Transfers use `PORTALS`, `take_player_for_transfer` and `accept_transferred_player`. | Borders reuse this in-process path. |
| Bounds | Server movement, `step_towards`, push-out, `CharacterRecord::sanitized_with_terrain`, `HeightmapTerrain::height_at_f64` and client `FMovementSim::ClampToZone` clamp to `-100..100`. | All must understand corridors, or a player saved in a corridor is moved back on login. |
| Items | `character_inventory` has 16 slots (`BAG_CAPACITY = 16`) of `(item_id, quantity)`. `ItemDef` has no binding flag and items have no instance ids. | Escrow stores the same `(item_id, quantity)` pairs. |

## 2. Binding constraints

- Gold is one `u32` unit, capped at **9,999,999**. Use checked addition, subtraction and multiplication, and `try_from` for conversions. Failure rejects the whole operation.
- Every transfer of gold or items is one SQLite transaction. Memory changes only after a successful commit, and client notifications follow.
- One session per character (in practice, one per account).
- **Tick rate (decided):** the Architect ruled that the simulation tick stays at **20 Hz / 50 ms**. M20 timers are defined in seconds or milliseconds and converted using `TICK_RATE_HZ`.
- Item quantities are **1–200** per entry. The total units one character offers in a direct trade, sends in one mail, or puts in one auction listing is also at most 200. No items are required for a gold-only trade side or mail.
- Errors remain `Error { code, message }`, extending the vendor codes in Zone 3 spec §8.3.
- Nothing merges without QA approval and all five CI checks green.

### Pre-trade hardening

Before direct trade, mail or the Auction House is enabled, Server Dev must complete these prerequisites, and QA must verify them:

- Loot, quest and crafting changes to gold or items commit to SQLite before memory updates.
- Every gold source enforces `MAX_GOLD` (9,999,999) with checked arithmetic.
- The fast-reconnect stale-load race is fixed (§3.3): a reconnecting character loads only after the previous session's final state is saved.

## 3. Shared economy rules

### 3.1 Transactions

Handle trade, mail and auctions in `ZoneManager`, which processes all zones' commands and ticks serially. Generalize #202's `write_character_tx` into `commit_economy`, using the same `SqliteStore` connection:

1. Verify the request comes from the character's current session and zone epoch. Check for a previously completed request with the same id.
2. Validate live state and compute proposed gold and bags on copies.
3. `BEGIN IMMEDIATE`; write the operation, affected characters, mail, auctions, ledger and save sequences; commit once.
4. After commit, update live state, then send the result and `InventorySync`.

On failure, roll back, leave memory unchanged and return `persistence_failed`.

Sale proceeds, refunds and other deliveries are always mail. They never write directly to another character's wallet, so offline recipients need no character-row update. Direct trade writes two characters, both online.

### 3.2 Stale saves and other asset changes

- Every character write uses a new `save_seq`, strictly greater than the stored value. Shutdown flushes and all other production saves must be sequenced. #202 currently lets unsequenced `save` writes win; retire those from production paths.
- Before enabling player trading, move loot pickup (including party gold), quest rewards, harvesting, crafting, item use, item drop, equip/unequip and guild creation onto commit-first transactions. Today several of these only mark the player dirty or save asynchronously. Movement saves may remain asynchronous and sequenced.
- Loot gold above the cap stays in the loot drop after the player takes what fits. Excess party gold is mailed to that member as system mail in the same transaction. A quest turn-in that would exceed the cap fails with `gold_cap` and changes nothing.
- Use `PRAGMA synchronous = FULL` instead of the current `NORMAL`, so acknowledged commits survive power loss in WAL mode.
- A skipped character write (equal or older `save_seq`, or a missing character) is never a success. The server logs `warn!` and leaves the stored row unchanged. `save_seq` returns `PersistenceError::StaleSave`; commit-first mutations roll back the whole transaction, including all party members or a guild creation, and do not change live memory.
- A final save that is skipped keeps its barrier. Retries of that stale snapshot reuse the rejected sequence so they cannot overwrite a newer stored state; the character remains blocked while the conflict persists. Transient database failures are retried with a fresh sequence. If a party-gold split fails, the original rolled gold and items are placed in the mob's loot drop so they can be picked up once.

### 3.3 Disconnect and reconnect

In `server/src/gateway/mod.rs`, disconnect sends `ZoneCommand::Leave` without asking for a reply and then calls `sessions.remove_session`. `CharacterEnterWorld` loads the character directly from SQLite. A fast reconnect can therefore load the character before the queued leave is processed.

Make disconnect wait for an acknowledged leave. `ZoneManager` cancels any open trade, commits the departing character and replies; only then does the gateway release the session. If that save fails, keep a barrier for the character and retry the save before allowing another load. The next join also checks that no live entity exists for the character.

### 3.4 Items and idempotency

- Only bag items can move; equipped items must first be unequipped. Add `tradable` to `ItemDef`, set to `true` for every item in `ITEM_CATALOG` after #202. A future bound item has `false` and returns `item_not_tradable`.
- An item entry is `{ "item_id": "...", "quantity": 5 }`. The server takes units from bag slots in ascending order. Duplicate item ids in one list, and negative, fractional or out-of-range quantities, return `bad_message`. Too few units returns `insufficient_items`.
- Receiving items fills partial stacks first, then empty slots. If everything does not fit, fail with `inventory_full`.
- The acting character always comes from the session.
- Every mutating economy request carries `request_id` (1–64 ASCII characters, unique per character). Retrying the same id and payload returns the stored result without applying it again. Reusing an id with a different payload returns `bad_message`. Retain committed request records for 30 days. A restarted client reloads its state before sending new requests.

## 4. Direct trade

1. Start from **Trade** in another player's context menu or `/trade <name>`; the `E`/`F` rules of ADR-0022 are unchanged. `TradeRequest { target_entity_id }` requires another player in the same zone. Both players must be alive, out of combat (using `OUT_OF_COMBAT_DELAY_TICKS`), free of other trades, and within 5.0 m (`INTERACT_RANGE`). Invitations expire after 30 s. A character may have one outgoing invitation and one open trade.
2. `TradeRespond { trade_id, accept }` opens the window.
3. `TradeSetOffer { trade_id, items, gold }` replaces that side's offer: at most 6 item entries, and gold from 0 to 9,999,999. Offered assets remain in the bag or wallet until settlement.
4. Each side confirms with `TradeConfirm { trade_id, revision, request_id }`. **Any change to either offer increments `revision` and clears both confirmations.** An external change to either player's bag or gold does the same; if an offered asset is no longer available, cancel the trade. Each live character has an in-memory `asset_rev: u64`, independent of the persistence version and `save_seq`. Gold, bag items and equipment are private and can only be changed through `PlayerAssets` methods, which advance `asset_rev` on every change. Each `TradeConfirm` records the confirmed revision and both participants' `asset_rev`. Before committing settlement, the server compares those values; if any differs, it does not commit, clears both confirmations, increments the trade revision and sends `TradeState` to both players, returning `stale_state` to the confirming player. If either participant has an economy commit in flight, settlement is likewise refused and the trade is reset by the same rule; both players must confirm again. Ordinary saves and autosaves neither change `asset_rev` nor count as in-flight economy commits. When #253 moves economy commits to a worker, the in-flight marker must remain set until the result has been applied to memory or discarded. Existing notification hooks remain, and the zone automatically sends any remaining UI notifications after each command and tick. See the [asset mutation audit](ADR-0023-player-asset-mutation-audit.md).
5. When both have confirmed the same revision, recheck sessions, zone, distance, life, combat, assets, bag space and gold. Remove both sides' outgoing items, then add incoming items. Final gold is `gold - outgoing + incoming` with checked math. Commit both characters and the ledger together, then send `TradeClosed { result: "completed" }` and `InventorySync` to both.
6. A failed settlement closes the trade with the error and changes nothing. Two empty offers cannot be confirmed.

`TradeCancel`, disconnect, character switch, death, combat, moving more than 5 m apart, any zone transfer, or 120 s of inactivity cancels the trade without moving assets. Open trades are not persisted across a server restart.

## 5. Mail

### 5.1 Access and contents

Add `WorldObjectKind::Mailbox`, used by right-click or targeted `E`/`F` within 5.0 m:

| Zone | Object id | Local position |
| --- | --- | --- |
| 1 Aethervale Meadow | `3000010` | `(0, 5)` |
| 2 Ashenwood Hollow | `3000110` | `(-3, 3)` |
| 3 Kingsmarket, inside the Auction House | `3000201` | `(8, -32)` |

Register these in the world-object builders (`build_zone_3_world_objects` is empty in #202), add a small circle collider for each, and run the collider lint. The HUD shows an unread-mail indicator anywhere; sending, reading and claiming require a mailbox.

- Address mail by character name using `characters.name_lower`. Recipients may be offline. Self-mail is rejected; mail to another character on the same account is allowed.
- Up to **5 attachments**, at most 200 item units in total, plus 0–9,999,999 gold. Subject 1–60 characters; body 0–1,000. Plain text only; reject control characters except body newlines.
- **No COD in M20.** Mail cannot demand payment. Direct trade and auctions cover paid exchanges, and leaving out COD avoids a common mail scam. Reject requests containing a COD field with `bad_message`.
- Sending is free and rate-limited. Removing the sender's assets and inserting the mail is one transaction.

### 5.2 Claiming, expiry and return

- A claim takes the whole mail. If the bag lacks space or gold would exceed the cap, return `inventory_full` or `gold_cap` and leave the mail unchanged. Only mail without remaining assets can be deleted.
- Player mail expires after **30 days** of real time (Unix seconds, independent of the in-game clock).
- At expiry, unclaimed player-mail assets return to the original sender. Marking the original `returned` and creating the returned mail is one transaction. The recipient may also return an unclaimed player mail manually if it still carries gold or items (§7). A mail returns at most once.
- Fully claimed and text-only mail closes at expiry.
- Returned mail and system mail (auction items, proceeds and refunds) never return again. After 30 days they remain claimable as retained mail, so paid-for assets are never destroyed and mail cannot loop.
- **Caps:** a recipient may hold **50** open player-sent mails; further player sends fail with `mailbox_full`. A sender may have at most **30** open mails among the original player mail they sent and the returned mail that came back to them. Automatic returns and system mail bypass the recipient cap so settlement cannot fail; sending and auction limits still bound them. See §7 for the warning when a character has more than 200 open system and returned mails.
- A sender may send **10** mails per 10 minutes and **30** per 24 hours, counted from persisted data. Players can block a sender with `MailBlock`; blocked sends return `invalid_target`.

## 6. Auction House

One shared market serves all three zones. Browsing, listing, bidding, buying out and canceling require an alive player within 5.0 m of Aldous Goldquill. His archetype becomes `auctioneer`; vendor messages to him still return `invalid_target`.

| Rule | Value |
| --- | --- |
| Listing | One item type, 1–200 units, sold as one lot; prices are total gold for the lot |
| Active listings | 10 per character |
| Durations | 12, 24 or 48 hours |
| Deposit | `max(1, ceil(quantity × max(sell_value, 1) × rate / 100))`; rate is 5, 10 or 15 for 12, 24 or 48 hours. Charged at listing; never refunded. |
| Cut | `floor(final_price × 5 / 100)`, deducted from seller proceeds |
| Prices | Starting bid 1–9,999,999; optional buyout ≥ starting bid and ≤ 9,999,999 |
| Bids | First bid ≥ starting bid; each later bid ≥ current bid + `max(1, floor(current bid × 5 / 100))` |

1. **List:** `AuctionCreate` removes the items, charges the deposit and inserts the auction in one transaction.
2. **Bid:** `AuctionBid { auction_id, amount, expected_version }` deducts the bid into auction escrow. The same transaction mails the previous bidder a full refund. Sellers cannot bid on or buy their own listings. The highest bidder cannot raise their own bid but may buy out.
3. **Buyout:** a bid above the buyout is `bad_message`. A bid equal to the buyout, or `AuctionBuyout`, completes the sale and refunds any different previous bidder by mail. If the highest bidder buys out, charge only the difference.
4. **Sale:** mark the auction `sold`, mail the item to the winner and mail `final_price - cut` to the seller, in one transaction.
5. **Cancel:** only the seller, only before expiry and only with no bids (`auction_has_bids` otherwise). Return the item by mail; the deposit is not refunded.
6. **Expire:** at `now >= expires_at`, bids, buyouts and cancellations fail with `auction_closed`. With a bid, settle as a sale. Without a bid, mark `expired` and mail the item back to the seller. Late bids do not extend the auction.

Process expirations at startup before accepting players, then once per second: at most 20 auctions and 20 mails per run, ordered by `(expires_at, id)`, each in its own transaction. Before handling a bid, buyout or cancellation on a due auction, settle it first. Tests use an injectable real-time clock.

`AuctionSearch` supports item-name text (up to 60 characters), item kind and `mine`, with stable `(expires_at, id)` ordering and 20 results per page. It shows current bid, buyout and time left, without revealing bidder names.

**Anti-duplication:** listing removes items from the bag. Closing or changing an auction uses `WHERE id = ? AND status = 'active' AND version = ?` and requires exactly one changed row. Each generated mail has a unique `source_key`, such as `auction:42:winner`, `auction:42:seller`, `auction:42:refund:3` or `auction:42:return`. Claiming changes an `open` mail conditionally to `claimed`. Each transaction writes ledger entries.

## 7. Protocol v12

| Area | C → S | S → C |
| --- | --- | --- |
| Trade | `TradeRequest`, `TradeRespond`, `TradeSetOffer`, `TradeConfirm`, `TradeCancel` | `TradeInvited`, `TradeState`, `TradeClosed` |
| Mail | `MailList`, `MailRead`, `MailSend`, `MailClaim`, `MailReturn`, `MailDelete`, `MailBlock`, `MailUnblock` | `MailPage`, `MailDetail`, `MailNotice`, `MailBlockList` |
| Auction | `AuctionSearch`, `AuctionCreate`, `AuctionBid`, `AuctionBuyout`, `AuctionCancel` | `AuctionPage`, `AuctionUpdated` |
| Common | Every mutation includes `request_id` | `EconomyResult { request_id, status }`, followed by `InventorySync` if assets changed |
| Handoff | `ZoneTransferReady { transfer_epoch }` | Extended `ZoneTransfer` |

Update `protocol/messages.md` in the same PR as each code change. Mail pages contain at most 10 messages, keeping responses under the 64 KiB `MAX_FRAME_LEN`.

Mail rules clarified for #218 (additive, still protocol v12):
- `MailList`, `MailRead`, `MailSend`, `MailClaim`, `MailReturn` and `MailDelete` all require the player to be alive and within 5.0 m of a mailbox. Outside that range the server returns `out_of_range` and leaves the mail unchanged. `MailNotice` on login remains the signal for unread mail when the player is away from a mailbox.
- `MailBlockList { blocked_characters }` (S → C, account-level) carries the full list of blocked character names, sorted by normalized name. The server sends it after entering the world (`LoginOk`), alongside `MailNotice`, including when the list is empty, and after every successful `MailBlock` or `MailUnblock`. A failed block or unblock returns `Error` and does not send `MailBlockList`. `MailBlock` and `MailUnblock` do not require a mailbox.
- `MailReturn` is allowed only for an original player mail that still carries gold or item attachments. Text-only mail, fully claimed mail, returned mail and system mail cannot be returned; the server returns `bad_message`, the same code used for other mail that cannot be returned. Text-only and fully claimed mail can still be deleted with `MailDelete`.
- **Retained mail (N11):** system mail and returned mail do not count toward the recipient cap of 50 open player-sent mails. They are delivered even when that cap is reached, and receiving them does not prevent the recipient from receiving further player mail. The separate sender cap of 30 (open mail sent by that sender plus returned mail received by that sender) is unchanged. When a character's combined number of open system and returned mails rises above 200, the server logs one `warn!` after committing the transaction. Further deliveries above 200 do not repeat the warning. If the count drops to 200 or fewer, the next crossing above 200 logs again. This applies to system mail, manual returns and expiry returns. The warning does not delete or refuse mail.
- **Mail page size (N11):** `MailPage` remains 10 mails per page and is limited to 64 KiB (65,536 bytes). Each page contains summaries; `MailDetail` carries one mail's body and attachments. A test stores 11 mails with 60-character four-byte Unicode subjects, 1,000-character four-byte bodies, five attachments and 200 item units, and verifies that a full page and each detail encode within 64 KiB. The existing frame encoder rejects payloads larger than 64 KiB.
- These messages are optional for normal play. Clients that ignore unknown server message types remain compatible and do not need to send any trade or mail message.

### Reason codes

Reuse the vendor codes `caster_dead`, `invalid_target`, `out_of_range`, `bad_message`, `unknown_item`, `sold_out`, `insufficient_gold`, `gold_cap`, `inventory_full` and `empty_slot`, plus existing `rate_limited`, `player_not_found`, `not_logged_in`, `dead` and `object_not_found`.

| New code | Meaning |
| --- | --- |
| `persistence_failed` | Database transaction failed; nothing changed |
| `stale_state` | Outdated trade revision, auction version or transfer epoch |
| `trade_busy` | Participant already has a trade or invitation |
| `trade_not_found` | Trade missing or caller is not a participant |
| `in_combat` | Trade or border crossing attempted during combat |
| `item_not_tradable` | Item cannot be transferred |
| `insufficient_items` | Not enough items in the bag |
| `mailbox_full` | Sender or recipient mail cap reached |
| `mail_not_found` | Mail missing, no longer open, or owned by someone else |
| `auction_limit` | Seller already has 10 active auctions |
| `auction_closed` | Auction sold, expired, canceled or missing |
| `bid_too_low` | Bid below the minimum |
| `auction_has_bids` | Seller tried to cancel an auction with a bid |
| `zone_loading` | Action sent before acknowledging a transfer |
| `character_has_economy` | Character deletion blocked by outstanding assets |
| `character_saving` | Previous session's final save is still pending after the 3 s server-side wait (`CharacterActionReject` for `enter_world`, with `retry_after_ms: 1000`) |
| `zone_join_failed` | After the save-barrier wait, the zone refused or could not complete the join (`CharacterActionReject` for `enter_world`, no `retry_after_ms`). The server logs `error!`, releases the world slot and keeps the authenticated session at character select. Never retried automatically; the player may try again manually. Distinct from `character_saving` |
| `character_load_failed` | After the save-barrier wait, loading the character from persistence failed (`CharacterActionReject` for `enter_world`, no `retry_after_ms`). The server logs `error!` and keeps the authenticated session at character select without reserving a world slot. Never retried automatically; the player may try again manually. |

Also add a corresponding `CharacterActionRejectReason` for `CharacterDelete` and `CharacterEnterWorld` (`character_saving`, with optional `retry_after_ms`).

## 8. Walkable zone borders

### 8.1 Decision: road corridors split between adjacent zones

Connect the zones with three **8 m wide road corridors**, the width of Kingsmarket's south gate. Each adjacent zone owns half of the corridor, and handoff occurs at the midpoint.

| Link | Start (world X, Z) | End (world X, Z) | Handoff | Local endpoints |
| --- | --- | --- | --- | --- |
| `z1_z2` east road | 1: `(100, 0)` | 2: `(140, 0)` | X = 120 | 1 `(100, 0)` ↔ 2 `(-100, 0)` |
| `z1_z3` west city road | 1: `(35, -100)` | 3: `(35, -140)` | Z = -120 | 1 `(35, -100)` ↔ 3 `(-85, 100)` |
| `z2_z3` east city road | 2: `(210, -100)` | 3: `(210, -140)` | Z = -120 | 2 `(-30, -100)` ↔ 3 `(90, 100)` |

Each corridor is straight and 40 m long. Zone 1 overlaps Kingsmarket's X range over world X 20..100, and Zone 2 over 140..220. In Kingsmarket, extend `paths` from both entrances to the gate road at `(0, 80)` and in through the south gate. Add paths from the Zone 1 and 2 hubs to their corridor mouths, routing around existing colliders.

**Why not grow the zones until they touch:**

- Kingsmarket is offset diagonally. Expanding rectangular zones would create much more terrain than the routes need; the three corridors add 960 m² of walkable ground.
- Existing 200 × 200 m bounds, 256 × 256 heightmaps, tile layouts, world origins and map rectangles remain. Only two narrow approaches need their heights changed.
- Edge heights differ. The east road joins 15.153 m (Zone 1) to 14.646 m (Zone 2), but Kingsmarket is flat at 0 m, while the northern rims are 16.476 m at Zone 1's exit and 22.478 m at Zone 2's exit.
- Each corridor gives a short, unambiguous handoff seam. Later zones add links as data, and the later seamless-streaming milestone can build on the same world coordinates.

### 8.2 Data, terrain and collision

Add `protocol/terrain/zone_links.json` with `links_version: 1` and each link's id, two zone ids, two world endpoints and width `8.0`. The file has top-level `version: 1`, and each link uses the keys `id`, `zone_ids`, `start`, `end`, `width` (`start` and `end` are world coordinates). `protocol/terrain/zone_links.schema.json` defines the format; `scripts/qa/lint_zone_colliders.py` fails if the file does not match it, and the server refuses to start unless `version` is 1. Server, client, World map and lint read this one file. All zones need `world_origin`: `[0, 0]`, `[240, 0]`, `[120, -240]`; the first two are added by PR #194.

- **Ownership:** for distance `u` from the first endpoint, the first zone owns `0 < u < 20` and the second owns `20 ≤ u < 40`. Core areas, including their edges, belong to their own zone.
- **1–2 height:** interpolate along X between the two edge heights at the same lateral offset. Each approach is graded over 50 m from the inner terrain to its corridor mouth, interpolating linearly at each lateral offset.
- **City-road heights:** start grading at local Z = -70 in Zones 1 and 2 and continue to Kingsmarket's edge, 70 m in total. Interpolate linearly from the starting centerline height (6.202 m in Zone 1, 3.054 m in Zone 2) to 0 m. Inside the core, blend to the original terrain over lateral offsets from 4 m to 32 m. Blend from original terrain over the first 12 m of the approach so the inner start is continuous, reaching the full road profile before the core edge. Both the lateral and the initial approach blends use smoothstep, `t * t * (3 - 2 * t)`. Bake these approaches into the heightmaps and update hashes, tile manifests, golden samples and affected collider heights. All corridors and their approaches use the same lateral blend from 4 m to 32 m, including beside the corridor halves outside the cores. Where the widened blend is still steeper than the side-band limit, the bake relaxes the side-band heights and keeps the 8 m road fixed.
- **Slope limits:** the design walkable limit is 45°. In M20 this limit is enforced only by the lint and the bake: walkable corridor and approach cells are held to 35°, which is within 45°, and side-band cells outside them, which are not walkable approach cells, are capped at 60°. The lint limits `corridor_and_approach_max_slope_deg: 35` and `side_band_max_slope_deg: 60` are defined in `protocol/terrain/zone_links.json`. No client change is needed; client prediction takes height from the heightmap.
- **Slope lint:** player centers walk within 3.6 m of the centerline of an 8 m corridor; adding the 0.4 m side margin on both sides gives the full area within 4 m of the centerline. Every cell in this area of a corridor or approach, including the 0.4 m side margins, must be at most 35°. Lint checks all cells in this area without exempting cells covered by colliders. The checked approaches are 50 m for the east road and 30 m for the city roads. Side-band cells outside this area, from 4 m to 32 m from the centerline beside corridors and approaches, are not approach cells and must be at most 60°. Slope is the maximum gradient of the bilinear heightmap surface within each 1 m cell. `scripts/qa/lint_zone_colliders.py --slopes` prints the maximum for each area.
- **Server movement:** there is no movement enforcement of slope in M20. The server sets player height from the terrain. A follow-up ADR will decide whether and how movement should enforce slope.
- **Collision:** keep player centers at least 0.4 m inside corridor sides, using ADR-0022 sliding and sub-steps of at most 0.25 m. Other zone edges stay closed. NPCs remain in their core zones.
- Clear only scenery blocking the approaches and mouths, updating both `generate_zone_colliders.py` output and client scenery. Extend `scripts/qa/lint_zone_colliders.py` to check matching halves, nonoverlapping corridors, continuous heights and reachable roads. Invalid link data prevents server startup. `generate_zone_colliders.py` keeps the generated colliders and writes the ids of the scenery and props cleared for corridors to `corridor_cleared_props` in each zone JSON. The server drops the colliders named in that list when loading; the client uses the same list to skip those props.
- **Approach clearing:** corridor_cleared_props covers each corridor and the full graded approach: 50 m for the east road (z1_z2) and 30 m for the city roads. Lint fails if active scenery remains in these areas.
- **Stable scatter IDs:** each tree and boulder ID is z<zone>_<kind>_<original index>. The original index is the candidate's attempt index in its layer, before terrain filtering, overlap rejection or corridor clearing. Each solid candidate derives its own random stream from the zone seed, its kind and that original index, so re-grading or clearing does not rename or move surviving candidates. Filtered candidates leave gaps.
- **Scatter overlaps:** the shared client scatter and generate_zone_colliders.py keep authored colliders first, then solid scatter in original order. A scattered collider is dropped if it overlaps an authored or earlier accepted collider grown by the 0.4 m player radius. Lint fails on such overlaps between active colliders. Authored compound structures and landmarks may touch each other.

### 8.3 Handoff protocol

Only the server initiates a border handoff.

1. `LoginOk` adds `transfer_epoch: 0`. Every v12 client gameplay message includes top-level `zone_epoch`, read by the gateway and checked by `ZoneManager`. A mismatch is discarded with `stale_state`. See the Protocol v12 section of `protocol/messages.md` for the exact list of checked commands. A missing `zone_epoch` is discarded without changing state and returns `bad_message`, except for `MoveInput`, which is dropped silently.
2. When a movement sub-step enters the other owner's area, record the previous source position and stop consuming that player's queued movement. The border handoff is the final step of the world tick, after movement, status effects, step_npcs and all other combat and damage sources. Only then check death, combat and in-flight economy commits. If any applies, restore the last valid source position and send the corresponding error (dead, in_combat or economy_conflict), followed by the normal WorldSnapshot with the corrected position. A refused crossing sends no ZoneTransfer.
3. Preserve world position and yaw: `destination_local = source_local + source.world_origin - destination.world_origin`. Set Y from destination terrain.
4. Commit destination zone and position in one SQLite transaction with a new `save_seq`. If this fails, keep the player at the last valid source position and send `persistence_failed`; the next snapshot restores their predicted position.
5. Cancel any open trade or invitation of the transferring player before moving them. Send both participants TradeClosed with result cancelled and reason zone_transfer before sending ZoneTransfer to the transferring player. Cancellation leaves both inventories, gold and asset_rev unchanged. A refused crossing does not transfer the player or cancel the trade through this step. Use `take_player_for_transfer` and a border mode of `accept_transferred_player`, then update `entity_zones`, without yielding between these steps. The player is in exactly one zone.
6. Send the existing `ZoneTransfer`, adding:
   ```json
   {
     "transfer_reason": "border",
     "link_id": "z1_z2",
     "transfer_epoch": 1,
     "last_processed_seq": 418
   }
   ```
   Follow it with `WorldTimeSync`, destination `Spawn`s, `LootSpawn` for every active loot drop in the destination zone, `InventorySync`, `QuestSync` and `WorldObjectSync`.
7. The client clears old-zone actors, shows the M20 loading transition, loads the destination, resets prediction and sends `ZoneTransferReady { transfer_epoch }`. Until a matching acknowledgement, ignore movement and reject interactions with `zone_loading`. After 30 s without acknowledgement, disconnect; reconnecting restores the saved destination.
8. Show the existing zone banner (`SAethervaleZoneBanner`) once for that transfer, using the destination name. Logging in or reconnecting in a corridor restores the saved corridor position and shows the banner.

Walking back is a normal handoff in the other direction; borders have no cooldown. A disconnect before the handoff commit leaves the player in the source zone; afterward, in the destination.

Runestone Portals remain fast travel, including all six directed portals in the Zone 3 spec and their existing 4.5 m range and 2 s cooldown. In v12, portals send `transfer_reason: "portal"` and use the same epoch, acknowledgement and commit-before-transfer rules; today they use `spawn_save`.

### 8.4 What other players see, and what carries over

**Observers.** A crossing is a single move from one zone to another, never a copy. In the same `ZoneManager` step as the handoff commit (step 5), the source zone sends players who can see the crossing player one `Despawn { entity_id, reason: "zone_transfer" }`. In that step it also clears NPC aggro on that player and any targets other players held on them, as portals already do. The destination zone then sends its players one `Spawn` for that entity. Nobody ever receives two `Spawn`s for one entity without a `Despawn` between them, and the player never appears in both zones. The crossing player's own client gets the `ZoneTransfer` from step 6 instead of a `Despawn`.

**Across the seam.** Each zone is still its own interest area, and the corridor does not change that. Players on opposite sides of the handoff line cannot see, target, trade with, or use `zone` chat with each other, even when they are a meter apart. Targeting someone on the other side returns `invalid_target`, and a trade attempt returns `out_of_range`. `party`, `guild` and whisper chat are already cross-zone and keep working. Party frames show the member's zone. Seeing across the seam is left for the seamless-streaming milestone.

**Stale messages from the old zone.** In v12, every server message belongs to one of the classes below. Each zone-scoped message carries a top-level `zone_epoch`. `LoginOk` and `ZoneTransfer` set the client's current epoch. The client drops any zone-scoped message whose `zone_epoch` isn't the current one, without applying it or opening any UI. **The epoch check is the guarantee.** Today one manager task runs every zone, and each player has one ordered TCP queue, so nothing from the old zone can follow `ZoneTransfer`. That ordering is only a safety net, and nothing may rely on it, because a later move to per-zone tasks or processes would break it.

| Class | Messages | Client rule |
| --- | --- | --- |
| Sets the epoch | `LoginOk`, `ZoneTransfer` | Set the current epoch. On `ZoneTransfer`, clear old-zone actors, close every zone window and cancel the target. |
| Zone-scoped (always carries `zone_epoch`) | `Spawn`, `Despawn`, `WorldSnapshot`, `CombatEvent`, `LootSpawn`, `LootDespawn`, `WorldObjectSync`, `WorldObjectUpdate`, `VendorCatalog`, `NpcVoice`, and the new `TradeInvited`, `TradeState`, `TradeClosed`, `AuctionPage` and `AuctionUpdated` | Drop the message if its epoch is stale. |
| Mixed (carries `zone_epoch` only in the cases listed) | `EquipmentUpdate` when `entity_id` isn't the recipient's own player. `ChatBroadcast` on the `say`, `yell`, `zone` and `npc` channels. `CraftRecipesSync` when it answers a station `WorldObjectInteract`, but not the copy sent at login. `Error` when it answers a zone-scoped request (vendor, loot, world object, trade, Auction House, targeting or combat). | If it carries an epoch, treat it as zone-scoped. If it carries none: **reject** an `EquipmentUpdate` for another entity, or a `ChatBroadcast` on `say`, `yell`, `zone` or `npc`. The client can tell from the message's own fields that an epoch was required, so it drops the message and logs a protocol warning. A `CraftRecipesSync` or `Error` without an epoch is treated as account-level: it may update data or show text, but it never opens a window. The recipient's own `EquipmentUpdate` carries no epoch and is always applied, and so is an `Error` that answers an account-level request such as mail, party, guild or chat. |
| Account-level (no epoch) | `HelloAck`, `HelloReject`, `AuthOk`, `AuthReject`, `AuthLoggedOut`, `CharacterListOk`, `CharacterCreated`, `CharacterDeleted`, `CharacterActionReject`, `ReturnedToCharacterSelect`, `Pong`, `WorldTimeSync`, `AbilityCooldown`, `ProgressionUpdate`, `InventorySync`, `QuestSync`, `CraftResult`, `ChatBroadcast` on the `party`, `guild` and `system` channels, `WhisperReceived`, `PartyInviteReceived`, `PartySync`, `FriendListSync`, `GuildInviteReceived`, `GuildSync`, and the new `EconomyResult`, `MailPage`, `MailDetail`, `MailNotice` and `MailBlockList` | Always apply, and never drop. Committed changes to gold, bags, equipment or progression always arrive as account-level messages, so a crossing can never hide one. |

Only a zone-scoped message from the current epoch may open a vendor, crafting, trade or Auction House window. An account-level message never opens or reopens a window. It can only update state, or a window that's already open, such as mail. `AbilityCooldown` is account-level because cooldowns carry over. Every new server message must be added to this table in the PR that introduces it. A Rust test that matches exhaustively on `ServerMessage` enforces this, so an unclassified variant won't compile.

**Carried over.** Everything on the character goes with them: health, resources, level and XP, gold, bags, equipment, quests, buffs such as `shield_wall` and `arcane_barrier` with their remaining time, ability cooldowns, and the portal cooldown. All of these are timed in server ticks on the shared clock. Players in combat can't cross (§8.3 step 2), so no damage-over-time, threat or open loot window has to transfer. The target is cleared, an open trade is canceled (step 5), and an open vendor or Auction House window closes.

### 8.5 World map

The World view of `SAethervaleWorldMap` draws the three links from `zone_links.json` and names the destination on hover. Zone views and the minimap mark corridor entrances. The player marker stays correct inside corridors.

## 9. Persistence schema and migration

Back up the database with SQLite's backup API first. Apply v6 → v7 and set `PRAGMA user_version = 7` in one immediate transaction. If any character gold is not an integer in 0..9,999,999, abort the migration and log the character ids without changing balances. Fresh databases run all migrations; restarting at v7 is a no-op. Refuse to start if the database version is newer than the binary. Rollback restores the backup together with the previous binary.

```sql
ALTER TABLE characters ADD COLUMN deleted_at INTEGER;

CREATE TABLE economy_operations (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  actor_character_id INTEGER REFERENCES characters(id),
  request_id TEXT,
  kind TEXT NOT NULL,
  payload TEXT NOT NULL,
  result_json TEXT NOT NULL,
  created_at INTEGER NOT NULL,
  UNIQUE(actor_character_id, request_id)
);

CREATE TABLE auctions (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  seller_id INTEGER NOT NULL REFERENCES characters(id),
  item_id TEXT NOT NULL,
  quantity INTEGER NOT NULL CHECK(typeof(quantity)='integer' AND quantity BETWEEN 1 AND 200),
  start_bid INTEGER NOT NULL CHECK(typeof(start_bid)='integer' AND start_bid BETWEEN 1 AND 9999999),
  buyout INTEGER CHECK(buyout IS NULL OR (typeof(buyout)='integer' AND buyout BETWEEN start_bid AND 9999999)),
  deposit INTEGER NOT NULL CHECK(typeof(deposit)='integer' AND deposit BETWEEN 1 AND 9999999),
  current_bid INTEGER CHECK(current_bid IS NULL OR (typeof(current_bid)='integer' AND current_bid BETWEEN 1 AND 9999999)),
  highest_bidder_id INTEGER REFERENCES characters(id),
  version INTEGER NOT NULL DEFAULT 1,
  status TEXT NOT NULL CHECK(status IN ('active','sold','expired','cancelled')),
  created_at INTEGER NOT NULL,
  expires_at INTEGER NOT NULL,
  closed_at INTEGER,
  CHECK((current_bid IS NULL) = (highest_bidder_id IS NULL))
);
CREATE INDEX idx_auctions_active_expiry ON auctions(status, expires_at, id);
CREATE INDEX idx_auctions_seller ON auctions(seller_id, status);

CREATE TABLE mail (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  recipient_id INTEGER NOT NULL REFERENCES characters(id),
  sender_id INTEGER REFERENCES characters(id),
  kind TEXT NOT NULL CHECK(kind IN ('player','returned','system')),
  subject TEXT NOT NULL,
  body TEXT NOT NULL DEFAULT '',
  gold INTEGER NOT NULL DEFAULT 0 CHECK(typeof(gold)='integer' AND gold BETWEEN 0 AND 9999999),
  source_key TEXT NOT NULL UNIQUE,
  auction_id INTEGER REFERENCES auctions(id),
  returned_from_id INTEGER UNIQUE REFERENCES mail(id),
  status TEXT NOT NULL CHECK(status IN ('open','claimed','returned','closed')),
  is_read INTEGER NOT NULL DEFAULT 0 CHECK(is_read IN (0,1)),
  created_at INTEGER NOT NULL,
  expires_at INTEGER NOT NULL
);
CREATE INDEX idx_mail_recipient ON mail(recipient_id, status, id);
CREATE INDEX idx_mail_sender ON mail(sender_id, status);
CREATE INDEX idx_mail_expiry ON mail(status, expires_at);

CREATE TABLE mail_attachments (
  mail_id INTEGER NOT NULL REFERENCES mail(id),
  attachment_index INTEGER NOT NULL CHECK(attachment_index BETWEEN 0 AND 4),
  item_id TEXT NOT NULL,
  quantity INTEGER NOT NULL CHECK(typeof(quantity)='integer' AND quantity BETWEEN 1 AND 200),
  PRIMARY KEY(mail_id, attachment_index)
);

CREATE TABLE mail_blocks (
  character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
  blocked_character_id INTEGER NOT NULL REFERENCES characters(id) ON DELETE CASCADE,
  PRIMARY KEY(character_id, blocked_character_id),
  CHECK(character_id <> blocked_character_id)
);

CREATE TABLE economy_ledger (
  id INTEGER PRIMARY KEY AUTOINCREMENT,
  operation_id INTEGER NOT NULL REFERENCES economy_operations(id),
  from_location TEXT NOT NULL,
  to_location TEXT NOT NULL,
  asset TEXT NOT NULL,
  quantity INTEGER NOT NULL CHECK(typeof(quantity)='integer' AND quantity > 0)
);
CREATE INDEX idx_economy_ledger_operation ON economy_ledger(operation_id);

CREATE TRIGGER characters_gold_insert_check BEFORE INSERT ON characters
WHEN typeof(NEW.gold) <> 'integer' OR NEW.gold < 0 OR NEW.gold > 9999999
BEGIN SELECT RAISE(ABORT, 'gold_cap'); END;

CREATE TRIGGER characters_gold_update_check BEFORE UPDATE OF gold ON characters
WHEN typeof(NEW.gold) <> 'integer' OR NEW.gold < 0 OR NEW.gold > 9999999
BEGIN SELECT RAISE(ABORT, 'gold_cap'); END;
```

Ledger assets are `gold` or `item:<item_id>`. Locations are strings such as `character:12`, `mail:8`, `auction:42`, `sink:deposit`, `sink:auction_cut` and `source:loot`. An active auction row holds its item and current bid; closed rows are history. Only `open` mail holds claimable assets.

The new asset tables do not cascade-delete with characters. Route `CharacterDelete` through `ZoneManager` and reject it with `character_has_economy` if the character is the seller or highest bidder of an active auction, or has any open mail received by or originally sent by that character containing assets. Otherwise, in one transaction, set `deleted_at`, remove the character's inventory, equipment and social memberships, close its remaining mail, and set its gold to zero and its `name_lower` to `#deleted:<id>`. Character lists, counts, world entry and mail lookup exclude tombstones; historical mail shows the sender as "Deleted character". Reject later saves for a tombstoned character.

After 7 days, purge closed mail and attachments, clearing `returned_from_id` references first. Keep ledger entries, operations and closed auctions for 30 days, deleting dependent rows in foreign-key order.

## 10. Threat model

| Threat | Mitigation |
| --- | --- |
| Duplicate items or gold | Escrow removes assets from the sender in the creating transaction. Conditional state changes, unique mail source keys and idempotency records move each asset once. Other inventory mutations also commit before changing memory. |
| Forged requests | The session determines the actor. The server checks ownership, range, quantities and available assets. Another player's trade, mail or auction cannot be used to claim or cancel their assets. |
| Two sessions racing | A second login is rejected. Reconnect waits for the previous session's acknowledged save. Different players' bids, buyouts and claims are serialized by `ZoneManager` and SQLite; stale versions fail. |
| Disconnect or crash mid-trade | Before commit, cancel and move nothing; after commit, keep the completed swap for both players. Restart recovers only committed SQLite state and never restores an unconfirmed trade window. |
| Stale asynchronous save | Sequenced saves discard snapshots older than a committed economy operation or handoff. |
| Overflow and gold cap | Checked math and SQL constraints reject invalid amounts. Auction value is delivered by mail; claiming fails without changing the mail if the recipient would exceed the cap. |
| Spam and market flooding | Per-account economy limit: 10 requests/s, burst 20. Searches: 2/s, burst 4. Trade invitations: 5 per minute, with a 10 s cooldown for the same target after a decline. Mail and auction caps as above; auction creation limited to 10 per 10 minutes. Mail-send limits persist across reconnects. Excess requests return `rate_limited` and change no assets. |
| Character deletion | Block deletion while related assets are outstanding, and keep existing account ownership checks. |

## 11. Consequences

- Kingsmarket becomes the player market, and mailboxes make asynchronous exchange available in every zone.
- Players can walk or run along three corridors. Loading still occurs at each handoff; seamless streaming remains a later milestone.
- More synchronous SQLite commits increase tick work. Measure commit time and keep batches bounded. If needed, move database execution to a serialized worker while preserving commit-before-memory ordering.
