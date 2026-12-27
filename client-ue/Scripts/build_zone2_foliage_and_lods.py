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
import math
import pathlib
import re
import struct
import zlib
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
UE_ZONE2_TEX_PATH = "/Game/Props/Zone2/Textures"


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
        primary_rgb=(0.26, 0.28, 0.30),   # wet slate river stone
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

    for mask_kind in ("pine", "fern"):
        png_bytes, cov = _generate_foliage_mask_png(mask_kind, size=64)
        if not png_bytes.startswith(b"\x89PNG\r\n\x1a\n"):
            errors.append(f"Invalid PNG header for procedural {mask_kind} foliage mask")
        if not (0.20 <= cov <= 0.80):
            errors.append(f"Procedural {mask_kind} foliage mask coverage out of [0.20, 0.80]: {cov:.3f}")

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


def _encode_rgba_png(width: int, height: int, rgba_rows: list[bytes]) -> bytes:
    """Pure-Python deterministic RGBA PNG encoder (zero Pillow/numpy dependency)."""
    def _chunk(tag: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

    raw = b"".join(b"\x00" + row for row in rgba_rows)
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + _chunk(b"IHDR", ihdr)
        + _chunk(b"IDAT", zlib.compress(raw, level=6))
        + _chunk(b"IEND", b"")
    )


def _generate_foliage_mask_png(kind: str, size: int = 256) -> Tuple[bytes, float]:
    """Generate a crisp feathery pine-needle cluster or sword-fern frond RGBA PNG.

    Returns (png_bytes, opaque_fraction).
    """
    rows: list[bytes] = []
    opaque_pixels = 0
    total_pixels = size * size

    for py in range(size):
        v = py / float(size - 1)  # 0 at top, 1 at bottom stem
        row = bytearray(size * 4)
        for px in range(size):
            u = px / float(size - 1)
            dx = (u - 0.5) * 2.0  # -1..1
            dy = (v - 0.5) * 2.0  # -1..1

            alpha = 0.0
            shade = 0.75
            if kind == "fern":
                # Tapered central rachis + angled pinnate leaflets
                stem = math.exp(-((dx / 0.045) ** 2)) * (1.0 if v > 0.08 else 0.0)
                envelope = max(0.0, math.sin(math.pi * min(1.0, max(0.0, (v - 0.05) / 0.90))))
                leaflet_wave = 0.5 + 0.5 * math.sin((v * 18.0 - abs(dx) * 3.8) * math.pi)
                max_w = 0.88 * (envelope ** 0.7) * (0.45 + 0.55 * leaflet_wave)
                if abs(dx) < max_w and v > 0.05 and v < 0.97:
                    edge = (max_w - abs(dx)) / max(0.04, max_w)
                    alpha = min(1.0, max(stem, edge * 2.6))
                    shade = 0.65 + 0.35 * (1.0 - v * 0.5) * (0.6 + 0.4 * leaflet_wave)
                elif stem > 0.35:
                    alpha = stem
                    shade = 0.55
            else:
                # Multi-sprig evergreen pine-needle bough with radial feathery needles
                r = math.hypot(dx, dy)
                angle = math.atan2(dy, dx)
                # 5 radiating twig clusters + fine pine needles along each angle
                branch_lobe = 0.78 + 0.20 * math.cos(angle * 5.0 + 0.4) + 0.10 * math.sin(angle * 11.0)
                needle_spokes = 0.5 + 0.5 * math.cos(angle * 28.0 + r * 7.5)
                needle_fine = 0.5 + 0.5 * math.sin(angle * 46.0 - r * 11.0)
                boundary = min(0.98, branch_lobe * (0.78 + 0.22 * needle_spokes) * (0.88 + 0.12 * needle_fine))
                if r < boundary:
                    # Slight interior gaps between needle clusters for dappled light
                    gap = 1.0 if (r < 0.24 or needle_spokes > 0.22 or needle_fine > 0.30) else 0.0
                    edge_fade = min(1.0, (boundary - r) * 9.0)
                    alpha = gap * edge_fade
                    shade = 0.58 + 0.42 * min(1.0, r / max(0.2, boundary)) * (0.7 + 0.3 * needle_spokes)

            a_byte = int(max(0.0, min(1.0, alpha)) * 255.0)
            if a_byte >= 90:
                opaque_pixels += 1
            # Neutral-warm sunlit tint (multiplied by material's evergreen base RGB)
            r_byte = int(max(0.0, min(1.0, shade * 0.92)) * 255.0)
            g_byte = int(max(0.0, min(1.0, shade * 1.05)) * 255.0)
            b_byte = int(max(0.0, min(1.0, shade * 0.85)) * 255.0)
            off = px * 4
            row[off] = r_byte
            row[off + 1] = g_byte
            row[off + 2] = b_byte
            row[off + 3] = a_byte
        rows.append(bytes(row))

    return _encode_rgba_png(size, size, rows), opaque_pixels / float(total_pixels)


PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
PNG_IEND = b"IEND\xaeB`\x82"
EMBEDDED_TEX_NAME_RE = re.compile(rb"([a-z0-9_]+-[a-z0-9_]+)\.png")


def extract_embedded_fbx_textures(fbx_path: pathlib.Path, out_dir: pathlib.Path, slot_name: str) -> Dict[str, pathlib.Path]:
    """Extract embedded ProcThreeTree PBR PNGs (albedo/normal/orm) from a binary FBX file.

    ProcThreeTree FBX meshes embed their own 2x2 leaf sprite-atlas RGBA PNGs (`leaf-albedo`,
    `leaf-normal`, `leaf-orm`), bark PBR sets (`bark-albedo/normal/orm`), and stone PBR sets
    (`stone-albedo/normal/orm`). Extracting them directly avoids FBX/Interchange naming drift
    and guarantees the exact UV-matched alpha cutouts reach Unreal Engine.
    """
    data = fbx_path.read_bytes()
    out_dir.mkdir(parents=True, exist_ok=True)
    extracted: Dict[str, pathlib.Path] = {}

    pos = 0
    fallback_idx = 0
    while True:
        start = data.find(PNG_SIGNATURE, pos)
        if start < 0:
            break
        end = data.find(PNG_IEND, start)
        if end < 0:
            break
        end += len(PNG_IEND)
        png_bytes = data[start:end]

        ctx = data[max(0, start - 220):start]
        matches = EMBEDDED_TEX_NAME_RE.findall(ctx)
        if matches:
            tex_key = matches[-1].decode("ascii", errors="ignore").lower()
        else:
            tex_key = f"tex-{fallback_idx}"
        fallback_idx += 1

        safe_key = tex_key.replace("-", "_")
        out_path = out_dir / f"T_Z2_{slot_name}_{safe_key}.png"
        out_path.write_bytes(png_bytes)
        extracted[tex_key] = out_path
        pos = end

    return extracted


def _import_texture_asset(asset_tools, png_path: pathlib.Path, tex_name: str, role: str):
    import unreal  # type: ignore

    t_task = unreal.AssetImportTask()
    t_task.filename = str(png_path)
    t_task.destination_path = UE_ZONE2_TEX_PATH
    t_task.destination_name = tex_name
    t_task.replace_existing = True
    t_task.automated = True
    t_task.save = True
    asset_tools.import_asset_tasks([t_task])

    tex = unreal.load_asset(f"{UE_ZONE2_TEX_PATH}/{tex_name}.{tex_name}")
    if not tex:
        print(f"[WARN] Failed to load imported Zone 2 texture {UE_ZONE2_TEX_PATH}/{tex_name}")
        return None

    if role == "normal":
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_NORMALMAP)
    elif role == "orm":
        tex.set_editor_property("srgb", False)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_MASKS)
    else:
        tex.set_editor_property("srgb", True)
        tex.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_DEFAULT)

    unreal.EditorAssetLibrary.save_loaded_asset(tex)
    return tex


