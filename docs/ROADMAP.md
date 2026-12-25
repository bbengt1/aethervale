# Aethervale Roadmap

Active and planned milestones beyond Milestone 12 (NPC & Character Realism, completed 2026-12-25 on `main` @ `d54c4d0`).

## Active

### Milestone 13 — World of Warcraft-Style UI & UX Overhaul

**Status:** Active (selected by Brent on December 25, 2026; spec in [ADR-0014](ADR-0014-wow-style-ui-and-ux-overhaul.md) and [MILESTONE-13.md](MILESTONE-13.md)).

**Prerequisites (Met):**
- Character packs finished, including Universal Base rigs, skeletal locomotion, and emotes (Milestone 12 complete).
- Play mechanics verified: camera views, character movement, emotes, casting, and combat.

**Scope:** Pure C++ Slate WoW-style UI pass covering ornate Player/Target unit frames, action bar with cooldown sweeps, cast bar, buff/debuff timers, live Zone 1 minimap and World Map (`M`), collapsible quest tracker, polished nameplates, rich tooltips, tabbed chat, Character Sheet (`C`), Bag Grid (`B`), styled Quest/Vendor dialogs, and movable frames with saved layout. No server or protocol changes (`protocol_version = 6`, SQLite `v4` unchanged).

---

## Planned Future Milestones

### Milestone 14 (Candidate) — World Expansion & Atmosphere

**Status:** Planned (documented per Brent's request on December 25, 2026; not yet scheduled).

**Scope:**
- **Zone 2 & Multi-Zone Transitions:** Second playable zone with a distinct biome, new hostile mobs, friendly NPCs, and quests, connected to Zone 1 via an authoritative server-validated zone portal/transition.
- **Dynamic Day/Night Cycle:** Synchronized server or deterministic world-time sky, directional sun/moon lighting, dusk/dawn color grading, and campfires/torches coming alive at night.
- **Audio, Music & SFX:** Ambient zone music, footsteps, melee/spell combat SFX, loot/quest chimes, and UI click feedback (open-license CC0/CC-BY 4.0 audio packs via `asset_manifest.json`).

### Milestone 15 (Candidate) — Living World & Social

**Status:** Planned (documented per Brent's request on December 25, 2026; not yet scheduled).

**Scope:**
- **Interactive World Objects:** Sit-able chairs, benches, and camp stools (unlocking the deferred `/sit` emote with proper seat alignment), interactive doors/gates, and harvestable world nodes.
- **Server-Side NPC Patrols & Living Behavior:** Authoritative patrol routes and schedules for friendly guards/villagers and roaming wildlife without breaking quest/vendor interaction.
- **Player Parties & Social:** Party invite/accept/leave, shared party unit frames, party chat channel, and shared quest-kill credit / loot rules.
