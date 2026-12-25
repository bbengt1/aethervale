#!/usr/bin/env python3
"""Unit tests for protocol/terrain/validate_tile_manifest.py (ADR-0012 Phase 11C)."""

from __future__ import annotations

import hashlib
import json
import pathlib
import struct
import sys
import tempfile
import unittest


TERRAIN_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TERRAIN_DIR))

import validate_tile_manifest as vtm  # noqa: E402


def _write_tile(path: pathlib.Path, samples: list[int]) -> str:
    raw = struct.pack(f"<{len(samples)}H", *samples)
    path.write_bytes(raw)
    return hashlib.sha256(raw).hexdigest()


class TestTileManifest(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp_dir = pathlib.Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _make_grid_samples(self, n: int, cx: int, cz: int) -> list[int]:
        """Deterministic smooth heightfield over global (cx*(n-1)+gx, cz*(n-1)+gz) so seams match."""
        out: list[int] = []
        for gz in range(n):
            global_z = cz * (n - 1) + gz
            for gx in range(n):
                global_x = cx * (n - 1) + gx
                val = 10000 + global_x * 13 + global_z * 29
                out.append(val & 0xFFFF)
        return out

    def _write_manifest(self, n: int, tiles: list[dict]) -> pathlib.Path:
        manifest = {
            "schema_version": 1,
            "zone_id": 99,
            "tile_samples": n,
            "vertex_spacing": 1.0,
            "format": "u16_le",
            "min_height": -10.0,
            "height_scale": 0.001,
            "water_level": -0.35,
            "origin_x": -128.0,
            "origin_z": -128.0,
            "tiles": tiles,
        }
        p = self.tmp_dir / "zone_99_tiles.json"
        p.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        return p

    def test_zone_1_tiles_manifest_matches_zone_1_heightmap(self) -> None:
        summary = vtm.validate_tile_manifest(TERRAIN_DIR / "zone_1_tiles.json")
        self.assertEqual(summary["zone_id"], 1)
        self.assertEqual(summary["tile_count"], 1)
        self.assertEqual(summary["tile_samples"], 256)
        self.assertAlmostEqual(summary["cell_span_meters"], 255.0)

        hm = json.loads((TERRAIN_DIR / "zone_1_heightmap.json").read_text(encoding="utf-8"))
        tiles = json.loads((TERRAIN_DIR / "zone_1_tiles.json").read_text(encoding="utf-8"))
        self.assertEqual(tiles["tiles"][0]["sha256"], hm["heightmap_sha256"])
        self.assertEqual(tiles["min_height"], hm["min_height"])
        self.assertEqual(tiles["height_scale"], hm["height_scale"])
        self.assertEqual(tiles["water_level"], hm["water_level"])
        self.assertEqual(tiles["origin_x"], hm["origin_x"])
        self.assertEqual(tiles["origin_z"], hm["origin_z"])

    def test_zone_2_tiles_manifest_matches_zone_2_heightmap(self) -> None:
        summary = vtm.validate_tile_manifest(TERRAIN_DIR / "zone_2_tiles.json")
        self.assertEqual(summary["zone_id"], 2)
        self.assertEqual(summary["tile_count"], 1)
        self.assertEqual(summary["tile_samples"], 256)
        self.assertAlmostEqual(summary["cell_span_meters"], 255.0)

        hm = json.loads((TERRAIN_DIR / "zone_2_heightmap.json").read_text(encoding="utf-8"))
        tiles = json.loads((TERRAIN_DIR / "zone_2_tiles.json").read_text(encoding="utf-8"))
        self.assertEqual(tiles["tiles"][0]["sha256"], hm["heightmap_sha256"])
        self.assertEqual(tiles["min_height"], hm["min_height"])
        self.assertEqual(tiles["height_scale"], hm["height_scale"])
        self.assertEqual(tiles["water_level"], hm["water_level"])
        self.assertEqual(tiles["origin_x"], hm["origin_x"])
        self.assertEqual(tiles["origin_z"], hm["origin_z"])

    def test_multi_tile_2x2_identical_seams_pass(self) -> None:
        n = 8
        entries = []
        for cz in (0, 1):
            for cx in (0, 1):
                fname = f"zone_99_tile_{cx}_{cz}.r16"
                sha = _write_tile(self.tmp_dir / fname, self._make_grid_samples(n, cx, cz))
                entries.append({"cx": cx, "cz": cz, "file": fname, "sha256": sha})
        manifest = self._write_manifest(n, entries)
        summary = vtm.validate_tile_manifest(manifest)
        self.assertEqual(summary["tile_count"], 4)
        self.assertEqual(summary["seams_checked"], 4)

    def test_east_west_seam_mismatch_fails(self) -> None:
        n = 8
        s00 = self._make_grid_samples(n, 0, 0)
        s10 = self._make_grid_samples(n, 1, 0)
        s10[3 * n + 0] ^= 1  # flip 1 LSB on shared west edge of tile (1, 0)
        sha00 = _write_tile(self.tmp_dir / "t00.r16", s00)
        sha10 = _write_tile(self.tmp_dir / "t10.r16", s10)
        manifest = self._write_manifest(
            n,
            [
                {"cx": 0, "cz": 0, "file": "t00.r16", "sha256": sha00},
                {"cx": 1, "cz": 0, "file": "t10.r16", "sha256": sha10},
            ],
        )
        with self.assertRaises(vtm.TileManifestError) as ctx:
            vtm.validate_tile_manifest(manifest)
        self.assertIn("East-West seam mismatch", str(ctx.exception))

    def test_north_south_seam_mismatch_fails(self) -> None:
        n = 8
        s00 = self._make_grid_samples(n, 0, 0)
        s01 = self._make_grid_samples(n, 0, 1)
        s01[0 * n + 5] ^= 1  # flip 1 LSB on shared north edge of tile (0, 1)
        sha00 = _write_tile(self.tmp_dir / "t00.r16", s00)
        sha01 = _write_tile(self.tmp_dir / "t01.r16", s01)
        manifest = self._write_manifest(
            n,
            [
                {"cx": 0, "cz": 0, "file": "t00.r16", "sha256": sha00},
                {"cx": 0, "cz": 1, "file": "t01.r16", "sha256": sha01},
            ],
        )
        with self.assertRaises(vtm.TileManifestError) as ctx:
            vtm.validate_tile_manifest(manifest)
        self.assertIn("North-South seam mismatch", str(ctx.exception))

    def test_sha256_mismatch_and_path_traversal_fail(self) -> None:
        n = 8
        s00 = self._make_grid_samples(n, 0, 0)
        _write_tile(self.tmp_dir / "t00.r16", s00)
        bad_sha = "0" * 64
        m1 = self._write_manifest(n, [{"cx": 0, "cz": 0, "file": "t00.r16", "sha256": bad_sha}])
        with self.assertRaises(vtm.TileManifestError):
            vtm.validate_tile_manifest(m1)

        sha00 = hashlib.sha256((self.tmp_dir / "t00.r16").read_bytes()).hexdigest()
        m2 = self._write_manifest(n, [{"cx": 0, "cz": 0, "file": "../t00.r16", "sha256": sha00}])
        with self.assertRaises(vtm.TileManifestError):
            vtm.validate_tile_manifest(m2)


if __name__ == "__main__":
    unittest.main()
