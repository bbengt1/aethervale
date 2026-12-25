#pragma once

#include "CoreMinimal.h"
#include "AethervaleClientTypes.h"
#include "Widgets/SCompoundWidget.h"

DECLARE_DELEGATE_OneParam(FAethervaleBagSlotActionDelegate, int32 /*SlotIndex*/);

/**
 * WoW-style 4-column Bag Grid [B] / [I] with item badges, stack counts,
 * rich hover tooltips, click-to-select action bar, and right-click quick equip/use
 * (ADR-0014 Phase 13C).
 */
class AETHERVALECLIENT_API SAethervaleBagGrid : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleBagGrid) {}
		SLATE_EVENT(FAethervaleBagSlotActionDelegate, OnEquipSlot)
		SLATE_EVENT(FAethervaleBagSlotActionDelegate, OnUseSlot)
		SLATE_EVENT(FAethervaleBagSlotActionDelegate, OnDropSlot)
		SLATE_EVENT(FAethervaleBagSlotActionDelegate, OnSellSlot)
		SLATE_EVENT(FSimpleDelegate, OnCloseClicked)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void UpdateInventory(const FAethervaleInventoryData& InInventory);
	void SetVendorOpen(bool bInVendorOpen);
	void SetBagOpen(bool bOpen);
	void ToggleBag();
	bool IsBagOpen() const { return bIsOpen; }
	int32 GetRebuildCount() const { return RebuildCount; }
	int32 GetSelectedSlot() const { return SelectedSlotIndex; }

	static FString ComputeFingerprint(const FAethervaleInventoryData& InInventory, int32 SelectedSlot, bool bVendorOpen);

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:
	void RebuildGrid();
	void TriggerPrimaryActionForSlot(int32 SlotIndex, const FString& ItemId);

	FAethervaleBagSlotActionDelegate OnEquipSlot;
	FAethervaleBagSlotActionDelegate OnUseSlot;
	FAethervaleBagSlotActionDelegate OnDropSlot;
	FAethervaleBagSlotActionDelegate OnSellSlot;
	FSimpleDelegate OnCloseClicked;

	FAethervaleInventoryData CachedInventory;
	FString LastFingerprint;
	int32 SelectedSlotIndex = -1;
	bool bVendorOpen = false;
	bool bIsOpen = false;
	int32 RebuildCount = 0;

	TSharedPtr<STextBlock> HeaderBlock;
	TSharedPtr<STextBlock> GoldBlock;
	TSharedPtr<SVerticalBox> GridRowsBox;
	TSharedPtr<STextBlock> SelectedItemLabel;
	TSharedPtr<SHorizontalBox> ActionBarBox;
};
