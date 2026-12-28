# Milestone 18 QA Verification Checklist — Guilds, Whispers & Crafting Foundations

Mapped 1:1 to [docs/MILESTONE-18.md](MILESTONE-18.md) Acceptance Criteria (#1–#5) and [docs/ADR-0019-guilds-whispers-and-crafting.md](ADR-0019-guilds-whispers-and-crafting.md). Protocol bumps to **`protocol_version = 9`**; SQLite migrates idempotently to **`user_version = 5`**.

## Acceptance Criteria Checks

- [ ] **AC #1 — Protocol v9, SQLite v5 & CI Green:**
  - `PROTOCOL_VERSION = 9` is enforced across `server/`, `client-ue/`, `protocol/messages.md`, and `qa/`; legacy `protocol_version = 8` clients receive a clean version-mismatch rejection.
  - Existing `user_version = 4` SQLite databases migrate idempotently to `user_version = 5` (`friends`, `guilds`, `guild_members` tables with foreign keys & `ON DELETE CASCADE`) without losing characters, inventory, gold, or quest state; re-opening a `user_version = 5` DB is a no-op.
  - All **5/5 CI checks** pass headlessly on every Milestone 18 code PR (`Rust server`, `Rust QA harness`, `UE Core C++ & Python`, `End-to-end server + QA suite`, `UE 5.9 Compile & Automation Tests`), and `scripts/check_fab_leakage.py` remains clean.
- [ ] **AC #2 — Cross-Zone Whispers & Persistent Friend Lists:**
  - `WhisperSend { target_name, message }` delivers `WhisperReceived { from_name, to_name, message, outgoing: false }` to the target and `WhisperReceived { ..., outgoing: true }` to the sender across Zone 1 ↔ Zone 2 without leaking to other clients.
  - Whispering an offline/unknown character or self returns a clean `SystemNotice` / error without disconnecting or crashing.
  - `FriendAdd` / `FriendRemove` / `FriendListRequest` persist in SQLite across disconnect/reconnect and server restarts; `FriendListSync` reflects accurate `name`, `class`, `level`, `online`, and `zone_id`.
  - **Live presence invariant:** When a friend logs in, logs out, or transfers Zone 1 ↔ Zone 2, online players who have them friended receive an updated `FriendListSync` automatically.
  - **Bounds & guards:** Self-add, duplicate add, unknown target, and exceeding the 50-friend cap are rejected cleanly; removing a non-friend fails gracefully.
- [ ] **AC #3 — Persistent Guilds & Cross-Zone `/g` Chat:**
  - `GuildCreate { name }` validates 3–24 trimmed ASCII alphanumeric/space names, enforces case-insensitive uniqueness (`COLLATE NOCASE`), rejects players already in a guild or below `10` gold, deducts `10` gold atomically, assigns `Leader` rank, and pushes `GuildSync`.
  - `GuildInvite` / `GuildInviteReceived` / `GuildInviteResponse` lifecycle works end-to-end (decline, accept, 30 s expiry, 50-member cap, duplicate/already-guilded rejection).
  - Rank & permission invariants: only `Leader` / `Officer` can invite, kick lower ranks, or set MOTD (`GuildSetMotd`); only `Leader` can promote/demote (`GuildPromote`) or `GuildDisband`; regular `Member` attempts are rejected cleanly.
  - `GuildLeave` promotes the next eligible member (Officer then oldest Member) if the Leader leaves, or disbands the guild when the last member leaves; `GuildDisband` clears `GuildSync { guild: None }` for all online members.
  - Cross-zone `ChatSend { channel: "guild" }` (`/g`) routes `ChatBroadcast` to all online guild members across Zone 1 ↔ Zone 2 and never leaks to non-members.
  - `EntitySnapshot` carries `guild_name: Some(name)` for guilded players (and `None` when unguilded/after leave/kick/disband), and guild membership, rank, and MOTD survive disconnect/reconnect and server restart.
- [ ] **AC #4 — Interactive Hub Crafting Stations & 8 Authoritative Recipes:**
  - Zone 1 (`3_000_008` *Sanctuary Alchemy Table*, `3_000_009` *Sanctuary Forge*) and Zone 2 (`3_000_108` *Outpost Alchemy Table*, `3_000_109` *Outpost Forge*) appear in `WorldObjectSync` as `CraftingStation` (`station_kind: "alchemy" | "blacksmithing"`), grounded cleanly and clear of NPCs/seats.
  - Server sends `CraftRecipesSync` on enter-world containing all 8 starter recipes (`craft_minor_healing_potion`, `craft_greater_healing_potion`, `craft_ashen_mana_elixir`, `craft_silverleaf_salve`, `craft_forged_iron_blade`, `craft_forged_iron_helm`, `craft_forged_iron_chestplate`, `craft_ashen_iron_greatsword`).
  - `CraftRequest { station_object_id, recipe_id }` consumes reagents atomically, grants the exact output item & quantity, persists to SQLite, returns `CraftResult { success: true, ... }`, and pushes updated `InventorySync`.
  - **Negative invariants:** Crafting while dead, beyond `4.0 m` from the station, at the wrong station type (e.g., Alchemy recipe at Forge), with insufficient reagents, with a full inventory, or with an unknown `recipe_id` / wrong-zone `station_object_id` returns `CraftResult { success: false, error: Some(...) }` without consuming any reagents.
  - Crafted consumables (`ashen_mana_elixir`, `silverleaf_salve`) can be used and crafted gear (`forged_iron_blade`, `forged_iron_helm`, `forged_iron_chestplate`, `ashen_iron_greatsword`) can be equipped cleanly.
- [ ] **AC #5 — UE 5.9 Social/Crafting UX & Live M-Series macOS Playtest (Brent):**
  - Chat renders Whisper pink (`#FF7EFF`) for `/w` / `/whisper` / `/r` (auto-tracking last whisper sender) and Guild green (`#40FF40`) for `/g` / `/guild`.
  - `O` toggles `SAethervaleSocialWidget` with **Friends** and **Guild** tabs (live online/zone status, Add/Remove friend, Create Guild charter, editable MOTD, roster ranks, Invite/Promote/Kick/Leave, Guild Invite modal), and `<Guild Name>` renders cleanly beneath player nameplates.
  - `[F]` within `4.0 m` of grounded Alchemy Tables and Forges opens `SAethervaleCraftingWidget` filtered to that profession with live `have / need` reagent counts, output preview, and one-click craft; world-object labels keep the 8 m proximity cutoff and `-6 cm` grounding from PR #136.
  - Brent verifies whispers, friends, guilds, `<Guild Name>` nameplates, and Alchemy/Blacksmithing crafting live on his MacBook Pro and signs off Milestone 18.

## Automated Verification Commands

```bash
# 1. Rust server unit tests (DB v4->v5 migration, whispers, friends, guilds, crafting, Protocol v9)
cargo test --manifest-path server/Cargo.toml

# 2. Rust QA harness unit & Protocol v9 wire tests
cargo test --manifest-path qa/Cargo.toml

# 3. Full live E2E server + multi-client QA harness suite (including --suite m18_social_crafting)
cargo run --manifest-path qa/Cargo.toml -- --addr 127.0.0.1:7777

# 4. UE core C++ & Python checks + Fab leakage guard
python3 scripts/test_fab_pipeline.py
python3 scripts/check_fab_leakage.py
```

## Phase Sign-Off Gates

- [ ] **Phase 18A Gate (Protocol v9, SQLite v5 & Authoritative Rust Server):** `PROTOCOL_VERSION = 9`, idempotent SQLite `v4 -> v5` migration, cross-zone whispers, persistent friends with live presence, persistent guilds + `/g` + `guild_name`, 4 crafting stations + 8 recipes + 6 new items, headless multi-client QA E2E suite (`--suite m18_social_crafting`), and 5/5 CI green.
- [ ] **Phase 18B Gate (UE 5.9 Client — Whispers, Friends & Guilds UI):** Protocol v9 client net layer, `/w`/`/r`/`/g` pink/green chat, `O`-key `SAethervaleSocialWidget` (Friends & Guild tabs + invite modal), `<Guild Name>` nameplate tag, UE 5.9 automation tests, and 5/5 CI green.
- [ ] **Phase 18C Gate (UE 5.9 Client — Crafting Stations & Crafting Window):** Grounded 3D Alchemy Tables & Forges with `[F] Craft`, `SAethervaleCraftingWidget` with live `have / need` reagents & output preview, UE 5.9 automation tests, full headless multi-client QA pass, 5/5 CI green, and Brent's live MacBook Pro playtest sign-off.
