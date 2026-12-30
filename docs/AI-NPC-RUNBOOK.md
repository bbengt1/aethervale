# AI NPC Runbook: Server Config and Operations

Operator notes for [ADR-0021](ADR-0021-ai-voiced-npc.md) and [SIDEQUEST-AI-NPC.md](SIDEQUEST-AI-NPC.md), Phases 21B and 21D. Replace `<llm-host>`, `<tts-host>` and `<port>` with your own values. Do not commit real addresses.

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
| `AETHERVALE_AI_NPC_API_KEY` | unset | Optional bearer token, sent to both sidecars. Prefer the env var over the flag. |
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

Voice settings are in the 21D section below.

## Behavior

- `/talk <text>` or `/lyra <text>` in zone chat is never broadcast. Replies are `ChatBroadcast` with `channel: "npc"` and an `utterance_id` to the asker only. The server speaks protocol v10.
- Out of range, dead, or in another zone: a private `channel: "system"` hint.
- Any limit, timeout, or failure gives a scripted Lyra line. Questions over 200 characters are not sent to the model.
- Replies are capped at `max_tokens = 80` and trimmed to 300 characters.
- If the player has left, died, or moved more than 5 m away before the text goes out, the whole reply is dropped. Once the text is sent it stays, and only unsent voice is dropped.
- Replies rejected by the sanitizer do not count toward the circuit breaker.

## 21D: Start the TTS sidecar

Protocol v10: a v9 client is refused with `unsupported_protocol_version`. Deploy this server together with a v10 client.

Run the sidecar on the same host as the model, as its own process. The settings match [BENCHMARK-21A.md](BENCHMARK-21A.md):

```bash
brew install espeak-ng opus
uv venv --python 3.12 <models-dir>/kokoro-venv
VIRTUAL_ENV=<models-dir>/kokoro-venv uv pip install kokoro==0.9.4 soundfile torch==2.8.0 -r scripts/tts_sidecar_requirements.txt
source <models-dir>/kokoro-venv/bin/activate
# export AETHERVALE_AI_NPC_API_KEY=...   # optional, same value as on the game server
python scripts/tts_sidecar.py --host <tts-host> --port <port>
```

- `scripts/tts_sidecar_requirements.txt` constrains the sidecar's numpy to `numpy>=2.3,<3`, which allows the numpy 2.6.0 already in the Kokoro venv. CI installs `numpy==2.5.5`, which is inside that range.
- Use Python 3.12 and keep `torch==2.8.0`. Newer PyTorch (2.16) breaks spaCy's `curated_transformers`, which Kokoro's English pronunciation needs.
- Activate the venv so misaki can install the spaCy model on first use. Kokoro downloads its weights into the Hugging Face cache on first start. Keep weights out of the repo.
- The sidecar warms up and pre-renders the scripted lines before it listens. `GET /health` returns `ok`.
- `--workers` (default `2`) sets how many syntheses run at once, matching the 2 model slots. Each worker loads its own `KPipeline` and model, so memory grows with the count. Keep it equal to `AETHERVALE_AI_NPC_MAX_CONCURRENT`. The real Kokoro numbers were measured with 1 worker; two concurrent syntheses have not been measured on the Mac.
- Scripted lines live in `server/lore/lyra_scripted_lines.json`, which both the server and the sidecar read. The sidecar renders each voiced line once at startup for `--voice` and caches it by text, voice and codec. Cached lines are served at once and never wait for a worker. Set `--voice` to the same value as `AETHERVALE_AI_NPC_TTS_VOICE`. If the sidecar runs outside the repo, copy that file and pass `--scripted-lines <file>`; a JSON list of strings also works. Restart the sidecar after changing the lines.
- `python3 scripts/test_tts_sidecar.py` tests the workers and the cache with a stand-in engine.
- Loudness: before Opus or pcm16 encoding, the sidecar scales every clip, including the cached scripted lines, to -16 LUFS integrated loudness (ITU-R BS.1770-4, K-weighted and gated), and limits the sample peak to -1 dBFS (about 0.891). `--target-lufs <LUFS>` changes the target (above -70 and at most -1); `--target-lufs off` turns normalization off. Clips shorter than 0.4 s, or quieter than -70 LUFS, are only peak-limited, so silence is never amplified. If reaching the target would push the peak over -1 dBFS, the clip is left a little quieter than the target.
- Allow only the game server to reach the port.

Licenses: Kokoro-82M weights and the `kokoro` package are Apache-2.0; libopus is BSD-3-Clause. Kokoro's English path pulls in espeak-ng and phonemizer-fork (GPL-3.0), so it stays in this separate process, reached only over HTTP. Nothing GPL is linked into the server or committed here. Distributing an image that bundles those components would require their GPL notices and source.

Opus encoding happens in the sidecar, as ADR-0021 requires: mono, 24 kHz, 20 ms frames, about 24 kbps, 300 ms per chunk. The Rust server has no codec dependency. It checks the framing and forwards the bytes unchanged.

The sidecar synthesizes the whole reply before sending the first frame. Full replies took at most 1.74 s in the 21A benchmark, inside the 3 s budget, and this keeps a slow second segment from tripping the 1 s stall rule.

## 21D: Enable voice on the game server

```bash
AETHERVALE_AI_NPC_TTS_ENABLED=true
AETHERVALE_AI_NPC_TTS_URL=http://<tts-host>:<port>
```

