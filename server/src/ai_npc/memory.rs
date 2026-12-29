//! Bounded in-process conversation memory (ADR-0021 §6). Never persisted.

use super::prompt::truncate_chars;
use std::collections::{HashMap, VecDeque};
use std::time::{Duration, Instant};

pub const MAX_TURNS: usize = 3;
pub const MAX_STORED_REPLY_CHARS: usize = 240;
pub const IDLE_EXPIRY: Duration = Duration::from_secs(600);
pub const MAX_PLAYERS: usize = 200;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Turn {
    pub question: String,
    pub reply: String,
}

struct Conversation {
    turns: VecDeque<Turn>,
    last_used: Instant,
}

#[derive(Default)]
pub struct ConversationMemory {
    map: HashMap<u64, Conversation>,
}

impl ConversationMemory {
    pub fn len(&self) -> usize {
        self.map.len()
    }

    pub fn is_empty(&self) -> bool {
        self.map.is_empty()
    }

    pub fn expire(&mut self, now: Instant) {
        self.map
            .retain(|_, c| now.saturating_duration_since(c.last_used) < IDLE_EXPIRY);
    }

    pub fn forget(&mut self, key: u64) {
        self.map.remove(&key);
    }

    pub fn recent(&mut self, key: u64, now: Instant) -> Vec<Turn> {
        self.expire(now);
        match self.map.get_mut(&key) {
            Some(c) => {
                c.last_used = now;
                c.turns.iter().cloned().collect()
            }
            None => Vec::new(),
        }
    }

    pub fn record(&mut self, key: u64, question: &str, reply: &str, now: Instant) {
        if !self.map.contains_key(&key) && self.map.len() >= MAX_PLAYERS {
            self.expire(now);
            if self.map.len() >= MAX_PLAYERS {
                if let Some(oldest) = self
                    .map
                    .iter()
                    .min_by_key(|(_, c)| c.last_used)
                    .map(|(k, _)| *k)
                {
                    self.map.remove(&oldest);
                }
            }
        }
        let c = self.map.entry(key).or_insert_with(|| Conversation {
            turns: VecDeque::new(),
            last_used: now,
        });
        c.last_used = now;
        c.turns.push_back(Turn {
            question: question.to_string(),
            reply: truncate_chars(reply, MAX_STORED_REPLY_CHARS),
        });
        while c.turns.len() > MAX_TURNS {
            c.turns.pop_front();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn keeps_three_truncated_turns_and_expires() {
        let mut m = ConversationMemory::default();
        let t = Instant::now();
        for i in 0..5 {
            m.record(1, &i.to_string(), &"x".repeat(300), t);
        }
        let r = m.recent(1, t);
        assert_eq!(r.len(), 3);
        assert_eq!(r[0].question, "2");
        assert_eq!(r[0].reply.len(), 240);
        assert!(m.recent(2, t).is_empty());
        assert!(m.recent(1, t + IDLE_EXPIRY).is_empty());
    }

    #[test]
    fn evicts_least_recently_used() {
        let mut m = ConversationMemory::default();
        let t = Instant::now();
        for i in 0..MAX_PLAYERS as u64 {
            m.record(i, "q", "r", t + Duration::from_millis(i));
        }
        let later = t + Duration::from_secs(1);
        m.recent(0, later);
        m.record(999, "q", "r", later);
        assert_eq!(m.len(), MAX_PLAYERS);
        assert!(!m.recent(0, later).is_empty());
        assert!(m.recent(1, later).is_empty());
        m.forget(0);
        assert!(m.recent(0, later).is_empty());
    }
}
