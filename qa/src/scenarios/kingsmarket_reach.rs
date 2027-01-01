//! Kingsmarket NPC reachability: every client enters each building through its
//! only doorway and interacts with the NPC behind the counter.
//! Additional clients walk to the mailbox in each zone and list mail.
use super::*;
use std::sync::Arc;

struct Visit {
    id: u64,
    name: &'static str,
    npc: (f64, f64),
    outside: (f64, f64),
    door: (f64, f64),
    inside: (f64, f64),
    customer: (f64, f64),
    // min_x, max_x, min_z, max_z
    bounds: (f64, f64, f64, f64),
    auctioneer: bool,
}

// Building footprints and doorways: protocol/terrain/zone_3.json.
const VISITS: [Visit; 8] = [
    Visit {
        id: 1_000_200,
        name: "Garrick Ironhand",
        npc: (-33.0, -17.2),
        outside: (-24.0, -18.92),
        door: (-26.3, -18.92),
        inside: (-28.2, -18.92),
        customer: (-29.0, -17.2),
        bounds: (-35.3, -26.0, -20.505, -13.895),
        auctioneer: false,
    },
    Visit {
        id: 1_000_201,
        name: "Brunhild Stoneguard",
        npc: (42.0, -14.0),
        outside: (24.0, -14.0),
        door: (26.3, -14.0),
        inside: (28.5, -14.0),
        customer: (38.0, -14.0),
        bounds: (26.0, 48.0, -22.0, -6.0),
        auctioneer: false,
    },
    Visit {
        id: 1_000_202,
        name: "Mirelle Threadwhistle",
        npc: (-42.0, 10.0),
        outside: (-24.0, 10.0),
        door: (-26.3, 10.0),
        inside: (-28.5, 10.0),
        customer: (-38.0, 10.0),
        bounds: (-48.0, -26.0, 2.0, 18.0),
        auctioneer: false,
    },
    Visit {
        id: 1_000_203,
        name: "Odette Vialbright",
        npc: (42.0, 10.0),
        outside: (24.0, 10.0),
        door: (26.3, 10.0),
        inside: (28.5, 10.0),
        customer: (38.0, 10.0),
        bounds: (26.0, 48.0, 2.0, 18.0),
        auctioneer: false,
    },
    Visit {
        id: 1_000_204,
        name: "Tobin Copperkettle",
        npc: (-28.0, 39.0),
        outside: (-10.0, 39.0),
        door: (-12.3, 39.0),
        inside: (-14.5, 39.0),
        customer: (-24.0, 39.0),
        bounds: (-34.0, -12.0, 30.0, 48.0),
        auctioneer: false,
    },
    Visit {
        id: 1_000_205,
        name: "Hobb Barrelwick",
        npc: (20.0, 39.0),
        outside: (10.0, 38.54),
        door: (12.3, 38.54),
        inside: (14.3, 38.54),
        customer: (16.0, 39.0),
        bounds: (12.0, 21.823, 34.41, 43.59),
        auctioneer: false,
    },
    Visit {
        id: 1_000_206,
        name: "Wren Quickfletch",
        npc: (-38.0, -46.0),
        outside: (-38.0, -30.0),
        door: (-38.0, -32.3),
        inside: (-38.0, -34.5),
        customer: (-38.0, -42.0),
        bounds: (-48.0, -28.0, -50.0, -32.0),
        auctioneer: false,
    },
    Visit {
        id: 1_000_207,
        name: "Aldous Goldquill",
        npc: (0.0, -31.5),
        outside: (-0.46, -22.0),
        door: (-0.46, -24.3),
        inside: (-0.46, -26.3),
        customer: (0.0, -27.5),
        bounds: (-4.59, 4.59, -33.823, -24.0),
        auctioneer: true,
    },
];

#[derive(Debug, PartialEq)]
enum Reply {
    Catalog(String, usize),
    Line(String),
    Error(String, String),
}

const AUCTIONEER_LINE: &str = "The Auction House opens soon.";

// Collect one interaction response. The auctioneer sends both a chat line and
// an invalid_target error when the player is in range; either may arrive first.
#[derive(Default)]
struct ResponseCollector {
    auctioneer: bool,
    expect_line: bool,
    id: u64,
    chat: Option<String>,
    error: Option<(String, String)>,
}

