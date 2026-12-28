#include "UI/AethervaleChatPanel.h"
#include "UI/AethervaleUITheme.h"

#include "Framework/Application/SlateApplication.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

EAethervaleChatTab SAethervaleChatPanel::ClassifyChatLine(const FString& Line)
{
	if (Line.StartsWith(TEXT("[Combat]"), ESearchCase::IgnoreCase) ||
		Line.StartsWith(TEXT("[Loot]"), ESearchCase::IgnoreCase))
	{
		return EAethervaleChatTab::Combat;
	}
	if (Line.StartsWith(TEXT("[System]"), ESearchCase::IgnoreCase) ||
		Line.StartsWith(TEXT("[Error]"), ESearchCase::IgnoreCase) ||
		Line.StartsWith(TEXT("[Quest]"), ESearchCase::IgnoreCase) ||
		Line.StartsWith(TEXT("[Vendor]"), ESearchCase::IgnoreCase))
	{
		return EAethervaleChatTab::System;
	}
	return EAethervaleChatTab::Zone;
}

bool SAethervaleChatPanel::LineMatchesTab(const FString& Line, EAethervaleChatTab Tab)
{
	if (Tab == EAethervaleChatTab::All)
	{
		return true;
	}
	return ClassifyChatLine(Line) == Tab;
}

void SAethervaleChatPanel::Construct(const FArguments& InArgs)
{
	OnChatSubmitted = InArgs._OnChatSubmitted;

	auto MakeTabButton = [this](const FString& Label, EAethervaleChatTab Tab, TSharedPtr<SBorder>& OutBorder) -> TSharedRef<SWidget>
	{
		return SAssignNew(OutBorder, SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(Tab == ActiveTab ? FAethervaleUITheme::GoldTrim() : FAethervaleUITheme::GoldTrimMuted())
			.Padding(FMargin(1.0f, 1.0f, 1.0f, 0.0f))
			[
				SNew(SButton)
				.ButtonColorAndOpacity(FAethervaleUITheme::ObsidianInner())
				.ContentPadding(FMargin(8.0f, 2.0f))
				.OnClicked_Lambda([this, Tab]()
				{
					SetActiveTab(Tab);
					return FReply::Handled();
				})
				[
					SNew(STextBlock)
					.Text(FText::FromString(Label))
					.Font(FAethervaleUITheme::MakeFont(8, false))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
				]
			];
	};

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(430.0f)
		[
			SNew(SVerticalBox)
			// Tab bar
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 3.0f, 0.0f)
				[
					MakeTabButton(TEXT("All"), EAethervaleChatTab::All, TabBorderAll)
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 3.0f, 0.0f)
				[
					MakeTabButton(TEXT("Zone"), EAethervaleChatTab::Zone, TabBorderZone)
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 3.0f, 0.0f)
				[
					MakeTabButton(TEXT("Combat"), EAethervaleChatTab::Combat, TabBorderCombat)
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					MakeTabButton(TEXT("System"), EAethervaleChatTab::System, TabBorderSystem)
				]
			]
			// Chat body
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SBorder)
				.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.BorderBackgroundColor(FAethervaleUITheme::GoldTrim())
				.Padding(FMargin(1.0f))
				[
					SNew(SBorder)
					.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.BorderBackgroundColor(FLinearColor(0.04f, 0.05f, 0.08f, 0.80f))
					.Padding(FMargin(8.0f, 6.0f))
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 5.0f)
						[
							SNew(SBox)
							.HeightOverride(122.0f)
							[
								SAssignNew(ChatScrollBox, SScrollBox)
							]
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SAssignNew(ChatInputBox, SEditableTextBox)
							.HintText(FText::FromString(TEXT("Zone chat (Enter to send) | C: Char | B: Bag | M: Map | 1-5: Cast")))
							.OnTextCommitted(this, &SAethervaleChatPanel::HandleTextCommitted)
						]
					]
				]
			]
		]
	];
}

