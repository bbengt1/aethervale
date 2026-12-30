//! Canonical static item catalog, derived equipment stats, and deterministic
//! mob loot tables (ADR-0008, `protocol/messages.md` v0.5).

use crate::protocol::{
    CharacterClass, CharacterStats, EquipSlot, EquipmentLoadout, LootItem, ResourceType,
    ARCHETYPE_ASHEN_STALKER, ARCHETYPE_HOLLOW_RAVAGER, ARCHETYPE_MOSSBACK_GOLEM,
    ARCHETYPE_TIMBER_WOLF, ARCHETYPE_WILD_BOAR,
};

/// Item category.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ItemKind {
    Equipment,
    Consumable,
    Junk,
}

/// Item rarity tier.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ItemRarity {
    Common,
    Uncommon,
    Rare,
}

/// Static definition of one item in the canonical catalog.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ItemDef {
    pub id: &'static str,
    pub name: &'static str,
    pub kind: ItemKind,
    pub rarity: ItemRarity,
    pub max_stack: u32,
    pub sell_value: u32,
    pub slot: Option<EquipSlot>,
    pub class_restriction: Option<CharacterClass>,
    pub requires_mana: bool,
    pub bonus_hp: u32,
    pub bonus_power: u32,
    pub bonus_armor: u32,
    pub heal_hp: u32,
    pub restore_mana: u32,
    /// Whether the item can be moved in player economy (trade, mail, auction; ADR-0023 §3.4).
    pub tradable: bool,
}

impl ItemDef {
    /// Returns `true` if `class_id` is allowed to equip this item.
    pub fn can_equip_by(&self, class_id: CharacterClass) -> bool {
        if self.kind != ItemKind::Equipment || self.slot.is_none() {
            return false;
        }
        match self.class_restriction {
            Some(required) => required == class_id,
            None => true,
        }
    }

    /// Returns `true` if `class_id` is allowed to consume this item.
    pub fn can_use_by(&self, class_id: CharacterClass) -> bool {
        if self.kind != ItemKind::Consumable {
            return false;
        }
        if self.requires_mana && class_id.resource_type() != ResourceType::Mana {
            return false;
        }
        true
    }
}

