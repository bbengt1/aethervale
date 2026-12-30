#include "AethervaleScreenLabelComponent.h"

#include "AethervaleSettingsSession.h"

#include "CollisionQueryParams.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Styling/CoreStyle.h"
#include "Types/SlateStructs.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/SlateRenderer.h"
#include "Widgets/Layout/SBox.h"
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

namespace
{
	TSharedPtr<FSlateFontMeasure> GetLabelFontMeasure()
	{
		if (FSlateApplication::IsInitialized() && FSlateApplication::Get().GetRenderer())
		{
			return FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
		}
		return nullptr;
	}

	// Keep UTF-16 surrogate pairs together (Windows and macOS use UTF-16).
	int32 NextCharBoundary(const FString& S, int32 Index)
	{
		const uint32 C = static_cast<uint32>(S[Index]);
		if (C >= 0xD800 && C <= 0xDBFF && Index + 1 < S.Len())
		{
			const uint32 D = static_cast<uint32>(S[Index + 1]);
			if (D >= 0xDC00 && D <= 0xDFFF)
			{
				return Index + 2;
			}
		}
		return Index + 1;
	}

	void RemoveLastCharacter(FString& S)
	{
		if (S.IsEmpty())
		{
			return;
		}
		int32 Len = S.Len() - 1;
		const uint32 C = static_cast<uint32>(S[Len]);
		if (C >= 0xDC00 && C <= 0xDFFF && Len > 0)
		{
			const uint32 P = static_cast<uint32>(S[Len - 1]);
			if (P >= 0xD800 && P <= 0xDBFF)
			{
				--Len;
			}
		}
		S.LeftInline(Len);
	}
}

void UAethervaleScreenLabelComponent::SetWrappedLabel(const FString& Text, const FColor& Color, int32 FontPx, float MaxWidth, int32 MaxLines)
{
	const int32 FontSize = FMath::Max(1, FontPx);
	WrapWidth = FMath::Max(1.0f, MaxWidth);
	const int32 LineLimit = FMath::Max(1, MaxLines);
	const FSlateFontInfo Font = FCoreStyle::GetDefaultFontStyle("Bold", FontSize);
	const TSharedPtr<FSlateFontMeasure> FontMeasure = GetLabelFontMeasure();

	// Leave room for the text shadow and small DPI rounding differences in Slate's layout.
	const float TextWidth = FMath::Max(1.0f, WrapWidth - 8.0f);
	auto Measure = [&](const FString& S) -> float
	{
		if (FontMeasure.IsValid())
		{
			return static_cast<float>(FontMeasure->Measure(FStringView(S), Font, 1.0f).X);
		}
		return static_cast<float>(S.Len()) * static_cast<float>(FontSize);
	};

	TArray<FString> Lines;
	FString Current;
	auto AddWord = [&](const FString& Word)
	{
		const FString Candidate = Current.IsEmpty() ? Word : Current + TEXT(" ") + Word;
		if (Measure(Candidate) <= TextWidth)
		{
			Current = Candidate;
			return;
		}
		if (!Current.IsEmpty())
		{
			Lines.Add(Current);
			Current.Reset();
		}
		if (Measure(Word) <= TextWidth)
		{
			Current = Word;
			return;
		}
		// A single oversized word (or an unbroken string) has to break between characters.
		int32 Start = 0;
		while (Start < Word.Len())
		{
			int32 End = NextCharBoundary(Word, Start);
			while (End < Word.Len())
			{
				const int32 Next = NextCharBoundary(Word, End);
				if (Measure(Word.Mid(Start, Next - Start)) > TextWidth)
				{
					break;
				}
				End = Next;
			}
			if (End >= Word.Len())
			{
				Current = Word.Mid(Start, End - Start);
			}
			else
			{
				Lines.Add(Word.Mid(Start, End - Start));
			}
			Start = End;
			if (Lines.Num() > LineLimit)
			{
				return;
			}
		}
	};

	FString Word;
	for (int32 i = 0; i < Text.Len() && Lines.Num() <= LineLimit; ++i)
	{
		const TCHAR Ch = Text[i];
		if (FChar::IsWhitespace(Ch))
		{
			if (!Word.IsEmpty())
			{
				AddWord(Word);
				Word.Reset();
			}
			if (Ch == TEXT('\n') && !Current.IsEmpty())
			{
				Lines.Add(Current);
				Current.Reset();
			}
		}
		else
		{
			Word.AppendChar(Ch);
		}
	}
	if (!Word.IsEmpty() && Lines.Num() <= LineLimit)
	{
		AddWord(Word);
	}
	if (!Current.IsEmpty())
	{
		Lines.Add(Current);
	}

	FString Display = Text;
	if (Lines.Num() > LineLimit)
	{
		Lines.SetNum(LineLimit);
		FString& Last = Lines.Last();
		const FString Ellipsis(TEXT("\u2026"));
		while (!Last.IsEmpty() && Measure(Last + Ellipsis) > TextWidth)
		{
			int32 Space = INDEX_NONE;
			if (Last.FindLastChar(TEXT(' '), Space) && Space > 0)
			{
				Last.LeftInline(Space);
			}
			else
			{
				RemoveLastCharacter(Last);
			}
			Last.TrimEndInline();
		}
		Last += Ellipsis;
		Display = FString::Join(Lines, TEXT("\n"));
	}
	else if (Lines.Num() > 1)
	{
		Display = FString::Join(Lines, TEXT("\n"));
	}

	SetLabel(Display, Color, FontSize);
}

