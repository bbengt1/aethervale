mod client;
mod protocol;
mod scenarios;
mod terrain;

use std::env;
use std::process::ExitCode;

fn print_usage() {
    eprintln!(
        "Usage: aethervale-qa [--addr HOST:PORT] [--suite all|smoke|movement|chat|negative|combat_negative|combat|persistence|terrain|auth|characters|character_switch|classes|combat_effects|loot_inventory|quests_vendors|m12_equipment|m14_world_expansion|m17_living_world|m18_social_crafting|m19_1_interact|m19_1_collision|timeout] [--idle-timeout-ms MS]"
    );
}

#[tokio::main]
async fn main() -> ExitCode {
    let mut addr = "127.0.0.1:7777".to_string();
    let mut suite = "all".to_string();
    let mut idle_timeout_ms: u64 = 5_000;

    let mut args = env::args().skip(1);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--addr" => {
                if let Some(v) = args.next() {
                    addr = v;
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

    println!("Running Aethervale QA suite '{suite}' against {addr}...");
    let results = scenarios::run_suite(&addr, &suite, idle_timeout_ms).await;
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
