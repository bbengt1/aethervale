# Aethervale Client (Godot 4)

The Aethervale game client, built with **Godot 4.8+** and **GDScript**. The first target is
**M-series macOS**; Godot also exports to Windows and Linux.

## Status

Milestone 1 vertical slice implemented against locked Protocol v0.1 ([../protocol/messages.md](../protocol/messages.md)):
- Connect & login screen (`Host`, `Port`, display name validation, `Hello`/`Login` handshake, `LoginReject` retry)
- Starter 3D zone (`zone_id = 1`, 200 m × 200 m meadow, central plaza, north obelisk, trees, boundary pillars)
- WoW-style third-person camera & movement (`W/S`, `A/D` turn or strafe with RMB, `Q/E` strafe, LMB/RMB orbit & LMB+RMB run, wheel zoom, `/` walk toggle)
- Fixed 20 Hz `MoveInput` streaming with local prediction & server snapshot reconciliation
- Remote player spawning, nameplates, and 100 ms buffered snapshot interpolation
- Zone chat UI (`[Name]: message`), RTT/status HUD, and 1.5 s `Ping`/`Pong` keep-alive

## Renderer

The project uses the **Forward+** renderer, which runs on Apple Silicon via Metal. If a machine
cannot run Forward+, switch to the **Compatibility** (OpenGL) renderer in
*Project Settings → Rendering → Renderer*, or launch with `--rendering-method gl_compatibility`.

## Opening & running on macOS

1. Install Godot 4.8 or newer: https://godotengine.org/download (or `brew install --cask godot`).
2. In the Project Manager choose **Import** and select this folder's `project.godot`.
3. Press **Play (F5)**, enter your server host/port (default `127.0.0.1:7777`) and a display name, and click **Enter Aethervale**.

## Headless import & unit tests (CI / Linux)

```bash
godot4 --headless --path client --import
godot4 --headless --path client --script res://tests/test_protocol.gd
```

## Protocol

Network messages implemented by the client are defined in [../protocol/messages.md](../protocol/messages.md).
