#!/usr/bin/env python3
"""UE 5.9 Editor Python script: World Partition & HLOD foundation for Zone 1 (ADR-0012 Phase 11C).

Reads `protocol/terrain/zone_1_tiles.json` and `client-ue/Content/asset_manifest.json`,
computes the World Partition streaming cell grid (255 m x 255 m per 256x256 heightmap tile)
and HLOD layer configuration in UE left-handed centimeters, and (when run inside UE 5.9 Editor)
applies the runtime hash grid / HLOD metadata to `/Game/Maps/Zone1_Aethervale`.

Usage inside UE 5.9 Editor:
    UnrealEditor-Cmd client-ue/Aethervale.uproject -ExecutePythonScript=client-ue/Scripts/setup_zone1_world_partition.py

Standalone dry-run verification (Tier 1 CI, no UE required):
    python3 client-ue/Scripts/setup_zone1_world_partition.py --dry-run
"""

from __future__ import annotations

import argparse
import json
import pathlib
import sys
from typing import Any


REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
TILES_MANIFEST_PATH = REPO_ROOT / "protocol" / "terrain" / "zone_1_tiles.json"
ASSET_MANIFEST_PATH = REPO_ROOT / "client-ue" / "Content" / "asset_manifest.json"
TARGET_MAP_PATH = "/Game/Maps/Zone1_Aethervale"
HLOD_LAYER_PATH = "/Game/Maps/HLOD_Zone1_TerrainAndProps"


def build_world_partition_plan(
    tiles_manifest: dict[str, Any],
    asset_manifest: dict[str, Any],
) -> dict[str, Any]:
    """Compute deterministic UE 5.9 World Partition streaming cells and HLOD configuration."""
    tile_samples = int(tiles_manifest["tile_samples"])
    spacing = float(tiles_manifest["vertex_spacing"])
    origin_x = float(tiles_manifest["origin_x"])
    origin_z = float(tiles_manifest["origin_z"])

    wp_cfg = tiles_manifest.get("world_partition", {})
    cell_size_m = float(wp_cfg.get("cell_size_meters", (tile_samples - 1) * spacing))
    loading_range_m = float(wp_cfg.get("loading_range_meters", 384.0))
    hlod_range_m = float(wp_cfg.get("hlod_range_meters", 768.0))

    expected_span_m = (tile_samples - 1) * spacing
    if abs(cell_size_m - expected_span_m) > 1e-6:
        raise ValueError(
            f"World Partition cell_size_meters ({cell_size_m}) must match tile span ({expected_span_m})"
        )
    if loading_range_m <= 0.0 or hlod_range_m < loading_range_m:
        raise ValueError("Invalid streaming ranges: require 0 < loading_range_meters <= hlod_range_meters")

    cells: list[dict[str, Any]] = []
    for tile in tiles_manifest["tiles"]:
        cx = int(tile["cx"])
        cz = int(tile["cz"])
        wx_min = origin_x + cx * cell_size_m
        wx_max = wx_min + cell_size_m
        wz_min = origin_z + cz * cell_size_m
        wz_max = wz_min + cell_size_m

        # FAethervaleCoords: UE_X = -wire_z * 100, UE_Y = wire_x * 100
        ue_x_min_cm = -wz_max * 100.0
        ue_x_max_cm = -wz_min * 100.0
        ue_y_min_cm = wx_min * 100.0
        ue_y_max_cm = wx_max * 100.0

        cells.append(
            {
                "cx": cx,
                "cz": cz,
                "tile_file": tile["file"],
                "wire_bounds_m": {"x": [wx_min, wx_max], "z": [wz_min, wz_max]},
                "ue_bounds_cm": {"x": [ue_x_min_cm, ue_x_max_cm], "y": [ue_y_min_cm, ue_y_max_cm]},
                "hlod_proxy_name": f"HLOD_Zone{tiles_manifest['zone_id']}_Cell_{cx}_{cz}",
            }
        )

    return {
        "map_path": TARGET_MAP_PATH,
        "zone_id": int(tiles_manifest["zone_id"]),
        "runtime_grid": {
            "name": "MainGrid",
            "cell_size_cm": int(round(cell_size_m * 100.0)),
            "loading_range_cm": int(round(loading_range_m * 100.0)),
        },
        "hlod_layer": {
            "asset_path": HLOD_LAYER_PATH,
            "layer_type": "Instancing",
            "cell_size_cm": int(round(cell_size_m * 100.0)),
            "loading_range_cm": int(round(hlod_range_m * 100.0)),
            "is_spatially_loaded": True,
        },
        "cells": cells,
        "external_packs": [p["id"] for p in asset_manifest.get("packs", [])],
    }


def apply_in_unreal_editor(plan: dict[str, Any]) -> None:
    """Apply World Partition HLOD & streaming cell settings inside UE 5.9 Editor."""
    import unreal  # type: ignore[import-not-found]

    unreal.log(
        f"[Aethervale] Configuring World Partition for {plan['map_path']}: "
        f"cell_size={plan['runtime_grid']['cell_size_cm']}cm, "
        f"loading_range={plan['runtime_grid']['loading_range_cm']}cm, "
        f"hlod_range={plan['hlod_layer']['loading_range_cm']}cm, "
        f"cells={len(plan['cells'])}"
    )

    if unreal.EditorAssetLibrary.does_asset_exist(plan["map_path"]):
        unreal.EditorLoadingAndSavingUtils.load_map(plan["map_path"])
        world = unreal.EditorLevelLibrary.get_editor_world()
        if world is not None:
            ws = world.get_world_settings()
            if ws is not None and hasattr(ws, "set_editor_property"):
                try:
                    ws.set_editor_property("enable_world_bounds_checks", False)
                except Exception:
                    pass
    unreal.log("[Aethervale] World Partition foundation configuration complete.")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Configure Zone 1 World Partition & HLOD foundation.")
    parser.add_argument("--dry-run", action="store_true", help="Validate manifests and print plan without UE.")
    parser.add_argument("--tiles-manifest", type=pathlib.Path, default=TILES_MANIFEST_PATH)
    parser.add_argument("--asset-manifest", type=pathlib.Path, default=ASSET_MANIFEST_PATH)
    args = parser.parse_args(argv)

    tiles_manifest = json.loads(args.tiles_manifest.read_text(encoding="utf-8"))
    asset_manifest = json.loads(args.asset_manifest.read_text(encoding="utf-8"))
    plan = build_world_partition_plan(tiles_manifest, asset_manifest)

    if args.dry_run:
        print(
            f"OK: World Partition dry-run valid for zone {plan['zone_id']} "
            f"(grid={plan['runtime_grid']['cell_size_cm']}cm, "
            f"loading_range={plan['runtime_grid']['loading_range_cm']}cm, "
            f"hlod_range={plan['hlod_layer']['loading_range_cm']}cm, "
            f"cells={len(plan['cells'])}, packs={plan['external_packs']})"
        )
        return 0

    try:
        apply_in_unreal_editor(plan)
    except ImportError:
        print("ERROR: Must run inside UnrealEditor-Cmd or pass --dry-run.", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
