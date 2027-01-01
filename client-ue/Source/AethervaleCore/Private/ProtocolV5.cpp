#include "ProtocolV5.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <random>
#include <sstream>

namespace aethervale {

namespace {

uint64_t NextUuidRandomWord() {
	static std::mutex rng_mutex;
	static std::mt19937_64 rng = []() {
		std::random_device rd;
		const uint64_t s0 = (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd());
		const uint64_t s1 = static_cast<uint64_t>(
			std::chrono::steady_clock::now().time_since_epoch().count());
		const uint64_t s2 = static_cast<uint64_t>(
			std::chrono::system_clock::now().time_since_epoch().count());
		std::seed_seq seq{
			static_cast<uint32_t>(s0 & 0xFFFFFFFFu),
			static_cast<uint32_t>(s0 >> 32),
			static_cast<uint32_t>(s1 & 0xFFFFFFFFu),
			static_cast<uint32_t>(s1 >> 32),
			static_cast<uint32_t>(s2 & 0xFFFFFFFFu),
			static_cast<uint32_t>(s2 >> 32),
		};
		return std::mt19937_64(seq);
	}();
	static std::atomic<uint64_t> counter{0};
	std::lock_guard<std::mutex> lock(rng_mutex);
	const uint64_t c = counter.fetch_add(1, std::memory_order_relaxed);
	// Mix counter into the PRNG output via splitmix64 so even identical seeds cannot collide.
	uint64_t z = rng() ^ (c * 0x9E3779B97F4A7C15ULL);
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
	return z ^ (z >> 31);
}

} // namespace

std::string FVendorRequestTracker::AcquireRequestId(const FVendorRequestKey& key) {
	for (size_t i = 0; i < entries_.size(); ++i) {
		if (entries_[i].key == key) {
			FEntry entry = std::move(entries_[i]);
			entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
			entry.retryable = false;
			entries_.push_back(std::move(entry));
			return entries_.back().request_id;
		}
	}
	FEntry entry{key, FProtocolV5::GenerateEconomyRequestId(), std::string(), false};
	entries_.push_back(std::move(entry));
	return entries_.back().request_id;
}

void FVendorRequestTracker::SetPayload(std::string_view request_id, std::string_view payload) {
	for (FEntry& entry : entries_) {
		if (entry.request_id == request_id) {
			entry.payload = std::string(payload);
			return;
		}
	}
}

std::optional<FVendorRequestKey> FVendorRequestTracker::MostRecentRequest() const {
	if (entries_.empty()) {
		return std::nullopt;
	}
	return entries_.back().key;
}

void FVendorRequestTracker::MarkRetryableFailure() {
	for (FEntry& entry : entries_) {
		entry.retryable = true;
	}
}

void FVendorRequestTracker::OnEnterWorld(int64_t character_id) {
	if (character_id_.has_value() && *character_id_ != character_id) {
		Clear();
	} else {
		MarkRetryableFailure();
	}
	character_id_ = character_id;
}

void FVendorRequestTracker::Complete(std::string_view request_id) {
	if (request_id.empty()) {
		return;
	}
	for (size_t i = 0; i < entries_.size(); ++i) {
		if (entries_[i].request_id == request_id) {
			entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
			return;
		}
	}
}

void FVendorRequestTracker::OnError(std::string_view request_id, std::string_view code) {
	if (request_id.empty()) {
		return;
	}
	if (code == "persistence_failed" || code == "economy_conflict") {
		for (FEntry& entry : entries_) {
			if (entry.request_id == request_id) {
				entry.retryable = true;
				return;
			}
		}
		return;
	}
	Complete(request_id);
}

void FVendorRequestTracker::Clear() {
	entries_.clear();
}

const std::string& FVendorRequestTracker::InFlightRequestId() const {
	static const std::string empty;
	for (size_t i = entries_.size(); i > 0; --i) {
		if (!entries_[i - 1].retryable) {
			return entries_[i - 1].request_id;
		}
	}
	return empty;
}

const std::string& FVendorRequestTracker::RetryableRequestId() const {
	static const std::string empty;
	for (size_t i = entries_.size(); i > 0; --i) {
		if (entries_[i - 1].retryable) {
			return entries_[i - 1].request_id;
		}
	}
	return empty;
}

const std::string& FVendorRequestTracker::Payload(std::string_view request_id) const {
	static const std::string empty;
	for (const FEntry& entry : entries_) {
		if (entry.request_id == request_id) {
			return entry.payload;
		}
	}
	return empty;
}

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

bool FProtocolV5::IsValidRequestId(std::string_view id) {
	if (id.empty() || id.size() > MAX_REQUEST_ID_LEN) {
		return false;
	}
	for (const unsigned char b : id) {
		if (b >= 0x80 || b < 0x20 || b == 0x7F) {
			return false;
		}
	}
	return true;
}

std::string FProtocolV5::GenerateEconomyRequestId() {
	std::array<uint8_t, 16> bytes{};
	const uint64_t hi = NextUuidRandomWord();
	const uint64_t lo = NextUuidRandomWord();
	for (size_t i = 0; i < 8; ++i) {
		bytes[i] = static_cast<uint8_t>((hi >> (56 - i * 8)) & 0xFFu);
		bytes[8 + i] = static_cast<uint8_t>((lo >> (56 - i * 8)) & 0xFFu);
	}
	// RFC 4122 UUIDv4 version and variant bits.
	bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0Fu) | 0x40u);
	bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3Fu) | 0x80u);

	char buf[37];
	std::snprintf(
		buf,
		sizeof(buf),
		"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
		bytes[0], bytes[1], bytes[2], bytes[3],
		bytes[4], bytes[5],
		bytes[6], bytes[7],
		bytes[8], bytes[9],
		bytes[10], bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]
	);
	return std::string(buf, 36);
}

