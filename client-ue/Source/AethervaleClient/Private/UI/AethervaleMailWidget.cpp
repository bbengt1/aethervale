#include "UI/AethervaleMailWidget.h"
#include "UI/AethervaleUITheme.h"
#include "ItemCatalog.h"
#include <string>
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace AethervaleMailUi
{
	FString GroupThousands(int64 Value)
	{
		const int64 Safe = FMath::Max<int64>(0, Value);
		const FString Digits = FString::Printf(TEXT("%lld"), static_cast<long long>(Safe));
		FString Grouped;
		for (int32 Pos = 0; Pos < Digits.Len(); ++Pos)
		{
			if (Pos > 0 && (Digits.Len() - Pos) % 3 == 0)
			{
				Grouped.AppendChar(TEXT(','));
			}
			Grouped.AppendChar(Digits[Pos]);
		}
		return Grouped;
	}

	FLinearColor IdleButton() { return FLinearColor(0.14f, 0.16f, 0.22f, 0.96f); }
	FLinearColor ActiveButton() { return FLinearColor(0.46f, 0.36f, 0.16f, 1.0f); }
	FLinearColor ActionButton() { return FLinearColor(0.18f, 0.44f, 0.24f, 1.0f); }
	FLinearColor DangerButton() { return FLinearColor(0.46f, 0.16f, 0.16f, 0.96f); }
}

FString FAethervaleMailWindowState::ResolveItemName(const FString& ItemId)
{
	const FTCHARToUTF8 Utf8(*ItemId);
	if (const aethervale::FItemDef* Spec = aethervale::FItemCatalog::Lookup(std::string_view(Utf8.Get(), static_cast<size_t>(Utf8.Length()))))
	{
		return FString(UTF8_TO_TCHAR(std::string(Spec->name).c_str()));
	}
	return ItemId;
}

FString FAethervaleMailWindowState::FormatGold(int64 Gold)
{
	return AethervaleMailUi::GroupThousands(FMath::Clamp<int64>(Gold, 0, MaxGold)) + TEXT("g");
}

FString FAethervaleMailWindowState::ReasonToMessage(const FString& Code)
{
	if (Code == TEXT("economy_conflict")) return TEXT("Mailbox was busy. Please try again.");
	if (Code == TEXT("persistence_failed")) return TEXT("Couldn't save your mail action. Nothing changed; please try again.");
	if (Code == TEXT("out_of_range")) return TEXT("Move closer to the mailbox (within 5 m).");
	if (Code == TEXT("caster_dead") || Code == TEXT("dead")) return TEXT("You cannot use a mailbox while dead.");
	if (Code == TEXT("mailbox_full")) return TEXT("Mailbox capacity reached.");
	if (Code == TEXT("mail_not_found")) return TEXT("That mail is no longer available.");
	if (Code == TEXT("player_not_found")) return TEXT("No character with that name was found.");
	if (Code == TEXT("invalid_target")) return TEXT("Cannot send mail to that recipient.");
	if (Code == TEXT("rate_limited")) return TEXT("You are sending mail too fast. Please wait a moment.");
	if (Code == TEXT("item_not_tradable")) return TEXT("That item cannot be mailed.");
	if (Code == TEXT("insufficient_items")) return TEXT("You do not have enough of that item.");
	if (Code == TEXT("insufficient_gold")) return TEXT("You do not have enough gold.");
	if (Code == TEXT("gold_cap")) return TEXT("Claiming this mail would exceed the 9,999,999g gold cap.");
	if (Code == TEXT("inventory_full")) return TEXT("Not enough bag space to claim attachments.");
	if (Code == TEXT("bad_message")) return TEXT("Check the recipient, subject, body, and attachments.");
	if (Code == TEXT("stale_state")) return TEXT("Your zone state changed. Try again.");
	if (Code == TEXT("zone_loading")) return TEXT("Finish loading into the zone before using the mailbox.");
	return TEXT("That mail action could not be completed.");
}

bool FAethervaleMailWindowState::ShouldAutoClose(bool bMailboxPresent, const FVector& PlayerWirePos, const FVector& MailboxWirePos)
{
	if (!bMailboxPresent)
	{
		return true;
	}
	const double Dx = PlayerWirePos.X - MailboxWirePos.X;
	const double Dz = PlayerWirePos.Z - MailboxWirePos.Z;
	return (Dx * Dx + Dz * Dz) > (MailboxRangeMeters * MailboxRangeMeters);
}

void FAethervaleMailWindowState::OpenAtMailbox(int64 InMailboxObjectId, const FString& InMailboxName, const FAethervaleInventoryData& InInventory)
{
	if (InMailboxObjectId <= 0)
	{
		return;
	}
	bOpen = true;
	MailboxObjectId = InMailboxObjectId;
	MailboxName = InMailboxName.IsEmpty() ? FString(TEXT("Mailbox")) : InMailboxName;
	ActiveTab = EAethervaleMailTab::Inbox;
	Inventory = InInventory;
	bHasSelectedMail = false;
	SelectedMail = FAethervaleMailDetailData();
	Status.Reset();
	bStatusError = false;
}

