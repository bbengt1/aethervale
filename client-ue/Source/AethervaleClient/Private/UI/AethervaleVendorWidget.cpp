#include "UI/AethervaleVendorWidget.h"

#include "ItemCatalog.h"
#include "LyraNpc.h"
#include "UI/AethervaleUITheme.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#include <string>
#include <string_view>

namespace AethervaleVendorUi
{
	struct FReasonText
	{
		const TCHAR* Code;
		const TCHAR* Message;
	};

	// Kingsmarket spec section 8.3. sold_out is formatted separately.
	const FReasonText ReasonTexts[] = {
		{ TEXT("caster_dead"), TEXT("You can't trade while dead.") },
		{ TEXT("invalid_target"), TEXT("You can't trade with that.") },
		{ TEXT("out_of_range"), TEXT("You are too far away.") },
		{ TEXT("bad_message"), TEXT("That quantity isn't allowed.") },
		{ TEXT("unknown_item"), TEXT("That vendor doesn't sell that item.") },
		{ TEXT("insufficient_gold"), TEXT("You don't have enough gold.") },
		{ TEXT("gold_cap"), TEXT("You can't carry any more gold.") },
		{ TEXT("inventory_full"), TEXT("Your bags are full.") },
		{ TEXT("empty_slot"), TEXT("That bag slot is empty.") },
		{ TEXT("persistence_failed"), TEXT("Couldn't save that trade. Nothing changed; please try again.") },
		{ TEXT("economy_conflict"), TEXT("The merchant was busy. Please try again.") },
	};

	const aethervale::FItemDef* FindDef(const FString& ItemId)
	{
		const FTCHARToUTF8 Utf8(*ItemId);
		return aethervale::FItemCatalog::Lookup(std::string_view(Utf8.Get(), Utf8.Length()));
	}

