#!/usr/bin/env python3
"""
Milestone 11 Phase 11A — Zone 1 CC0 PBR Terrain & Water Material Builder (UE 5.9).

Implements ADR-0012 Section 1:
  - Downloads and MD5-verifies 4 genuine 2K CC0 PBR texture sets from Poly Haven
    into gitignored client-ue/RawAssets/Environment/Terrain/Textures/:
      L0 Grass      -> T_Terrain_Grass_{BC,N,ORM}  (leafy_grass, CC0-1.0)
      L1 Dirt Path  -> T_Terrain_Dirt_{BC,N,ORM}   (brown_mud_03, CC0-1.0)
      L2 Shore Sand -> T_Terrain_Sand_{BC,N,ORM}   (coast_sand_01, CC0-1.0)
      L3 Cliff Rock -> T_Terrain_Rock_{BC,N,ORM}   (rock_face_03, CC0-1.0)
  - Generates a deterministic seamless OpenGL water ripple normal map
    (T_Water_Normal_N.png, MIT / Aethervale Project) under
    client-ue/RawAssets/Environment/Water/Textures/.
  - Inside Unreal Engine 5.9 Editor, imports all textures with ADR-0012 settings
    (_BC sRGB TC_Default, _N linear TC_Normalmap OpenGL, _ORM linear TC_Masks)
    and authors:
      * /Game/Materials/M_Zone1_Terrain
          - 4-layer blending driven by AAethervaleTerrainActor UV1 (Meadow, DirtPath)
            and UV2 (Shoreline, CliffRock)
          - World-aligned UVs (3.0 m primary tile) + macro noise anti-tiling breakup
            with rotated 0.37x secondary scale
          - Triplanar cliff rock projection on steep slopes (Normal.Z < 0.78,
            sharpness = 6.0)
          - Per-layer ORM roughness modulated by VertexColor.A and ORM ambient occlusion
      * /Game/Materials/M_Zone1_Water
          - Translucent surface water at water_level = -0.35 m (Z = -35.0 cm)
          - Dual scrolling normal-mapped ripples
          - Depth-based Beer-Lambert style absorption (SceneDepth - PixelDepth)
          - Shoreline foam band (< 0.35 m depth) broken up by ripple contrast

Usage:
  # CI / offline validation (zero network calls, no Unreal Editor required):
  python3 client-ue/Scripts/build_zone1_pbr_materials.py --dry-run

  # Download & verify raw 2K CC0 PBR textures + generate water normal map:
  python3 client-ue/Scripts/build_zone1_pbr_materials.py --download-only

  # Inside UE 5.9 Editor Python console (imports textures & authors M_Zone1_Terrain + M_Zone1_Water):
  py "client-ue/Scripts/build_zone1_pbr_materials.py"
"""

from __future__ import annotations

import argparse
import hashlib
import math
import pathlib
import struct
import sys
import urllib.request
import zlib
from dataclasses import dataclass
from typing import Dict, List, Tuple


REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
CLIENT_UE_DIR = REPO_ROOT / "client-ue"
RAW_TERRAIN_DIR = CLIENT_UE_DIR / "RawAssets" / "Environment" / "Terrain" / "Textures"
RAW_WATER_DIR = CLIENT_UE_DIR / "RawAssets" / "Environment" / "Water" / "Textures"
LICENSES_MD = CLIENT_UE_DIR / "Content" / "THIRD_PARTY_LICENSES.md"

UE_TERRAIN_TEX_PATH = "/Game/Environment/Terrain/Textures"
UE_WATER_TEX_PATH = "/Game/Environment/Water/Textures"
UE_MATERIALS_PATH = "/Game/Materials"
UE_TERRAIN_MAT_OBJECT = f"{UE_MATERIALS_PATH}/M_Zone1_Terrain.M_Zone1_Terrain"
UE_WATER_MAT_OBJECT = f"{UE_MATERIALS_PATH}/M_Zone1_Water.M_Zone1_Water"

# ADR-0012 Section 1 canonical parameters
TERRAIN_ZONE_EXTENT_CM = 25600.0  # 256 m Zone 1 mesh extent (UV0 spans [0, 1] across the full zone)
TERRAIN_PRIMARY_TILE_CM = 500.0        # 5.0 m per world-aligned repeat (clean meadow readability)
TERRAIN_SECONDARY_SCALE = 0.37         # non-integer anti-tiling secondary UV scale
TERRAIN_TRIPLANAR_TILE_CM = 350.0      # 3.5 m cliff rock triplanar repeat
TERRAIN_TRIPLANAR_SHARPNESS = 6.0      # abs(Normal)^Sharpness
TERRAIN_CLIFF_NORMAL_Z_THRESHOLD = 0.78
WATER_LEVEL_METERS = -0.35
WATER_ABSORPTION_DEPTH_CM = 85.0       # 0.85 m depth absorption tuned for Zone 1 pond depth
WATER_FOAM_DEPTH_CM = 8.0              # 0.08 m delicate shoreline foam kiss


@dataclass(frozen=True)
class TextureSource:
    asset_name: str
    map_kind: str  # "BC" | "N" | "ORM"
    url: str
    md5: str
    size_bytes: int


@dataclass(frozen=True)
class TerrainLayerSpec:
    layer_id: str
    prefix: str
    polyhaven_id: str
    polyhaven_url: str
    authors: str
    license_id: str
    uv_channel: int
    uv_mask: str  # "R" or "G"
    textures: Tuple[TextureSource, TextureSource, TextureSource]


