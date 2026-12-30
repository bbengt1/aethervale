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

Solid scenery comes from client-ue/Source/AethervaleClient/Private/
AethervaleZonePropsActor.cpp (camp landmarks) and biome_scatter_baked.json
(trees and boulders, see bake_biome_scatter.py). Grass, shrubs and ferns
do not block. Scenery entries have no world_object_id.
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
    "mailbox": [circle("", 0.0, 0.0, 0.35, 1.45)],  # Mailbox post
    "station_forge": [
        obb("hearth", -0.14, -0.24, 1.14, 1.25, 2.71),  # ForgeHearthBase + ForgeBackWall
        obb("anvil", 0.18, 0.85, 0.46, 0.90, 0.85),  # AnvilStump + AnvilBody + AnvilHorn (0.40..1.30)
    ],
}

# Interaction line of sight. Blocked by solid, opaque surfaces at least 2 m tall
# and wider than a person (Architect ruling). Every structure part and every
# scenery or scatter type must be declared here; anything else fails the bake.
STRUCTURE_BLOCKS_LOS = {
    ("sanctuary_bench", ""): False,
    ("outpost_bench", ""): False,
    ("campfire_stool", ""): False,
    ("tavern_chair", ""): False,
    ("sanctuary_gate", "leaf"): True,
    ("sanctuary_gate", "post_left"): False,
    ("sanctuary_gate", "post_right"): False,
    ("sanctuary_gate", "fence_left"): False,
    ("sanctuary_gate", "fence_right"): False,
    ("outpost_gate", "leaf"): True,
    ("outpost_gate", "post_left"): False,
    ("outpost_gate", "post_right"): False,
    ("outpost_gate", "fence_left"): False,
    ("outpost_gate", "fence_right"): False,
    ("station_alchemy", ""): False,
    ("mailbox", ""): False,
    ("station_forge", "hearth"): False,
    ("station_forge", "anvil"): False,
}

SCENERY_BLOCKS_LOS = {
    "campfire": False,
    "signpost": False,
    "crate": False,
    "tent": True,
    "portal_pillar": False,
    "ruin_pillar": False,
    "pine": False,
    "oak": False,
    "boulder": False,
}


def declared_blocks_los(table, key, category):
    if key not in table:
        raise ValueError(f"unknown {category} type for blocks_los: {key!r}")
    value = table[key]
    if not isinstance(value, bool):
        raise ValueError(f"{category} type {key!r} must declare blocks_los as true or false")
    return value


# (world_object_id, template_id, x, z, yaw_radians)
PLACEMENTS = {
    1: [
        (3000001, "sanctuary_bench", -3.0, -7.5, 0.0),
        (3000002, "campfire_stool", 3.0, -7.5, 0.0),
        (3000003, "tavern_chair", 0.0, -9.0, 0.0),
        (3000004, "sanctuary_gate", 0.0, -14.0, 0.0),
        (3000008, "station_alchemy", -7.5, -7.0, 0.4),
        (3000009, "station_forge", 7.5, -7.0, -0.4),
        (3000010, "mailbox", 0.0, 5.0, 0.0),
    ],
    2: [
        (3000101, "outpost_bench", -3.5, -7.5, 0.0),
        (3000102, "campfire_stool", 3.5, -7.5, 0.0),
        (3000103, "outpost_gate", 0.0, -13.5, 0.0),
        (3000108, "station_alchemy", -8.0, -7.0, 0.3),
        (3000109, "station_forge", 8.0, -7.0, -0.3),
        (3000110, "mailbox", -3.0, 3.0, 0.0),
    ],
}


# Scenery sizes are nominal: the visible mesh depends on which asset tier
# (Fab, CC0, engine fallback) the client has.
TRUNK_R = {"pine": 0.25, "oak": 0.28}  # times instance scale
BOULDER_R = 0.55  # times mean horizontal scale


def s_circle(name, kind, x, z, r, top):
    return {"name": name, "kind": kind, "x": x, "z": z, "r": r, "top": top}


def s_box(name, kind, x, z, half_w, half_d, ue_yaw, top):
    return {"name": name, "kind": kind, "x": x, "z": z, "half_w": half_w, "half_d": half_d,
            "yaw_deg": -ue_yaw, "top": top}


def portal_pillars(x, z):
    # BuildRunestonePortal: pillars 1.45 m either side along UE X (wire Z).
    return [s_circle("portal_pillar_north", "portal_pillar", x, z - 1.45, 0.4, 3.0),
            s_circle("portal_pillar_south", "portal_pillar", x, z + 1.45, 0.4, 3.0)]


