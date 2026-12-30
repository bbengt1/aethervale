#!/usr/bin/env python3
"""Bake the M20 walkable-border approaches and corridor halves (ADR-0023 section 8.2).

Starts from the ungraded synthetic heightmaps produced by
generate_zone_1_heightmap.py / generate_zone_2_heightmap.py, applies the
graded city-road approaches and the corridor halves, and rewrites the .r16
files, their sha256 values, golden samples and tile manifests.

  python3 protocol/terrain/grade_zone_borders.py          # rewrite
  python3 protocol/terrain/grade_zone_borders.py --check  # exit 1 if stale

City roads (z1_z3, z2_z3): grading starts at local Z = -70 in Zone 1 / 2 and
runs 70 m to Kingsmarket's edge. The road profile interpolates linearly from
the starting centerline height to 0 m. Inside the core the road blends to the
original terrain over lateral offsets 4..8 m, and over the first 10 m of the
approach. Both blends use smoothstep.
East road (z1_z2): the corridor interpolates linearly along X between the two
edge heights at the same lateral offset, within the 8 m corridor width.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import struct
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import generate_zone_1_heightmap as g1  # noqa: E402
import generate_zone_2_heightmap as g2  # noqa: E402

W = 256
MIN_H = -10.0
SCALE = 0.001
ORIGINS = {1: (0.0, 0.0), 2: (240.0, 0.0), 3: (120.0, -240.0)}
CITY_START_Z = -70.0
CITY_GRADE_LEN = 70.0
CITY_INNER_BLEND = 10.0
ROAD_HALF = 4.0
BLEND_OUTER = 8.0


def zone_3_grid() -> list[int]:
    raw = (HERE / 'zone_3_heightmap.r16').read_bytes()
    return list(struct.unpack(f'<{W * W}H', raw))


def synth_grid(zone: int) -> list[int]:
    gen = g1 if zone == 1 else g2
    grid = []
    for iz in range(W):
        wz = -128.0 + iz
        for ix in range(W):
            wx = -128.0 + ix
            grid.append(gen.encode_u16(gen.synth_height(wx, wz)))
    return grid


def dec(v: int) -> float:
    return MIN_H + v * SCALE


def enc(h: float) -> int:
    return max(0, min(65535, round((h - MIN_H) / SCALE)))


def cell(grid: list[int], x: int, z: int) -> float:
    return dec(grid[(z + 128) * W + (x + 128)])


def set_cell(grid: list[int], x: int, z: int, h: float) -> None:
    grid[(z + 128) * W + (x + 128)] = enc(h)


def links() -> dict:
    return json.loads((HERE / "zone_links.json").read_text(encoding="utf-8"))


def smoothstep(t: float) -> float:
    t = max(0.0, min(1.0, t))
    return t * t * (3.0 - 2.0 * t)


def lateral_weight(lat: float) -> float:
    a = abs(lat)
    return 1.0 - smoothstep((a - ROAD_HALF) / (BLEND_OUTER - ROAD_HALF))


def grade(grids: dict[int, list[int]]) -> None:
    base = {z: list(g) for z, g in grids.items()}
    for link in links()["links"]:
        za, zb = link["zone_ids"]
        (sx, sz), (ex, ez) = link["start"], link["end"]
        if link["id"] == "z1_z2":
            # East road along world X at world Z = 0.
            for lat in range(-4, 5):
                h_a = cell(base[za], 100, lat)
                h_b = cell(base[zb], -100, lat)
                for u in range(0, 41):
                    wx = sx + u
                    h = h_a + (h_b - h_a) * (u / 40.0)
                    for zone in (za, zb):
                        lx = int(round(wx - ORIGINS[zone][0]))
                        lz = int(round(lat - ORIGINS[zone][1]))
                        if abs(lx) <= 127 and abs(lz) <= 127 and abs(lx) > 100:
                            set_cell(grids[zone], lx, lz, h)
            continue
        # City road along world Z, from a Zone 1/2 mouth to Kingsmarket.
        cx = sx  # world X of the centerline
        start_local_x = int(round(cx - ORIGINS[za][0]))
        h0 = cell(base[za], start_local_x, int(CITY_START_Z))
        for wz_i in range(int(CITY_START_Z + ORIGINS[za][1]), int(ez) - 1, -1):
            wz = float(wz_i)
            s = CITY_START_Z - wz + 0.0  # distance from local Z = -70 of the source zone
            s = (-70.0 - ORIGINS[za][1]) - wz
            if s <= 0.0:
                continue
            profile = h0 + (0.0 - h0) * min(1.0, s / CITY_GRADE_LEN)
            w_long = smoothstep(s / CITY_INNER_BLEND)
            for lat in range(-8, 9):
                wx = cx + lat
                for zone in (za, zb):
                    lx = int(round(wx - ORIGINS[zone][0]))
                    lz = int(round(wz - ORIGINS[zone][1]))
                    if not (abs(lx) <= 127 and abs(lz) <= 127):
                        continue
                    inside_core = abs(lx) <= 100 and abs(lz) <= 100
                    if inside_core:
                        if zone != za:
                            continue  # Kingsmarket is flat; nothing to grade inside it
                        w = lateral_weight(lat) * w_long
                        if w <= 0.0:
                            continue
                        orig = cell(base[zone], lx, lz)
                        set_cell(grids[zone], lx, lz, orig + (profile - orig) * w)
                    else:
                        # Corridor half outside the core: road surface across the width.
                        if abs(lat) <= ROAD_HALF and (abs(lx) > 100 or abs(lz) > 100):
                            # Only the corridor strip beyond the owning zone's edge.
                            set_cell(grids[zone], lx, lz, profile)


def sha(raw: bytes) -> str:
    return hashlib.sha256(raw).hexdigest()


def refresh_meta(zone: int, grid: list[int], raw: bytes) -> dict[pathlib.Path, str]:
    out = {}
    digest = sha(raw)
    gen = g1 if zone == 1 else g2
    meta_path = HERE / (f"zone_{zone}_heightmap.json" if zone != 3 else "zone_3.json")
    meta = json.loads(meta_path.read_text(encoding="utf-8"))
    meta["heightmap_sha256"] = digest
    if zone != 3:
        for sample in meta.get("golden_samples", []):
            sample["y"] = round(gen.sample_bilinear(grid, sample["x"], sample["z"]), 6)
    out[meta_path] = json.dumps(meta, indent=2) + "\n"
    tiles_path = HERE / f"zone_{zone}_tiles.json"
    if tiles_path.exists():
        tiles = json.loads(tiles_path.read_text(encoding="utf-8"))
        for t in tiles.get("tiles", []):
            if t.get("file") == f"zone_{zone}_heightmap.r16":
                t["sha256"] = digest
        out[tiles_path] = json.dumps(tiles, indent=2) + "\n"
    zone_path = HERE / f"zone_{zone}.json"
    ztext = zone_path.read_text(encoding="utf-8")
    zmeta = json.loads(ztext)
    if "heightmap_sha256" in zmeta:
        old = zmeta["heightmap_sha256"]
        ztext = ztext.replace(old, digest)
    out[zone_path] = ztext
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    grids = {1: synth_grid(1), 2: synth_grid(2), 3: zone_3_grid()}
    grade(grids)
    stale = []
    for zone in (1, 2, 3):
        raw = struct.pack(f"<{W * W}H", *grids[zone])
        r16 = HERE / f"zone_{zone}_heightmap.r16"
        files = refresh_meta(zone, grids[zone], raw)
        if args.check:
            if r16.read_bytes() != raw:
                stale.append(r16.name)
            for p, text in files.items():
                if p.read_text(encoding="utf-8") != text:
                    stale.append(p.name)
        else:
            r16.write_bytes(raw)
            for p, text in files.items():
                p.write_text(text, encoding="utf-8")
            print(f"zone {zone}: sha256={sha(raw)[:12]}...")
    if stale:
        print("out of date: " + ", ".join(stale), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