void UAethervaleScreenLabelComponent::SetBottomAnchoredSpacing(float Spacing)
{
	EnsureSlate();
	const float NewSpacing = FMath::Max(0.0f, Spacing);
	if (!BottomSpacer.IsValid())
	{
		RootBox->AddSlot().AutoHeight().HAlign(HAlign_Center)
		[
			SAssignNew(BottomSpacer, SBox)
			.HeightOverride(FOptionalSize(NewSpacing))
			.Visibility(EVisibility::HitTestInvisible)
		];
		BottomSpacing = NewSpacing;
		SetPivot(FVector2D(0.5f, 1.0f));
	}
	else if (!FMath::IsNearlyEqual(BottomSpacing, NewSpacing, 0.25f))
	{
		BottomSpacing = NewSpacing;
		BottomSpacer->SetHeightOverride(FOptionalSize(NewSpacing));
	}
}

FVector2D UAethervaleScreenLabelComponent::MeasureLabelSize() const
{
	if (!RootBox.IsValid())
	{
		return FVector2D::ZeroVector;
	}
	RootBox->SlatePrepass(1.0f);
	return FVector2D(RootBox->GetDesiredSize());
}

FVector2D UAethervaleScreenLabelComponent::MeasureMainTextSize() const
{
	if (!NameText.IsValid())
	{
		return FVector2D::ZeroVector;
	}
	NameText->SlatePrepass(1.0f);
	return FVector2D(NameText->GetDesiredSize());
}

FString UAethervaleScreenLabelComponent::GetRenderedText() const
{
	return NameText.IsValid() ? NameText->GetText().ToString() : FString();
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
		if (WrapWidth > 0.0f)
		{
			// Fixed width: the widget component draws at desired size, so there is no parent constraint.
			NameText->SetWrapTextAt(FMath::Max(1.0f, WrapWidth - 4.0f));
		}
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
	if (World->LineTraceSingleByChannel(Hit, CameraLocation, AnchorLocation, ECC_Visibility, Params))
	{
		return true;
	}
	// Kingsmarket walls, roofs and the invisible blockers left by the HD kit swap block only the camera
	// channel, so a label behind them is hidden too (#240).
	return World->LineTraceSingleByChannel(Hit, CameraLocation, AnchorLocation, ECC_Camera, Params);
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
