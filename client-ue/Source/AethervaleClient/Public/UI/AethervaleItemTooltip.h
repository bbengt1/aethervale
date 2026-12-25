#pragma once

#include "CoreMinimal.h"
#include "Widgets/SToolTip.h"

enum class EAethervaleItemRarity : uint8
{
	Common,
	Uncommon,
	Rare,
	Consumable
};

struct AETHERVALECLIENT_API FAethervaleItemTooltipData
{
	FString ItemId;
	FString DisplayName;
	FString ShortGlyph;
	FString Category;
	FString StatSummary;
	FString FlavorNote;
	EAethervaleItemRarity Rarity = EAethervaleItemRarity::Common;
	bool bIsConsumable = false;
	bool bIsEquippable = false;
	int32 SuggestedSellGold = 1;
};

/**
 * Pure C++ item metadata and WoW-style rich tooltip helper (ADR-0014 Phase 13C).
 */
class AETHERVALECLIENT_API FAethervaleItemTooltipHelper
{
public:
	static FAethervaleItemTooltipData ResolveItem(const FString& ItemId);
	static FLinearColor GetRarityColor(EAethervaleItemRarity Rarity);
	static FString FormatTooltipText(const FString& ItemId, int32 Quantity = 1);
	static TSharedRef<SToolTip> BuildRichTooltipWidget(const FString& ItemId, int32 Quantity = 1, bool bShowActionHint = true);
};