void FAethervaleMailWindowState::Close()
{
	bOpen = false;
	MailboxObjectId = 0;
	MailboxName.Reset();
	bHasSelectedMail = false;
	SelectedMail = FAethervaleMailDetailData();
	bInFlight = false;
	PendingAction = EAethervaleMailPendingAction::None;
	PendingRequestId.Reset();
	bRefreshNeeded = false;
	Status.Reset();
	bStatusError = false;
}

void FAethervaleMailWindowState::ResetAccountState()
{
	Close();
	UnreadCount = 0;
	OpenCount = 0;
	CurrentPage = 0;
	TotalCount = 0;
	bHasMore = false;
	Mails.Reset();
	BlockedNames.Reset();
	ClearComposeDraft();
}

void FAethervaleMailWindowState::ApplyMailNotice(const FAethervaleMailNoticeData& Notice)
{
	UnreadCount = FMath::Max(0, Notice.UnreadCount);
	OpenCount = FMath::Max(0, Notice.OpenCount);
}

void FAethervaleMailWindowState::ApplyMailPage(const FAethervaleMailPageData& PageData)
{
	CurrentPage = FMath::Max(0, PageData.Page);
	TotalCount = FMath::Max(0, PageData.TotalCount);
	bHasMore = PageData.bHasMore;
	Mails = PageData.Mails;

	if (bHasSelectedMail)
	{
		bool bStillPresent = false;
		for (const FAethervaleMailSummary& Row : Mails)
		{
			if (Row.MailId == SelectedMail.MailId)
			{
				bStillPresent = true;
				break;
			}
		}
		if (!bStillPresent)
		{
			bHasSelectedMail = false;
			SelectedMail = FAethervaleMailDetailData();
		}
	}
}

void FAethervaleMailWindowState::ApplyMailDetail(const FAethervaleMailDetailData& Detail)
{
	SelectedMail = Detail;
	bHasSelectedMail = Detail.MailId > 0;
	for (FAethervaleMailSummary& Row : Mails)
	{
		if (Row.MailId == Detail.MailId)
		{
			Row.bIsRead = true;
			Row.Gold = Detail.Gold;
			Row.AttachmentCount = Detail.Items.Num();
			Row.bCanReturn = Detail.bCanReturn;
			break;
		}
	}
}

void FAethervaleMailWindowState::ApplyBlockList(const FAethervaleMailBlockListData& BlockList)
{
	BlockedNames = BlockList.BlockedNames;
	if (bOpen && ActiveTab == EAethervaleMailTab::Blocked)
	{
		Status = TEXT("Block list updated.");
		bStatusError = false;
	}
}

void FAethervaleMailWindowState::ApplyInventory(const FAethervaleInventoryData& InInventory)
{
	Inventory = InInventory;
}

bool FAethervaleMailWindowState::ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus)
{
	if (!bInFlight || RequestId.IsEmpty() || RequestId != PendingRequestId)
	{
		return false;
	}
	const EAethervaleMailPendingAction CompletedAction = PendingAction;
	bInFlight = false;
	PendingAction = EAethervaleMailPendingAction::None;
	PendingRequestId.Reset();

	if (ResultStatus == TEXT("ok") || ResultStatus == TEXT("completed"))
	{
		bRefreshNeeded = true;
		bStatusError = false;
		switch (CompletedAction)
		{
		case EAethervaleMailPendingAction::Send:
			ClearComposeDraft();
			Status = TEXT("Mail sent.");
			break;
		case EAethervaleMailPendingAction::Claim:
			if (bHasSelectedMail)
			{
				SelectedMail.Gold = 0;
				SelectedMail.Items.Reset();
				SelectedMail.bCanReturn = false;
			}
			Status = TEXT("Attachments claimed.");
			break;
		case EAethervaleMailPendingAction::Return:
			bHasSelectedMail = false;
			SelectedMail = FAethervaleMailDetailData();
			Status = TEXT("Mail returned to sender.");
			break;
		case EAethervaleMailPendingAction::Delete:
			bHasSelectedMail = false;
			SelectedMail = FAethervaleMailDetailData();
			Status = TEXT("Mail deleted.");
			break;
		default:
			Status = TEXT("Done.");
			break;
		}
	}
	else
	{
		Status = ReasonToMessage(ResultStatus);
		bStatusError = true;
	}
	return true;
}

bool FAethervaleMailWindowState::ApplyError(const FString& Code, const FString& RequestId)
{
	if (!bOpen)
	{
		return false;
	}
	const bool bMatchesPending = bInFlight && !RequestId.IsEmpty() && RequestId == PendingRequestId;
	if (bMatchesPending)
	{
		bInFlight = false;
		PendingAction = EAethervaleMailPendingAction::None;
		if (Code != TEXT("economy_conflict") && Code != TEXT("persistence_failed"))
		{
			PendingRequestId.Reset();
		}
		Status = ReasonToMessage(Code);
		bStatusError = true;
		return true;
	}
	if (Code == TEXT("mailbox_full") || Code == TEXT("mail_not_found") || Code == TEXT("player_not_found")
		|| Code == TEXT("rate_limited") || Code == TEXT("invalid_target") || Code == TEXT("item_not_tradable")
		|| Code == TEXT("insufficient_items") || Code == TEXT("insufficient_gold") || Code == TEXT("gold_cap")
		|| Code == TEXT("inventory_full") || Code == TEXT("out_of_range") || Code == TEXT("caster_dead")
		|| Code == TEXT("economy_conflict") || Code == TEXT("persistence_failed"))
	{
		Status = ReasonToMessage(Code);
		bStatusError = true;
		return true;
	}
	return false;
}

