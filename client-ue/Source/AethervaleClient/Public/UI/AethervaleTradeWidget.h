#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "AethervaleClientTypes.h"
#include "UI/AethervaleEconomyInput.h"

class SScrollBox;
class SEditableTextBox;
class STextBlock;

DECLARE_DELEGATE_TwoParams(FAethervaleTradeInviteResponse, int64 /*TradeId*/, bool /*bAccept*/);
DECLARE_DELEGATE_ThreeParams(FAethervaleTradeSetOfferAction, int64 /*TradeId*/, const TArray<FAethervaleEconomyItemEntry>& /*Items*/, int32 /*Gold*/);
DECLARE_DELEGATE_TwoParams(FAethervaleTradeConfirmAction, int64 /*TradeId*/, int64 /*Revision*/);
DECLARE_DELEGATE_OneParam(FAethervaleTradeCancelAction, int64 /*TradeId*/);

/**
 * Widget-free state of a pending direct trade invitation (30 s countdown, ADR-0023 §4).
 */
struct AETHERVALECLIENT_API FAethervaleTradeInviteState
{
	static constexpr float DefaultTimeoutSeconds = 30.0f;

	void Show(const FAethervaleTradeInvitedData& Invite);
	void Dismiss();
	/** Advances the countdown. Returns true if the invite expired and was dismissed. */
	bool Tick(float DeltaSeconds);

	bool IsActive() const { return bActive; }
	int64 GetTradeId() const { return TradeId; }
	int64 GetFromEntityId() const { return FromEntityId; }
	const FString& GetFromName() const { return FromName; }
	float GetRemainingSeconds() const { return RemainingSeconds; }

private:
	bool bActive = false;
	int64 TradeId = 0;
	int64 FromEntityId = 0;
	FString FromName;
	float RemainingSeconds = 0.0f;
};

/**
 * Widget-free state of the direct trade window (ADR-0023 §4, §7).
 * Authoritative trade offers and confirmations come only from server TradeState frames.
 */
struct AETHERVALECLIENT_API FAethervaleTradeWindowState
{
	static constexpr int32 MaxOfferStacks = 6;
	static constexpr int32 MaxItemQuantity = 200;
	static constexpr int32 MaxGold = 9999999;
	static constexpr double TradeRangeMeters = 5.0;
	static constexpr float InactivityTimeoutSeconds = 120.0f;

	static FString ResolveItemName(const FString& ItemId);
	static FString FormatGold(int64 Gold);
	static FString ReasonToMessage(const FString& Code);
	static FString FormatClosedMessage(const FString& Result, const FString& Reason, const FString& PartnerName);

	void ApplyTradeState(const FAethervaleTradeStateData& InState, const FAethervaleInventoryData& InInventory);
	/** Returns true when this TradeClosed matched the active trade and closed it. */
	bool ApplyTradeClosed(const FAethervaleTradeClosedData& InClosed, FString& OutSummaryMessage);
	void ApplyInventory(const FAethervaleInventoryData& InInventory);
	/** Matches PendingConfirmRequestId; returns true if it answered the in-flight confirmation. */
	bool ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus);
	/** Matches PendingConfirmRequestId (or applies trade error if open); returns true when handled. */
	bool ApplyError(const FString& Code, const FString& RequestId);
	void Close();

	/** Computes the next offer adding (or increasing) ItemId by Quantity, without mutating authoritative state. */
	bool BuildOfferAddingItem(const FString& ItemId, int32 Quantity, TArray<FAethervaleEconomyItemEntry>& OutItems, FString& OutError) const;
	/** Computes the next offer with ItemId removed. */
	bool BuildOfferRemovingItem(const FString& ItemId, TArray<FAethervaleEconomyItemEntry>& OutItems) const;
	/** Clamps and validates a gold offer against local inventory gold and MaxGold. */
	bool ValidateGoldOffer(int32 DesiredGold, int32& OutClampedGold, FString& OutError) const;
    /** Parses and validates the gold entry; on failure, publishes an error to the trade status. */
	bool PrepareGoldOffer(const FString& Input, int32& OutGold);
	void ClearGoldInputError();

	void TickIdleTimeout(float DeltaSeconds);
	float GetRemainingIdleSeconds() const { return RemainingIdleSeconds; }
	FString GetIdleTimeoutText() const;

	bool CanConfirm() const;
	bool BeginConfirm(const FString& RequestId);
	void FailConfirmSend();

	bool IsOpen() const { return bOpen; }
	int64 GetTradeId() const { return TradeId; }
	int64 GetRevision() const { return Revision; }
	int64 GetPartnerEntityId() const { return PartnerEntityId; }
	const FString& GetPartnerName() const { return PartnerName; }
	const TArray<FAethervaleEconomyItemEntry>& GetSelfItems() const { return SelfItems; }
	int32 GetSelfGold() const { return SelfGold; }
	bool IsSelfConfirmed() const { return bSelfConfirmed; }
	const TArray<FAethervaleEconomyItemEntry>& GetPartnerItems() const { return PartnerItems; }
	int32 GetPartnerGold() const { return PartnerGold; }
	bool IsPartnerConfirmed() const { return bPartnerConfirmed; }
	const FAethervaleInventoryData& GetInventory() const { return Inventory; }
	bool IsConfirmInFlight() const { return bConfirmInFlight; }
	const FString& GetPendingConfirmRequestId() const { return PendingConfirmRequestId; }
	bool WereAcceptancesReset() const { return bAcceptancesReset; }
	const FString& GetStatus() const { return Status; }
	bool IsStatusError() const { return bStatusError; }
	int32 CountBagItemQuantity(const FString& ItemId) const;

