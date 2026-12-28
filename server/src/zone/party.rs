//! Ephemeral cross-zone 5-player party management (`ADR-0018`, Protocol v8).
//!
//! All party state is strictly in-memory inside `ZoneManager` (zero SQLite
//! migrations). Invites expire after `PARTY_INVITE_TIMEOUT_TICKS` (30 s at
//! 20 Hz), parties auto-disband when fewer than 2 members remain, and leader
//! transfers to the oldest remaining member if the leader leaves or disconnects
//! from a 3+ player party.

use crate::protocol::{ErrorCode, MAX_PARTY_SIZE, PARTY_INVITE_TIMEOUT_TICKS};
use std::collections::HashMap;

/// Active ephemeral party.
#[derive(Debug, Clone)]
pub struct Party {
    pub party_id: u64,
    pub leader_character_id: i64,
    /// Ordered oldest-first so leader transfer always picks `members[0]`.
    pub members: Vec<i64>,
    /// Next index into `members` for Round-Robin item loot assignment.
    pub loot_rr_index: usize,
}

impl Party {
    /// Picks the next eligible member in Round-Robin order and advances the cursor.
    ///
    /// `eligible_character_ids` must be non-empty and contain character IDs belonging
    /// to this party.
    pub fn next_round_robin_owner(&mut self, eligible_character_ids: &[i64]) -> Option<i64> {
        if self.members.is_empty() || eligible_character_ids.is_empty() {
            return None;
        }
        let len = self.members.len();
        let start = self.loot_rr_index % len;
        for offset in 0..len {
            let idx = (start + offset) % len;
            let cid = self.members[idx];
            if eligible_character_ids.contains(&cid) {
                self.loot_rr_index = (idx + 1) % len;
                return Some(cid);
            }
        }
        eligible_character_ids.first().copied()
    }
}

/// Pending party invitation waiting on accept, decline, disconnect, or expiry.
#[derive(Debug, Clone)]
pub struct PendingInvite {
    pub invite_id: u64,
    pub from_character_id: i64,
    pub from_name: String,
    pub target_character_id: i64,
    pub party_id: Option<u64>,
    pub expires_at_tick: u64,
}

/// Outcome of removing a character from their party (leave, kick, or disconnect).
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum PartyRemovalOutcome {
    /// Character was not in any party.
    NotInParty,
    /// Party dropped below 2 members and was disbanded; lists all affected character IDs
    /// (including the removed character and the former last member) that must receive
    /// an empty `PartySync`.
    Disbanded { cleared_members: Vec<i64> },
    /// Party remains active with 2+ members; `removed_character_id` gets an empty
    /// `PartySync` and `remaining_party_id` broadcasts an updated `PartySync`.
    Updated {
        removed_character_id: i64,
        remaining_party_id: u64,
    },
}

/// In-memory cross-zone party manager owned by `ZoneManager`.
#[derive(Debug, Default)]
pub struct PartyManager {
    next_party_id: u64,
    next_invite_id: u64,
    parties: HashMap<u64, Party>,
    character_party: HashMap<i64, u64>,
    pending_invites: HashMap<u64, PendingInvite>,
}

impl PartyManager {
    pub fn new() -> Self {
        Self {
            next_party_id: 1,
            next_invite_id: 1,
            parties: HashMap::new(),
            character_party: HashMap::new(),
            pending_invites: HashMap::new(),
        }
    }

    pub fn party_id_for(&self, character_id: i64) -> Option<u64> {
        self.character_party.get(&character_id).copied()
    }

    pub fn get_party(&self, party_id: u64) -> Option<&Party> {
        self.parties.get(&party_id)
    }

    pub fn get_party_mut(&mut self, party_id: u64) -> Option<&mut Party> {
        self.parties.get_mut(&party_id)
    }

    pub fn party_for_character(&self, character_id: i64) -> Option<&Party> {
        let pid = self.party_id_for(character_id)?;
        self.parties.get(&pid)
    }

    pub fn party_ids(&self) -> Vec<u64> {
        let mut ids: Vec<u64> = self.parties.keys().copied().collect();
        ids.sort_unstable();
        ids
    }

