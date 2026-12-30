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
	OnUserScrolled(State, 297.0f, 340.0f);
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

#endif // WITH_DEV_AUTOMATION_TESTS
