#include "UI/AethervaleCraftingWidget.h"
#include "UI/AethervaleUITheme.h"
#include <string>
#include "ItemCatalog.h"

#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
	FString RarityToString(aethervale::EItemRarity Rarity)
	{
		switch (Rarity)
		{
		case aethervale::EItemRarity::Uncommon: return TEXT("uncommon");
		case aethervale::EItemRarity::Rare: return TEXT("rare");
		default: return TEXT("common");
		}
	}
}

int32 SAethervaleCraftingWidget::CountInventoryItem(const FAethervaleInventoryData& Inventory, const FString& ItemId)
{
	int32 Total = 0;
	for (const FAethervaleBagSlot& Slot : Inventory.Bag)
	{
		if (Slot.ItemId == ItemId && Slot.Quantity > 0)
		{
			Total += Slot.Quantity;
		}
	}
	return Total;
}

bool SAethervaleCraftingWidget::CanCraftRecipe(const FAethervaleCraftRecipe& Recipe, const FAethervaleInventoryData& Inventory)
{
	if (Recipe.RecipeId.IsEmpty() || Recipe.Reagents.Num() == 0)
	{
		return false;
	}
	for (const FAethervaleCraftReagent& R : Recipe.Reagents)
	{
		if (CountInventoryItem(Inventory, R.ItemId) < R.Quantity)
		{
			return false;
		}
	}
	return true;
}

FString SAethervaleCraftingWidget::ResolveItemDisplayName(const FString& ItemId)
{
	const FTCHARToUTF8 IdUtf8(*ItemId);
	if (const aethervale::FItemDef* Def = aethervale::FItemCatalog::Lookup(std::string_view(IdUtf8.Get(), IdUtf8.Length())))
	{
		return FString(UTF8_TO_TCHAR(std::string(Def->name).c_str()));
	}
	return ItemId;
}

FString SAethervaleCraftingWidget::FormatItemStatsPreview(const FString& ItemId)
{
	const FTCHARToUTF8 IdUtf8(*ItemId);
	const aethervale::FItemDef* Def = aethervale::FItemCatalog::Lookup(std::string_view(IdUtf8.Get(), IdUtf8.Length()));
	if (!Def)
	{
		return TEXT("Crafted Item");
	}

	TArray<FString> Parts;
	if (Def->heal_hp > 0) { Parts.Add(FString::Printf(TEXT("Restores %d HP"), Def->heal_hp)); }
	if (Def->restore_mana > 0) { Parts.Add(FString::Printf(TEXT("Restores %d Mana"), Def->restore_mana)); }
	if (Def->bonus_hp > 0) { Parts.Add(FString::Printf(TEXT("+%d HP"), Def->bonus_hp)); }
	if (Def->bonus_power > 0) { Parts.Add(FString::Printf(TEXT("+%d Power"), Def->bonus_power)); }
	if (Def->bonus_armor > 0) { Parts.Add(FString::Printf(TEXT("+%d Armor"), Def->bonus_armor)); }
	if (Def->sell_value > 0) { Parts.Add(FString::Printf(TEXT("Sell: %dg"), Def->sell_value)); }

	return Parts.Num() > 0 ? FString::Join(Parts, TEXT("  |  ")) : TEXT("Crafted Item");
}

void SAethervaleCraftingWidget::Construct(const FArguments& InArgs)
{
	OnCraftClicked = InArgs._OnCraftClicked;
	OnCloseRequested = InArgs._OnCloseRequested;

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(520.0f)
		[
			FAethervaleUITheme::MakeOrnatePanel(
				SNew(SVerticalBox)
				// Title bar
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
					[
						SAssignNew(TitleText, STextBlock)
						.Text(FText::FromString(TEXT("CRAFTING")))
						.Font(FAethervaleUITheme::MakeFont(12, true))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SNew(SButton)
						.ButtonColorAndOpacity(FAethervaleUITheme::ObsidianInner())
						.ContentPadding(FMargin(8.0f, 2.0f))
						.OnClicked_Lambda([this]()
						{
							CloseStation();
							OnCloseRequested.ExecuteIfBound();
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("X")))
							.Font(FAethervaleUITheme::MakeFont(9, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
						]
					]
				]
				// Two-pane body: recipes left, details right
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(0.46f).Padding(0.0f, 0.0f, 8.0f, 0.0f)
					[
						SNew(SBorder)
						.BorderImage(FAethervaleUITheme::WhiteBrush())
						.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
						.Padding(FMargin(6.0f))
						[
							SNew(SBox)
							.HeightOverride(230.0f)
							[
								SAssignNew(RecipeListBox, SScrollBox)
							]
						]
					]
					+ SHorizontalBox::Slot().FillWidth(0.54f)
					[
						SNew(SBorder)
						.BorderImage(FAethervaleUITheme::WhiteBrush())
						.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
						.Padding(FMargin(10.0f, 8.0f))
						[
							SNew(SBox)
							.HeightOverride(230.0f)
							[
								SAssignNew(DetailBox, SVerticalBox)
							]
						]
					]
				]
				// Status toast line
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 0.0f)
				[
					SAssignNew(StatusText, STextBlock)
					.Text(FText::GetEmpty())
					.Font(FAethervaleUITheme::MakeFont(9, true))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextSuccess()))
				],
				FMargin(12.0f, 10.0f),
				FAethervaleUITheme::GoldTrim(),
				FAethervaleUITheme::ObsidianBg()
			)
		]
	];

	SetVisibility(EVisibility::Collapsed);
}

