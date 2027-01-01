//! Mail persistence operations on `SqliteStore` (ADR-0023 §5, §9, M20.2 #218).

use rusqlite::{params, OptionalExtension};

use super::{
    cancel_writes, effective_base, lock_ordered_writes, lock_sqlite, write_character_in_tx,
    ChainGuard, DeferredSqliteLog, DeferredSqliteLogs, EconomyCharacterWrite, PersistenceError,
    SqliteStore, WriteContext,
};
use crate::protocol::{
    MailSummary, MAIL_EXPIRY_SECS, MAIL_PAGE_SIZE, MAIL_RATE_LIMIT_10M, MAIL_RATE_LIMIT_10M_SECS,
    MAIL_RATE_LIMIT_24H, MAIL_RATE_LIMIT_24H_SECS, MAIL_RECIPIENT_OPEN_CAP, MAIL_SENDER_OPEN_CAP,
    MAX_GOLD, MAX_MAIL_SUBJECT_LEN,
};

/// Input for an atomic `MailSend` transaction.
#[derive(Debug, Clone)]
pub struct MailSendRequest {
    pub sender_write: EconomyCharacterWrite,
    pub recipient_name_lower: String,
    pub subject: String,
    pub body: String,
    pub gold: u32,
    pub items: Vec<(String, u32)>,
    pub request_id: String,
    pub payload: String,
    pub now_unix: i64,
}

/// Outcome of an atomic `MailSend` transaction.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum MailSendOutcome {
    Sent { mail_id: i64, recipient_id: i64 },
    Replayed,
    ConflictingRequestId,
    RecipientNotFound,
    SelfMail,
    Blocked,
    RecipientMailboxFull,
    SenderMailboxFull,
    RateLimited,
    StaleSave,
    GoldCap,
}

/// One page of open mail for a recipient.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MailListPage {
    pub total_count: u32,
    pub mails: Vec<MailSummary>,
}

/// Full mail row returned by `read_mail` / `peek_open_mail`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MailDetailRow {
    pub mail_id: i64,
    pub kind: String,
    pub sender_name: String,
    pub subject: String,
    pub body: String,
    pub gold: u32,
    pub items: Vec<(String, u32)>,
    pub is_read: bool,
    pub can_return: bool,
    pub created_at: i64,
    pub expires_at: i64,
}

/// Unread and total open mail counts for `MailNotice`.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct MailCounts {
    pub unread_count: u32,
    pub open_count: u32,
}

/// Input for an atomic `MailClaim` transaction.
#[derive(Debug, Clone)]
pub struct MailClaimRequest {
    pub mail_id: i64,
    pub recipient_write: EconomyCharacterWrite,
    pub expected_gold: u32,
    pub expected_items: Vec<(String, u32)>,
    pub request_id: String,
    pub payload: String,
    pub now_unix: i64,
}

/// Outcome of an atomic `MailClaim` transaction.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum MailClaimOutcome {
    Claimed { operation_id: i64 },
    Replayed,
    ConflictingRequestId,
    MailNotFound,
    StaleSave,
    GoldCap,
}

/// Outcome of an atomic `MailReturn` transaction.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum MailReturnOutcome {
    Returned {
        new_mail_id: i64,
        original_sender_id: i64,
    },
    Replayed,
    ConflictingRequestId,
    MailNotFound,
    NotReturnable,
}

/// Outcome of an atomic `MailDelete` transaction.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum MailDeleteOutcome {
    Deleted,
    Replayed,
    ConflictingRequestId,
    MailNotFound,
    HasAssets,
}

/// Summary of one `process_expired_mail` sweep.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct MailExpiryResult {
    pub returned_to: Vec<i64>,
    pub closed_count: usize,
}

/// Outcome of `MailBlock` / `MailUnblock`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum MailBlockOutcome {
    Updated,
    TargetNotFound,
    SelfTarget,
}

fn returned_subject(original: &str) -> String {
    let prefix = "Returned: ";
    let mut out = String::with_capacity(original.len() + prefix.len());
    out.push_str(prefix);
    out.push_str(original);
    if out.chars().count() > MAX_MAIL_SUBJECT_LEN {
        out = out.chars().take(MAX_MAIL_SUBJECT_LEN).collect();
    }
    out
}

fn sender_display_name(
    kind: &str,
    sender_name: Option<String>,
    sender_deleted: Option<i64>,
) -> String {
    if kind == "system" {
        return "System".to_string();
    }
    if sender_deleted.is_some() {
        return "Deleted character".to_string();
    }
    sender_name.unwrap_or_else(|| "Deleted character".to_string())
}

/// Warn when a character has more than this many open system and returned mails.
pub const RETAINED_MAIL_WARN_THRESHOLD: i64 = 200;

/// Monitoring must never prevent delivery of system or returned mail.
fn retained_mail_count(
    conn: &rusqlite::Connection,
    character_id: i64,
    deferred: &mut DeferredSqliteLogs,
) -> Option<i64> {
    match conn.query_row(
        "SELECT COUNT(*) FROM mail
         WHERE recipient_id = ?1 AND status = 'open' AND kind IN ('system', 'returned')",
        params![character_id],
        |row| row.get(0),
    ) {
        Ok(n) => Some(n),
        Err(err) => {
            deferred.push(DeferredSqliteLog::RetainedMailCountErr {
                character_id,
                error: err.to_string(),
            });
            None
        }
    }
}

