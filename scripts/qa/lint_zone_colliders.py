#!/usr/bin/env python3
"""Lint M19.1 collision shapes in protocol/terrain/zone_<n>.json.

Collider schema (ADR-0022, protocol/collision.md):
  circle: {"type": "circle", "x", "z", "r", "y_min", "y_max"}
  obb:    {"type": "obb", "x", "z", "half_w", "half_d", "yaw_deg", "y_min", "y_max"}

half_w runs along the box's local X and half_d along its local Z. yaw_deg
follows the protocol yaw convention (right-handed about +Y): local +X points
along (cos(yaw), -sin(yaw)) in world (x, z).

Checks:
  spawn, respawn, patrol segments -> shapes grown by the player radius
  npc, quest_giver, portal        -> raw shapes
  npc, quest_giver, mailbox       -> error if the body overlaps a wall, building or tower
  npc, quest_giver, mailbox,
  interaction                     -> error unless an interaction point is reachable from
                                     the zone entry (flood fill, 4-connected, no corner cutting)
The flood fill starts from one entry: the zone's first spawn (or portal arrival).
Line of sight uses the same rule as the server: only active colliders with
"blocks_los": true block it, except the collider linked to the world object itself.
Every collider in a zone file must have a boolean "blocks_los".
This reads every zone_<n>.json as stored, including hand-edited zone_3.json.

A zone with no "colliders" (or an empty list) passes with a notice.

Spawns, NPCs, portals and patrols are defined in Rust today, so they are read
from server/src/zone/mod.rs and given a y from the zone's heightmap. Pass
--placements FILE to use a JSON file instead:
  {"1": {"points": [{"kind": "spawn", "name": "hub", "x": 0, "z": 0, "y": 0}],
         "patrols": [{"name": "guard", "waypoints": [[x, z] or {"x","y","z"}]}]}}

Usage: python3 scripts/qa/lint_zone_colliders.py [ZONE_JSON ...]
Exit code: 0 clean, 1 errors found.
"""

import argparse
import bisect
import json
import math
import re
import sys
from array import array
from dataclasses import dataclass, field, replace
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
TERRAIN_DIR = REPO / "protocol" / "terrain"
GOLDEN_PATH = TERRAIN_DIR / "collision_golden.json"
SERVER_ZONE_SRC = REPO / "server" / "src" / "zone" / "mod.rs"

# --- Collision constants (used when the golden file does not provide them) ---
PLAYER_RADIUS = 0.4
PLAYER_HEIGHT = 1.8
INTERACT_RANGE = 5.0
WORLD_OBJECT_ID_BASE = 3_000_000
# Overlap tolerance, matching PUSH_OUT_EPS in the server's validation.
EPS = 0.001

# Keys in the "constants" header of collision_golden.json.
RADIUS_KEYS = ("player_radius", "PLAYER_COLLISION_RADIUS")
HEIGHT_KEYS = ("player_height", "PLAYER_COLLISION_HEIGHT")
COLLIDERS_VERSION = 1

GROWN_KINDS = ("spawn", "respawn")
RAW_KINDS = ("npc", "quest_giver", "portal")

# New characters spawn up to this far from the origin (SPAWN_OFFSET_MAX_RADIUS).
SPAWN_AREA_RADIUS = 2.0


@dataclass(frozen=True)
class Constants:
    radius: float = PLAYER_RADIUS
    height: float = PLAYER_HEIGHT


@dataclass(frozen=True)
class Shape:
    kind: str
    x: float
    z: float
    y_min: float
    y_max: float
    r: float = 0.0
    half_w: float = 0.0
    half_d: float = 0.0
    yaw_deg: float = 0.0
    label: str = ""
    collider_id: str = ""
    source: str = ""
    world_object_id: int = None
    blocks_los: bool = False


@dataclass(frozen=True)
class Point:
    x: float
    z: float
    y: float = None


@dataclass(frozen=True)
class Placement:
    kind: str
    name: str
    pos: Point
    area: float = 0.0
    object_id: int = None
    interaction_range: float = None


@dataclass
class Placements:
    points: list = field(default_factory=list)
    patrols: list = field(default_factory=list)  # (name, [Point], [extra (Point, Point)])
    interactions: list = field(default_factory=list)  # world objects; exempt from their own colliders


@dataclass
class Report:
    errors: list = field(default_factory=list)
    warnings: list = field(default_factory=list)
    notices: list = field(default_factory=list)


# --- Geometry ---------------------------------------------------------------

def band_overlaps(shape, y, height=PLAYER_HEIGHT):
    """True if a body with feet at y overlaps the band. No y means always."""
    return y is None or (y < shape.y_max and y + height > shape.y_min)


def to_local(shape, x, z):
    dx, dz = x - shape.x, z - shape.z
    a = math.radians(shape.yaw_deg)
    c, s = math.cos(a), math.sin(a)
    return dx * c - dz * s, dx * s + dz * c


def _dist_point_segment(px, pz, ax, az, bx, bz):
    vx, vz = bx - ax, bz - az
    len2 = vx * vx + vz * vz
    t = 0.0 if len2 == 0 else max(0.0, min(1.0, ((px - ax) * vx + (pz - az) * vz) / len2))
    return math.hypot(px - (ax + t * vx), pz - (az + t * vz))


def _segment_enters_rect(ax, az, bx, bz, hw, hd):
    """Liang-Barsky clip of a segment against a centered rectangle."""
    t0, t1 = 0.0, 1.0
    for p, d, h in ((ax, bx - ax, hw), (az, bz - az, hd)):
        if d == 0:
            if abs(p) > h:
                return False
            continue
        ta, tb = (-h - p) / d, (h - p) / d
        if ta > tb:
            ta, tb = tb, ta
        t0, t1 = max(t0, ta), min(t1, tb)
        if t0 > t1:
            return False
    return True


def segment_hits(shape, ax, az, bx, bz, grow=0.0):
    """2D test of segment a-b against a shape grown by grow (rounded corners)."""
    if shape.kind == "circle":
        return _dist_point_segment(shape.x, shape.z, ax, az, bx, bz) < shape.r + grow - EPS
    ax, az = to_local(shape, ax, az)
    bx, bz = to_local(shape, bx, bz)
    hw, hd = shape.half_w, shape.half_d
    if grow <= 0:
        return _segment_enters_rect(ax, az, bx, bz, hw - EPS, hd - EPS)
    if _segment_enters_rect(ax, az, bx, bz, hw, hd):
        return True
    dist = min(math.hypot(max(abs(x) - hw, 0.0), max(abs(z) - hd, 0.0)) for x, z in ((ax, az), (bx, bz)))
    for cx in (-hw, hw):
        for cz in (-hd, hd):
            dist = min(dist, _dist_point_segment(cx, cz, ax, az, bx, bz))
    return dist < grow - EPS


def point_in_shape(shape, p, grow=0.0, height=PLAYER_HEIGHT):
    return band_overlaps(shape, p.y, height) and segment_hits(shape, p.x, p.z, p.x, p.z, grow)


