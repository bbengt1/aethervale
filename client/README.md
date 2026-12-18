# Aethervale Client (Godot 4)

The Aethervale game client, built with **Godot 4.3+** and **GDScript**. The first target is
**M-series macOS**; Godot also exports to Windows and Linux for later.

## Status

Project stub. There is no main scene yet; Milestone 1 adds the starter 3D zone, networking,
WoW-style controls, interpolation, and chat. See [../docs/MILESTONE-1.md](../docs/MILESTONE-1.md).

## Renderer

The project uses the **Forward+** renderer, which runs on Apple Silicon via Metal. If a machine
cannot run Forward+, switch to the **Compatibility** (OpenGL) renderer in
*Project Settings → Rendering → Renderer*, or launch with `--rendering-method gl_compatibility`.

## Opening the project

1. Install Godot 4.3 or newer: https://godotengine.org/download (or `brew install --cask godot`).
2. In the Project Manager choose **Import** and select this folder's `project.godot`.

Headless import (useful in CI):

```bash
godot --headless --path client --import
```

## Protocol

Network messages the client will implement are defined in [../protocol/messages.md](../protocol/messages.md).
