# M20 tick load check (`m20_tick_load`)

Opt-in deployment gate for #227, #233, and later server deployments (part of #223). Run it only on a separate test server, while Brent isn't playing and nobody else is online. The suite refuses port `7777` and requires an explicit `--addr`. It is not part of `--suite all`.

Twenty fresh warriors complete the training quest during setup. Then 16 play in Zone 1 and 4 in Zone 2 for `--duration-secs` (default 120). They fight and loot mobs, harvest, craft, and buy from and sell to vendors. Four Zone 2 players cooperate against the stronger mobs there. Setup and logout are excluded from the measured tick window.

Four Zone 1 players (players 13–16, two pairs) are dedicated to trade and mail next to the Zone 1 mailbox. The other 16 players continue the existing movement, combat, harvesting, crafting and vendor load. Each pair completes a trade in which both players offer gold and, if they have one, a potion, and both confirm. Every 3 seconds after an operation the pair starts another. On alternating opportunities the pair sends mail with gold and a potion to its partner, who lists, reads and claims it. Each sender sends at most 8 mails per run, at least 70 seconds apart, so the mail rate limits are not reached. The gate fails if any pair has no successful trade or is missing a successful mail send, list, read or claim, or if any of the four players did not offer and confirm a trade. Any server error during these operations, including a rate-limit rejection, fails the gate.


## Load bot errors and timeouts

If a load bot receives an unexpected server `Error`, it stops immediately, including during setup, walking, combat and trade/mail barriers. The failure names the player, the error code and text, and the step the bot was on. Its trade/mail partner is also told that it failed.

Only these contention errors are expected and allow the bot to continue: `loot_not_found`, `object_unavailable`, `invalid_target` with `target NPC is dead`, and `out_of_range` with a message starting `target is out of range`. The only additional exemption is the first `economy_conflict` whose top-level `request_id` matches one of this bot's in-flight inventory actions: `LootPickup`, `ItemEquip`, `ItemUnequip`, `ItemUse`, `ItemDrop`, `WorldObjectInteract`, `CraftRequest` or `QuestTurnIn`. The bot resends that same command once after 250 ms. A missing or mismatched ID, a second conflict, and other unexpected errors remain fatal.

Trade and mail operations still reject any other received error.

Every in-world load bot sends a background `Ping` after one second without sending a frame (checked every 250 ms), including while waiting for its trade/mail partner. This keeps the connection active under the gate's 5 second idle timeout without extending any wait.

Each load-bot message wait is limited to at most 30 seconds; normal action replies use 5 seconds. A timeout names the player, what the bot was waiting for, its last command, and the last message received.

## VM procedure

Run the following from an existing Aethervale git checkout on the VM. It creates two separate detached worktrees: the server at the #233 merge commit (or the commit to be deployed), and the harness from `main`. Run the harness on the same machine as the test server so it can read the server log.

Use only `127.0.0.1:7877`. Never connect the test to, restart, or stop the live server on `:7777`, and never use the live database. If port 7877 is already in use, stop and investigate.

Put the temporary database on a real disk, preferably the same filesystem type as the live database. Do not use `tmpfs`, `ramfs`, `:memory:`, or the live database. The script checks `/var/tmp`; if it is not on a real disk, change the `mktemp` path to a directory with the same naming pattern on a disk filesystem.

```bash
bash <<'RUN'
set -euo pipefail
# Run from an existing Aethervale git checkout on the VM.
# Use the #233 merge commit, or replace it with the full SHA of the deploy commit.
AV_SERVER_COMMIT=0098e28b9a2f3a235dcf2c5804e7e9b81fe922c1
AV_TEST=$(mktemp -d /var/tmp/aethervale-m20-233.XXXXXX)
df -PT "$AV_TEST"
AV_FS=$(df -PT "$AV_TEST" | awk 'NR==2 {print $2}')
case "$AV_FS" in
  tmpfs|devtmpfs|ramfs|"") echo "Choose a directory on a real disk; filesystem: $AV_FS" >&2; exit 1 ;;
esac
git fetch origin main
git worktree add --detach "$AV_TEST/server-233" "$AV_SERVER_COMMIT"
git worktree add --detach "$AV_TEST/harness-main" origin/main
git -C "$AV_TEST/server-233" rev-parse HEAD
git -C "$AV_TEST/harness-main" rev-parse HEAD

env -u CARGO_TARGET_DIR cargo build --release --locked --manifest-path "$AV_TEST/server-233/server/Cargo.toml" --bin aethervale-server
env -u CARGO_TARGET_DIR cargo build --release --locked --manifest-path "$AV_TEST/harness-main/qa/Cargo.toml" --bin aethervale-qa

if (exec 3<>/dev/tcp/127.0.0.1/7877) 2>/dev/null; then
  echo "Port 7877 is already in use; stopping." >&2
  exit 1
fi

env -i PATH="$PATH" HOME="$HOME" \
  RUST_LOG=info,aethervale_server::persistence=debug,aethervale_server::tick_timing=debug \
  "$AV_TEST/server-233/server/target/release/aethervale-server" \
  --bind 127.0.0.1:7877 \
  --db-path "$AV_TEST/aethervale-test.db" \
  --auth-rate-limit 100 \
  --respawn-scale 0.2 \
  --idle-timeout-ms 5000 \
  --ai-npc-enabled false \
  > "$AV_TEST/server.log" 2>&1 &
AV_SERVER_PID=$!
trap 'kill -TERM "$AV_SERVER_PID" 2>/dev/null || true; wait "$AV_SERVER_PID" 2>/dev/null || true' EXIT

for i in $(seq 1 30); do
  grep -q "Aethervale server ready" "$AV_TEST/server.log" && break
  kill -0 "$AV_SERVER_PID"
  sleep 1
done
grep -q "Aethervale server ready" "$AV_TEST/server.log"

set +e
"$AV_TEST/harness-main/qa/target/release/aethervale-qa" \
  --addr 127.0.0.1:7877 \
  --suite m20_tick_load \
  --duration-secs 120 \
  --server-log "$AV_TEST/server.log" \
  --require-server-ticks \
  2>&1 | tee "$AV_TEST/harness.log"
echo "harness exit code: ${PIPESTATUS[0]}"
echo "Reports saved in $AV_TEST"
RUN
```

