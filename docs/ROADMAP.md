# Aethervale Roadmap

Active and planned milestones for Aethervale (`bbengt1/aethervale`).

## Active

_No active milestone — Milestone 15 signed off on December 27, 2026. Ready for Brent to pick Milestone 16._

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

### Milestone 16 (Candidate A) — Living World & Social

**Status:** Planned (documented per Brent's request on December 25, 2026).

**Scope:**
- **Interactive World Objects:** Sit-able chairs, benches, and camp stools (unlocking the deferred `/sit` emote with proper seat alignment), interactive doors/gates, and harvestable world nodes.
- **Server-Side NPC Patrols & Living Behavior:** Authoritative patrol routes and schedules for friendly guards/villagers and roaming wildlife without breaking quest/vendor interaction.
- **Player Parties & Social:** Party invite/accept/leave, shared party unit frames, party chat channel, and shared quest-kill credit / loot rules.

### Milestone 16 (Candidate B) — Forest Visuals Part 2 (`assets-forest-v1`)

**Status:** Planned follow-up to Milestone 15 toward the Chlorophyll Engine forest north star.

**Scope:**
- **Zone 1 Realistic Deciduous Canopy:** Replace Zone 1's remaining stylized sphere oaks with open-license (CC0/MIT/CC-BY 4.0) Nanite deciduous oaks/beeches packaged in `assets-forest-v1`.
- **PBR Forest Floor & Micro-Detail:** Upgrade Zone 1 & Zone 2 terrain materials (layered moss/pine-needle/soil PBR splats), fallen logs, and woodland detail.