def segment_crosses(shape, a, b, grow=0.0, height=PLAYER_HEIGHT):
    """Test a-b, limited to the part where the body overlaps the height band."""
    if a.y is None or b.y is None:
        return segment_hits(shape, a.x, a.z, b.x, b.z, grow)
    lo, hi = shape.y_min - height, shape.y_max  # open interval of blocking feet heights
    dy = b.y - a.y
    if dy == 0:
        return band_overlaps(shape, a.y, height) and segment_hits(shape, a.x, a.z, b.x, b.z, grow)
    ta, tb = sorted(((lo - a.y) / dy, (hi - a.y) / dy))
    if tb <= 0.0 or ta >= 1.0:
        return False
    t0, t1 = max(ta, 0.0), min(tb, 1.0)
    dx, dz = b.x - a.x, b.z - a.z
    return segment_hits(shape, a.x + t0 * dx, a.z + t0 * dz, a.x + t1 * dx, a.z + t1 * dz, grow)


def interaction_los_blocked(shape, a, b, height=PLAYER_HEIGHT):
    """Same rule as CollisionWorld::interaction_blocker on the server.

    The segment between the player's and the target's feet is blocked when it
    crosses the interior of a collider with blocks_los true that overlaps the
    standing bodies.
    """
    if not shape.blocks_los:
        return False
    ay = 0.0 if a.y is None else a.y
    by = 0.0 if b.y is None else b.y
    t0, t1 = 0.0, 1.0
    dx, dz = b.x - a.x, b.z - a.z
    if shape.kind == "circle":
        mx, mz = a.x - shape.x, a.z - shape.z
        aa = dx * dx + dz * dz
        if aa <= 1e-18:
            if mx * mx + mz * mz >= shape.r * shape.r:
                return False
        else:
            bb = mx * dx + mz * dz
            cc = mx * mx + mz * mz - shape.r * shape.r
            disc = bb * bb - aa * cc
            if disc <= 0.0:
                return False
            s = math.sqrt(disc)
            t0 = max(t0, (-bb - s) / aa)
            t1 = min(t1, (-bb + s) / aa)
            if t0 >= t1:
                return False
    else:
        p = to_local(shape, a.x, a.z)
        angle = math.radians(shape.yaw_deg)
        c, s = math.cos(angle), math.sin(angle)
        ld = (dx * c - dz * s, dx * s + dz * c)
        for start, delta, half in ((p[0], ld[0], shape.half_w), (p[1], ld[1], shape.half_d)):
            if abs(delta) <= 1e-18:
                if abs(start) >= half:
                    return False
            else:
                u, v = (-half - start) / delta, (half - start) / delta
                t0 = max(t0, min(u, v))
                t1 = min(t1, max(u, v))
                if t0 >= t1:
                    return False
    dy = by - ay
    upper = shape.y_max
    lower = shape.y_min - height
    if abs(dy) <= 1e-18:
        return ay < upper and ay > lower
    for limit, keep_below in ((upper, True), (lower, False)):
        t = (limit - ay) / dy
        if (dy > 0.0) == keep_below:
            t1 = min(t1, t)
        else:
            t0 = max(t0, t)
    return t0 < t1


# --- Parsing ----------------------------------------------------------------

def _is_num(v):
    return isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(v)


SHAPE_FIELDS = {"circle": ("r",), "obb": ("half_w", "half_d", "yaw_deg")}


def parse_shape(raw, label):
    """Return (Shape or None, [errors])."""
    if not isinstance(raw, dict):
        return None, [f"{label}: collider must be an object"]
    label = f"{label} ({raw['id']})" if "id" in raw else label
    kind = raw.get("type")
    if not isinstance(kind, str) or kind not in SHAPE_FIELDS:
        return None, [f"{label}: unknown collider type {kind!r}"]
    names = ("x", "z", "y_min", "y_max") + SHAPE_FIELDS[kind]
    errors = [f"{label}: '{n}' must be a finite number, got {raw.get(n)!r}" for n in names if not _is_num(raw.get(n))]
    if errors:
        return None, errors
    for n in ("r", "half_w", "half_d"):
        if n in names and raw[n] <= 0:
            errors.append(f"{label}: '{n}' must be > 0, got {raw[n]}")
    if raw["y_min"] >= raw["y_max"]:
        errors.append(f"{label}: y_min ({raw['y_min']}) must be < y_max ({raw['y_max']})")
    if errors:
        return None, errors
    return Shape(kind, label=label, collider_id=str(raw.get("id", "")), source=str(raw.get("source", "")),
                 world_object_id=raw.get("world_object_id"), blocks_los=raw.get("blocks_los") is True,
                 **{n: float(raw[n]) for n in names}), []


def parse_shapes(raw_list):
    if not isinstance(raw_list, list):
        return [], ["'colliders' must be an array"]
    shapes, errors = [], []
    for i, raw in enumerate(raw_list):
        shape, errs = parse_shape(raw, f"colliders[{i}]")
        errors += errs
        if shape:
            shapes.append(shape)
    return shapes, errors


def parse_point(raw):
    if isinstance(raw, dict):
        if "pos" in raw or "position" in raw:
            return parse_point(raw.get("pos", raw.get("position")))
        x, z, y = raw.get("x"), raw.get("z"), raw.get("y")
    elif isinstance(raw, list) and len(raw) == 2:
        (x, z), y = raw, None
    elif isinstance(raw, list) and len(raw) == 3:
        x, y, z = raw
    else:
        raise ValueError(f"bad position {raw!r}")
    if not (_is_num(x) and _is_num(z) and (y is None or _is_num(y))):
        raise ValueError(f"bad position {raw!r}")
    return Point(float(x), float(z), None if y is None else float(y))


def placements_from_json(data):
    out = Placements()
    for raw in data.get("points", []):
        kind = raw.get("kind")
        if kind not in GROWN_KINDS + RAW_KINDS + ("mailbox", "interaction"):
            raise ValueError(f"unknown placement kind {kind!r}")
        out.points.append(Placement(kind, str(raw.get("name", kind)), parse_point(raw), float(raw.get("area", 0.0)),
                                    raw.get("object_id")))
    for raw in data.get("patrols", []):
        out.patrols.append((str(raw.get("name", "patrol")), [parse_point(w) for w in raw["waypoints"]], []))
    return out


# --- Placements from the server source --------------------------------------

_NUM = r"(-?\d+(?:\.\d+)?)"
_AT = re.compile(r"at\(\s*" + _NUM + r"\s*,\s*" + _NUM + r"\s*\)")
_REL = re.compile(r"at\(\s*h\.x\s*(?:([+-])\s*" + _NUM + r")?\s*,\s*h\.z\s*(?:([+-])\s*" + _NUM + r")?\s*\)")
_BUILDERS = {1: "build_starter_npcs", 2: "build_zone_2_npcs", 3: "build_zone_3_npcs"}
_ZONES = {"STARTER_ZONE_ID": 1, "ZONE_2_ID": 2, "ZONE_3_ID": 3}


class NoPlacements(Exception):
    """The server has no placement tables for this zone yet."""


def _fn_body(src, name):
    m = re.search(r"fn " + name + r"\(.*?\n}\n", src, re.S)
    if not m:
        raise ValueError(f"{name} not found in server source")
    return m.group(0)


def _literal_points(text, what):
    pts = [Point(float(x), float(z)) for x, z in _AT.findall(text)]
    if not pts or len(pts) != text.count("at("):
        raise ValueError(f"cannot parse waypoints for {what}")
    return pts


def _rel(sign, num):
    return 0.0 if not num else float(num) * (-1 if sign == "-" else 1)


