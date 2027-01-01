import contextlib
import io
import json
import math
import struct
import sys
import tempfile
import unittest
import unittest.mock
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

    def test_unreachable_npc_fails(self):
        # A ring of shapes around an NPC standing in a 0.2 m gap.
        ring = [Shape("obb", x, z, 0, 2, half_w=w, half_d=d, label="w")
                for x, z, w, d in ((4, 0, 3.8, 8), (-4, 0, 3.8, 8), (0, 4, 8, 3.8), (0, -4, 8, 3.8))]
        placements = Placements([Placement("spawn", "entry", Point(-12, 0)),
                                 Placement("quest_giver", "q", Point(0, 0))])
        report = Report()
        lint.check_structure_and_reachability(ring, placements, Constants(), report)
        self.assertEqual(report.warnings, [])
        self.assertEqual(len(report.errors), 1)
        self.assertIn("no interaction point", report.errors[0])
        report = Report()
        lint.check_structure_and_reachability([], placements, Constants(), report)
        self.assertEqual(report.errors, [])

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
        zone = self.write("zone_1.json", {"zone_id": 1, "colliders": [{**RAW_CIRCLE, "blocks_los": False}]})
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
        code, out, _ = self.run_cli(self.write("zone_99.json", {"zone_id": 99, "colliders": [{**RAW_CIRCLE, "blocks_los": False}]}))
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


