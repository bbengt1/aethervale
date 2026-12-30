# Milestone 20: Player Economy, Kingsmarket Auction House & Walkable Zone Borders

- **Status:** Proposed
- **Architecture:** [ADR-0023](ADR-0023-player-economy-and-zone-borders.md)
- **Prerequisites:** Kingsmarket server #202, Kingsmarket client #201, vendor window #200, World map #194, and the M19.1 interaction and collision work; Pre-trade hardening (below) before enabling the player economy
- **Protocol / DB:** protocol 11 → 12; SQLite 6 → 7
- **Estimate:** about 3–4 working weeks for the four roles, delivered as small PRs

## Goals

Finish Kingsmarket by opening its Auction House, add direct player trade and mail across all three zones, and connect Aethervale Meadow, Ashenwood Hollow and Kingsmarket with walkable road corridors. The corridors are 8 m wide; each adjacent zone owns 20 m of each 40 m gap. Runestone Portals remain fast travel.

The Architect decided that the simulation tick stays at **20 Hz / 50 ms**, matching the current server and client.

## Pre-trade hardening

**Prerequisite for enabling direct trade, mail and the Auction House.** Owner: Server Dev, verified by QA.

- Loot, quest and crafting changes to gold or items commit to SQLite before memory updates.
- Every gold source enforces `MAX_GOLD` (9,999,999) with checked arithmetic.
- Fix the fast-reconnect stale-load race: a reconnecting character loads only after the previous session's final state is saved (ADR-0023 §3.3).

**F0.** Before enabling the player economy, verify Pre-trade hardening: a failed commit during loot, quest turn-in or crafting leaves memory and SQLite unchanged; every gold source respects `MAX_GOLD`; disconnecting and immediately reconnecting loads the previous session's final saved gold, items and position.

## Phases and owners

| Phase | Owner | Work |
| --- | --- | --- |
| 20.0 Decisions and design | Architect | Review this plan and ADR-0023 with Brent; confirm the Kingsmarket dependencies have landed. |
| 20.1 Shared foundation | Server Dev | SQLite v7 migration, checked gold handling, generalized commit-first transactions, Pre-trade hardening (including conversion of other existing inventory mutations), protocol v12 and new reason codes. Ship the matching protocol update with Client Dev so the main branch remains playable. |
| 20.2 Direct trade and mail | Server Dev | Trade window state machine and atomic swap; three mailboxes; mail send, claim, return, expiry and limits. |
| 20.3 Auction House | Server Dev | Replace the placeholder Auctioneer; listings, deposits, bids, buyouts, cancellation and expiry; all deliveries by mail. |
| 20.4 Economy client | Client Dev | Trade, mail and Auction House windows; mailbox interaction; unread-mail indicator; localized display of server reason codes. Can start against the agreed protocol after 20.1. |
| 20.5 Border data and server | Server Dev | `zone_links.json`, graded approaches, corridor collision and terrain, lint, handoff protocol. Can run in parallel with 20.2–20.3 after 20.1. |
| 20.6 Border client and map | Client Dev | Corridor meshes and prediction, shared terrain data, loading handshake, existing zone banner on border transfers, World map links. |
| 20.7 QA and release | QA, Architect | QA writes `docs/qa/m20_acceptance.md` starting in 20.0 and adds tests with each phase. Architect reviews. QA completes the full suite; Brent signs off after a playtest in all three zones. |

## Acceptance criteria

QA runs these with headless clients in new `--suite m20_economy` and `--suite m20_borders` suites, included in `--suite all`. Seed inventories and positions in a temporary SQLite database before starting a dedicated test server. Clock advancement and commit-failure injection are available only in server integration tests or a test-only configuration; they are not client messages. Client presentation is checked with headless core tests and Unreal automation tests.

### Foundation
1. **F1.** Fresh database, and upgrades from v5 and v6 fixtures, reach v7 with characters, gold and bags preserved. Restarting at v7 changes nothing. A fixture with gold above 9,999,999 fails migration without altering data. The backup restores the previous database.
2. **F2.** Trade, mail and auction requests with quantity 0, -1, 1.5 or 201 return `bad_message`. A valid 200-unit stackable item gathers across multiple bag slots and succeeds. A total above 200 units on one side fails.
3. **F3.** Receiving exactly 9,999,999 gold succeeds. Receiving one more returns `gold_cap` for direct trade or mail claim and changes nothing. Unit tests cover arithmetic overflow and prices outside the allowed range.
4. **F4.** Inject a failure before commit for each trade, mail, auction and handoff transaction. Memory, SQLite and client notifications show no partial change. After a successful commit, restart the server and compare the recovered state.
5. **F5.** Delay an old asynchronous save until after a trade, mail send or handoff commits. The old save does not restore the previous assets or zone.