pub(super) struct RetainedMailMonitor {
    before: std::collections::BTreeMap<i64, i64>,
}

impl RetainedMailMonitor {
    pub(super) fn capture(
        conn: &rusqlite::Connection,
        recipients: impl IntoIterator<Item = i64>,
        deferred: &mut DeferredSqliteLogs,
    ) -> Self {
        let mut before = std::collections::BTreeMap::new();
        for id in recipients {
            if let std::collections::btree_map::Entry::Vacant(e) = before.entry(id) {
                if let Some(n) = retained_mail_count(conn, id, deferred) {
                    e.insert(n);
                }
            }
        }
        Self { before }
    }

    pub(super) fn crossings(
        &self,
        conn: &rusqlite::Connection,
        deferred: &mut DeferredSqliteLogs,
    ) -> Vec<(i64, i64)> {
        let mut out = Vec::new();
        for (&id, &before) in &self.before {
            if before <= RETAINED_MAIL_WARN_THRESHOLD {
                if let Some(after) = retained_mail_count(conn, id, deferred) {
                    if after > RETAINED_MAIL_WARN_THRESHOLD {
                        out.push((id, after));
                    }
                }
            }
        }
        out
    }
}

impl SqliteStore {
    pub(super) fn mail_counts_impl(
        &self,
        recipient_id: i64,
    ) -> Result<MailCounts, PersistenceError> {
        let guard = lock_sqlite(&self.conn);
        let (open_count, unread_count): (i64, i64) = guard.query_row(
            "SELECT COUNT(*), COALESCE(SUM(CASE WHEN is_read = 0 THEN 1 ELSE 0 END), 0)
             FROM mail
             WHERE recipient_id = ?1 AND status = 'open'",
            params![recipient_id],
            |row| Ok((row.get(0)?, row.get(1)?)),
        )?;
        Ok(MailCounts {
            unread_count: unread_count.max(0) as u32,
            open_count: open_count.max(0) as u32,
        })
    }

    pub(super) fn list_mail_impl(
        &self,
        recipient_id: i64,
        page: u32,
    ) -> Result<MailListPage, PersistenceError> {
        let guard = lock_sqlite(&self.conn);
        let total_count: i64 = guard.query_row(
            "SELECT COUNT(*) FROM mail WHERE recipient_id = ?1 AND status = 'open'",
            params![recipient_id],
            |row| row.get(0),
        )?;
        let limit = i64::from(MAIL_PAGE_SIZE);
        let offset = i64::from(page).saturating_mul(limit);
        let mut stmt = guard.prepare(
            "SELECT m.id, m.kind, c.name, c.deleted_at, m.subject, m.gold, m.is_read,
                    m.created_at, m.expires_at,
                    (SELECT COUNT(*) FROM mail_attachments a WHERE a.mail_id = m.id) AS att_count
             FROM mail m
             LEFT JOIN characters c ON c.id = m.sender_id
             WHERE m.recipient_id = ?1 AND m.status = 'open'
             ORDER BY m.id DESC
             LIMIT ?2 OFFSET ?3",
        )?;
        let rows = stmt.query_map(params![recipient_id, limit, offset], |row| {
            let mail_id: i64 = row.get(0)?;
            let kind: String = row.get(1)?;
            let s_name: Option<String> = row.get(2)?;
            let s_del: Option<i64> = row.get(3)?;
            let subject: String = row.get(4)?;
            let gold = row.get::<_, i64>(5)?.max(0) as u32;
            let is_read = row.get::<_, i64>(6)? != 0;
            let created_at: i64 = row.get(7)?;
            let expires_at: i64 = row.get(8)?;
            let att_count = row.get::<_, i64>(9)?.max(0) as u32;
            let can_return = kind == "player" && s_del.is_none() && (gold > 0 || att_count > 0);
            Ok(MailSummary {
                mail_id,
                sender_name: sender_display_name(&kind, s_name, s_del),
                kind,
                subject,
                gold,
                attachment_count: att_count,
                is_read,
                can_return,
                created_at,
                expires_at,
            })
        })?;
        let mut mails = Vec::new();
        for r in rows {
            mails.push(r?);
        }
        Ok(MailListPage {
            total_count: total_count.max(0) as u32,
            mails,
        })
    }

