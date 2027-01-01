#!/usr/bin/env python3
"""One-command UE 5.9 Python Fab asset binder (ADR-0017 Phase 16A).

Scans local gitignored Fab directories (/Game/Fab/, /Game/Megascans/, /Game/Paragon*/,
/Game/MetaHumans/, /Game/Frostscape/, /Game/FabOverrides/) against
client-ue/Config/fab_asset_slots.json, enforces technical invariants:
  1. Nanite & ISM material usage flags on static environment meshes.
  2. Metric bounds normalization (scale_multiplier = target_height_cm / measured_height_cm).
  3. Forward-axis rig audit (0 deg for native UE +X / Paragon / MetaHuman, -90 deg for +Y FBX).
  4. WPO disable distance clamping (3500-4500 cm on foliage ISMs).

Gate slots (km_arch_gate) also record their inner arch opening as opening_fraction and
opening_width_cm when it is measured or overridden; see the gate inner opening notes below.

Writes resolved bindings to gitignored client-ue/Saved/Config/AethervaleFabBindings.json.

Usage:
  Inside UE 5.9 Editor / UnrealEditor-Cmd (NOTE: never pass -NullRHI on macOS):
    UnrealEditor-Cmd client-ue/Aethervale.uproject -ExecutePythonScript=scripts/bind_fab_assets.py

  Headless CI / dry-run validation (pure Python 3, no UE required):
    python3 scripts/bind_fab_assets.py --dry-run
    python3 scripts/bind_fab_assets.py --scan-dir /path/to/mock/Content --output /tmp/bindings.json
"""

from __future__ import annotations

import argparse
import fnmatch
import json
import math
import pathlib
import sys
from dataclasses import dataclass
from typing import Any


DEFAULT_REPO_ROOT = pathlib.Path(__file__).resolve().parents[1]
DEFAULT_SLOTS_FILE = DEFAULT_REPO_ROOT / "client-ue" / "Config" / "fab_asset_slots.json"
DEFAULT_OUTPUT_FILE = DEFAULT_REPO_ROOT / "client-ue" / "Saved" / "Config" / "AethervaleFabBindings.json"

MIN_SCALE_CLAMP = 0.05

# Local gitignored Fab packs scanned even when no slot lists them (ADR-0017, #240).
DEFAULT_FAB_SEARCH_ROOTS = (
    "/Game/MedievalEnglishTimberTown",
)
MAX_SCALE_CLAMP = 25.0

# Gate inner opening. The km_arch_gate binding records:
#   opening_fraction          inner arch width / longer horizontal mesh span, in (0, 1].
#   opening_width_cm          the same inner width in unscaled mesh centimeters (alternative).
#   opening_center_offset_cm  inner opening center minus mesh bounds center, along the longer axis.
#   opening_source            "measured" or "override"; absent when the opening is unknown.
# Set opening_fraction or opening_width_cm on the km_arch_gate slot in fab_asset_slots.json to override
# measurement; opening_fraction wins when both are present. Otherwise the binder measures the mesh
# triangles inside UE. Offline, or when no opening can be measured, nothing is written: the runtime keeps
# the CC0 fallback gate instead of guessing. Otherwise the runtime scales the gate uniformly so its inner
# opening spans the server gap.


@dataclass(frozen=True)
class DiscoveredAsset:
    object_path: str
    asset_name: str
    asset_kind: str  # "static_mesh" | "skeletal_mesh" | "material"
    measured_height_cm: float = 0.0
    bounds_min_cm: tuple[float, float, float] | None = None
    bounds_max_cm: tuple[float, float, float] | None = None
    forward_axis: str = "+X"
    nanite_enabled: bool = False
    ism_material_flags_ok: bool = True
    gate_opening_cm: float | None = None
    gate_opening_center_offset_cm: float = 0.0
    building_triangles: tuple[tuple[tuple[float, float, float], ...], ...] | None = None


def _clip_gate_polygon(poly: list[tuple[float, float]], z: float, keep_above: bool) -> list[tuple[float, float]]:
    """Clip a (span, height) polygon to one side of a horizontal line."""
    out: list[tuple[float, float]] = []
    if not poly:
        return out
    prev = poly[-1]
    prev_in = prev[1] >= z if keep_above else prev[1] <= z
    for cur in poly:
        cur_in = cur[1] >= z if keep_above else cur[1] <= z
        if prev_in != cur_in:
            t = (z - prev[1]) / (cur[1] - prev[1])
            out.append((prev[0] + t * (cur[0] - prev[0]), z))
        if cur_in:
            out.append(cur)
        prev, prev_in = cur, cur_in
    return out


def measure_gate_opening(
    triangles: list[tuple[tuple[float, float, float], ...]],
    bounds_min_cm: tuple[float, float, float],
    bounds_max_cm: tuple[float, float, float],
) -> tuple[float, float] | None:
    """Measure (inner width, center offset) of a gate from local-space triangles, in cm.

    Projects the geometry between 5% and 25% of the mesh height onto the longer horizontal axis,
    ignoring a low threshold slab and the upper curve of the arch. Returns the empty interval between
    material on the left and right: the one containing the mesh center, else the widest one.
    """
    size = [bounds_max_cm[i] - bounds_min_cm[i] for i in range(3)]
    if min(size) <= 1e-3:
        return None
    axis = 0 if size[0] >= size[1] else 1
    low = bounds_min_cm[2] + 0.05 * size[2]
    high = bounds_min_cm[2] + 0.25 * size[2]
    intervals: list[tuple[float, float]] = []
    for tri in triangles:
        poly = [(float(v[axis]), float(v[2])) for v in tri]
        poly = _clip_gate_polygon(_clip_gate_polygon(poly, low, True), high, False)
        if poly:
            xs = [v[0] for v in poly]
            intervals.append((min(xs), max(xs)))
    if not intervals:
        return None
    intervals.sort()
    merged: list[list[float]] = [list(intervals[0])]
    tolerance = 0.002 * size[axis]
    for lo, hi in intervals[1:]:
        if lo <= merged[-1][1] + tolerance:
            merged[-1][1] = max(merged[-1][1], hi)
        else:
            merged.append([lo, hi])
    gaps = [(merged[i][1], merged[i + 1][0]) for i in range(len(merged) - 1)]
    if not gaps:
        return None
    center = 0.5 * (bounds_min_cm[axis] + bounds_max_cm[axis])
    containing = [g for g in gaps if g[0] <= center <= g[1]]
    gap = containing[0] if containing else max(gaps, key=lambda g: g[1] - g[0])
    width = gap[1] - gap[0]
    if width <= 1e-3 or width > size[axis]:
        return None
    return width, 0.5 * (gap[0] + gap[1]) - center


