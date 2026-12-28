#include "ItemCatalog.h"

#include <array>

namespace aethervale {

namespace {

constexpr std::array<FItemDef, 33> kItemCatalog = {{
	{"minor_healing_potion", "Minor Healing Potion", EItemKind::Consumable, EItemRarity::Common, 20, 3, std::nullopt, std::nullopt, false, 0, 0, 0, 40, 0},
	{"minor_mana_draught", "Minor Mana Draught", EItemKind::Consumable, EItemRarity::Common, 20, 3, std::nullopt, std::nullopt, true, 0, 0, 0, 0, 35},
	{"wolf_pelt", "Timber Wolf Pelt", EItemKind::Junk, EItemRarity::Common, 20, 4, std::nullopt, std::nullopt, false, 0, 0, 0, 0, 0},
	{"boar_tusk", "Cracked Boar Tusk", EItemKind::Junk, EItemRarity::Common, 20, 6, std::nullopt, std::nullopt, false, 0, 0, 0, 0, 0},
	{"iron_broadsword", "Iron Broadsword", EItemKind::Equipment, EItemRarity::Common, 1, 12, EEquipSlot::Weapon, ECharacterClass::Warrior, false, 10, 4, 0, 0, 0},
	{"apprentice_ash_staff", "Apprentice Ash Staff", EItemKind::Equipment, EItemRarity::Common, 1, 12, EEquipSlot::Weapon, ECharacterClass::Mage, false, 5, 5, 0, 0, 0},
	{"sanctified_mace", "Sanctified Mace", EItemKind::Equipment, EItemRarity::Common, 1, 12, EEquipSlot::Weapon, ECharacterClass::Cleric, false, 10, 4, 0, 0, 0},
	{"direwolf_fang_blade", "Direwolf Fang Blade", EItemKind::Equipment, EItemRarity::Uncommon, 1, 28, EEquipSlot::Weapon, ECharacterClass::Warrior, false, 15, 8, 0, 0, 0},
	{"runed_frost_staff", "Runed Frost Staff", EItemKind::Equipment, EItemRarity::Uncommon, 1, 28, EEquipSlot::Weapon, ECharacterClass::Mage, false, 10, 9, 0, 0, 0},
	{"sunsteel_warhammer", "Sunsteel Warhammer", EItemKind::Equipment, EItemRarity::Uncommon, 1, 28, EEquipSlot::Weapon, ECharacterClass::Cleric, false, 15, 7, 2, 0, 0},
	{"wolfhide_jerkin", "Wolfhide Jerkin", EItemKind::Equipment, EItemRarity::Common, 1, 15, EEquipSlot::Chest, std::nullopt, false, 20, 0, 2, 0, 0},
	{"boarhide_helm", "Boarhide Helm", EItemKind::Equipment, EItemRarity::Uncommon, 1, 22, EEquipSlot::Head, std::nullopt, false, 18, 0, 3, 0, 0},
	{"aether_charm", "Aethervale Charm", EItemKind::Equipment, EItemRarity::Rare, 1, 45, EEquipSlot::Trinket, std::nullopt, false, 15, 5, 2, 0, 0},
	// --- Zone 2 (Ashenwood Hollow) Tier-2 items (ADR-0015, v0.7) ---
	{"greater_healing_potion", "Greater Healing Potion", EItemKind::Consumable, EItemRarity::Uncommon, 20, 8, std::nullopt, std::nullopt, false, 0, 0, 0, 90, 0},
	{"greater_mana_draught", "Greater Mana Draught", EItemKind::Consumable, EItemRarity::Uncommon, 20, 8, std::nullopt, std::nullopt, true, 0, 0, 0, 0, 75},
	{"ashen_fang", "Ashen Stalker Fang", EItemKind::Junk, EItemRarity::Common, 20, 10, std::nullopt, std::nullopt, false, 0, 0, 0, 0, 0},
	{"mossy_core", "Mossback Stone Core", EItemKind::Junk, EItemRarity::Common, 20, 14, std::nullopt, std::nullopt, false, 0, 0, 0, 0, 0},
	{"basalt_shard", "Heart of Basalt Shard", EItemKind::Junk, EItemRarity::Uncommon, 20, 24, std::nullopt, std::nullopt, false, 0, 0, 0, 0, 0},
	{"ashen_greatsword", "Ashen Greatsword", EItemKind::Equipment, EItemRarity::Uncommon, 1, 28, EEquipSlot::Weapon, ECharacterClass::Warrior, false, 18, 10, 0, 0, 0},
	{"hollow_oak_staff", "Hollow Oak Staff", EItemKind::Equipment, EItemRarity::Uncommon, 1, 28, EEquipSlot::Weapon, ECharacterClass::Mage, false, 14, 11, 0, 0, 0},
	{"dawnbreaker_mace", "Dawnbreaker Mace", EItemKind::Equipment, EItemRarity::Uncommon, 1, 28, EEquipSlot::Weapon, ECharacterClass::Cleric, false, 16, 10, 2, 0, 0},
	{"ashen_scale_cuirass", "Ashen Scale Cuirass", EItemKind::Equipment, EItemRarity::Uncommon, 1, 32, EEquipSlot::Chest, std::nullopt, false, 34, 0, 5, 0, 0},
	{"basalt_warden_helm", "Basalt Warden Helm", EItemKind::Equipment, EItemRarity::Rare, 1, 40, EEquipSlot::Head, std::nullopt, false, 30, 4, 6, 0, 0},
	{"basalt_signet", "Basalt Signet", EItemKind::Equipment, EItemRarity::Rare, 1, 45, EEquipSlot::Trinket, std::nullopt, false, 28, 9, 4, 0, 0},
	// --- Harvestable world-object items (ADR-0018, v0.8) ---
	{"silverleaf_herb", "Silverleaf Herb", EItemKind::Junk, EItemRarity::Common, 20, 5, std::nullopt, std::nullopt, false, 0, 0, 0, 0, 0},
	{"ashen_cap_mushroom", "Ashen Cap Mushroom", EItemKind::Junk, EItemRarity::Common, 20, 8, std::nullopt, std::nullopt, false, 0, 0, 0, 0, 0},
	{"iron_ore", "Iron Ore", EItemKind::Junk, EItemRarity::Common, 20, 10, std::nullopt, std::nullopt, false, 0, 0, 0, 0, 0},
	// --- Crafted items (ADR-0019, v0.9) ---
	{"ashen_mana_elixir", "Ashen Mana Elixir", EItemKind::Consumable, EItemRarity::Uncommon, 20, 10, std::nullopt, std::nullopt, true, 0, 0, 0, 0, 75},
	{"silverleaf_salve", "Silverleaf Salve", EItemKind::Consumable, EItemRarity::Uncommon, 20, 12, std::nullopt, std::nullopt, false, 0, 0, 0, 130, 0},
	{"forged_iron_blade", "Forged Iron Blade", EItemKind::Equipment, EItemRarity::Uncommon, 1, 25, EEquipSlot::Weapon, std::nullopt, false, 15, 7, 1, 0, 0},
	{"forged_iron_helm", "Forged Iron Helm", EItemKind::Equipment, EItemRarity::Uncommon, 1, 24, EEquipSlot::Head, std::nullopt, false, 22, 0, 4, 0, 0},
	{"forged_iron_chestplate", "Forged Iron Chestplate", EItemKind::Equipment, EItemRarity::Uncommon, 1, 32, EEquipSlot::Chest, std::nullopt, false, 34, 0, 5, 0, 0},
	{"ashen_iron_greatsword", "Ashen Iron Greatsword", EItemKind::Equipment, EItemRarity::Rare, 1, 52, EEquipSlot::Weapon, std::nullopt, false, 26, 14, 2, 0, 0},
}};

} // namespace

bool FItemDef::CanEquipBy(ECharacterClass cls) const noexcept {
	if (kind != EItemKind::Equipment || !slot.has_value()) {
		return false;
	}
	if (class_restriction.has_value() && *class_restriction != cls) {
		return false;
	}
	return true;
}

bool FItemDef::CanUseBy(ECharacterClass cls) const noexcept {
	if (kind != EItemKind::Consumable) {
		return false;
	}
	if (requires_mana && cls == ECharacterClass::Warrior) {
		return false;
	}
	return true;
}

std::span<const FItemDef> FItemCatalog::AllItems() noexcept {
	return kItemCatalog;
}

const FItemDef* FItemCatalog::Lookup(std::string_view item_id) noexcept {
	for (const FItemDef& item : kItemCatalog) {
		if (item.id == item_id) {
			return &item;
		}
	}
	return nullptr;
}

FEquipmentBonuses FItemCatalog::ComputeBonuses(const FEquipmentLoadout& loadout) noexcept {
	FEquipmentBonuses out{};
	const std::array<std::string_view, 4> slots = {
		loadout.weapon,
		loadout.head,
		loadout.chest,
		loadout.trinket,
	};
	for (const std::string_view id : slots) {
		if (id.empty()) {
			continue;
		}
		if (const FItemDef* def = Lookup(id)) {
			out.bonus_hp += def->bonus_hp;
			out.bonus_power += def->bonus_power;
			out.bonus_armor += def->bonus_armor;
		}
	}
	return out;
}

std::optional<ECharacterClass> FItemCatalog::ParseClass(std::string_view class_id) noexcept {
	if (class_id == "warrior") {
		return ECharacterClass::Warrior;
	}
	if (class_id == "mage") {
		return ECharacterClass::Mage;
	}
	if (class_id == "cleric") {
		return ECharacterClass::Cleric;
	}
	return std::nullopt;
}

} // namespace aethervale
