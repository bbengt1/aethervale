# Benchmark 21A: AI-voiced Ranger Lyra (local LLM + Kokoro TTS)

Phase 21A of [ADR-0021](ADR-0021-ai-voiced-npc.md) measures whether the playtest host can serve Ranger Lyra's text replies and spoken voice within the ADR's latency budgets. See also the [QA checklist for side quest 21](QA-SIDEQUEST-21-AI-NPC-CHECKLIST.md).

- **Date:** December 29, 2026 (Central Time)
- **Host:** Brent's MacBook Pro (Apple M5 Pro, 48 GB), macOS 27.3
- **Raw results:** [`docs/benchmarks/21a-2026-12-29.json`](benchmarks/21a-2026-12-29.json)
- **Script:** [`scripts/bench_21a.py`](../scripts/bench_21a.py) (setup steps are in its docstring)
- **Result:** **PASS.** The 4B model is kept; the Qwen3-1.7B fallback is not needed.

The Mac mini was not used for this benchmark.

## Software versions

| Component | Version |
|---|---|
| LLM runtime | llama.cpp `llama-server` 1.2.0 (build 13368, commit `7b923e60a`), Metal, `-ngl 99 -c 8192 -np 2 --jinja`, bound to `127.0.0.1:8080` |
| LLM model | `Qwen3-4B-Instruct-2507-Q4_K_M.gguf` from [unsloth/Qwen3-4B-Instruct-2507-GGUF](https://huggingface.co/unsloth/Qwen3-4B-Instruct-2507-GGUF), SHA-256 `3605803b982cb64aead44f6c1b2ae36e3acdb41d8e46c8a94c6533bc4c67e597` (verified) |
| TTS | Kokoro-82M via `kokoro==0.9.4`, voice `af_heart`, with `espeak-ng` |
| Python | 3.12 (dedicated virtual environment) |
| PyTorch | `torch==2.8.0` (pinned) |

**Why PyTorch is pinned to 2.8.0:** the newest PyTorch release available at the time (2.16) broke spaCy's `curated_transformers`, which uses `torch.jit.script`. That broke Kokoro's English pronunciation step, so the benchmark pins `torch==2.8.0`.

## Method

- The system prompt is the Lyra persona plus Ashenwood Hollow zone lore, in the real prompt shape. Player questions rotate through 8 fixed questions (for example "Where can I find the Hollow Ravager?" and "Who is Bram?").
- Requests use the streaming chat completions API (`stream: true`, `temperature: 0.7`).
- Concurrency levels 1 and 2, with 10 rounds each, so n = 10 replies at 1 concurrent and n = 20 at 2 concurrent.
- In every round, TTS synthesis runs concurrently with the LLM requests, on the previous round's reply, so the two sidecars compete for the machine as they would in play.
- One warm-up LLM request and one warm-up TTS synthesis run first and are not recorded.
- Recorded: time to first token (TTFT), total text latency, TTS synthesis time, generated audio length, reply length, and memory.
- **This run used `max_tokens: 96`.** The ADR-0021 cap is 80. The committed script defaults to 80, so a rerun generates replies no longer than those measured here, and the measured numbers are conservative.

## Results

All times are in seconds.

| Metric | 1 concurrent (n = 10) | 2 concurrent (n = 20) |
|---|---|---|
| TTFT p50 | 0.03 | 0.09 |
| TTFT p95 | 0.21 | 0.24 |
| Total text p50 | 0.67 | 0.86 |
| Total text p95 | 1.02 | 1.19 |
| Total text max | 1.02 | 1.30 |
| TTS p50 | 1.16 | 1.23 |
| TTS p95 | 1.63 | 1.74 |
| TTS max | 1.63 | 1.74 |
| Audio length avg | 11.5 | 13.3 |
| Reply chars avg | 192 | 193 |
| Reply chars max | 277 | 308 |

Memory: llama-server RSS about 4.1 GB (4,134 MB); TTS process peak RSS about 4.0 GB (3,984 MB); about 8 GB total.

## Pass/fail against ADR-0021

| Gate | Limit | Measured | Result |
|---|---|---|---|
| p95 total text latency at 2 concurrent requests | ≤ 4.0 s | 1.19 s | PASS |
| TTS synthesis within budget | ≤ 3.0 s | 1.74 s max at 2 concurrent | PASS |
| Time to first token (approved timeout) | ≤ 2.5 s | 0.24 s p95 at 2 concurrent | PASS |

## Notes

- **Token cap:** the run used `max_tokens` 96; the ADR cap is 80. The committed script defaults to 80, so these numbers are conservative for the ADR setting.
- **Reply length:** one reply reached 308 characters, over the 300-character cap, so the server-side 300-character trim is required. QA is adding this reply as a fixed test case for the trim.
- **Tick time:** game-server tick time was not measured here. The model call runs in a dedicated async task outside the 20 Hz zone loop (ADR-0021 §8), and QA measures tick time once 21B is wired up.
- **Memory:** about 4.1 GB for llama-server and about 4.0 GB peak for the TTS process, about 8 GB total. That is fine on the 48 GB MacBook Pro. It would be tight on a 16 GB always-on host shared with other workloads; the permanent-host decision comes later.
- The model server was bound to loopback only during the benchmark.

## Rerunning

Follow the setup steps in the docstring of [`scripts/bench_21a.py`](../scripts/bench_21a.py), then:

```bash
python3 scripts/bench_21a.py --verify-model Qwen3-4B-Instruct-2507-Q4_K_M.gguf
python scripts/bench_21a.py --out results.json
```

To reproduce this exact run, add `--max-tokens 96`.
