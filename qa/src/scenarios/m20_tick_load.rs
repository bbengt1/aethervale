//! Opt-in M20 load gate for the #227 synchronous-save deployment.
//! The current server does not expose tick execution time, so snapshots provide
//! a client-side estimate unless the log contains the proposed server tick timings.

use super::{fight_and_kill_npc, m18_transfer_zone};
use crate::client::{HeadlessClient, NpcSpawn};
use crate::protocol::{
    BagSlot, CharacterAppearance, ClientMessage, CraftRecipeDef, ServerMessage, Vec3,
    VendorCatalogItem, WorldObjectEntry,
};
use std::collections::{BTreeMap, HashMap};
use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::PathBuf;
use std::sync::{Arc, Mutex};
use std::time::{Duration, SystemTime, UNIX_EPOCH};
use tokio::time::Instant;

#[path = "m20_tick_load_economy.rs"]
mod economy;

pub const PLAYERS: usize = 20;
const ZONE_1_PLAYERS: usize = 16;
const BUDGET_MS: f64 = 50.0;
/// Allowance for timer, network and client scheduling jitter in snapshot arrivals.
const SNAPSHOT_JITTER_MS: f64 = 10.0;
const REPLY: Duration = Duration::from_secs(5);

#[derive(Debug, Clone)]
pub struct Options {
    pub duration_secs: u64,
    pub server_log: PathBuf,
    pub require_server_ticks: bool,
}

type Res<T> = Result<T, String>;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, PartialOrd, Ord)]
enum Action {
    Kill,
    Loot,
    Harvest,
    Craft,
    Buy,
    Sell,
}

impl Action {
    const ALL: [Action; 6] = [
        Action::Kill,
        Action::Loot,
        Action::Harvest,
        Action::Craft,
        Action::Buy,
        Action::Sell,
    ];
    fn name(self) -> &'static str {
        match self {
            Action::Kill => "kills",
            Action::Loot => "loots",
            Action::Harvest => "harvests",
            Action::Craft => "crafts",
            Action::Buy => "vendor buys",
            Action::Sell => "vendor sells",
        }
    }
}

#[derive(Default, Clone)]
struct Counts {
    actions: BTreeMap<Action, u64>,
    economy: BTreeMap<economy::EconAction, u64>,
}

#[derive(Clone)]
struct DropLoot {
    owner: u64,
    position: Vec3,
    seen_tick: u64,
}

struct World {
    zone: u32,
    self_id: u64,
    position: Vec3,
    hp: u32,
    max_hp: u32,
    dead: bool,
    deaths: u64,
    tick: u64,
    npcs: BTreeMap<u64, NpcSpawn>,
    objects: BTreeMap<u64, WorldObjectEntry>,
    recipes: Vec<CraftRecipeDef>,
    gold: u64,
    bag: Vec<BagSlot>,
    inventory_seq: u64,
    quests: HashMap<String, String>,
    loot: BTreeMap<u64, DropLoot>,
    crafted: u64,
    action_error: Option<String>,
    action_error_command: Option<String>,
    action_error_request_id: Option<String>,
    trace: Arc<crate::load_diagnostics::LoadTrace>,
    disconnected: bool,
    closing: bool,
    economy_events: std::collections::VecDeque<ServerMessage>,
}

#[derive(Default)]
struct Global {
    ticks: BTreeMap<u32, BTreeMap<u64, Instant>>,
    measuring: Option<(Instant, Instant)>,
    errors: Vec<String>,
    error_count: usize,
    expected_races: BTreeMap<String, usize>,
    disconnects: usize,
    claims: HashMap<(u32, char, u64), Vec<usize>>,
    counts: Vec<Counts>,
    ready: Vec<bool>,
    setup_failed: bool,
    verified: usize,
    close: bool,
    finished: usize,
    econ_peers: BTreeMap<usize, economy::Peer>,
    econ_pairs: [economy::Pair; 2],
}

impl Global {
    fn error(&mut self, msg: String) {
        self.error_count += 1;
        if self.errors.len() < 30 {
            self.errors.push(msg);
        }
    }
}

struct Shared {
    global: Mutex<Global>,
}

fn lock<T>(m: &Mutex<T>) -> std::sync::MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

fn is_contention(code: &str, message: &str) -> bool {
    crate::load_diagnostics::expected_load_error(code, message)
}

fn observe(shared: &Shared, world: &Mutex<World>, index: usize, msg: Option<&ServerMessage>) {
    let now = Instant::now();
    let mut w = lock(world);
    let Some(msg) = msg else {
        w.disconnected = true;
        if !w.closing {
            let mut g = lock(&shared.global);
            g.disconnects += 1;
            if g.errors.len() < 30 {
                g.errors
                    .push(format!("player {}: unexpected disconnect", index + 1));
            }
        }
        return;
    };
    w.trace.received(msg);
    if economy::enabled(index) {
        economy::record(&mut w, msg);
    }
    match msg {
        ServerMessage::WorldSnapshot {
            server_tick,
            entities,
            ..
        } => {
            w.tick = *server_tick;
            for e in entities {
                if e.entity_id == w.self_id {
                    w.position = e.position;
                    w.hp = e.hp;
                    w.max_hp = e.max_hp;
                    let dead = e.state == "dead";
                    if dead && !w.dead {
                        w.deaths += 1;
                    }
                    w.dead = dead;
                } else if let Some(n) = w.npcs.get_mut(&e.entity_id) {
                    n.position = e.position;
                    n.hp = e.hp;
                    n.state.clone_from(&e.state);
                }
            }
            let zone = w.zone;
            drop(w);
            let mut g = lock(&shared.global);
            if let Some((start, end)) = g.measuring {
                if now >= start && now <= end {
                    g.ticks
                        .entry(zone)
                        .or_default()
                        .entry(*server_tick)
                        .or_insert(now);
                }
            }
        }
        ServerMessage::ZoneTransfer {
            to_zone_id,
            position,
            ..
        } => {
            w.zone = *to_zone_id;
            w.position = *position;
            w.npcs.clear();
            w.objects.clear();
            w.loot.clear();
        }
        ServerMessage::Spawn {
            entity_id,
            kind,
            archetype,
            name,
            position,
            hp,
            max_hp,
            level,
            state,
            ..
        } if kind == "npc" => {
            w.npcs.insert(
                *entity_id,
                NpcSpawn {
                    entity_id: *entity_id,
                    archetype: archetype.clone(),
                    name: name.clone(),
                    position: *position,
                    hp: *hp,
                    max_hp: *max_hp,
                    level: *level,
                    state: state.clone(),
                },
            );
        }
        ServerMessage::Despawn { entity_id, .. } => {
            w.npcs.remove(entity_id);
        }
        ServerMessage::CombatEvent {
            source_id,
            target_id,
            kind,
            ..
        } if *source_id == w.self_id && kind == "death" && w.npcs.contains_key(target_id) => {
            let mut g = lock(&shared.global);
            if g.measuring
                .is_some_and(|(start, end)| now >= start && now <= end)
            {
                *g.counts[index].actions.entry(Action::Kill).or_default() += 1;
            }
        }
        ServerMessage::InventorySync { gold, bag, .. } => {
            w.gold = *gold;
            w.bag.clone_from(bag);
            w.inventory_seq += 1;
        }
        ServerMessage::WorldObjectSync { objects, .. } => {
            w.objects = objects.iter().map(|o| (o.object_id, o.clone())).collect();
        }
        ServerMessage::WorldObjectUpdate { object, .. } => {
            w.objects.insert(object.object_id, object.clone());
        }
        ServerMessage::CraftRecipesSync { recipes, .. } => w.recipes.clone_from(recipes),
        ServerMessage::CraftResult { success: true, .. } => w.crafted += 1,
        ServerMessage::QuestSync { quests } => {
            for q in quests {
                w.quests.insert(q.quest_id.clone(), q.status.clone());
            }
        }
        ServerMessage::LootSpawn {
            loot_id,
            owner_entity_id,
            position,
            ..
        } => {
            let seen_tick = w.tick;
            w.loot.insert(
                *loot_id,
                DropLoot {
                    owner: *owner_entity_id,
                    position: *position,
                    seen_tick,
                },
            );
        }
        ServerMessage::LootDespawn { loot_id, .. } => {
            w.loot.remove(loot_id);
        }
        ServerMessage::Error {
            code,
            message,
            command,
            request_id,
            ..
        } => {
            let text = format!("{code}: {message}");
            w.action_error = Some(text.clone());
            w.action_error_command = command.clone();
            w.action_error_request_id = request_id.clone();
            let mut g = lock(&shared.global);
            // #278 retry classification runs before #281's fatal check.
            let exempted =
                w.trace
                    .exempt_inventory_conflict(code, command.as_deref(), request_id.as_deref());
            if exempted || crate::client::is_inventory_economy_conflict(code, command.as_deref()) {
                // wait_for retries once and records a failure if the retry also conflicts.
            } else if is_contention(code, message) {
                *g.expected_races.entry(code.clone()).or_default() += 1;
            } else {
                let error = w.trace.unexpected(code, message, request_id.as_deref());
                // The bot will close its own connection; don't also count that as a disconnect.
                w.closing = true;
                g.error(error);
            }
        }
        ServerMessage::CharacterActionReject { action, reason, .. } => {
            lock(&shared.global)
                .error(format!("player {}: {action} rejected: {reason}", index + 1));
        }
        _ => {}
    }
}

