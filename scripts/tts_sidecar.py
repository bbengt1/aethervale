#!/usr/bin/env python3
"""Kokoro-82M TTS sidecar for Ranger Lyra (ADR-0021 section 10).

Runs as a separate process on the inference host and speaks the contract in
docs/AI-NPC-RUNBOOK.md. Kokoro and its GPL pronunciation dependencies are
installed by the operator and imported only at startup. Opus is encoded with
the system libopus (BSD-3-Clause) through ctypes.

    python scripts/tts_sidecar.py --host <tts-host> --port 8880
"""

from __future__ import annotations

import argparse
import ctypes
import ctypes.util
import hmac
import json
import math
import os
import queue
import re
import struct
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

CONTENT_TYPE = "application/vnd.aethervale.tts-stream"
RATE = 24000
MAX_SECONDS = 20
MAX_TEXT = 1000
MAX_BODY = 16 * 1024
FRAME_SAMPLES = RATE // 50  # 20 ms
OPUS_PACKETS_PER_CHUNK = 15  # 300 ms
PCM_CHUNK_BYTES = 8192
OPUS_BITRATE = 24000
VOICE_RE = re.compile(r"^[ab][fm]_[a-z]+$")
DEFAULT_WORKERS = 2
SCRIPTED_LINES = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                              "..", "server", "lore", "lyra_scripted_lines.json")


def frame(audio: bytes, final: bool) -> bytes:
    return struct.pack("<BH", 1 if final else 0, len(audio)) + audio


def load_opus():
    names = [ctypes.util.find_library("opus"), "libopus.so.0",
             "/opt/homebrew/lib/libopus.dylib", "/usr/local/lib/libopus.dylib"]
    for name in filter(None, names):
        try:
            lib = ctypes.CDLL(name)
        except OSError:
            continue
        lib.opus_encoder_create.restype = ctypes.c_void_p
        lib.opus_encoder_create.argtypes = [ctypes.c_int32, ctypes.c_int, ctypes.c_int,
                                            ctypes.POINTER(ctypes.c_int)]
        lib.opus_encode.restype = ctypes.c_int32
        lib.opus_encode.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int,
                                    ctypes.c_char_p, ctypes.c_int32]
        # Variadic: only the fixed arguments belong in argtypes.
        lib.opus_encoder_ctl.restype = ctypes.c_int
        lib.opus_encoder_ctl.argtypes = [ctypes.c_void_p, ctypes.c_int]
        lib.opus_encoder_destroy.argtypes = [ctypes.c_void_p]
        return lib
    return None


def encode_opus(lib, pcm: bytes) -> list:
    """Encodes s16le mono PCM into chunks of [u16 LE length][packet] records."""
    err = ctypes.c_int()
    enc = lib.opus_encoder_create(RATE, 1, 2048, ctypes.byref(err))  # OPUS_APPLICATION_VOIP
    if err.value != 0 or not enc:
        raise RuntimeError(f"opus_encoder_create failed: {err.value}")
    try:
        if lib.opus_encoder_ctl(enc, 4002, ctypes.c_int32(OPUS_BITRATE)) != 0:  # SET_BITRATE
            raise RuntimeError("opus set bitrate failed")
        step = FRAME_SAMPLES * 2
        pcm += b"\0" * (-len(pcm) % step)
        out = ctypes.create_string_buffer(1275)
        chunks, cur, n = [], b"", 0
        for i in range(0, len(pcm), step):
            size = lib.opus_encode(enc, pcm[i:i + step], FRAME_SAMPLES, out, len(out))
            if size <= 0:
                raise RuntimeError(f"opus_encode failed: {size}")
            rec = struct.pack("<H", size) + out.raw[:size]
            if n == OPUS_PACKETS_PER_CHUNK or len(cur) + len(rec) > 8192:
                chunks.append(cur)
                cur, n = b"", 0
            cur += rec
            n += 1
        if cur:
            chunks.append(cur)
        return chunks
    finally:
        lib.opus_encoder_destroy(enc)


def split_pcm(pcm: bytes) -> list:
    return [pcm[i:i + PCM_CHUNK_BYTES] for i in range(0, len(pcm), PCM_CHUNK_BYTES)]


# Loudness normalization (ITU-R BS.1770-4).

DEFAULT_VOICE = "am_michael"
DEFAULT_TARGET_LUFS = -16.0
PEAK_CEILING_DBFS = -1.0
PEAK_CEILING = 0.891  # -1 dBFS is 0.89125; rounded down so the peak stays at or below 0.891
MIN_LOUDNESS_LUFS = -70.0  # BS.1770 absolute gate; quieter clips are not amplified
MIN_LOUDNESS_SECONDS = 0.4  # one gating block