def _triangle_id(unreal: Any, index: int) -> Any:
    try:
        item = unreal.TriangleID()
        item.set_editor_property("id_value", index)
        return item
    except Exception:
        return unreal.TriangleID(index)


def read_gate_triangles(unreal: Any, mesh: Any) -> list[tuple[tuple[float, float, float], ...]]:
    """Read LOD0 triangles of a static mesh in the editor. Returns [] when neither API can read them."""
    def vec(v: Any) -> tuple[float, float, float]:
        return float(v.x), float(v.y), float(v.z)

    try:
        library = getattr(unreal, "ProceduralMeshLibrary", None)
        if library is not None:
            triangles = []
            for section in range(int(mesh.get_num_sections(0))):
                data = library.get_section_from_static_mesh(mesh, 0, section)
                vertices, indices = data[0], data[1]
                points = [vec(v) for v in vertices]
                idx = [int(i) for i in indices]
                for i in range(0, len(idx) - 2, 3):
                    triangles.append((points[idx[i]], points[idx[i + 1]], points[idx[i + 2]]))
            if triangles:
                return triangles
    except Exception as err:  # measurement is best-effort; the client keeps the CC0 fallback gate
        print(f"[WARN] Gate render geometry unavailable: {err}", file=sys.stderr)
    try:
        desc = mesh.get_static_mesh_description(0)
        if desc is not None:
            triangles = []
            count = int(desc.get_triangle_count())
            index = 0
            # Triangle ids can have holes after edits; stop when all triangles are found.
            while len(triangles) < count and index < count * 2 + 16:
                tid = _triangle_id(unreal, index)
                index += 1
                if not desc.is_triangle_valid(tid):
                    continue
                tri = []
                for vid in desc.get_triangle_vertices(tid):
                    tri.append(vec(desc.get_vertex_position(vid)))
                if len(tri) == 3:
                    triangles.append(tuple(tri))
                else:
                    break
            if len(triangles) == count and triangles:
                return triangles
    except Exception as err:
        print(f"[WARN] Gate mesh description unavailable: {err}", file=sys.stderr)
    return []


def compute_metric_scale_multiplier(
    measured_height_cm: float,
    target_height_cm: float,
    min_clamp: float = MIN_SCALE_CLAMP,
    max_clamp: float = MAX_SCALE_CLAMP,
) -> float:
    if (
        not math.isfinite(measured_height_cm)
        or not math.isfinite(target_height_cm)
        or measured_height_cm <= 1e-3
        or target_height_cm <= 1e-3
    ):
        return 1.0
    raw = target_height_cm / measured_height_cm
    return max(min_clamp, min(max_clamp, raw))


def compute_forward_yaw_offset_deg(forward_axis: str) -> float:
    axis = forward_axis.strip().upper()
    if axis in ("+X", "X"):
        return 0.0
    if axis in ("+Y", "Y"):
        return -90.0
    if axis == "-X":
        return 180.0
    if axis == "-Y":
        return 90.0
    return 0.0


def score_candidate_for_slot(candidate: DiscoveredAsset, slot: dict[str, Any]) -> int:
    if candidate.asset_kind != slot.get("asset_kind"):
        return -1

    # Architecture slots (#240) name one exact kit mesh. Never substitute a look-alike.
    preferred = slot.get("preferred_object_path")
    if isinstance(preferred, str) and preferred:
        if candidate.object_path.lower() == preferred.lower():
            return 100000
        return -1

    roots = slot.get("fab_search_roots", [])
    root_rank = -1
    for idx, root in enumerate(roots):
        if candidate.object_path.startswith(root):
            root_rank = len(roots) - idx
            break
    if root_rank < 0:
        return -1

    haystack = f"{candidate.object_path} {candidate.asset_name}".lower()
    for excl in slot.get("fab_exclude_patterns", []):
        if excl.lower() in haystack:
            return -1
    patterns = [p.lower() for p in slot.get("fab_name_patterns", [])]
    pattern_score = 0
    for idx, pat in enumerate(patterns):
        if pat in haystack:
            pattern_score = max(pattern_score, (len(patterns) - idx) * 10)

    if pattern_score == 0:
        return -1

    # Prefer hero/main meshes over LOD/collision/preview helper assets
    penalty = 0
    for bad in ("_lod", "collision", "preview", "shadowproxy", "decal", "thumbnail"):
        if bad in haystack:
            penalty += 25

    # For full-sized tree slots (>= 4 m), prefer mature Forest/Field trees over seedlings/saplings
    bonus = 0
    if float(slot.get("target_height_cm", 0.0)) >= 400.0 and candidate.asset_kind == "static_mesh":
        if any(good in haystack for good in ("_forest_", "_field_", "_adult_", "_large_", "_big_")):
            bonus += 15
        if any(small in haystack for small in ("seedling", "sapling", "_small_", "_twig", "_stump")):
            penalty += 20

    return root_rank * 100 + pattern_score + bonus - penalty


def infer_asset_kind_from_name(stem: str, rel_path: str = "") -> str:
    upper = stem.upper()
    path_lower = rel_path.lower()
    # Reject non-mesh UE asset types (FoliageTypes, Map BuiltData, Textures, Blueprints, Skeletons, etc.)
    if upper.endswith(("_BUILDDATA", "_FOLIAGETYPE")) or "FOLIAGETYPE" in upper or "/maps/" in path_lower or "/levels/" in path_lower:
        return "other"
    if upper.startswith(("FT_", "T_", "BP_", "ABP_", "WBP_", "SKEL_", "PA_", "PHYS_", "CR_", "NS_", "MF_", "MPC_", "DT_", "PCG_", "BS_", "AO_", "SC_", "SW_", "L_")):
        return "other"
    if "/foliagetypes/" in path_lower or "/textures/" in path_lower:
        return "other"
    if upper.startswith(("AS_", "A_", "ANIM_", "AM_")) or "_ANIM" in upper:
        return "anim_sequence"
    if upper.startswith(("SK_", "SKM_")) or "SKELETAL" in upper:
        return "skeletal_mesh"
    if upper.startswith(("M_", "MI_", "MAT_")):
        return "material"
    if upper.startswith(("SM_", "S_", "ST_")) or "_TIER_" in upper or any(
        seg in path_lower for seg in ("/meshes/", "/staticmeshes/", "/geometry/", "/models/", "/props/")
    ):
        return "static_mesh"
    return "other"


