//! Dedicated single-thread persistence worker for off-tick economy and mail I/O (#253).
//!
//! All vendor, trade, mail send/claim/return/delete, party-overflow commits,
//! mail reads/counts/lists/blocks, 60 s mail expiry sweeps, and economy-record
//! purges are dispatched to this worker over an unbounded channel so the 20 Hz
//! tick thread never blocks on SQLite.
//!
//! Results are returned in strict FIFO order and applied at the start of the
//! next tick. Each commit job carries its `EconomyInFlight` guard all the way
//! into its `EconomyJobResult`, so the in-flight marker remains active until
//! after the tick thread finishes applying the result to in-memory state.

use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{mpsc, Arc};
use std::thread::JoinHandle;
use std::time::Duration;

#[cfg(test)]
use tokio::sync::oneshot;

use crate::persistence::{
    CharacterRecord, CharacterStore, EconomyCharacterWrite, EconomyCommit, EconomyCommitOutcome,
    EconomyExtraOperation, EconomyInFlight, MailBlockOutcome, MailClaimOutcome, MailClaimRequest,
    MailCounts, MailDeleteOutcome, MailDetailRow, MailExpiryResult, MailListPage,
    MailReturnOutcome, MailSendOutcome, MailSendRequest, PersistenceError, PurgeStats,
    SystemMailInsert, VendorStockWrite,
};
use crate::protocol::{BagSlotEntry, ErrorCode, Vec3, MAX_GOLD};

/// Optional test/gate delay env var (milliseconds, off by default).
pub const ECONOMY_COMMIT_DELAY_ENV: &str = "AETHERVALE_ECONOMY_COMMIT_DELAY_MS";

fn read_commit_delay_from_env() -> u64 {
    std::env::var(ECONOMY_COMMIT_DELAY_ENV)
        .ok()
        .and_then(|v| v.trim().parse::<u64>().ok())
        .unwrap_or(0)
}

#[derive(Clone)]
pub(super) struct LimitedStockCheck {
    pub(super) npc_entity_id: u64,
    pub(super) item_id: &'static str,
    pub(super) per_player: u32,
    pub(super) quantity: u32,
    pub(super) now_unix: i64,
    pub(super) restock_seconds: i64,
}

pub(super) enum VendorBuyWorkerOutcome {
    Commit(Result<EconomyCommitOutcome, PersistenceError>),
    SoldOut { restock_seconds: u32 },
    StockLoadFailed,
}

pub(super) enum MailClaimWorkerOutcome {
    Commit(Result<MailClaimOutcome, PersistenceError>),
    Replayed,
    ConflictingRequestId,
    MailNotFound,
    GoldCap,
    InventoryFull,
    LookupFailed(PersistenceError),
}

pub(super) enum IdempotencyFallbackOutcome {
    Replayed,
    ConflictingRequestId,
    FallbackError { code: ErrorCode, message: String },
    LookupFailed(PersistenceError),
}

#[allow(clippy::large_enum_variant)]
pub(super) enum EconomyJob {
    VendorBuy {
        zone_id: u32,
        entity_id: u64,
        character_id: i64,
        npc_entity_id: u64,
        item_id: &'static str,
        request_id: String,
        next_gold: u32,
        next_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        commit: EconomyCommit,
        limited_stock: Option<LimitedStockCheck>,
        in_flight: Option<EconomyInFlight>,
    },
    VendorSell {
        zone_id: u32,
        entity_id: u64,
        character_id: i64,
        npc_entity_id: u64,
        sold_item_id: String,
        request_id: String,
        next_gold: u32,
        next_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        commit: EconomyCommit,
        in_flight: Option<EconomyInFlight>,
    },
    TradeSettle {
        zone_id: u32,
        trade_id: u64,
        player_a: u64,
        player_b: u64,
        cid_a: i64,
        cid_b: i64,
        conf_a_req_id: String,
        conf_b_req_id: String,
        settling_eid: u64,
        settling_req_id: String,
        next_a_gold: u32,
        next_a_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        next_b_gold: u32,
        next_b_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        commit: EconomyCommit,
        extra: EconomyExtraOperation,
        in_flight: Option<EconomyInFlight>,
    },
    MailSend {
        zone_id: u32,
        entity_id: u64,
        sender_id: i64,
        request_id: String,
        next_gold: u32,
        next_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        assets_changed: bool,
        req: MailSendRequest,
        in_flight: Option<EconomyInFlight>,
    },
    MailClaim {
        zone_id: u32,
        entity_id: u64,
        recipient_id: i64,
        mail_id: i64,
        request_id: String,
        payload: String,
        now_unix: i64,
        base_record: CharacterRecord,
        seq: i64,
        base_seq: i64,
        in_flight: Option<EconomyInFlight>,
    },
    MailReturn {
        zone_id: u32,
        entity_id: u64,
        actor_id: i64,
        mail_id: i64,
        request_id: String,
        payload: String,
        now_unix: i64,
        in_flight: Option<EconomyInFlight>,
    },
    MailDelete {
        zone_id: u32,
        entity_id: u64,
        actor_id: i64,
        mail_id: i64,
        request_id: String,
        payload: String,
        now_unix: i64,
        in_flight: Option<EconomyInFlight>,
    },
    PartyOverflow {
        zone_id: u32,
        npc_entity_id: u64,
        kill_pos: Vec3,
        gold_total: u32,
        items: Vec<super::LootItem>,
        owner_entity_id: u64,
        affected_cids: Vec<i64>,
        updates: Vec<(u64, i64, u32)>,
        mailed_members: Vec<(u64, i64)>,
        commit: EconomyCommit,
        system_mails: Vec<SystemMailInsert>,
        in_flight: Option<EconomyInFlight>,
    },
    IdempotencyFallback {
        zone_id: u32,
        entity_id: u64,
        character_id: i64,
        request_id: String,
        payload: String,
        fallback_code: ErrorCode,
        fallback_message: String,
    },
    MailCounts {
        zone_id: Option<u32>,
        character_id: i64,
        only_if_unread: bool,
    },
    MailList {
        zone_id: u32,
        entity_id: u64,
        character_id: i64,
        page: u32,
    },
    MailRead {
        zone_id: u32,
        entity_id: u64,
        character_id: i64,
        mail_id: i64,
    },
    MailBlockList {
        zone_id: Option<u32>,
        entity_id: Option<u64>,
        character_id: i64,
    },
    MailBlock {
        zone_id: u32,
        entity_id: u64,
        character_id: i64,
        target_lower: String,
        blocked: bool,
        request_id: Option<String>,
    },
    MailExpirySweep {
        now_unix: i64,
        batch_limit: usize,
    },
    PurgeEconomyRecords {
        now_unix: i64,
    },
}

