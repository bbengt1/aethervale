#include "UI/AethervaleTradeWidget.h"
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

namespace AethervaleTradeUi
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
	FLinearColor ConfirmButton() { return FLinearColor(0.18f, 0.44f, 0.24f, 1.0f); }
	FLinearColor CancelButton() { return FLinearColor(0.46f, 0.16f, 0.16f, 0.96f); }
}

void FAethervaleTradeInviteState::Show(const FAethervaleTradeInvitedData& Invite)
{
	bActive = Invite.TradeId > 0;
	TradeId = Invite.TradeId;
	FromEntityId = Invite.FromEntityId;
	FromName = Invite.FromName;
	const float Seconds = Invite.ExpiresInMs > 0 ? static_cast<float>(Invite.ExpiresInMs) / 1000.0f : DefaultTimeoutSeconds;
	RemainingSeconds = FMath::Clamp(Seconds, 1.0f, DefaultTimeoutSeconds);
}

void FAethervaleTradeInviteState::Dismiss()
{
	bActive = false;
	TradeId = 0;
	FromEntityId = 0;
	FromName.Reset();
	RemainingSeconds = 0.0f;
}

bool FAethervaleTradeInviteState::Tick(float DeltaSeconds)
{
	if (!bActive || DeltaSeconds <= 0.0f)
	{
		return false;
	}
	RemainingSeconds -= DeltaSeconds;
	if (RemainingSeconds <= 0.0f)
	{
		Dismiss();
		return true;
	}
	return false;
}

FString FAethervaleTradeWindowState::ResolveItemName(const FString& ItemId)
{
	const FTCHARToUTF8 Utf8(*ItemId);
	if (const aethervale::FItemDef* Spec = aethervale::FItemCatalog::Lookup(std::string_view(Utf8.Get(), static_cast<size_t>(Utf8.Length()))))
	{
		return FString(UTF8_TO_TCHAR(std::string(Spec->name).c_str()));
	}
	return ItemId;
}

FString FAethervaleTradeWindowState::FormatGold(int64 Gold)
{
	return AethervaleTradeUi::GroupThousands(FMath::Clamp<int64>(Gold, 0, MaxGold)) + TEXT("g");
}

FString FAethervaleTradeWindowState::ReasonToMessage(const FString& Code)
{
	if (Code == TEXT("economy_conflict")) return TEXT("Trade could not complete because one character was busy. Please confirm again.");
	if (Code == TEXT("persistence_failed")) return TEXT("Couldn't save the trade. Nothing changed; please try again.");
	if (Code == TEXT("stale_state")) return TEXT("The offer changed. Review the trade and confirm again.");
	if (Code == TEXT("trade_busy")) return TEXT("That player is already in a trade.");
	if (Code == TEXT("trade_not_found")) return TEXT("That trade is no longer active.");
	if (Code == TEXT("in_combat")) return TEXT("You cannot trade while in combat.");
	if (Code == TEXT("out_of_range")) return TEXT("You are too far away to trade (must be within 5 m).");
	if (Code == TEXT("caster_dead") || Code == TEXT("dead")) return TEXT("You cannot trade while dead.");
	if (Code == TEXT("item_not_tradable")) return TEXT("That item cannot be traded.");
	if (Code == TEXT("insufficient_items")) return TEXT("You do not have enough of that item.");
	if (Code == TEXT("insufficient_gold")) return TEXT("You do not have enough gold.");
	if (Code == TEXT("gold_cap")) return TEXT("That trade would exceed the 9,999,999g gold cap.");
	if (Code == TEXT("inventory_full")) return TEXT("Not enough bag space to complete the trade.");
	if (Code == TEXT("invalid_target")) return TEXT("You cannot trade with that target.");
	if (Code == TEXT("bad_message")) return TEXT("Add at least one item or gold before confirming.");
	if (Code == TEXT("zone_loading")) return TEXT("Finish loading into the zone before trading.");
	return TEXT("The trade action could not be completed.");
}

