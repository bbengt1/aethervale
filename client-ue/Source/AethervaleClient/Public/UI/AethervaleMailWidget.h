#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "AethervaleClientTypes.h"
#include "UI/AethervaleEconomyInput.h"

class SScrollBox;
class SEditableTextBox;
class STextBlock;

DECLARE_DELEGATE_OneParam(FAethervaleMailListRequest, int32 /*Page*/);
DECLARE_DELEGATE_OneParam(FAethervaleMailIdAction, int64 /*MailId*/);
DECLARE_DELEGATE_FiveParams(FAethervaleMailSendAction, const FString& /*Recipient*/, const FString& /*Subject*/, const FString& /*Body*/, const TArray<FAethervaleEconomyItemEntry>& /*Items*/, int32 /*Gold*/);
DECLARE_DELEGATE_OneParam(FAethervaleMailBlockAction, const FString& /*CharacterName*/);
DECLARE_DELEGATE(FAethervaleMailCloseAction);

enum class EAethervaleMailTab : uint8
{
	Inbox,
	Compose,
	Blocked
};

enum class EAethervaleMailPendingAction : uint8
{
	None,
	Send,
	Claim,
	Return,
	Delete
};

/**
 * Widget-free state of the Mail window and account-level unread indicator (ADR-0023 §5, §7).
 * - Opens ONLY from a mailbox interaction (within 5.0 m).
 * - Unread/open counts from MailNotice persist even when the window is closed.
 * - BlockedNames is driven ONLY by server MailBlockList messages, never optimistic local edits.
 * - MailReturn is enabled ONLY when the selected mail carries gold or items (can_return && has assets).
 */
struct AETHERVALECLIENT_API FAethervaleMailWindowState
{
	static constexpr int32 MaxAttachments = 5;
	static constexpr int32 MaxAttachmentUnits = 200;
	static constexpr int32 MaxSubjectLen = 60;
	static constexpr int32 MaxBodyLen = 1000;
	static constexpr int32 MaxGold = 9999999;
	static constexpr int32 PageSize = 10;
	static constexpr double MailboxRangeMeters = 5.0;

	static FString ResolveItemName(const FString& ItemId);
	static FString FormatGold(int64 Gold);
	static FString ReasonToMessage(const FString& Code);
	static bool ShouldAutoClose(bool bMailboxPresent, const FVector& PlayerWirePos, const FVector& MailboxWirePos);

	void OpenAtMailbox(int64 InMailboxObjectId, const FString& InMailboxName, const FAethervaleInventoryData& InInventory);
	void Close();
	/** Full reset on logout / return to character select. */
	void ResetAccountState();

	void SetTab(EAethervaleMailTab InTab) { ActiveTab = InTab; }
	EAethervaleMailTab GetTab() const { return ActiveTab; }

	void ApplyMailNotice(const FAethervaleMailNoticeData& Notice);
	void ApplyMailPage(const FAethervaleMailPageData& PageData);
	void ApplyMailDetail(const FAethervaleMailDetailData& Detail);
	/** Authoritatively replaces the block list from server MailBlockList. */
	void ApplyBlockList(const FAethervaleMailBlockListData& BlockList);
	void ApplyInventory(const FAethervaleInventoryData& InInventory);
	/** Matches PendingRequestId; returns true if it answered the pending mail mutation. */
	bool ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus);
	/** Matches PendingRequestId or reports a mail error while open. */
	bool ApplyError(const FString& Code, const FString& RequestId);

	bool BeginMutation(EAethervaleMailPendingAction Action, const FString& RequestId);
	void FailMutationSend();
	bool ConsumeRefreshNeeded();

	bool CanClaimSelectedMail() const;
	/** Per Architect ruling: Return is only allowed on mail carrying gold or items. */
	bool CanReturnSelectedMail() const;
	bool CanDeleteSelectedMail() const;

	void SetDraftRecipient(const FString& InRecipient) { DraftRecipient = InRecipient; }
	void SetDraftSubject(const FString& InSubject) { DraftSubject = InSubject; }
	void SetDraftBody(const FString& InBody) { DraftBody = InBody; }
	void SetDraftGold(int32 InGold) { DraftGold = FMath::Clamp(InGold, 0, MaxGold); DraftGoldError.Reset(); }
	void SetDraftGoldText(const FString& InGold);
	void ReportComposeError(const FString& InError);
	FString GetTrimmedDraftSubject() const { return DraftSubject.TrimStartAndEnd(); }
	FString GetComposeGoldError() const
	{
		if (!DraftGoldError.IsEmpty())
		{
			return DraftGoldError;
		}
		if (DraftGold > 0 && DraftGold > Inventory.Gold)
		{
			return TEXT("You do not have enough gold.");
		}
		return FString();
	}
	bool AddDraftAttachment(const FString& ItemId, int32 Quantity, FString& OutError);
	bool RemoveDraftAttachment(const FString& ItemId);
	void ClearComposeDraft();
	bool ValidateCompose(FString& OutError) const;
	int32 CountDraftAttachmentUnits() const;
	int32 CountBagItemQuantity(const FString& ItemId) const;

	bool IsOpen() const { return bOpen; }
	int64 GetMailboxObjectId() const { return MailboxObjectId; }
	const FString& GetMailboxName() const { return MailboxName; }
	int32 GetUnreadCount() const { return UnreadCount; }
	int32 GetOpenCount() const { return OpenCount; }
	int32 GetCurrentPage() const { return CurrentPage; }
	int32 GetTotalCount() const { return TotalCount; }
	bool HasMorePages() const { return bHasMore; }
	const TArray<FAethervaleMailSummary>& GetMails() const { return Mails; }
	bool HasSelectedMail() const { return bHasSelectedMail; }
	const FAethervaleMailDetailData& GetSelectedMail() const { return SelectedMail; }
	const TArray<FString>& GetBlockedNames() const { return BlockedNames; }
	const FAethervaleInventoryData& GetInventory() const { return Inventory; }
	const FString& GetDraftRecipient() const { return DraftRecipient; }
	const FString& GetDraftSubject() const { return DraftSubject; }
	const FString& GetDraftBody() const { return DraftBody; }
	int32 GetDraftGold() const { return DraftGold; }
	const TArray<FAethervaleEconomyItemEntry>& GetDraftAttachments() const { return DraftAttachments; }
	bool IsInFlight() const { return bInFlight; }
	const FString& GetPendingRequestId() const { return PendingRequestId; }
	const FString& GetStatus() const { return Status; }
	bool IsStatusError() const { return bStatusError; }

