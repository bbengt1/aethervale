class_name ItemCatalog
extends RefCounted

## Canonical Milestone 7 static 13-item catalog mirroring ADR-0008 and protocol/messages.md v0.5.

const BAG_CAPACITY: int = 16
const EQUIP_SLOTS: Array[String] = ["weapon", "head", "chest", "trinket"]
const LOOT_PICKUP_RANGE: float = 5.0
const CONSUMABLE_COOLDOWN_MS: int = 5000

const RARITY_COLORS: Dictionary = {
	"common": Color(0.86, 0.88, 0.92),
	"uncommon": Color(0.28, 0.86, 0.36),
	"rare": Color(0.30, 0.62, 1.0),
}

const RARITY_BORDER_COLORS: Dictionary = {
	"common": Color(0.55, 0.58, 0.64),
	"uncommon": Color(0.24, 0.78, 0.32),
	"rare": Color(0.28, 0.58, 0.98),
}

const SLOT_LABELS: Dictionary = {
	"weapon": "Weapon",
	"head": "Head",
	"chest": "Chest",
	"trinket": "Trinket",
}

const ITEMS: Dictionary = {
	"minor_healing_potion": {
		"item_id": "minor_healing_potion",
		"name": "Minor Healing Potion",
		"short": "HP Pot",
		"kind": "consumable",
		"rarity": "common",
		"slot": "",
		"class_restriction": "",
		"mana_only": false,
		"max_stack": 20,
		"sell_value": 3,
		"bonus_hp": 0,
		"bonus_power": 0,
		"bonus_armor": 0,
		"restore_hp": 40,
		"restore_mana": 0,
		"desc": "Restores 40 HP (5s consumable cooldown).",
	},
	"minor_mana_draught": {
		"item_id": "minor_mana_draught",
		"name": "Minor Mana Draught",
		"short": "MP Pot",
		"kind": "consumable",
		"rarity": "common",
		"slot": "",
		"class_restriction": "",
		"mana_only": true,
		"max_stack": 20,
		"sell_value": 3,
		"bonus_hp": 0,
		"bonus_power": 0,
		"bonus_armor": 0,
		"restore_hp": 0,
		"restore_mana": 35,
		"desc": "Restores 35 Mana for Mage/Cleric (5s consumable cooldown).",
	},
	"wolf_pelt": {
		"item_id": "wolf_pelt",
		"name": "Timber Wolf Pelt",
		"short": "Pelt",
		"kind": "junk",
		"rarity": "common",
		"slot": "",
		"class_restriction": "",
		"mana_only": false,
		"max_stack": 20,
		"sell_value": 4,
		"bonus_hp": 0,
		"bonus_power": 0,
		"bonus_armor": 0,
		"restore_hp": 0,
		"restore_mana": 0,
		"desc": "Thick alpine wolf fur. Valued by outpost traders.",
	},
	"boar_tusk": {
		"item_id": "boar_tusk",
		"name": "Cracked Boar Tusk",
		"short": "Tusk",
		"kind": "junk",
		"rarity": "common",
		"slot": "",
		"class_restriction": "",
		"mana_only": false,
		"max_stack": 20,
		"sell_value": 6,
		"bonus_hp": 0,
		"bonus_power": 0,
		"bonus_armor": 0,
		"restore_hp": 0,
		"restore_mana": 0,
		"desc": "Heavy curved tusk from a wild forest boar.",
	},
	"iron_broadsword": {
		"item_id": "iron_broadsword",
		"name": "Iron Broadsword",
		"short": "Sword",
		"kind": "equipment",
		"rarity": "common",
		"slot": "weapon",
		"class_restriction": "warrior",
		"mana_only": false,
		"max_stack": 1,
		"sell_value": 12,
		"bonus_hp": 10,
		"bonus_power": 4,
		"bonus_armor": 0,
		"restore_hp": 0,
		"restore_mana": 0,
		"desc": "Sturdy forged blade balanced for frontline combat.",
	},
	"apprentice_ash_staff": {
		"item_id": "apprentice_ash_staff",
		"name": "Apprentice Ash Staff",
		"short": "Staff",
		"kind": "equipment",
		"rarity": "common",
		"slot": "weapon",
		"class_restriction": "mage",
		"mana_only": false,
		"max_stack": 1,
		"sell_value": 12,
		"bonus_hp": 5,
		"bonus_power": 5,
		"bonus_armor": 0,
		"restore_hp": 0,
		"restore_mana": 0,
		"desc": "Carved ashwood staff channeling crisp arcane energy.",
	},
	"sanctified_mace": {
		"item_id": "sanctified_mace",
		"name": "Sanctified Mace",
		"short": "Mace",
		"kind": "equipment",
		"rarity": "common",
		"slot": "weapon",
		"class_restriction": "cleric",
		"mana_only": false,
		"max_stack": 1,
		"sell_value": 12,
		"bonus_hp": 10,
		"bonus_power": 4,
		"bonus_armor": 0,
		"restore_hp": 0,
		"restore_mana": 0,
		"desc": "Blessed steel mace etched with Aethervale prayers.",
	},
	"direwolf_fang_blade": {
		"item_id": "direwolf_fang_blade",
		"name": "Direwolf Fang Blade",
		"short": "Fang",
		"kind": "equipment",
		"rarity": "uncommon",
		"slot": "weapon",
		"class_restriction": "warrior",
		"mana_only": false,
		"max_stack": 1,
		"sell_value": 28,
		"bonus_hp": 15,
		"bonus_power": 8,
		"bonus_armor": 0,
		"restore_hp": 0,
		"restore_mana": 0,
		"desc": "Serrated hunter's blade inlaid with alpha wolf fangs.",
	},
	"runed_frost_staff": {
		"item_id": "runed_frost_staff",
		"name": "Runed Frost Staff",
		"short": "Frost",
		"kind": "equipment",
		"rarity": "uncommon",
		"slot": "weapon",
		"class_restriction": "mage",
		"mana_only": false,
		"max_stack": 1,
		"sell_value": 28,
		"bonus_hp": 10,
		"bonus_power": 9,
		"bonus_armor": 0,
		"restore_hp": 0,
		"restore_mana": 0,
		"desc": "Chilled runic focus amplifying frost and arcane spells.",
	},
	"sunsteel_warhammer": {
		"item_id": "sunsteel_warhammer",
		"name": "Sunsteel Warhammer",
		"short": "Hammer",
		"kind": "equipment",
		"rarity": "uncommon",
		"slot": "weapon",
		"class_restriction": "cleric",
		"mana_only": false,
		"max_stack": 1,
		"sell_value": 28,
		"bonus_hp": 15,
		"bonus_power": 7,
		"bonus_armor": 2,
		"restore_hp": 0,
		"restore_mana": 0,
		"desc": "Gilded warhammer radiating protective light.",
	},
	"wolfhide_jerkin": {
		"item_id": "wolfhide_jerkin",
		"name": "Wolfhide Jerkin",
		"short": "Jerkin",
		"kind": "equipment",
		"rarity": "common",
		"slot": "chest",
		"class_restriction": "",
		"mana_only": false,
		"max_stack": 1,
		"sell_value": 15,
		"bonus_hp": 20,
		"bonus_power": 0,
		"bonus_armor": 2,
		"restore_hp": 0,
		"restore_mana": 0,
		"desc": "Warm fur-lined leather chestpiece stitched for highland cold.",
	},
	"boarhide_helm": {
		"item_id": "boarhide_helm",
		"name": "Boarhide Helm",
		"short": "Helm",
		"kind": "equipment",
		"rarity": "uncommon",
		"slot": "head",
		"class_restriction": "",
		"mana_only": false,
		"max_stack": 1,
		"sell_value": 22,
		"bonus_hp": 18,
		"bonus_power": 0,
		"bonus_armor": 3,
		"restore_hp": 0,
		"restore_mana": 0,
		"desc": "Reinforced bristle-hide helm deflecting heavy blows.",
	},
	"aether_charm": {
		"item_id": "aether_charm",
		"name": "Aethervale Charm",
		"short": "Charm",
		"kind": "equipment",
		"rarity": "rare",
		"slot": "trinket",
		"class_restriction": "",
		"mana_only": false,
		"max_stack": 1,
		"sell_value": 45,
		"bonus_hp": 15,
		"bonus_power": 5,
		"bonus_armor": 2,
		"restore_hp": 0,
		"restore_mana": 0,
		"desc": "Ancient humming runestone pulsing with valley aether.",
	},
}


