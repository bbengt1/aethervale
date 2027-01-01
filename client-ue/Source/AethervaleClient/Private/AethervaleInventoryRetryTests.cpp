#if WITH_DEV_AUTOMATION_TESTS

#include "AethervaleNetSubsystem.h"
#include "Engine/GameInstance.h"
#include "HAL/PlatformProcess.h"
#include "IPAddress.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#include "UObject/Package.h"
#include "Misc/AutomationTest.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "ProtocolV5.h"

namespace AethervaleInventoryRetryTest
{
	struct FLoopback
	{
		ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
		FSocket* Listener = nullptr;
		FSocket* Peer = nullptr;
		UAethervaleNetSubsystem* Net = nullptr;
		std::vector<uint8_t> Buffer;
		TArray<FString> Errors;
		int32 ErrorCodeCount = 0;
		int32 RequestErrorCount = 0;
		int32 CraftFailureCount = 0;
		TMap<FString, FString> RequestIds;

		static FString Field(const FString& Json, const TCHAR* Name)
		{
			TSharedPtr<FJsonObject> Obj;
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
			FString Value;
			if (FJsonSerializer::Deserialize(Reader, Obj) && Obj.IsValid())
			{
				Obj->TryGetStringField(Name, Value);
			}
			return Value;
		}

		FLoopback() = default;
		FLoopback(const FLoopback&) = delete;
		FLoopback& operator=(const FLoopback&) = delete;

		~FLoopback()
		{
			if (Net)
			{
				Net->OnServerError.Clear();
				Net->OnServerErrorCode.Clear();
				Net->OnServerRequestError.Clear();
				Net->OnCraftResult.Clear();
				Net->Disconnect();
			}
			ClosePeer();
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
			Buffer.clear();
		}

		bool Start()
		{
			if (!Sockets) { return false; }
			TSharedRef<FInternetAddr> Addr = Sockets->CreateInternetAddr();
			Listener = Sockets->CreateSocket(NAME_Stream, TEXT("AethervaleInventoryRetryListener"), Addr->GetProtocolType());
			if (!Listener) { return false; }
			FIPv4Address Ip;
			FIPv4Address::Parse(TEXT("127.0.0.1"), Ip);
			Addr->SetIp(Ip.Value);
			Addr->SetPort(0);
			if (!Listener->Bind(*Addr) || !Listener->Listen(4)) { return false; }
			Net = NewObject<UAethervaleNetSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
			Net->OnServerError.AddLambda([this](const FString& Message) { Errors.Add(Message); });
			Net->OnServerErrorCode.AddLambda([this](const FString&, int32) { ++ErrorCodeCount; });
			Net->OnServerRequestError.AddLambda([this](const FString&, const FString&) { ++RequestErrorCount; });
			Net->OnCraftResult.AddLambda([this](const FAethervaleCraftResult& Result) { if (!Result.bSuccess) { ++CraftFailureCount; } });
			if (!Connect()) { return false; }
			Net->ProcessServerPayload(TEXT("{\"type\":\"LoginOk\",\"character_id\":7,\"entity_id\":101,\"zone_id\":1,\"transfer_epoch\":0}"));
			Net->ProcessServerPayload(TEXT("{\"type\":\"WorldObjectSync\",\"zone_epoch\":0,\"zone_id\":1,\"objects\":[{\"object_id\":3000001,\"kind\":\"harvest_node\",\"state\":\"ready\"},{\"object_id\":3000002,\"kind\":\"door\",\"state\":\"closed\"}]}"));
			FPlatformProcess::Sleep(0.005f);
			Take(false);
			return true;
		}

		bool Connect()
		{
			ClosePeer();
			if (!Net->ConnectToServer(TEXT("127.0.0.1"), Listener->GetPortNo())) { return false; }
			Peer = Listener->Accept(TEXT("AethervaleInventoryRetryPeer"));
			if (!Peer) { return false; }
			Peer->SetNonBlocking(true);
			return true;
		}

