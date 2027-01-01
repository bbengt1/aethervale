#include "UI/AethervaleAuctionWidget.h"
#include "UI/AethervaleEconomyInput.h"
#include "UI/AethervaleUITheme.h"
#include "ItemCatalog.h"
#include <string>
#include "HAL/PlatformTime.h"
#include "Misc/DateTime.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace AethervaleAuctionUi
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

	const aethervale::FItemDef* LookupItem(const FString& ItemId)
	{
		const FTCHARToUTF8 Utf8(*ItemId);
		return aethervale::FItemCatalog::Lookup(std::string_view(Utf8.Get(), static_cast<size_t>(Utf8.Length())));
	}

	int64 NowUnixSeconds()
	{
		return static_cast<int64>((FDateTime::UtcNow() - FDateTime(1970, 1, 1)).GetTotalSeconds());
	}
}

FString FAethervaleAuctionWindowState::ResolveItemName(const FString& ItemId)
{
	if (const aethervale::FItemDef* Spec = AethervaleAuctionUi::LookupItem(ItemId))
	{
		return FString(UTF8_TO_TCHAR(std::string(Spec->name).c_str()));
	}
	return ItemId;
}

FString FAethervaleAuctionWindowState::FormatGold(int64 Gold)
{
	return AethervaleAuctionUi::GroupThousands(FMath::Clamp<int64>(Gold, 0, MaxGold)) + TEXT("g");
}

FString FAethervaleAuctionWindowState::FormatTimeLeft(int64 Seconds)
{
	if (Seconds <= 0)
	{
		return TEXT("Ended");
	}
	const int64 Hours = Seconds / 3600;
	const int64 Minutes = (Seconds % 3600) / 60;
	if (Hours > 0)
	{
		return FString::Printf(TEXT("%lldh %02lldm"), static_cast<long long>(Hours), static_cast<long long>(Minutes));
	}
	if (Minutes > 0)
	{
		return FString::Printf(TEXT("%lldm"), static_cast<long long>(Minutes));
	}
	return FString::Printf(TEXT("%llds"), static_cast<long long>(Seconds));
}

FString FAethervaleAuctionWindowState::ReasonToMessage(const FString& Code)
{
	if (Code == TEXT("auction_limit")) return TEXT("You already have 10 active auctions.");
	if (Code == TEXT("auction_closed")) return TEXT("That auction has ended or is no longer available.");
	if (Code == TEXT("bid_too_low")) return TEXT("Your bid is below the minimum bid.");
	if (Code == TEXT("auction_has_bids")) return TEXT("You cannot cancel an auction that already has a bid.");
	if (Code == TEXT("stale_state")) return TEXT("That auction changed. The list was refreshed; please try again.");
	if (Code == TEXT("economy_conflict")) return TEXT("The Auction House was busy. Please try again.");
	if (Code == TEXT("persistence_failed")) return TEXT("Couldn't save your auction action. Nothing changed; please try again.");
	if (Code == TEXT("out_of_range")) return TEXT("Move closer to the Auctioneer (within 5 m).");
	if (Code == TEXT("caster_dead") || Code == TEXT("dead")) return TEXT("You cannot use the Auction House while dead.");
	if (Code == TEXT("invalid_target")) return TEXT("You cannot bid on or buy your own auction.");
	if (Code == TEXT("item_not_tradable")) return TEXT("That item cannot be sold at the Auction House.");
	if (Code == TEXT("insufficient_items")) return TEXT("You do not have that many of this item.");
	if (Code == TEXT("insufficient_gold")) return TEXT("You do not have enough gold.");
	if (Code == TEXT("gold_cap")) return TEXT("That would exceed the gold limit of 9,999,999.");
	if (Code == TEXT("unknown_item")) return TEXT("Unknown item.");
	if (Code == TEXT("bad_message")) return TEXT("The Auction House rejected that request.");
	if (Code == TEXT("rate_limited")) return TEXT("Too many requests. Please wait a moment.");
	if (Code == TEXT("zone_loading")) return TEXT("Please wait until the zone has finished loading.");
	if (Code == TEXT("not_logged_in")) return TEXT("You are not logged in.");
	return FString::Printf(TEXT("Auction House error: %s"), *Code);
}

int64 FAethervaleAuctionWindowState::ComputeDeposit(const FString& ItemId, int32 Quantity, int32 DurationHours)
{
	int64 Rate = 0;
	switch (DurationHours)
	{
	case 12: Rate = 5; break;
	case 24: Rate = 10; break;
	case 48: Rate = 15; break;
	default: return -1;
	}
	if (Quantity < MinQuantity || Quantity > MaxQuantity)
	{
		return -1;
	}
	const aethervale::FItemDef* Spec = AethervaleAuctionUi::LookupItem(ItemId);
	if (!Spec)
	{
		return -1;
	}
	const int64 SellValue = FMath::Max<int64>(static_cast<int64>(Spec->sell_value), 1);
	const int64 Numerator = static_cast<int64>(Quantity) * SellValue * Rate;
	const int64 Deposit = (Numerator + 99) / 100;
	return FMath::Max<int64>(1, Deposit);
}

int64 FAethervaleAuctionWindowState::MinimumBid(const FAethervaleAuctionListing& Listing)
{
	if (!Listing.bHasBid)
	{
		return Listing.StartBid;
	}
	const int64 Current = Listing.CurrentBid;
	const int64 Increment = FMath::Max<int64>(1, (Current * 5) / 100);
	return Current + Increment;
}

int64 FAethervaleAuctionWindowState::TimeLeftSeconds(const FAethervaleAuctionListing& Listing, double NowSeconds, int64 NowUnix)
{
	if (Listing.TimeLeftSeconds >= 0)
	{
		const double Elapsed = FMath::Max(0.0, NowSeconds - Listing.ReceivedAtSeconds);
		return FMath::Max<int64>(0, Listing.TimeLeftSeconds - static_cast<int64>(Elapsed));
	}
	if (Listing.ExpiresAt > 0)
	{
		return FMath::Max<int64>(0, Listing.ExpiresAt - NowUnix);
	}
	return 0;
}

