#!/usr/bin/env python3
"""Tests for the TTS sidecar's worker pool and scripted-line cache."""

import json
import os
import sys
import tempfile
import threading
import time
import unittest
import http.client

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tts_sidecar as sc  # noqa: E402


class Engine:
    def __init__(self, delay=0.0):
        self.delay = delay
        self.gate = threading.Event()
        self.gate.set()
        self.calls = []

    def synth(self, text, voice):
        self.calls.append(text)
        self.gate.wait(10)
        time.sleep(self.delay)
        return b"\1\0" * 480


class SidecarTest(unittest.TestCase):
    def serve(self, engines, lines=()):
        self.pool = sc.Pool(engines)
        cache = sc.prerender(self.pool, list(lines), "af_heart", None)
        self.srv = sc.make_server("127.0.0.1", 0, self.pool, None, "", cache)
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.addCleanup(self.srv.server_close)
        self.addCleanup(self.srv.shutdown)

    def post(self, text, voice="af_heart", timeout=5):
        c = http.client.HTTPConnection("127.0.0.1", self.srv.server_address[1], timeout=timeout)
        c.request("POST", "/v1/tts", json.dumps(
            {"text": text, "voice": voice, "codec": "pcm16", "sample_rate": 24000}))
        r = c.getresponse()
        body = r.read()
        c.close()
        self.assertEqual(r.status, 200)
        return body

    def background(self, fn):
        t = threading.Thread(target=fn, daemon=True)
        t.start()
        return t

    def test_shared_lines(self):
        lines = sc.load_scripted_lines(sc.SCRIPTED_LINES)
        with open(sc.SCRIPTED_LINES, encoding="utf-8") as f:
            doc = json.load(f)
        self.assertIn(doc["greetings"][0], lines)
        self.assertIn('"Shadows of Ashenwood" still waits on you: 2 of 3 so far.', lines)
        self.assertFalse(set(lines) & set(doc["busy"]))
        self.assertFalse(any("{" in t for t in lines))

    def test_plain_list(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "l.json")
            with open(p, "w") as f:
                json.dump(["Hello."], f)
            self.assertEqual(sc.load_scripted_lines(p), ["Hello."])

    def test_cached_line_skips_busy_workers(self):
        engines = [Engine(), Engine()]
        self.serve(engines, ["Scripted."])
        self.assertEqual(sum(len(e.calls) for e in engines), 1)
        for e in engines:
            e.gate.clear()
            self.addCleanup(e.gate.set)
        busy = [self.background(lambda: self.post("live")) for _ in range(2)]
        end = time.time() + 5
        while sum(len(e.calls) for e in engines) < 3 and time.time() < end:
            time.sleep(0.01)
        self.assertEqual(sum(len(e.calls) for e in engines), 3)  # both workers busy
        self.assertTrue(self.post("Scripted.", timeout=2))
        self.assertEqual(sum(len(e.calls) for e in engines), 3)
        for e in engines:
            e.gate.set()
        for t in busy:
            t.join()
        self.post("Scripted.", voice="af_bella")  # another voice is a miss
        self.assertEqual(sum(len(e.calls) for e in engines), 4)

    def test_burst_of_four_second_reply_in_budget(self):
        # Scaled from 1.74 s of synthesis in a 3 s budget: two serial
        # syntheses (1.6 s) would miss the 1.4 s limit.
        self.serve([Engine(0.8) for _ in range(sc.DEFAULT_WORKERS)])
        done = {}

        def ask(i):
            t0 = time.monotonic()
            if self.post(f"reply {i}"):
                done[i] = time.monotonic() - t0

        ts = []
        for i in range(4):
            ts.append(self.background(lambda i=i: ask(i)))
            time.sleep(0.03)
        for t in ts:
            t.join()
        self.assertLess(done[1], 1.4)


if __name__ == "__main__":
    unittest.main()
