#!/usr/bin/env python3
"""Generate the `colliders` array in protocol/terrain/zone_<n>.json (ADR-0022, M19.1).

Usage:
    python3 protocol/terrain/generate_zone_colliders.py          # rewrite zone files
    python3 protocol/terrain/generate_zone_colliders.py --check  # exit 1 if out of date

Footprints are measured from the meshes built in
client-ue/Source/AethervaleClient/Private/AethervaleWorldObjectActor.cpp.
They are written below in Unreal actor-local meters (ue_x forward, ue_y right)
and converted to wire-local meters with the ADR-0009 mapping:
    wire_x = ue_y, wire_z = -ue_x.

Placements mirror build_zone_1_world_objects / build_zone_2_world_objects in
server/src/zone/mod.rs. A server unit test fails if the two drift apart.
Harvest nodes get no collider: they are small and vanish when gathered.
"""

import argparse
import json
import math
import struct
import sys
from pathlib import Path

TERRAIN_DIR = Path(__file__).resolve().parent
COLLIDERS_VERSION = 1
# The client embeds world objects 6 cm into the ground.
EMBED = 0.06
# Extend the band below the base so a mover standing slightly downhill still collides.
BELOW_GROUND = 0.5


def obb(part, ue_x, ue_y, size_x, size_y, top, linked=True):
    return {"part": part, "type": "obb", "lx": ue_y, "lz": -ue_x,
            "half_w": size_y / 2.0, "half_d": size_x / 2.0, "top": top, "linked": linked}


def circle(part, ue_x, ue_y, diameter, top, linked=True):
    return {"part": part, "type": "circle", "lx": ue_y, "lz": -ue_x,
            "r": diameter / 2.0, "top": top, "linked": linked}


BENCH = [obb("", 0.0, 0.0, 0.52, 1.70, 0.99)]  # BenchSeat 0.52 x 1.70, BenchBack top 0.99
GATE = [
    # Only the leaf carries world_object_id, so only the leaf switches with door state.
    obb("leaf", 0.0, 0.0, 0.18, 1.92, 2.22),  # GateLeaf 1.92 wide, braces 0.18 thick
    obb("post_left", 0.0, -1.10, 0.46, 0.46, 2.60, False),  # PlinthLeft + PostLeft
    obb("post_right", 0.0, 1.10, 0.46, 0.46, 2.60, False),
    obb("fence_left", 0.0, -1.945, 0.22, 1.23, 1.78, False),  # plinth edge 1.33 to WingPost edge 2.56
    obb("fence_right", 0.0, 1.945, 0.22, 1.23, 1.78, False),
]

FOOTPRINTS = {
    "sanctuary_bench": BENCH,
    "outpost_bench": BENCH,
    "campfire_stool": [circle("", 0.0, 0.0, 0.56, 0.46)],  # StoolTop
    "tavern_chair": [obb("", 0.0, 0.0, 0.56, 0.56, 1.07)],  # ChairSeat, ChairBack top
    "sanctuary_gate": GATE,
    "outpost_gate": GATE,
    "station_alchemy": [obb("", 0.0, 0.0, 0.82, 1.55, 0.865)],  # TableTop
    "station_forge": [
        obb("hearth", -0.14, -0.24, 1.14, 1.25, 2.71),  # ForgeHearthBase + ForgeBackWall
        obb("anvil", 0.18, 0.85, 0.46, 0.90, 0.85),  # AnvilStump + AnvilBody + AnvilHorn (0.40..1.30)
    ],
}

# (world_object_id, template_id, x, z, yaw_radians)
PLACEMENTS = {
    1: [
        (3000001, "sanctuary_bench", -3.0, -7.5, 0.0),
        (3000002, "campfire_stool", 3.0, -7.5, 0.0),
        (3000003, "tavern_chair", 0.0, -9.0, 0.0),
        (3000004, "sanctuary_gate", 0.0, -14.0, 0.0),
        (3000008, "station_alchemy", -7.5, -7.0, 0.4),
        (3000009, "station_forge", 7.5, -7.0, -0.4),
    ],
    2: [
        (3000101, "outpost_bench", -3.5, -7.5, 0.0),
        (3000102, "campfire_stool", 3.5, -7.5, 0.0),
        (3000103, "outpost_gate", 0.0, -13.5, 0.0),
        (3000108, "station_alchemy", -8.0, -7.0, 0.3),
        (3000109, "station_forge", 8.0, -7.0, -0.3),
    ],
}


def load_height(zone_id):
    meta = json.loads((TERRAIN_DIR / f"zone_{zone_id}_heightmap.json").read_text(encoding="utf-8"))
    raw = (TERRAIN_DIR / meta["heightmap_file"]).read_bytes()
    w, h = meta["width"], meta["height"]
    grid = struct.unpack(f"<{w * h}H", raw)

    def cell(ix, iz):
        return meta["min_height"] + grid[iz * w + ix] * meta["height_scale"]

    def height(x, z):
        gx = min(max((x - meta["origin_x"]) / meta["vertex_spacing"], 0.0), w - 1.0)
        gz = min(max((z - meta["origin_z"]) / meta["vertex_spacing"], 0.0), h - 1.0)
        x0, z0 = int(math.floor(gx)), int(math.floor(gz))
        x1, z1 = min(x0 + 1, w - 1), min(z0 + 1, h - 1)
        tx, tz = gx - x0, gz - z0
        a = cell(x0, z0) + (cell(x1, z0) - cell(x0, z0)) * tx
        b = cell(x0, z1) + (cell(x1, z1) - cell(x0, z1)) * tx
        return a + (b - a) * tz

    return height


def rnd(v):
    return round(v, 4) + 0.0


def build(zone_id):
    height = load_height(zone_id)
    out = []
    for oid, template, x, z, yaw in PLACEMENTS[zone_id]:
        base = height(x, z)
        c, s = math.cos(yaw), math.sin(yaw)
        for f in FOOTPRINTS[template]:
            cid = f"z{zone_id}_{template}" + (f"_{f['part']}" if f["part"] else "")
            entry = {
                "id": cid,
                "type": f["type"],
                "x": rnd(x + f["lx"] * c + f["lz"] * s),
                "z": rnd(z - f["lx"] * s + f["lz"] * c),
            }
            if f["type"] == "circle":
                entry["r"] = rnd(f["r"])
            else:
                entry["half_w"] = rnd(f["half_w"])
                entry["half_d"] = rnd(f["half_d"])
                entry["yaw_deg"] = rnd(math.degrees(yaw))
            entry["y_min"] = rnd(base - BELOW_GROUND)
            entry["y_max"] = rnd(base + f["top"] - EMBED)
            if f["linked"]:
                entry["world_object_id"] = oid
            entry["source"] = template
            out.append(entry)
    return out


def render(zone_id, meta):
    meta = dict(meta)
    meta["colliders_version"] = COLLIDERS_VERSION
    meta["colliders"] = build(zone_id)
    return json.dumps(meta, indent=2) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--check", action="store_true", help="fail if zone files are out of date")
    args = ap.parse_args()
    stale = []
    for zone_id in sorted(PLACEMENTS):
        path = TERRAIN_DIR / f"zone_{zone_id}.json"
        old = path.read_text(encoding="utf-8")
        new = render(zone_id, json.loads(old))
        if args.check:
            if old != new:
                stale.append(path.name)
        elif old != new:
            path.write_text(new, encoding="utf-8")
        print(f"{path.name}: {len(build(zone_id))} colliders")
    if stale:
        print("out of date: " + ", ".join(stale) + " (run generate_zone_colliders.py)", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