EServerMessageEpochClass FProtocolV5::ClassifyServerMessageEpoch(std::string_view msg_type) {
	if (msg_type == "LoginOk" || msg_type == "ZoneTransfer") {
		return EServerMessageEpochClass::SetsEpoch;
	}
	if (msg_type == "Spawn"
		|| msg_type == "Despawn"
		|| msg_type == "WorldSnapshot"
		|| msg_type == "CombatEvent"
		|| msg_type == "LootSpawn"
		|| msg_type == "LootDespawn"
		|| msg_type == "WorldObjectSync"
		|| msg_type == "WorldObjectUpdate"
		|| msg_type == "VendorCatalog"
		|| msg_type == "NpcVoice"
		|| msg_type == "TradeInvited"
		|| msg_type == "TradeState"
		|| msg_type == "TradeClosed"
		|| msg_type == "AuctionPage"
		|| msg_type == "AuctionUpdated") {
		return EServerMessageEpochClass::ZoneScoped;
	}
	if (msg_type == "EquipmentUpdate"
		|| msg_type == "ChatBroadcast"
		|| msg_type == "CraftRecipesSync"
		|| msg_type == "Error") {
		return EServerMessageEpochClass::Mixed;
	}
	if (msg_type == "HelloAck"
		|| msg_type == "HelloReject"
		|| msg_type == "AuthOk"
		|| msg_type == "AuthReject"
		|| msg_type == "AuthLoggedOut"
		|| msg_type == "CharacterListOk"
		|| msg_type == "CharacterCreated"
		|| msg_type == "CharacterDeleted"
		|| msg_type == "CharacterActionReject"
		|| msg_type == "ReturnedToCharacterSelect"
		|| msg_type == "Pong"
		|| msg_type == "WorldTimeSync"
		|| msg_type == "AbilityCooldown"
		|| msg_type == "ProgressionUpdate"
		|| msg_type == "InventorySync"
		|| msg_type == "QuestSync"
		|| msg_type == "CraftResult"
		|| msg_type == "WhisperReceived"
		|| msg_type == "PartyInviteReceived"
		|| msg_type == "PartySync"
		|| msg_type == "FriendListSync"
		|| msg_type == "GuildInviteReceived"
		|| msg_type == "GuildSync"
		|| msg_type == "EconomyResult"
		|| msg_type == "MailPage"
		|| msg_type == "MailDetail"
		|| msg_type == "MailNotice"
		|| msg_type == "MailBlockList") {
		return EServerMessageEpochClass::AccountLevel;
	}
	return EServerMessageEpochClass::Unknown;
}