struct Player {
    index: usize,
    name: String,
    client: HeadlessClient,
    world: Arc<Mutex<World>>,
    shared: Arc<Shared>,
    nonce: u64,
}

impl Drop for Player {
    fn drop(&mut self) {
        self.release_all();
    }
}

impl Player {
    fn alive(&self) -> bool {
        !lock(&self.world).dead
    }

    fn count(&self, action: Action) {
        *lock(&self.shared.global).counts[self.index]
            .actions
            .entry(action)
            .or_default() += 1;
    }

    fn release(&self, key: (u32, char, u64)) {
        let mut g = lock(&self.shared.global);
        if let Some(v) = g.claims.get_mut(&key) {
            v.retain(|i| *i != self.index);
            if v.is_empty() {
                g.claims.remove(&key);
            }
        }
    }

    fn release_all(&self) {
        let mut g = lock(&self.shared.global);
        g.claims.retain(|_, v| {
            v.retain(|i| *i != self.index);
            !v.is_empty()
        });
    }

    fn claim(&self, key: (u32, char, u64), limit: usize) -> bool {
        let mut g = lock(&self.shared.global);
        let v = g.claims.entry(key).or_default();
        if v.contains(&self.index) {
            return true;
        }
        if v.len() < limit {
            v.push(self.index);
            true
        } else {
            if v.is_empty() {
                g.claims.remove(&key);
            }
            false
        }
    }

    async fn ping(&mut self) -> Res<()> {
        self.nonce += 1;
        self.client.drain_background();
        self.client.ping(self.nonce, self.nonce).await?;
        Ok(())
    }

    async fn idle(&mut self, dur: Duration) -> Res<()> {
        let end = Instant::now() + dur;
        while Instant::now() < end {
            self.ping().await?;
            tokio::time::sleep(
                end.saturating_duration_since(Instant::now())
                    .min(Duration::from_millis(500)),
            )
            .await;
        }
        Ok(())
    }

    fn npc(&self, archetype: &str) -> Res<NpcSpawn> {
        lock(&self.world)
            .npcs
            .values()
            .find(|n| n.archetype == archetype)
            .cloned()
            .ok_or_else(|| format!("missing NPC archetype {archetype}"))
    }

    async fn walk(&mut self, target: Vec3, stop: f32) -> Res<()> {
        self.client.drain_background();
        let (id, trace) = {
            let w = lock(&self.world);
            (w.self_id, Arc::clone(&w.trace))
        };
        trace.step("WorldSnapshot while walking");
        let limit = Duration::from_secs(60);
        timeout_load(
            &trace,
            limit,
            "WorldSnapshot reaching walk destination",
            async {
                self.client
                    .walk_within_range(id, target, stop, 500)
                    .await
                    .map(|_| ())
            },
        )
        .await
    }

    async fn catalog(&mut self, vendor_id: u64) -> Res<(String, Vec<VendorCatalogItem>)> {
        let trace = Arc::clone(&lock(&self.world).trace);
        trace.step("VendorCatalog");
        self.client
            .expect_vendor_catalog(vendor_id, REPLY)
            .await
            .map_err(|e| {
                if e.starts_with("timed out") {
                    trace.timeout("VendorCatalog", REPLY)
                } else {
                    e
                }
            })
    }

    fn clear_error(&mut self) {
        let mut w = lock(&self.world);
        w.action_error = None;
        w.action_error_command = None;
        w.action_error_request_id = None;
    }

    async fn retry_inventory_conflict(&mut self) -> Res<()> {
        let trace = Arc::clone(&lock(&self.world).trace);
        if !trace.has_pending_retry() {
            return Ok(());
        }
        {
            let mut w = lock(&self.world);
            if w.action_error
                .as_deref()
                .is_some_and(|e| e.starts_with("economy_conflict: "))
            {
                w.action_error = None;
            }
        }
        tokio::time::sleep(Duration::from_millis(250)).await;
        if let Some(e) = trace.fatal() {
            return Err(e);
        }
        if let Some(frame) = trace.pending_retry() {
            self.client.send_raw_bytes(&frame).await?;
        }
        if let Some(e) = trace.fatal() {
            return Err(e);
        }
        Ok(())
    }

    /// Wait for a state change recorded by the background reader.
    /// Returns false for a recoverable gameplay rejection.
    async fn wait_for(&mut self, what: &str, done: impl Fn(&World) -> bool) -> Res<bool> {
        let deadline = Instant::now() + REPLY;
        let trace = Arc::clone(&lock(&self.world).trace);
        trace.step(what);
        loop {
            let inventory_conflict = {
                let mut w = lock(&self.world);
                let conflict = w.action_error.as_deref().is_some_and(|e| {
                    let code = e.split_once(": ").map(|x| x.0).unwrap_or("");
                    crate::client::is_inventory_economy_conflict(
                        code,
                        w.action_error_command.as_deref(),
                    )
                });
                if conflict {
                    w.action_error.take().zip(w.action_error_command.take())
                } else {
                    None
                }
            };
            if let Some((e, command)) = inventory_conflict {
                let message = e.split_once(": ").map(|x| x.1).unwrap_or("");
                let request_id = lock(&self.world).action_error_request_id.take();
                let retried = self
                    .client
                    .retry_inventory_conflict(
                        "economy_conflict",
                        message,
                        Some(&command),
                        request_id.as_deref(),
                    )
                    .await;
                match retried {
                    Ok(true) => continue,
                    Ok(false) => {
                        lock(&self.shared.global)
                            .error(format!("player {}: server error {e}", self.index + 1));
                        return Err(format!("{what}: {e}"));
                    }
                    Err(err) => {
                        lock(&self.shared.global)
                            .error(format!("player {}: server error {e}", self.index + 1));
                        return Err(format!("{what}: {err}"));
                    }
                }
            }
            self.retry_inventory_conflict().await?;
            {
                let mut w = lock(&self.world);
                if let Some(e) = trace.fatal() {
                    return Err(e);
                }
                // The background reader may have received a conflict since the retry check.
                if trace.has_pending_retry() {
                    continue;
                }
                if done(&w) {
                    trace.finish_inventory();
                    return Ok(true);
                }
                if let Some(e) = w.action_error.take() {
                    let code = e.split(':').next().unwrap_or("");
                    let message = e.split_once(": ").map(|x| x.1).unwrap_or("");
                    if is_contention(code, message) {
                        trace.finish_inventory();
                        return Ok(false);
                    }
                    return Err(format!("{what}: {e}"));
                }
                if w.disconnected {
                    return Err(format!("{what}: disconnected"));
                }
            }
            let remaining = deadline.saturating_duration_since(Instant::now());
            if remaining.is_zero() {
                return Err(trace.timeout(what, REPLY));
            }
            match self
                .client
                .recv(remaining.min(Duration::from_millis(250)))
                .await
            {
                Ok(Some(_)) => {}
                Ok(None) => return Err(format!("{what}: connection closed")),
                Err(e) if e.starts_with("timed out") => {}
                Err(e) => return Err(e),
            }
        }
    }

    async fn wait_initial(&mut self, zone: u32) -> Res<()> {
        self.wait_for("zone state", |w| {
            w.zone == zone
                && !w.npcs.is_empty()
                && !w.objects.is_empty()
                && !w.recipes.is_empty()
                && w.inventory_seq > 0
        })
        .await?;
        // The first Spawn can arrive before the remaining NPC roster.
        self.ping().await?;
        tokio::time::sleep(Duration::from_millis(100)).await;
        Ok(())
    }

    async fn warmup(&mut self, target_zone: u32) -> Res<()> {
        self.wait_initial(1).await?;
        let aldric = self.npc("quest_giver")?;
        let dummy = self.npc("training_dummy")?;
        let id = lock(&self.world).self_id;

        self.walk(aldric.position, 3.0).await?;
        self.client
            .quest_accept(aldric.entity_id, "training_grounds")
            .await?;
        self.wait_for("training quest acceptance", |w| {
            w.quests.contains_key("training_grounds")
        })
        .await?;

        for _ in 0..3 {
            self.client.drain_background();
            super::hit_training_dummy(&mut self.client, id, &dummy).await?;
            self.idle(Duration::from_millis(1_700)).await?;
        }
        self.walk(aldric.position, 3.0).await?;
        self.clear_error();
        self.client
            .quest_turn_in(aldric.entity_id, "training_grounds")
            .await?;
        self.wait_for("training quest reward", |w| w.gold >= 10)
            .await?;

        if target_zone == 2 {
            self.client.drain_background();
            let trace = Arc::clone(&lock(&self.world).trace);
            timeout_load(
                &trace,
                Duration::from_secs(90),
                "ZoneTransfer to zone 2",
                m18_transfer_zone(&mut self.client, id, 2, &mut [], &mut self.nonce),
            )
            .await?;
            self.wait_initial(2).await?;
        }
        Ok(())
    }

