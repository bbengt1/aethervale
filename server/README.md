# Aethervale Server (`aethervale-server`)

Authoritative Linux game server for Aethervale written in Rust, implementing the locked
[v0.1 protocol](../protocol/messages.md) and [ADR-0001](../docs/ADR-0001-horizontal-scaling.md)
module boundaries (`protocol`, `gateway`, `session`, `zone`).

## Local Development

```bash
cd server
cargo run -- --bind 0.0.0.0:7777
```

Configuration flags / environment variables:

| Flag | Env Var | Default | Description |
| --- | --- | --- | --- |
| `--bind` | `AETHERVALE_BIND` | `0.0.0.0:7777` | TCP listen address |
| `--max-players` | `AETHERVALE_MAX_PLAYERS` | `100` | Starter zone player cap |
| `--idle-timeout-ms` | `AETHERVALE_IDLE_TIMEOUT_MS` | `5000` | Idle disconnect timeout (ms) |
| `--handshake-timeout-ms` | `AETHERVALE_HANDSHAKE_TIMEOUT_MS` | `5000` | `Hello` handshake timeout (ms) |
| `--ai-npc-enabled` | `AETHERVALE_AI_NPC_ENABLED` | `false` | AI NPC pilot; all options in [AI-NPC-RUNBOOK](../docs/AI-NPC-RUNBOOK.md) |
| `--ai-npc-tts-enabled` | `AETHERVALE_AI_NPC_TTS_ENABLED` | `false` | Spoken voice for the AI NPC; needs the AI NPC enabled |
| — | `RUST_LOG` | `info` | Structured log filter (`tracing`) |

Run quality checks locally:

```bash
cargo fmt --check
cargo clippy --all-targets -- -D warnings
cargo test
```

## Ubuntu Server Deployment

### Option A: Docker (`deploy/Containerfile`)

```bash
cd server
# Run from the repository root:
docker build -f server/deploy/Containerfile -t aethervale-server:0.2.0 .
docker run --rm -p 7777:7777 aethervale-server:0.1.0
```

### Option B: Native binary + `systemd` (`deploy/aethervale-server.service`)

```bash
cd server
cargo build --release --locked
sudo useradd --system --no-create-home --shell /usr/sbin/nologin aethervale
sudo install -m 0755 target/release/aethervale-server /usr/local/bin/aethervale-server
sudo install -m 0644 deploy/aethervale-server.service /etc/systemd/system/aethervale-server.service
sudo systemctl daemon-reload
sudo systemctl enable --now aethervale-server
sudo ufw allow 7777/tcp
```

Override defaults on Ubuntu by creating `/etc/default/aethervale-server`.
