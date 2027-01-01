#if WITH_DEV_AUTOMATION_TESTS

#include "AethervaleClientTypes.h"
#include "AethervaleNetSubsystem.h"
#include "UI/AethervaleAuctionWidget.h"
#include "UI/AethervaleEconomyInput.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "ProtocolV5.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"

#include <optional>

namespace AethervaleAuctionTestUtil
{
	FAethervaleAuctionListing MakeListing(int64 Id, bool bHasBid, int32 CurrentBid, bool bHasBuyout, int32 Buyout)
	{
		FAethervaleAuctionListing Row;
		Row.AuctionId = Id;
		Row.ItemId = TEXT("wolf_pelt");
		Row.Quantity = 5;
		Row.StartBid = 100;
		Row.bHasBid = bHasBid;
		Row.CurrentBid = CurrentBid;
		Row.bHasBuyout = bHasBuyout;
		Row.Buyout = Buyout;
		Row.Version = 3;
		Row.Status = TEXT("active");
		return Row;
	}

	FAethervaleInventoryData MakeInventory(int32 Gold, const FString& ItemId, int32 Quantity)
	{
		FAethervaleInventoryData Inv;
		Inv.Gold = Gold;
		FAethervaleBagSlot Slot;
		Slot.Slot = 0;
		Slot.ItemId = ItemId;
		Slot.Quantity = Quantity;
		Inv.Bag.Add(Slot);
		return Inv;
	}
	FString FromUtf8(const std::string& Value)
	{
		return FString(UTF8_TO_TCHAR(Value.c_str()));
	}

	UAethervaleNetSubsystem* MakeLoggedInNet()
	{
		UGameInstance* GI = NewObject<UGameInstance>(GetTransientPackage());
		UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(GI);
		if (Net)
		{
			Net->ProcessServerPayload(
				TEXT("{\"type\":\"LoginOk\",\"character_id\":7,\"entity_id\":101,\"zone_id\":3,\"server_tick\":1,\"name\":\"Aldric\",\"class_id\":\"warrior\",\"position\":{\"x\":0,\"y\":0,\"z\":0},\"yaw\":0,\"hp\":100,\"max_hp\":100,\"transfer_epoch\":2}"));
		}
		return Net;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleAuctionCodecAndEpochTest,
	"Aethervale.Economy.Auction.CodecAndEpoch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleAuctionCodecAndEpochTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	TestEqual(TEXT("AuctionSearch JSON"),
		FString(UTF8_TO_TCHAR(aethervale::FProtocolV5::MakeAuctionSearch("wolf", "junk", true, 1, 7).c_str())),
		FString(TEXT("{\"type\":\"AuctionSearch\",\"zone_epoch\":7,\"text\":\"wolf\",\"kind\":\"junk\",\"mine\":true,\"page\":1}")));
	TestEqual(TEXT("AuctionBid JSON"),
		FString(UTF8_TO_TCHAR(aethervale::FProtocolV5::MakeAuctionBid(42, 105, 3, "req-1", 7).c_str())),
		FString(TEXT("{\"type\":\"AuctionBid\",\"zone_epoch\":7,\"auction_id\":42,\"amount\":105,\"expected_version\":3,\"request_id\":\"req-1\"}")));

