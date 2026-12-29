#!/usr/bin/env python3
"""ADR-0021 phase 21A benchmark: local LLM + Kokoro TTS latency for Ranger Lyra.

Measures time to first token (TTFT), total text latency and TTS synthesis time
for the Lyra persona prompt at 1 and 2 concurrent requests, with TTS running
alongside each LLM round. Uses only the Python standard library plus ``kokoro``.

Setup (macOS, Apple silicon)
----------------------------
1. Install the model server and Kokoro's pronunciation library::

       brew install llama.cpp espeak-ng

2. Download the model from
   https://huggingface.co/unsloth/Qwen3-4B-Instruct-2507-GGUF and check its
   SHA-256 (expected
   ``3605803b982cb64aead44f6c1b2ae36e3acdb41d8e46c8a94c6533bc4c67e597``)::

       mkdir -p ~/aethervale-models && cd ~/aethervale-models
       curl -L -o Qwen3-4B-Instruct-2507-Q4_K_M.gguf \
         https://huggingface.co/unsloth/Qwen3-4B-Instruct-2507-GGUF/resolve/main/Qwen3-4B-Instruct-2507-Q4_K_M.gguf
       python3 <repo>/scripts/bench_21a.py --verify-model Qwen3-4B-Instruct-2507-Q4_K_M.gguf

3. Start the model server, bound to loopback only::

       llama-server -m <gguf> --host 127.0.0.1 --port 8080 -ngl 99 -c 8192 -np 2 --jinja

4. Create a Python 3.12 virtual environment for Kokoro. Pin ``torch==2.8.0``:
   newer PyTorch releases (for example 2.16) broke spaCy's
   ``curated_transformers``, which uses ``torch.jit.script``, and that breaks
   Kokoro's English grapheme-to-phoneme step::

       uv venv --python 3.12 ~/aethervale-models/kokoro-venv
       VIRTUAL_ENV=~/aethervale-models/kokoro-venv \
         uv pip install kokoro==0.9.4 soundfile torch==2.8.0

5. Run the benchmark from the activated environment. ``VIRTUAL_ENV`` must be
   set (activating the venv does this) so that misaki can install the spaCy
   model ``en_core_web_sm`` on first use::

       source ~/aethervale-models/kokoro-venv/bin/activate
       python scripts/bench_21a.py --out results.json

Options: ``--url``, ``--max-tokens`` (default 80, the ADR-0021 cap),
``--runs`` (rounds per concurrency level, default 10), ``--concurrency``
(comma-separated levels, default ``1,2``), ``--voice`` (default ``af_heart``),
``--out`` (write JSON to a file instead of stdout), and ``--verify-model``.

Method
------
For each concurrency level, ``--runs`` rounds are executed. In each round,
``level`` streaming chat completions run in parallel threads, while a TTS
thread synthesizes the previous round's reply (a fixed line on the first
round), so TTS overlaps the LLM work as it would in the game. One warm-up
LLM request and one warm-up TTS synthesis run first and are not recorded.
Percentiles use the index ``round(q * (n - 1))`` of the sorted samples.

ADR-0021 gates: p95 total text latency <= 4 s at 2 concurrent requests, and
TTS synthesis within its 3 s budget.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import resource
import statistics
import subprocess
import sys
import threading
import time
import urllib.request

DEFAULT_URL = "http://127.0.0.1:8080/v1/chat/completions"
DEFAULT_MAX_TOKENS = 80
DEFAULT_RUNS = 10
DEFAULT_CONCURRENCY = "1,2"
DEFAULT_VOICE = "af_heart"
MODEL_SHA256 = "3605803b982cb64aead44f6c1b2ae36e3acdb41d8e46c8a94c6533bc4c67e597"
TTS_SAMPLE_RATE = 24000
REQUEST_TIMEOUT_S = 30

GATE_TEXT_P95_S = 4.0
GATE_TTS_S = 3.0

SYSTEM_PROMPT = (
    "You are Ranger Lyra, a weary but kind ranger of the Ashenwood Hollow sanctuary in the world of Aethervale. "
    "Speak in character, in one or two short sentences, under 300 characters. Never mention being an AI. "
    "Lore: The sanctuary sits at the edge of twilight woods. Ashen Stalkers hunt the treeline at dusk. Mossback Golems guard "
    "the old stones. The Hollow Ravager lairs in the northern basalt ruins. The Runestone Portal links the Hollow to the Vale. "
    "Bram the smith works the forge by the well. You give the quests Shadows of Ashenwood and Heart of the Basalt. "
) * 3

QUESTIONS = [
    "Where can I find the Hollow Ravager?",
    "Any advice for fighting Ashen Stalkers?",
    "Who is Bram?",
    "What is the Runestone Portal?",
    "Tell me about Heart of the Basalt.",
    "Is it safe in the woods at night?",
    "How did you become a ranger?",
    "What do the golems guard?",
]

TTS_FALLBACK_TEXT = (
    "The Ravager waits in the basalt ruins to the north. Go carefully, and bring a friend."
)


def sha256_file(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as fh:
        for block in iter(lambda: fh.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def verify_model(path: str) -> int:
    actual = sha256_file(path)
    ok = actual == MODEL_SHA256
    print(f"file:     {os.path.basename(path)}")
    print(f"sha256:   {actual}")
    print(f"expected: {MODEL_SHA256}")
    print("OK: model matches" if ok else "MISMATCH: do not use this file")
    return 0 if ok else 1


def ask(url: str, question: str, max_tokens: int, out: list, errors: list) -> None:
    """Stream one chat completion; append (ttft_s, total_s, text) to ``out``."""
    body = json.dumps(
        {
            "messages": [
                {"role": "system", "content": SYSTEM_PROMPT},
                {"role": "user", "content": question},
            ],
            "max_tokens": max_tokens,
            "temperature": 0.7,
            "stream": True,
        }
    ).encode()
    request = urllib.request.Request(url, body, {"Content-Type": "application/json"})
    t0 = time.perf_counter()
    ttft = None
    text = ""
    try:
        with urllib.request.urlopen(request, timeout=REQUEST_TIMEOUT_S) as resp:
            for raw in resp:
                line = raw.decode().strip()
                if not line.startswith("data:") or line.endswith("[DONE]"):
                    continue
                delta = json.loads(line[5:])["choices"][0]["delta"].get("content") or ""
                if delta and ttft is None:
                    ttft = time.perf_counter() - t0
                text += delta
    except Exception as exc:  # recorded and reported by the caller after the round
        errors.append(repr(exc))
        return
    total = time.perf_counter() - t0
    out.append((ttft if ttft is not None else total, total, text))


def llama_server_rss_mb() -> int:
    """Resident memory of all llama-server processes, in MiB."""
    found = subprocess.run(["pgrep", "-f", "llama-server"], capture_output=True, text=True)
    total_kb = 0
    for pid in found.stdout.split():
        if pid == str(os.getpid()):
            continue
        value = subprocess.run(["ps", "-o", "rss=", "-p", pid], capture_output=True, text=True).stdout.strip()
        total_kb += int(value or 0)
    return round(total_kb / 1024)


def self_peak_rss_mb() -> int:
    """Peak resident memory of this process (which hosts Kokoro), in MiB.

    ``ru_maxrss`` is in bytes on macOS and in kilobytes on Linux.
    """
    peak = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    return round(peak / 1048576) if sys.platform == "darwin" else round(peak / 1024)


def percentile(sorted_values: list, q: float) -> float:
    return sorted_values[min(len(sorted_values) - 1, int(round(q * (len(sorted_values) - 1))))]


def parse_levels(text: str) -> list:
    try:
        levels = [int(part) for part in text.split(",") if part.strip()]
    except ValueError as exc:
        raise argparse.ArgumentTypeError("concurrency levels must be integers, e.g. 1,2") from exc
    if not levels or any(level < 1 for level in levels):
        raise argparse.ArgumentTypeError("concurrency levels must be positive integers, e.g. 1,2")
    return levels


def run_benchmark(args: argparse.Namespace) -> dict:
    from kokoro import KPipeline  # imported late so --verify-model needs only stdlib

    pipe = KPipeline(lang_code="a")
    for _ in pipe("Warm up.", voice=args.voice):
        pass

    def tts(text: str) -> tuple:
        t0 = time.perf_counter()
        samples = 0
        for _, _, audio in pipe(text, voice=args.voice):
            samples += len(audio)
        return time.perf_counter() - t0, samples / TTS_SAMPLE_RATE

    errors: list = []
    ask(args.url, QUESTIONS[0], args.max_tokens, [], errors)  # warm-up
    if errors:
        raise SystemExit(f"warm-up request failed: {errors[0]}")

    results: dict = {
        "config": {
            "url": args.url,
            "max_tokens": args.max_tokens,
            "runs_per_level": args.runs,
            "concurrency": args.concurrency,
            "voice": args.voice,
        },
        "results": {},
    }
    sample = ""
    for level in args.concurrency:
        rows: list = []
        tts_rows: list = []
        for i in range(args.runs):
            out: list = []
            threads = [
                threading.Thread(
                    target=ask,
                    args=(
                        args.url,
                        QUESTIONS[(i * level + k) % len(QUESTIONS)],
                        args.max_tokens,
                        out,
                        errors,
                    ),
                )
                for k in range(level)
            ]
            tts_text = rows[-1][2] if rows else TTS_FALLBACK_TEXT
            tts_rows_ref = tts_rows
            tts_thread = threading.Thread(target=lambda t=tts_text, sink=tts_rows_ref: sink.append(tts(t)))
            for thread in threads:
                thread.start()
            tts_thread.start()
            for thread in threads:
                thread.join()
            tts_thread.join()
            rows += out
        if errors:
            raise SystemExit(f"{len(errors)} request(s) failed, first: {errors[0]}")
        if not rows or not tts_rows:
            raise SystemExit("no samples recorded")

        ttft = sorted(r[0] for r in rows)
        total = sorted(r[1] for r in rows)
        tts_times = sorted(x[0] for x in tts_rows)
        results["results"][str(level)] = {
            "n": len(rows),
            "ttft_p50": round(percentile(ttft, 0.5), 4),
            "ttft_p95": round(percentile(ttft, 0.95), 4),
            "total_p50": round(percentile(total, 0.5), 4),
            "total_p95": round(percentile(total, 0.95), 4),
            "total_max": round(total[-1], 4),
            "tts_p50": round(percentile(tts_times, 0.5), 4),
            "tts_p95": round(percentile(tts_times, 0.95), 4),
            "tts_max": round(tts_times[-1], 4),
            "audio_s_avg": round(statistics.mean(x[1] for x in tts_rows), 4),
            "reply_chars_avg": round(statistics.mean(len(r[2]) for r in rows), 1),
            "reply_chars_max": max(len(r[2]) for r in rows),
        }
        sample = rows[0][2]

    results["llama_rss_mb"] = llama_server_rss_mb()
    results["py_tts_maxrss_mb"] = self_peak_rss_mb()
    results["sample"] = sample

    gates: dict = {}
    two = results["results"].get("2")
    if two is not None:
        gates["text_p95_at_2_concurrent_le_4s"] = two["total_p95"] <= GATE_TEXT_P95_S
    gates["tts_max_le_3s"] = max(v["tts_max"] for v in results["results"].values()) <= GATE_TTS_S
    gates["pass"] = all(gates.values())
    results["gates"] = gates
    return results


def main(argv: list | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="ADR-0021 phase 21A benchmark: local LLM + Kokoro TTS latency.",
    )
    parser.add_argument("--url", default=DEFAULT_URL, help=f"chat completions endpoint (default {DEFAULT_URL})")
    parser.add_argument(
        "--max-tokens", type=int, default=DEFAULT_MAX_TOKENS, help="reply token cap (default 80, ADR-0021)"
    )
    parser.add_argument("--runs", type=int, default=DEFAULT_RUNS, help="rounds per concurrency level (default 10)")
    parser.add_argument(
        "--concurrency",
        type=parse_levels,
        default=parse_levels(DEFAULT_CONCURRENCY),
        help="comma-separated concurrency levels (default 1,2)",
    )
    parser.add_argument("--voice", default=DEFAULT_VOICE, help="Kokoro voice (default af_heart)")
    parser.add_argument("--out", help="write JSON results to this file instead of stdout")
    parser.add_argument("--verify-model", metavar="PATH", help="check a GGUF file's SHA-256 and exit")
    args = parser.parse_args(argv)

    if args.verify_model:
        return verify_model(args.verify_model)
    if args.runs < 1 or args.max_tokens < 1:
        parser.error("--runs and --max-tokens must be positive")

    results = run_benchmark(args)
    text = json.dumps(results, indent=1)
    if args.out:
        with open(args.out, "w", encoding="utf-8") as fh:
            fh.write(text + "\n")
        print(f"wrote {args.out}", file=sys.stderr)
    else:
        print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
