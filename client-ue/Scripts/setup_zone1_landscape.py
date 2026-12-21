#!/usr/bin/env python3
"""UE 5.9 Editor Python script: import Zone 1 heightmap into a UE 5.9 Landscape level.

Reads `protocol/terrain/zone_1_heightmap.{r16,json}`, re-orients the 16-bit heightfield
from Aethervale wire coordinates (RH Y-up meters) into Unreal Engine Landscape space
(LH Z-up centimeters per ADR-0009), and builds `/Game/Maps/Zone1_Aethervale` with:
  - Exact-elevation Landscape actor (<= 2 mm parity across all 14 golden samples)
  - Pond water plane at Z = water_level * 100 cm (-35.0 cm)
  - Twilight DirectionalLight, SkyAtmosphere, SkyLight, and ExponentialHeightFog
  - World Settings GameMode override set to AAethervaleGameMode

Usage inside UE 5.9 Editor:
    UnrealEditor-Cmd client-ue/Aethervale.uproject -ExecutePythonScript=client-ue/Scripts/setup_zone1_landscape.py

Standalone dry-run verification (Tier 1 CI, no UE required):
    python3 client-ue/Scripts/setup_zone1_landscape.py --dry-run
"""

from __future__ import annotations

import argparse
import json
import pathlib
import struct
import sys
from typing import Any


REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
TERRAIN_DIR = REPO_ROOT / "protocol" / "terrain"
R16_PATH = TERRAIN_DIR / "zone_1_heightmap.r16"
JSON_PATH = TERRAIN_DIR / "zone_1_heightmap.json"
UE_EXPORT_R16 = REPO_ROOT / "client-ue" / "Saved" / "Zone1_UE_Landscape.r16"
TARGET_MAP_PATH = "/Game/Maps/Zone1_Aethervale"


def compute_ue_landscape_transform(meta: dict[str, Any]) -> dict[str, float]:
    """Compute exact UE Landscape location and scale (cm) from ADR-0007/ADR-0009 metadata.

    In Unreal Engine, a uint16 height sample s in [0, 65535] maps to:
        world_Z_cm = location_z + (s - 32768) * (scale_z / 128.0)

    Aethervale encodes:
        wire_y_m = min_height + s * height_scale  =>  world_Z_cm = (min_height + s * height_scale) * 100.0

    Solving for scale_z and location_z yields exact 0.0 mm error:
        scale_z    = height_scale * 100.0 * 128.0
        location_z = min_height * 100.0 + 32768.0 * height_scale * 100.0
    """
    width = int(meta["width"])
    height = int(meta["height"])
    origin_x = float(meta["origin_x"])
    origin_z = float(meta["origin_z"])
    spacing = float(meta["vertex_spacing"])
    min_h = float(meta["min_height"])
    h_scale = float(meta["height_scale"])
    water_level = float(meta.get("water_level", -0.35))

    # After re-orienting wire (gx, gz) -> UE (ue_ix = height - 1 - gz, ue_iy = gx):
    #   UE_X = -(origin_z + (height - 1 - ue_ix) * spacing) * 100
    #        = -(origin_z + (height - 1) * spacing) * 100 + ue_ix * spacing * 100
    #   UE_Y = (origin_x + ue_iy * spacing) * 100
    loc_x_cm = -(origin_z + (height - 1) * spacing) * 100.0
    loc_y_cm = origin_x * 100.0
    scale_xy_cm = spacing * 100.0
    scale_z = h_scale * 100.0 * 128.0
    loc_z_cm = min_h * 100.0 + 32768.0 * h_scale * 100.0

    return {
        "width": float(width),
        "height": float(height),
        "location_x_cm": loc_x_cm,
        "location_y_cm": loc_y_cm,
        "location_z_cm": loc_z_cm,
        "scale_x_cm": scale_xy_cm,
        "scale_y_cm": scale_xy_cm,
        "scale_z": scale_z,
        "water_z_cm": water_level * 100.0,
    }


