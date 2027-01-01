#include "AethervaleKingsmarket.h"

#include "AethervalePlayerCharacter.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include <cmath>

#include "AethervalePlayerController.h"
#include "AethervaleSlateWidgets.h"
#include "AethervaleTerrainActor.h"
#include "AethervaleWaterActor.h"
#include "AethervaleZonePropsActor.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "UI/AethervaleMinimap.h"
#include "UI/AethervalePartyFrame.h"
#include "UI/AethervaleSocialWidget.h"
#include "UI/AethervaleWorldMap.h"
#include "UI/AethervaleZoneBanner.h"

#include "AethervaleCoords.h"
#include "HeightmapSampler.h"
#include "LyraNpc.h"
#include "CollisionWorld.h"
#include "AethervaleCollision.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AethervaleTownTest
{
	constexpr double Tolerance = 0.02; // meters

	/** A small made-up town in the zone file format, so the builder is covered without zone_3.json. */
	TArray<FAethervaleTownCollider> Fixture()
	{
		const FString Json = TEXT("{\"colliders\":[")
			TEXT("{\"id\":\"t_city_wall_south_west\",\"type\":\"obb\",\"x\":-30,\"z\":60,\"half_w\":26,\"half_d\":0.75,\"yaw_deg\":0,\"y_min\":0,\"y_max\":8,\"source\":\"city_wall\"},")
			TEXT("{\"id\":\"t_city_wall_south_east\",\"type\":\"obb\",\"x\":30,\"z\":60,\"half_w\":26,\"half_d\":0.75,\"yaw_deg\":0,\"y_min\":0,\"y_max\":8,\"source\":\"city_wall\"},")
			TEXT("{\"id\":\"t_gate_tower_west\",\"type\":\"obb\",\"x\":-6,\"z\":59,\"half_w\":2,\"half_d\":2,\"yaw_deg\":0,\"y_min\":0,\"y_max\":12,\"source\":\"gate_tower\"},")
			TEXT("{\"id\":\"t_shop_wall_north\",\"type\":\"obb\",\"x\":-30,\"z\":-4.7,\"half_w\":5,\"half_d\":0.3,\"yaw_deg\":0,\"y_min\":0,\"y_max\":6,\"source\":\"Shop\"},")
			TEXT("{\"id\":\"t_shop_wall_south\",\"type\":\"obb\",\"x\":-30,\"z\":4.7,\"half_w\":5,\"half_d\":0.3,\"yaw_deg\":0,\"y_min\":0,\"y_max\":6,\"source\":\"Shop\"},")
			TEXT("{\"id\":\"t_shop_wall_west\",\"type\":\"obb\",\"x\":-34.7,\"z\":0,\"half_w\":0.3,\"half_d\":5,\"yaw_deg\":0,\"y_min\":0,\"y_max\":6,\"source\":\"Shop\"},")
			TEXT("{\"id\":\"t_shop_wall_east_a\",\"type\":\"obb\",\"x\":-25.3,\"z\":-3.1,\"half_w\":0.3,\"half_d\":1.9,\"yaw_deg\":0,\"y_min\":0,\"y_max\":6,\"source\":\"Shop\"},")
			TEXT("{\"id\":\"t_shop_wall_east_b\",\"type\":\"obb\",\"x\":-25.3,\"z\":3.1,\"half_w\":0.3,\"half_d\":1.9,\"yaw_deg\":0,\"y_min\":0,\"y_max\":6,\"source\":\"Shop\"},")
			TEXT("{\"id\":\"t_auction_house_wall_north\",\"type\":\"obb\",\"x\":0,\"z\":-31.7,\"half_w\":6,\"half_d\":0.3,\"yaw_deg\":0,\"y_min\":0,\"y_max\":10,\"source\":\"Hall\"},")
			TEXT("{\"id\":\"t_auction_house_wall_south_a\",\"type\":\"obb\",\"x\":-3.6,\"z\":-22.3,\"half_w\":2.4,\"half_d\":0.3,\"yaw_deg\":0,\"y_min\":0,\"y_max\":10,\"source\":\"Hall\"},")
			TEXT("{\"id\":\"t_auction_house_wall_south_b\",\"type\":\"obb\",\"x\":3.6,\"z\":-22.3,\"half_w\":2.4,\"half_d\":0.3,\"yaw_deg\":0,\"y_min\":0,\"y_max\":10,\"source\":\"Hall\"},")
			TEXT("{\"id\":\"t_auction_house_wall_west\",\"type\":\"obb\",\"x\":-5.7,\"z\":-27,\"half_w\":0.3,\"half_d\":5,\"yaw_deg\":0,\"y_min\":0,\"y_max\":10,\"source\":\"Hall\"},")
			TEXT("{\"id\":\"t_auction_house_wall_east\",\"type\":\"obb\",\"x\":5.7,\"z\":-27,\"half_w\":0.3,\"half_d\":5,\"yaw_deg\":0,\"y_min\":0,\"y_max\":10,\"source\":\"Hall\"},")
			TEXT("{\"id\":\"t_fountain\",\"type\":\"circle\",\"x\":0,\"z\":0,\"r\":3,\"y_min\":0,\"y_max\":1.2,\"source\":\"fountain\"},")
			TEXT("{\"id\":\"t_counter\",\"type\":\"obb\",\"x\":-32,\"z\":0,\"half_w\":0.5,\"half_d\":2,\"yaw_deg\":0,\"y_min\":0,\"y_max\":1.1,\"source\":\"counter\"},")
			TEXT("{\"id\":\"t_table\",\"type\":\"obb\",\"x\":-28,\"z\":-3,\"half_w\":1,\"half_d\":0.6,\"yaw_deg\":0,\"y_min\":0,\"y_max\":0.8,\"source\":\"tavern_table\"},")
			TEXT("{\"id\":\"t_alch\",\"type\":\"obb\",\"x\":-28,\"z\":3,\"half_w\":1.2,\"half_d\":0.8,\"yaw_deg\":0,\"y_min\":0,\"y_max\":0.9,\"source\":\"alchemy_table\"},")
			TEXT("{\"id\":\"t_stool\",\"type\":\"circle\",\"x\":-29.5,\"z\":-3,\"r\":0.28,\"y_min\":0,\"y_max\":0.46,\"source\":\"tavern_stool\"},")
			TEXT("{\"id\":\"t_forge\",\"type\":\"obb\",\"x\":-33,\"z\":-3.5,\"half_w\":1.2,\"half_d\":1,\"yaw_deg\":0,\"y_min\":0,\"y_max\":2.5,\"source\":\"forge\"},")
			TEXT("{\"id\":\"t_anvil\",\"type\":\"circle\",\"x\":-33,\"z\":3.5,\"r\":0.5,\"y_min\":0,\"y_max\":0.9,\"source\":\"anvil\"},")
			TEXT("{\"id\":\"t_rack\",\"type\":\"obb\",\"x\":-4,\"z\":-28,\"half_w\":0.5,\"half_d\":2,\"yaw_deg\":0,\"y_min\":0,\"y_max\":2,\"source\":\"bow_rack\"},")
			TEXT("{\"id\":\"t_bench\",\"type\":\"obb\",\"x\":4,\"z\":-26,\"half_w\":0.4,\"half_d\":2,\"yaw_deg\":0,\"y_min\":0,\"y_max\":0.5,\"source\":\"bench\"},")
			TEXT("{\"id\":\"t_stall\",\"type\":\"obb\",\"x\":10,\"z\":10,\"half_w\":1.5,\"half_d\":1,\"yaw_deg\":30,\"y_min\":0,\"y_max\":2.6,\"source\":\"market_stall\"},")
			TEXT("{\"id\":\"t_well\",\"type\":\"circle\",\"x\":-7,\"z\":40,\"r\":0.9,\"y_min\":0,\"y_max\":1,\"source\":\"well\"},")
			TEXT("{\"id\":\"t_board\",\"type\":\"obb\",\"x\":7,\"z\":40,\"half_w\":1,\"half_d\":0.15,\"yaw_deg\":0,\"y_min\":0,\"y_max\":2.2,\"source\":\"notice_board\"},")
			TEXT("{\"id\":\"t_lamp\",\"type\":\"circle\",\"x\":8,\"z\":30,\"r\":0.2,\"y_min\":0,\"y_max\":3.5,\"source\":\"lamp_post\"},")
			TEXT("{\"id\":\"t_brazier\",\"type\":\"circle\",\"x\":-10,\"z\":50,\"r\":0.45,\"y_min\":0,\"y_max\":1.2,\"source\":\"brazier\"},")
			TEXT("{\"id\":\"t_other\",\"type\":\"obb\",\"x\":20,\"z\":20,\"half_w\":1,\"half_d\":1,\"yaw_deg\":0,\"y_min\":0,\"y_max\":1,\"source\":\"mystery\"}")
			TEXT("]}");
		TArray<FAethervaleTownCollider> Out;
		FAethervaleKingsmarket::ParseColliders(Json, Out);
		return Out;
	}

	bool Overlaps(const FAethervaleTownPart& P, double MinX, double MaxX, double MinZ, double MaxZ)
	{
		return P.X - P.HalfW < MaxX && P.X + P.HalfW > MinX && P.Z - P.HalfD < MaxZ && P.Z + P.HalfD > MinZ;
	}

	/** Nothing between floor level and head height may stand in the opening. */
	bool IsOpen(const FAethervaleTownLayout& L, const FAethervaleTownDoor& D)
	{
		const double Along = 0.5 * D.Width - Tolerance;
		const double HX = D.bAlongX ? Along : D.HalfThickness;
		const double HZ = D.bAlongX ? D.HalfThickness : Along;
		for (const FAethervaleTownPart& P : L.Parts)
		{
			if (P.YMax > FAethervaleKingsmarket::MaxFloorHeight && P.YMin < 2.0 && Overlaps(P, D.X - HX, D.X + HX, D.Z - HZ, D.Z + HZ))
			{
				return false;
			}
		}
		return true;
	}

	void CheckPlacement(FAutomationTestBase& Test, AAethervaleZonePropsActor* Props, const TArray<FAethervaleTownCollider>& Colliders)
	{
		Props->BuildKingsmarket(Colliders);
		const FAethervaleTownLayout& L = Props->GetKingsmarketLayout();
		Test.TestEqual(TEXT("One instance per part"), Props->GetKingsmarketInstanceCount(), L.Parts.Num());
		for (const FAethervaleTownCollider& C : Colliders)
		{
			FTransform Xf;
			if (!Test.TestTrue(C.Id + TEXT(" has a visual"), Props->GetKingsmarketBodyTransform(C.Id, Xf)))
			{
				continue;
			}
			const FVector Loc = Xf.GetLocation();
			const FVector Scale = Xf.GetScale3D();
			const aethervale::WireVec3 W = aethervale::FAethervaleCoords::UnrealToWirePos({ Loc.X, Loc.Y, Loc.Z });
			const bool bPlaced = FMath::Abs(W.x - C.X) <= Tolerance && FMath::Abs(W.z - C.Z) <= Tolerance
				&& FMath::Abs(0.5 * Scale.Y - C.HalfW) <= Tolerance && FMath::Abs(0.5 * Scale.X - C.HalfD) <= Tolerance
				&& W.y - 0.5 * Scale.Z >= C.YMin - Tolerance && W.y + 0.5 * Scale.Z <= C.YMax + Tolerance;
			Test.TestTrue(C.Id + TEXT(" visual matches its collider"), bPlaced);

			// The instance's local +Y edge must land where the collider's local +X edge is.
			const FVector Edge = Xf.TransformPosition(FVector(0.0, 50.0, 0.0));
			const aethervale::WireVec3 E = aethervale::FAethervaleCoords::UnrealToWirePos({ Edge.X, Edge.Y, Edge.Z });
			const double Rad = FMath::DegreesToRadians(C.YawDeg);
			Test.TestTrue(C.Id + TEXT(" visual matches collider yaw"),
				FMath::Abs(E.x - (C.X + C.HalfW * FMath::Cos(Rad))) <= Tolerance && FMath::Abs(E.z - (C.Z - C.HalfW * FMath::Sin(Rad))) <= Tolerance);
		}
		for (const FAethervaleTownBuilding& B : L.Buildings)
		{
			Test.TestTrue(B.Id + TEXT(" has a doorway"), B.bHasDoor);
			// The doorway width is whatever the loaded zone file's two jamb colliders leave open.
			const double DoorCX = 0.5 * (B.MinX + B.MaxX);
			const double DoorCZ = 0.5 * (B.MinZ + B.MaxZ);
			const FString DoorSide = B.Door.bAlongX ? (B.Door.Z < DoorCZ ? TEXT("north") : TEXT("south")) : (B.Door.X < DoorCX ? TEXT("west") : TEXT("east"));
			const FAethervaleTownCollider* JambA = nullptr;
			const FAethervaleTownCollider* JambB = nullptr;
			for (const FAethervaleTownCollider& C : Colliders)
			{
				if (C.Id == B.Id + TEXT("_wall_") + DoorSide + TEXT("_a")) { JambA = &C; }
				if (C.Id == B.Id + TEXT("_wall_") + DoorSide + TEXT("_b")) { JambB = &C; }
			}
			if (Test.TestTrue(B.Id + TEXT(" doorway has two jamb colliders"), JambA && JambB))
			{
				const double Gap = B.Door.bAlongX
					? FMath::Abs(JambA->X - JambB->X) - JambA->HalfW - JambB->HalfW
					: FMath::Abs(JambA->Z - JambB->Z) - JambA->HalfD - JambB->HalfD;
				Test.TestTrue(FString::Printf(TEXT("%s doorway %.3f m matches its jamb colliders (%.3f m)"), *B.Id, B.Door.Width, Gap),
					Gap > 0.5 && FMath::Abs(B.Door.Width - Gap) <= Tolerance);
			}
			Test.TestTrue(B.Id + TEXT(" doorway is open"), IsOpen(L, B.Door));
		}
		Test.TestTrue(TEXT("Gate exists and is open"), L.bHasGate && IsOpen(L, L.Gate));
		Test.TestTrue(TEXT("Square exists"), L.bHasSquare);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleZone3AcceptedTest, "Aethervale.Kingsmarket.Zone3Accepted",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleZone3AcceptedTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("Zone 3 is known"), FAethervaleZones::IsKnown(3));
	TestEqual(TEXT("Zone 3 is kept"), FAethervaleZones::Resolve(3), 3);
	TestEqual(TEXT("Zone 2 is kept"), FAethervaleZones::Resolve(2), 2);
	TestEqual(TEXT("Unknown zone falls back to 1"), FAethervaleZones::Resolve(99), 1);

	aethervale::FHeightmapSampler Sampler;
	TestTrue(TEXT("Zone 3 heightmap loads"), FAethervaleKingsmarket::LoadHeightmap(3, Sampler));

	const FAethervaleTownPortal* ToZ2 = FAethervaleKingsmarket::FindPortalNear(FVector2D(13.0, 61.0), 4.5);
	TestTrue(TEXT("Second return portal found"), ToZ2 && ToZ2->Id == TEXT("portal_z3_to_z2"));
	TestNull(TEXT("No portal at spawn"), FAethervaleKingsmarket::FindPortalNear(FVector2D(0.0, 60.0), 4.5));
	// Server #202: 4 portals, Zones 1 and 2 to Kingsmarket and back; arrival inside the south gate.
	TestEqual(TEXT("Two return portals"), FAethervaleKingsmarket::GetPortals().Num(), 2);
	TestEqual(TEXT("Two entrances"), FAethervaleKingsmarket::GetEntrances().Num(), 2);
	const FAethervaleTownPortal* FromZ1 = FAethervaleKingsmarket::FindEntranceNear(1, FVector2D(-61.0, -48.0), 4.5);
	TestTrue(TEXT("Zone 1 entrance found along Z"), FromZ1 && FromZ1->Id == TEXT("portal_z1_to_z3") && FromZ1->ToZoneId == 3);
	const FAethervaleTownPortal* FromZ2 = FAethervaleKingsmarket::FindEntranceNear(2, FVector2D(14.0, 12.0), 4.5);
	TestTrue(TEXT("Zone 2 entrance found"), FromZ2 && FromZ2->Id == TEXT("portal_z2_to_z3"));
	TestNull(TEXT("Zone 1 entrance not offered in Zone 2"), FAethervaleKingsmarket::FindEntranceNear(2, FVector2D(-61.0, -52.0), 4.5));
	TestNull(TEXT("Out of range along Z only"), FAethervaleKingsmarket::FindEntranceNear(1, FVector2D(-61.0, -46.0), 4.5));
	TestNull(TEXT("Arrival point (-6, 60) is clear of portals"), FAethervaleKingsmarket::FindPortalNear(FVector2D(-6.0, 60.0), 4.5));
	TestNull(TEXT("Arrival point (6, 60) is clear of portals"), FAethervaleKingsmarket::FindPortalNear(FVector2D(6.0, 60.0), 4.5));

	TSharedRef<SAethervaleMinimap> Minimap = SNew(SAethervaleMinimap);
	Minimap->SetZoneId(3);
	TestEqual(TEXT("Minimap accepts zone 3"), Minimap->GetZoneId(), 3);
	TSharedRef<SAethervaleWorldMap> WorldMap = SNew(SAethervaleWorldMap);
	WorldMap->SetZoneId(3);
	TestEqual(TEXT("Map accepts zone 3"), WorldMap->GetZoneId(), 3);
	TestTrue(TEXT("Zone 3 has its own landmarks"), FAethervaleMapProjection::GetZoneLandmarks(3).Num() > 0
		&& FAethervaleMapProjection::GetZoneLandmarks(3)[0].Label == TEXT("Market Square"));

	UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("World created"), TestWorld))
	{
		return false;
	}
	AAethervaleTerrainActor* Terrain = TestWorld->SpawnActor<AAethervaleTerrainActor>();
	AAethervaleWaterActor* Water = TestWorld->SpawnActor<AAethervaleWaterActor>();
	AAethervaleZonePropsActor* Props = TestWorld->SpawnActor<AAethervaleZonePropsActor>();
	if (TestTrue(TEXT("Actors spawned"), Terrain && Water && Props))
	{
		TestTrue(TEXT("Terrain builds zone 3"), Terrain->SetZoneId(3));
		TestEqual(TEXT("Terrain zone"), Terrain->GetZoneId(), 3);
		TestTrue(TEXT("Water accepts zone 3"), Water->SetZoneId(3));
		TestEqual(TEXT("Water zone"), Water->GetZoneId(), 3);
		TestTrue(TEXT("Props build zone 3"), Props->SetZoneId(3));
		TestEqual(TEXT("Props zone"), Props->GetZoneId(), 3);
		TestEqual(TEXT("Zone 3 portal"), Props->GetActivePortalId(), FString(TEXT("portal_z3_to_z1")));
		TestEqual(TEXT("No scattered trees in town"), Props->GetPropCountByKind(EAethervalePropKind::PineTree), 0);
		TestTrue(TEXT("Town geometry present"), Props->GetKingsmarketInstanceCount() > 0);
		TestTrue(TEXT("Back to zone 1"), Props->SetZoneId(1));
		TestEqual(TEXT("Town removed on leaving"), Props->GetKingsmarketInstanceCount(), 0);
	}
	TestWorld->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleZone3NameTest, "Aethervale.Kingsmarket.NameResolves",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleZone3NameTest::RunTest(const FString& Parameters)
{
	const FString Expected = TEXT("Kingsmarket");
	TestEqual(TEXT("Map name"), FAethervaleMapProjection::GetZoneDisplayName(3), Expected);
	TestEqual(TEXT("Party name"), SAethervalePartyFrame::GetZoneDisplayName(3), Expected);
	TestEqual(TEXT("Social name"), SAethervaleSocialWidget::GetZoneDisplayName(3), Expected);
	TestTrue(TEXT("HUD status"), AAethervalePlayerController::FormatHudStatus(3, 10.0, FVector::ZeroVector).StartsWith(TEXT("Zone 3: Kingsmarket")));

	TSharedRef<SAethervaleZoneChatWidget> Hud = SNew(SAethervaleZoneChatWidget);
	Hud->ShowZoneBanner(3, FAethervaleMapProjection::GetZoneDisplayName(3));
	if (TestTrue(TEXT("Banner exists"), Hud->GetZoneBanner().IsValid()))
	{
		TestEqual(TEXT("Banner text"), Hud->GetZoneBanner()->GetState().ZoneName, Expected);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleZone3FixtureTest, "Aethervale.Kingsmarket.PlacementMatchesColliders",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleZone3FixtureTest::RunTest(const FString& Parameters)
{
	const TArray<FAethervaleTownCollider> Colliders = AethervaleTownTest::Fixture();
	TestEqual(TEXT("Fixture parsed"), Colliders.Num(), 28);
	UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false);
	AAethervaleZonePropsActor* Props = TestWorld ? TestWorld->SpawnActor<AAethervaleZonePropsActor>() : nullptr;
	if (!TestNotNull(TEXT("Props spawned"), Props))
	{
		return false;
	}
	AethervaleTownTest::CheckPlacement(*this, Props, Colliders);
	const FAethervaleTownLayout& L = Props->GetKingsmarketLayout();
	if (TestEqual(TEXT("Two buildings"), L.Buildings.Num(), 2))
	{
		const FAethervaleTownBuilding& Shop = L.Buildings[0];
		TestTrue(TEXT("Shop footprint"), FMath::Abs(Shop.MinX + 35.0) < 0.01 && FMath::Abs(Shop.MaxX + 25.0) < 0.01
			&& FMath::Abs(Shop.MinZ + 5.0) < 0.01 && FMath::Abs(Shop.MaxZ - 5.0) < 0.01);
		TestTrue(TEXT("Square stops at the buildings"), FMath::Abs(L.SquareMinX + 25.0) < 0.01 && FMath::Abs(L.SquareMinZ + 22.0) < 0.01);
		Props->UpdateKingsmarketRoofs(-30.0, 0.0);
		TestTrue(TEXT("Roof exists and stays visible inside"),
			Props->GetKingsmarketRoof(0) && !Props->IsKingsmarketRoofHidden(0));
		TestFalse(TEXT("Other roof stays"), Props->IsKingsmarketRoofHidden(1));
		Props->UpdateKingsmarketRoofs(0.0, 0.0);
		TestFalse(TEXT("Roof stays visible outside"), Props->IsKingsmarketRoofHidden(0));
	}
	TestWorld->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleZone3DataTest, "Aethervale.Kingsmarket.ZoneFileLayout",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleZone3DataTest::RunTest(const FString& Parameters)
{
	if (!FPaths::FileExists(FAethervaleKingsmarket::ZoneFilePath()))
	{
		AddInfo(TEXT("protocol/terrain/zone_3.json is not in this tree yet (PR #197); fixture coverage only."));
		return true;
	}
	TArray<FAethervaleTownCollider> Colliders;
	if (!TestTrue(TEXT("zone_3.json colliders load"), FAethervaleKingsmarket::LoadColliders(Colliders)))
	{
		return false;
	}
	UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false);
	AAethervaleZonePropsActor* Props = TestWorld ? TestWorld->SpawnActor<AAethervaleZonePropsActor>() : nullptr;
	if (!TestNotNull(TEXT("Props spawned"), Props))
	{
		return false;
	}
	AethervaleTownTest::CheckPlacement(*this, Props, Colliders);
	const FAethervaleTownLayout& L = Props->GetKingsmarketLayout();
	TestEqual(TEXT("Seven shops and the Auction House"), L.Buildings.Num(), 8);
	TestTrue(TEXT("Main gate is 8 m wide"), FMath::Abs(L.Gate.Width - 8.0) < AethervaleTownTest::Tolerance);
	TestTrue(TEXT("Forge placed"), L.bHasForge);

	// #196: the client now predicts movement against these same colliders, so every doorway and the
	// main gate must be walkable through the real collision world, and the arrival points must be clear.
	aethervale::FCollisionWorld Collision;
	if (TestTrue(TEXT("FCollisionWorld loads zone_3.json"), FAethervaleCollision::LoadZone(3, Collision)))
	{
		TestEqual(TEXT("Collision world has every collider"), static_cast<int32>(Collision.Colliders().size()), Colliders.Num());
		const auto WalkThrough = [&Collision](double FromX, double FromZ, double ToX, double ToZ) -> double
		{
			const aethervale::FCollisionVec2 End = Collision.Resolve({FromX, FromZ}, 0.0, {ToX - FromX, ToZ - FromZ});
			return aethervale::lyra::PlanarDistanceXZ(End.x, End.z, ToX, ToZ);
		};
		int32 Doors = 0;
		for (const FAethervaleTownBuilding& B : L.Buildings)
		{
			if (!B.bHasDoor)
			{
				continue;
			}
			++Doors;
			const double CenterX = 0.5 * (B.MinX + B.MaxX);
			const double CenterZ = 0.5 * (B.MinZ + B.MaxZ);
			// Walk 2.5 m from outside the door to 2.5 m inside, perpendicular to its wall.
			const double DirX = B.Door.bAlongX ? 0.0 : FMath::Sign(CenterX - B.Door.X);
			const double DirZ = B.Door.bAlongX ? FMath::Sign(CenterZ - B.Door.Z) : 0.0;
			const double Miss = WalkThrough(B.Door.X - 2.5 * DirX, B.Door.Z - 2.5 * DirZ, B.Door.X + 2.5 * DirX, B.Door.Z + 2.5 * DirZ);
			TestTrue(FString::Printf(TEXT("%s doorway is open to the collision world (missed by %.3f m)"), *B.Id, Miss), Miss < 0.05);
			TestFalse(FString::Printf(TEXT("%s doorway center is not blocked"), *B.Id),
				Collision.IsOverlapping({B.Door.X, B.Door.Z}, 0.0));
		}
		TestEqual(TEXT("Every shop and the Auction House has an open door"), Doors, 8);
		const double GateMiss = WalkThrough(0.0, 76.0, 0.0, 60.0);
		TestTrue(FString::Printf(TEXT("Main gate is walkable (missed by %.3f m)"), GateMiss), GateMiss < 0.05);
		TestFalse(TEXT("Arrival (0, 60) is clear"), Collision.IsOverlapping({0.0, 60.0}, 0.0));
		TestFalse(TEXT("Arrival (-6, 60) is clear"), Collision.IsOverlapping({-6.0, 60.0}, 0.0));
		TestFalse(TEXT("Arrival (6, 60) is clear"), Collision.IsOverlapping({6.0, 60.0}, 0.0));
		// And every wall mesh stands on a blocking collider: a body's center is inside the collision world.
		for (const FAethervaleTownCollider& C : Colliders)
		{
			FTransform Body;
			if (Props->GetKingsmarketBodyTransform(C.Id, Body))
			{
				const aethervale::WireVec3 W = aethervale::FAethervaleCoords::UnrealToWirePos({Body.GetLocation().X, Body.GetLocation().Y, Body.GetLocation().Z});
				TestTrue(FString::Printf(TEXT("%s mesh sits on its collider"), *C.Id), Collision.IsOverlapping({W.x, W.z}, C.YMin));
			}
		}
	}
	TestWorld->DestroyWorld(false);
	return true;
}

namespace AethervaleTownCeilingTest
{
	bool BlocksCameraOnly(const UInstancedStaticMeshComponent* Comp)
	{
		return Comp
			&& Comp->GetCollisionEnabled() == ECollisionEnabled::QueryOnly
			&& Comp->GetCollisionResponseToChannel(ECC_Camera) == ECR_Block
			&& Comp->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Ignore
			&& Comp->GetCollisionResponseToChannel(ECC_Visibility) == ECR_Ignore;
	}

	const UInstancedStaticMeshComponent* FindRenderedPart(AAethervaleZonePropsActor* Props, const FAethervaleTownPart& Part)
	{
		const FTransform Wanted = FAethervaleKingsmarket::PartTransform(Part) * Props->GetActorTransform();
		TArray<UInstancedStaticMeshComponent*> Components;
		Props->GetComponents<UInstancedStaticMeshComponent>(Components);
		for (const UInstancedStaticMeshComponent* Comp : Components)
		{
			if (!Comp || !Comp->IsRegistered())
			{
				continue;
			}
			for (int32 i = 0; i < Comp->GetInstanceCount(); ++i)
			{
				FTransform Xf;
				if (Comp->GetInstanceTransform(i, Xf, true) && Xf.Equals(Wanted, 0.01))
				{
					return Comp;
				}
			}
		}
		return nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKingsmarketCeilingsTest, "Aethervale.Kingsmarket.CeilingsAndVisibleRoofs",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleKingsmarketCeilingsTest::RunTest(const FString& Parameters)
{
	TArray<FAethervaleTownCollider> Colliders;
	if (!TestTrue(TEXT("Kingsmarket colliders load"), FAethervaleKingsmarket::LoadColliders(Colliders)))
	{
		return false;
	}
	UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("World created"), TestWorld))
	{
		return false;
	}
	AAethervaleZonePropsActor* Props = TestWorld->SpawnActor<AAethervaleZonePropsActor>();
	if (!TestNotNull(TEXT("Props spawned"), Props))
	{
		TestWorld->DestroyWorld(false);
		return false;
	}
	Props->BuildKingsmarket(Colliders);
	const FAethervaleTownLayout& L = Props->GetKingsmarketLayout();
	TestEqual(TEXT("Seven vendor buildings and the auction house"), L.Buildings.Num(), 8);
	TestEqual(TEXT("Colliders unchanged in number"), L.Colliders.Num(), Colliders.Num());
	TestEqual(TEXT("Every part is rendered"), Props->GetKingsmarketInstanceCount(), L.Parts.Num());

	for (int32 i = 0; i < L.Buildings.Num(); ++i)
	{
		const FAethervaleTownBuilding& B = L.Buildings[i];
		const FAethervaleTownPart* Ceiling = nullptr;
		int32 Ceilings = 0;
		double RoofBottom = TNumericLimits<double>::Max();
		int32 Roofs = 0;
		for (const FAethervaleTownPart& P : L.Parts)
		{
			if (P.CeilingOf == i)
			{
				Ceiling = &P;
				++Ceilings;
			}
			if (P.RoofOf == i)
			{
				RoofBottom = FMath::Min(RoofBottom, P.YMin);
				++Roofs;
			}
		}
		if (!TestTrue(B.Id + TEXT(" has one ceiling and a roof"), Ceilings == 1 && Ceiling && Roofs > 0))
		{
			continue;
		}

		TestTrue(B.Id + TEXT(" ceiling is a solid cube"), !Ceiling->bCylinder && Ceiling->YMax > Ceiling->YMin);
		TestTrue(B.Id + TEXT(" ceiling is directly under its roof"),
			FMath::Abs(Ceiling->YMax - RoofBottom) < 0.001 && FMath::Abs(Ceiling->YMin - B.Interior.max.y) < 0.001);
		TestTrue(B.Id + TEXT(" ceiling is dark timber or plaster"),
			Ceiling->Paint == EAethervaleTownPaint::DarkTimber || Ceiling->Paint == EAethervaleTownPaint::Plaster);
		TestTrue(B.Id + TEXT(" ceiling covers the entire interior and overlaps the walls"),
			Ceiling->X - Ceiling->HalfW < B.Interior.min.x && Ceiling->X + Ceiling->HalfW > B.Interior.max.x
			&& Ceiling->Z - Ceiling->HalfD < B.Interior.min.z && Ceiling->Z + Ceiling->HalfD > B.Interior.max.z);
		TestTrue(B.Id + TEXT(" interior is bounded by the inner wall faces"),
			B.Interior.min.x > B.MinX && B.Interior.max.x < B.MaxX
			&& B.Interior.min.z > B.MinZ && B.Interior.max.z < B.MaxZ);
		TestTrue(B.Id + TEXT(" ceiling leaves headroom for players and NPCs"), Ceiling->YMin >= 4.0);
		TestTrue(B.Id + TEXT(" ceiling leaves the doorway open"), B.bHasDoor && AethervaleTownTest::IsOpen(L, B.Door)
			&& Ceiling->YMin >= FMath::Min(3.2, B.WallHeight - 1.0));

		const UInstancedStaticMeshComponent* CeilingComp = AethervaleTownCeilingTest::FindRenderedPart(Props, *Ceiling);
		TestTrue(B.Id + TEXT(" ceiling is rendered and visible"),
			CeilingComp && CeilingComp->IsVisible() && !CeilingComp->bHiddenInGame);
		TestTrue(B.Id + TEXT(" ceiling blocks only the camera"), AethervaleTownCeilingTest::BlocksCameraOnly(CeilingComp));

		const UInstancedStaticMeshComponent* Roof = Props->GetKingsmarketRoof(i);
		TestTrue(B.Id + TEXT(" roof blocks only the camera"), AethervaleTownCeilingTest::BlocksCameraOnly(Roof));

		int32 WallParts = 0;
		bool bWallsBlockCamera = true;
		for (const FAethervaleTownPart& P : L.Parts)
		{
			if (P.WallOf == i)
			{
				++WallParts;
				bWallsBlockCamera &= AethervaleTownCeilingTest::BlocksCameraOnly(AethervaleTownCeilingTest::FindRenderedPart(Props, P));
			}
		}
		TestTrue(B.Id + TEXT(" walls block only the camera"), WallParts > 0 && bWallsBlockCamera);

		Props->UpdateKingsmarketRoofs(0.5 * (B.MinX + B.MaxX), 0.5 * (B.MinZ + B.MaxZ));
		for (int32 j = 0; j < L.Buildings.Num(); ++j)
		{
			const UInstancedStaticMeshComponent* OtherRoof = Props->GetKingsmarketRoof(j);
			TestTrue(L.Buildings[j].Id + TEXT(" roof stays visible while inside ") + B.Id,
				OtherRoof && OtherRoof->GetInstanceCount() > 0 && OtherRoof->IsVisible()
				&& !OtherRoof->bHiddenInGame && !Props->IsKingsmarketRoofHidden(j));
		}
		TestTrue(B.Id + TEXT(" ceiling stays visible from inside"), CeilingComp && CeilingComp->IsVisible());
	}

	Props->UpdateKingsmarketRoofs(0.0, 0.0);
	for (int32 i = 0; i < L.Buildings.Num(); ++i)
	{
		const UInstancedStaticMeshComponent* Roof = Props->GetKingsmarketRoof(i);
		TestTrue(L.Buildings[i].Id + TEXT(" roof is visible outside"), Roof && Roof->IsVisible());
	}

	Props->BuildKingsmarket(TArray<FAethervaleTownCollider>());
	TestEqual(TEXT("Ceilings and roofs removed when the town is cleared"), Props->GetKingsmarketInstanceCount(), 0);
	TestWorld->DestroyWorld(false);
	return true;
}

struct FAethervaleKingsmarketCameraTestAccess
{
	static void Update(AAethervalePlayerCharacter* Player, float Dt) { Player->UpdateIndoorCamera(Dt); }
	static USpringArmComponent* Boom(AAethervalePlayerCharacter* Player) { return Player->CameraBoom.Get(); }
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKingsmarketCameraTest, "Aethervale.Kingsmarket.IndoorCameraClamp",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleKingsmarketCameraTest::RunTest(const FString& Parameters)
{
	TArray<FAethervaleTownCollider> Colliders;
	if (!TestTrue(TEXT("Kingsmarket colliders load"), FAethervaleKingsmarket::LoadColliders(Colliders)))
	{
		return false;
	}
	const FAethervaleTownLayout Layout = FAethervaleKingsmarket::BuildLayout(Colliders);
	TestEqual(TEXT("Eight buildings"), Layout.Buildings.Num(), 8);

	using namespace aethervale;
	for (const FAethervaleTownBuilding& B : Layout.Buildings)
	{
		const FInteriorBounds Safe = indoor_camera::SafeBounds(B.Interior);
		TestTrue(B.Id + TEXT(" camera stays below the ceiling"),
			indoor_camera::MaxHeight(B.Interior) < B.Interior.max.y
			&& FMath::Abs(indoor_camera::MaxHeight(B.Interior) - Safe.max.y) < 1e-9);

		bool bAllInside = true;
		for (const double FX : { 0.0, 0.01, 0.5, 0.99, 1.0 })
		{
			for (const double FZ : { 0.0, 0.01, 0.5, 0.99, 1.0 })
			{
				const WireVec3 Origin{
					FMath::Lerp(B.MinX, B.MaxX, FX), 2.08, FMath::Lerp(B.MinZ, B.MaxZ, FZ) };
				for (const double Pitch : { -75.0, -22.0, 0.0, 15.0 })
				{
					for (int32 Step = 0; Step < 8; ++Step)
					{
						const double Yaw = Step * aethervale::FAethervaleCoords::kPi / 4.0;
						const double P = FMath::DegreesToRadians(Pitch);
						const WireVec3 Dir{ std::cos(P) * std::cos(Yaw), -std::sin(P), std::cos(P) * std::sin(Yaw) };
						for (const double Desired : { 2.5, 6.0, 14.0 })
						{
							const double Length = indoor_camera::ClampLength(Safe, Origin, Dir, Desired);
							const WireVec3 End = indoor_camera::Advance(Origin, Dir, Length);
							const WireVec3 Final = indoor_camera::Constrain(Safe, Origin, End);
							bAllInside &= Length >= 0.0 && Length <= Desired && Safe.Contains(Final, 1e-8);
							if (Safe.Contains(Origin))
							{
								bAllInside &= Safe.Contains(End, 1e-8);
							}
							// Lag can displace the rendered camera; the final correction must still contain it.
							const WireVec3 Lagged{ End.x + 0.35, End.y + 0.1, End.z - 0.35 };
							bAllInside &= B.Interior.Contains(indoor_camera::Constrain(Safe, Origin, Lagged), 1e-8);
						}
					}
				}
			}
		}
		TestTrue(B.Id + TEXT(" clamps the camera inside for every direction"), bAllInside);

		const WireVec3 Center{
			0.5 * (B.Interior.min.x + B.Interior.max.x), 2.08,
			0.5 * (B.Interior.min.z + B.Interior.max.z) };
		TestTrue(B.Id + TEXT(" short unobstructed boom is unchanged"),
			FMath::Abs(indoor_camera::ClampLength(Safe, Center, { 0.0, 0.0, 1.0 }, 1.0) - 1.0) < 1e-9);
		const double Up = indoor_camera::ClampLength(Safe, Center, { 0.0, 1.0, 0.0 }, 100.0);
		TestTrue(B.Id + TEXT(" upward boom stops under the ceiling"),
			FMath::Abs(Center.y + Up - indoor_camera::MaxHeight(B.Interior)) < 1e-9);
	}

	// Exercise the actual player camera and its recovery on leaving a building.
	UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("World created"), TestWorld))
	{
		return false;
	}
	AAethervaleZonePropsActor* Props = TestWorld->SpawnActor<AAethervaleZonePropsActor>();
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervalePlayerCharacter* Player = TestWorld->SpawnActor<AAethervalePlayerCharacter>(
		AAethervalePlayerCharacter::StaticClass(), FVector(0.0, 0.0, 88.0), FRotator::ZeroRotator, Params);
	if (TestTrue(TEXT("Props and player spawned"), Props && Player) && Layout.Buildings.Num() > 0)
	{
		Props->BuildKingsmarket(Colliders);
		USpringArmComponent* Boom = FAethervaleKingsmarketCameraTestAccess::Boom(Player);
		if (TestNotNull(TEXT("Camera boom exists"), Boom))
		{
			// Use the lowest building: a default-length steep boom reaches the ceiling there,
			// whereas the taller auction house leaves that same boom unobstructed.
			const TArray<FAethervaleTownBuilding>& Buildings = Props->GetKingsmarketLayout().Buildings;
			int32 Lowest = 0;
			for (int32 i = 1; i < Buildings.Num(); ++i)
			{
				if (Buildings[i].WallHeight < Buildings[Lowest].WallHeight)
				{
					Lowest = i;
				}
			}
			const FAethervaleTownBuilding& B = Buildings[Lowest];
			Player->ResetAuthoritativeState(FVector(
				0.5 * (B.Interior.min.x + B.Interior.max.x), 0.0,
				0.5 * (B.Interior.min.z + B.Interior.max.z)), 0.0);
			Boom->SetWorldRotation(FRotator(-75.0, 0.0, 0.0));
			FAethervaleKingsmarketCameraTestAccess::Update(Player, 1.0f / 60.0f);
			TestTrue(TEXT("Camera collision is enabled indoors"), Boom->bDoCollisionTest && Boom->ProbeChannel == ECC_Camera);
			TestTrue(TEXT("Steep indoor camera is shortened"), Boom->TargetArmLength < 600.0f && Boom->TargetArmLength > 0.0f);

			Boom->TickComponent(1.0f / 60.0f, LEVELTICK_All, nullptr);
			const FVector Cam = Boom->GetSocketLocation(USpringArmComponent::SocketName);
			const WireVec3 CamWire = FAethervaleCoords::UnrealToWirePos({ Cam.X, Cam.Y, Cam.Z });
			TestTrue(TEXT("Rendered indoor camera is under the ceiling and within the walls"), B.Interior.Contains(CamWire));

			const float IndoorLength = Boom->TargetArmLength;
			Player->ResetAuthoritativeState(FVector(0.0, 0.0, 58.0), 0.0);
			FAethervaleKingsmarketCameraTestAccess::Update(Player, 1.0f / 60.0f);
			TestTrue(TEXT("Exiting starts a smooth restoration"),
				Boom->TargetArmLength > IndoorLength && Boom->TargetArmLength < 600.0f);
			for (int32 i = 0; i < 180; ++i)
			{
				FAethervaleKingsmarketCameraTestAccess::Update(Player, 1.0f / 60.0f);
			}
			TestTrue(TEXT("Outside camera returns to the user's zoom"), FMath::IsNearlyEqual(Boom->TargetArmLength, 600.0f, 0.5f));
		}
	}
	TestWorld->DestroyWorld(false);
	return true;
}

#endif
