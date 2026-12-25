#pragma once

#include "CoreMinimal.h"
#include "AethervaleClientTypes.h"
#include "Widgets/SCompoundWidget.h"

class STextBlock;
class SVerticalBox;

/**
 * Collapsible right-side WoW-style Quest Tracker (ADR-0014 Phase 13B):
 * - Displays active quest titles, objective progress counters, and [Ready to Turn In] highlights
 * - State-diffed rebuilds: zero per-frame ClearChildren()/AddSlot() churn
 * - Collapsible header toggle
 */
class AETHERVALECLIENT_API SAethervaleQuestTracker : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleQuestTracker) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void UpdateQuests(const TArray<FAethervaleQuestEntry>& Quests);
	void SetCollapsed(bool bInCollapsed);
	void ToggleCollapsed();

	bool IsCollapsed() const { return bCollapsed; }
	int32 GetTrackedQuestCount() const { return TrackedQuestCount; }
	int32 GetRebuildCount() const { return RebuildCount; }

private:
	static FString ComputeQuestsFingerprint(const TArray<FAethervaleQuestEntry>& Quests);

	bool bCollapsed = false;
	int32 TrackedQuestCount = 0;
	int32 RebuildCount = 0;
	FString LastFingerprint;

	TSharedPtr<STextBlock> HeaderBlock;
	TSharedPtr<STextBlock> CollapseGlyphBlock;
	TSharedPtr<SVerticalBox> QuestListBox;
};
