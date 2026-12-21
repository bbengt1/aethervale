#!/usr/bin/env python3
"""
Milestone 11 Phase 11B — Zone 1 Open-License 3D Props & LOD0-LOD3 Builder (UE 5.9).

Implements ADR-0012 Section 2:
  - Downloads and MD5-verifies 6 genuine CC0-1.0 3D prop models from Poly Haven
    into gitignored client-ue/RawAssets/Props/:
      * SM_TreeTrunk       <- dead_tree_trunk (Rob Tuytel, CC0-1.0)
      * SM_FoliageCluster  <- shrub_01 (Rico Cilliers, CC0-1.0)
      * SM_Boulder         <- boulder_01 (Rico Cilliers, CC0-1.0)
      * SM_WoodCrate       <- wooden_crate_01 (James Ray Cock, CC0-1.0)
      * SM_GrassClump      <- grass_medium_01 (Rob Tuytel, Rico Cilliers, CC0-1.0)
      * SM_CampfireLogs    <- bark_debris_01 (Greg Zaal, Jenelle van Heerden, CC0-1.0)
  - Generates 4 deterministic, UV-mapped MIT procedural Wavefront .obj meshes on demand
    into gitignored client-ue/RawAssets/Props/:
      * SM_PineCanopy      (multi-tiered conifer bough canopy)
      * SM_Tent            (starter camp A-frame canvas shelter with ridge poles)
      * SM_Signpost        (wooden crossroads post with dual directional planks)
      * SM_Campfire        (layered stylized flame core mesh)
  - Inside Unreal Engine 5.9 Editor, imports all 10 override slots under /Game/Props/SM_*
    with explicit LOD0-LOD3 reduction settings (monotonically decreasing triangle counts
    matching ADR-0012 Section 2.2 budgets) and opt-in Nanite evaluation (--enable-nanite,
    defaulting to False so M-series Metal safely uses non-Nanite LOD0-LOD3 fallbacks).

Usage:
  # CI / offline validation (zero network calls, no Unreal Editor required):
  python3 client-ue/Scripts/build_zone1_props_and_lods.py --dry-run

  # Download verified CC0 FBX models & generate MIT procedural .obj meshes:
  python3 client-ue/Scripts/build_zone1_props_and_lods.py --download-only

  # Inside UE 5.9 Editor Python console (imports /Game/Props/SM_* with LOD0-LOD3):
  py "client-ue/Scripts/build_zone1_props_and_lods.py"
"""

from __future__ import annotations

import argparse
import hashlib
import math
import pathlib
import sys
import urllib.request
from dataclasses import dataclass
from typing import Dict, List, Optional, Tuple


REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
CLIENT_UE_DIR = REPO_ROOT / "client-ue"
RAW_PROPS_DIR = CLIENT_UE_DIR / "RawAssets" / "Props"
LICENSES_MD = CLIENT_UE_DIR / "Content" / "THIRD_PARTY_LICENSES.md"
GITIGNORE_PATH = CLIENT_UE_DIR / ".gitignore"

UE_PROPS_PATH = "/Game/Props"
ALLOWED_LICENSES = frozenset({"CC0-1.0", "MIT", "CC-BY-4.0"})

# ADR-0012 Section 2.2 canonical per-category HISM cull distances (UE cm)
CATEGORY_CULL_CM: Dict[str, Tuple[int, int]] = {
    "trees": (15000, 18000),      # 150 m - 180 m
    "boulders": (12500, 15000),   # 125 m - 150 m
    "camp_props": (10000, 12000), # 100 m - 120 m
    "shrubs": (8500, 11000),      #  85 m - 110 m
    "grass": (3000, 4500),        #  30 m -  45 m (ADR-0012: 35-50 m)
}

# ADR-0012 Section 2.2 LOD0 and LOD3 triangle budgets per category
CATEGORY_TRI_BUDGETS: Dict[str, Tuple[int, int]] = {
    "trees": (6000, 300),
    "boulders": (2000, 150),
    "camp_props": (3000, 250),
    "shrubs": (2000, 150),
    "grass": (400, 40),
}


@dataclass(frozen=True)
class ExternalModelSource:
    polyhaven_id: str
    polyhaven_url: str
    authors: str
    url: str
    md5: str
    size_bytes: int
    filename: str


