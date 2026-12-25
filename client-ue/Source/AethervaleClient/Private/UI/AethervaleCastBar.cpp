#include "UI/AethervaleCastBar.h"

#include "UI/AethervaleUITheme.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

void SAethervaleCastBar::Construct(const FArguments& InArgs)
{
	SetVisibility(EVisibility::Collapsed);

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(300.0f)
		[
			FAethervaleUITheme::MakeOrnatePanel(
				SNew(SBox)
				.HeightOverride(20.0f)
				[
					SNew(SOverlay)
					+ SOverlay::Slot()
					[
						SAssignNew(ProgressBar, SProgressBar)
						.Percent(0.0f)
						.FillColorAndOpacity(FAethervaleUITheme::CastBarFill())
					]
					+ SOverlay::Slot()
					.HAlign(HAlign_Left)
					.VAlign(VAlign_Center)
					.Padding(FMargin(8.0f, 0.0f))
					[
						SAssignNew(SpellNameBlock, STextBlock)
						.Font(FAethervaleUITheme::MakeFont(9, true))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
						.ShadowOffset(FVector2D(1.0f, 1.0f))
						.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.9f))
					]
					+ SOverlay::Slot()
					.HAlign(HAlign_Right)
					.VAlign(VAlign_Center)
					.Padding(FMargin(8.0f, 0.0f))
					[
						SAssignNew(RemainingTimeBlock, STextBlock)
						.Font(FAethervaleUITheme::MakeFont(9, true))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
						.ShadowOffset(FVector2D(1.0f, 1.0f))
						.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.9f))
					]
				],
				FMargin(2.0f),
				FAethervaleUITheme::GoldTrimBright(),
				FAethervaleUITheme::ObsidianBarTrack())
		]
	];
}

void SAethervaleCastBar::StartCast(const FString& SpellName, float DurationSec)
{
	if (DurationSec <= 0.01f)
	{
		CancelCast();
		return;
	}
	bCasting = true;
	ActiveSpellName = SpellName;
	CastElapsedSec = 0.0f;
	CastDurationSec = DurationSec;

	if (SpellNameBlock.IsValid())
	{
		SpellNameBlock->SetText(FText::FromString(ActiveSpellName));
	}
	if (ProgressBar.IsValid())
	{
		ProgressBar->SetPercent(0.0f);
	}
	if (RemainingTimeBlock.IsValid())
	{
		RemainingTimeBlock->SetText(FText::FromString(FString::Printf(TEXT("%.1fs"), CastDurationSec)));
	}
	SetVisibility(EVisibility::Visible);
}

void SAethervaleCastBar::TickCast(float DeltaSeconds)
{
	if (!bCasting)
	{
		return;
	}
	CastElapsedSec += FMath::Max(0.0f, DeltaSeconds);
	if (CastElapsedSec >= CastDurationSec)
	{
		CancelCast();
		return;
	}
	const float Fraction = GetProgressFraction();
	const float Remaining = FMath::Max(0.0f, CastDurationSec - CastElapsedSec);
	if (ProgressBar.IsValid())
	{
		ProgressBar->SetPercent(Fraction);
	}
	if (RemainingTimeBlock.IsValid())
	{
		RemainingTimeBlock->SetText(FText::FromString(FString::Printf(TEXT("%.1fs"), Remaining)));
	}
}

void SAethervaleCastBar::CancelCast()
{
	bCasting = false;
	CastElapsedSec = 0.0f;
	CastDurationSec = 0.0f;
	SetVisibility(EVisibility::Collapsed);
}

float SAethervaleCastBar::GetProgressFraction() const
{
	if (!bCasting || CastDurationSec <= 0.001f)
	{
		return 0.0f;
	}
	return FMath::Clamp(CastElapsedSec / CastDurationSec, 0.0f, 1.0f);
}
