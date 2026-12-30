#!/usr/bin/env python3
"""Lint M19.1 collision shapes in protocol/terrain/zone_<n>.json.

Collider schema (ADR-0022):
  circle: {"type": "circle", "x", "z", "r", "y_min", "y_max"}
  obb:    {"type": "obb", "x", "z", "half_w", "half_d", "yaw_deg", "y_min", "y_max"}

half_w runs along the box's local X and half_d along its local Z. yaw_deg
follows the protocol yaw convention (right-handed about +Y): local +X points
along (cos(yaw), -sin(yaw)) in world (x, z).

Checks:
  spawn, respawn, patrol segments -> shapes grown by the player radius
  npc, quest_giver, portal        -> raw shapes
  npc, quest_giver                -> warning if no free spot within interact range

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
import json
import math
import re
import sys
from array import array
from dataclasses import dataclass, field
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
TERRAIN_DIR = REPO / "protocol" / "terrain"
GOLDEN_PATH = TERRAIN_DIR / "collision_golden.json"
SERVER_ZONE_SRC = REPO / "server" / "src" / "zone" / "mod.rs"

# --- Collision constants (used when the golden file does not provide them) ---
PLAYER_RADIUS = 0.4
PLAYER_HEIGHT = 1.8
INTERACT_RANGE = 5.0
# Contact exactly on a surface is not an overlap.
EPS = 1e-6

# The golden file's key names are not published yet; accept the likely ones.
RADIUS_KEYS = ("player_radius", "radius", "mover_radius", "collision_radius", "agent_radius")
HEIGHT_KEYS = ("player_height", "height", "mover_height", "collision_height", "agent_height")
HEADER_KEYS = ("header", "constants", "config", "player", "mover")

GROWN_KINDS = ("spawn", "respawn")
RAW_KINDS = ("npc", "quest_giver", "portal")
REACH_KINDS = ("npc", "quest_giver")
REACH_DIRECTIONS = 16
REACH_RADII = (1.0, 2.0, 3.0, 4.0, 4.9)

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


@dataclass
class Placements:
    points: list = field(default_factory=list)
    patrols: list = field(default_factory=list)  # (name, [Point], [extra (Point, Point)])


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


def has_reachable_spot(pos, shapes, consts, bounds=None):
    for radius in REACH_RADII:
        for i in range(REACH_DIRECTIONS):
            a = 2 * math.pi * i / REACH_DIRECTIONS
            p = Point(pos.x + radius * math.cos(a), pos.z + radius * math.sin(a), pos.y)
            if bounds and not (bounds["min_x"] <= p.x <= bounds["max_x"] and bounds["min_z"] <= p.z <= bounds["max_z"]):
                continue
            if not any(point_in_shape(s, p, consts.radius, consts.height) for s in shapes):
                return True
    return False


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
    return Shape(kind, label=label, **{n: float(raw[n]) for n in names}), []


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
        if kind not in GROWN_KINDS + RAW_KINDS:
            raise ValueError(f"unknown placement kind {kind!r}")
        out.points.append(Placement(kind, str(raw.get("name", kind)), parse_point(raw), float(raw.get("area", 0.0))))
    for raw in data.get("patrols", []):
        out.patrols.append((str(raw.get("name", "patrol")), [parse_point(w) for w in raw["waypoints"]], []))
    return out


# --- Placements from the server source --------------------------------------

_NUM = r"(-?\d+(?:\.\d+)?)"
_AT = re.compile(r"at\(\s*" + _NUM + r"\s*,\s*" + _NUM + r"\s*\)")
_REL = re.compile(r"at\(\s*h\.x\s*(?:([+-])\s*" + _NUM + r")?\s*,\s*h\.z\s*(?:([+-])\s*" + _NUM + r")?\s*\)")
_BUILDERS = {1: "build_starter_npcs", 2: "build_zone_2_npcs"}
_ZONES = {"STARTER_ZONE_ID": 1, "ZONE_2_ID": 2}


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
        raise ValueError(f"no known placements for zone {zone_id}; pass --placements")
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
    m = re.search(r"respawn_at_tick \{\s*player\.position = Vec3::new\(" + _NUM + r",.*,\s*" + _NUM + r"\);", src)
    if not m:
        raise ValueError("cannot parse player respawn position")
    out.points.append(Placement("respawn", "player respawn", Point(float(m.group(1)), float(m.group(2)))))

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


def load_heightmap(zone_id, terrain_dir=TERRAIN_DIR):
    """Return a bilinear height(x, z) sampler, or None if there is no heightmap."""
    meta_path = Path(terrain_dir) / f"zone_{zone_id}_heightmap.json"
    if not meta_path.exists():
        return None
    meta = json.loads(meta_path.read_text())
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
        [Placement(p.kind, p.name, g(p.pos), p.area) for p in placements.points],
        [(n, [g(p) for p in r], [(g(a), g(b)) for a, b in extra]) for n, r, extra in placements.patrols],
    )


# --- Golden file ------------------------------------------------------------

def _find_const(doc, keys):
    scopes = [doc.get(k) for k in HEADER_KEYS if isinstance(doc.get(k), dict)] + [doc]
    for scope in list(scopes):
        scopes += [scope[k] for k in HEADER_KEYS if isinstance(scope.get(k), dict) and scope[k] not in scopes]
    for scope in scopes:
        for k in keys:
            if k in scope:
                if not _is_num(scope[k]) or scope[k] <= 0:
                    raise ValueError(f"golden constant '{k}' must be a positive number, got {scope[k]!r}")
                return float(scope[k])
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


def _first(d, keys):
    return next((d[k] for k in keys if k in d), None)


def golden_cases(doc):
    """Yield (name, shapes, a, b or None, expected_hit, grow) for point/segment cases.

    Movement cases (inputs, deltas, resolved positions) are not overlap cases
    and are skipped.
    """
    consts_r = _find_const(doc, RADIUS_KEYS) if isinstance(doc, dict) else None
    consts_r = PLAYER_RADIUS if consts_r is None else consts_r
    groups = [("cases", doc)] if isinstance(doc, list) else [
        (k, doc.get(k)) for k in ("cases", "point_cases", "segment_cases", "overlap_cases")]
    for group, cases in groups:
        for i, case in enumerate(cases if isinstance(cases, list) else []):
            if not isinstance(case, dict):
                continue
            expected = _first(case, ("expected_hit", "expected_overlap", "expected_inside", "expected_blocked",
                                     "hit", "hits", "overlaps", "inside", "blocked", "collides", "intersects", "expected"))
            if not isinstance(expected, bool):
                continue
            raw = _first(case, ("colliders", "shapes"))
            if raw is None:
                one = _first(case, ("collider", "shape"))
                raw = [one] if one is not None else (doc.get("colliders") if isinstance(doc, dict) else None)
            if raw is None:
                continue
            point = _first(case, ("point", "pos", "position"))
            a, b = _first(case, ("from", "start", "a")), _first(case, ("to", "end", "b"))
            if a is not None and b is not None:
                a, b = parse_point(a), parse_point(b)
            elif point is not None:
                a, b = parse_point(point), None
            else:
                continue
            shapes, errs = parse_shapes(raw)
            if errs:
                raise ValueError("; ".join(errs))
            grow = _first(case, ("radius", "grow", "inflate"))
            grow = float(grow) if _is_num(grow) else consts_r
            yield str(case.get("name", case.get("id", f"{group}[{i}]"))), shapes, a, b, expected, grow


# --- Linting ----------------------------------------------------------------

def check_placements(shapes, placements, consts, report, prefix="", bounds=None):
    for p in placements.points:
        grow = (consts.radius if p.kind in GROWN_KINDS else 0.0) + p.area
        for s in shapes:
            if point_in_shape(s, p.pos, grow, consts.height):
                where = "is inside" if grow == 0 else f"is within {grow:g} m of"
                report.errors.append(f"{prefix}{p.kind} '{p.name}' at ({p.pos.x:g}, {p.pos.z:g}) {where} {s.label}")
        if p.kind in REACH_KINDS and not has_reachable_spot(p.pos, shapes, consts, bounds):
            report.warnings.append(f"{prefix}{p.kind} '{p.name}' has no free spot within {INTERACT_RANGE:g} m")
    for name, route, extra in placements.patrols:
        segs = list(zip(route, route[1:] + route[:1])) if len(route) > 1 else []
        for i, (a, b) in enumerate(segs + list(extra)):
            for s in shapes:
                if segment_crosses(s, a, b, consts.radius, consts.height):
                    report.errors.append(
                        f"{prefix}patrol '{name}' segment {i} ({a.x:g}, {a.z:g}) -> ({b.x:g}, {b.z:g}) crosses {s.label}")


def lint_zone(path, consts, report, get_placements):
    path = Path(path)
    prefix = f"{path.name}: "
    try:
        zone = json.loads(path.read_text())
    except (OSError, ValueError) as e:
        report.errors.append(f"{prefix}cannot read: {e}")
        return
    raw = zone.get("colliders", [])
    if raw == []:
        report.notices.append(f"{prefix}no shapes defined")
        return
    shapes, errors = parse_shapes(raw)
    report.errors += [prefix + e for e in errors]
    if not shapes:
        return
    try:
        placements = get_placements(zone.get("zone_id"))
    except (OSError, ValueError, KeyError, IndexError, AttributeError, TypeError) as e:
        report.errors.append(f"{prefix}cannot load placements: {e!r}")
        return
    check_placements(shapes, placements, consts, report, prefix, zone.get("bounds"))


def find_zone_files(terrain_dir=TERRAIN_DIR):
    # zone_*.json also matches heightmap and tile manifests.
    return sorted(p for p in Path(terrain_dir).glob("zone_*.json") if re.fullmatch(r"zone_\d+\.json", p.name))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("zones", nargs="*", type=Path)
    ap.add_argument("--golden", type=Path, default=GOLDEN_PATH)
    ap.add_argument("--placements", type=Path)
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
