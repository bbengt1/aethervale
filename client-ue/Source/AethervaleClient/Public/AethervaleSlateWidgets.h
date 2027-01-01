#pragma once

#include "CoreMinimal.h"
#include "InputCoreTypes.h"
#include "UI/AethervalePerfWidgets.h"
#include "Widgets/SCompoundWidget.h"
#include "AethervaleClientTypes.h"
#include "UI/AethervaleTradeWidget.h"
#include "UI/AethervaleMailWidget.h"
#include "UI/AethervaleAuctionWidget.h"
#include "AethervaleLoginStore.h"
#include "Types/SlateEnums.h"
#include "UI/AethervaleActionBar.h"
#include "UI/AethervaleMinimap.h"

class SBorder;
class SEditableTextBox;
class SProgressBar;
class SButton;
class SHorizontalBox;
class SScrollBox;
class SSlider;
class STextBlock;
class SVerticalBox;
class SAethervaleCastBar;
class SAethervaleDraggableFrame;
class SAethervaleUnitFrame;
class SAethervalePartyFrame;
class SAethervalePartyInviteModal;
class SAethervaleSocialWidget;
class SAethervaleGuildInviteModal;
class SAethervaleCraftingWidget;
class SAethervaleVendorWidget;
class SAethervaleMinimap;
class SAethervaleWorldMap;
class SAethervaleZoneBanner;
class SAethervaleQuestTracker;
class SAethervaleCharacterSheet;
class SAethervaleBagGrid;
class SAethervaleChatPanel;
class SAethervaleSettingsWidget;

DECLARE_DELEGATE_FourParams(FAethervaleLoginSubmit, const FString& /*Host*/, int32 /*Port*/, const FString& /*Email*/, const FString& /*Password*/);
DECLARE_DELEGATE_FourParams(FAethervaleCharCreateSubmit, const FString& /*Name*/, const FString& /*ClassId*/, int32 /*PrimaryColor*/, int32 /*AccentColor*/);
DECLARE_DELEGATE_OneParam(FAethervaleCharIdAction, int64 /*CharacterId*/);
DECLARE_DELEGATE_OneParam(FAethervaleChatSubmit, const FString& /*Text*/);
DECLARE_DELEGATE_OneParam(FAethervaleIntAction, int32 /*IndexOrSlot*/);
DECLARE_DELEGATE_OneParam(FAethervaleStringAction, const FString& /*SlotOrId*/);
DECLARE_DELEGATE_TwoParams(FAethervaleQuestNpcAction, int64 /*NpcEntityId*/, const FString& /*QuestId*/);
DECLARE_DELEGATE_ThreeParams(FAethervaleVendorBuyAction, int64 /*NpcEntityId*/, const FString& /*ItemId*/, int32 /*Quantity*/);
DECLARE_DELEGATE_ThreeParams(FAethervaleVendorSellAction, int64 /*NpcEntityId*/, int32 /*BagSlot*/, int32 /*Quantity*/);
DECLARE_DELEGATE_OneParam(FAethervaleFloatAction, float /*Value*/);
DECLARE_DELEGATE_OneParam(FAethervaleInt64Action, int64 /*Id*/);
DECLARE_DELEGATE_TwoParams(FAethervaleInviteResponseAction, int64 /*InviteId*/, bool /*bAccept*/);
DECLARE_DELEGATE_TwoParams(FAethervaleStringPairAction, const FString& /*First*/, const FString& /*Second*/);
DECLARE_DELEGATE_TwoParams(FAethervaleCraftSubmitAction, int64 /*StationObjectId*/, const FString& /*RecipeId*/);
DECLARE_DELEGATE(FAethervaleSimpleAction);

