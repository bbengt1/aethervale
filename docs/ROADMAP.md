# Aethervale Roadmap

Active and planned milestones for Aethervale (`bbengt1/aethervale`).

## Active / Proposed

### Milestone 17 — Living World & Social

**Status:** Proposed (Draft spec ready for Brent's approval — [ADR-0018](ADR-0018-living-world-and-social.md), [MILESTONE-17.md](MILESTONE-17.md); `protocol_version = 8`, SQLite `user_version = 4` unchanged).

**Scope:**
- **Interactive World Objects:** Sit-able sanctuary chairs, benches, and camp stools (unlocking `/sit` with server-authoritative occupancy and seat alignment), interactive sanctuary gates, and harvestable herb/ore world nodes with respawn timers.
- **Server-Side NPC Patrols & Living Behavior:** Authoritative 20 Hz patrol routes for friendly zone guards and idle roaming loops for wildlife, while keeping quest/vendor NPCs anchored and reliable.
- **Player Parties & Social:** Ephemeral 5-player parties (`PartyInvite` / accept / decline / leave / kick), classic WoW-style Party Unit Frames, cross-zone `/p` party chat, and 40 m shared quest-kill credit, XP bonus split, gold split, and round-robin loot.

---

## Recently Completed

### Milestone 16 — AAA Visual Overhaul (Hybrid Fab + CC0 Pipeline)

**Status:** Complete (signed off by Brent on December 27, 2026 on `main` @ `3fcbbae`; PRs #119–#127; spec in [ADR-0017](ADR-0017-hybrid-fab-cc0-aaa-asset-pipeline.md), [MILESTONE-16.md](MILESTONE-16.md), and [QA-MILESTONE-16-CHECKLIST.md](QA-MILESTONE-16-CHECKLIST.md)).

### Milestone 15 — Forest Visuals & Nanite Foliage

**Status:** Complete (signed off by Brent on December 27, 2026 on `main` @ `9c82114`; PRs #110–#117; spec in [ADR-0016](ADR-0016-forest-visuals-and-nanite-foliage.md), [MILESTONE-15.md](MILESTONE-15.md), and [QA-MILESTONE-15-CHECKLIST.md](QA-MILESTONE-15-CHECKLIST.md)).

### Milestone 14 — World Expansion & Atmosphere

**Status:** Complete (signed off by Brent on December 27, 2026 on `main` @ `f02e266`; spec in [ADR-0015](ADR-0015-world-expansion-and-atmosphere.md), [MILESTONE-14.md](MILESTONE-14.md), and [QA-MILESTONE-14-CHECKLIST.md](QA-MILESTONE-14-CHECKLIST.md)).

### Milestone 13 — World of Warcraft-Style UI & UX Overhaul

**Status:** Complete (signed off by Brent on December 25, 2026 on `main` @ `271d78c`; spec in [ADR-0014](ADR-0014-wow-style-ui-and-ux-overhaul.md), [MILESTONE-13.md](MILESTONE-13.md), and [QA-MILESTONE-13-CHECKLIST.md](QA-MILESTONE-13-CHECKLIST.md)).

### Milestone 12 — NPC & Character Realism

**Status:** Complete (signed off by Brent on December 25, 2026 on `main` @ `d54c4d0`).

---

## Planned Future Milestones

### Milestone 18 (Candidate) — Guilds, Whispers & Crafting Foundations

**Status:** Candidate (backlog).

**Scope:**
- **Persistent Social:** Friend lists, private whispers (`/w`), and player guilds with guild chat.
- **Trading & Crafting:** Player-to-player direct item trade and first crafting stations using Milestone 17's harvestable herbs and ore.