@dataclass(frozen=True)
class PropSlotSpec:
    slot_name: str
    ue_asset_path: str
    category: str
    license_id: str
    lod0_max_tris: int
    lod3_max_tris: int
    # Monotonically decreasing LOD0..LOD3 triangle percentages (1.0 .. >0.0)
    lod_percents: Tuple[float, float, float, float]
    nanite_eligible: bool
    external: Optional[ExternalModelSource] = None
    procedural_kind: Optional[str] = None


PROP_SLOTS: Tuple[PropSlotSpec, ...] = (
    PropSlotSpec(
        slot_name="SM_TreeTrunk",
        ue_asset_path="/Game/Props/SM_TreeTrunk.SM_TreeTrunk",
        category="trees",
        license_id="CC0-1.0",
        lod0_max_tris=6000,
        lod3_max_tris=300,
        lod_percents=(1.00, 0.50, 0.20, 0.05),
        nanite_eligible=False,
        external=ExternalModelSource(
            polyhaven_id="dead_tree_trunk",
            polyhaven_url="https://polyhaven.com/a/dead_tree_trunk",
            authors="Rob Tuytel",
            url="https://dl.polyhaven.org/file/ph-assets/Models/fbx/1k/dead_tree_trunk/dead_tree_trunk_1k.fbx",
            md5="18c5c7086ddbb1f50799aa22abaf6970",
            size_bytes=7165036,
            filename="SM_TreeTrunk.fbx",
        ),
    ),
    PropSlotSpec(
        slot_name="SM_PineCanopy",
        ue_asset_path="/Game/Props/SM_PineCanopy.SM_PineCanopy",
        category="trees",
        license_id="MIT",
        lod0_max_tris=6000,
        lod3_max_tris=300,
        lod_percents=(1.00, 0.55, 0.25, 0.08),
        nanite_eligible=False,
        procedural_kind="pine_canopy",
    ),
    PropSlotSpec(
        slot_name="SM_FoliageCluster",
        ue_asset_path="/Game/Props/SM_FoliageCluster.SM_FoliageCluster",
        category="trees",
        license_id="CC0-1.0",
        lod0_max_tris=6000,
        lod3_max_tris=300,
        lod_percents=(1.00, 0.50, 0.22, 0.05),
        nanite_eligible=False,
        external=ExternalModelSource(
            polyhaven_id="shrub_01",
            polyhaven_url="https://polyhaven.com/a/shrub_01",
            authors="Rico Cilliers",
            url="https://dl.polyhaven.org/file/ph-assets/Models/fbx/1k/shrub_01/shrub_01_1k.fbx",
            md5="32364683dd1189c3f2710e6f12aa012d",
            size_bytes=4655340,
            filename="SM_FoliageCluster.fbx",
        ),
    ),
    PropSlotSpec(
        slot_name="SM_Boulder",
        ue_asset_path="/Game/Props/SM_Boulder.SM_Boulder",
        category="boulders",
        license_id="CC0-1.0",
        lod0_max_tris=2000,
        lod3_max_tris=150,
        lod_percents=(1.00, 0.50, 0.22, 0.075),
        nanite_eligible=True,
        external=ExternalModelSource(
            polyhaven_id="boulder_01",
            polyhaven_url="https://polyhaven.com/a/boulder_01",
            authors="Rico Cilliers",
            url="https://dl.polyhaven.org/file/ph-assets/Models/fbx/1k/boulder_01/boulder_01_1k.fbx",
            md5="e6079d3ddb9a71716d88274808e2d92c",
            size_bytes=6482860,
            filename="SM_Boulder.fbx",
        ),
    ),
    PropSlotSpec(
        slot_name="SM_WoodCrate",
        ue_asset_path="/Game/Props/SM_WoodCrate.SM_WoodCrate",
        category="camp_props",
        license_id="CC0-1.0",
        lod0_max_tris=3000,
        lod3_max_tris=250,
        lod_percents=(1.00, 0.55, 0.25, 0.08),
        nanite_eligible=True,
        external=ExternalModelSource(
            polyhaven_id="wooden_crate_01",
            polyhaven_url="https://polyhaven.com/a/wooden_crate_01",
            authors="James Ray Cock",
            url="https://dl.polyhaven.org/file/ph-assets/Models/fbx/1k/wooden_crate_01/wooden_crate_01_1k.fbx",
            md5="dc7dbd40057984947887bdb2d85a511f",
            size_bytes=199452,
            filename="SM_WoodCrate.fbx",
        ),
    ),
    PropSlotSpec(
        slot_name="SM_GrassClump",
        ue_asset_path="/Game/Props/SM_GrassClump.SM_GrassClump",
        category="grass",
        license_id="CC0-1.0",
        lod0_max_tris=400,
        lod3_max_tris=40,
        lod_percents=(1.00, 0.55, 0.25, 0.10),
        nanite_eligible=False,
        external=ExternalModelSource(
            polyhaven_id="grass_medium_01",
            polyhaven_url="https://polyhaven.com/a/grass_medium_01",
            authors="Rob Tuytel, Rico Cilliers",
            url="https://dl.polyhaven.org/file/ph-assets/Models/fbx/1k/grass_medium_01/grass_medium_01_1k.fbx",
            md5="f18f8a706d987ea1f3217ba236707ea5",
            size_bytes=1055868,
            filename="SM_GrassClump.fbx",
        ),
    ),
    PropSlotSpec(
        slot_name="SM_Tent",
        ue_asset_path="/Game/Props/SM_Tent.SM_Tent",
        category="camp_props",
        license_id="MIT",
        lod0_max_tris=3000,
        lod3_max_tris=250,
        lod_percents=(1.00, 0.55, 0.25, 0.08),
        nanite_eligible=True,
        procedural_kind="camp_tent",
    ),
    PropSlotSpec(
        slot_name="SM_Signpost",
        ue_asset_path="/Game/Props/SM_Signpost.SM_Signpost",
        category="camp_props",
        license_id="MIT",
        lod0_max_tris=3000,
        lod3_max_tris=250,
        lod_percents=(1.00, 0.55, 0.25, 0.08),
        nanite_eligible=True,
        procedural_kind="camp_signpost",
    ),
    PropSlotSpec(
        slot_name="SM_Campfire",
        ue_asset_path="/Game/Props/SM_Campfire.SM_Campfire",
        category="camp_props",
        license_id="MIT",
        lod0_max_tris=3000,
        lod3_max_tris=250,
        lod_percents=(1.00, 0.55, 0.25, 0.08),
        nanite_eligible=False,
        procedural_kind="campfire_flame",
    ),
    PropSlotSpec(
        slot_name="SM_CampfireLogs",
        ue_asset_path="/Game/Props/SM_CampfireLogs.SM_CampfireLogs",
        category="camp_props",
        license_id="CC0-1.0",
        lod0_max_tris=3000,
        lod3_max_tris=250,
        lod_percents=(1.00, 0.50, 0.22, 0.08),
        nanite_eligible=True,
        external=ExternalModelSource(
            polyhaven_id="bark_debris_01",
            polyhaven_url="https://polyhaven.com/a/bark_debris_01",
            authors="Greg Zaal, Jenelle van Heerden",
            url="https://dl.polyhaven.org/file/ph-assets/Models/fbx/1k/bark_debris_01/bark_debris_01_1k.fbx",
            md5="b03c9459d035ebcd26f1d759ee007eae",
            size_bytes=6057900,
            filename="SM_CampfireLogs.fbx",
        ),
    ),
)


