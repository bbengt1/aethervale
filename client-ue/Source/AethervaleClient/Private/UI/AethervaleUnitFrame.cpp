#include "UI/AethervaleUnitFrame.h"

#include "UI/AethervaleUITheme.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Notifications/SProgressBar.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

void SAethervaleUnitFrame::Construct(const FArguments& InArgs)
{
	bIsPlayerFrame = InArgs._bIsPlayerFrame;
	OnClearTargetClicked = InArgs._OnClearTargetClicked;

	const FLinearColor InitialBarColor = bIsPlayerFrame
		? FAethervaleUITheme::HealthFill()
		: FAethervaleUITheme::HealthHostile();

	TSharedRef<SVerticalBox> BarsColumn = SNew(SVerticalBox)
		// Name + optional Clear button row
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 0.0f, 0.0f, 4.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.FillWidth(1.0f)
			.VAlign(VAlign_Center)
			[
				SAssignNew(NameBlock, STextBlock)
				.Font(FAethervaleUITheme::MakeFont(11, true))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
				.Text(FText::FromString(bIsPlayerFrame ? TEXT("Adventurer") : TEXT("No Target")))
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(6.0f, 0.0f, 0.0f, 0.0f)
			[
				SAssignNew(SubTitleBlock, STextBlock)
				.Font(FAethervaleUITheme::MakeFont(9, false))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
				.Text(FText::GetEmpty())
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(6.0f, 0.0f, 0.0f, 0.0f)
			[
				SNew(SBox)
				.Visibility(bIsPlayerFrame ? EVisibility::Collapsed : EVisibility::Visible)
				[
					SNew(SButton)
					.ContentPadding(FMargin(5.0f, 1.0f))
					.OnClicked_Lambda([this]()
					{
						OnClearTargetClicked.ExecuteIfBound();
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Font(FAethervaleUITheme::MakeFont(9, true))
						.Text(FText::FromString(TEXT("X")))
					]
				]
			]
		]
		// HP Bar with centered numeric overlay
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(0.0f, 0.0f, 0.0f, 4.0f)
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrimMuted())
			.Padding(FMargin(1.0f))
			[
				SNew(SBox)
				.HeightOverride(18.0f)
				.MinDesiredWidth(210.0f)
				[
					SNew(SOverlay)
					+ SOverlay::Slot()
					[
						SAssignNew(HpBar, SProgressBar)
						.Percent(1.0f)
						.FillColorAndOpacity(InitialBarColor)
					]
					+ SOverlay::Slot()
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Center)
					[
						SAssignNew(HpOverlayBlock, STextBlock)
						.Font(FAethervaleUITheme::MakeFont(9, true))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
						.ShadowOffset(FVector2D(1.0f, 1.0f))
						.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.85f))
						.Text(FText::FromString(TEXT("100 / 100")))
					]
				]
			]
		];

	if (bIsPlayerFrame)
	{
		// Resource Bar (Mana / Rage)
		BarsColumn->AddSlot()
		.AutoHeight()
		.Padding(0.0f, 0.0f, 0.0f, 4.0f)
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrimMuted())
			.Padding(FMargin(1.0f))
			[
				SNew(SBox)
				.HeightOverride(14.0f)
				.MinDesiredWidth(210.0f)
				[
					SNew(SOverlay)
					+ SOverlay::Slot()
					[
						SAssignNew(ResourceBar, SProgressBar)
						.Percent(1.0f)
						.FillColorAndOpacity(FAethervaleUITheme::GetResourceColor(TEXT("mana")))
					]
					+ SOverlay::Slot()
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Center)
					[
						SAssignNew(ResourceOverlayBlock, STextBlock)
						.Font(FAethervaleUITheme::MakeFont(8, true))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
						.ShadowOffset(FVector2D(1.0f, 1.0f))
						.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.85f))
						.Text(FText::FromString(TEXT("100 / 100")))
					]
				]
			]
		];

		// XP Bar
		BarsColumn->AddSlot()
		.AutoHeight()
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::DarkBevel())
			.Padding(FMargin(1.0f))
			[
				SNew(SBox)
				.HeightOverride(11.0f)
				.MinDesiredWidth(210.0f)
				[
					SNew(SOverlay)
					+ SOverlay::Slot()
					[
						SAssignNew(XpBar, SProgressBar)
						.Percent(0.0f)
						.FillColorAndOpacity(FAethervaleUITheme::XpFill())
					]
					+ SOverlay::Slot()
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Center)
					[
						SAssignNew(XpOverlayBlock, STextBlock)
						.Font(FAethervaleUITheme::MakeFont(7, true))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
						.Text(FText::FromString(TEXT("XP 0 / 100")))
					]
				]
			]
		];
	}

	// Crest + Level pill on the left
	TSharedRef<SWidget> CrestColumn = SNew(SVerticalBox)
		+ SVerticalBox::Slot()
		.AutoHeight()
		.HAlign(HAlign_Center)
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrimBright())
			.Padding(FMargin(1.5f))
			[
				SAssignNew(CrestBorder, SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
				[
					SNew(SBox)
					.WidthOverride(36.0f)
					.HeightOverride(36.0f)
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Center)
					[
						SAssignNew(CrestGlyphBlock, STextBlock)
						.Font(FAethervaleUITheme::MakeFont(15, true))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
						.Text(FText::FromString(bIsPlayerFrame ? TEXT("W") : TEXT("!")))
					]
				]
			]
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.HAlign(HAlign_Center)
		.Padding(0.0f, 3.0f, 0.0f, 0.0f)
		[
			SNew(SBorder)
			.BorderImage(FAethervaleUITheme::WhiteBrush())
			.BorderBackgroundColor(FAethervaleUITheme::GoldTrim())
			.Padding(FMargin(1.0f))
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(FAethervaleUITheme::HeaderBg())
				.Padding(FMargin(5.0f, 1.0f))
				[
					SAssignNew(LevelBadgeBlock, STextBlock)
					.Font(FAethervaleUITheme::MakeFont(8, true))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
					.Text(FText::FromString(TEXT("Lv 1")))
				]
			]
		];

	TSharedRef<SWidget> CoreFrame = FAethervaleUITheme::MakeOrnatePanel(
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot()
		.AutoWidth()
		.VAlign(VAlign_Center)
		.Padding(0.0f, 0.0f, 10.0f, 0.0f)
		[
			CrestColumn
		]
		+ SHorizontalBox::Slot()
		.FillWidth(1.0f)
		.VAlign(VAlign_Center)
		[
			BarsColumn
		],
		FMargin(10.0f, 8.0f),
		bIsPlayerFrame ? FAethervaleUITheme::GoldTrim() : FAethervaleUITheme::GoldTrimMuted(),
		FAethervaleUITheme::ObsidianBg());

	ChildSlot
	[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot()
		.AutoHeight()
		[
			SNew(SBox)
			.MinDesiredWidth(290.0f)
			[
				CoreFrame
			]
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(2.0f, 4.0f, 0.0f, 0.0f)
		[
			SAssignNew(EffectsRow, SHorizontalBox)
		]
	];
}

