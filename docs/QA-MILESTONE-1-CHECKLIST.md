# Milestone 1 — Two-Mac Manual QA Checklist

Mapped 1:1 to the 10 acceptance criteria in [MILESTONE-1.md](MILESTONE-1.md) and locked
[protocol/messages.md](../protocol/messages.md).

## Test Setup

- **Server:** `aethervale-server` running on Ubuntu 24.04 (via manual n8n deploy or local Linux host), default port `7777`.
- **Client A & Client B:** Two Godot 4.8 clients on M-series macOS on the same LAN.
- **Automated harness:** `cd qa && cargo run -- --addr <server-ip>:7777 --suite all` passes before manual testing.

## Acceptance Criteria Checklist

- [ ] **AC #1 — Server startup & logging:** Start `aethervale-server` on Ubuntu (default port `7777` and custom `--port`/`AETHERVALE_PORT`). Confirm startup log, listening socket, and connection/disconnect log lines.
- [ ] **AC #2 — Two-Mac connect & spawn:** Connect Client A (`Brent`) and Client B (`Stacey`) from two M-series Macs. Confirm both spawn on the starter zone ground plane (`y = 0.0`, within `2.0 m` of origin) and see each other's avatar and nameplate.
- [ ] **AC #3 — WoW-style controls & authoritative speed:** On both Macs verify:
  - `W`/`S` forward (`7.0 m/s` run, `2.5 m/s` walk) and backpedal (`4.5 m/s` run, `2.5 m/s` walk)
  - `A`/`D` turn or strafe, diagonal movement normalized
  - Right-mouse-drag camera orbit, left+right mouse run forward, scroll wheel zoom
  - Releasing movement keys stops immediately (no ghost-running)
- [ ] **AC #4 — Smooth remote interpolation:** Walk and run in circles/strafe on Client A while watching on Client B (and vice versa). Confirm smooth motion (~100 ms interpolation buffer) with no visible stutter or snapping on LAN.
- [ ] **AC #5 — Speed & zone bounds enforcement:** Walk/run to all four edges of the starter zone (`x = ±100`, `z = ±100`). Confirm the server clamps position cleanly at the boundary without crashing or disconnecting; confirm automated speed-hack flood test passes.
- [ ] **AC #6 — Zone chat (<250 ms on LAN):** Send chat from Client A and Client B. Confirm `[Name]: message` appears on both screens within ~250 ms. Verify >256-char input and spam (>5 msgs / 5 s) are rejected gracefully without disconnecting.
- [ ] **AC #7 — Disconnect & network drop despawn (~5 s):**
  - Clean quit on Client B → Client A sees Client B despawn immediately (`reason: "disconnected"`).
  - Hard network drop (toggle Wi-Fi off on Client B) → Client A sees Client B despawn within ~5 s (`reason: "timeout"`).
- [ ] **AC #8 — Malformed frames & bad protocol version:** Run `cargo run -- --addr <server-ip>:7777 --suite negative` while Client A is connected. Confirm all negative cases pass and Client A stays connected with zero server crashes or panics.
- [ ] **AC #9 — Automated tests & headless client:** `cd server && cargo test` and `cd qa && cargo test` pass, and live `aethervale-qa --suite all` passes against `aethervale-server`.
- [ ] **AC #10 — CI green on `main`:** Every GitHub Actions check is green on `main` before declaring Milestone 1 complete.