bool FAethervaleAuctionWindowState::ParseWholeNumber(const FString& Input, int64 UpperLimit, int64& OutValue, FString& OutError)
{
	OutError.Reset();
	const FString Trimmed = Input.TrimStartAndEnd();
	if (Trimmed.IsEmpty())
	{
		OutError = TEXT("Enter a whole number.");
		return false;
	}
	int64 Value = 0;
	for (int32 Index = 0; Index < Trimmed.Len(); ++Index)
	{
		const uint32 Code = static_cast<uint32>(Trimmed[Index]);
		if (Code < 0x30u || Code > 0x39u)
		{
			OutError = TEXT("Enter a non-negative whole number, using digits only.");
			return false;
		}
		const int64 Digit = static_cast<int64>(Code - 0x30u);
		if (Value > (UpperLimit - Digit) / 10)
		{
			OutError = FString::Printf(TEXT("Value cannot exceed %s."), *AethervaleAuctionUi::GroupThousands(UpperLimit));
			return false;
		}
		Value = Value * 10 + Digit;
	}
	OutValue = Value;
	return true;
}

void FAethervaleAuctionWindowState::OpenAtAuctioneer(int64 InAuctioneerEntityId, const FString& InAuctioneerName, const FAethervaleInventoryData& InInventory)
{
	if (!IsAuctioneer(InAuctioneerEntityId))
	{
		return;
	}
	bOpen = true;
	AuctioneerEntityIdValue = InAuctioneerEntityId;
	AuctioneerName = InAuctioneerName.IsEmpty() ? FString(TEXT("Aldous Goldquill")) : InAuctioneerName;
	ActiveTab = EAethervaleAuctionTab::Browse;
	Inventory = InInventory;
	Listings.Reset();
	SelectedAuctionId = 0;
	CurrentPage = 0;
	TotalCount = 0;
	bHasMore = false;
	bInFlight = false;
	PendingAction = EAethervaleAuctionPendingAction::None;
	PendingRequestId.Reset();
	bRefreshNeeded = false;
	Status.Reset();
	bStatusError = false;
}

void FAethervaleAuctionWindowState::Close()
{
	bOpen = false;
	AuctioneerEntityIdValue = 0;
	Listings.Reset();
	SelectedAuctionId = 0;
	bInFlight = false;
	PendingAction = EAethervaleAuctionPendingAction::None;
	PendingRequestId.Reset();
	bRefreshNeeded = false;
	Status.Reset();
	bStatusError = false;
}

bool FAethervaleAuctionWindowState::SetSearchText(const FString& InText, FString& OutError)
{
	const FString Trimmed = InText.TrimStartAndEnd();
	if (AethervaleEconomyInput::CountCharacters(Trimmed) > MaxSearchLen)
	{
		OutError = TEXT("Search text must be at most 60 characters.");
		return false;
	}
	if (AethervaleEconomyInput::HasDisallowedControlCharacters(Trimmed, false))
	{
		OutError = TEXT("Search text cannot contain control characters.");
		return false;
	}
	SearchText = Trimmed;
	OutError.Reset();
	return true;
}

void FAethervaleAuctionWindowState::ApplyAuctionPage(const FAethervaleAuctionPageData& PageData)
{
	if (!bOpen)
	{
		return;
	}
	Listings = PageData.Auctions;
	CurrentPage = PageData.Page;
	TotalCount = PageData.TotalCount;
	bHasMore = PageData.bHasMore;
	bPageIsMine = PageData.bMine;
	if (SelectedAuctionId != 0 && GetSelectedListing() == nullptr)
	{
		SelectedAuctionId = 0;
	}
}

void FAethervaleAuctionWindowState::ApplyAuctionUpdated(const FAethervaleAuctionUpdatedData& Updated)
{
	if (!bOpen || Updated.Auction.AuctionId <= 0)
	{
		return;
	}
	for (FAethervaleAuctionListing& Row : Listings)
	{
		if (Row.AuctionId == Updated.Auction.AuctionId)
		{
			const bool bWasOwn = Row.bIsOwn;
			Row = Updated.Auction;
			Row.bIsOwn = Row.bIsOwn || bWasOwn || bPageIsMine;
			if (Row.Status != TEXT("active") && SelectedAuctionId == Row.AuctionId)
			{
				// Keep the selection so the detail pane can say the auction ended.
			}
			return;
		}
	}
}

void FAethervaleAuctionWindowState::ApplyInventory(const FAethervaleInventoryData& InInventory)
{
	Inventory = InInventory;
}

