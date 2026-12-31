# Aethervale QA Harness (`aethervale-qa`)

Black-box headless multi-client test harness for Milestones 1–4 (`protocol/messages.md` v0.3, `protocol_version = 4`, accounts & character ownership, plus shared Zone 1 terrain elevation parity via `protocol/terrain/zone_1.json`).

## Running unit tests (no live server required)

```bash
cd qa
cargo test
```

## Running the live verification suite

Start `aethervale-server` locally (for fast E2E runs on `127.0.0.1`, pass `--argon2-profile fast` and an appropriate `--auth-rate-limit`), then run:

```bash
cd qa
cargo run -- --addr 127.0.0.1:7777 --suite all
```

Available `--suite` values:
- `all` (default) — runs all 16 scenarios below
- `smoke` — v0.3 handshake/auth/character/ping + two-client spawn, movement, chat (<250 ms), clean despawn (<5 s)
- `movement` — anti-speed-hack flood, no ghost-running, zone bounds, stale `seq`, invalid `MoveInput`
- `chat` — bad channel, whitespace-only, >256 char rejection, 5/5 s rate limit, character name validation & case-insensitive uniqueness
- `negative` — legacy `protocol_version = 1` & `2` + unknown version rejection (`HelloReject { supported_version: 3 }`), 0-length frame, >64 KiB frame, malformed JSON, invalid UTF-8, state-machine violations (`Connected` / `Handshaked`), post-attack liveness
- `combat_negative` — `unknown_ability`, `invalid_target` (bogus ID, PvP, self-damage), `out_of_range` (`melee_strike` & `arcane_bolt`), and `on_cooldown`
- `combat` — deterministic 6-NPC starter roster verification, `TargetSelect`, `arcane_bolt`/`melee_strike`/`mend` cooldowns & `CombatEvent`s, killing 3 Timber Wolves (dead NPC state in `WorldSnapshot`, XP, Level 2 `ProgressionUpdate`), and target clear
- `persistence` — move to a distinct location, clean disconnect, reconnect with the same account & character, verify saved position & stats restored from SQLite
- `terrain` — authoritative `Position.y` within `0.01 m` of `protocol/terrain/zone_1.json` for all 6 spawned NPCs, live `WorldSnapshot`s, player movement across hills and the sunken pond basin, and persisted `pos_y` across reconnect
- `auth` — `AuthRegister` / `AuthLogin` / `AuthLogout`, `invalid_email`, `weak_password`, `email_taken` (case-insensitive), non-enumerating `invalid_credentials`, single active session (`account_already_logged_in`), and `Authenticated`-state gameplay rejection
- `characters` — character CRUD, `invalid_appearance` (>5), 5-character per-account cap (`max_characters_reached`), cross-account IDOR isolation (`delete` and `enter_world` return `not_found`), and slot freeing after `CharacterDelete`
- `character_switch` — `ReturnToCharacterSelect` + `Despawn("returned_to_character_select")` to observers, `appearance` replication on `LoginOk` and `Spawn`, same-connection character switching, and independent per-character position persistence
- `timeout` — silent client idle-timeout `Despawn("timeout")` (pass `--idle-timeout-ms` if server uses a non-default value)

## Running in Docker (Ubuntu 24.04)

`qa/Containerfile` builds `aethervale-qa` in a multi-stage Ubuntu 24.04 image from the repo root `.` (so `protocol/terrain/zone_1.json` is available at compile time), requiring no Rust toolchain on the host.

```bash
# from the repo root
docker build -f qa/Containerfile -t aethervale-qa:latest .
# host networking lets the container reach a server bound on the same host
docker run --rm --network host -e AETHERVALE_SMOKE_PASSWORD aethervale-qa:latest --suite smoke --smoke-fixed-accounts --addr 127.0.0.1:7777
```

The default command is `--suite smoke --smoke-fixed-accounts --addr 127.0.0.1:7777`. The container exits non-zero if any scenario fails. Its default command requires `AETHERVALE_SMOKE_PASSWORD`; `-e AETHERVALE_SMOKE_PASSWORD` forwards the variable from the caller's environment without putting its value on the command line. The password is never baked into the image.

### Post-deploy smoke accounts

Always use fixed accounts when running smoke tests against the live server. Provide `AETHERVALE_SMOKE_PASSWORD` in the environment; n8n supplies it as a secret, and it must never be committed:

