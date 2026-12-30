#!/usr/bin/env python3
"""Bake the M20 walkable-border approaches and corridor halves (ADR-0023 section 8.2).

Starts from the ungraded synthetic heightmaps produced by
generate_zone_1_heightmap.py / generate_zone_2_heightmap.py, applies the
graded approaches and the corridor halves, and rewrites the .r16
files, their sha256 values, golden samples and tile manifests.

  python3 protocol/terrain/grade_zone_borders.py          # rewrite
  python3 protocol/terrain/grade_zone_borders.py --check  # exit 1 if stale

City roads (z1_z3, z2_z3): grading starts at local Z = -70 in Zone 1 / 2 and
runs 70 m to Kingsmarket's edge. The road profile interpolates linearly from
the starting centerline height to 0 m. Inside the core the road blends to the
original terrain over lateral offsets 4..32 m, and over the first 12 m of the
approach. All blends use smoothstep.
East road (z1_z2): the corridor interpolates linearly along X between the two
edge heights at the same lateral offset. Its approaches interpolate over 50 m
from the inner terrain to those edge heights.
Side bands are additionally relaxed where needed to stay below the side-band
slope limit in zone_links.json.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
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
CITY_INNER_BLEND = 12.0
ROAD_HALF = 4.0
BLEND_OUTER = 32
SIDE_BUFFER = 0
EAST_APPROACH = 50
APPROACH_LENGTH = 30


def approach_length(link_id: str) -> int:
    return EAST_APPROACH if link_id == "z1_z2" else APPROACH_LENGTH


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


def local_point(link: dict, zone: int, u: int, lat: int) -> tuple[int, int]:
    (sx, sz), (ex, ez) = link["start"], link["end"]
    length = math.hypot(ex - sx, ez - sz)
    ux, uz = (ex - sx) / length, (ez - sz) / length
    return (int(round(sx + ux * u - uz * lat - ORIGINS[zone][0])),
            int(round(sz + uz * u + ux * lat - ORIGINS[zone][1])))


def in_grid(link: dict, zone: int, u: int, lat: int) -> bool:
    lx, lz = local_point(link, zone, u, lat)
    return -128 <= lx <= 127 and -128 <= lz <= 127


def index(link: dict, zone: int, u: int, lat: int) -> int:
    lx, lz = local_point(link, zone, u, lat)
    if not in_grid(link, zone, u, lat):
        raise ValueError(f"{link['id']}: zone {zone} point u={u}, lateral={lat} is outside the heightmap")
    return (lz + 128) * W + (lx + 128)


CORNER_GRADIENTS = (
    ((-1, 1, 0, 0), (-1, 0, 1, 0)),
    ((-1, 1, 0, 0), (0, -1, 0, 1)),
    ((0, 0, -1, 1), (-1, 0, 1, 0)),
    ((0, 0, -1, 1), (0, -1, 0, 1)),
)


def relax_side_bands(grids: dict[int, list[int]], link: dict, limit_deg: float) -> None:
    """Reduce side-band slopes while keeping the 8 m road surface fixed."""
    limit = math.tan(math.radians(limit_deg - 1.5))
    outer = BLEND_OUTER + SIDE_BUFFER
    length = int(round(math.hypot(link["end"][0] - link["start"][0],
                                  link["end"][1] - link["start"][1])))
    alen = approach_length(link["id"])
    for end_i, zone in enumerate(link["zone_ids"]):
        lo, hi = (-alen, length // 2) if end_i == 0 else (length // 2, length + alen)
        grid = grids[zone]
        for sign in (-1, 1):
            lats = [sign * v for v in range(int(ROAD_HALF), outer + 1)
                    if in_grid(link, zone, lo, sign * v) and in_grid(link, zone, hi, sign * v)]
            ids = [[index(link, zone, u, v) for v in lats] for u in range(lo, hi + 1)]
            heights = {i: dec(grid[i]) for row in ids for i in row}
            cells = []
            for r in range(len(ids) - 1):
                for c in range(len(lats) - 1):
                    corners = (ids[r][c], ids[r][c + 1], ids[r + 1][c], ids[r + 1][c + 1])
                    mobile = (int(c != 0), 1, int(c != 0), 1)
                    cells.append((corners, mobile))

            def project(item) -> bool:
                corners, mobile = item
                changed = False
                for xg, yg in CORNER_GRADIENTS:
                    vals = [heights[i] for i in corners]
                    gx = sum(vals[k] * xg[k] for k in range(4))
                    gy = sum(vals[k] * yg[k] for k in range(4))
                    norm = math.hypot(gx, gy)
                    if norm <= limit + 1e-6:
                        continue
                    rx, ry = gx * (1.0 - limit / norm), gy * (1.0 - limit / norm)
                    aa = sum(mobile[k] * xg[k] * xg[k] for k in range(4))
                    bb = sum(mobile[k] * xg[k] * yg[k] for k in range(4))
                    cc = sum(mobile[k] * yg[k] * yg[k] for k in range(4))
                    det = aa * cc - bb * bb
                    p = (cc * rx - bb * ry) / det
                    q = (aa * ry - bb * rx) / det
                    for k in range(4):
                        if mobile[k]:
                            heights[corners[k]] -= p * xg[k] + q * yg[k]
                    changed = True
                return changed

            neighbors = {}
            for n, (corners, _) in enumerate(cells):
                for i in corners:
                    neighbors.setdefault(i, []).append(n)

            def violated(item) -> bool:
                vals = [heights[i] for i in item[0]]
                for xg, yg in CORNER_GRADIENTS:
                    gx = sum(vals[k] * xg[k] for k in range(4))
                    gy = sum(vals[k] * yg[k] for k in range(4))
                    if math.hypot(gx, gy) > limit + 1e-6:
                        return True
                return False

            active = list(range(len(cells)))
            for iteration in range(2000):
                active = [n for n in active if project(cells[n])]
                if not active:
                    # A cell excluded earlier may have changed through a neighbor.
                    active = [n for n, item in enumerate(cells) if violated(item)]
                    if not active:
                        break
                else:
                    nxt = set(active)
                    for n in active:
                        corners, mobile = cells[n]
                        for i, movable in zip(corners, mobile):
                            if movable:
                                nxt.update(neighbors[i])
                    active = sorted(nxt)
            else:
                raise RuntimeError(f"{link['id']}: side-band grading did not converge in zone {zone}")
            for i, h in heights.items():
                grid[i] = enc(h)


def grade(grids: dict[int, list[int]]) -> None:
    doc = links()
    # Kingsmarket's terrain beyond its core is flat at 0 m. Restore that base
    # around the corridors so repeated bakes produce the same heightmap.
    for link in doc["links"]:
        if link["zone_ids"][1] == 3:
            for u in range(13, 40):
                for lat in range(-BLEND_OUTER - SIDE_BUFFER, BLEND_OUTER + SIDE_BUFFER + 1):
                    if in_grid(link, 3, u, lat):
                        grids[3][index(link, 3, u, lat)] = enc(0.0)

    base = {z: list(g) for z, g in grids.items()}

    def put(link, zone, u, lat, profile, weight):
        if weight <= 0.0 or not in_grid(link, zone, u, lat):
            return
        i = index(link, zone, u, lat)
        orig = dec(base[zone][i])
        grids[zone][i] = enc(orig + (profile - orig) * weight)

    def get(link, zone, u, lat):
        return dec(base[zone][index(link, zone, u, lat)])

    for link in doc["links"]:
        za, zb = link["zone_ids"]
        lats = range(-BLEND_OUTER + 1, BLEND_OUTER)
        if link["id"] == "z1_z2":
            for lat in lats:
                cl = max(-4, min(4, lat))
                w = lateral_weight(lat)
                ha, hb = get(link, za, 0, cl), get(link, zb, 40, cl)
                for u in range(0, 21):
                    put(link, za, u, lat, ha + (hb - ha) * (u / 40.0), w)
                for u in range(20, 41):
                    put(link, zb, u, lat, ha + (hb - ha) * (u / 40.0), w)
                for zone, mouth, sign, edge in ((za, 0, -1, ha), (zb, 40, 1, hb)):
                    inner_lat = lat if in_grid(link, zone, mouth + sign * EAST_APPROACH, lat) else cl
                    inner = get(link, zone, mouth + sign * EAST_APPROACH, inner_lat)
                    for d in range(1, EAST_APPROACH):
                        t = 1.0 - d / EAST_APPROACH
                        profile = inner + (edge - inner) * t
                        # Fade the side blend out toward the inner end so the
                        # approach sides meet the original terrain continuously.
                        weight = w if abs(lat) <= ROAD_HALF else w * smoothstep(t / 0.2)
                        put(link, zone, mouth + sign * d, lat, profile, weight)
            continue

        cx = link["start"][0]
        start_local_x = int(round(cx - ORIGINS[za][0]))
        h0 = cell(base[za], start_local_x, int(CITY_START_Z))
        for u in range(-APPROACH_LENGTH + 1, 41):
            s = u + APPROACH_LENGTH
            profile = h0 + (0.0 - h0) * min(1.0, s / CITY_GRADE_LEN)
            w_long = smoothstep(s / CITY_INNER_BLEND)
            zones = (za,) if u <= 20 else (zb,)
            if u == 20:
                zones = (za, zb)
            for zone in zones:
                if zone == zb and u >= 40:
                    continue
                for lat in lats:
                    put(link, zone, u, lat, profile, lateral_weight(lat) * w_long)

    for link in doc["links"]:
        relax_side_bands(grids, link, float(doc["side_band_max_slope_deg"]))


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