impl ResponseCollector {
    fn observe(&mut self, msg: ServerMessage) -> Option<Reply> {
        match msg {
            ServerMessage::VendorCatalog {
                npc_entity_id,
                npc_name,
                items,
                ..
            } if npc_entity_id == self.id => Some(Reply::Catalog(npc_name, items.len())),
            ServerMessage::ChatBroadcast {
                channel,
                from_entity_id,
                text,
                ..
            } if self.auctioneer && channel == "npc" && from_entity_id == self.id => {
                if !self.expect_line || text != AUCTIONEER_LINE {
                    return Some(Reply::Line(text));
                }
                self.chat = Some(text);
                self.complete()
            }
            ServerMessage::Error { code, message, .. } => {
                if self.auctioneer && self.expect_line && code == "invalid_target" {
                    self.error = Some((code, message));
                    self.complete()
                } else {
                    Some(Reply::Error(code, message))
                }
            }
            _ => None,
        }
    }

    fn complete(&mut self) -> Option<Reply> {
        if self.chat.is_some() && self.error.is_some() {
            self.chat.take().map(Reply::Line)
        } else {
            None
        }
    }
}

async fn interact(bot: &mut Bot, v: &Visit, expect_inside: bool) -> Result<Reply, String> {
    bot.client.vendor_catalog_request(v.id).await?;
    let mut collector = ResponseCollector {
        auctioneer: v.auctioneer,
        expect_line: v.auctioneer && expect_inside,
        id: v.id,
        ..Default::default()
    };
    bot.client
        .recv_until(Duration::from_secs(3), |msg| collector.observe(msg))
        .await
        .map_err(|e| {
            format!(
                "{}: waiting for interaction response: {e} (chat: {:?}, error: {:?})",
                v.name, collector.chat, collector.error
            )
        })
}

fn inside(v: &Visit, p: (f64, f64)) -> bool {
    p.0 > v.bounds.0 + 0.6
        && p.0 < v.bounds.1 - 0.6
        && p.1 > v.bounds.2 + 0.6
        && p.1 < v.bounds.3 - 0.6
}

// Follow an explicit straight segment through the doorway, without replanning around it.
async fn straight(
    bot: &mut Bot,
    zone: &Zone,
    target: (f64, f64),
    limit: usize,
    required: bool,
) -> Result<(), String> {
    for _ in 0..limit {
        let cur = xz(bot.me.pos);
        let d = dist(cur, target);
        if d <= 0.2 {
            return Ok(());
        }
        bot.step(yaw_to(cur, target), d > 0.8, 1, zone).await?;
    }
    if required && dist(xz(bot.me.pos), target) > 0.5 {
        return Err(format!(
            "could not walk straight to {:?}; stopped at {:.2?}",
            target,
            xz(bot.me.pos)
        ));
    }
    Ok(())
}

async fn login(addr: &str, name: &str, label: &str) -> Result<Bot, String> {
    let (client, info) = HeadlessClient::connect_and_login(addr, name).await?;
    let bot = Bot {
        client,
        id: info.entity_id,
        me: Me {
            pos: info.position,
            dead: false,
        },
        label: label.to_string(),
        violations: Vec::new(),
        checks: 0,
        approached: BTreeSet::new(),
        skipped: Vec::new(),
        hostile: BTreeSet::new(),
        bosses: BTreeSet::new(),
        ravager_home_warned: false,
        ents: Vec::new(),
        hp: 100,
        fights: 0,
        fought: false,
        timing_label: String::new(),
        reply: BTreeMap::new(),
    };
    Ok(bot)
}

