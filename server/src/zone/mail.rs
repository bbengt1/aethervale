//! Mail command handlers on `WorldState` (ADR-0023 §5, M20.2 #218, #253).

use std::collections::HashSet;

use crate::items::lookup_item;
use crate::persistence::{
    EconomyCharacterWrite, MailBlockOutcome, MailClaimOutcome, MailCounts, MailDeleteOutcome,
    MailDetailRow, MailListPage, MailReturnOutcome, MailSendOutcome, MailSendRequest,
    PersistenceError,
};
use crate::protocol::{
    is_valid_request_id, EconomyItemEntry, EntityState, ErrorCode, ServerMessage, WorldObjectKind,
    MAILBOX_INTERACT_RANGE, MAIL_PAGE_SIZE, MAX_ECONOMY_ITEM_QUANTITY, MAX_GOLD,
    MAX_MAIL_ATTACHMENTS, MAX_MAIL_ATTACHMENT_UNITS, MAX_MAIL_BODY_LEN, MAX_MAIL_SUBJECT_LEN,
};

use super::economy_worker::{EconomyJob, MailClaimWorkerOutcome};
use super::WorldState;

fn validate_mail_text(subject: &str, body: &str) -> Result<(), &'static str> {
    let subj_len = subject.chars().count();
    if subj_len == 0 || subj_len > MAX_MAIL_SUBJECT_LEN {
        return Err("mail subject must be 1..=60 characters");
    }
    if subject.chars().any(|c| c.is_control()) {
        return Err("mail subject must not contain control characters");
    }
    if body.chars().count() > MAX_MAIL_BODY_LEN {
        return Err("mail body must be at most 1000 characters");
    }
    if body.chars().any(|c| c.is_control() && c != '\n') {
        return Err("mail body must not contain control characters other than newlines");
    }
    Ok(())
}

impl WorldState {
    pub(super) fn send_mail_error(
        &self,
        entity_id: u64,
        code: ErrorCode,
        message: impl Into<String>,
        request_id: Option<String>,
    ) {
        if let Some(p) = self.players.get(&entity_id) {
            let _ = p.outbound.try_send(
                ServerMessage::zone_error(code, message, p.zone_epoch).with_request_id(request_id),
            );
        }
    }

    pub(super) fn deliver_mail_notice_for_character(
        &self,
        character_id: i64,
        counts: MailCounts,
        only_if_unread: bool,
    ) {
        if only_if_unread && counts.unread_count == 0 {
            return;
        }
        if let Some(p) = self
            .players
            .values()
            .find(|p| p.character_id == character_id)
        {
            let _ = p.outbound.try_send(ServerMessage::MailNotice {
                unread_count: counts.unread_count,
                open_count: counts.open_count,
            });
        }
    }

    pub(super) fn send_mail_notice_for_entity(&mut self, entity_id: u64) {
        let Some(char_id) = self.players.get(&entity_id).map(|p| p.character_id) else {
            return;
        };
        self.submit_economy_job(EconomyJob::MailCounts {
            zone_id: Some(self.zone_id),
            character_id: char_id,
            only_if_unread: false,
        });
    }

    fn require_mailbox_access(
        &self,
        entity_id: u64,
        request_id: Option<String>,
    ) -> Result<i64, ()> {
        let Some(player) = self.players.get(&entity_id) else {
            return Err(());
        };
        if player.state != EntityState::Alive {
            self.send_mail_error(
                entity_id,
                ErrorCode::CasterDead,
                "cannot use mailbox while dead",
                request_id,
            );
            return Err(());
        }
        let mut in_range = false;
        let mut near = false;
        for obj in self.world_objects.values() {
            if obj.kind == WorldObjectKind::Mailbox
                && player.position.planar_distance(obj.position) <= MAILBOX_INTERACT_RANGE
            {
                in_range = true;
                if self.has_interaction_line_of_sight(
                    player.position,
                    obj.position,
                    Some(obj.object_id),
                ) {
                    near = true;
                    break;
                }
            }
        }
        if !near {
            let message = if in_range {
                "mailbox is out of range (line of sight blocked)"
            } else {
                "must be within 5.0m of a mailbox"
            };
            self.send_mail_error(entity_id, ErrorCode::OutOfRange, message, request_id);
            return Err(());
        }
        Ok(player.character_id)
    }

