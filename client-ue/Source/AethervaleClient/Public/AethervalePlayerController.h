#pragma once

#include <vector>

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "AethervaleClientTypes.h"
#include "AethervaleCharacterRigComponent.h"
#include "CombatState.h"
#include "GraphicsPresets.h"
#include "HeightmapSampler.h"
#include "NpcInteraction.h"
#include "AethervaleZoneTransferGate.h"
#include "AethervalePlayerController.generated.h"

class AAethervaleLootActor;
class AAethervaleZonePropsActor;
class AAethervaleWorldObjectActor;
class AAethervaleRemoteCharacter;
class SAethervaleCharSelectWidget;
class SAethervaleLoginWidget;
class SAethervaleZoneChatWidget;
class SWidget;
class SAethervaleFpsOverlay;
class UAethervaleNetSubsystem;
class UAethervaleLyraClient;
struct FAethervaleTownPortal;

/**
 * Drives the Aethervale client flow (Login -> CharacterSelect -> InWorld),
 * polls UAethervaleNetSubsystem, spawns/updates remote entities & loot drops,
 * handles combat/hotbar/inventory hotkeys, and hosts Slate UI.
 */
/** Kind of usable thing that can be the current target (M19.1). */
enum class EAethervaleFocusKind : uint8
{
	None,
	Npc,
	WorldObject,
	Loot,
	Portal,
};

/** Result of the client-side /sit check, mirroring the server's EmoteSit (#264). */
enum class EAethervaleEmoteSitCheck : uint8
{
	Seat,
	Ground,
	Blocked,
	StandUp
};

UCLASS()
class AETHERVALECLIENT_API AAethervalePlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AAethervalePlayerController();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void PlayerTick(float DeltaTime) override;

	/** True while the zone chat input box has keyboard focus. */
	bool IsChatInputFocused() const;
	/** Rejects an invalid port before any connection attempt, showing the error on Widget when given. */
	static bool ValidateLoginPort(int32 Port, SAethervaleLoginWidget* Widget);
	/** True when the player is more than 4.5 m from the crafting station on the wire X/Z plane (Y-up meters). */
	static bool ShouldAutoCloseCrafting(const FVector& StationWirePos, const FVector& PlayerWirePos);
	static FString FormatHudStatus(int32 InZoneId, double RttMs, const FVector& WirePos);
	/** Parses /w, /whisper, /r, /g, /guild social chat commands (ADR-0019 Phase 18B). */
	static bool ParseSocialChatCommand(
		const FString& Input,
		const FString& InLastWhisperSender,
		FString& OutKind,
		FString& OutTarget,
		FString& OutMessage);

	/** Logs out and disconnects the given connection; the server saves and despawns the character. */
	static void DisconnectForLogout(UAethervaleNetSubsystem* Net);

private:
#if WITH_DEV_AUTOMATION_TESTS
	friend class FAethervaleSelectedInteractionPromptTest;
	friend struct FAethervaleVendorCatalogTestFixture;
	friend struct FAethervaleKingsmarketInteractionTestAccess;
	friend struct FAethervaleLosParityTestAccess;
