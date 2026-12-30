#include "AethervaleKingsmarket.h"
#include "AethervaleKingsmarketKit.h"
#include "AethervaleZonePropsActor.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "AethervaleCoords.h"
#include "CollisionQueryParams.h"
#include "CollisionShape.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AethervaleKitTest
{
	FAethervaleKitSlot MockSlot(const TCHAR* SlotId, const FVector& SizeCm, bool bIncludesRoof = true, double YawOffset = 0.0)
	{
		FAethervaleKitSlot Slot;
		Slot.SlotId = SlotId;
		Slot.bBound = true;
		Slot.bIncludesRoof = bIncludesRoof;
		Slot.YawOffsetDeg = YawOffset;
		Slot.Bounds.bValid = true;
		// Pivot off-center on purpose, so the fit has to use the bounds center.
		Slot.Bounds.Min = FVector(-0.3 * SizeCm.X, -0.6 * SizeCm.Y, -20.0);
		Slot.Bounds.Max = Slot.Bounds.Min + SizeCm;
		return Slot;
	}

	TArray<FAethervaleKitSlot> AllMockSlots()
	{
		TArray<FAethervaleKitSlot> Slots;
		Slots.Add(MockSlot(TEXT("km_arch_blacksmith"), FVector(1400.0, 1800.0, 900.0), false));
		Slots.Add(MockSlot(TEXT("km_arch_blacksmith_roof"), FVector(1500.0, 1900.0, 500.0)));
		Slots.Add(MockSlot(TEXT("km_arch_armorer"), FVector(1200.0, 1000.0, 1400.0)));
		Slots.Add(MockSlot(TEXT("km_arch_tailor"), FVector(900.0, 1300.0, 800.0)));
		Slots.Add(MockSlot(TEXT("km_arch_alchemist"), FVector(1100.0, 950.0, 1000.0)));
		Slots.Add(MockSlot(TEXT("km_arch_bowyer"), FVector(800.0, 800.0, 700.0)));
		Slots.Add(MockSlot(TEXT("km_arch_general_goods"), FVector(1000.0, 1600.0, 1500.0)));
		Slots.Add(MockSlot(TEXT("km_arch_provisioner"), FVector(1700.0, 1200.0, 1100.0), false));
		Slots.Add(MockSlot(TEXT("km_arch_provisioner_roof"), FVector(1800.0, 1300.0, 600.0)));
		Slots.Add(MockSlot(TEXT("km_arch_auction_house"), FVector(2000.0, 2600.0, 1800.0)));
		Slots.Add(MockSlot(TEXT("km_arch_city_wall"), FVector(400.0, 120.0, 800.0)));
		Slots.Add(MockSlot(TEXT("km_arch_gate"), FVector(200.0, 900.0, 1000.0)));
		Slots.Add(MockSlot(TEXT("km_arch_gate_tower"), FVector(500.0, 500.0, 1500.0)));
		Slots.Add(MockSlot(TEXT("km_arch_well"), FVector(300.0, 300.0, 400.0)));
		Slots.Add(MockSlot(TEXT("km_arch_stall"), FVector(350.0, 250.0, 300.0)));
		Slots.Add(MockSlot(TEXT("km_arch_lantern"), FVector(60.0, 60.0, 400.0)));
		Slots.Add(MockSlot(TEXT("km_arch_market_cross"), FVector(400.0, 400.0, 700.0)));
		return Slots;
	}

	bool LoadTown(FAethervaleTownLayout& Out)
	{
		TArray<FAethervaleTownCollider> Colliders;
		if (!FAethervaleKingsmarket::LoadColliders(Colliders) || Colliders.Num() == 0)
		{
			return false;
		}
		Out = FAethervaleKingsmarket::BuildLayout(Colliders);
		return Out.Buildings.Num() > 0;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitFootprintFitTest, "Aethervale.Kingsmarket.Kit.FootprintFit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitFootprintFitTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L))
	{
		AddError(TEXT("zone_3.json colliders did not load"));
		return false;
	}
	const TArray<FAethervaleKitSlot> Slots = AethervaleKitTest::AllMockSlots();
	const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, Slots);
	TestTrue(TEXT("Mock bindings place kit meshes"), Plan.Placements.Num() > 0);

	int32 BuildingsPlaced = 0;
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		const FString SlotId = FAethervaleKingsmarketKit::BuildingSlotId(B.Id);
		TestFalse(FString::Printf(TEXT("%s has an architecture slot"), *B.Id), SlotId.IsEmpty());
		const FAethervaleKitPlacement* Found = Plan.Placements.FindByPredicate([&B, &SlotId](const FAethervaleKitPlacement& P)
		{
			return P.OwnerId == B.Id && P.SlotId == SlotId;
		});
		if (!TestNotNull(FString::Printf(TEXT("%s kit mesh placed"), *B.Id), Found))
		{
			continue;
		}
		++BuildingsPlaced;
		constexpr double Eps = 0.01;
		TestTrue(FString::Printf(TEXT("%s stays inside its footprint on X"), *B.Id),
			Found->PlacedMinX >= B.MinX - Eps && Found->PlacedMaxX <= B.MaxX + Eps);
		TestTrue(FString::Printf(TEXT("%s stays inside its footprint on Z"), *B.Id),
			Found->PlacedMinZ >= B.MinZ - Eps && Found->PlacedMaxZ <= B.MaxZ + Eps);
		const FVector Scale = Found->Transform.GetScale3D();
		TestTrue(TEXT("Scale is uniform"), FMath::IsNearlyEqual(Scale.X, Scale.Y) && FMath::IsNearlyEqual(Scale.Y, Scale.Z));
		TestTrue(TEXT("Scale is positive"), Scale.X > 0.0);
	}
	TestEqual(TEXT("All 8 Kingsmarket buildings get a kit mesh"), BuildingsPlaced, 8);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitDoorYawTest, "Aethervale.Kingsmarket.Kit.DoorYawAlignment",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitDoorYawTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L))
	{
		AddError(TEXT("zone_3.json colliders did not load"));
		return false;
	}
	const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, AethervaleKitTest::AllMockSlots());
	int32 Checked = 0;
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		if (!B.bHasDoor)
		{
			continue;
		}
		const double CX = 0.5 * (B.MinX + B.MaxX);
		const double CZ = 0.5 * (B.MinZ + B.MaxZ);
		// Expected Unreal yaw of the outward door direction. UE.x = -wire.z, UE.y = wire.x.
		const double Expected = FMath::RadiansToDegrees(FMath::Atan2(B.Door.X - CX, -(B.Door.Z - CZ)));
		const FString SlotId = FAethervaleKingsmarketKit::BuildingSlotId(B.Id);
		const FAethervaleKitPlacement* Found = Plan.Placements.FindByPredicate([&B, &SlotId](const FAethervaleKitPlacement& P)
		{
			return P.OwnerId == B.Id && P.SlotId == SlotId;
		});
		if (!TestNotNull(*B.Id, Found))
		{
			continue;
		}
		const double Delta = FMath::Abs(FRotator::NormalizeAxis(Found->YawDeg - Expected));
		TestTrue(FString::Printf(TEXT("%s door faces outward (yaw %.1f, expected %.1f)"), *B.Id, Found->YawDeg, Expected), Delta < 0.5);
		++Checked;
	}
	TestEqual(TEXT("Every building door was checked"), Checked, 8);

	// A yaw offset rotates the door by the same amount.
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		const double Base = FAethervaleKingsmarketKit::DoorFacingYawDeg(B, 0.0);
		const double Offset = FAethervaleKingsmarketKit::DoorFacingYawDeg(B, 90.0);
		TestTrue(TEXT("Yaw offset is applied"), FMath::Abs(FRotator::NormalizeAxis(Offset - Base - 90.0)) < 0.01);
		break;
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitFallbackTest, "Aethervale.Kingsmarket.Kit.NoBindingKeepsFallback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitFallbackTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L))
	{
		AddError(TEXT("zone_3.json colliders did not load"));
		return false;
	}
	const TArray<FAethervaleKitSlot> None;
	const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, None);
	TestEqual(TEXT("No bindings place no kit meshes"), Plan.Placements.Num(), 0);
	TestEqual(TEXT("No bindings hide no fallback parts"), Plan.NumHidden(), 0);

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!World)
	{
		AddError(TEXT("Could not create test world"));
		return false;
	}
	AAethervaleZonePropsActor* Props = World->SpawnActor<AAethervaleZonePropsActor>();
	if (Props)
	{
		TArray<FAethervaleTownCollider> Colliders;
		FAethervaleKingsmarket::LoadColliders(Colliders);
		Props->BuildKingsmarket(Colliders);
		TestEqual(TEXT("Fallback instances stay present"), Props->GetKingsmarketInstanceCount(), Props->GetKingsmarketLayout().Parts.Num());
		TestEqual(TEXT("No kit meshes without bindings"), Props->GetKingsmarketKitMeshCount(), 0);
		TestEqual(TEXT("No hidden fallback parts without bindings"), Props->GetKingsmarketKitPlan().NumHidden(), 0);
	}
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitCollisionUnchangedTest, "Aethervale.Kingsmarket.Kit.MockBindingKeepsCollision",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitCollisionUnchangedTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!World)
	{
		AddError(TEXT("Could not create test world"));
		return false;
	}
	AAethervaleZonePropsActor* Props = World->SpawnActor<AAethervaleZonePropsActor>();
	if (!Props)
	{
		World->DestroyWorld(false);
		return false;
	}
	TArray<FAethervaleTownCollider> Colliders;
	FAethervaleKingsmarket::LoadColliders(Colliders);
	Props->BuildKingsmarket(Colliders);

	const FAethervaleTownLayout Before = Props->GetKingsmarketLayout();
	TArray<FTransform> BodiesBefore;
	for (const FAethervaleTownCollider& C : Before.Colliders)
	{
		FTransform Xf;
		Props->GetKingsmarketBodyTransform(C.Id, Xf);
		BodiesBefore.Add(Xf);
	}

	Props->ApplyKingsmarketKitSlots(AethervaleKitTest::AllMockSlots());
	const FAethervaleTownLayout& After = Props->GetKingsmarketLayout();
	TestTrue(TEXT("Mock bindings produce a kit plan"), Props->GetKingsmarketKitPlan().Placements.Num() >= 8);
	TestTrue(TEXT("Mock bindings hide replaced fallback visuals"), Props->GetKingsmarketKitPlan().NumHidden() > 0);
	TestEqual(TEXT("Collider count unchanged"), After.Colliders.Num(), Before.Colliders.Num());
	TestEqual(TEXT("Building count unchanged"), After.Buildings.Num(), Before.Buildings.Num());
	TestEqual(TEXT("Part count unchanged"), After.Parts.Num(), Before.Parts.Num());
	for (int32 i = 0; i < FMath::Min(Before.Colliders.Num(), After.Colliders.Num()); ++i)
	{
		const FAethervaleTownCollider& A = Before.Colliders[i];
		const FAethervaleTownCollider& B = After.Colliders[i];
		TestTrue(*A.Id, A.Id == B.Id && A.X == B.X && A.Z == B.Z && A.HalfW == B.HalfW && A.HalfD == B.HalfD && A.YawDeg == B.YawDeg);
	}
	for (int32 i = 0; i < FMath::Min(Before.Buildings.Num(), After.Buildings.Num()); ++i)
	{
		const FAethervaleTownBuilding& A = Before.Buildings[i];
		const FAethervaleTownBuilding& B = After.Buildings[i];
		TestTrue(*A.Id, A.MinX == B.MinX && A.MaxX == B.MaxX && A.MinZ == B.MinZ && A.MaxZ == B.MaxZ
			&& A.bHasDoor == B.bHasDoor && A.Door.X == B.Door.X && A.Door.Z == B.Door.Z && A.Door.Width == B.Door.Width);
	}
	for (int32 i = 0; i < Before.Colliders.Num(); ++i)
	{
		FTransform Xf;
		if (Props->GetKingsmarketBodyTransform(Before.Colliders[i].Id, Xf))
		{
			TestTrue(FString::Printf(TEXT("%s body stays on its collider"), *Before.Colliders[i].Id),
				Xf.GetLocation().Equals(BodiesBefore[i].GetLocation(), 0.01));
		}
	}
	// Ceilings, when the roof work is present, are never hidden.
	for (int32 i = 0; i < After.Parts.Num(); ++i)
	{
		const FAethervaleTownPart& P = After.Parts[i];
		if (P.RoofOf == INDEX_NONE && P.ColliderId.IsEmpty() && !P.bCylinder
			&& (P.YMax - P.YMin) > 0.05 && (P.YMax - P.YMin) <= 0.35 && P.HalfW > 1.0 && P.HalfD > 1.0)
		{
			for (const FAethervaleTownBuilding& B : After.Buildings)
			{
				if (P.CeilingOf != INDEX_NONE || (FMath::IsNearlyEqual(P.YMax, B.WallHeight, 0.01) && P.X > B.MinX && P.X < B.MaxX && P.Z > B.MinZ && P.Z < B.MaxZ))
				{
					TestFalse(TEXT("Interior ceiling stays visible"), Props->IsKingsmarketFallbackPartHidden(i));
				}
			}
		}
	}
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleRoofVisibilityWritesTest, "Aethervale.Kingsmarket.RoofVisibilityOnlyWhenChanged",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleRoofVisibilityWritesTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!World)
	{
		AddError(TEXT("Could not create test world"));
		return false;
	}
	AAethervaleZonePropsActor* Props = World->SpawnActor<AAethervaleZonePropsActor>();
	if (!Props)
	{
		World->DestroyWorld(false);
		return false;
	}
	TArray<FAethervaleTownCollider> Colliders;
	FAethervaleKingsmarket::LoadColliders(Colliders);
	Props->BuildKingsmarket(Colliders);
	const int32 Buildings = Props->GetKingsmarketLayout().Buildings.Num();
	TestTrue(TEXT("Town has roofs"), Buildings > 0);

	// Roofs are already visible, so repeated updates must not write visibility.
	for (int32 i = 0; i < 5; ++i)
	{
		Props->UpdateKingsmarketRoofs(0.0, 0.0);
	}
	TestEqual(TEXT("No visibility writes while every roof is already visible"), Props->GetKingsmarketRoofVisibilityWrites(), 0);

	// A roof that was hidden is restored once, and only that roof is written.
	if (UInstancedStaticMeshComponent* Roof = const_cast<UInstancedStaticMeshComponent*>(Props->GetKingsmarketRoof(0)))
	{
		Roof->SetVisibility(false, false);
		Props->UpdateKingsmarketRoofs(0.0, 0.0);
		TestEqual(TEXT("One write restores the hidden roof"), Props->GetKingsmarketRoofVisibilityWrites(), 1);
		TestTrue(TEXT("Hidden roof is visible again"), Roof->IsVisible() && !Roof->bHiddenInGame);
		Props->UpdateKingsmarketRoofs(0.0, 0.0);
		TestEqual(TEXT("Next update writes nothing"), Props->GetKingsmarketRoofVisibilityWrites(), 1);
	}
	else
	{
		AddError(TEXT("Roof 0 missing"));
	}
	for (int32 i = 0; i < Buildings; ++i)
	{
		TestFalse(FString::Printf(TEXT("Roof %d stays visible"), i), Props->IsKingsmarketRoofHidden(i));
	}
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitCameraCollisionTest, "Aethervale.Kingsmarket.Kit.HiddenPartsBlockCamera",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitCameraCollisionTest::RunTest(const FString& Parameters)
{
	TArray<FAethervaleTownCollider> Colliders;
	if (!TestTrue(TEXT("Kingsmarket colliders load"), FAethervaleKingsmarket::LoadColliders(Colliders)))
	{
		return false;
	}
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World))
	{
		return false;
	}
	AAethervaleZonePropsActor* Props = World->SpawnActor<AAethervaleZonePropsActor>();
	if (!TestNotNull(TEXT("Props actor"), Props))
	{
		World->DestroyWorld(false);
		return false;
	}
	Props->BuildKingsmarket(Colliders);
	const FAethervaleTownLayout L = Props->GetKingsmarketLayout();

	struct FCameraTrace
	{
		FString Name;
		FVector Start;
		FVector End;
		bool bCameraShouldHit = true;
	};
	auto Ue = [](double X, double Y, double Z)
	{
		const aethervale::UnrealVec3 U = aethervale::FAethervaleCoords::WireToUnrealPos({ X, Y, Z });
		return FVector(U.x, U.y, U.z);
	};
	TArray<FCameraTrace> Traces;
	auto AddTrace = [&Traces, &Ue](const FString& Name, const FVector& From, const FVector& To, bool bShouldHit = true)
	{
		FCameraTrace Trace;
		Trace.Name = Name;
		Trace.Start = Ue(From.X, From.Y, From.Z);
		Trace.End = Ue(To.X, To.Y, To.Z);
		Trace.bCameraShouldHit = bShouldHit;
		Traces.Add(Trace);
	};

	// Trace positions below are wire X, height, wire Z.
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		const double CX = 0.5 * (B.MinX + B.MaxX);
		const double CZ = 0.5 * (B.MinZ + B.MaxZ);
		const double HX = 0.5 * (B.MaxX - B.MinX);
		const double HZ = 0.5 * (B.MaxZ - B.MinZ);
		double DX = 1.0;
		double DZ = 0.0;
		if (B.bHasDoor)
		{
			if (B.Door.bAlongX) { DX = 0.0; DZ = B.Door.Z >= CZ ? 1.0 : -1.0; }
			else { DX = B.Door.X >= CX ? 1.0 : -1.0; DZ = 0.0; }
		}
		const double Half = DX != 0.0 ? HX : HZ;
		// The wall opposite the door is solid.
		AddTrace(B.Id + TEXT(" wall"), FVector(CX - DX * (Half + 2.0), 2.0, CZ - DZ * (Half + 2.0)),
			FVector(CX - DX * (Half - 1.5), 2.0, CZ - DZ * (Half - 1.5)));
		// Stop just above the ceiling so only the roof can block this trace.
		AddTrace(B.Id + TEXT(" roof"), FVector(CX, B.WallHeight + 20.0, CZ), FVector(CX, B.WallHeight + 0.02, CZ));
		if (B.bHasDoor)
		{
			const double LintelY = FMath::Min(3.2, B.WallHeight - 1.0) + 0.4;
			AddTrace(B.Id + TEXT(" lintel"), FVector(B.Door.X + DX * 2.0, LintelY, B.Door.Z + DZ * 2.0),
				FVector(B.Door.X - DX * 1.5, LintelY, B.Door.Z - DZ * 1.5));
			AddTrace(B.Id + TEXT(" doorway stays open"), FVector(B.Door.X + DX * 2.0, 1.5, B.Door.Z + DZ * 2.0),
				FVector(B.Door.X - DX * 1.5, 1.5, B.Door.Z - DZ * 1.5), false);
		}
	}
	int32 CityWallTraces = 0;
	int32 TowerTraces = 0;
	for (const FAethervaleTownCollider& C : L.Colliders)
	{
		if (C.Source == TEXT("city_wall"))
		{
			const bool bAlongX = C.HalfW >= C.HalfD;
			const double Y = 0.5 * (C.YMin + C.YMax);
			AddTrace(C.Id + TEXT(" city wall"),
				FVector(C.X + (bAlongX ? 0.0 : -3.0), Y, C.Z + (bAlongX ? -3.0 : 0.0)),
				FVector(C.X + (bAlongX ? 0.0 : 3.0), Y, C.Z + (bAlongX ? 3.0 : 0.0)));
			++CityWallTraces;
		}
		else if (C.Source == TEXT("gate_tower"))
		{
			AddTrace(C.Id + TEXT(" tower"), FVector(C.X, C.YMax + 5.0, C.Z), FVector(C.X, C.YMax - 1.0, C.Z));
			++TowerTraces;
		}
	}
	if (TestTrue(TEXT("Town has a gate"), L.bHasGate))
	{
		const FAethervaleTownDoor& G = L.Gate;
		AddTrace(TEXT("gate upper section"),
			FVector(G.X + (G.bAlongX ? 0.0 : -3.0), 7.0, G.Z + (G.bAlongX ? -3.0 : 0.0)),
			FVector(G.X + (G.bAlongX ? 0.0 : 3.0), 7.0, G.Z + (G.bAlongX ? 3.0 : 0.0)));
		AddTrace(TEXT("gate passage stays open"),
			FVector(G.X + (G.bAlongX ? 0.0 : -3.0), 1.5, G.Z + (G.bAlongX ? -3.0 : 0.0)),
			FVector(G.X + (G.bAlongX ? 0.0 : 3.0), 1.5, G.Z + (G.bAlongX ? 3.0 : 0.0)), false);
	}
	TestTrue(TEXT("City wall traces exist"), CityWallTraces > 0);
	TestTrue(TEXT("Tower traces exist"), TowerTraces > 0);

	auto Hits = [World](const FCameraTrace& Trace, ECollisionChannel Channel)
	{
		FHitResult Hit;
		const FCollisionQueryParams Params(SCENE_QUERY_STAT(AethervaleKitCameraTest), false);
		return World->LineTraceSingleByChannel(Hit, Trace.Start, Trace.End, Channel, Params);
	};
	auto PawnSweepHits = [World](const FCameraTrace& Trace)
	{
		FHitResult Hit;
		const FCollisionQueryParams Params(SCENE_QUERY_STAT(AethervaleKitPawnTest), false);
		return World->SweepSingleByChannel(Hit, Trace.Start, Trace.End, FQuat::Identity, ECC_Pawn,
			FCollisionShape::MakeSphere(20.0f), Params);
	};

	TArray<bool> PawnBefore;
	TArray<bool> SweepBefore;
	TArray<bool> VisibilityBefore;
	for (const FCameraTrace& Trace : Traces)
	{
		PawnBefore.Add(Hits(Trace, ECC_Pawn));
		SweepBefore.Add(PawnSweepHits(Trace));
		VisibilityBefore.Add(Hits(Trace, ECC_Visibility));
	}
	const int32 InstancesBefore = Props->GetKingsmarketInstanceCount();

	// Without the kit, the visible fallback city walls, gate and towers block the camera too.
	if (TestEqual(TEXT("Plain build has no swapped parts before applying the kit"),
		Props->GetKingsmarketKitPlan().Placements.Num(), 0))
	{
		int32 FortificationTraces = 0;
		for (int32 i = 0; i < Traces.Num(); ++i)
		{
			const FCameraTrace& Trace = Traces[i];
			TestFalse(Trace.Name + TEXT(": plain build does not block pawns"), PawnBefore[i]);
			TestFalse(Trace.Name + TEXT(": plain build does not block pawn sweeps"), SweepBefore[i]);
			TestFalse(Trace.Name + TEXT(": plain build does not block visibility or click picking"), VisibilityBefore[i]);
			const bool bFortification = Trace.Name.EndsWith(TEXT(" city wall")) || Trace.Name.EndsWith(TEXT(" tower"))
				|| Trace.Name == TEXT("gate upper section");
			if (bFortification)
			{
				++FortificationTraces;
				FHitResult Hit;
				const FCollisionQueryParams Params(SCENE_QUERY_STAT(AethervalePlainFortificationTest), false);
				if (TestTrue(Trace.Name + TEXT(": plain build blocks the camera"),
					World->LineTraceSingleByChannel(Hit, Trace.Start, Trace.End, ECC_Camera, Params)))
				{
					const UPrimitiveComponent* Comp = Hit.GetComponent();
					if (TestNotNull(Trace.Name + TEXT(": plain build camera hit component"), Comp))
					{
						TestTrue(Trace.Name + TEXT(": plain build blocker is visible"), Comp->IsVisible() && !Comp->bHiddenInGame);
						TestTrue(Trace.Name + TEXT(": plain build blocker is query only"), Comp->GetCollisionEnabled() == ECollisionEnabled::QueryOnly);
						for (int32 Channel = 0; Channel < static_cast<int32>(ECC_MAX); ++Channel)
						{
							const ECollisionChannel C = static_cast<ECollisionChannel>(Channel);
							if (C == ECC_Camera)
							{
								TestTrue(TEXT("Plain fortification blocks the camera channel"), Comp->GetCollisionResponseToChannel(C) == ECR_Block);
							}
							else
							{
								TestTrue(TEXT("Plain fortification ignores every other channel"), Comp->GetCollisionResponseToChannel(C) == ECR_Ignore);
							}
						}
					}
				}
			}
			else if (Trace.Name == TEXT("gate passage stays open"))
			{
				TestFalse(TEXT("Plain build gate passage stays open to the camera"), Hits(Trace, ECC_Camera));
			}
		}
		TestEqual(TEXT("Every plain city wall, tower and the gate were traced"), FortificationTraces, CityWallTraces + TowerTraces + 1);
	}

	Props->ApplyKingsmarketKitSlots(AethervaleKitTest::AllMockSlots());
	// The roof update must not reveal the hidden blockers.
	Props->UpdateKingsmarketRoofs(0.0, 0.0);
	const FAethervaleKitPlan& Plan = Props->GetKingsmarketKitPlan();
	TestTrue(TEXT("Mock bindings hide replaced parts"), Plan.NumHidden() > 0);
	TestEqual(TEXT("Every fallback part keeps an instance"), Props->GetKingsmarketInstanceCount(), InstancesBefore);

	for (int32 i = 0; i < Traces.Num(); ++i)
	{
		const FCameraTrace& Trace = Traces[i];
		FHitResult Hit;
		const FCollisionQueryParams Params(SCENE_QUERY_STAT(AethervaleKitCameraTest), false);
		const bool bHit = World->LineTraceSingleByChannel(Hit, Trace.Start, Trace.End, ECC_Camera, Params);
		if (Trace.bCameraShouldHit)
		{
			if (TestTrue(Trace.Name + TEXT(" blocks the camera"), bHit))
			{
				const UPrimitiveComponent* Comp = Hit.GetComponent();
				TestTrue(Trace.Name + TEXT(" camera hit is an invisible full-size blocker"),
					Comp && (!Comp->IsVisible() || Comp->bHiddenInGame)
					&& Comp->GetCollisionResponseToChannel(ECC_Camera) == ECR_Block);
			}
		}
		else
		{
			TestFalse(Trace.Name, bHit);
		}
		TestTrue(Trace.Name + TEXT(" does not newly block pawns"), !Hits(Trace, ECC_Pawn) || PawnBefore[i]);
		TestTrue(Trace.Name + TEXT(" does not newly block pawn sweeps"), !PawnSweepHits(Trace) || SweepBefore[i]);
		TestTrue(Trace.Name + TEXT(" does not newly block visibility or click picking"),
			!Hits(Trace, ECC_Visibility) || VisibilityBefore[i]);
	}

	TArray<UInstancedStaticMeshComponent*> Components;
	Props->GetComponents<UInstancedStaticMeshComponent>(Components);
	for (int32 i = 0; i < L.Parts.Num(); ++i)
	{
		const FAethervaleTownPart& P = L.Parts[i];
		const FTransform Wanted = FAethervaleKingsmarket::PartTransform(P) * Props->GetActorTransform();
		bool bRendered = false;
		bool bInvisibleBlocker = false;
		for (const UInstancedStaticMeshComponent* Comp : Components)
		{
			if (!Comp)
			{
				continue;
			}
			for (int32 j = 0; j < Comp->GetInstanceCount(); ++j)
			{
				FTransform Xf;
				if (!Comp->GetInstanceTransform(j, Xf, true) || !Xf.Equals(Wanted, 0.01))
				{
					continue;
				}
				if (Comp->IsVisible() && !Comp->bHiddenInGame)
				{
					bRendered = true;
				}
				else if (Comp->GetCollisionEnabled() == ECollisionEnabled::QueryOnly
					&& Comp->GetCollisionResponseToChannel(ECC_Camera) == ECR_Block
					&& !Comp->CastShadow)
				{
					bInvisibleBlocker = true;
				}
			}
		}
		if (Plan.IsPartHidden(i))
		{
			TestFalse(FString::Printf(TEXT("Swapped part %d is not rendered"), i), bRendered);
			TestTrue(FString::Printf(TEXT("Swapped part %d keeps a full-size invisible camera blocker"), i), bInvisibleBlocker);
		}
		else if (P.CeilingOf != INDEX_NONE)
		{
			TestTrue(FString::Printf(TEXT("Ceiling part %d stays visible"), i), bRendered);
		}
	}

	const FName HiddenTag(TEXT("KingsmarketHiddenCameraBlocker"));
	int32 HiddenComponents = 0;
	for (const UInstancedStaticMeshComponent* Comp : Components)
	{
		if (Comp && Comp->ComponentTags.Contains(HiddenTag))
		{
			++HiddenComponents;
			TestFalse(TEXT("Blocker is invisible"), Comp->IsVisible());
			TestTrue(TEXT("Blocker is hidden in game"), Comp->bHiddenInGame != 0);
			for (int32 Channel = 0; Channel < static_cast<int32>(ECC_MAX); ++Channel)
			{
				const ECollisionChannel C = static_cast<ECollisionChannel>(Channel);
				if (C != ECC_Camera)
				{
					TestTrue(TEXT("Blocker ignores every channel except camera"),
						Comp->GetCollisionResponseToChannel(C) == ECR_Ignore);
				}
			}
		}
	}
	TestTrue(TEXT("Invisible blocker components exist"), HiddenComponents > 0);

	World->DestroyWorld(false);
	return true;
}

#endif
