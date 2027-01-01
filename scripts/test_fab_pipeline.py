#!/usr/bin/env python3
"""Offline unit tests for ADR-0017 Phase 16A Fab guard & binder scripts."""

from __future__ import annotations

import contextlib
import dataclasses
import io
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


class TestLiveScanReadOnly(unittest.TestCase):
    """The in-editor scan must work on UE 5.9's AssetData API and stay read-only for reports (#271)."""

    def _fake_unreal(self):
        import types

        def boom(*_a, **_k):
            raise AssertionError("read-only scan must not modify or save assets")

        class Vec:
            def __init__(self, x, y, z):
                self.x, self.y, self.z = x, y, z

        class Box:
            min = Vec(-500.0, -400.0, 0.0)
            max = Vec(500.0, 400.0, 900.0)

        class Material:
            def get_editor_property(self, _name):
                return False

            def set_editor_property(self, *_a):
                boom()

        mat = Material()

        class Nanite:
            enabled = False

        class Mesh:
            def get_bounding_box(self):
                return Box()

            def get_editor_property(self, name):
                if name == "nanite_settings":
                    return Nanite()
                if name == "static_materials":
                    return [types.SimpleNamespace(material_interface=mat)]
                return None

            def set_editor_property(self, *_a):
                boom()

        class AssetData:  # UE 5.9: no get_soft_object_path()
            asset_class_path = types.SimpleNamespace(asset_name="StaticMesh")
            asset_name = "SM_ReadOnlyProbe"
            package_name = "/Game/Probe/SM_ReadOnlyProbe"

            def to_soft_object_path(self):
                class SoftObjectPath:  # UE 5.9: str() is a struct repr, not the path
                    def __str__(self):
                        return "<Struct 'SoftObjectPath' (0x0) {}>"

                return SoftObjectPath()

            def get_asset(self):
                return Mesh()

        registry = types.SimpleNamespace(get_assets_by_path=lambda *_a, **_k: [AssetData()])
        return types.SimpleNamespace(
            AssetRegistryHelpers=types.SimpleNamespace(get_asset_registry=lambda: registry),
            Material=Material,
            MaterialEditingLibrary=types.SimpleNamespace(recompile_material=boom),
            EditorAssetLibrary=types.SimpleNamespace(save_loaded_asset=boom),
        )

    def test_read_only_scan_measures_without_modifying(self) -> None:
        saved = sys.modules.get("unreal")
        sys.modules["unreal"] = self._fake_unreal()
        try:
            found = bind_fab_assets.scan_and_enforce_ue5_assets([], enforce=False)
        finally:
            if saved is None:
                sys.modules.pop("unreal", None)
            else:
                sys.modules["unreal"] = saved
        probe = [a for a in found if a.asset_name == "SM_ReadOnlyProbe"]
        self.assertEqual(len(probe), 1)
        self.assertEqual(probe[0].object_path, "/Game/Probe/SM_ReadOnlyProbe.SM_ReadOnlyProbe")
        self.assertEqual(probe[0].bounds_max_cm, (500.0, 400.0, 900.0))


