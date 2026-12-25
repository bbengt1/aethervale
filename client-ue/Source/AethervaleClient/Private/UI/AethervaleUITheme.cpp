#include "UI/AethervaleUITheme.h"

#include "Widgets/Layout/SBorder.h"

FLinearColor FAethervaleUITheme::GetClassColor(const FString& ClassId)
{
	if (ClassId.Equals(TEXT("warrior"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.78f, 0.61f, 0.43f, 1.0f); // WoW Warrior bronze
	}
	if (ClassId.Equals(TEXT("mage"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.25f, 0.78f, 0.92f, 1.0f); // Arcane frost blue
	}
	if (ClassId.Equals(TEXT("cleric"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.96f, 0.92f, 0.68f, 1.0f); // Radiant ivory-gold
	}
	return TextPrimary();
}

FString FAethervaleUITheme::GetClassMonogram(const FString& ClassId)
{
	if (ClassId.Equals(TEXT("warrior"), ESearchCase::IgnoreCase))
	{
		return TEXT("W");
	}
	if (ClassId.Equals(TEXT("mage"), ESearchCase::IgnoreCase))
	{
		return TEXT("M");
	}
	if (ClassId.Equals(TEXT("cleric"), ESearchCase::IgnoreCase))
	{
		return TEXT("C");
	}
	return TEXT("?");
}

FLinearColor FAethervaleUITheme::GetResourceColor(const FString& ResourceType)
{
	if (ResourceType.Equals(TEXT("rage"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.82f, 0.20f, 0.18f, 1.0f);
	}
	if (ResourceType.Equals(TEXT("energy"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.92f, 0.78f, 0.20f, 1.0f);
	}
	// Default: mana sapphire
	return FLinearColor(0.18f, 0.46f, 0.92f, 1.0f);
}

FLinearColor FAethervaleUITheme::GetHostilityColor(const FString& EntityKind, const FString& Archetype)
{
	if (EntityKind.Equals(TEXT("player"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.36f, 0.68f, 0.92f, 1.0f);
	}
	if (Archetype.Contains(TEXT("quest"), ESearchCase::IgnoreCase)
		|| Archetype.Contains(TEXT("vendor"), ESearchCase::IgnoreCase)
		|| Archetype.Contains(TEXT("friendly"), ESearchCase::IgnoreCase)
		|| EntityKind.Equals(TEXT("friendly_npc"), ESearchCase::IgnoreCase))
	{
		return HealthFriendly();
	}
	if (Archetype.Contains(TEXT("dummy"), ESearchCase::IgnoreCase))
	{
		return HealthNeutral();
	}
	return HealthHostile();
}

FLinearColor FAethervaleUITheme::GetItemRarityColor(const FString& Rarity)
{
	if (Rarity.Equals(TEXT("uncommon"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.12f, 0.92f, 0.22f, 1.0f);
	}
	if (Rarity.Equals(TEXT("rare"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.22f, 0.56f, 0.98f, 1.0f);
	}
	if (Rarity.Equals(TEXT("epic"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.68f, 0.28f, 0.94f, 1.0f);
	}
	return TextPrimary();
}

FSlateFontInfo FAethervaleUITheme::MakeFont(int32 Size, bool bBold)
{
	return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", Size);
}

const FSlateBrush* FAethervaleUITheme::WhiteBrush()
{
	return FCoreStyle::Get().GetBrush("WhiteBrush");
}

TSharedRef<SWidget> FAethervaleUITheme::MakeOrnatePanel(
	const TSharedRef<SWidget>& Content,
	FMargin InnerPadding,
	FLinearColor BorderColor,
	FLinearColor BackgroundColor)
{
	return SNew(SBorder)
		.BorderImage(WhiteBrush())
		.BorderBackgroundColor(DarkBevel())
		.Padding(FMargin(1.5f))
		[
			SNew(SBorder)
			.BorderImage(WhiteBrush())
			.BorderBackgroundColor(BorderColor)
			.Padding(FMargin(1.5f))
			[
				SNew(SBorder)
				.BorderImage(WhiteBrush())
				.BorderBackgroundColor(BackgroundColor)
				.Padding(InnerPadding)
				[
					Content
				]
			]
		];
}
