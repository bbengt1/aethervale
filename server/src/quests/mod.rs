//! Canonical starter quest catalog and vendor stock (ADR-0011, `protocol/messages.md` v0.6).

use crate::protocol::{
    LootItem, QuestEntry, QuestStatus, VendorCatalogItem, ARCHETYPE_QUEST_GIVER,
    ARCHETYPE_TIMBER_WOLF, ARCHETYPE_TRAINING_DUMMY, ARCHETYPE_WILD_BOAR,
};
use std::collections::BTreeMap;

/// Objective kind for a starter quest.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum QuestObjectiveKind {
    HitNpc,
    KillNpc,
}

/// Static definition of one canonical quest.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct QuestDef {
    pub id: &'static str,
    pub title: &'static str,
    pub description: &'static str,
    pub giver_archetype: &'static str,
    pub objective_kind: QuestObjectiveKind,
    pub target_archetype: &'static str,
    pub objective_text: &'static str,
    pub required: u32,
    pub reward_xp: u32,
    pub reward_gold: u32,
    pub reward_items: &'static [(&'static str, u32)],
}

/// Canonical Zone 1 starter quest catalog (ADR-0011).
pub const QUEST_CATALOG: &[QuestDef] = &[
    QuestDef {
        id: "training_grounds",
        title: "Training Grounds",
        description: "Test your combat skills by landing 3 ability hits on the Training Dummy.",
        giver_archetype: ARCHETYPE_QUEST_GIVER,
        objective_kind: QuestObjectiveKind::HitNpc,
        target_archetype: ARCHETYPE_TRAINING_DUMMY,
        objective_text: "Hit Training Dummy",
        required: 3,
        reward_xp: 40,
        reward_gold: 10,
        reward_items: &[("minor_healing_potion", 2)],
    },
    QuestDef {
        id: "cull_the_pack",
        title: "Cull the Pack",
        description:
            "Thin out the Timber Wolves prowling near the starter camp by slaying 3 of them.",
        giver_archetype: ARCHETYPE_QUEST_GIVER,
        objective_kind: QuestObjectiveKind::KillNpc,
        target_archetype: ARCHETYPE_TIMBER_WOLF,
        objective_text: "Slay Timber Wolves",
        required: 3,
        reward_xp: 75,
        reward_gold: 20,
        reward_items: &[("wolfhide_jerkin", 1)],
    },
    QuestDef {
        id: "tusk_trouble",
        title: "Tusk Trouble",
        description: "Clear the aggressive Wild Boars out of the woods by slaying 2 of them.",
        giver_archetype: ARCHETYPE_QUEST_GIVER,
        objective_kind: QuestObjectiveKind::KillNpc,
        target_archetype: ARCHETYPE_WILD_BOAR,
        objective_text: "Slay Wild Boars",
        required: 2,
        reward_xp: 110,
        reward_gold: 30,
        reward_items: &[("boarhide_helm", 1)],
    },
];

/// Look up a quest definition by `quest_id`.
pub fn lookup_quest(quest_id: &str) -> Option<&'static QuestDef> {
    QUEST_CATALOG.iter().find(|q| q.id == quest_id)
}

/// Persisted per-character progress for a single quest.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PersistedQuestState {
    pub quest_id: String,
    pub status: QuestStatus,
    pub progress: u32,
}

/// Builds the full authoritative `QuestSync.quests` list for a character.
pub fn build_quest_sync_entries(states: &BTreeMap<String, PersistedQuestState>) -> Vec<QuestEntry> {
    QUEST_CATALOG
        .iter()
        .map(|def| {
            let (status, progress) = match states.get(def.id) {
                Some(st) => (st.status, st.progress.min(def.required)),
                None => (QuestStatus::Available, 0),
            };
            QuestEntry {
                quest_id: def.id.to_string(),
                title: def.title.to_string(),
                description: def.description.to_string(),
                giver_archetype: def.giver_archetype.to_string(),
                status,
                objective_text: def.objective_text.to_string(),
                progress,
                required: def.required,
                reward_xp: def.reward_xp,
                reward_gold: def.reward_gold,
                reward_items: def
                    .reward_items
                    .iter()
                    .map(|(item_id, quantity)| LootItem {
                        item_id: (*item_id).to_string(),
                        quantity: *quantity,
                    })
                    .collect(),
            }
        })
        .collect()
}

/// Static definition of one vendor stock entry.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct VendorStockEntry {
    pub item_id: &'static str,
    pub buy_price: u32,
    pub sell_price: u32,
}

/// Canonical Zone 1 vendor stock for Merchant Mara (ADR-0011).
pub const VENDOR_STOCK: &[VendorStockEntry] = &[
    VendorStockEntry {
        item_id: "minor_healing_potion",
        buy_price: 8,
        sell_price: 3,
    },
    VendorStockEntry {
        item_id: "minor_mana_draught",
        buy_price: 8,
        sell_price: 3,
    },
    VendorStockEntry {
        item_id: "iron_broadsword",
        buy_price: 30,
        sell_price: 12,
    },
    VendorStockEntry {
        item_id: "apprentice_ash_staff",
        buy_price: 30,
        sell_price: 12,
    },
    VendorStockEntry {
        item_id: "sanctified_mace",
        buy_price: 30,
        sell_price: 12,
    },
    VendorStockEntry {
        item_id: "wolfhide_jerkin",
        buy_price: 36,
        sell_price: 15,
    },
];

/// Look up a vendor stock entry by `item_id`.
pub fn lookup_vendor_item(item_id: &str) -> Option<&'static VendorStockEntry> {
    VENDOR_STOCK.iter().find(|entry| entry.item_id == item_id)
}

/// Builds the wire `VendorCatalog.items` list for Merchant Mara.
pub fn build_vendor_catalog_items() -> Vec<VendorCatalogItem> {
    VENDOR_STOCK
        .iter()
        .map(|entry| VendorCatalogItem {
            item_id: entry.item_id.to_string(),
            buy_price: entry.buy_price,
            sell_price: entry.sell_price,
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::items::lookup_item;

    #[test]
    fn quest_catalog_has_three_valid_starter_quests() {
        assert_eq!(QUEST_CATALOG.len(), 3);
        for q in QUEST_CATALOG {
            assert!(q.required > 0);
            assert!(q.reward_xp > 0);
            assert!(q.reward_gold > 0);
            for &(item_id, qty) in q.reward_items {
                assert!(qty > 0);
                assert!(
                    lookup_item(item_id).is_some(),
                    "unknown quest reward item {item_id}"
                );
            }
        }
    }

    #[test]
    fn vendor_stock_enforces_anti_exploit_pricing_and_matches_item_catalog() {
        assert_eq!(VENDOR_STOCK.len(), 6);
        for entry in VENDOR_STOCK {
            let item = lookup_item(entry.item_id).unwrap_or_else(|| {
                panic!("vendor item {} missing from ITEM_CATALOG", entry.item_id)
            });
            assert_eq!(
                entry.sell_price, item.sell_value,
                "vendor sell_price mismatch for {}",
                entry.item_id
            );
            assert!(
                entry.buy_price > 2 * entry.sell_price,
                "anti-exploit rule violated for {}: buy={} sell={}",
                entry.item_id,
                entry.buy_price,
                entry.sell_price
            );
        }
    }
}