FString FAethervaleTradeWindowState::FormatClosedMessage(const FString& Result, const FString& Reason, const FString& PartnerName)
{
	const FString Who = PartnerName.IsEmpty() ? FString(TEXT("your partner")) : PartnerName;
	if (Result == TEXT("completed"))
	{
		return FString::Printf(TEXT("Trade with %s completed."), *Who);
	}
	if (Result == TEXT("declined"))
	{
		return FString::Printf(TEXT("%s declined the trade."), *Who);
	}
	if (Result == TEXT("expired"))
	{
		return TEXT("Trade timed out.");
	}
	if (Reason == TEXT("out_of_range"))
	{
		return TEXT("Trade cancelled: moved out of range.");
	}
	if (Reason == TEXT("in_combat"))
	{
		return TEXT("Trade cancelled: entered combat.");
	}
	if (Reason == TEXT("dead") || Reason == TEXT("caster_dead"))
	{
		return TEXT("Trade cancelled: participant died.");
	}
	if (Reason == TEXT("disconnect"))
	{
		return TEXT("Trade cancelled: participant disconnected.");
	}
	if (Reason == TEXT("zone_transfer"))
	{
		return TEXT("Trade cancelled: left the zone.");
	}
	if (Result == TEXT("failed") && !Reason.IsEmpty())
	{
		return FString::Printf(TEXT("Trade failed: %s"), *ReasonToMessage(Reason));
	}
	return FString::Printf(TEXT("Trade with %s cancelled."), *Who);
}

void FAethervaleTradeWindowState::ApplyTradeState(const FAethervaleTradeStateData& InState, const FAethervaleInventoryData& InInventory)
{
	const bool bSameTrade = bOpen && TradeId == InState.TradeId;
	const bool bHadConfirm = bSameTrade && (bSelfConfirmed || bPartnerConfirmed);
	const bool bRevisionAdvanced = bSameTrade && InState.Revision > Revision;

	ClearGoldInputError();
	bOpen = InState.TradeId > 0;
	// The server sends TradeState to both players whenever it starts or resets the idle timer.
	RemainingIdleSeconds = bOpen ? InactivityTimeoutSeconds : 0.0f;
	TradeId = InState.TradeId;
	Revision = InState.Revision;
	PartnerEntityId = InState.PartnerEntityId;
	PartnerName = InState.PartnerName;
	SelfItems = InState.SelfItems;
	SelfGold = FMath::Clamp(InState.SelfGold, 0, MaxGold);
	bSelfConfirmed = InState.bSelfConfirmed;
	PartnerItems = InState.PartnerItems;
	PartnerGold = FMath::Clamp(InState.PartnerGold, 0, MaxGold);
	bPartnerConfirmed = InState.bPartnerConfirmed;
	Inventory = InInventory;

	if (bRevisionAdvanced)
	{
		bConfirmInFlight = false;
		PendingConfirmRequestId.Reset();
	}

	if (bHadConfirm && bRevisionAdvanced && !bSelfConfirmed && !bPartnerConfirmed)
	{
		bAcceptancesReset = true;
		Status = TEXT("Offer changed — both confirmations were reset.");
		bStatusError = false;
	}
	else if (!bSameTrade)
	{
		bAcceptancesReset = false;
		bConfirmInFlight = false;
		PendingConfirmRequestId.Reset();
		Status.Reset();
		bStatusError = false;
	}
	else if (bSelfConfirmed || bPartnerConfirmed)
	{
		bAcceptancesReset = false;
		if (bSelfConfirmed && !bPartnerConfirmed)
		{
			Status = FString::Printf(TEXT("Waiting for %s to confirm..."), *PartnerName);
			bStatusError = false;
		}
		else if (!bSelfConfirmed && bPartnerConfirmed)
		{
			Status = FString::Printf(TEXT("%s has confirmed. Review and click Confirm."), *PartnerName);
			bStatusError = false;
		}
	}
}

bool FAethervaleTradeWindowState::ApplyTradeClosed(const FAethervaleTradeClosedData& InClosed, FString& OutSummaryMessage)
{
	if (!bOpen || (InClosed.TradeId > 0 && InClosed.TradeId != TradeId))
	{
		return false;
	}
	OutSummaryMessage = FormatClosedMessage(InClosed.Result, InClosed.Reason, PartnerName);
	Close();
	return true;
}

