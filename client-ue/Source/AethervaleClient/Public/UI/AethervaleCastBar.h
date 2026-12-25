#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class SProgressBar;
class STextBlock;

/**
 * Dedicated WoW-style spell cast bar (ADR-0014 Phase 13A).
 * Collapses automatically when idle and smoothly tracks spell cast progress.
 */
class AETHERVALECLIENT_API SAethervaleCastBar : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleCastBar) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void StartCast(const FString& SpellName, float DurationSec);
	void TickCast(float DeltaSeconds);
	void CancelCast();

	bool IsCasting() const { return bCasting; }
	float GetProgressFraction() const;

private:
	bool bCasting = false;
	FString ActiveSpellName;
	float CastElapsedSec = 0.0f;
	float CastDurationSec = 0.0f;

	TSharedPtr<SProgressBar> ProgressBar;
	TSharedPtr<STextBlock> SpellNameBlock;
	TSharedPtr<STextBlock> RemainingTimeBlock;
};