bool FAethervaleAuctionWindowState::ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus)
{
	if (!bInFlight || RequestId.IsEmpty() || RequestId != PendingRequestId)
	{
		return false;
	}
	const EAethervaleAuctionPendingAction CompletedAction = PendingAction;
	bInFlight = false;
	PendingAction = EAethervaleAuctionPendingAction::None;
	PendingRequestId.Reset();
	bRefreshNeeded = true;

	if (ResultStatus == TEXT("ok") || ResultStatus == TEXT("completed"))
	{
		bStatusError = false;
		switch (CompletedAction)
		{
		case EAethervaleAuctionPendingAction::Create:
			ClearSellDraft();
			Status = TEXT("Auction posted. The deposit was charged and is not refunded.");
			break;
		case EAethervaleAuctionPendingAction::Bid:
			Status = TEXT("Bid placed. If you are outbid, your bid is refunded by mail.");
			break;
		case EAethervaleAuctionPendingAction::Buyout:
			Status = TEXT("Bought out. The item will arrive by mail.");
			break;
		case EAethervaleAuctionPendingAction::Cancel:
			SelectedAuctionId = 0;
			Status = TEXT("Auction cancelled. The item returns by mail; the deposit is not refunded.");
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

bool FAethervaleAuctionWindowState::ApplyError(const FString& Code, const FString& RequestId)
{
	if (!bOpen)
	{
		return false;
	}
	const bool bMatchesPending = bInFlight && !RequestId.IsEmpty() && RequestId == PendingRequestId;
	const bool bAuctionCode = Code == TEXT("auction_limit") || Code == TEXT("auction_closed") || Code == TEXT("bid_too_low")
		|| Code == TEXT("auction_has_bids") || Code == TEXT("stale_state");
	if (bMatchesPending)
	{
		bInFlight = false;
		PendingAction = EAethervaleAuctionPendingAction::None;
		if (Code != TEXT("economy_conflict") && Code != TEXT("persistence_failed"))
		{
			PendingRequestId.Reset();
		}
		Status = ReasonToMessage(Code);
		bStatusError = true;
		if (Code == TEXT("stale_state") || Code == TEXT("auction_closed") || Code == TEXT("bid_too_low") || Code == TEXT("auction_has_bids"))
		{
			bRefreshNeeded = true;
		}
		return true;
	}
	if (bAuctionCode || Code == TEXT("out_of_range") || Code == TEXT("caster_dead") || Code == TEXT("dead")
		|| Code == TEXT("insufficient_gold") || Code == TEXT("insufficient_items") || Code == TEXT("item_not_tradable")
		|| Code == TEXT("gold_cap") || Code == TEXT("unknown_item") || Code == TEXT("invalid_target"))
	{
		// Search failures carry no request_id; show them while the window is open.
		if (!RequestId.IsEmpty() && !bInFlight)
		{
			return false;
		}
		Status = ReasonToMessage(Code);
		bStatusError = true;
		return true;
	}
	return false;
}

bool FAethervaleAuctionWindowState::BeginMutation(EAethervaleAuctionPendingAction Action, const FString& RequestId)
{
	if (!bOpen || bInFlight || Action == EAethervaleAuctionPendingAction::None || RequestId.IsEmpty())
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

void FAethervaleAuctionWindowState::FailMutationSend()
{
	if (bInFlight)
	{
		bInFlight = false;
		PendingAction = EAethervaleAuctionPendingAction::None;
		Status = TEXT("Couldn't reach the server. Please try again.");
		bStatusError = true;
	}
}

bool FAethervaleAuctionWindowState::ConsumeRefreshNeeded()
{
	const bool bNeeded = bOpen && bRefreshNeeded;
	bRefreshNeeded = false;
	return bNeeded;
}

void FAethervaleAuctionWindowState::ReportError(const FString& Message)
{
	Status = Message;
	bStatusError = true;
}

bool FAethervaleAuctionWindowState::SelectListing(int64 AuctionId)
{
	for (const FAethervaleAuctionListing& Row : Listings)
	{
		if (Row.AuctionId == AuctionId)
		{
			SelectedAuctionId = AuctionId;
			return true;
		}
	}
	return false;
}

const FAethervaleAuctionListing* FAethervaleAuctionWindowState::GetSelectedListing() const
{
	for (const FAethervaleAuctionListing& Row : Listings)
	{
		if (Row.AuctionId == SelectedAuctionId)
		{
			return &Row;
		}
	}
	return nullptr;
}

bool FAethervaleAuctionWindowState::CanBidOnSelected() const
{
	const FAethervaleAuctionListing* Row = GetSelectedListing();
	if (!Row || bInFlight || Row->Status != TEXT("active") || Row->bIsOwn || Row->bIsHighestBidder)
	{
		return false;
	}
	const int64 MinBid = MinimumBid(*Row);
	if (MinBid > MaxGold)
	{
		return false;
	}
	// A bid equal to the buyout is allowed (it buys out); anything above is bad_message.
	return true;
}

bool FAethervaleAuctionWindowState::CanBuyoutSelected() const
{
	const FAethervaleAuctionListing* Row = GetSelectedListing();
	return Row && !bInFlight && Row->Status == TEXT("active") && Row->bHasBuyout && !Row->bIsOwn;
}

bool FAethervaleAuctionWindowState::CanCancelSelected() const
{
	const FAethervaleAuctionListing* Row = GetSelectedListing();
	return Row && !bInFlight && Row->Status == TEXT("active") && Row->bIsOwn && !Row->bHasBid;
}

bool FAethervaleAuctionWindowState::ValidateBid(int64 Amount, FString& OutError) const
{
	const FAethervaleAuctionListing* Row = GetSelectedListing();
	if (!Row)
	{
		OutError = TEXT("Select an auction first.");
		return false;
	}
	if (Row->bIsOwn)
	{
		OutError = TEXT("You cannot bid on your own auction.");
		return false;
	}
	if (Row->bIsHighestBidder)
	{
		OutError = TEXT("You are already the highest bidder. You can buy out instead.");
		return false;
	}
	if (Row->Status != TEXT("active"))
	{
		OutError = TEXT("That auction has ended.");
		return false;
	}
	const int64 MinBid = MinimumBid(*Row);
	if (Amount < MinBid)
	{
		OutError = FString::Printf(TEXT("Bid must be at least %s."), *FormatGold(MinBid));
		return false;
	}
	if (Amount > MaxGold)
	{
		OutError = TEXT("Bid cannot exceed 9,999,999.");
		return false;
	}
	if (Row->bHasBuyout && Amount > Row->Buyout)
	{
		OutError = FString::Printf(TEXT("Bid cannot exceed the buyout of %s."), *FormatGold(Row->Buyout));
		return false;
	}
	if (Amount > Inventory.Gold)
	{
		OutError = TEXT("You do not have enough gold.");
		return false;
	}
	OutError.Reset();
	return true;
}

int64 FAethervaleAuctionWindowState::SuggestedBid() const
{
	const FAethervaleAuctionListing* Row = GetSelectedListing();
	return Row ? MinimumBid(*Row) : 0;
}

int32 FAethervaleAuctionWindowState::CountBagItemQuantity(const FString& ItemId) const
{
	int32 Total = 0;
	for (const FAethervaleBagSlot& Slot : Inventory.Bag)
	{
		if (!ItemId.IsEmpty() && Slot.ItemId == ItemId && Slot.Quantity > 0)
		{
			Total += Slot.Quantity;
		}
	}
	return Total;
}

bool FAethervaleAuctionWindowState::SelectSellItem(const FString& ItemId, FString& OutError)
{
	if (ItemId.IsEmpty() || CountBagItemQuantity(ItemId) <= 0)
	{
		OutError = TEXT("Choose an item from your bags.");
		return false;
	}
	if (!AethervaleAuctionUi::LookupItem(ItemId))
	{
		OutError = TEXT("Unknown item.");
		return false;
	}
	SellItemId = ItemId;
	SellQuantity = 1;
	OutError.Reset();
	return true;
}

void FAethervaleAuctionWindowState::SetSellQuantityText(const FString& InText)
{
	int64 Value = 0;
	FString Err;
	if (!ParseWholeNumber(InText, MaxQuantity, Value, Err))
	{
		SellQuantity = 0;
		SellInputError = InText.TrimStartAndEnd().IsEmpty() ? FString(TEXT("Enter a quantity from 1 to 200.")) : Err;
		return;
	}
	SellQuantity = static_cast<int32>(Value);
	SellInputError.Reset();
}

void FAethervaleAuctionWindowState::SetSellStartBidText(const FString& InText)
{
	int64 Value = 0;
	FString Err;
	if (!ParseWholeNumber(InText, MaxGold, Value, Err))
	{
		SellStartBid = 0;
		SellInputError = InText.TrimStartAndEnd().IsEmpty() ? FString(TEXT("Enter a starting bid.")) : Err;
		return;
	}
	SellStartBid = static_cast<int32>(Value);
	SellInputError.Reset();
}

void FAethervaleAuctionWindowState::SetSellBuyoutText(const FString& InText)
{
	if (InText.TrimStartAndEnd().IsEmpty())
	{
		bSellHasBuyout = false;
		SellBuyout = 0;
		SellInputError.Reset();
		return;
	}
	int64 Value = 0;
	FString Err;
	if (!ParseWholeNumber(InText, MaxGold, Value, Err))
	{
		bSellHasBuyout = true;
		SellBuyout = 0;
		SellInputError = Err;
		return;
	}
	bSellHasBuyout = true;
	SellBuyout = static_cast<int32>(Value);
	SellInputError.Reset();
}

int64 FAethervaleAuctionWindowState::GetSellDeposit() const
{
	return ComputeDeposit(SellItemId, SellQuantity, SellDurationHours);
}

void FAethervaleAuctionWindowState::ClearSellDraft()
{
	SellItemId.Reset();
	SellQuantity = 1;
	SellStartBid = 0;
	bSellHasBuyout = false;
	SellBuyout = 0;
	SellDurationHours = 24;
	SellInputError.Reset();
}

bool FAethervaleAuctionWindowState::ValidateCreate(FString& OutError) const
{
	if (!SellInputError.IsEmpty())
	{
		OutError = SellInputError;
		return false;
	}
	if (SellItemId.IsEmpty())
	{
		OutError = TEXT("Choose an item from your bags.");
		return false;
	}
	if (SellQuantity < MinQuantity || SellQuantity > MaxQuantity)
	{
		OutError = TEXT("Quantity must be from 1 to 200.");
		return false;
	}
	if (CountBagItemQuantity(SellItemId) < SellQuantity)
	{
		OutError = TEXT("You do not have that many of this item.");
		return false;
	}
	if (SellStartBid < 1 || SellStartBid > MaxGold)
	{
		OutError = TEXT("Starting bid must be from 1 to 9,999,999.");
		return false;
	}
	if (bSellHasBuyout && (SellBuyout < SellStartBid || SellBuyout > MaxGold))
	{
		OutError = TEXT("Buyout must be at least the starting bid and at most 9,999,999.");
		return false;
	}
	if (SellDurationHours != 12 && SellDurationHours != 24 && SellDurationHours != 48)
	{
		OutError = TEXT("Duration must be 12, 24 or 48 hours.");
		return false;
	}
	const int64 Deposit = GetSellDeposit();
	if (Deposit < 0)
	{
		OutError = TEXT("Unknown item.");
		return false;
	}
	if (Deposit > Inventory.Gold)
	{
		OutError = FString::Printf(TEXT("You need %s for the deposit."), *FormatGold(Deposit));
		return false;
	}
	OutError.Reset();
	return true;
}

namespace
{
	FString AuctionTimeLeftLabel(const FAethervaleAuctionListing& Row)
	{
		const int64 Left = FAethervaleAuctionWindowState::TimeLeftSeconds(Row, FPlatformTime::Seconds(), AethervaleAuctionUi::NowUnixSeconds());
		return FAethervaleAuctionWindowState::FormatTimeLeft(Left);
	}

	FString AuctionBidLabel(const FAethervaleAuctionListing& Row)
	{
		return Row.bHasBid
			? FAethervaleAuctionWindowState::FormatGold(Row.CurrentBid)
			: FString::Printf(TEXT("%s (start)"), *FAethervaleAuctionWindowState::FormatGold(Row.StartBid));
	}
}

void SAethervaleAuctionWidget::Construct(const FArguments& InArgs)
{
	OnSearch = InArgs._OnSearch;
	OnCreate = InArgs._OnCreate;
	OnBid = InArgs._OnBid;
	OnBuyout = InArgs._OnBuyout;
	OnCancelListing = InArgs._OnCancelListing;
	OnCloseRequested = InArgs._OnCloseRequested;

	const auto SmallFont = FAethervaleUITheme::MakeFont(9);
	const auto Label = [&SmallFont](const FString& Text)
	{
		return SNew(STextBlock).Text(FText::FromString(Text)).Font(SmallFont).ColorAndOpacity(FAethervaleUITheme::TextPrimary());
	};

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(760.0f)
		[
			FAethervaleUITheme::MakeOrnatePanel(
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text_Lambda([this]() { return FText::FromString(FString::Printf(TEXT("Auction House - %s"), *State.GetAuctioneerName())); })
						.Font(FAethervaleUITheme::MakeFont(12, true))
						.ColorAndOpacity(FAethervaleUITheme::TextGold())
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 8.0f, 0.0f)
					[
						SNew(STextBlock)
						.Text_Lambda([this]() { return FText::FromString(FString::Printf(TEXT("Gold: %s"), *FAethervaleAuctionWindowState::FormatGold(State.GetInventory().Gold))); })
						.Font(SmallFont)
						.ColorAndOpacity(FAethervaleUITheme::TextGold())
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SButton)
						.ButtonColorAndOpacity(AethervaleAuctionUi::DangerButton())
						.OnClicked_Lambda([this]()
						{
							Close();
							OnCloseRequested.ExecuteIfBound();
							return FReply::Handled();
						})
						[
							SNew(STextBlock).Text(FText::FromString(TEXT("X"))).Font(FAethervaleUITheme::MakeFont(10, true)).ColorAndOpacity(FAethervaleUITheme::TextPrimary())
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
					[
						MakeTabButton(TEXT("Browse"), EAethervaleAuctionTab::Browse)
					]
					+ SHorizontalBox::Slot().AutoWidth()
					[
						MakeTabButton(TEXT("Sell"), EAethervaleAuctionTab::Sell)
					]
				]
				// ---------------- Browse ----------------
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SVerticalBox)
					.Visibility_Lambda([this]() { return State.GetTab() == EAethervaleAuctionTab::Browse ? EVisibility::Visible : EVisibility::Collapsed; })
					+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SAssignNew(SearchInputBox, SEditableTextBox)
							.HintText(FText::FromString(TEXT("Item name (up to 60 characters)")))
							.Font(SmallFont)
							.OnTextCommitted_Lambda([this](const FText&, ETextCommit::Type CommitType)
							{
								if (CommitType == ETextCommit::OnEnter)
								{
									RunSearch(0);
								}
							})
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SNew(SButton)
							.ButtonColorAndOpacity_Lambda([this]() { return State.GetKindFilter().IsEmpty() ? AethervaleAuctionUi::ActiveButton() : AethervaleAuctionUi::IdleButton(); })
							.OnClicked_Lambda([this]() { State.SetKindFilter(FString()); RunSearch(0); return FReply::Handled(); })
							[
								SNew(STextBlock).Text(FText::FromString(TEXT("All"))).Font(SmallFont)
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SNew(SButton)
							.ButtonColorAndOpacity_Lambda([this]() { return State.GetKindFilter() == TEXT("equipment") ? AethervaleAuctionUi::ActiveButton() : AethervaleAuctionUi::IdleButton(); })
							.OnClicked_Lambda([this]() { State.SetKindFilter(TEXT("equipment")); RunSearch(0); return FReply::Handled(); })
							[
								SNew(STextBlock).Text(FText::FromString(TEXT("Equipment"))).Font(SmallFont)
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SNew(SButton)
							.ButtonColorAndOpacity_Lambda([this]() { return State.GetKindFilter() == TEXT("consumable") ? AethervaleAuctionUi::ActiveButton() : AethervaleAuctionUi::IdleButton(); })
							.OnClicked_Lambda([this]() { State.SetKindFilter(TEXT("consumable")); RunSearch(0); return FReply::Handled(); })
							[
								SNew(STextBlock).Text(FText::FromString(TEXT("Consumable"))).Font(SmallFont)
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SNew(SButton)
							.ButtonColorAndOpacity_Lambda([this]() { return State.GetKindFilter() == TEXT("junk") ? AethervaleAuctionUi::ActiveButton() : AethervaleAuctionUi::IdleButton(); })
							.OnClicked_Lambda([this]() { State.SetKindFilter(TEXT("junk")); RunSearch(0); return FReply::Handled(); })
							[
								SNew(STextBlock).Text(FText::FromString(TEXT("Junk"))).Font(SmallFont)
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SNew(SButton)
							.ButtonColorAndOpacity_Lambda([this]() { return State.IsMineOnly() ? AethervaleAuctionUi::ActiveButton() : AethervaleAuctionUi::IdleButton(); })
							.OnClicked_Lambda([this]() { State.SetMineOnly(!State.IsMineOnly()); RunSearch(0); return FReply::Handled(); })
							[
								SNew(STextBlock).Text(FText::FromString(TEXT("My Auctions"))).Font(SmallFont)
							]
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SButton)
							.ButtonColorAndOpacity(AethervaleAuctionUi::ActionButton())
							.OnClicked_Lambda([this]() { RunSearch(0); return FReply::Handled(); })
							[
								SNew(STextBlock).Text(FText::FromString(TEXT("Search"))).Font(SmallFont)
							]
						]
					]
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().FillWidth(0.58f).Padding(0.0f, 0.0f, 6.0f, 0.0f)
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().FillWidth(0.46f) [ Label(TEXT("Item")) ]
								+ SHorizontalBox::Slot().FillWidth(0.27f) [ Label(TEXT("Bid")) ]
								+ SHorizontalBox::Slot().FillWidth(0.15f) [ Label(TEXT("Buyout")) ]
								+ SHorizontalBox::Slot().FillWidth(0.12f) [ Label(TEXT("Left")) ]
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SBox).HeightOverride(250.0f)
								[
									SAssignNew(ListingBox, SScrollBox)
								]
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 0.0f)
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 4.0f, 0.0f)
								[
									SNew(SButton)
									.ButtonColorAndOpacity(AethervaleAuctionUi::IdleButton())
									.IsEnabled_Lambda([this]() { return State.GetCurrentPage() > 0; })
									.OnClicked_Lambda([this]() { RunSearch(FMath::Max(0, State.GetCurrentPage() - 1)); return FReply::Handled(); })
									[
										SNew(STextBlock).Text(FText::FromString(TEXT("Prev"))).Font(SmallFont)
									]
								]
								+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
								[
									SNew(STextBlock)
									.Text_Lambda([this]()
									{
										return FText::FromString(FString::Printf(TEXT("Page %d - %d auction(s)"), State.GetCurrentPage() + 1, State.GetTotalCount()));
									})
									.Font(SmallFont)
								]
								+ SHorizontalBox::Slot().AutoWidth()
								[
									SNew(SButton)
									.ButtonColorAndOpacity(AethervaleAuctionUi::IdleButton())
									.IsEnabled_Lambda([this]() { return State.HasMore(); })
									.OnClicked_Lambda([this]() { RunSearch(State.GetCurrentPage() + 1); return FReply::Handled(); })
									[
										SNew(STextBlock).Text(FText::FromString(TEXT("Next"))).Font(SmallFont)
									]
								]
							]
						]
						+ SHorizontalBox::Slot().FillWidth(0.42f)
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
							[
								SNew(STextBlock)
								.AutoWrapText(true)
								.Text_Lambda([this]()
								{
									const FAethervaleAuctionListing* Row = State.GetSelectedListing();
									if (!Row)
									{
										return FText::FromString(TEXT("Select an auction to bid, buy out or cancel it."));
									}
									FString Detail = FString::Printf(TEXT("%s x%d\nBid: %s\nBuyout: %s\nTime left: %s\nMinimum bid: %s"),
										*FAethervaleAuctionWindowState::ResolveItemName(Row->ItemId), Row->Quantity,
										*AuctionBidLabel(*Row),
										Row->bHasBuyout ? *FAethervaleAuctionWindowState::FormatGold(Row->Buyout) : TEXT("none"),
										*AuctionTimeLeftLabel(*Row),
										*FAethervaleAuctionWindowState::FormatGold(State.SuggestedBid()));
									if (Row->bIsOwn) { Detail += TEXT("\nYour auction."); }
									else if (Row->bIsHighestBidder) { Detail += TEXT("\nYou are the highest bidder."); }
									if (Row->Status != TEXT("active")) { Detail += FString::Printf(TEXT("\nStatus: %s"), *Row->Status); }
									return FText::FromString(Detail);
								})
								.Font(SmallFont)
								.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
							[
								SAssignNew(BidInputBox, SEditableTextBox)
								.HintText(FText::FromString(TEXT("Bid amount")))
								.Font(SmallFont)
								.OnTextChanged_Lambda([this](const FText& T) { BidInputText = T.ToString(); })
							]
							+ SVerticalBox::Slot().AutoHeight()
							[
								SNew(SHorizontalBox)
								+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 4.0f, 0.0f)
								[
									SNew(SButton)
									.ButtonColorAndOpacity(AethervaleAuctionUi::ActionButton())
									.IsEnabled_Lambda([this]() { return State.CanBidOnSelected(); })
									.OnClicked_Lambda([this]()
									{
										const FAethervaleAuctionListing* Row = State.GetSelectedListing();
										FString Err;
										int64 Amount = 0;
										if (!Row)
										{
											State.ReportError(TEXT("Select an auction first."));
										}
										else if (BidInputText.TrimStartAndEnd().IsEmpty())
										{
											Amount = State.SuggestedBid();
											if (State.ValidateBid(Amount, Err))
											{
												OnBid.ExecuteIfBound(Row->AuctionId, static_cast<int32>(Amount), Row->Version);
											}
											else
											{
												State.ReportError(Err);
											}
										}
										else if (!FAethervaleAuctionWindowState::ParseWholeNumber(BidInputText, FAethervaleAuctionWindowState::MaxGold, Amount, Err))
										{
											State.ReportError(TEXT("Enter the bid as a whole number of gold, using digits only."));
										}
										else if (!State.ValidateBid(Amount, Err))
										{
											State.ReportError(Err);
										}
										else
										{
											OnBid.ExecuteIfBound(Row->AuctionId, static_cast<int32>(Amount), Row->Version);
										}
										return FReply::Handled();
									})
									[
										SNew(STextBlock).Text(FText::FromString(TEXT("Bid"))).Font(SmallFont)
									]
								]
								+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 4.0f, 0.0f)
								[
									SNew(SButton)
									.ButtonColorAndOpacity(AethervaleAuctionUi::ActiveButton())
									.IsEnabled_Lambda([this]() { return State.CanBuyoutSelected(); })
									.OnClicked_Lambda([this]()
									{
										const FAethervaleAuctionListing* Row = State.GetSelectedListing();
										if (Row && State.CanBuyoutSelected())
										{
											const int64 Cost = Row->bIsHighestBidder ? FMath::Max(0, Row->Buyout - Row->CurrentBid) : Row->Buyout;
											if (Cost > State.GetInventory().Gold)
											{
												State.ReportError(TEXT("You do not have enough gold."));
											}
											else
											{
												OnBuyout.ExecuteIfBound(Row->AuctionId, Row->Version);
											}
										}
										return FReply::Handled();
									})
									[
										SNew(STextBlock).Text(FText::FromString(TEXT("Buyout"))).Font(SmallFont)
									]
								]
								+ SHorizontalBox::Slot().AutoWidth()
								[
									SNew(SButton)
									.ButtonColorAndOpacity(AethervaleAuctionUi::DangerButton())
									.IsEnabled_Lambda([this]() { return State.CanCancelSelected(); })
									.OnClicked_Lambda([this]()
									{
										const FAethervaleAuctionListing* Row = State.GetSelectedListing();
										if (Row && State.CanCancelSelected())
										{
											OnCancelListing.ExecuteIfBound(Row->AuctionId, Row->Version);
										}
										else if (Row && Row->bIsOwn && Row->bHasBid)
										{
											State.ReportError(FAethervaleAuctionWindowState::ReasonToMessage(TEXT("auction_has_bids")));
										}
										return FReply::Handled();
									})
									[
										SNew(STextBlock).Text(FText::FromString(TEXT("Cancel Auction"))).Font(SmallFont)
									]
								]
							]
						]
					]
				]
				// ---------------- Sell ----------------
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SHorizontalBox)
					.Visibility_Lambda([this]() { return State.GetTab() == EAethervaleAuctionTab::Sell ? EVisibility::Visible : EVisibility::Collapsed; })
					+ SHorizontalBox::Slot().FillWidth(0.45f).Padding(0.0f, 0.0f, 8.0f, 0.0f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight() [ Label(TEXT("Your bags (click an item to sell it)")) ]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBox).HeightOverride(270.0f)
							[
								SAssignNew(SellBagBox, SScrollBox)
							]
						]
					]
					+ SHorizontalBox::Slot().FillWidth(0.55f)
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
						[
							SNew(STextBlock)
							.Text_Lambda([this]()
							{
								if (State.GetSellItemId().IsEmpty())
								{
									return FText::FromString(TEXT("No item selected."));
								}
								return FText::FromString(FString::Printf(TEXT("Selling: %s (%d in bags)"),
									*FAethervaleAuctionWindowState::ResolveItemName(State.GetSellItemId()), State.CountBagItemQuantity(State.GetSellItemId())));
							})
							.Font(SmallFont)
							.ColorAndOpacity(FAethervaleUITheme::TextGold())
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(0.4f).VAlign(VAlign_Center) [ Label(TEXT("Quantity (1-200)")) ]
							+ SHorizontalBox::Slot().FillWidth(0.6f)
							[
								SAssignNew(SellQuantityInputBox, SEditableTextBox)
								.Text(FText::FromString(TEXT("1")))
								.Font(SmallFont)
								.OnTextChanged_Lambda([this](const FText& T) { State.SetSellQuantityText(T.ToString()); })
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(0.4f).VAlign(VAlign_Center) [ Label(TEXT("Starting bid (total)")) ]
							+ SHorizontalBox::Slot().FillWidth(0.6f)
							[
								SAssignNew(SellStartBidInputBox, SEditableTextBox)
								.HintText(FText::FromString(TEXT("1 - 9,999,999")))
								.Font(SmallFont)
								.OnTextChanged_Lambda([this](const FText& T) { State.SetSellStartBidText(T.ToString()); })
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 4.0f)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(0.4f).VAlign(VAlign_Center) [ Label(TEXT("Buyout (optional)")) ]
							+ SHorizontalBox::Slot().FillWidth(0.6f)
							[
								SAssignNew(SellBuyoutInputBox, SEditableTextBox)
								.HintText(FText::FromString(TEXT("Leave empty for no buyout")))
								.Font(SmallFont)
								.OnTextChanged_Lambda([this](const FText& T) { State.SetSellBuyoutText(T.ToString()); })
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 4.0f)
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(0.4f).VAlign(VAlign_Center) [ Label(TEXT("Duration")) ]
							+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 4.0f, 0.0f)
							[
								SNew(SButton)
								.ButtonColorAndOpacity_Lambda([this]() { return State.GetSellDurationHours() == 12 ? AethervaleAuctionUi::ActiveButton() : AethervaleAuctionUi::IdleButton(); })
								.OnClicked_Lambda([this]() { State.SetSellDurationHours(12); return FReply::Handled(); })
								[ SNew(STextBlock).Text(FText::FromString(TEXT("12h"))).Font(SmallFont) ]
							]
							+ SHorizontalBox::Slot().AutoWidth().Padding(0.0f, 0.0f, 4.0f, 0.0f)
							[
								SNew(SButton)
								.ButtonColorAndOpacity_Lambda([this]() { return State.GetSellDurationHours() == 24 ? AethervaleAuctionUi::ActiveButton() : AethervaleAuctionUi::IdleButton(); })
								.OnClicked_Lambda([this]() { State.SetSellDurationHours(24); return FReply::Handled(); })
								[ SNew(STextBlock).Text(FText::FromString(TEXT("24h"))).Font(SmallFont) ]
							]
							+ SHorizontalBox::Slot().AutoWidth()
							[
								SNew(SButton)
								.ButtonColorAndOpacity_Lambda([this]() { return State.GetSellDurationHours() == 48 ? AethervaleAuctionUi::ActiveButton() : AethervaleAuctionUi::IdleButton(); })
								.OnClicked_Lambda([this]() { State.SetSellDurationHours(48); return FReply::Handled(); })
								[ SNew(STextBlock).Text(FText::FromString(TEXT("48h"))).Font(SmallFont) ]
							]
						]
						+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 2.0f, 0.0f, 6.0f)
						[
							SNew(STextBlock)
							.AutoWrapText(true)
							.Text_Lambda([this]()
							{
								const int64 Deposit = State.GetSellDeposit();
								if (Deposit < 0)
								{
									return FText::FromString(TEXT("Deposit: choose an item and quantity. The deposit is never refunded."));
								}
								return FText::FromString(FString::Printf(TEXT("Deposit: %s (charged now, never refunded). Sale cut: 5%% of the final price."),
									*FAethervaleAuctionWindowState::FormatGold(Deposit)));
							})
							.Font(SmallFont)
							.ColorAndOpacity(FAethervaleUITheme::TextPrimary())
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SButton)
							.ButtonColorAndOpacity(AethervaleAuctionUi::ActionButton())
							.IsEnabled_Lambda([this]() { return !State.IsInFlight(); })
							.OnClicked_Lambda([this]()
							{
								FString Err;
								if (State.ValidateCreate(Err))
								{
									OnCreate.ExecuteIfBound(State.GetSellItemId(), State.GetSellQuantity(), State.GetSellStartBid(),
										State.HasSellBuyout(), State.GetSellBuyout(), State.GetSellDurationHours());
								}
								else
								{
									State.ReportError(Err);
								}
								return FReply::Handled();
							})
							[
								SNew(STextBlock).Text(FText::FromString(TEXT("Post Auction"))).Font(SmallFont)
							]
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 0.0f)
				[
					SNew(STextBlock)
					.AutoWrapText(true)
					.Text_Lambda([this]() { return FText::FromString(State.GetStatus()); })
					.Font(SmallFont)
					.ColorAndOpacity_Lambda([this]() { return State.IsStatusError() ? FSlateColor(FAethervaleUITheme::TextDanger()) : FSlateColor(FAethervaleUITheme::TextPrimary()); })
				]
			]
		]
	];

	SetVisibility(EVisibility::Collapsed);
}

