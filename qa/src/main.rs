mod client;
mod epoch_filter;
mod load_diagnostics;
mod protocol;
mod scenarios;
mod terrain;

use std::env;
use std::process::ExitCode;

fn print_usage() {
    eprintln!(
        "Usage: aethervale-qa [--addr HOST:PORT] [--suite all|smoke|movement|chat|negative|combat_negative|combat|persistence|terrain|auth|characters|character_switch|classes|combat_effects|loot_inventory|quests_vendors|m12_equipment|m14_world_expansion|m17_living_world|m18_social_crafting|m19_1_interact|m19_1_collision|kingsmarket_reach|m20_relog_race|m20_221_borders|m20_tick_load|m20_v12|timeout] [--smoke-fixed-accounts (requires env AETHERVALE_SMOKE_PASSWORD)] [--idle-timeout-ms MS] [--duration-secs SECS] [--server-log PATH] [--require-server-ticks] [--server-bin PATH]"
    );
}

#[tokio::main]
async fn main() -> ExitCode {
    let mut addr = "127.0.0.1:7777".to_string();
    let mut suite = "all".to_string();
    let mut idle_timeout_ms: u64 = 5_000;
    let mut explicit_addr = false;
    let mut duration_secs: Option<u64> = None;
    let mut server_log: Option<std::path::PathBuf> = None;
    let mut require_server_ticks = false;
    let mut smoke_fixed_accounts = false;

    let mut args = env::args().skip(1);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--addr" => {
                if let Some(v) = args.next() {
                    addr = v;
                    explicit_addr = true;
                } else {
                    eprintln!("--addr requires a value");
                    print_usage();
                    return ExitCode::from(2);
                }
            }
            "--suite" => {
                if let Some(v) = args.next() {
                    suite = v;
                } else {
                    eprintln!("--suite requires a value");
                    print_usage();
                    return ExitCode::from(2);
                }
            }
            "--server-bin" => {
                // Read by the m20_relog_race suite, which starts its own server.
                if args.next().is_none() {
                    eprintln!("--server-bin requires a path");
                    print_usage();
                    return ExitCode::from(2);
                }
            }
            "--idle-timeout-ms" => {
                if let Some(v) = args.next() {
                    match v.parse::<u64>() {
                        Ok(ms) => idle_timeout_ms = ms,
                        Err(_) => {
                            eprintln!("invalid --idle-timeout-ms: {v}");
                            return ExitCode::from(2);
                        }
                    }
                } else {
                    eprintln!("--idle-timeout-ms requires a value");
                    print_usage();
                    return ExitCode::from(2);
                }
            }
            "--duration-secs" => match args.next().and_then(|v| v.parse::<u64>().ok()) {
                Some(v) if (1..=86_400).contains(&v) => duration_secs = Some(v),
                _ => {
                    eprintln!("--duration-secs requires an integer between 1 and 86400");
                    return ExitCode::from(2);
                }
            },
            "--server-log" => {
                if let Some(v) = args.next() {
                    server_log = Some(std::path::PathBuf::from(v));
                } else {
                    eprintln!("--server-log requires a path");
                    return ExitCode::from(2);
                }
            }
            "--require-server-ticks" => require_server_ticks = true,
            "--smoke-fixed-accounts" => smoke_fixed_accounts = true,
            "-h" | "--help" => {
                print_usage();
                return ExitCode::SUCCESS;
            }
            other => {
                eprintln!("unknown argument: {other}");
                print_usage();
                return ExitCode::from(2);
            }
        }
    }

    if smoke_fixed_accounts {
        if suite != "smoke" {
            eprintln!("--smoke-fixed-accounts requires --suite smoke");
            return ExitCode::from(2);
        }
        if let Err(error) = scenarios::enable_fixed_smoke_accounts() {
            eprintln!("{error}");
            return ExitCode::from(2);
        }
    }

    let load_options = duration_secs.is_some() || server_log.is_some() || require_server_ticks;
    let load = if suite == "m20_tick_load" {
        if !explicit_addr {
            eprintln!(
                "--suite m20_tick_load requires an explicit --addr for a separate test server"
            );
            return ExitCode::from(2);
        }
        let Some(server_log) = server_log else {
            eprintln!("--suite m20_tick_load requires --server-log PATH");
            return ExitCode::from(2);
        };
        Some(scenarios::m20_tick_load::Options {
            duration_secs: duration_secs.unwrap_or(120),
            server_log,
            require_server_ticks,
        })
    } else {
        if load_options {
            eprintln!(
                "--duration-secs, --server-log and --require-server-ticks require --suite m20_tick_load"
            );
            return ExitCode::from(2);
        }
        None
    };

    println!("Running Aethervale QA suite '{suite}' against {addr}...");
    let results = if let Some(options) = load {
        let t = std::time::Instant::now();
        let outcome = scenarios::m20_tick_load::run(&addr, options).await;
        vec![scenarios::ScenarioResult {
            name: "m20_tick_load",
            outcome,
            elapsed: t.elapsed(),
        }]
    } else {
        scenarios::run_suite(&addr, &suite, idle_timeout_ms).await
    };
    if results.is_empty() {
        eprintln!("No scenarios matched suite '{suite}'");
        print_usage();
        return ExitCode::from(2);
    }

    let mut failed = 0usize;
    for r in &results {
        match &r.outcome {
            Ok(()) => println!("  [PASS] {} ({:?})", r.name, r.elapsed),
            Err(err) => {
                failed += 1;
                eprintln!("  [FAIL] {} ({:?}): {}", r.name, r.elapsed, err);
            }
        }
    }

    println!(
        "\nSummary: {}/{} passed",
        results.len() - failed,
        results.len()
    );
    if failed == 0 {
        ExitCode::SUCCESS
    } else {
        ExitCode::FAILURE
    }
}