void FAethervaleTradeWindowState::ApplyInventory(const FAethervaleInventoryData& InInventory)
{
	Inventory = InInventory;
}

bool FAethervaleTradeWindowState::ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus)
{
	if (!bOpen || !bConfirmInFlight || RequestId.IsEmpty() || RequestId != PendingConfirmRequestId)
	{
		return false;
	}
	bConfirmInFlight = false;
	PendingConfirmRequestId.Reset();
	if (ResultStatus == TEXT("ok") || ResultStatus == TEXT("completed"))
	{
		Status = TEXT("Trade confirmed.");
		bStatusError = false;
	}
	else
	{
		Status = ReasonToMessage(ResultStatus);
		bStatusError = true;
	}
	return true;
}

bool FAethervaleTradeWindowState::ApplyError(const FString& Code, const FString& RequestId)
{
	if (!bOpen)
	{
		return false;
	}
	const bool bMatchesPending = bConfirmInFlight && !RequestId.IsEmpty() && RequestId == PendingConfirmRequestId;
	if (bMatchesPending)
	{
		bConfirmInFlight = false;
		if (Code != TEXT("economy_conflict") && Code != TEXT("persistence_failed"))
		{
			PendingConfirmRequestId.Reset();
		}
		Status = ReasonToMessage(Code);
		bStatusError = true;
		return true;
	}
	if (Code == TEXT("trade_busy") || Code == TEXT("trade_not_found") || Code == TEXT("item_not_tradable")
		|| Code == TEXT("insufficient_items") || Code == TEXT("insufficient_gold") || Code == TEXT("gold_cap")
		|| Code == TEXT("inventory_full") || Code == TEXT("in_combat") || Code == TEXT("out_of_range")
		|| Code == TEXT("stale_state") || Code == TEXT("economy_conflict") || Code == TEXT("persistence_failed"))
	{
		bConfirmInFlight = false;
		Status = ReasonToMessage(Code);
		bStatusError = true;
		return true;
	}
	return false;
}

void FAethervaleTradeWindowState::Close()
{
	bOpen = false;
	TradeId = 0;
	Revision = 0;
	PartnerEntityId = 0;
	PartnerName.Reset();
	SelfItems.Reset();
	SelfGold = 0;
	bSelfConfirmed = false;
	PartnerItems.Reset();
	PartnerGold = 0;
	bPartnerConfirmed = false;
	bConfirmInFlight = false;
	PendingConfirmRequestId.Reset();
	bAcceptancesReset = false;
	Status.Reset();
	bStatusError = false;
	GoldInputError.Reset();
	RemainingIdleSeconds = 0.0f;
}

int32 FAethervaleTradeWindowState::CountBagItemQuantity(const FString& ItemId) const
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

bool FAethervaleTradeWindowState::BuildOfferAddingItem(
	const FString& ItemId,
	int32 Quantity,
	TArray<FAethervaleEconomyItemEntry>& OutItems,
	FString& OutError) const
{
	if (!bOpen || ItemId.IsEmpty() || Quantity <= 0)
	{
		OutError = TEXT("Select a valid item.");
		return false;
	}
	OutItems = SelfItems;
	const int32 Owned = CountBagItemQuantity(ItemId);
	for (FAethervaleEconomyItemEntry& Entry : OutItems)
	{
		if (Entry.ItemId == ItemId)
		{
			const int32 NewQty = Entry.Quantity + Quantity;
			if (NewQty > MaxItemQuantity)
			{
				OutError = TEXT("Maximum 200 units per item stack.");
				return false;
			}
			if (NewQty > Owned)
			{
				OutError = TEXT("You do not have enough of that item.");
				return false;
			}
			Entry.Quantity = NewQty;
			return true;
		}
	}
	if (OutItems.Num() >= MaxOfferStacks)
	{
		OutError = TEXT("You can offer at most 6 item stacks.");
		return false;
	}
	if (Quantity > MaxItemQuantity || Quantity > Owned)
	{
		OutError = TEXT("You do not have enough of that item.");
		return false;
	}
	FAethervaleEconomyItemEntry Added;
	Added.ItemId = ItemId;
	Added.Quantity = Quantity;
	OutItems.Add(MoveTemp(Added));
	return true;
}