TSharedRef<SWidget> SAethervaleAuctionWidget::MakeTabButton(const FString& Label, EAethervaleAuctionTab Tab)
{
	return SNew(SButton)
		.ButtonColorAndOpacity_Lambda([this, Tab]() { return State.GetTab() == Tab ? AethervaleAuctionUi::ActiveButton() : AethervaleAuctionUi::IdleButton(); })
		.OnClicked_Lambda([this, Tab]() { SelectTab(Tab); return FReply::Handled(); })
		[
			SNew(STextBlock).Text(FText::FromString(Label)).Font(FAethervaleUITheme::MakeFont(9, true)).ColorAndOpacity(FAethervaleUITheme::TextPrimary())
		];
}

void SAethervaleAuctionWidget::SelectTab(EAethervaleAuctionTab Tab)
{
	State.SetTab(Tab);
	if (Tab == EAethervaleAuctionTab::Sell)
	{
		RebuildSellBag();
	}
	else
	{
		RebuildListings();
	}
}

void SAethervaleAuctionWidget::OpenAtAuctioneer(int64 AuctioneerEntityId, const FString& AuctioneerName, const FAethervaleInventoryData& Inventory)
{
	State.OpenAtAuctioneer(AuctioneerEntityId, AuctioneerName, Inventory);
	BidInputText.Reset();
	if (BidInputBox.IsValid()) { BidInputBox->SetText(FText::GetEmpty()); }
	RebuildListings();
	RebuildSellBag();
	SetVisibility(State.IsOpen() ? EVisibility::Visible : EVisibility::Collapsed);
}

