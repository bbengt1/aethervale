#!/usr/bin/env python3
"""Strict 20 Hz tick test for the AI NPC /talk feature (ADR-0021, phase 21B).

Starts aethervale-server with the AI NPC enabled against scripts/fake_ai_npc.py
and measures WorldSnapshot arrival intervals on an observer client. A baseline
phase with no /talk is followed by load phases in which seven players near
Ranger Lyra send /talk at the same moment (2 generating, 4 queued, 1 overflow).

Run from the repo root (about one minute with the defaults):

    cargo build --manifest-path server/Cargo.toml
    python3 scripts/qa_ai_npc_tick.py
    python3 scripts/qa_ai_npc_tick.py --seconds 20 --out /tmp/tick.json
    python3 scripts/qa_ai_npc_tick.py --voice

--voice also enables fake pcm16 TTS (phase 21D) and measures on the first
talker, whose connection carries the voice chunks.

Pass criteria for every phase: median interval 50 ms +/- 5 ms, no gap over
100 ms, and p99 no more than 10 ms above the baseline p99.

Timing on a busy machine is noisy, so this is a manual QA check and is not
part of CI. Exit code 0 means pass, 1 means fail.
"""

from __future__ import annotations

import argparse
import collections
import glob
import json
import math
import os
import socket
import sqlite3
import statistics
import struct
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
import fake_ai_npc  # noqa: E402

ROOT = os.path.dirname(HERE)
THINKING = "Lyra is thinking\u2026"
NAMES = ["Alda", "Bryn", "Cael", "Dara", "Eryn", "Fenn", "Gale"]
# Load phase -> fake model mode and the fallback reason that must be logged.
PHASES = {
    "hang": "timeout_total",
    "timeout": "timeout_first_token",
    "canned": None,
}


def protocol_version() -> int:
    with open(os.path.join(ROOT, "server/src/protocol/mod.rs"), encoding="utf-8") as f:
        for line in f:
            if "const PROTOCOL_VERSION" in line:
                return int(line.split("=")[1].strip(" ;\n"))
    raise RuntimeError("PROTOCOL_VERSION not found")


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Client:
    def __init__(self, port: int, db: str, name: str, x: float, z: float, record=False):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=10)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.lock = threading.Lock()
        self.record = record
        self.snaps: list[tuple[float, int]] = []
        self.replies = 0
        self.voice_chunks = 0
        self.errors: list[str] = []
        self.alive = True
        self.send(type="Hello", protocol_version=protocol_version(), client_version="qa-tick")
        self.recv()
        self.send(type="AuthRegister", email=f"{name}@example.com", password="Password123!")
        self.expect("AuthOk")
        self.send(type="CharacterCreate", name=name, class_id="warrior",
                  appearance={"primary_color": 0, "accent_color": 0})
        cid = self.expect("CharacterCreated")["character"]["character_id"]
        con = sqlite3.connect(db, timeout=5)
        con.execute("UPDATE characters SET zone_id=2, pos_x=?, pos_z=? WHERE id=?", (x, z, cid))
        con.commit()
        con.close()
        self.send(type="CharacterEnterWorld", character_id=cid)
        self.expect("LoginOk")
        threading.Thread(target=self._loop, daemon=True).start()

    def send(self, **msg):
        body = json.dumps(msg).encode()
        with self.lock:
            self.sock.sendall(struct.pack(">I", len(body)) + body)

    def _read(self, n: int) -> bytes:
        buf = b""
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise EOFError("connection closed")
            buf += chunk
        return buf

    def _frame(self) -> bytes:
        return self._read(struct.unpack(">I", self._read(4))[0])

    def recv(self) -> dict:
        return json.loads(self._frame())

    def expect(self, kind: str) -> dict:
        while True:
            m = self.recv()
            if m["type"] == kind:
                return m
            if m["type"] in ("Error", "HelloReject") or "Fail" in m["type"]:
                raise RuntimeError(f"expected {kind}, got {m}")

    def _loop(self):
        prefix = b'{"type":"WorldSnapshot","server_tick":'
        try:
            while self.alive:
                raw = self._frame()
                now = time.perf_counter()
                if raw.startswith(prefix):
                    if self.record:
                        tick = int(raw[len(prefix):raw.index(b",", len(prefix))])
                        self.snaps.append((now, tick))
                    continue
                m = json.loads(raw)
                if m["type"] == "WorldSnapshot" and self.record:
                    self.snaps.append((now, m["server_tick"]))
                elif m["type"] == "ChatBroadcast" and m["text"] != THINKING:
                    if m["channel"] == "npc":
                        self.replies += 1
                    else:
                        self.errors.append(f"unexpected chat: {m}")
                elif m["type"] == "NpcVoice":
                    self.voice_chunks += 1
                elif m["type"] == "Error":
                    self.errors.append(str(m))
        except (OSError, EOFError) as e:
            if self.alive:
                self.errors.append(f"disconnected: {e}")

    def close(self):
        self.alive = False
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self.sock.close()


