#include "UI/AethervaleChatPanel.h"
#include "AethervaleLyraClient.h"
#include "LyraNpc.h"

#include <string>
#include "UI/AethervaleUITheme.h"

#include "Framework/Application/SlateApplication.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SOverlay.h"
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
	bAllowDrag = InArgs._bAllowDrag;
	// Issue #178: Tick() runs the post-layout auto-scroll check.
	SetCanTick(true);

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
				+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(3.0f, 0.0f, 0.0f, 0.0f)
				[
					SNew(SBorder)
					.Visibility(bAllowDrag ? EVisibility::Visible : EVisibility::Collapsed)
					.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.BorderBackgroundColor(FLinearColor(0.04f, 0.05f, 0.08f, 0.80f))
					.HAlign(HAlign_Right)
					.VAlign(VAlign_Center)
					.Padding(FMargin(6.0f, 2.0f))
					.ToolTipText(FText::FromString(TEXT("Drag to move the chat window")))
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT(":: drag ::")))
						.Font(FAethervaleUITheme::MakeFont(8, false))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
					]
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
								// Issue #178: the log, with a "New messages" marker over its bottom edge
								// while the reader is scrolled up and newer lines have arrived.
								SNew(SOverlay)
								+ SOverlay::Slot()
								[
									SAssignNew(ChatScrollBox, SScrollBox)
									.OnUserScrolled(this, &SAethervaleChatPanel::HandleUserScrolled)
								]
								+ SOverlay::Slot()
								.HAlign(HAlign_Center)
								.VAlign(VAlign_Bottom)
								.Padding(FMargin(0.0f, 0.0f, 0.0f, 3.0f))
								[
									SNew(SButton)
									.Visibility(this, &SAethervaleChatPanel::GetNewMessagesVisibility)
									.ButtonColorAndOpacity(FAethervaleUITheme::GoldTrim())
									.ContentPadding(FMargin(8.0f, 1.0f))
									.ToolTipText(FText::FromString(TEXT("Jump to the newest messages")))
									.OnClicked(this, &SAethervaleChatPanel::HandleNewMessagesClicked)
									[
										SNew(STextBlock)
										.Text(FText::FromString(TEXT("New messages")))
										.Font(FAethervaleUITheme::MakeFont(8, true))
										.ColorAndOpacity(FSlateColor(FAethervaleUITheme::ObsidianInner()))
									]
								]
							]
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SAssignNew(ChatInputBox, SEditableTextBox)
							.HintText(FText::FromString(TEXT("Chat (/w /r /g /p) | O: Social | C: Char | B: Bag | M: Map | E: Focus / use target | Right-click: Interact | F: Interact")))
							.OnTextCommitted(this, &SAethervaleChatPanel::HandleTextCommitted)
						.OnTextChanged(this, &SAethervaleChatPanel::HandleTextChanged)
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
		TrimOldestAndRebuild(History.Num() - MaxHistoryLines);
		if (LineMatchesTab(Line, ActiveTab))
		{
			NoteVisibleContentChanged();
		}
		return;
	}

	if (LineMatchesTab(Line, ActiveTab))
	{
		AddLineWidget(Entry);
		NoteVisibleContentChanged();
	}
}

void SAethervaleChatPanel::AppendColoredMessage(const FString& Line, const FLinearColor& Color)
{
	FChatEntry Entry;
	Entry.Line = Line;
	Entry.Category = ClassifyChatLine(Line);
	Entry.bHasColorOverride = true;
	Entry.ColorOverride = Color;
	History.Add(Entry);

	if (History.Num() > MaxHistoryLines)
	{
		TrimOldestAndRebuild(History.Num() - MaxHistoryLines);
	}
	else
	{
		RebuildScrollback();
	}
	if (LineMatchesTab(Line, ActiveTab))
	{
		NoteVisibleContentChanged();
	}
}

bool SAethervaleChatPanel::ReplaceMessage(const FString& OldLine, const FString& NewLine, const FLinearColor& Color)
{
	for (int32 i = History.Num() - 1; i >= 0; --i)
	{
		if (History[i].Line == OldLine)
		{
			if (NewLine.IsEmpty())
			{
				History.RemoveAt(i);
			}
			else
			{
				History[i].Line = NewLine;
				History[i].Category = ClassifyChatLine(NewLine);
				History[i].bHasColorOverride = true;
				History[i].ColorOverride = Color;
			}
			RebuildScrollback();
			// The thinking line turning into a (possibly long, wrapped) reply changes the log.
			if (LineMatchesTab(NewLine.IsEmpty() ? OldLine : NewLine, ActiveTab))
			{
				NoteVisibleContentChanged();
			}
			return true;
		}
	}
	return false;
}