    async fn fight(&mut self) -> Res<()> {
        let (zone, me_pos, id) = {
            let w = lock(&self.world);
            (w.zone, w.position, w.self_id)
        };

        // Four Zone 2 players cooperate against one stalker.
        let mut candidates: Vec<NpcSpawn> = lock(&self.world)
            .npcs
            .values()
            .filter(|n| {
                n.state == "alive"
                    && n.hp > 0
                    && matches!(
                        n.archetype.as_str(),
                        "timber_wolf" | "wild_boar" | "ashen_stalker"
                    )
            })
            .cloned()
            .collect();
        if zone == 2 {
            let g = lock(&self.shared.global);
            candidates.sort_by(|a, b| {
                let active = |n: &NpcSpawn| g.claims.contains_key(&(zone, 'm', n.entity_id));
                active(b).cmp(&active(a)).then_with(|| {
                    me_pos
                        .planar_distance(&a.position)
                        .total_cmp(&me_pos.planar_distance(&b.position))
                })
            });
        } else {
            candidates.sort_by(|a, b| {
                me_pos
                    .planar_distance(&a.position)
                    .total_cmp(&me_pos.planar_distance(&b.position))
            });
        }
        let Some(npc) = candidates.into_iter().find(|n| {
            self.claim(
                (zone, 'm', n.entity_id),
                if zone == 2 {
                    PLAYERS - ZONE_1_PLAYERS
                } else {
                    1
                },
            )
        }) else {
            return Ok(());
        };
        let key = (zone, 'm', npc.entity_id);
        let result = if zone == 1 {
            self.client.drain_background();
            let mut healed = false;
            let trace = Arc::clone(&lock(&self.world).trace);
            trace.step("NPC death and ProgressionUpdate");
            let r = timeout_load(
                &trace,
                Duration::from_secs(60),
                "NPC death and ProgressionUpdate",
                fight_and_kill_npc(&mut self.client, id, &npc, &mut healed),
            )
            .await;
            match r {
                Ok(_) => Ok(()),
                Err(e) => {
                    let w = lock(&self.world);
                    if w.dead && !w.disconnected {
                        Ok(())
                    } else {
                        Err(format!("{}: {e}", npc.name))
                    }
                }
            }
        } else {
            self.coop_fight(&npc).await
        };
        self.release(key);
        result?;
        self.collect_loot().await
    }

    async fn coop_fight(&mut self, npc: &NpcSpawn) -> Res<()> {
        let end = Instant::now() + Duration::from_secs(25);
        let mut next_attack = Instant::now();
        let mut next_heal = Instant::now();
        self.client.select_target(Some(npc.entity_id)).await?;
        while Instant::now() < end {
            let (pos, hp, max_hp, dead, target) = {
                let w = lock(&self.world);
                (
                    w.position,
                    w.hp,
                    w.max_hp,
                    w.dead,
                    w.npcs.get(&npc.entity_id).cloned(),
                )
            };
            if dead {
                return Ok(());
            }
            let Some(t) = target else { return Ok(()) };
            if t.state == "dead" || t.hp == 0 {
                return Ok(());
            }
            let dist = pos.planar_distance(&t.position);
            let now = Instant::now();
            if hp * 10 < max_hp * 6 && now >= next_heal && now >= next_attack {
                self.client.use_ability("second_wind", None).await?;
                next_heal = now + Duration::from_millis(12_300);
                next_attack = now + Duration::from_millis(1_200);
            } else if dist <= 3.0 && now >= next_attack {
                self.client
                    .use_ability("heroic_strike", Some(t.entity_id))
                    .await?;
                next_attack = now + Duration::from_millis(1_700);
            } else if dist > 2.5 {
                self.client
                    .send_move(1, 0, 0, pos.yaw_toward(&t.position), true)
                    .await?;
            }
            tokio::time::sleep(Duration::from_millis(50)).await;
            self.client.drain_background();
        }
        Ok(())
    }

    async fn collect_loot(&mut self) -> Res<()> {
        loop {
            if !self.alive() {
                return Ok(());
            }
            let choice = {
                let w = lock(&self.world);
                w.loot
                    .iter()
                    .filter(|(_, l)| {
                        l.owner == w.self_id
                            || (w.tick >= l.seen_tick + 620
                                && w.position.planar_distance(&l.position) < 25.0)
                    })
                    .min_by(|(_, a), (_, b)| {
                        let own_a = a.owner != w.self_id;
                        let own_b = b.owner != w.self_id;
                        own_a.cmp(&own_b).then_with(|| {
                            w.position
                                .planar_distance(&a.position)
                                .total_cmp(&w.position.planar_distance(&b.position))
                        })
                    })
                    .map(|(id, l)| (w.zone, *id, l.clone()))
            };
            let Some((zone, loot_id, loot)) = choice else {
                return Ok(());
            };
            let key = (zone, 'l', loot_id);
            if !self.claim(key, 1) {
                // Another player is collecting this shared drop.
                return Ok(());
            }
            self.walk(loot.position, 2.5).await?;
            if !lock(&self.world).loot.contains_key(&loot_id) {
                self.release(key);
                continue;
            }
            self.clear_error();
            let before = lock(&self.world).inventory_seq;
            self.client.loot_pickup(loot_id).await?;
            let ok = self
                .wait_for("loot pickup", |w| w.inventory_seq > before)
                .await;
            self.release(key);
            if ok? {
                self.count(Action::Loot);
            }
        }
    }

    async fn harvest(&mut self, preferred: usize) -> Res<bool> {
        let (zone, pos, mut nodes) = {
            let w = lock(&self.world);
            (
                w.zone,
                w.position,
                w.objects
                    .values()
                    .filter(|o| o.kind == "harvest_node" && o.state == "ready")
                    .cloned()
                    .collect::<Vec<_>>(),
            )
        };
        nodes.sort_by(|a, b| {
            pos.planar_distance(&a.position)
                .total_cmp(&pos.planar_distance(&b.position))
        });
        // Spread simultaneous players across nearby nodes.
        if preferred % 2 == 1 && nodes.len() > 1 {
            nodes.swap(0, 1);
        }
        let Some(node) = nodes
            .into_iter()
            .find(|o| self.claim((zone, 'h', o.object_id), 1))
        else {
            return Ok(false);
        };
        let key = (zone, 'h', node.object_id);
        self.walk(node.position, 1.5).await?;
        let ready = lock(&self.world)
            .objects
            .get(&node.object_id)
            .is_some_and(|o| o.state == "ready");
        if !ready {
            self.release(key);
            return Ok(false);
        }
        self.clear_error();
        let before = lock(&self.world).inventory_seq;
        self.client.world_object_interact(node.object_id).await?;
        let ok = self.wait_for("harvest", |w| w.inventory_seq > before).await;
        self.release(key);
        if ok? {
            self.count(Action::Harvest);
            return Ok(true);
        }
        Ok(false)
    }

    fn available_recipe(&self) -> Option<(WorldObjectEntry, CraftRecipeDef)> {
        let w = lock(&self.world);
        w.recipes.iter().find_map(|r| {
            let enough = r
                .ingredients
                .iter()
                .all(|i| super::m18_bag_count(&w.bag, &i.item_id) >= i.quantity);
            if !enough {
                return None;
            }
            w.objects
                .values()
                .find(|o| {
                    o.kind == "crafting_station"
                        && o.station_kind.as_deref() == Some(r.station_kind.as_str())
                })
                .map(|o| (o.clone(), r.clone()))
        })
    }

    async fn craft(&mut self) -> Res<()> {
        while let Some((station, recipe)) = self.available_recipe() {
            if !self.alive() {
                break;
            }
            self.walk(station.position, 2.5).await?;
            self.clear_error();
            let (crafted, inv) = {
                let w = lock(&self.world);
                (w.crafted, w.inventory_seq)
            };
            self.client
                .craft_request(station.object_id, &recipe.recipe_id)
                .await?;
            if self
                .wait_for("craft", |w| w.crafted > crafted && w.inventory_seq > inv)
                .await?
            {
                self.count(Action::Craft);
            } else {
                break;
            }
            tokio::time::sleep(Duration::from_millis(100)).await;
        }
        Ok(())
    }

