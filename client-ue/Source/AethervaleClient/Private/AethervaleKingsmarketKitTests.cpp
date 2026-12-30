#include "AethervaleKingsmarket.h"
#include "AethervaleKingsmarketKit.h"
#include "AethervaleZonePropsActor.h"

#include "Components/InstancedStaticMeshComponent.h"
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

#endif