def stats(snaps, start=None, end=None):
    gaps = [(b[0] - a[0]) * 1000 for a, b in zip(snaps, snaps[1:])]
    if len(gaps) < 10:
        raise RuntimeError(f"too few snapshots: {len(snaps)}")
    ordered = sorted(gaps)
    return {
        "intervals": len(gaps),
        "median_ms": round(statistics.median(gaps), 2),
        "p99_ms": round(ordered[math.ceil(0.99 * len(ordered)) - 1], 2),
        "max_ms": round(ordered[-1], 2),
        "edge_gap_ms": round(max(snaps[0][0] - start, end - snaps[-1][0]) * 1000, 2)
        if start is not None else 0.0,
        "skipped_ticks": sum(max(0, b[1] - a[1] - 1) for a, b in zip(snaps, snaps[1:])),
    }


def check(name, r, base):
    """Returns the pass criteria that phase `name` violates."""
    failures = []
    if abs(r["median_ms"] - 50) > 5:
        failures.append(f"{name}: median {r['median_ms']} ms outside 45-55")
    # A stall that runs past either end of the window also counts as a gap.
    gap = max(r["max_ms"], r.get("edge_gap_ms", 0.0))
    if gap > 100:
        failures.append(f"{name}: gap {gap} ms over 100")
    if r["p99_ms"] > base["p99_ms"] + 10:
        failures.append(f"{name}: p99 {r['p99_ms']} ms over baseline + 10")
    return failures


def read_logs(tmp: str):
    rows = []
    for path in sorted(glob.glob(os.path.join(tmp, "ai-npc-logs", "*.jsonl"))):
        with open(path, encoding="utf-8") as f:
            rows += [json.loads(line) for line in f if line.endswith("\n")]
    return rows