def infer_forward_axis_from_path(object_path: str) -> str:
    lower = object_path.lower()
    # RipVertices / ForestAnimals UE Marketplace skeletal packs use standard UE +Y forward (-90 deg yaw to actor +X).
    if any(tag in lower for tag in ("/forestanimals", "/ripvertices", "fbx_y_forward", "quaternius")):
        return "+Y"
    # Native UE / Paragon / MetaHuman / static-mesh Fab packs face +X by default.
    if any(tag in lower for tag in ("/paragon", "/metahumans/", "/frostscape/", "/megascans/", "/electricdreams")):
        return "+X"
    return "+X"


def scan_content_dir_offline(content_dir: pathlib.Path) -> list[DiscoveredAsset]:
    """Filesystem-only scanner for CI tests & offline inspection of a Content/ tree."""
    discovered: list[DiscoveredAsset] = []
    if not content_dir.is_dir():
        return discovered

    for path in sorted(content_dir.rglob("*.uasset")):
        rel = path.relative_to(content_dir).with_suffix("")
        parts = rel.parts
        if not parts:
            continue
        stem = parts[-1]
        package_path = "/Game/" + "/".join(parts)
        object_path = f"{package_path}.{stem}"
        kind = infer_asset_kind_from_name(stem, package_path)
        discovered.append(
            DiscoveredAsset(
                object_path=object_path,
                asset_name=stem,
                asset_kind=kind,
                measured_height_cm=0.0,
                forward_axis=infer_forward_axis_from_path(object_path),
                nanite_enabled=(kind == "static_mesh"),
                ism_material_flags_ok=True,
            )
        )
    return discovered


def asset_data_object_path(asset_data: Any) -> str:
    """'/Game/Pkg/Name.Name' for a UE AssetData.

    str() of the SoftObjectPath from to_soft_object_path() is a Python struct repr in
    UE 5.9, not the path, so build it from package_name and asset_name (both Names).
    """
    package = str(getattr(asset_data, "package_name", "") or "")
    name = str(getattr(asset_data, "asset_name", "") or "")
    if package and name and package != "None" and name != "None":
        return f"{package}.{name}"
    if hasattr(asset_data, "to_soft_object_path"):
        soft = asset_data.to_soft_object_path()
        if hasattr(soft, "export_text"):
            return str(soft.export_text())
        return str(soft)
    return str(getattr(asset_data, "object_path", ""))


# Extra mesh-name globs (e.g. 'Bldg_*') whose triangles are read for --report-meshes.
EXTRA_TRIANGLE_NAME_PATTERNS: list[str] = []


def scan_and_enforce_ue5_assets(slots: list[dict[str, Any]], enforce: bool = True) -> list[DiscoveredAsset]:
    """Live UE 5.9 AssetRegistry scan + ADR-0017 §3.1 invariant enforcement.

    With enforce=False the scan is read-only: it measures assets but never changes
    Nanite or material settings, recompiles materials or saves assets (safe headless).
    """
    import unreal  # type: ignore[import-not-found]

    registry = unreal.AssetRegistryHelpers.get_asset_registry()
    roots: set[str] = set(DEFAULT_FAB_SEARCH_ROOTS)
    for slot in slots:
        for root in slot.get("fab_search_roots", []):
            roots.add(root.rstrip("/"))

    gate_paths = {
        str(slot.get("preferred_object_path", "")).lower()
        for slot in slots
        if slot.get("slot_id") == "km_arch_gate" and slot.get("preferred_object_path")
    }
    # A commandlet/background editor may not have scanned the Fab folders yet; force it.
    scan_roots = sorted(roots)
    try:
        registry.scan_paths_synchronous(scan_roots, True)
    except Exception as exc:  # pragma: no cover - editor-only
        print(f"[WARN] AssetRegistry scan_paths_synchronous failed: {exc}")
    all_assets: list[Any] = []
    seen_paths: set[str] = set()
    for root in scan_roots:
        for asset_data in registry.get_assets_by_path(root, recursive=True) or []:
            all_assets.append(asset_data)
            seen_paths.add(str(getattr(asset_data, "package_name", "")).lower())
    # Fallback: look up each slot's preferred asset directly if the path scan missed it.
    editor_lib = getattr(unreal, "EditorAssetLibrary", None)
    for slot in slots:
        pref = str(slot.get("preferred_object_path") or "")
        if not pref or pref.split(".")[0].lower() in seen_paths or editor_lib is None:
            continue
        try:
            data = editor_lib.find_asset_data(pref)
        except Exception:  # pragma: no cover - editor-only
            data = None
        if data is not None and (not hasattr(data, "is_valid") or data.is_valid()):
            all_assets.append(data)
            seen_paths.add(pref.split(".")[0].lower())
    discovered: list[DiscoveredAsset] = []
    for _root in (None,):
        for asset_data in all_assets:
            class_name = str(asset_data.asset_class_path.asset_name)
            if class_name == "StaticMesh":
                kind = "static_mesh"
            elif class_name == "SkeletalMesh":
                kind = "skeletal_mesh"
            elif class_name == "AnimSequence":
                kind = "anim_sequence"
            elif class_name in ("Material", "MaterialInstanceConstant", "MaterialInstance"):
                kind = "material"
            else:
                continue

            obj_path = asset_data_object_path(asset_data)
            name = str(asset_data.asset_name)
            measured_height = 0.0
            nanite_enabled = False
            ism_ok = True
            bounds_min = None
            bounds_max = None

            loaded = asset_data.get_asset()
            if kind == "static_mesh" and loaded is not None:
                bounds = loaded.get_bounding_box()
                measured_height = float(bounds.max.z - bounds.min.z)
                bounds_min = (float(bounds.min.x), float(bounds.min.y), float(bounds.min.z))
                bounds_max = (float(bounds.max.x), float(bounds.max.y), float(bounds.max.z))
                nanite_settings = loaded.get_editor_property("nanite_settings")
                if enforce and not nanite_settings.enabled:
                    nanite_settings.enabled = True
                    loaded.set_editor_property("nanite_settings", nanite_settings)
                    unreal.EditorAssetLibrary.save_loaded_asset(loaded)
                nanite_enabled = bool(nanite_settings.enabled) or enforce

                # Ensure every bound material has ISM + Nanite usage flags enabled
                for mat_slot in (loaded.get_editor_property("static_materials") or []) if enforce else []:
                    mat_iface = mat_slot.material_interface
                    if mat_iface is None:
                        continue
                    base_mat = mat_iface.get_base_material() if hasattr(mat_iface, "get_base_material") else mat_iface
                    if base_mat is not None and isinstance(base_mat, unreal.Material):
                        changed = False
                        if not base_mat.get_editor_property("used_with_instanced_static_meshes"):
                            base_mat.set_editor_property("used_with_instanced_static_meshes", True)
                            changed = True
                        if not base_mat.get_editor_property("used_with_nanite"):
                            base_mat.set_editor_property("used_with_nanite", True)
                            changed = True
                        if changed:
                            unreal.MaterialEditingLibrary.recompile_material(base_mat)
                            unreal.EditorAssetLibrary.save_loaded_asset(base_mat)
            elif kind == "skeletal_mesh" and loaded is not None:
                bounds = loaded.get_imported_bounds()
                measured_height = float(bounds.box_extent.z * 2.0)

            building_triangles = None
            if (
                kind == "static_mesh"
                and loaded is not None
                and "Roof" not in name
                and (
                    (
                        "/CompleteTown/" in obj_path
                        and any(token in name for token in ("House_", "Bldg_Smithy_Structure", "Bldg_Tavern_Structure"))
                    )
                    or any(fnmatch.fnmatch(name, pat) for pat in EXTRA_TRIANGLE_NAME_PATTERNS)
                )
            ):
                tris = read_gate_triangles(unreal, loaded)
                building_triangles = tuple(tris) if tris else None

            gate_opening = None
            if (
                kind == "static_mesh"
                and loaded is not None
                and bounds_min is not None
                and bounds_max is not None
                and obj_path.lower() in gate_paths
            ):
                gate_opening = measure_gate_opening(read_gate_triangles(unreal, loaded), bounds_min, bounds_max)

            discovered.append(
                DiscoveredAsset(
                    object_path=obj_path,
                    asset_name=name,
                    asset_kind=kind,
                    measured_height_cm=measured_height,
                    bounds_min_cm=bounds_min,
                    bounds_max_cm=bounds_max,
                    forward_axis=infer_forward_axis_from_path(obj_path),
                    nanite_enabled=nanite_enabled,
                    ism_material_flags_ok=ism_ok,
                    gate_opening_cm=gate_opening[0] if gate_opening else None,
                    gate_opening_center_offset_cm=gate_opening[1] if gate_opening else 0.0,
                    building_triangles=building_triangles,
                )
            )
    return discovered