static func has_item(item_id: String) -> bool:
	return ITEMS.has(item_id)


static func get_item(item_id: String) -> Dictionary:
	return ITEMS.get(item_id, {})


static func get_item_name(item_id: String) -> String:
	var info: Dictionary = ITEMS.get(item_id, {})
	if info.is_empty():
		return item_id
	return str(info.get("name", item_id))


static func get_short_label(item_id: String) -> String:
	var info: Dictionary = ITEMS.get(item_id, {})
	if info.is_empty():
		return item_id.left(6)
	return str(info.get("short", item_id.left(6)))


static func get_rarity_color(item_id: String) -> Color:
	var info: Dictionary = ITEMS.get(item_id, {})
	var rarity: String = str(info.get("rarity", "common"))
	return RARITY_COLORS.get(rarity, RARITY_COLORS["common"])


static func get_border_color(item_id: String) -> Color:
	var info: Dictionary = ITEMS.get(item_id, {})
	var rarity: String = str(info.get("rarity", "common"))
	return RARITY_BORDER_COLORS.get(rarity, RARITY_BORDER_COLORS["common"])


static func can_class_equip(item_id: String, class_id: String) -> bool:
	var info: Dictionary = ITEMS.get(item_id, {})
	if info.is_empty() or str(info.get("kind", "")) != "equipment":
		return false
	var req: String = str(info.get("class_restriction", ""))
	return req.is_empty() or req == class_id