bool FAethervaleMailWindowState::BeginMutation(EAethervaleMailPendingAction Action, const FString& RequestId)
{
	if (!bOpen || bInFlight || Action == EAethervaleMailPendingAction::None || RequestId.IsEmpty())
	{
		return false;
	}
	bInFlight = true;
	PendingAction = Action;
	PendingRequestId = RequestId;
	Status = TEXT("Working...");
	bStatusError = false;
	return true;
}

void FAethervaleMailWindowState::FailMutationSend()
{
	if (bInFlight)
	{
		bInFlight = false;
		PendingAction = EAethervaleMailPendingAction::None;
		Status = TEXT("Couldn't reach the server. Please try again.");
		bStatusError = true;
	}
}

bool FAethervaleMailWindowState::ConsumeRefreshNeeded()
{
	const bool bNeeded = bOpen && bRefreshNeeded;
	bRefreshNeeded = false;
	return bNeeded;
}

bool FAethervaleMailWindowState::CanClaimSelectedMail() const
{
	if (!bOpen || !bHasSelectedMail || bInFlight)
	{
		return false;
	}
	return SelectedMail.Gold > 0 || SelectedMail.Items.Num() > 0;
}

bool FAethervaleMailWindowState::CanReturnSelectedMail() const
{
	if (!bOpen || !bHasSelectedMail || bInFlight)
	{
		return false;
	}
	const bool bHasAssets = SelectedMail.Gold > 0 || SelectedMail.Items.Num() > 0;
	return SelectedMail.bCanReturn && bHasAssets;
}

bool FAethervaleMailWindowState::CanDeleteSelectedMail() const
{
	if (!bOpen || !bHasSelectedMail || bInFlight)
	{
		return false;
	}
	return SelectedMail.Gold == 0 && SelectedMail.Items.Num() == 0;
}

int32 FAethervaleMailWindowState::CountDraftAttachmentUnits() const
{
	int32 Total = 0;
	for (const FAethervaleEconomyItemEntry& Entry : DraftAttachments)
	{
		Total += Entry.Quantity;
	}
	return Total;
}

int32 FAethervaleMailWindowState::CountBagItemQuantity(const FString& ItemId) const
{
	int32 Total = 0;
	for (const FAethervaleBagSlot& Slot : Inventory.Bag)
	{
		if (!Slot.ItemId.IsEmpty() && Slot.Quantity > 0 && Slot.ItemId == ItemId)
		{
			Total += Slot.Quantity;
		}
	}
	return Total;
}

bool FAethervaleMailWindowState::AddDraftAttachment(const FString& ItemId, int32 Quantity, FString& OutError)
{
	if (ItemId.IsEmpty() || Quantity <= 0)
	{
		OutError = TEXT("Select a valid item.");
		return false;
	}
	const int32 Owned = CountBagItemQuantity(ItemId);
	const int32 CurrentUnits = CountDraftAttachmentUnits();
	if (CurrentUnits + Quantity > MaxAttachmentUnits)
	{
		OutError = TEXT("Maximum 200 total item units per mail.");
		return false;
	}
	for (FAethervaleEconomyItemEntry& Entry : DraftAttachments)
	{
		if (Entry.ItemId == ItemId)
		{
			if (Entry.Quantity + Quantity > Owned)
			{
				OutError = TEXT("You do not have enough of that item.");
				return false;
			}
			Entry.Quantity += Quantity;
			return true;
		}
	}
	if (DraftAttachments.Num() >= MaxAttachments)
	{
		OutError = TEXT("At most 5 item stacks per mail.");
		return false;
	}
	if (Quantity > Owned)
	{
		OutError = TEXT("You do not have enough of that item.");
		return false;
	}
	FAethervaleEconomyItemEntry Added;
	Added.ItemId = ItemId;
	Added.Quantity = Quantity;
	DraftAttachments.Add(MoveTemp(Added));
	return true;
}

bool FAethervaleMailWindowState::RemoveDraftAttachment(const FString& ItemId)
{
	const int32 Removed = DraftAttachments.RemoveAll([&ItemId](const FAethervaleEconomyItemEntry& E) { return E.ItemId == ItemId; });
	return Removed > 0;
}

void FAethervaleMailWindowState::ClearComposeDraft()
{
	DraftRecipient.Reset();
	DraftSubject.Reset();
	DraftBody.Reset();
	DraftGold = 0;
	DraftGoldError.Reset();
	DraftAttachments.Reset();
}

void FAethervaleMailWindowState::SetDraftGoldText(const FString& InGold)
{
	int32 Parsed = 0;
	FString Err;
	if (!AethervaleEconomyInput::ParseGold(InGold, MaxGold, Parsed, Err))
	{
		DraftGoldError = Err;
		return;
	}
	DraftGold = Parsed;
	DraftGoldError.Reset();
}