async fn visit(addr: String, index: usize, zones: Zones) -> Result<(), String> {
    let v = &VISITS[index];
    let z1 = zones.get(1);
    let z3 = zones.get(3);
    let name = format!("KmReach{index}n{}", unique_suffix());
    let mut bot = login(&addr, &name, v.name).await?;
    travel(&mut bot, &z1, ZONE_1_TO_Z3_PORTAL, 3.0).await?;
    transfer_to_zone_3(&mut bot).await?;
    bot.refresh(&z3).await?;
    travel(&mut bot, &z3, (0.0, 60.0), 0.0).await?;
    let start = Instant::now();

    // Reproduce approaching the blacksmith away from its door: from the north,
    // straight at the solid north wall of the refitted smithy.
    if index == 0 {
        travel(&mut bot, &z3, (-30.65, -22.5), 0.0).await?;
        straight(&mut bot, &z3, (-30.65, -17.2), 20, false).await?;
        let p = xz(bot.me.pos);
        let reply = interact(&mut bot, v, false).await?;
        println!(
            "    {}: off-door approach stopped at ({:.2}, {:.2}), {:.2} m away; {:?}",
            v.name,
            p.0,
            p.1,
            dist(p, v.npc),
            reply
        );
        if inside(v, p) {
            return Err(format!(
                "{}: entered through a solid wall at {:?}",
                v.name, p
            ));
        }
        if !matches!(&reply, Reply::Error(code, _) if code == "out_of_range") {
            return Err(format!(
                "{}: expected out_of_range outside the wall, got {:?}",
                v.name, reply
            ));
        }
    }
    travel(&mut bot, &z3, v.outside, 0.0).await?;
    straight(&mut bot, &z3, v.outside, 30, true).await?;
    bot.refresh(&z3).await?;
    let p = xz(bot.me.pos);
    let reply = interact(&mut bot, v, false).await?;
    println!(
        "    {}: outside door ({:.2}, {:.2}), {:.2} m away; {:?}",
        v.name,
        p.0,
        p.1,
        dist(p, v.npc),
        reply
    );
    let expected = if v.auctioneer {
        "invalid_target"
    } else {
        "out_of_range"
    };
    if !matches!(&reply, Reply::Error(code, _) if code == expected) {
        return Err(format!(
            "{}: expected {} outside, got {:?}",
            v.name, expected, reply
        ));
    }

    for wp in [v.door, v.inside] {
        straight(&mut bot, &z3, wp, 60, true).await?;
        println!(
            "    {}: crossed waypoint {:?}, now {:.2?}",
            v.name,
            wp,
            xz(bot.me.pos)
        );
    }
    if !inside(v, xz(bot.me.pos)) {
        return Err(format!("{}: did not enter through the door", v.name));
    }
    straight(&mut bot, &z3, v.customer, 100, true).await?;
    bot.refresh(&z3).await?;
    let p = xz(bot.me.pos);
    let d = dist(p, v.npc);
    if !inside(v, p) || d > 5.0 {
        return Err(format!(
            "{}: not within 5 m inside the building: {:?}, {:.2} m",
            v.name, p, d
        ));
    }
    let reply = interact(&mut bot, v, true).await?;
    println!(
        "    {}: inside at ({:.2}, {:.2}), {:.2} m away, {:.1} s from spawn; {:?}",
        v.name,
        p.0,
        p.1,
        d,
        start.elapsed().as_secs_f64(),
        reply
    );
    match (&reply, v.auctioneer) {
        (Reply::Catalog(name, n), false) if name == v.name && *n > 0 => {}
        (Reply::Line(text), true) if text == AUCTIONEER_LINE => {}
        _ => return Err(format!("{}: interaction failed: {:?}", v.name, reply)),
    }
    if !bot.violations.is_empty() {
        return Err(format!(
            "{}: collision violations: {:?}",
            v.name, bot.violations
        ));
    }
    Ok(())
}

// ADR-0023 §5.1: each zone has one mailbox.
struct MailboxVisit {
    id: u64,
    zone: u32,
    position: (f64, f64),
    stand: (f64, f64),
}

const MAILBOXES: [MailboxVisit; 3] = [
    MailboxVisit {
        id: 3_000_010,
        zone: 1,
        position: (0.0, 5.0),
        stand: (0.0, 3.5),
    },
    MailboxVisit {
        id: 3_000_110,
        zone: 2,
        position: (-3.0, 3.0),
        stand: (-3.0, 1.5),
    },
    MailboxVisit {
        id: 3_000_201,
        zone: 3,
        position: (8.0, -32.0),
        stand: (6.5, -32.0),
    },
];

async fn request_mail(bot: &mut Bot) -> Result<Result<u32, (String, String)>, String> {
    bot.client
        .send(&crate::protocol::ClientMessage::MailList { page: 0 })
        .await?;
    bot.client
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::MailPage {
                page: 0,
                total_count,
                ..
            } => Some(Ok(total_count)),
            ServerMessage::Error { code, message, .. } => Some(Err((code, message))),
            _ => None,
        })
        .await
}

