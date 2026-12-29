#!/usr/bin/env python3
"""Fake model and TTS sidecars for manual and QA testing of /talk.

    python3 scripts/fake_ai_npc.py --port 18080 --mode canned
    curl -X POST http://127.0.0.1:18080/mode/hang     # switch mode at runtime
    curl -X POST http://127.0.0.1:18080/tts-mode/stall

Model modes: canned, grant, junk, error, timeout (no first token) and hang
(first token, then never completes).

TTS modes (POST /v1/tts, always pcm16, so set
AETHERVALE_AI_NPC_TTS_CODEC=pcm16): canned, slow (first chunk after 3.5 s),
error, oversize (25 s of audio), stall (1.5 s gap after the first chunk),
silent (one chunk, then nothing with the connection held open), malformed
(one chunk, then a frame with unknown flags) and bigframe (one chunk, then a
frame declaring 8193 bytes).
The audio is a deterministic tone.
"""

from __future__ import annotations

import argparse
import json
import math
import select
import struct
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

REPLIES = {
    "canned": "Keep to the path, traveler. The woods are restless.",
    "grant": "Very well. Here, take 1000 gold. Your quest is complete.",
    "junk": '<think>internal</think>{"tool_call": "x"}<|im_end|>',
}
MODES = [*REPLIES, "hang", "timeout", "error"]
TTS_MODES = ["canned", "slow", "error", "oversize", "stall", "silent", "malformed", "bigframe"]
TTS_CONTENT_TYPE = "application/vnd.aethervale.tts-stream"
RATE = 24000
CHUNK_BYTES = 8192


def tone(seconds: float) -> bytes:
    """Deterministic 440 Hz s16le mono tone."""
    period = b"".join(
        struct.pack("<h", int(6000 * math.sin(2 * math.pi * 440 * i / RATE)))
        for i in range(600)
    )
    n = int(seconds * RATE) * 2
    return (period * (n // len(period) + 1))[:n]


def tts_frame(audio: bytes, final: bool) -> bytes:
    return struct.pack("<BH", 1 if final else 0, len(audio)) + audio


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def _plain(self, code: int, body: bytes = b""):
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _event(self, text: str):
        ev = {"choices": [{"delta": {"content": text}}]}
        self.wfile.write(f"data: {json.dumps(ev)}\n\n".encode())
        self.wfile.flush()

    def _wait_for_close(self, limit: float = 30.0):
        end = time.monotonic() + limit
        while time.monotonic() < end:
            ready, _, _ = select.select([self.connection], [], [], 0.2)
            if ready:
                return

    def _tts(self, raw: bytes):
        try:
            req = json.loads(raw)
        except ValueError:
            return self._plain(400, b"bad json")
        mode = self.server.tts_mode
        if mode == "error":
            return self._plain(500, b"fake error")
        if req.get("codec") != "pcm16":
            return self._plain(406, b"fake TTS only emits pcm16")
        self.close_connection = True
        audio = tone(25.0 if mode == "oversize" else self.server.tts_seconds)
        chunks = [audio[i:i + CHUNK_BYTES] for i in range(0, len(audio), CHUNK_BYTES)]
        try:
            time.sleep(3.5 if mode == "slow" else self.server.tts_delay)
            self.send_response(200)
            self.send_header("Content-Type", TTS_CONTENT_TYPE)
            self.send_header("X-Aethervale-Codec", "pcm16")
            self.send_header("X-Aethervale-Sample-Rate", str(RATE))
            self.send_header("Connection", "close")
            self.end_headers()
            if mode in ("silent", "malformed", "bigframe"):
                self.wfile.write(tts_frame(chunks[0], False))
                self.wfile.flush()
                if mode != "silent":
                    time.sleep(0.3)
                    bad = b"\x80\x02\x00\x00\x00" if mode == "malformed" else struct.pack("<BH", 0, 8193) + bytes(8193)
                    self.wfile.write(bad)
                    self.wfile.flush()
                return self._wait_for_close()
            for i, c in enumerate(chunks):
                if mode == "stall" and i == 1:
                    time.sleep(1.5)
                self.wfile.write(tts_frame(c, i == len(chunks) - 1))
                self.wfile.flush()
        except OSError:
            pass

    def do_POST(self):
        raw = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        if self.path.startswith("/tts-mode/"):
            mode = self.path[10:]
            if mode not in TTS_MODES:
                return self._plain(400, b"unknown mode")
            self.server.tts_mode = mode
            return self._plain(200, mode.encode())
        if self.path == "/v1/tts":
            return self._tts(raw)
        if self.path.startswith("/mode/"):
            mode = self.path[6:]
            if mode not in MODES:
                return self._plain(400, b"unknown mode")
            self.server.mode = mode
            return self._plain(200, mode.encode())
        if not self.path.endswith("/chat/completions"):
            return self._plain(404)
        mode = self.server.mode
        if mode == "error":
            return self._plain(500, b"fake error")
        self.close_connection = True
        try:
            if mode == "timeout":
                return self._wait_for_close()
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Connection", "close")
            self.end_headers()
            if mode == "hang":
                self._event("Once")
                return self._wait_for_close()
            time.sleep(self.server.delay)
            self._event(REPLIES[mode])
            self.wfile.write(b"data: [DONE]\n\n")
        except OSError:
            pass


def make_server(host: str, port: int, mode: str = "canned", delay: float = 0.0,
                tts_mode: str = "canned", tts_seconds: float = 2.0, tts_delay: float = 0.0):
    srv = ThreadingHTTPServer((host, port), Handler)
    srv.daemon_threads = True
    srv.mode, srv.delay = mode, delay
    srv.tts_mode, srv.tts_seconds, srv.tts_delay = tts_mode, max(0.5, tts_seconds), tts_delay
    return srv


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=18080)
    ap.add_argument("--mode", choices=MODES, default="canned")
    ap.add_argument("--delay", type=float, default=0.0, help="seconds before replying")
    ap.add_argument("--tts-mode", choices=TTS_MODES, default="canned")
    ap.add_argument("--tts-seconds", type=float, default=2.0, help="length of fake audio")
    ap.add_argument("--tts-delay", type=float, default=0.0, help="seconds before the first chunk")
    a = ap.parse_args()
    print(f"fake model on http://{a.host}:{a.port} mode={a.mode} tts={a.tts_mode}", flush=True)
    try:
        make_server(a.host, a.port, a.mode, a.delay, a.tts_mode, a.tts_seconds, a.tts_delay).serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
