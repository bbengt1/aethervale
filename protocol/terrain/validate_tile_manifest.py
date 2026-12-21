#!/usr/bin/env python3
"""Canonical chunked heightmap tile manifest & seam-parity validator (ADR-0012 Phase 11C).

Validates `protocol/terrain/zone_<id>_tiles.json` and all referenced `.r16` tile files:
  - Schema version, numeric parameters, unique (cx, cz) tile coordinates, safe relative filenames
  - Exact byte size (tile_samples * tile_samples * 2) and SHA-256 for every tile
  - Byte-identical shared boundary vertices across every adjacent east-west and north-south seam

Usage:
    python3 protocol/terrain/validate_tile_manifest.py
    python3 protocol/terrain/validate_tile_manifest.py path/to/zone_1_tiles.json
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import pathlib
import re
import struct
import sys
from typing import Any


SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
DEFAULT_MANIFEST = pathlib.Path(__file__).resolve().parent / "zone_1_tiles.json"


class TileManifestError(RuntimeError):
    """Raised when a tile manifest or its seam invariants fail validation."""


def _is_finite_number(value: Any) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(float(value))


def _resolve_tile_file(manifest_dir: pathlib.Path, rel_file: str) -> pathlib.Path:
    if not isinstance(rel_file, str) or not rel_file.strip():
        raise TileManifestError("Tile 'file' must be a non-empty relative path")
    norm = rel_file.replace("\\", "/")
    if norm.startswith("/") or re.match(r"^[A-Za-z]:", norm):
        raise TileManifestError(f"Tile 'file' must be relative, got: {rel_file!r}")
    parts = [p for p in norm.split("/") if p not in ("", ".")]
    if any(p == ".." for p in parts):
        raise TileManifestError(f"Tile 'file' must not contain '..': {rel_file!r}")
    root = manifest_dir.resolve()
    resolved = (root / pathlib.Path(*parts)).resolve()
    if resolved != root and not resolved.is_relative_to(root):
        raise TileManifestError(f"Tile 'file' escapes manifest directory: {rel_file!r}")
    return resolved


def validate_tile_manifest(manifest_path: pathlib.Path) -> dict[str, Any]:
    """Validate manifest, tile binaries, SHA-256 digests, and shared boundary seams."""
    if not manifest_path.is_file():
        raise TileManifestError(f"Tile manifest not found: {manifest_path}")

    try:
        data = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise TileManifestError(f"Failed to parse {manifest_path}: {exc}") from exc

    if not isinstance(data, dict):
        raise TileManifestError("Manifest root must be a JSON object")
    if data.get("schema_version") != 1:
        raise TileManifestError(f"Unsupported schema_version: {data.get('schema_version')!r}")

    zone_id = data.get("zone_id")
    if not isinstance(zone_id, int) or isinstance(zone_id, bool) or zone_id < 1:
        raise TileManifestError(f"Invalid zone_id: {zone_id!r}")

    tile_samples = data.get("tile_samples")
    if not isinstance(tile_samples, int) or isinstance(tile_samples, bool) or tile_samples < 2:
        raise TileManifestError(f"Invalid tile_samples (must be int >= 2): {tile_samples!r}")

    if data.get("format") != "u16_le":
        raise TileManifestError(f"Unsupported heightmap format: {data.get('format')!r} (expected 'u16_le')")

    for key in ("vertex_spacing", "height_scale"):
        if not _is_finite_number(data.get(key)) or float(data[key]) <= 0.0:
            raise TileManifestError(f"'{key}' must be a positive finite number")

    for key in ("min_height", "water_level", "origin_x", "origin_z"):
        if not _is_finite_number(data.get(key)):
            raise TileManifestError(f"'{key}' must be a finite number")

    tiles = data.get("tiles")
    if not isinstance(tiles, list) or not tiles:
        raise TileManifestError("'tiles' must be a non-empty list")

    manifest_dir = manifest_path.resolve().parent
    expected_bytes = tile_samples * tile_samples * 2
    grid: dict[tuple[int, int], tuple[int, ...]] = {}

    for idx, entry in enumerate(tiles):
        if not isinstance(entry, dict):
            raise TileManifestError(f"Tile entry #{idx} must be a JSON object")
        cx = entry.get("cx")
        cz = entry.get("cz")
        if (
            not isinstance(cx, int)
            or isinstance(cx, bool)
            or not isinstance(cz, int)
            or isinstance(cz, bool)
        ):
            raise TileManifestError(f"Tile entry #{idx} must have integer cx, cz")
        coord = (cx, cz)
        if coord in grid:
            raise TileManifestError(f"Duplicate tile coordinate: {coord}")

        expected_sha = entry.get("sha256")
        if not isinstance(expected_sha, str) or not SHA256_RE.match(expected_sha):
            raise TileManifestError(f"Tile {coord} must declare a 64-char lowercase hex sha256")

        tile_path = _resolve_tile_file(manifest_dir, entry.get("file", ""))
        if not tile_path.is_file():
            raise TileManifestError(f"Tile {coord} file not found: {tile_path}")

        raw = tile_path.read_bytes()
        if len(raw) != expected_bytes:
            raise TileManifestError(
                f"Tile {coord} byte size mismatch: expected {expected_bytes}, got {len(raw)}"
            )
        actual_sha = hashlib.sha256(raw).hexdigest()
        if actual_sha != expected_sha:
            raise TileManifestError(
                f"Tile {coord} SHA-256 mismatch: expected {expected_sha}, got {actual_sha}"
            )

        samples = struct.unpack(f"<{tile_samples * tile_samples}H", raw)
        grid[coord] = samples

    # Validate shared boundary vertices across all neighboring tiles (byte-identical u16).
    seams_checked = 0
    n = tile_samples
    for (cx, cz), samples in sorted(grid.items()):
        east = grid.get((cx + 1, cz))
        if east is not None:
            seams_checked += 1
            for gz in range(n):
                left_val = samples[gz * n + (n - 1)]
                right_val = east[gz * n + 0]
                if left_val != right_val:
                    raise TileManifestError(
                        f"East-West seam mismatch between tiles ({cx},{cz}) and ({cx + 1},{cz}) "
                        f"at gz={gz}: {left_val} != {right_val}"
                    )

        south = grid.get((cx, cz + 1))
        if south is not None:
            seams_checked += 1
            for gx in range(n):
                top_val = samples[(n - 1) * n + gx]
                bottom_val = south[0 * n + gx]
                if top_val != bottom_val:
                    raise TileManifestError(
                        f"North-South seam mismatch between tiles ({cx},{cz}) and ({cx},{cz + 1}) "
                        f"at gx={gx}: {top_val} != {bottom_val}"
                    )

    cell_span = (tile_samples - 1) * float(data["vertex_spacing"])
    min_cx = min(c[0] for c in grid)
    max_cx = max(c[0] for c in grid)
    min_cz = min(c[1] for c in grid)
    max_cz = max(c[1] for c in grid)

    return {
        "zone_id": zone_id,
        "tile_samples": tile_samples,
        "tile_count": len(grid),
        "seams_checked": seams_checked,
        "cell_span_meters": cell_span,
        "world_bounds_x": (
            float(data["origin_x"]) + min_cx * cell_span,
            float(data["origin_x"]) + (max_cx + 1) * cell_span,
        ),
        "world_bounds_z": (
            float(data["origin_z"]) + min_cz * cell_span,
            float(data["origin_z"]) + (max_cz + 1) * cell_span,
        ),
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Validate Aethervale chunked terrain tile manifest.")
    parser.add_argument(
        "manifest",
        nargs="?",
        type=pathlib.Path,
        default=DEFAULT_MANIFEST,
        help="Path to zone_<id>_tiles.json (default: protocol/terrain/zone_1_tiles.json)",
    )
    args = parser.parse_args(argv)
    try:
        summary = validate_tile_manifest(args.manifest)
    except TileManifestError as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1

    print(
        f"OK: zone {summary['zone_id']} tile manifest valid "
        f"({summary['tile_count']} tile(s), {summary['seams_checked']} seam(s) verified, "
        f"cell_span={summary['cell_span_meters']:.1f}m, "
        f"X={summary['world_bounds_x']}, Z={summary['world_bounds_z']})"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
