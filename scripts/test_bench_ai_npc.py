import contextlib
import hashlib
import io
import json
import pathlib
import sys
import tempfile
import threading
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import bench_ai_npc as bench  # noqa: E402
import fake_ai_npc  # noqa: E402
import fetch_ai_npc_model as fetcher  # noqa: E402


class BenchTest(unittest.TestCase):
    def setUp(self):
        self.srv = fake_ai_npc.make_server("127.0.0.1", 0)
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.url = f"http://127.0.0.1:{self.srv.server_address[1]}"

    def tearDown(self):
        self.srv.shutdown()
        self.srv.server_close()

    def run_bench(self, *extra):
        with contextlib.redirect_stdout(io.StringIO()):
            return bench.main(["--url", self.url, "--requests", "4", *extra])

    def test_prompt_shape(self):
        persona, lore = bench.load_persona(), bench.load_lore()
        self.assertIn("\nRules:\n- Stay", persona)
        self.assertNotIn("\\", persona)
        msgs = bench.build_messages(0, persona, lore, True)
        self.assertEqual(len(msgs), 8)
        self.assertTrue(msgs[0]["content"].endswith("/no_think"))

    def test_pass_and_fail(self):
        with tempfile.TemporaryDirectory() as d:
            out = pathlib.Path(d) / "r.json"
            self.assertEqual(self.run_bench("--tts-url", self.url, "--json", str(out)), 0)
            self.assertEqual([lv["concurrency"] for lv in json.loads(out.read_text())["levels"]], [1, 2])
        self.srv.mode = "error"
        self.assertEqual(self.run_bench(), 1)

    def test_percentile(self):
        self.assertEqual(bench.percentile(list(range(1, 21)), 95), 19)


class FetchTest(unittest.TestCase):
    def test_verify_and_refuse_repo(self):
        with tempfile.TemporaryDirectory() as d:
            src = pathlib.Path(d) / "src.bin"
            src.write_bytes(b"weights")
            spec = {"file": "m.gguf", "size": 7, "sha256": hashlib.sha256(b"weights").hexdigest(), "license": "x"}
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertTrue(fetcher.fetch(spec, pathlib.Path(d) / "ok", src.as_uri()).exists())
                with self.assertRaises(SystemExit):
                    fetcher.fetch(spec | {"sha256": "0" * 64}, pathlib.Path(d) / "bad", src.as_uri())
            self.assertEqual(list((pathlib.Path(d) / "bad").iterdir()), [])
            with self.assertRaises(SystemExit):
                fetcher.fetch(spec, fetcher.ROOT / "models")


if __name__ == "__main__":
    unittest.main()