    async fn vendor(&mut self, cycle: usize) -> Res<()> {
        let vendor = self.npc("vendor")?;
        self.walk(vendor.position, 3.0).await?;
        self.clear_error();
        let vendor_id = vendor.entity_id;
        self.client.vendor_catalog_request(vendor_id).await?;
        let (_, catalog) = self.catalog(vendor_id).await?;

        // Keep only partial crafting reagents for one cycle; otherwise sell everything.
        let slots = lock(&self.world).bag.clone();
        for slot in slots {
            let is_reagent = matches!(
                slot.item_id.as_str(),
                "silverleaf_herb" | "ashen_cap_mushroom" | "iron_ore"
            );
            if is_reagent && cycle % 2 == 0 {
                continue;
            }
            self.clear_error();
            let before = lock(&self.world).inventory_seq;
            self.client
                .vendor_sell(vendor_id, slot.slot, slot.quantity)
                .await?;
            if self
                .wait_for("vendor sell", |w| w.inventory_seq > before)
                .await?
            {
                self.count(Action::Sell);
            }
        }

        let (gold, bag) = {
            let w = lock(&self.world);
            (w.gold, w.bag.clone())
        };
        let mut cheapest: Vec<&VendorCatalogItem> = catalog
            .iter()
            .filter(|i| i.buy_price > 0 && u64::from(i.buy_price) <= gold)
            .collect();
        // Preserve some gold when possible by preferring inexpensive items.
        cheapest.sort_by_key(|i| i.buy_price);
        let affordable_low: Vec<&VendorCatalogItem> = cheapest.iter().copied().take(2).collect();
        if affordable_low.is_empty() {
            return Ok(());
        }
        let item = affordable_low[cycle % affordable_low.len()].clone();
        // Leave room for future purchases; buy only when the purchase is sustainable,
        // or when this player has not yet made a purchase.
        let bought = lock(&self.shared.global).counts[self.index]
            .actions
            .get(&Action::Buy)
            .copied()
            .unwrap_or(0);
        if bought > 0 && gold < u64::from(item.buy_price) * 2 && bag.is_empty() {
            // Loot income will replenish gold. Continue selling loot meanwhile.
            return Ok(());
        }

        self.clear_error();
        let before = lock(&self.world).inventory_seq;
        self.client.vendor_buy(vendor_id, &item.item_id, 1).await?;
        if self
            .wait_for("vendor buy", |w| w.inventory_seq > before)
            .await?
        {
            self.count(Action::Buy);
        }
        Ok(())
    }

    async fn recover(&mut self) -> Res<()> {
        let limit = Duration::from_secs(60);
        let deadline = Instant::now() + limit;
        let trace = Arc::clone(&lock(&self.world).trace);
        trace.step("health recovery");
        loop {
            if Instant::now() >= deadline {
                let w = lock(&self.world);
                if !w.dead && w.hp * 10 >= w.max_hp * 7 {
                    return Ok(());
                }
                return Err(trace.timeout("health recovery", limit));
            }
            let (dead, hp, max_hp) = {
                let w = lock(&self.world);
                (w.dead, w.hp, w.max_hp)
            };
            if !dead && hp * 10 >= max_hp * 7 {
                return Ok(());
            }
            if lock(&self.world).disconnected {
                return Err("disconnected while recovering".into());
            }
            self.idle(Duration::from_millis(500)).await?;
        }
    }
}

#[derive(Debug, Default, PartialEq)]
struct TickStats {
    total: usize,
    raw_over_50: usize,
    over_budget: usize,
    p50: f64,
    p95: f64,
    p99: f64,
    max: f64,
}

impl TickStats {
    fn percent(&self) -> f64 {
        if self.total == 0 {
            100.0
        } else {
            100.0 * self.over_budget as f64 / self.total as f64
        }
    }
}

fn percentile(sorted: &[f64], p: f64) -> f64 {
    if sorted.is_empty() {
        return 0.0;
    }
    let rank = (p * sorted.len() as f64).ceil() as usize;
    sorted[rank.saturating_sub(1).min(sorted.len() - 1)]
}

fn stats(samples: &[f64], over_budget: usize, extra_total: usize) -> TickStats {
    let mut sorted = samples.to_vec();
    sorted.sort_by(f64::total_cmp);
    TickStats {
        total: samples.len() + extra_total,
        raw_over_50: sorted.iter().filter(|v| **v > BUDGET_MS).count(),
        over_budget,
        p50: percentile(&sorted, 0.50),
        p95: percentile(&sorted, 0.95),
        p99: percentile(&sorted, 0.99),
        max: sorted.last().copied().unwrap_or(0.0),
    }
}

/// Estimate tick cadence from snapshot arrivals.
/// Normal arrivals are spaced by 50 ms, so small jitter must not count as an overrun.
fn snapshot_stats(ticks: &BTreeMap<u64, Instant>) -> TickStats {
    let entries: Vec<_> = ticks.iter().collect();
    let mut samples = Vec::new();
    let mut over = 0;
    let mut missing = 0;
    for pair in entries.windows(2) {
        let (a, ta) = pair[0];
        let (b, tb) = pair[1];
        let ms = tb.saturating_duration_since(*ta).as_secs_f64() * 1000.0;
        samples.push(ms);
        let gap = b.saturating_sub(*a).saturating_sub(1) as usize;
        missing += gap;
        if ms > BUDGET_MS + SNAPSHOT_JITTER_MS {
            over += gap.max(1);
        }
    }
    stats(&samples, over, missing)
}

fn strip_ansi(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let mut chars = s.chars().peekable();
    while let Some(c) = chars.next() {
        if c == '\u{1b}' && chars.peek() == Some(&'[') {
            chars.next();
            for n in chars.by_ref() {
                if ('@'..='~').contains(&n) {
                    break;
                }
            }
        } else {
            out.push(c);
        }
    }
    out
}

fn field<'a>(line: &'a str, name: &str) -> Option<&'a str> {
    line.split_whitespace().find_map(|part| {
        let (k, v) = part.split_once('=')?;
        (k == name).then(|| v.trim_matches('"'))
    })
}

#[derive(Debug, Clone, PartialEq)]
struct Commit {
    operation: String,
    ms: f64,
    timestamp: String,
}

#[derive(Debug, Default)]
struct LogStats {
    slow: Vec<Commit>,
    fast_commits: usize,
    server_ticks: Vec<f64>,
    errors: Vec<String>,
    parse_errors: usize,
}

impl LogStats {
    fn sort(&mut self) {
        self.slow.sort_by(|a, b| b.ms.total_cmp(&a.ms));
    }
}

fn parse_logs(text: &str, mut classify: impl FnMut(usize, &str) -> bool) -> LogStats {
    let mut out = LogStats::default();
    for (i, raw) in text.lines().enumerate() {
        let line = strip_ansi(raw);
        if !classify(i, &line) {
            continue;
        }
        if line.contains("WARN") && line.contains("slow SQLite commit") {
            match field(&line, "duration_ms")
                .and_then(|v| v.parse::<f64>().ok())
                .filter(|v| v.is_finite() && *v >= 0.0)
            {
                Some(ms) => {
                    if ms > 10.0 {
                        out.slow.push(Commit {
                            operation: field(&line, "operation").unwrap_or("unknown").to_string(),
                            ms,
                            timestamp: line.split_whitespace().next().unwrap_or("").to_string(),
                        });
                    }
                }
                None => out.parse_errors += 1,
            }
        } else if line.contains("SQLite commit") {
            out.fast_commits += 1;
        }
        if line.contains("server tick timing") {
            match field(&line, "busy_ms")
                .and_then(|v| v.parse::<f64>().ok())
                .filter(|v| v.is_finite() && *v >= 0.0)
            {
                Some(ms) => out.server_ticks.push(ms),
                None => out.parse_errors += 1,
            }
        }
        if line.split_whitespace().nth(1) == Some("ERROR") || line.contains("panicked at") {
            out.errors.push(line);
        }
    }
    out.sort();
    out
}

fn file_len(path: &PathBuf) -> Res<u64> {
    std::fs::metadata(path)
        .map(|m| m.len())
        .map_err(|e| format!("cannot read server log {}: {e}", path.display()))
}

fn read_from(path: &PathBuf, offset: u64) -> Res<String> {
    let mut f =
        File::open(path).map_err(|e| format!("cannot open server log {}: {e}", path.display()))?;
    if f.metadata().map_err(|e| e.to_string())?.len() < offset {
        return Err("server log was truncated or replaced during the run".into());
    }
    f.seek(SeekFrom::Start(offset)).map_err(|e| e.to_string())?;
    let mut bytes = Vec::new();
    f.read_to_end(&mut bytes).map_err(|e| e.to_string())?;
    Ok(String::from_utf8_lossy(&bytes).into_owned())
}

fn read_range(path: &PathBuf, start: u64, end: u64) -> Res<String> {
    let len = end
        .checked_sub(start)
        .ok_or("server log was truncated or replaced during the run")?;
    let mut f = File::open(path).map_err(|e| e.to_string())?;
    f.seek(SeekFrom::Start(start)).map_err(|e| e.to_string())?;
    let mut bytes = Vec::new();
    f.take(len)
        .read_to_end(&mut bytes)
        .map_err(|e| e.to_string())?;
    if bytes.len() as u64 != len {
        return Err("server log was truncated or replaced during the run".into());
    }
    Ok(String::from_utf8_lossy(&bytes).into_owned())
}

