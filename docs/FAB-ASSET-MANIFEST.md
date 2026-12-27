# Aethervale AAA Fab Asset Manifest & Local Setup Guide (ADR-0017)

Aethervale's codebase is **100% MIT open source**, and **zero Fab binaries are ever committed to GitHub or GitHub Releases**. Every developer who wants the full photorealistic AAA visuals adds the curated Fab packs directly to their local copy of `client-ue/Aethervale.uproject` under their own Epic account via Unreal Editor (**Window → Fab**), then runs one Python binder script (`scripts/bind_fab_assets.py`).

Fresh clones that skip this step automatically fall back to **Tier 2 (Poly Haven / Quaternius CC0 & MIT baseline)** and **Tier 3 (Engine shapes for headless CI)**.

---

## 1. Quick-Start (About 10 Minutes, One-Time Setup)

1. Open `client-ue/Aethervale.uproject` in **Unreal Engine 5.9**.
2. Open **Window → Fab** and sign in with your Epic account.
3. Click **Add to Project** for the curated packs below (all install into gitignored `client-ue/Content/Fab/`, `Megascans/`, `Paragon*/`, `MetaHumans/`, or `Frostscape/`).
4. Close Unreal Editor (or run inside Editor Python console) and run the one-command binder on macOS (M-series):

```bash
"/Users/Shared/Epic Games/UE_5.9/Engine/Binaries/Mac/UnrealEditor-Cmd"   "$PWD/client-ue/Aethervale.uproject"   -run=pythonscript   -script="$PWD/scripts/bind_fab_assets.py"
```

> **Important (macOS Metal):** Never pass `-NullRHI` when running `bind_fab_assets.py` or UE material/mesh import scripts — Metal shader compilation and Nanite/ISM material flag saves require the normal RHI.

The binder automatically:
- Enables **Nanite** on static environment meshes and verifies `bUsedWithInstancedStaticMeshes` + `bUsedWithNanite` on their materials.
- Measures `GetBoundingBox()` in centimeters and writes exact `scale_multiplier` values so trees, boulders, heroes (`~180 cm`), wolves (`~100 cm`), and boars (`~92 cm`) hit realistic metric scale.
- Audits forward axes (`0°` for native UE `+X` / Paragon / MetaHuman rigs, `-90°` for `+Y` FBX rigs).
- Clamps `WorldPositionOffsetDisableDistance` (`4500 cm` canopy / `3500 cm` understory) so Apple Silicon Metal stays at **zero VSM overflow** and `>= 60 FPS`.
- Writes gitignored `client-ue/Saved/Config/AethervaleFabBindings.json`.

---

## 2. Curated Fab Packs by Pillar

### Pillar 1 — Trees & Foliage ($0 Free on Fab)
| Pack | License | Target Slots | Notes |
|---|---|---|---|
| **Electric Dreams Env** (Epic Games) | Fab Standard ($0) | `z1_oak_tree`, `z1_shrub`, `z1_grass_clump`, `boulder`, `terrain_material_z1` | Epic's photorealistic Nanite forest trees, ferns, mossy rocks, and ground cover (`/Game/ElectricDreamsEnv/`). |
| **Quixel Megaplants** (44 Nanite species) | Fab Standard ($0, permanently free) | `z1_oak_tree`, `z1_pine_tree`, `z1_shrub`, `z1_grass_clump`, `z2_pine_scots`, `z2_pine_subalpine`, `z2_fern_sword` | Search `Megaplants` in **Window → Fab**; add European Oak/Beech/Rowan for Zone 1, Scots Pine/Fir/Cedar for Zone 2, and Bracken Fern/Woodland Shrubs. |
| **Frostscape** (CropCraft Studios) | Fab Standard ($0 limited-time through **Dec 29, 2026, 2:59 PM CT**) | `z2_pine_scots`, `z2_fern_sword`, `z2_basalt_columnar`, `terrain_material_z2` | Native UE 5.4–5.9 Western Hemlock forest, ferns, cliffs, and Pivot Painter 2.0 wind. |

### Pillar 2 — Terrain PBR, Rocks & Camp Props ($0 Free on Fab)
| Pack | License | Target Slots | Notes |
|---|---|---|---|
| **Quixel Megascans** (Forest Floor, Moss, Pine Needles, Boulders, Medieval Props) | Fab Standard ($0, permanently free) | `terrain_material_z1`, `terrain_material_z2`, `boulder`, `z2_basalt_columnar`, `z2_basalt_river`, `wood_crate` | Prefer `2K` textures on props/foliage and `4K` max on hero terrain for Apple Silicon Metal memory budgets. |

### Pillar 3 — Player Characters & Friendly NPCs ($0 Free on Fab / Built-in)
| Pack | License | Target Slots | Notes |
|---|---|---|---|
| **Paragon: Greystone** | Fab Standard ($0) | `hero_warrior` | Armored knight with sword/shield & native UE `+X` combat animations. |
| **Paragon: Gideon** | Fab Standard ($0) | `hero_mage` | Robed caster with spellcast animations & VFX. |
| **Paragon: Sparrow / Muriel / Serath** | Fab Standard ($0) | `hero_cleric` | Fantasy ranged/support hero rig. |
| **UE 5.9 MetaHuman** (Built-in) | Fab / UE License ($0) | `npc_ranger_lyra`, `npc_quartermaster_bram` | Use hair cards / LOD0–LOD3 budgets (avoid Strand Groom on Metal). |

### Pillar 4 — Realistic Wildlife (Optional Paid Fab Pack)
| Pack | License | Target Slots | Notes |
|---|---|---|---|
| **[Forest Animals Pack - 8 Animals with Fur for Unreal Engine](https://www.fab.com/listings/a0f824c9-d808-4414-ad60-c3c7d12dc5d9?lang=en)** | Fab Standard (Paid) | `creature_timber_wolf`, `creature_wild_boar`, `creature_ashen_stalker` | Native UE 5.8+, Mac/Linux/Windows, Metal-friendly skinned shell fur (3 LODs), Gray Wolf, Wild Boar, Brown Bear, Red Fox, Stag, Doe, Moose. |
| **[Low Poly + Realistic Wildlife - Animated](https://www.fab.com/listings/7fb41242-ca50-4fdd-977a-513ad0cadccd?lang=en)** | Fab Standard (Paid) | `creature_timber_wolf`, `creature_wild_boar`, `creature_ashen_stalker` | Native UE 5.8+, 2K Realistic PBR + LODs + combat attack/death animations across 10 species. |

---

## 3. Licensing & CI Guardrails

- All local Fab folders (`client-ue/Content/Fab/`, `Megascans/`, `MetaHumans/`, `Paragon*/`, `Frostscape/`, `ElectricDreams*/`, `ForestAnimals*/`, `RipVertices*/`, `FabOverrides/`) and local binding files (`client-ue/Saved/Config/AethervaleFabBindings.json`, `client-ue/Config/LocalFabBindings.json`) are permanently listed in `client-ue/.gitignore`.
- Every PR runs `python3 scripts/check_fab_leakage.py` in CI (`UE Core C++ & Python`), which fails immediately if any Fab file is git-tracked or if committed `client-ue/Content/` reaches `50 MiB`.
- Full slot definitions live in `client-ue/Config/fab_asset_slots.json`.
