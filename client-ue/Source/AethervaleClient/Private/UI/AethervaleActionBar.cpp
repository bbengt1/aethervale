#include "UI/AethervaleActionBar.h"

#include "Rendering/DrawElements.h"
#include "UI/AethervaleUITheme.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SToolTip.h"
#include "Widgets/Text/STextBlock.h"

float SAethervaleActionSlot::ComputeCooldownSweepFraction(double RemainingSec, double TotalCooldownSec)
{
	if (RemainingSec <= 0.0 || TotalCooldownSec <= 0.001)
	{
		return 0.0f;
	}
	return static_cast<float>(FMath::Clamp(RemainingSec / TotalCooldownSec, 0.0, 1.0));
}

void SAethervaleActionSlot::Construct(const FArguments& InArgs)
{
	SlotIndex = InArgs._SlotIndex;
	OnSlotClicked = InArgs._OnSlotClicked;

	// Styled hover tooltip
	SetToolTip(
		SNew(SToolTip)
		.BorderImage(FAethervaleUITheme::WhiteBrush())
		[
			FAethervaleUITheme::MakeOrnatePanel(
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 0.0f, 0.0f, 3.0f)
				[
					SAssignNew(TooltipTitleBlock, STextBlock)
					.Font(FAethervaleUITheme::MakeFont(10, true))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
					.Text(FText::FromString(TEXT("Empty Slot")))
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SAssignNew(TooltipBodyBlock, STextBlock)
					.Font(FAethervaleUITheme::MakeFont(9, false))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
					.WrapTextAt(240.0f)
					.Text(FText::FromString(TEXT("No ability bound.")))
				],
				FMargin(8.0f, 6.0f),
				FAethervaleUITheme::GoldTrim(),
				FAethervaleUITheme::ObsidianInner())
		]);

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(FAethervaleUITheme::WhiteBrush())
		.BorderBackgroundColor(FAethervaleUITheme::DarkBevel())
		.Padding(FMargin(1.0f))
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrimMuted())
			.Padding(FMargin(1.5f))
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
				[
					SNew(SBox)
					.WidthOverride(64.0f)
					.HeightOverride(58.0f)
					[
						SNew(SOverlay)
						// Center glyph & short name
						+ SOverlay::Slot()
						.HAlign(HAlign_Center)
						.VAlign(VAlign_Center)
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot()
							.AutoHeight()
							.HAlign(HAlign_Center)
							[
								SAssignNew(GlyphBlock, STextBlock)
								.Font(FAethervaleUITheme::MakeFont(14, true))
								.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
								.Text(FText::FromString(TEXT("-")))
							]
							+ SVerticalBox::Slot()
							.AutoHeight()
							.HAlign(HAlign_Center)
							.Padding(2.0f, 2.0f, 2.0f, 0.0f)
							[
								SAssignNew(NameBlock, STextBlock)
								.Font(FAethervaleUITheme::MakeFont(7, false))
								.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
								.Text(FText::GetEmpty())
							]
						]
						// Top-left keybind badge
						+ SOverlay::Slot()
						.HAlign(HAlign_Left)
						.VAlign(VAlign_Top)
						.Padding(FMargin(3.0f, 2.0f))
						[
							SAssignNew(KeybindBlock, STextBlock)
							.Font(FAethervaleUITheme::MakeFont(8, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
							.ShadowOffset(FVector2D(1.0f, 1.0f))
							.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.9f))
							.Text(FText::FromString(FString::Printf(TEXT("%d"), SlotIndex + 1)))
						]
						// Centered cooldown countdown
						+ SOverlay::Slot()
						.HAlign(HAlign_Center)
						.VAlign(VAlign_Center)
						[
							SAssignNew(CooldownBlock, STextBlock)
							.Font(FAethervaleUITheme::MakeFont(13, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::GoldTrimBright()))
							.ShadowOffset(FVector2D(1.0f, 1.0f))
							.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.95f))
							.Visibility(EVisibility::Collapsed)
						]
					]
				]
			]
		]
	];
}

