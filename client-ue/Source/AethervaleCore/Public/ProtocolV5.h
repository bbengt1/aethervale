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

/// Server-to-client zone_epoch message classification (ADR-0023 §8.4, protocol v12).
enum class EServerMessageEpochClass {
	SetsEpoch,
	ZoneScoped,
	Mixed,
	AccountLevel,
	Unknown
};

/// Decision returned by FProtocolV5::EvaluateServerMessageEpoch.
enum class EEpochFilterAction {
	Accept,
	DropStale,
	RejectMissingEpoch
};

/// Context extracted from a Mixed server message to decide if an omitted zone_epoch is valid.
struct FServerEpochContext {
	std::optional<int64_t> entity_id;
	int64_t local_entity_id = 0;
	std::string_view chat_channel;
};

enum class EVendorActionKind {
	Buy,
	Sell
};

struct FVendorRequestKey {
	EVendorActionKind kind = EVendorActionKind::Buy;
	uint64_t npc_entity_id = 0;
	std::string item_id;
	uint32_t bag_slot = 0;
	uint32_t quantity = 0;

	bool operator==(const FVendorRequestKey& other) const = default;
};

/// Tracks idempotency request_id values and exact payloads for VendorBuy / VendorSell (protocol v12).
/// Unresolved requests survive disconnects and relogs of the same character.
class AETHERVALECORE_API FVendorRequestTracker {
public:
	/// Returns a request_id for `key`, reusing the id of an unresolved request with the
	/// exact same payload. A different request always gets a fresh id.
	std::string AcquireRequestId(const FVendorRequestKey& key);

	/// Records the serialized request sent for this id.
	void SetPayload(std::string_view request_id, std::string_view payload);

	/// Returns the most recent unresolved request (for an explicit resend).
	std::optional<FVendorRequestKey> MostRecentRequest() const;

	/// Marks in-flight requests as retryable (send failure, timeout, persistence_failed, economy_conflict, disconnect,
	/// or leaving the world). Retains their ids and payloads.
	void MarkRetryableFailure();

	/// Clears all unresolved requests only when a different character enters the world.
	void OnEnterWorld(int64_t character_id);

	/// Marks a specific request complete on its EconomyResult. An empty id does nothing.
	void Complete(std::string_view request_id);

	/// Applies a server Error only to the entry with the same request_id. Errors without
	/// a request_id never change a pending entry. persistence_failed and economy_conflict keep the entry retryable.
	void OnError(std::string_view request_id, std::string_view code);

	/// Clears in-flight and retryable state. Never resets the UUID generator.
	void Clear();

	const std::string& InFlightRequestId() const;
	const std::string& RetryableRequestId() const;
	const std::string& Payload(std::string_view request_id) const;
	size_t Size() const { return entries_.size(); }

private:
	struct FEntry {
		FVendorRequestKey key;
		std::string request_id;
		std::string payload;
		bool retryable = false;
	};
	std::vector<FEntry> entries_;
	std::optional<int64_t> character_id_;
};

struct FEconomyItemEntry {
	std::string item_id;
	uint32_t quantity = 1;

	bool operator==(const FEconomyItemEntry& other) const = default;
};

/// Tracks idempotency request_id values for TradeConfirm and Mail mutations (protocol v12).
/// Unresolved requests survive disconnects and relogs of the same character.
class AETHERVALECORE_API FEconomyRequestTracker {
public:
	/// Returns a request_id for `action_key`, reusing the id of an unresolved request with the
	/// exact same action_key. A different action_key always gets a fresh id.
	std::string AcquireRequestId(std::string_view action_key);

	/// Marks all in-flight requests retryable (disconnect, timeout, etc.), retaining their ids.
	void MarkRetryableFailure();

	/// Clears all unresolved requests only when a different character enters the world.
	void OnEnterWorld(int64_t character_id);

	/// Marks a specific request complete on its EconomyResult. An empty id does nothing.
	void Complete(std::string_view request_id);

	/// Applies a server Error only to the entry with the same request_id.
	/// persistence_failed and economy_conflict keep the entry retryable; other errors drop it.
	void OnError(std::string_view request_id, std::string_view code);

	void Clear();
	bool HasPending(std::string_view request_id) const;
	bool IsRetryable(std::string_view request_id) const;
	size_t Size() const { return entries_.size(); }

private:
	struct FEntry {
		std::string action_key;
		std::string request_id;
		bool retryable = false;
	};
	std::vector<FEntry> entries_;
	std::optional<int64_t> character_id_;
};

enum class EInventoryActionKind {
	Loot,
	Equip,
	Unequip,
	Use,
	Drop,
	Harvest,
	Craft,
	QuestTurnIn
};

enum class EInventoryErrorDecision {
	Show,
	RetryScheduled
};

enum class EInventoryRetryCheck {
	Send,
	Skip,
	Stop
};

