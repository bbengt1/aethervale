# Third-Party Assets & Licenses

Aethervale (`bbengt1/aethervale`) is an open-source MIT project. Every third-party 3D model,
texture, shader, or font committed to this repository MUST be **CC0 (Public Domain)** or **MIT**
licensed (compatible with unrestricted open-source redistribution) and tracked in the table below.

## Repository Asset Policy

- **Allowed licenses:** CC0-1.0, MIT (no NC/ND/proprietary/paid-store packs).
- **Format:** Runtime-ready `.glb` (glTF 2.0 binary) and compressed textures only — do not commit
  source `.blend`, `.fbx`, `.psd`, or unused pack variants.
- **Size budget (Milestone 6 / ADR-0007):** Keep total third-party binary assets and addons across
  `client/assets/` and `client/addons/` under **100 MB** so clones and CI remain fast while
  supporting Terrain3D cross-platform GDExtension binaries, compressed 1K CC0 PBR terrain textures,
  and heroic/realistic humanoid `.glb` rigs. (If future zones exceed 100 MB, migrate heavy packs to
  Git LFS or versioned GitHub Release bundles.)

## Asset Attribution Table

| Asset / Pack | Path in Repo | Author | License | Source URL |
| --- | --- | --- | --- | --- |
| Terrain3D v1.1.0-stable (macOS, Linux x86_64, Windows x86_64) | `client/addons/terrain_3d/` | Tokisan Games (Cory Petkovsek et al.) | MIT | https://github.com/TokisanGames/Terrain3D/releases/tag/v1.1.0-stable |
| RPG Character Pack — Warrior | `client/assets/models/characters/warrior.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| RPG Character Pack — Mage (Wizard) | `client/assets/models/characters/mage.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| RPG Character Pack — Cleric | `client/assets/models/characters/cleric.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| AmbientCG PBR — Grass001 (packed albedo+height, normal+roughness) | `client/assets/textures/terrain/grass_*.png` | Lennart Demes (ambientCG) | CC0-1.0 | https://ambientcg.com/view?id=Grass001 |
| AmbientCG PBR — Rock030 (packed albedo+height, normal+roughness) | `client/assets/textures/terrain/cliff_rock_*.png` | Lennart Demes (ambientCG) | CC0-1.0 | https://ambientcg.com/view?id=Rock030 |
| AmbientCG PBR — Ground037 (packed albedo+height, normal+roughness) | `client/assets/textures/terrain/dirt_path_*.png` | Lennart Demes (ambientCG) | CC0-1.0 | https://ambientcg.com/view?id=Ground037 |
| AmbientCG PBR — Ground048 (packed albedo+height, normal+roughness) | `client/assets/textures/terrain/riverbed_*.png` | Lennart Demes (ambientCG) | CC0-1.0 | https://ambientcg.com/view?id=Ground048 |
| Ultimate Animated Animal Pack — Wolf | `client/assets/models/creatures/wolf.glb` | Quaternius | CC0-1.0 | https://github.com/trebeljahr/quaternius-showcase (Quaternius CC0 Pack) |
| Farm Animal Pack — Pig (tinted as Wild Boar) | `client/assets/models/creatures/boar.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Fantasy RPG Props — Training Dummy | `client/assets/models/props/training_dummy.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Stylized Nature / Survival Pack — Tent | `client/assets/models/props/tent.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Survival Pack — Campfire | `client/assets/models/props/campfire.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Medieval Village Pack — Barrel | `client/assets/models/props/barrel.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Medieval Village Pack — Crate | `client/assets/models/props/crate.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Medieval Village Pack — Banner | `client/assets/models/props/banner.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Nature Pack — Wood Log | `client/assets/models/props/wood_log.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Medieval Village Pack — Dock | `client/assets/models/props/pond_dock.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Textured Fantasy Nature — Big Tree | `client/assets/models/nature/big_tree.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Textured Fantasy Nature — Big Tree 2 | `client/assets/models/nature/big_tree_2.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Textured Fantasy Nature — Tree | `client/assets/models/nature/tree.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Textured Fantasy Nature — Small Tree | `client/assets/models/nature/small_tree.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Textured Fantasy Nature — Big Bush | `client/assets/models/nature/big_bush.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Textured Fantasy Nature — Bush | `client/assets/models/nature/bush.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Textured Fantasy Nature — Flower | `client/assets/models/nature/flower.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Textured Fantasy Nature — Flower 2 | `client/assets/models/nature/flower_2.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Medieval Village Pack — Rock 1 | `client/assets/models/nature/rock_1.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Medieval Village Pack — Rock 2 | `client/assets/models/nature/rock_2.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |
| Medieval Village Pack — Rock 3 | `client/assets/models/nature/rock_3.glb` | Quaternius | CC0-1.0 | https://huggingface.co/datasets/codepawl/quaternius-glb |

### Path 1 — Painterly High-Fantasy World Art (Poly Haven & AmbientCG, CC0-1.0)
- **Poly Haven 1K PBR glTF Models (`client/assets/models/polyhaven/`):**
  - `fern_02` (forest fern undergrowth), `boulder_01` (mossy alpine boulders), `Lantern_01` (hanging brass trail lanterns), `wooden_crate_01` (weathered timber supply crates)
  - Source: [Poly Haven](https://polyhaven.com/models) — License: CC0-1.0 (Public Domain)
- **AmbientCG 1K PBR Material Sets (`client/assets/textures/terrain/` & `client/assets/textures/world/`):**
  - `PavingStones081` (weathered cobblestone camp plaza, Terrain3D layer 4), `Bark007` (conifer tree bark & heavy lodge timbers), `Wood051` (lodge plank siding & rope bridge decking), `RoofingTiles007` (mossy pitched lodge roof shingles)
  - Source: [AmbientCG](https://ambientcg.com/) — License: CC0-1.0 (Public Domain)
- **AmbientCG 1K PBR Character & Creature Material Sets (`client/assets/textures/characters/`):**
  - `Metal034` (brushed steel armor & gilded trim), `Leather027` (straps, belts & boots), `Fabric030` (woven mage/cleric robes & surcoats), `Fabric055` (triplanar timber wolf & wild boar fur grain)
  - Source: [AmbientCG](https://ambientcg.com/) — License: CC0-1.0 (Public Domain)