#[allow(clippy::large_enum_variant)]
pub(super) enum EconomyJobResult {
    VendorBuy {
        zone_id: u32,
        entity_id: u64,
        character_id: i64,
        npc_entity_id: u64,
        item_id: &'static str,
        request_id: String,
        next_gold: u32,
        next_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        outcome: VendorBuyWorkerOutcome,
        _in_flight: Option<EconomyInFlight>,
    },
    VendorSell {
        zone_id: u32,
        entity_id: u64,
        character_id: i64,
        npc_entity_id: u64,
        sold_item_id: String,
        request_id: String,
        next_gold: u32,
        next_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        outcome: Result<EconomyCommitOutcome, PersistenceError>,
        _in_flight: Option<EconomyInFlight>,
    },
    TradeSettle {
        zone_id: u32,
        trade_id: u64,
        player_a: u64,
        player_b: u64,
        cid_a: i64,
        cid_b: i64,
        conf_a_req_id: String,
        conf_b_req_id: String,
        settling_eid: u64,
        settling_req_id: String,
        next_a_gold: u32,
        next_a_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        next_b_gold: u32,
        next_b_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        outcome: Result<EconomyCommitOutcome, PersistenceError>,
        _in_flight: Option<EconomyInFlight>,
    },
    MailSend {
        zone_id: u32,
        entity_id: u64,
        sender_id: i64,
        request_id: String,
        next_gold: u32,
        next_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        assets_changed: bool,
        outcome: Result<MailSendOutcome, PersistenceError>,
        recipient_counts: Option<(i64, MailCounts)>,
        _in_flight: Option<EconomyInFlight>,
    },
    MailClaim {
        zone_id: u32,
        entity_id: u64,
        recipient_id: i64,
        mail_id: i64,
        request_id: String,
        next_gold: u32,
        next_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        assets_changed: bool,
        outcome: MailClaimWorkerOutcome,
        actor_counts: Option<MailCounts>,
        _in_flight: Option<EconomyInFlight>,
    },
    MailReturn {
        zone_id: u32,
        entity_id: u64,
        actor_id: i64,
        mail_id: i64,
        request_id: String,
        outcome: Result<MailReturnOutcome, PersistenceError>,
        actor_counts: Option<MailCounts>,
        sender_counts: Option<(i64, MailCounts)>,
        _in_flight: Option<EconomyInFlight>,
    },
    MailDelete {
        zone_id: u32,
        entity_id: u64,
        actor_id: i64,
        mail_id: i64,
        request_id: String,
        outcome: Result<MailDeleteOutcome, PersistenceError>,
        actor_counts: Option<MailCounts>,
        _in_flight: Option<EconomyInFlight>,
    },
    PartyOverflow {
        zone_id: u32,
        npc_entity_id: u64,
        kill_pos: Vec3,
        gold_total: u32,
        items: Vec<super::LootItem>,
        owner_entity_id: u64,
        affected_cids: Vec<i64>,
        updates: Vec<(u64, i64, u32)>,
        mailed_counts: Vec<(u64, i64, MailCounts)>,
        outcome: Result<EconomyCommitOutcome, PersistenceError>,
        _in_flight: Option<EconomyInFlight>,
    },
    IdempotencyFallback {
        zone_id: u32,
        entity_id: u64,
        request_id: String,
        outcome: IdempotencyFallbackOutcome,
    },
    MailCounts {
        zone_id: Option<u32>,
        character_id: i64,
        only_if_unread: bool,
        counts: Option<MailCounts>,
    },
    MailList {
        zone_id: u32,
        entity_id: u64,
        character_id: i64,
        page: u32,
        outcome: Result<MailListPage, PersistenceError>,
    },
    MailRead {
        zone_id: u32,
        entity_id: u64,
        character_id: i64,
        mail_id: i64,
        outcome: Result<Option<MailDetailRow>, PersistenceError>,
        actor_counts: Option<MailCounts>,
    },
    MailBlockList {
        zone_id: Option<u32>,
        entity_id: Option<u64>,
        character_id: i64,
        outcome: Result<Vec<String>, PersistenceError>,
    },
    MailBlock {
        zone_id: u32,
        entity_id: u64,
        character_id: i64,
        request_id: Option<String>,
        outcome: Result<MailBlockOutcome, PersistenceError>,
        blocks: Option<Result<Vec<String>, PersistenceError>>,
    },
    MailExpirySweep {
        outcome: Result<MailExpiryResult, PersistenceError>,
        returned_counts: Vec<(i64, MailCounts)>,
    },
    PurgeEconomyRecords {
        outcome: Result<PurgeStats, PersistenceError>,
    },
}

fn entries_to_bag(entries: &[BagSlotEntry]) -> [Option<super::BagSlot>; super::BAG_CAPACITY] {
    let mut bag: [Option<super::BagSlot>; super::BAG_CAPACITY] = Default::default();
    for e in entries {
        if (e.slot as usize) < super::BAG_CAPACITY {
            bag[e.slot as usize] = Some(super::BagSlot {
                item_id: e.item_id.clone(),
                quantity: e.quantity,
            });
        }
    }
    bag
}

fn try_add_item_to_bag(bag: &mut Vec<BagSlotEntry>, item_id: &str, mut qty: u32) -> u32 {
    let max_stack = crate::items::lookup_item(item_id)
        .map(|d| d.max_stack)
        .unwrap_or(1)
        .max(1);
    for entry in bag.iter_mut() {
        if entry.item_id == item_id && entry.quantity < max_stack {
            let space = max_stack - entry.quantity;
            let add = qty.min(space);
            entry.quantity += add;
            qty -= add;
            if qty == 0 {
                return 0;
            }
        }
    }
    for slot in 0..(crate::protocol::BAG_CAPACITY as u8) {
        if qty == 0 {
            break;
        }
        if bag.iter().any(|e| e.slot == slot) {
            continue;
        }
        let add = qty.min(max_stack);
        bag.push(BagSlotEntry {
            slot,
            item_id: item_id.to_string(),
            quantity: add,
        });
        qty -= add;
    }
    bag.sort_by_key(|e| e.slot);
    qty
}

impl EconomyJob {
    fn is_commit(&self) -> bool {
        matches!(
            self,
            Self::VendorBuy { .. }
                | Self::VendorSell { .. }
                | Self::TradeSettle { .. }
                | Self::MailSend { .. }
                | Self::MailClaim { .. }
                | Self::MailReturn { .. }
                | Self::MailDelete { .. }
                | Self::PartyOverflow { .. }
        )
    }