    pub(super) fn load_mail_detail_inner(
        conn: &rusqlite::Connection,
        recipient_id: i64,
        mail_id: i64,
        mark_read: bool,
    ) -> Result<Option<MailDetailRow>, PersistenceError> {
        type MailReadRow = (
            String,
            Option<String>,
            Option<i64>,
            String,
            String,
            i64,
            i64,
            i64,
            i64,
        );
        let row: Option<MailReadRow> = conn
            .query_row(
                "SELECT m.kind, c.name, c.deleted_at, m.subject, m.body, m.gold, m.is_read,
                        m.created_at, m.expires_at
                 FROM mail m
                 LEFT JOIN characters c ON c.id = m.sender_id
                 WHERE m.id = ?1 AND m.recipient_id = ?2 AND m.status = 'open'",
                params![mail_id, recipient_id],
                |r| {
                    Ok((
                        r.get(0)?,
                        r.get(1)?,
                        r.get(2)?,
                        r.get(3)?,
                        r.get(4)?,
                        r.get(5)?,
                        r.get(6)?,
                        r.get(7)?,
                        r.get(8)?,
                    ))
                },
            )
            .optional()?;
        let Some((
            kind,
            s_name,
            s_del,
            subject,
            body,
            gold_i64,
            is_read_i64,
            created_at,
            expires_at,
        )) = row
        else {
            return Ok(None);
        };
        if mark_read && is_read_i64 == 0 {
            conn.execute(
                "UPDATE mail SET is_read = 1 WHERE id = ?1 AND recipient_id = ?2 AND status = 'open'",
                params![mail_id, recipient_id],
            )?;
        }
        let mut att_stmt = conn.prepare(
            "SELECT item_id, quantity FROM mail_attachments
             WHERE mail_id = ?1
             ORDER BY attachment_index ASC",
        )?;
        let att_rows = att_stmt.query_map(params![mail_id], |r| {
            Ok((r.get::<_, String>(0)?, r.get::<_, i64>(1)?.max(0) as u32))
        })?;
        let mut items = Vec::new();
        for a in att_rows {
            items.push(a?);
        }
        let gold = gold_i64.max(0) as u32;
        let can_return = kind == "player" && s_del.is_none() && (gold > 0 || !items.is_empty());
        Ok(Some(MailDetailRow {
            mail_id,
            sender_name: sender_display_name(&kind, s_name, s_del),
            kind,
            subject,
            body,
            gold,
            items,
            is_read: mark_read || is_read_i64 != 0,
            can_return,
            created_at,
            expires_at,
        }))
    }

    pub(super) fn read_mail_impl(
        &self,
        recipient_id: i64,
        mail_id: i64,
    ) -> Result<Option<MailDetailRow>, PersistenceError> {
        let guard = lock_sqlite(&self.conn);
        Self::load_mail_detail_inner(&guard, recipient_id, mail_id, true)
    }

    pub(super) fn peek_open_mail_impl(
        &self,
        recipient_id: i64,
        mail_id: i64,
    ) -> Result<Option<MailDetailRow>, PersistenceError> {
        let guard = lock_sqlite(&self.conn);
        Self::load_mail_detail_inner(&guard, recipient_id, mail_id, false)
    }

    pub(super) fn commit_mail_send_impl(
        &self,
        req: &MailSendRequest,
    ) -> Result<MailSendOutcome, PersistenceError> {
        let cw = &req.sender_write;
        let _in_flight = super::save_chain::EconomyInFlight::new(&self.save_chains, [cw.record.id]);
        let sender_id = cw.record.id;
        let captured = [(sender_id, cw.seq, &cw.record)];
        let _context = WriteContext::enter(self.capture_writes(&captured));
        if cw.record.gold > MAX_GOLD || req.gold > MAX_GOLD {
            let guard = lock_sqlite(&self.conn);
            drop(ChainGuard::new(&self.save_chains, vec![(sender_id, cw.seq)]).economy(&guard));
            return Ok(MailSendOutcome::GoldCap);
        }
        let writes = vec![(sender_id, cw.seq)];
        let mut guard = match lock_ordered_writes(&self.conn, &self.save_chains, &writes) {
            Ok(g) => g,
            Err(PersistenceError::DroppedSave { .. }) => {
                cancel_writes(&self.conn, &self.save_chains, writes);
                return Ok(MailSendOutcome::StaleSave);
            }
            Err(err) => {
                cancel_writes(&self.conn, &self.save_chains, writes);
                return Err(err);
            }
        };
        let chain_guard =
            ChainGuard::new(&self.save_chains, vec![(sender_id, cw.seq)]).economy(&guard);
        let (conn, deferred) = guard.parts_mut();
        let tx = conn.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;

        // 1. Idempotency check.
        let existing: Option<String> = tx
            .query_row(
                "SELECT payload FROM economy_operations
                 WHERE actor_character_id = ?1 AND request_id = ?2",
                params![sender_id, req.request_id],
                |row| row.get(0),
            )
            .optional()?;
        if let Some(stored_payload) = existing {
            tx.rollback()?;
            if stored_payload == req.payload {
                return Ok(MailSendOutcome::Replayed);
            }
            return Ok(MailSendOutcome::ConflictingRequestId);
        }

        // 2. Recipient lookup, self-mail, and block check.
        let recipient_id: Option<i64> = tx
            .query_row(
                "SELECT id FROM characters WHERE name_lower = ?1 AND deleted_at IS NULL",
                params![req.recipient_name_lower],
                |row| row.get(0),
            )
            .optional()?;
        let Some(recipient_id) = recipient_id else {
            tx.rollback()?;
            return Ok(MailSendOutcome::RecipientNotFound);
        };
        if recipient_id == sender_id {
            tx.rollback()?;
            return Ok(MailSendOutcome::SelfMail);
        }
        let is_blocked: i64 = tx.query_row(
            "SELECT EXISTS(
                SELECT 1 FROM mail_blocks
                WHERE character_id = ?1 AND blocked_character_id = ?2
            )",
            params![recipient_id, sender_id],
            |row| row.get(0),
        )?;
        if is_blocked != 0 {
            tx.rollback()?;
            return Ok(MailSendOutcome::Blocked);
        }

