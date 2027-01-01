#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "AethervaleClientTypes.h"

class SScrollBox;
class SEditableTextBox;

/** Search request: text, kind ("" = any), mine, page. */
DECLARE_DELEGATE_FourParams(FAethervaleAuctionSearchAction, const FString& /*Text*/, const FString& /*Kind*/, bool /*bMine*/, int32 /*Page*/);
DECLARE_DELEGATE_SixParams(FAethervaleAuctionCreateAction, const FString& /*ItemId*/, int32 /*Quantity*/, int32 /*StartBid*/, bool /*bHasBuyout*/, int32 /*Buyout*/, int32 /*DurationHours*/);
DECLARE_DELEGATE_ThreeParams(FAethervaleAuctionBidAction, int64 /*AuctionId*/, int32 /*Amount*/, int64 /*ExpectedVersion*/);
DECLARE_DELEGATE_TwoParams(FAethervaleAuctionVersionedAction, int64 /*AuctionId*/, int64 /*ExpectedVersion*/);
DECLARE_DELEGATE(FAethervaleAuctionCloseAction);

enum class EAethervaleAuctionTab : uint8
{
	Browse,
	Sell
};

enum class EAethervaleAuctionPendingAction : uint8
{
	None,
	Create,
	Bid,
	Buyout,
	Cancel
};

/**
 * Widget-free state of the Auction House window (ADR-0023 §6, §7; #219).
 * - Opens ONLY when the player interacts with Aldous Goldquill (click / focus + E or F), never by proximity.
 * - Listings come only from server AuctionPage / AuctionUpdated messages; nothing is changed optimistically.
 * - Client-side validation mirrors §6 so bad input is refused with a visible error before anything is sent.
 */
struct AETHERVALECLIENT_API FAethervaleAuctionWindowState
{
	static constexpr int64 AuctioneerEntityId = 1000207;
	static constexpr double AuctioneerRangeMeters = 5.0;
	static constexpr int32 MaxGold = 9999999;
	static constexpr int32 MinQuantity = 1;
	static constexpr int32 MaxQuantity = 200;
	static constexpr int32 MaxSearchLen = 60;
	static constexpr int32 PageSize = 20;
	static constexpr int32 MaxActiveListings = 10;

	static bool IsAuctioneer(int64 NpcEntityId) { return NpcEntityId == AuctioneerEntityId; }

	static FString ResolveItemName(const FString& ItemId);
	static FString FormatGold(int64 Gold);
	static FString ReasonToMessage(const FString& Code);
	static FString FormatTimeLeft(int64 Seconds);

	/** Deposit = max(1, ceil(quantity * max(sell_value, 1) * rate / 100)); rate 5/10/15 for 12/24/48 h. -1 if invalid. */
	static int64 ComputeDeposit(const FString& ItemId, int32 Quantity, int32 DurationHours);
	/** Minimum acceptable bid: starting bid when nobody has bid, otherwise current + max(1, floor(current * 5 / 100)). */
	static int64 MinimumBid(const FAethervaleAuctionListing& Listing);
	/** Seconds left, counting down from the server's time_left_s, or from expires_at when only that was sent. */
	static int64 TimeLeftSeconds(const FAethervaleAuctionListing& Listing, double NowSeconds, int64 NowUnixSeconds);

	static bool ParseWholeNumber(const FString& Input, int64 UpperLimit, int64& OutValue, FString& OutError);

	void OpenAtAuctioneer(int64 InAuctioneerEntityId, const FString& InAuctioneerName, const FAethervaleInventoryData& InInventory);
	void Close();

	void SetTab(EAethervaleAuctionTab InTab) { ActiveTab = InTab; }
	EAethervaleAuctionTab GetTab() const { return ActiveTab; }

	// Browse
	bool SetSearchText(const FString& InText, FString& OutError);
	const FString& GetSearchText() const { return SearchText; }
	void SetKindFilter(const FString& InKind) { KindFilter = InKind; }
	const FString& GetKindFilter() const { return KindFilter; }
	void SetMineOnly(bool bInMine) { bMineOnly = bInMine; }
	bool IsMineOnly() const { return bMineOnly; }

