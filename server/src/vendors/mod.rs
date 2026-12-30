//! Per-vendor stock for Kingsmarket (Zone 3) and the existing zone vendors
//! (Merchant Mara, Quartermaster Bram), plus the economy checks for M19.
//!
//! Stock is keyed by vendor NPC entity id, not by zone. Buyback is each item's
//! existing sell_value (Architect ruling: Mara and Bram are unchanged).

use crate::items::lookup_item;
use crate::protocol::VendorCatalogItem;
use crate::quests::{vendor_stock_for_zone, VendorStockEntry};

/// Merchant Mara (Zone 1).
pub const VENDOR_MARA: u64 = 1_000_007;
/// Quartermaster Bram (Zone 2).
pub const VENDOR_BRAM: u64 = 1_000_101;

/// Kingsmarket vendors.
pub const KM_GARRICK: u64 = 1_000_200;
pub const KM_BRUNHILD: u64 = 1_000_201;
pub const KM_MIRELLE: u64 = 1_000_202;
pub const KM_ODETTE: u64 = 1_000_203;
pub const KM_TOBIN: u64 = 1_000_204;
pub const KM_HOBB: u64 = 1_000_205;
pub const KM_WREN: u64 = 1_000_206;
/// Aldous Goldquill, the Auctioneer (placeholder until M20; not a vendor).
pub const KM_ALDOUS: u64 = 1_000_207;

/// Line the placeholder Auctioneer says when a player tries to trade with him.
pub const AUCTIONEER_PLACEHOLDER_LINE: &str = "The Auction House opens soon.";

/// Maximum number of limited items one vendor may carry.
pub const MAX_LIMITED_ITEMS_PER_VENDOR: usize = 2;

/// Limited stock refills this many seconds after the player bought from it.
pub const LIMITED_STOCK_RESTOCK_SECS: i64 = 15 * 60;

/// One item a vendor sells.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct VendorItem {
    pub item_id: &'static str,
    /// Price the vendor charges per unit.
    pub price: u32,
    /// None for unlimited goods; Some(n) = n per player, restocking
    /// LIMITED_STOCK_RESTOCK_SECS after that player buys.
    pub limited_per_player: Option<u32>,
}

const fn unlimited(item_id: &'static str, price: u32) -> VendorItem {
    VendorItem {
        item_id,
        price,
        limited_per_player: None,
    }
}

const fn limited(item_id: &'static str, price: u32, per_player: u32) -> VendorItem {
    VendorItem {
        item_id,
        price,
        limited_per_player: Some(per_player),
    }
}

/// One vendor and its stock.
#[derive(Debug, Clone, Copy)]
pub struct VendorDef {
    pub npc_entity_id: u64,
    pub name: &'static str,
    pub stock: &'static [VendorItem],
}

const GARRICK_STOCK: &[VendorItem] = &[
    unlimited("copper_dagger", 24),
    unlimited("hunting_knife", 40),
    unlimited("iron_broadsword", 30),
    unlimited("apprentice_ash_staff", 30),
    unlimited("sanctified_mace", 30),
    unlimited("forged_iron_blade", 100),
    unlimited("ashen_greatsword", 70),
    limited("ashen_iron_greatsword", 208, 3),
];

const BRUNHILD_STOCK: &[VendorItem] = &[
    unlimited("iron_chain_coif", 44),
    unlimited("iron_chain_hauberk", 96),
    unlimited("iron_plate_helm", 72),
    unlimited("iron_plate_cuirass", 140),
    unlimited("forged_iron_helm", 96),
    unlimited("forged_iron_chestplate", 128),
    unlimited("ashen_scale_cuirass", 80),
    limited("basalt_warden_helm", 160, 3),
];

// Bags (small_linen_bag, leather_satchel) come later, so Mirelle has no limited item yet.
const MIRELLE_STOCK: &[VendorItem] = &[
    unlimited("linen_cap", 16),
    unlimited("linen_tunic", 20),
    unlimited("wolfhide_jerkin", 36),
    unlimited("cured_leather_tunic", 48),
    unlimited("boarhide_helm", 88),
];

