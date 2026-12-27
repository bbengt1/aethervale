# Aethervale Roadmap

Active and planned milestones for Aethervale (`bbengt1/aethervale`).

## Active

### Milestone 15 — Forest Visuals & Nanite Foliage

**Status:** Proposed (drafted December 27, 2026 for Brent's sign-off; spec in [ADR-0016](ADR-0016-forest-visuals-and-nanite-foliage.md) and [MILESTONE-15.md](MILESTONE-15.md); visual north star: Chlorophyll Engine forest demo).

**Scope:**
- **UE 5.9 Nanite Foliage & Zero VSM Overflow:** Migrate Zone 1 and Zone 2 forest meshes to Nanite `UInstancedStaticMeshComponent`s (with a Phase 15A Apple Silicon Metal verification spike for Nanite Foliage Voxels / PVE and clean geometry-modeled Nanite fallback), normalize `SM_Z2_Basalt_River` bounds, clamp WPO wind distance, and eliminate non-Nanite VSM queue overflow warnings.
- **Deterministic Layered Biomes (`AethervaleCore::BiomeScatter`):** Four-layer woodland scattering (canopy, understory ferns/shrubs, mossy rocks/fallen logs, and explicit clearing masks for sanctuaries, NPCs, portals, and trails) grounded to ADR-0004 heightmaps, with open-license assets packaged via `assets-forest-v1`.
- **Volumetric Clouds & Canopy Lighting:** Upgrade `AAethervaleAtmosphereActor` with live Central Time volumetric clouds, dappled sun-shafts, volumetric fog scattering, and balanced woodland tone mapping while sustaining `>= 60 FPS` on M-series macOS (Metal).

---

## Recently Completed

### Milestone 14 — World Expansion & Atmosphere

**Status:** Complete (signed off by Brent on December 27, 2026 on `main` @ `f02e266`; spec in [ADR-0015](ADR-0015-world-expansion-and-atmosphere.md), [MILESTONE-14.md](MILESTONE-14.md), and [QA-MILESTONE-14-CHECKLIST.md](QA-MILESTONE-14-CHECKLIST.md)).

### Milestone 13 — World of Warcraft-Style UI & UX Overhaul

**Status:** Complete (signed off by Brent on December 25, 2026 on `main` @ `271d78c`; spec in [ADR-0014](ADR-0014-wow-style-ui-and-ux-overhaul.md), [MILESTONE-13.md](MILESTONE-13.md), and [QA-MILESTONE-13-CHECKLIST.md](QA-MILESTONE-13-CHECKLIST.md)).

### Milestone 12 — NPC & Character Realism

**Status:** Complete (signed off by Brent on December 25, 2026 on `main` @ `d54c4d0`).

---

## Planned Future Milestones

### Milestone 16 (Candidate) — Living World & Social

**Status:** Planned (documented per Brent's request on December 25, 2026; shifted to Milestone 16 after prioritizing Forest Visuals & Nanite Foliage for Milestone 15).

**Scope:**
- **Interactive World Objects:** Sit-able chairs, benches, and camp stools (unlocking the deferred `/sit` emote with proper seat alignment), interactive doors/gates, and harvestable world nodes.
- **Server-Side NPC Patrols & Living Behavior:** Authoritative patrol routes and schedules for friendly guards/villagers and roaming wildlife without breaking quest/vendor interaction.
- **Player Parties & Social:** Party invite/accept/leave, shared party unit frames, party chat channel, and shared quest-kill credit / loot rules.