def _k_weighting_coeffs(rate):
    """K-weighting biquads (De Man's samplerate-independent design)."""
    # Stage 1: high shelf.
    fc, g, q = 1681.9744509555319, 3.99984385397, 0.7071752369554193
    k = math.tan(math.pi * fc / rate)
    vh = 10 ** (g / 20)
    vb = vh ** 0.499666774155
    a0 = 1 + k / q + k * k
    shelf = ((vh + vb * k / q + k * k) / a0, 2 * (k * k - vh) / a0,
             (vh - vb * k / q + k * k) / a0, 2 * (k * k - 1) / a0,
             (1 - k / q + k * k) / a0)
    # Stage 2: RLB high-pass.
    fc, q = 38.13547087613982, 0.5003270373253953
    k = math.tan(math.pi * fc / rate)
    d = 1 + k / q + k * k
    hp = (1.0, -2.0, 1.0, 2 * (k * k - 1) / d, (1 - k / q + k * k) / d)
    return shelf, hp


def _biquad(x, c, block=256):
    """Applies one biquad (Direct Form I, zero initial state).

    Same recurrence as the per-sample loop, evaluated block by block: each
    block's output is its zero-state response to the input (a small matrix
    product against the impulse response) plus the response to the two
    output samples carried over from the previous block.
    """
    import numpy as np

    b0, b1, b2, a1, a2 = c
    n = len(x)
    if n == 0:
        return x.copy()
    # Input contribution v[i] = b0 x[i] + b1 x[i-1] + b2 x[i-2].
    # Always write into a fresh buffer: on numpy < 2.3 with Python 3.14,
    # temporary elision is broken (numpy/numpy#28681) and `v = b0 * x` can
    # reuse x's own storage when x is a large temporary, so the in-place
    # updates below would overwrite the input.
    v = np.multiply(b0, x, out=np.empty_like(x))
    v[1:] += b1 * x[:-1]
    if n > 2:
        v[2:] += b2 * x[:-2]
    size = min(block, n)
    h = np.zeros(size)  # zero-state impulse response
    p = np.zeros(size)  # response to y[-1] = 1, y[-2] = 0
    q = np.zeros(size)  # response to y[-1] = 0, y[-2] = 1
    for i in range(size):
        h[i] = 1.0 if i == 0 else 0.0
        p[i] = -a1 if i == 0 else (-a2 if i == 1 else 0.0)
        q[i] = -a2 if i == 0 else 0.0
        if i >= 1:
            h[i] -= a1 * h[i - 1]
            p[i] -= a1 * p[i - 1]
            q[i] -= a1 * q[i - 1]
        if i >= 2:
            h[i] -= a2 * h[i - 2]
            p[i] -= a2 * p[i - 2]
            q[i] -= a2 * q[i - 2]
    count = -(-n // size)
    padded = np.zeros(count * size)
    padded[:n] = v  # trailing zero padding is causal, so it cannot change earlier output
    lag = np.arange(size)[:, None] - np.arange(size)[None, :]
    toeplitz = np.where(lag >= 0, h[np.maximum(lag, 0)], 0.0)
    zero_state = padded.reshape(count, size) @ toeplitz.T
    carry = np.empty((count, 2))  # (y[-1], y[-2]) at the start of each block
    y1 = y2 = 0.0
    for k in range(count):
        carry[k] = (y1, y2)
        z = zero_state[k]
        end1 = z[-1] + y1 * p[-1] + y2 * q[-1]
        end2 = (z[-2] + y1 * p[-2] + y2 * q[-2]) if size >= 2 else y1
        y1, y2 = end1, end2
    out = zero_state + carry[:, 0:1] * p + carry[:, 1:2] * q
    return out.reshape(-1)[:n]


def integrated_loudness(samples, rate=RATE):
    """Gated integrated loudness in LUFS (BS.1770-4), or -inf for silence."""
    import numpy as np

    x = np.asarray(samples, dtype=np.float64)
    block = int(round(0.4 * rate))
    step = int(round(0.1 * rate))
    if len(x) < block or not np.any(x):
        return float("-inf")
    for c in _k_weighting_coeffs(rate):
        x = _biquad(x, c)
    cs = np.concatenate(([0.0], np.cumsum(x * x)))
    starts = np.arange(0, len(x) - block + 1, step)
    z = (cs[starts + block] - cs[starts]) / block
    with np.errstate(divide="ignore"):
        loud = -0.691 + 10 * np.log10(z)
    absolute = z[loud > MIN_LOUDNESS_LUFS]
    if not len(absolute):
        return float("-inf")
    relative = -0.691 + 10 * math.log10(absolute.mean()) - 10
    gated = z[(loud > MIN_LOUDNESS_LUFS) & (loud > relative)]
    if not len(gated):
        return float("-inf")
    return -0.691 + 10 * math.log10(gated.mean())


def _peak_limit(x):
    import numpy as np

    peak = float(np.max(np.abs(x))) if len(x) else 0.0
    if peak > PEAK_CEILING:
        x = x * (PEAK_CEILING / peak)
    return x


def normalize_loudness(samples, target_lufs=DEFAULT_TARGET_LUFS, rate=RATE):
    """Scales float PCM to target_lufs, keeping the sample peak at or below
    -1 dBFS. target_lufs None leaves the audio unchanged. Clips shorter than
    0.4 s or quieter than -70 LUFS are only peak-limited."""
    import numpy as np

    x = np.asarray(samples, dtype=np.float64)
    if target_lufs is None or not len(x):
        return x
    if len(x) >= MIN_LOUDNESS_SECONDS * rate:
        loud = integrated_loudness(x, rate)
        if math.isfinite(loud) and loud > MIN_LOUDNESS_LUFS:
            x = x * 10 ** ((target_lufs - loud) / 20)
    return _peak_limit(x)


class Kokoro:
    def __init__(self, voice: str, target_lufs=DEFAULT_TARGET_LUFS):
        from kokoro import KPipeline

        self._cls = KPipeline
        self._pipes = {}  # one Kokoro instance per worker, never shared
        self.target_lufs = target_lufs
        self.synth("Warm up.", voice)

    def synth(self, text: str, voice: str) -> bytes:
        import numpy as np

        lang = voice[0]
        if lang not in self._pipes:
            self._pipes[lang] = self._cls(lang_code=lang, repo_id="hexgrad/Kokoro-82M")
        parts, total = [], 0
        for _, _, audio in self._pipes[lang](text, voice=voice):
            if audio is None:
                continue
            a = audio.detach().cpu().numpy() if hasattr(audio, "detach") else np.asarray(audio)
            parts.append(a)
            total += len(a)
            if total >= RATE * MAX_SECONDS:
                break
        if not parts:
            return b""
        # Loudness is normalized on the float audio, before Opus or pcm16 encoding.
        a = normalize_loudness(np.concatenate(parts), self.target_lufs, RATE)
        a = np.clip(a, -1.0, 1.0)
        return (a * 32767).astype("<i2").tobytes()


class Pool:
    """Runs at most one synthesis per engine; further callers wait their turn."""

    def __init__(self, engines):
        self.size = len(engines)
        self._free = queue.Queue()
        for e in engines:
            self._free.put(e)

    def synth(self, text: str, voice: str) -> bytes:
        engine = self._free.get()
        try:
            return engine.synth(text, voice)[:RATE * MAX_SECONDS * 2]
        finally:
            self._free.put(engine)


def load_scripted_lines(path) -> list:
    """Reads the shared scripted-line file, or a JSON list of strings."""
    with open(path, encoding="utf-8") as f:
        doc = json.load(f)
    if isinstance(doc, list):
        lines = doc
    else:
        # "busy" lines answer per-player limits and are never voiced.
        lines = list(doc["greetings"]) + [doc["too_long"], doc["all_done"]]
        for q in doc["quests"]:
            def fill(t, p=0):
                return (t.replace("{title}", q["title"]).replace("{progress}", str(p))
                        .replace("{required}", str(q["required"])))
            lines += [fill(doc["quest_ready"]), fill(doc["quest_available"])]
            lines += [fill(doc["quest_in_progress"], p) for p in range(q["required"])]
    if not all(isinstance(t, str) and 0 < len(t.strip()) <= MAX_TEXT for t in lines):
        raise ValueError("invalid scripted line")
    return list(dict.fromkeys(lines))


def encode(pcm: bytes, codec: str, opus) -> bytes:
    chunks = encode_opus(opus, pcm) if codec == "opus" else split_pcm(pcm)
    return b"".join(frame(c, i == len(chunks) - 1) for i, c in enumerate(chunks))


def prerender(engine, lines, voice: str, opus) -> dict:
    """Synthesizes each line once. Returns {(text, voice, codec): body}."""
    cache = {}
    codecs = ["pcm16"] + (["opus"] if opus is not None else [])

    def one(text):
        try:
            pcm = engine.synth(text, voice)[:RATE * MAX_SECONDS * 2]
            if pcm:
                for c in codecs:
                    cache[(text, voice, c)] = encode(pcm, c, opus)
        except Exception as e:  # noqa: BLE001
            print(f"pre-render failed: {type(e).__name__}", file=sys.stderr, flush=True)

    from concurrent.futures import ThreadPoolExecutor
    with ThreadPoolExecutor(max_workers=getattr(engine, "size", 1)) as ex:
        list(ex.map(one, lines))
    return cache


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def _plain(self, code: int, body: bytes = b""):
        self.close_connection = True
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/health":
            return self._plain(200, b"ok")
        self._plain(404)

    def do_POST(self):
        if self.path != "/v1/tts":
            return self._plain(404)
        key = self.server.api_key
        if key:
            got = self.headers.get("Authorization", "").encode()
            if not hmac.compare_digest(got, f"Bearer {key}".encode()):
                return self._plain(401)
        try:
            n = int(self.headers.get("Content-Length", 0))
            if not 0 < n <= MAX_BODY:
                return self._plain(413)
            req = json.loads(self.rfile.read(n))
            text, voice = req["text"], req.get("voice", DEFAULT_VOICE)
            codec, rate = req.get("codec", "opus"), req.get("sample_rate", RATE)
            if not (isinstance(text, str) and 0 < len(text.strip()) <= MAX_TEXT
                    and isinstance(voice, str) and VOICE_RE.match(voice)):
                raise ValueError
        except (ValueError, KeyError, TypeError, AttributeError):
            return self._plain(400, b"bad request")
        if rate != RATE or codec not in ("opus", "pcm16"):
            return self._plain(406, b"unsupported format")
        if codec == "opus" and self.server.opus is None:
            return self._plain(406, b"libopus not available")
        # Cached scripted lines never wait for a synthesis worker.
        body = self.server.cache.get((text, voice, codec))
        if body is None:
            try:
                # The whole reply is synthesized before the first frame, so a
                # slow later segment cannot trip the server's 1 s stall rule.
                pcm = self.server.engine.synth(text, voice)[:RATE * MAX_SECONDS * 2]
                body = encode(pcm, codec, self.server.opus)
            except Exception as e:  # noqa: BLE001
                print(f"synthesis failed: {type(e).__name__}", file=sys.stderr, flush=True)
                return self._plain(500, b"synthesis failed")
        if not body:
            return self._plain(500, b"no audio")
        self.close_connection = True
        try:
            self.send_response(200)
            self.send_header("Content-Type", CONTENT_TYPE)
            self.send_header("X-Aethervale-Codec", codec)
            self.send_header("X-Aethervale-Sample-Rate", str(RATE))
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(body)
        except OSError:
            pass


def make_server(host, port, engine, opus, api_key="", cache=None):
    srv = ThreadingHTTPServer((host, port), Handler)
    srv.daemon_threads = True
    srv.engine, srv.opus, srv.api_key = engine, opus, api_key
    srv.cache = cache or {}
    return srv


def parse_target_lufs(value: str):
    """Parses --target-lufs: a number such as -16, or 'off' (None)."""
    if value.strip().lower() == "off":
        return None
    try:
        v = float(value)
    except ValueError:
        raise argparse.ArgumentTypeError("expected a number or 'off'") from None
    if not math.isfinite(v) or not -70.0 < v <= PEAK_CEILING_DBFS:
        raise argparse.ArgumentTypeError("must be above -70 and at most -1, or 'off'")
    return v


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8880)
    ap.add_argument("--voice", default=DEFAULT_VOICE,
                    help=f"voice to warm up and pre-render (default {DEFAULT_VOICE})")
    ap.add_argument("--target-lufs", type=parse_target_lufs, default=DEFAULT_TARGET_LUFS,
                    help="integrated loudness for every clip, scripted lines included "
                         "(default -16; 'off' disables normalization)")
    ap.add_argument("--workers", type=int, default=DEFAULT_WORKERS,
                    help="concurrent syntheses, each with its own model (default 2)")
    ap.add_argument("--scripted-lines", default=None,
                    help="scripted lines to pre-render (default: the shared file in server/lore)")
    a = ap.parse_args()
    if not VOICE_RE.match(a.voice):
        ap.error("unsupported voice")
    if not 1 <= a.workers <= 8:
        ap.error("--workers must be between 1 and 8")
    lines = []
    if a.scripted_lines or os.path.exists(SCRIPTED_LINES):
        try:
            lines = load_scripted_lines(a.scripted_lines or SCRIPTED_LINES)
        except (OSError, ValueError, KeyError, TypeError, AttributeError) as e:
            ap.error(f"cannot load scripted lines: {e}")
    else:
        print("warning: no scripted lines found; pass --scripted-lines", file=sys.stderr)
    opus = load_opus()
    if opus is None:
        print("warning: libopus not found; only pcm16 is available", file=sys.stderr)
    engine = Pool([Kokoro(a.voice, a.target_lufs) for _ in range(a.workers)])
    cache = prerender(engine, lines, a.voice, opus)
    srv = make_server(a.host, a.port, engine, opus,
                      os.environ.get("AETHERVALE_AI_NPC_API_KEY", ""), cache)
    cached = sum(1 for k in cache if k[2] == "pcm16")
    print(f"TTS sidecar listening on port {a.port} "
          f"({a.workers} workers, {cached} scripted lines cached)", flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