private:
	bool bOpen = false;
	int64 MailboxObjectId = 0;
	FString MailboxName;
	EAethervaleMailTab ActiveTab = EAethervaleMailTab::Inbox;

	int32 UnreadCount = 0;
	int32 OpenCount = 0;
	int32 CurrentPage = 0;
	int32 TotalCount = 0;
	bool bHasMore = false;
	TArray<FAethervaleMailSummary> Mails;

	bool bHasSelectedMail = false;
	FAethervaleMailDetailData SelectedMail;

	TArray<FString> BlockedNames;
	FAethervaleInventoryData Inventory;

	FString DraftRecipient;
	FString DraftSubject;
	FString DraftBody;
	int32 DraftGold = 0;
	FString DraftGoldError;
	TArray<FAethervaleEconomyItemEntry> DraftAttachments;

	bool bInFlight = false;
	EAethervaleMailPendingAction PendingAction = EAethervaleMailPendingAction::None;
	FString PendingRequestId;
	bool bRefreshNeeded = false;
	FString Status;
	bool bStatusError = false;
};

/**
 * Tabbed Mailbox window (Inbox / Compose / Blocked). Opens only from a mailbox interaction.
 */
class AETHERVALECLIENT_API SAethervaleMailWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleMailWidget) {}
		SLATE_EVENT(FAethervaleMailListRequest, OnRequestPage)
		SLATE_EVENT(FAethervaleMailIdAction, OnReadMail)
		SLATE_EVENT(FAethervaleMailIdAction, OnClaimMail)
		SLATE_EVENT(FAethervaleMailIdAction, OnReturnMail)
		SLATE_EVENT(FAethervaleMailIdAction, OnDeleteMail)
		SLATE_EVENT(FAethervaleMailSendAction, OnSendMail)
		SLATE_EVENT(FAethervaleMailBlockAction, OnBlockPlayer)
		SLATE_EVENT(FAethervaleMailBlockAction, OnUnblockPlayer)
		SLATE_EVENT(FAethervaleMailCloseAction, OnCloseRequested)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void OpenAtMailbox(int64 MailboxObjectId, const FString& MailboxName, const FAethervaleInventoryData& Inventory);
	void Close();
	void ResetAccountState();

	void ApplyMailNotice(const FAethervaleMailNoticeData& Notice);
	void ApplyMailPage(const FAethervaleMailPageData& PageData);
	void ApplyMailDetail(const FAethervaleMailDetailData& Detail);
	void ApplyBlockList(const FAethervaleMailBlockListData& BlockList);
	void ApplyInventory(const FAethervaleInventoryData& Inventory);
	bool ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus);
	bool ApplyError(const FString& Code, const FString& RequestId);
	bool BeginMutation(EAethervaleMailPendingAction Action, const FString& RequestId);
	void FailMutationSend();
	bool ConsumeRefreshNeeded() { return State.ConsumeRefreshNeeded(); }

	bool IsOpen() const { return State.IsOpen(); }
	const FAethervaleMailWindowState& GetState() const { return State; }

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:
	void SelectTab(EAethervaleMailTab Tab);
	void RebuildInbox();
	void RebuildDetail();
	void RebuildComposeAttachments();
	void RebuildBlockedList();
	TSharedRef<SWidget> MakeTabButton(const FString& Label, EAethervaleMailTab Tab);

	FAethervaleMailListRequest OnRequestPage;
	FAethervaleMailIdAction OnReadMail;
	FAethervaleMailIdAction OnClaimMail;
	FAethervaleMailIdAction OnReturnMail;
	FAethervaleMailIdAction OnDeleteMail;
	FAethervaleMailSendAction OnSendMail;
	FAethervaleMailBlockAction OnBlockPlayer;
	FAethervaleMailBlockAction OnUnblockPlayer;
	FAethervaleMailCloseAction OnCloseRequested;

	FAethervaleMailWindowState State;
	TSharedPtr<SScrollBox> InboxListBox;
	TSharedPtr<SScrollBox> DetailItemsBox;
	TSharedPtr<SScrollBox> ComposeAttachBox;
	TSharedPtr<SScrollBox> ComposeBagBox;
	TSharedPtr<SScrollBox> BlockedListBox;
	TSharedPtr<SEditableTextBox> RecipientInputBox;
	TSharedPtr<SEditableTextBox> SubjectInputBox;
	TSharedPtr<SEditableTextBox> BodyInputBox;
	TSharedPtr<SEditableTextBox> GoldInputBox;
	TSharedPtr<SEditableTextBox> BlockNameInputBox;
};
