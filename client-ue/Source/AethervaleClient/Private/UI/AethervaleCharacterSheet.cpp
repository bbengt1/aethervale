#include "UI/AethervaleCharacterSheet.h"
#include "UI/AethervaleItemTooltip.h"
#include "UI/AethervaleUITheme.h"

#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

FString SAethervaleCharacterSheet::ComputeFingerprint(const FAethervaleInventoryData& Inv)
{
	return FString::Printf(TEXT("%d|%d|%d|%d|%d|%s|%s|%s|%s"),
		Inv.Gold,
		Inv.Stats.MaxHp,
		Inv.Stats.BonusHp,
		Inv.Stats.BonusPower,
		Inv.Stats.BonusArmor,
		*Inv.Equipment.Weapon,
		*Inv.Equipment.Head,
		*Inv.Equipment.Chest,
		*Inv.Equipment.Trinket);
}

void SAethervaleCharacterSheet::Construct(const FArguments& InArgs)
{
	OnUnequipSlot = InArgs._OnUnequipSlot;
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
			.Padding(FMargin(12.0f, 10.0f))
			[
				SNew(SBox)
				.WidthOverride(300.0f)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("Character Sheet [C]")))
							.Font(FAethervaleUITheme::MakeFont(12, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
						[
							SNew(SButton)
							.ButtonColorAndOpacity(FLinearColor(0.14f, 0.16f, 0.22f, 0.96f))
							.ContentPadding(FMargin(6.0f, 2.0f))
							.OnClicked_Lambda([this]()
							{
								SetSheetOpen(false);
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
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
						[
							SAssignNew(IdentityBlock, STextBlock)
							.Text(FText::FromString(TEXT("Adventurer — Lv 1 Warrior")))
							.Font(FAethervaleUITheme::MakeFont(10, false))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
						[
							SAssignNew(GoldBlock, STextBlock)
							.Text(FText::FromString(TEXT("0g")))
							.Font(FAethervaleUITheme::MakeFont(10, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
					[
						SNew(SBorder)
						.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
						.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
						.Padding(FMargin(8.0f, 6.0f))
						[
							SAssignNew(StatsBlock, STextBlock)
							.Text(FText::FromString(TEXT("Max HP: 100   |   +Power: 0   |   +Armor: 0")))
							.Font(FAethervaleUITheme::MakeFont(9, false))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("Equipped Gear")))
						.Font(FAethervaleUITheme::MakeFont(9, false))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SAssignNew(EquipmentListBox, SVerticalBox)
					]
				]
			]
		]
	];

	RebuildEquipmentSlots();
}

void SAethervaleCharacterSheet::UpdateCharacterIdentity(const FString& InName, const FString& InClassName, int32 InLevel)
{
	const FString NextName = InName.IsEmpty() ? TEXT("Adventurer") : InName;
	const FString NextClass = InClassName.IsEmpty() ? TEXT("Warrior") : InClassName;
	const int32 NextLevel = FMath::Max(1, InLevel);
	if (NextName == CharacterName && NextClass == ClassName && NextLevel == CharacterLevel)
	{
		return;
	}
	CharacterName = NextName;
	ClassName = NextClass;
	CharacterLevel = NextLevel;
	if (IdentityBlock.IsValid())
	{
		IdentityBlock->SetText(FText::FromString(
			FString::Printf(TEXT("%s — Lv %d %s"), *CharacterName, CharacterLevel, *ClassName)));
	}
}

void SAethervaleCharacterSheet::UpdateInventory(const FAethervaleInventoryData& InInventory)
{
	CachedInventory = InInventory;
	const FString Fingerprint = ComputeFingerprint(InInventory);
	if (Fingerprint == LastFingerprint)
	{
		return;
	}
	LastFingerprint = Fingerprint;

	if (GoldBlock.IsValid())
	{
		GoldBlock->SetText(FText::FromString(FString::Printf(TEXT("%dg"), InInventory.Gold)));
	}
	if (StatsBlock.IsValid())
	{
		StatsBlock->SetText(FText::FromString(FString::Printf(
			TEXT("Max HP: %d (+%d)  |  +Power: %d  |  +Armor: %d"),
			InInventory.Stats.MaxHp,
			InInventory.Stats.BonusHp,
			InInventory.Stats.BonusPower,
			InInventory.Stats.BonusArmor)));
	}
	RebuildEquipmentSlots();
}

void SAethervaleCharacterSheet::SetSheetOpen(bool bOpen)
{
	bIsOpen = bOpen;
	SetVisibility(bIsOpen ? EVisibility::Visible : EVisibility::Collapsed);
}

void SAethervaleCharacterSheet::ToggleSheet()
{
	SetSheetOpen(!bIsOpen);
}

FReply SAethervaleCharacterSheet::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	if (MouseEvent.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		return FReply::Unhandled();
	}
	return FReply::Handled();
}

void SAethervaleCharacterSheet::RebuildEquipmentSlots()
{
	if (!EquipmentListBox.IsValid())
	{
		return;
	}
	EquipmentListBox->ClearChildren();
	++RebuildCount;

	struct FSlotRow
	{
		FString SlotId;
		FString Label;
		FString ItemId;
	};
	const TArray<FSlotRow> Rows = {
		{ TEXT("weapon"),  TEXT("Weapon"),  CachedInventory.Equipment.Weapon },
		{ TEXT("head"),    TEXT("Head"),    CachedInventory.Equipment.Head },
		{ TEXT("chest"),   TEXT("Chest"),   CachedInventory.Equipment.Chest },
		{ TEXT("trinket"), TEXT("Trinket"), CachedInventory.Equipment.Trinket },
	};

	for (const FSlotRow& Row : Rows)
	{
		const bool bEquipped = !Row.ItemId.IsEmpty();
		const FAethervaleItemTooltipData Meta = bEquipped
			? FAethervaleItemTooltipHelper::ResolveItem(Row.ItemId)
			: FAethervaleItemTooltipData{};
		const FLinearColor RarityColor = bEquipped
			? FAethervaleItemTooltipHelper::GetRarityColor(Meta.Rarity)
			: FAethervaleUITheme::TextMuted();

		TSharedRef<SBorder> RowBorder = SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(bEquipped ? FAethervaleUITheme::ObsidianInner() : FLinearColor(0.06f, 0.07f, 0.10f, 0.72f))
			.Padding(FMargin(8.0f, 5.0f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 8.0f, 0.0f)
				[
					SNew(SBorder)
					.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.BorderBackgroundColor(bEquipped ? RarityColor * FLinearColor(0.45f, 0.45f, 0.45f, 1.0f) : FAethervaleUITheme::GoldTrimMuted())
					.Padding(FMargin(1.0f))
					[
						SNew(SBox)
						.WidthOverride(28.0f)
						.HeightOverride(28.0f)
						.HAlign(HAlign_Center)
						.VAlign(VAlign_Center)
						[
							SNew(STextBlock)
							.Text(FText::FromString(bEquipped ? Meta.ShortGlyph : TEXT("--")))
							.Font(FAethervaleUITheme::MakeFont(9, true))
							.ColorAndOpacity(FSlateColor(RarityColor))
						]
					]
				]
				+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock)
						.Text(FText::FromString(Row.Label))
						.Font(FAethervaleUITheme::MakeFont(8, false))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(STextBlock)
						.Text(FText::FromString(bEquipped ? Meta.DisplayName : TEXT("Empty Slot")))
						.Font(FAethervaleUITheme::MakeFont(10, false))
						.ColorAndOpacity(FSlateColor(RarityColor))
					]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SButton)
					.Visibility(bEquipped ? EVisibility::Visible : EVisibility::Collapsed)
					.ButtonColorAndOpacity(FLinearColor(0.14f, 0.16f, 0.22f, 0.96f))
					.ContentPadding(FMargin(6.0f, 2.0f))
					.OnClicked_Lambda([this, SlotId = Row.SlotId]()
					{
						OnUnequipSlot.ExecuteIfBound(SlotId);
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("Unequip")))
						.Font(FAethervaleUITheme::MakeFont(8, false))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
					]
				]
			];

		if (bEquipped)
		{
			RowBorder->SetToolTip(FAethervaleItemTooltipHelper::BuildRichTooltipWidget(Row.ItemId, 1, false));
		}

		EquipmentListBox->AddSlot()
			.AutoHeight()
			.Padding(0.0f, 0.0f, 0.0f, 4.0f)
			[
				RowBorder
			];
	}
}