### Direct trade
6. **T1.** Two players exchange items and gold after both confirm. Final bags and wallets are exact, and totals are conserved.
7. **T2.** A confirms, then B changes an item or gold amount. Both confirmations clear. A's confirmation for the old revision returns `stale_state`. Repeat with B confirming first.
8. **T3.** If either resulting bag cannot fit its incoming items, neither side changes. Self-trade, third-player confirmation, cross-zone trade and trade beyond 5 m are rejected.
9. **T4.** Disconnect either player before the final confirmation: the trade cancels and neither player loses anything. Disconnect immediately after the final confirmation and reconnect immediately: both players have either the original state or the complete swap, and only one session per character exists. A second simultaneous login is rejected.

### Mail
10. **M1.** Send items and gold from each zone to an offline character. That character logs in at another zone and claims once. A repeated claim gives nothing more.
11. **M2.** A full bag or insufficient gold-cap room leaves the entire mail unclaimed. Another character cannot read, claim, return or delete it.
12. **M3.** Just before 30 days, mail remains claimable. At 30 days, unclaimed player mail returns once to the sender. Advance another 30 days: returned mail and system mail remain claimable and do not loop.
13. **M4.** Requests specifying COD are rejected. The 51st open player mail to one recipient, the 31st outstanding mail from one sender, and sends beyond the rate limits are rejected without deducting assets. Blocked senders cannot send mail.

### Auction House
14. **A1.** Interacting with Aldous Goldquill (`1000207`) opens the Auction House. The seven Kingsmarket vendors still work, and vendor requests to Aldous return `invalid_target`. Auction requests from outside Kingsmarket or beyond 5 m fail.
15. **A2.** Create listings for 12, 24 and 48 hours. Deposits match ADR-0023 §6; any other duration fails. The 11th active listing fails and leaves items and gold unchanged.
16. **A3.** B bids, C outbids B, and B receives exactly one refund mail. At expiry C receives the item by mail and the seller receives the price minus the 5% cut, even if offline.
17. **A4.** Two clients bid on the same version at the same time: one bid succeeds and the other returns `stale_state`. Race a buyout against a bid, and a buyout against expiry: exactly one sale occurs.
18. **A5.** An unsold listing expires and returns its item by mail once, including when the server was stopped across expiry. Restarting again creates no second mail. Cancellation returns the item only when there are no bids.
19. **A6.** A full recipient mailbox does not block outbid refunds or auction settlement. Retrying any mutating request with the same `request_id` does not repeat it; reusing the id with different contents fails.

### Borders and presentation
20. **B1.** Headless clients walk (2.5 m/s) and run (7 m/s) through all three corridors in both directions. Each crossing produces one `ZoneTransfer` with `transfer_reason: "border"`, preserves world coordinates and yaw, and uses the destination name.
21. **B2.** Players cannot leave a corridor through its sides or cross any other zone edge. Dead or in-combat players do not cross.
22. **B3.** Movement and interaction messages carrying the old zone epoch are ignored. Before `ZoneTransferReady`, movement is ignored. A missing acknowledgement disconnects the client after 30 s, and reconnecting restores the destination corridor.
23. **B4.** Disconnect on each side of the seam and during the loading handshake; the saved character appears in exactly one zone. A failed handoff commit leaves the player in the source zone.
24. **B5.** All six Runestone Portal routes still work with their existing range and cooldown rules.
25. **B6.** Rust and C++ tests sample matching corridor and approach heights, and the CI lint rejects overlapping corridors, mismatched endpoints and blocked roads.
26. **C1.** Automation tests show the existing zone banner once on login, reconnect, portal transfer and every border transfer, with "Aethervale Meadow", "Ashenwood Hollow" or "Kingsmarket" as appropriate.
27. **C2.** The headless World map model reads three links from `zone_links.json`, and the player's marker maps correctly within each corridor.
28. **C3.** Agent or manual playtest: Brent walks from Zone 1 to Zone 2, continues to Kingsmarket, buys and sells through the Auction House, and collects mail in another zone.