def placements_from_server(src, zone_id):
    out = Placements()
    if zone_id not in _BUILDERS:
        raise NoPlacements(f"no known placements for zone {zone_id}")
    body = _fn_body(src, _BUILDERS[zone_id])
    loops = {n: _literal_points(t, n) for n, t in re.findall(r"let (\w+) = vec!\[(.*?)\];", body, re.S)}

    roaming = {}
    for cond, wps in re.findall(r"if (npc\.archetype.*?)\{.*?patrol_waypoints = vec!\[(.*?)\];", body, re.S):
        offs = [(_rel(a, b), _rel(c, d)) for a, b, c, d in _REL.findall(wps)]
        if not offs or len(offs) != wps.count("at("):
            raise ValueError("cannot parse roaming waypoints")
        for arch in re.findall(r"ARCHETYPE_\w+", cond):
            roaming[arch] = offs

    for block in body.split("ZoneNpc {")[1:]:
        ident = re.search(r"entity_id: NPC_ENTITY_ID_BASE(?: \+ (\d+))?", block)
        arch = re.search(r"archetype: (ARCHETYPE_\w+)", block).group(1)
        name = f"{re.search(r'name: \"(.*?)\"', block).group(1)} #{1_000_000 + int(ident.group(1) or 0)}"
        home = re.search(r"home_position: (.*),", block).group(1)
        ref = re.fullmatch(r"(\w+)\[(\d+)\]", home)
        pos = loops[ref.group(1)][int(ref.group(2))] if ref else _literal_points(home, name)[0]
        out.points.append(Placement("quest_giver" if arch == "ARCHETYPE_QUEST_GIVER" else "npc", name, pos))

        wp = re.search(r"patrol_waypoints: (vec!\[.*?\]|Vec::new\(\)|\w+(?:\.clone\(\))?)", block, re.S)
        if not wp:
            raise ValueError(f"cannot parse patrol for {name}")
        wp = wp.group(1)
        if wp.startswith("vec!"):
            route = _literal_points(wp, name)
        elif wp != "Vec::new()":
            route = loops[wp.replace(".clone()", "")]
        elif arch in roaming:
            route = [Point(pos.x + dx, pos.z + dz) for dx, dz in roaming[arch]]
        else:
            continue
        # Roamers walk from home to the first waypoint at start and after respawn.
        out.patrols.append((name, route, [] if pos == route[0] else [(pos, route[0])]))
    if not out.points:
        raise ValueError(f"no NPCs parsed for zone {zone_id}")

    if zone_id == 1:
        out.points.append(Placement("spawn", "new character spawn area", Point(0.0, 0.0), SPAWN_AREA_RADIUS))
    out.interactions = world_objects_from_server(src, zone_id)
    m = re.search(r"respawn_at_tick \{\s*player\.position = Vec3::new\(" + _NUM + r",.*,\s*" + _NUM + r"\);", src)
    if not m:
        raise ValueError("cannot parse player respawn position")
    respawn = Point(float(m.group(1)), float(m.group(2)))
    if zone_id == 3:
        # Kingsmarket spawns and respawns inside its south gate (ZONE_3_PLAYER_SPAWN).
        k = re.search(r"const ZONE_3_PLAYER_SPAWN: \(f32, f32\) = \(" + _NUM + r",\s*" + _NUM + r"\);", src)
        if not k:
            raise ValueError("cannot parse ZONE_3_PLAYER_SPAWN")
        respawn = Point(float(k.group(1)), float(k.group(2)))
        out.points.append(Placement("spawn", "Kingsmarket spawn area", respawn, SPAWN_AREA_RADIUS))
    out.points.append(Placement("respawn", "player respawn", respawn))

    portals = re.search(r"const PORTALS.*?\n\];", src, re.S)
    if not portals:
        raise ValueError("PORTALS not found in server source")
    for block in portals.group(0).split("PortalDef {")[1:]:
        f = dict(re.findall(r"(\w+): ([^,\n]+),", block))
        if _ZONES[f["from_zone_id"]] == zone_id:
            out.points.append(Placement("portal", f["portal_id"], Point(float(f["portal_x"]), float(f["portal_z"]))))
        if _ZONES[f["to_zone_id"]] == zone_id:
            out.points.append(Placement("spawn", f"arrival from {f['portal_id']}", Point(float(f["arrival_x"]), float(f["arrival_z"]))))
    return out


def load_heightmap(zone_id, terrain_dir=TERRAIN_DIR, zone_path=None):
    """Return a bilinear height(x, z) sampler, or None if there is no heightmap."""
    terrain_dir = Path(terrain_dir)
    meta_path = terrain_dir / f"zone_{zone_id}_heightmap.json"
    if meta_path.exists():
        meta = json.loads(meta_path.read_text())
    else:
        # Kingsmarket stores its heightmap metadata in zone_3.json itself.
        zone_path = Path(zone_path) if zone_path is not None else terrain_dir / f"zone_{zone_id}.json"
        if not zone_path.exists():
            return None
        meta = json.loads(zone_path.read_text())
        if "heightmap_file" not in meta or not (terrain_dir / meta["heightmap_file"]).exists():
            return None
    data = array("H")
    data.frombytes((Path(terrain_dir) / meta["heightmap_file"]).read_bytes())
    if sys.byteorder != "little":
        data.byteswap()
    w, h, sp = meta["width"], meta["height"], meta["vertex_spacing"]

    def height(x, z):
        fx = min(max((x - meta["origin_x"]) / sp, 0.0), w - 1.0)
        fz = min(max((z - meta["origin_z"]) / sp, 0.0), h - 1.0)
        ix, iz = min(int(fx), w - 2), min(int(fz), h - 2)
        tx, tz = fx - ix, fz - iz
        g = lambda i, j: meta["min_height"] + data[j * w + i] * meta["height_scale"]
        top = g(ix, iz) * (1 - tx) + g(ix + 1, iz) * tx
        bot = g(ix, iz + 1) * (1 - tx) + g(ix + 1, iz + 1) * tx
        return top * (1 - tz) + bot * tz

    return height


def ground(placements, height):
    if height is None:
        return placements
    g = lambda p: Point(p.x, p.z, height(p.x, p.z))
    return Placements(
        [replace(p, pos=g(p.pos)) for p in placements.points],
        [(n, [g(p) for p in r], [(g(a), g(b)) for a, b in extra]) for n, r, extra in placements.patrols],
        [replace(p, pos=g(p.pos)) for p in placements.interactions],
    )


# --- Golden file ------------------------------------------------------------

def _find_const(doc, keys):
    header = doc.get("constants") if isinstance(doc, dict) else None
    for k in keys:
        if isinstance(header, dict) and k in header:
            if not _is_num(header[k]) or header[k] <= 0:
                raise ValueError(f"golden constant '{k}' must be a positive number, got {header[k]!r}")
            return float(header[k])
    return None


def load_constants(path, report):
    path = Path(path)
    if not path.exists():
        report.notices.append(f"{path.name} not found; using radius {PLAYER_RADIUS} m, height {PLAYER_HEIGHT} m")
        return Constants()
    doc = json.loads(path.read_text())
    if not isinstance(doc, dict):
        doc = {}
    values = []
    for keys, default in ((RADIUS_KEYS, PLAYER_RADIUS), (HEIGHT_KEYS, PLAYER_HEIGHT)):
        v = _find_const(doc, keys)
        if v is None:
            report.warnings.append(f"{path.name}: no {keys[0]} in header; using {default} m")
            v = default
        values.append(v)
    return Constants(*values)