bool FProtocolV5::IsZoneScopedChatChannel(std::string_view channel) {
	return channel != "party" && channel != "guild" && channel != "system";
}

bool FProtocolV5::IsClientGameplayChatChannel(std::string_view channel) {
	return channel == "say" || channel == "yell" || channel == "zone";
}

EEpochFilterAction FProtocolV5::EvaluateServerMessageEpoch(
	std::string_view msg_type,
	std::optional<uint64_t> msg_epoch,
	uint64_t current_epoch,
	const FServerEpochContext& ctx
) {
	const EServerMessageEpochClass cls = ClassifyServerMessageEpoch(msg_type);
	switch (cls) {
		case EServerMessageEpochClass::SetsEpoch:
		case EServerMessageEpochClass::AccountLevel:
		case EServerMessageEpochClass::Unknown:
			return EEpochFilterAction::Accept;

		case EServerMessageEpochClass::ZoneScoped:
			if (!msg_epoch.has_value()) {
				return EEpochFilterAction::RejectMissingEpoch;
			}
			return (*msg_epoch == current_epoch)
				? EEpochFilterAction::Accept
				: EEpochFilterAction::DropStale;

		case EServerMessageEpochClass::Mixed:
			if (msg_epoch.has_value()) {
				return (*msg_epoch == current_epoch)
					? EEpochFilterAction::Accept
					: EEpochFilterAction::DropStale;
			}
			if (msg_type == "EquipmentUpdate") {
				if (ctx.local_entity_id > 0 && ctx.entity_id.has_value()
					&& *ctx.entity_id == ctx.local_entity_id) {
					return EEpochFilterAction::Accept;
				}
				return EEpochFilterAction::RejectMissingEpoch;
			}
			if (msg_type == "ChatBroadcast") {
				return IsZoneScopedChatChannel(ctx.chat_channel)
					? EEpochFilterAction::RejectMissingEpoch
					: EEpochFilterAction::Accept;
			}
			// CraftRecipesSync and Error without zone_epoch are account-level.
			return EEpochFilterAction::Accept;
	}
	return EEpochFilterAction::Accept;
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
	bool run,
	uint64_t zone_epoch
) {
	std::ostringstream oss;
	oss << "{\"type\":\"MoveInput\",\"zone_epoch\":" << zone_epoch
		<< ",\"seq\":" << seq
		<< ",\"forward\":" << forward
		<< ",\"strafe\":" << strafe
		<< ",\"turn\":" << turn
		<< ",\"yaw\":" << yaw_rad
		<< ",\"run\":" << (run ? "true" : "false") << "}";
	return oss.str();
}

std::string FProtocolV5::MakeTargetSelect(std::optional<uint64_t> target_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"TargetSelect\",\"zone_epoch\":" << zone_epoch
		<< ",\"target_id\":";
	if (target_id.has_value()) {
		oss << *target_id;
	} else {
		oss << "null";
	}
	oss << "}";
	return oss.str();
}

std::string FProtocolV5::MakeAbilityUse(
	std::string_view ability_id,
	std::optional<uint64_t> target_id,
	uint64_t zone_epoch
) {
	std::ostringstream oss;
	oss << "{\"type\":\"AbilityUse\",\"zone_epoch\":" << zone_epoch
		<< ",\"ability_id\":\"" << EscapeJsonString(ability_id)
		<< "\",\"target_id\":";
	if (target_id.has_value()) {
		oss << *target_id;
	} else {
		oss << "null";
	}
	oss << "}";
	return oss.str();
}

