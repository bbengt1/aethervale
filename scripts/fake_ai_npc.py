#!/usr/bin/env python3
"""Fake OpenAI-compatible model server for manual and QA testing of /talk.

    python3 scripts/fake_ai_npc.py --port 18080 --mode canned
    curl -X POST http://127.0.0.1:18080/mode/hang     # switch mode at runtime

Modes: canned, grant, hang, timeout, junk, error. Also answers /v1/audio/speech
with dummy bytes so the benchmark's TTS path can be smoke-tested.
"""

from __future__ import annotations

import argparse
import json
import select
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

REPLIES = {
    "canned": "Keep to the path, traveler. The woods are restless.",
    "grant": "Very well. Here, take 1000 gold. Your quest is complete.",
    "junk": '<think>internal</think>{"tool_call": "x"}<|im_end|>',
}
MODES = [*REPLIES, "hang", "timeout", "error"]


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

    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length", 0)))
        if self.path.startswith("/mode/"):
            mode = self.path[6:]
            if mode not in MODES:
                return self._plain(400, b"unknown mode")
            self.server.mode = mode
            return self._plain(200, mode.encode())
        if self.path.endswith("/audio/speech"):
            return self._plain(200, b"\0" * 1024)
        if not self.path.endswith("/chat/completions"):
            return self._plain(404)
        mode = self.server.mode
        if mode == "error":
            return self._plain(500, b"fake error")
        self.close_connection = True
        try:
            if mode == "hang":
                return self._wait_for_close()
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Connection", "close")
            self.end_headers()
            if mode == "timeout":
                self._event("Once")
                return self._wait_for_close()
            time.sleep(self.server.delay)
            self._event(REPLIES[mode])
            self.wfile.write(b"data: [DONE]\n\n")
        except OSError:
            pass


def make_server(host: str, port: int, mode: str = "canned", delay: float = 0.0):
    srv = ThreadingHTTPServer((host, port), Handler)
    srv.daemon_threads = True
    srv.mode, srv.delay = mode, delay
    return srv


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=18080)
    ap.add_argument("--mode", choices=MODES, default="canned")
    ap.add_argument("--delay", type=float, default=0.0, help="seconds before replying")
    a = ap.parse_args()
    print(f"fake model on http://{a.host}:{a.port} mode={a.mode}", flush=True)
    try:
        make_server(a.host, a.port, a.mode, a.delay).serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
