#if WITH_DEV_AUTOMATION_TESTS

#include "AethervaleCollision.h"
#include "AethervaleNetSubsystem.h"
#include "AethervaleZoneTransferGate.h"
#include "Engine/GameInstance.h"
#include "Misc/AutomationTest.h"
#include "MovementSim.h"
#include "UI/AethervaleMinimap.h"
#include "UI/AethervaleWorldMap.h"
#include "UI/AethervaleWorldMapLayout.h"
#include "UI/AethervaleWorldOverviewCanvas.h"
#include "UObject/Package.h"
#include "ZoneLinks.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleWalkableBordersLinksTest,
	"Aethervale.M20.WalkableBorders.ZoneLinksAndMargin",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleWalkableBordersLinksTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	// 1. Version validation: accept version 1, reject unknown/invalid versions.
	aethervale::FZoneLinks Parsed;
	std::string Err;
	TestTrue(TEXT("Accepts version 1"),
		Parsed.ParseJson("{\"version\":1,\"links\":[{\"id\":\"z1_z2\",\"zone_ids\":[1,2],\"start\":[100,0],\"end\":[140,0],\"width\":8}]}", &Err));
	TestFalse(TEXT("Rejects unknown version 2"), Parsed.ParseJson("{\"version\":2,\"links\":[]}", &Err));
	TestFalse(TEXT("Rejects version 0"), Parsed.ParseJson("{\"version\":0,\"links\":[]}", &Err));
	TestFalse(TEXT("Rejects string version"), Parsed.ParseJson("{\"version\":\"1\",\"links\":[]}", &Err));
	TestFalse(TEXT("Rejects missing version"), Parsed.ParseJson("{\"links\":[]}", &Err));

	// 2. Load repository zone_links.json via FAethervaleCollision.
	aethervale::FZoneLinks Links;
	TestTrue(TEXT("FAethervaleCollision::LoadZoneLinks succeeds"), FAethervaleCollision::LoadZoneLinks(Links));
	TestEqual(TEXT("Loaded 3 corridor links"), static_cast<int32>(Links.Links().size()), 3);

	// 3. Corridor bounds and 0.4 m side margin (8 m width -> |lat| <= 3.6 m).
	TestTrue(TEXT("Z1 east corridor center walkable"), Links.IsWalkable(1, 110.0, 0.0));
	TestTrue(TEXT("Z1 east corridor at +3.6m margin walkable"), Links.IsWalkable(1, 110.0, 3.6));
	TestFalse(TEXT("Z1 east corridor at +3.65m blocked"), Links.IsWalkable(1, 110.0, 3.65));
	TestFalse(TEXT("Z1 closed east edge blocked"), Links.IsWalkable(1, 110.0, 25.0));
	TestTrue(TEXT("Z1 south corridor walkable"), Links.IsWalkable(1, 35.0, -115.0));
	TestTrue(TEXT("Z2 west corridor walkable"), Links.IsWalkable(2, -110.0, 0.0));
	TestTrue(TEXT("Z3 north-west corridor walkable"), Links.IsWalkable(3, -85.0, 115.0));
	TestTrue(TEXT("Z3 north-east corridor walkable"), Links.IsWalkable(3, 90.0, 115.0));

	// 4. Predictor walks smoothly past X=100 into corridor and preserves corridor Reset position.
	aethervale::FMovementPredictor Predictor;
	Predictor.SetZoneLinks(&Links, 1);
	Predictor.Reset({99.5, 0.0, 0.0}, -aethervale::FAethervaleCoords::kPi * 0.5);
	for (uint32_t Seq = 1; Seq <= 30; ++Seq)
	{
		Predictor.ApplyLocalInput({Seq, 1, 0, 0, -aethervale::FAethervaleCoords::kPi * 0.5, true, aethervale::FMovementSim::TICK_DT});
	}
	TestTrue(TEXT("Predictor moved into corridor past X=100"), Predictor.Position().x > 109.0);
	TestTrue(TEXT("Predictor stayed within corridor margin"), FMath::Abs(Predictor.Position().z) <= 3.6 + 1e-4);

	Predictor.SetZoneLinks(&Links, 2);
	Predictor.Reset({-120.0, 14.9, 0.0}, -aethervale::FAethervaleCoords::kPi * 0.5);
	TestNearlyEqual(TEXT("Reset preserves Zone 2 corridor position"), Predictor.Position().x, -120.0, 1e-5);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleWalkableBordersClearedSceneryTest,
	"Aethervale.M20.WalkableBorders.ClearedScenery",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleWalkableBordersClearedSceneryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	// Missing field is valid and clears nothing.
	TArray<FAethervaleClearedSceneryEntry> EmptyEntries;
	TestTrue(TEXT("Zone JSON without cleared_scenery parses cleanly"),
		FAethervaleClearedScenery::ParseFromZoneJson(TEXT("{\"zone_id\":1}"), EmptyEntries));
	TestEqual(TEXT("No cleared entries when field absent"), EmptyEntries.Num(), 0);

	// String IDs in corridor_cleared_props resolve against colliders and skip only those exact props.
	const FString SampleJson = TEXT(
		"{\"zone_id\":1,\"corridor_cleared_props\":[\"z1_pine_012\",\"z1_boulder_040\"],"
		"\"colliders\":["
		"{\"id\":\"z1_pine_012\",\"type\":\"circle\",\"source\":\"scenery:pine\",\"x\":88.5,\"z\":1.25,\"r\":0.45,\"y_min\":0,\"y_max\":6},"
		"{\"id\":\"z1_pine_013\",\"type\":\"circle\",\"source\":\"scenery:pine\",\"x\":89.5,\"z\":1.25,\"r\":0.45,\"y_min\":0,\"y_max\":6},"
		"{\"id\":\"z1_boulder_040\",\"type\":\"circle\",\"source\":\"scenery:boulder\",\"x\":35.1,\"z\":-84.0,\"r\":1.1,\"y_min\":0,\"y_max\":2}"
		"]}");
	TArray<FAethervaleClearedSceneryEntry> Entries;
	TestTrue(TEXT("Sample corridor_cleared_props parses"), FAethervaleClearedScenery::ParseFromZoneJson(SampleJson, Entries));
	TestEqual(TEXT("Parsed 2 cleared scenery entries"), Entries.Num(), 2);

	TestTrue(TEXT("Matches exact cleared pine"), FAethervaleClearedScenery::IsPropCleared(Entries, TEXT("pine"), 88.501, 1.249));
	TestFalse(TEXT("Does not clear different kind at same spot"), FAethervaleClearedScenery::IsPropCleared(Entries, TEXT("boulder"), 88.5, 1.25));
	TestFalse(TEXT("Does not clear nearby uncleared pine"), FAethervaleClearedScenery::IsPropCleared(Entries, TEXT("pine"), 89.5, 1.25));
	TestTrue(TEXT("Matches cleared boulder"), FAethervaleClearedScenery::IsPropCleared(Entries, TEXT("boulder"), 35.1, -84.0));

	// Reject unknown collider ID in corridor_cleared_props.
	TArray<FAethervaleClearedSceneryEntry> BadEntries;
	TestFalse(TEXT("Unknown corridor_cleared_props id fails"),
		FAethervaleClearedScenery::ParseFromZoneJson(TEXT("{\"zone_id\":1,\"corridor_cleared_props\":[\"missing\"],\"colliders\":[]}"), BadEntries));

	// Real repo zone_1.json & zone_2.json load cleared props and FCollisionWorld drops them.
	const TArray<FAethervaleClearedSceneryEntry> Z1Cleared = FAethervaleClearedScenery::LoadForZone(1);
	const TArray<FAethervaleClearedSceneryEntry> Z2Cleared = FAethervaleClearedScenery::LoadForZone(2);
	TestTrue(TEXT("Zone 1 has corridor_cleared_props"), Z1Cleared.Num() > 0);
	TestTrue(TEXT("Zone 2 has corridor_cleared_props"), Z2Cleared.Num() > 0);
	aethervale::FCollisionWorld Z1Col;
	TestTrue(TEXT("Zone 1 collision world loads with corridor_cleared_props filtered"), FAethervaleCollision::LoadZone(1, Z1Col));
	for (const FAethervaleClearedSceneryEntry& Cleared : Z1Cleared)
	{
		const std::string ClearedId(TCHAR_TO_UTF8(*Cleared.Id));
		bool bStillPresent = false;
		for (const aethervale::FCollider& C : Z1Col.Colliders())
		{
			if (C.id == ClearedId) { bStillPresent = true; break; }
		}
		TestFalse(TEXT("Cleared prop collider removed from CollisionWorld"), bStillPresent);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleWalkableBordersHandoffGateTest,
	"Aethervale.M20.WalkableBorders.HandoffGateAndErrors",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleWalkableBordersHandoffGateTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	// 1. Loading gate suppresses movement and interactions until matching epoch completes.
	FAethervaleZoneTransferGate Gate;
	TestTrue(TEXT("Input allowed before transfer"), Gate.CanAcceptMovementInput());
	TestTrue(TEXT("Interaction allowed before transfer"), Gate.CanAcceptInteraction());

	Gate.BeginTransfer(4, TEXT("border"), TEXT("z1_z2"));
	TestTrue(TEXT("Gate is loading after BeginTransfer"), Gate.IsLoading());
	TestFalse(TEXT("Movement suppressed while loading"), Gate.CanAcceptMovementInput());
	TestFalse(TEXT("Interactions suppressed while loading"), Gate.CanAcceptInteraction());
	TestFalse(TEXT("Stale epoch does not lift gate"), Gate.CompleteTransfer(3));
	TestTrue(TEXT("Still loading after stale epoch"), Gate.IsLoading());

	TestTrue(TEXT("Matching epoch lifts gate"), Gate.CompleteTransfer(4));
	TestFalse(TEXT("Not loading after CompleteTransfer"), Gate.IsLoading());
	TestTrue(TEXT("Movement re-enabled after CompleteTransfer"), Gate.CanAcceptMovementInput());
	TestTrue(TEXT("Interactions re-enabled after CompleteTransfer"), Gate.CanAcceptInteraction());

	// 2. Border error codes: in_combat, persistence_failed, zone_loading.
	UGameInstance* GI = NewObject<UGameInstance>(GetTransientPackage());
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(GI);
	if (!TestNotNull(TEXT("Net subsystem created"), Net))
	{
		return false;
	}

	TArray<FString> Codes;
	TArray<FString> Messages;
	Net->OnServerErrorCode.AddLambda([&Codes](const FString& Code, int32) { Codes.Add(Code); });
	Net->OnServerError.AddLambda([&Messages](const FString& Msg) { Messages.Add(Msg); });

	TestTrue(TEXT("in_combat error handled"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"Error\",\"code\":\"in_combat\",\"message\":\"cannot cross a zone border in combat\"}")));
	TestTrue(TEXT("persistence_failed error handled"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"Error\",\"code\":\"persistence_failed\",\"message\":\"save failed\"}")));
	TestTrue(TEXT("zone_loading error handled"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"Error\",\"code\":\"zone_loading\",\"message\":\"zone transfer in progress\"}")));

	TestEqual(TEXT("All 3 error codes broadcast"), Codes.Num(), 3);
	TestEqual(TEXT("First code is in_combat"), Codes[0], FString(TEXT("in_combat")));
	TestEqual(TEXT("Second code is persistence_failed"), Codes[1], FString(TEXT("persistence_failed")));
	TestEqual(TEXT("Third code is zone_loading"), Codes[2], FString(TEXT("zone_loading")));
	// zone_loading is quiet (no chat spam), while in_combat and persistence_failed surface user messages.
	TestEqual(TEXT("in_combat and persistence_failed emit user messages, zone_loading is quiet"), Messages.Num(), 2);
	TestTrue(TEXT("in_combat message mentions combat"), Messages[0].Contains(TEXT("combat")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleWalkableBordersWorldMapLinksTest,
	"Aethervale.M20.WalkableBorders.m20_c2_world_map_links",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleWalkableBordersWorldMapLinksTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FString TerrainDir = FAethervaleWorldMapData::FindTerrainDirectory();
	TestFalse(TEXT("Found protocol/terrain"), TerrainDir.IsEmpty());

	const TArray<FAethervaleWorldZone> Zones = FAethervaleWorldMapData::LoadZonesFromDirectory(TerrainDir);
	const TArray<FAethervaleWorldLink> LoadedLinks = FAethervaleWorldMapData::LoadLinksFromDirectory(TerrainDir);
	TestEqual(TEXT("Exactly 3 links loaded from zone_links.json"), LoadedLinks.Num(), 3);

	TSharedRef<SAethervaleWorldMap::SWorldOverviewCanvas> Canvas = SNew(SAethervaleWorldMap::SWorldOverviewCanvas);
	const TArray<FAethervaleWorldLink>& Links = Canvas->GetLinks();
	const TArray<FAethervaleWorldLink>& ExpectedLinks = FAethervaleWorldMapData::GetLinks();
	if (!TestTrue(TEXT("World overview canvas has corridor links"), Links.Num() > 0))
	{
		return false;
	}
	bool bMatches = Links.Num() == ExpectedLinks.Num();
	for (int32 i = 0; bMatches && i < Links.Num(); ++i)
	{
		const FAethervaleWorldLink& Actual = Links[i];
		const FAethervaleWorldLink& Expected = ExpectedLinks[i];
		bMatches = Actual.Id == Expected.Id
			&& Actual.ZoneIds[0] == Expected.ZoneIds[0]
			&& Actual.ZoneIds[1] == Expected.ZoneIds[1]
			&& Actual.StartWorldXZ == Expected.StartWorldXZ
			&& Actual.EndWorldXZ == Expected.EndWorldXZ
			&& Actual.WidthMeters == Expected.WidthMeters;
	}
	TestTrue(TEXT("World overview canvas links match FAethervaleWorldMapData::GetLinks()"), bMatches);

	const FAethervaleWorldMapLayout Layout = FAethervaleWorldMapData::BuildLayout(Zones, 1, FVector2D(640.0, 480.0), 28.0, &Links);
	TestEqual(TEXT("Layout projects all 3 links"), Layout.Links.Num(), 3);

	for (int32 i = 0; i < Links.Num(); ++i)
	{
		const FAethervaleWorldLink& Src = Links[i];
		const FAethervaleWorldLinkQuad& Quad = Layout.Links[i];
		TestEqual(TEXT("Link id preserved"), Quad.Id, Src.Id);
		TestEqual(TEXT("Quad has 5 closed corners"), Quad.CornersPx.Num(), 5);

		const FVector2D ExpectedStart = Layout.WorldToCanvas(Src.StartWorldXZ);
		const FVector2D ExpectedEnd = Layout.WorldToCanvas(Src.EndWorldXZ);
		const FVector2D ExpectedMid = Layout.WorldToCanvas((Src.StartWorldXZ + Src.EndWorldXZ) * 0.5);
		TestTrue(TEXT("Start endpoint matches WorldToCanvas"), Quad.StartPx.Equals(ExpectedStart, 1e-3));
		TestTrue(TEXT("End endpoint matches WorldToCanvas"), Quad.EndPx.Equals(ExpectedEnd, 1e-3));
		TestTrue(TEXT("Midpoint matches WorldToCanvas"), Quad.MidpointPx.Equals(ExpectedMid, 1e-3));

		const FVector2D Dir = (Src.EndWorldXZ - Src.StartWorldXZ).GetSafeNormal();
		const FVector2D Perp(-Dir.Y, Dir.X);
		const double HalfW = Src.WidthMeters * 0.5;
		const FVector2D ExpectedSideA = Layout.WorldToCanvas(Src.StartWorldXZ + Perp * HalfW);
		const FVector2D ExpectedSideB = Layout.WorldToCanvas(Src.StartWorldXZ - Perp * HalfW);
		TestTrue(TEXT("Corridor side +halfW matches WorldToCanvas"), Quad.CornersPx[0].Equals(ExpectedSideA, 1e-3));
		TestTrue(TEXT("Corridor side -halfW matches WorldToCanvas"), Quad.CornersPx[3].Equals(ExpectedSideB, 1e-3));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleWalkableBordersWorldMapRotationTest,
	"Aethervale.M20.WalkableBorders.m20_n31_world_map_rotation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleWalkableBordersWorldMapRotationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const double Rotations[] = {0.0, 90.0, -45.0, 180.0};
	const float LocalYaws[] = {0.0f, 35.0f, 90.0f, -120.0f};

	for (const double RotDeg : Rotations)
	{
		FAethervaleWorldZone Zone;
		Zone.ZoneId = 1;
		Zone.Name = TEXT("TestZone");
		Zone.WorldOrigin = FVector2D(50.0, -30.0);
		Zone.WorldRotationDeg = RotDeg;
		Zone.bHasWorldOrigin = true;
		const TArray<FAethervaleWorldZone> Zones = {Zone};
		const FAethervaleWorldMapLayout Layout = FAethervaleWorldMapData::BuildLayout(Zones, 1, FVector2D(500.0, 500.0));

		for (const float LocalYaw : LocalYaws)
		{
			const float WorldYaw = FAethervaleWorldMapData::ComputePlayerMarkerYawDeg(Zones, 1, LocalYaw);
			const FVector2D ArrowDir = FAethervaleMapProjection::ComputeMinimapForwardDir(WorldYaw);

			// Reference: project local position and local position + local forward through Zone::LocalToWorld + WorldToCanvas.
			const FVector2D LocalFwd = FAethervaleMapProjection::ComputeMinimapForwardDir(LocalYaw);
			const FVector2D P0 = Layout.WorldToCanvas(Zone.LocalToWorld(FVector2D::ZeroVector));
			const FVector2D P1 = Layout.WorldToCanvas(Zone.LocalToWorld(LocalFwd * 10.0));
			const FVector2D ExpectedDir = (P1 - P0).GetSafeNormal();

			TestNearlyEqual(TEXT("Arrow X matches rotated heading"), ArrowDir.X, ExpectedDir.X, 1e-4);
			TestNearlyEqual(TEXT("Arrow Y matches rotated heading"), ArrowDir.Y, ExpectedDir.Y, 1e-4);
		}
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