class AETHERVALECLIENT_API SAethervaleLoginWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleLoginWidget)
		: _InitialHost(TEXT("127.0.0.1"))
		, _InitialPort(7777)
	{}
		SLATE_EVENT(FAethervaleLoginSubmit, OnLoginSubmitted)
		SLATE_EVENT(FAethervaleLoginSubmit, OnRegisterSubmitted)
		SLATE_EVENT(FAethervaleSimpleAction, OnQuitGame)
		/** Pre-filled connection details (e.g. restored after a disconnect). Password is never pre-filled. */
		SLATE_ARGUMENT(FString, InitialHost)
		SLATE_ARGUMENT(int32, InitialPort)
		SLATE_ARGUMENT(FString, InitialEmail)
		/** Optional store for saved servers; the saved-server controls are hidden without one. */
		SLATE_ARGUMENT(TSharedPtr<FAethervaleLoginStore>, LoginStore)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void SetStatusText(const FString& Status);
	FString GetStatusText() const;

	virtual FReply OnPreviewKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;

	/** Enter in any login field submits login (never Register). */
	void HandleFieldCommitted(const FText& Text, ETextCommit::Type CommitType);
	/** Index of the field Tab moves to: Host(0) -> Port(1) -> Email(2) -> Password(3). */
	static int32 NextTabIndex(int32 Current, bool bBackward);

	void SetFields(const FString& Host, int32 Port, const FString& Email, const FString& Password);
	FString GetHostText() const;
	FString GetPortText() const;
	FString GetEmailText() const;
	FString GetPasswordText() const;
	void SetServerNameText(const FString& Name);
	void SetPortText(const FString& Text);
	void Submit(bool bRegister) { HandleSubmit(bRegister); }
	/** Login screen: there is no character to save, so quitting needs no confirmation. */
	void PressQuitGame() { OnQuitGame.ExecuteIfBound(); }

	bool SaveCurrentServer();
	bool SelectSavedServer(int32 Index);
	bool DeleteSelectedServer();
	int32 GetSelectedServer() const { return SelectedServer; }

private:
	FReply HandleSubmit(bool bRegister);
	TSharedRef<SWidget> BuildSavedServersPanel();
	void RebuildServerList();

	TSharedPtr<FAethervaleLoginStore> LoginStore;
	TSharedPtr<SEditableTextBox> ServerNameBox;
	TSharedPtr<SVerticalBox> ServerListBox;
	int32 SelectedServer = INDEX_NONE;
	bool bServerListOpen = false;

	FAethervaleLoginSubmit OnLoginSubmitted;
	FAethervaleLoginSubmit OnRegisterSubmitted;
	FAethervaleSimpleAction OnQuitGame;
	TSharedPtr<SButton> QuitGameButton;

	TSharedPtr<SEditableTextBox> HostBox;
	TSharedPtr<SEditableTextBox> PortBox;
	TSharedPtr<SEditableTextBox> EmailBox;
	TSharedPtr<SEditableTextBox> PasswordBox;
	TSharedPtr<STextBlock> StatusBlock;
};

class AETHERVALECLIENT_API SAethervaleCharSelectWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleCharSelectWidget) {}
		SLATE_EVENT(FAethervaleCharIdAction, OnEnterWorld)
		SLATE_EVENT(FAethervaleCharIdAction, OnDeleteCharacter)
		SLATE_EVENT(FAethervaleCharCreateSubmit, OnCreateCharacter)
		SLATE_EVENT(FAethervaleSimpleAction, OnLogout)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void SetCharacters(const TArray<FAethervaleCharacterSummary>& Characters);
	void SetStatusText(const FString& Status);
	FString GetStatusText() const;

private:
	void RebuildCharacterRows();
	FReply HandleCreateClicked();

	FAethervaleCharIdAction OnEnterWorld;
	FAethervaleCharIdAction OnDeleteCharacter;
	FAethervaleCharCreateSubmit OnCreateCharacter;
	FAethervaleSimpleAction OnLogout;

	TArray<FAethervaleCharacterSummary> CachedCharacters;
	FString SelectedClassId = TEXT("warrior");
	int32 SelectedPalette = 0;

	TSharedPtr<SVerticalBox> CharacterListBox;
	TSharedPtr<SEditableTextBox> NewCharNameBox;
	TSharedPtr<STextBlock> SelectionSummaryBlock;
	TSharedPtr<STextBlock> StatusBlock;
};

