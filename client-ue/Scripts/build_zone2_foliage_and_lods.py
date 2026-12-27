#!/usr/bin/env python3
"""
Milestone 14 Phase 14B — Zone 2 (Ashenwood Hollow) ProcThreeTree FBX -> UE 5.9 .uasset Importer.

Imports the 5 MIT-licensed 3-LOD FBX meshes unpacked by `python3 scripts/fetch_assets.py`
from `assets-zone2-v1` (`zone2-ashenwood-foliage-1.0.0.tar.gz`) into `/Game/Props/Zone2/SM_Z2_*`
so `AAethervaleZonePropsActor` renders the real ProcThreeTree Scots Pines, Subalpine Firs,
Western Sword Ferns, Columnar Basalt, and River Basalt instead of procedural fallback shapes.

Usage:
  # CI / offline validation (zero network calls, no Unreal Editor required):
  python3 client-ue/Scripts/build_zone2_foliage_and_lods.py --dry-run

  # Headless UE 5.9 Editor import on macOS / Windows / Linux (after `python3 scripts/fetch_assets.py`):
  "/Users/Shared/Epic Games/UE_5.9/Engine/Binaries/Mac/UnrealEditor-Cmd" \
    "$PWD/client-ue/Aethervale.uproject" \
    -ExecutePythonScript="$PWD/client-ue/Scripts/build_zone2_foliage_and_lods.py" \
    -unattended -nopause -nosplash -nosound
  # Do NOT pass -NullRHI: UE 5.9 MaterialEditingLibrary.recompile_material needs a renderer.
"""

from __future__ import annotations

import argparse
import json
import pathlib
import sys
from dataclasses import dataclass
from typing import Dict, Tuple


REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
CLIENT_UE_DIR = REPO_ROOT / "client-ue"
ZONE2_CONTENT_DIR = CLIENT_UE_DIR / "Content" / "Props" / "Zone2"
MANIFEST_PATH = CLIENT_UE_DIR / "Content" / "asset_manifest.json"
LICENSES_MD = CLIENT_UE_DIR / "Content" / "THIRD_PARTY_LICENSES.md"
GITIGNORE_PATH = CLIENT_UE_DIR / ".gitignore"

PACK_ID = "zone2-ashenwood-foliage"
UE_ZONE2_PATH = "/Game/Props/Zone2"
UE_ZONE2_MAT_PATH = "/Game/Props/Zone2/Materials"


@dataclass(frozen=True)
class Zone2SlotSpec:
    slot_name: str
    fbx_filename: str
    ue_asset_path: str
    category: str
    lod_percents: Tuple[float, float, float, float]
    two_sided_foliage: bool
    primary_rgb: Tuple[float, float, float]
    secondary_rgb: Tuple[float, float, float]
    roughness: float
    import_uniform_scale: float = 1.0
    nanite_enabled: bool = True


