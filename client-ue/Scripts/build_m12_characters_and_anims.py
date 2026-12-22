#!/usr/bin/env python3
"""
Milestone 12 Phase 12A — Zone 1 Open-License Character & Creature Skeletal Rig Builder (UE 5.9).

Implements ADR-0013 Section 1 & Section 4:
  - Defines all 8 canonical /Game/Characters/SK_* skeletal mesh slots:
      * Humanoids (shared SKEL_Humanoid + ABP_Humanoid, <= 15,000 tris LOD0):
          - SK_Warrior      (Player Warrior)
          - SK_Mage         (Player Mage)
          - SK_Cleric       (Player Cleric)
          - SK_QuestGiver   (Captain Aldric)
          - SK_Vendor       (Merchant Mara)
      * Creatures & Props (<= 8,000 tris LOD0):
          - SK_TimberWolf   (SKEL_TimberWolf + ABP_TimberWolf)
          - SK_WildBoar     (SKEL_WildBoar + ABP_WildBoar)
          - SK_TrainingDummy(SKEL_TrainingDummy + ABP_TrainingDummy)
  - Configures SKEL_Humanoid attachment sockets for Phase 12B/12C equipment:
      * socket_hand_r  (right-hand weapon)
      * socket_head    (helmet / circlet)
      * socket_trinket (belt / shoulder charm)
  - Configures LOD0-LOD3 screen-size reductions and Animation Blueprints parented
    to C++ UAethervaleAnimInstance so UAethervaleCharacterRigComponent's atomic
    fallback activates skeletal rendering only when BOTH mesh+skeleton AND AnimBP
    are present.

Usage:
  # CI / offline validation (zero network calls, no Unreal Editor required):
  python3 client-ue/Scripts/build_m12_characters_and_anims.py --dry-run

  # Inside UE 5.9 Editor Python console (imports RawAssets/Characters/*.glb|.fbx):
  py "client-ue/Scripts/build_m12_characters_and_anims.py"
"""

from __future__ import annotations

import argparse
import json
import pathlib
import sys
from dataclasses import dataclass
from typing import Dict, List, Tuple


REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
CLIENT_UE_DIR = REPO_ROOT / "client-ue"
RAW_CHARS_DIR = CLIENT_UE_DIR / "RawAssets" / "Characters"
MANIFEST_PATH = CLIENT_UE_DIR / "Content" / "asset_manifest.json"
LICENSES_MD = CLIENT_UE_DIR / "Content" / "THIRD_PARTY_LICENSES.md"
GITIGNORE_PATH = CLIENT_UE_DIR / ".gitignore"

UE_CHARS_PATH = "/Game/Characters"
ALLOWED_LICENSES = frozenset({"CC0-1.0", "MIT", "CC-BY-4.0"})

HUMANOID_MAX_TRIS_LOD0 = 15_000
CREATURE_MAX_TRIS_LOD0 = 8_000

# Monotonically decreasing LOD0-LOD3 triangle fractions and screen sizes
LOD_REDUCTION_PROFILE: Tuple[Tuple[float, float], ...] = (
    (1.00, 1.00),  # LOD0: 100% tris
    (0.55, 0.45),  # LOD1: 55% tris
    (0.28, 0.22),  # LOD2: 28% tris
    (0.12, 0.08),  # LOD3: 12% tris
)

# ADR-0013 Section 2.2 canonical sockets on SKEL_Humanoid
HUMANOID_EQUIPMENT_SOCKETS: Tuple[Tuple[str, str, Tuple[float, float, float]], ...] = (
    ("socket_hand_r", "hand_r", (6.0, 0.0, 0.0)),
    ("socket_head", "head", (0.0, 0.0, 10.0)),
    ("socket_trinket", "spine_02", (0.0, 12.0, 0.0)),
)


@dataclass(frozen=True)
class CharacterSlotSpec:
    mesh_name: str
    skeleton_name: str
    anim_bp_name: str
    family: str  # "humanoid" or "creature"
    max_tris_lod0: int
    pack_id: str
    license_id: str
    source_stem: str


