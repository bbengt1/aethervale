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
import os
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


class Kokoro:
    def __init__(self, voice: str):
        from kokoro import KPipeline

        self._cls = KPipeline
        self._pipes = {}
        self._lock = threading.Lock()
        self.synth("Warm up.", voice)

    def synth(self, text: str, voice: str) -> bytes:
        import numpy as np

        with self._lock:  # one synthesis at a time keeps the model state safe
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
        a = np.clip(np.concatenate(parts), -1.0, 1.0)
        return (a * 32767).astype("<i2").tobytes()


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
            text, voice = req["text"], req.get("voice", "af_heart")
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
        try:
            # The whole reply is synthesized before the first frame, so a slow
            # later segment cannot trip the server's 1 s stall rule.
            pcm = self.server.engine.synth(text, voice)[:RATE * MAX_SECONDS * 2]
            chunks = encode_opus(self.server.opus, pcm) if codec == "opus" else split_pcm(pcm)
        except Exception as e:  # noqa: BLE001
            print(f"synthesis failed: {type(e).__name__}", file=sys.stderr, flush=True)
            return self._plain(500, b"synthesis failed")
        if not chunks:
            return self._plain(500, b"no audio")
        body = b"".join(frame(c, i == len(chunks) - 1) for i, c in enumerate(chunks))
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


def make_server(host, port, engine, opus, api_key=""):
    srv = ThreadingHTTPServer((host, port), Handler)
    srv.daemon_threads = True
    srv.engine, srv.opus, srv.api_key = engine, opus, api_key
    return srv


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8880)
    ap.add_argument("--voice", default="af_heart", help="voice to warm up")
    a = ap.parse_args()
    if not VOICE_RE.match(a.voice):
        ap.error("unsupported voice")
    opus = load_opus()
    if opus is None:
        print("warning: libopus not found; only pcm16 is available", file=sys.stderr)
    engine = Kokoro(a.voice)
    srv = make_server(a.host, a.port, engine, opus, os.environ.get("AETHERVALE_AI_NPC_API_KEY", ""))
    print(f"TTS sidecar listening on port {a.port}", flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