		TArray<FString> Take(bool bExpectData = true)
		{
			TArray<FString> Requests;
			if (!Peer) { return Requests; }
			for (int32 Attempt = 0; Attempt < (bExpectData ? 20 : 2); ++Attempt)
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
					const auto Type = aethervale::FProtocolV5::ExtractMessageType(Payload);
					if (Type.has_value() && (*Type == "Hello" || *Type == "Ping")) { continue; }
					const FString Captured(UTF8_TO_TCHAR(Payload.c_str()));
					RequestIds.Add(Field(Captured, TEXT("type")), Field(Captured, TEXT("request_id")));
					Requests.Add(Captured);
				}
				if (Requests.Num() > 0) { break; }
				FPlatformProcess::Sleep(0.005f);
			}
			return Requests;
		}

		void Error(const TCHAR* Code, const TCHAR* Message = TEXT("request failed"))
		{
			Net->ProcessServerPayload(FString::Printf(
				TEXT("{\"type\":\"Error\",\"zone_epoch\":%llu,\"code\":\"%s\",\"message\":\"%s\"}"),
				static_cast<unsigned long long>(Net->GetCurrentZoneEpoch()), Code, Message));
		}

		void ConflictFor(const TCHAR* Command, const FString& RequestId, bool bIncludeRequestId = true)
		{
			TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetStringField(TEXT("type"), TEXT("Error"));
			Obj->SetNumberField(TEXT("zone_epoch"), static_cast<double>(Net->GetCurrentZoneEpoch()));
			Obj->SetStringField(TEXT("code"), TEXT("economy_conflict"));
			Obj->SetStringField(TEXT("message"), TEXT("economy operation already in flight"));
			Obj->SetStringField(TEXT("command"), Command);
			if (bIncludeRequestId)
			{
				Obj->SetStringField(TEXT("request_id"), RequestId);
			}
			FString Json;
			const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Json);
			FJsonSerializer::Serialize(Obj, Writer);
			Net->ProcessServerPayload(Json);
		}

		void Conflict(const TCHAR* Command)
		{
			const FString* Id = RequestIds.Find(FString(Command));
			ConflictFor(Command, Id ? *Id : FString());
		}

		bool Silent() const { return Errors.Num() == 0 && ErrorCodeCount == 0 && RequestErrorCount == 0; }
	};

	bool SendAction(UAethervaleNetSubsystem* Net, int32 Index)
	{
		switch (Index)
		{
		case 0: return Net->SendLootPickup(2000001);
		case 1: return Net->SendItemEquip(1);
		case 2: return Net->SendItemUnequip(TEXT("weapon"));
		case 3: return Net->SendItemUse(2);
		case 4: return Net->SendItemDrop(3);
		case 5: return Net->SendWorldObjectInteract(3000001);
		case 6: return Net->SendCraftRequest(3000008, TEXT("craft_minor_healing_potion"));
		case 7: return Net->SendQuestTurnIn(1000006, TEXT("training_grounds"));
		default: return false;
		}
	}

	void Succeed(UAethervaleNetSubsystem* Net, int32 Index)
	{
		if (Index == 6)
		{
			Net->ProcessServerPayload(TEXT("{\"type\":\"CraftResult\",\"success\":true,\"recipe_id\":\"craft_minor_healing_potion\",\"output_item_id\":\"minor_healing_potion\",\"output_quantity\":2}"));
		}
		Net->ProcessServerPayload(TEXT("{\"type\":\"InventorySync\",\"gold\":10,\"bag_capacity\":16,\"bag\":[],\"equipment\":{},\"stats\":{}}"));
	}
}

