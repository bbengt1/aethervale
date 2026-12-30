#include "UI/AethervaleVendorWidget.h"

#include "AethervaleNetSubsystem.h"
#include "AethervaleSlateWidgets.h"
#include "Engine/GameInstance.h"
#include "Misc/AutomationTest.h"
#include "UObject/Package.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AethervaleVendorTest
{
	FAethervaleVendorCatalogData MakeCatalog()
	{
		FAethervaleVendorCatalogData Catalog;
		Catalog.NpcEntityId = 1000200;
		Catalog.NpcName = TEXT("Garrick Ironhand");
		FAethervaleVendorItem Basic;
		Basic.ItemId = TEXT("iron_broadsword");
		Basic.BuyPrice = 30;
		Basic.SellPrice = 12;
		Catalog.Items.Add(Basic);
		FAethervaleVendorItem Limited;
		Limited.ItemId = TEXT("test_limited_blade");
		Limited.BuyPrice = 208;
		Limited.SellPrice = 52;
		Limited.bLimitedStock = true;
		Limited.StockRemaining = 3;
		Catalog.Items.Add(Limited);
		FAethervaleVendorItem Gone = Limited;
		Gone.ItemId = TEXT("test_gone_blade");
		Gone.StockRemaining = 0;
		Gone.RestockSeconds = 90;
		Catalog.Items.Add(Gone);
		return Catalog;
	}

	FAethervaleInventoryData MakeInventory(int32 Gold, int32 Potions)
	{
		FAethervaleInventoryData Inv;
		Inv.Gold = Gold;
		FAethervaleBagSlot Entry;
		Entry.Slot = 2;
		Entry.ItemId = TEXT("minor_healing_potion");
		Entry.Quantity = Potions;
		Inv.Bag.Add(Entry);
		return Inv;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleVendorReasonTest, "Aethervale.UI.Vendor.ReasonMessages",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleVendorReasonTest::RunTest(const FString& Parameters)
{
	using VState = FAethervaleVendorWindowState;
	const TPair<FString, FString> Cases[] = {
		{ TEXT("caster_dead"), TEXT("You can't trade while dead.") },
		{ TEXT("invalid_target"), TEXT("You can't trade with that.") },
		{ TEXT("out_of_range"), TEXT("You are too far away.") },
		{ TEXT("bad_message"), TEXT("That quantity isn't allowed.") },
		{ TEXT("unknown_item"), TEXT("That vendor doesn't sell that item.") },
		{ TEXT("insufficient_gold"), TEXT("You don't have enough gold.") },
		{ TEXT("inventory_full"), TEXT("Your bags are full.") },
		{ TEXT("empty_slot"), TEXT("That bag slot is empty.") },
		{ TEXT("gold_cap"), TEXT("You can't carry any more gold.") },
		{ TEXT("sold_out"), TEXT("Sold out, restocks in 9 min.") },
	};
	for (const TPair<FString, FString>& Case : Cases)
	{
		TestTrue(Case.Key + TEXT(" is known"), VState::IsKnownReason(Case.Key));
		TestEqual(Case.Key, VState::ReasonToMessage(Case.Key, 540), Case.Value);
	}
	TestFalse(TEXT("Unknown code"), VState::IsKnownReason(TEXT("mystery")));
	TestEqual(TEXT("Fallback message"), VState::ReasonToMessage(TEXT("mystery")), FString(TEXT("That trade didn't go through.")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleVendorQuantityTest, "Aethervale.UI.Vendor.QuantityClamp",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleVendorQuantityTest::RunTest(const FString& Parameters)
{
	using VState = FAethervaleVendorWindowState;
	TestEqual(TEXT("Negative clamps to 1"), VState::ClampQuantity(-5), 1);
	TestEqual(TEXT("Zero clamps to 1"), VState::ClampQuantity(0), 1);
	TestEqual(TEXT("In range kept"), VState::ClampQuantity(57), 57);
	TestEqual(TEXT("200 kept"), VState::ClampQuantity(200), 200);
	TestEqual(TEXT("201 clamps to 200"), VState::ClampQuantity(201), 200);

	VState Window;
	Window.Open(AethervaleVendorTest::MakeCatalog(), AethervaleVendorTest::MakeInventory(100, 5));
	TestEqual(TEXT("Starts at 1"), Window.GetQuantity(), 1);
	Window.AdjustQuantity(-10);
	TestEqual(TEXT("Step down stops at 1"), Window.GetQuantity(), 1);
	Window.AdjustQuantity(MAX_int32);
	TestEqual(TEXT("Step up stops at 200"), Window.GetQuantity(), 200);
	Window.SetQuantity(1000);
	TestEqual(TEXT("Set clamps"), Window.GetQuantity(), 200);
	TestEqual(TEXT("Sale limited to the slot"), Window.GetSellQuantity(2), 5);
	TestEqual(TEXT("Sell value comes from the item catalog"), Window.GetSellValue(TEXT("minor_healing_potion")), 3);
	TestEqual(TEXT("Unknown item falls back to vendor sell_price"), Window.GetSellValue(TEXT("test_limited_blade")), 52);
	TestEqual(TEXT("Unknown item without a price"), Window.GetSellValue(TEXT("test_nothing")), static_cast<int32>(INDEX_NONE));
	TestEqual(TEXT("Gold grouped"), VState::FormatGold(12345), FString(TEXT("12,345g")));
	TestEqual(TEXT("Gold capped"), VState::FormatGold(50000000), FString(TEXT("9,999,999g")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleVendorLockTest, "Aethervale.UI.Vendor.InFlightLock",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleVendorLockTest::RunTest(const FString& Parameters)
{
	int32 Sent = 0;
	int32 LastQuantity = 0;
	TSharedRef<SAethervaleVendorWidget> Window = SNew(SAethervaleVendorWidget)
		.OnBuy_Lambda([&Sent, &LastQuantity](int64, const FString&, int32 Quantity) { ++Sent; LastQuantity = Quantity; })
		.OnSell_Lambda([&Sent, &LastQuantity](int64, int32, int32 Quantity) { ++Sent; LastQuantity = Quantity; });

	TestFalse(TEXT("Closed window sends nothing"), Window->RequestBuy(TEXT("iron_broadsword")));
	Window->Open(AethervaleVendorTest::MakeCatalog(), AethervaleVendorTest::MakeInventory(100, 5));
	Window->SetQuantity(3);
	TestTrue(TEXT("First buy accepted"), Window->RequestBuy(TEXT("iron_broadsword")));
	TestTrue(TEXT("Locked"), Window->GetState().IsInFlight());
	TestFalse(TEXT("Buttons disabled"), Window->GetState().CanTrade());
	TestFalse(TEXT("Second buy refused"), Window->RequestBuy(TEXT("iron_broadsword")));
	TestFalse(TEXT("Sell refused while buying"), Window->RequestSell(2));
	TestEqual(TEXT("One request sent"), Sent, 1);
	TestEqual(TEXT("Picked quantity sent"), LastQuantity, 3);
	TestEqual(TEXT("No optimistic gold change"), Window->GetState().GetInventory().Gold, 100);
	TestEqual(TEXT("No optimistic bag change"), Window->GetState().GetInventory().Bag.Num(), 1);

	Window->Open(AethervaleVendorTest::MakeCatalog(), AethervaleVendorTest::MakeInventory(100, 5));
	TestTrue(TEXT("Stock refresh keeps the lock"), Window->GetState().IsInFlight());

	Window->ApplyInventory(AethervaleVendorTest::MakeInventory(10, 5));
	TestFalse(TEXT("InventorySync unlocks"), Window->GetState().IsInFlight());
	TestEqual(TEXT("Confirmed gold shown"), Window->GetState().GetInventory().Gold, 10);

	Window->SelectTab(EAethervaleVendorTab::Sell);
	TestTrue(TEXT("Sell accepted"), Window->RequestSell(2));
	TestEqual(TEXT("Bag unchanged until confirmed"), Window->GetState().GetInventory().Bag[0].Quantity, 5);
	TestTrue(TEXT("Error answers the trade"), Window->ApplyError(TEXT("gold_cap"), 0));
	TestFalse(TEXT("Error unlocks"), Window->GetState().IsInFlight());
	TestTrue(TEXT("Error status"), Window->GetState().IsStatusError());
	TestEqual(TEXT("Error text"), Window->GetState().GetStatus(), FString(TEXT("You can't carry any more gold.")));
	TestFalse(TEXT("Unrelated error ignored"), Window->ApplyError(TEXT("out_of_range"), 0));

	TestTrue(TEXT("Buy again"), Window->RequestBuy(TEXT("iron_broadsword")));
	Window->FailSend();
	TestFalse(TEXT("Failed send unlocks"), Window->GetState().IsInFlight());
	TestTrue(TEXT("Buy once more"), Window->RequestBuy(TEXT("iron_broadsword")));
	Window->AdvanceTime(FAethervaleVendorWindowState::TradeTimeoutSeconds + 0.1f);
	TestFalse(TEXT("Timeout unlocks"), Window->GetState().IsInFlight());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleVendorStockTest, "Aethervale.UI.Vendor.StockText",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleVendorStockTest::RunTest(const FString& Parameters)
{
	using VState = FAethervaleVendorWindowState;
	TestTrue(TEXT("Unlimited has no text"), VState::FormatStockText(false, 0, 0).IsEmpty());
	TestEqual(TEXT("Remaining"), VState::FormatStockText(true, 3, 0), FString(TEXT("3 left")));
	TestEqual(TEXT("Sold out"), VState::FormatStockText(true, 0, 900), FString(TEXT("Sold out, restocks in 15 min")));
	TestEqual(TEXT("Rounds up"), VState::FormatStockText(true, 0, 61), FString(TEXT("Sold out, restocks in 2 min")));
	TestEqual(TEXT("Under a minute"), VState::FormatStockText(true, 0, 1), FString(TEXT("Sold out, restocks in <1 min")));
	TestEqual(TEXT("59 s is under a minute"), VState::FormatStockText(true, 0, 59), FString(TEXT("Sold out, restocks in <1 min")));
	TestEqual(TEXT("Exactly 60 s"), VState::FormatStockText(true, 0, 60), FString(TEXT("Sold out, restocks in 1 min")));
	TestEqual(TEXT("540 s from the server is 9 min"), VState::FormatStockText(true, 0, 540), FString(TEXT("Sold out, restocks in 9 min")));
	TestEqual(TEXT("sold_out reason under a minute"), VState::ReasonToMessage(TEXT("sold_out"), 30), FString(TEXT("Sold out, restocks in <1 min.")));
	TestEqual(TEXT("No timer"), VState::FormatStockText(true, 0, 0), FString(TEXT("Sold out")));

	VState Window;
	Window.Open(AethervaleVendorTest::MakeCatalog(), AethervaleVendorTest::MakeInventory(1000, 1));
	TestFalse(TEXT("Sold-out item can't be bought"), Window.BeginBuy(TEXT("test_gone_blade")));
	TestTrue(TEXT("Limited buy"), Window.BeginBuy(TEXT("test_limited_blade")));
	Window.ApplyInventory(AethervaleVendorTest::MakeInventory(792, 1));
	TestEqual(TEXT("Stock not changed locally"), Window.GetCatalog().Items[1].StockRemaining, 3);
	TestTrue(TEXT("Limited buy asks for fresh stock"), Window.ConsumeRefreshRequest());
	TestFalse(TEXT("Only once"), Window.ConsumeRefreshRequest());
	Window.Tick(91.0f);
	TestTrue(TEXT("Restock expiry asks for fresh stock"), Window.ConsumeRefreshRequest());
	Window.Tick(5.0f);
	TestFalse(TEXT("Expiry asks once"), Window.ConsumeRefreshRequest());

	UGameInstance* FakeGI = NewObject<UGameInstance>(GetTransientPackage());
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(FakeGI);
	FAethervaleVendorCatalogData Got;
	FString GotCode;
	int32 GotRestock = 0;
	Net->OnVendorCatalog.AddLambda([&Got](const FAethervaleVendorCatalogData& In) { Got = In; });
	Net->OnServerErrorCode.AddLambda([&GotCode, &GotRestock](const FString& Code, int32 Seconds) { GotCode = Code; GotRestock = Seconds; });
	Net->ProcessServerPayload(TEXT("{\"type\":\"VendorCatalog\",\"zone_epoch\":0,\"npc_entity_id\":1000200,\"npc_name\":\"Garrick Ironhand\",\"items\":[{\"item_id\":\"a\",\"buy_price\":30,\"sell_price\":12},{\"item_id\":\"b\",\"buy_price\":208,\"sell_price\":52,\"stock_remaining\":0,\"restock_seconds\":540}]}"));
	if (TestEqual(TEXT("Two items decoded"), Got.Items.Num(), 2))
	{
		TestFalse(TEXT("Unlimited decoded"), Got.Items[0].bLimitedStock);
		TestTrue(TEXT("Limited decoded"), Got.Items[1].bLimitedStock);
		TestEqual(TEXT("stock_remaining decoded"), Got.Items[1].StockRemaining, 0);
		TestEqual(TEXT("restock_seconds decoded"), Got.Items[1].RestockSeconds, 540);
	}
	Net->ProcessServerPayload(TEXT("{\"type\":\"Error\",\"code\":\"sold_out\",\"message\":\"sold out\",\"restock_seconds\":540}"));
	TestEqual(TEXT("Error code decoded"), GotCode, FString(TEXT("sold_out")));
	TestEqual(TEXT("Error restock decoded"), GotRestock, 540);
	Net->OnVendorCatalog.Clear();
	Net->OnServerErrorCode.Clear();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleVendorCloseTest, "Aethervale.UI.Vendor.AutoCloseAndHud",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleVendorCloseTest::RunTest(const FString& Parameters)
{
	using VState = FAethervaleVendorWindowState;
	const FVector Npc(-42.0, 0.0, -14.0);
	TestFalse(TEXT("Stays open at 4 m"), VState::ShouldAutoClose(true, FVector(-38.0, 0.0, -14.0), Npc));
	TestFalse(TEXT("Stays open at 5 m"), VState::ShouldAutoClose(true, FVector(-37.0, 0.0, -14.0), Npc));
	TestTrue(TEXT("Closes beyond 5 m"), VState::ShouldAutoClose(true, FVector(-42.0, 0.0, -8.9), Npc));
	TestTrue(TEXT("Closes when the NPC is gone"), VState::ShouldAutoClose(false, Npc, Npc));
	// #203: the ground plane is X/Z (Y is up). Walking away only along Z must close the window,
	// and height (Y) alone must not, which FVector::Dist2D would get backwards.
	TestTrue(TEXT("Closes walking 6 m away along Z only"), VState::ShouldAutoClose(true, Npc + FVector(0.0, 0.0, 6.0), Npc));
	TestTrue(TEXT("Closes walking 6 m away along -Z only"), VState::ShouldAutoClose(true, Npc - FVector(0.0, 0.0, 6.0), Npc));
	TestFalse(TEXT("Stays open 4.9 m along Z"), VState::ShouldAutoClose(true, Npc + FVector(0.0, 0.0, 4.9), Npc));
	TestFalse(TEXT("Height difference alone keeps it open"), VState::ShouldAutoClose(true, Npc + FVector(0.0, 6.0, 0.0), Npc));
	TestTrue(TEXT("Auctioneer placeholder"), VState::GetGreeting(VState::AuctioneerEntityId) == TEXT("The Auction House opens soon."));

	TSharedRef<SAethervaleZoneChatWidget> Hud = SNew(SAethervaleZoneChatWidget);
	Hud->SetInventory(AethervaleVendorTest::MakeInventory(77, 2));
	Hud->OpenVendorPanel(AethervaleVendorTest::MakeCatalog());
	TestTrue(TEXT("HUD opens the vendor window"), Hud->IsVendorPanelOpen());
	if (TestTrue(TEXT("Vendor window exists"), Hud->GetVendorWindow().IsValid()))
	{
		TestTrue(TEXT("Window open"), Hud->GetVendorWindow()->GetState().IsOpen());
		TestEqual(TEXT("Window has inventory"), Hud->GetVendorWindow()->GetState().GetInventory().Gold, 77);
		Hud->CloseVendorPanel();
		TestFalse(TEXT("Window closed"), Hud->GetVendorWindow()->GetState().IsOpen());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleVendorAuctioneerTest, "Aethervale.UI.Vendor.AuctioneerPlaceholder",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleVendorAuctioneerTest::RunTest(const FString& Parameters)
{
	using VState = FAethervaleVendorWindowState;
	const FString Line = TEXT("Aldous Goldquill: The Auction House opens soon.");
	TestTrue(TEXT("Auctioneer is a placeholder"), VState::IsPlaceholderVendor(1000207));
	TestFalse(TEXT("Garrick trades"), VState::IsPlaceholderVendor(1000200));
	TestEqual(TEXT("Placeholder line"), VState::PlaceholderLine(1000207, TEXT("Aldous Goldquill")), Line);
	TestEqual(TEXT("invalid_target from the Auctioneer says his line"), VState::ReasonToMessageFor(1000207, TEXT("Aldous Goldquill"), TEXT("invalid_target")), Line);
	TestEqual(TEXT("invalid_target elsewhere is generic"), VState::ReasonToMessageFor(1000200, TEXT("Garrick Ironhand"), TEXT("invalid_target")),
		FString(TEXT("You can't trade with that.")));

	FAethervaleVendorCatalogData Catalog;
	Catalog.NpcEntityId = 1000207;
	Catalog.NpcName = TEXT("Aldous Goldquill");
	TSharedRef<SAethervaleZoneChatWidget> Hud = SNew(SAethervaleZoneChatWidget);
	Hud->OpenVendorPanel(Catalog);
	TestFalse(TEXT("No vendor window for the Auctioneer"), Hud->IsVendorPanelOpen());
	TestFalse(TEXT("Window state stays closed"), Hud->GetVendorWindow().IsValid() && Hud->GetVendorWindow()->GetState().IsOpen());
	return true;
}

#endif