    pub(super) fn handle_mail_list(&mut self, entity_id: u64, page: u32) {
        let Ok(char_id) = self.require_mailbox_access(entity_id, None) else {
            return;
        };
        self.submit_economy_job(EconomyJob::MailList {
            zone_id: self.zone_id,
            entity_id,
            character_id: char_id,
            page,
        });
    }

    pub(super) fn apply_mail_list_result(
        &self,
        entity_id: u64,
        char_id: i64,
        page: u32,
        outcome: Result<MailListPage, PersistenceError>,
    ) {
        match outcome {
            Ok(list) => {
                let shown_end = page.saturating_add(1).saturating_mul(MAIL_PAGE_SIZE);
                let has_more = shown_end < list.total_count;
                if let Some(p) = self.players.get(&entity_id) {
                    let _ = p.outbound.try_send(ServerMessage::MailPage {
                        page,
                        total_count: list.total_count,
                        has_more,
                        mails: list.mails,
                    });
                }
            }
            Err(err) => {
                tracing::error!(character_id = char_id, error = %err, "failed to list mail");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "mailbox could not be read",
                    None,
                );
            }
        }
    }

    pub(super) fn handle_mail_read(&mut self, entity_id: u64, mail_id: i64) {
        let Ok(char_id) = self.require_mailbox_access(entity_id, None) else {
            return;
        };
        self.submit_economy_job(EconomyJob::MailRead {
            zone_id: self.zone_id,
            entity_id,
            character_id: char_id,
            mail_id,
        });
    }

    pub(super) fn apply_mail_read_result(
        &self,
        entity_id: u64,
        char_id: i64,
        mail_id: i64,
        outcome: Result<Option<MailDetailRow>, PersistenceError>,
        actor_counts: Option<MailCounts>,
    ) {
        match outcome {
            Ok(Some(row)) => {
                if let Some(p) = self.players.get(&entity_id) {
                    let _ = p.outbound.try_send(ServerMessage::MailDetail {
                        mail_id: row.mail_id,
                        kind: row.kind,
                        sender_name: row.sender_name,
                        subject: row.subject,
                        body: row.body,
                        gold: row.gold,
                        items: row
                            .items
                            .into_iter()
                            .map(|(item_id, quantity)| EconomyItemEntry { item_id, quantity })
                            .collect(),
                        is_read: row.is_read,
                        can_return: row.can_return,
                        created_at: row.created_at,
                        expires_at: row.expires_at,
                    });
                }
                if let Some(counts) = actor_counts {
                    self.deliver_mail_notice_for_character(char_id, counts, false);
                }
            }
            Ok(None) => {
                self.send_mail_error(entity_id, ErrorCode::MailNotFound, "mail not found", None);
            }
            Err(err) => {
                tracing::error!(character_id = char_id, mail_id, error = %err, "failed to read mail");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "mail could not be read",
                    None,
                );
            }
        }
    }

    #[allow(clippy::too_many_arguments)]
    pub(super) fn handle_mail_send(
        &mut self,
        entity_id: u64,
        recipient_name: String,
        subject: String,
        body: String,
        items: Vec<EconomyItemEntry>,
        gold: u32,
        request_id: String,
    ) {
        self.restore_discarded_economy_memory();
        if !is_valid_request_id(&request_id) {
            self.send_mail_error(
                entity_id,
                ErrorCode::BadMessage,
                "request_id must be 1..=64 non-control ASCII characters",
                Some(request_id),
            );
            return;
        }

        let Some(char_id) = self.players.get(&entity_id).map(|p| p.character_id) else {
            return;
        };
        if self.is_economy_in_flight(char_id) {
            self.send_mail_error(
                entity_id,
                ErrorCode::EconomyConflict,
                "economy operation already in flight; retry with the same request_id",
                Some(request_id),
            );
            return;
        }

        let recipient_lower = recipient_name.trim().to_ascii_lowercase();
        let payload = serde_json::json!({
            "kind": "mail_send",
            "recipient": recipient_lower,
            "subject": subject,
            "body": body,
            "items": items,
            "gold": gold,
        })
        .to_string();

        if self
            .require_mailbox_access(entity_id, Some(request_id.clone()))
            .is_err()
        {
            return;
        }

        if recipient_lower.is_empty() {
            self.send_mail_error(
                entity_id,
                ErrorCode::BadMessage,
                "recipient_name is required",
                Some(request_id),
            );
            return;
        }
        if let Err(msg) = validate_mail_text(&subject, &body) {
            self.send_mail_error(entity_id, ErrorCode::BadMessage, msg, Some(request_id));
            return;
        }
        if gold > MAX_GOLD {
            self.send_mail_error(
                entity_id,
                ErrorCode::BadMessage,
                format!("mail gold must be 0..={MAX_GOLD}"),
                Some(request_id),
            );
            return;
        }
        if items.len() > MAX_MAIL_ATTACHMENTS {
            self.send_mail_error(
                entity_id,
                ErrorCode::BadMessage,
                format!("at most {MAX_MAIL_ATTACHMENTS} attachments allowed"),
                Some(request_id),
            );
            return;
        }
        let mut seen = HashSet::with_capacity(items.len());
        let mut total_units: u32 = 0;
        let mut item_pairs = Vec::with_capacity(items.len());
        for entry in &items {
            if entry.quantity == 0 || entry.quantity > MAX_ECONOMY_ITEM_QUANTITY {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    format!("item quantity must be 1..={MAX_ECONOMY_ITEM_QUANTITY}"),
                    Some(request_id),
                );
                return;
            }
            if !seen.insert(entry.item_id.as_str()) {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    format!("duplicate item_id '{}' in mail attachments", entry.item_id),
                    Some(request_id),
                );
                return;
            }
            let Some(next_total) = total_units.checked_add(entry.quantity) else {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    format!("at most {MAX_MAIL_ATTACHMENT_UNITS} total item units allowed"),
                    Some(request_id),
                );
                return;
            };
            if next_total > MAX_MAIL_ATTACHMENT_UNITS {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    format!("at most {MAX_MAIL_ATTACHMENT_UNITS} total item units allowed"),
                    Some(request_id),
                );
                return;
            }
            total_units = next_total;
            let Some(def) = lookup_item(&entry.item_id) else {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::UnknownItem,
                    format!("unknown item '{}'", entry.item_id),
                    Some(request_id),
                );
                return;
            };
            if !def.tradable {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::ItemNotTradable,
                    format!("item '{}' is not tradable", entry.item_id),
                    Some(request_id),
                );
                return;
            }
            item_pairs.push((entry.item_id.clone(), entry.quantity));
        }

        let (next, record) = {
            let Some(player) = self.players.get(&entity_id) else {
                return;
            };
            if player.assets.gold() < gold {
                let have = player.assets.gold();
                self.submit_economy_job(EconomyJob::IdempotencyFallback {
                    zone_id: self.zone_id,
                    entity_id,
                    character_id: char_id,
                    request_id,
                    payload,
                    fallback_code: ErrorCode::InsufficientGold,
                    fallback_message: format!("need {gold} gold, have {have}"),
                });
                return;
            }
            let mut next = player.clone_trade_state();
            next.gold = next.gold.checked_sub(gold).expect("checked above");
            for (item_id, qty) in &item_pairs {
                if !next.try_remove_item(item_id, *qty) {
                    self.submit_economy_job(EconomyJob::IdempotencyFallback {
                        zone_id: self.zone_id,
                        entity_id,
                        character_id: char_id,
                        request_id,
                        payload,
                        fallback_code: ErrorCode::InsufficientItems,
                        fallback_message: format!("insufficient '{item_id}' in bag"),
                    });
                    return;
                }
            }
            let rec = next.to_record_like(player, self.zone_id);
            (next, rec)
        };

        let seq = self.store.next_save_seq(record.id);
        let base_seq = self.store.allocated_save_base(record.id, seq).unwrap_or(-1);
        let assets_changed = gold > 0 || !item_pairs.is_empty();
        let req = MailSendRequest {
            sender_write: EconomyCharacterWrite {
                record,
                seq,
                base_seq,
                vendor_stock: None,
            },
            recipient_name_lower: recipient_lower,
            subject,
            body,
            gold,
            items: item_pairs,
            request_id: request_id.clone(),
            payload,
            now_unix: self.vendor_now_unix(),
        };

        let in_flight = self.mark_economy_in_flight(&[char_id]);
        self.submit_economy_job(EconomyJob::MailSend {
            zone_id: self.zone_id,
            entity_id,
            sender_id: char_id,
            request_id,
            next_gold: next.gold,
            next_bag: next.bag,
            assets_changed,
            req,
            in_flight,
        });
    }

    #[allow(clippy::too_many_arguments)]
    pub(super) fn apply_mail_send_result(
        &mut self,
        entity_id: u64,
        sender_id: i64,
        request_id: String,
        next_gold: u32,
        next_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        assets_changed: bool,
        outcome: Result<MailSendOutcome, PersistenceError>,
    ) -> Option<(i64, u32, [Option<super::BagSlot>; super::BAG_CAPACITY])> {
        let mut offline_update = None;
        match outcome {
            Ok(MailSendOutcome::Sent { .. }) => {
                if let Some(player) = self.players.get_mut(&entity_id) {
                    player.assets.set_gold(next_gold);
                    player.assets.set_bag(next_bag);
                    player.dirty.clear_economy();
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                } else {
                    offline_update = Some((sender_id, next_gold, next_bag));
                }
                if assets_changed {
                    self.on_player_assets_changed(entity_id);
                }
            }
            Ok(MailSendOutcome::Replayed) => {
                if let Some(player) = self.players.get(&entity_id) {
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                }
            }
            Ok(MailSendOutcome::ConflictingRequestId) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    "request_id reused with different payload",
                    Some(request_id),
                );
            }
            Ok(MailSendOutcome::RecipientNotFound) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PlayerNotFound,
                    "recipient not found",
                    Some(request_id),
                );
            }
            Ok(MailSendOutcome::SelfMail) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::InvalidTarget,
                    "cannot send mail to yourself",
                    Some(request_id),
                );
            }
            Ok(MailSendOutcome::Blocked) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::InvalidTarget,
                    "cannot send mail to this character",
                    Some(request_id),
                );
            }
            Ok(MailSendOutcome::RecipientMailboxFull) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::MailboxFull,
                    "recipient mailbox is full",
                    Some(request_id),
                );
            }
            Ok(MailSendOutcome::SenderMailboxFull) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::MailboxFull,
                    "your mailbox is full; clear mail before sending",
                    Some(request_id),
                );
            }
            Ok(MailSendOutcome::RateLimited) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::RateLimited,
                    "mail send rate limit reached",
                    Some(request_id),
                );
            }
            Ok(MailSendOutcome::GoldCap) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::GoldCap,
                    "gold cap exceeded",
                    Some(request_id),
                );
            }
            Ok(MailSendOutcome::StaleSave) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::EconomyConflict,
                    "mail send conflicted with a concurrent character change; please retry",
                    Some(request_id),
                );
            }
            Err(err) => {
                tracing::error!(character_id = sender_id, error = %err, "mail_send failed");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "mail could not be sent",
                    Some(request_id),
                );
            }
        }
        self.restore_discarded_economy_memory();
        self.clear_economy_in_flight(&[sender_id]);
        offline_update
    }

    pub(super) fn handle_mail_claim(&mut self, entity_id: u64, mail_id: i64, request_id: String) {
        self.restore_discarded_economy_memory();
        if !is_valid_request_id(&request_id) {
            self.send_mail_error(
                entity_id,
                ErrorCode::BadMessage,
                "request_id must be 1..=64 non-control ASCII characters",
                Some(request_id),
            );
            return;
        }
        let Ok(char_id) = self.require_mailbox_access(entity_id, Some(request_id.clone())) else {
            return;
        };
        if self.is_economy_in_flight(char_id) {
            self.send_mail_error(
                entity_id,
                ErrorCode::EconomyConflict,
                "economy operation already in flight; retry with the same request_id",
                Some(request_id),
            );
            return;
        }
        let payload = format!("{{\"kind\":\"mail_claim\",\"mail_id\":{mail_id}}}");
        let base_record = {
            let Some(player) = self.players.get(&entity_id) else {
                return;
            };
            player
                .clone_trade_state()
                .to_record_like(player, self.zone_id)
        };
        let seq = self.store.next_save_seq(base_record.id);
        let base_seq = self
            .store
            .allocated_save_base(base_record.id, seq)
            .unwrap_or(-1);
        let in_flight = self.mark_economy_in_flight(&[char_id]);
        self.submit_economy_job(EconomyJob::MailClaim {
            zone_id: self.zone_id,
            entity_id,
            recipient_id: char_id,
            mail_id,
            request_id,
            payload,
            now_unix: self.vendor_now_unix(),
            base_record,
            seq,
            base_seq,
            in_flight,
        });
    }

    #[allow(clippy::too_many_arguments)]
    pub(super) fn apply_mail_claim_result(
        &mut self,
        entity_id: u64,
        recipient_id: i64,
        mail_id: i64,
        request_id: String,
        next_gold: u32,
        next_bag: [Option<super::BagSlot>; super::BAG_CAPACITY],
        assets_changed: bool,
        outcome: MailClaimWorkerOutcome,
        actor_counts: Option<MailCounts>,
    ) -> Option<(i64, u32, [Option<super::BagSlot>; super::BAG_CAPACITY])> {
        let mut offline_update = None;
        match outcome {
            MailClaimWorkerOutcome::Commit(Ok(MailClaimOutcome::Claimed { .. })) => {
                if let Some(player) = self.players.get_mut(&entity_id) {
                    player.assets.set_gold(next_gold);
                    player.assets.set_bag(next_bag);
                    player.dirty.clear_economy();
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                } else {
                    offline_update = Some((recipient_id, next_gold, next_bag));
                }
                if let Some(counts) = actor_counts {
                    self.deliver_mail_notice_for_character(recipient_id, counts, false);
                }
                if assets_changed {
                    self.on_player_assets_changed(entity_id);
                }
            }
            MailClaimWorkerOutcome::Replayed
            | MailClaimWorkerOutcome::Commit(Ok(MailClaimOutcome::Replayed)) => {
                if let Some(player) = self.players.get(&entity_id) {
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                }
            }
            MailClaimWorkerOutcome::ConflictingRequestId
            | MailClaimWorkerOutcome::Commit(Ok(MailClaimOutcome::ConflictingRequestId)) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    "request_id reused with different payload",
                    Some(request_id),
                );
            }
            MailClaimWorkerOutcome::MailNotFound
            | MailClaimWorkerOutcome::Commit(Ok(MailClaimOutcome::MailNotFound)) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::MailNotFound,
                    "mail not found",
                    Some(request_id),
                );
            }
            MailClaimWorkerOutcome::GoldCap
            | MailClaimWorkerOutcome::Commit(Ok(MailClaimOutcome::GoldCap)) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::GoldCap,
                    format!("claiming mail would exceed the gold cap of {MAX_GOLD}"),
                    Some(request_id),
                );
            }
            MailClaimWorkerOutcome::InventoryFull => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::InventoryFull,
                    "not enough bag space to claim mail",
                    Some(request_id),
                );
            }
            MailClaimWorkerOutcome::Commit(Ok(MailClaimOutcome::StaleSave)) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::EconomyConflict,
                    "mail claim conflicted with a concurrent character change; please retry",
                    Some(request_id),
                );
            }
            MailClaimWorkerOutcome::LookupFailed(err) => {
                tracing::error!(character_id = recipient_id, mail_id, error = %err, "failed to read mail for claim");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "mail could not be read",
                    Some(request_id),
                );
            }
            MailClaimWorkerOutcome::Commit(Err(err)) => {
                tracing::error!(character_id = recipient_id, mail_id, error = %err, "mail_claim failed");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "mail claim could not be saved",
                    Some(request_id),
                );
            }
        }
        self.restore_discarded_economy_memory();
        self.clear_economy_in_flight(&[recipient_id]);
        offline_update
    }

    pub(super) fn handle_mail_return(&mut self, entity_id: u64, mail_id: i64, request_id: String) {
        if !is_valid_request_id(&request_id) {
            self.send_mail_error(
                entity_id,
                ErrorCode::BadMessage,
                "request_id must be 1..=64 non-control ASCII characters",
                Some(request_id),
            );
            return;
        }
        let Ok(char_id) = self.require_mailbox_access(entity_id, Some(request_id.clone())) else {
            return;
        };
        if self.is_economy_in_flight(char_id) {
            self.send_mail_error(
                entity_id,
                ErrorCode::EconomyConflict,
                "economy operation already in flight; retry with the same request_id",
                Some(request_id),
            );
            return;
        }
        let payload = format!("{{\"kind\":\"mail_return\",\"mail_id\":{mail_id}}}");
        let in_flight = self.mark_economy_in_flight(&[char_id]);
        self.submit_economy_job(EconomyJob::MailReturn {
            zone_id: self.zone_id,
            entity_id,
            actor_id: char_id,
            mail_id,
            request_id,
            payload,
            now_unix: self.vendor_now_unix(),
            in_flight,
        });
    }

    pub(super) fn apply_mail_return_result(
        &mut self,
        entity_id: u64,
        actor_id: i64,
        mail_id: i64,
        request_id: String,
        outcome: Result<MailReturnOutcome, PersistenceError>,
        actor_counts: Option<MailCounts>,
    ) {
        match outcome {
            Ok(MailReturnOutcome::Returned { .. }) => {
                if let Some(p) = self.players.get(&entity_id) {
                    let _ = p.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                }
                if let Some(counts) = actor_counts {
                    self.deliver_mail_notice_for_character(actor_id, counts, false);
                }
            }
            Ok(MailReturnOutcome::Replayed) => {
                if let Some(p) = self.players.get(&entity_id) {
                    let _ = p.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                }
            }
            Ok(MailReturnOutcome::ConflictingRequestId) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    "request_id reused with different payload",
                    Some(request_id),
                );
            }
            Ok(MailReturnOutcome::MailNotFound) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::MailNotFound,
                    "mail not found",
                    Some(request_id),
                );
            }
            Ok(MailReturnOutcome::NotReturnable) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    "mail cannot be returned",
                    Some(request_id),
                );
            }
            Err(err) => {
                tracing::error!(character_id = actor_id, mail_id, error = %err, "mail_return failed");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "mail could not be returned",
                    Some(request_id),
                );
            }
        }
        self.clear_economy_in_flight(&[actor_id]);
    }

    pub(super) fn handle_mail_delete(&mut self, entity_id: u64, mail_id: i64, request_id: String) {
        if !is_valid_request_id(&request_id) {
            self.send_mail_error(
                entity_id,
                ErrorCode::BadMessage,
                "request_id must be 1..=64 non-control ASCII characters",
                Some(request_id),
            );
            return;
        }
        let Ok(char_id) = self.require_mailbox_access(entity_id, Some(request_id.clone())) else {
            return;
        };
        if self.is_economy_in_flight(char_id) {
            self.send_mail_error(
                entity_id,
                ErrorCode::EconomyConflict,
                "economy operation already in flight; retry with the same request_id",
                Some(request_id),
            );
            return;
        }
        let payload = format!("{{\"kind\":\"mail_delete\",\"mail_id\":{mail_id}}}");
        let in_flight = self.mark_economy_in_flight(&[char_id]);
        self.submit_economy_job(EconomyJob::MailDelete {
            zone_id: self.zone_id,
            entity_id,
            actor_id: char_id,
            mail_id,
            request_id,
            payload,
            now_unix: self.vendor_now_unix(),
            in_flight,
        });
    }

    pub(super) fn apply_mail_delete_result(
        &mut self,
        entity_id: u64,
        actor_id: i64,
        mail_id: i64,
        request_id: String,
        outcome: Result<MailDeleteOutcome, PersistenceError>,
        actor_counts: Option<MailCounts>,
    ) {
        match outcome {
            Ok(MailDeleteOutcome::Deleted) => {
                if let Some(p) = self.players.get(&entity_id) {
                    let _ = p.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                }
                if let Some(counts) = actor_counts {
                    self.deliver_mail_notice_for_character(actor_id, counts, false);
                }
            }
            Ok(MailDeleteOutcome::Replayed) => {
                if let Some(p) = self.players.get(&entity_id) {
                    let _ = p.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                }
            }
            Ok(MailDeleteOutcome::ConflictingRequestId) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    "request_id reused with different payload",
                    Some(request_id),
                );
            }
            Ok(MailDeleteOutcome::MailNotFound) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::MailNotFound,
                    "mail not found",
                    Some(request_id),
                );
            }
            Ok(MailDeleteOutcome::HasAssets) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    "cannot delete mail with unclaimed gold or attachments",
                    Some(request_id),
                );
            }
            Err(err) => {
                tracing::error!(character_id = actor_id, mail_id, error = %err, "mail_delete failed");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "mail could not be deleted",
                    Some(request_id),
                );
            }
        }
        self.clear_economy_in_flight(&[actor_id]);
    }

    pub(super) fn handle_mail_block(
        &mut self,
        entity_id: u64,
        character_name: String,
        blocked: bool,
        request_id: Option<String>,
    ) {
        if let Some(ref req_id) = request_id {
            if !is_valid_request_id(req_id) {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    "request_id must be 1..=64 non-control ASCII characters",
                    request_id,
                );
                return;
            }
        }
        let Some(player) = self.players.get(&entity_id) else {
            return;
        };
        let char_id = player.character_id;
        let target_lower = character_name.trim().to_ascii_lowercase();
        if target_lower.is_empty() {
            self.send_mail_error(
                entity_id,
                ErrorCode::BadMessage,
                "character_name is required",
                request_id,
            );
            return;
        }
        self.submit_economy_job(EconomyJob::MailBlock {
            zone_id: self.zone_id,
            entity_id,
            character_id: char_id,
            target_lower,
            blocked,
            request_id,
        });
    }

    pub(super) fn apply_mail_block_result(
        &self,
        entity_id: u64,
        char_id: i64,
        request_id: Option<String>,
        outcome: Result<MailBlockOutcome, PersistenceError>,
        blocks: Option<Result<Vec<String>, PersistenceError>>,
    ) {
        match outcome {
            Ok(MailBlockOutcome::Updated) => {
                let blocks = match blocks {
                    Some(Ok(b)) => b,
                    Some(Err(err)) => {
                        tracing::error!(character_id = char_id, error = %err, "failed to load mail block list");
                        self.send_mail_error(
                            entity_id,
                            ErrorCode::PersistenceFailed,
                            "mail block list could not be read",
                            request_id,
                        );
                        return;
                    }
                    None => Vec::new(),
                };
                if let Some(req_id) = request_id {
                    if let Some(p) = self.players.get(&entity_id) {
                        let _ = p.outbound.try_send(ServerMessage::EconomyResult {
                            request_id: req_id,
                            status: "ok".to_string(),
                        });
                    }
                }
                if let Some(p) = self.players.get(&entity_id) {
                    let _ = p.outbound.try_send(ServerMessage::MailBlockList {
                        blocked_characters: blocks,
                    });
                }
            }
            Ok(MailBlockOutcome::TargetNotFound) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PlayerNotFound,
                    "character not found",
                    request_id,
                );
            }
            Ok(MailBlockOutcome::SelfTarget) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::InvalidTarget,
                    "cannot block yourself",
                    request_id,
                );
            }
            Err(err) => {
                tracing::error!(character_id = char_id, error = %err, "mail_block failed");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "mail block could not be updated",
                    request_id,
                );
            }
        }
    }
}
