#!/usr/bin/env python3
"""Offline unit tests for ADR-0017 Phase 16A Fab guard & binder scripts."""

from __future__ import annotations

import json
import pathlib
import sys
import tempfile
import unittest


REPO_ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO_ROOT / "scripts"))

import bind_fab_assets  # noqa: E402
import check_fab_leakage  # noqa: E402


class TestFabLeakageGuard(unittest.TestCase):
    def test_repo_passes_fab_leakage_guard(self) -> None:
        errors = check_fab_leakage.run_guard(REPO_ROOT)
        self.assertEqual(errors, [], f"Unexpected ADR-0017 guard errors: {errors}")

    def test_forbidden_fab_paths_are_detected(self) -> None:
        sample = [
            "client-ue/Content/asset_manifest.json",
            "client-ue/Content/Fab/Megascans/SM_Rock.uasset",
            "client-ue/Content/ParagonGreystone/Characters/SK_Greystone.uasset",
            "client-ue/Content/MetaHumans/Lyra/BP_Lyra.uasset",
            "client-ue/Content/Frostscape/Foliage/SM_Hemlock.uasset",
            "client-ue/Content/ElectricDreamsEnv/Rocks/SM_Cliff.uasset",
            "client-ue/Content/ForestAnimalsPack/Meshes/SK_GrayWolf.uasset",
            "client-ue/Config/LocalFabBindings.json",
        ]
        found = check_fab_leakage.find_forbidden_tracked_paths(sample)
        self.assertEqual(len(found), 7)
        self.assertNotIn("client-ue/Content/asset_manifest.json", found)

    def test_public_manifest_rejects_fab_urls(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            bad = pathlib.Path(tmp) / "asset_manifest.json"
            bad.write_text(
                json.dumps(
                    {
                        "schema_version": 1,
                        "packs": [
                            {
                                "id": "illegal-fab",
                                "url": "https://www.fab.com/listings/example",
                                "license": "Fab-Standard",
                                "extract_to": "client-ue/Content/Fab",
                            }
                        ],
                    }
                ),
                encoding="utf-8",
            )
            errs = check_fab_leakage.validate_public_manifest_no_fab(bad)
            self.assertGreaterEqual(len(errs), 3)


class TestBindFabAssets(unittest.TestCase):
    def test_dry_run_succeeds_on_real_slots(self) -> None:
        rc = bind_fab_assets.main(["--dry-run"])
        self.assertEqual(rc, 0)

    def test_metric_scale_and_forward_yaw_helpers(self) -> None:
        self.assertAlmostEqual(
            bind_fab_assets.compute_metric_scale_multiplier(200.0, 100.0), 0.5, places=4
        )
        self.assertAlmostEqual(
            bind_fab_assets.compute_metric_scale_multiplier(0.0, 100.0), 1.0, places=4
        )
        self.assertAlmostEqual(
            bind_fab_assets.compute_metric_scale_multiplier(1.0, 10000.0),
            bind_fab_assets.MAX_SCALE_CLAMP,
            places=4,
        )
        self.assertEqual(bind_fab_assets.compute_forward_yaw_offset_deg("+X"), 0.0)
        self.assertEqual(bind_fab_assets.compute_forward_yaw_offset_deg("+Y"), -90.0)
        self.assertEqual(bind_fab_assets.compute_forward_yaw_offset_deg("-X"), 180.0)
        self.assertEqual(bind_fab_assets.compute_forward_yaw_offset_deg("-Y"), 90.0)

    def test_offline_scan_binds_all_four_pillars(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = pathlib.Path(tmp)
            content = tmp_path / "Content"
            files = [
                content / "Fab" / "Megaplants" / "SM_European_Oak_01.uasset",
                content / "Frostscape" / "Trees" / "SM_Western_Hemlock_01.uasset",
                content / "ElectricDreamsEnv" / "Rocks" / "SM_Mossy_Boulder_02.uasset",
                content / "ParagonGreystone" / "Characters" / "SK_Greystone_Hero.uasset",
                content / "ForestAnimals" / "Animals" / "Wolf" / "Animations" / "A_Wolf_Run.uasset",
                content / "ForestAnimals" / "Animals" / "Wolf" / "Animations" / "A_Wolf_Attack_Bite_Forward_Lunge_Tear.uasset",
                content / "Frostscape" / "Maps" / "HemlockForest_BuiltData.uasset",
                content / "EuropeanHornbeam" / "Foliage" / "FT_EuropeanHornbeam_01.uasset",
                content / "ForestAnimals" / "Animals" / "Wolf" / "Meshes" / "SK_Wolf.uasset",
                content / "ForestAnimals" / "Animals" / "Wolf" / "Animations" / "A_Wolf_Idle.uasset",
                content / "ForestAnimals" / "Animals" / "Doe" / "Animations" / "A_Doe_Death.uasset",
                content / "Fab" / "ForestAnimals" / "SK_Wild_Boar.uasset",
            ]
            for f in files:
                f.parent.mkdir(parents=True, exist_ok=True)
                f.write_bytes(b"MOCK_UASSET")

            out_json = tmp_path / "AethervaleFabBindings.json"
            rc = bind_fab_assets.main(
                ["--scan-dir", str(content), "--output", str(out_json)]
            )
            self.assertEqual(rc, 0)
            doc = json.loads(out_json.read_text(encoding="utf-8"))
            by_id = {b["slot_id"]: b for b in doc["bindings"]}
            self.assertIn("z1_oak_tree", by_id)
            self.assertIn("z2_pine_scots", by_id)
            self.assertIn("boulder", by_id)
            self.assertIn("hero_warrior", by_id)
            self.assertIn("creature_timber_wolf", by_id)
            self.assertIn("creature_wild_boar", by_id)
            self.assertEqual(by_id["hero_warrior"]["forward_yaw_offset_deg"], 0.0)
            self.assertTrue(by_id["z1_oak_tree"]["nanite_enabled"])
            self.assertEqual(by_id["z1_oak_tree"]["wpo_disable_distance_cm"], 4500)
            self.assertIn("A_Wolf_Idle", by_id["creature_timber_wolf"].get("anim_idle", ""))
            self.assertIn("A_Wolf_Run", by_id["creature_timber_wolf"].get("anim_run", ""))
            self.assertIn("A_Wolf_Attack_Bite", by_id["creature_timber_wolf"].get("anim_attack", ""))
            self.assertNotIn("BuiltData", by_id["z1_pine_tree"]["asset_path"])
            self.assertNotIn("FT_", by_id["z1_oak_tree"]["asset_path"])
            self.assertNotIn("Doe", by_id["creature_timber_wolf"].get("anim_death", ""))


    def test_forest_animals_infer_y_forward_minus_90_yaw(self):
        self.assertEqual(
            bind_fab_assets.infer_forward_axis_from_path(
                "/Game/ForestAnimals/Animals/Wolf/Meshes/SK_Wolf.SK_Wolf"
            ),
            "+Y",
        )
        self.assertEqual(
            bind_fab_assets.compute_forward_yaw_offset_deg("+Y"),
            -90.0,
        )

    def test_rejects_quixel_foliagetype_suffix_on_sm_prefix(self):
        self.assertEqual(
            bind_fab_assets.infer_asset_kind_from_name(
                "SM_EuropeanHornbeam_Field_01_PP_FoliageType",
                "/Game/EuropeanHornbeam/Foliage/PivotPainter/SM_EuropeanHornbeam_Field_01_PP_FoliageType",
            ),
            "other",
        )
        self.assertEqual(
            bind_fab_assets.infer_asset_kind_from_name(
                "SM_EuropeanHornbeam_Field_01_PP",
                "/Game/EuropeanHornbeam/Geometry/PivotPainter/SM_EuropeanHornbeam_Field_01_PP",
            ),
            "static_mesh",
        )

if __name__ == "__main__":
    unittest.main()


def test_boulder_slots_exclude_single_sided_cliff_meshes():
    import json
    from pathlib import Path
    import bind_fab_assets as bfa

    slots_data = json.loads(Path("client-ue/Config/fab_asset_slots.json").read_text())
    slots = {s["slot_id"]: s for s in slots_data["slots"]}
    cliff = bfa.DiscoveredAsset(
        object_path="/Game/Frostscape/Meshes/SM_Cliff_01.SM_Cliff_01",
        asset_name="SM_Cliff_01",
        asset_kind="static_mesh",
    )
    boulder = bfa.DiscoveredAsset(
        object_path="/Game/Fab/Mossy_Forest_Boulder_wfstcdnaw/SM_Mossy_Boulder.SM_Mossy_Boulder",
        asset_name="SM_Mossy_Boulder",
        asset_kind="static_mesh",
    )
    for sid in ("boulder", "z2_basalt_columnar"):
        assert bfa.score_candidate_for_slot(cliff, slots[sid]) == -1, f"{sid} must reject SM_Cliff"
        assert bfa.score_candidate_for_slot(boulder, slots[sid]) > 0, f"{sid} must accept closed boulder"
