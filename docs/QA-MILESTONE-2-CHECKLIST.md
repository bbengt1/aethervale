# Milestone 2 — Two-Mac Manual QA Checklist

Mapped 1:1 to the 10 acceptance criteria in [MILESTONE-2.md](MILESTONE-2.md) and locked
[protocol/messages.md](../protocol/messages.md) v0.2 (`protocol_version = 2`).

## Test Setup

- **Server:** `aethervale-server` (v0.2) running on Ubuntu 24.04 with persistent SQLite (`AETHERVALE_DB_PATH=/data/aethervale.db`), default port `7777`.
- **Client A & Client B:** Two Godot 4.8 clients on M-series macOS on the same LAN.
- **Automated harness:** `cd qa && cargo run -- --addr <server-ip>:7777 --suite all` passes (10/10 scenarios) before manual testing.

## Acceptance Criteria Checklist

- [ ] **AC #1 — Protocol v0.2 boot & starter NPC roster:** Confirm server boots on `protocol_version = 2`, spawns 1 Training Dummy (`(8,0,-8)`), 3 Timber Wolves, and 2 Wild Boars, and rejects `protocol_version = 1` clients with `HelloReject { supported_version: 2 }`.
- [ ] **AC #2 — Targeting & unit frames:** Click an NPC or press `Tab` to cycle nearby NPCs; press `Esc` (or click empty ground) to clear. Confirm target ring appears and Target Unit Frame shows live name, level, and HP bar.
- [ ] **AC #3 — Action bar abilities & server validation:** Cast `1` (`melee_strike`, 3.5 m, 1.5 s CD), `2` (`arcane_bolt`, 20 m, 2.5 s CD), and `3` (`mend`, self-heal, 6 s CD). Verify cooldown overlays match server cooldowns, out-of-range/on-cooldown/PvP casts are rejected cleanly without disconnecting, and Training Dummy clamps at `1 HP` and regens to full 5 s after last hit.
- [ ] **AC #4 — Hostile NPC AI, leash, kill & respawn:** Walk within 10 m of a Timber Wolf or Wild Boar and confirm it aggros, chases, and deals melee damage. Kite it > 25 m from home and verify it leashes back at 7 m/s and resets to full HP. Kill it and confirm it stays visible in `dead` state until its respawn timer expires, then respawns at home at full HP.
- [ ] **AC #5 — XP & Level-Up:** Kill 3 Timber Wolves (105 XP) or 2 Wild Boars (100 XP). Confirm XP bar updates on each kill and hitting 100 XP levels the character to Level 2 (`max_hp` rises to 120, healed to full, excess XP carried over toward 200).
- [ ] **AC #6 — Player death & respawn:** Let hostile NPCs drop Client A to `0 HP`. Confirm Client A enters `dead` state (movement and abilities blocked) and automatically respawns at `(0, 0, 0)` with full HP after 5 s.
- [ ] **AC #7 — Live combat feedback on both clients:** Fight an NPC on Client A while watching from Client B. Confirm floating combat numbers, HP bars, death, and respawn reflect live on both Macs.
- [ ] **AC #8 — SQLite persistence across reconnect & server restart:** Move Client A away from origin and gain XP/level. Quit Client A, restart `aethervale-server` on Ubuntu, and log back in with the same character name (including different casing). Confirm saved position, level, XP, and HP are restored.
- [ ] **AC #9 — Automated QA suite in CI:** `aethervale-qa --suite all` (including `combat`, `combat_negative`, and `persistence`) passes in GitHub Actions `End-to-end server + QA suite`.
- [ ] **AC #10 — CI green on `main`:** All 4 GitHub Actions jobs (`Rust server`, `Rust QA harness`, `End-to-end server + QA suite`, `Godot client`) are green on `main`.
