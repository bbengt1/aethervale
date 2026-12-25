#include "UI/AethervaleQuestTracker.h"

#include "UI/AethervaleUITheme.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

void SAethervaleQuestTracker::Construct(const FArguments& InArgs)
{
	SetVisibility(EVisibility::Collapsed);

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(228.0f)
		[
			FAethervaleUITheme::MakeOrnatePanel(
				SNew(SVerticalBox)
				+ SVerticalBox::Slot()
				.AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.FillWidth(1.0f)
					.VAlign(VAlign_Center)
					[
						SAssignNew(HeaderBlock, STextBlock)
						.Font(FAethervaleUITheme::MakeFont(10, true))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
						.Text(FText::FromString(TEXT("Quests (0)")))
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					[
						SNew(SButton)
						.ContentPadding(FMargin(5.0f, 0.0f))
						.OnClicked_Lambda([this]()
						{
							ToggleCollapsed();
							return FReply::Handled();
						})
						[
							SAssignNew(CollapseGlyphBlock, STextBlock)
							.Font(FAethervaleUITheme::MakeFont(9, true))
							.Text(FText::FromString(TEXT("-")))
						]
					]
				]
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(0.0f, 4.0f, 0.0f, 0.0f)
				[
					SAssignNew(QuestListBox, SVerticalBox)
				],
				FMargin(9.0f, 6.0f),
				FAethervaleUITheme::GoldTrimMuted(),
				FAethervaleUITheme::ObsidianBg())
		]
	];
}

FString SAethervaleQuestTracker::ComputeQuestsFingerprint(const TArray<FAethervaleQuestEntry>& Quests)
{
	FString Key;
	for (const FAethervaleQuestEntry& Q : Quests)
	{
		if (Q.Status != TEXT("active") && Q.Status != TEXT("completed"))
		{
			continue;
		}
		Key += FString::Printf(TEXT("%s:%s:%d/%d;"), *Q.QuestId, *Q.Status, Q.Progress, Q.Required);
	}
	return Key;
}

void SAethervaleQuestTracker::UpdateQuests(const TArray<FAethervaleQuestEntry>& Quests)
{
	const FString Fingerprint = ComputeQuestsFingerprint(Quests);
	if (Fingerprint == LastFingerprint)
	{
		return;
	}
	LastFingerprint = Fingerprint;
	++RebuildCount;

	if (!QuestListBox.IsValid())
	{
		return;
	}
	QuestListBox->ClearChildren();
	TrackedQuestCount = 0;

	for (const FAethervaleQuestEntry& Q : Quests)
	{
		if (Q.Status != TEXT("active") && Q.Status != TEXT("completed"))
		{
			continue;
		}
		++TrackedQuestCount;
		const bool bReady = (Q.Status == TEXT("completed") || Q.Progress >= Q.Required);

		QuestListBox->AddSlot()
		.AutoHeight()
		.Padding(0.0f, 2.0f, 0.0f, 4.0f)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				SNew(STextBlock)
				.Font(FAethervaleUITheme::MakeFont(9, true))
				.ColorAndOpacity(FSlateColor(bReady ? FAethervaleUITheme::TextSuccess() : FAethervaleUITheme::TextGold()))
				.AutoWrapText(true)
				.Text(FText::FromString(Q.Title))
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(6.0f, 1.0f, 0.0f, 0.0f)
			[
				SNew(STextBlock)
				.Font(FAethervaleUITheme::MakeFont(8, false))
				.ColorAndOpacity(FSlateColor(bReady ? FAethervaleUITheme::TextSuccess() : FAethervaleUITheme::TextPrimary()))
				.AutoWrapText(true)
				.Text(FText::FromString(bReady
					? FString::Printf(TEXT("  [Ready to Turn In] (%d/%d)"), Q.Progress, Q.Required)
					: FString::Printf(TEXT("  - %s: %d / %d"), *Q.ObjectiveText, Q.Progress, Q.Required)))
			]
		];
	}

	if (HeaderBlock.IsValid())
	{
		HeaderBlock->SetText(FText::FromString(FString::Printf(TEXT("Quests (%d)"), TrackedQuestCount)));
	}
	SetVisibility(TrackedQuestCount > 0 ? EVisibility::Visible : EVisibility::Collapsed);
}

void SAethervaleQuestTracker::SetCollapsed(bool bInCollapsed)
{
	bCollapsed = bInCollapsed;
	if (QuestListBox.IsValid())
	{
		QuestListBox->SetVisibility(bCollapsed ? EVisibility::Collapsed : EVisibility::Visible);
	}
	if (CollapseGlyphBlock.IsValid())
	{
		CollapseGlyphBlock->SetText(FText::FromString(bCollapsed ? TEXT("+") : TEXT("-")));
	}
}

void SAethervaleQuestTracker::ToggleCollapsed()
{
	SetCollapsed(!bCollapsed);
}