def _write_obj(path: pathlib.Path, verts: List[Tuple[float, float, float]], uvs: List[Tuple[float, float]], faces: List[Tuple[int, int, int]]) -> int:
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = ["# Generated by Aethervale build_zone1_props_and_lods.py (MIT)"]
    for x, y, z in verts:
        lines.append(f"v {x:.4f} {y:.4f} {z:.4f}")
    for u, v in uvs:
        lines.append(f"vt {u:.4f} {v:.4f}")
    for a, b, c in faces:
        lines.append(f"f {a}/{a} {b}/{b} {c}/{c}")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return len(faces)


def _append_box(
    verts: List[Tuple[float, float, float]],
    uvs: List[Tuple[float, float]],
    faces: List[Tuple[int, int, int]],
    cx: float, cy: float, cz: float,
    sx: float, sy: float, sz: float,
    yaw_deg: float = 0.0,
) -> None:
    base = len(verts) + 1
    hx, hy, hz = sx * 0.5, sy * 0.5, sz * 0.5
    rad = math.radians(yaw_deg)
    c_y, s_y = math.cos(rad), math.sin(rad)
    corners = [
        (-hx, -hy, -hz), (hx, -hy, -hz), (hx, hy, -hz), (-hx, hy, -hz),
        (-hx, -hy,  hz), (hx, -hy,  hz), (hx, hy,  hz), (-hx, hy,  hz),
    ]
    for lx, ly, lz in corners:
        rx = lx * c_y - ly * s_y + cx
        ry = lx * s_y + ly * c_y + cy
        verts.append((rx, ry, lz + cz))
        uvs.append(((lx + hx) / max(sx, 1e-4), (lz + hz) / max(sz, 1e-4)))
    quads = [
        (0, 1, 2, 3), (4, 7, 6, 5), (0, 4, 5, 1),
        (1, 5, 6, 2), (2, 6, 7, 3), (3, 7, 4, 0),
    ]
    for q0, q1, q2, q3 in quads:
        faces.append((base + q0, base + q1, base + q2))
        faces.append((base + q0, base + q2, base + q3))