void SAethervaleUnitFrame::UpdatePlayerState(const FAethervaleEntityState& SelfState)
{
	const FLinearColor ClassColor = FAethervaleUITheme::GetClassColor(SelfState.ClassId);
	if (CrestGlyphBlock.IsValid())
	{
		CrestGlyphBlock->SetText(FText::FromString(FAethervaleUITheme::GetClassMonogram(SelfState.ClassId)));
		CrestGlyphBlock->SetColorAndOpacity(FSlateColor(ClassColor));
	}
	if (LevelBadgeBlock.IsValid())
	{
		LevelBadgeBlock->SetText(FText::FromString(FString::Printf(TEXT("Lv %d"), SelfState.Level)));
	}
	if (NameBlock.IsValid())
	{
		const FString DisplayName = SelfState.Name.IsEmpty() ? TEXT("Adventurer") : SelfState.Name;
		NameBlock->SetText(FText::FromString(DisplayName));
		NameBlock->SetColorAndOpacity(FSlateColor(ClassColor));
	}
	if (SubTitleBlock.IsValid())
	{
		SubTitleBlock->SetText(FText::FromString(SelfState.ClassId.ToUpper()));
	}

	const float HpPct = (SelfState.MaxHp > 0)
		? FMath::Clamp(static_cast<float>(SelfState.Hp) / static_cast<float>(SelfState.MaxHp), 0.0f, 1.0f)
		: 0.0f;
	if (HpBar.IsValid())
	{
		HpBar->SetPercent(HpPct);
		HpBar->SetFillColorAndOpacity(
			SelfState.State.Equals(TEXT("dead"), ESearchCase::IgnoreCase)
				? FAethervaleUITheme::TextMuted()
				: FAethervaleUITheme::HealthFill());
	}
	if (HpOverlayBlock.IsValid())
	{
		const FString HpText = SelfState.State.Equals(TEXT("dead"), ESearchCase::IgnoreCase)
			? TEXT("DEAD")
			: FString::Printf(TEXT("%d / %d (%d%%)"), SelfState.Hp, SelfState.MaxHp, FMath::RoundToInt(HpPct * 100.0f));
		HpOverlayBlock->SetText(FText::FromString(HpText));
	}

	const float ResPct = (SelfState.MaxResource > 0)
		? FMath::Clamp(static_cast<float>(SelfState.Resource) / static_cast<float>(SelfState.MaxResource), 0.0f, 1.0f)
		: 0.0f;
	if (ResourceBar.IsValid())
	{
		ResourceBar->SetPercent(ResPct);
		ResourceBar->SetFillColorAndOpacity(FAethervaleUITheme::GetResourceColor(SelfState.ResourceType));
	}
	if (ResourceOverlayBlock.IsValid())
	{
		ResourceOverlayBlock->SetText(FText::FromString(FString::Printf(
			TEXT("%d / %d %s"), SelfState.Resource, SelfState.MaxResource, *SelfState.ResourceType.ToUpper())));
	}

	const float XpPct = (SelfState.XpToNext > 0)
		? FMath::Clamp(static_cast<float>(SelfState.Xp) / static_cast<float>(SelfState.XpToNext), 0.0f, 1.0f)
		: 0.0f;
	if (XpBar.IsValid())
	{
		XpBar->SetPercent(XpPct);
	}
	if (XpOverlayBlock.IsValid())
	{
		XpOverlayBlock->SetText(FText::FromString(FString::Printf(TEXT("XP %d / %d"), SelfState.Xp, SelfState.XpToNext)));
	}

	UpdateEffectsStrip(SelfState.Effects);
}

