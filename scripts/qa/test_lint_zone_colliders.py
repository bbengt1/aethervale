import contextlib
import io
import json
import math
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import lint_zone_colliders as lint  # noqa: E402
from lint_zone_colliders import Constants, Placement, Placements, Point, Report, Shape  # noqa: E402

CIRCLE = Shape("circle", 0.0, 0.0, 0.0, 2.0, r=1.0, label="c")
BOX = Shape("obb", 0.0, 0.0, 0.0, 2.0, half_w=2.0, half_d=0.5, label="b")
RAW_CIRCLE = {"type": "circle", "x": 0, "z": 0, "r": 1, "y_min": 0, "y_max": 2}
RAW_BOX = {"type": "obb", "x": 0, "z": 0, "half_w": 2, "half_d": 0.5, "yaw_deg": 0, "y_min": 0, "y_max": 2}


def check(shapes, points=(), patrols=()):
    report = Report()
    lint.check_placements(list(shapes), Placements(list(points), list(patrols)), Constants(), report)
    return report


class GeometryTest(unittest.TestCase):
    def test_point_in_circle(self):
        self.assertTrue(lint.point_in_shape(CIRCLE, Point(0.5, 0.5)))
        self.assertFalse(lint.point_in_shape(CIRCLE, Point(1.2, 0)))
        self.assertTrue(lint.point_in_shape(CIRCLE, Point(1.2, 0), grow=0.4))
        self.assertFalse(lint.point_in_shape(CIRCLE, Point(1.4, 0), grow=0.4))

    def test_point_in_box(self):
        self.assertTrue(lint.point_in_shape(BOX, Point(1.9, 0.4)))
        self.assertFalse(lint.point_in_shape(BOX, Point(0, 0.6)))
        self.assertTrue(lint.point_in_shape(BOX, Point(0, 0.8), grow=0.4))

    def test_grown_box_has_rounded_corners(self):
        self.assertTrue(lint.point_in_shape(BOX, Point(2.2, 0.7), grow=0.4))
        # Inside the square-cornered expansion but 0.49 m from the corner.
        self.assertFalse(lint.point_in_shape(BOX, Point(2.35, 0.85), grow=0.4))

    def test_rotated_box(self):
        box = Shape("obb", 10.0, 10.0, 0.0, 2.0, half_w=2.0, half_d=0.5, yaw_deg=90)
        self.assertTrue(lint.point_in_shape(box, Point(10, 11.9)))
        self.assertFalse(lint.point_in_shape(box, Point(11.9, 10)))
        # +45 degrees about +Y turns local +X toward -Z.
        box = Shape("obb", 0.0, 0.0, 0.0, 2.0, half_w=2.0, half_d=0.5, yaw_deg=45)
        self.assertTrue(lint.point_in_shape(box, Point(1.2, -1.2)))
        self.assertFalse(lint.point_in_shape(box, Point(1.2, 1.2)))

    def test_height_band(self):
        self.assertTrue(lint.band_overlaps(CIRCLE, None))
        self.assertTrue(lint.band_overlaps(CIRCLE, 0.0))
        self.assertTrue(lint.band_overlaps(CIRCLE, -1.7))
        self.assertFalse(lint.band_overlaps(CIRCLE, -1.8))
        self.assertFalse(lint.band_overlaps(CIRCLE, 2.0))
        self.assertFalse(lint.point_in_shape(CIRCLE, Point(0, 0, 5.0)))

    def test_segment_circle(self):
        self.assertTrue(lint.segment_crosses(CIRCLE, Point(-5, 0), Point(5, 0)))
        self.assertFalse(lint.segment_crosses(CIRCLE, Point(-5, 1.2), Point(5, 1.2)))
        self.assertTrue(lint.segment_crosses(CIRCLE, Point(-5, 1.2), Point(5, 1.2), grow=0.4))
        self.assertFalse(lint.segment_crosses(CIRCLE, Point(2, 0), Point(5, 0)))

    def test_segment_box(self):
        self.assertTrue(lint.segment_crosses(BOX, Point(0, -5), Point(0, 5)))
        self.assertTrue(lint.segment_crosses(BOX, Point(-5, -3), Point(5, 3)))
        self.assertFalse(lint.segment_crosses(BOX, Point(-5, 0.8), Point(5, 0.8)))
        self.assertTrue(lint.segment_crosses(BOX, Point(-5, 0.8), Point(5, 0.8), grow=0.4))
        # Diagonal past the corner: 0.35 m away, then 0.49 m away.
        for off, hit in ((0.25, True), (0.35, False)):
            cx, cz = 2 + off, 0.5 + off
            self.assertEqual(lint.segment_crosses(BOX, Point(cx - 1, cz + 1), Point(cx + 1, cz - 1), grow=0.4), hit)

    def test_segment_height_band(self):
        self.assertFalse(lint.segment_crosses(CIRCLE, Point(-5, 0, 3), Point(5, 0, 3)))
        self.assertFalse(lint.segment_crosses(CIRCLE, Point(-5, 0, 3), Point(5, 0, 4)))
        # Climbs above the band before reaching the circle.
        self.assertFalse(lint.segment_crosses(CIRCLE, Point(-10, 0, 0), Point(10, 0, 10)))
        self.assertTrue(lint.segment_crosses(CIRCLE, Point(-10, 0, 0), Point(10, 0, 2)))


