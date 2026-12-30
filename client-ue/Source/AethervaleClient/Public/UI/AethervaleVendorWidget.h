#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "AethervaleClientTypes.h"

class SScrollBox;

DECLARE_DELEGATE_ThreeParams(FAethervaleVendorWindowBuy, int64 /*NpcEntityId*/, const FString& /*ItemId*/, int32 /*Quantity*/);
DECLARE_DELEGATE_ThreeParams(FAethervaleVendorWindowSell, int64 /*NpcEntityId*/, int32 /*BagSlot*/, int32 /*Quantity*/);
DECLARE_DELEGATE(FAethervaleVendorWindowClose);

enum class EAethervaleVendorTab : uint8
{
	Buy,
	Sell
};

/**
 * Widget-free state of the vendor window (Kingsmarket spec section 8).
 * Gold, bags and stock only change from server messages. One trade may be in flight at a time.
 */
struct AETHERVALECLIENT_API FAethervaleVendorWindowState
{
	static constexpr int32 MinQuantity = 1;
	static constexpr int32 MaxQuantity = 200;
	static constexpr int32 MaxGold = 9999999;
	static constexpr double InteractRangeMeters = 5.0;
	/** The wire has no trade ack id; release the lock if neither InventorySync nor Error arrives. */
	static constexpr float TradeTimeoutSeconds = 8.0f;
	static constexpr int64 AuctioneerEntityId = 1000207;

	static int32 ClampQuantity(int32 InQuantity);
	static int32 RestockMinutes(int32 RestockSeconds);
	/** "" for unlimited stock, "X left", or "Sold out, restocks in N min". */
	static FString FormatStockText(bool bLimited, int32 StockRemaining, int32 RestockSeconds);
	static bool IsKnownReason(const FString& Code);
	static FString ReasonToMessage(const FString& Code, int32 RestockSeconds = 0);
	/** "1,234g" with the value clamped to 0..9,999,999. */
	static FString FormatGold(int64 Gold);
	static FString GetGreeting(int64 NpcEntityId);
	/** NPCs that talk like vendors but do not trade yet (the Auctioneer until M20). */
	static bool IsPlaceholderVendor(int64 NpcEntityId) { return NpcEntityId == AuctioneerEntityId; }
	/** What the player sees when talking to a placeholder, e.g. "Aldous Goldquill: The Auction House opens soon." */
	static FString PlaceholderLine(int64 NpcEntityId, const FString& NpcName);
	/** Friendly text for a reason code from a vendor request to this NPC. */
	static FString ReasonToMessageFor(int64 NpcEntityId, const FString& NpcName, const FString& Code, int32 RestockSeconds = 0);
	static FString ResolveItemName(const FString& ItemId);
	static bool ShouldAutoClose(bool bNpcPresent, const FVector& PlayerWirePos, const FVector& NpcWirePos);

	void Open(const FAethervaleVendorCatalogData& InCatalog, const FAethervaleInventoryData& InInventory);
	void Close();

	void SetTab(EAethervaleVendorTab InTab) { Tab = InTab; }
	EAethervaleVendorTab GetTab() const { return Tab; }
	void SetQuantity(int32 InQuantity);
	void AdjustQuantity(int32 Delta);
	int32 GetQuantity() const { return Quantity; }
	/** VendorSell names one bag slot, so a sale never asks for more than that slot holds. */
	int32 GetSellQuantity(int32 BagSlot) const;
	/** sell_value of the item, or INDEX_NONE when the client does not know it. */
	int32 GetSellValue(const FString& ItemId) const;
	int32 GetLiveRestockSeconds(const FAethervaleVendorItem& Item) const;

	bool CanTrade() const { return bOpen && !bInFlight; }
	bool CanBuy(const FString& ItemId) const;
	/** Take the in-flight lock. False when closed or another trade is pending. */
	bool BeginBuy(const FString& ItemId);
	bool BeginSell(int32 BagSlot);