bool FAethervaleTradeWindowState::BuildOfferRemovingItem(const FString& ItemId, TArray<FAethervaleEconomyItemEntry>& OutItems) const
{
	if (!bOpen || ItemId.IsEmpty())
	{
		return false;
	}
	OutItems.Reset();
	bool bRemoved = false;
	for (const FAethervaleEconomyItemEntry& Entry : SelfItems)
	{
		if (Entry.ItemId == ItemId)
		{
			bRemoved = true;
			continue;
		}
		OutItems.Add(Entry);
	}
	return bRemoved;
}

bool FAethervaleTradeWindowState::ValidateGoldOffer(int32 DesiredGold, int32& OutClampedGold, FString& OutError) const
{
	if (DesiredGold < 0)
	{
		OutError = TEXT("Gold cannot be negative.");
		return false;
	}
	const int32 SafeMax = FMath::Min(MaxGold, Inventory.Gold);
	if (DesiredGold > SafeMax)
	{
		OutError = TEXT("You do not have enough gold.");
		return false;
	}
	OutClampedGold = DesiredGold;
	return true;
}

void FAethervaleTradeWindowState::TickIdleTimeout(float DeltaSeconds)
{
	if (bOpen && DeltaSeconds > 0.0f)
	{
		// Display only: the server remains authoritative and closes the trade itself.
		RemainingIdleSeconds = FMath::Max(0.0f, RemainingIdleSeconds - DeltaSeconds);
	}
}

FString FAethervaleTradeWindowState::GetIdleTimeoutText() const
{
	if (!bOpen)
	{
		return FString();
	}
	if (RemainingIdleSeconds <= 0.0f)
	{
		return TEXT("Idle timeout reached. Waiting for the server...");
	}
	const int32 Remaining = FMath::CeilToInt(RemainingIdleSeconds);
	const int32 Limit = FMath::CeilToInt(InactivityTimeoutSeconds);
	return FString::Printf(TEXT("Trade idle timeout: %d s remaining (%d s without activity cancels the trade)"), Remaining, Limit);
}

bool FAethervaleTradeWindowState::PrepareGoldOffer(const FString& Input, int32& OutGold)
{
	int32 Desired = 0;
	FString Err;
	if (!AethervaleEconomyInput::ParseGold(Input, MaxGold, Desired, Err) || !ValidateGoldOffer(Desired, OutGold, Err))
	{
		Status = Err;
		bStatusError = true;
		GoldInputError = Err;
		return false;
	}
	ClearGoldInputError();
	return true;
}

void FAethervaleTradeWindowState::ClearGoldInputError()
{
	if (!GoldInputError.IsEmpty())
	{
		if (bStatusError && Status == GoldInputError)
		{
			Status.Reset();
			bStatusError = false;
		}
		GoldInputError.Reset();
	}
}

bool FAethervaleTradeWindowState::CanConfirm() const
{
	if (!bOpen || bConfirmInFlight || bSelfConfirmed)
	{
		return false;
	}
	const bool bHasAnything = SelfGold > 0 || PartnerGold > 0 || SelfItems.Num() > 0 || PartnerItems.Num() > 0;
	return bHasAnything;
}

bool FAethervaleTradeWindowState::BeginConfirm(const FString& RequestId)
{
	if (!CanConfirm() || RequestId.IsEmpty())
	{
		return false;
	}
	bConfirmInFlight = true;
	PendingConfirmRequestId = RequestId;
	Status = TEXT("Confirming trade...");
	bStatusError = false;
	return true;
}

void FAethervaleTradeWindowState::FailConfirmSend()
{
	if (bConfirmInFlight)
	{
		bConfirmInFlight = false;
		Status = TEXT("Couldn't reach the server. Please confirm again.");
		bStatusError = true;
	}
}