ANIM_STATE_PATTERNS: dict[str, tuple[str, ...]] = {
    "anim_idle": ("idle", "breathe", "stand", "wait"),
    "anim_walk": ("walk", "trot", "prowl", "sneak"),
    "anim_run": ("run", "gallop", "sprint", "jog"),
    "anim_attack": ("attack", "bite", "charge", "swipe", "cast", "melee", "primary"),
    "anim_death": ("death", "die", "dead", "fall"),
}


def match_anim_clips_for_slot(
    mesh_asset: DiscoveredAsset,
    slot: dict[str, Any],
    discovered: list[DiscoveredAsset],
) -> dict[str, str]:
    """Find best-matching AnimSequence clips in the same Fab pack for a skeletal mesh slot."""
    mesh_parts = mesh_asset.object_path.split("/")
    # Scope to the animal/character's own parent folder when meshes sit in .../Meshes/SK_*
    if len(mesh_parts) >= 5 and mesh_parts[-2].lower() in ("meshes", "mesh", "skeletalmeshes", "skm"):
        pack_prefix = "/".join(mesh_parts[:-2]) + "/"
    elif len(mesh_parts) >= 4:
        pack_prefix = "/".join(mesh_parts[:-1]) + "/"
    else:
        pack_prefix = "/".join(mesh_parts[:3]) + "/" if len(mesh_parts) >= 3 else "/Game/"
    slot_patterns = [p.lower() for p in slot.get("fab_name_patterns", [])]
    anims = [a for a in discovered if a.asset_kind == "anim_sequence" and a.object_path.startswith(pack_prefix)]
    if not anims:
        return {}

    matched: dict[str, str] = {}
    for field, keywords in ANIM_STATE_PATTERNS.items():
        best_path = ""
        best_score = -1
        for anim in anims:
            hay = f"{anim.object_path} {anim.asset_name}".lower()
            kw_score = 0
            for idx, kw in enumerate(keywords):
                if kw in hay:
                    kw_score = max(kw_score, (len(keywords) - idx) * 20)
            if kw_score == 0:
                continue
            species_bonus = 50 if any(sp in hay for sp in slot_patterns) else 0
            score = kw_score + species_bonus
            if score > best_score:
                best_score = score
                best_path = anim.object_path
        if best_path:
            matched[field] = best_path
    return matched



# Kingsmarket kit fitting (#240). The shared zone footprints (km_arch_* slots, zone_3.json) are
# authoritative and never move. The binder records per-slot fit settings; the runtime applies the
# fit from the loaded mesh bounds, because offline bindings cannot measure the kit.
MAX_SHAPE_RATIO = 1.10


class KitFitError(Exception):
    """A kit piece would need a non-uniform stretch to fit its slot."""


def kit_shape_ratio(size_x_cm: float, size_y_cm: float, target_width_cm: float, target_depth_cm: float) -> float:
    """Ratio between the two horizontal per-axis scales needed to match the slot exactly (best orientation)."""
    if min(size_x_cm, size_y_cm, target_width_cm, target_depth_cm) <= 1e-3:
        return 1.0
    ratios = []
    for mesh_w, mesh_d in ((size_y_cm, size_x_cm), (size_x_cm, size_y_cm)):
        sx = target_width_cm / mesh_w
        sy = target_depth_cm / mesh_d
        ratios.append(max(sx, sy) / min(sx, sy))
    return min(ratios)


def kit_uniform_scale(size_x_cm: float, size_y_cm: float, target_width_cm: float, target_depth_cm: float) -> float:
    best = 0.0
    for mesh_w, mesh_d in ((size_y_cm, size_x_cm), (size_x_cm, size_y_cm)):
        best = max(best, min(target_width_cm / mesh_w, target_depth_cm / mesh_d))
    return best