void SAethervaleCraftingWidget::OpenStation(
	int64 InStationObjectId,
	const FString& InStationName,
	const FString& InStationKind,
	const TArray<FAethervaleCraftRecipe>& AllRecipes,
	const FAethervaleInventoryData& Inventory)
{
	ActiveStationObjectId = InStationObjectId;
	ActiveStationName = InStationName;
	ActiveStationKind = InStationKind;
	AllCachedRecipes = AllRecipes;
	CachedInventory = Inventory;
	StatusMessage.Empty();
	bStatusIsError = false;
	bIsOpen = true;

	if (TitleText.IsValid())
	{
		const FString KindLabel = ActiveStationKind.Equals(TEXT("alchemy"), ESearchCase::IgnoreCase)
			? TEXT("ALCHEMY TABLE")
			: (ActiveStationKind.Equals(TEXT("blacksmithing"), ESearchCase::IgnoreCase)
				? TEXT("BLACKSMITHING FORGE")
				: ActiveStationName.ToUpper());
		TitleText->SetText(FText::FromString(KindLabel));
	}

	RefilterRecipes();
	SetVisibility(EVisibility::Visible);
	RebuildUI();
}

void SAethervaleCraftingWidget::CloseStation()
{
	bIsOpen = false;
	ActiveStationObjectId = 0;
	ActiveStationKind.Empty();
	StatusMessage.Empty();
	SetVisibility(EVisibility::Collapsed);
}

void SAethervaleCraftingWidget::UpdateRecipes(const TArray<FAethervaleCraftRecipe>& AllRecipes)
{
	AllCachedRecipes = AllRecipes;
	if (bIsOpen)
	{
		RefilterRecipes();
		RebuildUI();
	}
}

void SAethervaleCraftingWidget::UpdateInventory(const FAethervaleInventoryData& Inventory)
{
	CachedInventory = Inventory;
	if (bIsOpen)
	{
		RebuildUI();
	}
}

void SAethervaleCraftingWidget::ShowCraftResult(const FAethervaleCraftResult& Result)
{
	if (Result.bSuccess)
	{
		bStatusIsError = false;
		StatusMessage = FString::Printf(
			TEXT("Crafted %dx %s!"),
			FMath::Max(1, Result.OutputQuantity),
			*ResolveItemDisplayName(Result.OutputItemId));
	}
	else
	{
		bStatusIsError = true;
		StatusMessage = Result.Error.IsEmpty()
			? TEXT("Crafting failed.")
			: FString::Printf(TEXT("Craft failed: %s"), *Result.Error);
	}
	if (bIsOpen)
	{
		RebuildUI();
	}
}

FReply SAethervaleCraftingWidget::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	return FReply::Handled();
}

void SAethervaleCraftingWidget::RefilterRecipes()
{
	FilteredRecipes.Empty();
	for (const FAethervaleCraftRecipe& R : AllCachedRecipes)
	{
		if (ActiveStationKind.IsEmpty() || R.StationKind.Equals(ActiveStationKind, ESearchCase::IgnoreCase))
		{
			FilteredRecipes.Add(R);
		}
	}

	bool bSelectionValid = false;
	for (const FAethervaleCraftRecipe& R : FilteredRecipes)
	{
		if (R.RecipeId == SelectedRecipeId)
		{
			bSelectionValid = true;
			break;
		}
	}
	if (!bSelectionValid)
	{
		SelectedRecipeId = FilteredRecipes.Num() > 0 ? FilteredRecipes[0].RecipeId : FString();
	}
}