async fn visit_mailbox(addr: String, index: usize, zones: Zones) -> Result<(), String> {
    let m = &MAILBOXES[index];
    let z1 = zones.get(1);
    let zone = zones.get(m.zone);
    let label = format!("mailbox {} (zone {})", m.id, m.zone);
    let name = format!("KmMail{index}n{}", unique_suffix());
    let mut bot = login(&addr, &name, &label).await?;

    // First go somewhere away from the mailbox and verify mail listing is refused.
    let away = match m.zone {
        1 => {
            bot.refresh(&z1).await?;
            (0.0, -3.0)
        }
        2 => {
            travel(&mut bot, &z1, (58.0, -52.0), 3.0).await?;
            bot.client.use_portal(super::super::PORTAL_Z1_TO_Z2).await?;
            let mut last_error = None;
            bot.client
                .recv_until(Duration::from_secs(3), |msg| match msg {
                    ServerMessage::ZoneTransfer { to_zone_id: 2, .. } => Some(Ok::<(), String>(())),
                    ServerMessage::Error { code, message, .. } => {
                        last_error = Some(format!("{code}: {message}"));
                        None
                    }
                    _ => None,
                })
                .await
                .map_err(|e| format!("ZoneTransfer to zone 2 failed: {e} ({last_error:?})"))??;
            bot.refresh(&zone).await?;
            (-9.0, 10.0)
        }
        3 => {
            travel(&mut bot, &z1, ZONE_1_TO_Z3_PORTAL, 3.0).await?;
            transfer_to_zone_3(&mut bot).await?;
            bot.refresh(&zone).await?;
            (0.0, -22.0)
        }
        _ => return Err(format!("unknown mailbox zone {}", m.zone)),
    };
    travel(&mut bot, &zone, away, 0.0).await?;
    bot.refresh(&zone).await?;
    if dist(xz(bot.me.pos), m.position) <= 5.0 {
        return Err(format!(
            "{label}: negative check started too close at {:?}",
            xz(bot.me.pos)
        ));
    }
    match request_mail(&mut bot).await? {
        Err((code, _)) if code == "out_of_range" => {}
        other => {
            return Err(format!(
                "{label}: expected out_of_range away from mailbox, got {other:?}"
            ))
        }
    }

    if m.zone == 3 {
        // The mailbox stands outside, east of the refitted Auction House.
        straight(&mut bot, &zone, (0.0, -22.0), 30, true).await?;
        for wp in [(6.5, -22.0), (6.5, -32.0), m.stand] {
            straight(&mut bot, &zone, wp, 100, true).await?;
        }
        if inside(&VISITS[7], xz(bot.me.pos)) {
            return Err(format!("{label}: ended up inside the Auction House"));
        }
    } else {
        travel(&mut bot, &zone, m.stand, 0.0).await?;
    }
    bot.refresh(&zone).await?;
    let p = xz(bot.me.pos);
    let d = dist(p, m.position);
    if d > 5.0 {
        return Err(format!("{label}: player at {p:?} is {d:.2} m away"));
    }

    // The final approach must cross open ground, with no collider between
    // the player and the mailbox other than the mailbox itself.
    let own_collider = format!("z{}_mailbox", m.zone);
    for i in 0..=20 {
        let t = f64::from(i) / 20.0;
        let x = p.0 + (m.position.0 - p.0) * t;
        let z = p.1 + (m.position.1 - p.1) * t;
        if let Some(c) = zone
            .cols
            .iter()
            .find(|c| c.id != own_collider && c.gap(x, z, 0.0) <= 0.0)
        {
            return Err(format!(
                "{label}: approach from {p:?} is blocked by collider {}",
                c.id
            ));
        }
    }

    // Confirm the specific mailbox object exists before listing mail.
    bot.client.world_object_interact(m.id).await?;
    bot.client
        .recv_until(Duration::from_secs(3), |msg| match msg {
            ServerMessage::MailNotice { .. } => Some(Ok(())),
            ServerMessage::Error { code, message, .. } => Some(Err(format!(
                "{label}: object interaction failed: {code}: {message}"
            ))),
            _ => None,
        })
        .await??;
    match request_mail(&mut bot).await? {
        Ok(total) => {
            println!(
                "    {label}: at ({:.2}, {:.2}), {d:.2} m away; MailPage with {total} mails",
                p.0, p.1
            );
        }
        Err((code, message)) => {
            return Err(format!("{label}: MailList failed: {code}: {message}"));
        }
    }
    if !bot.violations.is_empty() {
        return Err(format!(
            "{label}: collision violations: {:?}",
            bot.violations
        ));
    }
    Ok(())
}

