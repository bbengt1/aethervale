#if WITH_DEV_AUTOMATION_TESTS

#include "AethervaleClientTypes.h"
#include "AethervaleNetSubsystem.h"
#include "AethervalePlayerCharacter.h"
#include "Engine/GameInstance.h"
#include "HAL/PlatformProcess.h"
#include "IPAddress.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#include "UObject/Package.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "ProtocolV5.h"
#include "UI/AethervaleVendorWidget.h"

#include <unordered_set>

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleProtocolV12EpochFilterTest,
	"Aethervale.Net.ProtocolV12.EpochFilterTables",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleProtocolV12EpochFilterTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UGameInstance* GI = NewObject<UGameInstance>(GetTransientPackage());
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(GI);
	if (!TestNotNull(TEXT("Net subsystem created"), Net))
	{
		return false;
	}

	// 1. LoginOk sets epoch 0 and local entity id 101.
	TestTrue(TEXT("LoginOk parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"LoginOk\",\"character_id\":7,\"entity_id\":101,\"zone_id\":1,\"server_tick\":50,\"name\":\"Aldric\",\"class_id\":\"warrior\",\"position\":{\"x\":0,\"y\":0,\"z\":0},\"yaw\":0,\"hp\":120,\"max_hp\":120,\"transfer_epoch\":0}")));
	TestEqual(TEXT("LoginOk sets epoch 0"), Net->GetCurrentZoneEpoch(), uint64(0));
	TestEqual(TEXT("LoginOk sets local entity id"), Net->GetLocalEntityId(), int64(101));

	// 2. ZoneTransfer advances epoch to 2 and parses v12 fields.
	FAethervaleZoneTransferData GotTransfer;
	Net->OnZoneTransfer.AddLambda([&GotTransfer](const FAethervaleZoneTransferData& In) { GotTransfer = In; });
	TestTrue(TEXT("Portal ZoneTransfer parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"ZoneTransfer\",\"from_zone_id\":1,\"to_zone_id\":2,\"zone_name\":\"Ashenwood Hollow\",\"position\":{\"x\":-96.0,\"y\":14.6,\"z\":0.0},\"yaw\":0.0,\"world_time_hours\":10.5,\"day_length_seconds\":1200.0,\"transfer_reason\":\"portal\",\"transfer_epoch\":1,\"last_processed_seq\":418}")));
	TestEqual(TEXT("Portal transfer_reason"), GotTransfer.TransferReason, FString(TEXT("portal")));
	TestFalse(TEXT("Portal transfer has no link_id"), GotTransfer.bHasLinkId);
	TestEqual(TEXT("Portal transfer_epoch"), GotTransfer.TransferEpoch, int64(1));
	TestEqual(TEXT("Portal last_processed_seq"), GotTransfer.LastProcessedSeq, int64(418));
	TestEqual(TEXT("CurrentZoneEpoch updated to 1"), Net->GetCurrentZoneEpoch(), uint64(1));

	TestTrue(TEXT("Border ZoneTransfer parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"ZoneTransfer\",\"from_zone_id\":2,\"to_zone_id\":1,\"zone_name\":\"Aethervale Meadow\",\"position\":{\"x\":0.0,\"y\":0.0,\"z\":0.0},\"yaw\":0.0,\"world_time_hours\":11.0,\"day_length_seconds\":1200.0,\"transfer_reason\":\"border\",\"link_id\":\"z1_z2\",\"transfer_epoch\":2,\"last_processed_seq\":500}")));
	TestEqual(TEXT("Border transfer_reason"), GotTransfer.TransferReason, FString(TEXT("border")));
	TestTrue(TEXT("Border transfer has link_id"), GotTransfer.bHasLinkId);
	TestEqual(TEXT("Border link_id"), GotTransfer.LinkId, FString(TEXT("z1_z2")));
	TestEqual(TEXT("CurrentZoneEpoch updated to 2"), Net->GetCurrentZoneEpoch(), uint64(2));

	// 3. Zone-scoped messages: accept epoch 2, drop stale epoch 1, reject missing epoch with warning.
	int32 SpawnCount = 0;
	int32 DespawnCount = 0;
	int32 SnapCount = 0;
	int32 CombatCount = 0;
	int32 LootSpawnCount = 0;
	int32 LootDespawnCount = 0;
	int32 WoSyncCount = 0;
	int32 WoUpdCount = 0;
	int32 VendorCount = 0;
	int32 VoiceCount = 0;

	Net->OnEntitySpawn.AddLambda([&](const FAethervaleEntityState&) { ++SpawnCount; });
	Net->OnEntityDespawn.AddLambda([&](int64) { ++DespawnCount; });
	Net->OnWorldSnapshot.AddLambda([&](const FAethervaleWorldSnapshotData&) { ++SnapCount; });
	Net->OnCombatEvent.AddLambda([&](const FAethervaleCombatEventData&) { ++CombatCount; });
	Net->OnLootSpawn.AddLambda([&](const FAethervaleLootDropData&) { ++LootSpawnCount; });
	Net->OnLootDespawn.AddLambda([&](int64, const FString&) { ++LootDespawnCount; });
	Net->OnWorldObjectSync.AddLambda([&](const FAethervaleWorldObjectSyncData&) { ++WoSyncCount; });
	Net->OnWorldObjectUpdate.AddLambda([&](const FAethervaleWorldObjectEntry&) { ++WoUpdCount; });
	Net->OnVendorCatalog.AddLambda([&](const FAethervaleVendorCatalogData&) { ++VendorCount; });
	Net->OnNpcVoice.AddLambda([&](const FString&) { ++VoiceCount; });

	const uint64 StaleBefore = Net->GetStaleEpochDropCount();
	const uint64 WarnBefore = Net->GetProtocolWarningCount();

	// Stale (epoch 1) -> all dropped
	Net->ProcessServerPayload(TEXT("{\"type\":\"Spawn\",\"zone_epoch\":1,\"entity_id\":200,\"kind\":\"player\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"Despawn\",\"zone_epoch\":1,\"entity_id\":200,\"reason\":\"left_zone\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"WorldSnapshot\",\"zone_epoch\":1,\"server_tick\":10,\"last_processed_seq\":1,\"entities\":[]}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"CombatEvent\",\"zone_epoch\":1,\"server_tick\":10,\"source_id\":101,\"target_id\":200,\"ability_id\":\"a\",\"kind\":\"damage\",\"amount\":5,\"target_hp\":5,\"target_max_hp\":10}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"LootSpawn\",\"zone_epoch\":1,\"loot_id\":1,\"owner_entity_id\":101,\"position\":{\"x\":0,\"y\":0,\"z\":0},\"gold\":1,\"items\":[]}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"LootDespawn\",\"zone_epoch\":1,\"loot_id\":1,\"reason\":\"looted\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"WorldObjectSync\",\"zone_epoch\":1,\"zone_id\":1,\"objects\":[]}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"WorldObjectUpdate\",\"zone_epoch\":1,\"object\":{\"object_id\":1,\"kind\":\"seat\",\"state\":\"ready\"}}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"VendorCatalog\",\"zone_epoch\":1,\"npc_entity_id\":1000200,\"npc_name\":\"V\",\"items\":[]}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"NpcVoice\",\"zone_epoch\":1,\"npc_entity_id\":1000100,\"utterance_id\":1,\"codec\":\"pcm16\",\"sample_rate\":24000,\"seq\":0,\"final\":true,\"audio_b64\":\"\"}"));
	TestEqual(TEXT("All 10 stale zone-scoped messages dropped"), Net->GetStaleEpochDropCount() - StaleBefore, uint64(10));

	// Missing epoch -> all rejected with protocol warning
	Net->ProcessServerPayload(TEXT("{\"type\":\"Spawn\",\"entity_id\":200,\"kind\":\"player\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"VendorCatalog\",\"npc_entity_id\":1000200,\"npc_name\":\"V\",\"items\":[]}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"NpcVoice\",\"npc_entity_id\":1000100,\"utterance_id\":1,\"codec\":\"pcm16\",\"sample_rate\":24000,\"seq\":0,\"final\":true,\"audio_b64\":\"\"}"));
	TestEqual(TEXT("Missing epoch on zone-scoped logs protocol warnings"), Net->GetProtocolWarningCount() - WarnBefore, uint64(3));
	TestEqual(TEXT("No stale/missing Spawn applied"), SpawnCount, 0);
	TestEqual(TEXT("No stale/missing VendorCatalog applied"), VendorCount, 0);
	TestEqual(TEXT("No stale/missing NpcVoice applied"), VoiceCount, 0);

	// Current epoch 2 -> all accepted
	Net->ProcessServerPayload(TEXT("{\"type\":\"Spawn\",\"zone_epoch\":2,\"entity_id\":200,\"kind\":\"player\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"Despawn\",\"zone_epoch\":2,\"entity_id\":200,\"reason\":\"left_zone\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"WorldSnapshot\",\"zone_epoch\":2,\"server_tick\":10,\"last_processed_seq\":1,\"entities\":[]}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"CombatEvent\",\"zone_epoch\":2,\"server_tick\":10,\"source_id\":101,\"target_id\":200,\"ability_id\":\"a\",\"kind\":\"damage\",\"amount\":5,\"target_hp\":5,\"target_max_hp\":10}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"LootSpawn\",\"zone_epoch\":2,\"loot_id\":1,\"owner_entity_id\":101,\"position\":{\"x\":0,\"y\":0,\"z\":0},\"gold\":1,\"items\":[]}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"LootDespawn\",\"zone_epoch\":2,\"loot_id\":1,\"reason\":\"looted\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"WorldObjectSync\",\"zone_epoch\":2,\"zone_id\":1,\"objects\":[]}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"WorldObjectUpdate\",\"zone_epoch\":2,\"object\":{\"object_id\":1,\"kind\":\"seat\",\"state\":\"ready\"}}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"VendorCatalog\",\"zone_epoch\":2,\"npc_entity_id\":1000200,\"npc_name\":\"V\",\"items\":[]}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"NpcVoice\",\"zone_epoch\":2,\"npc_entity_id\":1000100,\"utterance_id\":1,\"codec\":\"pcm16\",\"sample_rate\":24000,\"seq\":0,\"final\":true,\"audio_b64\":\"\"}"));
	TestEqual(TEXT("Spawn accepted"), SpawnCount, 1);
	TestEqual(TEXT("Despawn accepted"), DespawnCount, 1);
	TestEqual(TEXT("WorldSnapshot accepted"), SnapCount, 1);
	TestEqual(TEXT("CombatEvent accepted"), CombatCount, 1);
	TestEqual(TEXT("LootSpawn accepted"), LootSpawnCount, 1);
	TestEqual(TEXT("LootDespawn accepted"), LootDespawnCount, 1);
	TestEqual(TEXT("WorldObjectSync accepted"), WoSyncCount, 1);
	TestEqual(TEXT("WorldObjectUpdate accepted"), WoUpdCount, 1);
	TestEqual(TEXT("VendorCatalog accepted"), VendorCount, 1);
	TestEqual(TEXT("NpcVoice accepted"), VoiceCount, 1);

	// 4. Mixed messages: EquipmentUpdate, ChatBroadcast, CraftRecipesSync, Error.
	int32 EquipCount = 0;
	int32 ChatCount = 0;
	int32 RecipeCount = 0;
	int32 ErrorCount = 0;
	Net->OnEquipmentUpdate.AddLambda([&](const FAethervaleEquipmentUpdateData&) { ++EquipCount; });
	Net->OnChatMessage.AddLambda([&](const FAethervaleChatEntry&) { ++ChatCount; });
	Net->OnCraftRecipesSync.AddLambda([&](const TArray<FAethervaleCraftRecipe>&) { ++RecipeCount; });
	Net->OnServerError.AddLambda([&](const FString&) { ++ErrorCount; });

	// Own EquipmentUpdate without epoch -> accepted
	Net->ProcessServerPayload(TEXT("{\"type\":\"EquipmentUpdate\",\"entity_id\":101,\"equipment\":{\"weapon\":\"iron_broadsword\"},\"server_tick\":20}"));
	TestEqual(TEXT("Own EquipmentUpdate without epoch accepted"), EquipCount, 1);

	// Other EquipmentUpdate without epoch -> rejected with protocol warning
	const uint64 WarnEquip = Net->GetProtocolWarningCount();
	Net->ProcessServerPayload(TEXT("{\"type\":\"EquipmentUpdate\",\"entity_id\":202,\"equipment\":{\"weapon\":\"iron_broadsword\"},\"server_tick\":21}"));
	TestEqual(TEXT("Other EquipmentUpdate without epoch rejected"), EquipCount, 1);
	TestEqual(TEXT("Other EquipmentUpdate missing epoch logs warning"), Net->GetProtocolWarningCount(), WarnEquip + 1);

	// Other EquipmentUpdate with stale epoch -> dropped; with current epoch -> accepted
	Net->ProcessServerPayload(TEXT("{\"type\":\"EquipmentUpdate\",\"zone_epoch\":1,\"entity_id\":202,\"equipment\":{\"weapon\":\"iron_broadsword\"},\"server_tick\":22}"));
	TestEqual(TEXT("Other EquipmentUpdate stale epoch dropped"), EquipCount, 1);
	Net->ProcessServerPayload(TEXT("{\"type\":\"EquipmentUpdate\",\"zone_epoch\":2,\"entity_id\":202,\"equipment\":{\"weapon\":\"iron_broadsword\"},\"server_tick\":23}"));
	TestEqual(TEXT("Other EquipmentUpdate current epoch accepted"), EquipCount, 2);

	// ChatBroadcast: say/yell/zone/npc without epoch -> rejected with warning
	const uint64 WarnChat = Net->GetProtocolWarningCount();
	Net->ProcessServerPayload(TEXT("{\"type\":\"ChatBroadcast\",\"channel\":\"say\",\"from_entity_id\":202,\"from_name\":\"B\",\"text\":\"hi\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"ChatBroadcast\",\"channel\":\"yell\",\"from_entity_id\":202,\"from_name\":\"B\",\"text\":\"hi\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"ChatBroadcast\",\"channel\":\"zone\",\"from_entity_id\":202,\"from_name\":\"B\",\"text\":\"hi\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"ChatBroadcast\",\"channel\":\"npc\",\"from_entity_id\":1000100,\"from_name\":\"Lyra\",\"text\":\"hi\"}"));
	TestEqual(TEXT("Zone-scoped ChatBroadcast without epoch rejected"), ChatCount, 0);
	TestEqual(TEXT("4 missing-epoch ChatBroadcast warnings logged"), Net->GetProtocolWarningCount() - WarnChat, uint64(4));

	// ChatBroadcast: party/guild/system without epoch -> always accepted
	Net->ProcessServerPayload(TEXT("{\"type\":\"ChatBroadcast\",\"channel\":\"party\",\"from_entity_id\":202,\"from_name\":\"B\",\"text\":\"p\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"ChatBroadcast\",\"channel\":\"guild\",\"from_entity_id\":202,\"from_name\":\"B\",\"text\":\"g\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"ChatBroadcast\",\"channel\":\"system\",\"from_entity_id\":0,\"from_name\":\"System\",\"text\":\"s\"}"));
	TestEqual(TEXT("Account-level ChatBroadcast without epoch accepted"), ChatCount, 3);

	// CraftRecipesSync & Error: without epoch accepted, stale dropped, current accepted
	Net->ProcessServerPayload(TEXT("{\"type\":\"CraftRecipesSync\",\"recipes\":[]}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"CraftRecipesSync\",\"zone_epoch\":1,\"recipes\":[]}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"CraftRecipesSync\",\"zone_epoch\":2,\"recipes\":[]}"));
	TestEqual(TEXT("CraftRecipesSync accepts account-level + current epoch, drops stale"), RecipeCount, 2);

	Net->ProcessServerPayload(TEXT("{\"type\":\"Error\",\"code\":\"bad_message\",\"message\":\"account err\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"Error\",\"zone_epoch\":1,\"code\":\"out_of_range\",\"message\":\"stale err\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"Error\",\"zone_epoch\":2,\"code\":\"out_of_range\",\"message\":\"current err\"}"));
	TestEqual(TEXT("Error accepts account-level + current epoch, drops stale"), ErrorCount, 2);

	// 5. Account-level messages always applied regardless of epoch.
	int32 InvCount = 0;
	int32 EconCount = 0;
	Net->OnInventorySync.AddLambda([&](const FAethervaleInventoryData&) { ++InvCount; });
	Net->OnEconomyResult.AddLambda([&](const FAethervaleEconomyResultData&) { ++EconCount; });
	Net->ProcessServerPayload(TEXT("{\"type\":\"InventorySync\",\"gold\":10,\"bag_capacity\":16,\"bag\":[],\"equipment\":{},\"stats\":{}}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"EconomyResult\",\"request_id\":\"req-1\",\"status\":\"ok\"}"));
	TestEqual(TEXT("Account-level InventorySync always applied"), InvCount, 1);
	TestEqual(TEXT("Account-level EconomyResult always applied"), EconCount, 1);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleProtocolV12GameplayEpochAndTransferTest,
	"Aethervale.Net.ProtocolV12.GameplayCommandsAndTransferReset",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleProtocolV12GameplayEpochAndTransferTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace aethervale;

	// Protocol version is 12.
	TestEqual(TEXT("PROTOCOL_VERSION == 12"), FProtocolV5::PROTOCOL_VERSION, uint32_t(12));
	TestTrue(TEXT("Hello carries protocol_version 12"),
		FProtocolV5::MakeHello().find("\"protocol_version\":12") != std::string::npos);

	// Every gameplay command serializes zone_epoch (including MoveInput and zone-scoped ChatSend).
	const uint64_t Epoch = 5;
	const std::vector<std::string> GameplayPayloads = {
		FProtocolV5::MakeMoveInput(10, 1, 0, 0, 0.25, true, Epoch),
		FProtocolV5::MakeTargetSelect(101, Epoch),
		FProtocolV5::MakeAbilityUse("heroic_strike", 101, Epoch),
		FProtocolV5::MakeLootPickup(501, Epoch),
		FProtocolV5::MakeEmoteSit(Epoch),
		FProtocolV5::MakeItemEquip(0, Epoch),
		FProtocolV5::MakeItemUnequip("weapon", Epoch),
		FProtocolV5::MakeItemUse(1, Epoch),
		FProtocolV5::MakeItemDrop(2, Epoch),
		FProtocolV5::MakeQuestAccept(1000006, "q", Epoch),
		FProtocolV5::MakeQuestAbandon("q", Epoch),
		FProtocolV5::MakeQuestTurnIn(1000006, "q", Epoch),
		FProtocolV5::MakeVendorCatalogRequest(1000200, Epoch),
		FProtocolV5::MakeVendorBuy(1000200, "minor_healing_potion", 1, "req-uuid-1", Epoch),
		FProtocolV5::MakeVendorSell(1000200, 0, 1, "req-uuid-2", Epoch),
		FProtocolV5::MakePortalUse("portal_z1_to_z2", Epoch),
		FProtocolV5::MakeWorldObjectInteract(3000001, Epoch),
		FProtocolV5::MakeCraftRequest(3000008, "craft_minor_healing_potion", Epoch),
		FProtocolV5::MakeChatSend("hello", "zone", Epoch),
		FProtocolV5::MakeChatSend("hello", "say", Epoch),
		FProtocolV5::MakeChatSend("hello", "yell", Epoch),
	};
	for (const std::string& Payload : GameplayPayloads)
	{
		TestTrue(TEXT("Gameplay command serializes zone_epoch"),
			Payload.find("\"zone_epoch\":5") != std::string::npos);
	}
	TestTrue(TEXT("Party ChatSend omits zone_epoch"),
		FProtocolV5::MakeChatSend("p", "party", Epoch).find("zone_epoch") == std::string::npos);
	TestTrue(TEXT("Guild ChatSend omits zone_epoch"),
		FProtocolV5::MakeChatSend("g", "guild", Epoch).find("zone_epoch") == std::string::npos);
	TestEqual(TEXT("ZoneTransferReady payload"),
		FString(UTF8_TO_TCHAR(FProtocolV5::MakeZoneTransferReady(5).c_str())),
		FString(TEXT("{\"type\":\"ZoneTransferReady\",\"transfer_epoch\":5}")));

	// Transfer resets prediction & reconciliation cleanly.
	aethervale::FMovementPredictor Predictor;
	Predictor.Reset({0.0, 0.0, 0.0}, 0.0);
	aethervale::FMoveInputCmd Cmd{};
	Cmd.seq = 1;
	Cmd.forward = 1;
	Cmd.run = true;
	Predictor.ApplyLocalInput(Cmd);
	TestTrue(TEXT("Pending input queued before transfer"), Predictor.PendingCount() == 1);
	Predictor.Reset({-96.0, 14.6, 0.0}, 1.25);
	TestEqual(TEXT("Transfer Reset clears pending prediction inputs"), static_cast<int32>(Predictor.PendingCount()), 0);
	TestNearlyEqual(TEXT("Transfer Reset updates position X"), Predictor.Position().x, -96.0, 1e-4);
	TestNearlyEqual(TEXT("Transfer Reset updates yaw"), Predictor.YawRad(), 1.25, 1e-4);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleProtocolV12EconomyAndErrorsTest,
	"Aethervale.Net.ProtocolV12.RequestIdEconomyResultAndErrors",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleProtocolV12EconomyAndErrorsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace aethervale;

	// 1. request_id uniqueness across relogs & identical retry reuse.
	std::unordered_set<std::string> Seen;
	for (int32 i = 0; i < 64; ++i)
	{
		const std::string Id = FProtocolV5::GenerateEconomyRequestId();
		TestTrue(TEXT("Generated request_id is valid"), FProtocolV5::IsValidRequestId(Id));
		TestTrue(TEXT("Generated request_id is unique"), Seen.insert(Id).second);
	}

	FVendorRequestTracker Tracker;
	const FVendorRequestKey BuyA{EVendorActionKind::Buy, 1000200, "minor_healing_potion", 0, 2};
	const FVendorRequestKey BuyB{EVendorActionKind::Buy, 1000200, "minor_healing_potion", 0, 3};
	const std::string Id1 = Tracker.AcquireRequestId(BuyA);
	Tracker.MarkRetryableFailure();
	TestEqual(TEXT("Identical retry reuses request_id"),
		FString(UTF8_TO_TCHAR(Tracker.AcquireRequestId(BuyA).c_str())),
		FString(UTF8_TO_TCHAR(Id1.c_str())));

	Tracker.MarkRetryableFailure();
	const std::string Id2 = Tracker.AcquireRequestId(BuyB);
	TestNotEqual(TEXT("Different quantity gets fresh request_id"),
		FString(UTF8_TO_TCHAR(Id2.c_str())),
		FString(UTF8_TO_TCHAR(Id1.c_str())));

	Tracker.Complete(Id2);
	const std::string Id3 = Tracker.AcquireRequestId(BuyB);
	TestNotEqual(TEXT("After completion, same item gets fresh request_id"),
		FString(UTF8_TO_TCHAR(Id3.c_str())),
		FString(UTF8_TO_TCHAR(Id2.c_str())));

	// Simulate relog: Clear() does not reset UUID generator.
	Tracker.Clear();
	const std::string IdAfterRelog = Tracker.AcquireRequestId(BuyA);
	TestTrue(TEXT("Relog request_id does not collide with prior session"),
		IdAfterRelog != Id1 && IdAfterRelog != Id2 && IdAfterRelog != Id3);

	// 2. Vendor UI handles EconomyResult (ok & error), persistence_failed, and stale_state quietly.
	FAethervaleVendorCatalogData Cat;
	Cat.NpcEntityId = 1000200;
	Cat.NpcName = TEXT("Garrick Ironhand");
	FAethervaleVendorItem Item;
	Item.ItemId = TEXT("minor_healing_potion");
	Item.BuyPrice = 10;
	Item.SellPrice = 4;
	Cat.Items.Add(Item);

	FAethervaleInventoryData Inv;
	Inv.Gold = 100;

	FAethervaleVendorWindowState VendorState;
	VendorState.Open(Cat, Inv);
	TestTrue(TEXT("BeginBuy takes lock"), VendorState.BeginBuy(TEXT("minor_healing_potion")));
	TestTrue(TEXT("EconomyResult ok releases lock"), VendorState.ApplyEconomyResult(TEXT("req-1"), TEXT("ok")));
	TestFalse(TEXT("Vendor unlocked after EconomyResult ok"), VendorState.IsInFlight());
	TestFalse(TEXT("EconomyResult ok is not error"), VendorState.IsStatusError());
	TestEqual(TEXT("EconomyResult ok status"), VendorState.GetStatus(), FString(TEXT("Trade complete.")));

	TestTrue(TEXT("BeginBuy for failure test"), VendorState.BeginBuy(TEXT("minor_healing_potion")));
	TestTrue(TEXT("EconomyResult failure releases lock"), VendorState.ApplyEconomyResult(TEXT("req-2"), TEXT("persistence_failed")));
	TestFalse(TEXT("Vendor unlocked after EconomyResult failure"), VendorState.IsInFlight());
	TestTrue(TEXT("EconomyResult failure marks error"), VendorState.IsStatusError());
	TestTrue(TEXT("persistence_failed is known reason"), FAethervaleVendorWindowState::IsKnownReason(TEXT("persistence_failed")));

	TestTrue(TEXT("BeginBuy for stale_state test"), VendorState.BeginBuy(TEXT("minor_healing_potion")));
	TestTrue(TEXT("stale_state releases lock quietly"), VendorState.ApplyError(TEXT("stale_state"), 0));
	TestFalse(TEXT("Vendor unlocked after stale_state"), VendorState.IsInFlight());
	TestFalse(TEXT("stale_state is not error status"), VendorState.IsStatusError());
	TestTrue(TEXT("stale_state leaves status empty"), VendorState.GetStatus().IsEmpty());

	// 3. UAethervaleNetSubsystem handling of stale_state, persistence_failed, and character_has_economy.
	UGameInstance* GI = NewObject<UGameInstance>(GetTransientPackage());
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(GI);
	if (!TestNotNull(TEXT("Net subsystem created"), Net))
	{
		return false;
	}
	TArray<FString> Errors;
	TArray<FString> Codes;
	Net->OnServerError.AddLambda([&Errors](const FString& M) { Errors.Add(M); });
	Net->OnServerErrorCode.AddLambda([&Codes](const FString& C, int32) { Codes.Add(C); });

	// stale_state: broadcasts OnServerErrorCode quietly, does NOT broadcast OnServerError.
	Net->ProcessServerPayload(TEXT("{\"type\":\"Error\",\"zone_epoch\":0,\"code\":\"stale_state\",\"message\":\"stale zone_epoch\"}"));
	TestEqual(TEXT("stale_state emits error code"), Codes.Num(), 1);
	TestEqual(TEXT("stale_state code matches"), Codes[0], FString(TEXT("stale_state")));
	TestEqual(TEXT("stale_state does not emit noisy OnServerError"), Errors.Num(), 0);

	// persistence_failed: emits both code and user-facing message.
	Net->ProcessServerPayload(TEXT("{\"type\":\"Error\",\"zone_epoch\":0,\"code\":\"persistence_failed\",\"message\":\"db write failed\"}"));
	TestEqual(TEXT("persistence_failed emits error code"), Codes.Num(), 2);
	TestEqual(TEXT("persistence_failed emits user-facing message"), Errors.Num(), 1);
	TestTrue(TEXT("persistence_failed message explains nothing changed"),
		Errors[0].Contains(TEXT("Nothing was changed")));

	// character_has_economy: emits user-facing character-delete reject message.
	Errors.Reset();
	Net->ProcessServerPayload(TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"delete\",\"reason\":\"character_has_economy\"}"));
	TestEqual(TEXT("character_has_economy emits message"), Errors.Num(), 1);
	TestTrue(TEXT("character_has_economy mentions auctions or mail"),
		Errors[0].Contains(TEXT("auctions")) && Errors[0].Contains(TEXT("mail")));

	return true;
}