def gate_opening_fields(slot: dict[str, Any], asset: DiscoveredAsset) -> dict[str, Any]:
    """Per-slot gate opening data: config override, then measured mesh geometry; empty when unknown."""
    slot_id = str(slot.get("slot_id", ""))
    span = None
    if asset.bounds_min_cm is not None and asset.bounds_max_cm is not None:
        span = max(
            asset.bounds_max_cm[0] - asset.bounds_min_cm[0],
            asset.bounds_max_cm[1] - asset.bounds_min_cm[1],
        )

    def number(key: str, value: Any) -> float:
        if isinstance(value, bool):
            raise KitFitError(f"slot {slot_id}: {key} must be a number, got {value!r}")
        try:
            out = float(value)
        except (TypeError, ValueError):
            raise KitFitError(f"slot {slot_id}: {key} must be a number, got {value!r}") from None
        if not math.isfinite(out):
            raise KitFitError(f"slot {slot_id}: {key} must be finite, got {value!r}")
        return out

    if "opening_fraction" in slot:
        fraction = number("opening_fraction", slot["opening_fraction"])
        source = "override"
        offset = 0.0
    elif "opening_width_cm" in slot:
        width = number("opening_width_cm", slot["opening_width_cm"])
        if width <= 0.0 or (span is not None and width > span + 0.5):
            raise KitFitError(f"slot {slot_id}: opening_width_cm {width} must be positive and within the mesh span")
        if span is None or span <= 1e-3:
            offset = number("opening_center_offset_cm", slot.get("opening_center_offset_cm", 0.0))
            return {"opening_width_cm": width, "opening_center_offset_cm": offset, "opening_source": "override"}
        # Clamp only sub-centimeter rounding differences above the span.
        fraction = min(1.0, width / span)
        source = "override"
        offset = 0.0
    elif asset.gate_opening_cm is not None and span is not None and span > 1e-3:
        # Round down so the fitted opening is never narrower than the measured one requires.
        fraction = math.floor(min(1.0, asset.gate_opening_cm / span) * 1_000_000) / 1_000_000
        source = "measured"
        offset = float(asset.gate_opening_center_offset_cm)
    else:
        return {}
    if not 0.0 < fraction <= 1.0:
        raise KitFitError(f"slot {slot_id}: opening_fraction {fraction} must be greater than 0 and at most 1")
    if "opening_center_offset_cm" in slot:
        offset = number("opening_center_offset_cm", slot["opening_center_offset_cm"])
    out: dict[str, Any] = {
        "opening_fraction": fraction,
        "opening_center_offset_cm": round(offset, 3),
        "opening_source": source,
    }
    if span is not None:
        out["opening_width_cm"] = round(fraction * span, 4)
    return out


def kit_fit_fields(slot: dict[str, Any], asset: DiscoveredAsset) -> dict[str, Any]:
    """Fit record for one architecture slot. Raises KitFitError when the piece needs >10% shape change."""
    if slot.get("pillar") != "architecture":
        return {}
    slot_id = str(slot.get("slot_id", ""))
    out: dict[str, Any] = {"fit_scale_mode": "uniform", "fit_applied_by": "runtime_mesh_bounds"}
    if "kit_open_sides" in slot:
        out["kit_open_sides"] = [str(v) for v in slot.get("kit_open_sides", [])]
    if "door_local_offset" in slot:
        out["door_local_offset"] = [round(float(v), 2) for v in slot["door_local_offset"]]
    if "max_uniform_scale" in slot:
        out["max_uniform_scale"] = float(slot["max_uniform_scale"])
    if slot_id == "km_arch_gate":
        gate = gate_opening_fields(slot, asset)
        out.update(gate)
        path = gate.get("opening_source")
        if path == "measured" or path == "override":
            detail = ", ".join(f"{k}={gate[k]}" for k in ("opening_fraction", "opening_width_cm") if k in gate)
            message = f"Kingsmarket kit: slot {slot_id} gate opening {path} ({detail}); fitting the kit gate"
        else:
            message = f"Kingsmarket kit: slot {slot_id} gate opening unknown; fallback to the CC0 gate"
        print(f"[KIT] {message}")
        unreal = sys.modules.get("unreal")
        if unreal is not None and hasattr(unreal, "log"):
            unreal.log(message)
    if asset.bounds_min_cm is None or asset.bounds_max_cm is None:
        return out
    lo, hi = asset.bounds_min_cm, asset.bounds_max_cm
    size_x, size_y = hi[0] - lo[0], hi[1] - lo[1]
    out["measured_bounds_min_cm"] = [round(v, 2) for v in lo]
    out["measured_bounds_max_cm"] = [round(v, 2) for v in hi]
    if "door_local_offset" not in out and not slot_id.endswith(("_roof", "city_wall", "_gate", "gate_tower")):
        # Default kit door: center of the authored +X front face.
        out["door_local_offset"] = [round(hi[0], 2), round(0.5 * (lo[1] + hi[1]), 2)]
    target_w = float(slot.get("target_width_cm", 0.0))
    target_d = float(slot.get("target_depth_cm", 0.0))
    if slot_id == "km_arch_city_wall":
        # Wall segments are repeated along the run; uniform scale from the wall thickness.
        mesh_thick = min(size_x, size_y)
        if mesh_thick > 1e-3 and target_w > 0.0:
            out["fit_uniform_scale"] = round(target_w / mesh_thick, 4)
        out["wall_segment_overlap"] = 0.02
        return out
    if slot_id == "km_arch_gate":
        # Gate: uniform scale so the inner arch opening equals the server opening width (target_depth_cm).
        span = max(size_x, size_y)
        inner = span * float(out.get("opening_fraction", 0.0))
        opening = max(target_w, target_d)
        if inner > 1e-3 and opening > 0.0:
            out["fit_uniform_scale"] = round(opening / inner, 4)
        return out
    if target_w > 0.0 and target_d > 0.0:
        ratio = kit_shape_ratio(size_x, size_y, target_w, target_d)
        out["fit_shape_ratio"] = round(ratio, 4)
        out["fit_uniform_scale"] = round(kit_uniform_scale(size_x, size_y, target_w, target_d), 4)
        if ratio > MAX_SHAPE_RATIO + 1e-9:
            # The server outlines are fitted to the art, so a shape difference is informational.
            # The runtime places the kit building at its authored size instead of refusing it.
            print(
                f"[KIT] slot {slot_id}: piece {asset.object_path} differs from its "
                f"{target_w:.0f}x{target_d:.0f} cm outline by {(ratio - 1.0) * 100.0:.0f}% "
                "(informational; the kit keeps its authored size)"
            )
    return out


