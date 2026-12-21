#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "AethervaleClientTypes.h"

class SBorder;
class SEditableTextBox;
class SProgressBar;
class SScrollBox;
class STextBlock;
class SVerticalBox;

DECLARE_DELEGATE_FourParams(FAethervaleLoginSubmit, const FString& /*Host*/, int32 /*Port*/, const FString& /*Email*/, const FString& /*Password*/);
DECLARE_DELEGATE_FourParams(FAethervaleCharCreateSubmit, const FString& /*Name*/, const FString& /*ClassId*/, int32 /*PrimaryColor*/, int32 /*AccentColor*/);
DECLARE_DELEGATE_OneParam(FAethervaleCharIdAction, int64 /*CharacterId*/);
DECLARE_DELEGATE_OneParam(FAethervaleChatSubmit, const FString& /*Text*/);
DECLARE_DELEGATE_OneParam(FAethervaleIntAction, int32 /*IndexOrSlot*/);
DECLARE_DELEGATE_OneParam(FAethervaleStringAction, const FString& /*SlotOrId*/);
DECLARE_DELEGATE(FAethervaleSimpleAction);

class AETHERVALECLIENT_API SAethervaleLoginWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleLoginWidget) {}
		SLATE_EVENT(FAethervaleLoginSubmit, OnLoginSubmitted)
		SLATE_EVENT(FAethervaleLoginSubmit, OnRegisterSubmitted)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void SetStatusText(const FString& Status);

private:
	FReply HandleSubmit(bool bRegister);

	FAethervaleLoginSubmit OnLoginSubmitted;
	FAethervaleLoginSubmit OnRegisterSubmitted;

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
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void AppendChatMessage(const FString& Line);
	void SetHudStatus(const FString& StatusLine);
	void SetPlayerVitals(const FAethervaleEntityState& SelfState);
	void SetTargetVitals(bool bHasTarget, const FString& TargetLine, float TargetHpFraction = 1.0f);
	void SetHotbarLabels(const TArray<FString>& Labels);
	void SetNearbyLoot(bool bHasLoot, const FString& LootSummary);
	void SetInventory(const FAethervaleInventoryData& Inventory);
	void ToggleInventory();
	bool IsChatInputFocused() const;

private:
	void HandleChatCommitted(const FText& Text, ETextCommit::Type CommitType);
	void RebuildInventoryRows();

	FAethervaleChatSubmit OnChatSubmitted;
	FAethervaleSimpleAction OnReturnToCharSelect;
	FAethervaleIntAction OnAbilitySlotClicked;
	FAethervaleSimpleAction OnClearTargetClicked;
	FAethervaleSimpleAction OnLootNearbyClicked;
	FAethervaleIntAction OnItemEquipClicked;
	FAethervaleStringAction OnItemUnequipClicked;
	FAethervaleIntAction OnItemUseClicked;
	FAethervaleIntAction OnItemDropClicked;

	TSharedPtr<SScrollBox> ChatScrollBox;
	TSharedPtr<SEditableTextBox> ChatInputBox;
	TSharedPtr<STextBlock> HudStatusBlock;
	TSharedPtr<SProgressBar> PlayerHpBar;
	TSharedPtr<SProgressBar> PlayerResourceBar;
	TSharedPtr<SProgressBar> TargetHpBar;
	TSharedPtr<STextBlock> PlayerVitalsBlock;
	TSharedPtr<SBorder> TargetFrameContainer;
	TSharedPtr<STextBlock> TargetVitalsBlock;
	TArray<TSharedPtr<STextBlock>> HotbarSlotLabels;
	TSharedPtr<SBorder> LootPromptContainer;
	TSharedPtr<STextBlock> LootPromptBlock;
	TSharedPtr<SBorder> InventoryContainer;
	TSharedPtr<STextBlock> InventoryHeaderBlock;
	TSharedPtr<SVerticalBox> EquipmentListBox;
	TSharedPtr<SVerticalBox> BagListBox;

	FAethervaleInventoryData CachedInventory;
	bool bInventoryOpen = false;
};