namespace AethervaleVendorReconnectTest
{
	struct FLoopback
	{
		ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
		FSocket* Listener = nullptr;
		FSocket* Peer = nullptr;
		UAethervaleNetSubsystem* Net = nullptr;

		FLoopback() = default;
		FLoopback(const FLoopback&) = delete;
		FLoopback& operator=(const FLoopback&) = delete;

		~FLoopback()
		{
			ClosePeer();
			if (Net) { Net->Disconnect(); }
			if (Listener && Sockets)
			{
				Listener->Close();
				Sockets->DestroySocket(Listener);
			}
		}

		void ClosePeer()
		{
			if (Peer && Sockets)
			{
				Peer->Close();
				Sockets->DestroySocket(Peer);
				Peer = nullptr;
			}
		}

		bool Start()
		{
			if (!Sockets) { return false; }
			TSharedRef<FInternetAddr> Addr = Sockets->CreateInternetAddr();
			Listener = Sockets->CreateSocket(NAME_Stream, TEXT("AethervaleVendorTestListener"), Addr->GetProtocolType());
			if (!Listener) { return false; }
			FIPv4Address Ip;
			FIPv4Address::Parse(TEXT("127.0.0.1"), Ip);
			Addr->SetIp(Ip.Value);
			Addr->SetPort(0);
			if (!Listener->Bind(*Addr) || !Listener->Listen(4)) { return false; }
			Net = NewObject<UAethervaleNetSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
			return Connect();
		}