/// Canonical 13-item starter catalog (ADR-0008).
pub const ITEM_CATALOG: &[ItemDef] = &[
    ItemDef {
        id: "minor_healing_potion",
        name: "Minor Healing Potion",
        kind: ItemKind::Consumable,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 3,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 40,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "minor_mana_draught",
        name: "Minor Mana Draught",
        kind: ItemKind::Consumable,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 3,
        slot: None,
        class_restriction: None,
        requires_mana: true,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 35,
        tradable: true,
    },
    ItemDef {
        id: "wolf_pelt",
        name: "Timber Wolf Pelt",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 4,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "boar_tusk",
        name: "Cracked Boar Tusk",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 6,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "iron_broadsword",
        name: "Iron Broadsword",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 12,
        slot: Some(EquipSlot::Weapon),
        class_restriction: Some(CharacterClass::Warrior),
        requires_mana: false,
        bonus_hp: 10,
        bonus_power: 4,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "apprentice_ash_staff",
        name: "Apprentice Ash Staff",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 12,
        slot: Some(EquipSlot::Weapon),
        class_restriction: Some(CharacterClass::Mage),
        requires_mana: false,
        bonus_hp: 5,
        bonus_power: 5,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "sanctified_mace",
        name: "Sanctified Mace",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 12,
        slot: Some(EquipSlot::Weapon),
        class_restriction: Some(CharacterClass::Cleric),
        requires_mana: false,
        bonus_hp: 10,
        bonus_power: 4,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "direwolf_fang_blade",
        name: "Direwolf Fang Blade",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 28,
        slot: Some(EquipSlot::Weapon),
        class_restriction: Some(CharacterClass::Warrior),
        requires_mana: false,
        bonus_hp: 15,
        bonus_power: 8,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "runed_frost_staff",
        name: "Runed Frost Staff",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 28,
        slot: Some(EquipSlot::Weapon),
        class_restriction: Some(CharacterClass::Mage),
        requires_mana: false,
        bonus_hp: 10,
        bonus_power: 9,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "sunsteel_warhammer",
        name: "Sunsteel Warhammer",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 28,
        slot: Some(EquipSlot::Weapon),
        class_restriction: Some(CharacterClass::Cleric),
        requires_mana: false,
        bonus_hp: 15,
        bonus_power: 7,
        bonus_armor: 2,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "wolfhide_jerkin",
        name: "Wolfhide Jerkin",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 15,
        slot: Some(EquipSlot::Chest),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 20,
        bonus_power: 0,
        bonus_armor: 2,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "boarhide_helm",
        name: "Boarhide Helm",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 22,
        slot: Some(EquipSlot::Head),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 18,
        bonus_power: 0,
        bonus_armor: 3,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "aether_charm",
        name: "Aethervale Charm",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Rare,
        max_stack: 1,
        sell_value: 45,
        slot: Some(EquipSlot::Trinket),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 15,
        bonus_power: 5,
        bonus_armor: 2,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    // --- Zone 2 (Ashenwood Hollow) Tier-2 items (ADR-0015, v0.7) ---
    ItemDef {
        id: "greater_healing_potion",
        name: "Greater Healing Potion",
        kind: ItemKind::Consumable,
        rarity: ItemRarity::Uncommon,
        max_stack: 20,
        sell_value: 8,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 90,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "greater_mana_draught",
        name: "Greater Mana Draught",
        kind: ItemKind::Consumable,
        rarity: ItemRarity::Uncommon,
        max_stack: 20,
        sell_value: 8,
        slot: None,
        class_restriction: None,
        requires_mana: true,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 75,
        tradable: true,
    },
    ItemDef {
        id: "ashen_fang",
        name: "Ashen Stalker Fang",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 10,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "mossy_core",
        name: "Mossback Stone Core",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 14,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "basalt_shard",
        name: "Heart of Basalt Shard",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Uncommon,
        max_stack: 20,
        sell_value: 24,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "ashen_greatsword",
        name: "Ashen Greatsword",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 28,
        slot: Some(EquipSlot::Weapon),
        class_restriction: Some(CharacterClass::Warrior),
        requires_mana: false,
        bonus_hp: 18,
        bonus_power: 10,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "hollow_oak_staff",
        name: "Hollow Oak Staff",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 28,
        slot: Some(EquipSlot::Weapon),
        class_restriction: Some(CharacterClass::Mage),
        requires_mana: false,
        bonus_hp: 14,
        bonus_power: 11,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "dawnbreaker_mace",
        name: "Dawnbreaker Mace",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 28,
        slot: Some(EquipSlot::Weapon),
        class_restriction: Some(CharacterClass::Cleric),
        requires_mana: false,
        bonus_hp: 16,
        bonus_power: 10,
        bonus_armor: 2,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "ashen_scale_cuirass",
        name: "Ashen Scale Cuirass",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 32,
        slot: Some(EquipSlot::Chest),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 34,
        bonus_power: 0,
        bonus_armor: 5,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "basalt_warden_helm",
        name: "Basalt Warden Helm",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Rare,
        max_stack: 1,
        sell_value: 40,
        slot: Some(EquipSlot::Head),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 30,
        bonus_power: 4,
        bonus_armor: 6,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "basalt_signet",
        name: "Basalt Signet",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Rare,
        max_stack: 1,
        sell_value: 45,
        slot: Some(EquipSlot::Trinket),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 28,
        bonus_power: 9,
        bonus_armor: 4,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    // --- Harvestable world-object items (ADR-0018, v0.8) ---
    ItemDef {
        id: "silverleaf_herb",
        name: "Silverleaf Herb",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 5,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "ashen_cap_mushroom",
        name: "Ashen Cap Mushroom",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 8,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "iron_ore",
        name: "Iron Ore",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 10,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    // --- Crafted Alchemy & Blacksmithing items (ADR-0019, v0.9) ---
    ItemDef {
        id: "ashen_mana_elixir",
        name: "Ashen Mana Elixir",
        kind: ItemKind::Consumable,
        rarity: ItemRarity::Uncommon,
        max_stack: 20,
        sell_value: 10,
        slot: None,
        class_restriction: None,
        requires_mana: true,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 75,
        tradable: true,
    },
    ItemDef {
        id: "silverleaf_salve",
        name: "Silverleaf Salve",
        kind: ItemKind::Consumable,
        rarity: ItemRarity::Uncommon,
        max_stack: 20,
        sell_value: 12,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 130,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "forged_iron_blade",
        name: "Forged Iron Blade",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 25,
        slot: Some(EquipSlot::Weapon),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 15,
        bonus_power: 7,
        bonus_armor: 1,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "forged_iron_helm",
        name: "Forged Iron Helm",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 24,
        slot: Some(EquipSlot::Head),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 22,
        bonus_power: 0,
        bonus_armor: 4,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "forged_iron_chestplate",
        name: "Forged Iron Chestplate",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 32,
        slot: Some(EquipSlot::Chest),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 34,
        bonus_power: 0,
        bonus_armor: 5,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "ashen_iron_greatsword",
        name: "Ashen Iron Greatsword",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Rare,
        max_stack: 1,
        sell_value: 52,
        slot: Some(EquipSlot::Weapon),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 26,
        bonus_power: 14,
        bonus_armor: 2,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    // --- Kingsmarket (Zone 3) goods. Bags and ammunition come later. ---
    ItemDef {
        id: "copper_dagger",
        name: "Copper Dagger",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 9,
        slot: Some(EquipSlot::Weapon),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 8,
        bonus_power: 3,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "hunting_knife",
        name: "Hunting Knife",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 16,
        slot: Some(EquipSlot::Weapon),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 10,
        bonus_power: 5,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "iron_chain_coif",
        name: "Iron Chain Coif",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 17,
        slot: Some(EquipSlot::Head),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 12,
        bonus_power: 0,
        bonus_armor: 2,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "iron_chain_hauberk",
        name: "Iron Chain Hauberk",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 38,
        slot: Some(EquipSlot::Chest),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 26,
        bonus_power: 0,
        bonus_armor: 4,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "iron_plate_helm",
        name: "Iron Plate Helm",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 28,
        slot: Some(EquipSlot::Head),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 18,
        bonus_power: 0,
        bonus_armor: 3,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "iron_plate_cuirass",
        name: "Iron Plate Cuirass",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 56,
        slot: Some(EquipSlot::Chest),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 40,
        bonus_power: 0,
        bonus_armor: 7,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "linen_cap",
        name: "Linen Cap",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 6,
        slot: Some(EquipSlot::Head),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 6,
        bonus_power: 0,
        bonus_armor: 1,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "linen_tunic",
        name: "Linen Tunic",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 8,
        slot: Some(EquipSlot::Chest),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 10,
        bonus_power: 0,
        bonus_armor: 1,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "cured_leather_tunic",
        name: "Cured Leather Tunic",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 19,
        slot: Some(EquipSlot::Chest),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 24,
        bonus_power: 0,
        bonus_armor: 3,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "weak_antidote",
        name: "Weak Antidote",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 4,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "empty_vial",
        name: "Empty Vial",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 1,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "crystal_vial",
        name: "Crystal Vial",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 4,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "mining_pick",
        name: "Mining Pick",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 8,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "skinning_knife",
        name: "Skinning Knife",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 6,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "simple_torch",
        name: "Simple Torch",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 1,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "linen_cloth",
        name: "Linen Cloth",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 2,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "coarse_thread",
        name: "Coarse Thread",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 1,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "loaf_of_bread",
        name: "Loaf of Bread",
        kind: ItemKind::Consumable,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 1,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "cheese_wedge",
        name: "Cheese Wedge",
        kind: ItemKind::Consumable,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 2,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "smoked_boar_sausage",
        name: "Smoked Boar Sausage",
        kind: ItemKind::Consumable,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 4,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "mug_of_ale",
        name: "Mug of Ale",
        kind: ItemKind::Consumable,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 1,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "apple_cider",
        name: "Apple Cider",
        kind: ItemKind::Consumable,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 2,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "hearty_stew",
        name: "Hearty Stew",
        kind: ItemKind::Consumable,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 6,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "short_bow",
        name: "Short Bow",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 14,
        slot: Some(EquipSlot::Weapon),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 6,
        bonus_power: 5,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "long_bow",
        name: "Long Bow",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 36,
        slot: Some(EquipSlot::Weapon),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 12,
        bonus_power: 9,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "hunting_bow",
        name: "Hunting Bow",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Common,
        max_stack: 1,
        sell_value: 24,
        slot: Some(EquipSlot::Weapon),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 9,
        bonus_power: 7,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "yew_longbow",
        name: "Yew Longbow",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Uncommon,
        max_stack: 1,
        sell_value: 52,
        slot: Some(EquipSlot::Weapon),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 16,
        bonus_power: 11,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "ash_recurve_bow",
        name: "Ash Recurve Bow",
        kind: ItemKind::Equipment,
        rarity: ItemRarity::Rare,
        max_stack: 1,
        sell_value: 72,
        slot: Some(EquipSlot::Weapon),
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 20,
        bonus_power: 13,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
    ItemDef {
        id: "bowstring",
        name: "Bowstring",
        kind: ItemKind::Junk,
        rarity: ItemRarity::Common,
        max_stack: 20,
        sell_value: 3,
        slot: None,
        class_restriction: None,
        requires_mana: false,
        bonus_hp: 0,
        bonus_power: 0,
        bonus_armor: 0,
        heal_hp: 0,
        restore_mana: 0,
        tradable: true,
    },
];

/// Food sold in Kingsmarket: total HP restored over time, only while out of combat.
/// `(item_id, total_heal_hp)`.
pub const FOOD_HOT: &[(&str, u32)] = &[
    ("loaf_of_bread", 20),
    ("cheese_wedge", 30),
    ("smoked_boar_sausage", 40),
    ("mug_of_ale", 16),
    ("apple_cider", 24),
    ("hearty_stew", 80),
];

/// Seconds over which a food heal-over-time is delivered (one tick of healing per second).
pub const FOOD_HOT_DURATION_SECS: u32 = 10;

/// Returns the total heal-over-time HP for a food item, if `item_id` is food.
pub fn food_hot_total(item_id: &str) -> Option<u32> {
    FOOD_HOT
        .iter()
        .find(|(id, _)| *id == item_id)
        .map(|(_, total)| *total)
}

/// Looks up an item definition by its canonical `item_id`.
pub fn lookup_item(item_id: &str) -> Option<&'static ItemDef> {
    ITEM_CATALOG.iter().find(|item| item.id == item_id)
}

/// Computes derived `(bonus_hp, bonus_power, bonus_armor)` and `max_hp` for a
/// character of `(class_id, level)` wearing `equipment`.
pub fn compute_character_stats(
    class_id: CharacterClass,
    level: u32,
    equipment: &EquipmentLoadout,
) -> CharacterStats {
    let mut bonus_hp = 0u32;
    let mut bonus_power = 0u32;
    let mut bonus_armor = 0u32;

    for item_id in [
        equipment.weapon.as_deref(),
        equipment.head.as_deref(),
        equipment.chest.as_deref(),
        equipment.trinket.as_deref(),
    ]
    .into_iter()
    .flatten()
    {
        if let Some(def) = lookup_item(item_id) {
            bonus_hp = bonus_hp.saturating_add(def.bonus_hp);
            bonus_power = bonus_power.saturating_add(def.bonus_power);
            bonus_armor = bonus_armor.saturating_add(def.bonus_armor);
        }
    }

    let base_hp = class_id.max_hp_for_level(level);
    CharacterStats {
        max_hp: base_hp.saturating_add(bonus_hp),
        bonus_hp,
        bonus_power,
        bonus_armor,
    }
}

fn class_common_weapon(class_id: CharacterClass) -> &'static str {
    match class_id {
        CharacterClass::Warrior => "iron_broadsword",
        CharacterClass::Mage => "apprentice_ash_staff",
        CharacterClass::Cleric => "sanctified_mace",
    }
}

fn class_uncommon_weapon(class_id: CharacterClass) -> &'static str {
    match class_id {
        CharacterClass::Warrior => "direwolf_fang_blade",
        CharacterClass::Mage => "runed_frost_staff",
        CharacterClass::Cleric => "sunsteel_warhammer",
    }
}

fn class_tier2_weapon(class_id: CharacterClass) -> &'static str {
    match class_id {
        CharacterClass::Warrior => "ashen_greatsword",
        CharacterClass::Mage => "hollow_oak_staff",
        CharacterClass::Cleric => "dawnbreaker_mace",
    }
}

/// Deterministic mob loot roll (ADR-0008).
///
/// Returns `Some((gold, items))` for hostile NPCs (`timber_wolf`, `wild_boar`)
/// and `None` for non-lootable archetypes such as `training_dummy`.
pub fn roll_mob_loot(
    archetype: &str,
    killer_class: CharacterClass,
    tick: u64,
    npc_entity_id: u64,
) -> Option<(u32, Vec<LootItem>)> {
    let roll = (tick ^ npc_entity_id) % 100;
    match archetype {
        ARCHETYPE_TIMBER_WOLF => {
            let gold = 3 + (tick.wrapping_add(npc_entity_id) % 4) as u32;
            let bonus_item = if roll < 40 {
                "minor_healing_potion"
            } else if roll < 65 {
                "wolfhide_jerkin"
            } else if roll < 90 {
                class_common_weapon(killer_class)
            } else {
                class_uncommon_weapon(killer_class)
            };
            Some((
                gold,
                vec![
                    LootItem {
                        item_id: "wolf_pelt".to_string(),
                        quantity: 1,
                    },
                    LootItem {
                        item_id: bonus_item.to_string(),
                        quantity: 1,
                    },
                ],
            ))
        }
        ARCHETYPE_WILD_BOAR => {
            let gold = 6 + (tick.wrapping_add(npc_entity_id) % 7) as u32;
            let bonus_item = if roll < 15 {
                "minor_healing_potion"
            } else if roll < 30 {
                "minor_mana_draught"
            } else if roll < 60 {
                "boarhide_helm"
            } else if roll < 90 {
                class_uncommon_weapon(killer_class)
            } else {
                "aether_charm"
            };
            Some((
                gold,
                vec![
                    LootItem {
                        item_id: "boar_tusk".to_string(),
                        quantity: 1,
                    },
                    LootItem {
                        item_id: bonus_item.to_string(),
                        quantity: 1,
                    },
                ],
            ))
        }
        ARCHETYPE_ASHEN_STALKER => {
            let gold = 11 + (tick.wrapping_add(npc_entity_id) % 8) as u32;
            let bonus_item = if roll < 35 {
                "greater_healing_potion"
            } else if roll < 55 {
                "greater_mana_draught"
            } else if roll < 80 {
                "ashen_scale_cuirass"
            } else {
                class_tier2_weapon(killer_class)
            };
            Some((
                gold,
                vec![
                    LootItem {
                        item_id: "ashen_fang".to_string(),
                        quantity: 1,
                    },
                    LootItem {
                        item_id: bonus_item.to_string(),
                        quantity: 1,
                    },
                ],
            ))
        }
        ARCHETYPE_MOSSBACK_GOLEM => {
            let gold = 16 + (tick.wrapping_add(npc_entity_id) % 10) as u32;
            let bonus_item = if roll < 25 {
                "greater_healing_potion"
            } else if roll < 55 {
                "ashen_scale_cuirass"
            } else if roll < 85 {
                class_tier2_weapon(killer_class)
            } else {
                "basalt_warden_helm"
            };
            Some((
                gold,
                vec![
                    LootItem {
                        item_id: "mossy_core".to_string(),
                        quantity: 1,
                    },
                    LootItem {
                        item_id: bonus_item.to_string(),
                        quantity: 1,
                    },
                ],
            ))
        }
        ARCHETYPE_HOLLOW_RAVAGER => {
            let gold = 35 + (tick.wrapping_add(npc_entity_id) % 16) as u32;
            let bonus_item = if roll < 50 {
                "basalt_warden_helm"
            } else {
                "basalt_signet"
            };
            Some((
                gold,
                vec![
                    LootItem {
                        item_id: "basalt_shard".to_string(),
                        quantity: 1,
                    },
                    LootItem {
                        item_id: bonus_item.to_string(),
                        quantity: 1,
                    },
                ],
            ))
        }
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn catalog_has_33_unique_valid_items() {
        assert_eq!(ITEM_CATALOG.len(), 33 + 29);
        let mut ids = std::collections::HashSet::new();
        for item in ITEM_CATALOG {
            assert!(ids.insert(item.id), "duplicate item_id: {}", item.id);
            assert!(item.max_stack >= 1);
            if item.kind == ItemKind::Equipment {
                assert_eq!(item.max_stack, 1);
                assert!(item.slot.is_some());
            } else {
                // Tools (mining pick, skinning knife) do not stack.
                assert!(item.max_stack == 20 || item.max_stack == 1);
                assert!(item.slot.is_none());
            }
        }
    }

    #[test]
    fn class_restrictions_and_consumable_rules() {
        let sword = lookup_item("iron_broadsword").unwrap();
        assert!(sword.can_equip_by(CharacterClass::Warrior));
        assert!(!sword.can_equip_by(CharacterClass::Mage));
        assert!(!sword.can_equip_by(CharacterClass::Cleric));

        let jerkin = lookup_item("wolfhide_jerkin").unwrap();
        assert!(jerkin.can_equip_by(CharacterClass::Warrior));
        assert!(jerkin.can_equip_by(CharacterClass::Mage));
        assert!(jerkin.can_equip_by(CharacterClass::Cleric));

        let mana = lookup_item("minor_mana_draught").unwrap();
        assert!(!mana.can_use_by(CharacterClass::Warrior));
        assert!(mana.can_use_by(CharacterClass::Mage));
        assert!(mana.can_use_by(CharacterClass::Cleric));

        let heal = lookup_item("minor_healing_potion").unwrap();
        assert!(heal.can_use_by(CharacterClass::Warrior));
        assert!(heal.can_use_by(CharacterClass::Mage));
        assert!(heal.can_use_by(CharacterClass::Cleric));
    }

    #[test]
    fn derived_stats_sum_all_equipped_slots() {
        let loadout = EquipmentLoadout {
            weapon: Some("iron_broadsword".to_string()),
            head: Some("boarhide_helm".to_string()),
            chest: Some("wolfhide_jerkin".to_string()),
            trinket: Some("aether_charm".to_string()),
        };
        let stats = compute_character_stats(CharacterClass::Warrior, 1, &loadout);
        assert_eq!(stats.bonus_hp, 10 + 18 + 20 + 15);
        assert_eq!(stats.bonus_power, 4 + 5);
        assert_eq!(stats.bonus_armor, 3 + 2 + 2);
        assert_eq!(stats.max_hp, 130 + stats.bonus_hp);
    }

    #[test]
    fn deterministic_loot_tables_cover_all_brackets() {
        assert!(roll_mob_loot("training_dummy", CharacterClass::Warrior, 10, 1_000_000).is_none());

        let (gold, items) =
            roll_mob_loot(ARCHETYPE_TIMBER_WOLF, CharacterClass::Mage, 70, 1_000_000).unwrap();
        assert!((3..=6).contains(&gold));
        assert_eq!(items.len(), 2);
        assert_eq!(items[0].item_id, "wolf_pelt");
        assert!(lookup_item(&items[1].item_id).is_some());

        let (gold, items) =
            roll_mob_loot(ARCHETYPE_WILD_BOAR, CharacterClass::Cleric, 95, 1_000_000).unwrap();
        assert!((6..=12).contains(&gold));
        assert_eq!(items.len(), 2);
        assert_eq!(items[0].item_id, "boar_tusk");
        assert!(lookup_item(&items[1].item_id).is_some());
    }
}