#define AETHERVALE_INVENTORY_TEST(ClassName, TestName) \
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(ClassName, TestName, EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

AETHERVALE_INVENTORY_TEST(FAethervaleInventoryRetrySuccessTest, "Aethervale.Net.InventoryRetry.FirstConflictSilentAndRetrySucceeds")
bool FAethervaleInventoryRetrySuccessTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace AethervaleInventoryRetryTest;
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback opens"), Loop.Start())) { return false; }
	UAethervaleNetSubsystem* Net = Loop.Net;
	for (int32 Index = 0; Index < 8; ++Index)
	{
		TestTrue(TEXT("Initial action sent"), SendAction(Net, Index));
		const TArray<FString> Initial = Loop.Take();
		if (!TestEqual(TEXT("Server receives initial action"), Initial.Num(), 1)) { return false; }
		const FString InitialId = FLoopback::Field(Initial[0], TEXT("request_id"));
		const FTCHARToUTF8 InitialIdUtf8(*InitialId);
		TestTrue(TEXT("Initial action has a valid request id"), aethervale::FProtocolV5::IsValidRequestId(
			std::string_view(InitialIdUtf8.Get(), static_cast<size_t>(InitialIdUtf8.Length()))));

		const TCHAR* Commands[] = {
			TEXT("LootPickup"), TEXT("ItemEquip"), TEXT("ItemUnequip"), TEXT("ItemUse"),
			TEXT("ItemDrop"), TEXT("WorldObjectInteract"), TEXT("CraftRequest"), TEXT("QuestTurnIn")
		};
		Loop.Conflict(Commands[Index]);
		TestTrue(TEXT("First conflict emits no UI error"), Loop.Silent());
		TestTrue(TEXT("One retry is scheduled"), Net->GetPendingInventoryRetryCount() == 1);
		TestEqual(TEXT("Retry delay is 250 ms"), Net->GetInventoryRetryRemainingMs(), 250.0);

		Net->PollNetwork(0.125f);
		TestTrue(TEXT("No retry before 250 ms"), Loop.Take(false).Num() == 0);
		TestEqual(TEXT("125 ms remain"), Net->GetInventoryRetryRemainingMs(), 125.0);
		Net->PollNetwork(0.125f);
		const TArray<FString> Retry = Loop.Take();
		if (TestEqual(TEXT("One retry sent at 250 ms"), Retry.Num(), 1))
		{
			TestEqual(TEXT("Retry has the identical payload"), Retry[0], Initial[0]);
		}
		Succeed(Net, Index);
		TestTrue(TEXT("Successful retry emits no error"), Loop.Silent());
		TestTrue(TEXT("Successful retry leaves no scheduled retry"), Net->GetPendingInventoryRetryCount() == 0);
		Net->PollNetwork(1.0f);
		TestTrue(TEXT("No further retry after success"), Loop.Take(false).Num() == 0);
	}
	return true;
}

AETHERVALE_INVENTORY_TEST(FAethervaleInventoryRetryFailureTest, "Aethervale.Net.InventoryRetry.RetryFailureAndOtherErrorsSurface")
bool FAethervaleInventoryRetryFailureTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace AethervaleInventoryRetryTest;
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback opens"), Loop.Start())) { return false; }
	UAethervaleNetSubsystem* Net = Loop.Net;

	Net->SendItemDrop(3);
	Loop.Take();
	Loop.Conflict(TEXT("ItemDrop"));
	Net->PollNetwork(0.25f);
	TestEqual(TEXT("First retry sent"), Loop.Take().Num(), 1);
	Loop.Conflict(TEXT("ItemDrop"));
	if (TestEqual(TEXT("Second conflict shows one error"), Loop.Errors.Num(), 1))
	{
		TestEqual(TEXT("Normal conflict message"), Loop.Errors[0], FString(TEXT("Couldn't drop that item, a save was still in progress. Try again.")));
	}
	Net->PollNetwork(1.0f);
	TestEqual(TEXT("No second retry"), Loop.Take(false).Num(), 0);

	Loop.Errors.Reset();
	Loop.ErrorCodeCount = 0;
	Loop.RequestErrorCount = 0;
	Net->SendItemUse(1);
	Loop.Take();
	Loop.Error(TEXT("on_cooldown"), TEXT("item is on cooldown"));
	if (TestEqual(TEXT("Non-conflict error surfaces immediately"), Loop.Errors.Num(), 1))
	{
		TestEqual(TEXT("Non-conflict message"), Loop.Errors[0], FString(TEXT("item is on cooldown")));
	}
	Net->PollNetwork(1.0f);
	TestEqual(TEXT("Non-conflict error is not retried"), Loop.Take(false).Num(), 0);

	Loop.Errors.Reset();
	Net->SendItemEquip(1);
	Loop.Take();
	Loop.Conflict(TEXT("ItemEquip"));
	TestEqual(TEXT("First equip conflict is silent"), Loop.Errors.Num(), 0);
	Net->PollNetwork(0.25f);
	TestEqual(TEXT("Equip retry sent"), Loop.Take().Num(), 1);
	Loop.Error(TEXT("empty_slot"), TEXT("slot is empty"));
	if (TestEqual(TEXT("Different error on retry surfaces"), Loop.Errors.Num(), 1))
	{
		TestEqual(TEXT("Retry error message"), Loop.Errors[0], FString(TEXT("slot is empty")));
	}
	Net->PollNetwork(1.0f);
	TestEqual(TEXT("Failed retry is not resent"), Loop.Take(false).Num(), 0);
	return true;
}

