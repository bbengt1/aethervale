#pragma once

#include "CoreMinimal.h"
#include "Fonts/SlateFontInfo.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Layout/SBorder.h"

/**
 * Centralized World of Warcraft-inspired fantasy palette, typography, and ornate
 * frame helpers for pure C++ Slate UI (ADR-0014 Phase 13A).
 */
struct AETHERVALECLIENT_API FAethervaleUITheme
{
	// Panel & trim palette
	static FLinearColor ObsidianBg()      { return FLinearColor(0.055f, 0.062f, 0.088f, 0.92f); }
	static FLinearColor ObsidianInner()   { return FLinearColor(0.032f, 0.038f, 0.056f, 0.95f); }
	static FLinearColor ObsidianBarTrack(){ return FLinearColor(0.025f, 0.028f, 0.042f, 0.96f); }
	static FLinearColor HeaderBg()        { return FLinearColor(0.095f, 0.085f, 0.068f, 0.95f); }
	static FLinearColor GoldTrim()        { return FLinearColor(0.76f,  0.60f,  0.26f,  1.0f); }
	static FLinearColor GoldTrimBright()  { return FLinearColor(0.95f,  0.81f,  0.40f,  1.0f); }
	static FLinearColor GoldTrimMuted()   { return FLinearColor(0.46f,  0.37f,  0.19f,  0.90f); }
	static FLinearColor DarkBevel()       { return FLinearColor(0.015f, 0.015f, 0.022f, 0.98f); }

	static FLinearColor QuitButton()      { return FLinearColor(0.62f, 0.10f, 0.09f, 0.98f); }

	// Text hierarchy
	static FLinearColor TextPrimary()     { return FLinearColor(0.95f,  0.93f,  0.87f,  1.0f); }
	static FLinearColor TextGold()        { return FLinearColor(0.96f,  0.83f,  0.42f,  1.0f); }
	static FLinearColor TextMuted()       { return FLinearColor(0.70f,  0.71f,  0.76f,  1.0f); }
	static FLinearColor TextDanger()      { return FLinearColor(0.95f,  0.34f,  0.30f,  1.0f); }
	static FLinearColor TextSuccess()     { return FLinearColor(0.36f,  0.88f,  0.48f,  1.0f); }

	// Vitals & bars
	static FLinearColor HealthFill()      { return FLinearColor(0.16f,  0.68f,  0.24f,  1.0f); }
	static FLinearColor HealthHostile()   { return FLinearColor(0.80f,  0.18f,  0.16f,  1.0f); }
	static FLinearColor HealthFriendly()  { return FLinearColor(0.20f,  0.74f,  0.34f,  1.0f); }
	static FLinearColor HealthNeutral()   { return FLinearColor(0.88f,  0.72f,  0.18f,  1.0f); }
	static FLinearColor XpFill()          { return FLinearColor(0.48f,  0.25f,  0.84f,  1.0f); }
	static FLinearColor CastBarFill()     { return FLinearColor(0.92f,  0.66f,  0.16f,  1.0f); }

	// Cooldown & state tints
	static FLinearColor CooldownSweep()   { return FLinearColor(0.02f,  0.03f,  0.06f,  0.74f); }
	static FLinearColor OutOfManaTint()   { return FLinearColor(0.20f,  0.36f,  0.86f,  0.55f); }
	static FLinearColor OutOfRangeTint()  { return FLinearColor(0.72f,  0.16f,  0.16f,  0.48f); }

	static FLinearColor GetClassColor(const FString& ClassId);
	static FString GetClassMonogram(const FString& ClassId);
	static FLinearColor GetResourceColor(const FString& ResourceType);
	static FLinearColor GetHostilityColor(const FString& EntityKind, const FString& Archetype);
	static FLinearColor GetItemRarityColor(const FString& Rarity);

	static FSlateFontInfo MakeFont(int32 Size, bool bBold = false);
	static const FSlateBrush* WhiteBrush();

	/** Wrap a widget in an ornate double-beveled obsidian + gold-trimmed fantasy frame. */
	static TSharedRef<SWidget> MakeOrnatePanel(
		const TSharedRef<SWidget>& Content,
		FMargin InnerPadding = FMargin(10.0f, 8.0f),
		FLinearColor BorderColor = GoldTrim(),
		FLinearColor BackgroundColor = ObsidianBg());
};