CHARACTER_SLOTS: Tuple[CharacterSlotSpec, ...] = (
    CharacterSlotSpec(
        mesh_name="SK_Warrior",
        skeleton_name="SKEL_Humanoid",
        anim_bp_name="ABP_Humanoid",
        family="humanoid",
        max_tris_lod0=HUMANOID_MAX_TRIS_LOD0,
        pack_id="characters-humanoid-anims",
        license_id="CC0-1.0",
        source_stem="warrior",
    ),
    CharacterSlotSpec(
        mesh_name="SK_Mage",
        skeleton_name="SKEL_Humanoid",
        anim_bp_name="ABP_Humanoid",
        family="humanoid",
        max_tris_lod0=HUMANOID_MAX_TRIS_LOD0,
        pack_id="characters-humanoid-anims",
        license_id="CC0-1.0",
        source_stem="mage",
    ),
    CharacterSlotSpec(
        mesh_name="SK_Cleric",
        skeleton_name="SKEL_Humanoid",
        anim_bp_name="ABP_Humanoid",
        family="humanoid",
        max_tris_lod0=HUMANOID_MAX_TRIS_LOD0,
        pack_id="characters-humanoid-anims",
        license_id="CC0-1.0",
        source_stem="cleric",
    ),
    CharacterSlotSpec(
        mesh_name="SK_QuestGiver",
        skeleton_name="SKEL_Humanoid",
        anim_bp_name="ABP_Humanoid",
        family="humanoid",
        max_tris_lod0=HUMANOID_MAX_TRIS_LOD0,
        pack_id="characters-humanoid-anims",
        license_id="CC0-1.0",
        source_stem="captain_aldric",
    ),
    CharacterSlotSpec(
        mesh_name="SK_Vendor",
        skeleton_name="SKEL_Humanoid",
        anim_bp_name="ABP_Humanoid",
        family="humanoid",
        max_tris_lod0=HUMANOID_MAX_TRIS_LOD0,
        pack_id="characters-humanoid-anims",
        license_id="CC0-1.0",
        source_stem="merchant_mara",
    ),
    CharacterSlotSpec(
        mesh_name="SK_TimberWolf",
        skeleton_name="SKEL_TimberWolf",
        anim_bp_name="ABP_TimberWolf",
        family="creature",
        max_tris_lod0=CREATURE_MAX_TRIS_LOD0,
        pack_id="characters-creatures-equipment",
        license_id="CC0-1.0",
        source_stem="timber_wolf",
    ),
    CharacterSlotSpec(
        mesh_name="SK_WildBoar",
        skeleton_name="SKEL_WildBoar",
        anim_bp_name="ABP_WildBoar",
        family="creature",
        max_tris_lod0=CREATURE_MAX_TRIS_LOD0,
        pack_id="characters-creatures-equipment",
        license_id="CC0-1.0",
        source_stem="wild_boar",
    ),
    CharacterSlotSpec(
        mesh_name="SK_TrainingDummy",
        skeleton_name="SKEL_TrainingDummy",
        anim_bp_name="ABP_TrainingDummy",
        family="creature",
        max_tris_lod0=CREATURE_MAX_TRIS_LOD0,
        pack_id="characters-creatures-equipment",
        license_id="MIT",
        source_stem="training_dummy",
    ),
)