static func can_class_use(item_id: String, class_id: String) -> bool:
	var info: Dictionary = ITEMS.get(item_id, {})
	if info.is_empty() or str(info.get("kind", "")) != "consumable":
		return false
	if bool(info.get("mana_only", false)) and class_id == Protocol.CLASS_WARRIOR:
		return false
	return true


static func format_tooltip(item_id: String, quantity: int = 1, class_id: String = "") -> String:
	var info: Dictionary = ITEMS.get(item_id, {})
	if info.is_empty():
		return item_id
	var lines: PackedStringArray = PackedStringArray()
	var title: String = str(info["name"])
	if quantity > 1:
		title += " (x%d)" % quantity
	lines.append(title)
	var rarity_str: String = str(info["rarity"]).capitalize()
	var kind_str: String = str(info["kind"]).capitalize()
	var slot_str: String = str(info.get("slot", ""))
	if not slot_str.is_empty():
		lines.append("%s %s — %s" % [rarity_str, kind_str, str(SLOT_LABELS.get(slot_str, slot_str.capitalize()))])
	else:
		lines.append("%s %s" % [rarity_str, kind_str])

	var stat_parts: PackedStringArray = PackedStringArray()
	var bhp: int = int(info.get("bonus_hp", 0))
	var bpow: int = int(info.get("bonus_power", 0))
	var barm: int = int(info.get("bonus_armor", 0))
	if bhp > 0:
		stat_parts.append("+%d HP" % bhp)
	if bpow > 0:
		stat_parts.append("+%d Power" % bpow)
	if barm > 0:
		stat_parts.append("+%d Armor" % barm)
	if not stat_parts.is_empty():
		lines.append(", ".join(stat_parts))

	var req: String = str(info.get("class_restriction", ""))
	if not req.is_empty():
		var req_line: String = "Class: %s" % Protocol.get_class_display_name(req)
		if not class_id.is_empty() and req != class_id:
			req_line += " (Cannot equip)"
		lines.append(req_line)
	elif bool(info.get("mana_only", false)):
		lines.append("Classes: Mage, Cleric")

	lines.append(str(info.get("desc", "")))
	lines.append("Sell Value: %dg" % int(info.get("sell_value", 0)))
	return "\n".join(lines)
