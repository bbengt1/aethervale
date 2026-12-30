# M20 tick load check (`m20_tick_load`)

Opt-in deployment gate for #227 (part of #223). Run only on a separate test server, while nobody is playing. The suite refuses port `7777` and requires an explicit `--addr`. It is not part of `--suite all`.

Twenty fresh warriors complete the training quest during setup. Then 16 play in Zone 1 and 4 in Zone 2 for `--duration-secs` (default 120). They fight and loot mobs, harvest, craft, and buy from and sell to vendors. Four Zone 2 players cooperate against the stronger mobs there. Setup and logout are excluded from the measured tick window.

## Run

Build the server from the #227 commit to be deployed, and the harness from the QA branch. Run the harness on the same machine as the server so it can read the server log.

Assuming separate checkouts at `/path/to/server-227` and `/path/to/qa-load`:

```bash
cargo build --release --locked --manifest-path /path/to/server-227/server/Cargo.toml --bin aethervale-server
cargo build --release --locked --manifest-path /path/to/qa-load/qa/Cargo.toml --bin aethervale-qa
```

Put the temporary database on the same persistent filesystem type as the live database, in a new directory. Do not use `:memory:` or the live database. Check with `df -h` that the chosen directory is not tmpfs.

```bash
bash <<'RUN'
AV_TEST=$(mktemp -d /var/tmp/aethervale-m20-tick-load.XXXXXX) || exit 1
env -i PATH="$PATH" HOME="$HOME" \
  RUST_LOG=info,aethervale_server::persistence=debug,aethervale_server::tick_timing=debug \
  /path/to/server-227/server/target/release/aethervale-server \
  --bind 127.0.0.1:7877 \
  --db-path "$AV_TEST/aethervale-test.db" \
  --auth-rate-limit 100 \
  --respawn-scale 0.2 \
  --idle-timeout-ms 5000 \
  --ai-npc-enabled false \
  > "$AV_TEST/server.log" 2>&1 &
AV_SERVER_PID=$!

for i in $(seq 1 30); do
  grep -q "Aethervale server ready" "$AV_TEST/server.log" && break
  sleep 1
done

/path/to/qa-load/qa/target/release/aethervale-qa \
  --addr 127.0.0.1:7877 \
  --suite m20_tick_load \
  --duration-secs 120 \
  --server-log "$AV_TEST/server.log" \
  2>&1 | tee "$AV_TEST/harness.log"
echo "harness exit code: ${PIPESTATUS[0]}"

kill -TERM "$AV_SERVER_PID"
wait "$AV_SERVER_PID"
echo "Reports saved in $AV_TEST"
RUN
```

After sending back the reports, remove only the printed test directory.

`env -i` prevents production `AETHERVALE_*` environment variables from leaking into the test instance. `--auth-rate-limit 100` applies only to this test process and remains enabled. With the default limit of 10 per minute, the harness also works: it retries rate-limited registrations before starting the measurement. `--respawn-scale 0.2` shortens mob and harvest-node respawns so 20 players generate frequent saves; omit it to use normal respawn times. The server keeps its default production Argon2 profile.

The persistence debug logs add a total commit count. Without them, slow-commit warnings are still counted at the default `info` level.

## Measurement and result

#227 exposes commit timing but no tick execution time: there is no metrics endpoint, tick-timing log, or tick-timing protocol message. The harness therefore records the earliest arrival of each `WorldSnapshot` within a zone and reports intervals between snapshots. Normal 20 Hz snapshot spacing is about 50 ms, and jitter puts roughly half of healthy intervals just above 50 ms. The summary reports that raw count separately. For the fallback gate, an interval over 60 ms (50 ms plus 10 ms of jitter) counts as an estimated overrun. This is a delivery estimate, not the server's execution time.

For an exact measurement, Server Dev can add logging to the multi-zone loop in `server/src/zone/mod.rs` (`spawn_zone_manager_with_ai`):

- Accumulate the time spent in `manager.handle_command(cmd)`, because loot, harvest, crafting and vendor commands commit synchronously between scheduled ticks.
- Time `manager.step_tick()`.
- After each step, emit one debug line per tick:
  `tracing::debug!(target: "aethervale_server::tick_timing", tick = manager.tick, busy_ms = busy.as_secs_f64() * 1000.0, "server tick timing");`
- Reset the accumulated command time after each tick.

Enable the dedicated target with `aethervale_server::tick_timing=debug` in place of `aethervale_server::zone=debug` to avoid unrelated zone debug output. If these lines are present, the harness automatically uses them and counts every tick whose busy time exceeds 50 ms. Add `--require-server-ticks` to fail if exact timing is absent.

The suite passes and exits 0 only if fewer than 1% of ticks are over budget, there are no unexpected errors or disconnects, all 20 players answer a final ping, and each activity succeeded at least once. Expected races over shared mobs and resources (a target that just died or moved out of ability range, depleted harvest nodes, or loot already taken) are reported separately as contention responses. Other gameplay errors fail the run.

Send back the complete summary block, the harness exit code, and the server commit that was tested.