// Wren is within 5 m when viewed from behind the Bowyer's north wall,
// but the wall must prevent interaction (#260).
async fn through_wall(addr: String, zones: Zones) -> Result<(), String> {
    let v = &VISITS[6];
    let z1 = zones.get(1);
    let z3 = zones.get(3);
    let name = format!("KmWalln{}", unique_suffix());
    let mut bot = login(&addr, &name, "through-wall interaction").await?;
    travel(&mut bot, &z1, ZONE_1_TO_Z3_PORTAL, 3.0).await?;
    transfer_to_zone_3(&mut bot).await?;
    bot.refresh(&z3).await?;
    travel(&mut bot, &z3, (-38.0, -50.6), 0.0).await?;
    bot.refresh(&z3).await?;
    let p = xz(bot.me.pos);
    let d = dist(p, v.npc);
    if p.1 >= -50.0 || d > 5.0 {
        return Err(format!(
            "through-wall check: expected to stand north of the Bowyer within 5 m, got {p:?} ({d:.2} m)"
        ));
    }
    let reply = interact(&mut bot, v, false).await?;
    match &reply {
        Reply::Error(code, _) if code == "out_of_range" => {}
        _ => {
            return Err(format!(
                "{}: expected out_of_range through the north wall, got {reply:?}",
                v.name
            ))
        }
    }
    println!(
        "    {}: through-wall check at ({:.2}, {:.2}), {d:.2} m away; {reply:?}",
        v.name, p.0, p.1
    );
    if !bot.violations.is_empty() {
        return Err(format!(
            "through-wall check: collision violations: {:?}",
            bot.violations
        ));
    }
    Ok(())
}

pub async fn run(addr: &str) -> Result<(), String> {
    let zones = Zones([
        Arc::new(Zone::load(1)?),
        Arc::new(Zone::load(2)?),
        Arc::new(Zone::load(3)?),
    ]);
    let mut tasks = Vec::new();
    for (i, v) in VISITS.iter().enumerate() {
        tasks.push((
            v.name,
            tokio::spawn(visit(addr.to_string(), i, zones.clone())),
        ));
        tokio::time::sleep(Duration::from_millis(200)).await;
    }
    for (i, label) in ["mailbox 3000010", "mailbox 3000110", "mailbox 3000201"]
        .into_iter()
        .enumerate()
    {
        tasks.push((
            label,
            tokio::spawn(visit_mailbox(addr.to_string(), i, zones.clone())),
        ));
        tokio::time::sleep(Duration::from_millis(200)).await;
    }
    tasks.push((
        "through-wall interaction",
        tokio::spawn(through_wall(addr.to_string(), zones.clone())),
    ));
    let mut errors = Vec::new();
    for (name, task) in tasks {
        match task.await {
            Ok(Ok(())) => {}
            Ok(Err(e)) => errors.push(format!("{}: {}", name, e)),
            Err(e) => errors.push(format!("{}: task failed: {}", name, e)),
        }
    }
    if errors.is_empty() {
        Ok(())
    } else {
        Err(errors.join("\n"))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn chat(text: &str) -> ServerMessage {
        serde_json::from_value(serde_json::json!({
            "type": "ChatBroadcast",
            "channel": "npc",
            "from_entity_id": 1_000_207,
            "from_name": "Aldous Goldquill",
            "text": text,
            "server_tick": 1
        }))
        .unwrap()
    }

    fn error(code: &str) -> ServerMessage {
        serde_json::from_value(serde_json::json!({
            "type": "Error",
            "code": code,
            "message": "test"
        }))
        .unwrap()
    }

    fn collector(expect_line: bool) -> ResponseCollector {
        ResponseCollector {
            auctioneer: true,
            expect_line,
            id: 1_000_207,
            ..Default::default()
        }
    }

    #[test]
    fn auctioneer_response_accepts_either_order() {
        for first_chat in [true, false] {
            let mut c = collector(true);
            let [first, second] = if first_chat {
                [chat(AUCTIONEER_LINE), error("invalid_target")]
            } else {
                [error("invalid_target"), chat(AUCTIONEER_LINE)]
            };
            assert_eq!(c.observe(first), None);
            assert_eq!(c.observe(second), Some(Reply::Line(AUCTIONEER_LINE.into())));
        }
    }

    #[test]
    fn auctioneer_response_rejects_wrong_or_unexpected_lines() {
        let mut c = collector(true);
        assert_eq!(
            c.observe(chat("wrong line")),
            Some(Reply::Line("wrong line".into()))
        );
        let mut c = collector(true);
        assert_eq!(
            c.observe(error("out_of_range")),
            Some(Reply::Error("out_of_range".into(), "test".into()))
        );
        let mut c = collector(false);
        assert_eq!(
            c.observe(error("invalid_target")),
            Some(Reply::Error("invalid_target".into(), "test".into()))
        );
        let mut c = collector(false);
        assert_eq!(
            c.observe(chat(AUCTIONEER_LINE)),
            Some(Reply::Line(AUCTIONEER_LINE.into()))
        );
    }
}
