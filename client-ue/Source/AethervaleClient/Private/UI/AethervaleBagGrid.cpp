#include "UI/AethervaleBagGrid.h"
#include "UI/AethervaleItemTooltip.h"
#include "UI/AethervaleUITheme.h"

#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

FString SAethervaleBagGrid::ComputeFingerprint(
	const FAethervaleInventoryData& Inv,
	int32 SelectedSlot,
	bool bInVendorOpen)
{
	FString Out = FString::Printf(TEXT("%d|%d|%d|%d|"), Inv.Gold, Inv.BagCapacity, SelectedSlot, bInVendorOpen ? 1 : 0);
	for (const FAethervaleBagSlot& Slot : Inv.Bag)
	{
		Out += FString::Printf(TEXT("%d:%s:%d;"), Slot.Slot, *Slot.ItemId, Slot.Quantity);
	}
	return Out;
}

void SAethervaleBagGrid::Construct(const FArguments& InArgs)
{
	OnEquipSlot = InArgs._OnEquipSlot;
	OnUseSlot = InArgs._OnUseSlot;
	OnDropSlot = InArgs._OnDropSlot;
	OnSellSlot = InArgs._OnSellSlot;
	OnCloseClicked = InArgs._OnCloseClicked;

	SetVisibility(EVisibility::Collapsed);

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
		.BorderBackgroundColor(FAethervaleUITheme::GoldTrim())
		.Padding(FMargin(1.5f))
		[
			SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FAethervaleUITheme::ObsidianBg())
			.Padding(FMargin(10.0f, 9.0f))
			[
				SNew(SBox)
				.WidthOverride(268.0f)
				[
					SNew(SVerticalBox)
					// Header
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
						[
							SAssignNew(HeaderBlock, STextBlock)
							.Text(FText::FromString(TEXT("Backpack (0/16)")))
							.Font(FAethervaleUITheme::MakeFont(11, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 8.0f, 0.0f)
						[
							SAssignNew(GoldBlock, STextBlock)
							.Text(FText::FromString(TEXT("0g")))
							.Font(FAethervaleUITheme::MakeFont(10, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
						[
							SNew(SButton)
							.ButtonColorAndOpacity(FLinearColor(0.14f, 0.16f, 0.22f, 0.96f))
							.ContentPadding(FMargin(6.0f, 2.0f))
							.OnClicked_Lambda([this]()
							{
								SetBagOpen(false);
								OnCloseClicked.ExecuteIfBound();
								return FReply::Handled();
							})
							[
								SNew(STextBlock)
								.Text(FText::FromString(TEXT("X")))
								.Font(FAethervaleUITheme::MakeFont(9, false))
								.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
							]
						]
					]
					// 4-column slot grid
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
					[
						SAssignNew(GridRowsBox, SVerticalBox)
					]
					// Selected item info + action footer
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBorder)
						.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
						.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
						.Padding(FMargin(7.0f, 5.0f))
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
							[
								SAssignNew(SelectedItemLabel, STextBlock)
								.Text(FText::FromString(TEXT("Click a slot to inspect, right-click to use/equip.")))
								.Font(FAethervaleUITheme::MakeFont(8, false))
								.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
								.AutoWrapText(true)
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SAssignNew(ActionBarBox, SHorizontalBox)
							]
						]
					]
				]
			]
		]
	];

	RebuildGrid();
}

void SAethervaleBagGrid::UpdateInventory(const FAethervaleInventoryData& InInventory)
{
	CachedInventory = InInventory;

	// Clear selection if slot is now empty
	if (SelectedSlotIndex >= 0)
	{
		bool bStillHasItem = false;
		for (const FAethervaleBagSlot& Slot : CachedInventory.Bag)
		{
			if (Slot.Slot == SelectedSlotIndex && !Slot.ItemId.IsEmpty())
			{
				bStillHasItem = true;
				break;
			}
		}
		if (!bStillHasItem)
		{
			SelectedSlotIndex = -1;
		}
	}

	const FString Fingerprint = ComputeFingerprint(CachedInventory, SelectedSlotIndex, bVendorOpen);
	if (Fingerprint == LastFingerprint)
	{
		return;
	}
	LastFingerprint = Fingerprint;
	RebuildGrid();
}

void SAethervaleBagGrid::SetVendorOpen(bool bInVendorOpen)
{
	if (bVendorOpen == bInVendorOpen)
	{
		return;
	}
	bVendorOpen = bInVendorOpen;
	LastFingerprint = ComputeFingerprint(CachedInventory, SelectedSlotIndex, bVendorOpen);
	RebuildGrid();
}