    pub(super) fn execute(
        self,
        store: &Arc<dyn CharacterStore>,
        commit_delay_ms: u64,
    ) -> EconomyJobResult {
        if commit_delay_ms > 0 && self.is_commit() {
            std::thread::sleep(Duration::from_millis(commit_delay_ms));
        }
        match self {
            Self::VendorBuy {
                zone_id,
                entity_id,
                character_id,
                npc_entity_id,
                item_id,
                request_id,
                next_gold,
                next_bag,
                mut commit,
                limited_stock,
                in_flight,
            } => {
                if let Some(ls) = limited_stock {
                    let stored =
                        match store.load_vendor_stock(character_id, ls.npc_entity_id, ls.item_id) {
                            Ok(s) => s,
                            Err(err) => {
                                tracing::error!(
                                    character_id,
                                    vendor_npc_id = ls.npc_entity_id,
                                    item_id = ls.item_id,
                                    error = %err,
                                    "failed to load vendor stock"
                                );
                                if let Some(cw) = commit.characters.first() {
                                    store.abort_save(cw.record.id, cw.seq);
                                }
                                return EconomyJobResult::VendorBuy {
                                    zone_id,
                                    entity_id,
                                    character_id,
                                    npc_entity_id,
                                    item_id,
                                    request_id,
                                    next_gold,
                                    next_bag,
                                    outcome: VendorBuyWorkerOutcome::StockLoadFailed,
                                    _in_flight: in_flight,
                                };
                            }
                        };
                    let (remaining, restock_seconds, existing_restock_at) = match stored {
                        Some(s) if s.restock_at > ls.now_unix => (
                            s.remaining.min(ls.per_player),
                            if s.remaining == 0 {
                                (s.restock_at - ls.now_unix).clamp(0, u32::MAX as i64) as u32
                            } else {
                                0
                            },
                            Some(s.restock_at),
                        ),
                        _ => (ls.per_player, 0, None),
                    };
                    if ls.quantity > remaining {
                        // Replay check before reporting sold_out!
                        if let Ok(Some(EconomyCommitOutcome::Replayed {
                            operation_id,
                            result_json,
                        })) =
                            store.lookup_economy_request(character_id, &request_id, &commit.payload)
                        {
                            if let Some(cw) = commit.characters.first() {
                                store.abort_save(cw.record.id, cw.seq);
                            }
                            return EconomyJobResult::VendorBuy {
                                zone_id,
                                entity_id,
                                character_id,
                                npc_entity_id,
                                item_id,
                                request_id,
                                next_gold,
                                next_bag,
                                outcome: VendorBuyWorkerOutcome::Commit(Ok(
                                    EconomyCommitOutcome::Replayed {
                                        operation_id,
                                        result_json,
                                    },
                                )),
                                _in_flight: in_flight,
                            };
                        }
                        if let Some(cw) = commit.characters.first() {
                            store.abort_save(cw.record.id, cw.seq);
                        }
                        let secs = if restock_seconds == 0 && remaining > 0 {
                            existing_restock_at
                                .map(|r| (r - ls.now_unix).clamp(0, u32::MAX as i64) as u32)
                                .unwrap_or(0)
                        } else {
                            restock_seconds
                        };
                        return EconomyJobResult::VendorBuy {
                            zone_id,
                            entity_id,
                            character_id,
                            npc_entity_id,
                            item_id,
                            request_id,
                            next_gold,
                            next_bag,
                            outcome: VendorBuyWorkerOutcome::SoldOut {
                                restock_seconds: secs,
                            },
                            _in_flight: in_flight,
                        };
                    }
                    let restock_at = existing_restock_at
                        .filter(|&r| r > ls.now_unix)
                        .unwrap_or_else(|| ls.now_unix + ls.restock_seconds);
                    if let Some(cw) = commit.characters.first_mut() {
                        cw.vendor_stock = Some(VendorStockWrite {
                            character_id,
                            npc_entity_id: ls.npc_entity_id,
                            item_id: ls.item_id.to_string(),
                            remaining: remaining - ls.quantity,
                            restock_at,
                        });
                    }
                }
                let outcome = VendorBuyWorkerOutcome::Commit(store.commit_economy(&commit));
                EconomyJobResult::VendorBuy {
                    zone_id,
                    entity_id,
                    character_id,
                    npc_entity_id,
                    item_id,
                    request_id,
                    next_gold,
                    next_bag,
                    outcome,
                    _in_flight: in_flight,
                }
            }
            Self::VendorSell {
                zone_id,
                entity_id,
                character_id,
                npc_entity_id,
                sold_item_id,
                request_id,
                next_gold,
                next_bag,
                commit,
                in_flight,
            } => {
                let outcome = store.commit_economy(&commit);
                EconomyJobResult::VendorSell {
                    zone_id,
                    entity_id,
                    character_id,
                    npc_entity_id,
                    sold_item_id,
                    request_id,
                    next_gold,
                    next_bag,
                    outcome,
                    _in_flight: in_flight,
                }
            }
            Self::TradeSettle {
                zone_id,
                trade_id,
                player_a,
                player_b,
                cid_a,
                cid_b,
                conf_a_req_id,
                conf_b_req_id,
                settling_eid,
                settling_req_id,
                next_a_gold,
                next_a_bag,
                next_b_gold,
                next_b_bag,
                commit,
                extra,
                in_flight,
            } => {
                let outcome = store.commit_economy_extended(&commit, &[extra], &[]);
                EconomyJobResult::TradeSettle {
                    zone_id,
                    trade_id,
                    player_a,
                    player_b,
                    cid_a,
                    cid_b,
                    conf_a_req_id,
                    conf_b_req_id,
                    settling_eid,
                    settling_req_id,
                    next_a_gold,
                    next_a_bag,
                    next_b_gold,
                    next_b_bag,
                    outcome,
                    _in_flight: in_flight,
                }
            }
            Self::MailSend {
                zone_id,
                entity_id,
                sender_id,
                request_id,
                next_gold,
                next_bag,
                assets_changed,
                req,
                in_flight,
            } => {
                let outcome = store.commit_mail_send(&req);
                let recipient_counts = match &outcome {
                    Ok(MailSendOutcome::Sent { recipient_id, .. }) => store
                        .mail_counts(*recipient_id)
                        .ok()
                        .map(|c| (*recipient_id, c)),
                    _ => None,
                };
                EconomyJobResult::MailSend {
                    zone_id,
                    entity_id,
                    sender_id,
                    request_id,
                    next_gold,
                    next_bag,
                    assets_changed,
                    outcome,
                    recipient_counts,
                    _in_flight: in_flight,
                }
            }
            Self::MailClaim {
                zone_id,
                entity_id,
                recipient_id,
                mail_id,
                request_id,
                payload,
                now_unix,
                mut base_record,
                seq,
                base_seq,
                in_flight,
            } => {
                match store.lookup_economy_request(recipient_id, &request_id, &payload) {
                    Ok(Some(EconomyCommitOutcome::Replayed { .. })) => {
                        store.abort_save(recipient_id, seq);
                        return EconomyJobResult::MailClaim {
                            zone_id,
                            entity_id,
                            recipient_id,
                            mail_id,
                            request_id,
                            next_gold: base_record.gold,
                            next_bag: entries_to_bag(&base_record.bag),
                            assets_changed: false,
                            outcome: MailClaimWorkerOutcome::Replayed,
                            actor_counts: None,
                            _in_flight: in_flight,
                        };
                    }
                    Ok(Some(EconomyCommitOutcome::ConflictingRequestId)) => {
                        store.abort_save(recipient_id, seq);
                        return EconomyJobResult::MailClaim {
                            zone_id,
                            entity_id,
                            recipient_id,
                            mail_id,
                            request_id,
                            next_gold: base_record.gold,
                            next_bag: entries_to_bag(&base_record.bag),
                            assets_changed: false,
                            outcome: MailClaimWorkerOutcome::ConflictingRequestId,
                            actor_counts: None,
                            _in_flight: in_flight,
                        };
                    }
                    Ok(_) => {}
                    Err(err) => {
                        store.abort_save(recipient_id, seq);
                        return EconomyJobResult::MailClaim {
                            zone_id,
                            entity_id,
                            recipient_id,
                            mail_id,
                            request_id,
                            next_gold: base_record.gold,
                            next_bag: entries_to_bag(&base_record.bag),
                            assets_changed: false,
                            outcome: MailClaimWorkerOutcome::LookupFailed(err),
                            actor_counts: None,
                            _in_flight: in_flight,
                        };
                    }
                }
                let mail = match store.peek_open_mail(recipient_id, mail_id) {
                    Ok(Some(m)) => m,
                    Ok(None) => {
                        store.abort_save(recipient_id, seq);
                        return EconomyJobResult::MailClaim {
                            zone_id,
                            entity_id,
                            recipient_id,
                            mail_id,
                            request_id,
                            next_gold: base_record.gold,
                            next_bag: entries_to_bag(&base_record.bag),
                            assets_changed: false,
                            outcome: MailClaimWorkerOutcome::MailNotFound,
                            actor_counts: None,
                            _in_flight: in_flight,
                        };
                    }
                    Err(err) => {
                        store.abort_save(recipient_id, seq);
                        return EconomyJobResult::MailClaim {
                            zone_id,
                            entity_id,
                            recipient_id,
                            mail_id,
                            request_id,
                            next_gold: base_record.gold,
                            next_bag: entries_to_bag(&base_record.bag),
                            assets_changed: false,
                            outcome: MailClaimWorkerOutcome::LookupFailed(err),
                            actor_counts: None,
                            _in_flight: in_flight,
                        };
                    }
                };
                let Some(new_gold) = base_record
                    .gold
                    .checked_add(mail.gold)
                    .filter(|&g| g <= MAX_GOLD)
                else {
                    store.abort_save(recipient_id, seq);
                    return EconomyJobResult::MailClaim {
                        zone_id,
                        entity_id,
                        recipient_id,
                        mail_id,
                        request_id,
                        next_gold: base_record.gold,
                        next_bag: entries_to_bag(&base_record.bag),
                        assets_changed: false,
                        outcome: MailClaimWorkerOutcome::GoldCap,
                        actor_counts: None,
                        _in_flight: in_flight,
                    };
                };
                base_record.gold = new_gold;
                for (item_id, qty) in &mail.items {
                    if try_add_item_to_bag(&mut base_record.bag, item_id, *qty) != 0 {
                        store.abort_save(recipient_id, seq);
                        return EconomyJobResult::MailClaim {
                            zone_id,
                            entity_id,
                            recipient_id,
                            mail_id,
                            request_id,
                            next_gold: base_record.gold,
                            next_bag: entries_to_bag(&base_record.bag),
                            assets_changed: false,
                            outcome: MailClaimWorkerOutcome::InventoryFull,
                            actor_counts: None,
                            _in_flight: in_flight,
                        };
                    }
                }
                let next_gold = base_record.gold;
                let next_bag = entries_to_bag(&base_record.bag);
                let assets_changed = mail.gold > 0 || !mail.items.is_empty();
                let req = MailClaimRequest {
                    mail_id,
                    recipient_write: EconomyCharacterWrite {
                        record: base_record,
                        seq,
                        base_seq,
                        vendor_stock: None,
                    },
                    expected_gold: mail.gold,
                    expected_items: mail.items,
                    request_id: request_id.clone(),
                    payload,
                    now_unix,
                };
                let commit_res = store.commit_mail_claim(&req);
                let actor_counts = if matches!(commit_res, Ok(MailClaimOutcome::Claimed { .. })) {
                    store.mail_counts(recipient_id).ok()
                } else {
                    None
                };
                EconomyJobResult::MailClaim {
                    zone_id,
                    entity_id,
                    recipient_id,
                    mail_id,
                    request_id,
                    next_gold,
                    next_bag,
                    assets_changed,
                    outcome: MailClaimWorkerOutcome::Commit(commit_res),
                    actor_counts,
                    _in_flight: in_flight,
                }
            }
            Self::MailReturn {
                zone_id,
                entity_id,
                actor_id,
                mail_id,
                request_id,
                payload,
                now_unix,
                in_flight,
            } => {
                let outcome =
                    store.commit_mail_return(actor_id, mail_id, &request_id, &payload, now_unix);
                let (actor_counts, sender_counts) = match &outcome {
                    Ok(MailReturnOutcome::Returned {
                        original_sender_id, ..
                    }) => (
                        store.mail_counts(actor_id).ok(),
                        store
                            .mail_counts(*original_sender_id)
                            .ok()
                            .map(|c| (*original_sender_id, c)),
                    ),
                    _ => (None, None),
                };
                EconomyJobResult::MailReturn {
                    zone_id,
                    entity_id,
                    actor_id,
                    mail_id,
                    request_id,
                    outcome,
                    actor_counts,
                    sender_counts,
                    _in_flight: in_flight,
                }
            }
            Self::MailDelete {
                zone_id,
                entity_id,
                actor_id,
                mail_id,
                request_id,
                payload,
                now_unix,
                in_flight,
            } => {
                let outcome =
                    store.commit_mail_delete(actor_id, mail_id, &request_id, &payload, now_unix);
                let actor_counts = if matches!(outcome, Ok(MailDeleteOutcome::Deleted)) {
                    store.mail_counts(actor_id).ok()
                } else {
                    None
                };
                EconomyJobResult::MailDelete {
                    zone_id,
                    entity_id,
                    actor_id,
                    mail_id,
                    request_id,
                    outcome,
                    actor_counts,
                    _in_flight: in_flight,
                }
            }
            Self::PartyOverflow {
                zone_id,
                npc_entity_id,
                kill_pos,
                gold_total,
                items,
                owner_entity_id,
                affected_cids,
                updates,
                mailed_members,
                commit,
                system_mails,
                in_flight,
            } => {
                let outcome = store.commit_economy_extended(&commit, &[], &system_mails);
                let mailed_counts = if matches!(outcome, Ok(EconomyCommitOutcome::Committed { .. }))
                {
                    mailed_members
                        .into_iter()
                        .filter_map(|(eid, cid)| store.mail_counts(cid).ok().map(|c| (eid, cid, c)))
                        .collect()
                } else {
                    Vec::new()
                };
                EconomyJobResult::PartyOverflow {
                    zone_id,
                    npc_entity_id,
                    kill_pos,
                    gold_total,
                    items,
                    owner_entity_id,
                    affected_cids,
                    updates,
                    mailed_counts,
                    outcome,
                    _in_flight: in_flight,
                }
            }
            Self::IdempotencyFallback {
                zone_id,
                entity_id,
                character_id,
                request_id,
                payload,
                fallback_code,
                fallback_message,
            } => {
                let outcome =
                    match store.lookup_economy_request(character_id, &request_id, &payload) {
                        Ok(Some(EconomyCommitOutcome::Replayed { .. })) => {
                            IdempotencyFallbackOutcome::Replayed
                        }
                        Ok(Some(EconomyCommitOutcome::ConflictingRequestId)) => {
                            IdempotencyFallbackOutcome::ConflictingRequestId
                        }
                        Ok(_) => IdempotencyFallbackOutcome::FallbackError {
                            code: fallback_code,
                            message: fallback_message,
                        },
                        Err(err) => IdempotencyFallbackOutcome::LookupFailed(err),
                    };
                EconomyJobResult::IdempotencyFallback {
                    zone_id,
                    entity_id,
                    request_id,
                    outcome,
                }
            }
            Self::MailCounts {
                zone_id,
                character_id,
                only_if_unread,
            } => {
                let counts = store.mail_counts(character_id).ok();
                EconomyJobResult::MailCounts {
                    zone_id,
                    character_id,
                    only_if_unread,
                    counts,
                }
            }
            Self::MailList {
                zone_id,
                entity_id,
                character_id,
                page,
            } => {
                let outcome = store.list_mail(character_id, page);
                EconomyJobResult::MailList {
                    zone_id,
                    entity_id,
                    character_id,
                    page,
                    outcome,
                }
            }
            Self::MailRead {
                zone_id,
                entity_id,
                character_id,
                mail_id,
            } => {
                let outcome = store.read_mail(character_id, mail_id);
                let actor_counts = if matches!(outcome, Ok(Some(_))) {
                    store.mail_counts(character_id).ok()
                } else {
                    None
                };
                EconomyJobResult::MailRead {
                    zone_id,
                    entity_id,
                    character_id,
                    mail_id,
                    outcome,
                    actor_counts,
                }
            }
            Self::MailBlockList {
                zone_id,
                entity_id,
                character_id,
            } => {
                let outcome = store.list_mail_blocks(character_id);
                EconomyJobResult::MailBlockList {
                    zone_id,
                    entity_id,
                    character_id,
                    outcome,
                }
            }
            Self::MailBlock {
                zone_id,
                entity_id,
                character_id,
                target_lower,
                blocked,
                request_id,
            } => {
                let outcome = store.set_mail_block(character_id, &target_lower, blocked);
                let blocks = if matches!(outcome, Ok(MailBlockOutcome::Updated)) {
                    Some(store.list_mail_blocks(character_id))
                } else {
                    None
                };
                EconomyJobResult::MailBlock {
                    zone_id,
                    entity_id,
                    character_id,
                    request_id,
                    outcome,
                    blocks,
                }
            }
            Self::MailExpirySweep {
                now_unix,
                batch_limit,
            } => {
                let outcome = store.process_expired_mail(now_unix, batch_limit);
                let returned_counts = match &outcome {
                    Ok(res) => res
                        .returned_to
                        .iter()
                        .filter_map(|&cid| store.mail_counts(cid).ok().map(|c| (cid, c)))
                        .collect(),
                    Err(_) => Vec::new(),
                };
                EconomyJobResult::MailExpirySweep {
                    outcome,
                    returned_counts,
                }
            }
            Self::PurgeEconomyRecords { now_unix } => {
                let outcome = store.purge_expired_economy_records(now_unix);
                EconomyJobResult::PurgeEconomyRecords { outcome }
            }
        }
    }
}

