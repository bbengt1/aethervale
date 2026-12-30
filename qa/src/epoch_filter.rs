//! Protocol v12 client-side `zone_epoch` filter model (ADR-0023 §8.4,
//! `protocol/messages.md` "Server-to-Client `zone_epoch` Classification Table").
//!
//! The harness feeds every inbound server frame (as raw JSON, so an omitted
//! `zone_epoch` is distinguishable from `0`) through [`EpochFilter::observe`].

use serde_json::Value;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Decision {
    /// Apply the message.
    Apply,
    /// Drop a stale or epoch-less zone-scoped message.
    Drop,
    /// Drop and log a protocol warning (Mixed message missing a required epoch).
    DropWarn,
}

const ZONE_SCOPED: &[&str] = &[
    "Spawn",
    "Despawn",
    "WorldSnapshot",
    "CombatEvent",
    "LootSpawn",
    "LootDespawn",
    "WorldObjectSync",
    "WorldObjectUpdate",
    "VendorCatalog",
    "NpcVoice",
];

const ZONE_CHAT: &[&str] = &["say", "yell", "zone", "npc"];

#[derive(Debug, Clone, Default)]
pub struct EpochFilter {
    pub current_epoch: u64,
    pub self_entity_id: Option<u64>,
    pub warnings: Vec<String>,
    pub dropped: usize,
}

impl EpochFilter {
    /// Classify without mutating state.
    pub fn peek(&self, msg: &Value) -> Decision {
        let mut clone = self.clone();
        clone.observe(msg)
    }

    pub fn observe(&mut self, msg: &Value) -> Decision {
        let ty = msg.get("type").and_then(Value::as_str).unwrap_or("");
        let epoch = msg.get("zone_epoch").and_then(Value::as_u64);
        let decision = match ty {
            "LoginOk" => {
                self.current_epoch = msg
                    .get("transfer_epoch")
                    .and_then(Value::as_u64)
                    .unwrap_or(0);
                self.self_entity_id = msg.get("entity_id").and_then(Value::as_u64);
                Decision::Apply
            }
            "ZoneTransfer" => {
                if let Some(e) = msg.get("transfer_epoch").and_then(Value::as_u64) {
                    self.current_epoch = e;
                }
                Decision::Apply
            }
            t if ZONE_SCOPED.contains(&t) => match epoch {
                Some(e) if e == self.current_epoch => Decision::Apply,
                _ => Decision::Drop,
            },
            "EquipmentUpdate" => {
                let other = match (
                    msg.get("entity_id").and_then(Value::as_u64),
                    self.self_entity_id,
                ) {
                    (Some(id), Some(me)) => id != me,
                    _ => true,
                };
                match epoch {
                    Some(e) if e == self.current_epoch => Decision::Apply,
                    Some(_) => Decision::Drop,
                    None if other => {
                        self.warnings
                            .push("EquipmentUpdate for another entity without zone_epoch".into());
                        Decision::DropWarn
                    }
                    None => Decision::Apply,
                }
            }
            "ChatBroadcast" => {
                let channel = msg.get("channel").and_then(Value::as_str).unwrap_or("");
                match epoch {
                    Some(e) if e == self.current_epoch => Decision::Apply,
                    Some(_) => Decision::Drop,
                    None if ZONE_CHAT.contains(&channel) => {
                        self.warnings
                            .push(format!("ChatBroadcast on {channel} without zone_epoch"));
                        Decision::DropWarn
                    }
                    None => Decision::Apply,
                }
            }
            // CraftRecipesSync / Error without an epoch are account-level.
            "CraftRecipesSync" | "Error" => match epoch {
                Some(e) if e != self.current_epoch => Decision::Drop,
                _ => Decision::Apply,
            },
            // Account-level: always apply.
            _ => Decision::Apply,
        };
        if decision != Decision::Apply {
            self.dropped += 1;
        }
        decision
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn after_transfer() -> EpochFilter {
        let mut f = EpochFilter::default();
        assert_eq!(
            f.observe(&json!({"type":"LoginOk","entity_id":7,"transfer_epoch":0})),
            Decision::Apply
        );
        assert_eq!(
            f.observe(&json!({"type":"ZoneTransfer","transfer_epoch":1})),
            Decision::Apply
        );
        f
    }

    #[test]
    fn zone_scoped_old_epoch_or_missing_epoch_is_dropped() {
        let mut f = after_transfer();
        for t in ZONE_SCOPED {
            assert_eq!(
                f.observe(&json!({"type":t,"zone_epoch":0})),
                Decision::Drop,
                "{t}"
            );
            assert_eq!(f.observe(&json!({"type":t})), Decision::Drop, "{t}");
            assert_eq!(
                f.observe(&json!({"type":t,"zone_epoch":1})),
                Decision::Apply,
                "{t}"
            );
        }
    }

    #[test]
    fn mixed_rules_follow_section_8_4() {
        let mut f = after_transfer();
        // Present epoch: zone-scoped.
        assert_eq!(
            f.observe(&json!({"type":"EquipmentUpdate","entity_id":9,"zone_epoch":0})),
            Decision::Drop
        );
        assert_eq!(
            f.observe(&json!({"type":"ChatBroadcast","channel":"say","zone_epoch":0})),
            Decision::Drop
        );
        assert_eq!(
            f.observe(&json!({"type":"Error","code":"sold_out","zone_epoch":0})),
            Decision::Drop
        );
        assert_eq!(
            f.observe(&json!({"type":"CraftRecipesSync","zone_epoch":0})),
            Decision::Drop
        );
        assert_eq!(
            f.observe(&json!({"type":"Error","code":"sold_out","zone_epoch":1})),
            Decision::Apply
        );
        // Absent epoch.
        assert_eq!(
            f.observe(&json!({"type":"EquipmentUpdate","entity_id":9})),
            Decision::DropWarn
        );
        assert_eq!(
            f.observe(&json!({"type":"EquipmentUpdate","entity_id":7})),
            Decision::Apply
        );
        for ch in ZONE_CHAT {
            assert_eq!(
                f.observe(&json!({"type":"ChatBroadcast","channel":ch})),
                Decision::DropWarn,
                "{ch}"
            );
        }
        for ch in ["party", "guild", "system"] {
            assert_eq!(
                f.observe(&json!({"type":"ChatBroadcast","channel":ch})),
                Decision::Apply,
                "{ch}"
            );
        }
        assert_eq!(
            f.observe(&json!({"type":"CraftRecipesSync"})),
            Decision::Apply
        );
        assert_eq!(
            f.observe(&json!({"type":"Error","code":"bad_message"})),
            Decision::Apply
        );
        assert_eq!(f.warnings.len(), 5);
    }

    #[test]
    fn account_level_always_applies() {
        let mut f = after_transfer();
        for t in [
            "InventorySync",
            "EconomyResult",
            "QuestSync",
            "Pong",
            "ProgressionUpdate",
            "WorldTimeSync",
        ] {
            assert_eq!(f.observe(&json!({"type":t})), Decision::Apply, "{t}");
        }
    }
}
