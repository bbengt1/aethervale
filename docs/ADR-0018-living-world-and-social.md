# ADR-0018: Living World & Social (Interactive Objects, NPC Patrols & Player Parties)

- **Status:** Proposed (Draft for Brent's approval — Milestone 17)
- **Date:** 2026-12-28
- **Author:** Aethervale Architect
- **Supersedes / Extends:** [ADR-0011](ADR-0011-quests-friendly-npcs-vendors-and-economy.md), [ADR-0013](ADR-0013-npc-and-character-realism.md), [ADR-0015](ADR-0015-world-expansion-and-atmosphere.md)

## Context

With Milestones 14–16 complete, Aethervale now has two visually rich zones (Zone 1 Emerald Glade and Zone 2 Ashenwood Hollow), a shared 24-hour Central Time day/night cycle, ambient audio, WoW-style HUD/UI, and a photorealistic Hybrid Fab + CC0 asset pipeline. However, the world itself still feels static between fights:

1. **Props are purely decorative.** Players cannot sit on sanctuary benches/stools (the `/sit` emote was intentionally deferred during Milestone 12 until interactive seats existed), open/close sanctuary gates, or gather world resources.
2. **NPCs and idle wildlife stand frozen at spawn points.** Friendly NPCs never patrol or turn toward speakers, and hostile wolves/boars/stalkers stand motionless until aggroed.
3. **Multiplayer lacks group structure.** Two or more players in the world can see and chat with each other in zone chat, but cannot form a party, track teammates' health/resources on unit frames, talk in private party chat, or share quest-kill credit and loot cleanly.

## Decision

Introduce **Milestone 17 — Living World & Social** with a clean **Protocol v8** bump (`PROTOCOL_VERSION: 7 -> 8`) and **zero SQLite schema migrations** (`user_version` remains `4`).

### 1. Server-Authoritative Interactive World Objects

Each zone owns a deterministic registry of `WorldObject` instances (authored per zone alongside NPC spawns, snapped to `sample_terrain_height`):

- **Object Kinds:**
  - `seat` (sanctuary benches, tavern chairs, campfire stools) — tracks `occupied_by: Option<u64>` and an exact `seat_yaw` facing angle. Interacting with an unoccupied seat within `2.5 m` (or typing `/sit` within `2.5 m` of a free seat) snaps the player cleanly to the seat position/yaw and sets their authoritative `posture = "seated"`. Typing `/sit` away from any seat enters ground-sit (`posture = "seated"` in place). Any `MoveInput` with non-zero movement, `AbilityUse`, combat damage taken, death, disconnect, zone transfer, or re-invoking `/sit` / interacting automatically stands the player up (`posture = "standing"`) and releases `occupied_by`.
  - `door` (sanctuary gates / watchtower doors) — tracks `state: "closed" | "open"`. Interacting within `3.0 m` toggles the state and broadcasts `WorldObjectUpdate` to the zone; auto-closes after 60 s if left open (optional per-door timer).
  - `harvest_node` (*Silverleaf Herb* in Zone 1, *Ashen Cap Mushroom* & *Iron Vein* in Zone 2) — tracks `state: "ready" | "depleted"` and a server respawn timer (`45 s`). Interacting within `2.5 m` consumes the node, grants 1–2 stackable resource items into the player's inventory (synced via `InventorySync`, sellable to vendors via the existing item catalog), and broadcasts `WorldObjectUpdate` so all clients hide/dim the depleted node until respawn.
- **Wire Synchronization:**
  - On `LoginOk` and `ZoneTransfer`, the server sends `WorldObjectSync` listing every `WorldObject` in the player's current zone (`object_id`, `kind`, `template_id`, `name`, `position`, `yaw`, `state`, `occupied_by`).
  - Clients trigger interactions with `WorldObjectInteract { object_id }` (or `EmoteSit` / `/sit`).
  - State changes broadcast `WorldObjectUpdate` to all `InWorld` players in that zone.
  - `WorldSnapshot` entity entries gain an additive `posture` field (`"standing" | "seated"`, defaulting to `"standing"`).

### 2. Authoritative Server-Side NPC Patrols & Living Behavior

All patrol motion runs on the authoritative 20 Hz server tick using `sample_terrain_height(zone_id, x, z)` so every client sees identical positions and facing angles:

- **Patrol Guards:** Add one friendly roaming guard per zone (*Sanctuary Guard Rowan* in Zone 1; *Outpost Scout Kael* in Zone 2) walking a closed waypoint loop (`~1.8 m/s`) with 4–6 s waypoint pauses.
- **Quest & Vendor NPC Stability Invariant:** *Captain Aldric*, *Merchant Mara*, *Ranger Lyra*, and *Quartermaster Bram* stay anchored to their hub locations (optional subtle idle facing / turn-to-player when interacted with) so quest turn-ins and vendor dialogs never break or wander away.
- **Roaming Wildlife:** Idle *Timber Wolves*, *Wild Boars*, and *Ashen Stalkers* walk short deterministic patrol loops (`radius <= 8 m` around `home_position` at `~1.8 m/s` with 3–6 s pauses). Entering combat immediately transitions to chase/aggro at run speed; leashing returns to `home_position` and resumes idle patrol.
- **Client Interpolation & Animation:** Clients drive walk vs. run locomotion blend cleanly from server-reported `speed` (`0.1..3.0 m/s` → walk, `> 3.0 m/s` → run), reusing existing `AAethervaleRemoteCharacter` smoothing.

### 3. Ephemeral Player Parties & Social

Parties are managed in-memory by a server-wide `PartyManager` (cross-zone aware, up to **5 players** per party, classic WoW size) — no SQLite schema change is required (`user_version` stays `4`):

- **Lifecycle Messages:**
  - `PartyInvite { target_name }` (C → S) — leader (or ungrouped player) invites an online player by character name.
  - `PartyInviteReceived { invite_id, from_name, party_id }` (S → C) — 30-second server timeout; auto-declined on expiry or disconnect.
  - `PartyInviteResponse { invite_id, accept: bool }` (C → S) — creates a new party if inviter was solo, or appends to existing party (max 5).
  - `PartyLeave` (C → S), `PartyKick { target_character_id }` (C → S, leader only), `PartyDisband` (auto-disband when remaining member count drops below 2; leader transfer to oldest member if leader leaves a 3+ player party).
  - `PartySync { party_id, leader_character_id, members: [...] }` (S → C) — sent on join/leave/kick/disband, zone change, and throttled (~2 Hz or on significant HP/resource delta) for member vitals (`character_id`, `entity_id`, `name`, `class_id`, `level`, `zone_id`, `hp`, `max_hp`, `resource`, `max_resource`, `online`). Sending `party_id: null` clears party state.
- **Party Chat:**
  - Extend `ChatSend` / `ChatBroadcast` `channel` enum to `"zone" | "party"`.
  - `"party"` messages route to all online members of the sender's party regardless of zone and render in classic WoW party blue (`#AAABFE`) in the UE 5.9 chat box, triggered via `/p <message>` or chat channel selector.
- **Shared Gameplay Rules (40 m same-zone proximity radius):**
  - **Quest-Kill Credit:** Every party member in the same zone within `40 m` of a mob death receives kill credit for active kill quests (`QuestSync`).
  - **Experience Split:** Base mob XP gets a `+10%` group bonus per additional eligible party member within `40 m` (capped at `+40%` for 5 players) and is divided evenly across eligible members.
  - **Loot & Gold:** Gold from a party kill is split evenly among eligible members within `40 m` (at least 1g if non-zero); item loot ownership rotates **Round-Robin** across eligible party members so every player gets fair loot turns (reusing existing `LootSpawn` / `LootPickup` with `owner_entity_id`).

## Consequences

- **Positive:**
  - Turns Aethervale from a solo-combat sandbox into a genuinely social, living fantasy MMO world.
  - Unlocks `/sit` properly on real interactive seats (fulfilling the Milestone 12 deferral).
  - Zero SQLite migrations (`user_version = 4`) and zero Fab binary additions keep risk low and MIT hygiene intact.
- **Trade-offs / Risks:**
  - Bumping `PROTOCOL_VERSION` to `8` requires coordinated Server + Client + QA updates before deploying the live server (handled cleanly in Phase 17A → 17B/17C).
  - Party state is ephemeral across full server restarts (acceptable for alpha; persistent guilds/friends can come later if needed).
