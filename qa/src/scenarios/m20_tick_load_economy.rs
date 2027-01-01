//! Trade and mail traffic for four Zone 1 bots in the tick-load gate.
use super::*;
use crate::protocol::{EconomyItemEntry, MailSummary};

const ITEM: &str = "minor_healing_potion";
const FIRST: usize = 12;
const LAST: usize = 15;
const PAUSE: Duration = Duration::from_secs(3);
/// Each sender sends at most 8 mails, spaced at least 70 s apart.
/// This stays below 10 per 10 minutes and 30 per 24 hours.
const MAIL_SENDER_INTERVAL: Duration = Duration::from_secs(70);
const MAIL_MAX_PER_SENDER: usize = 8;

#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub(super) enum EconAction {
    Trade,
    TradeOffer,
    TradeConfirm,
    MailSend,
    MailList,
    MailRead,
    MailClaim,
}

pub(super) const ACTIONS: [EconAction; 7] = [
    EconAction::Trade,
    EconAction::TradeOffer,
    EconAction::TradeConfirm,
    EconAction::MailSend,
    EconAction::MailList,
    EconAction::MailRead,
    EconAction::MailClaim,
];

impl EconAction {
    fn name(self) -> &'static str {
        match self {
            Self::Trade => "completed trades",
            Self::TradeOffer => "trade offers",
            Self::TradeConfirm => "trade confirmations",
            Self::MailSend => "mail sends",
            Self::MailList => "mail lists",
            Self::MailRead => "mail reads",
            Self::MailClaim => "mail claims",
        }
    }
}

#[derive(Clone)]
pub(super) struct Peer {
    name: String,
    world: Arc<Mutex<World>>,
}

#[derive(Clone, Copy, Default, Debug, PartialEq, Eq)]
enum Round {
    #[default]
    Trade,
    Mail {
        sender: usize,
    },
}

#[derive(Default)]
pub(super) struct Pair {
    pub(super) barrier: [u64; 2],
    round: Round,
    pub(super) failed: Option<usize>,
}

pub(super) fn enabled(index: usize) -> bool {
    (FIRST..=LAST).contains(&index)
}

fn mail_allowed(sent: &[Instant], now: Instant) -> bool {
    sent.len() < MAIL_MAX_PER_SENDER
        && sent
            .last()
            .is_none_or(|last| now.saturating_duration_since(*last) >= MAIL_SENDER_INTERVAL)
}