def golden_cases(doc, terrain_dir=TERRAIN_DIR):
    """Yield (name, shapes, start, target, expected) for each golden movement case.

    target is where the move would end unobstructed. The server resolves with
    the height at the start, so all three points keep start.y.
    """
    for case in doc["cases"]:
        raw = case.get("colliders")
        if raw is None:
            raw = effective_colliders(json.loads((Path(terrain_dir) / f"zone_{case['zone']}.json").read_text()))
        opened = case.get("open_doors", [])
        shapes, errs = parse_shapes([c for c in raw if c.get("world_object_id") not in opened])
        if errs:
            raise ValueError(f"{case['name']}: " + "; ".join(errs))
        start, end = parse_point(case["start"]), parse_point(case["expected"])
        dx, dz = case["move"]
        yield case["name"], shapes, start, Point(start.x + dx, start.z + dz, start.y), Point(end.x, end.z, start.y)


# --- Linting ----------------------------------------------------------------

def check_placements(shapes, placements, consts, report, prefix="", bounds=None):
    for p in placements.points:
        grow = (consts.radius if p.kind in GROWN_KINDS else 0.0) + p.area
        for s in shapes:
            if point_in_shape(s, p.pos, grow, consts.height):
                where = "is inside" if grow == 0 else f"is within {grow:g} m of"
                report.errors.append(f"{prefix}{p.kind} '{p.name}' at ({p.pos.x:g}, {p.pos.z:g}) {where} {s.label}")
    for name, route, extra in placements.patrols:
        segs = list(zip(route, route[1:] + route[:1])) if len(route) > 1 else []
        for i, (a, b) in enumerate(segs + list(extra)):
            for s in shapes:
                if segment_crosses(s, a, b, consts.radius, consts.height):
                    report.errors.append(
                        f"{prefix}patrol '{name}' segment {i} ({a.x:g}, {a.z:g}) -> ({b.x:g}, {b.z:g}) crosses {s.label}")


def effective_colliders(zone, report=None, prefix=""):
    """Colliders active at runtime: the colliders array minus corridor_cleared_props."""
    raw = zone.get("colliders", [])
    cleared = zone.get("corridor_cleared_props", [])
    if not (isinstance(cleared, list) and all(isinstance(c, str) for c in cleared)):
        if report is not None:
            report.errors.append(f"{prefix}corridor_cleared_props must be an array of collider ids")
        return raw
    if not isinstance(raw, list):
        return raw
    ids = {c.get("id") for c in raw if isinstance(c, dict) and isinstance(c.get("id"), str)}
    if report is not None:
        for c in cleared:
            if c not in ids:
                report.errors.append(f"{prefix}corridor_cleared_props names unknown collider {c!r}")
    cleared_set = set(cleared)
    return [c for c in raw if not (isinstance(c, dict) and isinstance(c.get("id"), str) and c["id"] in cleared_set)]

# --- NPC spawns in walls and reachability from the zone entry ---------------

FLOOD_STEP = 0.25
INTERACTION_KINDS = ("npc", "quest_giver", "mailbox", "interaction")
_OBJECT_BUILDERS = {1: "build_zone_1_world_objects", 2: "build_zone_2_world_objects", 3: "build_zone_3_world_objects"}


def is_structure(shape):
    """Walls, building shells and city walls, as declared by blocks_los."""
    return shape.blocks_los


def world_objects_from_server(src, zone_id):
    """Interactive world objects; they may overlap their own prop colliders."""
    body = _fn_body(src, _OBJECT_BUILDERS[zone_id])
    out = []
    blocks = body.split("WorldObject {")[1:]
    for block in blocks:
        name = re.search(r"name: \"(.*?)\"", block)
        kind = re.search(r"kind: WorldObjectKind::(\w+)", block)
        pos = re.search(r"position: (.*),", block)
        if not (name and kind and pos):
            raise ValueError(f"cannot parse world object in {_OBJECT_BUILDERS[zone_id]}")
        pts = _literal_points(pos.group(1), name.group(1))
        k = "mailbox" if kind.group(1).lower() == "mailbox" or "mailbox" in name.group(1).lower() else "interaction"
        object_id = None
        ident = re.search(r"object_id:\s*([^,]+),", block)
        if ident:
            value = ident.group(1).strip().replace("_", "")
            raw_value = ident.group(1).strip()
            m = re.fullmatch(r"WORLD_OBJECT_ID_BASE(?:\s*\+\s*([0-9_]+))?", raw_value)
            if m:
                object_id = WORLD_OBJECT_ID_BASE + int((m.group(1) or "0").replace("_", ""))
            elif value.isdigit():
                object_id = int(value)
            else:
                raise ValueError(f"cannot parse object_id for {name.group(1)}: {raw_value}")
        ranges = {"Seat": 2.5, "Door": 3.0, "HarvestNode": 2.5, "CraftingStation": 4.0, "Mailbox": INTERACT_RANGE}
        out.append(Placement(k, name.group(1), pts[0], object_id=object_id,
                             interaction_range=ranges.get(kind.group(1), INTERACT_RANGE)))
    return out


def _distance(shape, x, z):
    if shape.kind == "circle":
        return math.hypot(x - shape.x, z - shape.z) - shape.r
    lx, lz = to_local(shape, x, z)
    ex, ez = abs(lx) - shape.half_w, abs(lz) - shape.half_d
    if ex <= 0 and ez <= 0:
        return max(ex, ez)
    return math.hypot(max(ex, 0.0), max(ez, 0.0))


def _extents(shape):
    if shape.kind == "circle":
        return shape.r, shape.r
    a = math.radians(shape.yaw_deg)
    c, s = abs(math.cos(a)), abs(math.sin(a))
    return c * shape.half_w + s * shape.half_d, s * shape.half_w + c * shape.half_d