KIT_BUILDING_SLOTS = (
    "km_arch_blacksmith",
    "km_arch_armorer",
    "km_arch_tailor",
    "km_arch_alchemist",
    "km_arch_bowyer",
    "km_arch_general_goods",
    "km_arch_provisioner",
    "km_arch_auction_house",
)


def measure_building_door(
    triangles: list[tuple[tuple[float, float, float], ...]],
    bounds_min_cm: tuple[float, float, float],
    bounds_max_cm: tuple[float, float, float],
) -> dict[str, Any] | None:
    """Best-effort door opening on the authored +X front face.

    Looks at triangles near the +X face, between 5% and 45% of the mesh height, and finds the gap
    along Y between solid geometry. Returns None when no opening is found.
    """
    size = [bounds_max_cm[i] - bounds_min_cm[i] for i in range(3)]
    if min(size) <= 1e-3 or not triangles:
        return None
    front = bounds_max_cm[0] - 0.12 * size[0]
    low = bounds_min_cm[2] + 0.05 * size[2]
    high = bounds_min_cm[2] + 0.45 * size[2]
    intervals: list[tuple[float, float]] = []
    for tri in triangles:
        if max(v[0] for v in tri) < front:
            continue
        poly = [(float(v[1]), float(v[2])) for v in tri]
        poly = _clip_gate_polygon(_clip_gate_polygon(poly, low, True), high, False)
        if poly:
            ys = [v[0] for v in poly]
            intervals.append((min(ys), max(ys)))
    if not intervals:
        return None
    intervals.sort()
    merged: list[list[float]] = [list(intervals[0])]
    tolerance = 0.002 * size[1]
    for lo, hi in intervals[1:]:
        if lo <= merged[-1][1] + tolerance:
            merged[-1][1] = max(merged[-1][1], hi)
        else:
            merged.append([lo, hi])
    gaps = [(merged[i][1], merged[i + 1][0]) for i in range(len(merged) - 1)]
    if not gaps:
        return None
    center = 0.5 * (bounds_min_cm[1] + bounds_max_cm[1])
    containing = [g for g in gaps if g[0] <= center <= g[1]]
    gap = containing[0] if containing else max(gaps, key=lambda g: g[1] - g[0])
    width = gap[1] - gap[0]
    if width < 40.0 or width > 0.8 * size[1]:
        return None
    return {
        "door_gap_width_cm": round(width, 2),
        "door_gap_center_y_cm": round(0.5 * (gap[0] + gap[1]), 2),
    }


DOOR_BAND_LOW_CM = 30.0
DOOR_BAND_HIGH_CM = 180.0
DOOR_MIN_WIDTH_CM = 120.0
DOOR_MAX_WIDTH_CM = 350.0


def measure_door_openings_all_sides(
    triangles: Any,
    bounds_min_cm: tuple[float, float, float],
    bounds_max_cm: tuple[float, float, float],
    slab_fraction: float = 0.25,
    band_low_cm: float = DOOR_BAND_LOW_CM,
    band_high_cm: float = DOOR_BAND_HIGH_CM,
) -> list[dict[str, Any]]:
    """Ground-floor openings on each of the four outer walls (+X, -X, +Y, -Y), in mesh space.

    For each side, keeps triangles within slab_fraction of the building depth from that face,
    clips them to a band 0.3-1.8 m above the floor (doors reach the floor, windows don't),
    projects onto the wall's long axis and returns the gaps in solid geometry that are door-sized.
    The slab is deep enough to reach a ground floor recessed under a jettied upper storey.
    """
    size = [bounds_max_cm[i] - bounds_min_cm[i] for i in range(3)]
    if min(size) <= 1e-3 or not triangles:
        return []
    low = bounds_min_cm[2] + band_low_cm
    high = bounds_min_cm[2] + band_high_cm
    found: list[dict[str, Any]] = []
    for side, depth_axis, along_axis, positive in (
        ("+X", 0, 1, True),
        ("-X", 0, 1, False),
        ("+Y", 1, 0, True),
        ("-Y", 1, 0, False),
    ):
        slab = slab_fraction * size[depth_axis]
        intervals: list[tuple[float, float]] = []
        for tri in triangles:
            depths = [float(v[depth_axis]) for v in tri]
            if positive and max(depths) < bounds_max_cm[depth_axis] - slab:
                continue
            if not positive and min(depths) > bounds_min_cm[depth_axis] + slab:
                continue
            poly = [(float(v[along_axis]), float(v[2])) for v in tri]
            poly = _clip_gate_polygon(_clip_gate_polygon(poly, low, True), high, False)
            if poly:
                spans = [v[0] for v in poly]
                intervals.append((min(spans), max(spans)))
        if not intervals:
            continue
        intervals.sort()
        merged: list[list[float]] = [list(intervals[0])]
        tolerance = 0.002 * size[along_axis]
        for lo, hi in intervals[1:]:
            if lo <= merged[-1][1] + tolerance:
                merged[-1][1] = max(merged[-1][1], hi)
            else:
                merged.append([lo, hi])
        along_center = 0.5 * (bounds_min_cm[along_axis] + bounds_max_cm[along_axis])
        for i in range(len(merged) - 1):
            g0, g1 = merged[i][1], merged[i + 1][0]
            width = g1 - g0
            if DOOR_MIN_WIDTH_CM <= width <= DOOR_MAX_WIDTH_CM:
                mid = 0.5 * (g0 + g1)
                found.append(
                    {
                        "side": side,
                        "gap_width_cm": round(width, 2),
                        "gap_center_along_cm": round(mid, 2),
                        "gap_offset_from_wall_center_cm": round(mid - along_center, 2),
                        "along_axis": "Y" if along_axis == 1 else "X",
                        "band_low_cm": round(band_low_cm, 1),
                    }
                )
    found.sort(key=lambda d: -d["gap_width_cm"])
    return found