	FString GroupThousands(int64 Value)
	{
		const int64 Safe = FMath::Max<int64>(0, Value);
		const FString Digits = FString::Printf(TEXT("%lld"), Safe);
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
}

int32 FAethervaleVendorWindowState::ClampQuantity(int32 InQuantity)
{
	return FMath::Clamp(InQuantity, MinQuantity, MaxQuantity);
}

int32 FAethervaleVendorWindowState::RestockMinutes(int32 RestockSeconds)
{
	return RestockSeconds <= 0 ? 0 : 1 + (RestockSeconds - 1) / 60;
}

FString FAethervaleVendorWindowState::FormatStockText(bool bLimited, int32 StockRemaining, int32 RestockSeconds)
{
	if (!bLimited)
	{
		return FString();
	}
	if (StockRemaining > 0)
	{
		return FString::Printf(TEXT("%d left"), StockRemaining);
	}
	if (RestockSeconds <= 0)
	{
		return TEXT("Sold out");
	}
	// The server sends seconds (#202). Round up to whole minutes; under a minute reads "<1 min".
	if (RestockSeconds < 60)
	{
		return TEXT("Sold out, restocks in <1 min");
	}
	return FString::Printf(TEXT("Sold out, restocks in %d min"), RestockMinutes(RestockSeconds));
}

bool FAethervaleVendorWindowState::IsKnownReason(const FString& Code)
{
	if (Code == TEXT("sold_out"))
	{
		return true;
	}
	for (const AethervaleVendorUi::FReasonText& Entry : AethervaleVendorUi::ReasonTexts)
	{
		if (Code == Entry.Code)
		{
			return true;
		}
	}
	return false;
}

FString FAethervaleVendorWindowState::ReasonToMessage(const FString& Code, int32 RestockSeconds)
{
	if (Code == TEXT("sold_out"))
	{
		return FormatStockText(true, 0, RestockSeconds) + TEXT(".");
	}
	for (const AethervaleVendorUi::FReasonText& Entry : AethervaleVendorUi::ReasonTexts)
	{
		if (Code == Entry.Code)
		{
			return Entry.Message;
		}
	}
	return TEXT("That trade didn't go through.");
}

FString FAethervaleVendorWindowState::FormatGold(int64 Gold)
{
	return AethervaleVendorUi::GroupThousands(FMath::Clamp<int64>(Gold, 0, MaxGold)) + TEXT("g");
}

FString FAethervaleVendorWindowState::GetGreeting(int64 NpcEntityId)
{
	switch (NpcEntityId)
	{
	case 1000200: return TEXT("Steel hot from the forge, traveler. Mind the sparks.");
	case 1000201: return TEXT("Plate or mail? Either way, you'll walk out harder to kill.");
	case 1000202: return TEXT("Cloth and leather, cut and stitched to last.");
	case 1000203: return TEXT("Potions, salves, and fresh herbs. Don't shake the blue ones.");
	case 1000204: return TEXT("Tools, reagents, thread and ore. If you need it, it's probably here.");
	case 1000205: return TEXT("Warm bread, cold ale, and a stool by the fire. What'll it be?");
	case 1000206: return TEXT("Straight shafts and true bows. Try the draw before you buy.");
	case 1000207: return TEXT("The Auction House opens soon.");
	default: return FString();
	}
}

FString FAethervaleVendorWindowState::PlaceholderLine(int64 NpcEntityId, const FString& NpcName)
{
	const FString Name = NpcName.IsEmpty() ? FString(TEXT("Aldous Goldquill")) : NpcName;
	return FString::Printf(TEXT("%s: %s"), *Name, *GetGreeting(NpcEntityId));
}

FString FAethervaleVendorWindowState::ReasonToMessageFor(int64 NpcEntityId, const FString& NpcName, const FString& Code, int32 RestockSeconds)
{
	if (IsPlaceholderVendor(NpcEntityId) && Code == TEXT("invalid_target"))
	{
		return PlaceholderLine(NpcEntityId, NpcName);
	}
	return ReasonToMessage(Code, RestockSeconds);
}

FString FAethervaleVendorWindowState::ResolveItemName(const FString& ItemId)
{
	if (const aethervale::FItemDef* Def = AethervaleVendorUi::FindDef(ItemId))
	{
		return UTF8_TO_TCHAR(std::string(Def->name).c_str());
	}
	// Items newer than the client catalog: "copper_dagger" -> "Copper Dagger".
	TArray<FString> Words;
	ItemId.ParseIntoArray(Words, TEXT("_"), true);
	for (FString& Word : Words)
	{
		Word = Word.Left(1).ToUpper() + Word.Mid(1);
	}
	return Words.Num() > 0 ? FString::Join(Words, TEXT(" ")) : ItemId;
}

bool FAethervaleVendorWindowState::ShouldAutoClose(bool bNpcPresent, const FVector& PlayerWirePos, const FVector& NpcWirePos)
{
	if (!bNpcPresent)
	{
		return true;
	}
	// Wire positions are Y-up meters: the ground plane is X/Z, like the server's planar range (#203).
	return aethervale::lyra::PlanarDistanceXZ(PlayerWirePos.X, PlayerWirePos.Z, NpcWirePos.X, NpcWirePos.Z) > InteractRangeMeters;
}

void FAethervaleVendorWindowState::Open(const FAethervaleVendorCatalogData& InCatalog, const FAethervaleInventoryData& InInventory)
{
	// A second catalog for the open vendor is a stock refresh: keep tab, quantity, status and lock.
	const bool bRefresh = bOpen && Catalog.NpcEntityId == InCatalog.NpcEntityId;
	if (!bRefresh)
	{
		Tab = EAethervaleVendorTab::Buy;
		Quantity = MinQuantity;
		bInFlight = false;
		bLimitedBuyInFlight = false;
		bRefreshWanted = false;
		bStatusError = false;
		InFlightSeconds = 0.0f;
		Status.Empty();
	}
	Catalog = InCatalog;
	Inventory = InInventory;
	CatalogAgeSeconds = 0.0f;
	bExpiryRefreshSent = false;
	bOpen = true;
}

void FAethervaleVendorWindowState::Close()
{
	bOpen = false;
	bInFlight = false;
	bLimitedBuyInFlight = false;
	bRefreshWanted = false;
	bTradeTimedOut = false;
	InFlightSeconds = 0.0f;
}

void FAethervaleVendorWindowState::SetQuantity(int32 InQuantity)
{
	Quantity = ClampQuantity(InQuantity);
}

void FAethervaleVendorWindowState::AdjustQuantity(int32 Delta)
{
	Quantity = static_cast<int32>(FMath::Clamp<int64>(static_cast<int64>(Quantity) + Delta, MinQuantity, MaxQuantity));
}

const FAethervaleVendorItem* FAethervaleVendorWindowState::FindStock(const FString& ItemId) const
{
	return Catalog.Items.FindByPredicate([&ItemId](const FAethervaleVendorItem& Item) { return Item.ItemId == ItemId; });
}

const FAethervaleBagSlot* FAethervaleVendorWindowState::FindBagSlot(int32 BagSlot) const
{
	return Inventory.Bag.FindByPredicate([BagSlot](const FAethervaleBagSlot& Entry)
	{
		return Entry.Slot == BagSlot && !Entry.ItemId.IsEmpty() && Entry.Quantity > 0;
	});
}

int32 FAethervaleVendorWindowState::GetSellQuantity(int32 BagSlot) const
{
	const FAethervaleBagSlot* Entry = FindBagSlot(BagSlot);
	return Entry ? ClampQuantity(FMath::Min(Quantity, Entry->Quantity)) : MinQuantity;
}

int32 FAethervaleVendorWindowState::GetSellValue(const FString& ItemId) const
{
	if (const aethervale::FItemDef* Def = AethervaleVendorUi::FindDef(ItemId))
	{
		return static_cast<int32>(Def->sell_value);
	}
	const FAethervaleVendorItem* Stock = FindStock(ItemId);
	return Stock ? Stock->SellPrice : INDEX_NONE;
}

int32 FAethervaleVendorWindowState::GetLiveRestockSeconds(const FAethervaleVendorItem& Item) const
{
	return FMath::Max(0, Item.RestockSeconds - FMath::FloorToInt(CatalogAgeSeconds));
}

bool FAethervaleVendorWindowState::CanBuy(const FString& ItemId) const
{
	const FAethervaleVendorItem* Stock = FindStock(ItemId);
	return CanTrade() && Stock && !(Stock->bLimitedStock && Stock->StockRemaining <= 0);
}

void FAethervaleVendorWindowState::BeginTrade(bool bLimitedBuy)
{
	bInFlight = true;
	bLimitedBuyInFlight = bLimitedBuy;
	InFlightSeconds = 0.0f;
	bStatusError = false;
	Status = TEXT("Trading...");
}

void FAethervaleVendorWindowState::EndTrade(const FString& Message, bool bError)
{
	bInFlight = false;
	bLimitedBuyInFlight = false;
	InFlightSeconds = 0.0f;
	bStatusError = bError;
	Status = Message;
}

bool FAethervaleVendorWindowState::BeginBuy(const FString& ItemId)
{
	if (!CanBuy(ItemId))
	{
		return false;
	}
	BeginTrade(FindStock(ItemId)->bLimitedStock);
	return true;
}

bool FAethervaleVendorWindowState::BeginSell(int32 BagSlot)
{
	if (!CanTrade() || !FindBagSlot(BagSlot))
	{
		return false;
	}
	BeginTrade(false);
	return true;
}

void FAethervaleVendorWindowState::ApplyInventory(const FAethervaleInventoryData& InInventory)
{
	Inventory = InInventory;
	if (bInFlight)
	{
		bRefreshWanted = bRefreshWanted || bLimitedBuyInFlight;
		EndTrade(TEXT("Trade complete."), false);
	}
}

bool FAethervaleVendorWindowState::ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus)
{
	(void)RequestId;
	if (!bOpen || !bInFlight)
	{
		return false;
	}
	bRefreshWanted = bRefreshWanted || bLimitedBuyInFlight;
	if (ResultStatus.Equals(TEXT("ok"), ESearchCase::IgnoreCase))
	{
		EndTrade(TEXT("Trade complete."), false);
		return true;
	}
	EndTrade(ReasonToMessageFor(Catalog.NpcEntityId, Catalog.NpcName, ResultStatus, 0), true);
	return true;
}