		bool Connect()
		{
			ClosePeer();
			if (!Net->ConnectToServer(TEXT("127.0.0.1"), Listener->GetPortNo())) { return false; }
			Peer = Listener->Accept(TEXT("AethervaleVendorTestPeer"));
			if (!Peer) { return false; }
			Peer->SetNonBlocking(true);
			return true;
		}

		void Login(int64 CharacterId)
		{
			Net->ProcessServerPayload(TEXT("{\"type\":\"AuthOk\",\"account_id\":42,\"email\":\"hero@aethervale.test\",\"max_characters\":5,\"characters\":[]}"));
			const FString Json = FString::Printf(
				TEXT("{\"type\":\"LoginOk\",\"character_id\":%lld,\"entity_id\":101,\"zone_id\":1,\"transfer_epoch\":0}"),
				static_cast<long long>(CharacterId));
			Net->ProcessServerPayload(Json);
		}

		TArray<FString> TakeVendorRequests()
		{
			TArray<FString> Requests;
			if (!Peer) { return Requests; }
			std::vector<uint8_t> Buffer;
			for (int32 Attempt = 0; Attempt < 10; ++Attempt)
			{
				uint32 Pending = 0;
				while (Peer->HasPendingData(Pending) && Pending > 0)
				{
					uint8 Chunk[4096];
					int32 Read = 0;
					if (!Peer->Recv(Chunk, static_cast<int32>(sizeof(Chunk)), Read) || Read <= 0) { break; }
					Buffer.insert(Buffer.end(), Chunk, Chunk + Read);
				}
				const aethervale::FFrameDecodeResult Decoded = aethervale::FProtocolV5::DecodeFrames(Buffer);
				for (const std::string& Payload : Decoded.payloads)
				{
					const FString Text(UTF8_TO_TCHAR(Payload.c_str()));
					if (Text.Contains(TEXT("\"VendorBuy\"")) || Text.Contains(TEXT("\"VendorSell\"")))
					{
						Requests.Add(Text);
					}
				}
				if (Requests.Num() > 0) { break; }
				FPlatformProcess::Sleep(0.005f);
			}
			return Requests;
		}
	};
}

