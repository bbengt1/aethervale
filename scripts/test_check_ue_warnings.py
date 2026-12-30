"""Unit tests for scripts/check_ue_warnings.py (CI gate on UE compiler warnings)."""

import subprocess
import sys
import unittest
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPTS))

import check_ue_warnings as gate  # noqa: E402

FIXTURES = SCRIPTS / "fixtures" / "ue_warnings"
SCRIPT = SCRIPTS / "check_ue_warnings.py"


def run_cli(path: Path) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, str(SCRIPT), str(path)], capture_output=True, text=True)


class CheckUeWarningsTest(unittest.TestCase):
    def ours(self, name: str):
        text = (FIXTURES / name).read_text(encoding="utf-8")
        warnings, ours = gate.check(text)
        return warnings, ours

    def test_brent_mac_cast_warning_via_note_fails(self):
        warnings, ours = self.ours("brent_cast_warning_mac.txt")
        self.assertEqual(len(warnings), 1)
        self.assertEqual(len(ours), 1)
        # The warning itself is reported at an engine header; only a note points at our file.
        self.assertIn("Engine/Source/Runtime/CoreUObject/Public/Templates/Casts.h", warnings[0].text)
        self.assertTrue(any("requested here" in l for l in ours[0].block))
        result = run_cli(FIXTURES / "brent_cast_warning_mac.txt")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("AethervaleLyraTests.cpp:882", result.stdout)

    def test_ci_linux_checkout_path_cast_warning_fails(self):
        warnings, ours = self.ours("ci_cast_warning_linux.txt")
        # 1 clang Cast warning + 3 UHT include-order errors.
        self.assertEqual(len(warnings), 4)
        self.assertEqual(len(ours), 4)
        self.assertTrue(any("Casts.h" in w.text for w in ours))
        self.assertEqual(run_cli(FIXTURES / "ci_cast_warning_linux.txt").returncode, 1)

    def test_clean_ci_build_passes(self):
        warnings, ours = self.ours("ci_clean_build.txt")
        self.assertEqual(warnings, [])
        self.assertEqual(ours, [])
        self.assertEqual(run_cli(FIXTURES / "ci_clean_build.txt").returncode, 0)

    def test_uht_include_order_errors_in_our_sources_fail(self):
        # #183's CI build: the Cast warning is fixed, but UHT still reports 3
        # "error: Expected X.h to be first header included." from client-ue/Source.
        warnings, ours = self.ours("ci_clean_after_cast_fix.txt")
        self.assertEqual(len(warnings), 3)
        self.assertEqual(len(ours), 3)
        self.assertTrue(all("first header included" in w.text for w in ours))
        result = run_cli(FIXTURES / "ci_clean_after_cast_fix.txt")
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn("AethervaleSettingsWidget.cpp(1)", result.stdout)

    def test_engine_only_warning_passes(self):
        warnings, ours = self.ours("engine_only_warning.txt")
        self.assertEqual(len(warnings), 1)
        self.assertEqual(ours, [])
        self.assertEqual(run_cli(FIXTURES / "engine_only_warning.txt").returncode, 0)

    def test_direct_warning_in_our_file_fails(self):
        warnings, ours = self.ours("direct_warning_our_file.txt")
        self.assertEqual(len(ours), 1)
        self.assertEqual(run_cli(FIXTURES / "direct_warning_our_file.txt").returncode, 1)

    def test_msvc_warning_in_our_path_fails(self):
        warnings, ours = self.ours("msvc_warning_our_file.txt")
        self.assertEqual(len(warnings), 2)
        self.assertEqual(len(ours), 2)
        self.assertEqual(run_cli(FIXTURES / "msvc_warning_our_file.txt").returncode, 1)

    def test_msvc_engine_only_warning_passes(self):
        warnings, ours = self.ours("msvc_engine_only_warning.txt")
        self.assertEqual(len(warnings), 1)
        self.assertEqual(ours, [])

    def test_block_ends_at_next_build_line(self):
        # An engine-only warning followed by an unrelated build line that names our
        # source must not be attributed to us.
        text = (
            "/opt/unreal/UE_5.9/Engine/Source/Runtime/Core/Public/Foo.h:1:1: warning: engine thing [-Wfoo]\n"
            "    1 | int x;\n"
            "      |     ^\n"
            "[20/23] Compile /home/brent/actions-runner/_work/aethervale/aethervale/client-ue/Source/AethervaleClient/Private/Bar.cpp\n"
        )
        warnings, ours = gate.check(text)
        self.assertEqual(len(warnings), 1)
        self.assertEqual(ours, [])

    def test_block_ends_at_next_warning(self):
        text = (
            "/opt/unreal/UE_5.9/Engine/Source/Runtime/Core/Public/Foo.h:1:1: warning: engine thing [-Wfoo]\n"
            "/repo/client-ue/Source/AethervaleClient/Private/Bar.cpp:9:2: warning: our thing [-Wbar]\n"
        )
        warnings, ours = gate.check(text)
        self.assertEqual(len(warnings), 2)
        self.assertEqual(len(ours), 1)
        self.assertIn("Bar.cpp", ours[0].text)

    def test_runtime_log_warnings_are_not_compiler_warnings(self):
        text = (
            "[2026.12.30-01.10.59:508][639]LogTemp: Warning: Aethervale equipment: unknown item_id in "
            "/home/brent/actions-runner/_work/aethervale/aethervale/client-ue/Source/x\n"
        )
        warnings, ours = gate.check(text)
        self.assertEqual(warnings, [])

    def test_ansi_colors_are_ignored(self):
        text = "\x1b[1m/repo/client-ue/Source/AethervaleClient/Private/Bar.cpp:9:2: \x1b[0m\x1b[0;1;35mwarning: \x1b[0mcolored [-Wbar]\n"
        warnings, ours = gate.check(text)
        self.assertEqual(len(ours), 1)

    def test_missing_log_exits_2(self):
        self.assertEqual(run_cli(FIXTURES / "does_not_exist.txt").returncode, 2)


if __name__ == "__main__":
    unittest.main()