void SAethervaleTradeInviteModal::Construct(const FArguments& InArgs)
{
	OnInviteResponse = InArgs._OnInviteResponse;

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(360.0f)
		[
			FAethervaleUITheme::MakeOrnatePanel(
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("Trade Request")))
					.Font(FAethervaleUITheme::MakeFont(12, true))
					.ColorAndOpacity(FAethervaleUITheme::TextGold())
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
				[
					SAssignNew(PromptText, STextBlock)
					.Font(FAethervaleUITheme::MakeFont(10))
					.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
					.AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 10.0f)
				[
					SAssignNew(CountdownText, STextBlock)
					.Font(FAethervaleUITheme::MakeFont(9))
					.ColorAndOpacity(FAethervaleUITheme::TextMuted())
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
					[
						SNew(SButton)
						.ButtonColorAndOpacity(AethervaleTradeUi::ConfirmButton())
						.OnClicked_Lambda([this]() { Respond(true); return FReply::Handled(); })
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("Accept")))
							.Font(FAethervaleUITheme::MakeFont(10, true))
							.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
							.Justification(ETextJustify::Center)
						]
					]
					+ SHorizontalBox::Slot().FillWidth(1.0f)
					[
						SNew(SButton)
						.ButtonColorAndOpacity(AethervaleTradeUi::CancelButton())
						.OnClicked_Lambda([this]() { Respond(false); return FReply::Handled(); })
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("Decline")))
							.Font(FAethervaleUITheme::MakeFont(10, true))
							.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
							.Justification(ETextJustify::Center)
						]
					]
				]
			)
		]
	];

	SetVisibility(EVisibility::Collapsed);
}

void SAethervaleTradeInviteModal::ShowInvite(const FAethervaleTradeInvitedData& Invite)
{
	State.Show(Invite);
	if (PromptText.IsValid())
	{
		PromptText->SetText(FText::FromString(FString::Printf(TEXT("%s wants to trade with you."), *State.GetFromName())));
	}
	if (CountdownText.IsValid())
	{
		CountdownText->SetText(FText::FromString(FString::Printf(TEXT("Expires in %ds"), FMath::CeilToInt(State.GetRemainingSeconds()))));
	}
	SetVisibility(State.IsActive() ? EVisibility::Visible : EVisibility::Collapsed);
}

void SAethervaleTradeInviteModal::DismissInvite()
{
	State.Dismiss();
	SetVisibility(EVisibility::Collapsed);
}

void SAethervaleTradeInviteModal::TickCountdown(float DeltaSeconds)
{
	if (!State.IsActive())
	{
		return;
	}
	if (State.Tick(DeltaSeconds))
	{
		SetVisibility(EVisibility::Collapsed);
		return;
	}
	if (CountdownText.IsValid())
	{
		CountdownText->SetText(FText::FromString(FString::Printf(TEXT("Expires in %ds"), FMath::CeilToInt(State.GetRemainingSeconds()))));
	}
}

void SAethervaleTradeInviteModal::Respond(bool bAccept)
{
	const int64 InviteTradeId = State.GetTradeId();
	DismissInvite();
	if (InviteTradeId > 0)
	{
		OnInviteResponse.ExecuteIfBound(InviteTradeId, bAccept);
	}
}

