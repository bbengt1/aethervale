#include "Misc/AutomationTest.h"

#include "UI/AethervaleChatAutoScroll.h"
#include "UI/AethervaleChatPanel.h"

#if WITH_DEV_AUTOMATION_TESTS

// Issue #178: pinned / not-pinned decision for chat auto-scroll.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleChatAutoScrollDecisionTest, "Aethervale.UI.ChatAutoScroll.PinnedDecision",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleChatAutoScrollDecisionTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleChatAutoScroll;

	// Bottom detection.
	TestTrue(TEXT("Content that fits counts as bottom"), IsAtBottom(0.0f, 0.0f));
	TestTrue(TEXT("Exactly at the end is bottom"), IsAtBottom(300.0f, 300.0f));
	TestTrue(TEXT("Within the threshold counts as bottom"), IsAtBottom(296.0f, 300.0f));
	TestFalse(TEXT("Well above the end is not bottom"), IsAtBottom(200.0f, 300.0f));

	// Starts pinned; new lines keep following.
	FAethervaleChatScrollState State;
	TestTrue(TEXT("Starts pinned to the bottom"), State.bPinnedToBottom);
	TestTrue(TEXT("Pinned: a new line follows to the end"), OnVisibleLineChanged(State));
	TestFalse(TEXT("Pinned: no marker"), ShouldShowNewMessagesMarker(State));

	// Reader scrolls up: unpin, and new lines must not yank the view down.
	OnUserScrolled(State, 120.0f, 300.0f);
	TestFalse(TEXT("Scrolling up unpins"), State.bPinnedToBottom);
	TestFalse(TEXT("Scrolled up, nothing new yet: no marker"), ShouldShowNewMessagesMarker(State));
	TestFalse(TEXT("Unpinned: a new line does not scroll"), OnVisibleLineChanged(State));
	TestFalse(TEXT("Unpinned: post-layout follow does not scroll"), ShouldScrollToEndAfterLayout(State, 120.0f, 340.0f));

	// Reader scrolls back to (near) the bottom: tailing resumes.
	OnUserScrolled(State, 336.0f, 340.0f);
	TestTrue(TEXT("Scrolling back to the bottom re-pins"), State.bPinnedToBottom);
	TestTrue(TEXT("Re-pinned: next line follows"), OnVisibleLineChanged(State));
	return true;
}

// Issue #178: "New messages" marker show/hide.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleChatNewMessagesMarkerTest, "Aethervale.UI.ChatAutoScroll.NewMessagesMarker",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleChatNewMessagesMarkerTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleChatAutoScroll;

	FAethervaleChatScrollState State;
	OnVisibleLineChanged(State);
	TestFalse(TEXT("Pinned: marker hidden"), ShouldShowNewMessagesMarker(State));

	OnUserScrolled(State, 50.0f, 400.0f);
	TestFalse(TEXT("Scrolled up before any new line: marker hidden"), ShouldShowNewMessagesMarker(State));

	OnVisibleLineChanged(State);
	TestTrue(TEXT("Scrolled up + new line: marker shown"), ShouldShowNewMessagesMarker(State));
	OnVisibleLineChanged(State);
	TestTrue(TEXT("More new lines: marker stays shown"), ShouldShowNewMessagesMarker(State));

	// Scrolling up further keeps it; a partial scroll down that is not at the bottom keeps it.
	OnUserScrolled(State, 20.0f, 430.0f);
	TestTrue(TEXT("Still scrolled up: marker stays"), ShouldShowNewMessagesMarker(State));
	OnUserScrolled(State, 300.0f, 430.0f);
	TestTrue(TEXT("Scrolled down but not to the bottom: marker stays"), ShouldShowNewMessagesMarker(State));

	// Back at the bottom hides it and resumes tailing.
	OnUserScrolled(State, 428.0f, 430.0f);
	TestFalse(TEXT("Back at bottom: marker hidden"), ShouldShowNewMessagesMarker(State));
	TestTrue(TEXT("Back at bottom: pinned again"), State.bPinnedToBottom);

	// Clicking the marker jumps to the bottom and resumes tailing.
	OnUserScrolled(State, 100.0f, 430.0f);
	OnVisibleLineChanged(State);
	TestTrue(TEXT("Marker shown again"), ShouldShowNewMessagesMarker(State));
	JumpToBottom(State);
	TestFalse(TEXT("Clicking the marker hides it"), ShouldShowNewMessagesMarker(State));
	TestTrue(TEXT("Clicking the marker resumes tailing"), State.bPinnedToBottom);
	TestTrue(TEXT("After the click, new lines follow"), OnVisibleLineChanged(State));
	return true;
}