void SAethervaleActionSlot::UpdateSlot(const FAethervaleActionSlotView& InView)
{
	View = InView;
	if (KeybindBlock.IsValid())
	{
		KeybindBlock->SetText(FText::FromString(View.Keybind.IsEmpty() ? FString::Printf(TEXT("%d"), SlotIndex + 1) : View.Keybind));
	}
	if (GlyphBlock.IsValid())
	{
		GlyphBlock->SetText(FText::FromString(View.bAssigned ? View.ShortGlyph : TEXT("-")));
		GlyphBlock->SetColorAndOpacity(FSlateColor(View.bAssigned ? View.AccentColor : FAethervaleUITheme::TextMuted()));
	}
	if (NameBlock.IsValid())
	{
		FString Short = View.DisplayName;
		if (Short.Len() > 9)
		{
			Short = Short.Left(8) + TEXT(".");
		}
		NameBlock->SetText(FText::FromString(View.bAssigned ? Short : TEXT("")));
	}

	const bool bOnCooldown = View.bAssigned && View.RemainingCooldownSec > 0.05;
	if (CooldownBlock.IsValid())
	{
		CooldownBlock->SetVisibility(bOnCooldown ? EVisibility::Visible : EVisibility::Collapsed);
		if (bOnCooldown)
		{
			CooldownBlock->SetText(FText::FromString(FString::Printf(TEXT("%.1f"), View.RemainingCooldownSec)));
		}
	}

	if (TooltipTitleBlock.IsValid() && TooltipBodyBlock.IsValid())
	{
		if (View.bAssigned)
		{
			TooltipTitleBlock->SetText(FText::FromString(FString::Printf(TEXT("[%s] %s"), *View.Keybind, *View.DisplayName)));
			FString Body = FString::Printf(
				TEXT("Cooldown: %.1fs\nTarget: %s"),
				View.TotalCooldownSec,
				View.bRequiresTarget ? TEXT("Requires Target") : TEXT("Self / Area"));
			if (bOnCooldown)
			{
				Body += FString::Printf(TEXT("\nReady in %.1fs"), View.RemainingCooldownSec);
			}
			else if (View.bOutOfResource)
			{
				Body += TEXT("\nNot enough resource");
			}
			else if (View.bOutOfRange)
			{
				Body += TEXT("\nTarget out of range");
			}
			else if (View.bRequiresTarget && !View.bHasValidTarget)
			{
				Body += TEXT("\nSelect a target (Tab or Click)");
			}
			TooltipBodyBlock->SetText(FText::FromString(Body));
		}
		else
		{
			TooltipTitleBlock->SetText(FText::FromString(FString::Printf(TEXT("[%d] Empty Slot"), SlotIndex + 1)));
			TooltipBodyBlock->SetText(FText::FromString(TEXT("Reserved for future class abilities.")));
		}
	}
}

int32 SAethervaleActionSlot::OnPaint(
	const FPaintArgs& Args,
	const FGeometry& AllottedGeometry,
	const FSlateRect& MyCullingRect,
	FSlateWindowElementList& OutDrawElements,
	int32 LayerId,
	const FWidgetStyle& InWidgetStyle,
	bool bParentEnabled) const
{
	int32 OutLayer = SCompoundWidget::OnPaint(
		Args, AllottedGeometry, MyCullingRect, OutDrawElements, LayerId, InWidgetStyle, bParentEnabled);

	if (!View.bAssigned)
	{
		return OutLayer;
	}

	const FVector2D Size = AllottedGeometry.GetLocalSize();
	const FSlateBrush* Brush = FAethervaleUITheme::WhiteBrush();

	// Out-of-mana or out-of-range state tint
	if (View.bOutOfResource)
	{
		++OutLayer;
		FSlateDrawElement::MakeBox(
			OutDrawElements,
			OutLayer,
			AllottedGeometry.ToPaintGeometry(Size, FSlateLayoutTransform()),
			Brush,
			ESlateDrawEffect::None,
			FAethervaleUITheme::OutOfManaTint());
	}
	else if (View.bOutOfRange || (View.bRequiresTarget && !View.bHasValidTarget))
	{
		++OutLayer;
		FSlateDrawElement::MakeBox(
			OutDrawElements,
			OutLayer,
			AllottedGeometry.ToPaintGeometry(Size, FSlateLayoutTransform()),
			Brush,
			ESlateDrawEffect::None,
			FAethervaleUITheme::OutOfRangeTint());
	}

	// Custom cooldown sweep overlay + bright gold sweep edge
	const float SweepFrac = ComputeCooldownSweepFraction(View.RemainingCooldownSec, View.TotalCooldownSec);
	if (SweepFrac > 0.0f)
	{
		const float SweepHeight = Size.Y * SweepFrac;
		const float SweepTop = Size.Y - SweepHeight;
		++OutLayer;
		FSlateDrawElement::MakeBox(
			OutDrawElements,
			OutLayer,
			AllottedGeometry.ToPaintGeometry(
				FVector2D(Size.X, SweepHeight),
				FSlateLayoutTransform(FVector2D(0.0f, SweepTop))),
			Brush,
			ESlateDrawEffect::None,
			FAethervaleUITheme::CooldownSweep());

		++OutLayer;
		FSlateDrawElement::MakeBox(
			OutDrawElements,
			OutLayer,
			AllottedGeometry.ToPaintGeometry(
				FVector2D(Size.X, 2.0f),
				FSlateLayoutTransform(FVector2D(0.0f, SweepTop))),
			Brush,
			ESlateDrawEffect::None,
			FAethervaleUITheme::GoldTrimBright());
	}

	return OutLayer;
}