impl EconomyJob {
    /// Produces a failure result when the persistence worker can no longer run a job.
    #[allow(unused_variables)]
    pub(super) fn fail_closed(self, store: &Arc<dyn CharacterStore>) -> EconomyJobResult {
        fn closed() -> PersistenceError {
            PersistenceError::Io(std::io::Error::other(
                "persistence_failed: economy persistence worker channel closed",
            ))
        }
        match self {
            Self::VendorBuy {
                zone_id,
                entity_id,
                character_id,
                npc_entity_id,
                item_id,
                request_id,
                next_gold,
                next_bag,
                commit,
                limited_stock,
                in_flight,
            } => {
                for cw in &commit.characters {
                    store.abort_save(cw.record.id, cw.seq);
                }
                EconomyJobResult::VendorBuy {
                    zone_id,
                    entity_id,
                    character_id,
                    npc_entity_id,
                    item_id,
                    request_id,
                    next_gold,
                    next_bag,
                    outcome: VendorBuyWorkerOutcome::Commit(Err(closed())),
                    _in_flight: in_flight,
                }
            }
            Self::VendorSell {
                zone_id,
                entity_id,
                character_id,
                npc_entity_id,
                sold_item_id,
                request_id,
                next_gold,
                next_bag,
                commit,
                in_flight,
            } => {
                for cw in &commit.characters {
                    store.abort_save(cw.record.id, cw.seq);
                }
                EconomyJobResult::VendorSell {
                    zone_id,
                    entity_id,
                    character_id,
                    npc_entity_id,
                    sold_item_id,
                    request_id,
                    next_gold,
                    next_bag,
                    outcome: Err(closed()),
                    _in_flight: in_flight,
                }
            }
            Self::TradeSettle {
                zone_id,
                trade_id,
                player_a,
                player_b,
                cid_a,
                cid_b,
                conf_a_req_id,
                conf_b_req_id,
                settling_eid,
                settling_req_id,
                next_a_gold,
                next_a_bag,
                next_b_gold,
                next_b_bag,
                commit,
                extra,
                in_flight,
            } => {
                for cw in &commit.characters {
                    store.abort_save(cw.record.id, cw.seq);
                }
                EconomyJobResult::TradeSettle {
                    zone_id,
                    trade_id,
                    player_a,
                    player_b,
                    cid_a,
                    cid_b,
                    conf_a_req_id,
                    conf_b_req_id,
                    settling_eid,
                    settling_req_id,
                    next_a_gold,
                    next_a_bag,
                    next_b_gold,
                    next_b_bag,
                    outcome: Err(closed()),
                    _in_flight: in_flight,
                }
            }
            Self::MailSend {
                zone_id,
                entity_id,
                sender_id,
                request_id,
                next_gold,
                next_bag,
                assets_changed,
                req,
                in_flight,
            } => {
                store.abort_save(req.sender_write.record.id, req.sender_write.seq);
                EconomyJobResult::MailSend {
                    zone_id,
                    entity_id,
                    sender_id,
                    request_id,
                    next_gold,
                    next_bag,
                    assets_changed,
                    outcome: Err(closed()),
                    recipient_counts: None,
                    _in_flight: in_flight,
                }
            }
            Self::MailClaim {
                zone_id,
                entity_id,
                recipient_id,
                mail_id,
                request_id,
                payload,
                now_unix,
                base_record,
                seq,
                base_seq,
                in_flight,
            } => {
                store.abort_save(recipient_id, seq);
                EconomyJobResult::MailClaim {
                    zone_id,
                    entity_id,
                    recipient_id,
                    mail_id,
                    request_id,
                    next_gold: base_record.gold,
                    next_bag: entries_to_bag(&base_record.bag),
                    assets_changed: false,
                    outcome: MailClaimWorkerOutcome::LookupFailed(closed()),
                    actor_counts: None,
                    _in_flight: in_flight,
                }
            }
            Self::MailReturn {
                zone_id,
                entity_id,
                actor_id,
                mail_id,
                request_id,
                payload,
                now_unix,
                in_flight,
            } => EconomyJobResult::MailReturn {
                zone_id,
                entity_id,
                actor_id,
                mail_id,
                request_id,
                outcome: Err(closed()),
                actor_counts: None,
                sender_counts: None,
                _in_flight: in_flight,
            },
            Self::MailDelete {
                zone_id,
                entity_id,
                actor_id,
                mail_id,
                request_id,
                payload,
                now_unix,
                in_flight,
            } => EconomyJobResult::MailDelete {
                zone_id,
                entity_id,
                actor_id,
                mail_id,
                request_id,
                outcome: Err(closed()),
                actor_counts: None,
                _in_flight: in_flight,
            },
            Self::PartyOverflow {
                zone_id,
                npc_entity_id,
                kill_pos,
                gold_total,
                items,
                owner_entity_id,
                affected_cids,
                updates,
                mailed_members,
                commit,
                system_mails,
                in_flight,
            } => {
                for cw in &commit.characters {
                    store.abort_save(cw.record.id, cw.seq);
                }
                EconomyJobResult::PartyOverflow {
                    zone_id,
                    npc_entity_id,
                    kill_pos,
                    gold_total,
                    items,
                    owner_entity_id,
                    affected_cids,
                    updates,
                    mailed_counts: Vec::new(),
                    outcome: Err(closed()),
                    _in_flight: in_flight,
                }
            }
            Self::IdempotencyFallback {
                zone_id,
                entity_id,
                character_id,
                request_id,
                payload,
                fallback_code,
                fallback_message,
            } => EconomyJobResult::IdempotencyFallback {
                zone_id,
                entity_id,
                request_id,
                outcome: IdempotencyFallbackOutcome::LookupFailed(closed()),
            },
            Self::MailCounts {
                zone_id,
                character_id,
                only_if_unread,
            } => EconomyJobResult::MailCounts {
                zone_id,
                character_id,
                only_if_unread,
                counts: None,
            },
            Self::MailList {
                zone_id,
                entity_id,
                character_id,
                page,
            } => EconomyJobResult::MailList {
                zone_id,
                entity_id,
                character_id,
                page,
                outcome: Err(closed()),
            },
            Self::MailRead {
                zone_id,
                entity_id,
                character_id,
                mail_id,
            } => EconomyJobResult::MailRead {
                zone_id,
                entity_id,
                character_id,
                mail_id,
                outcome: Err(closed()),
                actor_counts: None,
            },
            Self::MailBlockList {
                zone_id,
                entity_id,
                character_id,
            } => EconomyJobResult::MailBlockList {
                zone_id,
                entity_id,
                character_id,
                outcome: Err(closed()),
            },
            Self::MailBlock {
                zone_id,
                entity_id,
                character_id,
                target_lower,
                blocked,
                request_id,
            } => EconomyJobResult::MailBlock {
                zone_id,
                entity_id,
                character_id,
                request_id,
                outcome: Err(closed()),
                blocks: None,
            },
            Self::MailExpirySweep {
                now_unix,
                batch_limit,
            } => EconomyJobResult::MailExpirySweep {
                outcome: Err(closed()),
                returned_counts: Vec::new(),
            },
            Self::PurgeEconomyRecords { now_unix } => EconomyJobResult::PurgeEconomyRecords {
                outcome: Err(closed()),
            },
        }
    }
}