| Variable | Default | Meaning |
| --- | --- | --- |
| `AETHERVALE_AI_NPC_TTS_ENABLED` | `false` | Speak replies. Also requires `AETHERVALE_AI_NPC_ENABLED=true`. |
| `AETHERVALE_AI_NPC_TTS_URL` | unset | Sidecar base URL. If unset or invalid, replies are text only. |
| `AETHERVALE_AI_NPC_TTS_BUDGET_MS` | `3000` | Time from sending the text until the first chunk must be ready. |
| `AETHERVALE_AI_NPC_TTS_VOICE` | `am_michael` | Kokoro voice name. |
| `AETHERVALE_AI_NPC_TTS_CODEC` | `opus` | `opus`, or `pcm16` for the fake sidecar or if Opus is unavailable. |

Voice has its own concurrency limit, queue and circuit breaker, using the same `MAX_CONCURRENT`, `MAX_QUEUE` and `BREAKER_*` values as the model.

- Text goes first. Audio goes only to the asker, at most one chunk per tick, after that tick's world updates.
- If the first chunk misses the budget, no audio is sent. After that, a gap over 1.0 s between chunks stops the utterance.
- Before a queued voice job starts, the server checks the wait plus the expected synthesis time (a moving average of time to first chunk). If that would exceed the budget, the voice is dropped as `queue_timeout` and the text stays.
- Only sidecar errors and timeouts count toward the voice breaker. A timeout is a stall, or a job that started without waiting and produced nothing within the full budget. Budget misses after waiting in the queue do not count.
- A mid-stream sidecar error or bad frame still delivers the valid chunks already queued, with the last marked final. If none are queued, the stream just ends. The log still says `dropped` with reason `error`.
- A stall discards unsent chunks and sends no final chunk. In every case the text and the connection are unaffected.
- Audio is cut at 20 s and the last chunk is marked final.
- Walking more than 5 m away, dying, changing zone, leaving the world or disconnecting drops unsent audio. So does a newer reply to the same player.
- Scripted fallback lines are voiced too, except those caused by the per-player limits (`rate_limited`, `in_flight`). They bypass the server's synthesis queue so the sidecar can answer from its cache. At most 4 are fetched at once. A line the sidecar has not cached, such as one cut by a lowered reply length, is synthesized normally.

## TTS sidecar HTTP contract

Request: `POST /v1/tts` with `Content-Type: application/json` and, if configured, `Authorization: Bearer <key>`.

```json
{"text": "Keep to the path, traveler.", "voice": "am_michael", "codec": "opus", "sample_rate": 24000}
```

Response: `200` with these headers, which must match the request:

```
Content-Type: application/vnd.aethervale.tts-stream
X-Aethervale-Codec: opus
X-Aethervale-Sample-Rate: 24000
```

The body is a sequence of frames, which may be streamed:

```
[u8 flags][u16 little-endian length N][N bytes of audio]
```

- `flags` bit 0 marks the final frame. Other bits must be 0.
- `N` is 1 to 8192. The payload is exactly the decoded `audio_b64` of one `NpcVoice` chunk: `[u16 LE length][packet]` records of mono 20 ms Opus packets, or an even number of s16le bytes for `pcm16`.
- The server buffers at most one frame (8195 bytes) and rejects a declared length over 8192 as soon as it reads the header.
- Each frame becomes one `NpcVoice` chunk. At most 1000 frames per utterance.
- A non-2xx status, a mismatched header, a malformed frame, or the body ending before a final frame is a failure.
- The server cancels by closing the connection.

## Playtest logs

One JSON object per reply in `ai-npc-logs/ai-npc-YYYY-MM-DD.jsonl` (UTC). Logging is on when the feature is enabled or `AETHERVALE_AI_NPC_LOG_DIR` is set. Expired entries are pruned hourly and at startup, including when the feature is off.

`tts_result` is `disabled`, `sent` or `dropped`. With voice on, the entry is written when the utterance ends and adds `utterance_id`, `tts_first_chunk_ms`, `tts_ms` (time until synthesis ended), `tts_audio_ms` (audio delivered) and, when dropped, `tts_reason`: `budget_exceeded`, `stalled`, `error`, `host_unavailable`, `circuit_open`, `queue_overflow`, `queue_timeout`, `out_of_range`, `left`, `superseded`, `skipped` or `not_delivered`.

```bash
python3 - <<'EOF'
import glob, json, math
rows = [json.loads(l) for f in glob.glob("/var/lib/aethervale/ai-npc-logs/*.jsonl") for l in open(f)]
t = sorted(r["total_ms"] for r in rows)
print("replies", len(t), "p95 ms", t[math.ceil(0.95 * len(t)) - 1],
      "fallback rate", sum(r["fell_back"] for r in rows) / len(rows))
v = [r for r in rows if r["tts_result"] != "disabled"]
if v:
    print("tts drop rate", sum(r["tts_result"] == "dropped" for r in v) / len(v))
EOF
```

## Testing without a model

```bash
python3 scripts/fake_ai_npc.py --port 18080 --mode canned
curl -X POST http://127.0.0.1:18080/mode/timeout   # canned|grant|hang|timeout|junk|error
curl -X POST http://127.0.0.1:18080/tts-mode/stall # canned|slow|error|oversize|stall|silent|malformed|bigframe
```

The same process serves fake TTS. Point `AETHERVALE_AI_NPC_TTS_URL` at it and set `AETHERVALE_AI_NPC_TTS_CODEC=pcm16`. `--tts-seconds` and `--tts-delay` adjust length and delay.

The strict 10 s tick checks during voice are manual, because a hard 100 ms limit on wall-clock gaps can fail on busy shared CI runners:

```bash
cargo build --manifest-path server/Cargo.toml
python3 scripts/qa_ai_npc_tick.py --voice
cargo test --manifest-path server/Cargo.toml --test npc_voice_e2e -- --ignored --nocapture
```