29. **B7.** Observers on each side of a crossing see exactly one `Despawn { reason: "zone_transfer" }` in the source zone and one `Spawn` in the destination zone. No observer ever has two live copies of the entity. Players on opposite sides of the seam can't target or trade with each other or hear each other on `zone` chat, but `party`, `guild` and whisper chat still work. A `LootSpawn` arrives for every active drop in the destination zone.
30. **B8.** After `ZoneTransfer`, inject zone-scoped messages carrying the old `zone_epoch`: a snapshot, a spawn, a combat event, a loot spawn, zone chat, `NpcVoice`, `VendorCatalog`, `CraftRecipesSync`, `TradeState`, `AuctionPage` and `AuctionUpdated`. The headless client core drops each one, changes nothing and opens no window. A vendor, trade or Auction House window that was open before the crossing is closed afterward and stays closed. Account-level messages such as `InventorySync`, `EconomyResult` and party chat are still applied. In the other direction, account-level messages are never dropped: buy from a vendor and cross in the same tick, and gold and bags are correct as soon as `ZoneTransfer` is processed, without waiting for a full resync. The same holds for the local player's own `EquipmentUpdate`. The fake client fails the run on any message type that ADR-0023 §8.4 doesn't classify. A Rust test with an exhaustive match also confirms that every `ServerMessage` variant is classified.
31. **B9.** Health, resources, active buffs with their remaining time, ability cooldowns and the portal cooldown are the same right after a border crossing as right before it, give or take one tick. Target, open trade, vendor window and Auction House window are cleared.

B7–B9 run for border crossings and for portal transfers.

### Double-spend and crash safety
These checks are required, and each one must finish with exactly one outcome. After each run, QA reconciles every character's gold and item counts against the economy ledger and the starting fixture, so nothing is created, duplicated or lost.

32. **D1.** Using the same item stack or gold in two places at once: for each pair among trade offer and confirm, mail send, auction create or bid, vendor sell or buy, and item drop, send both requests in the same tick and in back-to-back ticks. At most one succeeds. The other returns `insufficient_items`, `insufficient_gold` or `stale_state`, and nothing changes for it.
33. **D2.** Race against a crossing: send a trade's final confirmation, `MailSend`, `MailClaim` and an auction bid in the same tick as a border crossing and as a portal transfer, and once more while waiting for `ZoneTransferReady`. Each request either commits once in the source zone or is rejected (`zone_loading`, `stale_state` or `out_of_range`) with nothing changed. The player ends up in exactly one zone.
34. **D3.** Crash after commit, before the reply: with the test-only fault hook, kill the server after `commit_economy` commits but before it sends `EconomyResult`. Do this for a trade, `MailSend`, `MailClaim`, `AuctionCreate`, `AuctionBid`, `AuctionBuyout`, a vendor buy and a border handoff. After restarting, the client reconnects and resends the same `request_id` with the same payload. It gets the stored result, and the ledger shows one application. Resending the id with a different payload returns `bad_message`.

### Performance
35. **P1.** With 50 connected players and a mix of movement, trades and auction requests, record tick duration. Target: fewer than 1% of ticks exceed the existing tick interval over a 5-minute run, with no sustained growth in tick time.

## Order of work

1. Land the current Kingsmarket and M19.1 dependencies; merge this docs PR after QA approval.
2. 20.1 foundation, including Pre-trade hardening, with server and client protocol changes coordinated.
3. 20.2 direct trade and mail. In parallel, 20.5 border data and server work may begin.
4. 20.3 Auction House, which depends on mail; 20.4 client economy UI follows the server protocols.
5. 20.6 border client and map, after 20.5.
6. 20.7 full regression, migration rehearsal on a copy of the live database, and Brent's sign-off. Deploy matching server and client builds after taking a database backup.

Every PR requires QA approval and all five CI checks green: **Rust server**, **Rust QA harness**, **End-to-end server + QA suite**, **UE Core C++ & Python**, and **UE 5.9 Compile & Automation Tests**. No weekend work: pause Saturday and Sunday, resume Monday.

## Risks

| Risk | Mitigation |
| --- | --- |
| Converting existing inventory mutations to commit-first saves is larger than expected | Do it in 20.1 as separate small PRs and keep the existing regression suites; do not enable player trading before it is complete. |
| Synchronous full-durability commits slow the tick | Measure in 20.1 and run P1; bound expiry batches and rate-limit economy requests. |
| Kingsmarket dependencies change versions or layout before merging | Recheck protocol and database versions at the start of 20.1; use the next unused versions. |
| Graded city roads look artificial or leave floating scenery | Bake only narrow approaches, regenerate affected scenery, and check both roads in the playtest. |
| Players exploit repeated messages or reconnects | Idempotency, sequenced saves, disconnect barrier and the race tests above. |
| Mail and ledger storage grows | Enforce caps and purge closed records on the schedule in ADR-0023. |
| Client and server protocol mismatch | Protocol v12 rejects older clients; release server and client together. |

## Not in M20

Seamless streaming without loading at borders, COD mail, guild banks, remote Auction House access, and growing zones to fill the remaining gaps between them.