void SAethervaleAuctionWidget::Close()
{
	State.Close();
	SetVisibility(EVisibility::Collapsed);
}

void SAethervaleAuctionWidget::ApplyAuctionPage(const FAethervaleAuctionPageData& PageData)
{
	State.ApplyAuctionPage(PageData);
	RebuildListings();
}

void SAethervaleAuctionWidget::ApplyAuctionUpdated(const FAethervaleAuctionUpdatedData& Updated)
{
	State.ApplyAuctionUpdated(Updated);
	RebuildListings();
}

void SAethervaleAuctionWidget::ApplyInventory(const FAethervaleInventoryData& Inventory)
{
	State.ApplyInventory(Inventory);
	if (State.IsOpen() && State.GetTab() == EAethervaleAuctionTab::Sell)
	{
		RebuildSellBag();
	}
}

bool SAethervaleAuctionWidget::ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus)
{
	const bool bHandled = State.ApplyEconomyResult(RequestId, ResultStatus);
	if (bHandled)
	{
		RebuildSellBag();
	}
	return bHandled;
}

bool SAethervaleAuctionWidget::ApplyError(const FString& Code, const FString& RequestId)
{
	return State.ApplyError(Code, RequestId);
}

bool SAethervaleAuctionWidget::BeginMutation(EAethervaleAuctionPendingAction Action, const FString& RequestId)
{
	return State.BeginMutation(Action, RequestId);
}