class WalkableGrid:
    """Four-connected flood fill over a grid blocked by colliders grown by the player radius."""

    def __init__(self, shapes, bounds, entry, radius):
        self.step = FLOOD_STEP
        # Anchor the grid on the entry so the entry itself is a grid point.
        i0 = math.ceil((bounds["min_x"] - entry.x) / self.step - 1e-9)
        j0 = math.ceil((bounds["min_z"] - entry.z) / self.step - 1e-9)
        self.x0 = entry.x + i0 * self.step
        self.z0 = entry.z + j0 * self.step
        self.w = math.floor((bounds["max_x"] - self.x0) / self.step + 1e-9) + 1
        self.h = math.floor((bounds["max_z"] - self.z0) / self.step + 1e-9) + 1
        self.reached = [0] * max(self.h, 0)
        try:
            import numpy as np
        except ImportError:
            np = None
        if self.w <= 0 or self.h <= 0:
            return
        free_rows = self._free_numpy(np, shapes, radius) if np is not None else self._free_python(shapes, radius)
        ei, ej = self.cell(entry.x, entry.z)
        if 0 <= ei < self.w and 0 <= ej < self.h and (free_rows[ej] >> ei) & 1:
            self._flood(free_rows, ei, ej)

    def cell(self, x, z):
        return int(round((x - self.x0) / self.step)), int(round((z - self.z0) / self.step))

    def point(self, i, j):
        return self.x0 + i * self.step, self.z0 + j * self.step

    def at(self, i, j):
        return 0 <= i < self.w and 0 <= j < self.h and bool((self.reached[j] >> i) & 1)

    def _range(self, s, radius):
        ex, ez = _extents(s)
        lo_i = max(0, math.floor((s.x - ex - radius - self.x0) / self.step))
        hi_i = min(self.w - 1, math.ceil((s.x + ex + radius - self.x0) / self.step))
        lo_j = max(0, math.floor((s.z - ez - radius - self.z0) / self.step))
        hi_j = min(self.h - 1, math.ceil((s.z + ez + radius - self.z0) / self.step))
        return lo_i, hi_i, lo_j, hi_j

    def _free_numpy(self, np, shapes, radius):
        blocked = np.zeros((self.h, self.w), dtype=bool)
        for s in shapes:
            a, b, c, d = self._range(s, radius)
            if a > b or c > d:
                continue
            dx = self.x0 + np.arange(a, b + 1)[None, :] * self.step - s.x
            dz = self.z0 + np.arange(c, d + 1)[:, None] * self.step - s.z
            if s.kind == "circle":
                dist = np.hypot(dx, dz) - s.r
                hit = dist < radius - EPS
            else:
                ang = math.radians(s.yaw_deg)
                co, si = math.cos(ang), math.sin(ang)
                lx, lz = dx * co - dz * si, dx * si + dz * co
                ex, ez = np.abs(lx) - s.half_w, np.abs(lz) - s.half_d
                hit = np.hypot(np.maximum(ex, 0), np.maximum(ez, 0)) < radius - EPS
                hit |= (ex <= 0) & (ez <= 0)
            blocked[c:d + 1, a:b + 1] |= hit
        packed = np.packbits(~blocked, axis=1, bitorder="little")
        return [int.from_bytes(row.tobytes(), "little") for row in packed]

    def _free_python(self, shapes, radius):
        rows = [(1 << self.w) - 1] * self.h
        for s in shapes:
            a, b, c, d = self._range(s, radius)
            for j in range(c, d + 1):
                z = self.z0 + j * self.step
                mask = 0
                for i in range(a, b + 1):
                    dist = _distance(s, self.x0 + i * self.step, z)
                    if dist < radius - EPS or dist <= 0:
                        mask |= 1 << i
                rows[j] &= ~mask
        return rows

    def _flood(self, free, ei, ej):
        # Scanline flood fill: fill whole horizontal runs, then visit touching runs above and below.
        reached = self.reached
        mask = (1 << self.w) - 1
        runs = []
        for f in free:
            row = []
            starts = f & ~(f << 1) & mask
            while starts:
                start = (starts & -starts).bit_length() - 1
                rest = ~(f >> start)
                end = min(self.w, start + (rest & -rest).bit_length() - 1)
                row.append((start, end))
                starts &= ~((1 << end) - 1)
            runs.append(row)
        first = [[a for a, _ in row] for row in runs]
        work = []

        def visit(j, a, b):
            if not ((reached[j] >> a) & 1):
                reached[j] |= ((1 << b) - 1) ^ ((1 << a) - 1)
                work.append((j, a, b))

        k = bisect.bisect_right(first[ej], ei) - 1
        visit(ej, *runs[ej][k])
        while work:
            j, a, b = work.pop()
            for nj in (j - 1, j + 1):
                if 0 <= nj < self.h:
                    row = runs[nj]
                    k = max(0, bisect.bisect_right(first[nj], a) - 1)
                    while k < len(row) and row[k][0] < b:
                        na, nb = row[k]
                        if nb > a:
                            visit(nj, na, nb)
                        k += 1


def _derived_bounds(shapes, placements):
    xs, zs = [], []
    for s in shapes:
        ex, ez = _extents(s)
        xs += [s.x - ex, s.x + ex]
        zs += [s.z - ez, s.z + ez]
    for p in placements.points + placements.interactions:
        xs.append(p.pos.x)
        zs.append(p.pos.z)
    return {"min_x": min(xs) - 2, "max_x": max(xs) + 2, "min_z": min(zs) - 2, "max_z": max(zs) + 2}


def check_structure_and_reachability(shapes, placements, consts, report, prefix="", bounds=None, height=None):
    """NPCs must stand clear of walls; every NPC needs an interaction point reachable from zone entry."""
    structures = [s for s in shapes if is_structure(s)]
    targets = [p for p in placements.points if p.kind in INTERACTION_KINDS] + list(placements.interactions)
    for p in targets:
        for s in structures:
            # A world object, such as a gate, may overlap its own collider.
            if p.kind == "interaction" and p.object_id is not None and s.world_object_id == p.object_id:
                continue
            if p.kind in ("npc", "quest_giver", "mailbox"):
                hit = point_in_shape(s, p.pos, consts.radius, consts.height)
                what = f"overlaps {s.label} (wall or building, grown by {consts.radius:g} m)"
            else:
                # World objects may overlap their own props, but not a structural wall.
                hit = point_in_shape(s, p.pos, 0.0, consts.height)
                what = f"is inside {s.label} (wall or building)"
            if hit:
                report.errors.append(f"{prefix}{p.kind} '{p.name}' at ({p.pos.x:g}, {p.pos.z:g}) {what}")
    if not targets:
        return
    entry = next((p for p in placements.points if p.kind == "spawn"), None)
    if entry is None:
        report.errors.append(f"{prefix}no zone entry (spawn or arrival) to start the reachability flood fill")
        return
    bounds = bounds or _derived_bounds(shapes, placements)
    grid = WalkableGrid(shapes, bounds, entry.pos, consts.radius)
    for p in targets:
        limit = INTERACT_RANGE if p.interaction_range is None else p.interaction_range
        n = int(math.ceil(limit / grid.step)) + 1
        ci, cj = grid.cell(p.pos.x, p.pos.z)
        candidates = []
        for j in range(max(0, cj - n), min(grid.h, cj + n + 1)):
            row = grid.reached[j]
            if not row:
                continue
            for i in range(max(0, ci - n), min(grid.w, ci + n + 1)):
                if (row >> i) & 1:
                    x, z = grid.point(i, j)
                    d = math.hypot(x - p.pos.x, z - p.pos.z)
                    if d <= limit:
                        candidates.append((d, x, z))
        candidates.sort()
        local = [s for s in shapes
                 if abs(s.x - p.pos.x) <= _extents(s)[0] + limit and abs(s.z - p.pos.z) <= _extents(s)[1] + limit
                 and (p.object_id is None or s.world_object_id != p.object_id)]
        # Match the runtime direction: from the player to the target.
        found = False
        for _, x, z in candidates:
            y = height(x, z) if height is not None else p.pos.y
            q = Point(x, z, y)
            if not any(interaction_los_blocked(s, q, p.pos, consts.height) for s in local):
                found = True
                break
        if not found:
            report.errors.append(
                f"{prefix}{p.kind} '{p.name}' at ({p.pos.x:g}, {p.pos.z:g}) has no interaction point within "
                f"{limit:g} m reachable from '{entry.name}' at ({entry.pos.x:g}, {entry.pos.z:g}) "
                f"through walkable space and door gaps, with line of sight")


def terrain_module(name):
    terrain_src = str(REPO / "protocol" / "terrain")
    if terrain_src not in sys.path:
        sys.path.insert(0, terrain_src)
    return __import__(name)