class SchemaTest(unittest.TestCase):
    def test_valid(self):
        shapes, errors = lint.parse_shapes([RAW_CIRCLE, RAW_BOX])
        self.assertEqual((len(shapes), errors), (2, []))

    def test_invalid(self):
        for raw in (
            {**RAW_CIRCLE, "type": "capsule"},
            {k: v for k, v in RAW_CIRCLE.items() if k != "type"},
            {**RAW_CIRCLE, "r": 0},
            {**RAW_CIRCLE, "r": -1},
            {**RAW_BOX, "half_w": 0},
            {**RAW_BOX, "half_d": -0.1},
            {**RAW_CIRCLE, "y_min": 2},
            {**RAW_BOX, "y_min": 3},
            {**RAW_CIRCLE, "x": "1"},
            {**RAW_CIRCLE, "z": math.nan},
            "circle",
        ):
            with self.subTest(raw=raw):
                shape, errors = lint.parse_shape(raw, "s")
                self.assertIsNone(shape)
                self.assertTrue(errors)
        self.assertTrue(lint.parse_shapes({})[1])


class PlacementTest(unittest.TestCase):
    def test_spawns_use_grown_shapes(self):
        for kind in ("spawn", "respawn"):
            self.assertEqual(len(check([CIRCLE], [Placement(kind, "p", Point(1.3, 0))]).errors), 1)
            self.assertEqual(check([CIRCLE], [Placement(kind, "p", Point(1.5, 0))]).errors, [])

    def test_npcs_and_portals_use_raw_shapes(self):
        for kind in ("npc", "quest_giver", "portal"):
            self.assertEqual(len(check([CIRCLE], [Placement(kind, "p", Point(0.9, 0))]).errors), 1)
            self.assertEqual(check([CIRCLE], [Placement(kind, "p", Point(1.3, 0))]).errors, [])

    def test_unreachable_npc_warns(self):
        # A ring of shapes around an NPC standing in a 0.2 m gap.
        ring = [Shape("obb", x, z, 0, 2, half_w=w, half_d=d, label="w")
                for x, z, w, d in ((4, 0, 3.8, 8), (-4, 0, 3.8, 8), (0, 4, 8, 3.8), (0, -4, 8, 3.8))]
        report = check(ring, [Placement("quest_giver", "q", Point(0, 0))])
        self.assertEqual(report.errors, [])
        self.assertEqual(len(report.warnings), 1)
        self.assertEqual(check(ring[1:2], [Placement("quest_giver", "q", Point(0, 0))]).warnings, [])

    def test_patrol_includes_closing_segment_and_growth(self):
        route = [Point(1.3, -5), Point(10, 0), Point(1.3, 5)]
        report = check([CIRCLE], patrols=[("kael", route, [])])
        self.assertEqual(len(report.errors), 1)
        self.assertIn("segment 2", report.errors[0])


class CliTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)

    def write(self, name, data):
        path = self.dir / name
        path.write_text(json.dumps(data))
        return str(path)

    def run_cli(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = lint.main(["--golden", str(self.dir / "golden.json"), *args])
        return code, out.getvalue(), err.getvalue()

    def test_missing_or_empty_colliders_pass(self):
        a = self.write("zone_1.json", {"zone_id": 1})
        b = self.write("zone_2.json", {"zone_id": 2, "colliders": []})
        code, out, _ = self.run_cli(a, b)
        self.assertEqual(code, 0)
        self.assertEqual(out.count("no shapes defined"), 2)

    def test_only_zone_files_are_found(self):
        for n in ("zone_1.json", "zone_1_heightmap.json", "zone_1_tiles.json"):
            self.write(n, {})
        self.assertEqual([p.name for p in lint.find_zone_files(self.dir)], ["zone_1.json"])
        self.assertGreaterEqual(len(lint.find_zone_files()), 2)

    def test_cli_with_placements_file(self):
        zone = self.write("zone_1.json", {"zone_id": 1, "colliders": [RAW_CIRCLE]})
        bad = self.write("p.json", {"1": {"points": [{"kind": "spawn", "name": "hub", "x": 1.2, "z": 0}]}})
        code, _, err = self.run_cli(zone, "--placements", bad)
        self.assertEqual(code, 1)
        self.assertIn("hub", err)
        good = self.write("p.json", {"1": {"patrols": [{"name": "g", "waypoints": [[5, 5], [9, 5], [9, 9]]}]}})
        self.assertEqual(self.run_cli(zone, "--placements", good)[0], 0)

    def test_constants_from_golden_header(self):
        report = Report()
        self.assertEqual(lint.load_constants(self.dir / "none.json", report), Constants(0.4, 1.8))
        path = self.write("g.json", {"constants": {"player_radius": 0.5, "player_height": 2.0}})
        self.assertEqual(lint.load_constants(path, report), Constants(0.5, 2.0))
        path = self.write("g.json", {"constants": {"PLAYER_COLLISION_RADIUS": 0.3, "PLAYER_COLLISION_HEIGHT": 1.7}})
        self.assertEqual(lint.load_constants(path, report), Constants(0.3, 1.7))
        path = self.write("g.json", {"constants": {"player_radius": -1}})
        with self.assertRaises(ValueError):
            lint.load_constants(path, report)

    def test_zone_without_placements_warns(self):
        code, out, _ = self.run_cli(self.write("zone_99.json", {"zone_id": 99, "colliders": [RAW_CIRCLE]}))
        self.assertEqual(code, 0)
        self.assertIn("only the collider schema was checked", out)
        code, _, _ = self.run_cli(self.write("zone_99.json", {"zone_id": 99, "colliders_version": 2, "colliders": [RAW_CIRCLE]}))
        self.assertEqual(code, 1)

    def test_golden_case_reader(self):
        door = {**RAW_BOX, "world_object_id": 7}
        doc = {"cases": [
            {"name": "blocked", "colliders": [door], "start": [0, 0, 2], "move": [0, -4], "expected": [0, 0, 0.9]},
            {"name": "open", "colliders": [door], "open_doors": [7], "start": [0, 0, 2], "move": [0, -4], "expected": [0, 0, -2]},
        ]}
        cases = list(lint.golden_cases(doc))
        self.assertEqual(len(cases), 2)
        for case in cases:
            assert_golden(self, case, Constants(), 0.001)


def assert_golden(test, case, consts, tol, height=None):
    """Golden cases are moves. The resolved end is never inside a grown shape,
    and a move is deflected exactly when its straight path crosses one."""
    name, shapes, start, target, end = case
    if name == "push_out_cancelled_by_second_shape":
        # The intended exception: pushing out of the first circle would enter
        # the second, so the player remains at the starting position.
        r, h = consts.radius, consts.height
        test.assertEqual(len(shapes), 2)
        a, b = shapes
        dx, dz = start.x - a.x, start.z - a.z
        dist = math.hypot(dx, dz)
        reach = a.r + r
        pushed = Point(a.x + dx / dist * reach, a.z + dz / dist * reach, start.y)
        test.assertTrue(lint.point_in_shape(a, start, r - tol, h))
        test.assertFalse(lint.point_in_shape(b, start, r, h))
        test.assertTrue(lint.point_in_shape(b, pushed, r - tol, h))
        test.assertEqual((end.x, end.z, end.y), (start.x, start.z, start.y))
        test.assertNotEqual((target.x, target.z), (start.x, start.z))
        return
    r, h = consts.radius, consts.height
    if height is None:
        test.assertFalse([s.label for s in shapes if lint.point_in_shape(s, end, r - tol, h)], "end inside a shape")
        crossed = any(lint.segment_crosses(s, start, target, r, h) for s in shapes)
    else:
        end_ground = Point(end.x, end.z, height(end.x, end.z))
        test.assertFalse(
            [s.label for s in shapes if lint.point_in_shape(s, end, r - tol, h)
             or lint.point_in_shape(s, end_ground, r - tol, h)],
            "end inside a shape")
        dist = math.hypot(target.x - start.x, target.z - start.z)
        n = int(min(max(math.ceil(dist / 0.25 - 1e-6), 1), 4096))
        crossed = False
        y0 = start.y
        for i in range(n):
            ax = start.x + (target.x - start.x) * i / n
            az = start.z + (target.z - start.z) * i / n
            bx = start.x + (target.x - start.x) * (i + 1) / n
            bz = start.z + (target.z - start.z) * (i + 1) / n
            y1 = height(bx, bz)
            for s in shapes:
                blocks = (y0 < s.y_max and y0 + h > s.y_min) or (y1 < s.y_max and y1 + h > s.y_min)
                if blocks and lint.segment_hits(s, ax, az, bx, bz, r):
                    crossed = True
            y0 = y1
    deflected = math.hypot(end.x - target.x, end.z - target.z) > tol
    test.assertEqual(crossed, deflected)


class RepoDataTest(unittest.TestCase):
    def test_server_placements_parse(self):
        src = lint.SERVER_ZONE_SRC.read_text()
        for zone_id in (1, 2):
            p = lint.ground(lint.placements_from_server(src, zone_id), lint.load_heightmap(zone_id))
            self.assertEqual({q.kind for q in p.points}, {"spawn", "respawn", "npc", "quest_giver", "portal"})
            self.assertTrue(p.patrols)
            self.assertTrue(all(q.pos.y is not None for q in p.points))

    def test_heightmap_matches_golden_samples(self):
        for zone_id in (1, 2):
            height = lint.load_heightmap(zone_id)
            meta = json.loads((lint.TERRAIN_DIR / f"zone_{zone_id}_heightmap.json").read_text())
            for s in meta["golden_samples"]:
                self.assertAlmostEqual(height(s["x"], s["z"]), s["y"], delta=0.002)

    @unittest.skipUnless(lint.GOLDEN_PATH.exists(), "collision_golden.json not in the repo yet")
    def test_agrees_with_golden_cases(self):
        consts = lint.load_constants(lint.GOLDEN_PATH, Report())
        doc = json.loads(lint.GOLDEN_PATH.read_text())
        cases = list(lint.golden_cases(doc))
        self.assertTrue(cases)
        terrains = {}
        for raw, case in zip(doc["cases"], cases):
            with self.subTest(case=case[0]):
                height = None
                if raw.get("colliders") is None:
                    zone = raw["zone"]
                    if zone not in terrains:
                        terrains[zone] = lint.load_heightmap(zone)
                    height = terrains[zone]
                assert_golden(self, case, consts, doc.get("tolerance", 0.001), height)


class ZoneLinksSchemaTest(unittest.TestCase):
    def lint(self, mutate):
        doc = json.loads((lint.TERRAIN_DIR / "zone_links.json").read_text())
        mutate(doc)
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d)
            for f in lint.TERRAIN_DIR.iterdir():
                if f.is_file() and (f.suffix in (".json", ".r16")) and f.name != "zone_links.json":
                    (tmp / f.name).symlink_to(f)
            (tmp / "zone_links.json").write_text(json.dumps(doc))
            report = Report()
            lint.lint_zone_links(tmp, Constants(), report)
            return report

    def test_repository_links_match_schema(self):
        self.assertEqual(self.lint(lambda d: None).errors, [])

    def test_schema_mismatches_fail(self):
        mutations = [
            lambda d: d.pop("version"),
            lambda d: d.update(version=2),
            lambda d: d.update(version=True),
            lambda d: d.update(extra=1),
            lambda d: d["links"][0].pop("width"),
            lambda d: d["links"][0].update(start=[100]),
            lambda d: d["links"][0].update(zone_ids=[1, 1]),
            lambda d: d["links"][0].update(id=3),
        ]
        for i, m in enumerate(mutations):
            with self.subTest(i=i):
                errors = self.lint(m).errors
                self.assertTrue(any("schema mismatch" in e for e in errors), errors)


