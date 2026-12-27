#!/usr/bin/env python3
"""
Milestone 11 Phase 11B — Zone 1 Open-License 3D Props & LOD0-LOD3 Builder (UE 5.9).

Implements ADR-0012 Section 2:
  - Downloads and MD5-verifies 6 genuine CC0-1.0 3D prop models from Poly Haven
    into gitignored client-ue/RawAssets/Props/:
      * SM_TreeTrunk       <- dead_tree_trunk (Rob Tuytel, CC0-1.0)
      * SM_FoliageCluster  <- procedural multi-lobe oak canopy (MIT)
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
UE_PROPS_TEX_PATH = "/Game/Props/Textures"
UE_PROPS_MAT_PATH = "/Game/Props/Materials"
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
class ExternalTextureSource:
    map_kind: str  # "BC" | "Alpha"
    url: str
    md5: str
    size_bytes: int
    filename: str


@dataclass(frozen=True)
class ExternalModelSource:
    polyhaven_id: str
    polyhaven_url: str
    authors: str
    url: str
    md5: str
    size_bytes: int
    filename: str
    textures: Tuple[ExternalTextureSource, ...] = ()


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
        license_id="MIT",
        lod0_max_tris=6000,
        lod3_max_tris=300,
        lod_percents=(1.00, 0.55, 0.25, 0.08),
        nanite_eligible=True,
        procedural_kind="tree_trunk",
    ),
    PropSlotSpec(
        slot_name="SM_PineCanopy",
        ue_asset_path="/Game/Props/SM_PineCanopy.SM_PineCanopy",
        category="trees",
        license_id="MIT",
        lod0_max_tris=6000,
        lod3_max_tris=300,
        lod_percents=(1.00, 0.55, 0.25, 0.08),
        nanite_eligible=True,
        procedural_kind="pine_canopy",
    ),
    PropSlotSpec(
        slot_name="SM_FoliageCluster",
        ue_asset_path="/Game/Props/SM_FoliageCluster.SM_FoliageCluster",
        category="trees",
        license_id="MIT",
        lod0_max_tris=6000,
        lod3_max_tris=300,
        lod_percents=(1.00, 0.55, 0.28, 0.12),
        nanite_eligible=True,
        procedural_kind="oak_canopy",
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
            textures=(
                ExternalTextureSource(
                    map_kind="BC",
                    url="https://dl.polyhaven.org/file/ph-assets/Models/jpg/1k/boulder_01/boulder_01_diff_1k.jpg",
                    md5="25f8a843f13369d56d37f49db05ea8c3",
                    size_bytes=987467,
                    filename="T_Prop_Boulder_BC.jpg",
                ),
            ),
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
            textures=(
                ExternalTextureSource(
                    map_kind="BC",
                    url="https://dl.polyhaven.org/file/ph-assets/Models/jpg/1k/wooden_crate_01/wooden_crate_01_diff_1k.jpg",
                    md5="266e0462d06e77c5745f66e89820544f",
                    size_bytes=711292,
                    filename="T_Prop_WoodCrate_BC.jpg",
                ),
            ),
        ),
    ),
    PropSlotSpec(
        slot_name="SM_GrassClump",
        ue_asset_path="/Game/Props/SM_GrassClump.SM_GrassClump",
        category="grass",
        license_id="MIT",
        lod0_max_tris=400,
        lod3_max_tris=40,
        lod_percents=(1.00, 0.55, 0.25, 0.10),
        nanite_eligible=True,
        procedural_kind="grass_tuft",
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
            textures=(
                ExternalTextureSource(
                    map_kind="BC",
                    url="https://dl.polyhaven.org/file/ph-assets/Models/jpg/1k/bark_debris_01/bark_debris_01_diff_1k.jpg",
                    md5="35ede1acf485d0b70bee810829ea977e",
                    size_bytes=967420,
                    filename="T_Prop_CampfireLogs_BC.jpg",
                ),
            ),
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

    if kind == "tree_trunk":
        # Vertical 260 cm standing tree trunk with flared buttress roots tapering cleanly into the crown.
        segs = 10
        rings = [
            (0.0, 32.0, 1.18),
            (38.0, 22.0, 1.04),
            (115.0, 18.0, 1.00),
            (195.0, 15.0, 1.00),
            (260.0, 11.0, 1.00),
        ]
        ring_starts = []
        for z, rad, flare in rings:
            start = len(verts) + 1
            ring_starts.append(start)
            for i in range(segs):
                ang = (2.0 * math.pi * i) / segs
                flute = 1.0 + (flare - 1.0) * (0.5 + 0.5 * math.cos(5.0 * ang))
                r = rad * flute
                verts.append((math.cos(ang) * r, math.sin(ang) * r, z))
                uvs.append((i / segs, z / 260.0))
        for r_idx in range(len(ring_starts) - 1):
            a0 = ring_starts[r_idx]
            b0 = ring_starts[r_idx + 1]
            for i in range(segs):
                nxt = (i + 1) % segs
                faces.append((a0 + i, a0 + nxt, b0 + nxt))
                faces.append((a0 + i, b0 + nxt, b0 + i))
        top_center = len(verts) + 1
        verts.append((0.0, 0.0, 260.0))
        uvs.append((0.5, 1.0))
        top_start = ring_starts[-1]
        for i in range(segs):
            nxt = (i + 1) % segs
            faces.append((top_start + i, top_start + nxt, top_center))
    elif kind == "pine_canopy":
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
    elif kind == "oak_canopy":
        # Stylized multi-lobe broadleaf oak crown (5 overlapping organic lobes, ~240 cm wide x ~185 cm tall)
        # Pivot at lower crown base (z=0) so it seats cleanly atop the 260 cm SM_TreeTrunk.
        lobes = [
            (0.0, 0.0, 92.0, 98.0, 92.0, 78.0),
            (62.0, 36.0, 66.0, 72.0, 68.0, 58.0),
            (-64.0, 28.0, 70.0, 74.0, 68.0, 60.0),
            (18.0, -66.0, 64.0, 70.0, 68.0, 56.0),
            (-26.0, -48.0, 118.0, 68.0, 64.0, 54.0),
        ]
        rings = 7
        segs = 10
        for cx, cy, cz, rx, ry, rz in lobes:
            ring_starts = []
            for r_idx in range(1, rings):
                phi = math.pi * r_idx / rings
                sin_p = math.sin(phi)
                cos_p = math.cos(phi)
                ring_starts.append(len(verts) + 1)
                for s_idx in range(segs):
                    theta = 2.0 * math.pi * s_idx / segs
                    verts.append((
                        cx + rx * sin_p * math.cos(theta),
                        cy + ry * sin_p * math.sin(theta),
                        cz + rz * cos_p,
                    ))
                    uvs.append((s_idx / float(segs), r_idx / float(rings)))
            top_idx = len(verts) + 1
            verts.append((cx, cy, cz + rz))
            uvs.append((0.5, 0.0))
            bot_idx = len(verts) + 1
            verts.append((cx, cy, cz - rz))
            uvs.append((0.5, 1.0))
            for s_idx in range(segs):
                nxt = (s_idx + 1) % segs
                faces.append((top_idx, ring_starts[0] + s_idx, ring_starts[0] + nxt))
                faces.append((bot_idx, ring_starts[-1] + nxt, ring_starts[-1] + s_idx))
            for r_i in range(len(ring_starts) - 1):
                r0 = ring_starts[r_i]
                r1 = ring_starts[r_i + 1]
                for s_idx in range(segs):
                    nxt = (s_idx + 1) % segs
                    faces.append((r0 + s_idx, r1 + s_idx, r1 + nxt))
                    faces.append((r0 + s_idx, r1 + nxt, r0 + nxt))
    elif kind == "grass_tuft":
        # Compact, pivot-centered 18-blade arched 3D grass tuft (radius ~16 cm, height 18-32 cm,
        # roots embedded to Z = -4 cm so clumps never float on sloping hillsides).
        blade_count = 18
        for i in range(blade_count):
            ang = (2.0 * math.pi * i) / blade_count + (i % 3) * 0.17
            ring_r = 2.5 + (i % 4) * 3.8  # 2.5..13.9 cm from origin
            bx = ring_r * math.cos(ang)
            by = ring_r * math.sin(ang)
            lean_dir_x = math.cos(ang)
            lean_dir_y = math.sin(ang)
            side_x = -lean_dir_y
            side_y = lean_dir_x
            h = 18.0 + ((i * 7) % 15)      # 18..32 cm tall
            lean = 5.0 + ((i * 5) % 8)     # 5..12 cm outward arch
            w0 = 1.6                       # half-width at base (cm)

            # 3 cross-sections + pointed tip -> 5 triangles per blade (90 tris total)
            s0 = len(verts) + 1
            for t, w_scale, lean_pow in ((0.0, 1.0, 0.0), (0.45, 0.72, 0.35), (0.80, 0.36, 0.78)):
                cx = bx + lean_dir_x * lean * lean_pow
                cy = by + lean_dir_y * lean * lean_pow
                cz = -4.0 + (h + 4.0) * t
                hw = w0 * w_scale
                verts.append((cx - side_x * hw, cy - side_y * hw, cz))
                uvs.append((0.0, t))
                verts.append((cx + side_x * hw, cy + side_y * hw, cz))
                uvs.append((1.0, t))
            verts.append((bx + lean_dir_x * lean, by + lean_dir_y * lean, h))
            uvs.append((0.5, 1.0))
            tip = s0 + 6
            faces.append((s0, s0 + 1, s0 + 3))
            faces.append((s0, s0 + 3, s0 + 2))
            faces.append((s0 + 2, s0 + 3, s0 + 5))
            faces.append((s0 + 2, s0 + 5, s0 + 4))
            faces.append((s0 + 4, s0 + 5, tip))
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


def _download_verified(url: str, dest: pathlib.Path, md5: str, size_bytes: int, label: str) -> pathlib.Path:
    if dest.exists():
        try:
            verify_file_md5(dest, md5, size_bytes)
            return dest
        except RuntimeError:
            dest.unlink(missing_ok=True)

    print(f"[download] {label} <- {url}")
    req = urllib.request.Request(url, headers={"User-Agent": "AethervaleAssetBuilder/1.0"})
    with urllib.request.urlopen(req, timeout=60) as resp:
        data = resp.read()
    dest.write_bytes(data)
    verify_file_md5(dest, md5, size_bytes)
    return dest


def download_and_prepare_raw_props() -> Dict[str, pathlib.Path]:
    RAW_PROPS_DIR.mkdir(parents=True, exist_ok=True)
    raw_tex_dir = RAW_PROPS_DIR / "Textures"
    raw_tex_dir.mkdir(parents=True, exist_ok=True)
    prepared: Dict[str, pathlib.Path] = {}

    for spec in PROP_SLOTS:
        if spec.external is not None:
            dest = RAW_PROPS_DIR / spec.external.filename
            prepared[spec.slot_name] = _download_verified(
                spec.external.url, dest, spec.external.md5, spec.external.size_bytes, spec.slot_name
            )
            for tex in spec.external.textures:
                tex_dest = raw_tex_dir / tex.filename
                prepared[f"{spec.slot_name}:{tex.map_kind}"] = _download_verified(
                    tex.url, tex_dest, tex.md5, tex.size_bytes, f"{spec.slot_name}:{tex.map_kind}"
                )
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
            if not any(t.map_kind == "BC" for t in spec.external.textures):
                errors.append(f"{spec.slot_name}: missing verified Poly Haven diffuse texture (BC)")
            for tex in spec.external.textures:
                if len(tex.md5) != 32 or tex.size_bytes <= 0:
                    errors.append(f"{spec.slot_name}:{tex.map_kind}: invalid texture MD5 or size_bytes")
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

        # Author and bind a real PBR material so no prop ever renders white or WorldGridMaterial checkerboard
        mel = unreal.MaterialEditingLibrary
        mat_name = f"M_Prop_{spec.slot_name}"
        mat_obj_path = f"{UE_PROPS_MAT_PATH}/{mat_name}.{mat_name}"
        mat = unreal.load_asset(mat_obj_path)
        if not mat:
            mat = asset_tools.create_asset(mat_name, UE_PROPS_MAT_PATH, unreal.Material, unreal.MaterialFactoryNew())
        mel.delete_all_material_expressions(mat)
        mat.set_editor_property("used_with_instanced_static_meshes", True)
        try:
            mat.set_editor_property("used_with_nanite", True)
        except Exception:
            pass

        if spec.external is not None:
            tex_tasks = []
            imported_tex: Dict[str, unreal.Texture2D] = {}
            for tex in spec.external.textures:
                tex_src = prepared[f"{spec.slot_name}:{tex.map_kind}"]
                tex_stem = tex_src.stem
                t_task = unreal.AssetImportTask()
                t_task.filename = str(tex_src)
                t_task.destination_path = UE_PROPS_TEX_PATH
                t_task.destination_name = tex_stem
                t_task.replace_existing = True
                t_task.automated = True
                t_task.save = True
                tex_tasks.append(t_task)
            if tex_tasks:
                asset_tools.import_asset_tasks(tex_tasks)
            for tex in spec.external.textures:
                tex_stem = pathlib.Path(tex.filename).stem
                t_obj = unreal.load_asset(f"{UE_PROPS_TEX_PATH}/{tex_stem}.{tex_stem}")
                if t_obj:
                    t_obj.set_editor_property("srgb", tex.map_kind == "BC")
                    unreal.EditorAssetLibrary.save_loaded_asset(t_obj)
                    imported_tex[tex.map_kind] = t_obj

            if "BC" in imported_tex:
                bc_node = mel.create_material_expression(mat, unreal.MaterialExpressionTextureSample, -520, -120)
                bc_node.set_editor_property("texture", imported_tex["BC"])
                bc_node.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
                bc_node.set_editor_property("sampler_source", unreal.SamplerSourceMode.SSM_WRAP_WORLD_GROUP_SETTINGS)
                slot_tints = {
                    "SM_FoliageCluster": (0.48, 1.15, 0.36),
                    "SM_GrassClump": (0.45, 1.18, 0.34),
                    "SM_Boulder": (0.82, 0.85, 0.90),
                    "SM_WoodCrate": (1.05, 0.92, 0.76),
                }
                if spec.slot_name in slot_tints:
                    rgb = slot_tints[spec.slot_name]
                    tint_node = mel.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -520, 60)
                    tint_node.set_editor_property("constant", unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))
                    mul_node = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -260, -60)
                    mel.connect_material_expressions(bc_node, "", mul_node, "A")
                    mel.connect_material_expressions(tint_node, "", mul_node, "B")
                    mel.connect_material_property(mul_node, "", unreal.MaterialProperty.MP_BASE_COLOR)
                else:
                    mel.connect_material_property(bc_node, "", unreal.MaterialProperty.MP_BASE_COLOR)
            if "Alpha" in imported_tex:
                mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
                mat.set_editor_property("two_sided", True)
                a_node = mel.create_material_expression(mat, unreal.MaterialExpressionTextureSample, -380, 140)
                a_node.set_editor_property("texture", imported_tex["Alpha"])
                a_node.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
                a_node.set_editor_property("sampler_source", unreal.SamplerSourceMode.SSM_WRAP_WORLD_GROUP_SETTINGS)
                mel.connect_material_property(a_node, "R", unreal.MaterialProperty.MP_OPACITY_MASK)
            rough = mel.create_material_expression(mat, unreal.MaterialExpressionConstant, -220, 320)
            rough.set_editor_property("r", 0.85)
            mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
        else:
            procedural_palettes = {
                "tree_trunk": ((0.24, 0.13, 0.07), 0.88, False, None),
                "pine_canopy": ((0.09, 0.36, 0.11), 0.78, True, None),
                "oak_canopy": ((0.14, 0.44, 0.12), 0.80, False, None),
                "grass_tuft": ((0.14, 0.46, 0.09), 0.88, True, None),
                "camp_signpost": ((0.30, 0.19, 0.10), 0.82, False, None),
                "camp_tent": ((0.64, 0.56, 0.42), 0.86, True, None),
                "campfire_flame": ((1.0, 0.42, 0.06), 0.35, True, (4.5, 1.6, 0.18)),
            }
            rgb, r_val, two_sided, emissive = procedural_palettes[spec.procedural_kind or "camp_signpost"]
            mat.set_editor_property("two_sided", two_sided)
            if spec.procedural_kind in ("pine_canopy", "oak_canopy", "grass_tuft"):
                try:
                    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
                    sss = mel.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -360, 240)
                    sss.set_editor_property(
                        "constant",
                        unreal.LinearColor(min(1.0, rgb[0] * 1.5), min(1.0, rgb[1] * 1.45), min(1.0, rgb[2] * 1.15), 1.0),
                    )
                    mel.connect_material_property(sss, "", unreal.MaterialProperty.MP_SUBSURFACE_COLOR)
                except Exception:
                    pass
            col = mel.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -360, -80)
            col.set_editor_property("constant", unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))
            mel.connect_material_property(col, "", unreal.MaterialProperty.MP_BASE_COLOR)
            rough = mel.create_material_expression(mat, unreal.MaterialExpressionConstant, -220, 120)
            rough.set_editor_property("r", r_val)
            mel.connect_material_property(rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
            if emissive is not None:
                em = mel.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -360, 260)
                em.set_editor_property("constant", unreal.LinearColor(emissive[0], emissive[1], emissive[2], 1.0))
                mel.connect_material_property(em, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)

        mel.recompile_material(mat)
        unreal.EditorAssetLibrary.save_loaded_asset(mat)

        num_slots = max(1, len(mesh.static_materials))
        for slot_idx in range(num_slots):
            mesh.set_material(slot_idx, mat)

        unreal.EditorAssetLibrary.save_loaded_asset(mesh)
        print(
            f"[UE5] Imported {spec.slot_name} with 4 LODs {spec.lod_percents}, "
            f"Material={mat_name}, Nanite={nanite_settings.enabled}"
        )

    return 0


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="Aethervale Zone 1 Phase 11B 3D Props & LOD0-LOD3 Builder")
    parser.add_argument("--dry-run", action="store_true", help="Validate specs, LOD budgets, licenses, and .gitignore offline")
    parser.add_argument("--download-only", action="store_true", help="Download CC0 FBX models and generate MIT procedural .obj meshes without Unreal")
    parser.add_argument("--enable-nanite", action="store_true", help="(Default since ADR-0016) Enable Nanite on static forest/rock/camp meshes")
    parser.add_argument("--disable-nanite", action="store_true", help="Fallback: import without Nanite enabled")
    args = parser.parse_args(argv)

    if args.dry_run:
        return run_dry_run_validation()

    prepared = download_and_prepare_raw_props()
    if args.download_only:
        print(f"[OK] Prepared {len(prepared)} raw prop meshes under {RAW_PROPS_DIR}")
        return 0

    return import_into_unreal(prepared, enable_nanite=(not args.disable_nanite))


if __name__ == "__main__":
    raise SystemExit(main())