def ruin_pillars():
    out = []
    for i in range(6):
        a = 2.0 * math.pi * i / 6 + 0.35
        out.append(s_circle(f"ruin_pillar_{i}", "ruin_pillar", math.cos(a) * 11.5,
                            -58.0 + math.sin(a) * 11.5, 0.5, 4.4 if i % 2 == 0 else 2.9))
    return out


SCENERY = {
    1: [
        s_circle("campfire", "campfire", -1.2, -5.2, 0.75, 0.7),
        s_circle("signpost", "signpost", 6.4, 1.6, 0.12, 2.4),
        s_circle("crate_1", "crate", -4.8, 2.6, 0.4, 1.3),
        s_circle("crate_2", "crate", -5.12, 1.66, 0.33, 0.7),
        # SM_Tent is 2.4 m along UE X (wire Z) and 2.3 m along UE Y (wire X).
        s_box("tent", "tent", -6.6, -1.2, 1.1, 1.2, 20.0, 1.85),
    ] + portal_pillars(58.0, -52.0),
    2: [
        s_circle("campfire", "campfire", 0.0, 1.8, 0.8, 0.7),
        s_circle("crate_1", "crate", 7.0, 2.5, 0.4, 0.8),
        s_circle("crate_2", "crate", 6.72, 1.58, 0.33, 0.65),
    ] + portal_pillars(-14.0, 12.0) + ruin_pillars(),
}


PLAYER_RADIUS_FOR_ROADS = 0.4
APPROACH_LENGTH = 30.0
EAST_APPROACH_LENGTH = 50.0


def approach_length(link_id):
    return EAST_APPROACH_LENGTH if link_id == "z1_z2" else APPROACH_LENGTH


def _link_roads():
    """Road segments (world coords, half width) for corridors and their approaches."""
    links = json.loads((TERRAIN_DIR / "zone_links.json").read_text(encoding="utf-8"))
    origins = {}
    for z in (1, 2, 3):
        origins[z] = json.loads((TERRAIN_DIR / f"zone_{z}.json").read_text(encoding="utf-8"))["world_origin"]
    roads = []
    for link in links["links"]:
        (sx, sz), (ex, ez) = link["start"], link["end"]
        length = math.hypot(ex - sx, ez - sz)
        ux, uz = (ex - sx) / length, (ez - sz) / length
        approach = approach_length(link["id"])
        a = (sx - ux * approach, sz - uz * approach)
        b = (ex + ux * approach, ez + uz * approach)
        roads.append((link["zone_ids"], a, b, link["width"] / 2.0))
    return origins, roads


def _seg_dist(px, pz, a, b):
    ax, az = a
    bx, bz = b
    dx, dz = bx - ax, bz - az
    t = max(0.0, min(1.0, ((px - ax) * dx + (pz - az) * dz) / (dx * dx + dz * dz)))
    return math.hypot(px - ax - t * dx, pz - az - t * dz)


def cleared_border_props(zone_id, scenery):
    """ADR-0023 section 8.2: ids of scenery blocking the approaches and mouths.
    Written to the zone file as corridor_cleared_props; server and client drop these."""
    origins, roads = _link_roads()
    cleared = []
    for e in scenery:
        if str(e.get("source", "")).startswith("scenery:") and "r" in e:
            ox, oz = origins[zone_id]
            wx, wz = e["x"] + ox, e["z"] + oz
            for zones, a, b, half in roads:
                if zone_id in zones and _seg_dist(wx, wz, a, b) < half + e["r"] + PLAYER_RADIUS_FOR_ROADS:
                    cleared.append(e["id"])
                    break
    return cleared