ZONE2_SLOTS: Tuple[Zone2SlotSpec, ...] = (
    Zone2SlotSpec(
        slot_name="SM_Z2_Pine_Scots",
        fbx_filename="SM_Z2_Pine_Scots.fbx",
        ue_asset_path="/Game/Props/Zone2/SM_Z2_Pine_Scots.SM_Z2_Pine_Scots",
        category="trees",
        lod_percents=(1.0, 0.50, 0.25, 0.10),
        two_sided_foliage=True,
        primary_rgb=(0.18, 0.12, 0.08),   # reddish-brown Scots pine bark
        secondary_rgb=(0.07, 0.20, 0.10), # deep northern conifer needles
        roughness=0.84,
    ),
    Zone2SlotSpec(
        slot_name="SM_Z2_Pine_Subalpine",
        fbx_filename="SM_Z2_Pine_Subalpine.fbx",
        ue_asset_path="/Game/Props/Zone2/SM_Z2_Pine_Subalpine.SM_Z2_Pine_Subalpine",
        category="trees",
        lod_percents=(1.0, 0.50, 0.25, 0.10),
        two_sided_foliage=True,
        primary_rgb=(0.15, 0.11, 0.09),   # weathered dark fir bark
        secondary_rgb=(0.06, 0.17, 0.11), # cool blue-green subalpine needles
        roughness=0.86,
    ),
    Zone2SlotSpec(
        slot_name="SM_Z2_Fern_Sword",
        fbx_filename="SM_Z2_Fern_Sword.fbx",
        ue_asset_path="/Game/Props/Zone2/SM_Z2_Fern_Sword.SM_Z2_Fern_Sword",
        category="shrubs",
        lod_percents=(1.0, 0.55, 0.28, 0.12),
        two_sided_foliage=True,
        primary_rgb=(0.10, 0.29, 0.11),   # lush mossy woodland sword fern
        secondary_rgb=(0.13, 0.34, 0.13),
        roughness=0.72,
    ),
    Zone2SlotSpec(
        slot_name="SM_Z2_Basalt_Columnar",
        fbx_filename="SM_Z2_Basalt_Columnar.fbx",
        ue_asset_path="/Game/Props/Zone2/SM_Z2_Basalt_Columnar.SM_Z2_Basalt_Columnar",
        category="boulders",
        lod_percents=(1.0, 0.55, 0.28, 0.12),
        two_sided_foliage=False,
        primary_rgb=(0.14, 0.16, 0.18),   # cool dark columnar basalt
        secondary_rgb=(0.16, 0.19, 0.20),
        roughness=0.78,
    ),
    Zone2SlotSpec(
        slot_name="SM_Z2_Basalt_River",
        fbx_filename="SM_Z2_Basalt_River.fbx",
        ue_asset_path="/Game/Props/Zone2/SM_Z2_Basalt_River.SM_Z2_Basalt_River",
        category="boulders",
        lod_percents=(1.0, 0.55, 0.28, 0.12),
        two_sided_foliage=False,
        primary_rgb=(0.17, 0.19, 0.21),   # wet slate river stone
        secondary_rgb=(0.19, 0.21, 0.22),
        roughness=0.62,
        # Raw FBX bounds are ~6.6x5.4x3.5 cm; scale 25x -> ~1.65x1.35x0.88 m metric river boulder.
        import_uniform_scale=25.0,
    ),
)


def run_dry_run() -> int:
    errors = []

    if not MANIFEST_PATH.exists():
        errors.append(f"Missing {MANIFEST_PATH}")
    else:
        manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
        packs = {p.get("id"): p for p in manifest.get("packs", [])}
        pack = packs.get(PACK_ID)
        if not pack:
            errors.append(f"Pack {PACK_ID!r} not found in {MANIFEST_PATH}")
        else:
            if pack.get("license") != "MIT":
                errors.append(f"Pack {PACK_ID!r} license must be MIT, got {pack.get('license')!r}")
            if pack.get("extract_to") != "client-ue/Content/Props/Zone2":
                errors.append(f"Pack {PACK_ID!r} extract_to mismatch: {pack.get('extract_to')!r}")
            if pack.get("local_builder") != "client-ue/Scripts/build_zone2_foliage_and_lods.py":
                errors.append(f"Pack {PACK_ID!r} local_builder mismatch: {pack.get('local_builder')!r}")

    for spec in ZONE2_SLOTS:
        if not spec.ue_asset_path.startswith(f"{UE_ZONE2_PATH}/SM_Z2_"):
            errors.append(f"Invalid UE path for {spec.slot_name}: {spec.ue_asset_path}")
        if not (spec.lod_percents[0] > spec.lod_percents[1] > spec.lod_percents[2] > spec.lod_percents[3] > 0.0):
            errors.append(f"Non-monotonic LOD percents for {spec.slot_name}: {spec.lod_percents}")
        if spec.import_uniform_scale <= 0.0:
            errors.append(f"Invalid import_uniform_scale for {spec.slot_name}: {spec.import_uniform_scale}")
        if not spec.nanite_enabled:
            errors.append(f"ADR-0016 requires nanite_enabled=True for Zone 2 mesh {spec.slot_name}")
        if spec.slot_name == "SM_Z2_Basalt_River" and spec.import_uniform_scale < 10.0:
            errors.append(f"SM_Z2_Basalt_River must normalize tiny FBX bounds (scale >= 10x), got {spec.import_uniform_scale}")

    if not LICENSES_MD.exists():
        errors.append(f"Missing {LICENSES_MD}")
    else:
        lic_text = LICENSES_MD.read_text(encoding="utf-8")
        if "ProcThreeTree" not in lic_text or "assets-zone2-v1" not in lic_text:
            errors.append(f"{LICENSES_MD} missing ProcThreeTree / assets-zone2-v1 entry")

    if not GITIGNORE_PATH.exists():
        errors.append(f"Missing {GITIGNORE_PATH}")
    else:
        gi_text = GITIGNORE_PATH.read_text(encoding="utf-8")
        if "Content/Props/" not in gi_text:
            errors.append(f"{GITIGNORE_PATH} must ignore Content/Props/")

    if errors:
        for err in errors:
            print(f"[ERROR] {err}", file=sys.stderr)
        return 1

    print(
        f"[OK] Zone 2 ProcThreeTree dry-run validated {len(ZONE2_SLOTS)} slots "
        f"({', '.join(s.slot_name for s in ZONE2_SLOTS)}), asset_manifest.json, "
        f"LOD0-LOD3 budgets, THIRD_PARTY_LICENSES.md, and .gitignore."
    )
    return 0