```bash
aethervale-qa --addr 127.0.0.1:7777 --suite smoke --smoke-fixed-accounts
```

The flag is valid only with `--suite smoke`. It logs in as `QaSmoke_Ping`, `QaSmoke_A` and `QaSmoke_B`, registering each account only when it is missing, and reuses or recreates one same-named character per account. Later deploys, including runs after a failed scenario, reuse these rows instead of adding more. The protocol can delete characters (which leaves tombstones) but cannot delete accounts, so these three accounts intentionally remain. Without the flag, the binary generates unique account names for disposable test servers. Do not run concurrent fixed-account smoke tests against the same server.

With `--smoke-fixed-accounts`, the password is required from `AETHERVALE_SMOKE_PASSWORD` (8–128 characters, per the server's password rules). Use the same strong password on every deploy. If the variable is unset or empty, the binary exits with code 2 before connecting. The value is never printed or logged. Runs without the flag continue to use the existing disposable-account password for local and CI tests.

### Milestone 5 Suites (`protocol_version = 4`)

- `--suite classes`: `classes_creation_validation_and_resources` — `invalid_class` rejection, Warrior/Mage/Cleric `LoginOk` & `Spawn` stat/resource curves, cross-class `unknown_ability`, Warrior Rage build/spend, and 1.0 s GCD enforcement.
- `--suite combat_effects`: `combat_effects_aoe_root_dot_and_coop_heal` — Warrior `shield_wall` buff in `WorldSnapshot.effects`, Mage `frost_nova` AoE + `"frozen"` root, Cleric `holy_burn` `dot_tick`s, `flash_heal` >20 m `out_of_range` + in-range ally heal, and `blessing_of_light` `hot_tick`s.

### Milestone 19.1 Suite

- `--suite m19_1_collision`: walks and runs into every collider in Zone 1, Zone 2 and Zone 3 (774 colliders), checking for inside-shape hits and pass-throughs. Also part of `--suite all`; adds about 4–5 minutes.
- `--suite m19_1_interact`: `m19_1_interact_range_boundary` — NPC requests 0.1 m outside the 5.0 m interact range get `out_of_range` and 0.1 m inside are accepted, in Zone 1 and Zone 2. `m19_1_cross_zone_interact_rejected` (also in `negative`) — spoofed requests for an NPC in the other zone get `invalid_target`, in both directions. See `docs/qa/m19_1_acceptance.md`.

### Milestone 20 Suites

- `--suite kingsmarket_reach`: eight parallel headless clients travel to Kingsmarket, verify that each NPC cannot be reached from outside the door, then walk through each building doorway and interact with the seven vendors and the auctioneer. Three more parallel clients walk to the mailboxes in Zones 1, 2 and 3 and list mail. Also part of `--suite all` and the CI end-to-end job; takes under a minute.
- `--suite m20_relog_race`: runs six Kingsmarket characters concurrently, each reconnecting 100 times by abruptly resetting its socket after vendor trades, movement and an item drop. Every cycle drops an item before disconnecting, and 40 cycles per character send a buy or sell without waiting for a response. Checks gold, bag, limited stock and position after every reconnect and after restarting the server. Only `character_saving` is retried, up to five times, waiting `retry_after_ms` between attempts. Reports retry counts and the longest reconnect.
  - The suite starts its own isolated server on a random local port with a temporary SQLite database, so it ignores `--addr`.
  - Build the server first. Select its binary with `--server-bin PATH` (or `AETHERVALE_SERVER_BIN`). By default the harness looks next to its own executable and in the repository's `server/target` directories.
  - Also part of `--suite all`, in the same strict mode. Account-login rejections, including `account_already_logged_in`, fail immediately and are never retried.

```bash
cargo build --manifest-path server/Cargo.toml
cargo run --manifest-path qa/Cargo.toml -- --suite m20_relog_race --server-bin server/target/debug/aethervale-server
```

### M20 opt-in tick load check

- `--suite m20_tick_load --addr HOST:PORT --server-log PATH [--duration-secs 120] [--require-server-ticks]`: 20 fresh players fight, loot, harvest, craft and trade on a separate test server. Not part of `--suite all`. See [`docs/qa/m20_tick_load.md`](../docs/qa/m20_tick_load.md).