class NpcSpawnLintTest(unittest.TestCase):
    fixture = Path(__file__).resolve().parent / "fixtures" / "npc_spawn_failing.json"

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.data = json.loads(self.fixture.read_text())

    def run_cli(self, points=None, seal=False):
        data = json.loads(json.dumps(self.data))
        if points is not None:
            data["placements"]["3"]["points"] = [{"kind": "spawn", "name": "entry", "x": 9, "z": 9}] + points
        if seal:
            data["zone"]["colliders"].append(
                {"id": "house_wall_east_door", "type": "obb", "x": 4.7, "z": 0, "half_w": 0.3,
                 "half_d": 1.2, "yaw_deg": 0, "y_min": 0, "y_max": 4, "source": "house", "blocks_los": True})
        zone = self.dir / "zone_3.json"
        placements = self.dir / "placements.json"
        zone.write_text(json.dumps(data["zone"]))
        placements.write_text(json.dumps(data["placements"]))
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = lint.main(["--golden", str(self.dir / "golden.json"), str(zone),
                              "--placements", str(placements)])
        return code, err.getvalue()

    def test_failing_fixture_reports_walls_and_interaction_points(self):
        code, err = self.run_cli()
        self.assertEqual(code, 1)
        for name, wall in (
            ("NPC in east wall", "house_wall_east_a"),
            ("NPC scraping north wall", "house_wall_north"),
            ("Mailbox in city wall", "city_wall_west"),
            ("Interaction point", "house_wall_south"),
        ):
            with self.subTest(name=name):
                lines = [line for line in err.splitlines() if f"'{name}'" in line and "wall or building" in line]
                self.assertTrue(any(wall in line for line in lines), err)

    def test_interior_npc_is_valid_when_reached_through_door(self):
        points = [
            {"kind": "npc", "name": "vendor", "x": 3.0, "z": 0},
            {"kind": "mailbox", "name": "mailbox", "x": 7, "z": 2},
        ]
        self.assertEqual(self.run_cli(points), (0, ""))

    def test_sealed_building_fails_even_near_an_outer_wall(self):
        # The player can stand just outside the north wall, less than 5 m from
        # the NPC, but that is not an interaction point inside the building.
        points = [{"kind": "npc", "name": "sealed vendor", "x": 0, "z": -3}]
        for use_numpy in (True, False):
            with self.subTest(numpy=use_numpy):
                modules = {} if use_numpy else {"numpy": None}
                with unittest.mock.patch.dict(sys.modules, modules):
                    code, err = self.run_cli(points, seal=True)
                    self.assertEqual(code, 1)
                    self.assertIn("'sealed vendor'", err)
                    self.assertIn("no interaction point", err)
                    self.assertEqual(self.run_cli(points), (0, ""))

    def test_door_narrower_than_player_is_unreachable(self):
        points = [{"kind": "npc", "name": "vendor", "x": 0, "z": 0}]
        # Extend both door-side walls so only a 0.6 m gap remains.
        for c in self.data["zone"]["colliders"]:
            if c["id"] == "house_wall_east_a":
                c.update(z=-2.65, half_d=2.35)
            elif c["id"] == "house_wall_east_b":
                c.update(z=2.65, half_d=2.35)
        code, err = self.run_cli(points)
        self.assertEqual(code, 1)
        self.assertIn("no interaction point", err)

    def test_missing_entry_fails(self):
        shapes, _ = lint.parse_shapes(self.data["zone"]["colliders"])
        report = Report()
        lint.check_structure_and_reachability(
            shapes, Placements([Placement("npc", "vendor", Point(8, 8))]), Constants(), report)
        self.assertTrue(any("no zone entry" in e for e in report.errors))

    def test_server_world_objects_are_parsed(self):
        src = lint.SERVER_ZONE_SRC.read_text()
        self.assertEqual(len(lint.world_objects_from_server(src, 1)), 10)
        self.assertEqual(len(lint.world_objects_from_server(src, 2)), 10)
        self.assertEqual([p.object_id for p in lint.world_objects_from_server(src, 3)], [3000201])
        mailbox = (
            "fn build_zone_3_world_objects(_terrain: &dyn TerrainSampler) -> BTreeMap<u64, WorldObject> {\n"
            "    WorldObject {\n"
            "        kind: WorldObjectKind::Mailbox,\n"
            "        name: \"Kingsmarket Mailbox\",\n"
            "        position: at(12.3, 30.3),\n"
            "    }\n"
            "}\n"
        )
        parsed = lint.world_objects_from_server(mailbox, 3)
        self.assertEqual([(p.kind, p.pos.x, p.pos.z) for p in parsed], [("mailbox", 12.3, 30.3)])

    def test_repository_hobb_moved_into_wall_fails(self):
        src = lint.SERVER_ZONE_SRC.read_text()
        body = lint._fn_body(src, "build_zone_3_npcs")
        changed = body.replace("at(20.0, 39.0)", "at(21.5, 39.0)")
        self.assertNotEqual(body, changed)
        placements = lint.ground(lint.placements_from_server(src.replace(body, changed), 3),
                                 lint.load_heightmap(3))
        report = Report()
        lint.lint_zone(lint.TERRAIN_DIR / "zone_3.json", Constants(), report, lambda _: placements)
        self.assertTrue(any("Hobb Barrelwick" in e and "z3_provisioner_wall_east" in e for e in report.errors),
                        report.errors)