def check_scatter_overlaps(raw, consts, report, prefix=""):
    """Each scattered collider must leave the player radius between it and every
    other active collider. Authored compound structures may touch each other."""
    if not isinstance(raw, list):
        return
    generator = terrain_module("generate_zone_colliders")
    valid = [c for c in raw if parse_shape(c, "collider")[0] is not None]
    for i, a in enumerate(valid):
        for b in valid[i + 1:]:
            if a.get("source") not in generator.SCATTER_SOURCES and b.get("source") not in generator.SCATTER_SOURCES:
                continue
            if generator.scatter_overlaps(a, b, consts.radius):
                report.errors.append(
                    f"{prefix}overlapping colliders {a.get('id', '?')} and {b.get('id', '?')}: "
                    f"gap {generator.collider_gap(a, b):.3f} m is less than player radius {consts.radius:g} m")


def lint_zone(path, consts, report, get_placements):
    path = Path(path)
    prefix = f"{path.name}: "
    try:
        zone = json.loads(path.read_text())
    except (OSError, ValueError) as e:
        report.errors.append(f"{prefix}cannot read: {e}")
        return
    raw = effective_colliders(zone, report, prefix)
    if raw == []:
        report.notices.append(f"{prefix}no shapes defined")
        return
    if zone.get("colliders_version", COLLIDERS_VERSION) != COLLIDERS_VERSION:
        report.errors.append(f"{prefix}unsupported colliders_version {zone['colliders_version']!r}")
        return
    shapes, errors = parse_shapes(raw)
    report.errors += [prefix + e for e in errors]
    if isinstance(raw, list):
        for i, c in enumerate(raw):
            if isinstance(c, dict) and not isinstance(c.get("blocks_los"), bool):
                label = f"colliders[{i}]" + (f" ({c['id']})" if "id" in c else "")
                report.errors.append(f"{prefix}{label}: 'blocks_los' must be a boolean, got {c.get('blocks_los')!r}")


    check_scatter_overlaps(raw, consts, report, prefix)
    if not shapes:
        return
    try:
        placements = get_placements(zone.get("zone_id"))
    except NoPlacements as e:
        report.warnings.append(f"{prefix}{e}; only the collider schema was checked")
        return
    except (OSError, ValueError, KeyError, IndexError, AttributeError, TypeError) as e:
        report.errors.append(f"{prefix}cannot load placements: {e!r}")
        return
    check_placements(shapes, placements, consts, report, prefix, zone.get("bounds"))
    height = load_heightmap(zone.get("zone_id"), path.resolve().parent, path)
    check_structure_and_reachability(shapes, placements, consts, report, prefix, zone.get("bounds"), height)


def find_zone_files(terrain_dir=TERRAIN_DIR):
    # zone_*.json also matches heightmap and tile manifests.
    return sorted(p for p in Path(terrain_dir).glob("zone_*.json") if re.fullmatch(r"zone_\d+\.json", p.name))


def _heightmap_from_meta(meta, terrain_dir):
    data = array("H")
    data.frombytes((Path(terrain_dir) / meta["heightmap_file"]).read_bytes())
    if sys.byteorder != "little":
        data.byteswap()
    w, h, sp = meta["width"], meta["height"], meta["vertex_spacing"]

    def height(x, z):
        fx = min(max((x - meta["origin_x"]) / sp, 0.0), w - 1.0)
        fz = min(max((z - meta["origin_z"]) / sp, 0.0), h - 1.0)
        ix, iz = min(int(fx), w - 2), min(int(fz), h - 2)
        tx, tz = fx - ix, fz - iz
        g = lambda i, j: meta["min_height"] + data[j * w + i] * meta["height_scale"]
        top = g(ix, iz) * (1 - tx) + g(ix + 1, iz) * tx
        bot = g(ix, iz + 1) * (1 - tx) + g(ix + 1, iz + 1) * tx
        return top * (1 - tz) + bot * tz

    return height


def _json_equal(a, b):
    if isinstance(a, bool) or isinstance(b, bool):
        return type(a) is type(b) and a == b
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(_json_equal(x, y) for x, y in zip(a, b))
    if isinstance(a, dict) and isinstance(b, dict):
        return a.keys() == b.keys() and all(_json_equal(a[k], b[k]) for k in a)
    return a == b


def validate_json_schema(value, schema, root=None, path="$"):
    """Validate the JSON Schema keywords used by zone_links.schema.json.
    Unknown keywords fail so a schema change cannot silently weaken the lint."""
    root = schema if root is None else root
    known = {"$schema", "$defs", "$ref", "title", "description", "type", "const", "enum",
             "required", "properties", "additionalProperties", "items", "minItems",
             "maxItems", "uniqueItems", "minLength"}
    unknown = set(schema) - known
    if unknown:
        return [f"{path}: unsupported schema keyword(s) {', '.join(sorted(unknown))}"]
    errors = []
    if "$ref" in schema:
        ref = schema["$ref"]
        if not ref.startswith("#/$defs/") or ref[len("#/$defs/"):] not in root.get("$defs", {}):
            return [f"{path}: unsupported schema reference {ref!r}"]
        errors += validate_json_schema(value, root["$defs"][ref[len("#/$defs/"):]], root, path)
    is_num = isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)
    types = {
        "object": isinstance(value, dict),
        "array": isinstance(value, list),
        "string": isinstance(value, str),
        "number": is_num,
        "integer": is_num and float(value).is_integer(),
        "boolean": isinstance(value, bool),
        "null": value is None,
    }
    if "type" in schema:
        if schema["type"] not in types:
            return errors + [f"{path}: unsupported schema type {schema['type']!r}"]
        if not types[schema["type"]]:
            return errors + [f"{path}: expected {schema['type']}, got {value!r}"]
    if "const" in schema and not _json_equal(value, schema["const"]):
        errors.append(f"{path}: expected {schema['const']!r}, got {value!r}")
    if "enum" in schema and not any(_json_equal(value, e) for e in schema["enum"]):
        errors.append(f"{path}: {value!r} is not one of {schema['enum']!r}")
    if isinstance(value, dict):
        for k in schema.get("required", []):
            if k not in value:
                errors.append(f"{path}: missing required field {k!r}")
        props = schema.get("properties", {})
        for k, v in value.items():
            if k in props:
                errors += validate_json_schema(v, props[k], root, f"{path}.{k}")
            elif schema.get("additionalProperties") is False:
                errors.append(f"{path}: unexpected field {k!r}")
    if isinstance(value, list):
        if len(value) < schema.get("minItems", 0):
            errors.append(f"{path}: expected at least {schema['minItems']} item(s)")
        if "maxItems" in schema and len(value) > schema["maxItems"]:
            errors.append(f"{path}: expected at most {schema['maxItems']} item(s)")
        if schema.get("uniqueItems"):
            if any(_json_equal(value[i], value[j]) for i in range(len(value)) for j in range(i)):
                errors.append(f"{path}: items are not unique")
        if "items" in schema:
            for i, v in enumerate(value):
                errors += validate_json_schema(v, schema["items"], root, f"{path}[{i}]")
    if isinstance(value, str) and len(value) < schema.get("minLength", 0):
        errors.append(f"{path}: expected at least {schema['minLength']} character(s)")
    return errors


