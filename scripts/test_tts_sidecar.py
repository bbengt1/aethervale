#!/usr/bin/env python3
"""Tests for the TTS sidecar's worker pool, scripted-line cache and loudness."""

import json
import math
import os
import sys
import tempfile
import threading
import time
import unittest
import http.client

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tts_sidecar as sc  # noqa: E402



def _numpy_missing():
    """Skip when numpy is absent locally; fail in CI (AETHERVALE_REQUIRE_NUMPY=1)."""
    if os.environ.get("AETHERVALE_REQUIRE_NUMPY") == "1":
        raise AssertionError("numpy is required (AETHERVALE_REQUIRE_NUMPY=1) but not installed")
    raise unittest.SkipTest("numpy not installed")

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


class LoudnessTest(unittest.TestCase):
    rate = 24000

    @classmethod
    def setUpClass(cls):
        try:
            import numpy  # noqa: F401
        except ImportError:
            _numpy_missing()

    def tone(self, seconds, amp, freq=440.0):
        import numpy as np
        t = np.arange(int(seconds * self.rate)) / self.rate
        return amp * np.sin(2 * np.pi * freq * t)

    def lufs(self, x):
        return sc.integrated_loudness(x, self.rate)

    def peak(self, x):
        import numpy as np
        return float(np.max(np.abs(x))) if len(x) else 0.0

    def test_tones_reach_target(self):
        import numpy as np
        for amp, freq in ((0.02, 440.0), (0.5, 220.0), (0.05, 1000.0)):
            out = sc.normalize_loudness(self.tone(2.0, amp, freq), -16.0, self.rate)
            self.assertAlmostEqual(self.lufs(out), -16.0, delta=1.0)
            self.assertLessEqual(self.peak(out), 0.891)
        # Other targets work too.
        out = sc.normalize_loudness(self.tone(2.0, 0.3), -20.0, self.rate)
        self.assertAlmostEqual(self.lufs(out), -20.0, delta=1.0)

    def test_speech_like_clip_with_pauses(self):
        import numpy as np
        rng = np.random.default_rng(1)
        voiced = 0.08 * rng.normal(size=self.rate) * (1 + np.sin(2 * np.pi * 3 * np.arange(self.rate) / self.rate))
        clip = np.concatenate([voiced, np.zeros(self.rate // 2), voiced * 0.5, np.zeros(self.rate // 4)])
        out = sc.normalize_loudness(clip, -16.0, self.rate)
        self.assertAlmostEqual(self.lufs(out), -16.0, delta=1.0)
        self.assertLessEqual(self.peak(out), 0.891)

    def test_peak_ceiling(self):
        import numpy as np
        # Sparse clicks: loudness gain would push peaks far past full scale.
        x = np.zeros(self.rate * 2)
        x[::2400] = 0.3
        x[1::2400] = -0.3
        out = sc.normalize_loudness(x, -16.0, self.rate)
        self.assertLessEqual(self.peak(out), 0.891)
        self.assertLessEqual(self.lufs(out), -16.0 + 1.0)
        # A short clip over the ceiling is scaled down, not up.
        short = np.array([0.0, 0.99, -0.95])
        self.assertLessEqual(self.peak(sc.normalize_loudness(short, -16.0, self.rate)), 0.891)

    def test_silence_and_quiet_not_amplified(self):
        import numpy as np
        silence = np.zeros(self.rate * 2)
        self.assertTrue(np.array_equal(sc.normalize_loudness(silence, -16.0, self.rate), silence))
        quiet = self.tone(2.0, 1e-5)  # far below -70 LUFS
        self.assertLess(self.lufs(quiet), -70.0)
        self.assertTrue(np.allclose(sc.normalize_loudness(quiet, -16.0, self.rate), quiet))
        short = self.tone(0.2, 0.01)  # under one 400 ms gating block
        self.assertTrue(np.allclose(sc.normalize_loudness(short, -16.0, self.rate), short))

    def test_off_leaves_audio_unchanged(self):
        import numpy as np
        x = self.tone(1.0, 0.99)
        self.assertTrue(np.array_equal(sc.normalize_loudness(x, None, self.rate), x))

    def test_int16_output_within_tolerance(self):
        import numpy as np
        out = sc.normalize_loudness(self.tone(3.0, 0.03), -16.0, self.rate)
        pcm = np.frombuffer((np.clip(out, -1, 1) * 32767).astype("<i2").tobytes(), dtype="<i2")
        pcm = pcm.astype(np.float64) / 32767
        self.assertAlmostEqual(self.lufs(pcm), -16.0, delta=1.0)
        self.assertLessEqual(self.peak(pcm), 0.891)

    def test_target_flag_parsing(self):
        import argparse
        self.assertEqual(sc.parse_target_lufs("-16"), -16.0)
        self.assertEqual(sc.parse_target_lufs("-20.5"), -20.5)
        self.assertIsNone(sc.parse_target_lufs("off"))
        self.assertIsNone(sc.parse_target_lufs("OFF"))
        for bad in ("0", "loud", "-80", "nan", "3"):
            with self.assertRaises(argparse.ArgumentTypeError):
                sc.parse_target_lufs(bad)
        self.assertEqual(sc.DEFAULT_TARGET_LUFS, -16.0)
        self.assertEqual(sc.DEFAULT_VOICE, "am_michael")


def _reference_biquad(x, c):
    """The original per-sample Direct Form I loop, kept as the reference."""
    import numpy as np

    b0, b1, b2, a1, a2 = c
    y = np.empty_like(x)
    x1 = x2 = y1 = y2 = 0.0
    for i in range(len(x)):
        xi = x[i]
        yi = b0 * xi + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2
        y[i] = yi
        x2, x1, y2, y1 = x1, xi, y1, yi
    return y


def _reference_integrated_loudness(samples, rate=24000):
    """BS.1770-4 integrated loudness using the reference per-sample loop."""
    import numpy as np

    x = np.asarray(samples, dtype=np.float64)
    block = int(round(0.4 * rate))
    step = int(round(0.1 * rate))
    if len(x) < block or not np.any(x):
        return float("-inf")
    for c in sc._k_weighting_coeffs(rate):
        x = _reference_biquad(x, c)
    cs = np.concatenate(([0.0], np.cumsum(x * x)))
    starts = range(0, len(x) - block + 1, step)
    z = np.array([(cs[s + block] - cs[s]) / block for s in starts])
    with np.errstate(divide="ignore"):
        loud = -0.691 + 10 * np.log10(z)
    absolute = z[loud > sc.MIN_LOUDNESS_LUFS]
    if not len(absolute):
        return float("-inf")
    relative = -0.691 + 10 * math.log10(absolute.mean()) - 10
    gated = z[(loud > sc.MIN_LOUDNESS_LUFS) & (loud > relative)]
    if not len(gated):
        return float("-inf")
    return -0.691 + 10 * math.log10(gated.mean())


def _pink_noise(n, rng):
    import numpy as np

    spectrum = np.fft.rfft(rng.normal(size=n))
    scale = np.sqrt(np.arange(len(spectrum)))
    scale[0] = 1.0
    return np.fft.irfft(spectrum / scale, n)


class VectorizedLoudnessTest(unittest.TestCase):
    """The vectorized K-weighting filter must match the per-sample loop (#177)."""

    rate = 24000

    @classmethod
    def setUpClass(cls):
        try:
            import numpy  # noqa: F401
        except ImportError:
            _numpy_missing()

    def peak(self, x):
        import numpy as np
        return float(np.max(np.abs(x))) if len(x) else 0.0

    def clips(self):
        import numpy as np

        rng = np.random.default_rng(177)
        for seconds in (0.4, 1.0, 3.0, 20.0):
            n = int(seconds * self.rate)
            t = np.arange(n) / self.rate
            yield f"sine {seconds}s", 0.3 * np.sin(2 * np.pi * 440 * t)
            yield f"white {seconds}s", 0.1 * rng.normal(size=n)
            pink = 0.1 * _pink_noise(n, rng)
            yield f"pink {seconds}s", pink
            paused = pink.copy()
            paused[n // 3:n // 3 + n // 4] = 0.0  # exercises the relative gate
            yield f"pink with pause {seconds}s", paused
            yield f"float32 pink {seconds}s", pink.astype(np.float32)

    def test_matches_reference_loop_within_001_lu(self):
        import numpy as np

        for name, x in self.clips():
            with self.subTest(name):
                ref = _reference_integrated_loudness(x, self.rate)
                got = sc.integrated_loudness(x, self.rate)
                self.assertTrue(math.isfinite(ref))
                self.assertLessEqual(abs(got - ref), 0.01)
                out = sc.normalize_loudness(x, -16.0, self.rate)
                if ref > sc.MIN_LOUDNESS_LUFS:
                    want = sc._peak_limit(np.asarray(x, dtype=np.float64)
                                          * 10 ** ((-16.0 - ref) / 20))
                    self.assertLessEqual(float(np.max(np.abs(out - want))), 1e-6)
                self.assertLessEqual(self.peak(out), 0.891)

    def test_filtered_samples_match_reference_loop(self):
        import numpy as np

        rng = np.random.default_rng(3)
        for n in (1, 2, 255, 256, 257, 1000, 24000):
            x = rng.normal(size=n)
            for c in sc._k_weighting_coeffs(self.rate):
                ref = _reference_biquad(x, c)
                got = sc._biquad(x, c)
                self.assertEqual(got.shape, ref.shape)
                self.assertLessEqual(float(np.max(np.abs(got - ref))), 1e-9)

    def test_input_is_never_modified(self):
        import numpy as np

        rng = np.random.default_rng(181)
        n = 20 * self.rate  # well over the 32768-sample (256 KiB float64) elision size
        base = 0.1 * _pink_noise(n, rng)
        for dtype in (np.float64, np.float32):
            for label, size in (("32768 samples", 32768), ("20 s", n)):
                with self.subTest(f"{np.dtype(dtype).name} {label}"):
                    # A fresh array that nothing else references, so it (or the
                    # float64 copy made from it) is eligible for buffer reuse.
                    x = np.array(base[:size], dtype=dtype, copy=True)
                    saved = x.copy()
                    loud = sc.integrated_loudness(x, self.rate)
                    self.assertTrue(np.array_equal(x, saved), "integrated_loudness modified its input")
                    out = sc.normalize_loudness(x, -16.0, self.rate)
                    self.assertTrue(np.array_equal(x, saved), "normalize_loudness modified its input")
                    self.assertFalse(np.shares_memory(out, x))
                    # Corrupting an internal copy would also change the result.
                    ref = _reference_integrated_loudness(saved, self.rate)
                    self.assertLessEqual(abs(loud - ref), 0.01)
                    for c in sc._k_weighting_coeffs(self.rate):
                        y = sc._biquad(x, c)
                        self.assertFalse(np.shares_memory(y, x))
                        self.assertTrue(np.array_equal(x, saved), "_biquad modified its input")

    def test_twenty_second_clip_normalizes_quickly(self):
        import numpy as np

        rng = np.random.default_rng(5)
        x = (0.1 * _pink_noise(20 * self.rate, rng)).astype(np.float32)
        sc.normalize_loudness(x[:self.rate], -16.0, self.rate)  # warm up
        best = min(self._timed(x) for _ in range(3))
        # The per-sample loop took ~435-520 ms for a 20 s clip; the vectorized
        # filter takes ~25 ms. 150 ms leaves headroom for slow CI runners while
        # still failing if the filter slides back to the per-sample loop.
        self.assertLess(best, 0.15)

    def _timed(self, x):
        start = time.perf_counter()
        sc.normalize_loudness(x, -16.0, self.rate)
        return time.perf_counter() - start


if __name__ == "__main__":
    unittest.main()