def _import_or_load_foliage_texture(asset_tools, tex_name: str, kind: str):
    tex_dir = ZONE2_CONTENT_DIR / "generated_textures"
    tex_dir.mkdir(parents=True, exist_ok=True)
    png_path = tex_dir / f"{tex_name}.png"
    png_bytes, _ = _generate_foliage_mask_png(kind)
    png_path.write_bytes(png_bytes)
    return _import_texture_asset(asset_tools, png_path, tex_name, "albedo")


def _connect_mat_prop(mel, expr, pin_name: str, prop, fallback_pins: Tuple[str, ...] = (), label: str = "") -> bool:
    for candidate in (pin_name,) + fallback_pins:
        try:
            if mel.connect_material_property(expr, candidate, prop):
                return True
        except Exception:
            pass
    print(f"[WARN] Material property connection failed for {label or prop} (tried pins {(pin_name,) + fallback_pins})")
    return False


def _set_nanite_ism_usage(mat) -> None:
    """Ensure UE 5.9 materials compile ISM + Nanite shader permutations instead of falling back to grey."""
    mat.set_editor_property("used_with_instanced_static_meshes", True)
    try:
        mat.set_editor_property("used_with_nanite", True)
    except Exception:
        pass


def _build_zone2_material(
    asset_tools,
    mat_name: str,
    rgb: Tuple[float, float, float],
    roughness: float,
    two_sided: bool,
    albedo_texture=None,
    normal_texture=None,
    orm_texture=None,
    multiply_albedo_by_rgb: bool = False,
):
    import unreal  # type: ignore

    mel = unreal.MaterialEditingLibrary
    mat_obj_path = f"{UE_ZONE2_MAT_PATH}/{mat_name}.{mat_name}"
    mat = unreal.load_asset(mat_obj_path)
    if not mat:
        mat = asset_tools.create_asset(mat_name, UE_ZONE2_MAT_PATH, unreal.Material, unreal.MaterialFactoryNew())

    mel.delete_all_material_expressions(mat)
    _set_nanite_ism_usage(mat)
    mat.set_editor_property("two_sided", bool(two_sided))

    if albedo_texture is not None:
        albedo_node = mel.create_material_expression(mat, unreal.MaterialExpressionTextureSample, -520, -140)
        albedo_node.set_editor_property("texture", albedo_texture)
        albedo_node.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
        albedo_node.set_editor_property("sampler_source", unreal.SamplerSourceMode.SSM_WRAP_WORLD_GROUP_SETTINGS)

        if multiply_albedo_by_rgb:
            tint_col = mel.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -520, -340)
            tint_col.set_editor_property("constant", unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))
            mul_node = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -240, -180)
            mel.connect_material_expressions(tint_col, "", mul_node, "A")
            mel.connect_material_expressions(albedo_node, "", mul_node, "B")
            _connect_mat_prop(mel, mul_node, "", unreal.MaterialProperty.MP_BASE_COLOR, label=f"{mat_name}.BaseColor")
        else:
            _connect_mat_prop(mel, albedo_node, "", unreal.MaterialProperty.MP_BASE_COLOR, ("RGB",), label=f"{mat_name}.BaseColor")

        if two_sided:
            mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
            mat.set_editor_property("opacity_mask_clip_value", 0.33)
            try:
                mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_TWO_SIDED_FOLIAGE)
            except Exception:
                pass
            _connect_mat_prop(
                mel,
                albedo_node,
                "A",
                unreal.MaterialProperty.MP_OPACITY_MASK,
                ("Alpha",),
                label=f"{mat_name}.OpacityMask",
            )

            # Warm sunlit subsurface scatter from the real needle albedo so canopies glow instead of crushing to black
            sss_tint = mel.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -520, 80)
            sss_tint.set_editor_property("constant", unreal.LinearColor(0.65, 0.78, 0.45, 1.0))
            sss_mul = mel.create_material_expression(mat, unreal.MaterialExpressionMultiply, -240, 40)
            mel.connect_material_expressions(albedo_node, "", sss_mul, "A")
            mel.connect_material_expressions(sss_tint, "", sss_mul, "B")
            try:
                _connect_mat_prop(mel, sss_mul, "", unreal.MaterialProperty.MP_SUBSURFACE_COLOR, label=f"{mat_name}.Subsurface")
            except Exception:
                pass
        else:
            mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    else:
        mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
        base_col = mel.create_material_expression(mat, unreal.MaterialExpressionConstant3Vector, -520, -120)
        base_col.set_editor_property("constant", unreal.LinearColor(rgb[0], rgb[1], rgb[2], 1.0))
        _connect_mat_prop(mel, base_col, "", unreal.MaterialProperty.MP_BASE_COLOR, label=f"{mat_name}.BaseColor")

    if normal_texture is not None:
        norm_node = mel.create_material_expression(mat, unreal.MaterialExpressionTextureSample, -520, 260)
        norm_node.set_editor_property("texture", normal_texture)
        norm_node.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
        norm_node.set_editor_property("sampler_source", unreal.SamplerSourceMode.SSM_WRAP_WORLD_GROUP_SETTINGS)
        _connect_mat_prop(mel, norm_node, "", unreal.MaterialProperty.MP_NORMAL, ("RGB",), label=f"{mat_name}.Normal")

    if orm_texture is not None:
        orm_node = mel.create_material_expression(mat, unreal.MaterialExpressionTextureSample, -520, 460)
        orm_node.set_editor_property("texture", orm_texture)
        orm_node.set_editor_property("sampler_type", unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
        orm_node.set_editor_property("sampler_source", unreal.SamplerSourceMode.SSM_WRAP_WORLD_GROUP_SETTINGS)
        _connect_mat_prop(mel, orm_node, "R", unreal.MaterialProperty.MP_AMBIENT_OCCLUSION, label=f"{mat_name}.AO")
        _connect_mat_prop(mel, orm_node, "G", unreal.MaterialProperty.MP_ROUGHNESS, label=f"{mat_name}.Roughness")
    else:
        rough_node = mel.create_material_expression(mat, unreal.MaterialExpressionConstant, -360, 140)
        rough_node.set_editor_property("r", float(roughness))
        _connect_mat_prop(mel, rough_node, "", unreal.MaterialProperty.MP_ROUGHNESS, label=f"{mat_name}.Roughness")

    spec_node = mel.create_material_expression(mat, unreal.MaterialExpressionConstant, -360, 220)
    spec_node.set_editor_property("r", 0.22 if two_sided else 0.35)
    _connect_mat_prop(mel, spec_node, "", unreal.MaterialProperty.MP_SPECULAR, label=f"{mat_name}.Specular")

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


def _load_embedded_pbr_set(asset_tools, extracted_paths: Dict[str, pathlib.Path], slot_name: str, prefix: str):
    """Import albedo, normal, and ORM textures for a ProcThreeTree material prefix (`bark`, `leaf`, `stone`)."""
    loaded = {}
    for role in ("albedo", "normal", "orm"):
        key = f"{prefix}-{role}"
        png_path = extracted_paths.get(key)
        if png_path and png_path.exists():
            tex_name = f"T_Z2_{slot_name}_{prefix}_{role}"
            loaded[role] = _import_texture_asset(asset_tools, png_path, tex_name, role)
        else:
            loaded[role] = None
    return loaded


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
    extracted_dir = ZONE2_CONTENT_DIR / "extracted_textures"

    # Procedural fallback textures kept only if an FBX lacks an embedded leaf-albedo PNG
    fallback_pine_tex = _import_or_load_foliage_texture(asset_tools, "T_Z2_PineNeedle_Cluster", "pine")
    fallback_fern_tex = _import_or_load_foliage_texture(asset_tools, "T_Z2_FernFrond", "fern")

    imported_count = 0
    for spec in ZONE2_SLOTS:
        src_fbx = ZONE2_CONTENT_DIR / spec.fbx_filename
        embedded_pngs = extract_embedded_fbx_textures(src_fbx, extracted_dir, spec.slot_name)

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

        # Import embedded ProcThreeTree PBR textures and wire real UV-matched bark/leaf/stone materials
        if spec.category == "trees":
            primary_pbr = _load_embedded_pbr_set(asset_tools, embedded_pngs, spec.slot_name, "bark")
            secondary_pbr = _load_embedded_pbr_set(asset_tools, embedded_pngs, spec.slot_name, "leaf")
            sec_albedo = secondary_pbr["albedo"] or fallback_pine_tex
            primary_mat = _build_zone2_material(
                asset_tools,
                f"M_Z2_{spec.slot_name}_Primary",
                spec.primary_rgb,
                spec.roughness,
                two_sided=False,
                albedo_texture=primary_pbr["albedo"],
                normal_texture=primary_pbr["normal"],
                orm_texture=primary_pbr["orm"],
                multiply_albedo_by_rgb=False,
            )
            secondary_mat = _build_zone2_material(
                asset_tools,
                f"M_Z2_{spec.slot_name}_Secondary",
                spec.secondary_rgb,
                spec.roughness,
                two_sided=True,
                albedo_texture=sec_albedo,
                normal_texture=secondary_pbr["normal"],
                orm_texture=secondary_pbr["orm"],
                multiply_albedo_by_rgb=(secondary_pbr["albedo"] is None),
            )
        elif spec.category == "shrubs":
            leaf_pbr = _load_embedded_pbr_set(asset_tools, embedded_pngs, spec.slot_name, "leaf")
            leaf_albedo = leaf_pbr["albedo"] or fallback_fern_tex
            primary_mat = _build_zone2_material(
                asset_tools,
                f"M_Z2_{spec.slot_name}_Primary",
                spec.primary_rgb,
                spec.roughness,
                two_sided=True,
                albedo_texture=leaf_albedo,
                normal_texture=leaf_pbr["normal"],
                orm_texture=leaf_pbr["orm"],
                multiply_albedo_by_rgb=(leaf_pbr["albedo"] is None),
            )
            secondary_mat = primary_mat
        else:
            stone_pbr = _load_embedded_pbr_set(asset_tools, embedded_pngs, spec.slot_name, "stone")
            primary_mat = _build_zone2_material(
                asset_tools,
                f"M_Z2_{spec.slot_name}_Primary",
                spec.primary_rgb,
                spec.roughness,
                two_sided=False,
                albedo_texture=stone_pbr["albedo"],
                normal_texture=stone_pbr["normal"],
                orm_texture=stone_pbr["orm"],
                multiply_albedo_by_rgb=False,
            )
            secondary_mat = primary_mat

        static_mats = list(mesh.get_editor_property("static_materials"))
        slot_summary = []
        if not static_mats:
            mesh.set_material(0, primary_mat)
            slot_summary.append("0:default->Primary")
        else:
            for slot_idx, smat in enumerate(static_mats):
                slot_label = str(smat.material_slot_name).lower()
                is_foliage = any(k in slot_label for k in ("leaf", "leaves", "needle", "foliage", "frond", "canopy"))
                if is_foliage or (spec.category == "trees" and slot_idx > 0):
                    mesh.set_material(slot_idx, secondary_mat)
                    slot_summary.append(f"{slot_idx}:{slot_label}->Secondary")
                else:
                    mesh.set_material(slot_idx, primary_mat)
                    slot_summary.append(f"{slot_idx}:{slot_label}->Primary")

        unreal.EditorAssetLibrary.save_loaded_asset(mesh)
        imported_count += 1
        print(
            f"[OK] Imported {UE_ZONE2_PATH}/{spec.slot_name} "
            f"(slots={max(1, len(static_mats))}: {', '.join(slot_summary)}; "
            f"embedded_textures={len(embedded_pngs)})"
        )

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
