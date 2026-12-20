#include "Engine/GameInstance.h"
#include "Misc/AutomationTest.h"

#include "AethervaleCoords.h"
#include "AethervaleNetSubsystem.h"
#include "ItemCatalog.h"
#include "MovementSim.h"
#include "ProtocolV5.h"
#include "RemoteInterpolator.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleCoreBridgeTest,
	"Aethervale.Core.BridgeSmoke",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleCoreBridgeTest::RunTest(const FString& Parameters)
{
	using namespace aethervale;

	const WireVec3 WirePos{12.5, 3.25, -18.0};
	const UnrealVec3 UePos = FAethervaleCoords::WireToUnrealPos(WirePos);
	const WireVec3 RoundTrip = FAethervaleCoords::UnrealToWirePos(UePos);

	TestNearlyEqual(TEXT("Wire X roundtrip"), RoundTrip.x, WirePos.x, 1e-6);
	TestNearlyEqual(TEXT("Wire Y roundtrip"), RoundTrip.y, WirePos.y, 1e-6);
	TestNearlyEqual(TEXT("Wire Z roundtrip"), RoundTrip.z, WirePos.z, 1e-6);
	TestEqual(TEXT("Protocol v0.5 version"), FProtocolV5::PROTOCOL_VERSION, static_cast<uint32_t>(5));
	TestEqual(TEXT("Catalog item count"), static_cast<int32>(FItemCatalog::AllItems().size()), 13);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleMovementReconcileTest,
	"Aethervale.Core.MovementReconciliation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleMovementReconcileTest::RunTest(const FString& Parameters)
{
	using namespace aethervale;

	FMovementPredictor Pred;
	Pred.Reset({0.0, 0.0, 0.0}, 0.0);

	for (uint32_t Seq = 1; Seq <= 4; ++Seq)
	{
		FMoveInputCmd Cmd;
		Cmd.seq = Seq;
		Cmd.forward = 1;
		Cmd.run = true;
		Cmd.yaw_rad = 0.0;
		Cmd.dt = FMovementSim::TICK_DT;
		Pred.ApplyLocalInput(Cmd);
	}

	// Server acknowledges seq 2 at exact 2-tick forward position (z = -0.70 m)
	const FReconcileResult Rec = Pred.Reconcile(2, {0.0, 0.0, -0.70}, 0.0);
	TestEqual(TEXT("Replayed 2 unacked inputs"), Rec.replayed_inputs, 2u);
	TestNearlyEqual(TEXT("Zero prediction error on exact match"), Rec.error_meters, 0.0, 1e-6);
	TestNearlyEqual(TEXT("Final predicted Z is -1.40 m"), Rec.position.z, -1.40, 1e-6);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleRemoteInterpTest,
	"Aethervale.Core.RemoteInterpolation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleRemoteInterpTest::RunTest(const FString& Parameters)
{
	using namespace aethervale;

	FRemoteInterpolator Interp(0.10);
	Interp.PushSnapshot(1.00, {0.0, 0.0, 0.0}, 0.0);
	Interp.PushSnapshot(1.10, {10.0, 2.0, -4.0}, 1.0);

	// Render time = 1.15 - 0.10 = 1.05 (exact midpoint)
	const auto Pose = Interp.Sample(1.15);
	TestTrue(TEXT("Sample returns pose"), Pose.has_value());
	if (Pose.has_value())
	{
		TestNearlyEqual(TEXT("Midpoint X"), Pose->position.x, 5.0, 1e-6);
		TestNearlyEqual(TEXT("Midpoint Y"), Pose->position.y, 1.0, 1e-6);
		TestNearlyEqual(TEXT("Midpoint Z"), Pose->position.z, -2.0, 1e-6);
		TestNearlyEqual(TEXT("Midpoint Yaw"), Pose->yaw_rad, 0.5, 1e-6);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleNetJsonParsingTest,
	"Aethervale.Client.NetJsonParsing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleNetJsonParsingTest::RunTest(const FString& Parameters)
{
	UGameInstance* DummyGI = NewObject<UGameInstance>();
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(DummyGI);
	TestNotNull(TEXT("NetSubsystem instantiated"), Net);
	if (!Net)
	{
		return false;
	}

	int32 GotProto = 0;
	Net->OnWelcome.AddLambda([&GotProto](int32 Proto, const FString&) { GotProto = Proto; });
	TestTrue(TEXT("Welcome parses"), Net->ProcessServerPayload(TEXT("{\"type\":\"Welcome\",\"protocol_version\":5,\"server_version\":\"0.7.0\"}")));
	TestEqual(TEXT("Welcome protocol_version == 5"), GotProto, 5);

	TArray<FAethervaleCharacterSummary> GotChars;
	Net->OnCharacterList.AddLambda([&GotChars](const TArray<FAethervaleCharacterSummary>& List) { GotChars = List; });
	TestTrue(TEXT("CharacterListResult parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"CharacterListResult\",\"characters\":[{\"character_id\":7,\"name\":\"Aldric\",\"class_id\":\"warrior\",\"level\":1,\"zone_id\":1,\"primary_color\":2,\"accent_color\":3}]}")
	));
	TestEqual(TEXT("One character parsed"), GotChars.Num(), 1);
	if (GotChars.Num() == 1)
	{
		TestEqual(TEXT("Character name"), GotChars[0].Name, TEXT("Aldric"));
		TestEqual(TEXT("Character class"), GotChars[0].ClassId, TEXT("warrior"));
	}

	FAethervaleChatEntry GotChat;
	Net->OnChatMessage.AddLambda([&GotChat](const FAethervaleChatEntry& Entry) { GotChat = Entry; });
	TestTrue(TEXT("ChatMessage parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"ChatMessage\",\"channel\":\"zone\",\"sender_name\":\"Aldric\",\"text\":\"Hello UE 5.9!\"}")
	));
	TestEqual(TEXT("Chat text"), GotChat.Text, TEXT("Hello UE 5.9!"));

	return true;
}

#endif