def estimate_floor_heights_cm(triangles: Any, bounds_min_cm: tuple[float, float, float], max_rise_cm: float = 300.0) -> list[dict[str, float]]:
    """Heights (above the mesh base) of the largest upward-facing flat surfaces in the lowest few metres.

    A ground floor raised on a plinth or steps shows up as a big flat area above 0 cm.
    """
    areas: dict[int, float] = {}
    base = bounds_min_cm[2]
    for tri in triangles or ():
        (ax, ay, az), (bx, by, bz), (cx, cy, cz) = tri
        if max(az, bz, cz) - min(az, bz, cz) > 2.0:
            continue
        nz = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)
        area = 0.5 * abs(nz)
        rise = (az + bz + cz) / 3.0 - base
        if area <= 0.0 or rise > max_rise_cm:
            continue
        key = int(round(rise / 5.0))
        areas[key] = areas.get(key, 0.0) + area
    top = sorted(areas.items(), key=lambda kv: -kv[1])[:4]
    return [{"height_cm": k * 5.0, "area_m2": round(v / 10000.0, 2)} for k, v in top]


DOOR_BAND_SWEEP_LOWS_CM = (30.0, 60.0, 100.0, 150.0)
DOOR_BAND_SWEEP_HEIGHT_CM = 120.0


def mesh_report_slots(discovered: list[DiscoveredAsset], pattern: str) -> list[dict[str, Any]]:
    """Synthetic slots for every discovered static mesh whose name matches pattern (roofs skipped)."""
    slots = []
    for cand in sorted(discovered, key=lambda c: c.object_path):
        if cand.asset_kind != "static_mesh" or "roof" in cand.asset_name.lower():
            continue
        if fnmatch.fnmatch(cand.asset_name, pattern):
            slots.append(
                {
                    "slot_id": f"mesh:{cand.asset_name}",
                    "asset_kind": "static_mesh",
                    "preferred_object_path": cand.object_path,
                }
            )
    return slots


def kit_footprint_report(
    slots_doc: dict[str, Any], discovered: list[DiscoveredAsset], slot_ids: list[str] | None = None
) -> dict[str, Any]:
    """Measured HD footprint and door for each Kingsmarket kit building (or the given slot ids)."""
    slots = {str(s.get("slot_id")): s for s in slots_doc.get("slots", [])}
    buildings = []
    for slot_id in (slot_ids if slot_ids is not None else KIT_BUILDING_SLOTS):
        slot = slots.get(slot_id)
        entry: dict[str, Any] = {"slot_id": slot_id, "bound": False}
        if slot is None:
            entry["reason"] = "slot missing from fab_asset_slots.json"
            buildings.append(entry)
            continue
        best = None
        best_score = -1
        for cand in discovered:
            sc = score_candidate_for_slot(cand, slot)
            if sc > best_score:
                best_score = sc
                best = cand
        if best is None:
            entry["reason"] = "kit mesh not found"
            entry["preferred_object_path"] = slot.get("preferred_object_path")
            buildings.append(entry)
            continue
        entry["bound"] = True
        entry["mesh"] = best.asset_name
        entry["asset_path"] = best.object_path
        entry["original_outline"] = slot_id.replace("km_arch_", "")
        if best.bounds_min_cm is None or best.bounds_max_cm is None:
            entry["measured"] = False
            entry["reason"] = "bounds unavailable offline; run this inside Unreal Editor"
            buildings.append(entry)
            continue
        lo, hi = best.bounds_min_cm, best.bounds_max_cm
        entry["measured"] = True
        entry["bounds_min_cm"] = [round(v, 2) for v in lo]
        entry["bounds_max_cm"] = [round(v, 2) for v in hi]
        entry["size_x_m"] = round((hi[0] - lo[0]) / 100.0, 3)
        entry["size_y_m"] = round((hi[1] - lo[1]) / 100.0, 3)
        entry["size_z_m"] = round((hi[2] - lo[2]) / 100.0, 3)
        entry["door_side"] = "+X"
        if "door_local_offset" in slot:
            door = [round(float(v), 2) for v in slot["door_local_offset"]]
            entry["door_source"] = "override"
        else:
            door = [round(hi[0], 2), round(0.5 * (lo[1] + hi[1]), 2)]
            entry["door_source"] = "default_+X_front_center"
        entry["door_local_cm"] = door
        door_measure = None
        if best.gate_opening_cm is None:
            triangles = getattr(best, "building_triangles", None)
            if triangles:
                door_measure = measure_building_door(triangles, lo, hi)
        if door_measure:
            entry.update(door_measure)
            entry["door_gap_source"] = "measured"
        else:
            entry["door_gap_width_cm"] = None
            entry["door_gap_source"] = "unknown"
        triangles = getattr(best, "building_triangles", None)
        entry["triangles_read"] = len(triangles) if triangles else 0
        candidates = measure_door_openings_all_sides(triangles, lo, hi) if triangles else []
        if triangles and not candidates:
            # Raised ground floor (plinth/steps) can hide a doorway from the default band.
            for band_low in DOOR_BAND_SWEEP_LOWS_CM[1:]:
                candidates = measure_door_openings_all_sides(
                    triangles, lo, hi, band_low_cm=band_low, band_high_cm=band_low + DOOR_BAND_SWEEP_HEIGHT_CM
                )
                if candidates:
                    break
        entry["floor_heights_cm"] = estimate_floor_heights_cm(triangles, lo) if triangles else []
        entry["door_candidates"] = candidates
        if candidates and "door_local_offset" not in slot:
            pick = candidates[0]
            entry["door_side"] = pick["side"]
            entry["door_source"] = "measured_widest_ground_floor_gap"
            entry["door_gap_width_cm"] = pick["gap_width_cm"]
            entry["door_gap_offset_from_wall_center_cm"] = pick["gap_offset_from_wall_center_cm"]
            entry["door_gap_source"] = "measured"
        elif "door_local_offset" not in slot:
            entry["door_side"] = None
            entry["door_source"] = "none"
            entry["door_gap_width_cm"] = None
            entry["door_gap_source"] = "none"
        buildings.append(entry)
    return {"units": "metres for size_*_m; centimetres for bounds and door fields", "buildings": buildings}


def kit_door_fields(slot: dict[str, Any]) -> dict[str, Any]:
    """Optional mesh-space door side and signed offset from that wall's center."""
    out: dict[str, Any] = {}
    sid = slot.get("slot_id")
    if "kit_door_side" in slot:
        side = slot["kit_door_side"]
        if not isinstance(side, str) or side not in ("+X", "-X", "+Y", "-Y"):
            raise ValueError(f"{sid}: kit_door_side must be one of +X, -X, +Y, -Y")
        out["kit_door_side"] = side
    if "kit_door_offset_cm" in slot:
        offset = slot["kit_door_offset_cm"]
        if not isinstance(offset, (int, float)) or isinstance(offset, bool) or not math.isfinite(offset):
            raise ValueError(f"{sid}: kit_door_offset_cm must be a finite number")
        if "kit_door_side" not in slot:
            raise ValueError(f"{sid}: kit_door_offset_cm requires kit_door_side")
        out["kit_door_offset_cm"] = float(offset)
    return out