def _build_zone2_material(
    asset_tools,
    mat_name: str,
    rgb: Tuple[float, float, float],
    roughness: float,
    two_sided: bool,
):
    import unreal  # type: ignore

    mel = unreal.MaterialEditingLibrary
    mat_obj_path = f"{UE_ZONE2_MAT_PATH}/{mat_name}.{mat_name}"
    mat = unreal.load_asset(mat_obj_path)
    if not mat:
        mat = asset_tools.create_asset(mat_name, UE_ZONE2_MAT_PATH, unreal.Material, unreal.MaterialFactoryNew())

    mel.delete_all_material_expressions(mat)
    mat.set_editor_property("two_sided", bool(two_sided))

    base_col = mel.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -360, -80)
    base_col.set_editor_property("constant", unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))
    mel.connect_material_property(base_col, "", unreal.MaterialProperty.MP_BASE_COLOR)

    rough_node = mel.create_material_expression(mat, unreal.MaterialExpressionConstant, -360, 100)
    rough_node.set_editor_property("r", float(roughness))
    mel.connect_material_property(rough_node, "", unreal.MaterialProperty.MP_ROUGHNESS)

    spec_node = mel.create_material_expression(mat, unreal.MaterialExpressionConstant, -360, 190)
    spec_node.set_editor_property("r", 0.22 if two_sided else 0.35)
    mel.connect_material_property(spec_node, "", unreal.MaterialProperty.MP_SPECULAR)

    try:
        mel.recompile_material(mat)
    except RuntimeError as exc:
        message = str(exc).lower()
        if "no renderer" in message or "nullrhi" in message or "-nullrhi" in message:
            raise RuntimeError(
                f"Material recompile failed for {mat_name}: {exc}. "
                "UE 5.9 MaterialEditingLibrary.recompile_material requires a renderer; "
                "re-run UnrealEditor-Cmd without -NullRHI."
            ) from exc
        raise
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    return mat