const ODETTE_STOCK: &[VendorItem] = &[
    unlimited("minor_healing_potion", 8),
    unlimited("minor_mana_draught", 8),
    unlimited("greater_healing_potion", 20),
    unlimited("greater_mana_draught", 20),
    limited("silverleaf_salve", 48, 3),
    unlimited("weak_antidote", 12),
    unlimited("silverleaf_herb", 8),
    unlimited("empty_vial", 4),
];

const TOBIN_STOCK: &[VendorItem] = &[
    unlimited("mining_pick", 20),
    unlimited("skinning_knife", 16),
    unlimited("simple_torch", 4),
    unlimited("empty_vial", 4),
    unlimited("crystal_vial", 12),
    unlimited("linen_cloth", 6),
    unlimited("coarse_thread", 4),
    unlimited("iron_ore", 16),
];

const HOBB_STOCK: &[VendorItem] = &[
    unlimited("loaf_of_bread", 4),
    unlimited("cheese_wedge", 6),
    unlimited("smoked_boar_sausage", 10),
    unlimited("mug_of_ale", 4),
    unlimited("apple_cider", 6),
    unlimited("hearty_stew", 16),
];

// Ammunition (rough_arrows, iron_tipped_arrows, bodkin_arrows) comes later.
const WREN_STOCK: &[VendorItem] = &[
    unlimited("short_bow", 36),
    unlimited("hunting_bow", 60),
    unlimited("long_bow", 90),
    unlimited("yew_longbow", 130),
    limited("ash_recurve_bow", 180, 3),
    unlimited("bowstring", 8),
];

/// Kingsmarket vendors (the Auctioneer is not a vendor).
pub const KINGSMARKET_VENDORS: &[VendorDef] = &[
    VendorDef {
        npc_entity_id: KM_GARRICK,
        name: "Garrick Ironhand",
        stock: GARRICK_STOCK,
    },
    VendorDef {
        npc_entity_id: KM_BRUNHILD,
        name: "Brunhild Stoneguard",
        stock: BRUNHILD_STOCK,
    },
    VendorDef {
        npc_entity_id: KM_MIRELLE,
        name: "Mirelle Threadwhistle",
        stock: MIRELLE_STOCK,
    },
    VendorDef {
        npc_entity_id: KM_ODETTE,
        name: "Odette Vialbright",
        stock: ODETTE_STOCK,
    },
    VendorDef {
        npc_entity_id: KM_TOBIN,
        name: "Tobin Copperkettle",
        stock: TOBIN_STOCK,
    },
    VendorDef {
        npc_entity_id: KM_HOBB,
        name: "Hobb Barrelwick",
        stock: HOBB_STOCK,
    },
    VendorDef {
        npc_entity_id: KM_WREN,
        name: "Wren Quickfletch",
        stock: WREN_STOCK,
    },
];

fn from_zone_stock(stock: &'static [VendorStockEntry]) -> Vec<VendorItem> {
    stock
        .iter()
        .map(|e| unlimited(e.item_id, e.buy_price))
        .collect()
}

/// Returns the stock of vendor npc_entity_id.
///
/// Kingsmarket vendors each have their own list. Merchant Mara and
/// Quartermaster Bram keep their existing lists, all unlimited. Any other
/// vendor keeps the zone list it served before (Zone 2 list for Zone 2,
/// Mara's list otherwise).
pub fn vendor_stock_for_npc(zone_id: u32, npc_entity_id: u64) -> Vec<VendorItem> {
    if let Some(v) = KINGSMARKET_VENDORS
        .iter()
        .find(|v| v.npc_entity_id == npc_entity_id)
    {
        #[allow(unused_mut)]
        let mut stock = v.stock.to_vec();
        #[cfg(test)]
        if let Some((item, limit)) = TEST_LIMITED_STOCK.with(|c| c.get()) {
            for entry in &mut stock {
                if entry.item_id == item {
                    entry.limited_per_player = Some(limit);
                }
            }
        }
        return stock;
    }
    if npc_entity_id == VENDOR_BRAM {
        return from_zone_stock(crate::quests::ZONE_2_VENDOR_STOCK);
    }
    if npc_entity_id == VENDOR_MARA {
        return from_zone_stock(crate::quests::VENDOR_STOCK);
    }
    from_zone_stock(vendor_stock_for_zone(zone_id))
}