void SAethervaleChatPanel::AppendMessage(const FString& Line)
{
	FChatEntry Entry;
	Entry.Line = Line;
	Entry.Category = ClassifyChatLine(Line);
	History.Add(Entry);

	if (History.Num() > MaxHistoryLines)
	{
		History.RemoveAt(0, History.Num() - MaxHistoryLines);
		RebuildScrollback();
		return;
	}

	if (LineMatchesTab(Line, ActiveTab))
	{
		AddLineWidget(Entry);
	}
}

void SAethervaleChatPanel::SetActiveTab(EAethervaleChatTab NewTab)
{
	if (ActiveTab == NewTab)
	{
		return;
	}
	ActiveTab = NewTab;

	auto RefreshTab = [this](const TSharedPtr<SBorder>& Border, EAethervaleChatTab Tab)
	{
		if (Border.IsValid())
		{
			Border->SetBorderBackgroundColor(Tab == ActiveTab
				? FAethervaleUITheme::GoldTrim()
				: FAethervaleUITheme::GoldTrimMuted());
		}
	};
	RefreshTab(TabBorderAll, EAethervaleChatTab::All);
	RefreshTab(TabBorderZone, EAethervaleChatTab::Zone);
	RefreshTab(TabBorderCombat, EAethervaleChatTab::Combat);
	RefreshTab(TabBorderSystem, EAethervaleChatTab::System);

	RebuildScrollback();
}

void SAethervaleChatPanel::FocusChatInput()
{
	if (ChatInputBox.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetKeyboardFocus(ChatInputBox, EFocusCause::SetDirectly);
	}
}

bool SAethervaleChatPanel::IsChatInputFocused() const
{
	if (!ChatInputBox.IsValid() || !FSlateApplication::IsInitialized())
	{
		return false;
	}
	return ChatInputBox->HasKeyboardFocus();
}

int32 SAethervaleChatPanel::GetVisibleLineCount() const
{
	int32 Count = 0;
	for (const FChatEntry& Entry : History)
	{
		if (LineMatchesTab(Entry.Line, ActiveTab))
		{
			++Count;
		}
	}
	return Count;
}

FReply SAethervaleChatPanel::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	return FReply::Handled();
}

void SAethervaleChatPanel::RebuildScrollback()
{
	if (!ChatScrollBox.IsValid())
	{
		return;
	}
	ChatScrollBox->ClearChildren();
	for (const FChatEntry& Entry : History)
	{
		if (LineMatchesTab(Entry.Line, ActiveTab))
		{
			AddLineWidget(Entry);
		}
	}
}

void SAethervaleChatPanel::AddLineWidget(const FChatEntry& Entry)
{
	if (!ChatScrollBox.IsValid())
	{
		return;
	}
	ChatScrollBox->AddSlot()
		.Padding(0.0f, 1.0f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(Entry.Line))
			.Font(FAethervaleUITheme::MakeFont(9, false))
			.ColorAndOpacity(FSlateColor(GetLineColor(Entry)))
			.AutoWrapText(true)
		];
	ChatScrollBox->ScrollToEnd();
}

void SAethervaleChatPanel::HandleTextCommitted(const FText& Text, ETextCommit::Type CommitType)
{
	if (CommitType != ETextCommit::OnEnter)
	{
		return;
	}
	const FString Trimmed = Text.ToString().TrimStartAndEnd();
	if (!Trimmed.IsEmpty())
	{
		OnChatSubmitted.ExecuteIfBound(Trimmed);
	}
	if (ChatInputBox.IsValid())
	{
		ChatInputBox->SetText(FText::GetEmpty());
	}
}

FLinearColor SAethervaleChatPanel::GetLineColor(const FChatEntry& Entry) const
{
	if (Entry.Line.StartsWith(TEXT("[Party]"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.667f, 0.671f, 0.996f, 1.0f); // Classic WoW #AAABFE party blue
	}
	if (Entry.Line.StartsWith(TEXT("[Error]"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.96f, 0.42f, 0.40f, 1.0f);
	}
	if (Entry.Category == EAethervaleChatTab::Combat)
	{
		return FLinearColor(0.96f, 0.72f, 0.42f, 1.0f);
	}
	if (Entry.Category == EAethervaleChatTab::System)
	{
		return FAethervaleUITheme::TextGold();
	}
	return FAethervaleUITheme::TextPrimary();
}