void FAethervaleMailWindowState::ReportComposeError(const FString& InError)
{
	Status = InError;
	bStatusError = true;
}

bool FAethervaleMailWindowState::ValidateCompose(FString& OutError) const
{
	if (DraftRecipient.TrimStartAndEnd().IsEmpty())
	{
		OutError = TEXT("Enter a recipient name.");
		return false;
	}
	const FString TrimmedSubject = GetTrimmedDraftSubject();
	if (TrimmedSubject.IsEmpty() || AethervaleEconomyInput::CountCharacters(TrimmedSubject) > MaxSubjectLen)
	{
		OutError = TEXT("Subject must be 1 to 60 characters.");
		return false;
	}
	if (AethervaleEconomyInput::HasDisallowedControlCharacters(TrimmedSubject, false))
	{
		OutError = TEXT("Subject cannot contain control characters.");
		return false;
	}
	if (AethervaleEconomyInput::CountCharacters(DraftBody) > MaxBodyLen)
	{
		OutError = TEXT("Body must be at most 1000 characters.");
		return false;
	}
	if (AethervaleEconomyInput::HasDisallowedControlCharacters(DraftBody, true))
	{
		OutError = TEXT("Body cannot contain control characters other than newlines.");
		return false;
	}
	if (!DraftGoldError.IsEmpty())
	{
		OutError = DraftGoldError;
		return false;
	}
	if (DraftGold < 0 || DraftGold > MaxGold || DraftGold > Inventory.Gold)
	{
		OutError = TEXT("You do not have enough gold.");
		return false;
	}
	if (DraftAttachments.Num() > MaxAttachments || CountDraftAttachmentUnits() > MaxAttachmentUnits)
	{
		OutError = TEXT("Too many attachments.");
		return false;
	}
	return true;
}