def import_into_unreal(enable_nanite: bool = True) -> int:
    import unreal  # type: ignore

    missing = [s.fbx_filename for s in ZONE2_SLOTS if not (ZONE2_CONTENT_DIR / s.fbx_filename).exists()]
    if missing:
        raise RuntimeError(
            f"Missing Zone 2 FBX files in {ZONE2_CONTENT_DIR}: {missing}. "
            f"Run `python3 scripts/fetch_assets.py` first."
        )

    asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
    mesh_editor = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)

    imported_count = 0
    for spec in ZONE2_SLOTS:
        src_fbx = ZONE2_CONTENT_DIR / spec.fbx_filename
        task = unreal.AssetImportTask()
        task.filename = str(src_fbx)
        task.destination_path = UE_ZONE2_PATH
        task.destination_name = spec.slot_name
        task.replace_existing = True
        task.automated = True
        task.save = True

        fbx_opts = unreal.FbxImportUI()
        fbx_opts.import_mesh = True
        fbx_opts.import_as_skeletal = False
        fbx_opts.import_materials = False
        fbx_opts.import_textures = False
        fbx_opts.static_mesh_import_data.combine_meshes = True
        fbx_opts.static_mesh_import_data.generate_lightmap_u_vs = True
        fbx_opts.static_mesh_import_data.import_uniform_scale = float(spec.import_uniform_scale)
        task.options = fbx_opts

        asset_tools.import_asset_tasks([task])

        mesh = unreal.EditorAssetLibrary.load_asset(f"{UE_ZONE2_PATH}/{spec.slot_name}")
        if not isinstance(mesh, unreal.StaticMesh):
            raise RuntimeError(f"Failed to import StaticMesh for {spec.slot_name} from {src_fbx}")

        # Configure LOD0-LOD3 reduction settings (ADR-0012 Section 2.2)
        lod_options = unreal.StaticMeshReductionOptions()
        lod_options.auto_compute_lod_screen_size = True
        reduction_list = []
        for idx, pct in enumerate(spec.lod_percents):
            setting = unreal.StaticMeshReductionSettings()
            setting.percent_triangles = float(pct)
            setting.screen_size = [1.0, 0.45, 0.20, 0.08][idx]
            reduction_list.append(setting)
        lod_options.reduction_settings = reduction_list
        mesh_editor.set_lods(mesh, lod_options)

        # ADR-0016 Phase 15A: enable Nanite on Zone 2 forest meshes by default (Metal SM6 + zero VSM overflow)
        nanite_settings = mesh.get_editor_property("nanite_settings")
        nanite_settings.enabled = bool(enable_nanite and spec.nanite_enabled)
        if hasattr(nanite_settings, "preserve_area"):
            nanite_settings.preserve_area = bool(spec.two_sided_foliage)
        mesh.set_editor_property("nanite_settings", nanite_settings)

        # Bind clean PBR materials (trunk/bark vs foliage needles on multi-material trees)
        primary_mat = _build_zone2_material(
            asset_tools,
            f"M_Z2_{spec.slot_name}_Primary",
            spec.primary_rgb,
            spec.roughness,
            two_sided=(spec.category == "shrubs"),
        )
        secondary_mat = _build_zone2_material(
            asset_tools,
            f"M_Z2_{spec.slot_name}_Secondary",
            spec.secondary_rgb,
            spec.roughness,
            two_sided=spec.two_sided_foliage,
        )

        static_mats = list(mesh.get_editor_property("static_materials"))
        if not static_mats:
            mesh.set_material(0, primary_mat)
        else:
            for slot_idx, smat in enumerate(static_mats):
                slot_label = str(smat.material_slot_name).lower()
                is_foliage = any(k in slot_label for k in ("leaf", "leaves", "needle", "foliage", "frond", "canopy"))
                if is_foliage or (spec.category == "trees" and slot_idx > 0):
                    mesh.set_material(slot_idx, secondary_mat)
                else:
                    mesh.set_material(slot_idx, primary_mat)

        unreal.EditorAssetLibrary.save_loaded_asset(mesh)
        imported_count += 1
        print(f"[OK] Imported {UE_ZONE2_PATH}/{spec.slot_name} (slots={max(1, len(static_mats))})")

    print(f"[OK] Imported all {imported_count} Zone 2 ProcThreeTree StaticMeshes into {UE_ZONE2_PATH}.")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Zone 2 ProcThreeTree FBX -> UE 5.9 .uasset importer")
    parser.add_argument("--dry-run", action="store_true", help="Offline CI validation without Unreal Editor")
    parser.add_argument("--disable-nanite", action="store_true", help="Fallback: import without Nanite enabled")
    args = parser.parse_args(argv)

    if args.dry_run:
        return run_dry_run()

    return import_into_unreal(enable_nanite=not args.disable_nanite)


if __name__ == "__main__":
    raise SystemExit(main())
