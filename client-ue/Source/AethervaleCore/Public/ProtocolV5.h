#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "AethervaleCoreExport.h"

namespace aethervale {

struct FFrameDecodeResult {
	std::vector<std::string> payloads;
	std::string error;
};

/// Pure C++20 implementation of Aethervale protocol/messages.md v0.5 framing & C->S builders.
class AETHERVALECORE_API FProtocolV5 {
public:
	static constexpr uint32_t PROTOCOL_VERSION = 11;
	static constexpr std::string_view CLIENT_VERSION = "0.10.0-ue";
	static constexpr uint32_t MAX_FRAME_BYTES = 65536;

	/// Encodes a UTF-8 JSON payload into a big-endian u32 length-prefixed TCP frame.
	static std::optional<std::vector<uint8_t>> EncodeFrame(std::string_view json_payload);

	/// Decodes all complete frames from `buffer`, erasing consumed bytes and leaving
	/// any partial trailing frame intact for the next TCP read.
	static FFrameDecodeResult DecodeFrames(std::vector<uint8_t>& buffer);

	/// Escapes a string for safe inclusion inside a JSON string literal.
	static std::string EscapeJsonString(std::string_view raw);

	/// Extracts the top-level `"type":"..."` tag from a JSON object payload.
	static std::optional<std::string> ExtractMessageType(std::string_view json_payload);

	// --- Canonical C -> S v0.5 JSON builders ---
	static std::string MakeHello(std::string_view client_version = CLIENT_VERSION);
	static std::string MakeAuthRegister(std::string_view email, std::string_view password);
	static std::string MakeAuthLogin(std::string_view email, std::string_view password);
	static std::string MakeAuthLogout();
	static std::string MakeCharacterList();
	static std::string MakeCharacterCreate(
		std::string_view name,
		std::string_view class_id,
		uint32_t primary_color = 0,
		uint32_t accent_color = 0
	);
	static std::string MakeCharacterDelete(uint64_t character_id);
	static std::string MakeCharacterEnterWorld(uint64_t character_id);
	static std::string MakeReturnToCharacterSelect();
	static std::string MakeMoveInput(
		uint32_t seq,
		int32_t forward,
		int32_t strafe,
		int32_t turn,
		double yaw_rad,
		bool run
	);
	static std::string MakeTargetSelect(std::optional<uint64_t> target_id);
	static std::string MakeAbilityUse(std::string_view ability_id, std::optional<uint64_t> target_id = std::nullopt);
	static std::string MakeChatSend(std::string_view text, std::string_view channel = "zone");
	static std::string MakePing(uint64_t nonce, uint64_t client_time_ms);
	static std::string MakeLootPickup(uint64_t loot_id);
	static std::string MakeItemEquip(uint32_t bag_slot);
	static std::string MakeItemUnequip(std::string_view equip_slot);
	static std::string MakeItemUse(uint32_t bag_slot);
	static std::string MakeItemDrop(uint32_t bag_slot);

	// --- Canonical C -> S v0.6 Quest & Vendor JSON builders ---
	static std::string MakeQuestAccept(uint64_t npc_entity_id, std::string_view quest_id);
	static std::string MakeQuestAbandon(std::string_view quest_id);
	static std::string MakeQuestTurnIn(uint64_t npc_entity_id, std::string_view quest_id);
	static std::string MakeVendorCatalogRequest(uint64_t npc_entity_id);
	static std::string MakeVendorBuy(uint64_t npc_entity_id, std::string_view item_id, uint32_t quantity);
	static std::string MakeVendorSell(uint64_t npc_entity_id, uint32_t bag_slot, uint32_t quantity);

	// --- Canonical C -> S v0.7 Multi-Zone Portal JSON builder ---
	static std::string MakePortalUse(std::string_view portal_id);

	// --- Canonical C -> S v0.8 Living World & Social JSON builders (ADR-0018) ---
	static std::string MakeWorldObjectInteract(uint64_t object_id);
	static std::string MakeEmoteSit();
	static std::string MakePartyInvite(std::string_view target_name);
	static std::string MakePartyInviteResponse(uint64_t invite_id, bool accept);
	static std::string MakePartyLeave();
	static std::string MakePartyKick(int64_t target_character_id);

	// --- Canonical C -> S v0.9 Guilds, Whispers, Friends & Crafting JSON builders (ADR-0019) ---
	static std::string MakeWhisperSend(std::string_view target_name, std::string_view message);
	static std::string MakeFriendAdd(std::string_view target_name);
	static std::string MakeFriendRemove(std::string_view target_name);
	static std::string MakeFriendListRequest();
	static std::string MakeGuildCreate(std::string_view name);
	static std::string MakeGuildInvite(std::string_view target_name);
	static std::string MakeGuildInviteResponse(int64_t guild_id, bool accept);
	static std::string MakeGuildLeave();
	static std::string MakeGuildKick(std::string_view target_name);
	static std::string MakeGuildPromote(std::string_view target_name, std::string_view rank);
	static std::string MakeGuildSetMotd(std::string_view motd);
	static std::string MakeGuildDisband();
	static std::string MakeCraftRequest(uint64_t station_object_id, std::string_view recipe_id);
};

} // namespace aethervale