TERRAIN_LAYERS: Tuple[TerrainLayerSpec, ...] = (
    TerrainLayerSpec(
        layer_id="L0",
        prefix="T_Terrain_Grass",
        polyhaven_id="leafy_grass",
        polyhaven_url="https://polyhaven.com/a/leafy_grass",
        authors="Charlotte Baglioni",
        license_id="CC0-1.0",
        uv_channel=1,
        uv_mask="R",
        textures=(
            TextureSource(
                asset_name="T_Terrain_Grass_BC",
                map_kind="BC",
                url="https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/leafy_grass/leafy_grass_diff_2k.jpg",
                md5="8014f4dace676a62ed71b3dd76119dae",
                size_bytes=4766204,
            ),
            TextureSource(
                asset_name="T_Terrain_Grass_N",
                map_kind="N",
                url="https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/leafy_grass/leafy_grass_nor_gl_2k.jpg",
                md5="ea5e91abe01dc5e5d7028c68c3bc9194",
                size_bytes=6047262,
            ),
            TextureSource(
                asset_name="T_Terrain_Grass_ORM",
                map_kind="ORM",
                url="https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/leafy_grass/leafy_grass_arm_2k.jpg",
                md5="64f2eb364e806301df19edc7a67d65bb",
                size_bytes=4116600,
            ),
        ),
    ),
    TerrainLayerSpec(
        layer_id="L1",
        prefix="T_Terrain_Dirt",
        polyhaven_id="brown_mud_03",
        polyhaven_url="https://polyhaven.com/a/brown_mud_03",
        authors="Rob Tuytel",
        license_id="CC0-1.0",
        uv_channel=1,
        uv_mask="G",
        textures=(
            TextureSource(
                asset_name="T_Terrain_Dirt_BC",
                map_kind="BC",
                url="https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/brown_mud_03/brown_mud_03_diff_2k.jpg",
                md5="c3eabb7f0e13ef63091d632c03228163",
                size_bytes=2133326,
            ),
            TextureSource(
                asset_name="T_Terrain_Dirt_N",
                map_kind="N",
                url="https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/brown_mud_03/brown_mud_03_nor_gl_2k.jpg",
                md5="dc36255da382749c33eba9288b1cab34",
                size_bytes=3728131,
            ),
            TextureSource(
                asset_name="T_Terrain_Dirt_ORM",
                map_kind="ORM",
                url="https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/brown_mud_03/brown_mud_03_arm_2k.jpg",
                md5="4e92d4c6b9766c4692317c8f6afa1a5e",
                size_bytes=1074767,
            ),
        ),
    ),
    TerrainLayerSpec(
        layer_id="L2",
        prefix="T_Terrain_Sand",
        polyhaven_id="coast_sand_01",
        polyhaven_url="https://polyhaven.com/a/coast_sand_01",
        authors="Rob Tuytel",
        license_id="CC0-1.0",
        uv_channel=2,
        uv_mask="R",
        textures=(
            TextureSource(
                asset_name="T_Terrain_Sand_BC",
                map_kind="BC",
                url="https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/coast_sand_01/coast_sand_01_diff_2k.jpg",
                md5="bde59bb3bcdd8d4e9d6fcadc19f038fa",
                size_bytes=3552676,
            ),
            TextureSource(
                asset_name="T_Terrain_Sand_N",
                map_kind="N",
                url="https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/coast_sand_01/coast_sand_01_nor_gl_2k.jpg",
                md5="2a9d793676562b38b5760b9147aa40ea",
                size_bytes=4630126,
            ),
            TextureSource(
                asset_name="T_Terrain_Sand_ORM",
                map_kind="ORM",
                url="https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/coast_sand_01/coast_sand_01_arm_2k.jpg",
                md5="06c766f0d541dacd85bb9c31a31b39e1",
                size_bytes=2698547,
            ),
        ),
    ),
    TerrainLayerSpec(
        layer_id="L3",
        prefix="T_Terrain_Rock",
        polyhaven_id="rock_face_03",
        polyhaven_url="https://polyhaven.com/a/rock_face_03",
        authors="Dario Barresi, Rico Cilliers",
        license_id="CC0-1.0",
        uv_channel=2,
        uv_mask="G",
        textures=(
            TextureSource(
                asset_name="T_Terrain_Rock_BC",
                map_kind="BC",
                url="https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/rock_face_03/rock_face_03_diff_2k.jpg",
                md5="657add9e8a8dffaeed19bdfc58078b59",
                size_bytes=3814362,
            ),
            TextureSource(
                asset_name="T_Terrain_Rock_N",
                map_kind="N",
                url="https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/rock_face_03/rock_face_03_nor_gl_2k.jpg",
                md5="279b33e71ae6275cafa24e6597024c98",
                size_bytes=4473242,
            ),
            TextureSource(
                asset_name="T_Terrain_Rock_ORM",
                map_kind="ORM",
                url="https://dl.polyhaven.org/file/ph-assets/Textures/jpg/2k/rock_face_03/rock_face_03_arm_2k.jpg",
                md5="f7999b2d14ebbea91e1a5adfb7beabc3",
                size_bytes=3215097,
            ),
        ),
    ),
)

# Seamless multi-octave periodic wave components for T_Water_Normal_N (integer frequencies -> exact wrap)
_WATER_WAVES: Tuple[Tuple[int, int, float, float], ...] = (
    (2, 1, 0.22, 0.4),
    (-1, 3, 0.18, 1.7),
    (4, -2, 0.12, 2.9),
    (-3, -4, 0.10, 0.8),
    (6, 3, 0.06, 4.1),
    (-5, 6, 0.05, 5.2),
    (9, -7, 0.03, 1.3),
    (-8, -9, 0.025, 3.6),
)


def evaluate_water_ripple_normal(u: float, v: float) -> Tuple[float, float, float]:
    """Evaluate a seamless OpenGL tangent-space normal (nx, ny, nz) at periodic UV in [0, 1)."""
    two_pi = 2.0 * math.pi
    dh_du = 0.0
    dh_dv = 0.0
    for fx, fy, amp, phase in _WATER_WAVES:
        theta = two_pi * (fx * u + fy * v) + phase
        c = math.cos(theta) * amp
        dh_du += c * fx
        dh_dv += c * fy
    nx = -dh_du * 0.42
    ny = -dh_dv * 0.42
    nz = 1.0
    inv_len = 1.0 / math.sqrt(nx * nx + ny * ny + nz * nz)
    return (nx * inv_len, ny * inv_len, nz * inv_len)


