# AI NPC Runbook: Host Setup, Benchmark, and Server Config

Operator notes for [ADR-0021](ADR-0021-ai-voiced-npc.md) and [SIDEQUEST-AI-NPC.md](SIDEQUEST-AI-NPC.md), Phases 21A and 21B. Replace `<llm-host>` and `<port>` with your own values. Do not commit real addresses.

## Models and licenses

| Role | Model | Ollama tag | License |
| --- | --- | --- | --- |
| Primary LLM | Qwen3-4B-Instruct-2507, GGUF Q4_K_M | `qwen3:4b-instruct-2507-q4_K_M` | Apache-2.0 |
| Fallback LLM | Qwen3-1.7B, GGUF Q4_K_M | `qwen3:1.7b` | Apache-2.0 |
| Voice (21D) | Kokoro-82M | separate sidecar | Apache-2.0 (GPL phonemizer stays in the sidecar) |

Weights are downloaded by the operator, kept outside the repository, and never committed.

## 21A: Set up the model on the Mac

### Option 1: Ollama

```bash
brew install ollama
OLLAMA_NUM_PARALLEL=2 OLLAMA_KEEP_ALIVE=30m ollama serve
# in a second terminal
ollama pull qwen3:4b-instruct-2507-q4_K_M
```

Ollama verifies pulled layers against their content digests. To import a GGUF you verified yourself (Option 2), write a `Modelfile` containing `FROM /path/to/model.gguf` and run `ollama create qwen3:4b-instruct-2507-q4_K_M -f Modelfile`.

### Option 2: Pinned GGUF with llama.cpp

```bash
python3 scripts/fetch_ai_npc_model.py            # add --model 1.7b for the fallback
brew install llama.cpp
llama-server -m ~/.cache/aethervale/models/Qwen3-4B-Instruct-2507-Q4_K_M.gguf \
  --alias qwen3:4b-instruct-2507-q4_K_M -c 8192 -np 2 --port 8080
```

The fetch script downloads a fixed revision, checks size and the pinned SHA-256, and refuses to write inside the repository.

## 21A: Run the benchmark

From the repository root on the Mac (Python 3.9+, no packages needed):

```bash
# Ollama (default port 11434)
python3 scripts/bench_ai_npc.py --url http://<llm-host>:<port> \
  --mem-match 'ollama|llama-server' --json /tmp/ai-npc-bench.json
```

The script sends the server's real prompt shape, including three remembered turns, with `max_tokens = 80`. It discards one warm-up request, then measures 20 requests each at concurrency 1 and 2. It prints time to first token and total latency (p50/p95). A level passes when there are no errors and p95 total latency is at most 4 s. The exit code is 0 for PASS and 1 for FAIL.

- **With TTS alongside:** add `--tts-url http://<tts-host>:<port>`. Each reply is then synthesized through an OpenAI-style `/v1/audio/speech` endpoint, and TTS p95 must be at most 3 s. The 21D sidecar contract is not final, so this is a provisional stand-in.
- **Fallback model:** only if the 4B misses the budget, rerun with `--model qwen3:1.7b`. Thinking is disabled automatically.
- **Game-server tick time:** the script does not measure it. Check it separately while the server is running with the feature on.
- Run this on the shared production Mac only with the owner's approval (ADR-0021 §9).

## 21B: Enable on the game server

Let the sidecar accept connections from the game server only (for Ollama, set `OLLAMA_HOST` and restrict the port with a firewall). Then add to `/etc/default/aethervale-server` and restart:

```bash
AETHERVALE_AI_NPC_ENABLED=true
AETHERVALE_AI_NPC_URL=http://<llm-host>:<port>
```

Each variable also has a CLI flag, for example `--ai-npc-enabled true`.