    /// Creates a pending invite after validating leader/capacity/membership rules.
    pub fn create_invite(
        &mut self,
        from_character_id: i64,
        from_name: String,
        target_character_id: i64,
        current_tick: u64,
    ) -> Result<PendingInvite, (ErrorCode, String)> {
        if from_character_id == target_character_id {
            return Err((
                ErrorCode::BadMessage,
                "cannot invite yourself to a party".to_string(),
            ));
        }
        if self.character_party.contains_key(&target_character_id) {
            return Err((
                ErrorCode::AlreadyInParty,
                "target player is already in a party".to_string(),
            ));
        }

        let inviter_party_id = self.party_id_for(from_character_id);
        if let Some(pid) = inviter_party_id {
            if let Some(party) = self.parties.get(&pid) {
                if party.leader_character_id != from_character_id {
                    return Err((
                        ErrorCode::NotPartyLeader,
                        "only the party leader can invite players".to_string(),
                    ));
                }
                if party.members.len() >= MAX_PARTY_SIZE {
                    return Err((
                        ErrorCode::PartyFull,
                        format!("party is full (max {MAX_PARTY_SIZE} members)"),
                    ));
                }
            }
        }

        // Replace any stale pending invite between the exact same pair so re-inviting works cleanly.
        self.pending_invites.retain(|_, inv| {
            !(inv.from_character_id == from_character_id
                && inv.target_character_id == target_character_id)
        });

        let invite_id = self.next_invite_id;
        self.next_invite_id += 1;
        let invite = PendingInvite {
            invite_id,
            from_character_id,
            from_name,
            target_character_id,
            party_id: inviter_party_id,
            expires_at_tick: current_tick + PARTY_INVITE_TIMEOUT_TICKS,
        };
        self.pending_invites.insert(invite_id, invite.clone());
        Ok(invite)
    }

    /// Processes a player's accept/decline response to a pending invite.
    ///
    /// On accept, returns `Ok(Some(party_id))`. On decline, returns `Ok(None)`.
    pub fn respond_invite(
        &mut self,
        responder_character_id: i64,
        invite_id: u64,
        accept: bool,
        inviter_is_online: bool,
        current_tick: u64,
    ) -> Result<Option<u64>, (ErrorCode, String)> {
        let Some(invite) = self.pending_invites.remove(&invite_id) else {
            return Err((
                ErrorCode::InviteNotFound,
                format!("party invite {invite_id} not found or expired"),
            ));
        };
        if invite.target_character_id != responder_character_id {
            // Put it back — it belongs to another player.
            self.pending_invites.insert(invite_id, invite);
            return Err((
                ErrorCode::InviteNotFound,
                format!("party invite {invite_id} does not belong to you"),
            ));
        }
        if current_tick >= invite.expires_at_tick {
            return Err((
                ErrorCode::InviteNotFound,
                format!("party invite {invite_id} has expired"),
            ));
        }
        if !accept {
            return Ok(None);
        }
        if self.character_party.contains_key(&responder_character_id) {
            return Err((
                ErrorCode::AlreadyInParty,
                "you are already in a party".to_string(),
            ));
        }
        if !inviter_is_online {
            return Err((
                ErrorCode::PlayerNotFound,
                "inviting player is no longer online".to_string(),
            ));
        }

        if let Some(existing_pid) = self.party_id_for(invite.from_character_id) {
            let Some(party) = self.parties.get_mut(&existing_pid) else {
                return Err((
                    ErrorCode::InviteNotFound,
                    "party no longer exists".to_string(),
                ));
            };
            if party.members.len() >= MAX_PARTY_SIZE {
                return Err((
                    ErrorCode::PartyFull,
                    format!("party is full (max {MAX_PARTY_SIZE} members)"),
                ));
            }
            party.members.push(responder_character_id);
            self.character_party
                .insert(responder_character_id, existing_pid);
            // Drop any other pending invites for the newly grouped player.
            self.pending_invites
                .retain(|_, inv| inv.target_character_id != responder_character_id);
            return Ok(Some(existing_pid));
        }

        // Form a brand-new 2-player party with the inviter as leader.
        let party_id = self.next_party_id;
        self.next_party_id += 1;
        let party = Party {
            party_id,
            leader_character_id: invite.from_character_id,
            members: vec![invite.from_character_id, responder_character_id],
            loot_rr_index: 0,
        };
        self.parties.insert(party_id, party);
        self.character_party
            .insert(invite.from_character_id, party_id);
        self.character_party
            .insert(responder_character_id, party_id);
        self.pending_invites
            .retain(|_, inv| inv.target_character_id != responder_character_id);
        Ok(Some(party_id))
    }

    /// Removes a character from their current party (used by leave, kick, and disconnect).
    pub fn remove_member(&mut self, character_id: i64) -> PartyRemovalOutcome {
        let Some(party_id) = self.character_party.remove(&character_id) else {
            return PartyRemovalOutcome::NotInParty;
        };
        let Some(party) = self.parties.get_mut(&party_id) else {
            return PartyRemovalOutcome::NotInParty;
        };
        party.members.retain(|&cid| cid != character_id);

        if party.members.len() < 2 {
            let mut cleared = vec![character_id];
            for &rem in &party.members {
                self.character_party.remove(&rem);
                cleared.push(rem);
            }
            self.parties.remove(&party_id);
            // Clear any pending invites associated with the disbanded party.
            self.pending_invites
                .retain(|_, inv| inv.party_id != Some(party_id));
            return PartyRemovalOutcome::Disbanded {
                cleared_members: cleared,
            };
        }

        if party.leader_character_id == character_id {
            party.leader_character_id = party.members[0];
        }
        party.loot_rr_index %= party.members.len();

        PartyRemovalOutcome::Updated {
            removed_character_id: character_id,
            remaining_party_id: party_id,
        }
    }