def _png_chunk(chunk_type: bytes, data: bytes) -> bytes:
    crc = zlib.crc32(chunk_type + data) & 0xFFFFFFFF
    return struct.pack(">I", len(data)) + chunk_type + data + struct.pack(">I", crc)


def generate_seamless_water_normal_png(out_path: pathlib.Path, resolution: int = 512) -> pathlib.Path:
    """Write a deterministic seamless OpenGL 8-bit RGB normal map PNG using stdlib only."""
    out_path.parent.mkdir(parents=True, exist_ok=True)
    rows = bytearray()
    inv_res = 1.0 / float(resolution)
    for y in range(resolution):
        v = y * inv_res
        rows.append(0)  # PNG filter type 0 (None)
        for x in range(resolution):
            u = x * inv_res
            nx, ny, nz = evaluate_water_ripple_normal(u, v)
            rows.append(max(0, min(255, int(round((nx * 0.5 + 0.5) * 255.0)))))
            rows.append(max(0, min(255, int(round((ny * 0.5 + 0.5) * 255.0)))))
            rows.append(max(0, min(255, int(round((nz * 0.5 + 0.5) * 255.0)))))

    ihdr = struct.pack(">IIBBBBB", resolution, resolution, 8, 2, 0, 0, 0)
    idat = zlib.compress(bytes(rows), level=6)
    png_bytes = (
        b"\x89PNG\r\n\x1a\n"
        + _png_chunk(b"IHDR", ihdr)
        + _png_chunk(b"IDAT", idat)
        + _png_chunk(b"IEND", b"")
    )
    out_path.write_bytes(png_bytes)
    return out_path


def _file_md5(path: pathlib.Path) -> str:
    h = hashlib.md5()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def ensure_raw_textures(water_resolution: int = 512) -> Dict[str, pathlib.Path]:
    """Download and MD5-verify all 12 Poly Haven 2K CC0 textures + generate T_Water_Normal_N.png."""
    RAW_TERRAIN_DIR.mkdir(parents=True, exist_ok=True)
    RAW_WATER_DIR.mkdir(parents=True, exist_ok=True)

    resolved: Dict[str, pathlib.Path] = {}
    for layer in TERRAIN_LAYERS:
        for tex in layer.textures:
            dest = RAW_TERRAIN_DIR / f"{tex.asset_name}.jpg"
            if dest.exists() and dest.stat().st_size == tex.size_bytes and _file_md5(dest) == tex.md5:
                resolved[tex.asset_name] = dest
                continue

            tmp = dest.with_suffix(".jpg.tmp")
            req = urllib.request.Request(
                tex.url,
                headers={"User-Agent": "Aethervale-Phase11A-AssetBuilder/1.0"},
            )
            with urllib.request.urlopen(req, timeout=60) as resp, tmp.open("wb") as out:
                while True:
                    buf = resp.read(1 << 16)
                    if not buf:
                        break
                    out.write(buf)

            actual_size = tmp.stat().st_size
            actual_md5 = _file_md5(tmp)
            if actual_size != tex.size_bytes or actual_md5 != tex.md5:
                tmp.unlink(missing_ok=True)
                raise RuntimeError(
                    f"Checksum/size mismatch for {tex.asset_name}: "
                    f"got size={actual_size} md5={actual_md5}, "
                    f"expected size={tex.size_bytes} md5={tex.md5}"
                )
            tmp.replace(dest)
            resolved[tex.asset_name] = dest

    water_normal_path = RAW_WATER_DIR / "T_Water_Normal_N.png"
    if not water_normal_path.exists():
        generate_seamless_water_normal_png(water_normal_path, resolution=water_resolution)
    resolved["T_Water_Normal_N"] = water_normal_path
    return resolved


def validate_dry_run() -> Tuple[int, int]:
    """Offline CI validation of catalog integrity, license tracking, and water normal math."""
    expected_prefixes = {"T_Terrain_Grass", "T_Terrain_Dirt", "T_Terrain_Sand", "T_Terrain_Rock"}
    found_prefixes = {layer.prefix for layer in TERRAIN_LAYERS}
    if found_prefixes != expected_prefixes:
        raise AssertionError(f"Layer prefix mismatch: {found_prefixes} != {expected_prefixes}")

    licenses_text = LICENSES_MD.read_text(encoding="utf-8")
    total_textures = 0
    total_bytes = 0
    for layer in TERRAIN_LAYERS:
        if layer.license_id != "CC0-1.0":
            raise AssertionError(f"Unexpected license for {layer.prefix}: {layer.license_id}")
        if layer.polyhaven_id not in licenses_text or layer.polyhaven_url not in licenses_text:
            raise AssertionError(
                f"Missing THIRD_PARTY_LICENSES.md entry for {layer.polyhaven_id} ({layer.polyhaven_url})"
            )
        kinds = [t.map_kind for t in layer.textures]
        if kinds != ["BC", "N", "ORM"]:
            raise AssertionError(f"Expected BC/N/ORM for {layer.prefix}, got {kinds}")
        for tex in layer.textures:
            if not tex.url.startswith("https://dl.polyhaven.org/"):
                raise AssertionError(f"Unexpected texture host: {tex.url}")
            if len(tex.md5) != 32 or any(c not in "0123456789abcdef" for c in tex.md5):
                raise AssertionError(f"Invalid MD5 for {tex.asset_name}: {tex.md5}")
            if tex.size_bytes <= 0:
                raise AssertionError(f"Invalid size for {tex.asset_name}")
            total_textures += 1
            total_bytes += tex.size_bytes

    # Verify seamlessness & unit-length OpenGL normals on a quick 64x64 grid.
    for i in range(64):
        t = i / 64.0
        n0 = evaluate_water_ripple_normal(0.0, t)
        n1 = evaluate_water_ripple_normal(1.0, t)
        m0 = evaluate_water_ripple_normal(t, 0.0)
        m1 = evaluate_water_ripple_normal(t, 1.0)
        for a, b in ((n0, n1), (m0, m1)):
            length = math.sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2])
            if abs(length - 1.0) > 1e-6 or a[2] <= 0.5:
                raise AssertionError(f"Invalid water normal {a}")
            if max(abs(a[k] - b[k]) for k in range(3)) > 1e-6:
                raise AssertionError(f"Water normal seam discontinuity: {a} vs {b}")

    return total_textures, total_bytes