AETHERVALE_INVENTORY_TEST(FAethervaleInventoryRetryCancelTest, "Aethervale.Net.InventoryRetry.CancelOnDisconnectLogoutAndZoneChange")
bool FAethervaleInventoryRetryCancelTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace AethervaleInventoryRetryTest;

	for (int32 Case = 0; Case < 5; ++Case)
	{
		FLoopback Loop;
		if (!TestTrue(TEXT("Loopback opens"), Loop.Start())) { return false; }
		UAethervaleNetSubsystem* Net = Loop.Net;
		Net->SendItemDrop(0);
		Loop.Take();
		Loop.Conflict(TEXT("ItemDrop"));
		TestTrue(TEXT("Retry pending before cancellation"), Net->GetPendingInventoryRetryCount() == 1);

		switch (Case)
		{
		case 0:
			Net->Disconnect();
			break;
		case 1:
			Net->ProcessServerPayload(TEXT("{\"type\":\"ZoneTransfer\",\"from_zone_id\":1,\"to_zone_id\":2,\"transfer_reason\":\"portal\",\"transfer_epoch\":1}"));
			break;
		case 2:
			Net->SendAuthLogout();
			break;
		case 3:
			Net->SendReturnToCharacterSelect();
			break;
		default:
			Net->ProcessServerPayload(TEXT("{\"type\":\"ReturnedToCharacterSelect\",\"characters\":[]}"));
			break;
		}
		TestTrue(TEXT("Cancellation clears pending actions"), Net->GetPendingInventoryActionCount() == 0);
		Loop.Take(false);

		if (Case == 0)
		{
			if (!TestTrue(TEXT("Reconnect opens"), Loop.Connect())) { return false; }
			Loop.Take(false);
		}
		Net->PollNetwork(0.5f);
		const TArray<FString> Remaining = Loop.Take(false);
		TestEqual(TEXT("Cancelled action is not resent"), Remaining.Num(), 0);
		TestTrue(TEXT("Cancellation shows no error"), Loop.Silent());
	}
	return true;
}