        // 3. Caps and rate limits from persisted data (ADR-0023 §5.2, M4).
        let recipient_open: i64 = tx.query_row(
            "SELECT COUNT(*) FROM mail
             WHERE recipient_id = ?1 AND kind = 'player' AND status = 'open'",
            params![recipient_id],
            |row| row.get(0),
        )?;
        if recipient_open >= MAIL_RECIPIENT_OPEN_CAP {
            tx.rollback()?;
            return Ok(MailSendOutcome::RecipientMailboxFull);
        }

        let sender_open: i64 = tx.query_row(
            "SELECT COUNT(*) FROM mail
             WHERE status = 'open'
               AND ((kind = 'player' AND sender_id = ?1)
                    OR (kind = 'returned' AND recipient_id = ?1))",
            params![sender_id],
            |row| row.get(0),
        )?;
        if sender_open >= MAIL_SENDER_OPEN_CAP {
            tx.rollback()?;
            return Ok(MailSendOutcome::SenderMailboxFull);
        }

        let sent_10m: i64 = tx.query_row(
            "SELECT COUNT(*) FROM mail
             WHERE sender_id = ?1 AND kind = 'player' AND created_at > ?2",
            params![
                sender_id,
                req.now_unix.saturating_sub(MAIL_RATE_LIMIT_10M_SECS)
            ],
            |row| row.get(0),
        )?;
        if sent_10m >= MAIL_RATE_LIMIT_10M {
            tx.rollback()?;
            return Ok(MailSendOutcome::RateLimited);
        }

        let sent_24h: i64 = tx.query_row(
            "SELECT COUNT(*) FROM mail
             WHERE sender_id = ?1 AND kind = 'player' AND created_at > ?2",
            params![
                sender_id,
                req.now_unix.saturating_sub(MAIL_RATE_LIMIT_24H_SECS)
            ],
            |row| row.get(0),
        )?;
        if sent_24h >= MAIL_RATE_LIMIT_24H {
            tx.rollback()?;
            return Ok(MailSendOutcome::RateLimited);
        }

        // 4. Write sender character with strict CAS save_seq.
        let base_seq = effective_base(&self.save_chains, sender_id, cw.seq, Some(cw.base_seq))?;
        if !write_character_in_tx(&tx, &cw.record, cw.seq, base_seq, None, deferred)? {
            tx.rollback()?;
            return Ok(MailSendOutcome::StaleSave);
        }

        // 5. Insert mail and attachments.
        let source_key = format!("player:{sender_id}:{}", req.request_id);
        let expires_at = req.now_unix.saturating_add(MAIL_EXPIRY_SECS);
        tx.execute(
            "INSERT INTO mail
                (recipient_id, sender_id, kind, subject, body, gold, source_key,
                 auction_id, returned_from_id, status, is_read, created_at, expires_at)
             VALUES (?1, ?2, 'player', ?3, ?4, ?5, ?6, NULL, NULL, 'open', 0, ?7, ?8)",
            params![
                recipient_id,
                sender_id,
                req.subject,
                req.body,
                i64::from(req.gold),
                source_key,
                req.now_unix,
                expires_at,
            ],
        )?;
        let mail_id = tx.last_insert_rowid();

        for (idx, (item_id, qty)) in req.items.iter().enumerate() {
            tx.execute(
                "INSERT INTO mail_attachments (mail_id, attachment_index, item_id, quantity)
                 VALUES (?1, ?2, ?3, ?4)",
                params![mail_id, idx as i64, item_id, i64::from(*qty)],
            )?;
        }

        // 6. Record operation and conservation ledger.
        tx.execute(
            "INSERT INTO economy_operations
                (actor_character_id, request_id, kind, payload, result_json, created_at)
             VALUES (?1, ?2, 'mail_send', ?3, '{\"status\":\"ok\"}', ?4)",
            params![sender_id, req.request_id, req.payload, req.now_unix],
        )?;
        let op_id = tx.last_insert_rowid();
        let from_loc = format!("character:{sender_id}");
        let to_loc = format!("mail:{mail_id}");
        if req.gold > 0 {
            tx.execute(
                "INSERT INTO economy_ledger (operation_id, from_location, to_location, asset, quantity)
                 VALUES (?1, ?2, ?3, 'gold', ?4)",
                params![op_id, from_loc, to_loc, i64::from(req.gold)],
            )?;
        }
        for (item_id, qty) in &req.items {
            if *qty > 0 {
                tx.execute(
                    "INSERT INTO economy_ledger (operation_id, from_location, to_location, asset, quantity)
                     VALUES (?1, ?2, ?3, ?4, ?5)",
                    params![op_id, from_loc, to_loc, format!("item:{item_id}"), i64::from(*qty)],
                )?;
            }
        }