void SAethervaleBagGrid::SetBagOpen(bool bOpen)
{
	bIsOpen = bOpen;
	SetVisibility(bIsOpen ? EVisibility::Visible : EVisibility::Collapsed);
}

void SAethervaleBagGrid::ToggleBag()
{
	SetBagOpen(!bIsOpen);
}

FReply SAethervaleBagGrid::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	if (MouseEvent.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		return FReply::Unhandled();
	}
	return FReply::Handled();
}

void SAethervaleBagGrid::TriggerPrimaryActionForSlot(int32 SlotIndex, const FString& ItemId)
{
	const FAethervaleItemTooltipData Meta = FAethervaleItemTooltipHelper::ResolveItem(ItemId);
	if (Meta.bIsConsumable)
	{
		OnUseSlot.ExecuteIfBound(SlotIndex);
	}
	else if (Meta.bIsEquippable)
	{
		OnEquipSlot.ExecuteIfBound(SlotIndex);
	}
}

void SAethervaleBagGrid::RebuildGrid()
{
	if (!GridRowsBox.IsValid() || !ActionBarBox.IsValid())
	{
		return;
	}
	GridRowsBox->ClearChildren();
	ActionBarBox->ClearChildren();
	++RebuildCount;

	const int32 Capacity = FMath::Clamp(CachedInventory.BagCapacity, 4, 32);
	TMap<int32, FAethervaleBagSlot> SlotLookup;
	for (const FAethervaleBagSlot& Slot : CachedInventory.Bag)
	{
		if (!Slot.ItemId.IsEmpty())
		{
			SlotLookup.Add(Slot.Slot, Slot);
		}
	}

	if (HeaderBlock.IsValid())
	{
		HeaderBlock->SetText(FText::FromString(
			FString::Printf(TEXT("Backpack [B] (%d/%d)"), SlotLookup.Num(), Capacity)));
	}
	if (GoldBlock.IsValid())
	{
		GoldBlock->SetText(FText::FromString(FString::Printf(TEXT("%dg"), CachedInventory.Gold)));
	}

	constexpr int32 Columns = 4;
	const int32 Rows = (Capacity + Columns - 1) / Columns;

	for (int32 r = 0; r < Rows; ++r)
	{
		TSharedRef<SHorizontalBox> RowBox = SNew(SHorizontalBox);
		for (int32 c = 0; c < Columns; ++c)
		{
			const int32 SlotIdx = r * Columns + c;
			if (SlotIdx >= Capacity)
			{
				continue;
			}

			const FAethervaleBagSlot* Found = SlotLookup.Find(SlotIdx);
			const bool bOccupied = (Found != nullptr);
			const bool bSelected = (SlotIdx == SelectedSlotIndex && bOccupied);
			const FAethervaleItemTooltipData Meta = bOccupied
				? FAethervaleItemTooltipHelper::ResolveItem(Found->ItemId)
				: FAethervaleItemTooltipData{};
			const FLinearColor RarityColor = bOccupied
				? FAethervaleItemTooltipHelper::GetRarityColor(Meta.Rarity)
				: FAethervaleUITheme::GoldTrimMuted();
			const FLinearColor FrameColor = bSelected
				? FAethervaleUITheme::GoldTrimBright()
				: (bOccupied ? RarityColor * FLinearColor(0.65f, 0.65f, 0.65f, 1.0f) : FAethervaleUITheme::GoldTrimMuted());

			TSharedRef<SBorder> SlotCell = SNew(SBorder)
				.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.BorderBackgroundColor(FrameColor)
				.Padding(FMargin(bSelected ? 2.0f : 1.0f))
				.OnMouseButtonDown_Lambda([this, SlotIdx, bOccupied, ItemId = bOccupied ? Found->ItemId : FString()](const FGeometry&, const FPointerEvent& MouseEvent)
				{
					if (!bOccupied)
					{
						return MouseEvent.GetEffectingButton() == EKeys::LeftMouseButton
							? FReply::Unhandled()
							: FReply::Handled();
					}
					if (MouseEvent.GetEffectingButton() == EKeys::RightMouseButton)
					{
						TriggerPrimaryActionForSlot(SlotIdx, ItemId);
						return FReply::Handled();
					}
					SelectedSlotIndex = SlotIdx;
					LastFingerprint = ComputeFingerprint(CachedInventory, SelectedSlotIndex, bVendorOpen);
					RebuildGrid();
					return FReply::Handled();
				})
				[
					SNew(SBorder)
					.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.BorderBackgroundColor(bOccupied ? FLinearColor(0.08f, 0.10f, 0.15f, 0.96f) : FLinearColor(0.04f, 0.05f, 0.08f, 0.80f))
					[
						SNew(SBox)
						.WidthOverride(56.0f)
						.HeightOverride(48.0f)
						[
							SNew(SOverlay)
							+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.Text(FText::FromString(bOccupied ? Meta.ShortGlyph : FString()))
								.Font(FAethervaleUITheme::MakeFont(12, true))
								.ColorAndOpacity(FSlateColor(RarityColor))
							]
							+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0.0f, 0.0f, 3.0f, 2.0f))
							[
								SNew(STextBlock)
								.Text(FText::FromString(bOccupied && Found->Quantity > 1 ? FString::Printf(TEXT("x%d"), Found->Quantity) : FString()))
								.Font(FAethervaleUITheme::MakeFont(8, false))
								.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
							]
						]
					]
				];

			if (bOccupied)
			{
				SlotCell->SetToolTip(FAethervaleItemTooltipHelper::BuildRichTooltipWidget(Found->ItemId, Found->Quantity, true));
			}

			RowBox->AddSlot()
				.AutoWidth()
				.Padding(0.0f, 0.0f, c < Columns - 1 ? 4.0f : 0.0f, 0.0f)
				[
					SlotCell
				];
		}

		GridRowsBox->AddSlot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, r < Rows - 1 ? 4.0f : 0.0f)
			[
				RowBox
			];
	}

	// Footer actions for selected slot
	const FAethervaleBagSlot* Selected = (SelectedSlotIndex >= 0) ? SlotLookup.Find(SelectedSlotIndex) : nullptr;
	if (!Selected)
	{
		if (SelectedItemLabel.IsValid())
		{
			SelectedItemLabel->SetText(FText::FromString(TEXT("Click a slot to act, or right-click to use/equip.")));
			SelectedItemLabel->SetColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()));
		}
		return;
	}

	const FAethervaleItemTooltipData SelMeta = FAethervaleItemTooltipHelper::ResolveItem(Selected->ItemId);
	if (SelectedItemLabel.IsValid())
	{
		SelectedItemLabel->SetText(FText::FromString(FString::Printf(
			TEXT("%s (x%d) — %s"), *SelMeta.DisplayName, Selected->Quantity, *SelMeta.Category)));
		SelectedItemLabel->SetColorAndOpacity(FSlateColor(FAethervaleItemTooltipHelper::GetRarityColor(SelMeta.Rarity)));
	}

	const int32 SlotToAct = Selected->Slot;
	auto AddActionBtn = [this](const FString& Label, FLinearColor Color, TFunction<void()> Fn)
	{
		ActionBarBox->AddSlot()
			.AutoWidth()
			.Padding(0.0f, 0.0f, 4.0f, 0.0f)
			[
				SNew(SButton)
				.ButtonColorAndOpacity(Color)
				.ContentPadding(FMargin(7.0f, 2.0f))
				.OnClicked_Lambda([Fn]() { Fn(); return FReply::Handled(); })
				[
					SNew(STextBlock)
					.Text(FText::FromString(Label))
					.Font(FAethervaleUITheme::MakeFont(8, false))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
				]
			];
	};

	if (SelMeta.bIsEquippable)
	{
		AddActionBtn(TEXT("Equip"), FLinearColor(0.18f, 0.34f, 0.22f, 0.96f), [this, SlotToAct]() { OnEquipSlot.ExecuteIfBound(SlotToAct); });
	}
	if (SelMeta.bIsConsumable)
	{
		AddActionBtn(TEXT("Use"), FLinearColor(0.18f, 0.34f, 0.22f, 0.96f), [this, SlotToAct]() { OnUseSlot.ExecuteIfBound(SlotToAct); });
	}
	if (bVendorOpen)
	{
		AddActionBtn(TEXT("Sell"), FLinearColor(0.55f, 0.42f, 0.14f, 1.0f), [this, SlotToAct]() { OnSellSlot.ExecuteIfBound(SlotToAct); });
	}
	AddActionBtn(TEXT("Drop"), FLinearColor(0.46f, 0.14f, 0.14f, 0.96f), [this, SlotToAct]() { OnDropSlot.ExecuteIfBound(SlotToAct); });
}
