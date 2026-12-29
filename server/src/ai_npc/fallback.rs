//! Scripted Lyra lines used whenever the model cannot answer. The lines live
//! in `server/lore/lyra_scripted_lines.json`, which the TTS sidecar also reads.

use super::prompt::PlayerSnapshot;
use super::sanitize::cap_at_sentence;
use super::FallbackReason;
use crate::protocol::QuestStatus;
use serde::Deserialize;
use std::sync::OnceLock;

const SOURCE: &str = include_str!("../../lore/lyra_scripted_lines.json");

#[derive(Deserialize)]
struct Lines {
    greetings: Vec<String>,
    /// Text-only lines for per-player limits.
    busy: Vec<String>,
    too_long: String,
    all_done: String,
    quest_ready: String,
    quest_in_progress: String,
    quest_available: String,
    /// Lets the sidecar expand the quest templates.
    #[cfg_attr(not(test), allow(dead_code))]
    quests: Vec<QuestLines>,
}

#[derive(Deserialize)]
#[cfg_attr(not(test), allow(dead_code))]
struct QuestLines {
    title: String,
    required: u32,
}

fn script() -> &'static Lines {
    static LINES: OnceLock<Lines> = OnceLock::new();
    LINES.get_or_init(|| serde_json::from_str(SOURCE).expect("valid lyra_scripted_lines.json"))
}

/// Picks a scripted line. `seed` rotates through the choices.
pub fn fallback_line(
    reason: FallbackReason,
    player: &PlayerSnapshot,
    seed: u64,
    max_chars: usize,
) -> String {
    let i = seed as usize;
    let s = script();
    let line = match reason {
        FallbackReason::RateLimited | FallbackReason::InFlight => s.busy[i % s.busy.len()].clone(),
        FallbackReason::InputTooLong => s.too_long.clone(),
        _ => {
            let mut lines: Vec<String> = Vec::new();
            for q in &player.quests {
                let template = match q.status {
                    QuestStatus::Ready => &s.quest_ready,
                    QuestStatus::InProgress => &s.quest_in_progress,
                    QuestStatus::Available => &s.quest_available,
                    QuestStatus::Completed => continue,
                };
                lines.push(
                    template
                        .replace("{title}", q.title)
                        .replace("{progress}", &q.progress.to_string())
                        .replace("{required}", &q.required.to_string()),
                );
            }
            if lines.is_empty() && !player.quests.is_empty() {
                lines.push(s.all_done.clone());
            }
            lines.extend(s.greetings.iter().cloned());
            lines.swap_remove(i % lines.len())
        }
    };
    cap_at_sentence(&line, max_chars)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::ai_npc::prompt::sample_player;

    #[test]
    fn shared_file_matches_quest_catalog() {
        let s = script();
        assert!(!s.greetings.is_empty() && !s.busy.is_empty());
        let listed: Vec<(&str, u32)> = s
            .quests
            .iter()
            .map(|q| (q.title.as_str(), q.required))
            .collect();
        let catalog: Vec<(&str, u32)> = sample_player()
            .quests
            .iter()
            .map(|q| (q.title, q.required))
            .collect();
        assert_eq!(listed, catalog);
    }

    #[test]
    fn lines_are_quest_aware_and_bounded() {
        let mut p = sample_player();
        p.quests[0].status = QuestStatus::InProgress;
        p.quests[0].progress = 1;
        assert!(fallback_line(FallbackReason::Disabled, &p, 0, 300).contains("1 of 3"));
        for seed in 0..10 {
            for r in [
                FallbackReason::Error,
                FallbackReason::RateLimited,
                FallbackReason::InputTooLong,
            ] {
                let l = fallback_line(r, &p, seed, 300);
                assert!(!l.is_empty() && l.chars().count() <= 300);
            }
        }
    }
}