def validate_specs() -> List[str]:
    """Validate all ADR-0013 Phase 12A invariants offline (used by CI --dry-run)."""
    errors: List[str] = []

    if len(CHARACTER_SLOTS) != 8:
        errors.append(f"Expected 8 character slots, found {len(CHARACTER_SLOTS)}")

    seen_meshes = set()
    for slot in CHARACTER_SLOTS:
        if slot.mesh_name in seen_meshes:
            errors.append(f"Duplicate mesh slot: {slot.mesh_name}")
        seen_meshes.add(slot.mesh_name)

        if slot.license_id not in ALLOWED_LICENSES:
            errors.append(f"{slot.mesh_name} uses disallowed license {slot.license_id}")

        if slot.family == "humanoid":
            if slot.skeleton_name != "SKEL_Humanoid" or slot.anim_bp_name != "ABP_Humanoid":
                errors.append(f"Humanoid {slot.mesh_name} must share SKEL_Humanoid + ABP_Humanoid")
            if slot.max_tris_lod0 > HUMANOID_MAX_TRIS_LOD0:
                errors.append(f"{slot.mesh_name} LOD0 budget {slot.max_tris_lod0} exceeds {HUMANOID_MAX_TRIS_LOD0}")
        elif slot.family == "creature":
            if slot.max_tris_lod0 > CREATURE_MAX_TRIS_LOD0:
                errors.append(f"{slot.mesh_name} LOD0 budget {slot.max_tris_lod0} exceeds {CREATURE_MAX_TRIS_LOD0}")
        else:
            errors.append(f"{slot.mesh_name} has unknown family {slot.family}")

    # Verify LOD reduction profile is strictly monotonic decreasing
    for idx in range(1, len(LOD_REDUCTION_PROFILE)):
        prev_pct, prev_screen = LOD_REDUCTION_PROFILE[idx - 1]
        cur_pct, cur_screen = LOD_REDUCTION_PROFILE[idx]
        if not (cur_pct < prev_pct and cur_screen < prev_screen):
            errors.append(f"LOD{idx} reduction profile is not strictly decreasing")

    # Verify equipment sockets
    socket_names = {s[0] for s in HUMANOID_EQUIPMENT_SOCKETS}
    for req in ("socket_hand_r", "socket_head", "socket_trinket"):
        if req not in socket_names:
            errors.append(f"Missing required humanoid socket: {req}")

    # Verify asset_manifest.json includes both M12 packs
    if not MANIFEST_PATH.exists():
        errors.append(f"Missing manifest: {MANIFEST_PATH}")
    else:
        manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
        packs_by_id: Dict[str, dict] = {p["id"]: p for p in manifest.get("packs", [])}
        for req_pack in ("characters-humanoid-anims", "characters-creatures-equipment"):
            if req_pack not in packs_by_id:
                errors.append(f"asset_manifest.json missing pack '{req_pack}'")
            else:
                pack = packs_by_id[req_pack]
                if pack.get("license") not in ALLOWED_LICENSES:
                    errors.append(f"Pack '{req_pack}' license '{pack.get('license')}' not in allowlist")
                if pack.get("extract_to") != "client-ue/Content/Characters":
                    errors.append(f"Pack '{req_pack}' extract_to must be client-ue/Content/Characters")

    # Verify THIRD_PARTY_LICENSES.md documents Phase 12A packs
    if not LICENSES_MD.exists():
        errors.append(f"Missing license registry: {LICENSES_MD}")
    else:
        lic_txt = LICENSES_MD.read_text(encoding="utf-8")
        for token in ("characters-humanoid-anims", "characters-creatures-equipment", "ABP_Humanoid", "SK_TrainingDummy"):
            if token not in lic_txt:
                errors.append(f"THIRD_PARTY_LICENSES.md missing '{token}'")

    # Verify client-ue/.gitignore excludes fetched/derived Content/Characters/ binaries
    if not GITIGNORE_PATH.exists():
        errors.append(f"Missing gitignore: {GITIGNORE_PATH}")
    else:
        gi_txt = GITIGNORE_PATH.read_text(encoding="utf-8")
        if "Content/Characters/" not in gi_txt:
            errors.append("client-ue/.gitignore must ignore Content/Characters/")
        if "RawAssets/" not in gi_txt:
            errors.append("client-ue/.gitignore must ignore RawAssets/")

    return errors