void SAethervaleTradeWidget::Construct(const FArguments& InArgs)
{
	OnSetOffer = InArgs._OnSetOffer;
	OnConfirm = InArgs._OnConfirm;
	OnCancel = InArgs._OnCancel;

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(620.0f)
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
							return FText::FromString(FString::Printf(TEXT("Trading with %s (Rev %lld)"),
								*State.GetPartnerName(), static_cast<long long>(State.GetRevision())));
						})
						.Font(FAethervaleUITheme::MakeFont(12, true))
						.ColorAndOpacity(FAethervaleUITheme::TextGold())
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SButton)
						.ButtonColorAndOpacity(AethervaleTradeUi::CancelButton())
						.OnClicked_Lambda([this]()
						{
							const int64 Id = State.GetTradeId();
							if (Id > 0)
							{
								OnCancel.ExecuteIfBound(Id);
							}
							Close();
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
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
				[
					SNew(STextBlock)
					.Text_Lambda([this]() { return FText::FromString(State.GetIdleTimeoutText()); })
					.Font(FAethervaleUITheme::MakeFont(9))
					.ColorAndOpacity(FAethervaleUITheme::TextMuted())
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
					[
						SNew(SBorder)
						.BorderImage(FAethervaleUITheme::WhiteBrush())
						.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
						.Padding(FMargin(8.0f))
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(1.0f)
								[
									SNew(STextBlock)
									.Text(FText::FromString(TEXT("Your Offer (max 6)")))
									.Font(FAethervaleUITheme::MakeFont(10, true))
									.ColorAndOpacity(FAethervaleUITheme::TextGold())
								]
								+ SHorizontalBox::Slot().AutoWidth()
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { return FText::FromString(State.IsSelfConfirmed() ? TEXT("CONFIRMED") : TEXT("Editing")); })
									.Font(FAethervaleUITheme::MakeFont(9, true))
									.ColorAndOpacity_Lambda([this]() { return State.IsSelfConfirmed() ? FAethervaleUITheme::TextSuccess() : FAethervaleUITheme::TextMuted(); })
								]
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SBox).HeightOverride(140.0f)
								[
									SAssignNew(SelfOfferBox, SScrollBox)
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 0.0f)
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 4.0f, 0.0f)
								[
									SNew(STextBlock)
									.Text(FText::FromString(TEXT("Gold:")))
									.Font(FAethervaleUITheme::MakeFont(9))
									.ColorAndOpacity(FAethervaleUITheme::TextGold())
								]
								+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 4.0f, 0.0f)
								[
									SAssignNew(GoldInputBox, SEditableTextBox)
									.HintText(FText::FromString(TEXT("0")))
									.Font(FAethervaleUITheme::MakeFont(9))
									.OnTextChanged_Lambda([this](const FText&) { State.ClearGoldInputError(); })
								]
								+ SHorizontalBox::Slot().AutoWidth()
								[
									SNew(SButton)
									.ButtonColorAndOpacity(AethervaleTradeUi::IdleButton())
									.IsEnabled_Lambda([this]() { return !State.IsConfirmInFlight(); })
									.OnClicked_Lambda([this]() { SubmitGoldFromBox(); return FReply::Handled(); })
									[
										SNew(STextBlock)
										.Text(FText::FromString(TEXT("Set")))
										.Font(FAethervaleUITheme::MakeFont(9, true))
										.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
									]
								]
							]
						]
					]
					+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(6.0f, 0.0f, 0.0f, 0.0f)
					[
						SNew(SBorder)
						.BorderImage(FAethervaleUITheme::WhiteBrush())
						.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
						.Padding(FMargin(8.0f))
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(1.0f)
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { return FText::FromString(State.GetPartnerName() + TEXT("'s Offer")); })
									.Font(FAethervaleUITheme::MakeFont(10, true))
									.ColorAndOpacity(FAethervaleUITheme::TextGold())
								]
								+ SHorizontalBox::Slot().AutoWidth()
								[
									SNew(STextBlock)
									.Text_Lambda([this]() { return FText::FromString(State.IsPartnerConfirmed() ? TEXT("CONFIRMED") : TEXT("Reviewing")); })
									.Font(FAethervaleUITheme::MakeFont(9, true))
									.ColorAndOpacity_Lambda([this]() { return State.IsPartnerConfirmed() ? FAethervaleUITheme::TextSuccess() : FAethervaleUITheme::TextMuted(); })
								]
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SBox).HeightOverride(140.0f)
								[
									SAssignNew(PartnerOfferBox, SScrollBox)
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 0.0f)
							[
								SNew(STextBlock)
								.Text_Lambda([this]() { return FText::FromString(TEXT("Gold: ") + FAethervaleTradeWindowState::FormatGold(State.GetPartnerGold())); })
								.Font(FAethervaleUITheme::MakeFont(10, true))
								.ColorAndOpacity(FAethervaleUITheme::TextGold())
							]
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
				[
					SNew(STextBlock)
					.Text_Lambda([this]()
					{
						return FText::FromString(FString::Printf(TEXT("Add from Bag (Your Gold: %s):"),
							*FAethervaleTradeWindowState::FormatGold(State.GetInventory().Gold)));
					})
					.Font(FAethervaleUITheme::MakeFont(9, true))
					.ColorAndOpacity(FAethervaleUITheme::TextMuted())
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
				[
					SNew(SBox).HeightOverride(88.0f)
					[
						SAssignNew(BagItemsBox, SScrollBox)
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
				[
					SNew(STextBlock)
					.Text_Lambda([this]() { return FText::FromString(State.GetStatus()); })
					.Font(FAethervaleUITheme::MakeFont(9, true))
					.ColorAndOpacity_Lambda([this]()
					{
						if (State.IsStatusError()) return FAethervaleUITheme::TextDanger();
						if (State.WereAcceptancesReset()) return FAethervaleUITheme::TextGold();
						return FAethervaleUITheme::TextSuccess();
					})
					.AutoWrapText(true)
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
					[
						SNew(SButton)
						.ButtonColorAndOpacity(AethervaleTradeUi::ConfirmButton())
						.IsEnabled_Lambda([this]() { return State.CanConfirm(); })
						.OnClicked_Lambda([this]()
						{
							if (State.CanConfirm())
							{
								OnConfirm.ExecuteIfBound(State.GetTradeId(), State.GetRevision());
							}
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text_Lambda([this]()
							{
								if (State.IsConfirmInFlight()) return FText::FromString(TEXT("Confirming..."));
								if (State.IsSelfConfirmed()) return FText::FromString(TEXT("Confirmed"));
								return FText::FromString(TEXT("Confirm Trade"));
							})
							.Font(FAethervaleUITheme::MakeFont(10, true))
							.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
							.Justification(ETextJustify::Center)
						]
					]
					+ SHorizontalBox::Slot().FillWidth(1.0f)
					[
						SNew(SButton)
						.ButtonColorAndOpacity(AethervaleTradeUi::CancelButton())
						.OnClicked_Lambda([this]()
						{
							const int64 Id = State.GetTradeId();
							if (Id > 0)
							{
								OnCancel.ExecuteIfBound(Id);
							}
							Close();
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("Cancel Trade")))
							.Font(FAethervaleUITheme::MakeFont(10, true))
							.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
							.Justification(ETextJustify::Center)
						]
					]
				]
			)
		]
	];

	SetVisibility(EVisibility::Collapsed);
}

