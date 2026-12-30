#include "UI/AethervaleZoneBanner.h"

#include "UI/AethervaleUITheme.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

void FAethervaleZoneBannerState::Show(int32 InZoneId, const FString& InZoneName)
{
	bActive = true;
	ElapsedSeconds = 0.0f;
	ZoneId = InZoneId;
	ZoneName = InZoneName.TrimStartAndEnd();
	if (ZoneName.IsEmpty())
	{
		ZoneName = FString::Printf(TEXT("Zone %d"), InZoneId);
	}
	Subtitle = MakeSubtitle(InZoneId);
}

void FAethervaleZoneBannerState::Advance(float DeltaSeconds)
{
	if (!bActive)
	{
		return;
	}
	if (FMath::IsFinite(DeltaSeconds) && DeltaSeconds > 0.0f)
	{
		ElapsedSeconds += DeltaSeconds;
	}
	if (ElapsedSeconds >= TotalSeconds)
	{
		bActive = false;
	}
}

void FAethervaleZoneBannerState::Hide()
{
	bActive = false;
	ElapsedSeconds = 0.0f;
}

float FAethervaleZoneBannerState::ComputeAlpha(float ElapsedSeconds)
{
	if (!FMath::IsFinite(ElapsedSeconds) || ElapsedSeconds <= 0.0f || ElapsedSeconds >= TotalSeconds)
	{
		return 0.0f;
	}
	if (ElapsedSeconds < FadeInSeconds)
	{
		return ElapsedSeconds / FadeInSeconds;
	}
	const float FadeOutStart = FadeInSeconds + HoldSeconds;
	if (ElapsedSeconds < FadeOutStart)
	{
		return 1.0f;
	}
	return FMath::Clamp((TotalSeconds - ElapsedSeconds) / FadeOutSeconds, 0.0f, 1.0f);
}

bool FAethervaleZoneBannerState::ShouldShowOnEnterWorld(bool bReconnect, bool bShowReconnect)
{
	return !bReconnect || bShowReconnect;
}

FString FAethervaleZoneBannerState::MakeSubtitle(int32 InZoneId)
{
	return FString::Printf(TEXT("Zone %d"), InZoneId);
}

void SAethervaleZoneBanner::Construct(const FArguments& InArgs)
{
	SetVisibility(EVisibility::HitTestInvisible);

	FSlateFontInfo NameFont = FAethervaleUITheme::MakeFont(40, true);
	NameFont.OutlineSettings.OutlineSize = 2;
	NameFont.OutlineSettings.OutlineColor = FLinearColor(0.0f, 0.0f, 0.0f, 0.95f);

	FSlateFontInfo SubtitleFont = FAethervaleUITheme::MakeFont(18, false);
	SubtitleFont.OutlineSettings.OutlineSize = 2;
	SubtitleFont.OutlineSettings.OutlineColor = FLinearColor(0.0f, 0.0f, 0.0f, 0.95f);

	ChildSlot
	[
		SNew(SVerticalBox)
		.Visibility(EVisibility::HitTestInvisible)
		+ SVerticalBox::Slot()
		.AutoHeight()
		.HAlign(HAlign_Center)
		[
			SAssignNew(NameBlock, STextBlock)
			.Font(NameFont)
			.ColorAndOpacity(FSlateColor(FLinearColor(1.0f, 0.93f, 0.72f, 1.0f)))
			.ShadowOffset(FVector2D(2.0f, 2.0f))
			.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.9f))
			.Justification(ETextJustify::Center)
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.HAlign(HAlign_Center)
		.Padding(0.0f, 2.0f, 0.0f, 0.0f)
		[
			SAssignNew(SubtitleBlock, STextBlock)
			.Font(SubtitleFont)
			.ColorAndOpacity(FSlateColor(FLinearColor(0.96f, 0.83f, 0.42f, 1.0f)))
			.ShadowOffset(FVector2D(1.5f, 1.5f))
			.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.9f))
			.Justification(ETextJustify::Center)
		]
	];

	Refresh();
}

void SAethervaleZoneBanner::ShowZone(int32 ZoneId, const FString& ZoneName)
{
	State.Show(ZoneId, ZoneName);
	Refresh();
}

void SAethervaleZoneBanner::HideBanner()
{
	State.Hide();
	Refresh();
}

void SAethervaleZoneBanner::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	if (State.IsVisible())
	{
		State.Advance(InDeltaTime);
		Refresh();
	}
}

void SAethervaleZoneBanner::Refresh()
{
	if (NameBlock.IsValid())
	{
		NameBlock->SetText(FText::FromString(State.ZoneName));
	}
	if (SubtitleBlock.IsValid())
	{
		SubtitleBlock->SetText(FText::FromString(State.Subtitle));
	}
	SetRenderOpacity(State.GetAlpha());
	// Collapsed while idle so the hidden text takes no space and is never drawn.
	SetVisibility(State.IsVisible() ? EVisibility::HitTestInvisible : EVisibility::Collapsed);
}