class AETHERVALECLIENT_API SAethervaleZoneChatWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleZoneChatWidget) {}
		SLATE_EVENT(FAethervaleChatSubmit, OnChatSubmitted)
		SLATE_EVENT(FAethervaleSimpleAction, OnReturnToCharSelect)
		SLATE_EVENT(FAethervaleIntAction, OnAbilitySlotClicked)
		SLATE_EVENT(FAethervaleSimpleAction, OnClearTargetClicked)
		SLATE_EVENT(FAethervaleSimpleAction, OnLootNearbyClicked)
		SLATE_EVENT(FAethervaleIntAction, OnItemEquipClicked)
		SLATE_EVENT(FAethervaleStringAction, OnItemUnequipClicked)
		SLATE_EVENT(FAethervaleIntAction, OnItemUseClicked)
		SLATE_EVENT(FAethervaleIntAction, OnItemDropClicked)
		SLATE_EVENT(FAethervaleQuestNpcAction, OnQuestAcceptClicked)
		SLATE_EVENT(FAethervaleStringAction, OnQuestAbandonClicked)
		SLATE_EVENT(FAethervaleQuestNpcAction, OnQuestTurnInClicked)
		SLATE_EVENT(FAethervaleVendorBuyAction, OnVendorBuyClicked)
		SLATE_EVENT(FAethervaleVendorSellAction, OnVendorSellClicked)
		SLATE_EVENT(FAethervaleFloatAction, OnMouseSensitivityChanged)
		SLATE_EVENT(FAethervaleInt64Action, OnPartyMemberClicked)
		SLATE_EVENT(FAethervaleInt64Action, OnPartyKickClicked)
		SLATE_EVENT(FAethervaleSimpleAction, OnPartyLeaveClicked)
		SLATE_EVENT(FAethervaleInviteResponseAction, OnPartyInviteResponded)
		SLATE_EVENT(FAethervaleStringAction, OnInviteTargetClicked)
		SLATE_EVENT(FAethervaleStringAction, OnFriendAddClicked)
		SLATE_EVENT(FAethervaleStringAction, OnFriendRemoveClicked)
		SLATE_EVENT(FAethervaleStringAction, OnGuildCreateClicked)
		SLATE_EVENT(FAethervaleStringAction, OnGuildInviteClicked)
		SLATE_EVENT(FAethervaleInviteResponseAction, OnGuildInviteResponded)
		SLATE_EVENT(FAethervaleStringAction, OnGuildKickClicked)
		SLATE_EVENT(FAethervaleStringPairAction, OnGuildPromoteClicked)
		SLATE_EVENT(FAethervaleStringAction, OnGuildSetMotdClicked)
		SLATE_EVENT(FAethervaleSimpleAction, OnGuildLeaveClicked)
		SLATE_EVENT(FAethervaleSimpleAction, OnGuildDisbandClicked)
		SLATE_EVENT(FAethervaleCraftSubmitAction, OnCraftClicked)
		SLATE_EVENT(FAethervaleTradeInviteResponse, OnTradeInviteResponded)
		SLATE_EVENT(FAethervaleTradeSetOfferAction, OnTradeSetOffer)
		SLATE_EVENT(FAethervaleTradeConfirmAction, OnTradeConfirm)
		SLATE_EVENT(FAethervaleTradeCancelAction, OnTradeCancel)
		SLATE_EVENT(FAethervaleMailListRequest, OnMailRequestPage)
		SLATE_EVENT(FAethervaleMailIdAction, OnMailRead)
		SLATE_EVENT(FAethervaleMailIdAction, OnMailClaim)
		SLATE_EVENT(FAethervaleMailIdAction, OnMailReturn)
		SLATE_EVENT(FAethervaleMailIdAction, OnMailDelete)
		SLATE_EVENT(FAethervaleMailSendAction, OnMailSend)
		SLATE_EVENT(FAethervaleMailBlockAction, OnMailBlock)
		SLATE_EVENT(FAethervaleMailBlockAction, OnMailUnblock)
		SLATE_EVENT(FAethervaleAuctionSearchAction, OnAuctionSearch)
		SLATE_EVENT(FAethervaleAuctionCreateAction, OnAuctionCreate)
		SLATE_EVENT(FAethervaleAuctionBidAction, OnAuctionBid)
		SLATE_EVENT(FAethervaleAuctionVersionedAction, OnAuctionBuyout)
		SLATE_EVENT(FAethervaleAuctionVersionedAction, OnAuctionCancelListing)
		SLATE_EVENT(FAethervaleAuctionCloseAction, OnAuctionClose)
		/** Overrides AethervaleHudLayout.json (automation tests). */
		SLATE_ARGUMENT(FString, LayoutFilePath)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void AppendChatMessage(const FString& Line);
	/** Side quest 21C: Lyra NPC-colored line. */
	void AppendColoredChatMessage(const FString& Line, const FLinearColor& Color);
	/** Side quest 21C: replace the pending "Lyra is thinking…" line with his reply. */
	bool ReplaceChatMessage(const FString& OldLine, const FString& NewLine, const FLinearColor& Color);
	TSharedPtr<SAethervaleChatPanel> GetChatPanel() const { return ChatPanelWidget; }
	void SetHudStatus(const FString& StatusLine);
	void SetPlayerVitals(const FAethervaleEntityState& SelfState);
	void SetTargetVitals(bool bHasTarget, const FString& TargetLine, float TargetHpFraction = 1.0f);
	void SetTargetEntityVitals(
		bool bHasTarget,
		const FString& DisplayName,
		int32 Level,
		const FString& EntityKind,
		const FString& Archetype,
		int32 Hp,
		int32 MaxHp,
		const FString& StateText,
		const TArray<FAethervaleStatusEffect>& Effects);
	void SetHotbarLabels(const TArray<FString>& Labels);
	void SetActionBarSlots(const TArray<FAethervaleActionSlotView>& SlotViews);
	void StartSpellCast(const FString& SpellName, float DurationSec);
	void TickSpellCast(float DeltaSeconds);
	void CancelSpellCast();
	bool IsSpellCasting() const;
	void ResetHudLayout();
	TSharedPtr<SHorizontalBox> GetCommandBar() const { return CommandBar; }
	void UpdateMapState(FVector2D PlayerWireXZ, float PlayerYawDeg, const TArray<FAethervaleMapBlip>& Blips);
	void SetZoneId(int32 InZoneId);
	/** M19.1 item 9: show (or restart) the zone entry banner with this zone name. */
	void ShowZoneBanner(int32 ZoneId, const FString& ZoneName);
	TSharedPtr<SAethervaleZoneBanner> GetZoneBanner() const { return ZoneBannerWidget; }
	void SetMouseSensitivityScale(float InScale);
	// Phase 19B (ADR-0020)
	TSharedPtr<SAethervaleSettingsWidget> GetSettingsWidget() const { return SettingsWidget; }
	void TickSettings(float DeltaSeconds);
	/** Handles F10, F11 and O. Returns false for other keys or while typing. */
	bool HandlePanelHotkey(const FKey& Key);
	void SetHudScale(float InScale);
	float GetHudScale() const { return HudScale; }
	TArray<FString> GetDraggableFrameIds() const;
	FVector2D GetFrameOffset(const FString& FrameId) const;
	/** Moves a frame and saves the offset, as finishing a drag does. */
	void MoveFrame(const FString& FrameId, FVector2D NewOffset);
	void ToggleSettingsPanel();
	void SetSettingsPanelOpen(bool bOpen);
	void UpdatePartyState(const FAethervalePartySyncData& InParty, int64 InLocalEntityId, int32 InLocalZoneId);
	void ShowPartyInvite(const FAethervalePartyInviteData& Invite, float TimeoutSeconds = 30.0f);
	void DismissPartyInvite();
	void TickPartyInvite(float DeltaSeconds);
	// Phase 18B/18C Social & Crafting UI (ADR-0019)
	void ToggleSocialPanel();
	void SetSocialPanelOpen(bool bOpen);
	bool IsSocialPanelOpen() const;
	void SetLocalCharacterName(const FString& InName);
	void UpdateFriends(const TArray<FAethervaleFriendEntry>& InFriends);
	void UpdateGuild(const FAethervaleGuildInfo& InGuild);
	void ShowGuildInvite(const FAethervaleGuildInvite& Invite);
	void DismissGuildInvite();
	void TickGuildInvite(float DeltaSeconds);
	void PrefillWhisper(const FString& TargetName);
	void OpenCraftingStation(int64 StationObjectId, const FString& StationName, const FString& StationKind, const TArray<FAethervaleCraftRecipe>& AllRecipes);
	void CloseCraftingStation();
	bool IsCraftingOpen() const;
	int64 GetActiveCraftingStationId() const;
	void UpdateCraftRecipes(const TArray<FAethervaleCraftRecipe>& AllRecipes);
	void ShowCraftResult(const FAethervaleCraftResult& Result);
	bool IsSettingsPanelOpen() const { return bSettingsPanelOpen; }
	void SetWorldClockText(const FString& InClockText);
	void ToggleWorldMap();
	void SetWorldMapOpen(bool bOpen);
	bool IsWorldMapOpen() const;
	void SetNearbyLoot(bool bHasLoot, const FString& LootSummary);
	void SetInventory(const FAethervaleInventoryData& Inventory);
	void ToggleInventory();
	void SetBagOpen(bool bOpen);
	bool IsBagOpen() const;
	void ToggleCharacterSheet();
	void SetCharacterSheetOpen(bool bOpen);
	bool IsCharacterSheetOpen() const;
	void SetQuests(const TArray<FAethervaleQuestEntry>& Quests);
	void OpenQuestDialog(int64 NpcEntityId, const FString& NpcName);
	void CloseQuestDialog();
	bool IsQuestDialogOpen() const { return bQuestDialogOpen; }
	void OpenVendorPanel(const FAethervaleVendorCatalogData& Catalog);
	void CloseVendorPanel();
	bool IsVendorPanelOpen() const { return bVendorPanelOpen; }
	TSharedPtr<SAethervaleVendorWidget> GetVendorWindow() const { return VendorWindow; }

	// Phase 20.4 Direct Trade & Mail UI (#220, ADR-0023 §4, §5, §7)
	void ShowTradeInvite(const FAethervaleTradeInvitedData& Invite);
	void DismissTradeInvite();
	void TickTradeInvite(float DeltaSeconds);
	void OpenTradeState(const FAethervaleTradeStateData& InState);
	bool HandleTradeClosed(const FAethervaleTradeClosedData& InClosed, FString& OutSummary);
	void CloseTradeWindow();
	bool IsTradeWindowOpen() const;
	TSharedPtr<SAethervaleTradeWidget> GetTradeWindow() const { return TradeWindow; }

	void OpenMailWindowAtMailbox(int64 MailboxObjectId, const FString& MailboxName);
	void CloseMailWindow();
	bool IsMailWindowOpen() const;
	void ResetMailAccountState();
	void ApplyMailNotice(const FAethervaleMailNoticeData& Notice);
	int32 GetUnreadMailCount() const;

	// M20.3 Auction House UI (#219, ADR-0023 §6, §7)
	void OpenAuctionHouse(int64 AuctioneerEntityId, const FString& AuctioneerName);
	void CloseAuctionHouse();
	bool IsAuctionHouseOpen() const;
	TSharedPtr<SAethervaleAuctionWidget> GetAuctionWindow() const { return AuctionWindow; }
	TSharedPtr<SAethervaleMailWidget> GetMailWindow() const { return MailWindow; }
	bool IsChatInputFocused() const;