void SAethervaleMailWidget::Construct(const FArguments& InArgs)
{
	OnRequestPage = InArgs._OnRequestPage;
	OnReadMail = InArgs._OnReadMail;
	OnClaimMail = InArgs._OnClaimMail;
	OnReturnMail = InArgs._OnReturnMail;
	OnDeleteMail = InArgs._OnDeleteMail;
	OnSendMail = InArgs._OnSendMail;
	OnBlockPlayer = InArgs._OnBlockPlayer;
	OnUnblockPlayer = InArgs._OnUnblockPlayer;
	OnCloseRequested = InArgs._OnCloseRequested;

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(680.0f)
		[
			FAethervaleUITheme::MakeOrnatePanel(
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text_Lambda([this]()
						{
							return FText::FromString(FString::Printf(TEXT("%s (%d unread)"), *State.GetMailboxName(), State.GetUnreadCount()));
						})
						.Font(FAethervaleUITheme::MakeFont(12, true))
						.ColorAndOpacity(FAethervaleUITheme::TextGold())
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SButton)
						.ButtonColorAndOpacity(AethervaleMailUi::DangerButton())
						.OnClicked_Lambda([this]()
						{
							Close();
							OnCloseRequested.ExecuteIfBound();
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("X")))
							.Font(FAethervaleUITheme::MakeFont(10, true))
							.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
					[
						MakeTabButton(TEXT("Inbox"), EAethervaleMailTab::Inbox)
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
					[
						MakeTabButton(TEXT("Compose"), EAethervaleMailTab::Compose)
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						MakeTabButton(TEXT("Blocked"), EAethervaleMailTab::Blocked)
					]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					.Visibility_Lambda([this]() { return State.GetTab() == EAethervaleMailTab::Inbox ? EVisibility::Visible : EVisibility::Collapsed; })
					+ SHorizontalBox::Slot().FillWidth(0.48f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBox).HeightOverride(230.0f)
							[
								SAssignNew(InboxListBox, SScrollBox)
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 0.0f)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 4.0f, 0.0f)
							[
								SNew(SButton)
								.ButtonColorAndOpacity(AethervaleMailUi::IdleButton())
								.IsEnabled_Lambda([this]() { return State.GetCurrentPage() > 0; })
								.OnClicked_Lambda([this]()
								{
									OnRequestPage.ExecuteIfBound(FMath::Max(0, State.GetCurrentPage() - 1));
									return FReply::Handled();
								})
								[
									SNew(STextBlock).Text(FText::FromString(TEXT("Prev"))).Font(FAethervaleUITheme::MakeFont(9))
								]
							]
							+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
							[
								SNew(STextBlock)
								.Text_Lambda([this]()
								{
									return FText::FromString(FString::Printf(TEXT("Page %d (%d total)"), State.GetCurrentPage() + 1, State.GetTotalCount()));
								})
								.Font(FAethervaleUITheme::MakeFont(9))
								.ColorAndOpacity(FAethervaleUITheme::TextMuted())
								.Justification(ETextJustify::Center)
							]
							+ SHorizontalBox::Slot().AutoWidth()
							[
								SNew(SButton)
								.ButtonColorAndOpacity(AethervaleMailUi::IdleButton())
								.IsEnabled_Lambda([this]() { return State.HasMorePages(); })
								.OnClicked_Lambda([this]()
								{
									OnRequestPage.ExecuteIfBound(State.GetCurrentPage() + 1);
									return FReply::Handled();
								})
								[
									SNew(STextBlock).Text(FText::FromString(TEXT("Next"))).Font(FAethervaleUITheme::MakeFont(9))
								]
							]
						]
					]
					+ SHorizontalBox::Slot().FillWidth(0.52f).Padding(6.0f, 0.0f, 0.0f, 0.0f)
					[
						SNew(SBorder)
						.BorderImage(FAethervaleUITheme::WhiteBrush())
						.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
						.Padding(FMargin(8.0f))
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
							[
								SNew(STextBlock)
								.Text_Lambda([this]()
								{
									return State.HasSelectedMail()
										? FText::FromString(State.GetSelectedMail().Subject)
										: FText::FromString(TEXT("Select a mail to read."));
								})
								.Font(FAethervaleUITheme::MakeFont(10, true))
								.ColorAndOpacity(FAethervaleUITheme::TextGold())
								.AutoWrapText(true)
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
							[
								SNew(STextBlock)
								.Text_Lambda([this]()
								{
									if (!State.HasSelectedMail()) return FText::GetEmpty();
									return FText::FromString(FString::Printf(TEXT("From: %s (%s)"), *State.GetSelectedMail().SenderName, *State.GetSelectedMail().Kind));
								})
								.Font(FAethervaleUITheme::MakeFont(9))
								.ColorAndOpacity(FAethervaleUITheme::TextMuted())
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
							[
								SNew(STextBlock)
								.Text_Lambda([this]() { return State.HasSelectedMail() ? FText::FromString(State.GetSelectedMail().Body) : FText::GetEmpty(); })
								.Font(FAethervaleUITheme::MakeFont(9))
								.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
								.AutoWrapText(true)
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
							[
								SNew(STextBlock)
								.Text_Lambda([this]()
								{
									if (!State.HasSelectedMail() || State.GetSelectedMail().Gold <= 0) return FText::GetEmpty();
									return FText::FromString(TEXT("Gold: ") + FAethervaleMailWindowState::FormatGold(State.GetSelectedMail().Gold));
								})
								.Font(FAethervaleUITheme::MakeFont(9, true))
								.ColorAndOpacity(FAethervaleUITheme::TextGold())
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
							[
								SNew(SBox).HeightOverride(70.0f)
								[
									SAssignNew(DetailItemsBox, SScrollBox)
								]
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
								[
									SNew(SButton)
									.ButtonColorAndOpacity(AethervaleMailUi::ActionButton())
									.IsEnabled_Lambda([this]() { return State.CanClaimSelectedMail(); })
									.OnClicked_Lambda([this]()
									{
										if (State.CanClaimSelectedMail())
										{
											OnClaimMail.ExecuteIfBound(State.GetSelectedMail().MailId);
										}
										return FReply::Handled();
									})
									[
										SNew(STextBlock).Text(FText::FromString(TEXT("Claim"))).Font(FAethervaleUITheme::MakeFont(9, true)).ColorAndOpacity(FAethervaleUITheme::TextPrimary())
									]
								]
								+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
								[
									SNew(SButton)
									.ButtonColorAndOpacity(AethervaleMailUi::IdleButton())
									.Visibility_Lambda([this]() { return State.CanReturnSelectedMail() ? EVisibility::Visible : EVisibility::Collapsed; })
									.IsEnabled_Lambda([this]() { return State.CanReturnSelectedMail(); })
									.OnClicked_Lambda([this]()
									{
										if (State.CanReturnSelectedMail())
										{
											OnReturnMail.ExecuteIfBound(State.GetSelectedMail().MailId);
										}
										return FReply::Handled();
									})
									[
										SNew(STextBlock).Text(FText::FromString(TEXT("Return"))).Font(FAethervaleUITheme::MakeFont(9, true)).ColorAndOpacity(FAethervaleUITheme::TextGold())
									]
								]
								+ SHorizontalBox::Slot().AutoWidth()
								[
									SNew(SButton)
									.ButtonColorAndOpacity(AethervaleMailUi::DangerButton())
									.IsEnabled_Lambda([this]() { return State.CanDeleteSelectedMail(); })
									.OnClicked_Lambda([this]()
									{
										if (State.CanDeleteSelectedMail())
										{
											OnDeleteMail.ExecuteIfBound(State.GetSelectedMail().MailId);
										}
										return FReply::Handled();
									})
									[
										SNew(STextBlock).Text(FText::FromString(TEXT("Delete"))).Font(FAethervaleUITheme::MakeFont(9, true)).ColorAndOpacity(FAethervaleUITheme::TextPrimary())
									]
								]
							]
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SVerticalBox)
					.Visibility_Lambda([this]() { return State.GetTab() == EAethervaleMailTab::Compose ? EVisibility::Visible : EVisibility::Collapsed; })
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
					[
						SAssignNew(RecipientInputBox, SEditableTextBox)
						.HintText(FText::FromString(TEXT("Recipient character name")))
						.Font(FAethervaleUITheme::MakeFont(9))
						.OnTextChanged_Lambda([this](const FText& T) { State.SetDraftRecipient(T.ToString()); })
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
					[
						SAssignNew(SubjectInputBox, SEditableTextBox)
						.HintText(FText::FromString(TEXT("Subject (1-60 chars)")))
						.Font(FAethervaleUITheme::MakeFont(9))
						.OnTextChanged_Lambda([this](const FText& T) { State.SetDraftSubject(T.ToString()); })
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
					[
						SAssignNew(BodyInputBox, SEditableTextBox)
						.HintText(FText::FromString(TEXT("Message body (optional, up to 1000 chars)")))
						.Font(FAethervaleUITheme::MakeFont(9))
						.OnTextChanged_Lambda([this](const FText& T) { State.SetDraftBody(T.ToString()); })
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SNew(STextBlock).Text(FText::FromString(TEXT("Gold:"))).Font(FAethervaleUITheme::MakeFont(9)).ColorAndOpacity(FAethervaleUITheme::TextGold())
						]
						+ SHorizontalBox::Slot().FillWidth(0.4f).Padding(0.0f, 0.0f, 8.0f, 0.0f)
						[
							SAssignNew(GoldInputBox, SEditableTextBox)
							.HintText(FText::FromString(TEXT("0")))
							.Font(FAethervaleUITheme::MakeFont(9))
							.OnTextChanged_Lambda([this](const FText& T) { State.SetDraftGoldText(T.ToString()); })
						]
						+ SHorizontalBox::Slot().FillWidth(0.6f).VAlign(VAlign_Center)
						[
							SNew(STextBlock)
							.Text_Lambda([this]() { return FText::FromString(TEXT("Your Gold: ") + FAethervaleMailWindowState::FormatGold(State.GetInventory().Gold)); })
							.Font(FAethervaleUITheme::MakeFont(9))
							.ColorAndOpacity(FAethervaleUITheme::TextMuted())
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(0.5f).Padding(0.0f, 0.0f, 4.0f, 0.0f)
						[
							SNew(SBox).HeightOverride(80.0f)
							[
								SAssignNew(ComposeAttachBox, SScrollBox)
							]
						]
						+ SHorizontalBox::Slot().FillWidth(0.5f).Padding(4.0f, 0.0f, 0.0f, 0.0f)
						[
							SNew(SBox).HeightOverride(80.0f)
							[
								SAssignNew(ComposeBagBox, SScrollBox)
							]
						]
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SButton)
						.ButtonColorAndOpacity(AethervaleMailUi::ActionButton())
						.IsEnabled_Lambda([this]() { return !State.IsInFlight(); })
						.OnClicked_Lambda([this]()
						{
							FString Err;
							if (State.ValidateCompose(Err))
							{
								OnSendMail.ExecuteIfBound(
									State.GetDraftRecipient(),
									State.GetTrimmedDraftSubject(),
									State.GetDraftBody(),
									State.GetDraftAttachments(),
									State.GetDraftGold());
							}
							else
							{
								State.ReportComposeError(Err);
							}
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("Send Mail")))
							.Font(FAethervaleUITheme::MakeFont(10, true))
							.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
							.Justification(ETextJustify::Center)
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SVerticalBox)
					.Visibility_Lambda([this]() { return State.GetTab() == EAethervaleMailTab::Blocked ? EVisibility::Visible : EVisibility::Collapsed; })
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SAssignNew(BlockNameInputBox, SEditableTextBox)
							.HintText(FText::FromString(TEXT("Character name to block")))
							.Font(FAethervaleUITheme::MakeFont(9))
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SButton)
							.ButtonColorAndOpacity(AethervaleMailUi::DangerButton())
							.OnClicked_Lambda([this]()
							{
								if (BlockNameInputBox.IsValid())
								{
									const FString Target = BlockNameInputBox->GetText().ToString().TrimStartAndEnd();
									if (!Target.IsEmpty())
									{
										OnBlockPlayer.ExecuteIfBound(Target);
										BlockNameInputBox->SetText(FText::GetEmpty());
									}
								}
								return FReply::Handled();
							})
							[
								SNew(STextBlock).Text(FText::FromString(TEXT("Block"))).Font(FAethervaleUITheme::MakeFont(9, true)).ColorAndOpacity(FAethervaleUITheme::TextPrimary())
							]
						]
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBox).HeightOverride(190.0f)
						[
							SAssignNew(BlockedListBox, SScrollBox)
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 0.0f)
				[
					SNew(STextBlock)
					.Text_Lambda([this]()
					{
						if (State.GetTab() == EAethervaleMailTab::Compose && !State.GetComposeGoldError().IsEmpty())
						{
							return FText::FromString(State.GetComposeGoldError());
						}
						return FText::FromString(State.GetStatus());
					})
					.Font(FAethervaleUITheme::MakeFont(9, true))
					.ColorAndOpacity_Lambda([this]()
					{
						const bool bGoldError = State.GetTab() == EAethervaleMailTab::Compose && !State.GetComposeGoldError().IsEmpty();
						return (State.IsStatusError() || bGoldError) ? FAethervaleUITheme::TextDanger() : FAethervaleUITheme::TextSuccess();
					})
					.AutoWrapText(true)
				]
			)
		]
	];

	SetVisibility(EVisibility::Collapsed);
}