impl EconomyJob {
    /// Retains enough information to fail this job if execution panics.
    fn recovery_copy(&self) -> Self {
        match self {
            Self::VendorBuy {
                zone_id,
                entity_id,
                character_id,
                npc_entity_id,
                item_id,
                request_id,
                next_gold,
                next_bag,
                commit,
                limited_stock,
                in_flight,
            } => Self::VendorBuy {
                zone_id: *zone_id,
                entity_id: *entity_id,
                character_id: *character_id,
                npc_entity_id: *npc_entity_id,
                item_id,
                request_id: request_id.clone(),
                next_gold: *next_gold,
                next_bag: next_bag.clone(),
                commit: commit.clone(),
                limited_stock: limited_stock.clone(),
                in_flight: in_flight.as_ref().map(|g| g.duplicate_for_recovery()),
            },
            Self::VendorSell {
                zone_id,
                entity_id,
                character_id,
                npc_entity_id,
                sold_item_id,
                request_id,
                next_gold,
                next_bag,
                commit,
                in_flight,
            } => Self::VendorSell {
                zone_id: *zone_id,
                entity_id: *entity_id,
                character_id: *character_id,
                npc_entity_id: *npc_entity_id,
                sold_item_id: sold_item_id.clone(),
                request_id: request_id.clone(),
                next_gold: *next_gold,
                next_bag: next_bag.clone(),
                commit: commit.clone(),
                in_flight: in_flight.as_ref().map(|g| g.duplicate_for_recovery()),
            },
            Self::TradeSettle {
                zone_id,
                trade_id,
                player_a,
                player_b,
                cid_a,
                cid_b,
                conf_a_req_id,
                conf_b_req_id,
                settling_eid,
                settling_req_id,
                next_a_gold,
                next_a_bag,
                next_b_gold,
                next_b_bag,
                commit,
                extra,
                in_flight,
            } => Self::TradeSettle {
                zone_id: *zone_id,
                trade_id: *trade_id,
                player_a: *player_a,
                player_b: *player_b,
                cid_a: *cid_a,
                cid_b: *cid_b,
                conf_a_req_id: conf_a_req_id.clone(),
                conf_b_req_id: conf_b_req_id.clone(),
                settling_eid: *settling_eid,
                settling_req_id: settling_req_id.clone(),
                next_a_gold: *next_a_gold,
                next_a_bag: next_a_bag.clone(),
                next_b_gold: *next_b_gold,
                next_b_bag: next_b_bag.clone(),
                commit: commit.clone(),
                extra: extra.clone(),
                in_flight: in_flight.as_ref().map(|g| g.duplicate_for_recovery()),
            },
            Self::MailSend {
                zone_id,
                entity_id,
                sender_id,
                request_id,
                next_gold,
                next_bag,
                assets_changed,
                req,
                in_flight,
            } => Self::MailSend {
                zone_id: *zone_id,
                entity_id: *entity_id,
                sender_id: *sender_id,
                request_id: request_id.clone(),
                next_gold: *next_gold,
                next_bag: next_bag.clone(),
                assets_changed: *assets_changed,
                req: req.clone(),
                in_flight: in_flight.as_ref().map(|g| g.duplicate_for_recovery()),
            },
            Self::MailClaim {
                zone_id,
                entity_id,
                recipient_id,
                mail_id,
                request_id,
                payload,
                now_unix,
                base_record,
                seq,
                base_seq,
                in_flight,
            } => Self::MailClaim {
                zone_id: *zone_id,
                entity_id: *entity_id,
                recipient_id: *recipient_id,
                mail_id: *mail_id,
                request_id: request_id.clone(),
                payload: payload.clone(),
                now_unix: *now_unix,
                base_record: base_record.clone(),
                seq: *seq,
                base_seq: *base_seq,
                in_flight: in_flight.as_ref().map(|g| g.duplicate_for_recovery()),
            },
            Self::MailReturn {
                zone_id,
                entity_id,
                actor_id,
                mail_id,
                request_id,
                payload,
                now_unix,
                in_flight,
            } => Self::MailReturn {
                zone_id: *zone_id,
                entity_id: *entity_id,
                actor_id: *actor_id,
                mail_id: *mail_id,
                request_id: request_id.clone(),
                payload: payload.clone(),
                now_unix: *now_unix,
                in_flight: in_flight.as_ref().map(|g| g.duplicate_for_recovery()),
            },
            Self::MailDelete {
                zone_id,
                entity_id,
                actor_id,
                mail_id,
                request_id,
                payload,
                now_unix,
                in_flight,
            } => Self::MailDelete {
                zone_id: *zone_id,
                entity_id: *entity_id,
                actor_id: *actor_id,
                mail_id: *mail_id,
                request_id: request_id.clone(),
                payload: payload.clone(),
                now_unix: *now_unix,
                in_flight: in_flight.as_ref().map(|g| g.duplicate_for_recovery()),
            },
            Self::PartyOverflow {
                zone_id,
                npc_entity_id,
                kill_pos,
                gold_total,
                items,
                owner_entity_id,
                affected_cids,
                updates,
                mailed_members,
                commit,
                system_mails,
                in_flight,
            } => Self::PartyOverflow {
                zone_id: *zone_id,
                npc_entity_id: *npc_entity_id,
                kill_pos: *kill_pos,
                gold_total: *gold_total,
                items: items.clone(),
                owner_entity_id: *owner_entity_id,
                affected_cids: affected_cids.clone(),
                updates: updates.clone(),
                mailed_members: mailed_members.clone(),
                commit: commit.clone(),
                system_mails: system_mails.clone(),
                in_flight: in_flight.as_ref().map(|g| g.duplicate_for_recovery()),
            },
            Self::IdempotencyFallback {
                zone_id,
                entity_id,
                character_id,
                request_id,
                payload,
                fallback_code,
                fallback_message,
            } => Self::IdempotencyFallback {
                zone_id: *zone_id,
                entity_id: *entity_id,
                character_id: *character_id,
                request_id: request_id.clone(),
                payload: payload.clone(),
                fallback_code: *fallback_code,
                fallback_message: fallback_message.clone(),
            },
            Self::MailCounts {
                zone_id,
                character_id,
                only_if_unread,
            } => Self::MailCounts {
                zone_id: *zone_id,
                character_id: *character_id,
                only_if_unread: *only_if_unread,
            },
            Self::MailList {
                zone_id,
                entity_id,
                character_id,
                page,
            } => Self::MailList {
                zone_id: *zone_id,
                entity_id: *entity_id,
                character_id: *character_id,
                page: *page,
            },
            Self::MailRead {
                zone_id,
                entity_id,
                character_id,
                mail_id,
            } => Self::MailRead {
                zone_id: *zone_id,
                entity_id: *entity_id,
                character_id: *character_id,
                mail_id: *mail_id,
            },
            Self::MailBlockList {
                zone_id,
                entity_id,
                character_id,
            } => Self::MailBlockList {
                zone_id: *zone_id,
                entity_id: *entity_id,
                character_id: *character_id,
            },
            Self::MailBlock {
                zone_id,
                entity_id,
                character_id,
                target_lower,
                blocked,
                request_id,
            } => Self::MailBlock {
                zone_id: *zone_id,
                entity_id: *entity_id,
                character_id: *character_id,
                target_lower: target_lower.clone(),
                blocked: *blocked,
                request_id: request_id.clone(),
            },
            Self::MailExpirySweep {
                now_unix,
                batch_limit,
            } => Self::MailExpirySweep {
                now_unix: *now_unix,
                batch_limit: *batch_limit,
            },
            Self::PurgeEconomyRecords { now_unix } => Self::PurgeEconomyRecords {
                now_unix: *now_unix,
            },
        }
    }
}

