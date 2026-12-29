//! Circuit breaker and per-player rate limiter (ADR-0021 §8).

use std::collections::{HashMap, VecDeque};
use std::time::{Duration, Instant};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum State {
    Closed,
    Open { until: Instant },
    HalfOpen,
}

/// Ticket identifying the breaker generation a request was admitted in.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Ticket {
    generation: u64,
    pub probe: bool,
}

#[derive(Debug)]
pub struct CircuitBreaker {
    threshold: u32,
    cooldown: Duration,
    failures: u32,
    generation: u64,
    state: State,
}

impl CircuitBreaker {
    pub fn new(threshold: u32, cooldown: Duration) -> Self {
        Self {
            threshold,
            cooldown,
            failures: 0,
            generation: 0,
            state: State::Closed,
        }
    }

    /// Whether a request could be admitted now, without consuming the probe.
    pub fn allows(&self, now: Instant) -> bool {
        match self.state {
            State::Closed => true,
            State::Open { until } => now >= until,
            State::HalfOpen => false,
        }
    }

    pub fn admit(&mut self, now: Instant) -> Option<Ticket> {
        if !self.allows(now) {
            return None;
        }
        let probe = self.state != State::Closed;
        if probe {
            self.state = State::HalfOpen;
            self.generation += 1;
        }
        Some(Ticket {
            generation: self.generation,
            probe,
        })
    }

    /// False once the breaker has tripped since this ticket was issued.
    pub fn is_current(&self, t: Ticket) -> bool {
        t.generation == self.generation
    }

    pub fn success(&mut self, t: Ticket) {
        if self.is_current(t) {
            self.failures = 0;
            self.state = State::Closed;
        }
    }

    pub fn failure(&mut self, t: Ticket, now: Instant) {
        if !self.is_current(t) {
            return;
        }
        self.failures += 1;
        if t.probe || self.failures >= self.threshold {
            self.state = State::Open {
                until: now + self.cooldown,
            };
            self.generation += 1;
            self.failures = 0;
        }
    }

    /// Releases a ticket that produced no verdict.
    pub fn abandon(&mut self, t: Ticket, now: Instant) {
        if t.probe && self.is_current(t) {
            self.state = State::Open { until: now };
            self.generation += 1;
        }
    }
}

const WINDOW: Duration = Duration::from_secs(60);

/// Per-character sliding-window limiter.
#[derive(Debug)]
pub struct RateLimiter {
    enabled: bool,
    interval: Duration,
    per_minute: usize,
    history: HashMap<i64, VecDeque<Instant>>,
}

impl RateLimiter {
    pub fn new(enabled: bool, interval: Duration, per_minute: usize) -> Self {
        Self {
            enabled,
            interval,
            per_minute,
            history: HashMap::new(),
        }
    }

    pub fn check_and_record(&mut self, key: i64, now: Instant) -> bool {
        if !self.enabled {
            return true;
        }
        let keep = WINDOW.max(self.interval);
        let fresh = |t: &Instant| now.saturating_duration_since(*t) < keep;
        if self.history.len() > 1024 {
            self.history.retain(|_, h| h.back().is_some_and(fresh));
        }
        let h = self.history.entry(key).or_default();
        while h.front().is_some_and(|t| !fresh(t)) {
            h.pop_front();
        }
        if h.back()
            .is_some_and(|t| now.saturating_duration_since(*t) < self.interval)
        {
            return false;
        }
        let in_window = h
            .iter()
            .filter(|t| now.saturating_duration_since(**t) < WINDOW)
            .count();
        if in_window >= self.per_minute {
            return false;
        }
        h.push_back(now);
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn breaker_opens_after_three_and_probes_once() {
        let cd = Duration::from_secs(30);
        let mut b = CircuitBreaker::new(3, cd);
        let t = Instant::now();
        let stale = b.admit(t).unwrap();
        for _ in 0..3 {
            let k = b.admit(t).unwrap();
            b.failure(k, t);
        }
        b.success(stale);
        assert!(b.admit(t + Duration::from_secs(29)).is_none());
        let p = b.admit(t + cd).unwrap();
        assert!(p.probe);
        assert!(b.admit(t + cd).is_none());
        b.failure(p, t + cd);
        assert!(b.admit(t + cd).is_none());
        let p = b.admit(t + cd * 2).unwrap();
        b.success(p);
        assert!(!b.admit(t + cd * 2).unwrap().probe);
    }

    #[test]
    fn limiter_enforces_interval_and_minute_cap() {
        let mut l = RateLimiter::new(true, Duration::from_secs(3), 10);
        let t = Instant::now();
        assert!(l.check_and_record(1, t));
        assert!(!l.check_and_record(1, t + Duration::from_millis(2900)));
        assert!(l.check_and_record(2, t));
        for i in 1..10 {
            assert!(l.check_and_record(1, t + Duration::from_secs(3 * i)));
        }
        assert!(!l.check_and_record(1, t + Duration::from_secs(30)));
        assert!(l.check_and_record(1, t + Duration::from_secs(60)));
        let mut off = RateLimiter::new(false, Duration::from_secs(3), 1);
        assert!(off.check_and_record(1, t) && off.check_and_record(1, t));
    }
}