def lint_zone_links(terrain_dir, consts, report):
    """ADR-0023 section 8.2: matching halves, nonoverlapping corridors,
    continuous heights and reachable roads."""
    terrain_dir = Path(terrain_dir)
    links_path = terrain_dir / "zone_links.json"
    if not links_path.exists():
        report.errors.append("zone_links.json: missing")
        return
    try:
        doc = json.loads(links_path.read_text())
    except (OSError, ValueError) as e:
        report.errors.append(f"zone_links.json: cannot read: {e}")
        return
    schema_path = terrain_dir / "zone_links.schema.json"
    try:
        schema = json.loads(schema_path.read_text())
    except (OSError, ValueError) as e:
        report.errors.append(f"zone_links.schema.json: cannot read: {e}")
        return
    schema_errors = validate_json_schema(doc, schema)
    if schema_errors:
        report.errors += [f"zone_links.json: schema mismatch: {e}" for e in schema_errors]
        return
    origins = {}
    zones = {}
    for zid in (1, 2, 3):
        zp = terrain_dir / f"zone_{zid}.json"
        if not zp.exists():
            report.errors.append(f"zone_{zid}.json: missing")
            return
        zdoc = json.loads(zp.read_text())
        origin = zdoc.get("world_origin")
        if not (isinstance(origin, list) and len(origin) == 2):
            report.errors.append(f"zone_{zid}.json: missing world_origin")
            return
        origins[zid] = (float(origin[0]), float(origin[1]))
        shapes, errors = parse_shapes(effective_colliders(zdoc))
        report.errors += [f"zone_{zid}.json: " + e for e in errors]
        height = load_heightmap(zid, terrain_dir)
        if height is None and "heightmap_file" in zdoc:
            height = _heightmap_from_meta(zdoc, terrain_dir)
        zones[zid] = (shapes, height, zdoc)

    links = []
    for raw in doc.get("links", []):
        lid = raw.get("id", "?")
        try:
            ids = [int(v) for v in raw["zone_ids"]]
            start = (float(raw["start"][0]), float(raw["start"][1]))
            end = (float(raw["end"][0]), float(raw["end"][1]))
            width = float(raw["width"])
        except (KeyError, TypeError, ValueError, IndexError):
            report.errors.append(f"zone_links.json: link {lid!r} is malformed")
            continue
        if len(ids) != 2 or ids[0] == ids[1] or any(i not in origins for i in ids):
            report.errors.append(f"zone_links.json: link {lid!r} has invalid zone ids")
            continue
        length = math.hypot(end[0] - start[0], end[1] - start[1])
        if abs(length - 40.0) > 1e-3:
            report.errors.append(f"zone_links.json: link {lid!r} length {length:.3f} is not 40 m")
            continue
        if abs(width - 8.0) > 1e-6:
            report.errors.append(f"zone_links.json: link {lid!r} width {width:g} is not 8.0")
        if any(l["id"] == lid for l in links):
            report.errors.append(f"zone_links.json: duplicate link id {lid!r}")
        links.append({"id": lid, "zones": ids, "start": start, "end": end, "width": width,
                      "dir": ((end[0] - start[0]) / length, (end[1] - start[1]) / length), "length": length})

    def project(link, wx, wz):
        dx, dz = wx - link["start"][0], wz - link["start"][1]
        ux, uz = link["dir"]
        return dx * ux + dz * uz, -dx * uz + dz * ux

    def world_at(link, u, lat):
        ux, uz = link["dir"]
        return (link["start"][0] + ux * u - uz * lat, link["start"][1] + uz * u + ux * lat)

    def local_height(zid, wx, wz):
        ox, oz = origins[zid]
        height = zones[zid][1]
        if height is None:
            return None
        return height(wx - ox, wz - oz)

    # Nonoverlapping corridors.
    for i, a in enumerate(links):
        for b in links[i + 1:]:
            hit = False
            for k in range(81):
                u = b["length"] * k / 80
                for lat in (-b["width"] / 2 + 0.01, 0.0, b["width"] / 2 - 0.01):
                    wx, wz = world_at(b, u, lat)
                    ua, la = project(a, wx, wz)
                    if 0.01 < ua < a["length"] - 0.01 and abs(la) < a["width"] / 2 - 0.01:
                        hit = True
            if hit:
                report.errors.append(f"zone_links.json: links {a['id']!r} and {b['id']!r} overlap")

    for link in links:
        a, b = link["zones"]
        half = link["width"] / 2
        # Matching halves: both zones agree on height across the seam.
        for lat_i in range(-8, 9):
            lat = half * lat_i / 8
            wx, wz = world_at(link, link["length"] / 2, lat)
            ha, hb = local_height(a, wx, wz), local_height(b, wx, wz)
            if ha is None or hb is None:
                report.errors.append(f"zone_links.json: link {link['id']!r} has no heightmap")
                break
            if abs(ha - hb) > 0.05:
                report.errors.append(
                    f"zone_links.json: link {link['id']!r} halves differ at seam lateral {lat:.2f}: "
                    f"zone {a} {ha:.3f} m, zone {b} {hb:.3f} m")
        # Continuous heights along the centerline, including each zone's approach.
        prev = None
        u = 0.0
        while u <= link["length"] + 1e-9:
            wx, wz = world_at(link, u, 0.0)
            zid = a if u < link["length"] / 2 else b
            h = local_height(zid, wx, wz)
            if h is not None and prev is not None and abs(h - prev) > 0.35:
                report.errors.append(
                    f"zone_links.json: link {link['id']!r} height jumps {abs(h - prev):.3f} m at u={u:.1f}")
            prev = h
            u += 0.5
        # Reachable roads: the centerline of each half, plus 10 m of approach, is clear
        # of colliders grown by the player radius.
        for end_index, zid in enumerate((a, b)):
            shapes = zones[zid][0]
            height = zones[zid][1]
            ox, oz = origins[zid]
            u0, u1 = (-10.0, link["length"] / 2) if end_index == 0 else (link["length"] / 2, link["length"] + 10.0)
            steps = max(1, int((u1 - u0) / 0.5))
            pts = []
            for k in range(steps + 1):
                u = u0 + (u1 - u0) * k / steps
                wx, wz = world_at(link, u, 0.0)
                lx, lz = wx - ox, wz - oz
                y = height(lx, lz) if height else None
                pts.append(Point(lx, lz, y))
            for p, q in zip(pts, pts[1:]):
                for s in shapes:
                    if segment_crosses(s, p, q, consts.radius, consts.height):
                        report.errors.append(
                            f"zone_links.json: link {link['id']!r} road in zone {zid} is blocked by {s.label}")
                        break

    # Every circular scenery collider on a corridor or its full graded approach
    # must be cleared, including the east road's 50 m approach.
    grading = terrain_module("grade_zone_borders")
    for raw_link in doc["links"]:
        raw_ids = raw_link["zone_ids"]
        sx, sz = raw_link["start"]
        ex, ez = raw_link["end"]
        length = math.hypot(ex - sx, ez - sz)
        ux, uz = (ex - sx) / length, (ez - sz) / length
        approach = grading.approach_length(raw_link["id"])
        for zid in raw_ids:
            ox, oz = origins[zid]
            for c in effective_colliders(zones[zid][2]):
                if not (isinstance(c, dict) and str(c.get("source", "")).startswith("scenery:")
                        and c.get("type") == "circle"):
                    continue
                shape, _ = parse_shape(c, "collider")
                if shape is None:
                    continue
                dx, dz = shape.x + ox - sx, shape.z + oz - sz
                u = max(-approach, min(length + approach, dx * ux + dz * uz))
                dist = math.hypot(dx - ux * u, dz - uz * u)
                if dist < raw_link["width"] / 2 + shape.r + consts.radius - EPS:
                    report.errors.append(
                        f"zone_links.json: link {raw_link['id']!r} in zone {zid}: "
                        f"scenery {c.get('id', '?')} blocks the corridor or approach and is not in corridor_cleared_props")

    _, slope_errors = zone_link_slopes(terrain_dir, doc, origins)
    report.errors += slope_errors


