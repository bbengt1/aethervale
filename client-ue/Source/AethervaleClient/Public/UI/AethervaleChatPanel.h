#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "UI/AethervaleChatAutoScroll.h"

DECLARE_DELEGATE_OneParam(FAethervaleChatPanelSubmit, const FString& /*Text*/);

enum class EAethervaleChatTab : uint8
{
	All,
	Zone,
	Combat,
	System
};

/**
 * Tabbed MMO Chat Panel with All / Zone / Combat / System channels,
 * color-coded log scrollback, and IsChatInputFocused() input isolation
 * (ADR-0014 Phase 13C).
 */
class AETHERVALECLIENT_API SAethervaleChatPanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleChatPanel)
		: _bAllowDrag(false)
	{}
		/** Lets left-clicks bubble to a parent SAethervaleDraggableFrame and shows a drag handle. */
		SLATE_ARGUMENT(bool, bAllowDrag)
		SLATE_EVENT(FAethervaleChatPanelSubmit, OnChatSubmitted)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void AppendMessage(const FString& Line);
	/** Side quest 21C: append a line with an explicit color (Lyra NPC lines). */
	void AppendColoredMessage(const FString& Line, const FLinearColor& Color);
	/** Side quest 21C: replaces the most recent line equal to OldLine. Returns false if not found. */
	bool ReplaceMessage(const FString& OldLine, const FString& NewLine, const FLinearColor& Color);
	/** Side quest 21C: called on every edit of the chat input (Lyra /talk length cap). */
	void HandleTextChanged(const FText& Text);
	FString GetChatInputString() const;
	FString GetHistoryLine(int32 Index) const;
	void SetActiveTab(EAethervaleChatTab NewTab);
	EAethervaleChatTab GetActiveTab() const { return ActiveTab; }
	void FocusChatInput();
	void SetChatInputText(const FString& Prefill);
	bool IsChatInputFocused() const;

	static EAethervaleChatTab ClassifyChatLine(const FString& Line);
	static bool LineMatchesTab(const FString& Line, EAethervaleChatTab Tab);
	static FLinearColor ResolveLineColor(const FString& Line);
	int32 GetVisibleLineCount() const;
	int32 GetTotalLineCount() const { return History.Num(); }

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

	/** Issue #178: keeps the log pinned to the newest line after layout while the reader is at the bottom. */
	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

	// Issue #178: auto-scroll state (read by automation tests).
	bool IsPinnedToBottom() const { return ScrollState.bPinnedToBottom; }
	bool IsNewMessagesMarkerVisible() const { return AethervaleChatAutoScroll::ShouldShowNewMessagesMarker(ScrollState); }
	/** The reader moved the chat scroll box (bound to SScrollBox::OnUserScrolled). */
	void HandleUserScrolled(float CurrentOffset);
	/** Same as HandleUserScrolled with an explicit end offset (tests, where nothing is laid out). */
	void NotifyUserScrolled(float CurrentOffset, float ScrollOffsetOfEnd);
	/** Clicking the "New messages" marker: jump to the newest line and resume tailing. */
	void JumpToLatest();
	/** Runs the post-layout follow check once (called from Tick; exposed for tests). */
	void UpdateAutoScroll();
	/** True while a ScrollToEnd() we issued has not been superseded by a user scroll (tests). */
	bool IsScrollToEndQueued() const { return bScrollToEndQueued; }
	/** Current scroll offset of the log in Slate units (tests). */
	float GetScrollOffsetForTest() const;
	/** Sets the scroll offset directly, as if the reader had scrolled there (tests). */
	void SetScrollOffsetForTest(float Offset);
	/** Lays the panel out at the given size so line heights and scroll ranges are known (tests). */
	void LayoutForTest(FVector2D Size);

private:
	struct FChatEntry
	{
		FString Line;
		EAethervaleChatTab Category = EAethervaleChatTab::Zone;
		bool bHasColorOverride = false;
		FLinearColor ColorOverride = FLinearColor::White;
	};

	void RebuildScrollback();
	/** Removes the oldest TrimCount history lines and rebuilds; keeps a scrolled-up reader's text in place. */
	void TrimOldestAndRebuild(int32 TrimCount);
	void AddLineWidget(const FChatEntry& Entry);
	void HandleTextCommitted(const FText& Text, ETextCommit::Type CommitType);
	/** Issue #178: a line became visible on the active tab. */
	void NoteVisibleContentChanged();
	EVisibility GetNewMessagesVisibility() const;
	FReply HandleNewMessagesClicked();
	FLinearColor GetLineColor(const FChatEntry& Entry) const;

	static constexpr int32 MaxHistoryLines = 200;
	/** Vertical padding above and below each chat line slot (AddSlot padding and trim height math). */
	static constexpr float kChatLineSlotPadding = 1.0f;

	FAethervaleChatPanelSubmit OnChatSubmitted;
	bool bAllowDrag = false;
	EAethervaleChatTab ActiveTab = EAethervaleChatTab::All;
	TArray<FChatEntry> History;

	TSharedPtr<class SScrollBox> ChatScrollBox;
	/** Visible line widgets in display order, parallel to the scroll box children (trim anchoring). */
	TArray<TSharedPtr<SWidget>> LineWidgets;
	bool bScrollToEndQueued = false;
	FAethervaleChatScrollState ScrollState;
	TSharedPtr<class SEditableTextBox> ChatInputBox;
	TSharedPtr<SBorder> TabBorderAll;
	TSharedPtr<SBorder> TabBorderZone;
	TSharedPtr<SBorder> TabBorderCombat;
	TSharedPtr<SBorder> TabBorderSystem;
};