void SAethervaleTradeWidget::ApplyTradeState(const FAethervaleTradeStateData& InState, const FAethervaleInventoryData& InInventory)
{
	State.ApplyTradeState(InState, InInventory);
	if (GoldInputBox.IsValid())
	{
		GoldInputBox->SetText(FText::FromString(FString::FromInt(State.GetSelfGold())));
	}
	RebuildLists();
	SetVisibility(State.IsOpen() ? EVisibility::Visible : EVisibility::Collapsed);
}

bool SAethervaleTradeWidget::ApplyTradeClosed(const FAethervaleTradeClosedData& InClosed, FString& OutSummaryMessage)
{
	const bool bHandled = State.ApplyTradeClosed(InClosed, OutSummaryMessage);
	if (bHandled)
	{
		SetVisibility(EVisibility::Collapsed);
	}
	return bHandled;
}

void SAethervaleTradeWidget::ApplyInventory(const FAethervaleInventoryData& InInventory)
{
	State.ApplyInventory(InInventory);
	if (State.IsOpen())
	{
		RebuildLists();
	}
}

bool SAethervaleTradeWidget::ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus)
{
	return State.ApplyEconomyResult(RequestId, ResultStatus);
}

bool SAethervaleTradeWidget::ApplyError(const FString& Code, const FString& RequestId)
{
	return State.ApplyError(Code, RequestId);
}

bool SAethervaleTradeWidget::BeginConfirm(const FString& RequestId)
{
	return State.BeginConfirm(RequestId);
}

void SAethervaleTradeWidget::FailConfirmSend()
{
	State.FailConfirmSend();
}

void SAethervaleTradeWidget::Close()
{
	State.Close();
	SetVisibility(EVisibility::Collapsed);
}

FReply SAethervaleTradeWidget::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	(void)MyGeometry;
	(void)MouseEvent;
	return FReply::Handled();
}