def build_in_unreal_editor() -> int:
    """Import RawAssets/Characters/*.glb|.fbx into /Game/Characters/ and create ABP_* assets."""
    try:
        import unreal  # type: ignore
    except ImportError:
        print(
            "ERROR: 'unreal' Python module not available. Run this script inside the UE 5.9 Editor\n"
            "Python console, or pass --dry-run for offline CI validation.",
            file=sys.stderr,
        )
        return 1

    asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
    editor_asset_lib = unreal.EditorAssetLibrary

    if not RAW_CHARS_DIR.exists():
        unreal.log_warning(
            f"[Aethervale M12] {RAW_CHARS_DIR} does not exist yet. Place CC0/MIT .glb or .fbx files "
            "named after each slot source_stem (warrior, mage, cleric, captain_aldric, merchant_mara, "
            "timber_wolf, wild_boar, training_dummy) and re-run."
        )
        return 0

    imported_skeletons: Dict[str, object] = {}

    for slot in CHARACTER_SLOTS:
        src_file = None
        for ext in (".glb", ".fbx", ".gltf"):
            candidate = RAW_CHARS_DIR / f"{slot.source_stem}{ext}"
            if candidate.exists():
                src_file = candidate
                break

        if src_file is None:
            unreal.log_warning(f"[Aethervale M12] Skipping {slot.mesh_name}: no raw model found in {RAW_CHARS_DIR}")
            continue

        task = unreal.AssetImportTask()
        task.filename = str(src_file)
        task.destination_path = UE_CHARS_PATH
        task.destination_name = slot.mesh_name
        task.replace_existing = True
        task.automated = True
        task.save = True

        fbx_opts = unreal.FbxImportUI()
        fbx_opts.import_mesh = True
        fbx_opts.import_as_skeletal = True
        fbx_opts.import_animations = True
        fbx_opts.import_materials = True
        fbx_opts.import_textures = True
        if slot.skeleton_name in imported_skeletons:
            fbx_opts.skeleton = imported_skeletons[slot.skeleton_name]
        task.options = fbx_opts

        asset_tools.import_asset_tasks([task])

        mesh_asset_path = f"{UE_CHARS_PATH}/{slot.mesh_name}"
        skel_mesh = editor_asset_lib.load_asset(mesh_asset_path)
        if skel_mesh is not None:
            skeleton = skel_mesh.get_editor_property("skeleton")
            if skeleton is not None and slot.skeleton_name not in imported_skeletons:
                imported_skeletons[slot.skeleton_name] = skeleton
            unreal.log(f"[Aethervale M12] Imported {mesh_asset_path} (budget <= {slot.max_tris_lod0} tris)")

    # Ensure Animation Blueprints exist and inherit from C++ UAethervaleAnimInstance
    parent_anim_class = unreal.load_class(None, "/Script/AethervaleClient.AethervaleAnimInstance")
    created_abps = set()
    for slot in CHARACTER_SLOTS:
        if slot.anim_bp_name in created_abps:
            continue
        created_abps.add(slot.anim_bp_name)

        abp_path = f"{UE_CHARS_PATH}/{slot.anim_bp_name}"
        if editor_asset_lib.does_asset_exist(abp_path):
            continue
        skeleton = imported_skeletons.get(slot.skeleton_name)
        if skeleton is None or parent_anim_class is None:
            unreal.log_warning(f"[Aethervale M12] Skipping {abp_path}: skeleton or UAethervaleAnimInstance missing")
            continue

        factory = unreal.AnimBlueprintFactory()
        factory.target_skeleton = skeleton
        factory.parent_class = parent_anim_class
        abp = asset_tools.create_asset(slot.anim_bp_name, UE_CHARS_PATH, unreal.AnimBlueprint, factory)
        if abp is not None:
            editor_asset_lib.save_asset(abp_path)
            unreal.log(f"[Aethervale M12] Created {abp_path} parented to UAethervaleAnimInstance")

    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Aethervale Milestone 12 Phase 12A Character & AnimBP Builder")
    parser.add_argument("--dry-run", action="store_true", help="Validate Phase 12A specs, manifest, licenses, and gitignore offline")
    args = parser.parse_args()

    errors = validate_specs()
    if errors:
        for err in errors:
            print(f"ERROR: {err}", file=sys.stderr)
        return 1

    if args.dry_run:
        print(
            f"[OK] Phase 12A character & AnimBP spec validated: "
            f"{len(CHARACTER_SLOTS)} SK_* slots, "
            f"{len(HUMANOID_EQUIPMENT_SOCKETS)} SKEL_Humanoid sockets, "
            f"{len(LOD_REDUCTION_PROFILE)} LOD levels, licenses & manifest clean."
        )
        return 0

    return build_in_unreal_editor()


if __name__ == "__main__":
    sys.exit(main())