bool FAethervaleVendorWindowState::ApplyError(const FString& Code, int32 RestockSeconds)
{
	if (!bOpen || !bInFlight)
	{
		return false;
	}
	if (Code == TEXT("stale_state"))
	{
		// Handle stale_state quietly: release the lock without surfacing an error banner.
		EndTrade(FString(), false);
		return true;
	}
	// Unknown codes also release the lock: the spec leaves the failed-commit code unnamed.
	if (Code == TEXT("sold_out") || bLimitedBuyInFlight)
	{
		bRefreshWanted = true;
	}
	EndTrade(ReasonToMessageFor(Catalog.NpcEntityId, Catalog.NpcName, Code, RestockSeconds), true);
	return true;
}

void FAethervaleVendorWindowState::FailSend()
{
	if (bInFlight)
	{
		EndTrade(TEXT("Couldn't reach the server. Try again."), true);
	}
}

bool FAethervaleVendorWindowState::Tick(float DeltaSeconds)
{
	if (!bOpen || DeltaSeconds <= 0.0f)
	{
		return false;
	}
	bool bChanged = false;
	if (bInFlight)
	{
		InFlightSeconds += DeltaSeconds;
		if (InFlightSeconds >= TradeTimeoutSeconds)
		{
			bRefreshWanted = bRefreshWanted || bLimitedBuyInFlight;
			bTradeTimedOut = true;
			EndTrade(TEXT("No answer from the server. Check your bags before trying again."), true);
			bChanged = true;
		}
	}

	const int32 Before = FMath::FloorToInt(CatalogAgeSeconds);
	CatalogAgeSeconds += DeltaSeconds;
	const int32 After = FMath::FloorToInt(CatalogAgeSeconds);
	if (Before != After)
	{
		for (const FAethervaleVendorItem& Item : Catalog.Items)
		{
			if (!Item.bLimitedStock || Item.StockRemaining > 0 || Item.RestockSeconds <= 0)
			{
				continue;
			}
			if (FormatStockText(true, 0, Item.RestockSeconds - Before) != FormatStockText(true, 0, Item.RestockSeconds - After))
			{
				bChanged = true;
			}
			if (After >= Item.RestockSeconds && !bExpiryRefreshSent)
			{
				bExpiryRefreshSent = true;
				bRefreshWanted = true;
			}
		}
	}
	return bChanged;
}

