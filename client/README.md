# Aethervale Client (Godot 4.8)

Godot 4 (GDScript) client for **Aethervale**, targeting M-series macOS first while remaining cross-platform for Windows and Linux. Implements `protocol/messages.md` **v0.2** (`protocol_version = 2`).

## Running Locally

1. Install **Godot 4.8** (macOS: `brew install --cask godot` or download from [godotengine.org](https://godotengine.org/)).
2. Open `client/project.godot` in Godot 4.8 and press **F5** (or run from CLI: `godot --path client`).
3. Enter your server address (default `127.0.0.1:7777`) and a character name (`3–20` characters, `A-Z`, `0-9`, `_`, `-`).

## Controls

| Input | Action |
| --- | --- |
| `W` / `S` (or `Up` / `Down`) | Move forward / backpedal |
| `A` / `D` (or `Left` / `Right`) | Turn left / right (strafes while holding `RMB`) |
| `Q` / `E` | Strafe left / right |
| `RMB` drag | Steer character & orbit camera |
| `LMB` drag | Free camera orbit |
| `LMB` + `RMB` | Run forward |
| Mouse wheel | Camera zoom |
| `/` | Toggle Run / Walk |
| `LMB` click / `Tab` | Select target / cycle nearby NPCs |
| `Esc` | Clear target (or exit chat) |
| `1` / `2` / `3` | Melee Strike (3.5 m) / Arcane Bolt (20 m) / Mend (Self) |
| `Enter` | Focus / send Zone Chat |
| `H` | Toggle controls legend |

## Headless Unit Tests

```bash
godot4 --headless --path client --import
godot4 --headless --path client --script res://tests/test_protocol.gd
```