private:
	bool bOpen = false;
	int64 TradeId = 0;
	int64 Revision = 0;
	int64 PartnerEntityId = 0;
	FString PartnerName;
	TArray<FAethervaleEconomyItemEntry> SelfItems;
	int32 SelfGold = 0;
	bool bSelfConfirmed = false;
	TArray<FAethervaleEconomyItemEntry> PartnerItems;
	int32 PartnerGold = 0;
	bool bPartnerConfirmed = false;
	FAethervaleInventoryData Inventory;

	bool bConfirmInFlight = false;
	FString PendingConfirmRequestId;
	bool bAcceptancesReset = false;
	FString Status;
	bool bStatusError = false;
	FString GoldInputError;
	float RemainingIdleSeconds = 0.0f;
};

/**
 * Centered Direct Trade invitation modal with 30 s countdown.
 */
class AETHERVALECLIENT_API SAethervaleTradeInviteModal : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleTradeInviteModal) {}
		SLATE_EVENT(FAethervaleTradeInviteResponse, OnInviteResponse)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void ShowInvite(const FAethervaleTradeInvitedData& Invite);
	void DismissInvite();
	void TickCountdown(float DeltaSeconds);

	bool IsInviteActive() const { return State.IsActive(); }
	const FAethervaleTradeInviteState& GetState() const { return State; }

private:
	void Respond(bool bAccept);

	FAethervaleTradeInviteResponse OnInviteResponse;
	FAethervaleTradeInviteState State;
	TSharedPtr<STextBlock> PromptText;
	TSharedPtr<STextBlock> CountdownText;
};

/**
 * Two-column Direct Trade window (Your Offer vs Partner's Offer, gold, confirm/cancel, acceptance-reset banner).
 */
class AETHERVALECLIENT_API SAethervaleTradeWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAethervaleTradeWidget) {}
		SLATE_EVENT(FAethervaleTradeSetOfferAction, OnSetOffer)
		SLATE_EVENT(FAethervaleTradeConfirmAction, OnConfirm)
		SLATE_EVENT(FAethervaleTradeCancelAction, OnCancel)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	void ApplyTradeState(const FAethervaleTradeStateData& InState, const FAethervaleInventoryData& InInventory);
	bool ApplyTradeClosed(const FAethervaleTradeClosedData& InClosed, FString& OutSummaryMessage);
	void ApplyInventory(const FAethervaleInventoryData& InInventory);
	bool ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus);
	bool ApplyError(const FString& Code, const FString& RequestId);
	bool BeginConfirm(const FString& RequestId);
	void FailConfirmSend();
	void Close();
	void TickIdleTimeout(float DeltaSeconds) { State.TickIdleTimeout(DeltaSeconds); }

	bool IsOpen() const { return State.IsOpen(); }
	const FAethervaleTradeWindowState& GetState() const { return State; }

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:
	void RebuildLists();
	void SubmitGoldFromBox();

	FAethervaleTradeSetOfferAction OnSetOffer;
	FAethervaleTradeConfirmAction OnConfirm;
	FAethervaleTradeCancelAction OnCancel;

	FAethervaleTradeWindowState State;
	TSharedPtr<SScrollBox> SelfOfferBox;
	TSharedPtr<SScrollBox> PartnerOfferBox;
	TSharedPtr<SScrollBox> BagItemsBox;
	TSharedPtr<SEditableTextBox> GoldInputBox;
};
