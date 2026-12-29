//! Scripted Lyra lines used whenever the model cannot answer.

use super::prompt::PlayerSnapshot;
use super::sanitize::cap_at_sentence;
use super::FallbackReason;
use crate::protocol::QuestStatus;

const GREETINGS: &[&str] = &[
    "Well met, traveler. Keep your wits about you in these woods.",
    "The Hollow is restless today. Stay close to the sanctuary if you tire.",
    "If you need supplies, Bram keeps his stall just across the sanctuary.",
    "I have one eye on the treeline. Speak with me again in a little while.",
];

const BUSY: &[&str] = &[
    "One moment, traveler. I can only follow one voice at a time.",
    "Patience. Let me listen to the woods a moment.",
];

/// Picks a scripted line. `seed` rotates through the choices.
pub fn fallback_line(
    reason: FallbackReason,
    player: &PlayerSnapshot,
    seed: u64,
    max_chars: usize,
) -> String {
    let i = seed as usize;
    let line = match reason {
        FallbackReason::RateLimited | FallbackReason::InFlight => BUSY[i % BUSY.len()].to_string(),
        FallbackReason::InputTooLong => {
            "Fewer words, traveler. The woods do not wait for long speeches.".to_string()
        }
        _ => {
            let mut lines: Vec<String> = Vec::new();
            for q in &player.quests {
                match q.status {
                    QuestStatus::Ready => lines.push(format!(
                        "You have done what \"{}\" asked. Speak with me and turn it in.",
                        q.title
                    )),
                    QuestStatus::InProgress => lines.push(format!(
                        "\"{}\" still waits on you: {} of {} so far.",
                        q.title, q.progress, q.required
                    )),
                    QuestStatus::Available => lines.push(format!(
                        "I have need of help with \"{}\". Look over my tasks when you are ready.",
                        q.title
                    )),
                    QuestStatus::Completed => {}
                }
            }
            if lines.is_empty() && !player.quests.is_empty() {
                lines.push("Ashenwood owes you a debt, friend. Rest while you can.".into());
            }
            lines.extend(GREETINGS.iter().map(|g| g.to_string()));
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