TSharedRef<SWidget> SAethervaleMailWidget::MakeTabButton(const FString& Label, EAethervaleMailTab Tab)
{
	return SNew(SButton)
		.ButtonColorAndOpacity_Lambda([this, Tab]() { return State.GetTab() == Tab ? AethervaleMailUi::ActiveButton() : AethervaleMailUi::IdleButton(); })
		.OnClicked_Lambda([this, Tab]() { SelectTab(Tab); return FReply::Handled(); })
		[
			SNew(STextBlock)
			.Text(FText::FromString(Label))
			.Font(FAethervaleUITheme::MakeFont(10, true))
			.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
		];
}

void SAethervaleMailWidget::SelectTab(EAethervaleMailTab Tab)
{
	State.SetTab(Tab);
	if (Tab == EAethervaleMailTab::Compose)
	{
		RebuildComposeAttachments();
	}
	else if (Tab == EAethervaleMailTab::Blocked)
	{
		RebuildBlockedList();
	}
}

void SAethervaleMailWidget::OpenAtMailbox(int64 MailboxObjectId, const FString& MailboxName, const FAethervaleInventoryData& Inventory)
{
	State.OpenAtMailbox(MailboxObjectId, MailboxName, Inventory);
	RebuildInbox();
	RebuildDetail();
	RebuildComposeAttachments();
	RebuildBlockedList();
	SetVisibility(State.IsOpen() ? EVisibility::Visible : EVisibility::Collapsed);
}