`env -i` prevents production `AETHERVALE_*` environment variables from leaking into the test instance. `--auth-rate-limit 100` applies only to this test process and remains enabled. With the default limit of 10 per minute, the harness also works: it retries rate-limited registrations before starting the measurement. `--respawn-scale 0.2` shortens mob and harvest-node respawns so 20 players generate frequent saves; omit it to use normal respawn times. The server keeps its default production Argon2 profile.

The persistence debug logs add a total commit count. Without them, slow-commit warnings are still counted at the default `info` level.

Send back the complete summary block, the harness exit code, and the server and harness commits that were tested.

### Cleanup

The run stops the test server by its own PID when it exits. After saving or sending the reports, run this from the same original checkout, replacing the value with the printed test directory:

```bash
bash <<'CLEANUP'
set -euo pipefail
AV_TEST=/var/tmp/aethervale-m20-233.REPLACE

if [[ ! "$AV_TEST" =~ ^/(.*/)?aethervale-m20-233\.[A-Za-z0-9]{6}$ ]] || [ ! -d "$AV_TEST" ]; then
  echo "Set AV_TEST to the existing test directory printed by the run." >&2
  exit 1
fi

for wt in server-233 harness-main; do
  if [ -e "$AV_TEST/$wt" ]; then
    git worktree remove --force "$AV_TEST/$wt"
  fi
done
rm -rf -- "$AV_TEST"
CLEANUP
```

This also cleans up after a run that failed before creating both worktrees. Do not run it while the test server is still running.

## Measurement and result

### Primary: exact server busy time

Since #233, the multi-zone loop in `server/src/zone/mod.rs` (`spawn_zone_manager_with_ai`) adds the time spent in every `manager.handle_command(cmd)` to the time spent in `manager.step_tick()`. Loot, harvest, crafting, and vendor commands commit synchronously between scheduled ticks, so their time is included. Idle waiting is excluded. After each tick, the server emits one debug line and resets the accumulated time:

```text
debug!(target: "aethervale_server::tick_timing", tick = manager.tick, busy_ms = busy_ms, "server tick timing")
```

Enable it with `RUST_LOG=info,aethervale_server::persistence=debug,aethervale_server::tick_timing=debug`. The harness parses `busy_ms` and counts every tick whose busy time exceeds 50 ms.

`--require-server-ticks` is mandatory for the deploy gate. It makes the harness fail if exact server timing is missing. Confirm that the summary says `Tick measurement: server log (busy time per tick)`.

### Fallback: snapshot intervals

Only when the server tick-timing lines are absent and `--require-server-ticks` is not set, the harness falls back to estimating tick timing. It records the earliest arrival of each `WorldSnapshot` within a zone and reports intervals between snapshots. Normal 20 Hz snapshot spacing is about 50 ms, and jitter puts roughly half of healthy intervals just above 50 ms. The summary reports that raw count separately. For this fallback, an interval over 60 ms (50 ms plus 10 ms of jitter) counts as an estimated overrun. This is a delivery estimate, not the server's execution time, and a fallback result does not clear the deploy gate.

### Pass criteria

The suite passes and exits 0 only if fewer than 1% of ticks are over budget, there are no unexpected errors or disconnects, all 20 players answer a final ping, and each activity succeeded at least once. Expected races over shared mobs and resources (a target that just died or moved out of ability range, depleted harvest nodes, or loot already taken) are reported separately as contention responses. Other gameplay errors fail the run.

## Local baseline for #233

Recorded on December 30, 2026, on the local QA box, using a release build of the #233 head `4f53b1eb42403fbe6e3377b0bccd3242e159fec6` (merged as `0098e28b9a2f3a235dcf2c5804e7e9b81fe922c1`) and the release harness from `main` at `5528fd3697bfa1d4e477ba2fd1d9bc06f2f5f151`. The run used the settings above, port 7877, and a temporary database on ext4. The harness exited with 0. The only slow commit occurred at 07:29:48 CST.

```text
================ m20_tick_load summary ================
Target:                 127.0.0.1:7877
Players ready / final:  20/20 ready, 20/20 connected at end
Measured duration:      120.1 s
Tick measurement:       server log (busy time per tick)
Total ticks:            2401
Ticks over 50 ms:       0
Over-budget ticks:      0 (0.00%; limit < 1%)
Tick time ms:           p50 0.16 | p95 0.92 | p99 1.42 | max 27.25
Commits over 10 ms:     1 measured; 1 including setup and logout
All logged commits:     921 (7.7/s)
Slowest commits (>10 ms, whole run):
  26.21 ms  save_character  2026-12-30T13:29:48.830958Z
Actions:                kills 52 | loots 51 | harvests 54 | crafts 23 | vendor buys 282 | vendor sells 443
  Zone 1:               kills 41 | loots 40 | harvests 30 | crafts 17 | vendor buys 241 | vendor sells 362
  Zone 2:               kills 11 | loots 11 | harvests 24 | crafts 6 | vendor buys 41 | vendor sells 81
Player deaths:          0
Errors:                 0 client | 0 server log
Unexpected disconnects: 0
Contention responses:   0 {}
RESULT: PASS
=======================================================
```

This local result is a reference only. The VM run is still required before deployment.