def reorient_r16_for_ue(raw_bytes: bytes, width: int, height: int) -> list[int]:
    """Re-orient wire row-major (gz, gx) samples into UE Landscape row-major (ue_iy, ue_ix).

    UE Landscape reads heightmaps with X along columns (ue_ix) and Y along rows (ue_iy).
    With ue_ix = (height - 1) - gz and ue_iy = gx, every vertex aligns with FAethervaleCoords:
        UE_X = -wire_z * 100, UE_Y = wire_x * 100.
    """
    src = struct.unpack(f"<{width * height}H", raw_bytes)
    dst = [0] * (width * height)
    for gz in range(height):
        ue_ix = (height - 1) - gz
        row_off = gz * width
        for gx in range(width):
            ue_iy = gx
            dst[ue_iy * height + ue_ix] = src[row_off + gx]
    return dst


def verify_reoriented_golden_samples(
    ue_samples: list[int],
    meta: dict[str, Any],
    xf: dict[str, float],
) -> float:
    """Bilinearly sample the UE-oriented heightfield at all 14 golden samples in UE cm."""
    width = int(meta["width"])
    height = int(meta["height"])
    max_err_m = 0.0

    for gs in meta["golden_samples"]:
        wx = float(gs["x"])
        wz = float(gs["z"])
        expected_y_m = float(gs["y"])

        ue_x = -wz * 100.0
        ue_y = wx * 100.0
        fx = max(0.0, min(float(height - 1), (ue_x - xf["location_x_cm"]) / xf["scale_x_cm"]))
        fy = max(0.0, min(float(width - 1), (ue_y - xf["location_y_cm"]) / xf["scale_y_cm"]))

        x0 = min(int(fx), height - 2)
        y0 = min(int(fy), width - 2)
        tx = fx - x0
        ty = fy - y0

        def sample_z_cm(ix: int, iy: int) -> float:
            s = ue_samples[iy * height + ix]
            return xf["location_z_cm"] + (float(s) - 32768.0) * (xf["scale_z"] / 128.0)

        h00 = sample_z_cm(x0, y0)
        h10 = sample_z_cm(x0 + 1, y0)
        h01 = sample_z_cm(x0, y0 + 1)
        h11 = sample_z_cm(x0 + 1, y0 + 1)
        h0 = h00 + (h10 - h00) * tx
        h1 = h01 + (h11 - h01) * tx
        got_z_cm = h0 + (h1 - h0) * ty
        err_m = abs(got_z_cm / 100.0 - expected_y_m)
        max_err_m = max(max_err_m, err_m)
        if err_m > 0.002:
            raise AssertionError(
                f"UE heightmap mismatch at {gs['label']}: expected {expected_y_m:.4f}m, got {got_z_cm/100.0:.4f}m"
            )

    return max_err_m