bool FAethervaleVendorWindowState::ConsumeRefreshRequest()
{
	const bool bWanted = bOpen && bRefreshWanted;
	bRefreshWanted = false;
	return bWanted;
}

bool FAethervaleVendorWindowState::ConsumeTradeTimeout()
{
	const bool bTimedOut = bTradeTimedOut;
	bTradeTimedOut = false;
	return bTimedOut;
}

void SAethervaleVendorWidget::Construct(const FArguments& InArgs)
{
	OnBuy = InArgs._OnBuy;
	OnSell = InArgs._OnSell;
	OnCloseRequested = InArgs._OnCloseRequested;

	ChildSlot
	[
		SNew(SBox)
		.WidthOverride(500.0f)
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
							const FString& NpcName = State.GetCatalog().NpcName;
							return FText::FromString(NpcName.IsEmpty() ? FString(TEXT("Vendor")) : NpcName);
						})
						.Font(FAethervaleUITheme::MakeFont(12, true))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.0f, 0.0f)
					[
						SNew(STextBlock)
						.Text_Lambda([this]()
						{
							return FText::FromString(TEXT("Gold: ") + FAethervaleVendorWindowState::FormatGold(State.GetInventory().Gold));
						})
						.Font(FAethervaleUITheme::MakeFont(10, true))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SNew(SButton)
						.IsFocusable(false)
						.ButtonColorAndOpacity(AethervaleVendorUi::IdleButton())
						.ContentPadding(FMargin(8.0f, 2.0f))
						.OnClicked_Lambda([this]()
						{
							if (OnCloseRequested.IsBound()) { OnCloseRequested.Execute(); }
							else { Close(); }
							return FReply::Handled();
						})
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("X")))
							.Font(FAethervaleUITheme::MakeFont(9, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
				[
					SNew(STextBlock)
					.Visibility_Lambda([this]()
					{
						return FAethervaleVendorWindowState::GetGreeting(State.GetNpcEntityId()).IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible;
					})
					.Text_Lambda([this]()
					{
						return FText::FromString(FString::Printf(TEXT("\"%s\""), *FAethervaleVendorWindowState::GetGreeting(State.GetNpcEntityId())));
					})
					.AutoWrapText(true)
					.Font(FAethervaleUITheme::MakeFont(9))
					.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 6.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 3.0f, 0.0f)
					[ MakeTabButton(TEXT("Buy"), EAethervaleVendorTab::Buy) ]
					+ SHorizontalBox::Slot().FillWidth(1.0f).Padding(3.0f, 0.0f, 0.0f, 0.0f)
					[ MakeTabButton(TEXT("Sell"), EAethervaleVendorTab::Sell) ]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SBorder)
					.BorderImage(FAethervaleUITheme::WhiteBrush())
					.BorderBackgroundColor(FAethervaleUITheme::ObsidianInner())
					.Padding(FMargin(8.0f))
					[
						SNew(SBox).HeightOverride(280.0f)
						[ SAssignNew(RowList, SScrollBox) ]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 0.0f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("Quantity")))
						.Font(FAethervaleUITheme::MakeFont(10, true))
						.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(2.0f, 0.0f) [ MakeStepButton(TEXT("-10"), -10) ]
					+ SHorizontalBox::Slot().AutoWidth().Padding(2.0f, 0.0f) [ MakeStepButton(TEXT("-1"), -1) ]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SNew(SBox).WidthOverride(44.0f).HAlign(HAlign_Center)
						[
							SNew(STextBlock)
							.Text_Lambda([this]() { return FText::FromString(FString::FromInt(State.GetQuantity())); })
							.Font(FAethervaleUITheme::MakeFont(11, true))
							.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
						]
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(2.0f, 0.0f) [ MakeStepButton(TEXT("+1"), 1) ]
					+ SHorizontalBox::Slot().AutoWidth().Padding(2.0f, 0.0f) [ MakeStepButton(TEXT("+10"), 10) ]
					+ SHorizontalBox::Slot().AutoWidth().Padding(2.0f, 0.0f) [ MakeStepButton(TEXT("+50"), 50) ]
					+ SHorizontalBox::Slot().AutoWidth().Padding(2.0f, 0.0f) [ MakeStepButton(TEXT("Reset"), -FAethervaleVendorWindowState::MaxQuantity) ]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 6.0f, 0.0f, 0.0f)
				[
					SNew(SBox).MinDesiredHeight(18.0f)
					[
						SNew(STextBlock)
						.Text_Lambda([this]() { return FText::FromString(State.GetStatus()); })
						.AutoWrapText(true)
						.Font(FAethervaleUITheme::MakeFont(9, true))
						.ColorAndOpacity_Lambda([this]()
						{
							return FSlateColor(State.IsStatusError() ? FAethervaleUITheme::TextDanger()
								: (State.IsInFlight() ? FAethervaleUITheme::TextMuted() : FAethervaleUITheme::TextSuccess()));
						})
					]
				],
				FMargin(12.0f, 10.0f),
				FAethervaleUITheme::GoldTrim(),
				FAethervaleUITheme::ObsidianBg()
			)
		]
	];
	SetVisibility(EVisibility::Collapsed);
}