FReply SAethervaleActionSlot::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	if (MouseEvent.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		if (View.bAssigned)
		{
			OnSlotClicked.ExecuteIfBound(SlotIndex);
		}
		return FReply::Handled();
	}
	return FReply::Handled();
}

void SAethervaleActionBar::Construct(const FArguments& InArgs)
{
	TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox);

	// Left ornate gold end-cap
	Row->AddSlot()
	.AutoWidth()
	.VAlign(VAlign_Fill)
	.Padding(0.0f, 0.0f, 6.0f, 0.0f)
	[
		SNew(SBorder)
		.BorderImage(FAethervaleUITheme::WhiteBrush())
		.BorderBackgroundColor(FAethervaleUITheme::GoldTrim())
		.Padding(FMargin(1.0f))
		[
			SNew(SBox)
			.WidthOverride(10.0f)
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::HeaderBg())
			]
		]
	];

	Slots.Reset();
	for (int32 i = 0; i < NumSlots; ++i)
	{
		TSharedPtr<SAethervaleActionSlot> SlotWidget;
		Row->AddSlot()
		.AutoWidth()
		.Padding(FMargin(3.0f, 0.0f))
		[
			SAssignNew(SlotWidget, SAethervaleActionSlot)
			.SlotIndex(i)
			.OnSlotClicked(InArgs._OnSlotClicked)
		];
		Slots.Add(SlotWidget);
	}

	// Right ornate gold end-cap
	Row->AddSlot()
	.AutoWidth()
	.VAlign(VAlign_Fill)
	.Padding(6.0f, 0.0f, 0.0f, 0.0f)
	[
		SNew(SBorder)
		.BorderImage(FAethervaleUITheme::WhiteBrush())
		.BorderBackgroundColor(FAethervaleUITheme::GoldTrim())
		.Padding(FMargin(1.0f))
		[
			SNew(SBox)
			.WidthOverride(10.0f)
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::HeaderBg())
			]
		]
	];

	ChildSlot
	[
		FAethervaleUITheme::MakeOrnatePanel(
			Row,
			FMargin(8.0f, 6.0f),
			FAethervaleUITheme::GoldTrim(),
			FAethervaleUITheme::ObsidianBg())
	];
}

void SAethervaleActionBar::UpdateSlots(const TArray<FAethervaleActionSlotView>& SlotViews)
{
	for (int32 i = 0; i < Slots.Num(); ++i)
	{
		if (!Slots[i].IsValid())
		{
			continue;
		}
		if (i < SlotViews.Num())
		{
			Slots[i]->UpdateSlot(SlotViews[i]);
		}
		else
		{
			FAethervaleActionSlotView Empty;
			Empty.Keybind = FString::Printf(TEXT("%d"), i + 1);
			Empty.bAssigned = false;
			Slots[i]->UpdateSlot(Empty);
		}
	}
}