enum WorkerMsg {
    Job(Box<EconomyJob>),
    #[cfg(test)]
    Barrier(oneshot::Sender<()>),
    #[cfg(test)]
    CloseForTest,
    Shutdown,
}

#[derive(Default)]
struct WorkerGate {
    stopped: bool,
}

struct ClosedChannelState {
    failed: std::sync::atomic::AtomicBool,
    gate: std::sync::Mutex<WorkerGate>,
    pending: std::sync::Mutex<Vec<EconomyJob>>,
    processing: std::sync::Mutex<()>,
    results: std::sync::Mutex<Vec<EconomyJobResult>>,
}

#[derive(Clone)]
pub(super) struct EconomyWorkerHandle {
    #[cfg(test)]
    panic_next: Arc<std::sync::atomic::AtomicBool>,
    tx: mpsc::Sender<WorkerMsg>,
    store: Arc<dyn CharacterStore>,
    closed: Arc<ClosedChannelState>,
    #[cfg_attr(not(test), allow(dead_code))]
    commit_delay_ms: Arc<AtomicU64>,
}

impl EconomyWorkerHandle {
    pub(super) fn submit(&self, job: EconomyJob) {
        let returned = {
            let gate = self.closed.gate.lock().unwrap_or_else(|p| p.into_inner());
            if gate.stopped {
                Some(job)
            } else {
                match self.tx.send(WorkerMsg::Job(Box::new(job))) {
                    Ok(()) => None,
                    Err(err) => match err.0 {
                        WorkerMsg::Job(job) => Some(*job),
                        _ => unreachable!("only jobs are sent here"),
                    },
                }
            }
        };
        if let Some(job) = returned {
            self.closed.failed.store(true, Ordering::SeqCst);
            tracing::error!("economy persistence worker channel closed; failing job");
            self.closed
                .pending
                .lock()
                .unwrap_or_else(|p| p.into_inner())
                .push(job);
            if tokio::runtime::Handle::try_current().is_ok() {
                let handle = self.clone();
                tokio::task::spawn_blocking(move || handle.process_closed_failures());
            } else {
                self.process_closed_failures();
            }
        }
    }