void SAethervaleMailWidget::Close()
{
	State.Close();
	SetVisibility(EVisibility::Collapsed);
}

void SAethervaleMailWidget::ResetAccountState()
{
	State.ResetAccountState();
	SetVisibility(EVisibility::Collapsed);
}

void SAethervaleMailWidget::ApplyMailNotice(const FAethervaleMailNoticeData& Notice)
{
	State.ApplyMailNotice(Notice);
}

void SAethervaleMailWidget::ApplyMailPage(const FAethervaleMailPageData& PageData)
{
	State.ApplyMailPage(PageData);
	RebuildInbox();
	RebuildDetail();
}

void SAethervaleMailWidget::ApplyMailDetail(const FAethervaleMailDetailData& Detail)
{
	State.ApplyMailDetail(Detail);
	RebuildInbox();
	RebuildDetail();
}

void SAethervaleMailWidget::ApplyBlockList(const FAethervaleMailBlockListData& BlockList)
{
	State.ApplyBlockList(BlockList);
	RebuildBlockedList();
}

void SAethervaleMailWidget::ApplyInventory(const FAethervaleInventoryData& Inventory)
{
	State.ApplyInventory(Inventory);
	if (State.IsOpen())
	{
		RebuildComposeAttachments();
	}
}

bool SAethervaleMailWidget::ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus)
{
	const bool bHandled = State.ApplyEconomyResult(RequestId, ResultStatus);
	if (bHandled)
	{
		if (RecipientInputBox.IsValid() && State.GetDraftRecipient().IsEmpty())
		{
			RecipientInputBox->SetText(FText::GetEmpty());
			if (SubjectInputBox.IsValid()) SubjectInputBox->SetText(FText::GetEmpty());
			if (BodyInputBox.IsValid()) BodyInputBox->SetText(FText::GetEmpty());
			if (GoldInputBox.IsValid()) GoldInputBox->SetText(FText::GetEmpty());
		}
		RebuildInbox();
		RebuildDetail();
		RebuildComposeAttachments();
	}
	return bHandled;
}

bool SAethervaleMailWidget::ApplyError(const FString& Code, const FString& RequestId)
{
	return State.ApplyError(Code, RequestId);
}

bool SAethervaleMailWidget::BeginMutation(EAethervaleMailPendingAction Action, const FString& RequestId)
{
	return State.BeginMutation(Action, RequestId);
}

void SAethervaleMailWidget::FailMutationSend()
{
	State.FailMutationSend();
}

FReply SAethervaleMailWidget::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	(void)MyGeometry;
	(void)MouseEvent;
	return FReply::Handled();
}

void SAethervaleMailWidget::RebuildInbox()
{
	if (!InboxListBox.IsValid())
	{
		return;
	}
	InboxListBox->ClearChildren();
	for (const FAethervaleMailSummary& Row : State.GetMails())
	{
		const int64 MailIdCopy = Row.MailId;
		const FString AssetsTag = (Row.Gold > 0 || Row.AttachmentCount > 0) ? TEXT(" [*]") : TEXT("");
		const FString Label = FString::Printf(TEXT("%s%s - %s%s"),
			Row.bIsRead ? TEXT("") : TEXT("[NEW] "),
			*Row.SenderName,
			*Row.Subject,
			*AssetsTag);
		InboxListBox->AddSlot().Padding(0.0f, 2.0f)
		[
			SNew(SButton)
			.ButtonColorAndOpacity(State.HasSelectedMail() && State.GetSelectedMail().MailId == Row.MailId
				? AethervaleMailUi::ActiveButton() : AethervaleMailUi::IdleButton())
			.OnClicked_Lambda([this, MailIdCopy]()
			{
				OnReadMail.ExecuteIfBound(MailIdCopy);
				return FReply::Handled();
			})
			[
				SNew(STextBlock)
				.Text(FText::FromString(Label))
				.Font(FAethervaleUITheme::MakeFont(9, !Row.bIsRead))
				.ColorAndOpacity(Row.bIsRead ? FAethervaleUITheme::TextPrimary() : FAethervaleUITheme::TextGold())
			]
		];
	}
}