void SAethervaleChatPanel::HandleTextChanged(const FText& Text)
{
	if (!FAethervaleLyraFeature::IsEnabled() || !ChatInputBox.IsValid())
	{
		return;
	}
	const FString Current = Text.ToString();
	const FTCHARToUTF8 Utf8(*Current);
	const std::string In(Utf8.Get(), Utf8.Length());
	const std::string Clamped = aethervale::lyra::ClampChatInput(In);
	if (Clamped.size() != In.size())
	{
		const FUTF8ToTCHAR Back(Clamped.c_str(), static_cast<int32>(Clamped.size()));
		ChatInputBox->SetText(FText::FromString(FString(Back.Length(), Back.Get())));
	}
}

FString SAethervaleChatPanel::GetChatInputString() const
{
	return ChatInputBox.IsValid() ? ChatInputBox->GetText().ToString() : FString();
}

FString SAethervaleChatPanel::GetHistoryLine(int32 Index) const
{
	return History.IsValidIndex(Index) ? History[Index].Line : FString();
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
	// A tab switch shows a different log; start it at the newest line.
	JumpToLatest();
}

void SAethervaleChatPanel::FocusChatInput()
{
	if (ChatInputBox.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetKeyboardFocus(ChatInputBox, EFocusCause::SetDirectly);
	}
}

void SAethervaleChatPanel::SetChatInputText(const FString& Prefill)
{
	if (ChatInputBox.IsValid())
	{
		ChatInputBox->SetText(FText::FromString(Prefill));
	}
	FocusChatInput();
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
	if (bAllowDrag && MouseEvent.GetEffectingButton() == EKeys::LeftMouseButton)
	{
		return FReply::Unhandled();
	}
	return FReply::Handled();
}

void SAethervaleChatPanel::RebuildScrollback()
{
	if (!ChatScrollBox.IsValid())
	{
		return;
	}
	ChatScrollBox->ClearChildren();
	LineWidgets.Reset();
	for (const FChatEntry& Entry : History)
	{
		if (LineMatchesTab(Entry.Line, ActiveTab))
		{
			AddLineWidget(Entry);
		}
	}
}

void SAethervaleChatPanel::TrimOldestAndRebuild(int32 TrimCount)
{
	TrimCount = FMath::Clamp(TrimCount, 0, History.Num());
	const bool bKeepAnchor = !ScrollState.bPinnedToBottom && ChatScrollBox.IsValid();
	const float OffsetBefore = ChatScrollBox.IsValid() ? ChatScrollBox->GetScrollOffset() : 0.0f;

	// Height of the visible widgets that belong to the trimmed oldest entries (they are the first
	// children, since the log is in history order). Includes the 1 px slot padding above and below.
	float TrimmedHeight = 0.0f;
	if (bKeepAnchor)
	{
		int32 VisibleIndex = 0;
		for (int32 i = 0; i < TrimCount && VisibleIndex < LineWidgets.Num(); ++i)
		{
			if (LineMatchesTab(History[i].Line, ActiveTab))
			{
				const TSharedPtr<SWidget>& Widget = LineWidgets[VisibleIndex];
				if (Widget.IsValid())
				{
					TrimmedHeight += static_cast<float>(Widget->GetDesiredSize().Y) + 2.0f * kChatLineSlotPadding;
				}
				++VisibleIndex;
			}
		}
	}

	History.RemoveAt(0, TrimCount);
	RebuildScrollback();

	if (bKeepAnchor)
	{
		// Keep the text the reader is looking at where it is instead of letting it shift up.
		ChatScrollBox->SetScrollOffset(AethervaleChatAutoScroll::OffsetAfterTrim(OffsetBefore, TrimmedHeight));
		bScrollToEndQueued = false;
	}
}