    /// Leader kicks `target_character_id` from their shared party.
    pub fn kick_member(
        &mut self,
        leader_character_id: i64,
        target_character_id: i64,
    ) -> Result<PartyRemovalOutcome, (ErrorCode, String)> {
        let Some(party_id) = self.party_id_for(leader_character_id) else {
            return Err((ErrorCode::NotInParty, "you are not in a party".to_string()));
        };
        let Some(party) = self.parties.get(&party_id) else {
            return Err((ErrorCode::NotInParty, "you are not in a party".to_string()));
        };
        if party.leader_character_id != leader_character_id {
            return Err((
                ErrorCode::NotPartyLeader,
                "only the party leader can kick members".to_string(),
            ));
        }
        if leader_character_id == target_character_id {
            return Err((
                ErrorCode::BadMessage,
                "use PartyLeave to leave your own party".to_string(),
            ));
        }
        if !party.members.contains(&target_character_id) {
            return Err((
                ErrorCode::PlayerNotFound,
                "target player is not in your party".to_string(),
            ));
        }
        Ok(self.remove_member(target_character_id))
    }

    /// Cleans up pending invites sent by or to a disconnecting character and removes
    /// them from any active party.
    pub fn handle_disconnect(&mut self, character_id: i64) -> PartyRemovalOutcome {
        self.pending_invites.retain(|_, inv| {
            inv.from_character_id != character_id && inv.target_character_id != character_id
        });
        self.remove_member(character_id)
    }

    /// Drops all pending invites whose `expires_at_tick <= current_tick`.
    pub fn expire_invites(&mut self, current_tick: u64) {
        self.pending_invites
            .retain(|_, inv| current_tick < inv.expires_at_tick);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn invite_accept_leader_transfer_and_auto_disband() {
        let mut mgr = PartyManager::new();
        let inv1 = mgr
            .create_invite(1, "Alice".into(), 2, 0)
            .expect("invite 1->2");
        let pid = mgr
            .respond_invite(2, inv1.invite_id, true, true, 10)
            .expect("accept")
            .expect("party created");
        assert_eq!(mgr.get_party(pid).unwrap().leader_character_id, 1);
        assert_eq!(mgr.get_party(pid).unwrap().members, vec![1, 2]);

        // Non-leader cannot invite.
        let err = mgr.create_invite(2, "Bob".into(), 3, 20).unwrap_err();
        assert_eq!(err.0, ErrorCode::NotPartyLeader);

        // Leader invites 3rd member.
        let inv2 = mgr
            .create_invite(1, "Alice".into(), 3, 25)
            .expect("invite 1->3");
        let pid2 = mgr
            .respond_invite(3, inv2.invite_id, true, true, 30)
            .expect("accept 3")
            .expect("joined");
        assert_eq!(pid, pid2);
        assert_eq!(mgr.get_party(pid).unwrap().members, vec![1, 2, 3]);

        // Leader leaves -> leadership transfers to oldest remaining member (2).
        let out = mgr.remove_member(1);
        assert_eq!(
            out,
            PartyRemovalOutcome::Updated {
                removed_character_id: 1,
                remaining_party_id: pid,
            }
        );
        assert_eq!(mgr.get_party(pid).unwrap().leader_character_id, 2);
        assert_eq!(mgr.get_party(pid).unwrap().members, vec![2, 3]);

        // Member 2 kicks member 3 -> drops below 2 -> auto-disband.
        let out2 = mgr.kick_member(2, 3).expect("kick");
        assert_eq!(
            out2,
            PartyRemovalOutcome::Disbanded {
                cleared_members: vec![3, 2],
            }
        );
        assert!(mgr.get_party(pid).is_none());
        assert!(mgr.party_id_for(2).is_none());
        assert!(mgr.party_id_for(3).is_none());
    }

    #[test]
    fn invite_expires_after_30_seconds() {
        let mut mgr = PartyManager::new();
        let inv = mgr
            .create_invite(1, "Alice".into(), 2, 100)
            .expect("invite");
        mgr.expire_invites(100 + PARTY_INVITE_TIMEOUT_TICKS);
        let err = mgr
            .respond_invite(
                2,
                inv.invite_id,
                true,
                true,
                100 + PARTY_INVITE_TIMEOUT_TICKS,
            )
            .unwrap_err();
        assert_eq!(err.0, ErrorCode::InviteNotFound);
    }

    #[test]
    fn round_robin_rotates_across_eligible_members() {
        let mut party = Party {
            party_id: 1,
            leader_character_id: 10,
            members: vec![10, 20, 30],
            loot_rr_index: 0,
        };
        assert_eq!(party.next_round_robin_owner(&[10, 20, 30]), Some(10));
        assert_eq!(party.next_round_robin_owner(&[10, 20, 30]), Some(20));
        // If 30 is out of range, skips to 10.
        assert_eq!(party.next_round_robin_owner(&[10, 20]), Some(10));
        assert_eq!(party.next_round_robin_owner(&[10, 20, 30]), Some(20));
        assert_eq!(party.next_round_robin_owner(&[10, 20, 30]), Some(30));
    }
}