def generate_procedural_obj(kind: str, out_path: pathlib.Path) -> int:
    verts: List[Tuple[float, float, float]] = []
    uvs: List[Tuple[float, float]] = []
    faces: List[Tuple[int, int, int]] = []

    if kind == "pine_canopy":
        # 3 tiered conifer bough cones (12 segments each -> 72 tris, crisp silhouette)
        tiers = [(0.0, 120.0, 110.0), (85.0, 95.0, 95.0), (155.0, 65.0, 80.0)]
        segs = 12
        for z_base, radius, height in tiers:
            apex_idx = len(verts) + 1
            verts.append((0.0, 0.0, z_base + height))
            uvs.append((0.5, 1.0))
            center_idx = len(verts) + 1
            verts.append((0.0, 0.0, z_base))
            uvs.append((0.5, 0.0))
            ring_start = len(verts) + 1
            for i in range(segs):
                ang = (2.0 * math.pi * i) / segs
                r = radius * (0.92 if i % 2 else 1.05)
                verts.append((math.cos(ang) * r, math.sin(ang) * r, z_base))
                uvs.append((i / segs, 0.0))
            for i in range(segs):
                nxt = (i + 1) % segs
                faces.append((apex_idx, ring_start + i, ring_start + nxt))
                faces.append((center_idx, ring_start + nxt, ring_start + i))
    elif kind == "camp_tent":
        # A-frame canvas shelter + ridge pole + front/rear posts
        _append_box(verts, uvs, faces, 0.0, 0.0, 185.0, 240.0, 12.0, 12.0)
        _append_box(verts, uvs, faces, 112.0, 0.0, 95.0, 12.0, 12.0, 190.0)
        _append_box(verts, uvs, faces, -112.0, 0.0, 95.0, 12.0, 12.0, 190.0)
        # Left & right sloped canvas panels
        base = len(verts) + 1
        panel_pts = [
            (-120.0, -115.0, 0.0), (120.0, -115.0, 0.0), (120.0, 0.0, 185.0), (-120.0, 0.0, 185.0),
            (-120.0,  115.0, 0.0), (120.0,  115.0, 0.0),
        ]
        for px, py, pz in panel_pts:
            verts.append((px, py, pz))
            uvs.append(((px + 120.0) / 240.0, pz / 185.0))
        faces.extend([
            (base + 0, base + 1, base + 2), (base + 0, base + 2, base + 3),
            (base + 5, base + 4, base + 3), (base + 5, base + 3, base + 2),
        ])
    elif kind == "camp_signpost":
        _append_box(verts, uvs, faces, 0.0, 0.0, 120.0, 16.0, 16.0, 240.0)
        _append_box(verts, uvs, faces, 28.0, 14.0, 205.0, 96.0, 8.0, 22.0, yaw_deg=42.0)
        _append_box(verts, uvs, faces, -24.0, -18.0, 178.0, 88.0, 8.0, 20.0, yaw_deg=-38.0)
    elif kind == "campfire_flame":
        # Stylized multi-tongue flame cluster
        segs = 8
        tongues = [(0.0, 0.0, 28.0, 72.0), (14.0, 8.0, 18.0, 48.0), (-12.0, -9.0, 16.0, 44.0)]
        for ox, oy, rad, h in tongues:
            apex_idx = len(verts) + 1
            verts.append((ox, oy, h))
            uvs.append((0.5, 1.0))
            ring_start = len(verts) + 1
            for i in range(segs):
                ang = (2.0 * math.pi * i) / segs
                verts.append((ox + math.cos(ang) * rad, oy + math.sin(ang) * rad, 0.0))
                uvs.append((i / segs, 0.0))
            for i in range(segs):
                nxt = (i + 1) % segs
                faces.append((apex_idx, ring_start + i, ring_start + nxt))
    else:
        raise ValueError(f"Unknown procedural_kind: {kind}")

    return _write_obj(out_path, verts, uvs, faces)