AETHERVALE_INVENTORY_TEST(FAethervaleInventoryRetryCorrelationTest, "Aethervale.Net.InventoryRetry.Correlation")
bool FAethervaleInventoryRetryCorrelationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace AethervaleInventoryRetryTest;
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback opens"), Loop.Start())) { return false; }
	UAethervaleNetSubsystem* Net = Loop.Net;

	Net->SendItemUse(1);
	const TArray<FString> Use = Loop.Take();
	if (!TestEqual(TEXT("Use sent"), Use.Num(), 1)) { return false; }

	// Correlated vendor conflicts retain the existing manual vendor behavior.
	TestTrue(TEXT("Vendor buy sent"), Net->SendVendorBuy(1000200, TEXT("minor_healing_potion"), 1));
	Loop.Take();
	const FString VendorId = Net->GetLastVendorRequestId();
	Net->ProcessServerPayload(FString::Printf(
		TEXT("{\"type\":\"Error\",\"zone_epoch\":0,\"code\":\"economy_conflict\",\"message\":\"busy\",\"request_id\":\"%s\"}"), *VendorId));
	TestEqual(TEXT("Correlated conflict is shown normally"), Loop.Errors.Num(), 1);
	TestTrue(TEXT("Correlated conflict does not retry inventory"), Net->GetPendingInventoryRetryCount() == 0);

	Loop.ConflictFor(TEXT("WorldObjectInteract"), TEXT("unknown-request"));
	TestEqual(TEXT("Unknown request shows a normal error"), Loop.Errors.Num(), 2);
	TestTrue(TEXT("Unknown request does not retry inventory"), Net->GetPendingInventoryRetryCount() == 0);

	// The vendor purchase completes while the inventory action awaits its response.
	Net->ProcessServerPayload(TEXT("{\"type\":\"EconomyResult\",\"request_id\":\"vendor-2\",\"status\":\"ok\"}"));
	Succeed(Net, 3);
	TestTrue(TEXT("Vendor inventory sync keeps the item use tracked"), Net->GetPendingInventoryActionCount() == 1);

	Net->SendItemDrop(2);
	const TArray<FString> Drop = Loop.Take();
	if (!TestEqual(TEXT("Drop sent"), Drop.Num(), 1)) { return false; }

	Loop.Errors.Reset();
	Loop.ErrorCodeCount = 0;
	Loop.RequestErrorCount = 0;
	Loop.ConflictFor(TEXT("ItemUse"), FLoopback::Field(Use[0], TEXT("request_id")));
	Succeed(Net, 4); // drop succeeds; the waiting use retry must remain
	TestTrue(TEXT("Waiting retry survives another action's acknowledgment"), Net->GetPendingInventoryRetryCount() == 1);
	Net->PollNetwork(0.25f);
	const TArray<FString> Retry = Loop.Take();
	if (TestEqual(TEXT("Only the conflicted action is retried"), Retry.Num(), 1))
	{
		TestEqual(TEXT("Retried action is the one identified by request id"), Retry[0], Use[0]);
	}
	Succeed(Net, 3);
	TestTrue(TEXT("Command-matched retries remain silent on success"), Loop.Silent());

	// Doors toggle, so a generic interaction with a door is never replayed.
	Net->SendWorldObjectInteract(3000002);
	Loop.Take();
	Loop.Conflict(TEXT("WorldObjectInteract"));
	TestEqual(TEXT("Untracked door conflict is shown normally"), Loop.Errors.Num(), 1);
	Net->PollNetwork(0.5f);
	TestEqual(TEXT("Door interaction is not retried"), Loop.Take(false).Num(), 0);

	// Crafting UI also stays silent while a craft retry is pending.
	Loop.Errors.Reset();
	Net->SendCraftRequest(3000008, TEXT("craft_minor_healing_potion"));
	Loop.Take();
	Net->ProcessServerPayload(TEXT("{\"type\":\"CraftResult\",\"success\":false,\"recipe_id\":\"craft_minor_healing_potion\",\"output_quantity\":0,\"error\":\"busy\"}"));
	Loop.Conflict(TEXT("CraftRequest"));
	TestEqual(TEXT("First craft conflict does not show crafting error"), Loop.CraftFailureCount, 0);
	TestEqual(TEXT("First craft conflict does not show error"), Loop.Errors.Num(), 0);
	Net->PollNetwork(0.25f);
	TestEqual(TEXT("Craft retry sent"), Loop.Take().Num(), 1);
	Net->ProcessServerPayload(TEXT("{\"type\":\"CraftResult\",\"success\":false,\"recipe_id\":\"craft_minor_healing_potion\",\"output_quantity\":0,\"error\":\"busy\"}"));
	Loop.Conflict(TEXT("CraftRequest"));
	TestEqual(TEXT("Second craft conflict shows crafting error"), Loop.CraftFailureCount, 1);
	TestEqual(TEXT("Second craft conflict shows error"), Loop.Errors.Num(), 1);
	return true;
}

AETHERVALE_INVENTORY_TEST(FAethervaleInventoryRetryChangedSlotTest, "Aethervale.Net.InventoryRetry.ChangedSlotIsNotRetried")
bool FAethervaleInventoryRetryChangedSlotTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace AethervaleInventoryRetryTest;
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback opens"), Loop.Start())) { return false; }
	UAethervaleNetSubsystem* Net = Loop.Net;
	Net->ProcessServerPayload(TEXT("{\"type\":\"InventorySync\",\"gold\":10,\"bag_capacity\":16,\"bag\":[{\"slot\":0,\"item_id\":\"wolf_pelt\",\"quantity\":1}],\"equipment\":{},\"stats\":{}}"));
	Net->SendItemDrop(0);
	Loop.Take();
	Loop.Conflict(TEXT("ItemDrop"));

	Net->ProcessServerPayload(TEXT("{\"type\":\"EconomyResult\",\"request_id\":\"vendor-1\",\"status\":\"ok\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"InventorySync\",\"gold\":0,\"bag_capacity\":16,\"bag\":[{\"slot\":0,\"item_id\":\"copper_dagger\",\"quantity\":1}],\"equipment\":{},\"stats\":{}}"));
	Net->PollNetwork(0.25f);
	TestEqual(TEXT("Drop is not retried against a different item"), Loop.Take(false).Num(), 0);
	TestEqual(TEXT("Cancelled unsafe retry shows an error"), Loop.Errors.Num(), 1);
	return true;
}