/// Check that the supplied log belongs to a file-backed test server on this port.
fn check_log_identity(path: &PathBuf, port: u16) -> Res<()> {
    let text = read_from(path, 0)?;
    let startup = text
        .lines()
        .rev()
        .map(strip_ansi)
        .find(|l| l.contains("starting Aethervale server"))
        .ok_or_else(|| {
            "server log has no 'starting Aethervale server' line; pass the test server's complete log"
                .to_string()
        })?;
    let bind = field(&startup, "bind").ok_or("server startup log has no bind address")?;
    let bind_port = bind.rsplit(':').next().and_then(|p| p.parse::<u16>().ok());
    if bind_port != Some(port) {
        return Err(format!(
            "server log belongs to {bind}, but the harness is targeting port {port}"
        ));
    }
    if field(&startup, "db_path") == Some(":memory:") {
        return Err(
            "server uses :memory:; this load check requires an on-disk test database".into(),
        );
    }
    Ok(())
}

async fn target_port(addr: &str) -> Res<u16> {
    let addrs = tokio::net::lookup_host(addr)
        .await
        .map_err(|e| format!("cannot resolve {addr}: {e}"))?;
    let mut port = None;
    for a in addrs {
        if a.port() == 7777 {
            return Err(
                "m20_tick_load refuses port 7777 (live server); use a separate test instance"
                    .into(),
            );
        }
        port = Some(a.port());
    }
    port.ok_or_else(|| format!("no address resolved for {addr}"))
}

fn base36(mut n: u64) -> String {
    const DIGITS: &[u8] = b"0123456789abcdefghijklmnopqrstuvwxyz";
    let mut out = Vec::new();
    loop {
        out.push(DIGITS[(n % 36) as usize] as char);
        n /= 36;
        if n == 0 {
            break;
        }
    }
    out.iter().rev().collect()
}

async fn create_player(addr: &str, index: usize, run: &str, shared: Arc<Shared>) -> Res<Player> {
    let trace = crate::load_diagnostics::LoadTrace::new(index);
    create_player_inner(addr, index, run, shared, Arc::clone(&trace))
        .await
        .map_err(|e| {
            trace.fatal().unwrap_or_else(|| {
                if e.contains("last message received:") {
                    e
                } else {
                    trace.context(e, "login")
                }
            })
        })
}

async fn create_player_inner(
    addr: &str,
    index: usize,
    run: &str,
    shared: Arc<Shared>,
    trace: Arc<crate::load_diagnostics::LoadTrace>,
) -> Res<Player> {
    let name = format!("TL{run}x{index}");
    let email = format!("{}@qa.aethervale.test", name.to_ascii_lowercase());
    let start = Instant::now();
    let mut client = loop {
        trace.step("connecting to server");
        let mut c = HeadlessClient::connect(addr).await?;
        c.enable_load_trace(Arc::clone(&trace));
        if c.peer_addr()?.port() == 7777 {
            return Err("m20_tick_load refuses port 7777".into());
        }
        trace.step("HelloAck");
        c.handshake().await?;
        trace.step("AuthOk");
        c.send(&ClientMessage::AuthRegister {
            email: email.clone(),
            password: "QaPassword123!".into(),
        })
        .await?;
        let received = match c.recv(Duration::from_secs(10)).await {
            Err(e) if e.starts_with("timed out") => {
                return Err(trace.timeout("AuthOk", Duration::from_secs(10)));
            }
            other => other?,
        };
        match received {
            Some(ServerMessage::AuthOk { characters, .. }) if characters.is_empty() => break c,
            Some(ServerMessage::AuthReject { reason }) if reason == "rate_limited" => {
                if start.elapsed() > Duration::from_secs(180) {
                    return Err("authentication remained rate limited for 180 s".into());
                }
                println!(
                    "Auth rate limited while creating player {}; retrying in 5 s",
                    index + 1
                );
                drop(c);
                tokio::time::sleep(Duration::from_secs(5)).await;
            }
            other => {
                return Err(format!(
                    "expected a fresh account for {email}, got {other:?}"
                ))
            }
        }
    };
    trace.step("CharacterCreated");
    let character = client
        .create_character(&name, "warrior", CharacterAppearance::default())
        .await
        .map_err(|e| {
            if e.starts_with("timed out") {
                trace.timeout("CharacterCreated", Duration::from_secs(3))
            } else {
                e
            }
        })?;
    trace.step("LoginOk");
    let info = client
        .enter_world(character.character_id)
        .await
        .map_err(|e| {
            if e.starts_with("timed out") {
                trace.timeout("LoginOk", Duration::from_secs(3))
            } else {
                e
            }
        })?;
    let world = Arc::new(Mutex::new(World {
        zone: info.zone_id,
        self_id: info.entity_id,
        position: info.position,
        hp: info.hp,
        max_hp: info.max_hp,
        dead: false,
        deaths: 0,
        tick: info.server_tick,
        npcs: BTreeMap::new(),
        objects: BTreeMap::new(),
        recipes: Vec::new(),
        gold: 0,
        bag: Vec::new(),
        inventory_seq: 0,
        quests: HashMap::new(),
        loot: BTreeMap::new(),
        crafted: 0,
        action_error: None,
        action_error_command: None,
        action_error_request_id: None,
        trace,
        disconnected: false,
        closing: false,
        economy_events: std::collections::VecDeque::new(),
    }));
    let ws = Arc::clone(&world);
    let ss = Arc::clone(&shared);
    client.start_background_reader(Box::new(move |msg| observe(&ss, &ws, index, msg)))?;
    // Covers every in-world wait, including partner barriers and shared helpers.
    // The server's gate idle timeout is 5 s; this sends after 1 s without a frame.
    client.start_keepalive()?;
    Ok(Player {
        index,
        name,
        client,
        world,
        shared,
        nonce: 100_000,
    })
}

async fn timeout_load<T>(
    trace: &crate::load_diagnostics::LoadTrace,
    limit: Duration,
    what: &str,
    future: impl std::future::Future<Output = Res<T>>,
) -> Res<T> {
    tokio::time::timeout(limit, future)
        .await
        .map_err(|_| trace.timeout(what, limit))?
}

async fn run_player(p: Player, target_zone: u32) -> Res<()> {
    let index = p.index;
    let trace = Arc::clone(&lock(&p.world).trace);
    let shared = Arc::clone(&p.shared);
    let result = tokio::select! {
        biased;
        error = trace.failed() => Err(error),
        result = run_player_inner(p, target_zone) => result,
    };
    if result.is_err() {
        // The inner task has been dropped, so its connection is closed.
        let mut g = lock(&shared.global);
        if economy::enabled(index) {
            g.econ_pairs[(index - 12) / 2].failed.get_or_insert(index);
        }
        if g.measuring.is_none() {
            g.setup_failed = true;
        }
    }
    result
}

async fn run_player_inner(mut p: Player, target_zone: u32) -> Res<()> {
    let mut setup = p.warmup(target_zone).await;
    if setup.is_ok() && economy::enabled(p.index) {
        setup = p.prepare_economy().await;
    }
    if let Err(e) = setup {
        lock(&p.shared.global).setup_failed = true;
        return Err(format!("setup: {e}"));
    }
    lock(&p.shared.global).ready[p.index] = true;

    // The coordinator bounds this barrier with its overall setup deadline.
    lock(&p.world).trace.step("waiting for all players ready");
    let (_, end) = loop {
        {
            let g = lock(&p.shared.global);
            if g.setup_failed || g.close {
                lock(&p.world).closing = true;
                return Ok(());
            }
            if let Some(window) = g.measuring {
                break window;
            }
        }
        p.idle(Duration::from_millis(200)).await?;
    };

    let result = async {
        if economy::enabled(p.index) {
            let r = p.run_economy(end).await;
            if r.is_err() {
                economy::mark_failed(&p);
            }
            return r;
        }
        let mut cycle = p.index;
        while Instant::now() < end {
            p.release_all();
            let deaths_before = lock(&p.world).deaths;
            let step = async {
                p.recover().await?;
                p.collect_loot().await?;
                p.fight().await?;
                if p.alive() {
                    p.harvest(cycle).await?;
                }
                if p.alive() {
                    p.craft().await?;
                }
                if p.alive() {
                    p.vendor(cycle).await?;
                }
                Ok::<(), String>(())
            };
            tokio::select! {
                biased;
                _ = tokio::time::sleep_until(end) => break,
                r = step => {
                    if let Err(e) = r {
                        let w = lock(&p.world);
                        // Dying is normal gameplay; resume after respawning.
                        if w.deaths == deaths_before || w.disconnected {
                            return Err(e);
                        }
                    }
                }
            }
            cycle += 1;
            // Yield to other clients even if no resources are available.
            tokio::task::yield_now().await;
        }
        Ok::<(), String>(())
    }
    .await;
    p.release_all();
    lock(&p.world).trace.step("final Pong");

    let final_check = p.ping().await;
    {
        let mut g = lock(&p.shared.global);
        if final_check.is_ok() {
            g.verified += 1;
        }
        g.finished += 1;
    }
    // Remain connected until the coordinator ends the run, even if this bot
    // stopped early. The coordinator limits shutdown after requesting close.
    loop {
        if lock(&p.shared.global).close {
            break;
        }
        if !lock(&p.world).disconnected {
            if let Err(e) = p.idle(Duration::from_millis(300)).await {
                lock(&p.world).closing = false;
                return Err(e);
            }
        } else {
            break;
        }
    }
    {
        let mut w = lock(&p.world);
        // Preserve any disconnect that already happened; ignore the intentional close.
        w.closing = true;
    }
    result?;
    final_check
}