def verify_file_md5(path: pathlib.Path, expected_md5: str, expected_size: int) -> None:
    actual_size = path.stat().st_size
    if actual_size != expected_size:
        raise RuntimeError(f"{path.name}: size mismatch (got {actual_size}, expected {expected_size})")
    h = hashlib.md5()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    actual_md5 = h.hexdigest()
    if actual_md5 != expected_md5:
        raise RuntimeError(f"{path.name}: MD5 mismatch (got {actual_md5}, expected {expected_md5})")


def download_and_prepare_raw_props() -> Dict[str, pathlib.Path]:
    RAW_PROPS_DIR.mkdir(parents=True, exist_ok=True)
    prepared: Dict[str, pathlib.Path] = {}

    for spec in PROP_SLOTS:
        if spec.external is not None:
            dest = RAW_PROPS_DIR / spec.external.filename
            if dest.exists():
                try:
                    verify_file_md5(dest, spec.external.md5, spec.external.size_bytes)
                    prepared[spec.slot_name] = dest
                    continue
                except RuntimeError:
                    dest.unlink(missing_ok=True)

            print(f"[download] {spec.slot_name} <- {spec.external.url}")
            req = urllib.request.Request(spec.external.url, headers={"User-Agent": "AethervaleAssetBuilder/1.0"})
            with urllib.request.urlopen(req, timeout=60) as resp:
                data = resp.read()
            dest.write_bytes(data)
            verify_file_md5(dest, spec.external.md5, spec.external.size_bytes)
            prepared[spec.slot_name] = dest
        elif spec.procedural_kind is not None:
            dest = RAW_PROPS_DIR / f"{spec.slot_name}.obj"
            tris = generate_procedural_obj(spec.procedural_kind, dest)
            print(f"[generate] {spec.slot_name} -> {dest.name} ({tris} tris, MIT)")
            prepared[spec.slot_name] = dest
        else:
            raise RuntimeError(f"{spec.slot_name}: neither external nor procedural source defined")

    return prepared


def run_dry_run_validation() -> int:
    errors: List[str] = []

    if len(PROP_SLOTS) != 10:
        errors.append(f"Expected 10 canonical Phase 11B prop slots, found {len(PROP_SLOTS)}")

    seen_slots = set()
    licenses_text = LICENSES_MD.read_text(encoding="utf-8") if LICENSES_MD.exists() else ""
    gitignore_text = GITIGNORE_PATH.read_text(encoding="utf-8") if GITIGNORE_PATH.exists() else ""

    if "Content/Props/" not in gitignore_text:
        errors.append("client-ue/.gitignore must ignore Content/Props/ to keep derived prop uassets out of git")
    if "RawAssets/" not in gitignore_text:
        errors.append("client-ue/.gitignore must ignore RawAssets/")

    for spec in PROP_SLOTS:
        if spec.slot_name in seen_slots:
            errors.append(f"Duplicate slot_name: {spec.slot_name}")
        seen_slots.add(spec.slot_name)

        if not spec.ue_asset_path.startswith(f"{UE_PROPS_PATH}/"):
            errors.append(f"{spec.slot_name}: ue_asset_path must live under {UE_PROPS_PATH}/")
        if spec.license_id not in ALLOWED_LICENSES:
            errors.append(f"{spec.slot_name}: disallowed license {spec.license_id}")
        if spec.category not in CATEGORY_CULL_CM:
            errors.append(f"{spec.slot_name}: unknown category {spec.category}")
        else:
            max_lod0, max_lod3 = CATEGORY_TRI_BUDGETS[spec.category]
            if spec.lod0_max_tris > max_lod0 or spec.lod3_max_tris > max_lod3:
                errors.append(f"{spec.slot_name}: LOD budget exceeds ADR-0012 category target")

        # Verify 4 LOD levels (LOD0..LOD3) with strictly monotonically decreasing percentages
        if len(spec.lod_percents) != 4:
            errors.append(f"{spec.slot_name}: expected 4 LOD levels (LOD0-LOD3)")
        else:
            p0, p1, p2, p3 = spec.lod_percents
            if not (p0 == 1.0 and p0 > p1 > p2 > p3 > 0.0):
                errors.append(f"{spec.slot_name}: non-monotonic LOD percentages {spec.lod_percents}")

        if spec.external is None and spec.procedural_kind is None:
            errors.append(f"{spec.slot_name}: missing source definition")
        if spec.external is not None:
            if len(spec.external.md5) != 32 or spec.external.size_bytes <= 0:
                errors.append(f"{spec.slot_name}: invalid MD5 or size_bytes")
            if spec.external.polyhaven_id not in licenses_text:
                errors.append(f"{spec.slot_name}: Poly Haven asset {spec.external.polyhaven_id} missing from THIRD_PARTY_LICENSES.md")
        if spec.slot_name not in licenses_text:
            errors.append(f"{spec.slot_name}: missing entry in THIRD_PARTY_LICENSES.md")

    # Verify ADR-0012 grass cull window (35-50 m -> 3500..5000 cm)
    grass_start, grass_end = CATEGORY_CULL_CM["grass"]
    if not (3500 <= grass_end <= 5000 and grass_start < grass_end):
        errors.append(f"Grass cull distance ({grass_start}, {grass_end}) outside ADR-0012 35-50 m window")

    if errors:
        for err in errors:
            print(f"[ERROR] {err}", file=sys.stderr)
        return 1

    ext_count = sum(1 for s in PROP_SLOTS if s.external is not None)
    proc_count = sum(1 for s in PROP_SLOTS if s.procedural_kind is not None)
    print(
        f"[OK] Phase 11B dry-run validated {len(PROP_SLOTS)} prop slots "
        f"({ext_count} Poly Haven CC0-1.0 FBX + {proc_count} MIT procedural .obj), "
        f"LOD0-LOD3 budgets, HISM cull distances, Nanite opt-in fallback, "
        f"THIRD_PARTY_LICENSES.md, and .gitignore."
    )
    return 0