    pub(super) fn process_closed_failures(&self) {
        let _processing = self
            .closed
            .processing
            .lock()
            .unwrap_or_else(|p| p.into_inner());
        loop {
            let jobs = std::mem::take(
                &mut *self
                    .closed
                    .pending
                    .lock()
                    .unwrap_or_else(|p| p.into_inner()),
            );
            if jobs.is_empty() {
                break;
            }
            for job in jobs {
                let result = job.fail_closed(&self.store);
                self.closed
                    .results
                    .lock()
                    .unwrap_or_else(|p| p.into_inner())
                    .push(result);
            }
        }
    }

    #[cfg(test)]
    pub(super) fn panic_next_for_test(&self) {
        self.panic_next.store(true, Ordering::SeqCst);
    }

    pub(super) fn has_failed(&self) -> bool {
        self.closed.failed.load(Ordering::SeqCst)
    }

    #[cfg(test)]
    pub(super) fn set_commit_delay_ms(&self, delay_ms: u64) {
        self.commit_delay_ms.store(delay_ms, Ordering::Relaxed);
    }

    #[cfg(test)]
    pub(super) fn barrier(&self) -> oneshot::Receiver<()> {
        let (tx, rx) = oneshot::channel();
        let gate = self.closed.gate.lock().unwrap_or_else(|p| p.into_inner());
        if gate.stopped || self.tx.send(WorkerMsg::Barrier(tx)).is_err() {
            // The receiver reports disconnection if the worker is already closed.
        }
        rx
    }
}