private:
	void HandleChatCommitted(const FText& Text, ETextCommit::Type CommitType);
	void RebuildInventoryRows();
	void RebuildQuestTracker();
	void RebuildQuestDialogRows();

	FAethervaleChatSubmit OnChatSubmitted;
	FAethervaleSimpleAction OnReturnToCharSelect;
	FAethervaleIntAction OnAbilitySlotClicked;
	FAethervaleSimpleAction OnClearTargetClicked;
	FAethervaleSimpleAction OnLootNearbyClicked;
	FAethervaleIntAction OnItemEquipClicked;
	FAethervaleStringAction OnItemUnequipClicked;
	FAethervaleIntAction OnItemUseClicked;
	FAethervaleIntAction OnItemDropClicked;
	FAethervaleQuestNpcAction OnQuestAcceptClicked;
	FAethervaleStringAction OnQuestAbandonClicked;
	FAethervaleQuestNpcAction OnQuestTurnInClicked;
	FAethervaleVendorBuyAction OnVendorBuyClicked;
	FAethervaleVendorSellAction OnVendorSellClicked;

	TSharedPtr<SScrollBox> ChatScrollBox;
	TSharedPtr<SEditableTextBox> ChatInputBox;
	TSharedPtr<STextBlock> HudStatusBlock;
	TSharedPtr<SHorizontalBox> CommandBar;
	FAethervaleFloatAction OnMouseSensitivityChanged;
	TSharedPtr<SAethervaleSettingsWidget> SettingsWidget;
	float GetSettingsWindowScale() const;
	TArray<TSharedPtr<SAethervaleDraggableFrame>> GetDraggableFrames() const;
	FString LayoutFilePath;
	float HudScale = 1.0f;
	TSharedPtr<SAethervaleDraggableFrame> PartyDragFrame;
	TSharedPtr<SAethervaleDraggableFrame> ChatDragFrame;
	float MouseSensitivityScale = 1.0f;
	bool bSettingsPanelOpen = false;
	void HandleFrameOffsetCommitted(const FString& FrameId, FVector2D NewOffset);

	TSharedPtr<SAethervaleDraggableFrame> PlayerDragFrame;
	TSharedPtr<SAethervaleDraggableFrame> TargetDragFrame;
	TSharedPtr<SAethervaleDraggableFrame> CastBarDragFrame;
	TSharedPtr<SAethervaleDraggableFrame> ActionBarDragFrame;
	TSharedPtr<SAethervaleDraggableFrame> MinimapDragFrame;
	TSharedPtr<SAethervaleDraggableFrame> QuestTrackerDragFrame;
	TSharedPtr<SAethervaleMinimap> MinimapWidget;
	TSharedPtr<SAethervaleWorldMap> WorldMapWidget;
	TSharedPtr<SAethervaleZoneBanner> ZoneBannerWidget;
	TSharedPtr<SAethervaleQuestTracker> QuestTrackerWidget;
	TSharedPtr<SAethervaleDraggableFrame> CharacterSheetDragFrame;
	TSharedPtr<SAethervaleDraggableFrame> BagGridDragFrame;
	TSharedPtr<SAethervaleCharacterSheet> CharacterSheetWidget;
	TSharedPtr<SAethervaleBagGrid> BagGridWidget;
	TSharedPtr<SAethervaleChatPanel> ChatPanelWidget;
	TSharedPtr<SAethervaleUnitFrame> PlayerUnitFrame;
	TSharedPtr<SAethervaleUnitFrame> TargetUnitFrame;
	TSharedPtr<SAethervalePartyFrame> PartyFrameWidget;
	TSharedPtr<SAethervalePartyInviteModal> PartyInviteModal;
	TSharedPtr<SBorder> InviteTargetContainer;
	FString CurrentTargetDisplayName;
	FAethervaleInt64Action OnPartyMemberClicked;
	FAethervaleInt64Action OnPartyKickClicked;
	FAethervaleSimpleAction OnPartyLeaveClicked;
	FAethervaleInviteResponseAction OnPartyInviteResponded;
	FAethervaleStringAction OnInviteTargetClicked;
	TSharedPtr<SAethervaleSocialWidget> SocialWidget;
	TSharedPtr<SAethervaleGuildInviteModal> GuildInviteModal;
	TSharedPtr<SAethervaleCraftingWidget> CraftingWidget;
	FAethervaleStringAction OnFriendAddClicked;
	FAethervaleStringAction OnFriendRemoveClicked;
	FAethervaleStringAction OnGuildCreateClicked;
	FAethervaleStringAction OnGuildInviteClicked;
	FAethervaleInviteResponseAction OnGuildInviteResponded;
	FAethervaleStringAction OnGuildKickClicked;
	FAethervaleStringPairAction OnGuildPromoteClicked;
	FAethervaleStringAction OnGuildSetMotdClicked;
	FAethervaleSimpleAction OnGuildLeaveClicked;
	FAethervaleSimpleAction OnGuildDisbandClicked;
	FAethervaleCraftSubmitAction OnCraftClicked;
	TSharedPtr<SAethervaleCastBar> SpellCastBar;
	TSharedPtr<SAethervaleActionBar> ActionBarWidget;
	TMap<FString, FVector2D> SavedLayoutOffsets;