#endif
	/** Prompt for the current target only; empty when nothing usable is targeted. */
	FString BuildCurrentInteractionPrompt() const;

	void BindNetEvents(UAethervaleNetSubsystem* Net);
	void ShowPhaseWidget(EAethervaleClientPhase NewPhase);
	void ClearActiveWidget();
	void ClearRemoteEntities();
	void ClearLootActors();
	void ClearWorldObjectActors();
	void TryLoadHeightmap();
	void TryLoadHeightmapForZone(int32 ZoneId);
	void ApplyZoneSwap(int32 NewZoneId, const FString& ZoneName);
	bool IsNearActivePortal(FString* OutPortalId = nullptr, FString* OutDestName = nullptr) const;
	void PollInWorldHotkeys();
	void RefreshInWorldHud();
	int64 FindNearestLootDropId(double MaxRangeMeters) const;
	AAethervaleWorldObjectActor* FindNearestWorldObject() const;
	void HandleInteractWorldObject();
	/** Planar wire distance (meters) from the local player to Npc; a large value if either is missing. */
	double DistanceToNpcMeters(const AAethervaleRemoteCharacter* Npc) const;
	/** Entity under the mouse cursor using the same ray pick as left-click targeting, or 0. */
	/**
	 * Nearest entity or world object under the cursor along the left-click targeting ray.
	 * Sets OutEntityId or OutObjectId (0 when none). Returns false when nothing is under the cursor.
	 */
	bool PickUnderCursor(int64& OutEntityId, int64& OutObjectId, int64* OutLootId = nullptr, bool* bOutPortal = nullptr, int32* OutPortalIndex = nullptr) const;
	/** Left-click landed on a world object: make it the current target (clears any entity target). */
	void SelectWorldObjectTarget(int64 ObjectId);
	void ClearWorldObjectTarget();
	/** Nearest usable friendly NPC or world object within MaxRangeMeters (planar X/Z). */
	bool FindNearestUsableWithin(double MaxRangeMeters, EAethervaleFocusKind& OutKind, int64& OutId) const;
	/**
	 * Line of sight for vendor, auctioneer, mailbox and NPC-talk interactions (#240): clear 2D segment
	 * from the local player to the wire position against the shared wall and building colliders.
	 */
	bool HasInteractionLineOfSight(double TargetWireX, double TargetWireZ) const;
	bool HasInteractionLineOfSight(double TargetWireX, double TargetWireZ, int64 IgnoreObjectId) const;
	bool HasWorldObjectLineOfSight(const AAethervaleWorldObjectActor* Obj) const;
	static bool WorldObjectNeedsLineOfSight(const FString& Kind);
	/** Player to each unoccupied seat within 2.5 m; reports the nearest seat with line of sight. */
	EAethervaleEmoteSitCheck CheckEmoteSit(int64* OutSeatId = nullptr) const;
	/** Focuses the nearest usable thing within 5 m (NPC, world object, loot drop or portal). Never interacts. */
	void FocusNearestUsable();
	AAethervaleLootActor* GetTargetedLoot() const;
	void SelectLootTarget(int64 LootId);
	void ClearLootTarget();
	void SelectPortalTarget(int32 PortalIndex = 0);
	void ClearPortalTarget();
	AAethervaleZonePropsActor* FindZoneProps() const;
	double DistanceToLootMeters(const AAethervaleLootActor* Loot) const;
	double DistanceToPortalMeters() const;
	void InteractTargetedLoot();
	void InteractTargetedPortal();
	AAethervaleWorldObjectActor* GetTargetedWorldObject() const;
	/** Planar wire distance (meters, X/Z ground plane) from the local player to a world object. */
	double DistanceToWorldObjectMeters(const AAethervaleWorldObjectActor* Obj) const;
	/** Interacts with one specific world object (same request and side effects as F on the nearest one). */
	void InteractWorldObject(AAethervaleWorldObjectActor* TargetObj);
	/** Right-click / targeted-E decision for a world object: interact, or show "too far away". */
	void ApplyWorldObjectInteractDecision(AAethervaleWorldObjectActor* Obj, aethervale::interaction::EInteractDecision Decision);
	/** Right-click released without dragging: targets and interacts with a friendly NPC under the cursor. */
	void HandleRightClickInteract();
	/** Opens the NPC dialog / requests the vendor catalog, or shows the "too far away" error. */
	void ApplyNpcInteractDecision(AAethervaleRemoteCharacter* Npc, aethervale::interaction::EInteractDecision Decision);
	void RefreshFriendlyNpcQuestMarkers();
	FString ResolveEntityDisplayName(int64 EntityId) const;

	// --- UI & Hotkey actions ---
	void HandleLoginSubmit(const FString& Host, int32 Port, const FString& Email, const FString& Password, bool bRegister);
	void HandleCreateCharacter(const FString& Name, const FString& ClassId, int32 PrimaryColor, int32 AccentColor);
	void HandleEnterWorldRequest(int64 CharacterId);
	void HandleDeleteCharacter(int64 CharacterId);
	void HandleLogout();
	void HandleReturnToCharSelect();
	void HandleQuitGame();
	void HandleLoginQuitGame();
	void HandleChatSubmit(const FString& Text);
	void HandleMouseSensitivityChanged(float NewScale);
	void HandleGraphicsCommand(const FString& Command);
	void AttachSettings();
	void SyncFpsOverlay();
	void ReportFrameCapture();
	void SelectTargetById(int64 NewTargetId);
	void HandleClickTarget();
	void HandleCycleTarget();
	void HandleClearTarget();
	void HandleUseAbilitySlot(int32 SlotIndex);
	void HandleLootNearby();
	void HandleItemEquip(int32 BagSlot);
	void HandleItemUnequip(const FString& EquipSlot);
	void HandleItemUse(int32 BagSlot);
	void HandleItemDrop(int32 BagSlot);
	void HandleQuestAccept(int64 NpcEntityId, const FString& QuestId);
	void HandleQuestAbandon(const FString& QuestId);
	void HandleQuestTurnIn(int64 NpcEntityId, const FString& QuestId);
	void HandleVendorBuy(int64 NpcEntityId, const FString& ItemId, int32 Quantity);
	void HandleVendorSell(int64 NpcEntityId, int32 BagSlot, int32 Quantity);

	// --- Net callbacks ---
	void OnNetWelcome(int32 ProtocolVersion, const FString& ServerVersion);
	void OnNetAuthOk(int64 AccountId, const FString& Email);
	void OnNetAuthError(const FString& Message);
	void OnNetDisconnected(const FString& Reason);
	void OnNetCharacterList(const TArray<FAethervaleCharacterSummary>& Characters);
	void OnNetEnterWorldOk(int64 EntityId, const FAethervaleEntityState& SelfState);
	void OnNetWorldSnapshot(const FAethervaleWorldSnapshotData& Snapshot);
	void OnNetEntitySpawn(const FAethervaleEntityState& EntityState);
	void OnNetEntityDespawn(int64 EntityId);
	void OnNetChatMessage(const FAethervaleChatEntry& Entry);
	// Side quest 21C (ADR-0021): Ranger Lyra client
	void OnNetNpcVoice(const FString& JsonPayload);
	UAethervaleLyraClient* GetLyraClient();
	void TickLyra(float DeltaSeconds);
	AAethervaleRemoteCharacter* FindLyra() const;
	void OnNetServerError(const FString& Message);
	void OnNetEnterWorldStatus(const FString& Status);
	void OnNetAbilityCooldown(const FAethervaleAbilityCooldownData& Cooldown);
	void OnNetCombatEvent(const FAethervaleCombatEventData& Event);
	void OnNetProgressionUpdate(const FAethervaleProgressionData& Progression);
	void OnNetInventorySync(const FAethervaleInventoryData& Inventory);
	void OnNetEquipmentUpdate(const FAethervaleEquipmentUpdateData& Update);
	void OnNetLootSpawn(const FAethervaleLootDropData& Drop);
	void OnNetLootDespawn(int64 LootId, const FString& Reason);
	void OnNetQuestSync(const TArray<FAethervaleQuestEntry>& Quests);
	void OnNetVendorCatalog(const FAethervaleVendorCatalogData& Catalog);
	void OnNetServerErrorCode(const FString& Code, int32 RestockSeconds);
	void TickVendorWindow(float DeltaSeconds);
	void OnNetZoneTransfer(const FAethervaleZoneTransferData& Data);
	void OnNetEconomyResult(const FAethervaleEconomyResultData& Result);
	void OnNetServerRequestError(const FString& Code, const FString& RequestId);
	void OnNetTradeInvited(const FAethervaleTradeInvitedData& Invite);
	void OnNetTradeState(const FAethervaleTradeStateData& InState);
	void OnNetTradeClosed(const FAethervaleTradeClosedData& InClosed);
	void OnNetMailPage(const FAethervaleMailPageData& PageData);
	void OnNetMailDetail(const FAethervaleMailDetailData& Detail);
	void OnNetMailNotice(const FAethervaleMailNoticeData& Notice);
	void OnNetMailBlockList(const FAethervaleMailBlockListData& BlockList);
	void OnNetAuctionPage(const FAethervaleAuctionPageData& PageData);
	void OnNetAuctionUpdated(const FAethervaleAuctionUpdatedData& Updated);
	void OnNetWorldTimeSync(const FAethervaleWorldTimeSyncData& Data);
	void OnNetWorldObjectSync(const FAethervaleWorldObjectSyncData& Data);
	void OnNetWorldObjectUpdate(const FAethervaleWorldObjectEntry& Entry);
	void OnNetPartyInviteReceived(const FAethervalePartyInviteData& Invite);
	void OnNetPartySync(const FAethervalePartySyncData& Party);
	void OnNetWhisperReceived(const FAethervaleWhisperMessage& Whisper);
	void OnNetFriendListSync(const TArray<FAethervaleFriendEntry>& Friends);
	void OnNetGuildInviteReceived(const FAethervaleGuildInvite& Invite);
	void OnNetGuildSync(const FAethervaleGuildInfo& Guild);
	void OnNetCraftRecipesSync(const TArray<FAethervaleCraftRecipe>& Recipes);
	void OnNetCraftResult(const FAethervaleCraftResult& Result);
	void HandlePartyMemberClicked(int64 EntityId);
	void HandlePartyKickClicked(int64 CharacterId);
	void HandlePartyLeaveClicked();
	void HandlePartyInviteResponded(int64 InviteId, bool bAccept);
	void HandleInviteTargetClicked(const FString& TargetName);
	void HandleFriendAdd(const FString& TargetName);
	void HandleFriendRemove(const FString& TargetName);
	void HandleGuildCreate(const FString& GuildName);
	void HandleGuildInvite(const FString& TargetName);
	void HandleGuildInviteResponded(int64 GuildId, bool bAccept);
	void HandleGuildKick(const FString& TargetName);
	void HandleGuildPromote(const FString& TargetName, const FString& Rank);
	void HandleGuildSetMotd(const FString& Motd);
	void HandleGuildLeave();
	void HandleGuildDisband();
	void HandleCraftRequested(int64 StationObjectId, const FString& RecipeId);
	void HandleTradeInviteResponded(int64 TradeId, bool bAccept);
	void HandleTradeSetOffer(int64 TradeId, const TArray<FAethervaleEconomyItemEntry>& Items, int32 Gold);
	void HandleTradeConfirm(int64 TradeId, int64 Revision);
	void HandleTradeCancel(int64 TradeId);
	void HandleMailRequestPage(int32 Page);
	void HandleMailRead(int64 MailId);
	void HandleMailClaim(int64 MailId);
	void HandleMailReturn(int64 MailId);
	void HandleMailDelete(int64 MailId);
	void HandleMailSend(const FString& Recipient, const FString& Subject, const FString& Body, const TArray<FAethervaleEconomyItemEntry>& Items, int32 Gold);
	void HandleMailBlock(const FString& CharacterName);
	void HandleMailUnblock(const FString& CharacterName);
	void HandleAuctionSearch(const FString& Text, const FString& Kind, bool bMine, int32 Page);
	void HandleAuctionCreate(const FString& ItemId, int32 Quantity, int32 StartBid, bool bHasBuyout, int32 Buyout, int32 DurationHours);
	void HandleAuctionBid(int64 AuctionId, int32 Amount, int64 ExpectedVersion);
	void HandleAuctionBuyout(int64 AuctionId, int64 ExpectedVersion);
	void HandleAuctionCancelListing(int64 AuctionId, int64 ExpectedVersion);
	void HandleAuctionClose();
	/** Opens the Auction House for Aldous Goldquill and asks for the first page (interaction only). */
	void OpenAuctionHouseFor(AAethervaleRemoteCharacter* Npc);

	void UpsertRemoteEntity(const FAethervaleEntityState& State, double NowSeconds);

	// Phase 12C (ADR-0013 §3.2, §3.4)
	void PlayEmoteOnEntity(int64 EntityId, EAethervaleEmote Emote);