TSharedRef<SWidget> SAethervaleVendorWidget::MakeTabButton(const FString& Label, EAethervaleVendorTab Tab)
{
	return SNew(SButton)
		.IsFocusable(false)
		.HAlign(HAlign_Center)
		.ContentPadding(FMargin(8.0f, 4.0f))
		.ButtonColorAndOpacity_Lambda([this, Tab]()
		{
			return FSlateColor(State.GetTab() == Tab ? AethervaleVendorUi::ActiveButton() : AethervaleVendorUi::IdleButton());
		})
		.OnClicked_Lambda([this, Tab]() { SelectTab(Tab); return FReply::Handled(); })
		[
			SNew(STextBlock)
			.Text(FText::FromString(Label))
			.Font(FAethervaleUITheme::MakeFont(10, true))
			.ColorAndOpacity_Lambda([this, Tab]()
			{
				return FSlateColor(State.GetTab() == Tab ? FAethervaleUITheme::TextGold() : FAethervaleUITheme::TextPrimary());
			})
		];
}

TSharedRef<SWidget> SAethervaleVendorWidget::MakeStepButton(const FString& Label, int32 Delta)
{
	return SNew(SButton)
		.IsFocusable(false)
		.ContentPadding(FMargin(6.0f, 3.0f))
		.ButtonColorAndOpacity(AethervaleVendorUi::IdleButton())
		.IsEnabled_Lambda([this, Delta]()
		{
			return !State.IsInFlight() && (Delta < 0
				? State.GetQuantity() > FAethervaleVendorWindowState::MinQuantity
				: State.GetQuantity() < FAethervaleVendorWindowState::MaxQuantity);
		})
		.OnClicked_Lambda([this, Delta]() { State.AdjustQuantity(Delta); return FReply::Handled(); })
		[
			SNew(STextBlock)
			.Text(FText::FromString(Label))
			.Font(FAethervaleUITheme::MakeFont(9, true))
			.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
		];
}