// Issue #178: a long wrapped line whose height is only known after layout, across every channel.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleChatAutoScrollWrappedPanelTest, "Aethervale.UI.ChatAutoScroll.WrappedLinesAndChannels",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleChatAutoScrollWrappedPanelTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleChatAutoScroll;

	// Layout-time growth: pinned view was at the old end (300); the wrapped line grew the end to 372.
	FAethervaleChatScrollState Pinned;
	TestTrue(TEXT("Wrapped line grows after add: pinned view follows"), ShouldScrollToEndAfterLayout(Pinned, 300.0f, 372.0f));
	TestFalse(TEXT("Once at the new end, no further scroll"), ShouldScrollToEndAfterLayout(Pinned, 372.0f, 372.0f));
	FAethervaleChatScrollState Unpinned;
	OnUserScrolled(Unpinned, 100.0f, 300.0f);
	TestFalse(TEXT("Wrapped line grows after add: scrolled-up view stays put"), ShouldScrollToEndAfterLayout(Unpinned, 100.0f, 372.0f));

	// Panel level: every channel goes through the same log.
	TSharedRef<SAethervaleChatPanel> Chat = SNew(SAethervaleChatPanel);
	const FString LongReply = TEXT("[NPC] Ranger Lyra says: The valley was carved by the first wardens, who raised the stone circles ")
		TEXT("along the river to hold back the mist, and every spring the rangers still walk the old paths to renew the wards ")
		TEXT("before the thaw floods the low meadows and the wolves come down from the northern ridge looking for easy prey.");
	const TArray<FString> Lines = {
		TEXT("[Zone] mrmage: Anyone for wolves?"),
		TEXT("[Whisper] From Brent: meet at the inn"),
		TEXT("[Guild] Aria: raid at eight"),
		TEXT("[System] Entered Zone 1"),
	};
	TestTrue(TEXT("Panel starts pinned"), Chat->IsPinnedToBottom());
	for (const FString& Line : Lines)
	{
		Chat->AppendMessage(Line);
	}
	Chat->AppendColoredMessage(TEXT("[NPC] Lyra is thinking..."), FLinearColor::White);
	TestTrue(TEXT("Thinking line replaced by the long reply"),
		Chat->ReplaceMessage(TEXT("[NPC] Lyra is thinking..."), LongReply, FLinearColor::Yellow));
	TestTrue(TEXT("All channels while pinned: still pinned"), Chat->IsPinnedToBottom());
	TestFalse(TEXT("All channels while pinned: no marker"), Chat->IsNewMessagesMarkerVisible());
	TestEqual(TEXT("All lines stored"), Chat->GetTotalLineCount(), 5);

	// Reader scrolls up, then each channel delivers a line: no yank, marker shown.
	Chat->NotifyUserScrolled(40.0f, 500.0f);
	TestFalse(TEXT("Scrolled up: unpinned"), Chat->IsPinnedToBottom());
	for (const FString& Line : Lines)
	{
		Chat->AppendMessage(Line);
		TestFalse(TEXT("Scrolled up: stays unpinned after ") + Line, Chat->IsPinnedToBottom());
	}
	Chat->AppendColoredMessage(LongReply, FLinearColor::Yellow);
	Chat->AppendColoredMessage(TEXT("[NPC] Lyra is thinking..."), FLinearColor::White);
	Chat->ReplaceMessage(TEXT("[NPC] Lyra is thinking..."), LongReply, FLinearColor::Yellow);
	Chat->UpdateAutoScroll();
	TestFalse(TEXT("Scrolled up: still unpinned after NPC lines and a tick"), Chat->IsPinnedToBottom());
	TestTrue(TEXT("Scrolled up: marker shown"), Chat->IsNewMessagesMarkerVisible());

	// Lines hidden by the active tab do not raise the marker.
	Chat->JumpToLatest();
	Chat->SetActiveTab(EAethervaleChatTab::Combat);
	Chat->NotifyUserScrolled(10.0f, 500.0f);
	Chat->AppendMessage(TEXT("[Zone] Bob: hidden on the Combat tab"));
	TestFalse(TEXT("Line not visible on the active tab: no marker"), Chat->IsNewMessagesMarkerVisible());
	Chat->AppendMessage(TEXT("[Combat] Fireball hits Wolf for 32"));
	TestTrue(TEXT("Line visible on the active tab: marker shown"), Chat->IsNewMessagesMarkerVisible());

	// Clicking the marker.
	Chat->JumpToLatest();
	TestTrue(TEXT("Marker click re-pins"), Chat->IsPinnedToBottom());
	TestFalse(TEXT("Marker click hides the marker"), Chat->IsNewMessagesMarkerVisible());

	// Scrolling back to the bottom resumes tailing and hides the marker.
	Chat->NotifyUserScrolled(10.0f, 500.0f);
	Chat->AppendMessage(TEXT("[Combat] Arcane Barrage hits Wolf for 12"));
	TestTrue(TEXT("Marker shown before scrolling back"), Chat->IsNewMessagesMarkerVisible());
	Chat->NotifyUserScrolled(498.0f, 500.0f);
	TestTrue(TEXT("Scrolled back to bottom: pinned"), Chat->IsPinnedToBottom());
	TestFalse(TEXT("Scrolled back to bottom: marker hidden"), Chat->IsNewMessagesMarkerVisible());
	return true;
}