def run_phase(observer, talkers, seconds, talk):
    start = time.perf_counter()
    end = start + seconds
    next_talk = start
    before = sum(c.replies for c in talkers)
    voice_before = sum(c.voice_chunks for c in talkers)
    sent = 0
    while time.perf_counter() < end:
        now = time.perf_counter()
        if talk and now >= next_talk:
            for c in talkers:
                c.send(type="ChatSend", channel="zone", text="/talk Any news from the woods?")
                sent += 1
            # Just over the default 3 s per-player limit, and under 5 chats per 5 s.
            next_talk = now + 3.2
        time.sleep(min(0.05, max(0.0, end - time.perf_counter())))
    snaps = [s for s in list(observer.snaps) if start <= s[0] <= end]
    r = stats(snaps, start, end)
    r["talk_sent"] = sent
    r["replies_seen"] = sum(c.replies for c in talkers) - before
    r["voice_chunks"] = sum(c.voice_chunks for c in talkers) - voice_before
    return r


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    target = os.environ.get("CARGO_TARGET_DIR", os.path.join(ROOT, "server/target"))
    ap.add_argument("--server", default=os.path.join(target, "debug/aethervale-server"),
                    help="server binary (default server/target/debug/aethervale-server)")
    ap.add_argument("--seconds", type=float, default=10.0,
                    help="length of each of the 4 phases, at least 5 (default 10)")
    ap.add_argument("--voice", action="store_true",
                    help="stream fake TTS voice and measure on the first talker")
    ap.add_argument("--out", metavar="PATH", help="also write results as JSON")
    a = ap.parse_args()
    if a.seconds < 5:
        ap.error("--seconds must be at least 5 so the 4 s timeout can fire")
    if not os.access(a.server, os.X_OK):
        ap.error(f"{a.server} not found; run: cargo build --manifest-path server/Cargo.toml")

    # 8 s of pcm16 takes about 2.4 s to deliver, so it ends before the next /talk.
    model = fake_ai_npc.make_server("127.0.0.1", 0, "canned", delay=0.8, tts_seconds=8.0)
    threading.Thread(target=model.serve_forever, daemon=True).start()
    port = free_port()
    failures: list[str] = []
    results = {}
    with tempfile.TemporaryDirectory(prefix="av-tick-") as tmp:
        db = os.path.join(tmp, "game.db")
        env = {k: v for k, v in os.environ.items() if not k.startswith("AETHERVALE_")}
        env.update({
            "AETHERVALE_AI_NPC_ENABLED": "true",
            "AETHERVALE_AI_NPC_URL": f"http://127.0.0.1:{model.server_address[1]}",
            # Keep the breaker closed so requests keep reaching the model for the whole phase.
            "AETHERVALE_AI_NPC_BREAKER_THRESHOLD": "100000",
            # Default 3 s spacing stays; lift only the per-minute cap for long runs.
            "AETHERVALE_AI_NPC_RATE_LIMIT_PER_MINUTE": "1000",
            "RUST_LOG": "warn",
        })
        if a.voice:
            env.update({
                "AETHERVALE_AI_NPC_TTS_ENABLED": "true",
                "AETHERVALE_AI_NPC_TTS_URL": env["AETHERVALE_AI_NPC_URL"],
                "AETHERVALE_AI_NPC_TTS_CODEC": "pcm16",
            })
        log = open(os.path.join(tmp, "server.log"), "w+")
        srv = subprocess.Popen(
            [a.server, "--bind", f"127.0.0.1:{port}", "--db-path", db,
             "--argon2-profile", "fast", "--auth-rate-limit", "0"],
            env=env, stdout=log, stderr=log)
        clients: list[Client] = []
        stop = threading.Event()
        try:
            for _ in range(100):
                if srv.poll() is not None:
                    raise RuntimeError("server exited")
                try:
                    socket.create_connection(("127.0.0.1", port), timeout=0.2).close()
                    break
                except OSError:
                    time.sleep(0.1)
            observer = Client(port, db, "Watcher", -3.0, -3.0, record=True)
            clients.append(observer)

            def keepalive():
                n = 0
                while not stop.wait(1.0):
                    n += 1
                    for c in list(clients):
                        try:
                            c.send(type="Ping", nonce=n, client_time_ms=int(time.time() * 1000))
                        except OSError:
                            pass

            threading.Thread(target=keepalive, daemon=True).start()
            talkers = []
            for i, name in enumerate(NAMES):
                talkers.append(Client(port, db, name, -6.0 + 0.3 * i, -2.5))
                clients.append(talkers[-1])
            if a.voice:
                talkers[0].record = True
                observer = talkers[0]
            time.sleep(1.5)

            base = results["baseline"] = run_phase(observer, talkers, a.seconds, False)
            for mode, reason in PHASES.items():
                model.mode = mode
                seen = len(read_logs(tmp))
                r = results[mode] = run_phase(observer, talkers, a.seconds, True)
                time.sleep(4.5)  # let outstanding requests finish before the next phase
                if a.voice:
                    # Log rows are written when the utterance ends.
                    for _ in range(60):
                        if len(read_logs(tmp)) - seen >= r["talk_sent"]:
                            break
                        time.sleep(0.1)
                    if not r["voice_chunks"]:
                        failures.append(f"{mode}: no voice chunks received")
                rows = read_logs(tmp)[seen:]
                counts = collections.Counter(row["fallback_reason"] or "model" for row in rows)
                r["outcomes"] = dict(counts)
                r["max_total_ms"] = max((row["total_ms"] for row in rows), default=0)
                want = reason or "model"
                if not counts[want]:
                    failures.append(f"{mode}: no '{want}' outcome logged")
                if len(rows) != r["talk_sent"]:
                    failures.append(f"{mode}: {len(rows)} log rows for {r['talk_sent']} requests")

            for name, r in results.items():
                failures += check(name, r, base)
            for c in clients:
                failures += c.errors
        except Exception as e:
            log.seek(0)
            print(f"error: {e}\n{log.read()[-3000:]}", file=sys.stderr)
            return 1
        finally:
            stop.set()
            for c in clients:
                c.close()
            srv.terminate()
            try:
                srv.wait(10)
            except subprocess.TimeoutExpired:
                srv.kill()
            model.shutdown()
            log.close()

    print(f"{'phase':<10}{'n':>6}{'median':>9}{'p99':>9}{'max':>9}{'skipped':>9}{'talks':>7}  outcomes")
    for name, r in results.items():
        print(f"{name:<10}{r['intervals']:>6}{r['median_ms']:>9.2f}{r['p99_ms']:>9.2f}"
              f"{r['max_ms']:>9.2f}{r['skipped_ticks']:>9}{r['talk_sent']:>7}  "
              f"{r.get('outcomes', '')} max_total_ms={r.get('max_total_ms', '-')}"
              + (f" voice_chunks={r['voice_chunks']}" if a.voice else ""))
    if a.out:
        with open(a.out, "w", encoding="utf-8") as f:
            json.dump({"seconds": a.seconds, "phases": results, "failures": failures}, f, indent=2)
    for f_ in failures:
        print("FAIL:", f_)
    print("FAIL" if failures else "PASS")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