def build_scenery(zone_id, height):
    items = list(SCENERY[zone_id])
    baked = json.loads((TERRAIN_DIR / "biome_scatter_baked.json").read_text(encoding="utf-8"))
    seen_indices = set()
    for kind, x, z, sx, sy, sz, i in baked[str(zone_id)]:
        if not isinstance(i, int) or isinstance(i, bool) or i < 0:
            raise ValueError(f"zone {zone_id}: invalid original scatter index {i!r}")
        if (kind, i) in seen_indices:
            raise ValueError(f"zone {zone_id}: duplicate scatter index {kind}_{i:03d}")
        seen_indices.add((kind, i))
        declared_blocks_los(SCENERY_BLOCKS_LOS, kind, "scatter")
        name = f"{kind}_{i:03d}"
        if kind == "boulder":
            top = 1.2 * sz
            items.append(s_circle(name, kind, x, z, BOULDER_R * (sx + sy) / 2.0, top))
        else:
            items.append(s_circle(name, kind, x, z, TRUNK_R[kind] * sx, 6.0 * sx))
    out = []
    for it in items:
        declared_blocks_los(SCENERY_BLOCKS_LOS, it["kind"], "scenery")
        base = height(it["x"], it["z"])
        e = {"id": f"z{zone_id}_{it['name']}", "type": "circle" if "r" in it else "obb",
             "x": rnd(it["x"]), "z": rnd(it["z"])}
        for k in ("r", "half_w", "half_d", "yaw_deg"):
            if k in it:
                e[k] = rnd(it[k])
        # Scenery often stands on slopes, so reach further down.
        e["y_min"] = rnd(base - 1.5)
        e["y_max"] = rnd(base + it["top"])
        e["source"] = f"scenery:{it['kind']}"
        e["blocks_los"] = declared_blocks_los(SCENERY_BLOCKS_LOS, it["kind"], "scenery")
        out.append(e)
    return out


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


SCATTER_SOURCES = ("scenery:pine", "scenery:oak", "scenery:boulder")
PLAYER_RADIUS = 0.4


def collider_gap(a, b):
    """Horizontal gap between two collider footprints; at least one is a circle.
    Negative values mean the footprints overlap."""
    if a["type"] != "circle":
        a, b = b, a
    if a["type"] != "circle":
        raise ValueError("scatter overlap check requires a circular scattered collider")
    dx, dz = a["x"] - b["x"], a["z"] - b["z"]
    if b["type"] == "circle":
        return math.hypot(dx, dz) - a["r"] - b["r"]
    angle = math.radians(b["yaw_deg"])
    c, s = math.cos(angle), math.sin(angle)
    qx = abs(dx * c - dz * s) - b["half_w"]
    qz = abs(dx * s + dz * c) - b["half_d"]
    if qx <= 0.0 and qz <= 0.0:
        return max(qx, qz) - a["r"]
    return math.hypot(max(qx, 0.0), max(qz, 0.0)) - a["r"]


def scatter_overlaps(a, b, radius=PLAYER_RADIUS):
    if a.get("source") not in SCATTER_SOURCES and b.get("source") not in SCATTER_SOURCES:
        # Authored gates, buildings and clustered landmarks may intentionally touch.
        return False
    return collider_gap(a, b) < radius


def reject_overlapping_scatter(colliders):
    """Keep authored colliders first, then scattered props in original scatter order."""
    accepted = [c for c in colliders if c.get("source") not in SCATTER_SOURCES]
    rejected = set()
    for c in colliders:
        if c.get("source") not in SCATTER_SOURCES:
            continue
        if any(scatter_overlaps(c, other) for other in accepted):
            rejected.add(c["id"])
        else:
            accepted.append(c)
    return [c for c in colliders if c["id"] not in rejected]


def build(zone_id):
    height = load_height(zone_id)
    out = []
    for oid, template, x, z, yaw in PLACEMENTS[zone_id]:
        if template not in FOOTPRINTS:
            raise ValueError(f"unknown structure type for blocks_los: {template!r}")
        base = height(x, z)
        c, s = math.cos(yaw), math.sin(yaw)
        for f in FOOTPRINTS[template]:
            blocks_los = declared_blocks_los(STRUCTURE_BLOCKS_LOS, (template, f["part"]), "structure")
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
            entry["blocks_los"] = blocks_los
            out.append(entry)
    return out + build_scenery(zone_id, height)


def generated_colliders(zone_id):
    colliders = reject_overlapping_scatter(build(zone_id))
    cleared = cleared_border_props(zone_id, colliders)
    return colliders, cleared


def render(zone_id, meta):
    meta = {k: v for k, v in meta.items()
            if k not in ("colliders_version", "colliders", "corridor_cleared_props")}
    meta["colliders_version"] = COLLIDERS_VERSION
    colliders, cleared = generated_colliders(zone_id)
    meta["corridor_cleared_props"] = cleared
    head = json.dumps(meta, indent=2)[:-2]
    rows = ",\n".join("    " + json.dumps(c) for c in colliders)
    return f'{head},\n  "colliders": [\n{rows}\n  ]\n}}\n'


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
        print(f"{path.name}: {len(generated_colliders(zone_id)[0])} colliders")
    if stale:
        print("out of date: " + ", ".join(stale) + " (run generate_zone_colliders.py)", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