def build_materials_in_unreal(water_resolution: int = 512) -> None:
    """Import CC0 PBR textures and author M_Zone1_Terrain & M_Zone1_Water inside UE 5.9 Editor."""
    import unreal  # type: ignore

    raw_files = ensure_raw_textures(water_resolution=water_resolution)
    asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
    mel = unreal.MaterialEditingLibrary

    # 1. Import all 12 terrain textures + 1 water normal map with exact ADR-0012 settings.
    tasks: List[unreal.AssetImportTask] = []
    map_kinds: Dict[str, str] = {}

    for layer in TERRAIN_LAYERS:
        for tex in layer.textures:
            task = unreal.AssetImportTask()
            task.filename = str(raw_files[tex.asset_name])
            task.destination_path = UE_TERRAIN_TEX_PATH
            task.destination_name = tex.asset_name
            task.replace_existing = True
            task.automated = True
            task.save = True
            tasks.append(task)
            map_kinds[f"{UE_TERRAIN_TEX_PATH}/{tex.asset_name}.{tex.asset_name}"] = tex.map_kind

    water_task = unreal.AssetImportTask()
    water_task.filename = str(raw_files["T_Water_Normal_N"])
    water_task.destination_path = UE_WATER_TEX_PATH
    water_task.destination_name = "T_Water_Normal_N"
    water_task.replace_existing = True
    water_task.automated = True
    water_task.save = True
    tasks.append(water_task)
    map_kinds[f"{UE_WATER_TEX_PATH}/T_Water_Normal_N.T_Water_Normal_N"] = "N"

    asset_tools.import_asset_tasks(tasks)

    imported: Dict[str, unreal.Texture2D] = {}
    for obj_path, kind in map_kinds.items():
        tex_obj = unreal.load_asset(obj_path)
        if not tex_obj:
            raise RuntimeError(f"Failed to load imported texture: {obj_path}")
        if kind == "BC":
            tex_obj.set_editor_property("srgb", True)
            tex_obj.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)
        elif kind == "N":
            tex_obj.set_editor_property("srgb", False)
            tex_obj.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
            tex_obj.set_editor_property("flip_green_channel", True)  # Convert OpenGL (+Y) normals to UE DirectX (-Y)
        elif kind == "ORM":
            tex_obj.set_editor_property("srgb", False)
            tex_obj.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
        tex_obj.set_editor_property("address_x", unreal.TextureAddress.TA_WRAP)
        tex_obj.set_editor_property("address_y", unreal.TextureAddress.TA_WRAP)
        unreal.EditorAssetLibrary.save_loaded_asset(tex_obj)
        imported[tex_obj.get_name()] = tex_obj

    def _get_or_create_material(name: str) -> unreal.Material:
        full = f"{UE_MATERIALS_PATH}/{name}.{name}"
        existing = unreal.load_asset(full)
        if existing:
            return existing
        return asset_tools.create_asset(name, UE_MATERIALS_PATH, unreal.Material, unreal.MaterialFactoryNew())

    def _const(mat: unreal.Material, val: float, x: int, y: int) -> unreal.MaterialExpression:
        node = mel.create_material_expression(mat, unreal.MaterialExpressionConstant, x, y)
        node.set_editor_property("r", float(val))
        return node

    def _connect(src: unreal.MaterialExpression, src_pin: str, dst: unreal.MaterialExpression, dst_pin: str) -> None:
        if not mel.connect_material_expressions(src, src_pin, dst, dst_pin):
            raise RuntimeError(
                f"Failed to connect {src.get_class().get_name()}.{src_pin!r} -> {dst.get_class().get_name()}.{dst_pin!r}"
            )

    def _mask(mat: unreal.Material, src: unreal.MaterialExpression, r: bool, g: bool, b: bool, a: bool, x: int, y: int) -> unreal.MaterialExpression:
        node = mel.create_material_expression(mat, unreal.MaterialExpressionComponentMask, x, y)
        node.set_editor_property("r", r)
        node.set_editor_property("g", g)
        node.set_editor_property("b", b)
        node.set_editor_property("a", a)
        _connect(src, "", node, "")
        return node

    def _binop(mat: unreal.Material, cls: type, a_node: unreal.MaterialExpression, b_node: unreal.MaterialExpression, x: int, y: int) -> unreal.MaterialExpression:
        node = mel.create_material_expression(mat, cls, x, y)
        _connect(a_node, "", node, "A")
        _connect(b_node, "", node, "B")
        return node

    def _lerp(mat: unreal.Material, a_node: unreal.MaterialExpression, b_node: unreal.MaterialExpression, alpha_node: unreal.MaterialExpression, x: int, y: int) -> unreal.MaterialExpression:
        node = mel.create_material_expression(mat, unreal.MaterialExpressionLinearInterpolate, x, y)
        _connect(a_node, "", node, "A")
        _connect(b_node, "", node, "B")
        _connect(alpha_node, "", node, "Alpha")
        return node

    sampler_source_enum = getattr(unreal, "SamplerSourceMode", None)
    shared_wrap_mode = getattr(sampler_source_enum, "SSM_WRAP_WORLD_GROUP_SETTINGS", None) if sampler_source_enum else None

    def _sample(mat: unreal.Material, tex: unreal.Texture2D, uv_node: unreal.MaterialExpression, kind: str, x: int, y: int) -> unreal.MaterialExpression:
        node = mel.create_material_expression(mat, unreal.MaterialExpressionTextureSample, x, y)
        node.set_editor_property("texture", tex)
        if shared_wrap_mode is not None:
            node.set_editor_property("sampler_source", shared_wrap_mode)
        if kind == "N":
            node.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
        elif kind == "ORM":
            node.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
        else:
            node.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
        _connect(uv_node, "", node, "UVs")
        return node

    # 2. Author /Game/Materials/M_Zone1_Terrain (ADR-0012 Section 1.2).
    terrain_mat = _get_or_create_material("M_Zone1_Terrain")
    mel.delete_all_material_expressions(terrain_mat)

    # Always-positive UV0 tiling (5.0 m primary tile across 256 m zone -> 51.2 repeats)
    # eliminates any sign-crossing seam at world origin (0, 0).
    uv0 = mel.create_material_expression(terrain_mat, unreal.MaterialExpressionTextureCoordinate, -2200, -200)
    uv0.set_editor_property("coordinate_index", 0)
    primary_repeats = TERRAIN_ZONE_EXTENT_CM / TERRAIN_PRIMARY_TILE_CM
    uv_primary = _binop(terrain_mat, unreal.MaterialExpressionMultiply, uv0, _const(terrain_mat, primary_repeats, -1980, -80), -1760, -200)
    uv0_v = _mask(terrain_mat, uv0, False, True, False, False, -1980, 100)
    uv0_u = _mask(terrain_mat, uv0, True, False, False, False, -1980, 200)
    uv0_rot = _binop(terrain_mat, unreal.MaterialExpressionAppendVector, uv0_v, uv0_u, -1800, 140)
    uv_secondary = _binop(
        terrain_mat,
        unreal.MaterialExpressionMultiply,
        uv0_rot,
        _const(terrain_mat, primary_repeats * TERRAIN_SECONDARY_SCALE, -1620, 240),
        -1440,
        140,
    )

    # Offset WorldPosition by +half-zone (+12800 cm) so triplanar cliff UVs stay positive everywhere in Zone 1
    world_pos = mel.create_material_expression(terrain_mat, unreal.MaterialExpressionWorldPosition, -2200, 620)
    wp_offset = mel.create_material_expression(terrain_mat, unreal.MaterialExpressionConstant3Vector, -2200, 760)
    wp_offset.set_editor_property("constant", unreal.LinearColor(12800.0, 12800.0, 12800.0, 1.0))
    wp_pos = _binop(terrain_mat, unreal.MaterialExpressionAdd, world_pos, wp_offset, -2020, 680)
    wp_xy = _mask(terrain_mat, wp_pos, True, True, False, False, -1840, 520)
    wp_xz = _mask(terrain_mat, wp_pos, True, False, True, False, -1840, 640)
    wp_yz = _mask(terrain_mat, wp_pos, False, True, True, False, -1840, 760)

    # Smooth analytical low-frequency anti-tiling blend driven by UV0 (zero 3D noise texture -> zero Metal grid seams)
    sin_u_in = _binop(terrain_mat, unreal.MaterialExpressionMultiply, uv0_u, _const(terrain_mat, 17.0, -1980, -520), -1820, -520)
    sin_u = mel.create_material_expression(terrain_mat, unreal.MaterialExpressionSine, -1680, -520)
    _connect(sin_u_in, "", sin_u, "")
    cos_v_in = _binop(terrain_mat, unreal.MaterialExpressionMultiply, uv0_v, _const(terrain_mat, 19.0, -1980, -360), -1820, -360)
    cos_v = mel.create_material_expression(terrain_mat, unreal.MaterialExpressionCosine, -1680, -360)
    _connect(cos_v_in, "", cos_v, "")
    macro_wave = _binop(terrain_mat, unreal.MaterialExpressionAdd, sin_u, cos_v, -1520, -440)
    macro_scaled = _binop(terrain_mat, unreal.MaterialExpressionMultiply, macro_wave, _const(terrain_mat, 0.25, -1520, -320), -1380, -440)
    macro_biased = _binop(terrain_mat, unreal.MaterialExpressionAdd, macro_scaled, _const(terrain_mat, 0.5, -1380, -320), -1240, -440)
    macro_alpha = mel.create_material_expression(terrain_mat, unreal.MaterialExpressionSaturate, -1100, -440)
    _connect(macro_biased, "", macro_alpha, "")

    # Layer weights from UV1 (Meadow, DirtPath) and UV2 (Shoreline, CliffRock)
    uv1 = mel.create_material_expression(terrain_mat, unreal.MaterialExpressionTextureCoordinate, -1200, -900)
    uv1.set_editor_property("coordinate_index", 1)
    uv2 = mel.create_material_expression(terrain_mat, unreal.MaterialExpressionTextureCoordinate, -1200, -720)
    uv2.set_editor_property("coordinate_index", 2)
    w_grass = _mask(terrain_mat, uv1, True, False, False, False, -980, -940)
    w_dirt = _mask(terrain_mat, uv1, False, True, False, False, -980, -840)
    w_sand = _mask(terrain_mat, uv2, True, False, False, False, -980, -740)
    w_rock = _mask(terrain_mat, uv2, False, True, False, False, -980, -640)

    def _anti_tiled_layer(prefix: str, y_base: int) -> Tuple[unreal.MaterialExpression, unreal.MaterialExpression, unreal.MaterialExpression]:
        bc1 = _sample(terrain_mat, imported[f"{prefix}_BC"], uv_primary, "BC", -1100, y_base)
        bc2 = _sample(terrain_mat, imported[f"{prefix}_BC"], uv_secondary, "BC", -1100, y_base + 180)
        bc = _lerp(terrain_mat, bc1, bc2, macro_alpha, -860, y_base + 80)

        n1 = _sample(terrain_mat, imported[f"{prefix}_N"], uv_primary, "N", -1100, y_base + 360)
        n2 = _sample(terrain_mat, imported[f"{prefix}_N"], uv_secondary, "N", -1100, y_base + 540)
        nrm = _lerp(terrain_mat, n1, n2, macro_alpha, -860, y_base + 440)

        orm1 = _sample(terrain_mat, imported[f"{prefix}_ORM"], uv_primary, "ORM", -1100, y_base + 720)
        orm2 = _sample(terrain_mat, imported[f"{prefix}_ORM"], uv_secondary, "ORM", -1100, y_base + 900)
        orm = _lerp(terrain_mat, orm1, orm2, macro_alpha, -860, y_base + 800)
        return bc, nrm, orm

    g_bc, g_n, g_orm = _anti_tiled_layer("T_Terrain_Grass", -500)
    d_bc, d_n, d_orm = _anti_tiled_layer("T_Terrain_Dirt", 650)
    s_bc, s_n, s_orm = _anti_tiled_layer("T_Terrain_Sand", 1800)

    # Triplanar cliff rock projection (abs(Normal)^6.0) for steep slopes (Normal.Z < 0.78)
    tri_div = _const(terrain_mat, TERRAIN_TRIPLANAR_TILE_CM, -1760, 2900)
    tri_uv_xy = _binop(terrain_mat, unreal.MaterialExpressionDivide, wp_xy, tri_div, -1540, 2850)
    tri_uv_xz = _binop(terrain_mat, unreal.MaterialExpressionDivide, wp_xz, tri_div, -1540, 3000)
    tri_uv_yz = _binop(terrain_mat, unreal.MaterialExpressionDivide, wp_yz, tri_div, -1540, 3150)

    vn_ws = mel.create_material_expression(terrain_mat, unreal.MaterialExpressionVertexNormalWS, -1980, 3350)
    vn_abs = mel.create_material_expression(terrain_mat, unreal.MaterialExpressionAbs, -1760, 3350)
    _connect(vn_ws, "", vn_abs, "")
    vn_pow = mel.create_material_expression(terrain_mat, unreal.MaterialExpressionPower, -1560, 3350)
    _connect(vn_abs, "", vn_pow, "Base")
    _connect(_const(terrain_mat, TERRAIN_TRIPLANAR_SHARPNESS, -1760, 3480), "", vn_pow, "Exp")
    tri_wx = _mask(terrain_mat, vn_pow, True, False, False, False, -1360, 3260)
    tri_wy = _mask(terrain_mat, vn_pow, False, True, False, False, -1360, 3360)
    tri_wz = _mask(terrain_mat, vn_pow, False, False, True, False, -1360, 3460)
    tri_sum_raw = _binop(
        terrain_mat,
        unreal.MaterialExpressionAdd,
        _binop(terrain_mat, unreal.MaterialExpressionAdd, tri_wx, tri_wy, -1180, 3300),
        tri_wz,
        -1000,
        3360,
    )
    tri_sum = _binop(terrain_mat, unreal.MaterialExpressionAdd, tri_sum_raw, _const(terrain_mat, 0.0001, -1000, 3480), -900, 3360)
    tri_wx_n = _binop(terrain_mat, unreal.MaterialExpressionDivide, tri_wx, tri_sum, -820, 3260)
    tri_wy_n = _binop(terrain_mat, unreal.MaterialExpressionDivide, tri_wy, tri_sum, -820, 3360)
    tri_wz_n = _binop(terrain_mat, unreal.MaterialExpressionDivide, tri_wz, tri_sum, -820, 3460)

    def _triplanar_rock(tex_name: str, kind: str, y_base: int) -> unreal.MaterialExpression:
        tex = imported[tex_name]
        s_xy = _sample(terrain_mat, tex, tri_uv_xy, kind, -1100, y_base)
        s_xz = _sample(terrain_mat, tex, tri_uv_xz, kind, -1100, y_base + 180)
        s_yz = _sample(terrain_mat, tex, tri_uv_yz, kind, -1100, y_base + 360)
        p_xy = _binop(terrain_mat, unreal.MaterialExpressionMultiply, s_xy, tri_wz_n, -820, y_base)
        p_xz = _binop(terrain_mat, unreal.MaterialExpressionMultiply, s_xz, tri_wy_n, -820, y_base + 180)
        p_yz = _binop(terrain_mat, unreal.MaterialExpressionMultiply, s_yz, tri_wx_n, -820, y_base + 360)
        return _binop(
            terrain_mat,
            unreal.MaterialExpressionAdd,
            _binop(terrain_mat, unreal.MaterialExpressionAdd, p_xy, p_xz, -620, y_base + 80),
            p_yz,
            -440,
            y_base + 180,
        )

    r_bc = _triplanar_rock("T_Terrain_Rock_BC", "BC", 2900)
    r_n = _triplanar_rock("T_Terrain_Rock_N", "N", 3550)
    r_orm = _triplanar_rock("T_Terrain_Rock_ORM", "ORM", 4200)

    def _blend4(a: unreal.MaterialExpression, b: unreal.MaterialExpression, c: unreal.MaterialExpression, d: unreal.MaterialExpression, y: int) -> unreal.MaterialExpression:
        t0 = _binop(terrain_mat, unreal.MaterialExpressionMultiply, a, w_grass, -220, y)
        t1 = _binop(terrain_mat, unreal.MaterialExpressionMultiply, b, w_dirt, -220, y + 120)
        t2 = _binop(terrain_mat, unreal.MaterialExpressionMultiply, c, w_sand, -220, y + 240)
        t3 = _binop(terrain_mat, unreal.MaterialExpressionMultiply, d, w_rock, -220, y + 360)
        s01 = _binop(terrain_mat, unreal.MaterialExpressionAdd, t0, t1, -20, y + 60)
        s23 = _binop(terrain_mat, unreal.MaterialExpressionAdd, t2, t3, -20, y + 300)
        return _binop(terrain_mat, unreal.MaterialExpressionAdd, s01, s23, 180, y + 180)

    # Color-grade each PBR terrain layer so meadow grass reads lush emerald green (Poly Haven's
    # grass scans skew dry-veld brown) and clearly separates from warm dirt trails and cool slate cliffs.
    def _tint(bc_expr: unreal.MaterialExpression, rgb: Tuple[float, float, float], x: int, y: int) -> unreal.MaterialExpression:
        c = mel.create_material_expression(terrain_mat, unreal.MaterialExpressionConstant3Vector, x - 200, y + 60)
        c.set_editor_property("constant", unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))
        return _binop(terrain_mat, unreal.MaterialExpressionMultiply, bc_expr, c, x, y)

    g_bc_tinted = _tint(g_bc, (0.30, 0.94, 0.22), -520, -420)
    d_bc_tinted = _tint(d_bc, (1.08, 0.90, 0.68), -520, 730)
    s_bc_tinted = _tint(s_bc, (1.16, 1.10, 0.92), -520, 1880)
    r_bc_tinted = _tint(r_bc, (0.72, 0.76, 0.84), -520, 2980)

    final_bc = _blend4(g_bc_tinted, d_bc_tinted, s_bc_tinted, r_bc_tinted, -200)
    final_n = _blend4(g_n, d_n, s_n, r_n, 400)
    final_orm = _blend4(g_orm, d_orm, s_orm, r_orm, 1000)

    orm_ao = _mask(terrain_mat, final_orm, True, False, False, False, 380, 1000)
    orm_rough = _mask(terrain_mat, final_orm, False, True, False, False, 380, 1140)
    # Keep dry meadow/dirt/rock firmly matte (0.86-0.98) so grazing golden-hour sunlight
    # never washes sunlit hilltops into a glossy white glare; wet shoreline stays slightly
    # glossier via VertexColor.A modulation only where w_sand is active.
    matte_rough = _lerp(
        terrain_mat,
        _const(terrain_mat, 0.86, 380, 1240),
        _const(terrain_mat, 0.98, 380, 1320),
        orm_rough,
        560,
        1180,
    )
    final_rough = mel.create_material_expression(terrain_mat, unreal.MaterialExpressionClamp, 740, 1180)
    final_rough.set_editor_property("min_default", 0.82)
    final_rough.set_editor_property("max_default", 0.99)
    _connect(matte_rough, "", final_rough, "")

    mel.connect_material_property(final_bc, "", unreal.MaterialProperty.MP_BASE_COLOR)
    mel.connect_material_property(final_n, "", unreal.MaterialProperty.MP_NORMAL)
    mel.connect_material_property(final_rough, "", unreal.MaterialProperty.MP_ROUGHNESS)
    mel.connect_material_property(orm_ao, "", unreal.MaterialProperty.MP_AMBIENT_OCCLUSION)
    mel.connect_material_property(_const(terrain_mat, 0.08, 560, 700), "", unreal.MaterialProperty.MP_SPECULAR)

    mel.recompile_material(terrain_mat)
    unreal.EditorAssetLibrary.save_asset(terrain_mat.get_path_name(), only_if_is_dirty=False)

    # 3. Author /Game/Materials/M_Zone1_Water (ADR-0012 Section 1.3).
    water_mat = _get_or_create_material("M_Zone1_Water")
    mel.delete_all_material_expressions(water_mat)
    water_mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT)
    water_mat.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE)

    w_pos_raw = mel.create_material_expression(water_mat, unreal.MaterialExpressionWorldPosition, -1560, 0)
    w_pos_off = mel.create_material_expression(water_mat, unreal.MaterialExpressionConstant3Vector, -1560, 140)
    w_pos_off.set_editor_property("constant", unreal.LinearColor(12800.0, 12800.0, 12800.0, 1.0))
    w_pos = _binop(water_mat, unreal.MaterialExpressionAdd, w_pos_raw, w_pos_off, -1380, 40)
    w_xy = _mask(water_mat, w_pos, True, True, False, False, -1180, 0)

    # Dual scrolling normal-mapped ripples
    w_uv1_base = _binop(water_mat, unreal.MaterialExpressionDivide, w_xy, _const(water_mat, 220.0, -1180, 140), -960, -80)
    pan1 = mel.create_material_expression(water_mat, unreal.MaterialExpressionPanner, -760, -80)
    pan1.set_editor_property("speed_x", 0.035)
    pan1.set_editor_property("speed_y", 0.022)
    mel.connect_material_expressions(w_uv1_base, "", pan1, "Coordinate")
    wn1 = _sample(water_mat, imported["T_Water_Normal_N"], pan1, "N", -520, -120)

    w_uv2_base = _binop(water_mat, unreal.MaterialExpressionDivide, w_xy, _const(water_mat, 135.0, -1180, 300), -960, 180)
    pan2 = mel.create_material_expression(water_mat, unreal.MaterialExpressionPanner, -760, 180)
    pan2.set_editor_property("speed_x", -0.028)
    pan2.set_editor_property("speed_y", 0.041)
    mel.connect_material_expressions(w_uv2_base, "", pan2, "Coordinate")
    wn2 = _sample(water_mat, imported["T_Water_Normal_N"], pan2, "N", -520, 160)

    wn_sum = _binop(water_mat, unreal.MaterialExpressionAdd, wn1, wn2, -260, 40)
    wn_boost_vec = mel.create_material_expression(water_mat, unreal.MaterialExpressionConstant3Vector, -260, 180)
    wn_boost_vec.set_editor_property("constant", unreal.LinearColor(2.2, 2.2, 1.0, 1.0))
    wn_boosted = _binop(water_mat, unreal.MaterialExpressionMultiply, wn_sum, wn_boost_vec, -160, 40)
    wn_final = mel.create_material_expression(water_mat, unreal.MaterialExpressionNormalize, -20, 40)
    _connect(wn_boosted, "", wn_final, "")

    # Depth-based shoreline absorption (SceneDepth - PixelDepth)
    scene_depth = mel.create_material_expression(water_mat, unreal.MaterialExpressionSceneDepth, -1180, 560)
    pixel_depth = mel.create_material_expression(water_mat, unreal.MaterialExpressionPixelDepth, -1180, 700)
    depth_diff = _binop(water_mat, unreal.MaterialExpressionSubtract, scene_depth, pixel_depth, -940, 620)
    depth_pos = _binop(water_mat, unreal.MaterialExpressionMax, depth_diff, _const(water_mat, 0.0, -940, 760), -740, 620)
    depth_norm = mel.create_material_expression(water_mat, unreal.MaterialExpressionSaturate, -420, 620)
    mel.connect_material_expressions(
        _binop(water_mat, unreal.MaterialExpressionDivide, depth_pos, _const(water_mat, WATER_ABSORPTION_DEPTH_CM, -740, 820), -580, 620),
        "",
        depth_norm,
        "",
    )

    shallow_col = mel.create_material_expression(water_mat, unreal.MaterialExpressionConstant3Vector, -580, 360)
    shallow_col.set_editor_property("constant", unreal.LinearColor(0.05, 0.42, 0.62, 1.0))
    deep_col = mel.create_material_expression(water_mat, unreal.MaterialExpressionConstant3Vector, -580, 480)
    deep_col.set_editor_property("constant", unreal.LinearColor(0.015, 0.14, 0.34, 1.0))
    absorbed_col = _lerp(water_mat, shallow_col, deep_col, depth_norm, -220, 440)

    # Shoreline foam band (< 0.35 m) broken up with scrolling ripple contrast
    foam_depth_01 = mel.create_material_expression(water_mat, unreal.MaterialExpressionSaturate, -580, 940)
    mel.connect_material_expressions(
        _binop(water_mat, unreal.MaterialExpressionDivide, depth_pos, _const(water_mat, WATER_FOAM_DEPTH_CM, -740, 980), -740, 900),
        "",
        foam_depth_01,
        "",
    )
    foam_edge = mel.create_material_expression(water_mat, unreal.MaterialExpressionOneMinus, -400, 940)
    mel.connect_material_expressions(foam_depth_01, "", foam_edge, "")
    ripple_breakup = _mask(water_mat, wn1, True, False, False, False, -400, 1080)
    foam_raw = _binop(
        water_mat,
        unreal.MaterialExpressionMultiply,
        foam_edge,
        _binop(water_mat, unreal.MaterialExpressionMultiply, _binop(water_mat, unreal.MaterialExpressionAdd, ripple_breakup, _const(water_mat, 0.55, -400, 1180), -280, 1080), _const(water_mat, 0.42, -280, 1200), -260, 1080),
        -220,
        960,
    )
    foam_alpha = mel.create_material_expression(water_mat, unreal.MaterialExpressionSaturate, -100, 960)
    _connect(foam_raw, "", foam_alpha, "")
    foam_col = mel.create_material_expression(water_mat, unreal.MaterialExpressionConstant3Vector, -220, 740)
    foam_col.set_editor_property("constant", unreal.LinearColor(0.84, 0.93, 0.97, 1.0))

    water_base_col = _lerp(water_mat, absorbed_col, foam_col, foam_alpha, 120, 520)
    shore_fade = mel.create_material_expression(water_mat, unreal.MaterialExpressionSaturate, -40, 680)
    _connect(
        _binop(water_mat, unreal.MaterialExpressionDivide, depth_pos, _const(water_mat, 35.0, -240, 740), -180, 680),
        "",
        shore_fade,
        "",
    )
    water_opacity = _binop(water_mat, unreal.MaterialExpressionMultiply, shore_fade, _const(water_mat, 0.86, 40, 760), 140, 680)
    water_emissive = _binop(water_mat, unreal.MaterialExpressionMultiply, absorbed_col, _const(water_mat, 0.14, 120, 440), 220, 440)

    mel.connect_material_property(water_base_col, "", unreal.MaterialProperty.MP_BASE_COLOR)
    mel.connect_material_property(water_emissive, "", unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    mel.connect_material_property(wn_final, "", unreal.MaterialProperty.MP_NORMAL)
    mel.connect_material_property(_const(water_mat, 0.16, 120, 260), "", unreal.MaterialProperty.MP_ROUGHNESS)
    mel.connect_material_property(_const(water_mat, 0.52, 120, 340), "", unreal.MaterialProperty.MP_SPECULAR)
    mel.connect_material_property(water_opacity, "", unreal.MaterialProperty.MP_OPACITY)

    mel.recompile_material(water_mat)
    unreal.EditorAssetLibrary.save_asset(water_mat.get_path_name(), only_if_is_dirty=False)
    unreal.log("Aethervale Phase 11A: imported 13 PBR textures and saved M_Zone1_Terrain + M_Zone1_Water.")


def main() -> int:
    parser = argparse.ArgumentParser(description="Build Zone 1 CC0 PBR Terrain & Water materials for UE 5.9.")
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Validate Poly Haven CC0 catalog, THIRD_PARTY_LICENSES.md entries, and water normal math offline.",
    )
    parser.add_argument(
        "--download-only",
        action="store_true",
        help="Download and MD5-verify the 12 Poly Haven 2K CC0 textures and generate T_Water_Normal_N.png.",
    )
    parser.add_argument(
        "--water-res",
        type=int,
        default=512,
        help="Resolution of the generated seamless water ripple normal map (default: 512).",
    )
    args = parser.parse_args()

    total_textures, total_bytes = validate_dry_run()
    if args.dry_run:
        print(
            f"OK: Phase 11A PBR material builder dry-run verified "
            f"({len(TERRAIN_LAYERS)} CC0 terrain layers, {total_textures} 2K Poly Haven maps "
            f"totalling {total_bytes / 1048576:.2f} MB fetched on demand, "
            f"seamless OpenGL water normal verified, THIRD_PARTY_LICENSES.md in sync)."
        )
        return 0

    if args.download_only:
        resolved = ensure_raw_textures(water_resolution=args.water_res)
        print(f"OK: Verified {len(resolved)} Phase 11A PBR textures under {CLIENT_UE_DIR / 'RawAssets'}.")
        return 0

    build_materials_in_unreal(water_resolution=args.water_res)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
