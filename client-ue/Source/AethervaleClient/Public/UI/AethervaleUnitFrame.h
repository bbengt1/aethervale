#pragma once

#include "CoreMinimal.h"
#include "AethervaleClientTypes.h"
#include "Widgets/SCompoundWidget.h"

class SBorder;
class SHorizontalBox;
class SProgressBar;
class STextBlock;

/**
 * Ornate WoW-style Player or Target Unit Frame (ADR-0014 Phase 13A):
 * - Class/hostility crest badge + Level pill
 * - Nameplate header (+ optional Clear Target button)
 * - HP bar with numeric overlay (and DEAD state)
 * - Resource (Mana/Rage) bar + XP bar (Player mode)
 * - Live Buff / Debuff timer icon strip (zero per-frame widget-tree rebuilds)
 */
class AETHERVALECLIENT_API SAethervaleUnitFrame : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleUnitFrame)
		: _bIsPlayerFrame(true)
	{}
		SLATE_ARGUMENT(bool, bIsPlayerFrame)
		SLATE_EVENT(FSimpleDelegate, OnClearTargetClicked)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	/** Update Player frame from authoritative local entity state. */
	void UpdatePlayerState(const FAethervaleEntityState& SelfState);

	/** Update Target frame from structured target fields. */
	void UpdateTargetState(
		bool bHasTarget,
		const FString& DisplayName,
		int32 Level,
		const FString& EntityKind,
		const FString& Archetype,
		int32 Hp,
		int32 MaxHp,
		const FString& StateText,
		const TArray<FAethervaleStatusEffect>& Effects);

	/** Legacy fallback updater for plain target summary line. */
	void UpdateTargetSummaryFallback(bool bHasTarget, const FString& TargetLine, float TargetHpFraction);

	int32 GetVisibleEffectBadgeCount() const { return CachedEffectIds.Num(); }

private:
	void UpdateEffectsStrip(const TArray<FAethervaleStatusEffect>& Effects);
	static FString FormatEffectShortLabel(const FString& EffectId);
	static bool IsDebuffEffect(const FString& EffectId);

	bool bIsPlayerFrame = true;
	FSimpleDelegate OnClearTargetClicked;

	TSharedPtr<SBorder> CrestBorder;
	TSharedPtr<STextBlock> CrestGlyphBlock;
	TSharedPtr<STextBlock> LevelBadgeBlock;
	TSharedPtr<STextBlock> NameBlock;
	TSharedPtr<STextBlock> SubTitleBlock;

	TSharedPtr<SProgressBar> HpBar;
	TSharedPtr<STextBlock> HpOverlayBlock;

	TSharedPtr<SProgressBar> ResourceBar;
	TSharedPtr<STextBlock> ResourceOverlayBlock;

	TSharedPtr<SProgressBar> XpBar;
	TSharedPtr<STextBlock> XpOverlayBlock;

	TSharedPtr<SHorizontalBox> EffectsRow;
	TArray<FString> CachedEffectIds;
	TArray<TSharedPtr<STextBlock>> EffectTimerBlocks;
};
