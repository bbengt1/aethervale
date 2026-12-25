# Aethervale Roadmap

Active and planned milestones for Aethervale (`bbengt1/aethervale`).

## Active

### Milestone 14 — World Expansion & Atmosphere

**Status:** Proposed (spec drafted per Brent's request on December 25, 2026; awaiting spec approval in [ADR-0015](ADR-0015-world-expansion-and-atmosphere.md) and [MILESTONE-14.md](MILESTONE-14.md)).

**Scope:**
- **Zone 2 (*Ashenwood Hollow*) & Multi-Zone Transitions:** Second playable zone with a distinct misty highland/ruins biome, new L3–L5 hostile mobs, friendly sanctuary NPCs, quests, and vendor, connected to Zone 1 via authoritative bidirectional Runestone Portals (`protocol_version = 7`, SQLite `user_version = 4` unchanged).
- **Dynamic Day/Night Cycle:** Server-synchronized `WorldTimeSync` driving continuous dawn/day/dusk/night sky, Lumen lighting, volumetric fog, nighttime campfires/torches/portals, and a minimap clock badge.
- **Audio, Music & SFX:** `UAethervaleAudioSubsystem` with zone/time ambient & music crossfades, locomotion/combat/quest/loot/portal/UI SFX, persistent volume settings, and open-license CC0/CC-BY 4.0 audio via `assets-audio-v1`.

---

## Recently Completed

### Milestone 13 — World of Warcraft-Style UI & UX Overhaul

**Status:** Complete (signed off by Brent on December 25, 2026 on `main` @ `271d78c`; spec in [ADR-0014](ADR-0014-wow-style-ui-and-ux-overhaul.md), [MILESTONE-13.md](MILESTONE-13.md), and [QA-MILESTONE-13-CHECKLIST.md](QA-MILESTONE-13-CHECKLIST.md)).

### Milestone 12 — NPC & Character Realism

**Status:** Complete (signed off by Brent on December 25, 2026 on `main` @ `d54c4d0`).

---

## Planned Future Milestones

### Milestone 15 (Candidate) — Living World & Social

**Status:** Planned (documented per Brent's request on December 25, 2026; not yet scheduled).

**Scope:**
- **Interactive World Objects:** Sit-able chairs, benches, and camp stools (unlocking the deferred `/sit` emote with proper seat alignment), interactive doors/gates, and harvestable world nodes.
- **Server-Side NPC Patrols & Living Behavior:** Authoritative patrol routes and schedules for friendly guards/villagers and roaming wildlife without breaking quest/vendor interaction.
- **Player Parties & Social:** Party invite/accept/leave, shared party unit frames, party chat channel, and shared quest-kill credit / loot rules.