TSharedRef<SWidget> SAethervaleVendorWidget::MakeRow(const FString& Name, const FString& Detail, const FString& StockText, const FString& ActionLabel,
	TFunction<bool()> Enabled, TFunction<FString()> Total, TFunction<void()> Action)
{
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.0f).VAlign(VAlign_Center)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock)
				.Text(FText::FromString(Name))
				.Font(FAethervaleUITheme::MakeFont(10, true))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock)
				.Text(FText::FromString(Detail))
				.Font(FAethervaleUITheme::MakeFont(9))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock)
				.Visibility(StockText.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible)
				.Text(FText::FromString(StockText))
				.Font(FAethervaleUITheme::MakeFont(9, true))
				.ColorAndOpacity(FSlateColor(StockText.StartsWith(TEXT("Sold out")) ? FAethervaleUITheme::TextDanger() : FAethervaleUITheme::TextGold()))
			]
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(6.0f, 0.0f)
		[
			SNew(STextBlock)
			.Text_Lambda([Total]() { return FText::FromString(Total()); })
			.Font(FAethervaleUITheme::MakeFont(9))
			.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextGold()))
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SButton)
			.IsFocusable(false)
			.ContentPadding(FMargin(10.0f, 4.0f))
			.ButtonColorAndOpacity(AethervaleVendorUi::IdleButton())
			.IsEnabled_Lambda([Enabled]() { return Enabled(); })
			.OnClicked_Lambda([Action]() { Action(); return FReply::Handled(); })
			[
				SNew(STextBlock)
				.Text(FText::FromString(ActionLabel))
				.Font(FAethervaleUITheme::MakeFont(9, true))
				.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextPrimary()))
			]
		];
}