void SAethervaleUnitFrame::UpdateTargetState(
	bool bHasTarget,
	const FString& DisplayName,
	int32 Level,
	const FString& EntityKind,
	const FString& Archetype,
	int32 Hp,
	int32 MaxHp,
	const FString& StateText,
	const TArray<FAethervaleStatusEffect>& Effects)
{
	SetVisibility(bHasTarget ? EVisibility::Visible : EVisibility::Collapsed);
	if (!bHasTarget)
	{
		return;
	}

	const FLinearColor HostilityColor = FAethervaleUITheme::GetHostilityColor(EntityKind, Archetype);
	if (CrestGlyphBlock.IsValid())
	{
		const FString Glyph = EntityKind.Equals(TEXT("player"), ESearchCase::IgnoreCase)
			? TEXT("P")
			: (HostilityColor == FAethervaleUITheme::HealthFriendly() ? TEXT("+") : TEXT("!"));
		CrestGlyphBlock->SetText(FText::FromString(Glyph));
		CrestGlyphBlock->SetColorAndOpacity(FSlateColor(HostilityColor));
	}
	if (LevelBadgeBlock.IsValid())
	{
		LevelBadgeBlock->SetText(FText::FromString(FString::Printf(TEXT("Lv %d"), Level)));
	}
	if (NameBlock.IsValid())
	{
		NameBlock->SetText(FText::FromString(DisplayName));
		NameBlock->SetColorAndOpacity(FSlateColor(HostilityColor));
	}
	if (SubTitleBlock.IsValid())
	{
		SubTitleBlock->SetText(FText::FromString(EntityKind.ToUpper()));
	}

	const float HpPct = (MaxHp > 0)
		? FMath::Clamp(static_cast<float>(Hp) / static_cast<float>(MaxHp), 0.0f, 1.0f)
		: 0.0f;
	const bool bDead = StateText.Equals(TEXT("dead"), ESearchCase::IgnoreCase) || Hp <= 0;
	if (HpBar.IsValid())
	{
		HpBar->SetPercent(HpPct);
		HpBar->SetFillColorAndOpacity(bDead ? FAethervaleUITheme::TextMuted() : HostilityColor);
	}
	if (HpOverlayBlock.IsValid())
	{
		const FString HpText = bDead
			? TEXT("DEAD")
			: FString::Printf(TEXT("%d / %d (%d%%)"), Hp, MaxHp, FMath::RoundToInt(HpPct * 100.0f));
		HpOverlayBlock->SetText(FText::FromString(HpText));
	}

	UpdateEffectsStrip(Effects);
}