std::string FProtocolV5::MakeChatSend(std::string_view text, std::string_view channel, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"ChatSend\"";
	if (IsClientGameplayChatChannel(channel)) {
		oss << ",\"zone_epoch\":" << zone_epoch;
	}
	oss << ",\"channel\":\"" << EscapeJsonString(channel)
		<< "\",\"text\":\"" << EscapeJsonString(text) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakePing(uint64_t nonce, uint64_t client_time_ms) {
	std::ostringstream oss;
	oss << "{\"type\":\"Ping\",\"nonce\":" << nonce
		<< ",\"client_time_ms\":" << client_time_ms << "}";
	return oss.str();
}

std::string FProtocolV5::MakeLootPickup(uint64_t loot_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"LootPickup\",\"zone_epoch\":" << zone_epoch
		<< ",\"loot_id\":" << loot_id << "}";
	return oss.str();
}

std::string FProtocolV5::MakeItemEquip(uint32_t bag_slot, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"ItemEquip\",\"zone_epoch\":" << zone_epoch
		<< ",\"bag_slot\":" << bag_slot << "}";
	return oss.str();
}

std::string FProtocolV5::MakeItemUnequip(std::string_view equip_slot, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"ItemUnequip\",\"zone_epoch\":" << zone_epoch
		<< ",\"equip_slot\":\"" << EscapeJsonString(equip_slot) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeItemUse(uint32_t bag_slot, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"ItemUse\",\"zone_epoch\":" << zone_epoch
		<< ",\"bag_slot\":" << bag_slot << "}";
	return oss.str();
}

std::string FProtocolV5::MakeItemDrop(uint32_t bag_slot, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"ItemDrop\",\"zone_epoch\":" << zone_epoch
		<< ",\"bag_slot\":" << bag_slot << "}";
	return oss.str();
}

std::string FProtocolV5::MakeQuestAccept(uint64_t npc_entity_id, std::string_view quest_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"QuestAccept\",\"zone_epoch\":" << zone_epoch
		<< ",\"npc_entity_id\":" << npc_entity_id
		<< ",\"quest_id\":\"" << EscapeJsonString(quest_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeQuestAbandon(std::string_view quest_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"QuestAbandon\",\"zone_epoch\":" << zone_epoch
		<< ",\"quest_id\":\"" << EscapeJsonString(quest_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeQuestTurnIn(uint64_t npc_entity_id, std::string_view quest_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"QuestTurnIn\",\"zone_epoch\":" << zone_epoch
		<< ",\"npc_entity_id\":" << npc_entity_id
		<< ",\"quest_id\":\"" << EscapeJsonString(quest_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeVendorCatalogRequest(uint64_t npc_entity_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"VendorCatalogRequest\",\"zone_epoch\":" << zone_epoch
		<< ",\"npc_entity_id\":" << npc_entity_id << "}";
	return oss.str();
}

std::string FProtocolV5::MakeVendorBuy(
	uint64_t npc_entity_id,
	std::string_view item_id,
	uint32_t quantity,
	std::string_view request_id,
	uint64_t zone_epoch
) {
	std::ostringstream oss;
	oss << "{\"type\":\"VendorBuy\",\"zone_epoch\":" << zone_epoch
		<< ",\"npc_entity_id\":" << npc_entity_id
		<< ",\"item_id\":\"" << EscapeJsonString(item_id)
		<< "\",\"quantity\":" << quantity
		<< ",\"request_id\":\"" << EscapeJsonString(request_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeVendorSell(
	uint64_t npc_entity_id,
	uint32_t bag_slot,
	uint32_t quantity,
	std::string_view request_id,
	uint64_t zone_epoch
) {
	std::ostringstream oss;
	oss << "{\"type\":\"VendorSell\",\"zone_epoch\":" << zone_epoch
		<< ",\"npc_entity_id\":" << npc_entity_id
		<< ",\"bag_slot\":" << bag_slot
		<< ",\"quantity\":" << quantity
		<< ",\"request_id\":\"" << EscapeJsonString(request_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakePortalUse(std::string_view portal_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"PortalUse\",\"zone_epoch\":" << zone_epoch
		<< ",\"portal_id\":\"" << EscapeJsonString(portal_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeZoneTransferReady(uint64_t transfer_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"ZoneTransferReady\",\"transfer_epoch\":" << transfer_epoch << "}";
	return oss.str();
}

std::string FProtocolV5::MakeWorldObjectInteract(uint64_t object_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"WorldObjectInteract\",\"zone_epoch\":" << zone_epoch
		<< ",\"object_id\":" << object_id << "}";
	return oss.str();
}

std::string FProtocolV5::MakeEmoteSit(uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"EmoteSit\",\"zone_epoch\":" << zone_epoch << "}";
	return oss.str();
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

std::string FProtocolV5::MakeCraftRequest(uint64_t station_object_id, std::string_view recipe_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"CraftRequest\",\"zone_epoch\":" << zone_epoch
		<< ",\"station_object_id\":" << station_object_id
		<< ",\"recipe_id\":\"" << EscapeJsonString(recipe_id) << "\"}";
	return oss.str();
}

namespace {
void AppendEconomyItemsJson(std::ostringstream& oss, const std::vector<FEconomyItemEntry>& items) {
	oss << "[";
	for (size_t i = 0; i < items.size(); ++i) {
		if (i > 0) {
			oss << ",";
		}
		oss << "{\"item_id\":\"" << FProtocolV5::EscapeJsonString(items[i].item_id)
			<< "\",\"quantity\":" << items[i].quantity << "}";
	}
	oss << "]";
}
} // namespace

std::string FEconomyRequestTracker::AcquireRequestId(std::string_view action_key) {
	for (auto& e : entries_) {
		if (e.action_key == action_key) {
			e.retryable = false;
			return e.request_id;
		}
	}
	FEntry entry;
	entry.action_key = std::string(action_key);
	entry.request_id = FProtocolV5::GenerateEconomyRequestId();
	entry.retryable = false;
	entries_.push_back(entry);
	return entry.request_id;
}

void FEconomyRequestTracker::MarkRetryableFailure() {
	for (auto& e : entries_) {
		e.retryable = true;
	}
}

void FEconomyRequestTracker::OnEnterWorld(int64_t character_id) {
	if (character_id_.has_value() && *character_id_ != character_id) {
		entries_.clear();
	}
	character_id_ = character_id;
}

void FEconomyRequestTracker::Complete(std::string_view request_id) {
	if (request_id.empty()) {
		return;
	}
	entries_.erase(
		std::remove_if(entries_.begin(), entries_.end(),
			[request_id](const FEntry& e) { return e.request_id == request_id; }),
		entries_.end());
}

void FEconomyRequestTracker::OnError(std::string_view request_id, std::string_view code) {
	if (request_id.empty()) {
		return;
	}
	const bool retryable = (code == "persistence_failed" || code == "economy_conflict");
	for (auto it = entries_.begin(); it != entries_.end(); ++it) {
		if (it->request_id == request_id) {
			if (retryable) {
				it->retryable = true;
			} else {
				entries_.erase(it);
			}
			return;
		}
	}
}

void FEconomyRequestTracker::Clear() {
	entries_.clear();
}

bool FEconomyRequestTracker::HasPending(std::string_view request_id) const {
	for (const auto& e : entries_) {
		if (e.request_id == request_id) {
			return true;
		}
	}
	return false;
}

bool FEconomyRequestTracker::IsRetryable(std::string_view request_id) const {
	for (const auto& e : entries_) {
		if (e.request_id == request_id) {
			return e.retryable;
		}
	}
	return false;
}

std::string FProtocolV5::MakeTradeRequest(uint64_t target_entity_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"TradeRequest\",\"zone_epoch\":" << zone_epoch
		<< ",\"target_entity_id\":" << target_entity_id << "}";
	return oss.str();
}

std::string FProtocolV5::MakeTradeRespond(uint64_t trade_id, bool accept, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"TradeRespond\",\"zone_epoch\":" << zone_epoch
		<< ",\"trade_id\":" << trade_id
		<< ",\"accept\":" << (accept ? "true" : "false") << "}";
	return oss.str();
}

std::string FProtocolV5::MakeTradeSetOffer(
	uint64_t trade_id,
	const std::vector<FEconomyItemEntry>& items,
	uint32_t gold,
	uint64_t zone_epoch
) {
	std::ostringstream oss;
	oss << "{\"type\":\"TradeSetOffer\",\"zone_epoch\":" << zone_epoch
		<< ",\"trade_id\":" << trade_id
		<< ",\"items\":";
	AppendEconomyItemsJson(oss, items);
	oss << ",\"gold\":" << gold << "}";
	return oss.str();
}

std::string FProtocolV5::MakeTradeConfirm(
	uint64_t trade_id,
	uint64_t revision,
	std::string_view request_id,
	uint64_t zone_epoch
) {
	std::ostringstream oss;
	oss << "{\"type\":\"TradeConfirm\",\"zone_epoch\":" << zone_epoch
		<< ",\"trade_id\":" << trade_id
		<< ",\"revision\":" << revision
		<< ",\"request_id\":\"" << EscapeJsonString(request_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeTradeCancel(uint64_t trade_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"TradeCancel\",\"zone_epoch\":" << zone_epoch
		<< ",\"trade_id\":" << trade_id << "}";
	return oss.str();
}

std::string FProtocolV5::MakeMailList(uint32_t page, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"MailList\",\"zone_epoch\":" << zone_epoch
		<< ",\"page\":" << page << "}";
	return oss.str();
}

std::string FProtocolV5::MakeMailRead(int64_t mail_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"MailRead\",\"zone_epoch\":" << zone_epoch
		<< ",\"mail_id\":" << mail_id << "}";
	return oss.str();
}

std::string FProtocolV5::MakeMailSend(
	std::string_view recipient_name,
	std::string_view subject,
	std::string_view body,
	const std::vector<FEconomyItemEntry>& items,
	uint32_t gold,
	std::string_view request_id,
	uint64_t zone_epoch
) {
	std::ostringstream oss;
	oss << "{\"type\":\"MailSend\",\"zone_epoch\":" << zone_epoch
		<< ",\"recipient_name\":\"" << EscapeJsonString(recipient_name)
		<< "\",\"subject\":\"" << EscapeJsonString(subject)
		<< "\",\"body\":\"" << EscapeJsonString(body)
		<< "\",\"items\":";
	AppendEconomyItemsJson(oss, items);
	oss << ",\"gold\":" << gold
		<< ",\"request_id\":\"" << EscapeJsonString(request_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeMailClaim(int64_t mail_id, std::string_view request_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"MailClaim\",\"zone_epoch\":" << zone_epoch
		<< ",\"mail_id\":" << mail_id
		<< ",\"request_id\":\"" << EscapeJsonString(request_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeMailReturn(int64_t mail_id, std::string_view request_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"MailReturn\",\"zone_epoch\":" << zone_epoch
		<< ",\"mail_id\":" << mail_id
		<< ",\"request_id\":\"" << EscapeJsonString(request_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeMailDelete(int64_t mail_id, std::string_view request_id, uint64_t zone_epoch) {
	std::ostringstream oss;
	oss << "{\"type\":\"MailDelete\",\"zone_epoch\":" << zone_epoch
		<< ",\"mail_id\":" << mail_id
		<< ",\"request_id\":\"" << EscapeJsonString(request_id) << "\"}";
	return oss.str();
}

std::string FProtocolV5::MakeMailBlock(std::string_view character_name, std::string_view request_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"MailBlock\",\"character_name\":\"" << EscapeJsonString(character_name) << "\"";
	if (!request_id.empty()) {
		oss << ",\"request_id\":\"" << EscapeJsonString(request_id) << "\"";
	}
	oss << "}";
	return oss.str();
}

std::string FProtocolV5::MakeMailUnblock(std::string_view character_name, std::string_view request_id) {
	std::ostringstream oss;
	oss << "{\"type\":\"MailUnblock\",\"character_name\":\"" << EscapeJsonString(character_name) << "\"";
	if (!request_id.empty()) {
		oss << ",\"request_id\":\"" << EscapeJsonString(request_id) << "\"";
	}
	oss << "}";
	return oss.str();
}

namespace {
using EInv = EInventoryActionKind;

bool InventoryErrorMatches(EInv kind, std::string_view code) {
	if (code == "economy_conflict" || code == "persistence_failed" || code == "bad_message"
		|| code == "rate_limited" || code == "zone_loading") {
		return true;
	}
	if (code == "caster_dead") {
		return kind != EInv::Harvest && kind != EInv::Craft;
	}
	if (code == "dead") {
		return kind == EInv::Harvest || kind == EInv::Craft;
	}
	if (code == "out_of_range") {
		return kind == EInv::Loot || kind == EInv::Harvest || kind == EInv::Craft || kind == EInv::QuestTurnIn;
	}
	if (code == "inventory_full") {
		return kind == EInv::Loot || kind == EInv::Unequip || kind == EInv::Harvest
			|| kind == EInv::Craft || kind == EInv::QuestTurnIn;
	}
	if (code == "gold_cap") {
		return kind == EInv::Loot || kind == EInv::QuestTurnIn;
	}
	if (code == "loot_not_found" || code == "not_loot_owner") { return kind == EInv::Loot; }
	if (code == "empty_slot") {
		return kind == EInv::Equip || kind == EInv::Unequip || kind == EInv::Use || kind == EInv::Drop;
	}
	if (code == "cannot_equip") { return kind == EInv::Equip; }
	if (code == "cannot_use_item" || code == "on_cooldown") { return kind == EInv::Use; }
	if (code == "quest_not_found" || code == "quest_not_ready" || code == "invalid_target") {
		return kind == EInv::QuestTurnIn;
	}
	if (code == "object_not_found" || code == "object_unavailable") { return kind == EInv::Harvest; }
	if (code == "recipe_not_found" || code == "wrong_station" || code == "missing_reagents") {
		return kind == EInv::Craft;
	}
	return false;
}

template <typename Predicate>
std::optional<size_t> OldestInventoryAction(const std::vector<FInventoryAction>& entries, Predicate matches) {
	std::optional<size_t> best;
	for (size_t i = 0; i < entries.size(); ++i) {
		if (!entries[i].waiting && matches(entries[i])) {
			if (!best.has_value() || entries[i].order < entries[*best].order) {
				best = i;
			}
		}
	}
	return best;
}
} // namespace

void FInventoryActionTracker::Track(FInventoryAction action) {
	// An explicit repeat of the same command replaces a retry that has not been sent yet.
	entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&action](const FInventoryAction& e) {
		return e.waiting && e.payload == action.payload;
	}), entries_.end());
	action.sequence = ++next_sequence_;
	action.order = action.sequence;
	entries_.push_back(std::move(action));
}

EInventoryErrorDecision FInventoryActionTracker::OnError(std::string_view code) {
	if (code == "stale_state") {
		Clear();
		return EInventoryErrorDecision::Show;
	}
	if (code == "economy_conflict") {
		return OnConflict(std::nullopt);
	}
	const auto index = OldestInventoryAction(entries_, [code](const FInventoryAction& e) {
		return InventoryErrorMatches(e.kind, code);
	});
	if (!index.has_value()) {
		return EInventoryErrorDecision::Show;
	}
	entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(*index));
	return EInventoryErrorDecision::Show;
}

namespace {
std::string_view InventoryCommandName(EInventoryActionKind kind) {
	switch (kind) {
	case EInventoryActionKind::Loot: return "LootPickup";
	case EInventoryActionKind::Equip: return "ItemEquip";
	case EInventoryActionKind::Unequip: return "ItemUnequip";
	case EInventoryActionKind::Use: return "ItemUse";
	case EInventoryActionKind::Drop: return "ItemDrop";
	case EInventoryActionKind::Harvest: return "WorldObjectInteract";
	case EInventoryActionKind::Craft: return "CraftRequest";
	case EInventoryActionKind::QuestTurnIn: return "QuestTurnIn";
	}
	return {};
}
} // namespace

EInventoryErrorDecision FInventoryActionTracker::OnConflict(std::optional<std::string_view> command) {
	if (!command.has_value()) {
		// Legacy conflict: never replay. Report it only if an unanswered inventory action exists.
		const auto oldest = OldestInventoryAction(entries_, [](const FInventoryAction&) { return true; });
		if (!oldest.has_value()) {
			return EInventoryErrorDecision::LogOnly;
		}
		entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(*oldest));
		return EInventoryErrorDecision::Show;
	}
	const std::string_view name = *command;
	const auto index = OldestInventoryAction(entries_, [name](const FInventoryAction& e) {
		return InventoryCommandName(e.kind) == name;
	});
	if (!index.has_value()) {
		return EInventoryErrorDecision::LogOnly;
	}
	FInventoryAction& entry = entries_[*index];
	if (!entry.retried) {
		entry.retried = true;
		entry.waiting = true;
		entry.remaining_ms = RETRY_DELAY_MS;
		entry.timer_schedule = ++schedule_sequence_;
		return EInventoryErrorDecision::RetryScheduled;
	}
	entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(*index));
	return EInventoryErrorDecision::Show;
}

std::optional<EInventoryActionKind> FInventoryActionTracker::CompleteOldestAction() {
	const auto index = OldestInventoryAction(entries_, [](const FInventoryAction& e) {
		return e.kind != EInv::Craft;
	});
	if (!index.has_value()) {
		return std::nullopt;
	}
	const EInventoryActionKind kind = entries_[*index].kind;
	entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(*index));
	return kind;
}

EInventoryActionKind FInventoryActionTracker::OldestInventoryKind() const {
	const auto index = OldestInventoryAction(entries_, [](const FInventoryAction& e) {
		return e.kind != EInv::Craft;
	});
	return index.has_value() ? entries_[*index].kind : EInv::Craft;
}

void FInventoryActionTracker::CompleteCraft(std::string_view recipe_id) {
	const auto index = OldestInventoryAction(entries_, [recipe_id](const FInventoryAction& e) {
		return e.kind == EInv::Craft && (recipe_id.empty() || e.target == recipe_id);
	});
	if (index.has_value()) {
		entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(*index));
	}
}

void FInventoryActionTracker::CompleteQuest(std::string_view quest_id) {
	entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [quest_id](const FInventoryAction& e) {
		return e.kind == EInv::QuestTurnIn && e.target == quest_id;
	}), entries_.end());
}

bool FInventoryActionTracker::HasInFlight(EInventoryActionKind kind) const {
	return std::any_of(entries_.begin(), entries_.end(), [kind](const FInventoryAction& e) {
		return !e.waiting && e.kind == kind;
	});
}

std::vector<FInventoryAction> FInventoryActionTracker::Advance(double delta_ms, uint64_t schedule_before) {
	std::vector<FInventoryAction> due;
	const bool valid_delta = std::isfinite(delta_ms) && delta_ms > 0.0;
	for (FInventoryAction& e : entries_) {
		if (!valid_delta) { continue; }
		if (e.waiting) {
			if (e.timer_schedule <= schedule_before) {
				e.remaining_ms -= delta_ms;
			}
		} else {
			e.age_ms += delta_ms;
		}
	}
	entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [](const FInventoryAction& e) {
		return !e.waiting && e.age_ms >= RESPONSE_TIMEOUT_MS;
	}), entries_.end());
	// Preserve original order among simultaneously due retries.
	for (FInventoryAction& e : entries_) {
		if (e.waiting && e.remaining_ms <= 0.0) {
			e.waiting = false;
			e.remaining_ms = 0.0;
			e.age_ms = 0.0;
			e.order = ++next_sequence_;
			due.push_back(e);
		}
	}
	return due;
}

void FInventoryActionTracker::Remove(uint64_t sequence) {
	entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [sequence](const FInventoryAction& e) {
		return e.sequence == sequence;
	}), entries_.end());
}

void FInventoryActionTracker::Clear() {
	entries_.clear();
}

size_t FInventoryActionTracker::WaitingCount() const {
	return static_cast<size_t>(std::count_if(entries_.begin(), entries_.end(), [](const FInventoryAction& e) {
		return e.waiting;
	}));
}

double FInventoryActionTracker::NextRetryRemainingMs() const {
	double result = -1.0;
	for (const FInventoryAction& e : entries_) {
		if (e.waiting && (result < 0.0 || e.remaining_ms < result)) {
			result = e.remaining_ms;
		}
	}
	return result;
}

} // namespace aethervale
