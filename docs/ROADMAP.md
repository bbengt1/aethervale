# Aethervale Roadmap

Active and planned milestones for Aethervale (`bbengt1/aethervale`).

## Active / Proposed

### AI-Voiced NPC Side Quest — Pilot: Ranger Lyra

**Status:** Proposed (ADR-0021, [PR #156](https://github.com/bbengt1/aethervale/pull/156)); pilot with Ranger Lyra.

---

### Milestone 19.1 — Playtest Fixes: Interaction, Animation, Collision, NPC Behavior, Zone Banner & World Map

**Status:** Proposed (ADR-0022, docs PR); applies to Zone 1 and Zone 2; `protocol_version = 10` and SQLite `user_version = 5` unchanged; spec in [ADR-0022](ADR-0022-collision-and-interaction.md) and [MILESTONE-19-1.md](MILESTONE-19-1.md).

---

## Recently Completed

### Milestone 19 — Performance & Game Feel (Mac-First)

**Status:** Complete (signed off by Brent on December 29, 2026 on `main` @ `add4741`; PRs #143–#155; client-only, `protocol_version = 9` and SQLite `user_version = 5` unchanged; spec in [ADR-0020](ADR-0020-mac-performance-and-game-feel.md), [MILESTONE-19.md](MILESTONE-19.md), and [QA-MILESTONE-19-CHECKLIST.md](QA-MILESTONE-19-CHECKLIST.md)).

### Milestone 18 — Guilds, Whispers & Crafting Foundations

**Status:** Complete (signed off by Brent on December 28, 2026 on `main` @ `8c0076f`; PRs #137–#141; spec in [ADR-0019](ADR-0019-guilds-whispers-and-crafting.md), [MILESTONE-18.md](MILESTONE-18.md), and [QA-MILESTONE-18-CHECKLIST.md](QA-MILESTONE-18-CHECKLIST.md)).

### Milestone 17 — Living World & Social

**Status:** Complete (signed off by Brent on December 28, 2026 on `main` @ `3d9f036`; PRs #129–#136; spec in [ADR-0018](ADR-0018-living-world-and-social.md), [MILESTONE-17.md](MILESTONE-17.md), and [QA-MILESTONE-17-CHECKLIST.md](QA-MILESTONE-17-CHECKLIST.md)).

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

### Milestone 20 (Candidate) — Player Economy: Direct Trade, Mail & Auction House, plus a City Zone

**Status:** Candidate (backlog).

**Scope:**
- **Player-to-Player Direct Trade:** Secure two-party trade window with item/gold slots and mutual lock-in confirmation.
- **In-Game Mail & Auction House:** Asynchronous item/gold mail and cross-zone Auction House listings with buyouts.
- **New City Zone (Zone 3):** the Auction House naturally lives here.
- **Linked Zones:** zones connected by walkable borders with server handoff, so players can walk or run between Zone 1, Zone 2 and the city. Fully seamless streaming comes later.
