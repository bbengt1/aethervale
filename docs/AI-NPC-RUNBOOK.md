# AI NPC Runbook: Server Config and Operations

Operator notes for [ADR-0021](ADR-0021-ai-voiced-npc.md) and [SIDEQUEST-AI-NPC.md](SIDEQUEST-AI-NPC.md), Phase 21B. Replace `<llm-host>` and `<port>` with your own values. Do not commit real addresses.

## 21B: Start the model sidecar

The playtest host runs llama.cpp `llama-server` with the exact settings benchmarked in [BENCHMARK-21A.md](BENCHMARK-21A.md) (llama.cpp 1.2.0, Metal):

```bash
brew install llama.cpp
python3 scripts/bench_21a.py --verify-model /path/to/Qwen3-4B-Instruct-2507-Q4_K_M.gguf
llama-server -m /path/to/Qwen3-4B-Instruct-2507-Q4_K_M.gguf \
  --host <llm-host> --port <port> -ngl 99 -c 8192 -np 2 --jinja
```

`-np 2` gives two parallel slots to match `AETHERVALE_AI_NPC_MAX_CONCURRENT=2`; `-c 8192` is split across them (4096 tokens per slot). `llama-server` ignores the request's model name, so the default `AETHERVALE_AI_NPC_MODEL` works unchanged. With Ollama instead, pull `qwen3:4b-instruct-2507-q4_K_M` and point `AETHERVALE_AI_NPC_URL` at its port.

## 21B: Enable on the game server

Let the sidecar accept connections from the game server only (bind it to the LAN interface and restrict the port with a firewall). Then add to `/etc/default/aethervale-server` and restart:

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

`AETHERVALE_AI_NPC_TTS_ENABLED` (`false`), `AETHERVALE_AI_NPC_TTS_URL` (unset) and `AETHERVALE_AI_NPC_TTS_BUDGET_MS` (`3000`) are accepted but reserved for Phase 21D. Until then replies are text only.

## Behavior

- `/talk <text>` or `/lyra <text>` in zone chat is never broadcast. Replies are `ChatBroadcast` with `channel: "npc"` to the asker only. Protocol stays v9.
- Out of range, dead, or in another zone: a private `channel: "system"` hint.
- Any limit, timeout, or failure gives a scripted Lyra line. Questions over 200 characters are not sent to the model.
- Replies are capped at `max_tokens = 80` and trimmed to 300 characters.
- If the player has left, died, or moved more than 5 m away before the text goes out, the whole reply is dropped. Once the text is sent it stays; in 21D only queued voice will be dropped.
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