void SAethervaleVendorWidget::RebuildRows()
{
	if (!RowList.IsValid())
	{
		return;
	}
	RowList->ClearChildren();
	int32 Rows = 0;
	if (State.GetTab() == EAethervaleVendorTab::Buy)
	{
		for (const FAethervaleVendorItem& Item : State.GetCatalog().Items)
		{
			const FString ItemId = Item.ItemId;
			const int64 Price = Item.BuyPrice;
			RowList->AddSlot().Padding(0.0f, 4.0f)
			[
				MakeRow(FAethervaleVendorWindowState::ResolveItemName(ItemId),
					AethervaleVendorUi::GroupThousands(Price) + TEXT("g each"),
					FAethervaleVendorWindowState::FormatStockText(Item.bLimitedStock, Item.StockRemaining, State.GetLiveRestockSeconds(Item)),
					TEXT("Buy"),
					[this, ItemId]() { return State.CanBuy(ItemId); },
					[this, Price]()
					{
						const int32 Count = State.GetQuantity();
						return FString::Printf(TEXT("%d for %sg"), Count, *AethervaleVendorUi::GroupThousands(Price * Count));
					},
					[this, ItemId]() { RequestBuy(ItemId); })
			];
			++Rows;
		}
	}
	else
	{
		for (const FAethervaleBagSlot& Entry : State.GetInventory().Bag)
		{
			if (Entry.ItemId.IsEmpty() || Entry.Quantity <= 0)
			{
				continue;
			}
			const int32 BagSlot = Entry.Slot;
			const int64 Value = State.GetSellValue(Entry.ItemId);
			RowList->AddSlot().Padding(0.0f, 4.0f)
			[
				MakeRow(FString::Printf(TEXT("%s x%d"), *FAethervaleVendorWindowState::ResolveItemName(Entry.ItemId), Entry.Quantity),
					Value >= 0 ? AethervaleVendorUi::GroupThousands(Value) + TEXT("g each") : FString(TEXT("Price set by the vendor")),
					FString(),
					TEXT("Sell"),
					[this]() { return State.CanTrade(); },
					[this, BagSlot, Value]()
					{
						const int32 Count = State.GetSellQuantity(BagSlot);
						return Value >= 0
							? FString::Printf(TEXT("%d for %sg"), Count, *AethervaleVendorUi::GroupThousands(Value * Count))
							: FString::Printf(TEXT("x%d"), Count);
					},
					[this, BagSlot]() { RequestSell(BagSlot); })
			];
			++Rows;
		}
	}
	if (Rows == 0)
	{
		RowList->AddSlot()
		[
			SNew(STextBlock)
			.Text(FText::FromString(State.GetTab() == EAethervaleVendorTab::Buy ? TEXT("This vendor has nothing for sale.") : TEXT("Your bags are empty.")))
			.Font(FAethervaleUITheme::MakeFont(9))
			.ColorAndOpacity(FSlateColor(FAethervaleUITheme::TextMuted()))
		];
	}
}

void SAethervaleVendorWidget::Open(const FAethervaleVendorCatalogData& Catalog, const FAethervaleInventoryData& Inventory)
{
	State.Open(Catalog, Inventory);
	RebuildRows();
	SetVisibility(EVisibility::Visible);
}

void SAethervaleVendorWidget::Close()
{
	State.Close();
	SetVisibility(EVisibility::Collapsed);
}

void SAethervaleVendorWidget::SelectTab(EAethervaleVendorTab Tab)
{
	State.SetTab(Tab);
	RebuildRows();
	if (RowList.IsValid())
	{
		RowList->ScrollToStart();
	}
}

void SAethervaleVendorWidget::SetQuantity(int32 Quantity)
{
	State.SetQuantity(Quantity);
}

bool SAethervaleVendorWidget::RequestBuy(const FString& ItemId)
{
	if (!State.BeginBuy(ItemId))
	{
		return false;
	}
	OnBuy.ExecuteIfBound(State.GetNpcEntityId(), ItemId, State.GetQuantity());
	return true;
}

bool SAethervaleVendorWidget::RequestSell(int32 BagSlot, int32 QuantityOverride)
{
	const int32 Count = QuantityOverride > 0 ? FAethervaleVendorWindowState::ClampQuantity(QuantityOverride) : State.GetSellQuantity(BagSlot);
	if (!State.BeginSell(BagSlot))
	{
		return false;
	}
	OnSell.ExecuteIfBound(State.GetNpcEntityId(), BagSlot, Count);
	return true;
}

void SAethervaleVendorWidget::ApplyInventory(const FAethervaleInventoryData& Inventory)
{
	State.ApplyInventory(Inventory);
	if (State.IsOpen())
	{
		RebuildRows();
	}
}

bool SAethervaleVendorWidget::ApplyEconomyResult(const FString& RequestId, const FString& ResultStatus)
{
	if (!State.ApplyEconomyResult(RequestId, ResultStatus))
	{
		return false;
	}
	RebuildRows();
	return true;
}

bool SAethervaleVendorWidget::ApplyError(const FString& Code, int32 RestockSeconds)
{
	return State.ApplyError(Code, RestockSeconds);
}

void SAethervaleVendorWidget::FailSend()
{
	State.FailSend();
}

void SAethervaleVendorWidget::AdvanceTime(float DeltaSeconds)
{
	if (State.Tick(DeltaSeconds))
	{
		RebuildRows();
	}
}

FReply SAethervaleVendorWidget::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	return FReply::Handled();
}
