# Milestone 18: Guilds, Whispers & Crafting Foundations

- **Status:** Complete (signed off by Brent on 2026-12-28 on `main` @ `8c0076f`; PRs #137–#141; live server deploy run #25)
- **Prerequisite:** Milestone 17 complete (`main` @ `3d9f036`)
- **Architecture:** [ADR-0019](ADR-0019-guilds-whispers-and-crafting.md)
- **Protocol / DB:** `protocol_version = 9` (bumped from `8`); SQLite `user_version = 5` (migrated idempotently from `4`)

## Overview & Goals

Add **persistent MMO social systems** (private `/w` whispers with `/r` reply, persistent Friend Lists with live online/zone status, and persistent Player Guilds with `<Guild Name>` nameplate tags, MOTD, ranks, and cross-zone `/g` chat) and close the gathering loop with **interactive Alchemy & Blacksmithing crafting stations** in both zones turning Milestone 17's harvested herbs, mushrooms, and iron ore into usable potions, elixirs, and forged gear.

## Phased Delivery Plan

### Phase 18A — Protocol v9, SQLite v5 & Authoritative Rust Server (`server/`, `protocol/`, `qa/`)
- Bump `PROTOCOL_VERSION` from `8` to `9` and document v0.9 messages in `protocol/messages.md`.
- Implement idempotent SQLite `PRAGMA user_version = 5` migration (`friends`, `guilds`, `guild_members` tables) with cascade deletes and migration unit tests from v4 → v5.
- Implement cross-zone private whispers (`/w`), persistent friend list CRUD + live online/zone notifications, and persistent guild lifecycle (create for 10 gold, invite/accept/decline with 30 s timeout, promote/demote Officer/Member, kick, leave, leader transfer/disband, MOTD, `/g` cross-zone guild chat, and `guild_name` on `EntitySnapshot`).
- Add `WorldObjectKind::CraftingStation` (`alchemy` & `blacksmithing` stations in Zone 1 & Zone 2 hubs), 6 new crafted items in `server/src/items/`, and 8 authoritative recipes (`CraftRecipesSync`, `CraftRequest`, `CraftResult`) validating 4 m station proximity, reagents, and inventory space.
- Add Rust unit tests and update the headless `qa/` harness (`--suite m18_social_crafting`) covering whispers, friends, guild persistence across reconnects, and crafting invariants.

### Phase 18B — UE 5.9 Client: Whispers, Friends & Guilds UI (`client-ue/`)
- Update `UAethervaleNetSubsystem` and `AethervaleClientTypes` for Protocol v9.
- Add `/w`, `/whisper`, `/r` (last whisper sender auto-reply), `/g`, `/guild` chat commands with classic WoW whisper pink (`#FF7EFF`) and guild green (`#40FF40`) styling.
- Build tabbed WoW-style Social window (`SAethervaleSocialWidget`, toggled via `O`): **Friends** tab (online/offline, zone, class/level, Add/Remove, Whisper/Invite) and **Guild** tab (name, editable MOTD, member roster with rank/online status, Create Guild charter when unguilded, Invite/Promote/Kick/Leave), plus Guild Invite modal.
- Render `<Guild Name>` cleanly below player nameplates when in a guild.

### Phase 18C — UE 5.9 Client: Crafting Stations & WoW-Style Crafting Window (`client-ue/`)
- Add distinct grounded 3D visuals in `AAethervaleWorldObjectActor` for Alchemy Tables (dark timber table + glowing herb/vial flasks) and Blacksmith Forges (stone hearth + warm ember glow + iron anvil) with `[F] Craft (Alchemy)` / `[F] Craft (Blacksmithing)` prompts.
- Build `SAethervaleCraftingWidget` opened via `[F]` at a crafting station: recipe list for that station, live inventory `have / need` reagent counts, output item preview, `Craft` button, and toast/SFX feedback.
- Add UE 5.9 headless automation tests for Protocol v9 serialization, `/r` whisper target tracking, guild roster/nameplate state, and crafting reagent availability checks.

## Explicit Non-Goals / Out of Scope
- Player-to-player direct item trade, in-game mail, or Auction House (Milestone 19).
- Profession skill levels / talent trees / recipe discovery drops.
- Guild banks, guild crests/tabards, or guild housing.
- Committing any Fab Standard License binaries (MIT hygiene rules remain strictly enforced).

## Acceptance Criteria
1. **Protocol v9 & SQLite v5 Green:** `PROTOCOL_VERSION = 9` and `user_version = 5` enforced cleanly; v4 databases migrate without data loss; all 5 CI checks pass.
2. **Whispers & Friends:** Players can whisper cross-zone via `/w <name> <msg>` and reply via `/r <msg>`, and add/remove friends with persistent online/offline + zone tracking across reconnects.
3. **Persistent Guilds:** Players can create a guild (10 g), invite/accept, chat via `/g` cross-zone, edit MOTD, promote/kick/leave, see `<Guild Name>` on nameplates, and retain guild membership across server restarts.
4. **Crafting Stations:** Players can harvest herbs/mushrooms/iron ore, walk up to an Alchemy Table or Forge (`[F]`), craft potions/elixirs/forged gear with authoritative reagent consumption, and equip/use the crafted items.
5. **Live Playtest (Brent):** Brent verifies whispers/friends/guild UI and Alchemy/Blacksmithing crafting live on his MacBook Pro and signs off Milestone 18.