void SAethervaleChatPanel::AddLineWidget(const FChatEntry& Entry)
{
	if (!ChatScrollBox.IsValid())
	{
		return;
	}
	TSharedPtr<STextBlock> LineWidget;
	ChatScrollBox->AddSlot()
		.Padding(0.0f, kChatLineSlotPadding)
		[
			SAssignNew(LineWidget, STextBlock)
			.Text(FText::FromString(Entry.Line))
			.Font(FAethervaleUITheme::MakeFont(9, false))
			.ColorAndOpacity(FSlateColor(GetLineColor(Entry)))
			.AutoWrapText(true)
		];
	LineWidgets.Add(LineWidget);
	// Issue #178: do not call ScrollToEnd() here. SScrollBox applies it on its next Tick using the
	// content size from the previous layout, before this new line has been measured, so the view
	// stops short of the newest line. UpdateAutoScroll() follows to the end on later frames instead.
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

FLinearColor SAethervaleChatPanel::ResolveLineColor(const FString& Line)
{
	if (Line.StartsWith(TEXT("[Whisper]"), ESearchCase::IgnoreCase) ||
		Line.StartsWith(TEXT("[To "), ESearchCase::IgnoreCase) ||
		Line.StartsWith(TEXT("[From "), ESearchCase::IgnoreCase))
	{
		return FLinearColor(1.0f, 0.494f, 1.0f, 1.0f); // Classic WoW #FF7EFF whisper pink
	}
	if (Line.StartsWith(TEXT("[Guild]"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.25f, 1.0f, 0.25f, 1.0f); // Classic WoW #40FF40 guild green
	}
	if (Line.StartsWith(TEXT("[Party]"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.667f, 0.671f, 0.996f, 1.0f); // Classic WoW #AAABFE party blue
	}
	if (Line.StartsWith(TEXT("[Error]"), ESearchCase::IgnoreCase))
	{
		return FLinearColor(0.96f, 0.42f, 0.40f, 1.0f);
	}
	const EAethervaleChatTab Category = ClassifyChatLine(Line);
	if (Category == EAethervaleChatTab::Combat)
	{
		return FLinearColor(0.96f, 0.72f, 0.42f, 1.0f);
	}
	if (Category == EAethervaleChatTab::System)
	{
		return FAethervaleUITheme::TextGold();
	}
	return FAethervaleUITheme::TextPrimary();
}

FLinearColor SAethervaleChatPanel::GetLineColor(const FChatEntry& Entry) const
{
	if (Entry.bHasColorOverride)
	{
		return Entry.ColorOverride;
	}
	return ResolveLineColor(Entry.Line);
}

void SAethervaleChatPanel::NoteVisibleContentChanged()
{
	// Pinned: the follow happens in UpdateAutoScroll() once the new line has been laid out.
	// Scrolled up: leave the view alone and offer the "New messages" marker.
	AethervaleChatAutoScroll::OnVisibleLineChanged(ScrollState);
}

void SAethervaleChatPanel::HandleUserScrolled(float CurrentOffset)
{
	if (ChatScrollBox.IsValid())
	{
		NotifyUserScrolled(CurrentOffset, ChatScrollBox->GetScrollOffsetOfEnd());
	}
}

void SAethervaleChatPanel::NotifyUserScrolled(float CurrentOffset, float ScrollOffsetOfEnd)
{
	AethervaleChatAutoScroll::OnUserScrolled(ScrollState, CurrentOffset, ScrollOffsetOfEnd);
	// A ScrollToEnd() queued by the previous frame would be applied by SScrollBox after this user
	// scroll and pull the view back down once. SetScrollOffset clears SScrollBox's pending
	// scroll-to-end (and keeps the offset the user chose), so the user's scroll wins.
	if (bScrollToEndQueued && ChatScrollBox.IsValid())
	{
		ChatScrollBox->SetScrollOffset(CurrentOffset);
	}
	bScrollToEndQueued = false;
}

void SAethervaleChatPanel::JumpToLatest()
{
	AethervaleChatAutoScroll::JumpToBottom(ScrollState);
	if (ChatScrollBox.IsValid())
	{
		ChatScrollBox->ScrollToEnd();
		bScrollToEndQueued = true;
	}
}

void SAethervaleChatPanel::UpdateAutoScroll()
{
	if (!ChatScrollBox.IsValid())
	{
		return;
	}
	const float Offset = ChatScrollBox->GetScrollOffset();
	const float End = ChatScrollBox->GetScrollOffsetOfEnd();
	if (AethervaleChatAutoScroll::ShouldScrollToEndAfterLayout(ScrollState, Offset, End))
	{
		// Re-issued every frame while pinned and short of the end, so a line whose wrapped
		// height grows after it was added is still followed to the bottom.
		ChatScrollBox->ScrollToEnd();
		bScrollToEndQueued = true;
	}
	else if (ScrollState.bPinnedToBottom)
	{
		// At the bottom: any queued scroll-to-end has been applied or is harmless.
		bScrollToEndQueued = false;
	}
}

void SAethervaleChatPanel::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	UpdateAutoScroll();
}

EVisibility SAethervaleChatPanel::GetNewMessagesVisibility() const
{
	return IsNewMessagesMarkerVisible() ? EVisibility::Visible : EVisibility::Collapsed;
}

FReply SAethervaleChatPanel::HandleNewMessagesClicked()
{
	JumpToLatest();
	return FReply::Handled();
}

float SAethervaleChatPanel::GetScrollOffsetForTest() const
{
	return ChatScrollBox.IsValid() ? ChatScrollBox->GetScrollOffset() : 0.0f;
}

void SAethervaleChatPanel::SetScrollOffsetForTest(float Offset)
{
	if (ChatScrollBox.IsValid())
	{
		ChatScrollBox->SetScrollOffset(Offset);
	}
}

void SAethervaleChatPanel::LayoutForTest(FVector2D Size)
{
	SlatePrepass(1.0f);
	const FGeometry Geometry = FGeometry::MakeRoot(Size, FSlateLayoutTransform(1.0f));
	Tick(Geometry, FSlateApplication::IsInitialized() ? FSlateApplication::Get().GetCurrentTime() : 0.0, 0.016f);
}