	void ApplyAuctionPage(const FAethervaleAuctionPageData& PageData);
	void ApplyAuctionUpdated(const FAethervaleAuctionUpdatedData& Updated);
	void ApplyInventory(const FAethervaleInventoryData& InInventory);
	bool ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus);
	bool ApplyError(const FString& Code, const FString& RequestId);

	bool BeginMutation(EAethervaleAuctionPendingAction Action, const FString& RequestId);
	void FailMutationSend();
	bool ConsumeRefreshNeeded();
	void ReportError(const FString& Message);
	void SetStatus(const FString& Message) { Status = Message; bStatusError = false; }

	bool SelectListing(int64 AuctionId);
	const FAethervaleAuctionListing* GetSelectedListing() const;
	int64 GetSelectedAuctionId() const { return SelectedAuctionId; }

	bool CanBidOnSelected() const;
	bool CanBuyoutSelected() const;
	bool CanCancelSelected() const;
	/** Validates a bid amount against §6 for the selected listing. */
	bool ValidateBid(int64 Amount, FString& OutError) const;
	/** Default bid shown in the bid box: the minimum acceptable bid. */
	int64 SuggestedBid() const;

	// Sell
	bool SelectSellItem(const FString& ItemId, FString& OutError);
	const FString& GetSellItemId() const { return SellItemId; }
	void SetSellQuantity(int32 InQuantity) { SellQuantity = InQuantity; }
	int32 GetSellQuantity() const { return SellQuantity; }
	void SetSellQuantityText(const FString& InText);
	void SetSellStartBidText(const FString& InText);
	void SetSellBuyoutText(const FString& InText);
	void SetSellDurationHours(int32 Hours) { SellDurationHours = Hours; }
	int32 GetSellDurationHours() const { return SellDurationHours; }
	int32 GetSellStartBid() const { return SellStartBid; }
	bool HasSellBuyout() const { return bSellHasBuyout; }
	int32 GetSellBuyout() const { return SellBuyout; }
	int32 CountBagItemQuantity(const FString& ItemId) const;
	int64 GetSellDeposit() const;
	bool ValidateCreate(FString& OutError) const;
	void ClearSellDraft();

	bool IsOpen() const { return bOpen; }
	int64 GetAuctioneerEntityId() const { return AuctioneerEntityIdValue; }
	const FString& GetAuctioneerName() const { return AuctioneerName; }
	const FAethervaleInventoryData& GetInventory() const { return Inventory; }
	const TArray<FAethervaleAuctionListing>& GetListings() const { return Listings; }
	int32 GetCurrentPage() const { return CurrentPage; }
	int32 GetTotalCount() const { return TotalCount; }
	bool HasMore() const { return bHasMore; }
	bool IsInFlight() const { return bInFlight; }
	const FString& GetPendingRequestId() const { return PendingRequestId; }
	const FString& GetStatus() const { return Status; }
	bool IsStatusError() const { return bStatusError; }

private:
	bool bOpen = false;
	int64 AuctioneerEntityIdValue = 0;
	FString AuctioneerName;
	EAethervaleAuctionTab ActiveTab = EAethervaleAuctionTab::Browse;

	FString SearchText;
	FString KindFilter;
	bool bMineOnly = false;
	int32 CurrentPage = 0;
	int32 TotalCount = 0;
	bool bHasMore = false;
	bool bPageIsMine = false;
	TArray<FAethervaleAuctionListing> Listings;
	int64 SelectedAuctionId = 0;

	FAethervaleInventoryData Inventory;

	FString SellItemId;
	int32 SellQuantity = 1;
	int32 SellStartBid = 0;
	bool bSellHasBuyout = false;
	int32 SellBuyout = 0;
	int32 SellDurationHours = 24;
	FString SellInputError;

	bool bInFlight = false;
	EAethervaleAuctionPendingAction PendingAction = EAethervaleAuctionPendingAction::None;
	FString PendingRequestId;
	bool bRefreshNeeded = false;
	FString Status;
	bool bStatusError = false;
};

/** Auction House window (Browse / Sell) opened by interacting with Aldous Goldquill. */
class AETHERVALECLIENT_API SAethervaleAuctionWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleAuctionWidget) {}
		SLATE_EVENT(FAethervaleAuctionSearchAction, OnSearch)
		SLATE_EVENT(FAethervaleAuctionCreateAction, OnCreate)
		SLATE_EVENT(FAethervaleAuctionBidAction, OnBid)
		SLATE_EVENT(FAethervaleAuctionVersionedAction, OnBuyout)
		SLATE_EVENT(FAethervaleAuctionVersionedAction, OnCancelListing)
		SLATE_EVENT(FAethervaleAuctionCloseAction, OnCloseRequested)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void OpenAtAuctioneer(int64 AuctioneerEntityId, const FString& AuctioneerName, const FAethervaleInventoryData& Inventory);
	void Close();

	void ApplyAuctionPage(const FAethervaleAuctionPageData& PageData);
	void ApplyAuctionUpdated(const FAethervaleAuctionUpdatedData& Updated);
	void ApplyInventory(const FAethervaleInventoryData& Inventory);
	bool ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus);
	bool ApplyError(const FString& Code, const FString& RequestId);
	bool BeginMutation(EAethervaleAuctionPendingAction Action, const FString& RequestId);
	void FailMutationSend();
	bool ConsumeRefreshNeeded() { return State.ConsumeRefreshNeeded(); }

	bool IsOpen() const { return State.IsOpen(); }
	const FAethervaleAuctionWindowState& GetState() const { return State; }
	FAethervaleAuctionWindowState& GetMutableState() { return State; }

	/** Re-sends the current search (used after a successful mutation). */
	void RequestRefresh();

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:
	void SelectTab(EAethervaleAuctionTab Tab);
	void RebuildListings();
	void RebuildSellBag();
	void RunSearch(int32 Page);
	TSharedRef<SWidget> MakeTabButton(const FString& Label, EAethervaleAuctionTab Tab);

	FAethervaleAuctionSearchAction OnSearch;
	FAethervaleAuctionCreateAction OnCreate;
	FAethervaleAuctionBidAction OnBid;
	FAethervaleAuctionVersionedAction OnBuyout;
	FAethervaleAuctionVersionedAction OnCancelListing;
	FAethervaleAuctionCloseAction OnCloseRequested;

	FAethervaleAuctionWindowState State;
	TSharedPtr<SScrollBox> ListingBox;
	TSharedPtr<SScrollBox> SellBagBox;
	TSharedPtr<SEditableTextBox> SearchInputBox;
	TSharedPtr<SEditableTextBox> BidInputBox;
	TSharedPtr<SEditableTextBox> SellQuantityInputBox;
	TSharedPtr<SEditableTextBox> SellStartBidInputBox;
	TSharedPtr<SEditableTextBox> SellBuyoutInputBox;
	FString BidInputText;
};
