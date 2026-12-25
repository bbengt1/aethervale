# Aethervale Roadmap

Active and planned milestones for Aethervale (`bbengt1/aethervale`).

## Recently Completed

### Milestone 13 — World of Warcraft-Style UI & UX Overhaul

**Status:** Complete (signed off by Brent on December 25, 2026 on `main` @ `e999017`; spec in [ADR-0014](ADR-0014-wow-style-ui-and-ux-overhaul.md), [MILESTONE-13.md](MILESTONE-13.md), and [QA-MILESTONE-13-CHECKLIST.md](QA-MILESTONE-13-CHECKLIST.md)).

**Delivered:** Pure C++ Slate WoW-style UI pass covering ornate Player/Target unit frames, action bar with `OnPaint` cooldown sweeps, cast bar, buff/debuff timers, live Zone 1 minimap and World Map (`M`), collapsible quest tracker, polished 3D nameplates, rich `FItemCatalog`-backed tooltips, tabbed chat (`All`/`Zone`/`Combat`/`System`), draggable Character Sheet (`C`) and Bag Grid (`B`/`I`), full obsidian/gold-trimmed Login, Character Select, Quest, and Vendor dialogs, and movable frames with `AethervaleHudLayout.json` persistence and `/resetui`. Zero server or protocol changes (`protocol_version = 6`, SQLite `v4` unchanged).

### Milestone 12 — NPC & Character Realism

**Status:** Complete (signed off by Brent on December 25, 2026 on `main` @ `d54c4d0`).

---

## Planned Future Milestones

### Milestone 14 (Candidate) — World Expansion & Atmosphere

**Status:** Planned (documented per Brent's request on December 25, 2026; awaiting Brent's go-ahead to scope & schedule).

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