void SAethervaleTradeWidget::SubmitGoldFromBox()
{
	if (!State.IsOpen() || !GoldInputBox.IsValid())
	{
		return;
	}
	int32 Clamped = 0;
	if (!State.PrepareGoldOffer(GoldInputBox->GetText().ToString(), Clamped))
	{
		return;
	}
	OnSetOffer.ExecuteIfBound(State.GetTradeId(), State.GetSelfItems(), Clamped);
}

void SAethervaleTradeWidget::RebuildLists()
{
	if (SelfOfferBox.IsValid())
	{
		SelfOfferBox->ClearChildren();
		for (const FAethervaleEconomyItemEntry& Entry : State.GetSelfItems())
		{
			const FString ItemIdCopy = Entry.ItemId;
			SelfOfferBox->AddSlot().Padding(0.0f, 2.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(FString::Printf(TEXT("%s x%d"), *FAethervaleTradeWindowState::ResolveItemName(Entry.ItemId), Entry.Quantity)))
					.Font(FAethervaleUITheme::MakeFont(9))
					.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton)
					.ButtonColorAndOpacity(AethervaleTradeUi::IdleButton())
					.IsEnabled_Lambda([this]() { return !State.IsConfirmInFlight(); })
					.OnClicked_Lambda([this, ItemIdCopy]()
					{
						TArray<FAethervaleEconomyItemEntry> NextItems;
						if (State.BuildOfferRemovingItem(ItemIdCopy, NextItems))
						{
							OnSetOffer.ExecuteIfBound(State.GetTradeId(), NextItems, State.GetSelfGold());
						}
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("Remove")))
						.Font(FAethervaleUITheme::MakeFont(8))
						.ColorAndOpacity(FAethervaleUITheme::TextDanger())
					]
				]
			];
		}
	}

	if (PartnerOfferBox.IsValid())
	{
		PartnerOfferBox->ClearChildren();
		for (const FAethervaleEconomyItemEntry& Entry : State.GetPartnerItems())
		{
			PartnerOfferBox->AddSlot().Padding(0.0f, 2.0f)
			[
				SNew(STextBlock)
				.Text(FText::FromString(FString::Printf(TEXT("%s x%d"), *FAethervaleTradeWindowState::ResolveItemName(Entry.ItemId), Entry.Quantity)))
				.Font(FAethervaleUITheme::MakeFont(9))
				.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
			];
		}
	}

	if (BagItemsBox.IsValid())
	{
		BagItemsBox->ClearChildren();
		TSet<FString> SeenItems;
		for (const FAethervaleBagSlot& Slot : State.GetInventory().Bag)
		{
			if (Slot.ItemId.IsEmpty() || Slot.Quantity <= 0 || SeenItems.Contains(Slot.ItemId))
			{
				continue;
			}
			SeenItems.Add(Slot.ItemId);
			const FString ItemIdCopy = Slot.ItemId;
			const int32 OwnedQty = State.CountBagItemQuantity(ItemIdCopy);
			BagItemsBox->AddSlot().Padding(0.0f, 2.0f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(FString::Printf(TEXT("%s (owned: %d)"), *FAethervaleTradeWindowState::ResolveItemName(ItemIdCopy), OwnedQty)))
					.Font(FAethervaleUITheme::MakeFont(9))
					.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton)
					.ButtonColorAndOpacity(AethervaleTradeUi::IdleButton())
					.IsEnabled_Lambda([this]() { return !State.IsConfirmInFlight(); })
					.OnClicked_Lambda([this, ItemIdCopy]()
					{
						TArray<FAethervaleEconomyItemEntry> NextItems;
						FString Err;
						if (State.BuildOfferAddingItem(ItemIdCopy, 1, NextItems, Err))
						{
							OnSetOffer.ExecuteIfBound(State.GetTradeId(), NextItems, State.GetSelfGold());
						}
						return FReply::Handled();
					})
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("+1")))
						.Font(FAethervaleUITheme::MakeFont(8, true))
						.ColorAndOpacity(FAethervaleUITheme::TextGold())
					]
				]
			];
		}
	}
}
