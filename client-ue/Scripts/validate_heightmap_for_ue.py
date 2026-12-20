#!/usr/bin/env python3
"""Validate protocol/terrain/zone_1_heightmap.{r16,json} for UE 5.9 Landscape import.

Runs standalone in Tier 1 CI (standard Python 3) and will be imported by Phase 8B's
UE 5.9 Editor Python Landscape builder (`setup_zone1_landscape.py`).
"""

from __future__ import annotations

import hashlib
import json
import math
import pathlib
import struct
import sys


def sample_height_wire(
    samples: tuple[int, ...],
    width: int,
    height: int,
    origin_x: float,
    origin_z: float,
    vertex_spacing: float,
    min_height: float,
    height_scale: float,
    wx: float,
    wz: float,
) -> float:
    fx = max(0.0, min(float(width - 1), (wx - origin_x) / vertex_spacing))
    fz = max(0.0, min(float(height - 1), (wz - origin_z) / vertex_spacing))
    x0 = int(math.floor(fx))
    z0 = int(math.floor(fz))
    x1 = min(x0 + 1, width - 1)
    z1 = min(z0 + 1, height - 1)
    tx = fx - x0
    tz = fz - z0

    def at(gx: int, gz: int) -> float:
        return min_height + samples[gz * width + gx] * height_scale

    h00 = at(x0, z0)
    h10 = at(x1, z0)
    h01 = at(x0, z1)
    h11 = at(x1, z1)
    hx0 = h00 + (h10 - h00) * tx
    hx1 = h01 + (h11 - h01) * tx
    return hx0 + (hx1 - hx0) * tz


def main() -> int:
    repo_root = pathlib.Path(__file__).resolve().parents[2]
    terrain_dir = repo_root / "protocol" / "terrain"
    meta_path = terrain_dir / "zone_1_heightmap.json"
    meta = json.loads(meta_path.read_text(encoding="utf-8"))

    r16_path = terrain_dir / meta["heightmap_file"]
    raw = r16_path.read_bytes()
    actual_sha = hashlib.sha256(raw).hexdigest()
    expected_sha = meta["heightmap_sha256"]
    if actual_sha != expected_sha:
        print(f"ERROR: sha256 mismatch: expected {expected_sha}, got {actual_sha}", file=sys.stderr)
        return 1

    width = int(meta["width"])
    height = int(meta["height"])
    expected_bytes = width * height * 2
    if len(raw) != expected_bytes:
        print(f"ERROR: expected {expected_bytes} bytes, got {len(raw)}", file=sys.stderr)
        return 1

    samples = struct.unpack(f"<{width * height}H", raw)
    golden = meta["golden_samples"]
    max_err = 0.0
    for sample in golden:
        got = sample_height_wire(
            samples,
            width,
            height,
            float(meta["origin_x"]),
            float(meta["origin_z"]),
            float(meta["vertex_spacing"]),
            float(meta["min_height"]),
            float(meta["height_scale"]),
            float(sample["x"]),
            float(sample["z"]),
        )
        err = abs(got - float(sample["y"]))
        max_err = max(max_err, err)
        if err > 0.002:
            print(
                f"ERROR: golden sample {sample['label']} drifted by {err:.6f}m (> 0.002m)",
                file=sys.stderr,
            )
            return 1

    print(
        f"OK: zone_1_heightmap.r16 verified ({width}x{height}, sha256 ok, "
        f"{len(golden)}/14 golden samples within 0.002m; max err {max_err:.6f}m)."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