struct AbortTasks(Vec<tokio::task::JoinHandle<Res<()>>>);

impl Drop for AbortTasks {
    fn drop(&mut self) {
        for t in &self.0 {
            t.abort();
        }
    }
}

pub async fn run(addr: &str, options: Options) -> Res<()> {
    let port = target_port(addr).await?;
    check_log_identity(&options.server_log, port)?;
    let log_start = file_len(&options.server_log)?;
    let shared = Arc::new(Shared {
        global: Mutex::new(Global {
            counts: vec![Counts::default(); PLAYERS],
            ready: vec![false; PLAYERS],
            ..Global::default()
        }),
    });

    let unique = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as u64;
    let run_id = base36(unique);
    let mut tasks = AbortTasks(Vec::new());
    let mut worlds: Vec<Arc<Mutex<World>>> = Vec::new();

    println!(
        "Creating {PLAYERS} fresh characters ({ZONE_1_PLAYERS} in Zone 1, {} in Zone 2)...",
        PLAYERS - ZONE_1_PLAYERS
    );
    for i in 0..PLAYERS {
        if lock(&shared.global).setup_failed {
            break;
        }
        match create_player(addr, i, &run_id, Arc::clone(&shared)).await {
            Ok(p) => {
                worlds.push(Arc::clone(&p.world));
                let zone = if i < ZONE_1_PLAYERS { 1 } else { 2 };
                tasks.0.push(tokio::spawn(run_player(p, zone)));
            }
            Err(e) => {
                let mut g = lock(&shared.global);
                g.error(format!("player {} login: {e}", i + 1));
                g.setup_failed = true;
                break;
            }
        }
    }

    let setup_deadline = Instant::now() + Duration::from_secs(120);
    loop {
        {
            let mut g = lock(&shared.global);
            // A task that ends during setup cannot become ready.
            if tasks.0.iter().any(|t| t.is_finished()) {
                g.setup_failed = true;
            }
            if g.setup_failed {
                break;
            }
            if g.ready.iter().all(|r| *r) {
                break;
            }
            if Instant::now() >= setup_deadline {
                g.error("timed out waiting for all 20 players to finish setup".into());
                g.setup_failed = true;
                break;
            }
        }
        tokio::time::sleep(Duration::from_millis(100)).await;
    }

    let setup_ok = !lock(&shared.global).setup_failed;
    let mut measure_start = log_start;
    let mut measure_end = log_start;
    let mut elapsed = 0.0;

    if setup_ok {
        let start = Instant::now();
        let duration = Duration::from_secs(options.duration_secs);
        let end = start + duration;
        measure_start = file_len(&options.server_log)?;
        lock(&shared.global).measuring = Some((start, end));
        println!(
            "All {PLAYERS} players are ready; measuring for {} s...",
            options.duration_secs
        );

        loop {
            if Instant::now() >= end || tasks.0.iter().all(|t| t.is_finished()) {
                break;
            }
            tokio::time::sleep(Duration::from_millis(100)).await;
        }
        measure_end = file_len(&options.server_log)?;
        elapsed = start.elapsed().as_secs_f64();

        let check_deadline = Instant::now() + Duration::from_secs(5);
        loop {
            let done = {
                let g = lock(&shared.global);
                g.finished
            };
            let finished_tasks = tasks.0.iter().filter(|t| t.is_finished()).count();
            if done + finished_tasks >= PLAYERS || Instant::now() >= check_deadline {
                break;
            }
            tokio::time::sleep(Duration::from_millis(100)).await;
        }
    }

    lock(&shared.global).close = true;
    if !setup_ok {
        // Setup may still be walking; aborting below closes those connections.
        for w in &worlds {
            lock(w).closing = true;
        }
    }
    let close_deadline = Instant::now() + Duration::from_secs(3);
    while tasks.0.iter().any(|t| !t.is_finished()) && Instant::now() < close_deadline {
        tokio::time::sleep(Duration::from_millis(50)).await;
    }
    for (i, w) in worlds.iter().enumerate() {
        if !tasks.0[i].is_finished() {
            lock(w).closing = true;
            if setup_ok {
                lock(&shared.global).error(format!("player {} did not shut down cleanly", i + 1));
            }
            tasks.0[i].abort();
        }
    }
    for (i, task) in tasks.0.iter_mut().enumerate() {
        match task.await {
            Ok(Ok(())) => {}
            Ok(Err(e)) => {
                let mut g = lock(&shared.global);
                // Server errors and disconnects recorded by the observer are retained;
                // the resulting action failure provides context.
                g.error(format!("player {}: {e}", i + 1));
            }
            Err(e) if e.is_cancelled() => {}
            Err(e) => lock(&shared.global).error(format!("player {}: task failed: {e}", i + 1)),
        }
    }
    // Allow the server to log final saves.
    tokio::time::sleep(Duration::from_millis(500)).await;

    let mut log_failure = Vec::new();
    let all_text = match read_from(&options.server_log, log_start) {
        Ok(t) => t,
        Err(e) => {
            log_failure.push(e);
            String::new()
        }
    };
    let mut measured = LogStats::default();
    if setup_ok {
        match read_from(&options.server_log, measure_start) {
            Ok(_) => match read_range(&options.server_log, measure_start, measure_end) {
                Ok(text) => measured = parse_logs(&text, |_, _| true),
                Err(e) => log_failure.push(e),
            },
            Err(e) => log_failure.push(e),
        }
    }
    let whole = parse_logs(&all_text, |_, _| true);

    let g = lock(&shared.global);
    let empty = BTreeMap::new();
    // Zone 1 has the most players. All zones advance in the same server loop.
    let observed = g
        .ticks
        .iter()
        .max_by_key(|(zone, ticks)| (ticks.len(), std::cmp::Reverse(**zone)))
        .map(|(_, t)| t)
        .unwrap_or(&empty);

    let exact = !measured.server_ticks.is_empty();
    let tick = if exact {
        let over = measured
            .server_ticks
            .iter()
            .filter(|v| **v > BUDGET_MS)
            .count();
        stats(&measured.server_ticks, over, 0)
    } else {
        snapshot_stats(observed)
    };

    let mut failures = Vec::new();
    if !setup_ok {
        failures.push("not all 20 players completed setup".to_string());
    }
    if tick.total == 0 {
        failures.push("no ticks measured".to_string());
    }
    if tick.percent() >= 1.0 {
        failures.push(format!(
            "over-budget ticks {:.2}% (required < 1%)",
            tick.percent()
        ));
    }
    if options.require_server_ticks && !exact {
        failures.push("server tick timing logs were required but not found".to_string());
    }
    if setup_ok {
        let expected = elapsed * 20.0;
        if (tick.total as f64) < expected * 0.95 {
            failures.push(format!(
                "only {} ticks measured; expected about {:.0}",
                tick.total, expected
            ));
        }
    }
    if setup_ok && elapsed + 0.1 < options.duration_secs as f64 {
        failures.push(format!(
            "load ended after {elapsed:.1} s; requested {} s",
            options.duration_secs
        ));
    }
    let server_errors = whole.errors.len();
    if g.error_count > 0 || server_errors > 0 {
        failures.push(format!(
            "errors: client {}, server log {}",
            g.error_count, server_errors
        ));
    }
    if g.disconnects > 0 {
        failures.push(format!("{} unexpected disconnect(s)", g.disconnects));
    }
    if whole.parse_errors > 0 {
        failures.push(format!(
            "{} unparseable timing log line(s)",
            whole.parse_errors
        ));
    }
    failures.extend(log_failure);

    let mut totals = BTreeMap::<Action, u64>::new();
    for c in &g.counts {
        for (a, n) in &c.actions {
            *totals.entry(*a).or_default() += n;
        }
    }
    if setup_ok {
        for a in Action::ALL {
            if totals.get(&a).copied().unwrap_or(0) == 0 {
                failures.push(format!("no successful {} during the load", a.name()));
            }
        }
        economy::check(&g, &mut failures);
        if g.verified != PLAYERS {
            failures.push(format!(
                "{} of {PLAYERS} players passed the final connection check",
                g.verified
            ));
        }
    }

    println!("\n================ m20_tick_load summary ================");
    println!("Target:                 {addr}");
    println!(
        "Players ready / final:  {}/{} ready, {}/{} connected at end",
        g.ready.iter().filter(|r| **r).count(),
        PLAYERS,
        g.verified,
        PLAYERS
    );
    println!("Measured duration:      {elapsed:.1} s");
    if exact {
        println!("Tick measurement:       server log (busy time per tick)");
    } else {
        println!(
            "Tick measurement:       WorldSnapshot arrival intervals (estimate; execution time unavailable)"
        );
    }
    println!("Total ticks:            {}", tick.total);
    if exact {
        println!("Ticks over 50 ms:       {}", tick.raw_over_50);
    } else {
        println!(
            "Intervals over 50 ms:   {} (includes normal scheduling jitter)",
            tick.raw_over_50
        );
    }
    if exact {
        println!(
            "Over-budget ticks:      {} ({:.2}%; limit < 1%)",
            tick.over_budget,
            tick.percent()
        );
    } else {
        println!(
            "Over-budget ticks:      {} ({:.2}%; limit < 1%; interval > {:.0} ms allows {:.0} ms jitter)",
            tick.over_budget,
            tick.percent(),
            BUDGET_MS + SNAPSHOT_JITTER_MS,
            SNAPSHOT_JITTER_MS
        );
    }
    println!(
        "Tick time ms:           p50 {:.2} | p95 {:.2} | p99 {:.2} | max {:.2}",
        tick.p50, tick.p95, tick.p99, tick.max
    );
    println!(
        "Commits over 10 ms:     {} measured; {} including setup and logout",
        measured.slow.len(),
        whole.slow.len()
    );
    if measured.fast_commits + measured.slow.len() > 0 && measured.fast_commits > 0 {
        let n = measured.fast_commits + measured.slow.len();
        println!(
            "All logged commits:     {n} ({:.1}/s)",
            n as f64 / elapsed.max(0.001)
        );
    } else {
        println!("All logged commits:     unavailable (enable persistence debug logging)");
    }
    if whole.slow.is_empty() {
        println!("Slowest commits:        none over 10 ms");
    } else {
        println!("Slowest commits (>10 ms, whole run):");
        for c in whole.slow.iter().take(5) {
            println!("  {:.2} ms  {}  {}", c.ms, c.operation, c.timestamp);
        }
    }
    let actions: Vec<String> = Action::ALL
        .iter()
        .map(|a| format!("{} {}", a.name(), totals.get(a).copied().unwrap_or(0)))
        .collect();
    println!("Actions:                {}", actions.join(" | "));
    for zone in [1, 2] {
        let mut z = BTreeMap::<Action, u64>::new();
        for (i, c) in g.counts.iter().enumerate() {
            if (i < ZONE_1_PLAYERS) == (zone == 1) {
                for (a, n) in &c.actions {
                    *z.entry(*a).or_default() += n;
                }
            }
        }
        let vals: Vec<String> = Action::ALL
            .iter()
            .map(|a| format!("{} {}", a.name(), z.get(a).copied().unwrap_or(0)))
            .collect();
        println!("  Zone {zone}:               {}", vals.join(" | "));
    }
    economy::print(&g);
    let deaths: u64 = worlds.iter().map(|w| lock(w).deaths).sum();
    println!("Player deaths:          {deaths}");
    println!(
        "Errors:                 {} client | {} server log",
        g.error_count, server_errors
    );
    println!("Unexpected disconnects: {}", g.disconnects);
    let races: usize = g.expected_races.values().sum();
    println!("Contention responses:   {races} {:?}", g.expected_races);
    for e in g.errors.iter().chain(whole.errors.iter().take(10)) {
        println!("  - {e}");
    }
    if failures.is_empty() {
        println!("RESULT: PASS");
    } else {
        println!("RESULT: FAIL");
        for f in &failures {
            println!("  * {f}");
        }
    }
    println!("=======================================================");
    if failures.is_empty() {
        Ok(())
    } else {
        Err(failures.join("; "))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_slow_commits_ansi_and_server_ticks() {
        let log = concat!(
            "2026-12-30T12:35:32.110731Z  WARN aethervale_server::persistence: slow SQLite commit operation=\"save_character\" duration_ms=12.5\n",
            "\u{1b}[33m2026-12-30T12:35:33.000000Z  WARN\u{1b}[0m aethervale_server::persistence: slow SQLite commit operation=\"craft\" duration_ms=31.25\n",
            "2026-12-30T12:35:33.000000Z DEBUG aethervale_server::persistence: SQLite commit operation=\"harvest\" duration_ms=0.5\n",
            "2026-12-30T12:35:33.000000Z DEBUG aethervale_server::zone: server tick timing tick=7 busy_ms=51.5\n",
            "2026-12-30T12:35:33.000000Z ERROR aethervale_server::persistence: failed save\n",
        );
        let p = parse_logs(log, |_, _| true);
        assert_eq!(p.slow.len(), 2);
        assert_eq!(p.slow[0].operation, "craft");
        assert_eq!(p.slow[0].ms, 31.25);
        assert_eq!(p.fast_commits, 1);
        assert_eq!(p.server_ticks, vec![51.5]);
        assert_eq!(p.errors.len(), 1);
    }

    #[test]
    fn snapshot_measurement_ignores_jitter_and_detects_stalls() {
        let start = Instant::now();
        let mut ticks = BTreeMap::new();
        for (i, ms) in [0, 51, 100, 151, 251].iter().enumerate() {
            ticks.insert(i as u64 + 1, start + Duration::from_millis(*ms));
        }
        let s = snapshot_stats(&ticks);
        assert_eq!(s.total, 4);
        assert_eq!(s.raw_over_50, 3);
        assert_eq!(s.over_budget, 1);
        assert_eq!(s.max, 100.0);
        assert_eq!(s.percent(), 25.0);
    }

    #[test]
    fn malformed_timing_is_not_silently_ignored() {
        let p = parse_logs(
            "2026-12-30T12:35:32Z WARN x: slow SQLite commit operation=\"craft\" duration_ms=bad",
            |_, _| true,
        );
        assert_eq!(p.parse_errors, 1);
    }

    async fn test_player(index: usize) -> (Player, tokio::net::TcpStream) {
        let listener = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = listener.local_addr().unwrap().to_string();
        let mut client = HeadlessClient::connect(&addr).await.unwrap();
        let (peer, _) = listener.accept().await.unwrap();
        let trace = crate::load_diagnostics::LoadTrace::new(index);
        client.enable_load_trace(Arc::clone(&trace));
        let world = Arc::new(Mutex::new(World {
            zone: 1,
            self_id: 1,
            position: Vec3 {
                x: 0.0,
                y: 0.0,
                z: 0.0,
            },
            hp: 100,
            max_hp: 100,
            dead: false,
            deaths: 0,
            tick: 0,
            npcs: BTreeMap::new(),
            objects: BTreeMap::new(),
            recipes: Vec::new(),
            gold: 0,
            bag: Vec::new(),
            inventory_seq: 0,
            quests: HashMap::new(),
            loot: BTreeMap::new(),
            crafted: 0,
            action_error: None,
            action_error_command: None,
            action_error_request_id: None,
            trace,
            disconnected: false,
            closing: false,
            economy_events: std::collections::VecDeque::new(),
        }));
        let shared = Arc::new(Shared {
            global: Mutex::new(Global {
                counts: vec![Counts::default(); PLAYERS],
                ready: vec![false; PLAYERS],
                ..Global::default()
            }),
        });
        let ws = Arc::clone(&world);
        let ss = Arc::clone(&shared);
        client
            .start_background_reader(Box::new(move |msg| observe(&ss, &ws, index, msg)))
            .unwrap();
        (
            Player {
                index,
                name: "test".into(),
                client,
                world,
                shared,
                nonce: 0,
            },
            peer,
        )
    }

    async fn server_send(peer: &mut tokio::net::TcpStream, value: serde_json::Value) {
        use tokio::io::AsyncWriteExt;
        let frame = crate::protocol::encode_frame(&serde_json::to_vec(&value).unwrap()).unwrap();
        peer.write_all(&frame).await.unwrap();
    }

    #[tokio::test]
    async fn unexpected_error_stops_load_bot_during_setup() {
        let (p, mut peer) = test_player(12).await;
        let shared = Arc::clone(&p.shared);
        let world = Arc::clone(&p.world);
        let task = tokio::spawn(run_player(p, 1));
        server_send(
            &mut peer,
            serde_json::json!({
                "type": "Error",
                "code": "economy_conflict",
                "message": "trade conflict",
                "request_id": "r1"
            }),
        )
        .await;
        let e = tokio::time::timeout(Duration::from_secs(2), task)
            .await
            .expect("bot must fail without waiting for a timeout")
            .unwrap()
            .unwrap_err();
        assert!(e.contains("player 13"), "{e}");
        assert!(e.contains("economy_conflict: trade conflict"), "{e}");
        assert!(e.contains("step: "), "{e}");
        assert!(lock(&shared.global).setup_failed);
        assert_eq!(lock(&shared.global).econ_pairs[0].failed, Some(12));
        assert!(lock(&world).trace.fatal().is_some());
    }

    #[tokio::test]
    async fn expected_contention_is_recoverable_and_fatal_error_survives_clear() {
        let (mut p, _peer) = test_player(0).await;
        let contention = ServerMessage::Error {
            zone_epoch: None,
            code: "loot_not_found".into(),
            message: "loot already taken".into(),
            restock_seconds: None,
            request_id: None,
            command: None,
        };
        observe(&p.shared, &p.world, 0, Some(&contention));
        assert!(!p.wait_for("loot pickup", |_| false).await.unwrap());
        assert_eq!(lock(&p.shared.global).error_count, 0);

        let unexpected = ServerMessage::Error {
            zone_epoch: None,
            code: "economy_conflict".into(),
            message: "busy".into(),
            restock_seconds: None,
            request_id: None,
            command: None,
        };
        observe(&p.shared, &p.world, 0, Some(&unexpected));
        p.clear_error();
        observe(&p.shared, &p.world, 0, Some(&contention));
        let e = p.wait_for("vendor buy", |_| true).await.unwrap_err();
        assert!(
            e.contains("player 1: unexpected Error economy_conflict: busy"),
            "{e}"
        );
        assert!(e.contains("step: loot pickup"), "{e}");
    }

    #[tokio::test]
    async fn timeout_names_expected_message_and_last_received_message() {
        let (mut p, mut peer) = test_player(14).await;
        p.client
            .send(&ClientMessage::TradeRequest {
                target_entity_id: 2,
            })
            .await
            .unwrap();
        server_send(
            &mut peer,
            serde_json::json!({
                "type": "TradeInvited",
                "zone_epoch": 0,
                "trade_id": 7,
                "from_entity_id": 2,
                "from_name": "Partner",
                "expires_in_ms": 1000
            }),
        )
        .await;
        server_send(
            &mut peer,
            serde_json::json!({
                "type": "Pong",
                "nonce": 1,
                "client_time_ms": 1,
                "server_tick": 1
            }),
        )
        .await;
        loop {
            let m = p
                .client
                .recv(Duration::from_secs(2))
                .await
                .unwrap()
                .unwrap();
            if matches!(m, ServerMessage::Pong { .. }) {
                break;
            }
        }
        p.client.drain_background();
        let trace = Arc::clone(&lock(&p.world).trace);
        trace.step("trade opened");
        let e = p
            .client
            .recv_until(Duration::from_millis(30), |_| None::<()>)
            .await
            .unwrap_err();
        assert!(e.contains("waiting for matching server message"), "{e}");
        assert!(e.contains("player 15"), "{e}");
        assert!(e.contains("step: trade opened"), "{e}");
        assert!(e.contains("last command: TradeRequest"), "{e}");
        assert!(e.contains("last message received: Pong"), "{e}");
        assert!(e.contains("TradeInvited"), "{e}");

        let e = p.wait_for("trade inventory", |_| false).await.unwrap_err();
        assert!(e.contains("waiting for trade inventory"), "{e}");
        assert!(e.contains("last message received: Pong"), "{e}");
    }

    async fn peer_receive(peer: &mut tokio::net::TcpStream) -> serde_json::Value {
        use tokio::io::AsyncReadExt;
        tokio::time::timeout(Duration::from_secs(3), async {
            let len = peer.read_u32().await.unwrap();
            let mut payload = vec![0; len as usize];
            peer.read_exact(&mut payload).await.unwrap();
            serde_json::from_slice(&payload).unwrap()
        })
        .await
        .expect("client should send a frame")
    }

    fn conflict_error(code: &str, request_id: Option<&str>) -> ServerMessage {
        let mut value = serde_json::json!({
            "type": "Error",
            "code": code,
            "message": "test rejection"
        });
        if let Some(id) = request_id {
            value["request_id"] = id.into();
        }
        serde_json::from_value(value).unwrap()
    }

    #[tokio::test]
    async fn matching_inventory_conflict_is_exempt_and_retried_once() {
        for kind in [
            "LootPickup",
            "ItemEquip",
            "ItemUnequip",
            "ItemUse",
            "ItemDrop",
            "WorldObjectInteract",
            "CraftRequest",
            "QuestTurnIn",
        ] {
            let (mut p, mut peer) = test_player(0).await;
            let command = serde_json::json!({"type": kind, "request_id": "inv-1"});
            p.client.send_json_exact(&command).await.unwrap();
            assert_eq!(peer_receive(&mut peer).await, command);

            let error = conflict_error("economy_conflict", Some("inv-1"));
            observe(&p.shared, &p.world, 0, Some(&error));
            let trace = Arc::clone(&lock(&p.world).trace);
            assert!(trace.fatal().is_none(), "{kind}");
            assert_eq!(lock(&p.shared.global).error_count, 0);

            let start = std::time::Instant::now();
            p.retry_inventory_conflict().await.unwrap();
            assert!(start.elapsed() >= Duration::from_millis(250));
            assert_eq!(peer_receive(&mut peer).await, command);
            assert!(lock(&p.world).action_error.is_none());

            observe(&p.shared, &p.world, 0, Some(&error));
            assert!(
                trace.fatal().is_some(),
                "second conflict must be fatal: {kind}"
            );
        }
    }

    async fn assert_error_fatal(command: serde_json::Value, code: &str, request_id: Option<&str>) {
        let (mut p, _peer) = test_player(0).await;
        p.client.send_json_exact(&command).await.unwrap();
        observe(
            &p.shared,
            &p.world,
            0,
            Some(&conflict_error(code, request_id)),
        );
        let w = lock(&p.world);
        let fatal = w.trace.fatal().expect("error must be fatal");
        assert!(fatal.contains(code), "{fatal}");
        assert!(!w.trace.has_pending_retry());
        assert_eq!(lock(&p.shared.global).error_count, 1);
    }

    #[tokio::test]
    async fn inventory_conflict_with_nonmatching_id_is_fatal() {
        assert_error_fatal(
            serde_json::json!({"type": "LootPickup", "request_id": "inv-1"}),
            "economy_conflict",
            Some("inv-2"),
        )
        .await;
        assert_error_fatal(
            serde_json::json!({"type": "VendorBuy", "request_id": "inv-1"}),
            "economy_conflict",
            Some("inv-1"),
        )
        .await;
        // An action completed by its waiter is no longer in flight.
        let (mut p, _peer) = test_player(0).await;
        p.client
            .send_json_exact(&serde_json::json!({"type": "ItemUse", "request_id": "done"}))
            .await
            .unwrap();
        assert!(p.wait_for("item use", |_| true).await.unwrap());
        observe(
            &p.shared,
            &p.world,
            0,
            Some(&conflict_error("economy_conflict", Some("done"))),
        );
        assert!(lock(&p.world).trace.fatal().is_some());
    }

    #[tokio::test]
    async fn inventory_conflict_without_id_is_fatal() {
        assert_error_fatal(
            serde_json::json!({"type": "LootPickup", "request_id": "inv-1"}),
            "economy_conflict",
            None,
        )
        .await;
        assert_error_fatal(
            serde_json::json!({"type": "LootPickup", "loot_id": 1}),
            "economy_conflict",
            None,
        )
        .await;
        assert_error_fatal(
            serde_json::json!({"type": "LootPickup", "loot_id": 1}),
            "economy_conflict",
            Some("inv-1"),
        )
        .await;
    }

    #[tokio::test]
    async fn other_error_with_matching_inventory_id_is_fatal() {
        assert_error_fatal(
            serde_json::json!({"type": "ItemUse", "request_id": "inv-1"}),
            "inventory_full",
            Some("inv-1"),
        )
        .await;
    }

    #[tokio::test]
    async fn partner_barrier_wait_sends_periodic_keepalive_pings() {
        let (mut p, mut peer) = test_player(12).await;
        p.client.start_keepalive().unwrap();
        let shared = Arc::clone(&p.shared);
        let start = std::time::Instant::now();
        let task = tokio::spawn(async move {
            let result = p.econ_barrier().await;
            (p, result)
        });
        let mut times = Vec::new();
        for _ in 0..2 {
            let frame = peer_receive(&mut peer).await;
            assert_eq!(frame["type"], "Ping", "{frame}");
            times.push(start.elapsed());
        }
        assert!(times[0] >= Duration::from_millis(900), "{times:?}");
        assert!(times[0] < Duration::from_secs(2), "{times:?}");
        let gap = times[1] - times[0];
        assert!(gap >= Duration::from_millis(900), "{times:?}");
        assert!(gap < Duration::from_secs(2), "{times:?}");

        lock(&shared.global).econ_pairs[0].barrier[1] = 1;
        let (_p, result) = tokio::time::timeout(Duration::from_secs(2), task)
            .await
            .unwrap()
            .unwrap();
        result.unwrap();
    }
}
