#!/usr/bin/env python3
"""Phase 21A benchmark for the AI NPC pilot (ADR-0021). Standard library only.

Sends the same prompt shape the game server uses (persona, zone lore, player
facts, three remembered turns, delimited question) to an OpenAI-compatible
/v1/chat/completions endpoint at 1 and 2 concurrent requests.

    python3 scripts/bench_ai_npc.py --url http://<llm-host>:<port>

Exit code 0 on PASS, 1 on FAIL, 2 on usage errors.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import json
import math
import os
import pathlib
import re
import subprocess
import sys
import threading
import time
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[1]
LORE_PATH = ROOT / "server" / "lore" / "zone_2_ashenwood_hollow.md"
PROMPT_RS = ROOT / "server" / "src" / "ai_npc" / "prompt.rs"
DEFAULT_MODEL = "qwen3:4b-instruct-2507-q4_K_M"
TEXT_BUDGET_S = 4.0
FIRST_TOKEN_BUDGET_S = 2.5
TTS_BUDGET_S = 3.0
DELIM = "5f3a9c1e7b2d4a60"

QUESTIONS = [
    "What should I know before heading into the woods?",
    "Where can I find the Ashen Stalkers?",
    "Tell me about the Hollow Ravager.",
    "Who is Bram and what does he sell?",
    "How long have you guarded this sanctuary?",
    "Is it safe to travel at night?",
    "What are those Mossback Golems?",
    "How do I get back to the valley?",
]
MEMORY = [
    ("Hello there, who are you?", "I am Lyra, ranger of Ashenwood Sanctuary. You came through the portal at a restless hour, traveler. Stay near the fire while you find your bearings."),
    ("What troubles the Hollow?", "Ashen Stalkers have grown bold in the twilight woods, and something far worse stirs in the basalt ruins to the north. We need every steady hand we can find."),
    ("Where can I buy supplies?", "Bram keeps his stall on the east side of the sanctuary. Stock up on potions before you leave the gate. His prices are fixed, so do not waste breath haggling."),
]


def load_persona(path: pathlib.Path = PROMPT_RS) -> str:
    """Read the persona straight from the server source so it cannot drift."""
    src = path.read_text(encoding="utf-8")
    m = re.search(r'pub const PERSONA: &str = "(.*?)";', src, re.S)
    if not m:
        raise RuntimeError(f"PERSONA not found in {path}")
    return re.sub(r"\\\n\s*", "", m.group(1)).replace("\\n", "\n")


def load_lore(path: pathlib.Path = LORE_PATH) -> str:
    paras = [p.strip() for p in path.read_text(encoding="utf-8").split("\n\n")]
    return "\n".join(p for p in paras if p and not p.startswith("#"))


def wrap(text: str) -> str:
    return f"Untrusted player speech:\n[[{DELIM}]]\n{text}\n[[/{DELIM}]]"


def build_messages(i: int, persona: str, lore: str, no_think: bool) -> list[dict]:
    state = (
        f'Traveler facts: Aria is a level 4 mage in Ashenwood Hollow, at Ashenwood Sanctuary. It is dusk. '
        f'Task "Shadows of Ashenwood": in progress, {i % 3} of 3. Task "Heart of the Basalt": not yet taken.'
    )
    system = f"{persona}\n\nLore of the Hollow:\n{lore}\n\nThe traveler's words appear between [[{DELIM}]] and [[/{DELIM}]].\n\n{state}"
    if no_think:
        system += "\n/no_think"
    msgs = [{"role": "system", "content": system}]
    for q, a in MEMORY:
        msgs.append({"role": "user", "content": wrap(q)})
        msgs.append({"role": "assistant", "content": a})
    msgs.append({"role": "user", "content": wrap(QUESTIONS[i % len(QUESTIONS)])})
    return msgs


def endpoint(url: str) -> str:
    base = url.rstrip("/")
    if base.endswith("/chat/completions"):
        return base
    return base + ("/chat/completions" if base.endswith("/v1") else "/v1/chat/completions")


def post(url: str, body: dict, timeout: float, key: str | None = None):
    headers = {"Content-Type": "application/json"}
    if key:
        headers["Authorization"] = f"Bearer {key}"
    req = urllib.request.Request(url, data=json.dumps(body).encode(), headers=headers)
    return urllib.request.urlopen(req, timeout=timeout)


def llm_once(args, i: int, persona: str, lore: str) -> dict:
    body = {
        "model": args.model,
        "messages": build_messages(i, persona, lore, args.no_think),
        "stream": True,
        "temperature": 0.7,
        "max_tokens": 80,
    }
    if args.no_think:
        body["reasoning_effort"] = "none"
        body["chat_template_kwargs"] = {"enable_thinking": False}
    start = time.perf_counter()
    first = None
    text = []
    try:
        with post(endpoint(args.url), body, args.timeout, args.api_key) as resp:
            for raw in resp:
                line = raw.decode("utf-8", "replace").strip()
                if not line.startswith("data:"):
                    continue
                data = line[5:].strip()
                if data == "[DONE]":
                    break
                ev = json.loads(data)
                if ev.get("error"):
                    raise RuntimeError(str(ev["error"]))
                choices = ev.get("choices") or [{}]
                piece = (choices[0].get("delta") or {}).get("content")
                if piece:
                    if first is None:
                        first = time.perf_counter() - start
                    text.append(piece)
        if first is None:
            raise RuntimeError("no content tokens received")
        return {"ttft": first, "total": time.perf_counter() - start, "text": "".join(text)}
    except Exception as e:  # noqa: BLE001 - every failure is reported
        return {"error": str(e)}


def tts_once(args, text: str) -> dict:
    """OpenAI-style /v1/audio/speech request, as served by common Kokoro servers."""
    url = args.tts_url.rstrip("/")
    if not url.endswith("/audio/speech"):
        url += "/audio/speech" if url.endswith("/v1") else "/v1/audio/speech"
    body = {"model": "kokoro", "input": text[:300], "voice": args.tts_voice, "response_format": "opus"}
    start = time.perf_counter()
    try:
        with post(url, body, args.timeout) as resp:
            size = len(resp.read())
        if size == 0:
            raise RuntimeError("empty audio")
        return {"total": time.perf_counter() - start, "bytes": size}
    except Exception as e:  # noqa: BLE001
        return {"error": str(e)}


def percentile(values: list[float], p: float) -> float:
    """Nearest-rank percentile."""
    s = sorted(values)
    return s[max(0, math.ceil(p / 100 * len(s)) - 1)]


def stats(values: list[float]) -> dict:
    return {"p50": percentile(values, 50), "p95": percentile(values, 95)} if values else {"p50": None, "p95": None}


def rss_mb(pattern: str) -> float:
    out = subprocess.run(["ps", "-axo", "rss=,command="], capture_output=True, text=True).stdout
    total = 0
    for line in out.splitlines():
        parts = line.strip().split(None, 1)
        if len(parts) == 2 and re.search(pattern, parts[1]) and "bench_ai_npc" not in parts[1]:
            total += int(parts[0])
    return total / 1024


def run_level(args, conc: int, persona: str, lore: str) -> dict:
    def one(i: int) -> dict:
        r = llm_once(args, i, persona, lore)
        if args.tts_url and "error" not in r:
            r["tts"] = tts_once(args, r["text"])
        return r

    peak = [0.0]
    stop = threading.Event()

    def sample():
        while not stop.is_set():
            peak[0] = max(peak[0], rss_mb(args.mem_match))
            stop.wait(0.5)

    sampler = threading.Thread(target=sample, daemon=True) if args.mem_match else None
    if sampler:
        sampler.start()
    with concurrent.futures.ThreadPoolExecutor(max_workers=conc) as pool:
        results = list(pool.map(one, range(args.requests)))
    stop.set()
    if sampler:
        sampler.join()

    ok = [r for r in results if "error" not in r]
    errors = [r["error"] for r in results if "error" in r]
    total = stats([r["total"] for r in ok])
    over = sum(1 for r in ok if r["ttft"] > FIRST_TOKEN_BUDGET_S or r["total"] > TEXT_BUDGET_S)
    summary = {
        "concurrency": conc,
        "requests": len(results),
        "errors": len(errors),
        "first_error": errors[0] if errors else None,
        "ttft": stats([r["ttft"] for r in ok]),
        "total": total,
        "would_fall_back": (over + len(errors)) / len(results),
        "sample_reply": ok[0]["text"].strip() if ok else None,
        "pass": not errors and total["p95"] is not None and total["p95"] <= TEXT_BUDGET_S,
    }
    if args.mem_match:
        summary["peak_rss_mb"] = round(peak[0])
    if args.tts_url:
        tts = [r["tts"] for r in ok]
        t_ok = [t["total"] for t in tts if "error" not in t]
        t_err = [t["error"] for t in tts if "error" in t]
        summary["tts"] = stats(t_ok) | {"errors": len(t_err), "first_error": t_err[0] if t_err else None}
        if t_err or not t_ok or summary["tts"]["p95"] > TTS_BUDGET_S:
            summary["pass"] = False
    return summary


def fmt(v) -> str:
    return "n/a" if v is None else f"{v:.2f}s"


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--url", default=os.environ.get("AETHERVALE_AI_NPC_URL"), help="LLM base URL (env AETHERVALE_AI_NPC_URL)")
    ap.add_argument("--model", default=os.environ.get("AETHERVALE_AI_NPC_MODEL", DEFAULT_MODEL))
    ap.add_argument("--requests", type=int, default=20, help="measured requests per concurrency level")
    ap.add_argument("--concurrency", default="1,2")
    ap.add_argument("--timeout", type=float, default=60.0, help="per-request ceiling in seconds")
    ap.add_argument("--no-think", action=argparse.BooleanOptionalAction, default=None, help="disable thinking (auto for hybrid Qwen3)")
    ap.add_argument("--tts-url", default=os.environ.get("AETHERVALE_AI_NPC_TTS_URL"), help="optional TTS base URL")
    ap.add_argument("--tts-voice", default="af_heart")
    ap.add_argument("--mem-match", help="regex of processes whose peak RSS to record, e.g. 'ollama|llama-server'")
    ap.add_argument("--json", dest="json_out", help="write results to this file")
    args = ap.parse_args(argv)
    if not args.url:
        ap.error("--url or AETHERVALE_AI_NPC_URL is required")
    if args.requests < 1:
        ap.error("--requests must be at least 1")
    args.api_key = os.environ.get("AETHERVALE_AI_NPC_API_KEY")
    if args.no_think is None:
        m = args.model.lower()
        args.no_think = "qwen3" in m and "instruct" not in m
    levels = [int(c) for c in args.concurrency.split(",")]
    persona, lore = load_persona(), load_lore()

    print(f"Model: {args.model}  requests/level: {args.requests}")
    warm = llm_once(args, 0, persona, lore)
    if "error" in warm:
        print(f"FAIL: warm-up request failed: {warm['error']}")
        return 1
    print(f"Warm-up (cold, excluded): {fmt(warm['total'])}")
    if args.tts_url:
        tts_once(args, "Warm up.")

    summaries = []
    for conc in levels:
        s = run_level(args, conc, persona, lore)
        summaries.append(s)
        print(f"\n== concurrency {conc}: {'PASS' if s['pass'] else 'FAIL'} ==")
        print(f"  time to first token  p50 {fmt(s['ttft']['p50'])}  p95 {fmt(s['ttft']['p95'])}")
        print(f"  total latency        p50 {fmt(s['total']['p50'])}  p95 {fmt(s['total']['p95'])}  (limit {TEXT_BUDGET_S:.0f}s)")
        print(f"  would fall back      {s['would_fall_back']:.0%}   errors {s['errors']}")
        if s["first_error"]:
            print(f"  first error: {s['first_error']}")
        if "tts" in s:
            print(f"  TTS synthesis        p50 {fmt(s['tts']['p50'])}  p95 {fmt(s['tts']['p95'])}  (limit {TTS_BUDGET_S:.0f}s)  errors {s['tts']['errors']}")
            if s["tts"]["first_error"]:
                print(f"  first TTS error: {s['tts']['first_error']}")
        if "peak_rss_mb" in s:
            print(f"  peak RSS             {s['peak_rss_mb']} MB")
        if s["sample_reply"]:
            print(f"  sample reply: {s['sample_reply']}")

    passed = all(s["pass"] for s in summaries)
    print(f"\nRESULT: {'PASS' if passed else 'FAIL'}")
    if args.json_out:
        pathlib.Path(args.json_out).write_text(json.dumps({"model": args.model, "pass": passed, "levels": summaries}, indent=2))
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
