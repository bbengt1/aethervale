# Aethervale QA Harness (`aethervale-qa`)

Black-box headless multi-client test harness for Milestone 1 (`protocol/messages.md` v0.1).

## Running unit tests (no live server required)

```bash
cd qa
cargo test
```

## Running the live Milestone 1 verification suite

Start `aethervale-server` locally (or on the Ubuntu server), then run:

```bash
cd qa
cargo run -- --addr 127.0.0.1:7777 --suite all
```

Available `--suite` values:
- `all` (default) — runs every scenario below
- `smoke` — handshake/login/ping + two-client spawn, movement, chat (<250 ms), clean despawn (<5 s)
- `movement` — anti-speed-hack flood, no ghost-running, zone bounds, stale `seq`, invalid `MoveInput`
- `chat` — bad channel, whitespace-only, >256 char rejection, 5/5 s rate limit, login name validation & case-insensitive uniqueness
- `negative` — unsupported protocol version, 0-length frame, >64 KiB frame, malformed JSON, invalid UTF-8, state-machine violations, post-attack liveness
- `timeout` — silent client idle-timeout `Despawn("timeout")` (pass `--idle-timeout-ms` if server uses a non-default value)

## Running in Docker (Ubuntu 24.04)

`qa/Containerfile` builds `aethervale-qa` in a multi-stage Ubuntu 24.04 image, so no Rust toolchain is needed on the host.

```bash
# from the repo root
docker build -f qa/Containerfile -t aethervale-qa:latest qa
# host networking lets the container reach a server bound on the same host
docker run --rm --network host aethervale-qa:latest --suite smoke --addr 127.0.0.1:7777
```

The default command is `--suite smoke --addr 127.0.0.1:7777`. The container exits non-zero if any scenario fails.
