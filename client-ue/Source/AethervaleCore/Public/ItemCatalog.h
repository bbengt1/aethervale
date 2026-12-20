#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "AethervaleCoreExport.h"

namespace aethervale {

enum class ECharacterClass : uint8_t {
	Warrior = 0,
	Mage = 1,
	Cleric = 2,
};

enum class EItemKind : uint8_t {
	Equipment = 0,
	Consumable = 1,
	Junk = 2,
};

enum class EItemRarity : uint8_t {
	Common = 0,
	Uncommon = 1,
	Rare = 2,
};

enum class EEquipSlot : uint8_t {
	Weapon = 0,
	Head = 1,
	Chest = 2,
	Trinket = 3,
};

struct AETHERVALECORE_API FItemDef {
	std::string_view id;
	std::string_view name;
	EItemKind kind;
	EItemRarity rarity;
	uint32_t max_stack;
	uint32_t sell_value;
	std::optional<EEquipSlot> slot;
	std::optional<ECharacterClass> class_restriction;
	bool requires_mana;
	uint32_t bonus_hp;
	uint32_t bonus_power;
	uint32_t bonus_armor;
	uint32_t heal_hp;
	uint32_t restore_mana;

	bool CanEquipBy(ECharacterClass cls) const noexcept;
	bool CanUseBy(ECharacterClass cls) const noexcept;
};

struct FEquipmentBonuses {
	uint32_t bonus_hp = 0;
	uint32_t bonus_power = 0;
	uint32_t bonus_armor = 0;
};

struct FEquipmentLoadout {
	std::string weapon;
	std::string head;
	std::string chest;
	std::string trinket;
};

class AETHERVALECORE_API FItemCatalog {
public:
	static constexpr uint32_t BAG_CAPACITY = 16;
	static constexpr double LOOT_PICKUP_RANGE_METERS = 5.0;

	static std::span<const FItemDef> AllItems() noexcept;
	static const FItemDef* Lookup(std::string_view item_id) noexcept;
	static FEquipmentBonuses ComputeBonuses(const FEquipmentLoadout& loadout) noexcept;
	static std::optional<ECharacterClass> ParseClass(std::string_view class_id) noexcept;
};

} // namespace aethervale