class TestDoorOpeningsAllSides(unittest.TestCase):
    @staticmethod
    def _wall_x(x, y0, y1, z0=0.0, z1=300.0):
        return [((x, y0, z0), (x, y1, z0), (x, y1, z1)), ((x, y0, z0), (x, y1, z1), (x, y0, z1))]

    @staticmethod
    def _wall_y(y, x0, x1, z0=0.0, z1=300.0):
        return [((x0, y, z0), (x1, y, z0), (x1, y, z1)), ((x0, y, z0), (x1, y, z1), (x0, y, z1))]

    def test_finds_door_on_minus_x_and_ignores_windows(self) -> None:
        tris = []
        # -X wall (x=0) with a 240 cm door from y=280 to y=520 (wall runs 0..800).
        tris += self._wall_x(0.0, 0.0, 280.0)
        tris += self._wall_x(0.0, 520.0, 800.0)
        tris += self._wall_x(0.0, 280.0, 520.0, 220.0, 300.0)  # lintel above the band
        # +X wall (x=1000) with only a window (100..200 cm high) from y=300 to y=400.
        tris += self._wall_x(1000.0, 0.0, 300.0)
        tris += self._wall_x(1000.0, 400.0, 800.0)
        tris += self._wall_x(1000.0, 300.0, 400.0, 0.0, 100.0)
        tris += self._wall_x(1000.0, 300.0, 400.0, 200.0, 300.0)
        tris += self._wall_y(0.0, 0.0, 1000.0)
        tris += self._wall_y(800.0, 0.0, 1000.0)
        found = bind_fab_assets.measure_door_openings_all_sides(tris, (0.0, 0.0, 0.0), (1000.0, 800.0, 300.0))
        self.assertTrue(found)
        self.assertEqual(found[0]["side"], "-X")
        self.assertAlmostEqual(found[0]["gap_width_cm"], 240.0, places=1)
        self.assertAlmostEqual(found[0]["gap_offset_from_wall_center_cm"], 0.0, places=1)
        self.assertNotIn("+X", {d["side"] for d in found})


    def test_raised_floor_door_found_by_band_sweep(self) -> None:
        tris = []
        # 80 cm plinth wall all around the -X face, door 240 cm wide starting above the plinth.
        tris += self._wall_x(0.0, 0.0, 800.0, 0.0, 80.0)
        tris += self._wall_x(0.0, 0.0, 280.0, 80.0, 400.0)
        tris += self._wall_x(0.0, 520.0, 800.0, 80.0, 400.0)
        tris += self._wall_y(0.0, 0.0, 1000.0, 0.0, 400.0)
        tris += self._wall_y(800.0, 0.0, 1000.0, 0.0, 400.0)
        lo, hi = (0.0, 0.0, 0.0), (1000.0, 800.0, 400.0)
        self.assertEqual(bind_fab_assets.measure_door_openings_all_sides(tris, lo, hi), [])
        found = bind_fab_assets.measure_door_openings_all_sides(tris, lo, hi, band_low_cm=100.0, band_high_cm=220.0)
        self.assertEqual(found[0]["side"], "-X")
        self.assertAlmostEqual(found[0]["gap_width_cm"], 240.0, places=1)
        floor = [((0.0, 0.0, 80.0), (1000.0, 0.0, 80.0), (1000.0, 800.0, 80.0))]
        self.assertEqual(bind_fab_assets.estimate_floor_heights_cm(floor, lo)[0]["height_cm"], 80.0)


class TestReportMeshes(unittest.TestCase):
    def test_glob_picks_matching_non_roof_meshes(self) -> None:
        D = bind_fab_assets.DiscoveredAsset
        found = [
            D("/Game/K/Bldg_Forge_Structure.Bldg_Forge_Structure", "Bldg_Forge_Structure", "static_mesh"),
            D("/Game/K/Bldg_Forge_Roof_Slate.Bldg_Forge_Roof_Slate", "Bldg_Forge_Roof_Slate", "static_mesh"),
            D("/Game/K/House_E02.House_E02", "House_E02", "static_mesh"),
            D("/Game/K/Bldg_Mat.Bldg_Mat", "Bldg_Mat", "material"),
        ]
        slots = bind_fab_assets.mesh_report_slots(found, "Bldg_*")
        self.assertEqual([s["slot_id"] for s in slots], ["mesh:Bldg_Forge_Structure"])
        report = bind_fab_assets.kit_footprint_report({"slots": slots}, found, [slots[0]["slot_id"]])
        self.assertTrue(report["buildings"][0]["bound"])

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