pub(super) struct EconomyWorker {
    handle: EconomyWorkerHandle,
    result_rx: std::sync::Mutex<mpsc::Receiver<EconomyJobResult>>,
    thread: Option<JoinHandle<()>>,
}

impl EconomyWorker {
    pub(super) fn spawn(store: Arc<dyn CharacterStore>) -> Self {
        let delay_ms = read_commit_delay_from_env();
        if delay_ms > 0 {
            tracing::warn!(
                delay_ms,
                env = ECONOMY_COMMIT_DELAY_ENV,
                "injected economy commit delay active on persistence worker"
            );
        }
        let commit_delay_ms = Arc::new(AtomicU64::new(delay_ms));
        let worker_delay = Arc::clone(&commit_delay_ms);
        #[cfg(test)]
        let panic_next = Arc::new(std::sync::atomic::AtomicBool::new(false));
        #[cfg(test)]
        let worker_panic_next = Arc::clone(&panic_next);
        let (tx, rx) = mpsc::channel::<WorkerMsg>();
        let (result_tx, result_rx) = mpsc::channel::<EconomyJobResult>();
        let closed = Arc::new(ClosedChannelState {
            failed: std::sync::atomic::AtomicBool::new(false),
            gate: std::sync::Mutex::new(WorkerGate::default()),
            pending: std::sync::Mutex::new(Vec::new()),
            processing: std::sync::Mutex::new(()),
            results: std::sync::Mutex::new(Vec::new()),
        });
        let worker_closed = Arc::clone(&closed);
        let worker_store = Arc::clone(&store);

        let thread = std::thread::Builder::new()
            .name("economy-persistence".to_string())
            .spawn(move || {
                let store = worker_store;
                while let Ok(msg) = rx.recv() {
                    match msg {
                        WorkerMsg::Job(job) => {
                            let res = if worker_closed.failed.load(Ordering::SeqCst) {
                                job.fail_closed(&store)
                            } else {
                                let delay = worker_delay.load(Ordering::Relaxed);
                                let backup = job.recovery_copy();
                                match std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
                                    #[cfg(test)]
                                    if worker_panic_next.swap(false, Ordering::SeqCst) {
                                        panic!("injected economy worker panic");
                                    }
                                    job.execute(&store, delay)
                                })) {
                                    Ok(result) => {
                                        drop(backup);
                                        result
                                    }
                                    Err(_) => {
                                        worker_closed.failed.store(true, Ordering::SeqCst);
                                        tracing::error!("economy persistence worker panicked; failing pending jobs");
                                        backup.fail_closed(&store)
                                    }
                                }
                            };
                            if result_tx.send(res).is_err() {
                                break;
                            }
                        }
                        #[cfg(test)]
                        WorkerMsg::Barrier(done) => {
                            let _ = done.send(());
                        }
                        #[cfg(test)]
                        WorkerMsg::CloseForTest => {
                            worker_closed.failed.store(true, Ordering::SeqCst);
                            stop_worker(&rx, &store, &result_tx, &worker_closed);
                            return;
                        }
                        WorkerMsg::Shutdown => {
                            stop_worker(&rx, &store, &result_tx, &worker_closed);
                            return;
                        }
                    }
                }
                worker_closed.failed.store(true, Ordering::SeqCst);
                stop_worker(&rx, &store, &result_tx, &worker_closed);
            })
            .expect("spawn economy persistence worker thread");

        Self {
            handle: EconomyWorkerHandle {
                #[cfg(test)]
                panic_next,
                tx,
                store,
                closed,
                commit_delay_ms,
            },
            result_rx: std::sync::Mutex::new(result_rx),
            thread: Some(thread),
        }
    }

    pub(super) fn handle(&self) -> EconomyWorkerHandle {
        self.handle.clone()
    }

    /// Drains all currently completed results in strict FIFO order without blocking.
    pub(super) fn drain_ready(&self) -> Vec<EconomyJobResult> {
        let mut out = Vec::new();
        let rx = self.result_rx.lock().unwrap_or_else(|p| p.into_inner());
        while let Ok(res) = rx.try_recv() {
            out.push(res);
        }
        out.extend(
            self.handle
                .closed
                .results
                .lock()
                .unwrap_or_else(|p| p.into_inner())
                .drain(..),
        );
        out
    }

    /// Stops accepting new work and awaits completion of all queued jobs on the worker thread.
    pub(super) async fn shutdown(&mut self) {
        let _ = self.handle.tx.send(WorkerMsg::Shutdown);
        if let Some(handle) = self.thread.take() {
            let _ = tokio::task::spawn_blocking(move || {
                let _ = handle.join();
            })
            .await;
        }
        if !self
            .handle
            .closed
            .pending
            .lock()
            .unwrap_or_else(|p| p.into_inner())
            .is_empty()
        {
            let handle = self.handle.clone();
            let _ = tokio::task::spawn_blocking(move || handle.process_closed_failures()).await;
        }
    }

    #[cfg(test)]
    pub(super) fn close_for_test(&self) {
        let _ = self.handle.tx.send(WorkerMsg::CloseForTest);
    }
}

fn stop_worker(
    rx: &mpsc::Receiver<WorkerMsg>,
    store: &Arc<dyn CharacterStore>,
    result_tx: &mpsc::Sender<EconomyJobResult>,
    closed: &ClosedChannelState,
) {
    {
        let mut gate = closed.gate.lock().unwrap_or_else(|p| p.into_inner());
        gate.stopped = true;
    }
    while let Ok(msg) = rx.try_recv() {
        if let WorkerMsg::Job(job) = msg {
            let _ = result_tx.send(job.fail_closed(store));
        }
    }
}

impl Drop for EconomyWorker {
    fn drop(&mut self) {
        let _ = self.handle.tx.send(WorkerMsg::Shutdown);
        if let Some(handle) = self.thread.take() {
            let _ = handle.join();
        }
    }
}