	/** Server-confirmed inventory. Releases the lock. */
	void ApplyInventory(const FAethervaleInventoryData& InInventory);
	/** Protocol v12 EconomyResult. Returns true when it answered the pending trade. */
	bool ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus);
	/** Server error. Returns true when it answered the pending trade. */
	bool ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus);
	bool ApplyError(const FString& Code, int32 RestockSeconds);
	void FailSend();
	/** Returns true when the displayed state changed. */
	bool Tick(float DeltaSeconds);
	/** True once when limited stock should be re-read from the server. */
	bool ConsumeRefreshRequest();
	/** True once when an in-flight trade timed out (so its request_id can be kept for retry). */
	bool ConsumeTradeTimeout();

	bool IsOpen() const { return bOpen; }
	bool IsInFlight() const { return bInFlight; }
	int64 GetNpcEntityId() const { return Catalog.NpcEntityId; }
	const FAethervaleVendorCatalogData& GetCatalog() const { return Catalog; }
	const FAethervaleInventoryData& GetInventory() const { return Inventory; }
	const FString& GetStatus() const { return Status; }
	bool IsStatusError() const { return bStatusError; }

private:
	const FAethervaleVendorItem* FindStock(const FString& ItemId) const;
	const FAethervaleBagSlot* FindBagSlot(int32 BagSlot) const;
	void BeginTrade(bool bLimitedBuy);
	void EndTrade(const FString& Message, bool bError);

	FAethervaleVendorCatalogData Catalog;
	FAethervaleInventoryData Inventory;
	EAethervaleVendorTab Tab = EAethervaleVendorTab::Buy;
	int32 Quantity = MinQuantity;
	bool bOpen = false;
	bool bInFlight = false;
	bool bLimitedBuyInFlight = false;
	bool bRefreshWanted = false;
	bool bExpiryRefreshSent = false;
	bool bTradeTimedOut = false;
	bool bStatusError = false;
	float InFlightSeconds = 0.0f;
	float CatalogAgeSeconds = 0.0f;
	FString Status;
};

/** Tabbed buy/sell vendor window. Lives inside the HUD's DPI scaler, so it follows the UI scale. */
class AETHERVALECLIENT_API SAethervaleVendorWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleVendorWidget) {}
		SLATE_EVENT(FAethervaleVendorWindowBuy, OnBuy)
		SLATE_EVENT(FAethervaleVendorWindowSell, OnSell)
		SLATE_EVENT(FAethervaleVendorWindowClose, OnCloseRequested)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void Open(const FAethervaleVendorCatalogData& Catalog, const FAethervaleInventoryData& Inventory);
	void Close();
	void SelectTab(EAethervaleVendorTab Tab);
	void SetQuantity(int32 Quantity);
	bool RequestBuy(const FString& ItemId);
	bool RequestSell(int32 BagSlot, int32 QuantityOverride = 0);
	void ApplyInventory(const FAethervaleInventoryData& Inventory);
	bool ApplyError(const FString& Code, int32 RestockSeconds);
	void FailSend();
	void AdvanceTime(float DeltaSeconds);
	bool ConsumeRefreshRequest() { return State.ConsumeRefreshRequest(); }
	bool ConsumeTradeTimeout() { return State.ConsumeTradeTimeout(); }

	const FAethervaleVendorWindowState& GetState() const { return State; }

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:
	void RebuildRows();
	TSharedRef<SWidget> MakeTabButton(const FString& Label, EAethervaleVendorTab Tab);
	TSharedRef<SWidget> MakeStepButton(const FString& Label, int32 Delta);
	TSharedRef<SWidget> MakeRow(const FString& Name, const FString& Detail, const FString& StockText, const FString& ActionLabel,
		TFunction<bool()> Enabled, TFunction<FString()> Total, TFunction<void()> Action);

	FAethervaleVendorWindowState State;
	FAethervaleVendorWindowBuy OnBuy;
	FAethervaleVendorWindowSell OnSell;
	FAethervaleVendorWindowClose OnCloseRequested;
	TSharedPtr<SScrollBox> RowList;
};
