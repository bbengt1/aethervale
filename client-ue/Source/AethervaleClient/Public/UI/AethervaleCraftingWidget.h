#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "AethervaleClientTypes.h"

class SScrollBox;
class STextBlock;
class SVerticalBox;

DECLARE_DELEGATE_TwoParams(FAethervaleCraftAction, int64 /*StationObjectId*/, const FString& /*RecipeId*/);
DECLARE_DELEGATE(FAethervaleCraftingCloseAction);

/**
 * Classic WoW-style Crafting Window for Alchemy Tables and Blacksmith Forges (ADR-0019 Phase 18C).
 */
class AETHERVALECLIENT_API SAethervaleCraftingWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleCraftingWidget) {}
		SLATE_EVENT(FAethervaleCraftAction, OnCraftClicked)
		SLATE_EVENT(FAethervaleCraftingCloseAction, OnCloseRequested)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void OpenStation(
		int64 InStationObjectId,
		const FString& InStationName,
		const FString& InStationKind,
		const TArray<FAethervaleCraftRecipe>& AllRecipes,
		const FAethervaleInventoryData& Inventory);

	void CloseStation();
	bool IsOpen() const { return bIsOpen; }

	void UpdateRecipes(const TArray<FAethervaleCraftRecipe>& AllRecipes);
	void UpdateInventory(const FAethervaleInventoryData& Inventory);
	void ShowCraftResult(const FAethervaleCraftResult& Result);

	int64 GetActiveStationObjectId() const { return ActiveStationObjectId; }
	const FString& GetActiveStationKind() const { return ActiveStationKind; }
	int32 GetFilteredRecipeCount() const { return FilteredRecipes.Num(); }
	const FString& GetSelectedRecipeId() const { return SelectedRecipeId; }

	/** Counts total units of ItemId across all bag slots. */
	static int32 CountInventoryItem(const FAethervaleInventoryData& Inventory, const FString& ItemId);
	/** True when Inventory has enough of every reagent in Recipe. */
	static bool CanCraftRecipe(const FAethervaleCraftRecipe& Recipe, const FAethervaleInventoryData& Inventory);
	/** Human-readable display name for an item_id via AethervaleCore::FItemCatalog. */
	static FString ResolveItemDisplayName(const FString& ItemId);
	/** Human-readable stats preview for an item_id via AethervaleCore::FItemCatalog. */
	static FString FormatItemStatsPreview(const FString& ItemId);

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:
	void RefilterRecipes();
	void RebuildUI();

	FAethervaleCraftAction OnCraftClicked;
	FAethervaleCraftingCloseAction OnCloseRequested;

	bool bIsOpen = false;
	int64 ActiveStationObjectId = 0;
	FString ActiveStationName;
	FString ActiveStationKind;
	FString SelectedRecipeId;
	FString StatusMessage;
	bool bStatusIsError = false;

	TArray<FAethervaleCraftRecipe> AllCachedRecipes;
	TArray<FAethervaleCraftRecipe> FilteredRecipes;
	FAethervaleInventoryData CachedInventory;

	TSharedPtr<STextBlock> TitleText;
	TSharedPtr<STextBlock> StatusText;
	TSharedPtr<SScrollBox> RecipeListBox;
	TSharedPtr<SVerticalBox> DetailBox;
};