class ZoneLinksSlopeTest(unittest.TestCase):
    def lint(self, x=None, z=None, rise=0.0, zone=1):
        """Lint a private copy, optionally raising one local heightmap vertex."""
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d)
            for f in lint.TERRAIN_DIR.iterdir():
                if f.is_file() and f.suffix in (".json", ".r16"):
                    (tmp / f.name).symlink_to(f)
            if x is not None:
                meta_path = tmp / f"zone_{zone}_heightmap.json"
                if not meta_path.exists():
                    meta_path = tmp / f"zone_{zone}.json"
                meta = json.loads(meta_path.read_text())
                path = tmp / meta["heightmap_file"]
                raw = bytearray(path.read_bytes())
                ix = round((x - meta["origin_x"]) / meta["vertex_spacing"])
                iz = round((z - meta["origin_z"]) / meta["vertex_spacing"])
                offset = 2 * (iz * meta["width"] + ix)
                value = struct.unpack_from("<H", raw, offset)[0]
                value += round(rise / meta["height_scale"])
                struct.pack_into("<H", raw, offset, value)
                path.unlink()
                path.write_bytes(raw)
            report = Report()
            lint.lint_zone_links(tmp, Constants(), report)
            return [e for e in report.errors if "slope" in e], report

    def test_repository_slopes_pass(self):
        errors, report = self.lint()
        self.assertEqual(report.errors, [])

    def test_corridor_slope_over_35_fails(self):
        # z1_z3 corridor in Zone 1: original profile is about 3.10 m at u=5.
        errors, _ = self.lint(35, -105, 0.9)
        self.assertTrue(any("'z1_z3' corridor in zone 1" in e and "35°" in e for e in errors), errors)

    def test_approach_slope_over_35_fails(self):
        # Extended east-road approach, 40 m before the Zone 1 mouth.
        errors, _ = self.lint(60, 0, 2.0)
        self.assertTrue(any("'z1_z2' approach in zone 1" in e and "35°" in e for e in errors), errors)

    def test_side_band_slope_over_60_fails(self):
        errors, _ = self.lint(45, -105, 5.0)
        self.assertTrue(any("'z1_z3' corridor side band in zone 1" in e and "60°" in e
                            for e in errors), errors)

    def test_zone_3_side_band_between_35_and_60_passes(self):
        # Zone 3 city approach is flat. Raising a side vertex by 1 m gives 45°.
        errors, _ = self.lint(90 + 10, 90, 1.0, zone=3)
        self.assertEqual(errors, [])

    def test_zone_3_side_band_over_60_fails(self):
        errors, _ = self.lint(90 + 10, 90, 2.0, zone=3)
        self.assertTrue(any("'z2_z3' approach side band in zone 3" in e and "60°" in e
                            for e in errors), errors)


if __name__ == "__main__":
    unittest.main()