IMPLEMENT_COMPLEX_AUTOMATION_TEST(
	FAethervaleProtocolV12VendorReconnectTest,
	"Aethervale.Net.ProtocolV12.VendorRequestSurvivesReconnect",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

void FAethervaleProtocolV12VendorReconnectTest::GetTests(TArray<FString>& OutBeautifiedNames, TArray<FString>& OutTestCommands) const
{
	OutBeautifiedNames.Add(TEXT("SameCharacter"));
	OutTestCommands.Add(TEXT("same"));
	OutBeautifiedNames.Add(TEXT("DifferentCharacter"));
	OutTestCommands.Add(TEXT("different"));
	OutBeautifiedNames.Add(TEXT("AfterEconomyResult"));
	OutTestCommands.Add(TEXT("completed"));
}

bool FAethervaleProtocolV12VendorReconnectTest::RunTest(const FString& Parameters)
{
	AethervaleVendorReconnectTest::FLoopback Loop;
	if (!TestTrue(TEXT("Loopback connection opens"), Loop.Start())) { return false; }
	UAethervaleNetSubsystem* Net = Loop.Net;
	Loop.Login(7);

	TestTrue(TEXT("Initial buy is sent"), Net->SendVendorBuy(1000200, TEXT("minor_healing_potion"), 2));
	const FString OriginalId = Net->GetLastVendorRequestId();
	const std::string OriginalIdUtf8(TCHAR_TO_UTF8(*OriginalId));
	const FString OriginalPayload = UTF8_TO_TCHAR(aethervale::FProtocolV5::MakeVendorBuy(
		1000200, "minor_healing_potion", 2, OriginalIdUtf8, 0).c_str());
	TArray<FString> Sent = Loop.TakeVendorRequests();
	if (TestEqual(TEXT("Server receives initial buy"), Sent.Num(), 1))
	{
		TestEqual(TEXT("Server receives expected buy payload"), Sent[0], OriginalPayload);
	}
	TestEqual(TEXT("Buy is in flight"), FString(UTF8_TO_TCHAR(Net->GetVendorRequestTracker().InFlightRequestId().c_str())), OriginalId);

	auto Complete = [&](const FString& Id)
	{
		return Net->ProcessServerPayload(FString::Printf(
			TEXT("{\"type\":\"EconomyResult\",\"request_id\":\"%s\",\"status\":\"ok\"}"), *Id));
	};

	if (Parameters == TEXT("completed"))
	{
		TestTrue(TEXT("EconomyResult parses"), Complete(OriginalId));
		TestTrue(TEXT("EconomyResult clears the request"), Net->GetVendorRequestTracker().Size() == 0);
		TestTrue(TEXT("Identical later buy is sent"), Net->SendVendorBuy(1000200, TEXT("minor_healing_potion"), 2));
		const FString LaterId = Net->GetLastVendorRequestId();
		TestTrue(TEXT("Identical later buy after EconomyResult gets a new id"), LaterId != OriginalId);
		Complete(LaterId);

		// Also check the completed case across a reconnect.
		Net->Disconnect();
		if (!TestTrue(TEXT("Reconnects"), Loop.Connect())) { return false; }
		Loop.Login(7);
		TestTrue(TEXT("Buy after completed reconnect is sent"), Net->SendVendorBuy(1000200, TEXT("minor_healing_potion"), 2));
		const FString AfterReconnect = Net->GetLastVendorRequestId();
		TestTrue(TEXT("Completed buy is not reused after reconnect"), AfterReconnect != OriginalId && AfterReconnect != LaterId);
		return true;
	}

	Net->Disconnect();
	TestEqual(TEXT("Disconnect marks the buy retryable"),
		FString(UTF8_TO_TCHAR(Net->GetVendorRequestTracker().RetryableRequestId().c_str())), OriginalId);
	TestEqual(TEXT("Disconnect retains the exact payload"),
		FString(UTF8_TO_TCHAR(Net->GetVendorRequestTracker().Payload(OriginalIdUtf8).c_str())), OriginalPayload);

	if (!TestTrue(TEXT("Reconnects"), Loop.Connect())) { return false; }
	TestTrue(TEXT("Reconnect does not automatically resend the buy"), Loop.TakeVendorRequests().Num() == 0);
	// An error during reconnect, before entering the world, must not discard the retained request.
	Net->ProcessServerPayload(TEXT("{\"type\":\"Error\",\"code\":\"bad_message\",\"message\":\"unrelated reconnect error\"}"));
	Loop.Login(Parameters == TEXT("different") ? 8 : 7);

	if (Parameters == TEXT("different"))
	{
		TestTrue(TEXT("Different character clears the previous request"), Net->GetVendorRequestTracker().Size() == 0);
		TestTrue(TEXT("Different character buy is sent"), Net->SendVendorBuy(1000200, TEXT("minor_healing_potion"), 2));
		TestTrue(TEXT("Different character gets a new request_id"), Net->GetLastVendorRequestId() != OriginalId);
		return true;
	}

	// A different request gets a new id, without discarding the original unresolved buy.
	TestTrue(TEXT("Different buy is sent"), Net->SendVendorBuy(1000200, TEXT("minor_healing_potion"), 3));
	const FString DifferentId = Net->GetLastVendorRequestId();
	TestTrue(TEXT("Different quantity gets a new request_id"), DifferentId != OriginalId);
	Complete(DifferentId);
	Loop.TakeVendorRequests();

	TestTrue(TEXT("Identical buy is resent"), Net->SendVendorBuy(1000200, TEXT("minor_healing_potion"), 2));
	TestEqual(TEXT("Identical buy after same-character reconnect reuses request_id"), Net->GetLastVendorRequestId(), OriginalId);
	Sent = Loop.TakeVendorRequests();
	if (TestEqual(TEXT("Server receives one retried buy"), Sent.Num(), 1))
	{
		TestEqual(TEXT("Retried buy has the identical payload"), Sent[0], OriginalPayload);
	}

	// Returning to character select and explicitly resending also keeps the original id.
	Net->ProcessServerPayload(TEXT("{\"type\":\"ReturnedToCharacterSelect\",\"max_characters\":5,\"characters\":[]}"));
	Loop.Login(7);
	TestTrue(TEXT("Explicit resend is sent"), Net->ResendPendingVendorRequest());
	TestEqual(TEXT("Explicit resend reuses request_id"), Net->GetLastVendorRequestId(), OriginalId);

	Complete(OriginalId);
	TestFalse(TEXT("Nothing remains to resend after EconomyResult"), Net->ResendPendingVendorRequest());
	TestTrue(TEXT("New buy after completion is sent"), Net->SendVendorBuy(1000200, TEXT("minor_healing_potion"), 2));
	TestTrue(TEXT("Identical buy after EconomyResult gets a new id"), Net->GetLastVendorRequestId() != OriginalId);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleProtocolV12VendorErrorCorrelationTest,
	"Aethervale.Net.ProtocolV12.VendorErrorCorrelation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleProtocolV12VendorErrorCorrelationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	AethervaleVendorReconnectTest::FLoopback Loop;
	if (!TestTrue(TEXT("Loopback connection opens"), Loop.Start())) { return false; }
	UAethervaleNetSubsystem* Net = Loop.Net;
	Loop.Login(7);

	auto SendError = [&](const TCHAR* Code, const FString& RequestId, bool bZone)
	{
		FString Json = FString::Printf(TEXT("{\"type\":\"Error\",\"code\":\"%s\",\"message\":\"test error\""), Code);
		if (bZone) { Json += TEXT(",\"zone_epoch\":0"); }
		if (!RequestId.IsEmpty())
		{
			Json += FString::Printf(TEXT(",\"request_id\":\"%s\""), *RequestId);
		}
		Json += TEXT("}");
		TestTrue(TEXT("Error parses"), Net->ProcessServerPayload(Json));
	};
	auto Has = [&](const FString& Id)
	{
		const FTCHARToUTF8 Utf8(*Id);
		return !Net->GetVendorRequestTracker().Payload(
			std::string_view(Utf8.Get(), static_cast<size_t>(Utf8.Length()))).empty();
	};

	TestTrue(TEXT("Buy is sent"), Net->SendVendorBuy(1000200, TEXT("minor_healing_potion"), 2));
	const FString BuyId = Net->GetLastVendorRequestId();

	// Unrelated and uncorrelated errors during a buy leave the entry intact.
	SendError(TEXT("not_in_party"), FString(), false);
	TestTrue(TEXT("Party error mid-buy keeps the pending entry"), Has(BuyId));
	SendError(TEXT("sold_out"), TEXT("another-request"), true);
	TestTrue(TEXT("Vendor error for a different request_id keeps the entry"), Has(BuyId));
	for (const TCHAR* Code : { TEXT("sold_out"), TEXT("insufficient_gold"), TEXT("bad_message"),
		TEXT("stale_state"), TEXT("persistence_failed") })
	{
		SendError(Code, FString(), true);
		TestTrue(FString::Printf(TEXT("%s without request_id keeps the entry"), Code), Has(BuyId));
	}
	TestEqual(TEXT("Uncorrelated persistence_failed does not change in-flight state"),
		FString(UTF8_TO_TCHAR(Net->GetVendorRequestTracker().InFlightRequestId().c_str())), BuyId);

	// Errors after reconnect also leave the retained request intact.
	Net->Disconnect();
	if (!TestTrue(TEXT("Reconnects"), Loop.Connect())) { return false; }
	Loop.Login(7);
	SendError(TEXT("not_in_party"), FString(), false);
	SendError(TEXT("insufficient_gold"), FString(), true);
	TestTrue(TEXT("Errors after reconnect keep the pending entry"), Has(BuyId));

	TestTrue(TEXT("Identical buy retry is sent"), Net->SendVendorBuy(1000200, TEXT("minor_healing_potion"), 2));
	TestEqual(TEXT("Identical retry reuses the same id"), Net->GetLastVendorRequestId(), BuyId);

	// Matching errors clear only their own request.
	TestTrue(TEXT("Sell is sent"), Net->SendVendorSell(1000200, 0, 1));
	const FString SellId = Net->GetLastVendorRequestId();
	TestTrue(TEXT("Sell has a different id"), SellId != BuyId);

	SendError(TEXT("insufficient_gold"), BuyId, true);
	TestFalse(TEXT("Vendor error with matching request_id clears that buy"), Has(BuyId));
	TestTrue(TEXT("Matching buy error leaves the other pending sell"), Has(SellId));

	SendError(TEXT("persistence_failed"), SellId, true);
	TestTrue(TEXT("Matching persistence_failed keeps the sell retryable"), Has(SellId));
	TestTrue(TEXT("Identical sell retry is sent"), Net->SendVendorSell(1000200, 0, 1));
	TestEqual(TEXT("Sell retry reuses its id"), Net->GetLastVendorRequestId(), SellId);

	SendError(TEXT("stale_state"), SellId, true);
	TestFalse(TEXT("Matching stale_state clears the sell"), Has(SellId));
	TestTrue(TEXT("No vendor requests remain"), Net->GetVendorRequestTracker().Size() == 0);

	TestTrue(TEXT("New buy after final error is sent"), Net->SendVendorBuy(1000200, TEXT("minor_healing_potion"), 2));
	TestTrue(TEXT("New buy gets a new id"), Net->GetLastVendorRequestId() != BuyId);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleProtocolV12EconomyConflictTest,
	"Aethervale.Net.ProtocolV12.EconomyConflict",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleProtocolV12EconomyConflictTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	AethervaleVendorReconnectTest::FLoopback Loop;
	if (!TestTrue(TEXT("Loopback connection opens"), Loop.Start())) { return false; }
	UAethervaleNetSubsystem* Net = Loop.Net;
	Loop.Login(7);

	TArray<FString> Errors;
	TArray<FString> Codes;
	const FDelegateHandle ErrorHandle = Net->OnServerError.AddLambda([&Errors](const FString& M) { Errors.Add(M); });
	const FDelegateHandle CodeHandle = Net->OnServerErrorCode.AddLambda([&Codes](const FString& C, int32) { Codes.Add(C); });

	auto Conflict = [&](const FString& Id)
	{
		FString Json = TEXT("{\"type\":\"Error\",\"zone_epoch\":0,\"code\":\"economy_conflict\",\"message\":\"CAS conflict\"");
		if (!Id.IsEmpty()) { Json += FString::Printf(TEXT(",\"request_id\":\"%s\""), *Id); }
		Json += TEXT("}");
		TestTrue(TEXT("economy_conflict parses"), Net->ProcessServerPayload(Json));
	};
	auto Utf8 = [](const std::string& Value) { return FString(UTF8_TO_TCHAR(Value.c_str())); };
	const auto& Tracker = Net->GetVendorRequestTracker();

	TestTrue(TEXT("Buy is sent"), Net->SendVendorBuy(1000200, TEXT("minor_healing_potion"), 2));
	const FString BuyId = Net->GetLastVendorRequestId();
	const std::string BuyKey(TCHAR_TO_UTF8(*BuyId));
	const std::string BuyPayload = Tracker.Payload(BuyKey);
	TestEqual(TEXT("Server receives initial buy"), Loop.TakeVendorRequests().Num(), 1);

	Conflict(TEXT("another-request"));
	Conflict(FString());
	TestTrue(TEXT("Non-matching economy_conflict keeps the entry"), Tracker.Size() == 1);
	TestEqual(TEXT("Non-matching economy_conflict leaves the buy in flight"), Utf8(Tracker.InFlightRequestId()), BuyId);
	TestTrue(TEXT("Non-matching economy_conflict marks nothing retryable"), Tracker.RetryableRequestId().empty());
	TestTrue(TEXT("Non-matching economy_conflict keeps the payload"), Tracker.Payload(BuyKey) == BuyPayload);

	Errors.Reset();
	Codes.Reset();
	Conflict(BuyId);
	TestTrue(TEXT("Matching economy_conflict keeps the entry"), Tracker.Size() == 1);
	TestEqual(TEXT("Matching economy_conflict makes the buy retryable"), Utf8(Tracker.RetryableRequestId()), BuyId);
	TestTrue(TEXT("Matching economy_conflict ends in-flight state"), Tracker.InFlightRequestId().empty());
	TestTrue(TEXT("Matching economy_conflict keeps the payload"), Tracker.Payload(BuyKey) == BuyPayload);
	TestTrue(TEXT("economy_conflict does not automatically resend"), Loop.TakeVendorRequests().Num() == 0);
	if (TestEqual(TEXT("economy_conflict emits one user message"), Errors.Num(), 1))
	{
		TestEqual(TEXT("economy_conflict user message"), Errors[0], FString(TEXT("The merchant was busy. Please try again.")));
	}
	if (TestEqual(TEXT("economy_conflict emits one error code"), Codes.Num(), 1))
	{
		TestEqual(TEXT("economy_conflict remains distinct from persistence_failed"), Codes[0], FString(TEXT("economy_conflict")));
	}

	FAethervaleVendorCatalogData Cat;
	Cat.NpcEntityId = 1000200;
	FAethervaleVendorItem Item;
	Item.ItemId = TEXT("minor_healing_potion");
	Item.BuyPrice = 10;
	Cat.Items.Add(Item);
	FAethervaleInventoryData Inv;
	Inv.Gold = 100;
	FAethervaleVendorWindowState VendorState;
	VendorState.Open(Cat, Inv);
	TestTrue(TEXT("Vendor begins buy"), VendorState.BeginBuy(TEXT("minor_healing_potion")));
	TestTrue(TEXT("Vendor handles economy_conflict"), VendorState.ApplyError(TEXT("economy_conflict"), 0));
	TestFalse(TEXT("economy_conflict unlocks the vendor window"), VendorState.IsInFlight());
	TestEqual(TEXT("Vendor shows economy_conflict message"), VendorState.GetStatus(),
		FString(TEXT("The merchant was busy. Please try again.")));

	TestTrue(TEXT("Identical buy retry is sent"), Net->SendVendorBuy(1000200, TEXT("minor_healing_potion"), 2));
	TestEqual(TEXT("Retry after economy_conflict reuses request_id"), Net->GetLastVendorRequestId(), BuyId);
	const TArray<FString> Sent = Loop.TakeVendorRequests();
	if (TestEqual(TEXT("Server receives one retried buy"), Sent.Num(), 1))
	{
		TestEqual(TEXT("Retried buy has the original payload"), Sent[0], Utf8(BuyPayload));
	}

	TestTrue(TEXT("Sell is sent"), Net->SendVendorSell(1000200, 0, 1));
	const FString SellId = Net->GetLastVendorRequestId();
	Conflict(SellId);
	TestEqual(TEXT("Matching economy_conflict makes the sell retryable"), Utf8(Tracker.RetryableRequestId()), SellId);
	TestEqual(TEXT("economy_conflict for the sell leaves the buy in flight"), Utf8(Tracker.InFlightRequestId()), BuyId);
	TestTrue(TEXT("Explicit resend is sent"), Net->ResendPendingVendorRequest());
	TestEqual(TEXT("Explicit resend after economy_conflict reuses request_id"), Net->GetLastVendorRequestId(), SellId);

	Net->ProcessServerPayload(FString::Printf(
		TEXT("{\"type\":\"EconomyResult\",\"request_id\":\"%s\",\"status\":\"ok\"}"), *BuyId));
	Net->ProcessServerPayload(FString::Printf(
		TEXT("{\"type\":\"EconomyResult\",\"request_id\":\"%s\",\"status\":\"ok\"}"), *SellId));
	TestTrue(TEXT("Successful retries complete the entries"), Tracker.Size() == 0);

	Net->OnServerError.Remove(ErrorHandle);
	Net->OnServerErrorCode.Remove(CodeHandle);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
