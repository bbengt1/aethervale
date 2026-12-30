#if WITH_DEV_AUTOMATION_TESTS

#include "AethervaleClientTypes.h"
#include "AethervaleNetSubsystem.h"
#include "UI/AethervaleTradeWidget.h"
#include "UI/AethervaleMailWidget.h"
#include "Engine/GameInstance.h"
#include "Misc/AutomationTest.h"
#include "ProtocolV5.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleTradeMailCodecAndEpochTest,
	"Aethervale.Economy.TradeMail.CodecAndEpoch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleTradeMailCodecAndEpochTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UGameInstance* GI = NewObject<UGameInstance>(GetTransientPackage());
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(GI);
	if (!TestNotNull(TEXT("Net subsystem created"), Net))
	{
		return false;
	}

	// Set current epoch = 2 via LoginOk
	TestTrue(TEXT("LoginOk parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"LoginOk\",\"character_id\":7,\"entity_id\":101,\"zone_id\":1,\"server_tick\":1,\"name\":\"Aldric\",\"class_id\":\"warrior\",\"position\":{\"x\":0,\"y\":0,\"z\":0},\"yaw\":0,\"hp\":100,\"max_hp\":100,\"transfer_epoch\":2}")));
	TestEqual(TEXT("Epoch is 2"), Net->GetCurrentZoneEpoch(), uint64(2));

	int32 InvitedCount = 0;
	FAethervaleTradeInvitedData LastInvited;
	Net->OnTradeInvited.AddLambda([&](const FAethervaleTradeInvitedData& D) { ++InvitedCount; LastInvited = D; });

	int32 StateCount = 0;
	FAethervaleTradeStateData LastState;
	Net->OnTradeState.AddLambda([&](const FAethervaleTradeStateData& D) { ++StateCount; LastState = D; });

	int32 ClosedCount = 0;
	FAethervaleTradeClosedData LastClosed;
	Net->OnTradeClosed.AddLambda([&](const FAethervaleTradeClosedData& D) { ++ClosedCount; LastClosed = D; });

	// Stale epoch drops zone-scoped Trade messages
	TestTrue(TEXT("Stale TradeInvited handled"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"TradeInvited\",\"zone_epoch\":1,\"trade_id\":55,\"from_entity_id\":202,\"from_name\":\"Lyra\",\"expires_in_ms\":30000}")));
	TestEqual(TEXT("Stale TradeInvited dropped"), InvitedCount, 0);

	// Current epoch delivers TradeInvited, TradeState, TradeClosed
	TestTrue(TEXT("Current TradeInvited"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"TradeInvited\",\"zone_epoch\":2,\"trade_id\":55,\"from_entity_id\":202,\"from_name\":\"Lyra\",\"expires_in_ms\":25000}")));
	TestEqual(TEXT("TradeInvited received"), InvitedCount, 1);
	TestEqual(TEXT("TradeInvited id"), LastInvited.TradeId, int64(55));
	TestEqual(TEXT("TradeInvited from"), LastInvited.FromName, FString(TEXT("Lyra")));
	TestEqual(TEXT("TradeInvited expires"), LastInvited.ExpiresInMs, int64(25000));

	TestTrue(TEXT("Current TradeState"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"TradeState\",\"zone_epoch\":2,\"trade_id\":55,\"revision\":3,\"partner_entity_id\":202,\"partner_name\":\"Lyra\",\"self_items\":[{\"item_id\":\"copper_ore\",\"quantity\":4}],\"self_gold\":120,\"self_confirmed\":true,\"partner_items\":[{\"item_id\":\"herb_leaf\",\"quantity\":2}],\"partner_gold\":50,\"partner_confirmed\":false}")));
	TestEqual(TEXT("TradeState received"), StateCount, 1);
	TestEqual(TEXT("TradeState revision"), LastState.Revision, int64(3));
	TestEqual(TEXT("TradeState self_gold"), LastState.SelfGold, 120);
	TestTrue(TEXT("TradeState self_confirmed"), LastState.bSelfConfirmed);
	TestFalse(TEXT("TradeState partner_confirmed"), LastState.bPartnerConfirmed);
	TestEqual(TEXT("TradeState self_items num"), LastState.SelfItems.Num(), 1);
	TestEqual(TEXT("TradeState partner_items num"), LastState.PartnerItems.Num(), 1);

	TestTrue(TEXT("Current TradeClosed"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"TradeClosed\",\"zone_epoch\":2,\"trade_id\":55,\"result\":\"cancelled\",\"reason\":\"out_of_range\"}")));
	TestEqual(TEXT("TradeClosed received"), ClosedCount, 1);
	TestEqual(TEXT("TradeClosed result"), LastClosed.Result, FString(TEXT("cancelled")));
	TestEqual(TEXT("TradeClosed reason"), LastClosed.Reason, FString(TEXT("out_of_range")));

	// Account-level Mail messages apply without zone_epoch
	FAethervaleMailNoticeData LastNotice;
	Net->OnMailNotice.AddLambda([&](const FAethervaleMailNoticeData& D) { LastNotice = D; });
	TestTrue(TEXT("MailNotice parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"MailNotice\",\"unread_count\":3,\"open_count\":7}")));
	TestEqual(TEXT("MailNotice unread"), LastNotice.UnreadCount, 3);
	TestEqual(TEXT("MailNotice open"), LastNotice.OpenCount, 7);

	FAethervaleMailPageData LastPage;
	Net->OnMailPage.AddLambda([&](const FAethervaleMailPageData& D) { LastPage = D; });
	TestTrue(TEXT("MailPage parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"MailPage\",\"page\":0,\"total_count\":1,\"has_more\":false,\"mails\":[{\"mail_id\":901,\"kind\":\"player\",\"sender_name\":\"Lyra\",\"subject\":\"Supplies\",\"gold\":250,\"attachment_count\":1,\"is_read\":false,\"can_return\":true,\"created_at\":1700000000,\"expires_at\":1702592000}]}")));
	TestEqual(TEXT("MailPage total"), LastPage.TotalCount, 1);
	TestEqual(TEXT("MailPage mails num"), LastPage.Mails.Num(), 1);
	TestEqual(TEXT("MailPage first mail_id"), LastPage.Mails[0].MailId, int64(901));

	FAethervaleMailDetailData LastDetail;
	Net->OnMailDetail.AddLambda([&](const FAethervaleMailDetailData& D) { LastDetail = D; });
	TestTrue(TEXT("MailDetail parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"MailDetail\",\"mail_id\":901,\"kind\":\"player\",\"sender_name\":\"Lyra\",\"subject\":\"Supplies\",\"body\":\"Here you go.\",\"gold\":250,\"items\":[{\"item_id\":\"copper_ore\",\"quantity\":5}],\"is_read\":true,\"can_return\":true,\"created_at\":1700000000,\"expires_at\":1702592000}")));
	TestEqual(TEXT("MailDetail mail_id"), LastDetail.MailId, int64(901));
	TestEqual(TEXT("MailDetail items num"), LastDetail.Items.Num(), 1);

	FAethervaleMailBlockListData LastBlocks;
	Net->OnMailBlockList.AddLambda([&](const FAethervaleMailBlockListData& D) { LastBlocks = D; });
	TestTrue(TEXT("MailBlockList parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"MailBlockList\",\"blocked_characters\":[\"Spammer\",\"Troll\"]}")));
	TestEqual(TEXT("MailBlockList count"), LastBlocks.BlockedNames.Num(), 2);
	TestEqual(TEXT("MailBlockList[0]"), LastBlocks.BlockedNames[0], FString(TEXT("Spammer")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleTradeStateTransitionsTest,
	"Aethervale.Economy.Trade.StateTransitions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleTradeStateTransitionsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	// 1. Invite countdown & expiry
	FAethervaleTradeInviteState InviteState;
	FAethervaleTradeInvitedData InviteData;
	InviteData.TradeId = 10;
	InviteData.FromEntityId = 202;
	InviteData.FromName = TEXT("Lyra");
	InviteData.ExpiresInMs = 30000;
	InviteState.Show(InviteData);
	TestTrue(TEXT("Invite active"), InviteState.IsActive());
	TestFalse(TEXT("Invite still active at 15s"), InviteState.Tick(15.0f));
	TestTrue(TEXT("Invite expires at 30s"), InviteState.Tick(16.0f));
	TestFalse(TEXT("Invite inactive after expiry"), InviteState.IsActive());

	// 2. Trade window open, offer limits, acceptance reset, request_id matching, auto-cancel
	FAethervaleInventoryData Inv;
	Inv.Gold = 500;
	for (int32 i = 0; i < 7; ++i)
	{
		FAethervaleBagSlot Slot;
		Slot.Slot = i;
		Slot.bOccupied = true;
		Slot.ItemId = FString::Printf(TEXT("item_%d"), i);
		Slot.Quantity = 10;
		Inv.Bags.Add(Slot);
	}

	FAethervaleTradeWindowState Trade;
	FAethervaleTradeStateData S1;
	S1.TradeId = 10;
	S1.Revision = 1;
	S1.PartnerEntityId = 202;
	S1.PartnerName = TEXT("Lyra");
	S1.SelfGold = 100;
	S1.bSelfConfirmed = true;
	S1.bPartnerConfirmed = false;
	Trade.ApplyTradeState(S1, Inv);
	TestTrue(TEXT("Trade open"), Trade.IsOpen());
	TestFalse(TEXT("Cannot confirm twice when self confirmed"), Trade.CanConfirm());

	// Revision bumps and both confirmations clear -> acceptance reset feedback
	FAethervaleTradeStateData S2 = S1;
	S2.Revision = 2;
	S2.PartnerGold = 50;
	S2.bSelfConfirmed = false;
	S2.bPartnerConfirmed = false;
	Trade.ApplyTradeState(S2, Inv);
	TestTrue(TEXT("Acceptances reset flag set"), Trade.WereAcceptancesReset());
	TestTrue(TEXT("CanConfirm after reset"), Trade.CanConfirm());

	// Request id matching & retryable economy_conflict
	TestTrue(TEXT("BeginConfirm"), Trade.BeginConfirm(TEXT("req-trade-1")));
	TestTrue(TEXT("Confirm in flight"), Trade.IsConfirmInFlight());
	TestFalse(TEXT("Wrong request_id ignored"), Trade.ApplyEconomyResult(TEXT("other-req"), TEXT("ok")));
	TestTrue(TEXT("economy_conflict handled"), Trade.ApplyError(TEXT("economy_conflict"), TEXT("req-trade-1")));
	TestFalse(TEXT("Lock released on economy_conflict"), Trade.IsConfirmInFlight());
	TestTrue(TEXT("Status is error on economy_conflict"), Trade.IsStatusError());

	// Retry confirm + matching EconomyResult
	TestTrue(TEXT("BeginConfirm retry"), Trade.BeginConfirm(TEXT("req-trade-1")));
	TestTrue(TEXT("Matching EconomyResult clears lock"), Trade.ApplyEconomyResult(TEXT("req-trade-1"), TEXT("ok")));
	TestFalse(TEXT("Lock released on ok"), Trade.IsConfirmInFlight());

	// Auto-cancel via TradeClosed
	FAethervaleTradeClosedData Closed;
	Closed.TradeId = 10;
	Closed.Result = TEXT("cancelled");
	Closed.Reason = TEXT("in_combat");
	FString Summary;
	TestTrue(TEXT("TradeClosed closes active trade"), Trade.ApplyTradeClosed(Closed, Summary));
	TestFalse(TEXT("Trade closed"), Trade.IsOpen());
	TestTrue(TEXT("Summary mentions combat"), Summary.Contains(TEXT("combat")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleMailStateTransitionsTest,
	"Aethervale.Economy.Mail.StateTransitions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleMailStateTransitionsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FAethervaleMailWindowState Mail;
	FAethervaleInventoryData Inv;
	Inv.Gold = 1000;

	// Away from mailbox: MailNotice drives unread count without opening the window
	FAethervaleMailNoticeData Notice;
	Notice.UnreadCount = 2;
	Notice.OpenCount = 4;
	Mail.ApplyMailNotice(Notice);
	TestFalse(TEXT("Mail window stays closed on MailNotice"), Mail.IsOpen());
	TestEqual(TEXT("Unread count updated"), Mail.GetUnreadCount(), 2);

	// Distance check: > 5.0 m auto-closes
	TestFalse(TEXT("Within 5m stays open"), FAethervaleMailWindowState::ShouldAutoClose(true, FVector(0.0, 0.0, 5.0), FVector(0.0, 0.0, 9.5)));
	TestTrue(TEXT("Beyond 5m auto-closes"), FAethervaleMailWindowState::ShouldAutoClose(true, FVector(0.0, 0.0, 5.0), FVector(0.0, 0.0, 10.5)));

	// Open at mailbox
	Mail.OpenAtMailbox(3000010, TEXT("Greenhollow Mailbox"), Inv);
	TestTrue(TEXT("Mail window opens at mailbox"), Mail.IsOpen());

	// Architect ruling #3: Return hidden/disabled for plain text letters even if can_return is true
	FAethervaleMailDetailData PlainText;
	PlainText.MailId = 1;
	PlainText.Kind = TEXT("player");
	PlainText.SenderName = TEXT("Lyra");
	PlainText.Subject = TEXT("Hello");
	PlainText.Body = TEXT("Just saying hi.");
	PlainText.Gold = 0;
	PlainText.bCanReturn = true;
	Mail.ApplyMailDetail(PlainText);
	TestFalse(TEXT("Plain text letter cannot be returned"), Mail.CanReturnSelectedMail());
	TestFalse(TEXT("Plain text letter cannot be claimed"), Mail.CanClaimSelectedMail());
	TestTrue(TEXT("Plain text letter can be deleted"), Mail.CanDeleteSelectedMail());

	// Mail with gold/items CAN be returned & claimed, CANNOT be deleted
	FAethervaleMailDetailData WithGold = PlainText;
	WithGold.MailId = 2;
	WithGold.Gold = 50;
	WithGold.bCanReturn = true;
	Mail.ApplyMailDetail(WithGold);
	TestTrue(TEXT("Mail with gold can be returned"), Mail.CanReturnSelectedMail());
	TestTrue(TEXT("Mail with gold can be claimed"), Mail.CanClaimSelectedMail());
	TestFalse(TEXT("Mail with gold cannot be deleted"), Mail.CanDeleteSelectedMail());

	// Claim request_id matching
	TestTrue(TEXT("BeginMutation Claim"), Mail.BeginMutation(EAethervaleMailPendingAction::Claim, TEXT("req-claim-2")));
	TestFalse(TEXT("Wrong request_id ignored"), Mail.ApplyEconomyResult(TEXT("wrong-id"), TEXT("ok")));
	TestTrue(TEXT("Matching EconomyResult clears assets"), Mail.ApplyEconomyResult(TEXT("req-claim-2"), TEXT("ok")));
	TestFalse(TEXT("After claim, cannot return"), Mail.CanReturnSelectedMail());
	TestTrue(TEXT("After claim, can delete"), Mail.CanDeleteSelectedMail());
	TestTrue(TEXT("Refresh requested after claim"), Mail.ConsumeRefreshNeeded());

	// Architect ruling #2: Block list driven authoritatively by MailBlockList
	FAethervaleMailBlockListData Blocks;
	Blocks.BlockedNames = { TEXT("Spammer"), TEXT("Griefer") };
	Mail.ApplyBlockList(Blocks);
	TestEqual(TEXT("BlockedNames count"), Mail.GetBlockedNames().Num(), 2);
	Blocks.BlockedNames = { TEXT("Griefer") };
	Mail.ApplyBlockList(Blocks);
	TestEqual(TEXT("BlockedNames replaced authoritatively"), Mail.GetBlockedNames().Num(), 1);
	TestEqual(TEXT("Remaining blocked name"), Mail.GetBlockedNames()[0], FString(TEXT("Griefer")));

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