#if WITH_DEV_AUTOMATION_TESTS
	friend struct FAethervaleTalkPlanarDistanceTestAccess;
#endif
	TSharedPtr<SBorder> LootPromptContainer;
	TSharedPtr<STextBlock> LootPromptBlock;
	TSharedPtr<SBorder> InventoryContainer;
	TSharedPtr<STextBlock> InventoryHeaderBlock;
	TSharedPtr<SVerticalBox> EquipmentListBox;
	TSharedPtr<SVerticalBox> BagListBox;

	FAethervaleInventoryData CachedInventory;
	bool bInventoryOpen = false;

	TSharedPtr<SBorder> QuestTrackerContainer;
	TSharedPtr<SVerticalBox> QuestTrackerListBox;
	TSharedPtr<SBorder> QuestDialogContainer;
	TSharedPtr<STextBlock> QuestDialogHeaderBlock;
	TSharedPtr<SVerticalBox> QuestDialogListBox;
	TSharedPtr<SAethervaleVendorWidget> VendorWindow;
	TSharedPtr<SAethervaleTradeInviteModal> TradeInviteModal;
	TSharedPtr<SAethervaleTradeWidget> TradeWindow;
	TSharedPtr<SAethervaleMailWidget> MailWindow;
	TSharedPtr<SAethervaleAuctionWidget> AuctionWindow;

	TArray<FAethervaleQuestEntry> CachedQuests;
	int64 ActiveQuestNpcId = 0;
	FString ActiveQuestNpcName;
	bool bQuestDialogOpen = false;
	bool bVendorPanelOpen = false;
};