class TestKingsmarketArchitectureKit(unittest.TestCase):
    """#240: Medieval English Timber Town kit slots and leak protection."""

    def _slots(self):
        path = REPO_ROOT / "client-ue" / "Config" / "fab_asset_slots.json"
        return json.loads(path.read_text(encoding="utf-8"))

    def test_architecture_pillar_is_accepted(self) -> None:
        errors = check_fab_leakage.validate_fab_slots_schema(
            REPO_ROOT / "client-ue" / "Config" / "fab_asset_slots.json"
        )
        self.assertEqual(errors, [])
        pillars = {s["pillar"] for s in self._slots()["slots"]}
        self.assertIn("architecture", pillars)
        self.assertIn("architecture", check_fab_leakage.ALLOWED_PILLARS)

    def test_unknown_pillar_is_still_rejected(self) -> None:
        data = self._slots()
        data["slots"][0]["pillar"] = "spaceships"
        with tempfile.TemporaryDirectory() as tmp:
            bad = pathlib.Path(tmp) / "fab_asset_slots.json"
            bad.write_text(json.dumps(data), encoding="utf-8")
            errors = check_fab_leakage.validate_fab_slots_schema(bad)
        self.assertTrue(any("invalid pillar" in e for e in errors), errors)

    def test_eight_buildings_and_city_pieces_have_slots(self) -> None:
        slots = {s["slot_id"]: s for s in self._slots()["slots"]}
        expected = {
            "km_arch_blacksmith": "Bldg_Smithy_Structure",
            "km_arch_armorer": "House_E03_TallTudor3F",
            "km_arch_tailor": "House_E02_ThatchShop",
            "km_arch_alchemist": "House_W03_Apothecary",
            "km_arch_bowyer": "House_E04_GuardCottage",
            "km_arch_general_goods": "House_W04_BakerGable3F",
            "km_arch_provisioner": "Bldg_Tavern_Structure",
            "km_arch_auction_house": "Bldg_Tavern_Structure",
            "km_arch_auction_house_roof": "Bldg_Tavern_Roof_Slate",
            "km_arch_city_wall": "SM_Mod_07_Battlement",
            "km_arch_gate": "SM_Mod_06_Stone_Arch_Gate",
            "km_arch_gate_tower": "Bldg_Gatehouse_Tower_Structure",
        }
        for sid, mesh in expected.items():
            self.assertIn(sid, slots)
            slot = slots[sid]
            self.assertEqual(slot["pillar"], "architecture")
            self.assertTrue(slot["preferred_object_path"].startswith("/Game/MedievalEnglishTimberTown/Meshes/"))
            self.assertIn(mesh, slot["preferred_object_path"])
            self.assertIn(slot["footprint_fit"], ("fit_to_bounds", "target_size"))
            self.assertIn("yaw_offset_deg", slot)
            self.assertGreater(slot["target_width_cm"], 0.0)

    def test_dry_run_binds_exact_kit_meshes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = pathlib.Path(tmp)
            content = tmp_path / "Content"
            kit = content / "MedievalEnglishTimberTown" / "Meshes"
            files = [
                kit / "CompleteTown" / "Bldg_Smithy_Structure.uasset",
                kit / "CompleteTown" / "Bldg_Smithy_Roof_Slate.uasset",
                kit / "CompleteTown" / "House_W03_Apothecary.uasset",
                kit / "CompleteTown" / "House_W02_Merchant3F.uasset",
                kit / "CompleteTown" / "Bldg_Tavern_Structure.uasset",
                kit / "CompleteTown" / "Bldg_Tavern_Roof_Slate.uasset",
                kit / "Modular" / "SM_Mod_07_Battlement.uasset",
                kit / "Modular" / "SM_Mod_06_Stone_Arch_Gate.uasset",
                kit / "CompleteTown" / "House_E03_TallTudor3F.uasset",
            ]
            for f in files:
                f.parent.mkdir(parents=True, exist_ok=True)
                f.write_bytes(b"MOCK_UASSET")
            out_json = tmp_path / "AethervaleFabBindings.json"
            rc = bind_fab_assets.main(["--scan-dir", str(content), "--output", str(out_json)])
            self.assertEqual(rc, 0)
            bound = {b["slot_id"]: b for b in json.loads(out_json.read_text(encoding="utf-8"))["bindings"]}
            self.assertEqual(
                bound["km_arch_blacksmith"]["asset_path"],
                "/Game/MedievalEnglishTimberTown/Meshes/CompleteTown/Bldg_Smithy_Structure.Bldg_Smithy_Structure",
            )
            self.assertEqual(
                bound["km_arch_alchemist"]["asset_path"],
                "/Game/MedievalEnglishTimberTown/Meshes/CompleteTown/House_W03_Apothecary.House_W03_Apothecary",
            )
            self.assertEqual(
                bound["km_arch_city_wall"]["asset_path"],
                "/Game/MedievalEnglishTimberTown/Meshes/Modular/SM_Mod_07_Battlement.SM_Mod_07_Battlement",
            )
            self.assertEqual(bound["km_arch_auction_house"]["footprint_fit"], "fit_to_bounds")
            self.assertEqual(bound["km_arch_auction_house"]["asset_path"], bound["km_arch_provisioner"]["asset_path"])
            self.assertTrue(bound["km_arch_auction_house_roof"]["asset_path"].endswith("Bldg_Tavern_Roof_Slate.Bldg_Tavern_Roof_Slate"))
            self.assertEqual(bound["km_arch_auction_house_roof"]["asset_path"], bound["km_arch_provisioner_roof"]["asset_path"])
            self.assertEqual(bound["km_arch_blacksmith"]["kit_door_side"], "+Y")
            self.assertEqual(bound["km_arch_blacksmith"]["kit_door_offset_cm"], 172.0)
            for sid in ("km_arch_provisioner", "km_arch_auction_house"):
                self.assertEqual(bound[sid]["kit_door_side"], "+X")
                self.assertEqual(bound[sid]["kit_door_offset_cm"], 46.0)
            self.assertEqual(bound["km_arch_auction_house"]["target_width_cm"], 3200.0)
            self.assertNotIn("km_arch_bowyer", bound)
            # Kit meshes must not leak into the older pillars.
            for sid, binding in bound.items():
                if not sid.startswith("km_arch_"):
                    self.assertNotIn("MedievalEnglishTimberTown", binding["asset_path"])

    def test_timbertown_file_fails_leakage_guard(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            import subprocess
            subprocess.run(["git", "init", "-q"], cwd=root, check=True)
            leaked = root / "client-ue" / "Content" / "MedievalEnglishTimberTown" / "Meshes" / "CompleteTown" / "House_W02_Merchant3F.uasset"
            leaked.parent.mkdir(parents=True, exist_ok=True)
            leaked.write_bytes(b"FAB")
            subprocess.run(["git", "add", "-f", str(leaked.relative_to(root))], cwd=root, check=True)
            found = check_fab_leakage.find_forbidden_tracked_paths(check_fab_leakage.list_tracked_files(root))
            self.assertEqual(found, ["client-ue/Content/MedievalEnglishTimberTown/Meshes/CompleteTown/House_W02_Merchant3F.uasset"])

    def test_optional_kit_door_fields(self) -> None:
        from check_fab_leakage import validate_fab_slots_schema

        doc = self._slots()
        slots = {s["slot_id"]: s for s in doc["slots"]}
        auction = slots["km_arch_auction_house"]
        self.assertFalse(auction["includes_roof"])
        self.assertEqual(auction["roof_slot_id"], "km_arch_auction_house_roof")
        for sid in ("km_arch_armorer", "km_arch_tailor", "km_arch_alchemist", "km_arch_bowyer", "km_arch_general_goods"):
            self.assertIn("House_", slots[sid]["preferred_object_path"])
            self.assertNotIn("kit_door_side", slots[sid])
            self.assertNotIn("kit_door_offset_cm", bind_fab_assets.footprint_fields(slots[sid]))

        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / "fab_asset_slots.json"

            def validate(fields):
                trial = json.loads(json.dumps(doc))
                target = next(s for s in trial["slots"] if s["slot_id"] == "km_arch_armorer")
                target.update(fields)
                path.write_text(json.dumps(trial), encoding="utf-8")
                return validate_fab_slots_schema(path), target

            errors, target = validate({"kit_door_side": "-Y", "kit_door_offset_cm": -35})
            self.assertEqual(errors, [])
            self.assertEqual(bind_fab_assets.footprint_fields(target)["kit_door_offset_cm"], -35.0)
            for bad in (
                {"kit_door_side": "east"},
                {"kit_door_side": ["+X"]},
                {"kit_door_side": "+X", "kit_door_offset_cm": "46"},
                {"kit_door_side": "+X", "kit_door_offset_cm": True},
                {"kit_door_side": "+X", "kit_door_offset_cm": float("inf")},
                {"kit_door_offset_cm": 10},
            ):
                errors, target = validate(bad)
                self.assertTrue(any("kit_door" in e for e in errors), (bad, errors))
                with self.assertRaises(ValueError):
                    bind_fab_assets.footprint_fields(target)

    def test_optional_kit_hold(self) -> None:
        from check_fab_leakage import validate_fab_slots_schema

        doc = self._slots()
        slots = {s["slot_id"]: s for s in doc["slots"]}
        held = {"km_arch_armorer", "km_arch_tailor", "km_arch_alchemist", "km_arch_bowyer", "km_arch_general_goods"}
        active = {"km_arch_blacksmith", "km_arch_provisioner", "km_arch_auction_house"}
        self.assertEqual({sid for sid, s in slots.items() if "kit_hold" in s}, held)

        discovered = []
        for sid in sorted(held | active):
            path = slots[sid]["preferred_object_path"]
            discovered.append(bind_fab_assets.DiscoveredAsset(
                object_path=path, asset_name=path.split(".")[-1], asset_kind="static_mesh"))
        with contextlib.redirect_stdout(io.StringIO()):
            result = bind_fab_assets.resolve_bindings(doc, discovered)
        bound = {b["slot_id"]: b for b in result["bindings"]}
        for sid in held:
            self.assertEqual(bound[sid]["kit_hold"], "awaiting A/B")
        for sid in active:
            self.assertIn(sid, bound)
            self.assertNotIn("kit_hold", bound[sid])

        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / "fab_asset_slots.json"

            def validate(sid, value, remove=False):
                trial = json.loads(json.dumps(doc))
                target = next(s for s in trial["slots"] if s["slot_id"] == sid)
                if remove:
                    target.pop("kit_hold", None)
                else:
                    target["kit_hold"] = value
                path.write_text(json.dumps(trial), encoding="utf-8")
                return validate_fab_slots_schema(path), target

            errors, target = validate("km_arch_armorer", "awaiting A/B")
            self.assertEqual(errors, [])
            self.assertEqual(bind_fab_assets.footprint_fields(target)["kit_hold"], "awaiting A/B")
            errors, target = validate("km_arch_armorer", None, remove=True)
            self.assertEqual(errors, [])
            self.assertNotIn("kit_hold", bind_fab_assets.footprint_fields(target))
            for bad in (True, False, None, 1, "", "   ", [], "awaiting" + chr(10) + "A/B"):
                errors, target = validate("km_arch_armorer", bad)
                self.assertTrue(any("kit_hold" in e for e in errors), (bad, errors))
                with self.assertRaises(ValueError):
                    bind_fab_assets.footprint_fields(target)
            other = next(s for s in doc["slots"] if s["pillar"] != "architecture")
            errors, _ = validate(other["slot_id"], "awaiting A/B")
            self.assertTrue(any("kit_hold" in e for e in errors), errors)

    def test_kit_folder_is_gitignored(self) -> None:
        import subprocess
        proc = subprocess.run(
            ["git", "-C", str(REPO_ROOT), "check-ignore", "-q",
             "client-ue/Content/MedievalEnglishTimberTown/Meshes/CompleteTown/House_W02_Merchant3F.uasset"],
        )
        self.assertEqual(proc.returncode, 0)

    def test_android_file_server_settings_fail_guard(self) -> None:
        import subprocess
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            subprocess.run(["git", "init", "-q"], cwd=root, check=True)
            cfg = root / "client-ue" / "Config"
            cfg.mkdir(parents=True)
            ini = cfg / "DefaultEngine.ini"
            ini.write_text(
                "[/Script/Engine.Engine]\n\n"
                "[/Script/AndroidFileServerEditor.AndroidFileServerRuntimeSettings]\n"
                "SecurityToken=LOCALONLY\n",
                encoding="utf-8",
            )
            subprocess.run(["git", "add", "client-ue/Config/DefaultEngine.ini"], cwd=root, check=True)
            hits = check_fab_leakage.find_local_secret_ini_lines(root, check_fab_leakage.list_tracked_files(root))
            self.assertEqual(len(hits), 2, hits)
            ini.write_text("[/Script/Engine.Engine]\n", encoding="utf-8")
            hits = check_fab_leakage.find_local_secret_ini_lines(root, check_fab_leakage.list_tracked_files(root))
            self.assertEqual(hits, [])


class TestGateOpeningBinding(unittest.TestCase):
    """km_arch_gate binds the inner arch opening, not the whole mesh span."""

    @staticmethod
    def _quad(axis, a, b, z0, z1):
        def pt(u, z):
            return (u, 0.0, z) if axis == 0 else (0.0, u, z)
        return [
            (pt(a, z0), pt(b, z0), pt(b, z1)),
            (pt(a, z0), pt(b, z1), pt(a, z1)),
        ]

    def _gate(self, axis=1, inner=(200.0, 800.0)):
        tris = []
        # Floor slab, two piers and the top lintel.
        tris += self._quad(axis, 0.0, 1000.0, 0.0, 10.0)
        tris += self._quad(axis, 0.0, inner[0], 0.0, 1000.0)
        tris += self._quad(axis, inner[1], 1000.0, 0.0, 1000.0)
        tris += self._quad(axis, 0.0, 1000.0, 800.0, 1000.0)
        hi = (1000.0, 200.0, 1000.0) if axis == 0 else (200.0, 1000.0, 1000.0)
        return tris, (0.0, 0.0, 0.0), hi

    def test_measures_inner_opening_on_either_axis(self):
        for axis in (0, 1):
            tris, lo, hi = self._gate(axis, inner=(250.0, 850.0))
            measured = bind_fab_assets.measure_gate_opening(tris, lo, hi)
            self.assertIsNotNone(measured)
            self.assertAlmostEqual(measured[0], 600.0)
            self.assertAlmostEqual(measured[1], 50.0)

    def test_closed_mesh_has_no_measured_opening(self):
        tris = self._quad(0, 0.0, 1000.0, 0.0, 1000.0)
        self.assertIsNone(bind_fab_assets.measure_gate_opening(tris, (0.0, 0.0, 0.0), (1000.0, 200.0, 1000.0)))

    def test_binding_priority_and_unknown_opening(self):
        slot = {"slot_id": "km_arch_gate", "pillar": "architecture", "target_width_cm": 150.0, "target_depth_cm": 800.0}
        asset = bind_fab_assets.DiscoveredAsset(
            object_path="/Game/Test/Gate.Gate", asset_name="Gate", asset_kind="static_mesh",
            bounds_min_cm=(0.0, 0.0, 0.0), bounds_max_cm=(200.0, 1000.0, 1000.0),
        )
        log = io.StringIO()
        with contextlib.redirect_stdout(log):
            unknown = bind_fab_assets.kit_fit_fields(slot, asset)
        for key in ("opening_source", "opening_fraction", "opening_width_cm", "opening_center_offset_cm", "fit_uniform_scale"):
            self.assertNotIn(key, unknown)
        self.assertIn("gate opening unknown; fallback to the CC0 gate", log.getvalue())

        measured_asset = dataclasses.replace(asset, gate_opening_cm=700.0, gate_opening_center_offset_cm=10.0)
        log = io.StringIO()
        with contextlib.redirect_stdout(log):
            measured = bind_fab_assets.kit_fit_fields(slot, measured_asset)
        self.assertEqual(measured["opening_source"], "measured")
        self.assertIn("gate opening measured", log.getvalue())
        self.assertGreaterEqual(measured["fit_uniform_scale"] * measured["opening_width_cm"], 800.0 - 1.0)
        self.assertAlmostEqual(measured["opening_fraction"], 0.70)
        self.assertAlmostEqual(measured["opening_center_offset_cm"], 10.0)

        log = io.StringIO()
        with contextlib.redirect_stdout(log):
            override = bind_fab_assets.kit_fit_fields({**slot, "opening_width_cm": 800.0}, measured_asset)
        self.assertEqual(override["opening_source"], "override")
        self.assertAlmostEqual(override["opening_fraction"], 0.80)
        self.assertIn("gate opening override", log.getvalue())

        fraction = bind_fab_assets.kit_fit_fields({**slot, "opening_fraction": 0.75}, asset)
        self.assertEqual(fraction["opening_source"], "override")
        self.assertAlmostEqual(fraction["opening_fraction"], 0.75)

        offline = bind_fab_assets.DiscoveredAsset(object_path="/Game/Test/Gate.Gate", asset_name="Gate", asset_kind="static_mesh")
        offline_fields = bind_fab_assets.kit_fit_fields(slot, offline)
        self.assertNotIn("opening_source", offline_fields)
        self.assertNotIn("opening_fraction", offline_fields)

        with self.assertRaises(bind_fab_assets.KitFitError):
            bind_fab_assets.kit_fit_fields({**slot, "opening_fraction": 0.0}, asset)
