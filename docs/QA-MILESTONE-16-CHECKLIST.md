# Milestone 16 QA Verification Checklist — AAA Visual Overhaul (Hybrid Fab + CC0 Pipeline)

Mapped 1:1 to [docs/MILESTONE-16.md](MILESTONE-16.md) Acceptance Criteria (#1–#8) and [docs/ADR-0017-hybrid-fab-cc0-aaa-asset-pipeline.md](ADR-0017-hybrid-fab-cc0-aaa-asset-pipeline.md). Protocol and database stay frozen (**`protocol_version = 7`**, SQLite **`user_version = 4`**).

## Acceptance Criteria Checks

- [ ] **AC #1 — MIT License & Zero Fab Leakage:**
  - Repository code (`server/`, `client-ue/Source/`, `protocol/`, `qa/`, `docs/`, `scripts/`) remains 100% MIT open source.
  - `.gitignore` excludes all local Fab asset directories (`client-ue/Content/Fab/`, `Megascans/`, `MetaHumans/`, `Paragon*/`, `Frostscape/`, `FabOverrides/`), and the CI guard fails any PR that commits files under those paths.
  - Committed binary assets under `client-ue/Content` remain strictly **`< 50 MB`**; zero private LAN IPs, hostnames, credentials, or secrets committed.
- [ ] **AC #2 — One-Command Local Binding (`scripts/bind_fab_assets.py`):**
  - After adding the curated Fab packs listed in `docs/FAB-ASSET-MANIFEST.md` via Unreal Editor (**Window → Fab → Add to Project**), running `scripts/bind_fab_assets.py` generates local gitignored `AethervaleFabBindings.json` and binds all four asset pillars with zero manual Blueprint editing.
  - Binder validates and enforces Nanite/ISM material usage flags (`used_with_instanced_static_meshes`, `used_with_nanite`), metric bounds normalization (`100 cm = 1 m`), and `+X` forward-axis yaw offsets.
  - Offline `--dry-run` validation passes cleanly in headless CI without local Fab packs present.
- [ ] **AC #3 — Upgraded CC0 Baseline & Headless CI:**
  - Fresh clones without local Fab packs automatically fall back cleanly from Tier 1 (`Fab Override`) to Tier 2 (`Upgraded Poly Haven CC0 Baseline` via `fetch_assets.py` / `assets-polyhaven-v1`) and Tier 3 (`Engine Fallback`).
  - All new CC0 baseline assets carry verified SHA-256 checksums in `client-ue/Content/asset_manifest.json` and strict **CC0 / MIT / CC-BY 4.0** attribution in `client-ue/Content/THIRD_PARTY_LICENSES.md`.
  - Every Milestone 16 code PR passes all **5/5 CI checks** headlessly without GPU or Fab assets (`Rust server`, `Rust QA harness`, `UE Core C++ & Python`, `End-to-end server + QA suite` 22/22 live E2E, and `UE 5.9 Compile & Automation Tests`).
- [ ] **AC #4 — AAA Forest & Terrain (Zone 1 & Zone 2):**
  - Zone 1 renders realistic Nanite deciduous trees (Quixel Megaplants oaks/beeches/rowans) and Zone 2 renders realistic Nanite conifers/firs (Megaplants / Frostscape) + ferns/shrubs via plain `UInstancedStaticMeshComponent`s with bounded `WorldPositionOffsetDisableDistance`.
  - `AAethervaleTerrainActor` renders Quixel Megascans 4K/8K layered forest-floor PBR materials (moss, pine needles, leaf litter, dirt trails, river pebbles), plus Megascans mossy boulders, fallen logs, and sanctuary stone props.
  - Zero floating props on hillsides (`<= 1 cm` tolerance with slope-aware Z seating), clean trail/NPC/portal clearings, and **zero** Virtual Shadow Map (`VirtualShadowMap`) non-Nanite queue overflow warnings in `Aethervale.log`.
- [ ] **AC #5 — AAA Heroes & Friendly NPCs (Paragon + MetaHuman):**
  - Playable classes bind cleanly to Epic's free Paragon heroes (*Greystone* → Warrior, *Gideon* → Mage, *Sparrow / Muriel / Serath* → Cleric/Ranger) with working idle, walk, run, melee/cast attack, and death animation states and unobstructed third-person camera framing.
  - Friendly NPCs (*Ranger Lyra*, *Quartermaster Bram*, sanctuary NPCs) render with UE 5.9 MetaHuman (Metal-safe LOD0–LOD3 budgets) or AAA rigs, accurate nameplate heights above heads, and clean quest/vendor interaction ranges.
  - Automatic fallback to `assets-universal-v1` works cleanly when Paragon/MetaHuman packs are absent.
- [ ] **AC #6 — AAA Realistic Wildlife (Wolves, Boars & Ashen Stalkers):**
  - Timber Wolves, Wild Boars, and Ashen Stalkers bind to Brent's selected realistic rigged UE5 Fab wildlife pack through `AAethervaleCreatureActor`.
  - Verified `+X` forward facing during patrol, aggro, and chase (zero sideways running), realistic metric height (`~90–105 cm`), and working idle, walk, run, melee attack, hit-react, and death animations.
- [ ] **AC #7 — M-Series macOS Metal Performance:**
  - Both Zone 1 and Zone 2 sustain **`>= 60 FPS`** (`stat fps`) on Brent's M-series MacBook Pro (Metal) across midday, golden hour, and night with AAA Megaplants/Megascans environment, Paragon/MetaHuman characters, and realistic wildlife active, with zero VSM overflow warnings in `Aethervale.log`.
- [ ] **AC #8 — Live M-Series macOS Playtest (Brent):**
  - Brent pulls `main`, adds the curated Fab packs via **Window → Fab**, runs `scripts/bind_fab_assets.py` + `Build.sh`, and verifies all four upgraded pillars (trees/foliage, terrain/rocks, heroes/NPCs, wildlife), camera sightlines, mouse controls, VSM-clean logs, and `>= 60 FPS` live against the Rust server.

## Automated Verification Commands

```bash
# 1. Zero Fab leakage & committed Content binary budget (< 50 MB)
git ls-files client-ue/Content/Fab client-ue/Content/Megascans client-ue/Content/MetaHumans client-ue/Content/Frostscape client-ue/Content/FabOverrides 'client-ue/Content/Paragon*'
du -sh client-ue/Content

# 2. Binder & asset-pack offline validation (no GPU / no network)
python3 scripts/bind_fab_assets.py --dry-run
python3 scripts/fetch_assets.py --ci-skip
python3 scripts/validate_tile_manifest.py

# 3. Rust server & QA harness regression checks (protocol_version = 7, user_version = 4)
cargo test --manifest-path server/Cargo.toml
cargo test --manifest-path qa/Cargo.toml

# 4. macOS playtest VSM log audit (run on Brent's MacBook Pro after playtest)
grep -Ei "Non-Nanite Marking Job Queue|VirtualShadowMap.*overflow" ~/Library/Logs/Unreal\ Engine/AethervaleEditor/Aethervale.log || echo "CLEAN: zero VSM overflow warnings"
```

## Phase Sign-Off Gates

- [ ] **Phase 16A Gate (Hybrid 3-Tier Slot Pipeline, CI Guard & Poly Haven CC0 Baseline):** `.gitignore` + CI Fab-leakage guard active, 3-tier slot resolver (`Fab -> CC0 -> Fallback`), `scripts/bind_fab_assets.py` (`--dry-run` + Nanite/scale/yaw validation), `docs/FAB-ASSET-MANIFEST.md`, `assets-polyhaven-v1` CC0 baseline, and 5/5 CI green.
- [ ] **Phase 16B Gate (AAA Environment — Megaplants, Frostscape & Megascans Terrain/Rocks):** Zone 1 deciduous + Zone 2 conifer Nanite ISMs, 4K/8K layered forest-floor PBR terrain splats, mossy boulders/logs, zero floating hillside props, zero VSM overflow warnings, `>= 60 FPS` on Mac Metal, and 5/5 CI green.
- [ ] **Phase 16C Gate (AAA Heroes & Friendly NPCs — Paragon + MetaHuman):** Playable class Paragon bindings + combat animations, MetaHuman friendly NPCs with Metal LOD budgets and clean nameplate heights, `assets-universal-v1` fallback intact, and 5/5 CI green.
- [ ] **Phase 16D Gate (AAA Realistic Wildlife):** Realistic rigged Timber Wolf, Wild Boar, and Ashen Stalker bindings with `+X` forward facing (zero sideways running), `90–105 cm` metric bounds, full locomotion/combat/death animation states, and 5/5 CI green.
- [ ] **Final Milestone 16 Sign-Off:** All 8 acceptance criteria checked off, zero Fab leakage verified, `Aethervale.log` VSM audit clean, `>= 60 FPS` on M-series macOS, and Brent's live playtest confirmed green.
