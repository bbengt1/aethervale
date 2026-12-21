# Milestone 9 QA Verification Checklist — Realistic UE 5.9 World, Character Models & Combat Feel

Mapped 1:1 to [docs/MILESTONE-9.md](MILESTONE-9.md) Acceptance Criteria and [docs/ADR-0010-ue5-realistic-world-and-character-pipeline.md](ADR-0010-ue5-realistic-world-and-character-pipeline.md).

## Acceptance Criteria Checks

- [ ] **AC #1 — Character & NPC Visuals + Animations (Phase 9A):**
  - `AAethervalePlayerCharacter` and remote player `AAethervaleRemoteCharacter` instances render heroic-proportioned character meshes with distinct class silhouettes/gear cues for **Warrior** (plate/shield/sword), **Mage** (robes/staff), and **Cleric** (vestments/mace or staff) — zero `Cylinder`/`Sphere` placeholders left in normal play.
  - Dynamic `UMaterialInstanceDynamic` tinting accurately reflects server-persisted `primary_color` and `accent_color` palette indices on both local and remote characters.
  - Zone 1 NPCs render distinct, properly grounded meshes and materials for **Training Dummy** (`(8, -8)` with hit-shake on damage), **Timber Wolf**, and **Wild Boar**.
  - Animation states (`Idle`, `Walk`/`Run` scaled by horizontal speed, `Attack`/`Cast` triggered on `CombatEvent`, and `Death` when `state == "dead"`) transition cleanly without T-posing or stuck loops.
  - Soft asset loading (`TSoftObjectPtr` / `LoadObject`) preserves null-safe C++ fallback so headless Linux UE 5.9 Automation Tests pass even when optional visual assets are absent or uncooked.
- [ ] **AC #2 — Realistic PBR Zone 1 Terrain, Water, Props & Lighting (Phase 9B):**
  - `AAethervaleTerrainActor` continues generating its `256 × 256` mesh from `protocol/terrain/zone_1_heightmap.r16` via `FAethervaleCoords::WireToUnrealPos`, preserving exact `<= 0.002 m` (2 mm) elevation parity with the Rust server and all 14 `golden_samples`.
  - Multi-layer PBR terrain material (`M_Zone1_Terrain`) blends **Shoreline / Pond Bed** (below `water_level + 0.4 m`), **Dirt Paths** matching all 4 polylines in `protocol/terrain/zone_1_heightmap.json` (`camp_to_wolves_ne`, `camp_to_wolves_nw`, `camp_to_pond_and_boars`, `camp_to_south_glade`), **Valley Meadow**, and **Highland Cliff Rock** (`Normal.Z < 0.78`).
  - Pond water plane (`AAethervaleWaterActor`) renders translucent, subtly animated water at `water_level = -0.35 m` (`Z = -35.0 cm`) covering the western pond basin `(-22, 8)` with twilight reflections.
  - Deterministic instanced environment props (`UHierarchicalInstancedStaticMeshComponent` — trees, boulders, shrubs, and `(0, 0)` starter camp campfire + warm light, signpost, tent/crates) sample ground height from `FHeightmapSampler` with zero floating/sinking props and unobstructed spawn clearing and dirt paths.
  - Twilight Lumen sky, fog, and single directional sun (`Zone1_TwilightSun`) render with zero competing-directional-light or distance-field editor/viewport warnings.
- [ ] **AC #3 — 3D Combat VFX, Floating Combat Text & HUD Polish (Phase 9C):**
  - Authoritative S→C `CombatEvent` (`damage`, `heal`, `dot_tick`, `hot_tick`) spawns lightweight, self-destroying 3D VFX (`AAethervaleCombatVfxActor`): ranged projectiles/impacts (**Fireball**, **Arcane Barrage**, **Smite**), AoE ground ring (**Frost Nova**), upward heal/shield auras (**Flash Heal**, **Renew**, **Arcane Barrier**, **Battle Shout**), and melee hit flashes (**Heroic Strike**, **Shield Slam**, **Whirlwind**, NPC attacks).
  - Billboarded, upright, rising/fading **Floating Combat Text** renders cleanly above target actors with distinct colors (player damage, incoming NPC hits, heals, DoT/HoT ticks) and zero mirrored text.
  - In-world Slate HUD polish preserves clear target unit frame, cooldown sweeps/countdowns, LMB click-to-target (`<= 8 px` drag threshold), `Tab`/`Esc`, `1`–`4` hotbar, `E` loot, and `I` bag.
- [ ] **AC #4 — Legacy Godot Retirement, Zero Backend Drift & Full CI Green:**
  - `/server`, `/protocol` (`protocol_version = 5`), SQLite `user_version = 3`, `protocol/terrain/zone_1_heightmap.{r16,json}`, and all **17/17** Rust QA E2E scenarios remain untouched and green.
  - Legacy `/client` (Godot 4.8) folder and the `Godot client` job in `.github/workflows/ci.yml` are cleanly removed in Phase 9C while annotated git tag `godot-m7` (`fe89220`) remains intact; `README.md` documents `/client-ue` as the sole active client.
  - All remaining CI checks (`Rust server`, `Rust QA harness`, `UE Core C++ & Python`, `End-to-end server + QA suite`, and Self-Hosted `UE 5.9 Compile & Automation Tests`) pass green on `main`, including new M9 headless Automation Tests for 9A, 9B, and 9C.
- [ ] **AC #5 — Asset License, Repo-Size & Security Hygiene Audit:**
  - Every third-party asset committed under `client-ue/Content/` uses an explicit open license (**MIT**, **CC0**, or **CC-BY 4.0**) documented with author and source URL in `client-ue/Content/THIRD_PARTY_LICENSES.md`; zero Fab/Marketplace EULA-restricted packs or engine binaries committed.
  - Total binary asset weight added in Milestone 9 stays within the `< 50 MB` repo-size budget.
  - Zero private LAN IPs, credentials, or secrets appear anywhere in tracked source, config, or docs.
- [ ] **AC #6 — Live M-Series macOS End-to-End Playtest (Brent):**
  - Fresh `git pull` + `Build.sh` rebuild on M-series macOS connects cleanly to the live Rust server and verifies: Warrior/Mage/Cleric + NPC visuals & animations, PBR terrain/paths/pond/camp lighting (zero viewport warnings), 3D spell VFX + floating combat text, LMB/`Tab` targeting, loot pickup, inventory/equip, zone chat, and logout/re-login persistence.

## Phase Sign-Off Gates

- [ ] **Phase 9A Gate:** Class/NPC meshes, palette tinting, animation state transitions, `THIRD_PARTY_LICENSES.md`, and 9A UE 5.9 Automation Tests green across all CI checks; asset license & size audit passed.
- [ ] **Phase 9B Gate:** PBR terrain layer/path blending, pond water at `-0.35 m`, deterministic grounded props, single-sun twilight lighting, and 9B UE 5.9 Automation Tests green across all CI checks.
- [ ] **Phase 9C Gate:** `CombatEvent` → 3D VFX & FCT dispatch, HUD polish, `/client` Godot retirement (`godot-m7` tag intact), 9C UE 5.9 Automation Tests green across all remaining CI checks, and Brent's live macOS playtest sign-off.
