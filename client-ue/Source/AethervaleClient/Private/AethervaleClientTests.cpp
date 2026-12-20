#include "Misc/AutomationTest.h"
#include "AethervaleCoords.h"
#include "ItemCatalog.h"
#include "ProtocolV5.h"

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

#endif
