# ADR-0019: Guilds, Whispers, Friends & Crafting Foundations (Milestone 18)

- **Status:** Proposed (Draft for Brent's approval — 2026-12-28)
- **Date:** 2026-12-28
- **Owner:** Aethervale Architect
- **Protocol / DB:** `protocol_version = 9` (bumped from `8`); SQLite `user_version = 5` (migrated idempotently from `4`)

## Context

Milestone 17 delivered interactive world objects (seats, gates, harvestable *Silverleaf Herb*, *Ashen Cap Mushroom*, and *Iron Ore* nodes), 20 Hz guard/wildlife patrols, and ephemeral 5-player parties. Two natural gaps remain for a true classic MMO loop:

1. **Persistent Social Identity:** Parties dissolve on logout, and players have no way to message a friend privately (`/w`), track who is online, or form a lasting guild with `<Guild Name>` tags and `/g` guild chat.
2. **Crafting Payoff for Harvested Materials:** Harvested herbs, mushrooms, and iron ore currently only vendor for copper/gold. Turning them into usable potions, elixirs, and forged gear at hub crafting stations closes the gathering → crafting → combat loop.

## Architectural Decisions

### 1. Protocol v9 (`PROTOCOL_VERSION = 9`)
All Milestone 18 wire changes ship under `protocol_version = 9` (`protocol/messages.md` v0.9):
- **Whispers:** `WhisperSend { target_name, message }` (C→S) and `WhisperReceived { from_name, to_name, message, outgoing }` (S→C), delivered cross-zone with a clear `SystemNotice` / error if the target is offline or unknown.
- **Friends:** `FriendAdd { target_name }`, `FriendRemove { target_name }`, `FriendListRequest` (C→S) and `FriendListSync { friends: Vec<FriendEntry> }` (S→C, where `FriendEntry` carries `name`, `class`, `level`, `online`, `zone_id`). Server pushes `FriendListSync` on login and when a friend logs in, logs out, or changes zones.
- **Guilds:**
  - C→S: `GuildCreate { name }`, `GuildInvite { target_name }`, `GuildInviteResponse { guild_id, accept }`, `GuildLeave`, `GuildKick { target_name }`, `GuildPromote { target_name, rank }`, `GuildSetMotd { motd }`, `GuildDisband`.
  - S→C: `GuildInviteReceived { guild_id, guild_name, inviter_name, timeout_secs }`, `GuildSync { guild: Option<GuildInfo> }` (id, name, motd, members with name/class/level/rank/online/zone_id).
  - Chat: extend `ChatSend` / `ChatBroadcast` with `channel: "guild"` (`/g`), routed cross-zone to all online guild members.
  - Nameplates: add optional `guild_name: Option<String>` on `EntitySnapshot` (players only) so clients render `<Guild Name>` under player nameplates.
- **Crafting:**
  - Extend `WorldObjectKind` with `CraftingStation` (`station_kind: "alchemy" | "blacksmithing"`).
  - S→C: `CraftRecipesSync { recipes: Vec<CraftRecipeDef> }` sent on character enter-world (authoritative recipe catalog so client never hardcodes reagent math).
  - C→S: `CraftRequest { station_object_id, recipe_id }`.
  - S→C: `CraftResult { success, recipe_id, output_item_id, output_quantity, error }`, followed by updated `InventorySync` on success.

### 2. SQLite Schema Migration (`PRAGMA user_version = 5`)
Idempotent migration in `server/src/persistence/mod.rs` when `user_version < 5`:
- `friends`: `(character_id INTEGER NOT NULL, friend_character_id INTEGER NOT NULL, created_at INTEGER NOT NULL, PRIMARY KEY (character_id, friend_character_id))` with foreign keys to `characters(id) ON DELETE CASCADE`.
- `guilds`: `(id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL UNIQUE COLLATE NOCASE, motd TEXT NOT NULL DEFAULT '', leader_character_id INTEGER NOT NULL, created_at INTEGER NOT NULL)`.
- `guild_members`: `(guild_id INTEGER NOT NULL, character_id INTEGER NOT NULL UNIQUE, rank TEXT NOT NULL, joined_at INTEGER NOT NULL, PRIMARY KEY (guild_id, character_id))` with `ON DELETE CASCADE`.
- Guild names are validated server-side: 3–24 characters, ASCII letters/numbers/spaces, trimmed, no profanity/control chars, unique case-insensitively. Creating a guild costs `10` gold (deducted atomically). Max guild size: `50` members; max friends per character: `50`.

### 3. Authoritative Crafting Stations & Recipes
- **4 Hub Stations** placed cleanly inside existing `WorldObject` registries (clear of NPCs/seats):
  - Zone 1 (Whispering Sanctuary): *Sanctuary Alchemy Table* (`3_000_008`) & *Sanctuary Forge* (`3_000_009`).
  - Zone 2 (Ashenwood Outpost): *Outpost Alchemy Table* (`3_000_108`) & *Outpost Forge* (`3_000_109`).
- **8 Starter Recipes** (no skill-tree bloat; every recipe uses M17 harvested reagents):
  - **Alchemy (`alchemy`):**
    1. `craft_minor_healing_potion`: 2x `silverleaf_herb` → 2x `minor_healing_potion`
    2. `craft_greater_healing_potion`: 2x `silverleaf_herb` + 1x `ashen_cap_mushroom` → 2x `greater_healing_potion`
    3. `craft_ashen_mana_elixir`: 2x `ashen_cap_mushroom` → 2x `ashen_mana_elixir` (new consumable: restores mana/resource)
    4. `craft_silverleaf_salve`: 3x `silverleaf_herb` → 1x `silverleaf_salve` (new consumable: strong heal)
  - **Blacksmithing (`blacksmithing`):**
    5. `craft_forged_iron_blade`: 3x `iron_ore` → 1x `forged_iron_blade` (new crafted weapon)
    6. `craft_forged_iron_helm`: 3x `iron_ore` → 1x `forged_iron_helm` (new crafted head armor)
    7. `craft_forged_iron_chestplate`: 4x `iron_ore` → 1x `forged_iron_chestplate` (new crafted chest armor)
    8. `craft_ashen_iron_greatsword`: 5x `iron_ore` + 2x `ashen_cap_mushroom` → 1x `ashen_iron_greatsword` (new Zone 2 crafted weapon)
- **Server Validation:** Player must be alive, in the same zone, within `4.0 m` of a matching `CraftingStation` object, possess all required reagents, and have inventory capacity for the output stack. Reagents are consumed and output is granted atomically and persisted to SQLite.

### 4. UE 5.9 Client Social & Crafting UX
- **Chat Colors & Commands:** Classic WoW colors — Whisper `#FF7EFF` (`/w <name> <msg>`, `/whisper`, `/r <msg>`), Guild `#40FF40` (`/g <msg>`, `/guild`), alongside existing Say, Party `#AAABFE`, and System.
- **Social Window (`O` key):** `SAethervaleSocialWidget` with **Friends** and **Guild** tabs, clean dark-parchment WoW styling matching Inventory/Quest/Party panels.
- **Crafting Window (`[F]` at a station):** `SAethervaleCraftingWidget` filtered to the interacted station's profession, displaying live `have / need` reagent counts, output item tooltip/stats, and one-click `Craft` with audio/toast confirmation.
- **Nameplate Guild Tag:** `<Guild Name>` rendered cleanly beneath character name on `AAethervaleLocalCharacter` / `AAethervaleRemoteCharacter` when non-empty.

## Consequences
- Existing `user_version = 4` SQLite databases upgrade cleanly and non-destructively to `user_version = 5`.
- Reusing `WorldObject` for crafting stations keeps zone sync, grounding (`-6 cm` embed), and `[F]` proximity prompts consistent with M17.
- Player-to-player direct trade, mail, and Auction House remain cleanly deferred to Milestone 19.