	UGameInstance* GI = NewObject<UGameInstance>(GetTransientPackage());
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(GI);
	if (!TestNotNull(TEXT("Net subsystem created"), Net))
	{
		return false;
	}
	TestTrue(TEXT("LoginOk parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"LoginOk\",\"character_id\":7,\"entity_id\":101,\"zone_id\":3,\"server_tick\":1,\"name\":\"Aldric\",\"class_id\":\"warrior\",\"position\":{\"x\":0,\"y\":0,\"z\":0},\"yaw\":0,\"hp\":100,\"max_hp\":100,\"transfer_epoch\":2}")));
	TestEqual(TEXT("Epoch is 2"), Net->GetCurrentZoneEpoch(), uint64(2));

	int32 PageCount = 0;
	FAethervaleAuctionPageData LastPage;
	Net->OnAuctionPage.AddLambda([&](const FAethervaleAuctionPageData& D) { ++PageCount; LastPage = D; });
	int32 UpdatedCount = 0;
	FAethervaleAuctionUpdatedData LastUpdated;
	Net->OnAuctionUpdated.AddLambda([&](const FAethervaleAuctionUpdatedData& D) { ++UpdatedCount; LastUpdated = D; });

	TestTrue(TEXT("AuctionPage parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"AuctionPage\",\"zone_epoch\":2,\"page\":1,\"total_count\":21,\"has_more\":false,\"mine\":true,\"auctions\":[{\"auction_id\":42,\"item_id\":\"wolf_pelt\",\"quantity\":5,\"start_bid\":100,\"current_bid\":120,\"buyout\":300,\"version\":4,\"status\":\"active\",\"time_left_s\":3600,\"is_own\":true,\"is_highest_bidder\":true},{\"auction_id\":43,\"item_id\":\"boar_tusk\",\"quantity\":2,\"start_bid\":50,\"current_bid\":null,\"buyout\":null,\"version\":1,\"status\":\"canceled\",\"time_left_s\":0,\"is_own\":false,\"is_highest_bidder\":false}]}")));
	TestEqual(TEXT("AuctionPage delivered"), PageCount, 1);
	TestEqual(TEXT("Page index"), LastPage.Page, 1);
	TestEqual(TEXT("Total count"), LastPage.TotalCount, 21);
	TestFalse(TEXT("has_more"), LastPage.bHasMore);
	TestTrue(TEXT("Mine flag"), LastPage.bMine);
	if (TestEqual(TEXT("Two rows"), LastPage.Auctions.Num(), 2))
	{
		const FAethervaleAuctionListing& A = LastPage.Auctions[0];
		TestEqual(TEXT("auction_id"), A.AuctionId, static_cast<int64>(42));
		TestEqual(TEXT("item_id"), A.ItemId, FString(TEXT("wolf_pelt")));
		TestEqual(TEXT("quantity"), A.Quantity, 5);
		TestEqual(TEXT("start_bid"), A.StartBid, 100);
		TestEqual(TEXT("current bid"), A.CurrentBid, 120);
		TestTrue(TEXT("has bid"), A.bHasBid);
		TestEqual(TEXT("buyout"), A.Buyout, 300);
		TestTrue(TEXT("has buyout"), A.bHasBuyout);
		TestEqual(TEXT("version"), A.Version, static_cast<int64>(4));
		TestEqual(TEXT("status"), A.Status, FString(TEXT("active")));
		TestEqual(TEXT("time left"), A.TimeLeftSeconds, static_cast<int64>(3600));
		TestTrue(TEXT("is_own"), A.bIsOwn);
		TestTrue(TEXT("highest bidder"), A.bIsHighestBidder);

		const FAethervaleAuctionListing& B = LastPage.Auctions[1];
		TestFalse(TEXT("null current_bid means no bid"), B.bHasBid);
		TestFalse(TEXT("null buyout means no buyout"), B.bHasBuyout);
		TestEqual(TEXT("canceled status"), B.Status, FString(TEXT("canceled")));
		TestEqual(TEXT("zero time_left_s"), B.TimeLeftSeconds, static_cast<int64>(0));
		// The per-recipient flags are authoritative even on a My Auctions page.
		TestFalse(TEXT("is_own comes from the row"), B.bIsOwn);
		TestFalse(TEXT("not highest bidder"), B.bIsHighestBidder);
	}

	TestTrue(TEXT("Stale AuctionPage handled"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"AuctionPage\",\"zone_epoch\":1,\"page\":1,\"total_count\":21,\"has_more\":false,\"mine\":true,\"auctions\":[]}")));
	TestEqual(TEXT("Stale AuctionPage dropped"), PageCount, 1);
	TestTrue(TEXT("AuctionPage without epoch handled"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"AuctionPage\",\"page\":0,\"total_count\":0,\"has_more\":false,\"mine\":false,\"auctions\":[]}")));
	TestEqual(TEXT("AuctionPage without epoch dropped"), PageCount, 1);

	TestTrue(TEXT("AuctionUpdated parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"AuctionUpdated\",\"zone_epoch\":2,\"auction\":{\"auction_id\":42,\"item_id\":\"wolf_pelt\",\"quantity\":5,\"start_bid\":100,\"current_bid\":150,\"buyout\":300,\"version\":5,\"status\":\"active\",\"time_left_s\":120,\"is_own\":false,\"is_highest_bidder\":true}}")));
	TestEqual(TEXT("AuctionUpdated delivered"), UpdatedCount, 1);
	TestEqual(TEXT("Updated id"), LastUpdated.Auction.AuctionId, static_cast<int64>(42));
	TestEqual(TEXT("Updated item"), LastUpdated.Auction.ItemId, FString(TEXT("wolf_pelt")));
	TestEqual(TEXT("Updated quantity"), LastUpdated.Auction.Quantity, 5);
	TestEqual(TEXT("Updated starting bid"), LastUpdated.Auction.StartBid, 100);
	TestEqual(TEXT("Updated bid"), LastUpdated.Auction.CurrentBid, 150);
	TestEqual(TEXT("Updated buyout"), LastUpdated.Auction.Buyout, 300);
	TestEqual(TEXT("Updated version"), LastUpdated.Auction.Version, static_cast<int64>(5));
	TestEqual(TEXT("Updated status"), LastUpdated.Auction.Status, FString(TEXT("active")));
	TestEqual(TEXT("Updated time left"), LastUpdated.Auction.TimeLeftSeconds, static_cast<int64>(120));
	TestFalse(TEXT("Updated is_own"), LastUpdated.Auction.bIsOwn);
	TestTrue(TEXT("Updated is_highest_bidder"), LastUpdated.Auction.bIsHighestBidder);

	TestTrue(TEXT("Nested AuctionUpdated parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"AuctionUpdated\",\"zone_epoch\":2,\"auction\":{\"auction_id\":43,\"item_id\":\"wolf_pelt\",\"quantity\":5,\"start_bid\":100,\"current_bid\":120,\"buyout\":300,\"version\":2,\"status\":\"sold\",\"time_left_s\":0,\"is_own\":false,\"is_highest_bidder\":false}}")));
	TestEqual(TEXT("Nested AuctionUpdated delivered"), UpdatedCount, 2);
	TestEqual(TEXT("Nested id"), LastUpdated.Auction.AuctionId, static_cast<int64>(43));
	TestEqual(TEXT("Nested status"), LastUpdated.Auction.Status, FString(TEXT("sold")));

	// There is no flat form of AuctionUpdated.
	(void)Net->ProcessServerPayload(
		TEXT("{\"type\":\"AuctionUpdated\",\"zone_epoch\":2,\"auction_id\":42,\"item_id\":\"wolf_pelt\",\"quantity\":5,\"start_bid\":100,\"current_bid\":120,\"buyout\":300,\"version\":6,\"status\":\"active\",\"time_left_s\":3600,\"is_own\":false,\"is_highest_bidder\":false}"));
	TestEqual(TEXT("Dropped flat AuctionUpdated"), UpdatedCount, 2);
	(void)Net->ProcessServerPayload(
		TEXT("{\"type\":\"AuctionUpdated\",\"zone_epoch\":2,\"auction\":null}"));
	TestEqual(TEXT("Dropped null AuctionUpdated"), UpdatedCount, 2);
	(void)Net->ProcessServerPayload(
		TEXT("{\"type\":\"AuctionUpdated\",\"zone_epoch\":1,\"auction\":{\"auction_id\":42,\"item_id\":\"wolf_pelt\",\"quantity\":5,\"start_bid\":100,\"current_bid\":120,\"buyout\":300,\"version\":7,\"status\":\"active\",\"time_left_s\":3600,\"is_own\":false,\"is_highest_bidder\":false}}"));
	TestEqual(TEXT("Dropped stale AuctionUpdated"), UpdatedCount, 2);

	// Every specified status is decoded as sent, including "canceled" (one L).
	for (const TCHAR* StatusValue : { TEXT("active"), TEXT("sold"), TEXT("expired"), TEXT("canceled") })
	{
		FString Payload =
			TEXT("{\"type\":\"AuctionUpdated\",\"zone_epoch\":2,\"auction\":{\"auction_id\":42,\"item_id\":\"wolf_pelt\",\"quantity\":5,\"start_bid\":100,\"current_bid\":120,\"buyout\":300,\"version\":4,\"status\":\"__STATUS__\",\"time_left_s\":3600,\"is_own\":false,\"is_highest_bidder\":false}}");
		Payload = Payload.Replace(TEXT("__STATUS__"), StatusValue, ESearchCase::CaseSensitive);
		TestTrue(TEXT("Status update parses"), Net->ProcessServerPayload(Payload));
		TestTrue(TEXT("Status decoded exactly"), LastUpdated.Auction.Status.Equals(StatusValue, ESearchCase::CaseSensitive));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleAuctionRequestEncodingTest,
	"Aethervale.Economy.Auction.RequestEncoding",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleAuctionRequestEncodingTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using P = aethervale::FProtocolV5;

	auto Decode = [&](const std::string& Encoded) -> TSharedPtr<FJsonObject>
	{
		TSharedPtr<FJsonObject> Obj;
		const FString Text = AethervaleAuctionTestUtil::FromUtf8(Encoded);
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		if (!FJsonSerializer::Deserialize(Reader, Obj))
		{
			AddError(FString::Printf(TEXT("Could not decode %s"), *Text));
			return nullptr;
		}
		return Obj;
	};
	auto Check = [&](const std::string& Encoded, const FString& Expected)
	{
		TestEqual(TEXT("Encoded auction request"), AethervaleAuctionTestUtil::FromUtf8(Encoded), Expected);
	};

	Check(P::MakeAuctionSearch("wolf", "equipment", false, 0, 7),
		TEXT("{\"type\":\"AuctionSearch\",\"zone_epoch\":7,\"text\":\"wolf\",\"kind\":\"equipment\",\"mine\":false,\"page\":0}"));
	Check(P::MakeAuctionSearch("wolf", "consumable", false, 0, 7),
		TEXT("{\"type\":\"AuctionSearch\",\"zone_epoch\":7,\"text\":\"wolf\",\"kind\":\"consumable\",\"mine\":false,\"page\":0}"));
	Check(P::MakeAuctionSearch("wolf", "junk", false, 0, 7),
		TEXT("{\"type\":\"AuctionSearch\",\"zone_epoch\":7,\"text\":\"wolf\",\"kind\":\"junk\",\"mine\":false,\"page\":0}"));
	Check(P::MakeAuctionSearch("wolf", "", true, 3, 7),
		TEXT("{\"type\":\"AuctionSearch\",\"zone_epoch\":7,\"text\":\"wolf\",\"mine\":true,\"page\":3}"));
	Check(P::MakeAuctionCreate("wolf_pelt", 5, 100, std::optional<uint32_t>(250), 24, "req-c1", 7),
		TEXT("{\"type\":\"AuctionCreate\",\"zone_epoch\":7,\"item_id\":\"wolf_pelt\",\"quantity\":5,\"start_bid\":100,\"buyout\":250,\"duration_hours\":24,\"request_id\":\"req-c1\"}"));
	Check(P::MakeAuctionCreate("wolf_pelt", 5, 100, std::nullopt, 48, "req-c2", 7),
		TEXT("{\"type\":\"AuctionCreate\",\"zone_epoch\":7,\"item_id\":\"wolf_pelt\",\"quantity\":5,\"start_bid\":100,\"duration_hours\":48,\"request_id\":\"req-c2\"}"));
	Check(P::MakeAuctionBid(42, 300, 4, "req-b", 7),
		TEXT("{\"type\":\"AuctionBid\",\"zone_epoch\":7,\"auction_id\":42,\"amount\":300,\"expected_version\":4,\"request_id\":\"req-b\"}"));
	Check(P::MakeAuctionBuyout(42, 4, "req-o", 7),
		TEXT("{\"type\":\"AuctionBuyout\",\"zone_epoch\":7,\"auction_id\":42,\"expected_version\":4,\"request_id\":\"req-o\"}"));
	Check(P::MakeAuctionCancel(42, 4, "req-x", 7),
		TEXT("{\"type\":\"AuctionCancel\",\"zone_epoch\":7,\"auction_id\":42,\"expected_version\":4,\"request_id\":\"req-x\"}"));

	const TSharedPtr<FJsonObject> All = Decode(P::MakeAuctionSearch("wolf", "", false, 0, 7));
	if (TestTrue(TEXT("All search decodes"), All.IsValid()))
	{
		const TSharedPtr<FJsonValue> Kind = All->TryGetField(TEXT("kind"));
		TestFalse(TEXT("All omits kind"), Kind.IsValid());
		double Epoch = 0.0;
		double PageIndex = -1.0;
		TestTrue(TEXT("zone_epoch decoded"), All->TryGetNumberField(TEXT("zone_epoch"), Epoch));
		TestEqual(TEXT("zone_epoch"), Epoch, 7.0);
		TestTrue(TEXT("page decoded"), All->TryGetNumberField(TEXT("page"), PageIndex));
		TestEqual(TEXT("page"), PageIndex, 0.0);
	}
	const TSharedPtr<FJsonObject> NoBuyout = Decode(P::MakeAuctionCreate("wolf_pelt", 5, 100, std::nullopt, 12, "req-c3", 7));
	if (TestTrue(TEXT("Create without buyout decodes"), NoBuyout.IsValid()))
	{
		const TSharedPtr<FJsonValue> Buyout = NoBuyout->TryGetField(TEXT("buyout"));
		TestFalse(TEXT("No buyout omits buyout"), Buyout.IsValid());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleAuctionValidationTest,
	"Aethervale.Economy.Auction.Validation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleAuctionValidationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using State = FAethervaleAuctionWindowState;
	using AethervaleAuctionTestUtil::MakeListing;
	using AethervaleAuctionTestUtil::MakeInventory;

	// Deposit: max(1, ceil(quantity * max(sell_value, 1) * rate / 100)); wolf_pelt sell_value 4.
	TestEqual(TEXT("Deposit 12h: ceil(5*4*5/100)=1"), State::ComputeDeposit(TEXT("wolf_pelt"), 5, 12), static_cast<int64>(1));
	TestEqual(TEXT("Deposit 24h: ceil(20*4*10/100)=8"), State::ComputeDeposit(TEXT("wolf_pelt"), 20, 24), static_cast<int64>(8));
	TestEqual(TEXT("Deposit 48h: ceil(7*4*15/100)=5"), State::ComputeDeposit(TEXT("wolf_pelt"), 7, 48), static_cast<int64>(5));
	TestEqual(TEXT("Deposit minimum 1"), State::ComputeDeposit(TEXT("wolf_pelt"), 1, 12), static_cast<int64>(1));
	TestEqual(TEXT("Deposit bad duration"), State::ComputeDeposit(TEXT("wolf_pelt"), 1, 36), static_cast<int64>(-1));
	TestEqual(TEXT("Deposit bad quantity"), State::ComputeDeposit(TEXT("wolf_pelt"), 201, 12), static_cast<int64>(-1));

	// Minimum bids.
	const FAethervaleAuctionListing NoBid = MakeListing(1, false, 0, false, 0);
	TestEqual(TEXT("First bid >= starting bid"), State::MinimumBid(NoBid), static_cast<int64>(100));
	TestEqual(TEXT("Increment floor(100*5/100)=5"), State::MinimumBid(MakeListing(1, true, 100, false, 0)), static_cast<int64>(105));
	TestEqual(TEXT("Increment minimum 1"), State::MinimumBid(MakeListing(1, true, 10, false, 0)), static_cast<int64>(11));
	TestEqual(TEXT("Increment floor(250*5/100)=12"), State::MinimumBid(MakeListing(1, true, 250, false, 0)), static_cast<int64>(262));

	// Whole-number parsing with visible errors.
	int64 Value = 0;
	FString Err;
	TestTrue(TEXT("Parse 1234"), State::ParseWholeNumber(TEXT(" 1234 "), 9999999, Value, Err));
	TestEqual(TEXT("Parsed value"), Value, static_cast<int64>(1234));
	TestFalse(TEXT("Reject letters"), State::ParseWholeNumber(TEXT("12a"), 9999999, Value, Err));
	TestFalse(TEXT("Reject negative"), State::ParseWholeNumber(TEXT("-5"), 9999999, Value, Err));
	TestFalse(TEXT("Reject decimal"), State::ParseWholeNumber(TEXT("1.5"), 9999999, Value, Err));
	TestFalse(TEXT("Reject empty"), State::ParseWholeNumber(TEXT(""), 9999999, Value, Err));
	TestFalse(TEXT("Reject above cap"), State::ParseWholeNumber(TEXT("10000000"), 9999999, Value, Err));
	TestFalse(TEXT("Reject huge"), State::ParseWholeNumber(TEXT("99999999999999999999"), 9999999, Value, Err));
	TestFalse(TEXT("Parse error is visible"), Err.IsEmpty());

	// Search text: 60 characters counted as Unicode scalar values.
	State S;
	S.OpenAtAuctioneer(State::AuctioneerEntityId, TEXT("Aldous Goldquill"), MakeInventory(1000, TEXT("wolf_pelt"), 10));
	TestTrue(TEXT("Opens for the Auctioneer"), S.IsOpen());
	FString Sixty;
	for (int32 i = 0; i < 60; ++i) { Sixty.AppendChar(static_cast<TCHAR>(0xD83D)); Sixty.AppendChar(static_cast<TCHAR>(0xDCE6)); }
	TestTrue(TEXT("60 emoji accepted"), S.SetSearchText(Sixty, Err));
	TestTrue(TEXT("61 emoji rejected"), !S.SetSearchText(Sixty + TEXT("x"), Err));
	TestTrue(TEXT("Control character rejected"), !S.SetSearchText(FString(TEXT("a\tb")), Err));
	TestTrue(TEXT("Trimmed search"), S.SetSearchText(TEXT("  pelt "), Err) && S.GetSearchText() == TEXT("pelt"));

	State Other;
	Other.OpenAtAuctioneer(1000200, TEXT("Vendor"), MakeInventory(0, TEXT("wolf_pelt"), 1));
	TestFalse(TEXT("Only the Auctioneer opens the Auction House"), Other.IsOpen());
	TestTrue(TEXT("Auctioneer id"), State::IsAuctioneer(1000207));
	TestFalse(TEXT("Vendor is not the Auctioneer"), State::IsAuctioneer(1000200));

	// Create validation.
	TestTrue(TEXT("No item fails"), !S.ValidateCreate(Err));
	TestTrue(TEXT("Select item"), S.SelectSellItem(TEXT("wolf_pelt"), Err));
	S.SetSellQuantityText(TEXT("5"));
	S.SetSellStartBidText(TEXT("100"));
	S.SetSellBuyoutText(TEXT(""));
	S.SetSellDurationHours(24);
	TestTrue(TEXT("Valid listing"), S.ValidateCreate(Err));
	TestEqual(TEXT("Deposit shown"), S.GetSellDeposit(), static_cast<int64>(2));
	S.SetSellBuyoutText(TEXT("99"));
	TestTrue(TEXT("Buyout below starting bid fails"), !S.ValidateCreate(Err));
	S.SetSellBuyoutText(TEXT("100"));
	TestTrue(TEXT("Buyout equal to starting bid ok"), S.ValidateCreate(Err));
	S.SetSellBuyoutText(TEXT("abc"));
	TestTrue(TEXT("Bad buyout text fails"), !S.ValidateCreate(Err));
	S.SetSellBuyoutText(TEXT(""));
	S.SetSellQuantityText(TEXT("11"));
	TestTrue(TEXT("More than owned fails"), !S.ValidateCreate(Err));
	S.SetSellQuantityText(TEXT("201"));
	TestTrue(TEXT("Quantity above 200 fails"), !S.ValidateCreate(Err));
	S.SetSellQuantityText(TEXT("5"));
	S.SetSellStartBidText(TEXT("0"));
	TestTrue(TEXT("Starting bid 0 fails"), !S.ValidateCreate(Err));
	S.SetSellStartBidText(TEXT("10000000"));
	TestTrue(TEXT("Starting bid above cap fails"), !S.ValidateCreate(Err));
	S.SetSellStartBidText(TEXT("100"));
	S.SetSellDurationHours(36);
	TestTrue(TEXT("Bad duration fails"), !S.ValidateCreate(Err));
	S.SetSellDurationHours(24);
	S.ApplyInventory(MakeInventory(1, TEXT("wolf_pelt"), 10));
	TestTrue(TEXT("Deposit above gold fails"), !S.ValidateCreate(Err));
	S.ApplyInventory(MakeInventory(1000, TEXT("wolf_pelt"), 10));
	TestTrue(TEXT("Valid again"), S.ValidateCreate(Err));

	// Bid validation.
	FAethervaleAuctionPageData Page;
	FAethervaleAuctionListing Open = MakeListing(42, true, 100, true, 300);
	FAethervaleAuctionListing Own = MakeListing(43, false, 0, false, 0);
	Own.bIsOwn = true;
	FAethervaleAuctionListing OwnBid = MakeListing(44, true, 100, false, 0);
	OwnBid.bIsOwn = true;
	FAethervaleAuctionListing Leading = MakeListing(45, true, 100, true, 300);
	Leading.bIsHighestBidder = true;
	Page.Auctions = { Open, Own, OwnBid, Leading };
	S.ApplyAuctionPage(Page);

	TestTrue(TEXT("Select 42"), S.SelectListing(42));
	TestTrue(TEXT("Can bid"), S.CanBidOnSelected());
	TestTrue(TEXT("Can buyout"), S.CanBuyoutSelected());
	TestFalse(TEXT("Cannot cancel someone else's auction"), S.CanCancelSelected());
	TestTrue(TEXT("Bid below minimum fails"), !S.ValidateBid(104, Err));
	TestTrue(TEXT("Minimum bid ok"), S.ValidateBid(105, Err));
	TestTrue(TEXT("Bid equal to buyout ok"), S.ValidateBid(300, Err));
	TestTrue(TEXT("Bid above buyout fails"), !S.ValidateBid(301, Err));

	TestTrue(TEXT("Select own"), S.SelectListing(43));
	TestFalse(TEXT("Cannot bid on own"), S.CanBidOnSelected());
	TestTrue(TEXT("Own bid rejected"), !S.ValidateBid(100, Err));
	TestTrue(TEXT("Can cancel own auction without bids"), S.CanCancelSelected());

	TestTrue(TEXT("Select own with bids"), S.SelectListing(44));
	TestFalse(TEXT("Cannot cancel own auction with bids"), S.CanCancelSelected());

	TestTrue(TEXT("Select leading"), S.SelectListing(45));
	TestFalse(TEXT("Highest bidder cannot raise own bid"), S.CanBidOnSelected());
	TestTrue(TEXT("Highest bidder may buy out"), S.CanBuyoutSelected());

	// Results and errors.
	TestTrue(TEXT("Begin bid"), S.BeginMutation(EAethervaleAuctionPendingAction::Bid, TEXT("req-bid")));
	TestFalse(TEXT("Unrelated result ignored"), S.ApplyEconomyResult(TEXT("other"), TEXT("ok")));
	TestTrue(TEXT("Matching result"), S.ApplyEconomyResult(TEXT("req-bid"), TEXT("ok")));
	TestFalse(TEXT("No longer in flight"), S.IsInFlight());
	TestTrue(TEXT("Refresh after result"), S.ConsumeRefreshNeeded());

	TestTrue(TEXT("Begin again"), S.BeginMutation(EAethervaleAuctionPendingAction::Bid, TEXT("req-bid2")));
	TestTrue(TEXT("bid_too_low handled"), S.ApplyError(TEXT("bid_too_low"), TEXT("req-bid2")));
	TestTrue(TEXT("Error status shown"), S.IsStatusError());
	TestEqual(TEXT("Error text"), S.GetStatus(), State::ReasonToMessage(TEXT("bid_too_low")));
	TestTrue(TEXT("Refresh after stale bid"), S.ConsumeRefreshNeeded());

	TestTrue(TEXT("Search error without id shown"), S.ApplyError(TEXT("out_of_range"), FString()));
	TestEqual(TEXT("auction_limit text"), State::ReasonToMessage(TEXT("auction_limit")), FString(TEXT("You already have 10 active auctions.")));

	// AuctionSearch has no request_id; its rate_limited error is still shown.
	TestTrue(TEXT("Search rate limit shown"), S.ApplyError(TEXT("rate_limited"), FString()));
	TestEqual(TEXT("Rate limit text"), S.GetStatus(), State::ReasonToMessage(TEXT("rate_limited")));

	// AuctionUpdated replaces the row with the flags the server computed for this player.
	FAethervaleAuctionUpdatedData Upd;
	Upd.Auction = MakeListing(43, false, 0, true, 300);
	Upd.Auction.Version = 2;
	Upd.Auction.bIsOwn = true;
	S.ApplyAuctionUpdated(Upd);
	TestTrue(TEXT("Select 43 again"), S.SelectListing(43));
	const FAethervaleAuctionListing* OwnRow = S.GetSelectedListing();
	if (TestNotNull(TEXT("Own row still present"), OwnRow))
	{
		TestTrue(TEXT("Ownership from server"), OwnRow->bIsOwn);
	}

	Upd.Auction.bIsOwn = false;
	Upd.Auction.bIsHighestBidder = true;
	Upd.Auction.Version = 3;
	S.ApplyAuctionUpdated(Upd);
	OwnRow = S.GetSelectedListing();
	if (TestNotNull(TEXT("Updated row still present"), OwnRow))
	{
		TestFalse(TEXT("Update uses the received is_own"), OwnRow->bIsOwn);
		TestTrue(TEXT("Update uses the received is_highest_bidder"), OwnRow->bIsHighestBidder);
	}
	TestTrue(TEXT("Highest bidder may buy out after update"), S.CanBuyoutSelected());

	Upd.Auction.Status = TEXT("canceled");
	S.ApplyAuctionUpdated(Upd);
	TestFalse(TEXT("Canceled auction cannot be bought"), S.CanBuyoutSelected());
	TestFalse(TEXT("Canceled auction cannot be bid on"), S.CanBidOnSelected());

	S.Close();
	TestFalse(TEXT("Closed"), S.IsOpen());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleAuctionTimeLeftCountdownTest,
	"Aethervale.Economy.Auction.TimeLeftCountdown",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleAuctionTimeLeftCountdownTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using State = FAethervaleAuctionWindowState;

	UAethervaleNetSubsystem* Net = AethervaleAuctionTestUtil::MakeLoggedInNet();
	if (!TestNotNull(TEXT("Net subsystem created"), Net))
	{
		return false;
	}
	State S;
	S.OpenAtAuctioneer(State::AuctioneerEntityId, TEXT("Aldous Goldquill"), AethervaleAuctionTestUtil::MakeInventory(1000, TEXT("wolf_pelt"), 10));
	Net->OnAuctionPage.AddLambda([&](const FAethervaleAuctionPageData& D) { S.ApplyAuctionPage(D); });
	Net->OnAuctionUpdated.AddLambda([&](const FAethervaleAuctionUpdatedData& D) { S.ApplyAuctionUpdated(D); });

	const double BeforePage = FPlatformTime::Seconds();
	TestTrue(TEXT("Countdown page parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"AuctionPage\",\"zone_epoch\":2,\"page\":1,\"total_count\":21,\"has_more\":false,\"mine\":false,\"auctions\":[{\"auction_id\":50,\"item_id\":\"wolf_pelt\",\"quantity\":5,\"start_bid\":100,\"current_bid\":120,\"buyout\":300,\"version\":4,\"status\":\"active\",\"time_left_s\":100,\"is_own\":false,\"is_highest_bidder\":false},{\"auction_id\":51,\"item_id\":\"wolf_pelt\",\"quantity\":5,\"start_bid\":100,\"current_bid\":null,\"buyout\":300,\"version\":4,\"status\":\"active\",\"time_left_s\":5,\"is_own\":false,\"is_highest_bidder\":false},{\"auction_id\":52,\"item_id\":\"wolf_pelt\",\"quantity\":5,\"start_bid\":100,\"current_bid\":null,\"buyout\":300,\"version\":4,\"status\":\"active\",\"time_left_s\":20,\"is_own\":false,\"is_highest_bidder\":false,\"expires_at\":1},{\"auction_id\":53,\"item_id\":\"wolf_pelt\",\"quantity\":5,\"start_bid\":100,\"current_bid\":null,\"buyout\":300,\"version\":4,\"status\":\"active\",\"is_own\":false,\"is_highest_bidder\":false,\"expires_at\":4102444800}]}")));	const double AfterPage = FPlatformTime::Seconds();
	const double AfterPage = FPlatformTime::Seconds();
	if (!TestEqual(TEXT("Countdown rows"), S.GetListings().Num(), 4))
	{
		return false;
	}
	const FAethervaleAuctionListing First = S.GetListings()[0];
	const FAethervaleAuctionListing Second = S.GetListings()[1];
	const FAethervaleAuctionListing Legacy = S.GetListings()[2];
	const FAethervaleAuctionListing Missing = S.GetListings()[3];
	TestTrue(TEXT("Receipt uses the monotonic clock"), First.ReceivedAtSeconds >= BeforePage && First.ReceivedAtSeconds <= AfterPage);

	const double T0 = First.ReceivedAtSeconds;
	TestEqual(TEXT("Full time at receipt"), State::TimeLeftSeconds(First, T0), static_cast<int64>(100));
	TestEqual(TEXT("Fractional second"), State::TimeLeftSeconds(First, T0 + 0.5), static_cast<int64>(100));
	TestEqual(TEXT("After one second"), State::TimeLeftSeconds(First, T0 + 1.0), static_cast<int64>(99));
	TestEqual(TEXT("After 30 seconds"), State::TimeLeftSeconds(First, T0 + 30.0), static_cast<int64>(70));
	TestEqual(TEXT("At expiry"), State::TimeLeftSeconds(First, T0 + 100.0), static_cast<int64>(0));
	TestEqual(TEXT("Never negative"), State::TimeLeftSeconds(First, T0 + 5000.0), static_cast<int64>(0));
	TestEqual(TEXT("Earlier monotonic time does not add time"), State::TimeLeftSeconds(First, T0 - 5.0), static_cast<int64>(100));
	TestEqual(TEXT("Each row has its own countdown"), State::TimeLeftSeconds(Second, Second.ReceivedAtSeconds + 2.0), static_cast<int64>(3));
	TestEqual(TEXT("Second row ends"), State::FormatTimeLeft(State::TimeLeftSeconds(Second, Second.ReceivedAtSeconds + 5.0)), FString(TEXT("Ended")));

	// expires_at is not part of the auction wire format and does not affect the countdown.
	TestEqual(TEXT("Legacy expires_at ignored"), State::TimeLeftSeconds(Legacy, Legacy.ReceivedAtSeconds + 4.0), static_cast<int64>(16));
	TestEqual(TEXT("Missing time_left_s"), Missing.TimeLeftSeconds, static_cast<int64>(-1));
	TestEqual(TEXT("No expires_at fallback"), State::TimeLeftSeconds(Missing, Missing.ReceivedAtSeconds), static_cast<int64>(0));

	TestTrue(TEXT("Select countdown row"), S.SelectListing(50));
	const double BeforeUpdate = FPlatformTime::Seconds();
	TestTrue(TEXT("Countdown update parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"AuctionUpdated\",\"zone_epoch\":2,\"auction\":{\"auction_id\":50,\"item_id\":\"wolf_pelt\",\"quantity\":5,\"start_bid\":100,\"current_bid\":120,\"buyout\":300,\"version\":5,\"status\":\"active\",\"time_left_s\":40,\"is_own\":false,\"is_highest_bidder\":false}}")));
	const double AfterUpdate = FPlatformTime::Seconds();
	const FAethervaleAuctionListing* Updated = S.GetSelectedListing();
	if (TestNotNull(TEXT("Updated countdown row"), Updated))
	{
		TestTrue(TEXT("Update records a new receipt time"), Updated->ReceivedAtSeconds >= BeforeUpdate && Updated->ReceivedAtSeconds <= AfterUpdate);
		TestEqual(TEXT("Update starts from its own time_left_s"), State::TimeLeftSeconds(*Updated, Updated->ReceivedAtSeconds), static_cast<int64>(40));
		TestEqual(TEXT("Update counts down"), State::TimeLeftSeconds(*Updated, Updated->ReceivedAtSeconds + 10.0), static_cast<int64>(30));
		TestEqual(TEXT("Update ends at zero"), State::TimeLeftSeconds(*Updated, Updated->ReceivedAtSeconds + 40.0), static_cast<int64>(0));
	}
	TestEqual(TEXT("Formatted time"), State::FormatTimeLeft(3720), FString(TEXT("1h 02m")));

	Net->OnAuctionPage.Clear();
	Net->OnAuctionUpdated.Clear();
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