// Follow-up to #178: trimming at the 200-line cap keeps a scrolled-up reader's text in place.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleChatTrimAnchorTest, "Aethervale.UI.ChatAutoScroll.TrimKeepsScrolledUpAnchor",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleChatTrimAnchorTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleChatAutoScroll;
	TestEqual(TEXT("Offset moves up by the trimmed height"), OffsetAfterTrim(300.0f, 40.0f), 260.0f);
	TestEqual(TEXT("Offset never goes above the top"), OffsetAfterTrim(20.0f, 40.0f), 0.0f);
	TestEqual(TEXT("Nothing trimmed: offset unchanged"), OffsetAfterTrim(120.0f, 0.0f), 120.0f);

	const FVector2D PanelSize(430.0f, 200.0f);

	// Scrolled up: fill the log to the cap, scroll up, then add lines that trim the oldest ones.
	{
		TSharedRef<SAethervaleChatPanel> Chat = SNew(SAethervaleChatPanel);
		for (int32 i = 0; i < 200; ++i)
		{
			Chat->AppendMessage(FString::Printf(TEXT("[Zone] Player%d: line %d"), i % 7, i));
		}
		Chat->LayoutForTest(PanelSize);
		Chat->SetScrollOffsetForTest(150.0f);
		Chat->NotifyUserScrolled(150.0f, 1000.0f);
		TestFalse(TEXT("Scrolled up: not pinned"), Chat->IsPinnedToBottom());

		Chat->AppendMessage(TEXT("[Zone] Player1: one more"));
		TestEqual(TEXT("History stays capped at 200"), Chat->GetTotalLineCount(), 200);
		const float AfterPlain = Chat->GetScrollOffsetForTest();
		TestTrue(FString::Printf(TEXT("Plain append at the cap moves the offset up (150 -> %.1f)"), AfterPlain), AfterPlain < 150.0f && AfterPlain > 100.0f);
		TestFalse(TEXT("Still not pinned after the trim"), Chat->IsPinnedToBottom());

		// Lyra's colored lines rebuild the log too.
		Chat->AppendColoredMessage(TEXT("[NPC] Ranger Lyra says: Hello."), FLinearColor::Yellow);
		const float AfterColored = Chat->GetScrollOffsetForTest();
		TestTrue(FString::Printf(TEXT("Colored append at the cap moves the offset up (%.1f -> %.1f)"), AfterPlain, AfterColored),
			AfterColored < AfterPlain && AfterColored > 50.0f);
		TestEqual(TEXT("History still capped at 200"), Chat->GetTotalLineCount(), 200);
	}

	// Pinned: trimming keeps following the bottom (no anchor adjustment, stays pinned).
	{
		TSharedRef<SAethervaleChatPanel> Chat = SNew(SAethervaleChatPanel);
		for (int32 i = 0; i < 205; ++i)
		{
			Chat->AppendMessage(FString::Printf(TEXT("[Zone] Player%d: line %d"), i % 7, i));
		}
		TestTrue(TEXT("Pinned reader stays pinned across trims"), Chat->IsPinnedToBottom());
		TestEqual(TEXT("History capped at 200"), Chat->GetTotalLineCount(), 200);
	}
	return true;
}

// Follow-up to #178: a user scroll cancels a scroll-to-end queued on the previous frame.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleChatCancelQueuedScrollTest, "Aethervale.UI.ChatAutoScroll.UserScrollCancelsQueuedScrollToEnd",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleChatCancelQueuedScrollTest::RunTest(const FString& Parameters)
{
	TSharedRef<SAethervaleChatPanel> Chat = SNew(SAethervaleChatPanel);
	for (int32 i = 0; i < 40; ++i)
	{
		Chat->AppendMessage(FString::Printf(TEXT("[Zone] Player%d: line %d"), i % 5, i));
	}
	Chat->LayoutForTest(FVector2D(430.0f, 200.0f));

	// Queue a scroll-to-end while pinned (as the previous frame's follow would).
	Chat->JumpToLatest();
	TestTrue(TEXT("Scroll-to-end queued"), Chat->IsScrollToEndQueued());

	// The user scrolls up before SScrollBox applies it.
	Chat->SetScrollOffsetForTest(60.0f);
	Chat->NotifyUserScrolled(60.0f, 400.0f);
	TestFalse(TEXT("User scroll cancels the queued scroll-to-end"), Chat->IsScrollToEndQueued());
	TestFalse(TEXT("User scrolled up: unpinned"), Chat->IsPinnedToBottom());
	TestEqual(TEXT("User's offset kept"), Chat->GetScrollOffsetForTest(), 60.0f);

	// Later frames do not queue another scroll-to-end while unpinned.
	Chat->AppendMessage(TEXT("[Zone] Player2: after"));
	Chat->UpdateAutoScroll();
	TestFalse(TEXT("Unpinned: no scroll-to-end queued later"), Chat->IsScrollToEndQueued());
	TestEqual(TEXT("Unpinned: offset unchanged"), Chat->GetScrollOffsetForTest(), 60.0f);

	// A user scroll that stays at the bottom also clears the queued flag and keeps tailing.
	Chat->JumpToLatest();
	Chat->NotifyUserScrolled(400.0f, 400.0f);
	TestFalse(TEXT("Queued flag cleared"), Chat->IsScrollToEndQueued());
	TestTrue(TEXT("At the bottom: still pinned"), Chat->IsPinnedToBottom());
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
