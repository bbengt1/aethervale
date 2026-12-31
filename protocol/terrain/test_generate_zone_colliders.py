import copy
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import generate_zone_colliders as gen


class GenerateZoneCollidersTests(unittest.TestCase):
    def test_every_type_declares_blocks_los(self):
        structure_keys = {
            (template, part["part"])
            for template, parts in gen.FOOTPRINTS.items()
            for part in parts
        }
        self.assertEqual(structure_keys, set(gen.STRUCTURE_BLOCKS_LOS))
        for table in (gen.STRUCTURE_BLOCKS_LOS, gen.SCENERY_BLOCKS_LOS):
            for key, value in table.items():
                with self.subTest(key=key):
                    self.assertIsInstance(value, bool)

        changed = []
        for zone_id in (1, 2):
            colliders = gen.build(zone_id)
            stored = json.loads(
                (gen.TERRAIN_DIR / f"zone_{zone_id}.json").read_text(encoding="utf-8")
            )["colliders"]
            self.assertEqual(colliders, stored)
            for c in colliders:
                self.assertIsInstance(c.get("blocks_los"), bool, c["id"])
                if c["blocks_los"]:
                    changed.append(c["id"])
        self.assertEqual(
            sorted(changed),
            ["z1_sanctuary_gate_leaf", "z1_tent", "z2_outpost_gate_leaf"],
        )

    def assert_bake_fails(self, message):
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            for name in [
                "biome_scatter_baked.json",
                "zone_1.json",
                "zone_2.json",
                "zone_1_heightmap.json",
                "zone_2_heightmap.json",
                "zone_1_heightmap.r16",
                "zone_2_heightmap.r16",
            ]:
                (tmp_path / name).symlink_to((gen.TERRAIN_DIR / name).resolve())
            before = {
                z: (tmp_path / f"zone_{z}.json").read_bytes() for z in (1, 2)
            }
            with mock.patch.object(gen, "TERRAIN_DIR", tmp_path), mock.patch.object(
                sys, "argv", ["generate_zone_colliders.py"]
            ):
                with self.assertRaisesRegex(ValueError, message):
                    gen.main()
            for z in (1, 2):
                self.assertEqual((tmp_path / f"zone_{z}.json").read_bytes(), before[z])

    def test_unknown_structure_fails_bake(self):
        placements = copy.deepcopy(gen.PLACEMENTS)
        placements[1].append((3999999, "unknown_structure", 0.0, 0.0, 0.0))
        with mock.patch.object(gen, "PLACEMENTS", placements):
            self.assert_bake_fails("unknown structure type for blocks_los")

    def test_undeclared_structure_part_fails_bake(self):
        with mock.patch.dict(gen.STRUCTURE_BLOCKS_LOS):
            del gen.STRUCTURE_BLOCKS_LOS[("sanctuary_gate", "leaf")]
            self.assert_bake_fails("unknown structure type for blocks_los")

    def test_unknown_scenery_fails_bake(self):
        scenery = copy.deepcopy(gen.SCENERY)
        scenery[1].append(gen.s_circle("mystery", "unknown_scenery", 0.0, 0.0, 1.0, 1.0))
        with mock.patch.object(gen, "SCENERY", scenery):
            self.assert_bake_fails("unknown scenery type for blocks_los")

    def test_unknown_scatter_fails_bake(self):
        original = Path.read_text

        def read_text(path, *args, **kwargs):
            text = original(path, *args, **kwargs)
            if path.name == "biome_scatter_baked.json":
                data = json.loads(text)
                data["1"].append(["unknown_scatter", 0.0, 0.0, 1.0, 1.0, 1.0, 9999])
                return json.dumps(data)
            return text

        with mock.patch.object(Path, "read_text", read_text):
            self.assert_bake_fails("unknown scatter type for blocks_los")

    def test_non_boolean_declaration_fails_bake(self):
        for value in (None, 0, 1, "false"):
            with self.subTest(value=value), mock.patch.dict(
                gen.SCENERY_BLOCKS_LOS, {"tent": value}
            ):
                self.assert_bake_fails("must declare blocks_los as true or false")


if __name__ == "__main__":
    unittest.main()