#[cfg(test)]
thread_local! {
    static TEST_LIMITED_STOCK: std::cell::Cell<Option<(&'static str, u32)>> =
        const { std::cell::Cell::new(None) };
}

/// Test fixture: makes one Kingsmarket item limited (E17).
#[cfg(test)]
pub(crate) fn set_test_limited_stock(v: Option<(&'static str, u32)>) {
    TEST_LIMITED_STOCK.with(|c| c.set(v));
}

/// Buyback a vendor pays per unit of item_id: the item's existing sell_value.
pub fn buyback_value(item_id: &str) -> u32 {
    lookup_item(item_id).map(|d| d.sell_value).unwrap_or(0)
}

/// Checked unit_price * quantity in the u32 gold unit (None on overflow).
pub fn checked_total(unit_price: u32, quantity: u32) -> Option<u32> {
    unit_price.checked_mul(quantity)
}

/// Builds catalog entries for one vendor. limited_state returns
/// (stock_remaining, restock_seconds) for a limited item for this player.
pub fn build_catalog(
    stock: &[VendorItem],
    mut limited_state: impl FnMut(&VendorItem) -> (u32, u32),
) -> Vec<VendorCatalogItem> {
    stock
        .iter()
        .map(|entry| {
            let (stock_remaining, restock_seconds) = if entry.limited_per_player.is_some() {
                let (r, s) = limited_state(entry);
                (Some(r), Some(s))
            } else {
                (None, None)
            };
            VendorCatalogItem {
                item_id: entry.item_id.to_string(),
                buy_price: entry.price,
                sell_price: buyback_value(entry.item_id),
                stock_remaining,
                restock_seconds,
            }
        })
        .collect()
}

/// Economy rule check (E1): every stock entry names a catalog item, and no
/// vendor sells an item for less than or equal to what vendors pay back for it.
pub fn check_no_profit_loops(vendors: &[(&str, &[VendorItem])]) -> Result<(), String> {
    for (vendor, stock) in vendors {
        for entry in *stock {
            let Some(def) = lookup_item(entry.item_id) else {
                return Err(format!(
                    "{vendor}: '{}' is not in ITEM_CATALOG",
                    entry.item_id
                ));
            };
            if entry.price == 0 {
                return Err(format!("{vendor}: '{}' has price 0", entry.item_id));
            }
            if entry.price <= def.sell_value {
                return Err(format!(
                    "{vendor}: '{}' sells for {} but buyback is {} (profit loop)",
                    entry.item_id, entry.price, def.sell_value
                ));
            }
        }
    }
    Ok(())
}

/// E8: no vendor carries more than MAX_LIMITED_ITEMS_PER_VENDOR limited items.
pub fn check_limited_item_counts(vendors: &[(&str, &[VendorItem])]) -> Result<(), String> {
    for (vendor, stock) in vendors {
        let n = stock
            .iter()
            .filter(|e| e.limited_per_player.is_some())
            .count();
        if n > MAX_LIMITED_ITEMS_PER_VENDOR {
            return Err(format!("{vendor}: {n} limited items"));
        }
        if stock
            .iter()
            .any(|e| matches!(e.limited_per_player, Some(0)))
        {
            return Err(format!("{vendor}: limited item with 0 stock"));
        }
    }
    Ok(())
}

/// All vendors in the game, for the CI economy checks.
pub fn all_vendors() -> Vec<(&'static str, Vec<VendorItem>)> {
    let mut out = vec![
        (
            "Merchant Mara",
            from_zone_stock(crate::quests::VENDOR_STOCK),
        ),
        (
            "Quartermaster Bram",
            from_zone_stock(crate::quests::ZONE_2_VENDOR_STOCK),
        ),
    ];
    for v in KINGSMARKET_VENDORS {
        out.push((v.name, v.stock.to_vec()));
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn borrowed<'a>(v: &'a [(&'static str, Vec<VendorItem>)]) -> Vec<(&'a str, &'a [VendorItem])> {
        v.iter().map(|(n, s)| (*n, s.as_slice())).collect()
    }

    /// E1 (CI): no vendor sells any item for less than its buyback value.
    #[test]
    fn e1_no_vendor_sells_below_buyback() {
        let all = all_vendors();
        assert_eq!(all.len(), 9);
        check_no_profit_loops(&borrowed(&all)).expect("profit loop in vendor data");
    }

    /// E1: the check fails when a fixture prices an item at or below its buyback.
    #[test]
    fn e1_fixture_priced_at_or_below_buyback_fails() {
        let sell = buyback_value("iron_broadsword");
        let at = [unlimited("iron_broadsword", sell)];
        let below = [unlimited("iron_broadsword", sell - 1)];
        assert!(check_no_profit_loops(&[("fixture", &at)]).is_err());
        assert!(check_no_profit_loops(&[("fixture", &below)]).is_err());
        let unknown = [unlimited("not_an_item", 100)];
        assert!(check_no_profit_loops(&[("fixture", &unknown)]).is_err());
    }

    /// E8 (CI): no vendor has more than 2 limited items.
    #[test]
    fn e8_no_vendor_has_more_than_two_limited_items() {
        let all = all_vendors();
        check_limited_item_counts(&borrowed(&all)).expect("too many limited items");
        let three = [
            limited("short_bow", 36, 1),
            limited("long_bow", 90, 1),
            limited("ash_recurve_bow", 180, 1),
        ];
        assert!(check_limited_item_counts(&[("fixture", &three)]).is_err());
    }

    #[test]
    fn kingsmarket_stock_is_per_vendor() {
        let g = vendor_stock_for_npc(3, KM_GARRICK);
        let h = vendor_stock_for_npc(3, KM_HOBB);
        assert!(g.iter().any(|e| e.item_id == "iron_broadsword"));
        assert!(!h.iter().any(|e| e.item_id == "iron_broadsword"));
        assert!(h.iter().any(|e| e.item_id == "loaf_of_bread"));
        // Bags and ammunition are not sold yet.
        for (_, stock) in all_vendors() {
            for e in stock {
                assert!(!e.item_id.contains("bag") && !e.item_id.contains("satchel"));
                assert!(!e.item_id.contains("arrows"));
            }
        }
    }

    #[test]
    fn mara_and_bram_keep_their_lists_and_prices() {
        let mara = vendor_stock_for_npc(1, VENDOR_MARA);
        assert_eq!(mara.len(), 6);
        assert_eq!(mara[0].price, 8);
        let bram = vendor_stock_for_npc(2, VENDOR_BRAM);
        assert_eq!(bram.len(), 6);
        assert_eq!(buyback_value("wolf_pelt"), 4);
        assert_eq!(buyback_value("iron_broadsword"), 12);
    }

    /// E15: checked multiplication reports overflow instead of wrapping.
    #[test]
    fn e15_checked_multiplication_detects_overflow() {
        assert_eq!(checked_total(30, 200), Some(6000));
        assert_eq!(checked_total(u32::MAX, u32::MAX), None);
        assert_eq!(checked_total(u32::MAX / 2 + 1, 2), None);
        assert_eq!(checked_total(u32::MAX, 1), Some(u32::MAX));
    }
}