#if WITH_DEV_AUTOMATION_TESTS
	friend class FAethervaleNpcTalkFacingM191Test;
#endif
#if WITH_DEV_AUTOMATION_TESTS
	friend struct FAethervaleTalkPlanarDistanceTestAccess;
	friend struct FAethervaleCharacterSavingRetryTestAccess;
#endif
	void BeginNpcInteraction(AAethervaleRemoteCharacter* Npc);
	void EndNpcInteraction();
	void UpdateNpcInteraction();
	/** Shared interaction, dialog-closing and facing check; network callbacks do not advance time. */
	void UpdateNpcInteractionState(bool bAdvanceTime);
	/** M19.1 item 5: talking loop and /talk facing for friendly NPCs engaged with the local player. */
	void UpdateNpcTalkGestures();
	/** Vendor whose stock refresh reply is still outstanding. */
	int64 PendingVendorRefreshNpcId = 0;
	/** Last NPC asked for a catalog, so an invalid_target reply can be explained. */
	int64 PendingVendorCatalogNpcId = 0;

	EAethervaleClientPhase CurrentPhase = EAethervaleClientPhase::Login;
	FVector LastAudioSamplePos = FVector::ZeroVector;
	bool bHasLastAudioSamplePos = false;
	int32 ActiveZoneId = 1;
	FAethervaleZoneTransferGate ZoneTransferGate;
	/** Set when the connection drops while in the world; the next EnterWorldOk is then a reconnect. */
	bool bReconnectPending = false;
	/** True once the current connection has entered the world (used to classify disconnects). */
	bool bEnteredWorldThisConnection = false;
	int64 LocalEntityId = 0;
	int64 InteractingNpcId = 0;
	bool bInteractionDialogSeen = false;
	float InteractionElapsedSec = 0.0f;
	int64 PendingLootPickupId = 0;
	bool bHasCachedInventory = false;
	FAethervaleInventoryData CachedInventory;
	int64 CurrentServerTick = 0;
	int64 CurrentTargetId = 0;
	FVector2D LmbPressScreenPos = FVector2D::ZeroVector;
	bool bLmbTrackingClick = false;
	FVector2D RmbPressScreenPos = FVector2D::ZeroVector;
	bool bRmbTrackingClick = false;
	/** World object selected as the current target by left- or right-click (0 = none). Mutually exclusive with CurrentTargetId. */
	int64 TargetedWorldObjectId = 0;
	/** Loot drop selected as the current target (0 = none). */
	int64 TargetedLootId = 0;
	/** True while the zone's Runestone Portal is the current target. */
	bool bPortalTargeted = false;
	/** Index into FAethervaleKingsmarket::GetZonePortals(ActiveZoneId) of the targeted portal. */
	int32 TargetedPortalIndex = 0;
	const FAethervaleTownPortal& GetSelectedPortal() const;
	FAethervaleEntityState LocalSelfState;
	TArray<FAethervaleQuestEntry> CachedQuests;
	FAethervalePartySyncData CachedPartyState;
	TArray<FAethervaleFriendEntry> CachedFriends;
	FAethervaleGuildInfo CachedGuild;
	TArray<FAethervaleCraftRecipe> CachedCraftRecipes;
	FString LastWhisperSender;

	/** Last submitted connection details, restored into the login widget when it is rebuilt (never the password). */
	FString LastLoginHost = TEXT("127.0.0.1");
	int32 LastLoginPort = 7777;
	FString LastLoginEmail;
	/** Set when the server sent an auth/hello/server error on the login screen; cleared on the next submit. */
	bool bLoginErrorShown = false;

	FString PendingAuthEmail;
	FString PendingAuthPassword;
	bool bPendingRegister = false;

	aethervale::FHeightmapSampler HeightmapSampler;
	aethervale::FCooldownTracker CooldownTracker;
	std::vector<aethervale::FAbilitySpec> ClassAbilities;

	TMap<int64, TWeakObjectPtr<AAethervaleRemoteCharacter>> RemoteEntities;
	TMap<int64, TWeakObjectPtr<AAethervaleLootActor>> LootActors;
	TMap<int64, TWeakObjectPtr<AAethervaleWorldObjectActor>> WorldObjectActors;

	TSharedPtr<SWidget> ActiveViewportWidget;
	TSharedPtr<SAethervaleFpsOverlay> FpsOverlay;
	TSet<int32> PsoWarmedZones;
	aethervale::gfx::FFrameCapture FrameCapture;
	TSharedPtr<SAethervaleLoginWidget> LoginWidget;
	TSharedPtr<SAethervaleCharSelectWidget> CharSelectWidget;
#if WITH_DEV_AUTOMATION_TESTS
	/** Loopback tests have no initialized game instance to provide the network subsystem. */
	TWeakObjectPtr<UAethervaleNetSubsystem> EnterRetryTestNet;
#endif
	UAethervaleNetSubsystem* GetEnterRetryNet() const;
	TSharedPtr<SAethervaleZoneChatWidget> ZoneChatWidget;

	UPROPERTY(Transient)
	TObjectPtr<UAethervaleLyraClient> LyraClient;
};
