#!/usr/bin/env python3
"""Stable scatter IDs across terrain changes and corridor clearing."""
import json
import re
import shutil
import struct
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import bake_biome_scatter as bake  # noqa: E402
import generate_zone_colliders as gen  # noqa: E402


class StableScatterTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        for f in HERE.iterdir():
            if f.is_file() and f.suffix in (".json", ".r16"):
                shutil.copy2(f, self.dir / f.name)
        old_gen, old_bake = gen.TERRAIN_DIR, bake.TERRAIN_DIR
        gen.TERRAIN_DIR = self.dir
        bake.TERRAIN_DIR = self.dir

        def restore():
            gen.TERRAIN_DIR = old_gen
            bake.TERRAIN_DIR = old_bake

        self.addCleanup(restore)

    def scattered(self, zone):
        colliders, cleared = gen.generated_colliders(zone)
        return ({c["id"]: c for c in colliders if c.get("source") in gen.SCATTER_SOURCES},
                set(cleared))

    def test_rebake_with_modified_heightmap_keeps_surviving_ids(self):
        before = {z: self.scattered(z)[0] for z in (1, 2)}
        baked = bake.bake()
        baked_path = self.dir / "biome_scatter_baked.json"
        self.assertEqual(json.loads(baked), json.loads(baked_path.read_text()))

        for z in (1, 2):
            meta = json.loads((self.dir / f"zone_{z}_heightmap.json").read_text())
            path = self.dir / meta["heightmap_file"]
            raw = bytearray(path.read_bytes())
            # Flood a region to remove some existing props while leaving others.
            flooded = round((meta["water_level"] - 1.0 - meta["min_height"]) / meta["height_scale"])
            for iz in range(meta["height"]):
                zcoord = meta["origin_z"] + iz * meta["vertex_spacing"]
                for ix in range(meta["width"]):
                    xcoord = meta["origin_x"] + ix * meta["vertex_spacing"]
                    if -40 <= xcoord <= 40 and -40 <= zcoord <= 40:
                        struct.pack_into("<H", raw, 2 * (iz * meta["width"] + ix), flooded)
            path.write_bytes(raw)

        baked_path.write_text(bake.bake())
        for z in (1, 2):
            with self.subTest(zone=z):
                after, _ = self.scattered(z)
                by_id = set(before[z]) & set(after)
                self.assertGreater(len(by_id), 50)
                self.assertTrue(set(before[z]) - set(after), "modified terrain should remove some props")
                for cid in by_id:
                    for key in ("x", "z", "r", "source"):
                        self.assertEqual(before[z][cid][key], after[cid][key], (cid, key))
                old_positions = {(c["source"], c["x"], c["z"]): cid for cid, c in before[z].items()}
                for cid, c in after.items():
                    old = old_positions.get((c["source"], c["x"], c["z"]))
                    if old is not None:
                        self.assertEqual(cid, old)

    def test_changed_clearing_keeps_surviving_ids(self):
        before = {z: self.scattered(z) for z in (1, 2)}
        path = self.dir / "zone_links.json"
        doc = json.loads(path.read_text())
        # Change which links are cleared, leaving the baked scatter unchanged.
        doc["links"] = [l for l in doc["links"] if l["id"] != "z1_z2"]
        path.write_text(json.dumps(doc))
        changed = False
        for z in (1, 2):
            after, cleared = self.scattered(z)
            old, old_cleared = before[z]
            changed |= cleared != old_cleared
            self.assertEqual(old, after)
        self.assertTrue(changed)

    def test_ids_use_original_indices_with_gaps(self):
        baked = json.loads((self.dir / "biome_scatter_baked.json").read_text())
        for z in (1, 2):
            rows = baked[str(z)]
            colliders, _ = self.scattered(z)
            ids = [f"z{z}_{row[0]}_{row[6]:03d}" for row in rows]
            self.assertEqual(list(colliders), ids)
            self.assertEqual(len(ids), len(set(ids)))
            for kind in ("pine", "oak", "boulder"):
                indices = [row[6] for row in rows if row[0] == kind]
                self.assertEqual(indices, sorted(indices))
                self.assertGreater(indices[-1] + 1, len(indices), "filtered candidates leave gaps")

    def test_overlap_generator_keeps_authored_and_earlier_props(self):
        def circle(cid, x, source):
            return {"id": cid, "type": "circle", "x": x, "z": 0, "r": 0.5,
                    "y_min": -1, "y_max": 3, "source": source}
        fixed = circle("pillar", 0, "scenery:ruin_pillar")
        first = circle("z1_pine_001", 1.3, "scenery:pine")
        second = circle("z1_pine_004", 5, "scenery:pine")
        third = circle("z1_boulder_002", 6.3, "scenery:boulder")
        fourth = circle("z1_oak_007", 10, "scenery:oak")
        result = gen.reject_overlapping_scatter([first, second, third, fourth, fixed])
        self.assertEqual([c["id"] for c in result],
                         ["z1_pine_004", "z1_oak_007", "pillar"])

    def test_shared_client_scatter_has_authored_obstacles(self):
        source = (HERE.parent.parent / "client-ue/Source/AethervaleCore/Private/BiomeScatter.cpp").read_text()
        blocks = re.findall(r"cfg\.solid_obstacles\s*=\s*\{(.*?)\n\t\t\};", source, re.S)
        self.assertEqual(len(blocks), 2)
        for z, block in zip((1, 2), blocks):
            parsed = []
            for row in re.findall(r"\{([^{}]+)\}", block):
                vals = [v.strip() for v in row.split(",")]
                parsed.append([float(vals[0]), float(vals[1]), vals[2] == "true"] +
                              [float(v) for v in vals[3:]])
            expected = []
            for c in gen.build(z):
                if c.get("source") in gen.SCATTER_SOURCES:
                    continue
                expected.append([c["x"], c["z"], c["type"] == "circle", c.get("r", 0.0),
                                 c.get("half_w", 0.0), c.get("half_d", 0.0), c.get("yaw_deg", 0.0)])
            self.assertEqual(parsed, expected)


if __name__ == "__main__":
    unittest.main()
