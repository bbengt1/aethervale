#include "ProtocolV5.h"

#include <cstdio>
#include <sstream>

namespace aethervale {

std::optional<std::vector<uint8_t>> FProtocolV5::EncodeFrame(std::string_view json_payload) {
	if (json_payload.empty() || json_payload.size() > MAX_FRAME_BYTES) {
		return std::nullopt;
	}
	const uint32_t len = static_cast<uint32_t>(json_payload.size());
	std::vector<uint8_t> out;
	out.reserve(4 + json_payload.size());
	out.push_back(static_cast<uint8_t>((len >> 24) & 0xFF));
	out.push_back(static_cast<uint8_t>((len >> 16) & 0xFF));
	out.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
	out.push_back(static_cast<uint8_t>(len & 0xFF));
	out.insert(out.end(), json_payload.begin(), json_payload.end());
	return out;
}

FFrameDecodeResult FProtocolV5::DecodeFrames(std::vector<uint8_t>& buffer) {
	FFrameDecodeResult res{};
	size_t offset = 0;

	while (buffer.size() - offset >= 4) {
		const uint32_t len =
			(static_cast<uint32_t>(buffer[offset]) << 24) |
			(static_cast<uint32_t>(buffer[offset + 1]) << 16) |
			(static_cast<uint32_t>(buffer[offset + 2]) << 8) |
			static_cast<uint32_t>(buffer[offset + 3]);

		if (len == 0) {
			res.error = "empty_frame";
			break;
		}
		if (len > MAX_FRAME_BYTES) {
			res.error = "frame_too_large";
			break;
		}
		if (buffer.size() - offset - 4 < len) {
			// Incomplete frame — wait for more TCP bytes.
			break;
		}
		std::string payload(
			reinterpret_cast<const char*>(buffer.data() + offset + 4),
			static_cast<size_t>(len)
		);
		res.payloads.push_back(std::move(payload));
		offset += 4 + len;
	}

	if (offset > 0) {
		buffer.erase(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(offset));
	}
	return res;
}

std::string FProtocolV5::EscapeJsonString(std::string_view raw) {
	std::string out;
	out.reserve(raw.size() + 4);
	for (const unsigned char ch : raw) {
		switch (ch) {
			case '"': out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\b': out += "\\b"; break;
			case '\f': out += "\\f"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\t': out += "\\t"; break;
			default:
				if (ch < 0x20) {
					char buf[7];
					std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
					out += buf;
				} else {
					out.push_back(static_cast<char>(ch));
				}
				break;
		}
	}
	return out;
}

std::optional<std::string> FProtocolV5::ExtractMessageType(std::string_view json_payload) {
	const size_t key_pos = json_payload.find("\"type\"");
	if (key_pos == std::string_view::npos) {
		return std::nullopt;
	}
	const size_t colon_pos = json_payload.find(':', key_pos + 6);
	if (colon_pos == std::string_view::npos) {
		return std::nullopt;
	}
	const size_t first_quote = json_payload.find('"', colon_pos + 1);
	if (first_quote == std::string_view::npos) {
		return std::nullopt;
	}
	const size_t end_quote = json_payload.find('"', first_quote + 1);
	if (end_quote == std::string_view::npos) {
		return std::nullopt;
	}
	return std::string(json_payload.substr(first_quote + 1, end_quote - first_quote - 1));
}

std::string FProtocolV5::MakeHello(std::string_view client_version) {
	std::ostringstream oss;
	oss << "{\"type\":\"Hello\",\"protocol_version\":" << PROTOCOL_VERSION
		<< ",\"client_version\":\"" << EscapeJsonString(client_version) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeAuthRegister(std::string_view email, std::string_view password) {
	std::ostringstream oss;
	oss << "{\"type\":\"AuthRegister\",\"email\":\"" << EscapeJsonString(email)
		<< "\",\"password\":\"" << EscapeJsonString(password) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeAuthLogin(std::string_view email, std::string_view password) {
	std::ostringstream oss;
	oss << "{\"type\":\"AuthLogin\",\"email\":\"" << EscapeJsonString(email)
		<< "\",\"password\":\"" << EscapeJsonString(password) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeAuthLogout() {
	return "{\"type\":\"AuthLogout\"}";
}

std::string FProtocolV5::MakeCharacterList() {
	return "{\"type\":\"CharacterList\"}";
}

std::string FProtocolV5::MakeCharacterCreate(
	std::string_view name,
	std::string_view class_id,
	uint32_t primary_color,
	uint32_t accent_color
) {
	std::ostringstream oss;
	oss << "{\"type\":\"CharacterCreate\",\"name\":\"" << EscapeJsonString(name)
		<< "\",\"class_id\":\"" << EscapeJsonString(class_id)
		<< "\",\"appearance\":{\"primary_color\":" << primary_color
		<< ",\"accent_color\":" << accent_color << "}}";
	return oss.str();
}

std::string FProtocolV5::MakeCharacterDelete(uint64_t character_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"CharacterDelete\",\"character_id\":" << character_id << "}";
	return oss.str();
}

std::string FProtocolV5::MakeCharacterEnterWorld(uint64_t character_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"CharacterEnterWorld\",\"character_id\":" << character_id << "}";
	return oss.str();
}

std::string FProtocolV5::MakeReturnToCharacterSelect() {
	return "{\"type\":\"ReturnToCharacterSelect\"}";
}

std::string FProtocolV5::MakeMoveInput(
	uint32_t seq,
	int32_t forward,
	int32_t strafe,
	int32_t turn,
	double yaw_rad,
	bool run
) {
	std::ostringstream oss;
	oss << "{\"type\":\"MoveInput\",\"seq\":" << seq
		<< ",\"forward\":" << forward
		<< ",\"strafe\":" << strafe
		<< ",\"turn\":" << turn
		<< ",\"yaw\":" << yaw_rad
		<< ",\"run\":" << (run ? "true" : "false") << "}";
	return oss.str();
}

std::string FProtocolV5::MakeTargetSelect(std::optional<uint64_t> target_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"TargetSelect\",\"target_id\":";
	if (target_id.has_value()) {
		oss << *target_id;
	} else {
		oss << "null";
	}
	oss << "}";
	return oss.str();
}

std::string FProtocolV5::MakeAbilityUse(std::string_view ability_id, std::optional<uint64_t> target_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"AbilityUse\",\"ability_id\":\"" << EscapeJsonString(ability_id)
		<< "\",\"target_id\":";
	if (target_id.has_value()) {
		oss << *target_id;
	} else {
		oss << "null";
	}
	oss << "}";
	return oss.str();
}

std::string FProtocolV5::MakeChatSend(std::string_view text, std::string_view channel) {
	std::ostringstream oss;
	oss << "{\"type\":\"ChatSend\",\"channel\":\"" << EscapeJsonString(channel)
		<< "\",\"text\":\"" << EscapeJsonString(text) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakePing(uint64_t nonce, uint64_t client_time_ms) {
	std::ostringstream oss;
	oss << "{\"type\":\"Ping\",\"nonce\":" << nonce
		<< ",\"client_time_ms\":" << client_time_ms << "}";
	return oss.str();
}

std::string FProtocolV5::MakeLootPickup(uint64_t loot_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"LootPickup\",\"loot_id\":" << loot_id << "}";
	return oss.str();
}

std::string FProtocolV5::MakeItemEquip(uint32_t bag_slot) {
	std::ostringstream oss;
	oss << "{\"type\":\"ItemEquip\",\"bag_slot\":" << bag_slot << "}";
	return oss.str();
}

std::string FProtocolV5::MakeItemUnequip(std::string_view equip_slot) {
	std::ostringstream oss;
	oss << "{\"type\":\"ItemUnequip\",\"equip_slot\":\"" << EscapeJsonString(equip_slot) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeItemUse(uint32_t bag_slot) {
	std::ostringstream oss;
	oss << "{\"type\":\"ItemUse\",\"bag_slot\":" << bag_slot << "}";
	return oss.str();
}

std::string FProtocolV5::MakeItemDrop(uint32_t bag_slot) {
	std::ostringstream oss;
	oss << "{\"type\":\"ItemDrop\",\"bag_slot\":" << bag_slot << "}";
	return oss.str();
}

std::string FProtocolV5::MakeQuestAccept(uint64_t npc_entity_id, std::string_view quest_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"QuestAccept\",\"npc_entity_id\":" << npc_entity_id
		<< ",\"quest_id\":\"" << EscapeJsonString(quest_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeQuestAbandon(std::string_view quest_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"QuestAbandon\",\"quest_id\":\"" << EscapeJsonString(quest_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeQuestTurnIn(uint64_t npc_entity_id, std::string_view quest_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"QuestTurnIn\",\"npc_entity_id\":" << npc_entity_id
		<< ",\"quest_id\":\"" << EscapeJsonString(quest_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeVendorCatalogRequest(uint64_t npc_entity_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"VendorCatalogRequest\",\"npc_entity_id\":" << npc_entity_id << "}";
	return oss.str();
}

std::string FProtocolV5::MakeVendorBuy(uint64_t npc_entity_id, std::string_view item_id, uint32_t quantity) {
	std::ostringstream oss;
	oss << "{\"type\":\"VendorBuy\",\"npc_entity_id\":" << npc_entity_id
		<< ",\"item_id\":\"" << EscapeJsonString(item_id)
		<< "\",\"quantity\":" << quantity << "}";
	return oss.str();
}

std::string FProtocolV5::MakeVendorSell(uint64_t npc_entity_id, uint32_t bag_slot, uint32_t quantity) {
	std::ostringstream oss;
	oss << "{\"type\":\"VendorSell\",\"npc_entity_id\":" << npc_entity_id
		<< ",\"bag_slot\":" << bag_slot
		<< ",\"quantity\":" << quantity << "}";
	return oss.str();
}

std::string FProtocolV5::MakePortalUse(std::string_view portal_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"PortalUse\",\"portal_id\":\"" << EscapeJsonString(portal_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeWorldObjectInteract(uint64_t object_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"WorldObjectInteract\",\"object_id\":" << object_id << "}";
	return oss.str();
}

std::string FProtocolV5::MakeEmoteSit() {
	return "{\"type\":\"EmoteSit\"}";
}

std::string FProtocolV5::MakePartyInvite(std::string_view target_name) {
	std::ostringstream oss;
	oss << "{\"type\":\"PartyInvite\",\"target_name\":\"" << EscapeJsonString(target_name) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakePartyInviteResponse(uint64_t invite_id, bool accept) {
	std::ostringstream oss;
	oss << "{\"type\":\"PartyInviteResponse\",\"invite_id\":" << invite_id
		<< ",\"accept\":" << (accept ? "true" : "false") << "}";
	return oss.str();
}

std::string FProtocolV5::MakePartyLeave() {
	return "{\"type\":\"PartyLeave\"}";
}

std::string FProtocolV5::MakePartyKick(int64_t target_character_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"PartyKick\",\"target_character_id\":" << target_character_id << "}";
	return oss.str();
}


std::string FProtocolV5::MakeWhisperSend(std::string_view target_name, std::string_view message) {
	std::ostringstream oss;
	oss << "{\"type\":\"WhisperSend\",\"target_name\":\"" << EscapeJsonString(target_name)
		<< "\",\"message\":\"" << EscapeJsonString(message) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeFriendAdd(std::string_view target_name) {
	std::ostringstream oss;
	oss << "{\"type\":\"FriendAdd\",\"target_name\":\"" << EscapeJsonString(target_name) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeFriendRemove(std::string_view target_name) {
	std::ostringstream oss;
	oss << "{\"type\":\"FriendRemove\",\"target_name\":\"" << EscapeJsonString(target_name) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeFriendListRequest() {
	return "{\"type\":\"FriendListRequest\"}";
}

std::string FProtocolV5::MakeGuildCreate(std::string_view name) {
	std::ostringstream oss;
	oss << "{\"type\":\"GuildCreate\",\"name\":\"" << EscapeJsonString(name) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeGuildInvite(std::string_view target_name) {
	std::ostringstream oss;
	oss << "{\"type\":\"GuildInvite\",\"target_name\":\"" << EscapeJsonString(target_name) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeGuildInviteResponse(int64_t guild_id, bool accept) {
	std::ostringstream oss;
	oss << "{\"type\":\"GuildInviteResponse\",\"guild_id\":" << guild_id
		<< ",\"accept\":" << (accept ? "true" : "false") << "}";
	return oss.str();
}

std::string FProtocolV5::MakeGuildLeave() {
	return "{\"type\":\"GuildLeave\"}";
}

std::string FProtocolV5::MakeGuildKick(std::string_view target_name) {
	std::ostringstream oss;
	oss << "{\"type\":\"GuildKick\",\"target_name\":\"" << EscapeJsonString(target_name) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeGuildPromote(std::string_view target_name, std::string_view rank) {
	std::ostringstream oss;
	oss << "{\"type\":\"GuildPromote\",\"target_name\":\"" << EscapeJsonString(target_name)
		<< "\",\"rank\":\"" << EscapeJsonString(rank) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeGuildSetMotd(std::string_view motd) {
	std::ostringstream oss;
	oss << "{\"type\":\"GuildSetMotd\",\"motd\":\"" << EscapeJsonString(motd) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeGuildDisband() {
	return "{\"type\":\"GuildDisband\"}";
}

std::string FProtocolV5::MakeCraftRequest(uint64_t station_object_id, std::string_view recipe_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"CraftRequest\",\"station_object_id\":" << station_object_id
		<< ",\"recipe_id\":\"" << EscapeJsonString(recipe_id) << "\"}";
	return oss.str();
}

} // namespace aethervale
