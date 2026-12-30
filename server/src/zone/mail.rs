//! Mail command handlers on `WorldState` (ADR-0023 §5, M20.2 #218).

use std::collections::HashSet;

use crate::items::lookup_item;
use crate::persistence::{
    EconomyCharacterWrite, EconomyCommitOutcome, MailBlockOutcome, MailClaimOutcome,
    MailClaimRequest, MailDeleteOutcome, MailReturnOutcome, MailSendOutcome, MailSendRequest,
};
use crate::protocol::{
    is_valid_request_id, EconomyItemEntry, EntityState, ErrorCode, ServerMessage, WorldObjectKind,
    MAILBOX_INTERACT_RANGE, MAIL_PAGE_SIZE, MAX_ECONOMY_ITEM_QUANTITY, MAX_GOLD,
    MAX_MAIL_ATTACHMENTS, MAX_MAIL_ATTACHMENT_UNITS, MAX_MAIL_BODY_LEN, MAX_MAIL_SUBJECT_LEN,
};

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
    fn send_mail_error(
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

    pub(super) fn send_mail_notice_for_entity(&self, entity_id: u64) {
        let Some(p) = self.players.get(&entity_id) else {
            return;
        };
        if let Ok(counts) = self.store.mail_counts(p.character_id) {
            let _ = p.outbound.try_send(ServerMessage::MailNotice {
                unread_count: counts.unread_count,
                open_count: counts.open_count,
            });
        }
    }

    pub(super) fn send_mail_notice_for_character(&self, character_id: i64) {
        if let Some(p) = self
            .players
            .values()
            .find(|p| p.character_id == character_id)
        {
            if let Ok(counts) = self.store.mail_counts(character_id) {
                let _ = p.outbound.try_send(ServerMessage::MailNotice {
                    unread_count: counts.unread_count,
                    open_count: counts.open_count,
                });
            }
        }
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
        match self.store.list_mail(char_id, page) {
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
        match self.store.read_mail(char_id, mail_id) {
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
                self.send_mail_notice_for_entity(entity_id);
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

    /// Returns `Some(recipient_character_id)` on success so `ZoneManager` can push
    /// `MailNotice` to an online recipient in any zone.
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
    ) -> Option<i64> {
        self.restore_discarded_economy_memory();
        if !is_valid_request_id(&request_id) {
            self.send_mail_error(
                entity_id,
                ErrorCode::BadMessage,
                "request_id must be 1..=64 non-control ASCII characters",
                Some(request_id),
            );
            return None;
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

        // Check idempotency record first (ADR-0023 §3.1, §3.4).
        if let Some(player) = self.players.get(&entity_id) {
            match self
                .store
                .lookup_economy_request(player.character_id, &request_id, &payload)
            {
                Ok(Some(EconomyCommitOutcome::Replayed { .. })) => {
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                    return None;
                }
                Ok(Some(EconomyCommitOutcome::ConflictingRequestId)) => {
                    self.send_mail_error(
                        entity_id,
                        ErrorCode::BadMessage,
                        "request_id reused with different payload",
                        Some(request_id),
                    );
                    return None;
                }
                Ok(_) => {}
                Err(err) => {
                    tracing::error!(
                        character_id = player.character_id,
                        error = %err,
                        "failed to check mail_send request_id"
                    );
                    self.send_mail_error(
                        entity_id,
                        ErrorCode::PersistenceFailed,
                        "mail could not be checked",
                        Some(request_id),
                    );
                    return None;
                }
            }
        }

        if self
            .require_mailbox_access(entity_id, Some(request_id.clone()))
            .is_err()
        {
            return None;
        }

        if recipient_lower.is_empty() {
            self.send_mail_error(
                entity_id,
                ErrorCode::BadMessage,
                "recipient_name is required",
                Some(request_id),
            );
            return None;
        }
        if let Err(msg) = validate_mail_text(&subject, &body) {
            self.send_mail_error(entity_id, ErrorCode::BadMessage, msg, Some(request_id));
            return None;
        }
        if gold > MAX_GOLD {
            self.send_mail_error(
                entity_id,
                ErrorCode::BadMessage,
                format!("mail gold must be 0..={MAX_GOLD}"),
                Some(request_id),
            );
            return None;
        }
        if items.len() > MAX_MAIL_ATTACHMENTS {
            self.send_mail_error(
                entity_id,
                ErrorCode::BadMessage,
                format!("at most {MAX_MAIL_ATTACHMENTS} attachments allowed"),
                Some(request_id),
            );
            return None;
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
                return None;
            }
            if !seen.insert(entry.item_id.as_str()) {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    format!("duplicate item_id '{}' in mail attachments", entry.item_id),
                    Some(request_id),
                );
                return None;
            }
            let Some(next_total) = total_units.checked_add(entry.quantity) else {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    format!("at most {MAX_MAIL_ATTACHMENT_UNITS} total item units allowed"),
                    Some(request_id),
                );
                return None;
            };
            if next_total > MAX_MAIL_ATTACHMENT_UNITS {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    format!("at most {MAX_MAIL_ATTACHMENT_UNITS} total item units allowed"),
                    Some(request_id),
                );
                return None;
            }
            total_units = next_total;
            let Some(def) = lookup_item(&entry.item_id) else {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::UnknownItem,
                    format!("unknown item '{}'", entry.item_id),
                    Some(request_id),
                );
                return None;
            };
            if !def.tradable {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::ItemNotTradable,
                    format!("item '{}' is not tradable", entry.item_id),
                    Some(request_id),
                );
                return None;
            }
            item_pairs.push((entry.item_id.clone(), entry.quantity));
        }

        let (next, record) = {
            let player = self.players.get(&entity_id)?;
            if player.assets.gold() < gold {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::InsufficientGold,
                    format!("need {gold} gold, have {}", player.assets.gold()),
                    Some(request_id),
                );
                return None;
            }
            let mut next = player.clone_trade_state();
            next.gold = next.gold.checked_sub(gold).expect("checked above");
            for (item_id, qty) in &item_pairs {
                if !next.try_remove_item(item_id, *qty) {
                    self.send_mail_error(
                        entity_id,
                        ErrorCode::InsufficientItems,
                        format!("insufficient '{item_id}' in bag"),
                        Some(request_id),
                    );
                    return None;
                }
            }
            let rec = next.to_record_like(player, self.zone_id);
            (next, rec)
        };

        let seq = self.store.next_save_seq(record.id);
        let base_seq = self.store.allocated_save_base(record.id, seq).unwrap_or(-1);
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

        let notify_recipient = match self.store.commit_mail_send(&req) {
            Ok(MailSendOutcome::Sent { recipient_id, .. }) => {
                if let Some(player) = self.players.get_mut(&entity_id) {
                    player.assets.set_gold(next.gold);
                    player.assets.set_bag(next.bag);
                    player.dirty = false;
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                }
                if gold > 0 || !req.items.is_empty() {
                    self.on_player_assets_changed(entity_id);
                }
                Some(recipient_id)
            }
            Ok(MailSendOutcome::Replayed) => {
                if let Some(player) = self.players.get(&entity_id) {
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                }
                None
            }
            Ok(MailSendOutcome::ConflictingRequestId) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    "request_id reused with different payload",
                    Some(request_id),
                );
                None
            }
            Ok(MailSendOutcome::RecipientNotFound) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PlayerNotFound,
                    "recipient not found",
                    Some(request_id),
                );
                None
            }
            Ok(MailSendOutcome::SelfMail) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::InvalidTarget,
                    "cannot send mail to yourself",
                    Some(request_id),
                );
                None
            }
            Ok(MailSendOutcome::Blocked) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::InvalidTarget,
                    "cannot send mail to this character",
                    Some(request_id),
                );
                None
            }
            Ok(MailSendOutcome::RecipientMailboxFull) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::MailboxFull,
                    "recipient mailbox is full",
                    Some(request_id),
                );
                None
            }
            Ok(MailSendOutcome::SenderMailboxFull) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::MailboxFull,
                    "sender outstanding mail limit reached",
                    Some(request_id),
                );
                None
            }
            Ok(MailSendOutcome::RateLimited) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::RateLimited,
                    "mail send rate limit exceeded",
                    Some(request_id),
                );
                None
            }
            Ok(MailSendOutcome::StaleSave) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::EconomyConflict,
                    "mail send conflicted with a concurrent character change; please retry",
                    Some(request_id),
                );
                None
            }
            Ok(MailSendOutcome::GoldCap) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::GoldCap,
                    format!("mail gold exceeds cap of {MAX_GOLD}"),
                    Some(request_id),
                );
                None
            }
            Err(err) => {
                tracing::error!(entity_id, error = %err, "mail_send commit failed");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "mail could not be sent",
                    Some(request_id),
                );
                None
            }
        };
        self.restore_discarded_economy_memory();
        notify_recipient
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
        let payload = format!("{{\"kind\":\"mail_claim\",\"mail_id\":{mail_id}}}");

        if let Some(player) = self.players.get(&entity_id) {
            match self
                .store
                .lookup_economy_request(player.character_id, &request_id, &payload)
            {
                Ok(Some(EconomyCommitOutcome::Replayed { .. })) => {
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                    return;
                }
                Ok(Some(EconomyCommitOutcome::ConflictingRequestId)) => {
                    self.send_mail_error(
                        entity_id,
                        ErrorCode::BadMessage,
                        "request_id reused with different payload",
                        Some(request_id),
                    );
                    return;
                }
                Ok(_) => {}
                Err(err) => {
                    tracing::error!(
                        character_id = player.character_id,
                        error = %err,
                        "failed to check mail_claim request_id"
                    );
                    self.send_mail_error(
                        entity_id,
                        ErrorCode::PersistenceFailed,
                        "mail claim could not be checked",
                        Some(request_id),
                    );
                    return;
                }
            }
        }

        let Ok(char_id) = self.require_mailbox_access(entity_id, Some(request_id.clone())) else {
            return;
        };

        let mail = match self.store.peek_open_mail(char_id, mail_id) {
            Ok(Some(m)) => m,
            Ok(None) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::MailNotFound,
                    "mail not found",
                    Some(request_id),
                );
                return;
            }
            Err(err) => {
                tracing::error!(character_id = char_id, mail_id, error = %err, "failed to peek mail");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "mail could not be read",
                    Some(request_id),
                );
                return;
            }
        };

        let (next, record) = {
            let Some(player) = self.players.get(&entity_id) else {
                return;
            };
            let Some(new_gold) = player
                .assets
                .gold()
                .checked_add(mail.gold)
                .filter(|&g| g <= MAX_GOLD)
            else {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::GoldCap,
                    format!("claiming mail would exceed the gold cap of {MAX_GOLD}"),
                    Some(request_id),
                );
                return;
            };
            let mut next = player.clone_trade_state();
            next.gold = new_gold;
            for (item_id, qty) in &mail.items {
                if next.try_add_item(item_id, *qty) != 0 {
                    self.send_mail_error(
                        entity_id,
                        ErrorCode::InventoryFull,
                        "not enough bag space to claim mail",
                        Some(request_id),
                    );
                    return;
                }
            }
            let rec = next.to_record_like(player, self.zone_id);
            (next, rec)
        };

        let seq = self.store.next_save_seq(record.id);
        let base_seq = self.store.allocated_save_base(record.id, seq).unwrap_or(-1);
        let req = MailClaimRequest {
            mail_id,
            recipient_write: EconomyCharacterWrite {
                record,
                seq,
                base_seq,
                vendor_stock: None,
            },
            expected_gold: mail.gold,
            expected_items: mail.items,
            request_id: request_id.clone(),
            payload,
            now_unix: self.vendor_now_unix(),
        };

        match self.store.commit_mail_claim(&req) {
            Ok(MailClaimOutcome::Claimed { .. }) => {
                if let Some(player) = self.players.get_mut(&entity_id) {
                    player.assets.set_gold(next.gold);
                    player.assets.set_bag(next.bag);
                    player.dirty = false;
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                }
                self.send_mail_notice_for_entity(entity_id);
                if req.expected_gold > 0 || !req.expected_items.is_empty() {
                    self.on_player_assets_changed(entity_id);
                }
            }
            Ok(MailClaimOutcome::Replayed) => {
                if let Some(player) = self.players.get(&entity_id) {
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    player.send_inventory_sync();
                }
            }
            Ok(MailClaimOutcome::ConflictingRequestId) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    "request_id reused with different payload",
                    Some(request_id),
                );
            }
            Ok(MailClaimOutcome::MailNotFound) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::MailNotFound,
                    "mail not found",
                    Some(request_id),
                );
            }
            Ok(MailClaimOutcome::StaleSave) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::EconomyConflict,
                    "mail claim conflicted with a concurrent character change; please retry",
                    Some(request_id),
                );
            }
            Ok(MailClaimOutcome::GoldCap) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::GoldCap,
                    format!("claiming mail would exceed the gold cap of {MAX_GOLD}"),
                    Some(request_id),
                );
            }
            Err(err) => {
                tracing::error!(character_id = char_id, mail_id, error = %err, "mail_claim failed");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "mail claim could not be saved",
                    Some(request_id),
                );
            }
        }
        self.restore_discarded_economy_memory();
    }

    /// Returns `Some(original_sender_id)` on success so `ZoneManager` can push `MailNotice`.
    pub(super) fn handle_mail_return(
        &mut self,
        entity_id: u64,
        mail_id: i64,
        request_id: String,
    ) -> Option<i64> {
        if !is_valid_request_id(&request_id) {
            self.send_mail_error(
                entity_id,
                ErrorCode::BadMessage,
                "request_id must be 1..=64 non-control ASCII characters",
                Some(request_id),
            );
            return None;
        }
        let payload = format!("{{\"kind\":\"mail_return\",\"mail_id\":{mail_id}}}");
        if let Some(player) = self.players.get(&entity_id) {
            match self
                .store
                .lookup_economy_request(player.character_id, &request_id, &payload)
            {
                Ok(Some(EconomyCommitOutcome::Replayed { .. })) => {
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    return None;
                }
                Ok(Some(EconomyCommitOutcome::ConflictingRequestId)) => {
                    self.send_mail_error(
                        entity_id,
                        ErrorCode::BadMessage,
                        "request_id reused with different payload",
                        Some(request_id),
                    );
                    return None;
                }
                Ok(_) => {}
                Err(err) => {
                    tracing::error!(
                        character_id = player.character_id,
                        error = %err,
                        "failed to check mail_return request_id"
                    );
                    self.send_mail_error(
                        entity_id,
                        ErrorCode::PersistenceFailed,
                        "mail return could not be checked",
                        Some(request_id),
                    );
                    return None;
                }
            }
        }

        let Ok(char_id) = self.require_mailbox_access(entity_id, Some(request_id.clone())) else {
            return None;
        };
        let now = self.vendor_now_unix();
        match self
            .store
            .commit_mail_return(char_id, mail_id, &request_id, &payload, now)
        {
            Ok(MailReturnOutcome::Returned {
                original_sender_id, ..
            }) => {
                if let Some(p) = self.players.get(&entity_id) {
                    let _ = p.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                }
                self.send_mail_notice_for_entity(entity_id);
                Some(original_sender_id)
            }
            Ok(MailReturnOutcome::Replayed) => {
                if let Some(p) = self.players.get(&entity_id) {
                    let _ = p.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                }
                None
            }
            Ok(MailReturnOutcome::ConflictingRequestId) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    "request_id reused with different payload",
                    Some(request_id),
                );
                None
            }
            Ok(MailReturnOutcome::MailNotFound) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::MailNotFound,
                    "mail not found",
                    Some(request_id),
                );
                None
            }
            Ok(MailReturnOutcome::NotReturnable) => {
                self.send_mail_error(
                    entity_id,
                    ErrorCode::BadMessage,
                    "mail cannot be returned",
                    Some(request_id),
                );
                None
            }
            Err(err) => {
                tracing::error!(character_id = char_id, mail_id, error = %err, "mail_return failed");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "mail could not be returned",
                    Some(request_id),
                );
                None
            }
        }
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
        let payload = format!("{{\"kind\":\"mail_delete\",\"mail_id\":{mail_id}}}");
        if let Some(player) = self.players.get(&entity_id) {
            match self
                .store
                .lookup_economy_request(player.character_id, &request_id, &payload)
            {
                Ok(Some(EconomyCommitOutcome::Replayed { .. })) => {
                    let _ = player.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                    return;
                }
                Ok(Some(EconomyCommitOutcome::ConflictingRequestId)) => {
                    self.send_mail_error(
                        entity_id,
                        ErrorCode::BadMessage,
                        "request_id reused with different payload",
                        Some(request_id),
                    );
                    return;
                }
                Ok(_) => {}
                Err(err) => {
                    tracing::error!(
                        character_id = player.character_id,
                        error = %err,
                        "failed to check mail_delete request_id"
                    );
                    self.send_mail_error(
                        entity_id,
                        ErrorCode::PersistenceFailed,
                        "mail delete could not be checked",
                        Some(request_id),
                    );
                    return;
                }
            }
        }

        let Ok(char_id) = self.require_mailbox_access(entity_id, Some(request_id.clone())) else {
            return;
        };
        let now = self.vendor_now_unix();
        match self
            .store
            .commit_mail_delete(char_id, mail_id, &request_id, &payload, now)
        {
            Ok(MailDeleteOutcome::Deleted) => {
                if let Some(p) = self.players.get(&entity_id) {
                    let _ = p.outbound.try_send(ServerMessage::EconomyResult {
                        request_id,
                        status: "ok".to_string(),
                    });
                }
                self.send_mail_notice_for_entity(entity_id);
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
                tracing::error!(character_id = char_id, mail_id, error = %err, "mail_delete failed");
                self.send_mail_error(
                    entity_id,
                    ErrorCode::PersistenceFailed,
                    "mail could not be deleted",
                    Some(request_id),
                );
            }
        }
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
        match self.store.set_mail_block(char_id, &target_lower, blocked) {
            Ok(MailBlockOutcome::Updated) => {
                let blocks = match self.store.list_mail_blocks(char_id) {
                    Ok(blocks) => blocks,
                    Err(err) => {
                        tracing::error!(character_id = char_id, error = %err, "failed to load mail block list");
                        self.send_mail_error(
                            entity_id,
                            ErrorCode::PersistenceFailed,
                            "mail block list could not be read",
                            request_id,
                        );
                        return;
                    }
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
