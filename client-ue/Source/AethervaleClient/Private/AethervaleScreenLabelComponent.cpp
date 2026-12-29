#include "AethervaleScreenLabelComponent.h"

#include "AethervaleSettingsSession.h"

#include "CollisionQueryParams.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

UAethervaleScreenLabelComponent::UAethervaleScreenLabelComponent()
{
	SetWidgetSpace(EWidgetSpace::Screen);
	SetDrawAtDesiredSize(true);
	SetPivot(FVector2D(0.5f, 0.5f));
	SetBlendMode(EWidgetBlendMode::Transparent);
	SetBackgroundColor(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetGenerateOverlapEvents(false);
	SetCastShadow(false);
	SetTickWhenOffscreen(false);
	// Labels are display only; never steal mouse clicks from the world or HUD.
	SetWindowFocusable(false);
}

void UAethervaleScreenLabelComponent::BeginPlay()
{
	Super::BeginPlay();
	EnsureSlate();
}

void UAethervaleScreenLabelComponent::EnsureSlate()
{
	if (RootBox.IsValid())
	{
		return;
	}
	RootBox = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
		[
			SAssignNew(NameText, STextBlock)
			.Justification(ETextJustify::Center)
			.Font(FCoreStyle::GetDefaultFontStyle("Bold", NameFontPx))
			.ShadowOffset(FVector2D(1.5f, 1.5f))
			.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.95f))
		]
		+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
		[
			SAssignNew(GuildText, STextBlock)
			.Justification(ETextJustify::Center)
			.Font(FCoreStyle::GetDefaultFontStyle("Bold", NameFontPx))
			.ShadowOffset(FVector2D(1.5f, 1.5f))
			.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.95f))
			.Visibility(EVisibility::Collapsed)
		]
		+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
		[
			SAssignNew(DetailText, STextBlock)
			.Justification(ETextJustify::Center)
			.Font(FCoreStyle::GetDefaultFontStyle("Bold", DetailFontPx))
			.ShadowOffset(FVector2D(1.5f, 1.5f))
			.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.95f))
			.Visibility(EVisibility::Collapsed)
		];
	SetSlateWidget(RootBox);
	ApplyStyle();
}

void UAethervaleScreenLabelComponent::ApplyStyle()
{
	if (!RootBox.IsValid())
	{
		return;
	}
	const FSlateColor Color(FLinearColor::FromSRGBColor(LabelColor));
	if (NameText.IsValid())
	{
		NameText->SetText(FText::FromString(LabelString));
		NameText->SetColorAndOpacity(Color);
		NameText->SetFont(FCoreStyle::GetDefaultFontStyle("Bold", NameFontPx));
	}
	if (GuildText.IsValid())
	{
		GuildText->SetText(FText::FromString(GuildString));
		GuildText->SetColorAndOpacity(Color);
		GuildText->SetFont(FCoreStyle::GetDefaultFontStyle("Bold", NameFontPx));
		GuildText->SetVisibility(bNameplateLayout && !GuildString.IsEmpty() ? EVisibility::HitTestInvisible : EVisibility::Collapsed);
	}
	if (DetailText.IsValid())
	{
		DetailText->SetText(FText::FromString(DetailString));
		DetailText->SetColorAndOpacity(Color);
		DetailText->SetFont(FCoreStyle::GetDefaultFontStyle("Bold", DetailFontPx));
		DetailText->SetVisibility(bNameplateLayout ? EVisibility::HitTestInvisible : EVisibility::Collapsed);
	}
	RootBox->SetRenderOpacity(FMath::Clamp(LabelOpacity, 0.0f, 1.0f));
}

void UAethervaleScreenLabelComponent::SetLabel(const FString& Text, const FColor& Color, int32 FontPx)
{
	bNameplateLayout = false;
	LabelString = Text;
	GuildString.Reset();
	DetailString.Reset();
	LabelColor = Color;
	NameFontPx = FMath::Max(1, FontPx);
	EnsureSlate();
	ApplyStyle();
}

void UAethervaleScreenLabelComponent::SetNameplateLines(const FString& NameLine, const FString& GuildLine, const FString& DetailLine,
	const FColor& Color, int32 InNameFontPx, int32 InDetailFontPx)
{
	bNameplateLayout = true;
	LabelString = NameLine;
	GuildString = GuildLine;
	DetailString = DetailLine;
	LabelColor = Color;
	NameFontPx = FMath::Max(1, InNameFontPx);
	DetailFontPx = FMath::Max(1, InDetailFontPx);
	EnsureSlate();
	ApplyStyle();
}

void UAethervaleScreenLabelComponent::SetLabelOpacity(float Opacity)
{
	LabelOpacity = Opacity;
	ApplyStyle();
}

bool UAethervaleScreenLabelComponent::IsBehindCamera(const FVector& CameraLocation, const FVector& CameraForward, const FVector& AnchorLocation)
{
	return FVector::DotProduct(AnchorLocation - CameraLocation, CameraForward.GetSafeNormal()) <= 0.0f;
}

bool UAethervaleScreenLabelComponent::IsAnchorOccluded(const UWorld* World, const FVector& CameraLocation, const FVector& AnchorLocation, const AActor* Owner)
{
	if (!World)
	{
		return false;
	}
	FCollisionQueryParams Params(SCENE_QUERY_STAT(AethervaleScreenLabelOcclusion), /*bTraceComplex*/ false);
	if (Owner)
	{
		Params.AddIgnoredActor(Owner);
	}
	// The third-person camera sits behind the local player; never let our own body hide labels.
	if (const APlayerController* PC = World->GetFirstPlayerController())
	{
		if (const APawn* Pawn = PC->GetPawn())
		{
			Params.AddIgnoredActor(Pawn);
		}
		if (const AActor* ViewTarget = PC->GetViewTarget())
		{
			Params.AddIgnoredActor(ViewTarget);
		}
	}
	FHitResult Hit;
	return World->LineTraceSingleByChannel(Hit, CameraLocation, AnchorLocation, ECC_Visibility, Params);
}

float UAethervaleScreenLabelComponent::GetInterfaceUiScale()
{
	static float CachedScale = 1.0f;
	static double LastReadSeconds = -1.0;
	const double Now = FPlatformTime::Seconds();
	if (LastReadSeconds < 0.0 || Now - LastReadSeconds > 0.5 || Now < LastReadSeconds)
	{
		CachedScale = FAethervaleUserSettings::LoadUiScale();
		LastReadSeconds = Now;
	}
	return CachedScale;
}
