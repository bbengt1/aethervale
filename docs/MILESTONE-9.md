# Milestone 9: Realistic UE 5.9 World, Character Models & Combat Feel

- **Status:** In Progress (Kicked off 2026-12-20)
- **Prerequisite:** Milestone 8 complete (`main` @ `f03c7d7`, verified live on M-series macOS)
- **Architecture:** [ADR-0010](ADR-0010-ue5-realistic-world-and-character-pipeline.md)
- **Protocol / Server:** Unchanged (`protocol_version = 5`, SQLite `v3`)

## Goal

Transform the Unreal Engine 5.9 client (`/client-ue`) from Milestone 8's functional placeholder
primitives into a grounded, atmospheric open-world fantasy RPG experience — with real rigged
character and creature visuals, PBR Zone 1 terrain, pond water, trees/rocks/starter camp landmarks,
3D combat VFX, floating combat numbers, and a cleaned-up single-client monorepo.

## Phased Delivery Plan

### Phase 9A — Character & NPC Visuals + Animations
- Replace `Cylinder`/`Sphere` placeholders on `AAethervalePlayerCharacter` and
  `AAethervaleRemoteCharacter` with heroic-proportioned character visuals and distinct class looks
  (**Warrior**, **Mage**, **Cleric**) tinted by persisted `primary_color` / `accent_color`.
- Add distinct Zone 1 NPC visuals for **Training Dummy**, **Timber Wolf**, and **Wild Boar**.
- Wire movement-driven `Idle` / `Walk` / `Run` animation states, combat `Attack` / `Cast` triggers
  on `CombatEvent`, and `Death` pose when `state == "dead"`.
- Maintain null-safe C++ fallback and record every third-party CC0/MIT/CC-BY asset in
  `client-ue/Content/THIRD_PARTY_LICENSES.md`.
- Add UE 5.9 Automation Test coverage verifying class/NPC visual resolution and animation state
  transitions headlessly.

### Phase 9B — Realistic PBR Zone 1 Terrain, Water & Environment Dressing
- Upgrade `AAethervaleTerrainActor` with multi-layer PBR material blending driven by height, slope,
  and the 4 `zone_1_heightmap.json` dirt paths (shoreline sand, dirt paths, valley grass, cliff
  rock) while keeping exact `<= 0.002 m` height parity with `/protocol/terrain/zone_1_heightmap.r16`.
- Add an animated translucent pond water plane at `water_level = -0.35 m` (`Z = -35 cm`).
- Add deterministic, heightmap-grounded instanced environment props (`UHierarchicalInstancedStaticMeshComponent`):
  trees, boulders, bushes, and the `(0, 0)` starter camp (campfire + warm light, signpost, camp
  props), keeping spawn and all 4 paths clear.
- Tune twilight sky, fog, and Lumen lighting (single directional sun, zero competing-light warnings).
- Add UE 5.9 Automation Test verifying path-mask blending, water level placement, and zero floating
  props against `FHeightmapSampler`.

### Phase 9C — Combat VFX, Floating Combat Text & Legacy Godot Retirement
- Add `AAethervaleCombatVfxActor` (or lightweight VFX subsystem) driven by S→C `CombatEvent` for
  projectiles (**Fireball**, **Arcane Barrage**, **Smite**), AoE rings (**Frost Nova**), heal/buff
  auras (**Flash Heal**, **Renew**, **Arcane Barrier**, **Battle Shout**), and melee hit flashes.
- Add rising, fading billboarded **Floating Combat Text** above target actors (damage, incoming
  hits, heals, DoT/HoT ticks).
- Polish the in-world HUD (target unit frame clarity, cooldown countdowns, cleaner Slate styling).
- Retire the legacy `/client` Godot 4.8 folder and remove the `Godot client` job from
  `.github/workflows/ci.yml` (preserved permanently at tag `godot-m7`), updating `README.md` to
  document `/client-ue` as the primary client.
- Add UE 5.9 Automation Test verifying `CombatEvent` → VFX/FCT dispatch without crashes.

## Acceptance Criteria

Milestone 9 is done when all of the following are true:

1. Players (Warrior, Mage, Cleric) and Zone 1 NPCs (Training Dummy, Timber Wolf, Wild Boar) render
   with distinct, properly grounded, animated visuals — zero cylinder/sphere placeholders left in
   normal play.
2. Zone 1 displays blended PBR terrain (grass, dirt paths matching `zone_1_heightmap.json`, rocky
   slopes, shoreline), pond water at `-0.35 m`, trees/rocks/starter camp landmarks, and clean
   Lumen twilight lighting with zero editor/viewport warnings.
3. Casting abilities and fighting mobs in Zone 1 triggers visible 3D spell/hit VFX and readable
   floating combat numbers synced to authoritative server `CombatEvent` messages.
4. Legacy `/client` Godot folder and CI job are cleanly retired while tag `godot-m7` remains intact;
   all remaining CI jobs (Rust server, Rust QA harness, UE Core C++ & Python, E2E server + QA
   suite, and Self-Hosted UE 5.9 Compile & Automation Tests) pass green on `main`.
5. Every external asset is open-license (CC0/MIT/CC-BY 4.0) and documented in
   `client-ue/Content/THIRD_PARTY_LICENSES.md`, with zero private IPs or secrets in the repo.
6. Live end-to-end playtest verified by Brent on M-series macOS against the live Rust server.

## Work Breakdown by Role

### Architect
- Author `docs/ADR-0010-ue5-realistic-world-and-character-pipeline.md` and `docs/MILESTONE-9.md`.
- Review asset licensing, repo-size hygiene, and merge Phases 9A, 9B, and 9C PRs once CI + QA pass.

### Client Dev
- Deliver Phase 9A (character/NPC models & animations), Phase 9B (PBR terrain, water, props &
  lighting), and Phase 9C (combat VFX, floating combat text, HUD polish, `/client` retirement).

### QA
- Author `docs/QA-MILESTONE-9-CHECKLIST.md`, audit asset licenses and headless CI stability, verify
  height/grounding parity for characters and props, and sign off on Phases 9A, 9B, and 9C.

### Server Dev
- Confirm zero regressions on `/server` and live server deployment; support any optional server
  diagnostics if needed during playtesting.