def zone_link_slopes(terrain_dir, doc, origins):
    """Measure ADR-0023 section 8.2 slopes on the baked heightmap cells.
    Every link is axis-aligned on the 1 m heightmap grid."""
    terrain_dir = Path(terrain_dir)
    terrain_src = str(REPO / "protocol" / "terrain")
    if terrain_src not in sys.path:
        sys.path.insert(0, terrain_src)
    import grade_zone_borders as grading

    grids = {}
    result = []
    errors = []
    for link in doc["links"]:
        (sx, sz), (ex, ez) = link["start"], link["end"]
        length = math.hypot(ex - sx, ez - sz)
        ux, uz = (ex - sx) / length, (ez - sz) / length
        if min(abs(ux), abs(uz)) > 1e-9:
            errors.append(f"zone_links.json: link {link['id']!r} must be axis-aligned for the slope lint")
            continue
        half = link["width"] / 2
        outer = grading.BLEND_OUTER
        alen = grading.approach_length(link["id"])
        for end_i, zid in enumerate(link["zone_ids"]):
            if zid not in grids:
                meta_path = terrain_dir / f"zone_{zid}_heightmap.json"
                if not meta_path.exists():
                    meta_path = terrain_dir / f"zone_{zid}.json"
                try:
                    meta = json.loads(meta_path.read_text())
                    data = array("H")
                    data.frombytes((terrain_dir / meta["heightmap_file"]).read_bytes())
                    if sys.byteorder != "little":
                        data.byteswap()
                    if len(data) != meta["width"] * meta["height"]:
                        raise ValueError("unexpected heightmap size")
                    grids[zid] = (meta, data)
                except (OSError, KeyError, ValueError) as e:
                    errors.append(f"zone_links.json: zone {zid} cannot read heightmap for slope lint: {e}")
                    grids[zid] = None
            if grids[zid] is None:
                continue
            meta, data = grids[zid]
            ox, oz = origins[zid]
            if end_i == 0:
                parts = (("corridor", 0, length / 2), ("approach", -alen, 0))
            else:
                parts = (("corridor", length / 2, length), ("approach", length, length + alen))

            def vertex(u, lat):
                x = sx + ux * u - uz * lat - ox
                z = sz + uz * u + ux * lat - oz
                fx = (x - meta["origin_x"]) / meta["vertex_spacing"]
                fz = (z - meta["origin_z"]) / meta["vertex_spacing"]
                ix, iz = round(fx), round(fz)
                if abs(fx - ix) > 1e-6 or abs(fz - iz) > 1e-6:
                    raise ValueError("link is not aligned to the heightmap grid")
                if not (0 <= ix < meta["width"] and 0 <= iz < meta["height"]):
                    raise ValueError(f"point u={u}, lateral={lat} is outside the heightmap")
                return meta["min_height"] + data[iz * meta["width"] + ix] * meta["height_scale"]

            # The player-center width is the corridor width less 0.4 m on each
            # side. Adding that 0.4 m side margin back covers the full road.
            road_limit = doc["corridor_and_approach_max_slope_deg"]
            side_limit = doc["side_band_max_slope_deg"]
            try:
                for part, lo, hi in parts:
                    for side in (False, True):
                        limit = side_limit if side else road_limit
                        lats = ([v for v in range(-outer, outer) if abs(v + 0.5) > half]
                                if side else list(range(-int(half), int(half))))
                        worst = (0.0, lo, 0)
                        count = 0
                        for u in range(int(lo), int(hi)):
                            for lat in lats:
                                a = vertex(u, lat)
                                b = vertex(u, lat + 1)
                                c = vertex(u + 1, lat)
                                d = vertex(u + 1, lat + 1)
                                # The bilinear gradient is affine, so its largest
                                # magnitude within a cell occurs at a corner.
                                gradient = max(
                                    math.hypot(b - a, c - a),
                                    math.hypot(b - a, d - b),
                                    math.hypot(d - c, c - a),
                                    math.hypot(d - c, d - b),
                                ) / meta["vertex_spacing"]
                                angle = math.degrees(math.atan(gradient))
                                if angle > worst[0]:
                                    worst = (angle, u, lat)
                                if angle > limit + 1e-6:
                                    count += 1
                        name = f"{part} side band" if side else part
                        result.append({"link": link["id"], "zone": zid, "part": name,
                                       "max_deg": worst[0], "limit_deg": limit,
                                       "u": worst[1], "lateral": worst[2], "violations": count})
                        if count:
                            errors.append(
                                f"zone_links.json: link {link['id']!r} {name} in zone {zid}: "
                                f"{count} cell(s) exceed {limit:g}° slope; worst {worst[0]:.2f}° "
                                f"at u={worst[1]}, lateral={worst[2]}")
            except ValueError as e:
                errors.append(f"zone_links.json: link {link['id']!r} slope lint in zone {zid}: {e}")
    return result, errors


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("zones", nargs="*", type=Path)
    ap.add_argument("--golden", type=Path, default=GOLDEN_PATH)
    ap.add_argument("--placements", type=Path)
    ap.add_argument("--slopes", action="store_true", help="print maximum slopes for each corridor, approach and side band")
    args = ap.parse_args(argv)

    report = Report()
    try:
        consts = load_constants(args.golden, report)
    except ValueError as e:
        report.errors.append(f"{args.golden}: {e}")
        consts = Constants()

    def get_placements(zone_id):
        if args.placements:
            return placements_from_json(json.loads(args.placements.read_text())[str(zone_id)])
        return ground(placements_from_server(SERVER_ZONE_SRC.read_text(), zone_id), load_heightmap(zone_id))

    files = args.zones or find_zone_files()
    if not files:
        report.errors.append(f"no zone files in {TERRAIN_DIR}")
    for f in files:
        lint_zone(f, consts, report, get_placements)
    if not args.zones:
        lint_zone_links(TERRAIN_DIR, consts, report)
    if args.slopes:
        doc = json.loads((TERRAIN_DIR / "zone_links.json").read_text())
        schema = json.loads((TERRAIN_DIR / "zone_links.schema.json").read_text())
        if not validate_json_schema(doc, schema):
            origins = {z: tuple(json.loads((TERRAIN_DIR / f"zone_{z}.json").read_text())["world_origin"])
                       for z in (1, 2, 3)}
            rows, _ = zone_link_slopes(TERRAIN_DIR, doc, origins)
            for row in rows:
                print(f"{row['link']} zone {row['zone']} {row['part']}: "
                      f"{row['max_deg']:.2f}° (limit {row['limit_deg']:g}°)")

    for n in report.notices:
        print(f"NOTICE: {n}")
    for w in report.warnings:
        print(f"WARNING: {w}")
    for e in report.errors:
        print(f"ERROR: {e}", file=sys.stderr)
    print(f"{len(files)} zone file(s): {len(report.errors)} error(s), {len(report.warnings)} warning(s)")
    return 1 if report.errors else 0


if __name__ == "__main__":
    sys.exit(main())