| Variable | Default | Meaning |
| --- | --- | --- |
| `AETHERVALE_AI_NPC_ENABLED` | `false` | Use the model. When off, `/talk` gets scripted lines. |
| `AETHERVALE_AI_NPC_URL` | unset | Sidecar base URL. If unset while enabled, scripted lines are used. |
| `AETHERVALE_AI_NPC_MODEL` | `qwen3:4b-instruct-2507-q4_K_M` | Model name. |
| `AETHERVALE_AI_NPC_DISABLE_THINKING` | auto | Auto-on for non-instruct Qwen3 models. |
| `AETHERVALE_AI_NPC_API_KEY` | unset | Optional bearer token. Prefer the env var over the flag. |
| `AETHERVALE_AI_NPC_TIMEOUT_MS` | `4000` | Total budget, including queue wait. |
| `AETHERVALE_AI_NPC_FIRST_TOKEN_TIMEOUT_MS` | `2500` | Time to first token. |
| `AETHERVALE_AI_NPC_THINKING_DELAY_MS` | `1000` | Delay before "Lyra is thinking…"; `0` disables. |
| `AETHERVALE_AI_NPC_MAX_CONCURRENT` | `2` | Concurrent generations. |
| `AETHERVALE_AI_NPC_MAX_QUEUE` | `4` | Waiting requests. |
| `AETHERVALE_AI_NPC_RATE_LIMIT_ENABLED` | `true` | Per-player limits, including one request in flight. |
| `AETHERVALE_AI_NPC_RATE_LIMIT_INTERVAL_MS` | `3000` | Minimum gap per player. |
| `AETHERVALE_AI_NPC_RATE_LIMIT_PER_MINUTE` | `10` | Requests per player per rolling minute. |
| `AETHERVALE_AI_NPC_MAX_INPUT_CHARS` | `200` | May be lowered, not raised. |
| `AETHERVALE_AI_NPC_MAX_REPLY_CHARS` | `300` | May be lowered, not raised. |
| `AETHERVALE_AI_NPC_BREAKER_THRESHOLD` | `3` | Consecutive errors or timeouts that open the breaker. |
| `AETHERVALE_AI_NPC_BREAKER_COOLDOWN_MS` | `30000` | Time open before one probe. |
| `AETHERVALE_AI_NPC_LOG_TEXT` | `true` | Include question and reply text. |
| `AETHERVALE_AI_NPC_LOG_DIR` | `ai-npc-logs` beside the DB | Log directory. |
| `AETHERVALE_AI_NPC_LOG_RETENTION_DAYS` | `7` | Retention. |

The TTS variables from ADR-0021 arrive with Phase 21D.

## Behavior

- `/talk <text>` or `/lyra <text>` in zone chat is never broadcast. Replies are `ChatBroadcast` with `channel: "npc"` to the asker only. Protocol stays v9.
- Out of range, dead, or in another zone: a private `channel: "system"` hint.
- Any limit, timeout, or failure gives a scripted Lyra line. Questions over 200 characters are not sent to the model.
- A reply is dropped if the player has left, died, or moved out of range.
- Replies rejected by the sanitizer do not count toward the circuit breaker.

## Playtest logs

One JSON object per reply in `ai-npc-logs/ai-npc-YYYY-MM-DD.jsonl` (UTC). Logging is on when the feature is enabled or `AETHERVALE_AI_NPC_LOG_DIR` is set. Expired entries are pruned hourly and at startup.

```bash
python3 - <<'EOF'
import glob, json, math
rows = [json.loads(l) for f in glob.glob("/var/lib/aethervale/ai-npc-logs/*.jsonl") for l in open(f)]
t = sorted(r["total_ms"] for r in rows)
print("replies", len(t), "p95 ms", t[math.ceil(0.95 * len(t)) - 1],
      "fallback rate", sum(r["fell_back"] for r in rows) / len(rows))
EOF
```

## Testing without a model

```bash
python3 scripts/fake_ai_npc.py --port 18080 --mode canned
curl -X POST http://127.0.0.1:18080/mode/timeout   # canned|grant|hang|timeout|junk|error
```