AETHERVALE_INVENTORY_TEST(FAethervaleInventoryRetryRequestIdTest, "Aethervale.Net.InventoryRetry.RequestIdMatching")
bool FAethervaleInventoryRetryRequestIdTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace AethervaleInventoryRetryTest;

	{
		FLoopback Loop;
		if (!TestTrue(TEXT("Loopback opens"), Loop.Start())) { return false; }
		UAethervaleNetSubsystem* Net = Loop.Net;
		Net->SendItemUse(1);
		const TArray<FString> First = Loop.Take();
		Net->SendItemUse(2);
		const TArray<FString> Second = Loop.Take();
		if (!TestEqual(TEXT("First use sent"), First.Num(), 1) || !TestEqual(TEXT("Second use sent"), Second.Num(), 1))
		{
			return false;
		}
		const FString FirstId = FLoopback::Field(First[0], TEXT("request_id"));
		const FString SecondId = FLoopback::Field(Second[0], TEXT("request_id"));
		TestTrue(TEXT("Two use actions have distinct request ids"), !FirstId.IsEmpty() && !SecondId.IsEmpty() && FirstId != SecondId);

		Loop.ConflictFor(TEXT("ItemUse"), SecondId);
		TestTrue(TEXT("Matching conflict is silent"), Loop.Silent());
		TestTrue(TEXT("One retry scheduled"), Net->GetPendingInventoryRetryCount() == 1);
		Net->PollNetwork(0.25f);
		const TArray<FString> Retry = Loop.Take();
		if (TestEqual(TEXT("Only one action is retried"), Retry.Num(), 1))
		{
			TestEqual(TEXT("Only the second use is retried with its original payload"), Retry[0], Second[0]);
			TestEqual(TEXT("Retry keeps the second request id"), FLoopback::Field(Retry[0], TEXT("request_id")), SecondId);
		}
		Net->PollNetwork(0.5f);
		TestEqual(TEXT("First use is not retried"), Loop.Take(false).Num(), 0);
	}

	// 0: no request_id, 1: unknown request_id, 2: command mismatch, 3: missing command.
	for (int32 Case = 0; Case < 4; ++Case)
	{
		FLoopback Loop;
		if (!TestTrue(TEXT("Loopback opens"), Loop.Start())) { return false; }
		UAethervaleNetSubsystem* Net = Loop.Net;
		Net->SendItemUse(1);
		const TArray<FString> Sent = Loop.Take();
		if (!TestEqual(TEXT("Use sent"), Sent.Num(), 1)) { return false; }
		const FString Id = FLoopback::Field(Sent[0], TEXT("request_id"));

		switch (Case)
		{
		case 0: Loop.ConflictFor(TEXT("ItemUse"), FString(), false); break;
		case 1: Loop.ConflictFor(TEXT("ItemUse"), TEXT("unknown-request")); break;
		case 2: Loop.ConflictFor(TEXT("ItemDrop"), Id); break;
		default:
			Net->ProcessServerPayload(FString::Printf(
				TEXT("{\"type\":\"Error\",\"zone_epoch\":0,\"code\":\"economy_conflict\",\"message\":\"busy\",\"request_id\":\"%s\"}"), *Id));
			break;
		}
		if (TestEqual(TEXT("Unmatched conflict shows one normal error"), Loop.Errors.Num(), 1))
		{
			const TCHAR* Expected[] = {
				TEXT("Couldn't use that item, a save was still in progress. Try again."),
				TEXT("Couldn't use that item, a save was still in progress. Try again."),
				TEXT("Couldn't drop that item, a save was still in progress. Try again."),
				TEXT("The merchant was busy. Please try again.")
			};
			TestEqual(TEXT("Normal conflict message"), Loop.Errors[0], FString(Expected[Case]));
		}
		TestTrue(TEXT("Unmatched conflict schedules no retry"), Net->GetPendingInventoryRetryCount() == 0);
		Net->PollNetwork(0.5f);
		TestEqual(TEXT("Unmatched conflict is never replayed"), Loop.Take(false).Num(), 0);
	}
	return true;
}

#undef AETHERVALE_INVENTORY_TEST

#endif // WITH_DEV_AUTOMATION_TESTS