void SAethervaleMailWidget::RebuildDetail()
{
	if (!DetailItemsBox.IsValid())
	{
		return;
	}
	DetailItemsBox->ClearChildren();
	if (!State.HasSelectedMail())
	{
		return;
	}
	for (const FAethervaleEconomyItemEntry& Item : State.GetSelectedMail().Items)
	{
		DetailItemsBox->AddSlot().Padding(0.0f, 2.0f)
		[
			SNew(STextBlock)
			.Text(FText::FromString(FString::Printf(TEXT("Attachment: %s x%d"),
				*FAethervaleMailWindowState::ResolveItemName(Item.ItemId), Item.Quantity)))
			.Font(FAethervaleUITheme::MakeFont(9))
			.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
		];
	}
}

void SAethervaleMailWidget::RebuildComposeAttachments()
{
	if (ComposeAttachBox.IsValid())
	{
		ComposeAttachBox->ClearChildren();
		for (const FAethervaleEconomyItemEntry& Entry : State.GetDraftAttachments())
		{
			const FString ItemIdCopy = Entry.ItemId;
			ComposeAttachBox->AddSlot().Padding(0.0f, 2.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(FString::Printf(TEXT("%s x%d"), *FAethervaleMailWindowState::ResolveItemName(Entry.ItemId), Entry.Quantity)))
					.Font(FAethervaleUITheme::MakeFont(8))
					.ColorAndOpacity(FAethervaleUITheme::TextGold())
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton)
					.ButtonColorAndOpacity(AethervaleMailUi::IdleButton())
					.OnClicked_Lambda([this, ItemIdCopy]()
					{
						State.RemoveDraftAttachment(ItemIdCopy);
						RebuildComposeAttachments();
						return FReply::Handled();
					})
					[
						SNew(STextBlock).Text(FText::FromString(TEXT("X"))).Font(FAethervaleUITheme::MakeFont(8)).ColorAndOpacity(FAethervaleUITheme::TextDanger())
					]
				]
			];
		}
	}

	if (ComposeBagBox.IsValid())
	{
		ComposeBagBox->ClearChildren();
		TSet<FString> Seen;
		for (const FAethervaleBagSlot& Slot : State.GetInventory().Bag)
		{
			if (Slot.ItemId.IsEmpty() || Slot.Quantity <= 0 || Seen.Contains(Slot.ItemId))
			{
				continue;
			}
			Seen.Add(Slot.ItemId);
			const FString ItemIdCopy = Slot.ItemId;
			const int32 Owned = State.CountBagItemQuantity(ItemIdCopy);
			ComposeBagBox->AddSlot().Padding(0.0f, 2.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(FString::Printf(TEXT("%s (%d)"), *FAethervaleMailWindowState::ResolveItemName(ItemIdCopy), Owned)))
					.Font(FAethervaleUITheme::MakeFont(8))
					.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton)
					.ButtonColorAndOpacity(AethervaleMailUi::IdleButton())
					.OnClicked_Lambda([this, ItemIdCopy]()
					{
						FString Err;
						if (State.AddDraftAttachment(ItemIdCopy, 1, Err))
						{
							RebuildComposeAttachments();
						}
						return FReply::Handled();
					})
					[
						SNew(STextBlock).Text(FText::FromString(TEXT("+1"))).Font(FAethervaleUITheme::MakeFont(8, true)).ColorAndOpacity(FAethervaleUITheme::TextGold())
					]
				]
			];
		}
	}
}

void SAethervaleMailWidget::RebuildBlockedList()
{
	if (!BlockedListBox.IsValid())
	{
		return;
	}
	BlockedListBox->ClearChildren();
	for (const FString& Name : State.GetBlockedNames())
	{
		const FString NameCopy = Name;
		BlockedListBox->AddSlot().Padding(0.0f, 2.0f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.Text(FText::FromString(NameCopy))
				.Font(FAethervaleUITheme::MakeFont(9))
				.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SButton)
				.ButtonColorAndOpacity(AethervaleMailUi::IdleButton())
				.OnClicked_Lambda([this, NameCopy]()
				{
					OnUnblockPlayer.ExecuteIfBound(NameCopy);
					return FReply::Handled();
				})
				[
					SNew(STextBlock).Text(FText::FromString(TEXT("Unblock"))).Font(FAethervaleUITheme::MakeFont(8, true)).ColorAndOpacity(FAethervaleUITheme::TextGold())
				]
			]
		];
	}
}
