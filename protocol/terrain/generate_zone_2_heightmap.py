#!/usr/bin/env python3
"""Generate or refresh Aethervale Zone 2 (Ashenwood Hollow) heightmap & manifests (ADR-0015).

Usage:
  # Generate deterministic Zone 2 heightmap (.r16) + metadata (.json) + tile manifest:
  python3 protocol/terrain/generate_zone_2_heightmap.py

  # Refresh golden_samples + sha256 from an existing zone_2_heightmap.r16:
  python3 protocol/terrain/generate_zone_2_heightmap.py --refresh-golden
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import pathlib
import struct

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
R16_PATH = SCRIPT_DIR / "zone_2_heightmap.r16"
JSON_PATH = SCRIPT_DIR / "zone_2_heightmap.json"
ZONE_JSON_PATH = SCRIPT_DIR / "zone_2.json"
TILES_JSON_PATH = SCRIPT_DIR / "zone_2_tiles.json"

WIDTH = 256
HEIGHT = 256
ORIGIN_X = -128.0
ORIGIN_Z = -128.0
VERTEX_SPACING = 1.0
MIN_HEIGHT = -10.0
HEIGHT_SCALE = 0.001  # 1 mm vertical resolution over [-10.0, 55.535] m
WATER_LEVEL = -0.60

PLAYABLE_BOUNDS = {
    "min_x": -100.0,
    "max_x": 100.0,
    "min_z": -100.0,
    "max_z": 100.0,
}

GOLDEN_COORDS = [
    ("sanctuary_origin", 0.0, 0.0),
    ("portal_z2_to_z1", -14.0, 12.0),
    ("portal_z2_arrival", -9.0, 9.0),
    ("ranger_lyra", -5.0, -4.0),
    ("quartermaster_bram", 5.0, -4.0),
    ("ashen_stalker_1", 24.0, -18.0),
    ("ashen_stalker_2", -26.0, -22.0),
    ("ashen_stalker_3", 18.0, 26.0),
    ("mossback_golem_1", -34.0, 24.0),
    ("mossback_golem_2", 36.0, -32.0),
    ("hollow_ravager_ruins", 0.0, -58.0),
    ("mossy_creek_basin", -42.0, -12.0),
    ("basalt_rim_north", 0.0, -88.0),
    ("subtexel_mid", 16.45, -27.35),
    ("subtexel_creek_bank", -36.25, -9.8),
]

PATHS = [
    {
        "name": "sanctuary_to_northern_ruins",
        "width": 3.6,
        "points": [[0.0, 0.0], [0.0, -20.0], [0.0, -40.0], [0.0, -58.0]],
    },
    {
        "name": "sanctuary_to_east_stalkers",
        "width": 3.2,
        "points": [[0.0, 0.0], [14.0, -10.0], [24.0, -18.0], [36.0, -32.0]],
    },
    {
        "name": "sanctuary_to_west_golems",
        "width": 3.0,
        "points": [[0.0, 0.0], [-14.0, 12.0], [-24.0, 18.0], [-34.0, 24.0]],
    },
    {
        "name": "sanctuary_to_south_glade",
        "width": 3.0,
        "points": [[0.0, 0.0], [10.0, 14.0], [18.0, 26.0]],
    },
]


def smoothstep(edge0: float, edge1: float, x: float) -> float:
    if edge1 <= edge0:
        return 1.0 if x >= edge1 else 0.0
    t = max(0.0, min(1.0, (x - edge0) / (edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)


def hash2(ix: int, iz: int) -> float:
    n = (ix * 374761393 + iz * 668265263) ^ 0x27D4EB2D
    n = ((n ^ (n >> 13)) * 1274126177) & 0xFFFFFFFF
    n = n ^ (n >> 16)
    return (n & 0xFFFFFF) / float(0x1000000)


def value_noise(x: float, z: float) -> float:
    ix = math.floor(x)
    iz = math.floor(z)
    fx = x - ix
    fz = z - iz
    ux = fx * fx * (3.0 - 2.0 * fx)
    uz = fz * fz * (3.0 - 2.0 * fz)
    v00 = hash2(ix, iz)
    v10 = hash2(ix + 1, iz)
    v01 = hash2(ix, iz + 1)
    v11 = hash2(ix + 1, iz + 1)
    a = v00 + (v10 - v00) * ux
    b = v01 + (v11 - v01) * ux
    return (a + (b - a) * uz) * 2.0 - 1.0


def fbm(x: float, z: float, octaves: int = 4) -> float:
    total = 0.0
    amp = 0.5
    freq = 1.0
    norm = 0.0
    for _ in range(octaves):
        total += value_noise(x * freq, z * freq) * amp
        norm += amp
        amp *= 0.5
        freq *= 2.03
    return total / norm


def ridged_fbm(x: float, z: float, octaves: int = 3) -> float:
    total = 0.0
    amp = 0.5
    freq = 1.0
    norm = 0.0
    for _ in range(octaves):
        n = 1.0 - abs(value_noise(x * freq, z * freq))
        total += (n * n) * amp
        norm += amp
        amp *= 0.5
        freq *= 2.07
    return total / norm


def synth_height(x: float, z: float) -> float:
    """Ashenwood Hollow: shadowed basalt basin, mossy creek, northern ruins plateau."""
    h_detail = (
        2.4 * fbm(x * 0.024 - 4.3, z * 0.024 + 6.1, octaves=4)
        + 0.55 * fbm(x * 0.08 + 2.7, z * 0.08 - 3.9, octaves=3)
    )

    gaussians = [
        (-42.0, -12.0, 14.0, 11.0, -4.4),  # mossy creek basin
        (0.0, -58.0, 18.0, 16.0, 5.2),    # northern basalt ruins plateau (Hollow Ravager)
        (36.0, -32.0, 20.0, 18.0, 6.1),   # northeast basalt crag
        (-34.0, 24.0, 22.0, 18.0, 4.8),   # southwest mossback ridge
        (28.0, 32.0, 20.0, 22.0, 3.9),    # southeast twilight knoll
        (-28.0, -38.0, 18.0, 16.0, 4.4),  # northwest shadowed spur
    ]
    h_gauss = 0.0
    for cx, cz, rx, rz, height in gaussians:
        dx = x - cx
        dz = z - cz
        h_gauss += height * math.exp(-((dx * dx) / (2.0 * rx * rx) + (dz * dz) / (2.0 * rz * rz)))

    # Steep basalt crater rim enclosing Ashenwood Hollow
    r_origin = math.hypot(x, z)
    rim_mask = smoothstep(68.0, 118.0, r_origin)
    ridge_variation = 0.70 + 0.80 * ridged_fbm(x * 0.035 - 9.0, z * 0.035 + 5.0, octaves=3)
    h_rim = rim_mask * 25.0 * ridge_variation

    # Level sanctuary clearing (r <= 18.5 m covers origin, NPCs, arrival (-9,9), and portal (-14,12))
    r_sanctuary = math.hypot(x, z)
    w_sanctuary = smoothstep(18.5, 28.0, r_sanctuary)

    return (h_detail + h_gauss + h_rim) * w_sanctuary


def encode_u16(height_m: float) -> int:
    q = round((height_m - MIN_HEIGHT) / HEIGHT_SCALE)
    return max(0, min(65535, q))


def decode_u16(val: int) -> float:
    return MIN_HEIGHT + val * HEIGHT_SCALE


def sample_bilinear(grid: list[int], x: float, z: float) -> float:
    if not math.isfinite(x):
        x = 0.0
    if not math.isfinite(z):
        z = 0.0
    x = max(PLAYABLE_BOUNDS["min_x"], min(PLAYABLE_BOUNDS["max_x"], x))
    z = max(PLAYABLE_BOUNDS["min_z"], min(PLAYABLE_BOUNDS["max_z"], z))

    gx = max(0.0, min(float(WIDTH - 1), (x - ORIGIN_X) / VERTEX_SPACING))
    gz = max(0.0, min(float(HEIGHT - 1), (z - ORIGIN_Z) / VERTEX_SPACING))

    x0 = int(math.floor(gx))
    z0 = int(math.floor(gz))
    x1 = min(x0 + 1, WIDTH - 1)
    z1 = min(z0 + 1, HEIGHT - 1)

    tx = gx - x0
    tz = gz - z0

    h00 = decode_u16(grid[z0 * WIDTH + x0])
    h10 = decode_u16(grid[z0 * WIDTH + x1])
    h01 = decode_u16(grid[z1 * WIDTH + x0])
    h11 = decode_u16(grid[z1 * WIDTH + x1])

    hx0 = h00 + (h10 - h00) * tx
    hx1 = h01 + (h11 - h01) * tx
    return hx0 + (hx1 - hx0) * tz


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--refresh-golden",
        action="store_true",
        help="Read existing zone_2_heightmap.r16 and update golden_samples + sha256 in JSON.",
    )
    args = parser.parse_args()

    if args.refresh_golden:
        raw = R16_PATH.read_bytes()
        expected = WIDTH * HEIGHT * 2
        if len(raw) != expected:
            raise SystemExit(f"Expected {expected} bytes in {R16_PATH}, got {len(raw)}")
        grid = list(struct.unpack(f"<{WIDTH * HEIGHT}H", raw))
    else:
        grid = []
        for iz in range(HEIGHT):
            wz = ORIGIN_Z + iz * VERTEX_SPACING
            for ix in range(WIDTH):
                wx = ORIGIN_X + ix * VERTEX_SPACING
                grid.append(encode_u16(synth_height(wx, wz)))
        raw = struct.pack(f"<{WIDTH * HEIGHT}H", *grid)
        R16_PATH.write_bytes(raw)

    sha256 = hashlib.sha256(raw).hexdigest()
    golden_samples = []
    for label, x, z in GOLDEN_COORDS:
        y = round(sample_bilinear(grid, x, z), 6)
        golden_samples.append({"label": label, "x": x, "z": z, "y": y})

    meta = {
        "schema_version": 2,
        "zone_id": 2,
        "name": "Ashenwood Hollow",
        "heightmap_file": "zone_2_heightmap.r16",
        "heightmap_sha256": sha256,
        "format": "u16_le",
        "width": WIDTH,
        "height": HEIGHT,
        "origin_x": ORIGIN_X,
        "origin_z": ORIGIN_Z,
        "vertex_spacing": VERTEX_SPACING,
        "min_height": MIN_HEIGHT,
        "height_scale": HEIGHT_SCALE,
        "bounds": PLAYABLE_BOUNDS,
        "water_level": WATER_LEVEL,
        "paths": PATHS,
        "golden_samples": golden_samples,
    }
    meta_text = json.dumps(meta, indent=2) + "\n"
    JSON_PATH.write_text(meta_text, encoding="utf-8")
    # Keep the M19.1 collider data (generate_zone_colliders.py) in zone_2.json.
    import generate_zone_colliders
    ZONE_JSON_PATH.write_text(generate_zone_colliders.render(2, meta), encoding="utf-8")

    tiles_manifest = {
        "schema_version": 1,
        "zone_id": 2,
        "name": "Ashenwood Hollow",
        "tile_samples": WIDTH,
        "vertex_spacing": int(VERTEX_SPACING),
        "format": "u16_le",
        "min_height": int(MIN_HEIGHT),
        "height_scale": HEIGHT_SCALE,
        "water_level": WATER_LEVEL,
        "origin_x": int(ORIGIN_X),
        "origin_z": int(ORIGIN_Z),
        "world_partition": {
            "cell_size_meters": WIDTH - 1,
            "loading_range_meters": 384,
            "hlod_range_meters": 768,
        },
        "tiles": [
            {
                "cx": 0,
                "cz": 0,
                "file": "zone_2_heightmap.r16",
                "sha256": sha256,
            }
        ],
    }
    TILES_JSON_PATH.write_text(json.dumps(tiles_manifest, indent=2) + "\n", encoding="utf-8")

    min_h = decode_u16(min(grid))
    max_h = decode_u16(max(grid))
    print(f"Wrote {R16_PATH.name} ({len(raw)} bytes, sha256={sha256[:12]}..., y=[{min_h:.3f}, {max_h:.3f}] m)")
    print(f"Wrote {JSON_PATH.name}, {ZONE_JSON_PATH.name}, and {TILES_JSON_PATH.name} ({len(golden_samples)} golden samples)")


if __name__ == "__main__":
    main()