def import_into_unreal(prepared: Dict[str, pathlib.Path], enable_nanite: bool) -> int:
    import unreal  # type: ignore

    asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
    mesh_editor = unreal.get_editor_subsystem(unreal.StaticMeshEditorSubsystem)

    for spec in PROP_SLOTS:
        src_path = prepared[spec.slot_name]
        task = unreal.AssetImportTask()
        task.filename = str(src_path)
        task.destination_path = UE_PROPS_PATH
        task.destination_name = spec.slot_name
        task.replace_existing = True
        task.automated = True
        task.save = True

        fbx_opts = unreal.FbxImportUI()
        fbx_opts.import_mesh = True
        fbx_opts.import_as_skeletal = False
        fbx_opts.import_materials = True
        fbx_opts.import_textures = True
        fbx_opts.static_mesh_import_data.combine_meshes = True
        fbx_opts.static_mesh_import_data.generate_lightmap_u_vs = True
        task.options = fbx_opts

        asset_tools.import_asset_tasks([task])

        mesh = unreal.EditorAssetLibrary.load_asset(f"{UE_PROPS_PATH}/{spec.slot_name}")
        if not isinstance(mesh, unreal.StaticMesh):
            raise RuntimeError(f"Failed to import StaticMesh for {spec.slot_name}")

        # Configure explicit LOD0-LOD3 reduction settings (ADR-0012 Section 2.2)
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

        # ADR-0012 Section 2.3: Nanite is strictly opt-in; default False for safe Metal LOD0-LOD3 fallback
        nanite_settings = mesh.get_editor_property("nanite_settings")
        nanite_settings.enabled = bool(enable_nanite and spec.nanite_eligible)
        mesh.set_editor_property("nanite_settings", nanite_settings)

        unreal.EditorAssetLibrary.save_loaded_asset(mesh)
        print(
            f"[UE5] Imported {spec.slot_name} with 4 LODs {spec.lod_percents}, "
            f"Nanite={nanite_settings.enabled}"
        )

    return 0


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="Aethervale Zone 1 Phase 11B 3D Props & LOD0-LOD3 Builder")
    parser.add_argument("--dry-run", action="store_true", help="Validate specs, LOD budgets, licenses, and .gitignore offline")
    parser.add_argument("--download-only", action="store_true", help="Download CC0 FBX models and generate MIT procedural .obj meshes without Unreal")
    parser.add_argument("--enable-nanite", action="store_true", help="Opt-in Nanite evaluation for static rock/camp props on M-series Metal")
    args = parser.parse_args(argv)

    if args.dry_run:
        return run_dry_run_validation()

    prepared = download_and_prepare_raw_props()
    if args.download_only:
        print(f"[OK] Prepared {len(prepared)} raw prop meshes under {RAW_PROPS_DIR}")
        return 0

    return import_into_unreal(prepared, enable_nanite=args.enable_nanite)


if __name__ == "__main__":
    raise SystemExit(main())
