#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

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

private:
	struct FChatEntry
	{
		FString Line;
		EAethervaleChatTab Category = EAethervaleChatTab::Zone;
		bool bHasColorOverride = false;
		FLinearColor ColorOverride = FLinearColor::White;
	};

	void RebuildScrollback();
	void AddLineWidget(const FChatEntry& Entry);
	void HandleTextCommitted(const FText& Text, ETextCommit::Type CommitType);
	FLinearColor GetLineColor(const FChatEntry& Entry) const;

	static constexpr int32 MaxHistoryLines = 200;

	FAethervaleChatPanelSubmit OnChatSubmitted;
	bool bAllowDrag = false;
	EAethervaleChatTab ActiveTab = EAethervaleChatTab::All;
	TArray<FChatEntry> History;

	TSharedPtr<class SScrollBox> ChatScrollBox;
	TSharedPtr<class SEditableTextBox> ChatInputBox;
	TSharedPtr<SBorder> TabBorderAll;
	TSharedPtr<SBorder> TabBorderZone;
	TSharedPtr<SBorder> TabBorderCombat;
	TSharedPtr<SBorder> TabBorderSystem;
};
