# Milestone 16: AAA Visual Overhaul (Hybrid Fab + CC0 Pipeline)

- **Status:** Complete (signed off by Brent on 2026-12-27 on `main` @ `3fcbbae`; PRs #119–#127)
- **Prerequisite:** Milestone 15 complete (`main` @ `9c82114`)
- **Architecture:** [ADR-0017](ADR-0017-hybrid-fab-cc0-aaa-asset-pipeline.md)
- **Visual North Star:** Photorealistic UE 5.9 fantasy forest MMO (Chlorophyll Engine forest north star + AAA Paragon/MetaHuman characters & realistic wildlife)
- **Protocol / Server:** **No changes** (`protocol_version = 7`, SQLite `user_version = 4` unchanged)

## Overview & Goals

Replace Aethervale's stylized prototype visuals across **all four pillars** — trees/foliage, terrain/rocks/props, player characters & NPCs, and hostile wildlife — with AAA photorealistic UE 5.9 assets via a clean **Hybrid Fab + CC0** slot pipeline that keeps the repository 100% MIT open source and CI 100% headless-green.

## Phased Delivery Plan

### Phase 16A — Hybrid Slot Pipeline, `.gitignore` / CI Guard & Poly Haven CC0 Baseline
- Add `.gitignore` rules for `client-ue/Content/Fab/`, `Megascans/`, `MetaHumans/`, `Paragon*/`, `Frostscape/`, and `FabOverrides/`, plus a CI guard verifying zero Fab binaries are committed and `client-ue/Content` stays `< 50 MB`.
- Implement the three-tier runtime slot resolver (`Fab Override -> CC0 Baseline -> Engine Fallback`) driven by `client-ue/Config/fab_asset_slots.json` and local gitignored `AethervaleFabBindings.json`.
- Build `scripts/bind_fab_assets.py` (UE 5.9 Python binder with automatic Nanite/ISM flag checks, metric bounds normalization, and forward-axis yaw validation) and publish `docs/FAB-ASSET-MANIFEST.md` with step-by-step **Window → Fab** setup instructions.
- Upgrade the public CC0 baseline (`assets-polyhaven-v1` via `fetch_assets.py`) with Poly Haven 4K CC0 forest-floor/moss/stone PBR terrain materials and scanned rocks/ferns so fresh clones immediately look sharper.
- Add `AethervaleCore` & UE 5.9 headless automation tests for 3-tier slot precedence, missing-Fab fallback safety, and scale/yaw normalization.

### Phase 16B — AAA Environment: Quixel Megaplants, Frostscape & Megascans Terrain/Rocks
- Bind free **Quixel Megaplants** (deciduous oaks/beeches/rowans for Zone 1, conifers/firs/cedars for Zone 2, bracken ferns & shrubs) and **Frostscape** assets into `AAethervaleZonePropsActor` Nanite ISMs.
- Bind free **Quixel Megascans** 4K/8K PBR layered forest-floor materials (moss, pine needles, leaf litter, dirt trails, river pebbles) onto `AAethervaleTerrainActor` (using slope/height/trail splat masks), plus Megascans mossy boulders, fallen logs, and sanctuary stone props.
- Verify zero VSM overflow warnings, clean hillside grounding, unobstructed trails/NPC hubs, and `>= 60 FPS` on M-series macOS (Metal).

### Phase 16C — AAA Player Characters & Friendly NPCs (Paragon + MetaHuman)
- Bind Epic's free **Paragon** fantasy heroes to Aethervale's playable classes (*Greystone* → Warrior, *Gideon* → Mage, *Sparrow / Muriel / Serath* → Cleric/Ranger) with idle/walk/run/attack/cast/death animation state mapping and clean camera framing.
- Bind UE 5.9 **MetaHuman** presets (with Metal-friendly LOD0–LOD3 budgets) for friendly NPCs (*Ranger Lyra*, *Quartermaster Bram*, sanctuary NPCs) with proper nameplate heights and quest/vendor interaction ranges.
- Preserve automatic fallback to `assets-universal-v1` when Fab packs are absent.

### Phase 16D — AAA Realistic Wildlife (Wolves, Boars & Ashen Stalkers)
- Integrate Brent's chosen realistic rigged UE5 Fab wildlife pack (recommended candidates: *Forest Animals Pack - 8 Animals with Fur* or *Low Poly + Realistic Wildlife - Animated*) for **Timber Wolf**, **Wild Boar**, and **Ashen Stalker** (coat variant/scale).
- Map idle, walk, run, melee attack, hit-react, and death animations cleanly through `AAethervaleCreatureActor`, verifying `+X` forward facing (zero sideways running), realistic metric scale (`~90–105 cm`), and smooth Metal performance.

## Explicit Non-Goals / Out of Scope

- Committing or redistributing any Fab Standard License files in GitHub or GitHub Releases.
- Protocol changes, Rust server gameplay changes, or SQLite schema migrations (`protocol_version = 7`, `user_version = 4` stay frozen).
- Interactive world objects (`/sit` chairs), NPC patrols, and player parties (tracked as **Milestone 17 — Living World & Social** in `docs/ROADMAP.md`).

## Acceptance Criteria

Milestone 16 is done when all of the following are true:

1. **MIT License & Zero Fab Leakage:** Repo code stays 100% MIT; `.gitignore` and CI guard guarantee zero Fab binaries are committed and tracked `client-ue/Content` stays `< 50 MB`.
2. **One-Command Local Binding:** Running `scripts/bind_fab_assets.py` after adding the curated Fab packs in UE 5.9 binds all four pillars with zero manual blueprint editing.
3. **Upgraded CC0 Baseline & Headless CI:** Fresh clones without Fab assets load the upgraded Poly Haven CC0 terrain/rock baseline cleanly, and all 5/5 CI checks pass headlessly.
4. **AAA Forest & Terrain (Zone 1 & Zone 2):** Realistic Nanite deciduous/conifer trees (Megaplants / Frostscape), Megascans 4K PBR forest floor, mossy boulders, and fallen logs render with zero floating props and zero VSM overflow warnings.
5. **AAA Heroes & NPCs:** Playable classes render with Paragon rigs + combat animations and friendly NPCs render with MetaHuman/AAA rigs, accurate nameplate heights, and clean camera sightlines.
6. **AAA Wildlife:** Timber Wolves, Wild Boars, and Ashen Stalkers render with realistic rigged models, proper forward facing (no sideways running), realistic metric scale, and full locomotion/combat/death animations.
7. **M-Series macOS Performance:** Both Zone 1 and Zone 2 sustain `>= 60 FPS` on M-series macOS (Metal) with zero VSM overflow warnings.
8. **Live Playtest (Brent):** Brent verifies all four upgraded asset pillars live on his MacBook Pro and signs off Milestone 16.

## Work Breakdown by Role

- **Aethervale Architect:** ADR-0017, Milestone 16 scope, Fab licensing/CI guardrails, PR reviews & merges.
- **Aethervale Client Dev:** 3-tier slot resolver, `scripts/bind_fab_assets.py`, `assets-polyhaven-v1` CC0 baseline, Megaplants/Megascans/Paragon/MetaHuman/Wildlife integration & animation wiring.
- **Aethervale QA:** Milestone 16 QA checklist, CI Fab-leakage guard verification, metric scale & forward-axis rig audit, headless test coverage, and live Mac acceptance checklist.
- **Aethervale Server Dev:** No server changes required (regression monitoring only).

## Sign-Off Summary (2026-12-27)

- **Merged PRs:** #119 (ADR-0017 & Milestone 16 spec), #120 (QA checklist), #121 (Phase 16A 3-tier slot pipeline, `.gitignore` + `check_fab_leakage.py`, `bind_fab_assets.py`), #122 (Phases 16B–16D Fab prop/character/wildlife rigs & Megaplants ignore paths), #123 (binder asset filtering, species-scoped anim matching, dusk sun bloom clamp), #124 (2.5 m world-metric terrain UVs, dusk/night visibility lift, mature tree scoring, removal of Zone 1 sphere blobs), #125 (duplicate `GroundOffsetZ` fix, Zone 2 Megascans ground fallback, Frostscape `z2_pine_subalpine`), #126 (`ForestAnimals` `+Y` / `-90°` forward yaw + `_FoliageType` filter for European Hornbeam), #127 (actor-space quaternion side-collapse fallback for Fab wildlife without death clips).
- **Verified Live on MacBook Pro (Brent):** 100% MIT repo with zero Fab binaries committed (`client-ue/Content` `< 50 MiB`), crisp 2.5 m Megascans Forest Floor across Zone 1 & Zone 2, Frostscape Western Hemlocks & cliffs, European Hornbeam deciduous trees in Zone 1, readable dusk/night lighting, and furred Forest Animals Wolves & Wild Boars standing flush on terrain, charging nose-forward, and collapsing cleanly on their side on death.
- **Deferred / Optional Follow-Up:** Importing optional free Epic Paragon heroes and UE 5.9 MetaHuman NPCs (slot plumbing is already wired in `fab_asset_slots.json` / `bind_fab_assets.py` whenever Brent adds those packs locally) and optional `assets-polyhaven-v1` CC0 baseline bundle.