void SAethervaleUnitFrame::UpdateTargetSummaryFallback(bool bHasTarget, const FString& TargetLine, float TargetHpFraction)
{
	SetVisibility(bHasTarget ? EVisibility::Visible : EVisibility::Collapsed);
	if (!bHasTarget)
	{
		return;
	}
	if (NameBlock.IsValid())
	{
		NameBlock->SetText(FText::FromString(TargetLine));
	}
	const float Clamped = FMath::Clamp(TargetHpFraction, 0.0f, 1.0f);
	if (HpBar.IsValid())
	{
		HpBar->SetPercent(Clamped);
	}
	if (HpOverlayBlock.IsValid())
	{
		HpOverlayBlock->SetText(FText::FromString(FString::Printf(TEXT("%d%%"), FMath::RoundToInt(Clamped * 100.0f))));
	}
}

void SAethervaleUnitFrame::UpdateEffectsStrip(const TArray<FAethervaleStatusEffect>& Effects)
{
	if (!EffectsRow.IsValid())
	{
		return;
	}

	// Only rebuild the row if the active effect IDs changed (zero per-frame widget rebuilds).
	bool bStructureChanged = (Effects.Num() != CachedEffectIds.Num());
	if (!bStructureChanged)
	{
		for (int32 i = 0; i < Effects.Num(); ++i)
		{
			if (Effects[i].EffectId != CachedEffectIds[i])
			{
				bStructureChanged = true;
				break;
			}
		}
	}

	if (bStructureChanged)
	{
		EffectsRow->ClearChildren();
		CachedEffectIds.Reset();
		EffectTimerBlocks.Reset();

		for (const FAethervaleStatusEffect& Eff : Effects)
		{
			CachedEffectIds.Add(Eff.EffectId);
			const bool bDebuff = IsDebuffEffect(Eff.EffectId);
			const FLinearColor BorderCol = bDebuff
				? FAethervaleUITheme::HealthHostile()
				: FAethervaleUITheme::GoldTrimBright();

			TSharedPtr<STextBlock> TimerBlock;
			EffectsRow->AddSlot()
			.AutoWidth()
			.Padding(0.0f, 0.0f, 4.0f, 0.0f)
			[
				SNew(SBorder)
				.BorderImage(FAethervaleUITheme::WhiteBrush())
				.BorderBackgroundColor(BorderCol)
				.Padding(FMargin(1.0f))
				[
					SNew(SBorder)
					.BorderImage(FAethervaleUITheme::WhiteBrush())
					.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
					.Padding(FMargin(5.0f, 2.0f))
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot()
						.AutoHeight()
						.HAlign(HAlign_Center)
						[
							SNew(STextBlock)
							.Font(FAethervaleUITheme::MakeFont(8, true))
							.ColorAndOpacity(FSlateColor(bDebuff ? FAethervaleUITheme::TextDanger() : FAethervaleUITheme::TextSuccess()))
							.Text(FText::FromString(FormatEffectShortLabel(Eff.EffectId)))
						]
						+ SVerticalBox::Slot()
						.AutoHeight()
						.HAlign(HAlign_Center)
						[
							SAssignNew(TimerBlock, STextBlock)
							.Font(FAethervaleUITheme::MakeFont(7, false))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
						]
					]
				]
			];
			EffectTimerBlocks.Add(TimerBlock);
		}
	}

	// Update countdown labels in place.
	for (int32 i = 0; i < Effects.Num() && i < EffectTimerBlocks.Num(); ++i)
	{
		if (EffectTimerBlocks[i].IsValid())
		{
			const float Sec = FMath::Max(0.0f, static_cast<float>(Effects[i].RemainingMs) / 1000.0f);
			EffectTimerBlocks[i]->SetText(FText::FromString(FString::Printf(TEXT("%.1fs"), Sec)));
		}
	}
}

FString SAethervaleUnitFrame::FormatEffectShortLabel(const FString& EffectId)
{
	if (EffectId.IsEmpty())
	{
		return TEXT("FX");
	}
	FString Clean = EffectId.Replace(TEXT("_"), TEXT(" "));
	if (Clean.Len() > 8)
	{
		Clean = Clean.Left(8);
	}
	return Clean.ToUpper();
}

bool SAethervaleUnitFrame::IsDebuffEffect(const FString& EffectId)
{
	return EffectId.Contains(TEXT("burn"), ESearchCase::IgnoreCase)
		|| EffectId.Contains(TEXT("bleed"), ESearchCase::IgnoreCase)
		|| EffectId.Contains(TEXT("chill"), ESearchCase::IgnoreCase)
		|| EffectId.Contains(TEXT("slow"), ESearchCase::IgnoreCase)
		|| EffectId.Contains(TEXT("poison"), ESearchCase::IgnoreCase)
		|| EffectId.Contains(TEXT("stun"), ESearchCase::IgnoreCase)
		|| EffectId.Contains(TEXT("dot"), ESearchCase::IgnoreCase);
}
