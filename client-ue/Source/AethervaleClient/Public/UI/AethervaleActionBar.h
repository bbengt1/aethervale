#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

DECLARE_DELEGATE_OneParam(FAethervaleActionSlotClicked, int32 /*SlotIndex*/);

struct AETHERVALECLIENT_API FAethervaleActionSlotView
{
	FString Keybind;
	FString AbilityId;
	FString DisplayName;
	FString ShortGlyph;
	double RemainingCooldownSec = 0.0;
	double TotalCooldownSec = 0.0;
	bool bRequiresTarget = false;
	bool bHasValidTarget = true;
	bool bOutOfResource = false;
	bool bOutOfRange = false;
	bool bAssigned = false;
	FLinearColor AccentColor = FLinearColor(0.76f, 0.60f, 0.26f, 1.0f);
};

/**
 * Single action slot with custom Slate OnPaint cooldown sweep, keybind badge,
 * out-of-mana / out-of-range tinting, and styled hover tooltip (ADR-0014 Phase 13A).
 */
class AETHERVALECLIENT_API SAethervaleActionSlot : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleActionSlot)
		: _SlotIndex(0)
	{}
		SLATE_ARGUMENT(int32, SlotIndex)
		SLATE_EVENT(FAethervaleActionSlotClicked, OnSlotClicked)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void UpdateSlot(const FAethervaleActionSlotView& InView);

	/** Pure testable cooldown sweep fraction: 0.0 when ready, 1.0 at full cooldown. */
	static float ComputeCooldownSweepFraction(double RemainingSec, double TotalCooldownSec);

	virtual int32 OnPaint(
		const FPaintArgs& Args,
		const FGeometry& AllottedGeometry,
		const FSlateRect& MyCullingRect,
		FSlateWindowElementList& OutDrawElements,
		int32 LayerId,
		const FWidgetStyle& InWidgetStyle,
		bool bParentEnabled) const override;

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:
	int32 SlotIndex = 0;
	FAethervaleActionSlotClicked OnSlotClicked;
#if WITH_DEV_AUTOMATION_TESTS
	friend struct FAethervaleTalkPlanarDistanceTestAccess;
#endif
	FAethervaleActionSlotView View;

	TSharedPtr<STextBlock> KeybindBlock;
	TSharedPtr<STextBlock> GlyphBlock;
	TSharedPtr<STextBlock> NameBlock;
	TSharedPtr<STextBlock> CooldownBlock;
	TSharedPtr<STextBlock> TooltipTitleBlock;
	TSharedPtr<STextBlock> TooltipBodyBlock;
};

/**
 * Bottom-center WoW-style ornate Action Bar with gold end-caps and 5 ability slots.
 */
class AETHERVALECLIENT_API SAethervaleActionBar : public SCompoundWidget
{
public:
	static constexpr int32 NumSlots = 5;

	SLATE_BEGIN_ARGS(SAethervaleActionBar) {}
		SLATE_EVENT(FAethervaleActionSlotClicked, OnSlotClicked)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void UpdateSlots(const TArray<FAethervaleActionSlotView>& SlotViews);

	int32 GetSlotCount() const { return Slots.Num(); }

private:
#if WITH_DEV_AUTOMATION_TESTS
	friend struct FAethervaleTalkPlanarDistanceTestAccess;
#endif
	TArray<TSharedPtr<SAethervaleActionSlot>> Slots;
};