fn items(bag: &[BagSlot]) -> u32 {
    bag.iter()
        .filter(|s| s.item_id == ITEM)
        .map(|s| s.quantity)
        .sum()
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Assets {
    gold: u64,
    items: u32,
}

fn assets(w: &World) -> Assets {
    Assets {
        gold: w.gold,
        items: items(&w.bag),
    }
}

fn potion(quantity: u32) -> Vec<EconomyItemEntry> {
    if quantity == 0 {
        Vec::new()
    } else {
        vec![EconomyItemEntry {
            item_id: ITEM.into(),
            quantity,
        }]
    }
}

pub(super) fn record(w: &mut World, msg: &ServerMessage) {
    match msg {
        ServerMessage::TradeInvited { .. }
        | ServerMessage::TradeState { .. }
        | ServerMessage::TradeClosed { .. }
        | ServerMessage::MailPage { .. }
        | ServerMessage::MailDetail { .. }
        | ServerMessage::EconomyResult { .. } => {
            if w.economy_events.len() >= 256 {
                w.economy_events.pop_front();
            }
            w.economy_events.push_back(msg.clone());
        }
        _ => {}
    }
}

pub(super) fn register(p: &Player) {
    let mut g = lock(&p.shared.global);
    g.econ_peers.insert(
        p.index,
        Peer {
            name: p.name.clone(),
            world: Arc::clone(&p.world),
        },
    );
}

pub(super) fn mark_failed(p: &Player) {
    if enabled(p.index) {
        lock(&p.shared.global).econ_pairs[(p.index - FIRST) / 2].failed = Some(p.index);
    }
}

impl Player {
    fn econ_count(&self, a: EconAction) {
        *lock(&self.shared.global).counts[self.index]
            .economy
            .entry(a)
            .or_default() += 1;
    }

    fn econ_peer(&self) -> Res<Peer> {
        lock(&self.shared.global)
            .econ_peers
            .get(&(self.index ^ 1))
            .cloned()
            .ok_or_else(|| "trade partner is not registered".to_string())
    }

    fn econ_request(&mut self, kind: &str) -> String {
        self.nonce += 1;
        format!("load-{}-{kind}-{}", self.index, self.nonce)
    }

    async fn econ_event<T>(
        &mut self,
        what: &str,
        mut take: impl FnMut(&ServerMessage) -> Option<T>,
    ) -> Res<T> {
        let deadline = Instant::now() + REPLY;
        let trace = Arc::clone(&lock(&self.world).trace);
        trace.step(what);
        loop {
            self.retry_inventory_conflict().await?;
            {
                let mut w = lock(&self.world);
                if let Some(e) = trace.fatal() {
                    return Err(e);
                }
                if trace.has_pending_retry() {
                    continue;
                }
                if let Some(e) = w.action_error.take() {
                    return Err(format!(
                        "player {}: unexpected Error {e}; step: {what}",
                        self.index + 1
                    ));
                }
                for (i, msg) in w.economy_events.iter().enumerate() {
                    if let Some(v) = take(msg) {
                        w.economy_events.remove(i);
                        return Ok(v);
                    }
                    if let ServerMessage::TradeClosed { result, reason, .. } = msg {
                        return Err(format!("{what}: trade closed as {result} ({reason:?})"));
                    }
                }
                if w.disconnected {
                    return Err(format!("{what}: disconnected"));
                }
            }
            if Instant::now() >= deadline {
                return Err(trace.timeout(what, REPLY));
            }
            self.client.drain_background();
            tokio::time::sleep(Duration::from_millis(10)).await;
        }
    }

    pub(super) async fn econ_barrier(&mut self) -> Res<()> {
        let pair = (self.index - FIRST) / 2;
        let side = (self.index - FIRST) % 2;
        let target = {
            let mut g = lock(&self.shared.global);
            g.econ_pairs[pair].barrier[side] += 1;
            g.econ_pairs[pair].barrier[side]
        };
        let deadline = Instant::now() + Duration::from_secs(10);
        let trace = Arc::clone(&lock(&self.world).trace);
        trace.step("trade/mail partner barrier");
        loop {
            {
                let g = lock(&self.shared.global);
                let p = &g.econ_pairs[pair];
                if let Some(i) = p.failed {
                    return Err(format!("trade/mail partner player {} failed", i + 1));
                }
                if p.barrier[1 - side] >= target {
                    return Ok(());
                }
            }
            self.retry_inventory_conflict().await?;
            if lock(&self.world).disconnected {
                return Err(trace.context(
                    "disconnected".into(),
                    "waiting for trade/mail partner barrier",
                ));
            }
            if Instant::now() >= deadline {
                return Err(trace.timeout("trade/mail partner barrier", Duration::from_secs(10)));
            }
            self.client.drain_background();
            tokio::time::sleep(Duration::from_millis(10)).await;
        }
    }

    async fn econ_assets(&mut self, what: &str, expected: Assets) -> Res<()> {
        if self.wait_for(what, |w| assets(w) == expected).await? {
            Ok(())
        } else {
            Err(format!("{what}: unexpected rejection"))
        }
    }

    async fn econ_ok(&mut self, what: &str, request: &str, msg: ClientMessage) -> Res<()> {
        self.client.send(&msg).await?;
        let status = self
            .econ_event(what, |m| match m {
                ServerMessage::EconomyResult { request_id, status } if request_id == request => {
                    Some(status.clone())
                }
                _ => None,
            })
            .await?;
        if status != "ok" {
            return Err(format!("{what}: unexpected status {status}"));
        }
        Ok(())
    }

    pub(super) async fn prepare_economy(&mut self) -> Res<()> {
        let has_item = items(&lock(&self.world).bag) > 0;
        if !has_item {
            let vendor = self.npc("vendor")?;
            self.walk(vendor.position, 3.0).await?;
            self.clear_error();
            self.client.vendor_catalog_request(vendor.entity_id).await?;
            let (_, catalog) = self.catalog(vendor.entity_id).await?;
            let entry = catalog
                .iter()
                .find(|i| i.item_id == ITEM)
                .ok_or("vendor does not sell minor_healing_potion")?;
            if lock(&self.world).gold < u64::from(entry.buy_price) + 2 {
                return Err("not enough gold to prepare trade/mail bot".into());
            }
            self.client.vendor_buy(vendor.entity_id, ITEM, 1).await?;
            self.wait_for("trade/mail setup purchase", |w| items(&w.bag) > 0)
                .await?;
        }
        let mailbox = lock(&self.world)
            .objects
            .values()
            .find(|o| o.kind == "mailbox")
            .cloned()
            .ok_or("missing Zone 1 mailbox")?;
        self.walk(mailbox.position, 2.0).await?;
        if lock(&self.world).gold < 2 {
            return Err("trade/mail bot needs at least 2 gold".into());
        }
        lock(&self.world).economy_events.clear();
        register(self);
        Ok(())
    }
}

impl Player {
    async fn econ_trade(&mut self, round: u64) -> Res<()> {
        let peer = self.econ_peer()?;
        let (mine, theirs, peer_id) = {
            let a = assets(&lock(&self.world));
            let p = lock(&peer.world);
            (a, assets(&p), p.self_id)
        };
        let give = u32::from(mine.items > 0);
        let receive = u32::from(theirs.items > 0);
        if mine.gold == 0 || theirs.gold == 0 || give + receive == 0 {
            return Err("trade pair lacks gold or items".into());
        }
        // Alternate who initiates each trade.
        let initiator_side = (round % 2) as usize;
        let side = (self.index - FIRST) % 2;
        let trade_id = if side == initiator_side {
            self.client
                .send(&ClientMessage::TradeRequest {
                    target_entity_id: peer_id,
                })
                .await?;
            self.econ_event("trade opened", |m| match m {
                ServerMessage::TradeState {
                    trade_id,
                    revision: 1,
                    ..
                } => Some(*trade_id),
                _ => None,
            })
            .await?
        } else {
            let trade_id = self
                .econ_event("trade invitation", |m| match m {
                    ServerMessage::TradeInvited { trade_id, .. } => Some(*trade_id),
                    _ => None,
                })
                .await?;
            self.client
                .send(&ClientMessage::TradeRespond {
                    trade_id,
                    accept: true,
                })
                .await?;
            self.econ_event("trade opened", |m| match m {
                ServerMessage::TradeState {
                    trade_id: id,
                    revision: 1,
                    ..
                } if *id == trade_id => Some(trade_id),
                _ => None,
            })
            .await?
        };

        self.client
            .send(&ClientMessage::TradeSetOffer {
                trade_id,
                items: potion(give),
                gold: 1,
            })
            .await?;
        let revision = self
            .econ_event("both trade offers", |m| match m {
                ServerMessage::TradeState {
                    trade_id: id,
                    revision,
                    self_items,
                    self_gold,
                    partner_items,
                    partner_gold,
                    ..
                } if *id == trade_id
                    && *self_gold == 1
                    && *partner_gold == 1
                    && *self_items == potion(give)
                    && *partner_items == potion(receive) =>
                {
                    Some(*revision)
                }
                _ => None,
            })
            .await?;
        self.econ_count(EconAction::TradeOffer);

        self.econ_barrier().await?;
        let request = self.econ_request("trade");
        self.client
            .send(&ClientMessage::TradeConfirm {
                trade_id,
                revision,
                request_id: request,
            })
            .await?;
        self.econ_event("trade completed", |m| match m {
            ServerMessage::TradeClosed {
                trade_id: id,
                result,
                ..
            } if *id == trade_id && result == "completed" => Some(()),
            _ => None,
        })
        .await?;
        self.econ_count(EconAction::TradeConfirm);
        if side == 0 {
            self.econ_count(EconAction::Trade);
        }
        let expected = Assets {
            gold: mine.gold,
            items: mine.items - give + receive,
        };
        self.econ_assets("trade inventory", expected).await
    }

    async fn econ_mail(&mut self, sender: usize, round: u64) -> Res<()> {
        let side = (self.index - FIRST) % 2;
        let pair = (self.index - FIRST) / 2;
        let subject = format!("Load mail {pair}-{round}");
        let before = assets(&lock(&self.world));
        if side == sender {
            let peer = self.econ_peer()?;
            if before.items == 0 || before.gold == 0 {
                return Err("mail sender lacks gold or items".into());
            }
            let request = self.econ_request("mail-send");
            self.econ_ok(
                "mail send",
                &request.clone(),
                ClientMessage::MailSend {
                    recipient_name: peer.name,
                    subject: subject.clone(),
                    body: "Load test delivery".into(),
                    items: potion(1),
                    gold: 1,
                    request_id: request,
                },
            )
            .await?;
            self.econ_count(EconAction::MailSend);
            self.econ_assets(
                "mail sender inventory",
                Assets {
                    gold: before.gold - 1,
                    items: before.items - 1,
                },
            )
            .await?;
        }

        self.econ_barrier().await?;

        if side != sender {
            self.client
                .send(&ClientMessage::MailList { page: 0 })
                .await?;
            let (mails, total): (Vec<MailSummary>, u32) = self
                .econ_event("mail list", |m| match m {
                    ServerMessage::MailPage {
                        page: 0,
                        mails,
                        total_count,
                        ..
                    } => Some((mails.clone(), *total_count)),
                    _ => None,
                })
                .await?;
            let mail = mails
                .iter()
                .find(|m| m.subject == subject)
                .ok_or_else(|| format!("mail list missing {subject} (total {total})"))?
                .clone();
            if mail.gold != 1 || mail.attachment_count != 1 {
                return Err(format!("mail {subject} has unexpected contents"));
            }
            self.econ_count(EconAction::MailList);

            let mail_id = mail.mail_id;
            self.client
                .send(&ClientMessage::MailRead { mail_id })
                .await?;
            let (gold, attached) = self
                .econ_event("mail read", |m| match m {
                    ServerMessage::MailDetail {
                        mail_id: id,
                        gold,
                        items,
                        ..
                    } if *id == mail_id => Some((*gold, items.clone())),
                    _ => None,
                })
                .await?;
            if gold != 1 || attached != potion(1) {
                return Err(format!("mail {subject} detail has unexpected contents"));
            }
            self.econ_count(EconAction::MailRead);

            let request = self.econ_request("mail-claim");
            self.econ_ok(
                "mail claim",
                &request.clone(),
                ClientMessage::MailClaim {
                    mail_id,
                    request_id: request,
                },
            )
            .await?;
            self.econ_count(EconAction::MailClaim);
            self.econ_assets(
                "mail recipient inventory",
                Assets {
                    gold: before.gold + 1,
                    items: before.items + 1,
                },
            )
            .await?;
        }
        Ok(())
    }

    pub(super) async fn run_economy(&mut self, end: Instant) -> Res<()> {
        let pair = (self.index - FIRST) / 2;
        let side = (self.index - FIRST) % 2;
        let mut round = 0_u64;
        let mut sent: [Vec<Instant>; 2] = [Vec::new(), Vec::new()];
        let mut preferred_sender = 0_usize;
        let mut last_operation: Option<Instant> = None;

        while Instant::now() < end {
            let step = async {
                if let Some(last) = last_operation {
                    self.idle((last + PAUSE).saturating_duration_since(Instant::now()))
                        .await?;
                }
                self.econ_barrier().await?;
                if side == 0 {
                    let now = Instant::now();
                    // Start with a trade, then alternate opportunities for mail.
                    let mut chosen = Round::Trade;
                    if round % 2 == 1 {
                        for offset in 0..2 {
                            let sender = (preferred_sender + offset) % 2;
                            let idx = FIRST + pair * 2 + sender;
                            let world = lock(&self.shared.global)
                                .econ_peers
                                .get(&idx)
                                .map(|p| Arc::clone(&p.world))
                                .ok_or("missing economy bot")?;
                            let a = assets(&lock(&world));
                            if a.items > 0 && a.gold > 0 && mail_allowed(&sent[sender], now) {
                                chosen = Round::Mail { sender };
                                sent[sender].push(now);
                                preferred_sender = 1 - sender;
                                break;
                            }
                        }
                    }
                    lock(&self.shared.global).econ_pairs[pair].round = chosen;
                }
                self.econ_barrier().await?;
                let chosen = lock(&self.shared.global).econ_pairs[pair].round;

                let peer = self.econ_peer()?;
                {
                    let w = lock(&self.world);
                    let p = lock(&peer.world);
                    let mailbox = w
                        .objects
                        .values()
                        .find(|o| o.kind == "mailbox")
                        .ok_or("missing Zone 1 mailbox")?;
                    if w.zone != 1
                        || p.zone != 1
                        || w.dead
                        || p.dead
                        || w.position.planar_distance(&p.position) > 5.0
                        || w.position.planar_distance(&mailbox.position) > 5.0
                        || p.position.planar_distance(&mailbox.position) > 5.0
                    {
                        return Err(
                            "trade/mail pair is no longer alive and in range of the mailbox".into(),
                        );
                    }
                }

                match chosen {
                    Round::Trade => self.econ_trade(round).await?,
                    Round::Mail { sender } => self.econ_mail(sender, round).await?,
                }
                self.econ_barrier().await?;
                {
                    let mut w = lock(&self.world);
                    if let Some(e) = w.action_error.take() {
                        return Err(format!("trade/mail: {e}"));
                    }
                    // Remove confirmation echoes from the completed round.
                    w.economy_events.clear();
                }
                self.econ_barrier().await
            };
            tokio::select! {
                biased;
                _ = tokio::time::sleep_until(end) => break,
                r = step => r?,
            }
            round += 1;
            last_operation = Some(Instant::now());
        }
        Ok(())
    }
}

fn count(g: &Global, index: usize, a: EconAction) -> u64 {
    g.counts[index].economy.get(&a).copied().unwrap_or(0)
}

pub(super) fn check(g: &Global, failures: &mut Vec<String>) {
    for pair in 0..2 {
        let a = FIRST + pair * 2;
        let b = a + 1;
        for action in ACTIONS {
            if count(g, a, action) + count(g, b, action) == 0 {
                failures.push(format!(
                    "no successful {} from trade/mail players {} and {}",
                    action.name(),
                    a + 1,
                    b + 1
                ));
            }
        }
    }
    for i in FIRST..=LAST {
        if count(g, i, EconAction::TradeConfirm) == 0 || count(g, i, EconAction::TradeOffer) == 0 {
            failures.push(format!(
                "player {} did not offer and confirm a trade",
                i + 1
            ));
        }
    }
}

pub(super) fn print(g: &Global) {
    let values: Vec<String> = ACTIONS
        .iter()
        .map(|a| {
            let n: u64 = (0..g.counts.len()).map(|i| count(g, i, *a)).sum();
            format!("{} {n}", a.name())
        })
        .collect();
    println!("Trade/mail (players 13-16): {}", values.join(" | "));
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mail_pacing_stays_below_server_limits() {
        let start = Instant::now();
        let mut sent = Vec::new();
        for sec in 0..7200 {
            let now = start + Duration::from_secs(sec);
            if mail_allowed(&sent, now) {
                sent.push(now);
            }
        }
        assert_eq!(sent.len(), MAIL_MAX_PER_SENDER);
        assert!(sent.len() < 10);
        for pair in sent.windows(2) {
            assert!(pair[1] - pair[0] >= MAIL_SENDER_INTERVAL);
        }
        assert!(!enabled(0));
        assert!((12..16).all(enabled));
        assert!(!enabled(16));
    }

    #[test]
    fn missing_trade_or_mail_success_fails_the_gate() {
        let mut g = Global {
            counts: vec![Counts::default(); PLAYERS],
            ..Global::default()
        };
        let mut failures = Vec::new();
        check(&g, &mut failures);
        assert!(!failures.is_empty());
        for c in &mut g.counts[FIRST..=LAST] {
            for a in ACTIONS {
                c.economy.insert(a, 1);
            }
        }
        failures.clear();
        check(&g, &mut failures);
        assert!(failures.is_empty());
        for i in [12, 13] {
            g.counts[i].economy.remove(&EconAction::MailClaim);
        }
        check(&g, &mut failures);
        assert_eq!(failures.len(), 1);
    }
}