void SAethervaleAuctionWidget::FailMutationSend()
{
	State.FailMutationSend();
}

void SAethervaleAuctionWidget::RequestRefresh()
{
	if (State.IsOpen())
	{
		OnSearch.ExecuteIfBound(State.GetSearchText(), State.GetKindFilter(), State.IsMineOnly(), State.GetCurrentPage());
	}
}

void SAethervaleAuctionWidget::RunSearch(int32 Page)
{
	if (!State.IsOpen())
	{
		return;
	}
	FString Err;
	const FString Typed = SearchInputBox.IsValid() ? SearchInputBox->GetText().ToString() : State.GetSearchText();
	if (!State.SetSearchText(Typed, Err))
	{
		State.ReportError(Err);
		return;
	}
	OnSearch.ExecuteIfBound(State.GetSearchText(), State.GetKindFilter(), State.IsMineOnly(), FMath::Max(0, Page));
}

FReply SAethervaleAuctionWidget::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	(void)MyGeometry;
	(void)MouseEvent;
	return FReply::Handled();
}

void SAethervaleAuctionWidget::RebuildListings()
{
	if (!ListingBox.IsValid())
	{
		return;
	}
	ListingBox->ClearChildren();
	const auto SmallFont = FAethervaleUITheme::MakeFont(8);
	if (State.GetListings().Num() == 0)
	{
		ListingBox->AddSlot().Padding(0.0f, 4.0f)
		[
			SNew(STextBlock).Text(FText::FromString(TEXT("No auctions to show."))).Font(SmallFont).ColorAndOpacity(FAethervaleUITheme::TextPrimary())
		];
		return;
	}
	for (const FAethervaleAuctionListing& Row : State.GetListings())
	{
		const int64 AuctionId = Row.AuctionId;
		const bool bSelected = AuctionId == State.GetSelectedAuctionId();
		ListingBox->AddSlot().Padding(0.0f, 1.0f)
		[
			SNew(SButton)
			.ButtonColorAndOpacity(bSelected ? AethervaleAuctionUi::ActiveButton() : AethervaleAuctionUi::IdleButton())
			.OnClicked_Lambda([this, AuctionId]()
			{
				State.SelectListing(AuctionId);
				BidInputText.Reset();
				if (BidInputBox.IsValid()) { BidInputBox->SetText(FText::GetEmpty()); }
				RebuildListings();
				return FReply::Handled();
			})
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(0.46f).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(FString::Printf(TEXT("%s%s x%d"), Row.bIsOwn ? TEXT("* ") : TEXT(""), *FAethervaleAuctionWindowState::ResolveItemName(Row.ItemId), Row.Quantity)))
					.Font(SmallFont).ColorAndOpacity(FAethervaleUITheme::TextPrimary())
				]
				+ SHorizontalBox::Slot().FillWidth(0.27f).VAlign(VAlign_Center)
				[
					SNew(STextBlock).Text(FText::FromString(AuctionBidLabel(Row))).Font(SmallFont).ColorAndOpacity(FAethervaleUITheme::TextGold())
				]
				+ SHorizontalBox::Slot().FillWidth(0.15f).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(Row.bHasBuyout ? FAethervaleAuctionWindowState::FormatGold(Row.Buyout) : FString(TEXT("-"))))
					.Font(SmallFont).ColorAndOpacity(FAethervaleUITheme::TextGold())
				]
				+ SHorizontalBox::Slot().FillWidth(0.12f).VAlign(VAlign_Center)
				[
					SNew(STextBlock).Text(FText::FromString(AuctionTimeLeftLabel(Row))).Font(SmallFont).ColorAndOpacity(FAethervaleUITheme::TextPrimary())
				]
			]
		];
	}
}

void SAethervaleAuctionWidget::RebuildSellBag()
{
	if (!SellBagBox.IsValid())
	{
		return;
	}
	SellBagBox->ClearChildren();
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
		const bool bSelected = ItemIdCopy == State.GetSellItemId();
		SellBagBox->AddSlot().Padding(0.0f, 2.0f)
		[
			SNew(SButton)
			.ButtonColorAndOpacity(bSelected ? AethervaleAuctionUi::ActiveButton() : AethervaleAuctionUi::IdleButton())
			.OnClicked_Lambda([this, ItemIdCopy]()
			{
				FString Err;
				if (!State.SelectSellItem(ItemIdCopy, Err))
				{
					State.ReportError(Err);
				}
				RebuildSellBag();
				return FReply::Handled();
			})
			[
				SNew(STextBlock)
				.Text(FText::FromString(FString::Printf(TEXT("%s (%d)"), *FAethervaleAuctionWindowState::ResolveItemName(ItemIdCopy), Owned)))
				.Font(FAethervaleUITheme::MakeFont(8)).ColorAndOpacity(FAethervaleUITheme::TextPrimary())
			]
		];
	}
}
