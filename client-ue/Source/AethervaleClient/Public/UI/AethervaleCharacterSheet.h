#pragma once

#include "CoreMinimal.h"
#include "AethervaleClientTypes.h"
#include "Widgets/SCompoundWidget.h"

DECLARE_DELEGATE_OneParam(FAethervaleUnequipSlotDelegate, const FString& /*SlotName*/);

/**
 * WoW-style Character Sheet [C] displaying paper-doll equipment slots
 * (weapon, head, chest, trinket), character stats, and gold (ADR-0014 Phase 13C).
 */
class AETHERVALECLIENT_API SAethervaleCharacterSheet : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleCharacterSheet) {}
		SLATE_EVENT(FAethervaleUnequipSlotDelegate, OnUnequipSlot)
		SLATE_EVENT(FSimpleDelegate, OnCloseClicked)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void UpdateCharacterIdentity(const FString& InName, const FString& InClassName, int32 InLevel);
	void UpdateInventory(const FAethervaleInventoryData& InInventory);
	void SetSheetOpen(bool bOpen);
	void ToggleSheet();
	bool IsSheetOpen() const { return bIsOpen; }
	int32 GetRebuildCount() const { return RebuildCount; }

	static FString ComputeFingerprint(const FAethervaleInventoryData& InInventory);

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:
	void RebuildEquipmentSlots();

	FAethervaleUnequipSlotDelegate OnUnequipSlot;
	FSimpleDelegate OnCloseClicked;

	FString CharacterName = TEXT("Adventurer");
	FString ClassName = TEXT("Warrior");
	int32 CharacterLevel = 1;
	FAethervaleInventoryData CachedInventory;
	FString LastFingerprint;
	bool bIsOpen = false;
	int32 RebuildCount = 0;

	TSharedPtr<STextBlock> IdentityBlock;
	TSharedPtr<STextBlock> StatsBlock;
	TSharedPtr<STextBlock> GoldBlock;
	TSharedPtr<SVerticalBox> EquipmentListBox;
};