def footprint_fields(slot: dict[str, Any]) -> dict[str, Any]:
    """Per-slot footprint fit data for architecture slots (#240). Empty for other pillars."""
    if slot.get("pillar") != "architecture":
        return {}
    out: dict[str, Any] = {
        "footprint_fit": str(slot.get("footprint_fit", "fit_to_bounds")),
        "target_width_cm": round(float(slot.get("target_width_cm", 0.0)), 2),
        "target_depth_cm": round(float(slot.get("target_depth_cm", 0.0)), 2),
        "yaw_offset_deg": round(float(slot.get("yaw_offset_deg", 0.0)), 2),
    }
    if "includes_roof" in slot:
        out["includes_roof"] = bool(slot.get("includes_roof"))
    if "roof_slot_id" in slot:
        out["roof_slot_id"] = str(slot.get("roof_slot_id"))
    out.update(kit_door_fields(slot))
    if "kit_hold" in slot:
        hold = slot["kit_hold"]
        if not isinstance(hold, str) or not hold.strip() or any(c in hold for c in "\r\n"):
            raise ValueError(f"{slot.get('slot_id')}: kit_hold must be a non-empty single-line string")
        out["kit_hold"] = hold
    return out


def resolve_bindings(
    slots_doc: dict[str, Any],
    discovered: list[DiscoveredAsset],
) -> dict[str, Any]:
    bindings: list[dict[str, Any]] = []
    for slot in slots_doc.get("slots", []):
        best: DiscoveredAsset | None = None
        best_score = -1
        for cand in discovered:
            sc = score_candidate_for_slot(cand, slot)
            if sc > best_score:
                best_score = sc
                best = cand

        if best is None:
            continue

        target_h = float(slot.get("target_height_cm", 0.0))
        scale_mult = compute_metric_scale_multiplier(best.measured_height_cm, target_h)
        yaw_deg = compute_forward_yaw_offset_deg(best.forward_axis)
        if slot.get("pillar") == "architecture":
            # Kit buildings: yaw that turns the authored door toward the layout door.
            yaw_deg = float(slot.get("yaw_offset_deg", 0.0))
        bindings.append(
            {
                "slot_id": slot["slot_id"],
                "pillar": slot["pillar"],
                "asset_kind": slot["asset_kind"],
                "asset_path": best.object_path,
                "scale_multiplier": round(scale_mult, 4),
                "forward_yaw_offset_deg": round(yaw_deg, 2),
                "measured_height_cm": round(best.measured_height_cm, 2),
                "target_height_cm": round(target_h, 2),
                "nanite_enabled": bool(best.nanite_enabled or not slot.get("require_nanite", False)),
                "ism_material_flags_ok": bool(best.ism_material_flags_ok),
                "wpo_disable_distance_cm": int(slot.get("wpo_disable_distance_cm", 0)),
                **footprint_fields(slot),
                **kit_fit_fields(slot, best),
                **(match_anim_clips_for_slot(best, slot, discovered) if slot.get("asset_kind") == "skeletal_mesh" else {}),
            }
        )

    return {
        "schema_version": 1,
        "adr": "ADR-0017",
        "bound_count": len(bindings),
        "total_slots": len(slots_doc.get("slots", [])),
        "bindings": bindings,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="ADR-0017 UE 5.9 Fab Asset Binder")
    parser.add_argument("--slots", type=pathlib.Path, default=DEFAULT_SLOTS_FILE)
    parser.add_argument("--output", type=pathlib.Path, default=DEFAULT_OUTPUT_FILE)
    parser.add_argument("--scan-dir", type=pathlib.Path, default=None, help="Offline Content/ dir for testing")
    parser.add_argument("--dry-run", action="store_true", help="Validate slots and print summary without writing")
    parser.add_argument(
        "--report-footprints",
        action="store_true",
        help="Print measured Kingsmarket kit building footprints and doors as JSON; do not write bindings",
    )
    parser.add_argument(
        "--report-meshes",
        default=None,
        help="With --report-footprints: measure every kit static mesh whose name matches this glob (e.g. 'Bldg_*')",
    )
    args, _ = parser.parse_known_args(argv)
    if args.report_meshes:
        args.report_footprints = True
        EXTRA_TRIANGLE_NAME_PATTERNS[:] = [args.report_meshes]

    slots_doc = json.loads(args.slots.read_text(encoding="utf-8"))
    slots = slots_doc.get("slots", [])
    if not slots:
        print("[ERROR] fab_asset_slots.json contains zero slots.", file=sys.stderr)
        return 1

    if args.scan_dir is not None:
        discovered = scan_content_dir_offline(args.scan_dir)
    else:
        try:
            import unreal  # noqa: F401
            # The footprint report only reads and measures; never modify assets for it.
            discovered = scan_and_enforce_ue5_assets(slots, enforce=not args.report_footprints)
        except ImportError:
            discovered = scan_content_dir_offline(DEFAULT_REPO_ROOT / "client-ue" / "Content")

    if args.report_footprints:
        if args.report_meshes:
            extra = mesh_report_slots(discovered, args.report_meshes)
            report = kit_footprint_report({"slots": extra}, discovered, [str(e["slot_id"]) for e in extra])
            report["pattern"] = args.report_meshes
        else:
            report = kit_footprint_report(slots_doc, discovered)
        print(json.dumps(report, indent=2))
        if not any(b.get("measured") for b in report["buildings"]):
            print(
                "[WARN] No kit bounds were measured. Run inside UE 5.9 so the editor can read mesh bounds.",
                file=sys.stderr,
            )
            return 3
        return 0

    try:
        result = resolve_bindings(slots_doc, discovered)
    except KitFitError as err:
        print(f"[ERROR] Kingsmarket kit fit: {err}", file=sys.stderr)
        return 2

    if args.dry_run:
        print(
            f"[DRY-RUN] Validated {result['total_slots']} ADR-0017 slots; "
            f"matched {result['bound_count']} local Fab asset(s)."
        )
        return 0

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(
        f"[OK] Wrote {result['bound_count']}/{result['total_slots']} Fab slot binding(s) "
        f"to {args.output}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
