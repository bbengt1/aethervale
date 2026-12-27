# Aethervale Roadmap

Active and planned milestones for Aethervale (`bbengt1/aethervale`).

## Active / Proposed

### Milestone 16 (Proposed) — AAA Visual Overhaul (Hybrid Fab + CC0 Pipeline)

**Status:** Draft (proposed per Brent's request on December 27, 2026 — awaiting sign-off to start Phase 16A; spec in [ADR-0017](ADR-0017-hybrid-fab-cc0-aaa-asset-pipeline.md) and [MILESTONE-16.md](MILESTONE-16.md)).

**Scope:**
- **Hybrid 3-Tier Asset Pipeline (100% MIT Code):** Keep Aethervale's code MIT open-source with `.gitignore` + CI guards preventing Fab leakage; resolve assets in priority order `Local AAA Fab Pack -> Upgraded Poly Haven CC0 Baseline -> Headless CI Fallback` via `scripts/bind_fab_assets.py`.
- **AAA Environment:** Free Quixel **Megaplants** (Nanite/PVE trees & ferns), **Frostscape**, and **Quixel Megascans** 4K/8K forest-floor PBR terrain, mossy boulders, and fallen logs.
- **AAA Characters & NPCs:** Free Epic **Paragon** fantasy heroes (Warrior, Mage, Cleric/Ranger) + UE 5.9 **MetaHuman** friendly NPCs.
- **AAA Wildlife:** Realistic rigged UE5 Fab wildlife pack for Timber Wolves, Wild Boars, and Ashen Stalkers with verified metric scale and forward facing.

---

## Recently Completed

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

### Milestone 17 (Candidate) — Living World & Social

**Status:** Planned (documented per Brent's request on December 25, 2026; shifted to Milestone 17 after prioritizing the AAA Visual Overhaul for Milestone 16).

**Scope:**
- **Interactive World Objects:** Sit-able chairs, benches, and camp stools (unlocking the deferred `/sit` emote with proper seat alignment), interactive doors/gates, and harvestable world nodes.
- **Server-Side NPC Patrols & Living Behavior:** Authoritative patrol routes and schedules for friendly guards/villagers and roaming wildlife without breaking quest/vendor interaction.
- **Player Parties & Social:** Party invite/accept/leave, shared party unit frames, party chat channel, and shared quest-kill credit / loot rules.
