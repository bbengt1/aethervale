#pragma once

#include <cstdint>
#include <vector>

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "AethervaleClientTypes.h"
#include "CharacterEnterRetry.h"
#include "ProtocolV5.h"
#include "AethervaleNetSubsystem.generated.h"

class FSocket;

DECLARE_MULTICAST_DELEGATE(FAethervaleSimpleNetEvent);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleStringNetEvent, const FString&);
DECLARE_MULTICAST_DELEGATE_TwoParams(FAethervaleWelcomeEvent, int32 /*ProtocolVersion*/, const FString& /*ServerVersion*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FAethervaleAuthOkEvent, int64 /*AccountId*/, const FString& /*Email*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleCharListEvent, const TArray<FAethervaleCharacterSummary>&);
DECLARE_MULTICAST_DELEGATE_TwoParams(FAethervaleEnterWorldEvent, int64 /*EntityId*/, const FAethervaleEntityState& /*SelfState*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleSnapshotEvent, const FAethervaleWorldSnapshotData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleEntitySpawnEvent, const FAethervaleEntityState&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleEntityDespawnEvent, int64 /*EntityId*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleChatEvent, const FAethervaleChatEntry&);
/** Side quest 21 (protocol v10): raw NpcVoice JSON payload; decoded only by the Lyra client. */
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleNpcVoiceEvent, const FString&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervalePongEvent, double /*RttMs*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleAbilityCooldownEvent, const FAethervaleAbilityCooldownData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleCombatEventDelegate, const FAethervaleCombatEventData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleProgressionEvent, const FAethervaleProgressionData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleInventorySyncEvent, const FAethervaleInventoryData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleLootSpawnEvent, const FAethervaleLootDropData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleEquipmentUpdateEvent, const FAethervaleEquipmentUpdateData&);
DECLARE_MULTICAST_DELEGATE_TwoParams(FAethervaleLootDespawnEvent, int64 /*LootId*/, const FString& /*Reason*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleQuestSyncEvent, const TArray<FAethervaleQuestEntry>&);
DECLARE_MULTICAST_DELEGATE_TwoParams(FAethervaleServerErrorCodeEvent, const FString& /*Code*/, int32 /*RestockSeconds*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleVendorCatalogEvent, const FAethervaleVendorCatalogData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleZoneTransferEvent, const FAethervaleZoneTransferData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleEconomyResultEvent, const FAethervaleEconomyResultData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleWorldTimeSyncEvent, const FAethervaleWorldTimeSyncData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleWorldObjectSyncEvent, const FAethervaleWorldObjectSyncData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleWorldObjectUpdateEvent, const FAethervaleWorldObjectEntry&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervalePartyInviteReceivedEvent, const FAethervalePartyInviteData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervalePartySyncEvent, const FAethervalePartySyncData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleWhisperReceivedEvent, const FAethervaleWhisperMessage&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleFriendListSyncEvent, const TArray<FAethervaleFriendEntry>&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleGuildInviteReceivedEvent, const FAethervaleGuildInvite&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleGuildSyncEvent, const FAethervaleGuildInfo&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleCraftRecipesSyncEvent, const TArray<FAethervaleCraftRecipe>&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleCraftResultEvent, const FAethervaleCraftResult&);
DECLARE_MULTICAST_DELEGATE_TwoParams(FAethervaleServerRequestErrorEvent, const FString& /*Code*/, const FString& /*RequestId*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleTradeInvitedEvent, const FAethervaleTradeInvitedData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleTradeStateEvent, const FAethervaleTradeStateData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleTradeClosedEvent, const FAethervaleTradeClosedData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleMailPageEvent, const FAethervaleMailPageData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleMailDetailEvent, const FAethervaleMailDetailData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleMailNoticeEvent, const FAethervaleMailNoticeData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleMailBlockListEvent, const FAethervaleMailBlockListData&);

/**
 * Non-blocking TCP framed transport wired to AethervaleCore::FProtocolV5.
 * Connects to the authoritative Rust server (default 127.0.0.1:7777).
 */
UCLASS()
class AETHERVALECLIENT_API UAethervaleNetSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	bool ConnectToServer(const FString& Host, int32 Port);
	void Disconnect();
	bool IsConnected() const;

	void PollNetwork(float DeltaSeconds);

	// --- Canonical C -> S v0.5 senders ---
	bool SendHello();
	bool SendAuthRegister(const FString& Email, const FString& Password);
	bool SendAuthLogin(const FString& Email, const FString& Password);
	bool SendAuthLogout();
	bool SendCharacterList();
	bool SendCharacterCreate(const FString& Name, const FString& ClassId, int32 PrimaryColor, int32 AccentColor);
	bool SendCharacterDelete(int64 CharacterId);
	bool SendCharacterEnterWorld(int64 CharacterId);
	bool SendReturnToCharacterSelect();
	bool SendMoveInput(uint32 Seq, int32 Forward, int32 Strafe, int32 Turn, double YawRad, bool bRun);
	bool SendTargetSelect(TOptional<int64> TargetId);
	bool SendAbilityUse(const FString& AbilityId, TOptional<int64> TargetId);
	bool SendLootPickup(int64 LootId);
	bool SendItemEquip(int32 BagSlot);
	bool SendItemUnequip(const FString& EquipSlot);
	bool SendItemUse(int32 BagSlot);
	bool SendItemDrop(int32 BagSlot);
	bool SendQuestAccept(int64 NpcEntityId, const FString& QuestId);
	bool SendQuestAbandon(const FString& QuestId);
	bool SendQuestTurnIn(int64 NpcEntityId, const FString& QuestId);
	bool SendVendorCatalogRequest(int64 NpcEntityId);
	bool SendVendorBuy(int64 NpcEntityId, const FString& ItemId, int32 Quantity);
	bool SendVendorSell(int64 NpcEntityId, int32 BagSlot, int32 Quantity);
	/** Explicitly resend the most recent unresolved vendor request with its original request_id. */
	bool ResendPendingVendorRequest();
	bool SendPortalUse(const FString& PortalId);
	bool SendZoneTransferReady(uint64 TransferEpoch);
	bool SendWorldObjectInteract(int64 ObjectId);
	bool SendEmoteSit();
	bool SendPartyInvite(const FString& TargetName);
	bool SendPartyInviteResponse(int64 InviteId, bool bAccept);
	bool SendPartyLeave();
	bool SendPartyKick(int64 TargetCharacterId);
	// --- Canonical C -> S v0.9 Guilds, Whispers, Friends & Crafting senders (ADR-0019) ---
	bool SendWhisper(const FString& TargetName, const FString& Message);
	bool SendFriendAdd(const FString& TargetName);
	bool SendFriendRemove(const FString& TargetName);
	bool SendFriendListRequest();
	bool SendGuildCreate(const FString& Name);
	bool SendGuildInvite(const FString& TargetName);
	bool SendGuildInviteResponse(int64 GuildId, bool bAccept);
	bool SendGuildLeave();
	bool SendGuildKick(const FString& TargetName);
	bool SendGuildPromote(const FString& TargetName, const FString& Rank);
	bool SendGuildSetMotd(const FString& Motd);
	bool SendGuildDisband();
	bool SendCraftRequest(int64 StationObjectId, const FString& RecipeId);
	// --- Canonical C -> S v12 Direct Trade & Mail senders (ADR-0023 §7) ---
	bool SendTradeRequest(int64 TargetEntityId);
	bool SendTradeRespond(int64 TradeId, bool bAccept);
	bool SendTradeSetOffer(int64 TradeId, const TArray<FAethervaleEconomyItemEntry>& Items, int32 Gold);
	bool SendTradeConfirm(int64 TradeId, int64 Revision);
	bool SendTradeCancel(int64 TradeId);
	bool SendMailList(int32 Page);
	bool SendMailRead(int64 MailId);
	bool SendMailSend(const FString& RecipientName, const FString& Subject, const FString& Body, const TArray<FAethervaleEconomyItemEntry>& Items, int32 Gold);
	bool SendMailClaim(int64 MailId);
	bool SendMailReturn(int64 MailId);
	bool SendMailDelete(int64 MailId);
	bool SendMailBlock(const FString& CharacterName);
	bool SendMailUnblock(const FString& CharacterName);
	bool SendChatSend(const FString& Text, const FString& Channel = TEXT("zone"));
	bool SendPing();

	/** Public so UE Automation tests can drive S->C JSON decoding without a live socket. */
	bool ProcessServerPayload(const FString& JsonPayload);

	/** Abandons the current enter-world attempt and any scheduled character_saving retry. */
	void CancelCharacterEnterRetry();
	bool HasPendingCharacterEnterRetry() const { return EnterRetry.IsPending(); }
	double GetCharacterEnterRetryRemainingMs() const { return EnterRetry.RemainingMs(); }
	int32 GetCharacterEnterRetryCount() const { return EnterRetry.RetryCount(); }
	/** Whether an enter-world attempt still holds a character that could be retried. */
	bool HasEnterWorldCharacter() const { return EnterRetry.Character().has_value(); }

	// --- Delegates ---
	FAethervaleSimpleNetEvent OnConnected;
	FAethervaleStringNetEvent OnDisconnected;
	FAethervaleWelcomeEvent OnWelcome;
	FAethervaleAuthOkEvent OnAuthOk;
	FAethervaleStringNetEvent OnAuthError;
	FAethervaleCharListEvent OnCharacterList;
	FAethervaleEnterWorldEvent OnEnterWorldOk;
	FAethervaleSnapshotEvent OnWorldSnapshot;
	FAethervaleEntitySpawnEvent OnEntitySpawn;
	FAethervaleEntityDespawnEvent OnEntityDespawn;
	FAethervaleChatEvent OnChatMessage;
	FAethervaleNpcVoiceEvent OnNpcVoice;
	FAethervalePongEvent OnPong;
	FAethervaleStringNetEvent OnServerError;
	/** Non-error enter-world progress. An empty string clears a previous retry status. */
	FAethervaleStringNetEvent OnEnterWorldStatus;
	FAethervaleAbilityCooldownEvent OnAbilityCooldown;
	FAethervaleCombatEventDelegate OnCombatEvent;
	FAethervaleProgressionEvent OnProgressionUpdate;
	FAethervaleInventorySyncEvent OnInventorySync;
	FAethervaleLootSpawnEvent OnLootSpawn;
	FAethervaleEquipmentUpdateEvent OnEquipmentUpdate;
	FAethervaleLootDespawnEvent OnLootDespawn;
	FAethervaleQuestSyncEvent OnQuestSync;
	FAethervaleVendorCatalogEvent OnVendorCatalog;
	/** Machine-readable Error code (and sold_out restock_seconds), broadcast before OnServerError. */
	FAethervaleServerErrorCodeEvent OnServerErrorCode;
	FAethervaleZoneTransferEvent OnZoneTransfer;
	FAethervaleWorldTimeSyncEvent OnWorldTimeSync;
	FAethervaleWorldObjectSyncEvent OnWorldObjectSync;
	FAethervaleWorldObjectUpdateEvent OnWorldObjectUpdate;
	FAethervalePartyInviteReceivedEvent OnPartyInviteReceived;
	FAethervalePartySyncEvent OnPartySync;
	FAethervaleWhisperReceivedEvent OnWhisperReceived;
	FAethervaleFriendListSyncEvent OnFriendListSync;
	FAethervaleGuildInviteReceivedEvent OnGuildInviteReceived;
	FAethervaleGuildSyncEvent OnGuildSync;
	FAethervaleCraftRecipesSyncEvent OnCraftRecipesSync;
	FAethervaleCraftResultEvent OnCraftResult;
	FAethervaleEconomyResultEvent OnEconomyResult;
	FAethervaleServerRequestErrorEvent OnServerRequestError;
	FAethervaleTradeInvitedEvent OnTradeInvited;
	FAethervaleTradeStateEvent OnTradeState;
	FAethervaleTradeClosedEvent OnTradeClosed;
	FAethervaleMailPageEvent OnMailPage;
	FAethervaleMailDetailEvent OnMailDetail;
	FAethervaleMailNoticeEvent OnMailNotice;
	FAethervaleMailBlockListEvent OnMailBlockList;

	double GetLastRttMs() const { return LastRttMs; }
	uint64 GetCurrentZoneEpoch() const { return CurrentZoneEpoch; }
	int64 GetLocalEntityId() const { return LocalEntityId; }
	uint64 GetProtocolWarningCount() const { return ProtocolWarningCount; }
	uint64 GetStaleEpochDropCount() const { return StaleEpochDropCount; }
	const FString& GetLastVendorRequestId() const { return LastVendorRequestId; }
	const FString& GetLastEconomyRequestId() const { return LastEconomyRequestId; }
	const aethervale::FEconomyRequestTracker& GetEconomyRequestTracker() const { return EconomyRequestTracker; }
	const aethervale::FVendorRequestTracker& GetVendorRequestTracker() const { return VendorRequestTracker; }
	void MarkVendorRequestRetryable();
	size_t GetPendingInventoryActionCount() const { return InventoryActionTracker.Size(); }
	size_t GetPendingInventoryRetryCount() const { return InventoryActionTracker.WaitingCount(); }
	double GetInventoryRetryRemainingMs() const { return InventoryActionTracker.NextRetryRemainingMs(); }
	const TArray<FAethervaleCraftRecipe>& GetCachedCraftRecipes() const { return CachedCraftRecipes; }

private:
	bool SendJsonPayload(const std::string& JsonPayload);
	bool SendInventoryAction(aethervale::FInventoryAction Action);
	void ClearInventoryActions();
	void ReadInventorySlot(const aethervale::FInventoryAction& Action, std::string& OutItem, int32& OutQuantity) const;
	bool SendVendorRequest(const aethervale::FVendorRequestKey& Key);
	bool IsConnectionAliveForEnterRetry() const;
	static FAethervaleEntityState ParseEntityJson(const TSharedPtr<class FJsonObject>& Obj);
	static TArray<FAethervaleCharacterSummary> ParseCharacterListJson(const TSharedPtr<class FJsonObject>& Obj);
	static FAethervaleWorldObjectEntry ParseWorldObjectJson(const TSharedPtr<class FJsonObject>& Obj);

	FSocket* Socket = nullptr;
	bool bConnected = false;
	std::vector<uint8_t> RecvBuffer;

	float PingAccumulatorSec = 0.0f;
	uint64 PingNonce = 0;
	double LastRttMs = 0.0;
	TArray<FAethervaleCraftRecipe> CachedCraftRecipes;
	aethervale::FCharacterEnterRetry EnterRetry;
	uint64 EnterRetryScheduleSeq = 0;
	uint64 CurrentZoneEpoch = 0;
	int64 LocalEntityId = 0;
	uint64 ProtocolWarningCount = 0;
	uint64 StaleEpochDropCount = 0;
	aethervale::FVendorRequestTracker VendorRequestTracker;
	FString LastVendorRequestId;
	aethervale::FInventoryActionTracker InventoryActionTracker;
	enum class EInventorySyncOrigin : uint8 { None, Economy, LevelUp, Craft, PartialLoot };
	EInventorySyncOrigin InventorySyncOrigin = EInventorySyncOrigin::None;
	TSet<int64> HarvestNodeIds;
	FAethervaleInventoryData LastInventory;
	bool bHasInventory = false;
	TOptional<FAethervaleCraftResult> DeferredCraftFailure;
	uint64 InventoryGeneration = 0;
	aethervale::FEconomyRequestTracker EconomyRequestTracker;
	FString LastEconomyRequestId;
};