struct FInventoryAction {
	uint64_t sequence = 0;
	uint64_t timer_schedule = 0;
	EInventoryActionKind kind = EInventoryActionKind::Loot;
	/// Exact serialized command, including its top-level request_id.
	std::string payload;
	std::string base_payload;
	std::string request_id;
	uint64_t zone_epoch = 0;
	int64_t target_id = 0;
	std::string target;
	bool slot_known = false;
	std::string slot_item;
	int32_t slot_quantity = 0;
	bool retried = false;
	bool waiting = false;
	double remaining_ms = 0.0;
	double age_ms = 0.0;
};

/// Pending inventory actions for protocol v12. A conflict is retried only when its request_id
/// matches a pending action and its command matches that action's wire message type.
class AETHERVALECORE_API FInventoryActionTracker {
public:
	static constexpr double RETRY_DELAY_MS = 250.0;
	static constexpr double RESPONSE_TIMEOUT_MS = 10000.0;

	/// Assigns a fresh economy request id and adds it to the serialized command.
	static void Prepare(FInventoryAction& action);
	void Track(FInventoryAction action);
	void OnError(std::string_view request_id, std::string_view code);
	EInventoryErrorDecision OnConflict(std::string_view request_id, std::string_view command);
	void Complete(std::string_view request_id);
	/// Resolves entries answered by a server message. Call once for every accepted server message,
	/// before handling it, so secondary inventory updates are not mistaken for another action.
	void OnServerResponse(std::string_view type, bool craft_success = false, std::string_view request_id = {});
	/// QuestSync also resolves a turn-in if its inventory update did not already do so.
	void OnQuestSync(const std::vector<std::string>& completed_quests);
	/// Resolves the correlated entry, or the oldest in-flight entry compatible with an uncorrelated error.
	void OnActionError(std::string_view request_id, std::string_view code, std::string_view command);
	bool Contains(std::string_view request_id) const;
	static std::string_view EconomyConflictMessage(std::string_view command);

	/// Processes every due retry. One failed send is removed and reported without stopping the rest.
	template <typename FCheck, typename FSend, typename FFailed>
	void ProcessDueRetries(const std::vector<FInventoryAction>& due, FCheck&& prepare, FSend&& send, FFailed&& failed) {
		for (const FInventoryAction& action : due) {
			const EInventoryRetryCheck result = prepare(action);
			if (result == EInventoryRetryCheck::Stop) {
				break;
			}
			if (result == EInventoryRetryCheck::Skip) {
				continue;
			}
			if (!send(action)) {
				Remove(action.sequence);
				failed(action);
			}
		}
	}

	bool HasInFlight(EInventoryActionKind kind) const;
	std::string CraftRecipeForRequest(std::string_view request_id) const;
	/// Advances timers and returns retries that are due. Returned retries are already marked in flight.
	std::vector<FInventoryAction> Advance(double delta_ms, uint64_t schedule_before);
	void Remove(uint64_t sequence);
	void Clear();

	size_t Size() const { return entries_.size(); }
	size_t WaitingCount() const;
	double NextRetryRemainingMs() const;
	uint64_t ScheduleSequence() const { return schedule_sequence_; }

private:
	enum class EResponseContext {
		None,
		SecondaryInventory,
		CraftFailed,
		PartialLoot,
		Progression,
		QuestResolved
	};
	std::vector<FInventoryAction> entries_;
	EResponseContext response_context_ = EResponseContext::None;
	EResponseContext error_context_ = EResponseContext::None;
	uint64_t next_sequence_ = 0;
	uint64_t schedule_sequence_ = 0;
};

/// Pure C++20 implementation of Aethervale protocol/messages.md framing, v12 epoch filtering & C->S builders.
class AETHERVALECORE_API FProtocolV5 {
public:
	static constexpr uint32_t PROTOCOL_VERSION = 12;
	static constexpr std::string_view CLIENT_VERSION = "0.10.0-ue";
	static constexpr uint32_t MAX_FRAME_BYTES = 65536;
	static constexpr size_t MAX_REQUEST_ID_LEN = 64;

	/// Encodes a UTF-8 JSON payload into a big-endian u32 length-prefixed TCP frame.
	static std::optional<std::vector<uint8_t>> EncodeFrame(std::string_view json_payload);

	/// Decodes all complete frames from `buffer`, erasing consumed bytes and leaving
	/// any partial trailing frame intact for the next TCP read.
	static FFrameDecodeResult DecodeFrames(std::vector<uint8_t>& buffer);

	/// Escapes a string for safe inclusion inside a JSON string literal.
	static std::string EscapeJsonString(std::string_view raw);

	/// Extracts the top-level `"type":"..."` tag from a JSON object payload.
	static std::optional<std::string> ExtractMessageType(std::string_view json_payload);