        deferred.record_commit("commit_mail_send", || tx.commit())?;
        chain_guard.commit();
        Ok(MailSendOutcome::Sent {
            mail_id,
            recipient_id,
        })
    }

    pub(super) fn commit_mail_claim_impl(
        &self,
        req: &MailClaimRequest,
    ) -> Result<MailClaimOutcome, PersistenceError> {
        let cw = &req.recipient_write;
        let _in_flight = super::save_chain::EconomyInFlight::new(&self.save_chains, [cw.record.id]);
        let recipient_id = cw.record.id;
        let captured = [(recipient_id, cw.seq, &cw.record)];
        let _context = WriteContext::enter(self.capture_writes(&captured));
        if cw.record.gold > MAX_GOLD {
            let guard = lock_sqlite(&self.conn);
            drop(ChainGuard::new(&self.save_chains, vec![(recipient_id, cw.seq)]).economy(&guard));
            return Ok(MailClaimOutcome::GoldCap);
        }
        let writes = vec![(recipient_id, cw.seq)];
        let mut guard = match lock_ordered_writes(&self.conn, &self.save_chains, &writes) {
            Ok(g) => g,
            Err(PersistenceError::DroppedSave { .. }) => {
                cancel_writes(&self.conn, &self.save_chains, writes);
                return Ok(MailClaimOutcome::StaleSave);
            }
            Err(err) => {
                cancel_writes(&self.conn, &self.save_chains, writes);
                return Err(err);
            }
        };
        let chain_guard =
            ChainGuard::new(&self.save_chains, vec![(recipient_id, cw.seq)]).economy(&guard);
        let (conn, deferred) = guard.parts_mut();
        let tx = conn.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;

        // 1. Idempotency check.
        let existing: Option<String> = tx
            .query_row(
                "SELECT payload FROM economy_operations
                 WHERE actor_character_id = ?1 AND request_id = ?2",
                params![recipient_id, req.request_id],
                |row| row.get(0),
            )
            .optional()?;
        if let Some(stored_payload) = existing {
            tx.rollback()?;
            if stored_payload == req.payload {
                return Ok(MailClaimOutcome::Replayed);
            }
            return Ok(MailClaimOutcome::ConflictingRequestId);
        }

        // 2. Verify mail is still open, owned by recipient, and matches expected assets.
        let mail_gold: Option<i64> = tx
            .query_row(
                "SELECT gold FROM mail
                 WHERE id = ?1 AND recipient_id = ?2 AND status = 'open'",
                params![req.mail_id, recipient_id],
                |row| row.get(0),
            )
            .optional()?;
        let Some(mail_gold) = mail_gold else {
            tx.rollback()?;
            return Ok(MailClaimOutcome::MailNotFound);
        };
        if mail_gold.max(0) as u32 != req.expected_gold {
            tx.rollback()?;
            return Ok(MailClaimOutcome::MailNotFound);
        }
        let mut att_items = Vec::new();
        {
            let mut att_stmt = tx.prepare(
                "SELECT item_id, quantity FROM mail_attachments
                 WHERE mail_id = ?1
                 ORDER BY attachment_index ASC",
            )?;
            let rows = att_stmt.query_map(params![req.mail_id], |r| {
                Ok((r.get::<_, String>(0)?, r.get::<_, i64>(1)?.max(0) as u32))
            })?;
            for r in rows {
                att_items.push(r?);
            }
        }
        if att_items != req.expected_items {
            tx.rollback()?;
            return Ok(MailClaimOutcome::MailNotFound);
        }

        // 3. Mark mail claimed.
        let updated = tx.execute(
            "UPDATE mail SET status = 'claimed', is_read = 1
             WHERE id = ?1 AND recipient_id = ?2 AND status = 'open'",
            params![req.mail_id, recipient_id],
        )?;
        if updated != 1 {
            tx.rollback()?;
            return Ok(MailClaimOutcome::MailNotFound);
        }

        // 4. Write recipient character with strict CAS save_seq.
        let base_seq = effective_base(&self.save_chains, recipient_id, cw.seq, Some(cw.base_seq))?;
        if !write_character_in_tx(&tx, &cw.record, cw.seq, base_seq, None, deferred)? {
            tx.rollback()?;
            return Ok(MailClaimOutcome::StaleSave);
        }

        // 5. Record operation and ledger entries.
        tx.execute(
            "INSERT INTO economy_operations
                (actor_character_id, request_id, kind, payload, result_json, created_at)
             VALUES (?1, ?2, 'mail_claim', ?3, '{\"status\":\"ok\"}', ?4)",
            params![recipient_id, req.request_id, req.payload, req.now_unix],
        )?;
        let operation_id = tx.last_insert_rowid();
        let from_loc = format!("mail:{}", req.mail_id);
        let to_loc = format!("character:{recipient_id}");
        if req.expected_gold > 0 {
            tx.execute(
                "INSERT INTO economy_ledger (operation_id, from_location, to_location, asset, quantity)
                 VALUES (?1, ?2, ?3, 'gold', ?4)",
                params![operation_id, from_loc, to_loc, i64::from(req.expected_gold)],
            )?;
        }
        for (item_id, qty) in &att_items {
            if *qty > 0 {
                tx.execute(
                    "INSERT INTO economy_ledger (operation_id, from_location, to_location, asset, quantity)
                     VALUES (?1, ?2, ?3, ?4, ?5)",
                    params![operation_id, from_loc, to_loc, format!("item:{item_id}"), i64::from(*qty)],
                )?;
            }
        }

        deferred.record_commit("commit_mail_claim", || tx.commit())?;
        chain_guard.commit();
        Ok(MailClaimOutcome::Claimed { operation_id })
    }

    pub(super) fn commit_mail_return_impl(
        &self,
        actor_id: i64,
        mail_id: i64,
        request_id: &str,
        payload: &str,
        now_unix: i64,
    ) -> Result<MailReturnOutcome, PersistenceError> {
        let mut guard = lock_sqlite(&self.conn);
        let (conn, deferred) = guard.parts_mut();
        let tx = conn.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;

        let existing: Option<String> = tx
            .query_row(
                "SELECT payload FROM economy_operations
                 WHERE actor_character_id = ?1 AND request_id = ?2",
                params![actor_id, request_id],
                |row| row.get(0),
            )
            .optional()?;
        if let Some(stored_payload) = existing {
            tx.rollback()?;
            if stored_payload == payload {
                return Ok(MailReturnOutcome::Replayed);
            }
            return Ok(MailReturnOutcome::ConflictingRequestId);
        }

        type MailReturnRow = (String, Option<i64>, Option<i64>, String, String, i64);
        let orig: Option<MailReturnRow> = tx
            .query_row(
                "SELECT m.kind, m.sender_id, c.deleted_at, m.subject, m.body, m.gold
                 FROM mail m
                 LEFT JOIN characters c ON c.id = m.sender_id
                 WHERE m.id = ?1 AND m.recipient_id = ?2 AND m.status = 'open'",
                params![mail_id, actor_id],
                |r| {
                    Ok((
                        r.get(0)?,
                        r.get(1)?,
                        r.get(2)?,
                        r.get(3)?,
                        r.get(4)?,
                        r.get(5)?,
                    ))
                },
            )
            .optional()?;
        let Some((kind, sender_id_opt, sender_deleted, subject, body, gold_i64)) = orig else {
            tx.rollback()?;
            return Ok(MailReturnOutcome::MailNotFound);
        };
        let Some(original_sender_id) = sender_id_opt else {
            tx.rollback()?;
            return Ok(MailReturnOutcome::NotReturnable);
        };
        if kind != "player" || sender_deleted.is_some() {
            tx.rollback()?;
            return Ok(MailReturnOutcome::NotReturnable);
        }

        let mut attachments = Vec::new();
        {
            let mut stmt = tx.prepare(
                "SELECT item_id, quantity FROM mail_attachments
                 WHERE mail_id = ?1
                 ORDER BY attachment_index ASC",
            )?;
            let rows = stmt.query_map(params![mail_id], |r| {
                Ok((r.get::<_, String>(0)?, r.get::<_, i64>(1)?.max(0) as u32))
            })?;
            for r in rows {
                attachments.push(r?);
            }
        }
        let gold = gold_i64.max(0) as u32;
        if gold == 0 && attachments.is_empty() {
            tx.rollback()?;
            return Ok(MailReturnOutcome::NotReturnable);
        }

        let monitor = RetainedMailMonitor::capture(&tx, [original_sender_id], deferred);
        let updated = tx.execute(
            "UPDATE mail SET status = 'returned' WHERE id = ?1 AND status = 'open'",
            params![mail_id],
        )?;
        if updated != 1 {
            tx.rollback()?;
            return Ok(MailReturnOutcome::MailNotFound);
        }

        let ret_subject = returned_subject(&subject);
        let source_key = format!("return:{mail_id}");
        let expires_at = now_unix.saturating_add(MAIL_EXPIRY_SECS);
        tx.execute(
            "INSERT INTO mail
                (recipient_id, sender_id, kind, subject, body, gold, source_key,
                 auction_id, returned_from_id, status, is_read, created_at, expires_at)
             VALUES (?1, ?2, 'returned', ?3, ?4, ?5, ?6, NULL, ?7, 'open', 0, ?8, ?9)",
            params![
                original_sender_id,
                actor_id,
                ret_subject,
                body,
                i64::from(gold),
                source_key,
                mail_id,
                now_unix,
                expires_at,
            ],
        )?;
        let new_mail_id = tx.last_insert_rowid();

        for (idx, (item_id, qty)) in attachments.iter().enumerate() {
            tx.execute(
                "INSERT INTO mail_attachments (mail_id, attachment_index, item_id, quantity)
                 VALUES (?1, ?2, ?3, ?4)",
                params![new_mail_id, idx as i64, item_id, i64::from(*qty)],
            )?;
        }

        tx.execute(
            "INSERT INTO economy_operations
                (actor_character_id, request_id, kind, payload, result_json, created_at)
             VALUES (?1, ?2, 'mail_return', ?3, '{\"status\":\"ok\"}', ?4)",
            params![actor_id, request_id, payload, now_unix],
        )?;
        let op_id = tx.last_insert_rowid();
        let from_loc = format!("mail:{mail_id}");
        let to_loc = format!("mail:{new_mail_id}");
        if gold > 0 {
            tx.execute(
                "INSERT INTO economy_ledger (operation_id, from_location, to_location, asset, quantity)
                 VALUES (?1, ?2, ?3, 'gold', ?4)",
                params![op_id, from_loc, to_loc, i64::from(gold)],
            )?;
        }
        for (item_id, qty) in &attachments {
            if *qty > 0 {
                tx.execute(
                    "INSERT INTO economy_ledger (operation_id, from_location, to_location, asset, quantity)
                     VALUES (?1, ?2, ?3, ?4, ?5)",
                    params![op_id, from_loc, to_loc, format!("item:{item_id}"), i64::from(*qty)],
                )?;
            }
        }

        let crossings = monitor.crossings(&tx, deferred);
        deferred.record_commit("commit_mail_return", || tx.commit())?;
        deferred.push_retained_mail_warnings(&crossings);
        Ok(MailReturnOutcome::Returned {
            new_mail_id,
            original_sender_id,
        })
    }

    pub(super) fn commit_mail_delete_impl(
        &self,
        actor_id: i64,
        mail_id: i64,
        request_id: &str,
        payload: &str,
        now_unix: i64,
    ) -> Result<MailDeleteOutcome, PersistenceError> {
        let mut guard = lock_sqlite(&self.conn);
        let (conn, deferred) = guard.parts_mut();
        let tx = conn.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;

        let existing: Option<String> = tx
            .query_row(
                "SELECT payload FROM economy_operations
                 WHERE actor_character_id = ?1 AND request_id = ?2",
                params![actor_id, request_id],
                |row| row.get(0),
            )
            .optional()?;
        if let Some(stored_payload) = existing {
            tx.rollback()?;
            if stored_payload == payload {
                return Ok(MailDeleteOutcome::Replayed);
            }
            return Ok(MailDeleteOutcome::ConflictingRequestId);
        }

        let row: Option<(i64, i64)> = tx
            .query_row(
                "SELECT m.gold,
                        (SELECT COUNT(*) FROM mail_attachments a WHERE a.mail_id = m.id)
                 FROM mail m
                 WHERE m.id = ?1 AND m.recipient_id = ?2 AND m.status = 'open'",
                params![mail_id, actor_id],
                |r| Ok((r.get(0)?, r.get(1)?)),
            )
            .optional()?;
        let Some((gold, att_count)) = row else {
            tx.rollback()?;
            return Ok(MailDeleteOutcome::MailNotFound);
        };
        if gold > 0 || att_count > 0 {
            tx.rollback()?;
            return Ok(MailDeleteOutcome::HasAssets);
        }

        tx.execute(
            "UPDATE mail SET status = 'closed' WHERE id = ?1 AND status = 'open'",
            params![mail_id],
        )?;
        tx.execute(
            "INSERT INTO economy_operations
                (actor_character_id, request_id, kind, payload, result_json, created_at)
             VALUES (?1, ?2, 'mail_delete', ?3, '{\"status\":\"ok\"}', ?4)",
            params![actor_id, request_id, payload, now_unix],
        )?;

        deferred.record_commit("commit_mail_delete", || tx.commit())?;
        Ok(MailDeleteOutcome::Deleted)
    }

    pub(super) fn process_expired_mail_impl(
        &self,
        now_unix: i64,
        batch_limit: usize,
    ) -> Result<MailExpiryResult, PersistenceError> {
        let mut guard = lock_sqlite(&self.conn);
        let (conn, deferred) = guard.parts_mut();
        let tx = conn.transaction_with_behavior(rusqlite::TransactionBehavior::Immediate)?;

        let mut expired = Vec::new();
        {
            let mut stmt = tx.prepare(
                "SELECT m.id, m.recipient_id, m.sender_id, c.deleted_at, m.subject, m.body, m.gold
                 FROM mail m
                 LEFT JOIN characters c ON c.id = m.sender_id
                 WHERE m.kind = 'player' AND m.status = 'open' AND m.expires_at <= ?1
                 ORDER BY m.expires_at ASC, m.id ASC
                 LIMIT ?2",
            )?;
            let rows = stmt.query_map(params![now_unix, batch_limit as i64], |r| {
                Ok((
                    r.get::<_, i64>(0)?,
                    r.get::<_, i64>(1)?,
                    r.get::<_, Option<i64>>(2)?,
                    r.get::<_, Option<i64>>(3)?,
                    r.get::<_, String>(4)?,
                    r.get::<_, String>(5)?,
                    r.get::<_, i64>(6)?,
                ))
            })?;
            for r in rows {
                expired.push(r?);
            }
        }

        if expired.is_empty() {
            tx.rollback()?;
            return Ok(MailExpiryResult::default());
        }

        let monitor =
            RetainedMailMonitor::capture(&tx, expired.iter().filter_map(|row| row.2), deferred);
        let mut result = MailExpiryResult::default();
        for (mail_id, orig_recipient_id, sender_id_opt, sender_deleted, subject, body, gold_i64) in
            expired
        {
            let mut attachments = Vec::new();
            {
                let mut stmt = tx.prepare(
                    "SELECT item_id, quantity FROM mail_attachments
                     WHERE mail_id = ?1
                     ORDER BY attachment_index ASC",
                )?;
                let rows = stmt.query_map(params![mail_id], |r| {
                    Ok((r.get::<_, String>(0)?, r.get::<_, i64>(1)?.max(0) as u32))
                })?;
                for r in rows {
                    attachments.push(r?);
                }
            }
            let gold = gold_i64.max(0) as u32;
            let has_assets = gold > 0 || !attachments.is_empty();
            if let (true, Some(original_sender_id), None) =
                (has_assets, sender_id_opt, sender_deleted)
            {
                tx.execute(
                    "UPDATE mail SET status = 'returned' WHERE id = ?1 AND status = 'open'",
                    params![mail_id],
                )?;
                let ret_subject = returned_subject(&subject);
                let source_key = format!("return:{mail_id}");
                let expires_at = now_unix.saturating_add(MAIL_EXPIRY_SECS);
                tx.execute(
                    "INSERT INTO mail
                        (recipient_id, sender_id, kind, subject, body, gold, source_key,
                         auction_id, returned_from_id, status, is_read, created_at, expires_at)
                     VALUES (?1, ?2, 'returned', ?3, ?4, ?5, ?6, NULL, ?7, 'open', 0, ?8, ?9)",
                    params![
                        original_sender_id,
                        orig_recipient_id,
                        ret_subject,
                        body,
                        i64::from(gold),
                        source_key,
                        mail_id,
                        now_unix,
                        expires_at,
                    ],
                )?;
                let new_mail_id = tx.last_insert_rowid();
                for (idx, (item_id, qty)) in attachments.iter().enumerate() {
                    tx.execute(
                        "INSERT INTO mail_attachments (mail_id, attachment_index, item_id, quantity)
                         VALUES (?1, ?2, ?3, ?4)",
                        params![new_mail_id, idx as i64, item_id, i64::from(*qty)],
                    )?;
                }
                let payload =
                    format!("{{\"expired_mail_id\":{mail_id},\"new_mail_id\":{new_mail_id}}}");
                tx.execute(
                    "INSERT INTO economy_operations
                        (actor_character_id, request_id, kind, payload, result_json, created_at)
                     VALUES (NULL, NULL, 'mail_expire_return', ?1, '{\"status\":\"ok\"}', ?2)",
                    params![payload, now_unix],
                )?;
                let op_id = tx.last_insert_rowid();
                let from_loc = format!("mail:{mail_id}");
                let to_loc = format!("mail:{new_mail_id}");
                if gold > 0 {
                    tx.execute(
                        "INSERT INTO economy_ledger (operation_id, from_location, to_location, asset, quantity)
                         VALUES (?1, ?2, ?3, 'gold', ?4)",
                        params![op_id, from_loc, to_loc, i64::from(gold)],
                    )?;
                }
                for (item_id, qty) in &attachments {
                    if *qty > 0 {
                        tx.execute(
                            "INSERT INTO economy_ledger (operation_id, from_location, to_location, asset, quantity)
                             VALUES (?1, ?2, ?3, ?4, ?5)",
                            params![op_id, from_loc, to_loc, format!("item:{item_id}"), i64::from(*qty)],
                        )?;
                    }
                }
                result.returned_to.push(original_sender_id);
            } else {
                tx.execute(
                    "UPDATE mail SET status = 'closed' WHERE id = ?1 AND status = 'open'",
                    params![mail_id],
                )?;
                result.closed_count += 1;
            }
        }

        let crossings = monitor.crossings(&tx, deferred);
        deferred.record_commit("process_expired_mail", || tx.commit())?;
        deferred.push_retained_mail_warnings(&crossings);
        Ok(result)
    }

    pub(super) fn list_mail_blocks_impl(
        &self,
        character_id: i64,
    ) -> Result<Vec<String>, PersistenceError> {
        let guard = lock_sqlite(&self.conn);
        let mut stmt = guard.prepare(
            "SELECT c.name
             FROM mail_blocks b
             JOIN characters c ON c.id = b.blocked_character_id
             WHERE b.character_id = ?1
             ORDER BY c.name_lower ASC, c.id ASC",
        )?;
        let rows = stmt.query_map(params![character_id], |row| row.get::<_, String>(0))?;
        let mut names = Vec::new();
        for row in rows {
            names.push(row?);
        }
        Ok(names)
    }

    pub(super) fn set_mail_block_impl(
        &self,
        character_id: i64,
        target_name_lower: &str,
        blocked: bool,
    ) -> Result<MailBlockOutcome, PersistenceError> {
        let guard = lock_sqlite(&self.conn);
        let target_id: Option<i64> = guard
            .query_row(
                "SELECT id FROM characters WHERE name_lower = ?1 AND deleted_at IS NULL",
                params![target_name_lower],
                |row| row.get(0),
            )
            .optional()?;
        let Some(target_id) = target_id else {
            return Ok(MailBlockOutcome::TargetNotFound);
        };
        if target_id == character_id {
            return Ok(MailBlockOutcome::SelfTarget);
        }
        if blocked {
            guard.execute(
                "INSERT OR IGNORE INTO mail_blocks (character_id, blocked_character_id)
                 VALUES (?1, ?2)",
                params![character_id, target_id],
            )?;
        } else {
            guard.execute(
                "DELETE FROM mail_blocks WHERE character_id = ?1 AND blocked_character_id = ?2",
                params![character_id, target_id],
            )?;
        }
        Ok(MailBlockOutcome::Updated)
    }
}