void SAethervaleCraftingWidget::RebuildUI()
{
	if (StatusText.IsValid())
	{
		StatusText->SetText(FText::FromString(StatusMessage));
		StatusText->SetColorAndOpacity(FSlateColor(bStatusIsError
			? FAethervaleUITheme::TextDanger()
			: FAethervaleUITheme::TextSuccess()));
	}

	if (RecipeListBox.IsValid())
	{
		RecipeListBox->ClearChildren();
		for (const FAethervaleCraftRecipe& Recipe : FilteredRecipes)
		{
			const FString RecId = Recipe.RecipeId;
			const bool bSelected = (RecId == SelectedRecipeId);
			const bool bCraftable = CanCraftRecipe(Recipe, CachedInventory);

			RecipeListBox->AddSlot().Padding(0.0f, 2.0f)
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(bSelected ? FAethervaleUITheme::GoldTrim() : FAethervaleUITheme::DarkBevel())
				.Padding(FMargin(1.0f))
				[
					SNew(SButton)
					.ButtonColorAndOpacity(bSelected ? FAethervaleUITheme::HeaderBg() : FAethervaleUITheme::ObsidianBg())
					.ContentPadding(FMargin(8.0f, 5.0f))
					.OnClicked_Lambda([this, RecId]()
					{
						SelectedRecipeId = RecId;
						RebuildUI();
						return FReply::Handled();
					})
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
						[
							SNew(STextBlock)
							.Text(FText::FromString(Recipe.Name))
							.Font(FAethervaleUITheme::MakeFont(9, bSelected))
							.ColorAndOpacity(FSlateColor(bCraftable
								? FAethervaleUITheme::TextPrimary()
								: FAethervaleUITheme::TextMuted()))
							.AutoWrapText(true)
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(4.0f, 0.0f, 0.0f, 0.0f)
						[
							SNew(STextBlock)
							.Text(FText::FromString(bCraftable ? TEXT("*") : TEXT("")))
							.Font(FAethervaleUITheme::MakeFont(10, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextSuccess()))
						]
					]
				]
			];
		}
	}

	if (DetailBox.IsValid())
	{
		DetailBox->ClearChildren();
		const FAethervaleCraftRecipe* Selected = nullptr;
		for (const FAethervaleCraftRecipe& R : FilteredRecipes)
		{
			if (R.RecipeId == SelectedRecipeId)
			{
				Selected = &R;
				break;
			}
		}

		if (!Selected)
		{
			DetailBox->AddSlot().AutoHeight()
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("No recipes available for this station.")))
				.Font(FAethervaleUITheme::MakeFont(9, false))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
			];
			return;
		}

		// Determine output rarity color from AethervaleCore::FItemCatalog
		FLinearColor OutColor = FAethervaleUITheme::TextPrimary();
		const FTCHARToUTF8 OutUtf8(*Selected->OutputItemId);
		if (const aethervale::FItemDef* Def = aethervale::FItemCatalog::Lookup(std::string_view(OutUtf8.Get(), OutUtf8.Length())))
		{
			OutColor = FAethervaleUITheme::GetItemRarityColor(RarityToString(Def->rarity));
		}

		const FString OutputHeader = (Selected->OutputQuantity > 1)
			? FString::Printf(TEXT("%s x%d"), *ResolveItemDisplayName(Selected->OutputItemId), Selected->OutputQuantity)
			: ResolveItemDisplayName(Selected->OutputItemId);

		DetailBox->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(OutputHeader))
			.Font(FAethervaleUITheme::MakeFont(11, true))
			.ColorAndOpacity(FSlateColor(OutColor))
		];

		DetailBox->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 10.0f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(FormatItemStatsPreview(Selected->OutputItemId)))
			.Font(FAethervaleUITheme::MakeFont(9, false))
			.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
			.AutoWrapText(true)
		];

		DetailBox->AddSlot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(TEXT("Reagents:")))
			.Font(FAethervaleUITheme::MakeFont(9, true))
			.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
		];

		for (const FAethervaleCraftReagent& Reagent : Selected->Reagents)
		{
			const int32 Have = CountInventoryItem(CachedInventory, Reagent.ItemId);
			const bool bEnough = (Have >= Reagent.Quantity);
			const FString ReagentLine = FString::Printf(
				TEXT("  %s:  %d / %d"),
				*ResolveItemDisplayName(Reagent.ItemId),
				Have,
				Reagent.Quantity);

			DetailBox->AddSlot().AutoHeight().Padding(0.0f, 2.0f)
			[
				SNew(STextBlock)
				.Text(FText::FromString(ReagentLine))
				.Font(FAethervaleUITheme::MakeFont(9, false))
				.ColorAndOpacity(FSlateColor(bEnough
					? FAethervaleUITheme::TextSuccess()
					: FAethervaleUITheme::TextDanger()))
			];
		}

		const bool bCanCraft = CanCraftRecipe(*Selected, CachedInventory);
		const FString CraftRecipeId = Selected->RecipeId;

		DetailBox->AddSlot().FillHeight(1.0f).VAlign(VAlign_Bottom).Padding(0.0f, 12.0f, 0.0f, 0.0f)
		[
			SNew(SButton)
			.IsEnabled(bCanCraft)
			.ButtonColorAndOpacity(bCanCraft
				? FLinearColor(0.18f, 0.44f, 0.24f, 1.0f)
				: FLinearColor(0.16f, 0.16f, 0.18f, 1.0f))
			.HAlign(HAlign_Center)
			.ContentPadding(FMargin(14.0f, 6.0f))
			.OnClicked_Lambda([this, CraftRecipeId]()
			{
				if (ActiveStationObjectId > 0)
				{
					OnCraftClicked.ExecuteIfBound(ActiveStationObjectId, CraftRecipeId);
				}
				return FReply::Handled();
			})
			[
				SNew(STextBlock)
				.Text(FText::FromString(bCanCraft ? TEXT("Craft") : TEXT("Missing Reagents")))
				.Font(FAethervaleUITheme::MakeFont(10, true))
				.ColorAndOpacity(FSlateColor(bCanCraft
					? FAethervaleUITheme::TextPrimary()
					: FAethervaleUITheme::TextMuted()))
			]
		];
	}
}