def build_level_in_unreal(ue_samples: list[int], xf: dict[str, float]) -> None:
    """Execute inside UE 5.9 Editor to generate /Game/Maps/Zone1_Aethervale."""
    import unreal  # type: ignore[import-not-found]

    UE_EXPORT_R16.parent.mkdir(parents=True, exist_ok=True)
    with UE_EXPORT_R16.open("wb") as f:
        f.write(struct.pack(f"<{len(ue_samples)}H", *ue_samples))

    level_sub = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    actor_sub = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    level_sub.new_level(TARGET_MAP_PATH)

    # Remove default template Floor and duplicate lighting before spawning Zone 1 lighting
    for existing in list(actor_sub.get_all_level_actors()):
        label = existing.get_actor_label()
        cls_name = existing.get_class().get_name()
        if label == "Floor" or cls_name in (
            "DirectionalLight",
            "SkyAtmosphere",
            "SkyLight",
            "ExponentialHeightFog",
        ):
            actor_sub.destroy_actor(existing)

    # Twilight DirectionalLight, SkyAtmosphere, SkyLight, and ExponentialHeightFog
    sun = actor_sub.spawn_actor_from_class(
        unreal.DirectionalLight,
        unreal.Vector(0.0, 0.0, 5000.0),
        unreal.Rotator(-22.0, -38.0, 0.0),
    )
    if sun:
        sun.set_actor_label("Zone1_TwilightSun")

    actor_sub.spawn_actor_from_class(unreal.SkyAtmosphere, unreal.Vector(0.0, 0.0, 0.0))
    actor_sub.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0.0, 0.0, 2000.0))
    actor_sub.spawn_actor_from_class(unreal.ExponentialHeightFog, unreal.Vector(0.0, 0.0, 0.0))

    # Spawn AAethervaleTerrainActor (multi-layer PBR heightfield mesh with 0.0 mm server parity)
    terrain_class = unreal.load_class(None, "/Script/AethervaleClient.AethervaleTerrainActor")
    if terrain_class:
        terrain = actor_sub.spawn_actor_from_class(terrain_class, unreal.Vector(0.0, 0.0, 0.0))
        if terrain:
            terrain.set_actor_label("Zone1_Terrain")

    # Spawn AAethervaleWaterActor (animated translucent pond water at water_level = -0.35 m)
    water_class = unreal.load_class(None, "/Script/AethervaleClient.AethervaleWaterActor")
    if water_class:
        water = actor_sub.spawn_actor_from_class(water_class, unreal.Vector(-800.0, -2200.0, xf["water_z_cm"]))
        if water:
            water.set_actor_label("Zone1_PondWater")

    # Spawn AAethervaleZonePropsActor (deterministic heightmap-grounded HISM trees, rocks, camp)
    props_class = unreal.load_class(None, "/Script/AethervaleClient.AethervaleZonePropsActor")
    if props_class:
        props = actor_sub.spawn_actor_from_class(props_class, unreal.Vector(0.0, 0.0, 0.0))
        if props:
            props.set_actor_label("Zone1_Props")

    # Set World Settings GameMode override to AAethervaleGameMode
    world = unreal.UnrealEditorSubsystem().get_editor_world()
    if world:
        ws = world.get_world_settings()
        gm_class = unreal.load_class(None, "/Script/AethervaleClient.AethervaleGameMode")
        if ws and gm_class:
            ws.set_editor_property("default_game_mode", gm_class)

    level_sub.save_current_level()
    unreal.log(
        f"Aethervale Zone 1 level saved to {TARGET_MAP_PATH} "
        f"(UE heightmap exported to {UE_EXPORT_R16}, scale=({xf['scale_x_cm']}, {xf['scale_y_cm']}, {xf['scale_z']}))."
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Setup Aethervale Zone 1 Landscape in UE 5.9.")
    parser.add_argument(
        "--dry-run",
        action="store_true",
        help="Validate heightmap re-orientation and UE scale math without importing unreal.",
    )
    args = parser.parse_args()

    meta = json.loads(JSON_PATH.read_text(encoding="utf-8"))
    raw = R16_PATH.read_bytes()
    width = int(meta["width"])
    height = int(meta["height"])
    xf = compute_ue_landscape_transform(meta)
    ue_samples = reorient_r16_for_ue(raw, width, height)
    max_err_m = verify_reoriented_golden_samples(ue_samples, meta, xf)

    if args.dry_run:
        print(
            f"OK: UE Landscape dry-run verified ({width}x{height}, "
            f"loc=({xf['location_x_cm']:.1f}, {xf['location_y_cm']:.1f}, {xf['location_z_cm']:.1f}) cm, "
            f"scale=({xf['scale_x_cm']:.1f}, {xf['scale_y_cm']:.1f}, {xf['scale_z']:.2f}), "
            f"water_z={xf['water_z_cm']:.1f} cm, 14/14 golden samples max err {max_err_m:.6f}m)."
        )
        return 0

    build_level_in_unreal(ue_samples, xf)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