	// --- Protocol v12 economy request_id & ADR-0023 §8.4 epoch helpers ---
	static bool IsValidRequestId(std::string_view id);
	static std::string GenerateEconomyRequestId();
	static EServerMessageEpochClass ClassifyServerMessageEpoch(std::string_view msg_type);
	static bool IsZoneScopedChatChannel(std::string_view channel);
	static bool IsClientGameplayChatChannel(std::string_view channel);
	static EEpochFilterAction EvaluateServerMessageEpoch(
		std::string_view msg_type,
		std::optional<uint64_t> msg_epoch,
		uint64_t current_epoch,
		const FServerEpochContext& ctx = {}
	);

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
		bool run,
		uint64_t zone_epoch = 0
	);
	static std::string MakeTargetSelect(std::optional<uint64_t> target_id, uint64_t zone_epoch = 0);
	static std::string MakeAbilityUse(
		std::string_view ability_id,
		std::optional<uint64_t> target_id = std::nullopt,
		uint64_t zone_epoch = 0
	);
	static std::string MakeChatSend(
		std::string_view text,
		std::string_view channel = "zone",
		uint64_t zone_epoch = 0
	);
	static std::string MakePing(uint64_t nonce, uint64_t client_time_ms);
	static std::string MakeLootPickup(uint64_t loot_id, uint64_t zone_epoch = 0);
	static std::string MakeItemEquip(uint32_t bag_slot, uint64_t zone_epoch = 0);
	static std::string MakeItemUnequip(std::string_view equip_slot, uint64_t zone_epoch = 0);
	static std::string MakeItemUse(uint32_t bag_slot, uint64_t zone_epoch = 0);
	static std::string MakeItemDrop(uint32_t bag_slot, uint64_t zone_epoch = 0);

	// --- Canonical C -> S v0.6 / v12 Quest & Vendor JSON builders ---
	static std::string MakeQuestAccept(uint64_t npc_entity_id, std::string_view quest_id, uint64_t zone_epoch = 0);
	static std::string MakeQuestAbandon(std::string_view quest_id, uint64_t zone_epoch = 0);
	static std::string MakeQuestTurnIn(uint64_t npc_entity_id, std::string_view quest_id, uint64_t zone_epoch = 0);
	static std::string MakeVendorCatalogRequest(uint64_t npc_entity_id, uint64_t zone_epoch = 0);
	static std::string MakeVendorBuy(
		uint64_t npc_entity_id,
		std::string_view item_id,
		uint32_t quantity,
		std::string_view request_id,
		uint64_t zone_epoch = 0
	);
	static std::string MakeVendorSell(
		uint64_t npc_entity_id,
		uint32_t bag_slot,
		uint32_t quantity,
		std::string_view request_id,
		uint64_t zone_epoch = 0
	);

	// --- Canonical C -> S v0.7 / v12 Multi-Zone Portal & Transfer JSON builders ---
	static std::string MakePortalUse(std::string_view portal_id, uint64_t zone_epoch = 0);
	static std::string MakeZoneTransferReady(uint64_t transfer_epoch);

	// --- Canonical C -> S v0.8 Living World & Social JSON builders (ADR-0018) ---
	static std::string MakeWorldObjectInteract(uint64_t object_id, uint64_t zone_epoch = 0);
	static std::string MakeEmoteSit(uint64_t zone_epoch = 0);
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
	static std::string MakeCraftRequest(uint64_t station_object_id, std::string_view recipe_id, uint64_t zone_epoch = 0);

	// --- Canonical C -> S v12 Direct Trade & Mail JSON builders (ADR-0023 §7) ---
	static std::string MakeTradeRequest(uint64_t target_entity_id, uint64_t zone_epoch = 0);
	static std::string MakeTradeRespond(uint64_t trade_id, bool accept, uint64_t zone_epoch = 0);
	static std::string MakeTradeSetOffer(
		uint64_t trade_id,
		const std::vector<FEconomyItemEntry>& items,
		uint32_t gold,
		uint64_t zone_epoch = 0
	);
	static std::string MakeTradeConfirm(
		uint64_t trade_id,
		uint64_t revision,
		std::string_view request_id,
		uint64_t zone_epoch = 0
	);
	static std::string MakeTradeCancel(uint64_t trade_id, uint64_t zone_epoch = 0);
	static std::string MakeMailList(uint32_t page, uint64_t zone_epoch = 0);
	static std::string MakeMailRead(int64_t mail_id, uint64_t zone_epoch = 0);
	static std::string MakeMailSend(
		std::string_view recipient_name,
		std::string_view subject,
		std::string_view body,
		const std::vector<FEconomyItemEntry>& items,
		uint32_t gold,
		std::string_view request_id,
		uint64_t zone_epoch = 0
	);
	static std::string MakeMailClaim(int64_t mail_id, std::string_view request_id, uint64_t zone_epoch = 0);
	static std::string MakeMailReturn(int64_t mail_id, std::string_view request_id, uint64_t zone_epoch = 0);
	static std::string MakeMailDelete(int64_t mail_id, std::string_view request_id, uint64_t zone_epoch = 0);
	static std::string MakeMailBlock(std::string_view character_name, std::string_view request_id = {});
	static std::string MakeMailUnblock(std::string_view character_name, std::string_view request_id = {});
};

} // namespace aethervale