class ReachabilityFixturesTest(unittest.TestCase):
    fixture = Path(__file__).resolve().parent / "fixtures" / "npc_reachability_cases.json"

    def run_case(self, data, case):
        with tempfile.TemporaryDirectory() as tmp:
            d = Path(tmp)
            zone, placements = d / "zone_3.json", d / "placements.json"
            zone.write_text(json.dumps(case["zone"]))
            placements.write_text(json.dumps({"3": {"points": [data["entry"], case["npc"]]}}))
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                code = lint.main(["--golden", str(d / "golden.json"), str(zone), "--placements", str(placements)])
            return code, out.getvalue(), err.getvalue()

    def setUp(self):
        self.data = json.loads(self.fixture.read_text())

    def grid(self, case):
        shapes, errors = lint.parse_shapes(case["zone"]["colliders"])
        self.assertEqual(errors, [])
        e = self.data["entry"]
        return shapes, lint.WalkableGrid(shapes, case["zone"]["bounds"], Point(e["x"], e["z"]), Constants().radius)

    def test_must_fail_fixtures(self):
        for name, case in self.data["cases"].items():
            for use_numpy in (True, False):
                with self.subTest(name=name, numpy=use_numpy):
                    modules = {} if use_numpy else {"numpy": None}
                    with unittest.mock.patch.dict(sys.modules, modules):
                        code, out, err = self.run_case(self.data, case)
                    self.assertEqual(code, 1, out + err)
                    self.assertIn(case["npc"]["name"], err)
                    self.assertIn(case["error"], err)
                    self.assertNotIn("WARNING", out)

    def test_disconnected_pocket_has_visible_free_points_but_fails(self):
        case = self.data["cases"]["npc_next_to_disconnected_pocket"]
        shapes, grid = self.grid(case)
        npc = Point(case["npc"]["x"], case["npc"]["z"], 0.0)
        pocket = Point(3.0, 0.0, 0.0)
        i, j = grid.cell(pocket.x, pocket.z)
        self.assertFalse(grid.at(i, j))
        self.assertFalse(any(lint.point_in_shape(s, pocket, Constants().radius) for s in shapes))
        self.assertLessEqual(math.hypot(pocket.x - npc.x, pocket.z - npc.z), lint.INTERACT_RANGE)
        self.assertFalse(any(lint.interaction_los_blocked(s, pocket, npc) for s in shapes))
        # Opening both outer and pocket barriers from the NPC's side connects the area.
        case["zone"]["colliders"] = [c for c in case["zone"]["colliders"] if c["id"] != "outer_barrier_east"]
        self.assertEqual(self.run_case(self.data, case)[0], 0)

    def test_through_wall_fixture_passes_when_blocks_los_is_false(self):
        case = self.data["cases"]["npc_only_through_wall"]
        shapes, grid = self.grid(case)
        # The other side of the zone is reachable by walking around the divider.
        self.assertTrue(grid.at(*grid.cell(12, 0)))
        self.assertTrue(grid.at(*grid.cell(-1, 0)))
        self.assertEqual(self.run_case(self.data, case)[0], 1)
        for c in case["zone"]["colliders"]:
            if c["id"] == "divider_wall":
                c["blocks_los"] = False
        self.assertEqual(self.run_case(self.data, case)[0], 0)

    def test_line_of_sight_ignores_grazing_faces_and_corners(self):
        wall = Shape("obb", 0, 0, 0, 3, half_w=2, half_d=0.5, blocks_los=True)
        cases = [
            ("long face", (-3, 0.5), (3, 0.5), False),
            ("opposite long face", (-3, -0.5), (3, -0.5), False),
            ("short face", (2, -2), (2, 2), False),
            ("corner", (1, 1.5), (3, -0.5), False),
            ("opposite corner", (-1, -1.5), (-3, 0.5), False),
            ("interior", (0, -2), (0, 2), True),
            ("interior near corner", (1, 1), (3, -1), True),
        ]
        for name, (ax, az), (bx, bz), blocked in cases:
            a, b = Point(ax, az, 0), Point(bx, bz, 0)
            with self.subTest(name=name):
                self.assertEqual(lint.interaction_los_blocked(wall, a, b), blocked)
                self.assertEqual(lint.interaction_los_blocked(wall, b, a), blocked)

    def test_line_of_sight_uses_only_blocks_los_field(self):
        a, b = Point(-2, 0, 0), Point(2, 0, 0)
        prop = Shape("circle", 0, 0, 0, 6.0, r=0.5, collider_id="named_wall", source="house")
        wall = Shape("circle", 0, 0, 0, 1.2, r=0.5, collider_id="arbitrary", blocks_los=True)
        overhead = Shape("obb", 0, 0, 2.0, 4.0, half_w=0.3, half_d=2, blocks_los=True)
        rotated = Shape("obb", 0, 0, 0, 4, half_w=2, half_d=0.3, yaw_deg=90, blocks_los=True)
        self.assertFalse(lint.interaction_los_blocked(prop, a, b))
        self.assertTrue(lint.interaction_los_blocked(wall, a, b))
        self.assertFalse(lint.interaction_los_blocked(overhead, a, b))
        self.assertTrue(lint.interaction_los_blocked(rotated, a, b))

        # A mailbox's own tall collider does not hide the mailbox.
        shapes, _ = lint.parse_shapes([{
            "id": "mailbox", "type": "circle", "x": 3, "z": 0, "r": 0.2,
            "y_min": 0, "y_max": 1.5, "world_object_id": 3000010, "blocks_los": False}])
        report = Report()
        placements = Placements(
            [Placement("spawn", "entry", Point(0, 0, 0))],
            interactions=[Placement("mailbox", "mail", Point(3, 0, 0), object_id=3000010)])
        lint.check_structure_and_reachability(
            shapes, placements, Constants(), report,
            bounds={"min_x": -2, "max_x": 6, "min_z": -4, "max_z": 4})
        self.assertEqual(report.errors, [])

    def test_default_lint_reads_hand_edited_zone_3(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = Path(tmp)
            for original in lint.find_zone_files():
                (d / original.name).write_text(original.read_text())
            zone = json.loads((d / "zone_3.json").read_text())
            src = lint.SERVER_ZONE_SRC.read_text()
            hobb = next(p for p in lint.placements_from_server(src, 3).points if p.name.startswith("Hobb"))
            zone["colliders"].append({
                "id": "hand_edited_wall", "type": "circle", "x": hobb.pos.x, "z": hobb.pos.z,
                "r": 0.5, "y_min": 0, "y_max": 3, "blocks_los": True})
            (d / "zone_3.json").write_text(json.dumps(zone))
            seen = []

            def placements(zone_id):
                seen.append(zone_id)
                return lint.placements_from_server(src, zone_id)

            errors = []
            for f in lint.find_zone_files(d):
                report = Report()
                lint.lint_zone(f, Constants(), report, placements)
                errors += report.errors
            self.assertEqual(seen, [1, 2, 3])
            self.assertTrue(any(e.startswith("zone_3.json:") and "Hobb" in e and "hand_edited_wall" in e
                                for e in errors), errors)



    def test_repository_zones_require_boolean_blocks_los(self):
        src = lint.SERVER_ZONE_SRC.read_text()
        for original in lint.find_zone_files():
            base = json.loads(original.read_text())
            self.assertTrue(all(isinstance(c.get("blocks_los"), bool) for c in base["colliders"]))
            with tempfile.TemporaryDirectory() as tmp:
                path = Path(tmp) / original.name
                for bad in ("missing", None, "true", 1):
                    with self.subTest(zone=original.name, bad=bad):
                        data = json.loads(original.read_text())
                        if bad == "missing":
                            del data["colliders"][0]["blocks_los"]
                        else:
                            data["colliders"][0]["blocks_los"] = bad
                        path.write_text(json.dumps(data))
                        report = Report()
                        lint.lint_zone(path, Constants(), report, lambda z: lint.placements_from_server(src, z))
                        self.assertTrue(any("'blocks_los' must be a boolean" in e for e in report.errors),
                                        report.errors)

    def test_kingsmarket_walls_block_and_props_do_not(self):
        data = json.loads((lint.TERRAIN_DIR / "zone_3.json").read_text())
        by_id = {c["id"]: c for c in data["colliders"]}
        for c in data["colliders"]:
            source = c.get("source")
            if source in ("counter", "forge", "anvil", "market_stall", "brazier"):
                self.assertFalse(c["blocks_los"], c["id"])
        for cid in ("z3_bowyer_wall_north", "z3_blacksmith_wall_west", "z3_city_wall_north"):
            self.assertTrue(by_id[cid]["blocks_los"], cid)


    def test_repository_mailboxes_need_reachable_visible_interaction_points(self):
        src = lint.SERVER_ZONE_SRC.read_text()
        expected = {1: 3000010, 2: 3000110, 3: 3000201}
        for zone_id, object_id in expected.items():
            with self.subTest(zone=zone_id):
                placements = lint.ground(lint.placements_from_server(src, zone_id), lint.load_heightmap(zone_id))
                mailboxes = [p for p in placements.interactions if p.kind == "mailbox"]
                self.assertEqual([p.object_id for p in mailboxes], [object_id])
                mailbox = mailboxes[0]
                zone = json.loads((lint.TERRAIN_DIR / f"zone_{zone_id}.json").read_text())
                x, z = mailbox.pos.x, mailbox.pos.z
                y = 0.0 if mailbox.pos.y is None else mailbox.pos.y

                def barrier(name, dx, dz, hw, hd, height, blocks):
                    return {"id": name, "type": "obb", "x": x + dx, "z": z + dz,
                            "half_w": hw, "half_d": hd, "yaw_deg": 0, "y_min": y - 2,
                            "y_max": y + height, "blocks_los": blocks}

                def errors():
                    with tempfile.TemporaryDirectory() as tmp:
                        path = Path(tmp) / f"zone_{zone_id}.json"
                        path.write_text(json.dumps(zone))
                        report = Report()
                        lint.lint_zone(path, Constants(), report, lambda _: placements)
                        return [e for e in report.errors if "mailbox 'Mailbox'" in e and "no interaction point" in e]

                self.assertEqual(errors(), [])
                original = list(zone["colliders"])
                # A small sealed enclosure around the mailbox: players can stand
                # within 5 m outside it, but only through its walls.
                walls = [
                    barrier("enclosure_n", 0, -1.5, 1.7, 0.2, 4, True),
                    barrier("enclosure_s", 0, 1.5, 1.7, 0.2, 4, True),
                    barrier("enclosure_w", -1.5, 0, 0.2, 1.7, 4, True),
                    barrier("enclosure_e", 1.5, 0, 0.2, 1.7, 4, True),
                ]
                zone["colliders"] = original + walls
                self.assertTrue(errors())
                zone["colliders"] = original + walls[1:]
                self.assertEqual(errors(), [])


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


class ScatterOverlapTest(unittest.TestCase):
    def run_lint(self, colliders, cleared=()):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "zone_99.json"
            path.write_text(json.dumps({"zone_id": 99, "colliders": [{"blocks_los": False, **c} for c in colliders],
                                        "corridor_cleared_props": list(cleared)}))

            def no_placements(zone_id):
                raise lint.NoPlacements("fixture")

            report = Report()
            lint.lint_zone(path, Constants(), report, no_placements)
            return report

    def test_overlapping_scatter_must_fail(self):
        oak = {**RAW_CIRCLE, "id": "z99_oak_001", "source": "scenery:oak", "r": 0.3}
        boulder = {**oak, "id": "z99_boulder_002", "source": "scenery:boulder", "x": 0.4, "r": 0.6}
        near = {**boulder, "x": 1.2}  # 0.3 m gap: footprints do not touch, but player-radius margin does.
        wall = {**RAW_BOX, "id": "z99_tent", "source": "scenery:tent", "x": 2.4, "yaw_deg": 0}
        for other in (boulder, near, wall):
            with self.subTest(other=other):
                errors = self.run_lint([oak, other]).errors
                self.assertEqual(len(errors), 1, errors)
                self.assertIn("overlapping colliders", errors[0])

    def test_separated_and_cleared_scatter_pass(self):
        oak = {**RAW_CIRCLE, "id": "z99_oak_001", "source": "scenery:oak", "r": 0.3}
        # Gap exactly equals the player radius.
        boulder = {**oak, "id": "z99_boulder_002", "source": "scenery:boulder", "x": 1.3, "r": 0.6}
        self.assertEqual(self.run_lint([oak, boulder]).errors, [])
        overlap = {**boulder, "x": 0.2}
        self.assertEqual(self.run_lint([oak, overlap], [overlap["id"]]).errors, [])

    def test_authored_compound_colliders_may_touch(self):
        a = {**RAW_BOX, "id": "wall_a", "source": "gate"}
        b = {**RAW_BOX, "id": "wall_b", "source": "gate"}
        self.assertEqual(self.run_lint([a, b]).errors, [])

    def test_full_east_approach_clearing_is_linted(self):
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d)
            for f in lint.TERRAIN_DIR.iterdir():
                if f.is_file() and f.suffix in (".json", ".r16"):
                    (tmp / f.name).symlink_to(f)
            path = tmp / "zone_1.json"
            zone = json.loads(path.read_text())
            path.unlink()
            zone["colliders"].append({**RAW_CIRCLE, "id": "fixture_tree", "source": "scenery:pine",
                                      "x": 55.0, "z": 0.0, "r": 0.3})
            path.write_text(json.dumps(zone))
            report = Report()
            lint.lint_zone_links(tmp, Constants(), report)
            self.assertTrue(any("fixture_tree" in e and "corridor_cleared_props" in e
                                for e in report.errors), report.errors)
            zone["corridor_cleared_props"].append("fixture_tree")
            path.write_text(json.dumps(zone))
            report = Report()
            lint.lint_zone_links(tmp, Constants(), report)
            self.assertEqual(report.errors, [])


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


    def test_slope_boundaries(self):
        """Exact limits pass and values 0.1 degree above them fail."""
        doc = json.loads((lint.TERRAIN_DIR / "zone_links.json").read_text())
        origins = {z: tuple(json.loads((lint.TERRAIN_DIR / f"zone_{z}.json").read_text())["world_origin"])
                   for z in (1, 2, 3)}
        link = next(l for l in doc["links"] if l["id"] == "z1_z2")
        doc = {**doc, "links": [link]}
        for area in ("corridor", "approach", "side band"):
            limit = 60.0 if area == "side band" else 35.0
            for angle in (limit, limit + 0.1):
                with self.subTest(area=area, angle=angle), tempfile.TemporaryDirectory() as d:
                    tmp = Path(d)
                    for z in (1, 2):
                        meta_name = f"zone_{z}_heightmap.json"
                        meta = json.loads((lint.TERRAIN_DIR / meta_name).read_text())
                        # A floating-point scale lets the fixture hit the exact angle.
                        meta["height_scale"] = math.tan(math.radians(angle)) * meta["vertex_spacing"]
                        meta["min_height"] = 0.0
                        (tmp / meta_name).write_text(json.dumps(meta))
                        grid = bytearray(2 * meta["width"] * meta["height"])
                        if z == 1:
                            ox, oz = origins[z]
                            # A planar step gives one row or column of cells the exact slope.
                            for iz in range(meta["height"]):
                                for ix in range(meta["width"]):
                                    x = meta["origin_x"] + ix * meta["vertex_spacing"] + ox
                                    z = meta["origin_z"] + iz * meta["vertex_spacing"] + oz
                                    if area == "corridor":
                                        high = x >= 108
                                    elif area == "approach":
                                        high = x >= 80
                                    else:
                                        high = z >= 12
                                    if high:
                                        struct.pack_into("<H", grid, 2 * (iz * meta["width"] + ix), 1)
                        (tmp / meta["heightmap_file"]).write_bytes(grid)
                    rows, _ = lint.zone_link_slopes(tmp, doc, origins)
                    part = "corridor side band" if area == "side band" else area
                    row = next(r for r in rows if r["zone"] == 1 and r["part"] == part)
                    self.assertAlmostEqual(row["max_deg"], angle, places=8)
                    self.assertEqual(row["violations"] > 0, angle > limit)

                    # Run through the public zone-link lint as well.
                    (tmp / "zone_links.json").write_text(json.dumps(doc))
                    for f in lint.TERRAIN_DIR.iterdir():
                        if f.is_file() and f.suffix in (".json", ".r16") and not (tmp / f.name).exists():
                            (tmp / f.name).symlink_to(f)
                    report = Report()
                    lint.lint_zone_links(tmp, Constants(), report)
                    errors = [e for e in report.errors if "slope" in e]
                    if angle == limit:
                        self.assertEqual(errors, [])
                    else:
                        self.assertTrue(any(f"'z1_z2' {part} in zone 1" in e and "slope" in e
                                            for e in errors), errors)


if __name__ == "__main__":
    unittest.main()
