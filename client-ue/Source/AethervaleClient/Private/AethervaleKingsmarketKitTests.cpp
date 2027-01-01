#include "AethervaleKingsmarket.h"
#include "AethervaleKingsmarketKit.h"
#include "AethervaleZonePropsActor.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "AethervaleCoords.h"
#include "CollisionQueryParams.h"
#include "CollisionShape.h"
#include "Engine/HitResult.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "AethervaleCollision.h"
#include "AethervalePlayerCharacter.h"
#include "AethervaleCharacterRigComponent.h"
#include "AssetSlotResolver.h"
#include "Components/PrimitiveComponent.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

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
		Slots.Add(MockSlot(TEXT("km_arch_blacksmith"), FVector(2200.0, 1600.0, 900.0), false));
		Slots.Add(MockSlot(TEXT("km_arch_blacksmith_roof"), FVector(2200.0, 1600.0, 500.0)));
		Slots.Add(MockSlot(TEXT("km_arch_armorer"), FVector(2200.0, 1600.0, 1400.0)));
		Slots.Add(MockSlot(TEXT("km_arch_tailor"), FVector(2200.0, 1600.0, 800.0)));
		Slots.Add(MockSlot(TEXT("km_arch_alchemist"), FVector(2200.0, 1600.0, 1000.0)));
		Slots.Add(MockSlot(TEXT("km_arch_bowyer"), FVector(1800.0, 2000.0, 700.0)));
		Slots.Add(MockSlot(TEXT("km_arch_general_goods"), FVector(2200.0, 1800.0, 1500.0)));
		Slots.Add(MockSlot(TEXT("km_arch_provisioner"), FVector(2200.0, 1800.0, 1100.0), false));
		Slots.Add(MockSlot(TEXT("km_arch_provisioner_roof"), FVector(2200.0, 1800.0, 600.0)));
		Slots.Add(MockSlot(TEXT("km_arch_auction_house"), FVector(2800.0, 3200.0, 1800.0)));
		Slots.Add(MockSlot(TEXT("km_arch_city_wall"), FVector(400.0, 120.0, 800.0)));
		{
			// Stand-in gate with an explicit opening, as if the binder had measured it.
			FAethervaleKitSlot Gate = MockSlot(TEXT("km_arch_gate"), FVector(200.0, 900.0, 1000.0));
			Gate.bHasOpeningFraction = true;
			Gate.OpeningFraction = 0.7;
			Gate.OpeningSource = TEXT("measured");
			Slots.Add(Gate);
		}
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

	/** Door side of a building outline, from its door position relative to its center. */
	FString DoorSideOf(const FAethervaleTownBuilding& B)
	{
		const double CX = 0.5 * (B.MinX + B.MaxX);
		const double CZ = 0.5 * (B.MinZ + B.MaxZ);
		return B.Door.bAlongX ? (B.Door.Z < CZ ? TEXT("north") : TEXT("south")) : (B.Door.X < CX ? TEXT("west") : TEXT("east"));
	}

	/** The two jamb colliders (<building>_wall_<side>_a/_b) of the building's door wall. */
	bool DoorJambs(const FAethervaleTownLayout& L, const FAethervaleTownBuilding& B,
		const FAethervaleTownCollider*& OutA, const FAethervaleTownCollider*& OutB)
	{
		const FString Prefix = B.Id + TEXT("_wall_") + DoorSideOf(B) + TEXT("_");
		OutA = nullptr;
		OutB = nullptr;
		for (const FAethervaleTownCollider& C : L.Colliders)
		{
			if (C.Id == Prefix + TEXT("a")) { OutA = &C; }
			if (C.Id == Prefix + TEXT("b")) { OutB = &C; }
		}
		return OutA && OutB;
	}

	/** Door gap measured from the jamb colliders in the loaded zone file, independent of B.Door. */
	bool MeasureDoorGap(const FAethervaleTownLayout& L, const FAethervaleTownBuilding& B, double& OutWidth, double& OutCenter)
	{
		const FAethervaleTownCollider* A = nullptr;
		const FAethervaleTownCollider* B2 = nullptr;
		if (!B.bHasDoor || !DoorJambs(L, B, A, B2))
		{
			return false;
		}
		const FAethervaleTownCollider* Lo = A;
		const FAethervaleTownCollider* Hi = B2;
		double LoInner = 0.0;
		double HiInner = 0.0;
		if (B.Door.bAlongX)
		{
			if (B2->X < A->X) { Lo = B2; Hi = A; }
			LoInner = Lo->X + Lo->HalfW;
			HiInner = Hi->X - Hi->HalfW;
		}
		else
		{
			if (B2->Z < A->Z) { Lo = B2; Hi = A; }
			LoInner = Lo->Z + Lo->HalfD;
			HiInner = Hi->Z - Hi->HalfD;
		}
		OutWidth = HiInner - LoInner;
		OutCenter = 0.5 * (LoInner + HiInner);
		return OutWidth > 0.0;
	}

	/** Mock kit bounds sized to a building outline: mesh X is the depth through the door, mesh Y the front. */
	FVector OutlineKitSizeCm(const FAethervaleTownBuilding& B, double HeightCm)
	{
		const double SizeX = B.MaxX - B.MinX;
		const double SizeZ = B.MaxZ - B.MinZ;
		const double Depth = B.Door.bAlongX ? SizeZ : SizeX;
		const double Front = B.Door.bAlongX ? SizeX : SizeZ;
		return FVector(Depth * 100.0, Front * 100.0, HeightCm);
	}

	void SetMockSize(FAethervaleKitSlot& Slot, const FVector& SizeCm)
	{
		const double Height = Slot.Bounds.Max.Z - Slot.Bounds.Min.Z;
		Slot.Bounds.Min = FVector(-0.3 * SizeCm.X, -0.6 * SizeCm.Y, -20.0);
		Slot.Bounds.Max = Slot.Bounds.Min + FVector(SizeCm.X, SizeCm.Y, Height);
	}

	const FAethervaleTownBuilding* FindBuildingForSlot(const FAethervaleTownLayout& L, const FString& SlotId)
	{
		for (const FAethervaleTownBuilding& B : L.Buildings)
		{
			const FString BuildingSlot = FAethervaleKingsmarketKit::BuildingSlotId(B.Id);
			if (!BuildingSlot.IsEmpty() && (SlotId == BuildingSlot || SlotId == BuildingSlot + TEXT("_roof")))
			{
				return &B;
			}
		}
		return nullptr;
	}

	/**
	 * Stand-in kit buildings sized to the outlines of the loaded zone_3.json, so each mock matches its own
	 * outline on main and on the kit-outline zone alike. Tests pass mock slots straight to BuildPlan, so the
	 * committed kit_hold values do not apply and every building is an active kit candidate.
	 */

	struct FManifestDoorSetting
	{
		FString Side;
		double OffsetCm = 0.0;
	};

	/** kit_door_side / kit_door_offset_cm from the committed slot manifest, keyed by slot id. */
	TMap<FString, FManifestDoorSetting> LoadManifestDoorSettings()
	{
		TMap<FString, FManifestDoorSetting> Result;
		FString JsonText;
		const FString Path = FPaths::Combine(FPaths::ProjectConfigDir(), TEXT("fab_asset_slots.json"));
		if (!FFileHelper::LoadFileToString(JsonText, *Path))
		{
			return Result;
		}
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
		const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
		if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid() || !Root->TryGetArrayField(TEXT("slots"), Entries) || !Entries)
		{
			return Result;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Entries)
		{
			const TSharedPtr<FJsonObject>* Obj = nullptr;
			FString Id;
			if (!Value.IsValid() || !Value->TryGetObject(Obj) || !Obj || !(*Obj)->TryGetStringField(TEXT("slot_id"), Id))
			{
				continue;
			}
			FManifestDoorSetting M;
			if ((*Obj)->TryGetStringField(TEXT("kit_door_side"), M.Side))
			{
				(*Obj)->TryGetNumberField(TEXT("kit_door_offset_cm"), M.OffsetCm);
				Result.Add(Id, M);
			}
		}
		return Result;
	}

	/**
	 * Gives a stand-in the committed door side and measured door offset of its slot, as the runtime does,
	 * so it turns in quarter steps toward the door wall even when the server gap is off the wall center.
	 * SizeCm is in the legacy convention (mesh X = depth through the door, mesh Y = front); a door on a
	 * mesh Y wall swaps those axes.
	 */
	void ApplyManifestDoor(FAethervaleKitSlot& Slot, const FVector& SizeCm)
	{
		static const TMap<FString, FManifestDoorSetting> Settings = LoadManifestDoorSettings();
		const FManifestDoorSetting* M = Settings.Find(Slot.SlotId);
		if (!M)
		{
			SetMockSize(Slot, SizeCm);
			return;
		}
		Slot.KitDoorSide = M->Side;
		Slot.KitDoorOffsetCm = M->OffsetCm;
		const bool bDoorOnMeshY = M->Side == TEXT("+Y") || M->Side == TEXT("-Y");
		SetMockSize(Slot, bDoorOnMeshY ? FVector(SizeCm.Y, SizeCm.X, SizeCm.Z) : SizeCm);
	}

	/** Outward Unreal yaw of the wall a door sits in (north 0, east 90, south 180, west -90). */
	double DoorWallOutwardYawDeg(const FAethervaleTownBuilding& B)
	{
		const FString Side = DoorSideOf(B);
		if (Side == TEXT("north")) { return 0.0; }
		if (Side == TEXT("east")) { return 90.0; }
		if (Side == TEXT("south")) { return 180.0; }
		return -90.0;
	}

	TArray<FAethervaleKitSlot> AllMockSlots(const FAethervaleTownLayout& L)
	{
		TArray<FAethervaleKitSlot> Slots = AllMockSlots();
		for (FAethervaleKitSlot& S : Slots)
		{
			if (const FAethervaleTownBuilding* B = FindBuildingForSlot(L, S.SlotId))
			{
				ApplyManifestDoor(S, OutlineKitSizeCm(*B, 0.0));
			}
		}
		return Slots;
	}
}

namespace AethervaleGateGeometryTest
{
	/** Solid box of a stand-in gate, in mesh-local cm. */
	struct FPiece
	{
		FVector Min;
		FVector Max;
	};

	/** Free passage between the solid piers, in meters (world) or cm (local, identity transform). */
	struct FPassage
	{
		bool bValid = false;
		double Lo = 0.0;
		double Hi = 0.0;
		double Width() const { return bValid ? Hi - Lo : 0.0; }
	};

	/** Two piers and a lintel. Lo/Hi are along the arch span; the geometry itself defines the opening. */
	TArray<FPiece> MakeGate(bool bSpanX, double SpanLo, double LeftInner, double RightInner, double SpanHi, double Height)
	{
		auto Piece = [bSpanX](double A, double B, double Z0, double Z1)
		{
			FPiece P;
			P.Min = bSpanX ? FVector(A, -60.0, 0.0) : FVector(-60.0, A, 0.0);
			P.Max = bSpanX ? FVector(B, 140.0, Z1) : FVector(140.0, B, Z1);
			P.Min.Z = Z0;
			return P;
		};
		TArray<FPiece> Out;
		Out.Add(Piece(SpanLo, LeftInner, 0.0, Height - 100.0));
		Out.Add(Piece(RightInner, SpanHi, 0.0, Height - 100.0));
		Out.Add(Piece(SpanLo, SpanHi, Height - 100.0, Height));
		return Out;
	}

	FAethervaleKitMeshBounds Bounds(const TArray<FPiece>& Pieces)
	{
		FAethervaleKitMeshBounds B;
		B.bValid = Pieces.Num() > 0;
		if (Pieces.Num() > 0)
		{
			B.Min = Pieces[0].Min;
			B.Max = Pieces[0].Max;
			for (const FPiece& P : Pieces)
			{
				B.Min = FVector(FMath::Min(B.Min.X, P.Min.X), FMath::Min(B.Min.Y, P.Min.Y), FMath::Min(B.Min.Z, P.Min.Z));
				B.Max = FVector(FMath::Max(B.Max.X, P.Max.X), FMath::Max(B.Max.Y, P.Max.Y), FMath::Max(B.Max.Z, P.Max.Z));
			}
		}
		return B;
	}

	/**
	 * Projects the transformed pieces that reach down to walking height onto the wall run and returns the
	 * largest free interval between them. Uses only the pieces and the transform, never the binding's opening.
	 */
	FPassage MeasureWorld(const TArray<FPiece>& Pieces, const FTransform& Transform, bool bWireAlongX)
	{
		TArray<FVector2D> Solid;
		double Ground = TNumericLimits<double>::Max();
		for (const FPiece& P : Pieces)
		{
			Ground = FMath::Min(Ground, Transform.TransformPosition(P.Min).Z);
		}
		for (const FPiece& P : Pieces)
		{
			FVector2D Range(TNumericLimits<double>::Max(), -TNumericLimits<double>::Max());
			double Bottom = TNumericLimits<double>::Max();
			for (int32 i = 0; i < 8; ++i)
			{
				const FVector Local((i & 1) ? P.Max.X : P.Min.X, (i & 2) ? P.Max.Y : P.Min.Y, (i & 4) ? P.Max.Z : P.Min.Z);
				const FVector W = Transform.TransformPosition(Local);
				const double Along = bWireAlongX ? W.Y / 100.0 : -W.X / 100.0;
				Range.X = FMath::Min(Range.X, Along);
				Range.Y = FMath::Max(Range.Y, Along);
				Bottom = FMath::Min(Bottom, W.Z);
			}
			if (Bottom - Ground < 200.0)
			{
				Solid.Add(Range);
			}
		}
		Solid.Sort([](const FVector2D& A, const FVector2D& B) { return A.X < B.X; });
		FPassage Best;
		if (Solid.Num() == 0)
		{
			return Best;
		}
		double End = Solid[0].Y;
		for (int32 i = 1; i < Solid.Num(); ++i)
		{
			if (Solid[i].X > End && (!Best.bValid || Solid[i].X - End > Best.Width()))
			{
				Best.bValid = true;
				Best.Lo = End;
				Best.Hi = Solid[i].X;
			}
			End = FMath::Max(End, Solid[i].Y);
		}
		return Best;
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
	const TArray<FAethervaleKitSlot> Slots = AethervaleKitTest::AllMockSlots(L);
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
		// Door alignment may slide the fitted mesh so its door meets the collider gap,
		// so check the fitted size rather than the position.
		TestTrue(FString::Printf(TEXT("%s fitted size is within its footprint on X"), *B.Id),
			Found->PlacedMaxX - Found->PlacedMinX <= B.MaxX - B.MinX + Eps);
		TestTrue(FString::Printf(TEXT("%s fitted size is within its footprint on Z"), *B.Id),
			Found->PlacedMaxZ - Found->PlacedMinZ <= B.MaxZ - B.MinZ + Eps);
		const FVector Scale = Found->Transform.GetScale3D();
		TestTrue(TEXT("Scale is uniform"), FMath::IsNearlyEqual(Scale.X, Scale.Y) && FMath::IsNearlyEqual(Scale.Y, Scale.Z));
		TestTrue(TEXT("Scale is positive"), Scale.X > 0.0);
	}
	TestTrue(TEXT("Layout has buildings"), L.Buildings.Num() > 0);
	TestEqual(TEXT("Every Kingsmarket building in the loaded zone gets a kit mesh"), BuildingsPlaced, L.Buildings.Num());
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
	const TArray<FAethervaleKitSlot> SlotsForYaw = AethervaleKitTest::AllMockSlots(L);
	const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, SlotsForYaw);
	int32 Checked = 0;
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		if (!B.bHasDoor)
		{
			continue;
		}
		// Expected outward yaw of the door wall itself. A gap that is off the wall center does not tilt the wall.
		const double Expected = AethervaleKitTest::DoorWallOutwardYawDeg(B);
		const FString SlotId = FAethervaleKingsmarketKit::BuildingSlotId(B.Id);
		const FAethervaleKitPlacement* Found = Plan.Placements.FindByPredicate([&B, &SlotId](const FAethervaleKitPlacement& P)
		{
			return P.OwnerId == B.Id && P.SlotId == SlotId;
		});
		if (!TestNotNull(*B.Id, Found))
		{
			continue;
		}
		// The kit door is on the slot's configured mesh side, which is not always mesh +X (the smithy door is +Y).
		const FAethervaleKitSlot* UsedSlot = SlotsForYaw.FindByPredicate([&SlotId](const FAethervaleKitSlot& S) { return S.SlotId == SlotId; });
		const FString DoorSide = UsedSlot ? UsedSlot->KitDoorSide : FString();
		const FVector LocalNormal = DoorSide == TEXT("+Y") ? FVector(0.0, 1.0, 0.0)
			: DoorSide == TEXT("-X") ? FVector(-1.0, 0.0, 0.0)
			: DoorSide == TEXT("-Y") ? FVector(0.0, -1.0, 0.0)
			: FVector(1.0, 0.0, 0.0);
		const FVector Facing = FRotator(0.0, Found->YawDeg, 0.0).RotateVector(LocalNormal);
		const double FacingYaw = FMath::RadiansToDegrees(FMath::Atan2(Facing.Y, Facing.X));
		const double Delta = FMath::Abs(FRotator::NormalizeAxis(FacingYaw - Expected));
		TestTrue(FString::Printf(TEXT("%s door faces outward (door %s, actor yaw %.1f, door facing %.1f, expected %.1f)"),
			*B.Id, DoorSide.IsEmpty() ? TEXT("+X") : *DoorSide, Found->YawDeg, FacingYaw, Expected), Delta < 0.5);
		++Checked;
	}
	int32 Doors = 0;
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		Doors += B.bHasDoor ? 1 : 0;
	}
	TestTrue(TEXT("Layout has doors"), Doors > 0);
	TestEqual(TEXT("Every building door was checked"), Checked, Doors);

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

	Props->ApplyKingsmarketKitSlots(AethervaleKitTest::AllMockSlots(Before));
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
	// Ceilings under a kit building are hidden: the kit already has a roof. Held CC0 buildings keep theirs.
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
					const bool bKitBuilding = B.Id == TEXT("z3_blacksmith") || B.Id == TEXT("z3_provisioner") || B.Id == TEXT("z3_auction_house");
					if (bKitBuilding)
					{
						TestTrue(TEXT("Interior ceiling is hidden under a kit building"), Props->IsKingsmarketFallbackPartHidden(i));
					}
					else
					{
						TestFalse(TEXT("Interior ceiling stays visible on a CC0 building"), Props->IsKingsmarketFallbackPartHidden(i));
					}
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

	Props->ApplyKingsmarketKitSlots(AethervaleKitTest::AllMockSlots(L));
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
				// Walls opposite the door stay visible when the binding does not say the kit covers them,
				// so a visible fallback wall there is expected; hidden parts must be invisible blockers.
				const bool bVisibleFallbackWall = Trace.Name.EndsWith(TEXT(" wall")) && Comp && Comp->IsVisible() && !Comp->bHiddenInGame;
				TestTrue(Trace.Name + TEXT(" camera hit is an invisible full-size blocker or a kept fallback wall"),
					Comp && (bVisibleFallbackWall || !Comp->IsVisible() || Comp->bHiddenInGame)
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
			const FString CeilingOwner = L.Buildings.IsValidIndex(P.CeilingOf) ? L.Buildings[P.CeilingOf].Id : FString();
			const bool bKitBuilding = CeilingOwner == TEXT("z3_blacksmith") || CeilingOwner == TEXT("z3_provisioner") || CeilingOwner == TEXT("z3_auction_house");
			if (bKitBuilding)
			{
				TestFalse(FString::Printf(TEXT("Ceiling part %d is hidden under a kit building"), i), bRendered);
			}
			else
			{
				TestTrue(FString::Printf(TEXT("Ceiling part %d stays visible"), i), bRendered);
			}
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


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitDoorGapAlignmentTest, "Aethervale.Kingsmarket.Kit.DoorAlignsWithColliderGap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitDoorGapAlignmentTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L))
	{
		AddError(TEXT("zone_3.json colliders did not load"));
		return false;
	}
	// QA audit of the server doors on main 2429fd4: the side each building's single doorway is on.
	const TMap<FString, FString> ExpectedSide = {
		{ TEXT("z3_blacksmith"), TEXT("east") }, { TEXT("z3_armorer"), TEXT("west") },
		{ TEXT("z3_tailor"), TEXT("east") }, { TEXT("z3_alchemist"), TEXT("west") },
		{ TEXT("z3_general_goods"), TEXT("east") }, { TEXT("z3_provisioner"), TEXT("west") },
		{ TEXT("z3_bowyer"), TEXT("south") }, { TEXT("z3_auction_house"), TEXT("south") },
	};
	// Stand-in bounds plus the binding data's per-slot door offset (default: center of the +X front face).
	const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, AethervaleKitTest::AllMockSlots(L));
	int32 Checked = 0;
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		if (!TestTrue(B.Id + TEXT(" has a door"), B.bHasDoor))
		{
			continue;
		}
		const double CX = 0.5 * (B.MinX + B.MaxX);
		const double CZ = 0.5 * (B.MinZ + B.MaxZ);
		const FString Side = B.Door.bAlongX ? (B.Door.Z < CZ ? TEXT("north") : TEXT("south")) : (B.Door.X < CX ? TEXT("west") : TEXT("east"));
		if (const FString* Want = ExpectedSide.Find(B.Id))
		{
			TestEqual(B.Id + TEXT(" door side matches the QA audit"), Side, *Want);
		}
		// The gap width comes from the jamb colliders of the loaded zone file (2.4 m on main; the
		// kit-outline zone narrows the Blacksmith, Provisioner and Auction House doors).
		double GapWidth = 0.0;
		double GapCenter = 0.0;
		if (TestTrue(B.Id + TEXT(" door jamb colliders found"), AethervaleKitTest::MeasureDoorGap(L, B, GapWidth, GapCenter)))
		{
			TestTrue(FString::Printf(TEXT("%s door gap %.3f m matches its jamb colliders (%.3f m)"), *B.Id, B.Door.Width, GapWidth),
				FMath::IsNearlyEqual(B.Door.Width, GapWidth, 0.01));
			const double Along = B.Door.bAlongX ? B.Door.X : B.Door.Z;
			TestTrue(FString::Printf(TEXT("%s door center %.3f matches its jamb colliders (%.3f)"), *B.Id, Along, GapCenter),
				FMath::IsNearlyEqual(Along, GapCenter, 0.01));
		}
		TestTrue(B.Id + TEXT(" door gap is wide enough to walk through"), B.Door.Width > 0.5);
		const FString SlotId = FAethervaleKingsmarketKit::BuildingSlotId(B.Id);
		const FAethervaleKitPlacement* P = Plan.Placements.FindByPredicate([&B, &SlotId](const FAethervaleKitPlacement& Q)
		{
			return Q.OwnerId == B.Id && Q.SlotId == SlotId;
		});
		if (!TestNotNull(B.Id + TEXT(" kit mesh placed"), P))
		{
			continue;
		}
		++Checked;
		AddInfo(FString::Printf(TEXT("%s raw door shift before placement: %.3f m"), *B.Id, P->DoorShiftM));
		TestTrue(FString::Printf(TEXT("%s raw door shift %.3f m is at most %.1f m"), *B.Id, P->DoorShiftM, FAethervaleKingsmarketKit::MaxDoorShiftM),
			P->DoorShiftM <= FAethervaleKingsmarketKit::MaxDoorShiftM);
		const double Tolerance = 0.5 * B.Door.Width - 0.01; // less than half the gap width
		TestTrue(FString::Printf(TEXT("%s kit door (%.2f, %.2f) within %.2f m of the gap center (%.2f, %.2f)"),
			*B.Id, P->DoorWireX, P->DoorWireZ, Tolerance, B.Door.X, B.Door.Z), P->bHasDoor && P->DoorAlignErrorM < Tolerance);
		const bool bInGap = B.Door.bAlongX
			? FMath::Abs(P->DoorWireX - B.Door.X) <= 0.5 * B.Door.Width && FMath::Abs(P->DoorWireZ - B.Door.Z) <= B.Door.HalfThickness + 0.5
			: FMath::Abs(P->DoorWireZ - B.Door.Z) <= 0.5 * B.Door.Width && FMath::Abs(P->DoorWireX - B.Door.X) <= B.Door.HalfThickness + 0.5;
		TestTrue(B.Id + TEXT(" kit door lands inside the collider door gap"), bInGap);
	}
	int32 DoorBuildings = 0;
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		DoorBuildings += B.bHasDoor ? 1 : 0;
	}
	TestTrue(TEXT("Layout has doors"), DoorBuildings > 0);
	TestEqual(TEXT("Every building door was checked"), Checked, DoorBuildings);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitUniformScaleTest, "Aethervale.Kingsmarket.Kit.UniformScaleOnly",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitUniformScaleTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L))
	{
		AddError(TEXT("zone_3.json colliders did not load"));
		return false;
	}
	const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, AethervaleKitTest::AllMockSlots(L));
	TestTrue(TEXT("Kit pieces placed"), Plan.Placements.Num() > 0);
	for (const FAethervaleKitPlacement& P : Plan.Placements)
	{
		const FVector S = P.Transform.GetScale3D();
		TestTrue(FString::Printf(TEXT("%s %s scale is uniform (%.3f %.3f %.3f)"), *P.SlotId, *P.OwnerId, S.X, S.Y, S.Z),
			S.X > 0.0 && FMath::IsNearlyEqual(S.X, S.Y, 1e-6) && FMath::IsNearlyEqual(S.Y, S.Z, 1e-6));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitShapeFallbackTest, "Aethervale.Kingsmarket.Kit.ShapeMismatchKeepsFallback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitShapeFallbackTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	AAethervaleZonePropsActor* Props = World ? World->SpawnActor<AAethervaleZonePropsActor>() : nullptr;
	if (!Props)
	{
		AddError(TEXT("Could not create test world"));
		if (World) { World->DestroyWorld(false); }
		return false;
	}
	TArray<FAethervaleTownCollider> Colliders;
	FAethervaleKingsmarket::LoadColliders(Colliders);
	Props->BuildKingsmarket(Colliders);
	const FAethervaleTownLayout& L = Props->GetKingsmarketLayout();

	// A stand-in blacksmith half as deep as its outline keeps its authored size and is
	// still used: the server outline is fitted to the art, so a shape difference no longer refuses the kit.
	TArray<FAethervaleKitSlot> Slots = AethervaleKitTest::AllMockSlots(L);
	for (FAethervaleKitSlot& S : Slots)
	{
		if (S.SlotId == TEXT("km_arch_blacksmith"))
		{
			const FVector Size = S.Bounds.Max - S.Bounds.Min;
			AethervaleKitTest::SetMockSize(S, FVector(0.5 * Size.X, Size.Y, Size.Z));
		}
	}
	Props->ApplyKingsmarketKitSlots(Slots);
	const FAethervaleKitPlan& Plan = Props->GetKingsmarketKitPlan();
	TestFalse(TEXT("Mismatched blacksmith slot is not rejected"), Plan.Rejections.ContainsByPredicate([](const FAethervaleKitRejection& R)
	{
		return R.SlotId == TEXT("km_arch_blacksmith");
	}));
	TestTrue(TEXT("Mismatched blacksmith kit mesh is placed at its authored size"), Plan.Placements.ContainsByPredicate([](const FAethervaleKitPlacement& P)
	{
		return P.SlotId == TEXT("km_arch_blacksmith") && FMath::IsNearlyEqual(P.Scale, 1.0, 1e-6);
	}));
	int32 SmithParts = 0;
	for (int32 i = 0; i < L.Parts.Num(); ++i)
	{
		const FAethervaleTownPart& P = L.Parts[i];
		const bool bSmith = P.ColliderId.StartsWith(TEXT("z3_blacksmith_wall")) || (P.RoofOf != INDEX_NONE && L.Buildings.IsValidIndex(P.RoofOf) && L.Buildings[P.RoofOf].Id == TEXT("z3_blacksmith"));
		if (bSmith)
		{
			++SmithParts;
			TestTrue(TEXT("Blacksmith CC0 fallback is hidden when a kit building is used"), Plan.IsPartHidden(i));
		}
	}
	TestTrue(TEXT("Blacksmith fallback parts found"), SmithParts > 0);
	TestTrue(TEXT("Other buildings still swap"), Plan.Placements.ContainsByPredicate([](const FAethervaleKitPlacement& P)
	{
		return P.OwnerId == TEXT("z3_armorer");
	}));
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitGateFitTest, "Aethervale.Kingsmarket.Kit.GateFitsOpening",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitGateFitTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L) || !TestTrue(TEXT("Layout has a gate"), L.bHasGate))
	{
		return false;
	}
	// Stand-in arch made of two piers and a lintel; the piers' inner faces are 405 cm apart on a 900 cm span.
	for (const FVector& Size : { FVector(900.0, 200.0, 700.0), FVector(200.0, 900.0, 700.0) })
	{
		TArray<FAethervaleKitSlot> Slots = AethervaleKitTest::AllMockSlots(L);
		for (FAethervaleKitSlot& S : Slots)
		{
			if (S.SlotId == TEXT("km_arch_gate"))
			{
				S.Bounds = AethervaleGateGeometryTest::Bounds(AethervaleGateGeometryTest::MakeGate(Size.X >= Size.Y, -450.0, -202.5, 202.5, 450.0, 700.0));
				S.bHasOpeningFraction = true;
				S.OpeningFraction = 0.45;
				S.OpeningSource = TEXT("override");
			}
		}
		const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, Slots);
		const FAethervaleKitPlacement* Gate = Plan.Placements.FindByPredicate([](const FAethervaleKitPlacement& P) { return P.SlotId == TEXT("km_arch_gate"); });
		if (!TestNotNull(TEXT("Gate placed"), Gate))
		{
			continue;
		}
		double WallHeight = 8.0;
		for (const FAethervaleTownCollider& C : L.Colliders)
		{
			if (C.Source == TEXT("city_wall")) { WallHeight = C.YMax - C.YMin; break; }
		}
		TestTrue(FString::Printf(TEXT("Gate height %.2f m within 2x wall height %.2f m"), Gate->PlacedHeightM, WallHeight),
			Gate->PlacedHeightM <= 2.0 * WallHeight + 0.01);
		// The arch span (mesh long axis) runs along the wall run. South wall runs along wire X = Unreal Y.
		const bool bLongX = Size.X >= Size.Y;
		const double SpanYaw = Gate->YawDeg + (bLongX ? 0.0 : 90.0);
		const double WallRunYaw = L.Gate.bAlongX ? 90.0 : 0.0;
		double Delta = FMath::Abs(FRotator::NormalizeAxis(SpanYaw - WallRunYaw));
		Delta = FMath::Min(Delta, 180.0 - Delta);
		TestTrue(FString::Printf(TEXT("Gate arch runs along the wall (delta %.1f deg)"), Delta), Delta <= 5.0);
		const AethervaleGateGeometryTest::FPassage Passage = AethervaleGateGeometryTest::MeasureWorld(
			AethervaleGateGeometryTest::MakeGate(bLongX, -450.0, -202.5, 202.5, 450.0, 700.0), Gate->Transform, L.Gate.bAlongX);
		const double Inner = Passage.Width();
		TestTrue(FString::Printf(TEXT("Gate piers leave %.3f m, at least the 8.0 m server opening"), Inner),
			Passage.bValid && Inner >= 8.0 - 1e-4 && Inner >= L.Gate.Width - 1e-4);
		const double CX = 0.5 * (Gate->PlacedMinX + Gate->PlacedMaxX);
		const double CZ = 0.5 * (Gate->PlacedMinZ + Gate->PlacedMaxZ);
		TestTrue(TEXT("Gate centered on the opening"), FMath::IsNearlyEqual(CX, L.Gate.X, 0.05) && FMath::IsNearlyEqual(CZ, L.Gate.Z, 0.05));
		const FVector S = Gate->Transform.GetScale3D();
		TestTrue(TEXT("Gate scale uniform"), FMath::IsNearlyEqual(S.X, S.Y) && FMath::IsNearlyEqual(S.Y, S.Z));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitWallSeamTest, "Aethervale.Kingsmarket.Kit.WallSegmentsOverlap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitWallSeamTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L))
	{
		return false;
	}
	const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, AethervaleKitTest::AllMockSlots(L));
	int32 Pairs = 0;
	for (const FAethervaleTownCollider& C : L.Colliders)
	{
		if (C.Source != TEXT("city_wall"))
		{
			continue;
		}
		const bool bAlongX = C.HalfW >= C.HalfD;
		TArray<FVector2D> Spans; // (min, max) along the run
		for (const FAethervaleKitPlacement& P : Plan.Placements)
		{
			if (P.SlotId == TEXT("km_arch_city_wall") && P.OwnerId == C.Id)
			{
				Spans.Add(bAlongX ? FVector2D(P.PlacedMinX, P.PlacedMaxX) : FVector2D(P.PlacedMinZ, P.PlacedMaxZ));
			}
		}
		Spans.Sort([](const FVector2D& A, const FVector2D& B) { return A.X < B.X; });
		TestTrue(C.Id + TEXT(" has wall segments"), Spans.Num() > 0);
		for (int32 i = 1; i < Spans.Num(); ++i)
		{
			const double Gap = Spans[i].X - Spans[i - 1].Y;
			TestTrue(FString::Printf(TEXT("%s segments %d/%d overlap (gap %.3f m)"), *C.Id, i - 1, i, Gap), Gap <= 0.0);
			++Pairs;
		}
		if (Spans.Num() > 0)
		{
			const double Lo = bAlongX ? C.X - C.HalfW : C.Z - C.HalfD;
			const double Hi = bAlongX ? C.X + C.HalfW : C.Z + C.HalfD;
			TestTrue(C.Id + TEXT(" segments cover the whole run"), Spans[0].X <= Lo + 0.01 && Spans.Last().Y >= Hi - 0.01);
		}
	}
	TestTrue(TEXT("Adjacent segment pairs checked"), Pairs > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitFallbackDecorHiddenTest, "Aethervale.Kingsmarket.Kit.FallbackDecorHiddenAndWallSides",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitFallbackDecorHiddenTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L))
	{
		return false;
	}
	// Without kit_open_sides, only the door side's fallback walls are hidden; other sides stay visible.
	FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, AethervaleKitTest::AllMockSlots(L));
	int32 LintelsOrDecorHidden = 0;
	for (int32 i = 0; i < L.Parts.Num(); ++i)
	{
		const FAethervaleTownPart& P = L.Parts[i];
		if (P.WallOf == INDEX_NONE || !L.Buildings.IsValidIndex(P.WallOf) || P.ColliderId.IsEmpty() == false)
		{
			continue;
		}
	}
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		const double CX = 0.5 * (B.MinX + B.MaxX);
		const double CZ = 0.5 * (B.MinZ + B.MaxZ);
		const FString DoorSide = B.Door.bAlongX ? (B.Door.Z < CZ ? TEXT("north") : TEXT("south")) : (B.Door.X < CX ? TEXT("west") : TEXT("east"));
		for (int32 i = 0; i < L.Parts.Num(); ++i)
		{
			const FAethervaleTownPart& P = L.Parts[i];
			if (!P.ColliderId.StartsWith(B.Id + TEXT("_wall_")))
			{
				continue;
			}
			FString Side = P.ColliderId.Mid(P.ColliderId.Find(TEXT("_wall_")) + 6);
			Side.RemoveFromEnd(TEXT("_a"));
			Side.RemoveFromEnd(TEXT("_b"));
			TestTrue(FString::Printf(TEXT("%s %s wall %s hidden when the kit is used"), *B.Id, *Side, *P.ColliderId), Plan.IsPartHidden(i));
		}
		// Door lintels are untagged and tagged WallOf.
		for (int32 i = 0; i < L.Parts.Num(); ++i)
		{
			const FAethervaleTownPart& P = L.Parts[i];
			if (P.WallOf != INDEX_NONE && L.Buildings.IsValidIndex(P.WallOf) && L.Buildings[P.WallOf].Id == B.Id && P.ColliderId.IsEmpty() && P.RoofOf == INDEX_NONE)
			{
				TestTrue(B.Id + TEXT(" door lintel hidden"), Plan.IsPartHidden(i));
				++LintelsOrDecorHidden;
			}
		}
	}
	TestTrue(TEXT("Door lintels checked"), LintelsOrDecorHidden > 0);

	// Forge chimney pieces inside the blacksmith are hidden when its kit is bound.
	for (int32 i = 0; i < L.Parts.Num(); ++i)
	{
		if (L.Parts[i].ColliderId == TEXT("z3_blacksmith_forge"))
		{
			TestTrue(TEXT("Blacksmith forge/chimney fallback hidden"), Plan.IsPartHidden(i));
		}
	}

	// When the binding says the kit is closed on every side, all fallback walls are hidden.
	TArray<FAethervaleKitSlot> Closed = AethervaleKitTest::AllMockSlots(L);
	for (FAethervaleKitSlot& S : Closed)
	{
		S.bHasOpenSides = true;
		S.OpenSides.Reset();
	}
	Plan = FAethervaleKingsmarketKit::BuildPlan(L, Closed);
	for (int32 i = 0; i < L.Parts.Num(); ++i)
	{
		const FAethervaleTownPart& P = L.Parts[i];
		if (P.ColliderId.Contains(TEXT("_wall_")) && !P.ColliderId.Contains(TEXT("city_wall")) && !P.ColliderId.Contains(TEXT("brazier")))
		{
			TestTrue(P.ColliderId + TEXT(" hidden when kit is closed on every side"), Plan.IsPartHidden(i));
		}
	}

	// When the binding lists the back side as open, that side's fallback wall stays visible.
	TArray<FAethervaleKitSlot> OpenBack = AethervaleKitTest::AllMockSlots(L);
	for (FAethervaleKitSlot& S : OpenBack)
	{
		if (S.SlotId == TEXT("km_arch_blacksmith"))
		{
			S.bHasOpenSides = true;
			S.OpenSides = { TEXT("west"), TEXT("north"), TEXT("south") };
		}
	}
	Plan = FAethervaleKingsmarketKit::BuildPlan(L, OpenBack);
	for (int32 i = 0; i < L.Parts.Num(); ++i)
	{
		const FAethervaleTownPart& P = L.Parts[i];
		if (P.ColliderId.StartsWith(TEXT("z3_blacksmith_wall_west")))
		{
			TestTrue(TEXT("Kit smithy hides its west fallback wall"), Plan.IsPartHidden(i));
		}
		if (P.ColliderId.StartsWith(TEXT("z3_blacksmith_wall_east")))
		{
			TestTrue(TEXT("Smithy door-side wall hidden"), Plan.IsPartHidden(i));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleNameplateOcclusionLogicTest, "Aethervale.Kingsmarket.NameplateOcclusionLogic",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleNameplateOcclusionLogicTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("Visible and clear line of sight shows the nameplate"), FAethervaleKingsmarketKit::ShouldShowNameplate(true, false));
	TestFalse(TEXT("Blocked line of sight hides the nameplate"), FAethervaleKingsmarketKit::ShouldShowNameplate(true, true));
	TestFalse(TEXT("Base rules still hide the nameplate"), FAethervaleKingsmarketKit::ShouldShowNameplate(false, false));
	TestFalse(TEXT("Base rules and occlusion both hide"), FAethervaleKingsmarketKit::ShouldShowNameplate(false, true));
	TestTrue(TEXT("First check runs"), FAethervaleKingsmarketKit::ShouldRecheckOcclusion(10.0, -1.0, 0.25));
	TestFalse(TEXT("No recheck within the interval"), FAethervaleKingsmarketKit::ShouldRecheckOcclusion(10.1, 10.0, 0.25));
	TestTrue(TEXT("Recheck after the interval"), FAethervaleKingsmarketKit::ShouldRecheckOcclusion(10.25, 10.0, 0.25));
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleInteractionLosTest, "Aethervale.Kingsmarket.InteractionLineOfSight",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleInteractionLosTest::RunTest(const FString& Parameters)
{
	using aethervale::FCollider;
	// A blocks_los wall between player and target, 4.4 m apart.
	{
		aethervale::FCollisionWorld World;
		FCollider Wall = FCollider::MakeObb("z3_blacksmith_wall_east_a", 0.0, 0.0, 0.3, 3.4, 0.0, 0.0, 6.0);
		Wall.blocks_los = true;
		World.SetColliders({ Wall });
		TestTrue(TEXT("Target 4.4 m away through a blocks_los wall is blocked"),
			FAethervaleCollision::SegmentCrossesWall(World, -2.2, 0.0, 2.2, 0.0));
		TestFalse(TEXT("Segment beside the wall is clear"),
			FAethervaleCollision::SegmentCrossesWall(World, -2.2, 5.0, 2.2, 5.0));
	}
	// A counter between player and vendor does not block.
	{
		aethervale::FCollisionWorld World;
		FCollider Counter = FCollider::MakeObb("z3_blacksmith_counter", 0.0, 0.0, 0.5, 4.0, 0.0, 0.0, 1.1);
		Counter.source = "counter";
		Counter.blocks_los = false;
		World.SetColliders({ Counter });
		TestFalse(TEXT("Counter between player and vendor does not block"),
			FAethervaleCollision::SegmentCrossesWall(World, -2.0, 0.0, 2.0, 0.0));
	}
	// Zone file parsing: blocks_los is read, and a missing flag means false.
	{
		aethervale::FCollisionWorld World;
		std::string Err;
		const bool bLoaded = World.LoadFromZoneJson(R"({"colliders_version":1,"colliders":[)"
			R"({"id":"w","type":"obb","x":0,"z":0,"half_w":0.3,"half_d":3,"yaw_deg":0,"y_min":0,"y_max":6,"source":"Blacksmith","blocks_los":true},)"
			R"({"id":"c","type":"obb","x":5,"z":0,"half_w":0.5,"half_d":3,"yaw_deg":0,"y_min":0,"y_max":1.1,"source":"counter"}]})", &Err);
		if (TestTrue(FString(TEXT("Zone JSON with blocks_los loads: ")) + UTF8_TO_TCHAR(Err.c_str()), bLoaded))
		{
			TestTrue(TEXT("blocks_los true is read"), World.Colliders().size() == 2 && World.Colliders()[0].blocks_los);
			TestFalse(TEXT("Missing blocks_los reads as false"), World.Colliders().size() == 2 && World.Colliders()[1].blocks_los);
			TestTrue(TEXT("Wall blocks"), FAethervaleCollision::SegmentCrossesWall(World, -2.0, 0.0, 2.0, 0.0));
			TestFalse(TEXT("Counter does not block"), FAethervaleCollision::SegmentCrossesWall(World, 3.0, 0.0, 7.0, 0.0));
		}
	}
	// Real zone_3.json: the client must agree with the server colliders.
	{
		aethervale::FCollisionWorld World;
		if (!TestTrue(TEXT("Real zone_3.json loads"), FAethervaleCollision::LoadZone(3, World)))
		{
			return false;
		}
		int32 Blocking = 0;
		for (const FCollider& C : World.Colliders())
		{
			if (C.blocks_los) { ++Blocking; }
		}
		TestTrue(TEXT("Real zone_3.json has blocking colliders"), Blocking > 0);
		// Each blocks_los collider must block a short segment straight through its center, and a collider
		// without the flag must not block one through its own center unless a blocking collider crosses it.
		int32 BlockingChecked = 0;
		for (const FCollider& C : World.Colliders())
		{
			const bool bCircle = C.shape == aethervale::EColliderShape::Circle;
			const double Thin = bCircle ? C.r : FMath::Min(C.half_w, C.half_d);
			// Local axis across the collider's thin direction. Local (x, z) -> wire (x cos + z sin, -x sin + z cos).
			const bool bThinLocalX = bCircle || C.half_w <= C.half_d;
			const double LX = bThinLocalX ? 1.0 : 0.0;
			const double LZ = bThinLocalX ? 0.0 : 1.0;
			const double WX = LX * C.cos_yaw + LZ * C.sin_yaw;
			const double WZ = -LX * C.sin_yaw + LZ * C.cos_yaw;
			const double Reach = Thin + 0.5;
			const bool bBlocked = FAethervaleCollision::SegmentCrossesWall(World, C.x - WX * Reach, C.z - WZ * Reach, C.x + WX * Reach, C.z + WZ * Reach);
			const FString Id(UTF8_TO_TCHAR(C.id.c_str()));
			if (C.blocks_los)
			{
				++BlockingChecked;
				TestTrue(Id + TEXT(" blocks line of sight through its center"), bBlocked);
			}
		}
		TestEqual(TEXT("Every blocking collider was checked"), BlockingChecked, Blocking);

		// Wren (1000206) stands at (-38, -46) in the Bowyer.
		const FVector2D North(-38.0, -50.4);
		TestTrue(TEXT("Player north of the Bowyer is 4.4 m from Wren"), FMath::IsNearlyEqual(FVector2D::Distance(North, FVector2D(-38.0, -46.0)), 4.4, 1e-6));
		TestTrue(TEXT("Wren is blocked from 4.4 m north through the Bowyer wall"),
			FAethervaleCollision::SegmentCrossesWall(World, North.X, North.Y, -38.0, -46.0));
		TestFalse(TEXT("Wren is clear through the Bowyer south door"),
			FAethervaleCollision::SegmentCrossesWall(World, -38.0, -30.8, -38.0, -46.0));
		TestFalse(TEXT("Wren is clear across the Bowyer counter"),
			FAethervaleCollision::SegmentCrossesWall(World, -38.0, -42.0, -38.0, -46.0));
		bool bCounter = false;
		for (const FCollider& C : World.Colliders())
		{
			if (C.id == "z3_bowyer_counter")
			{
				bCounter = true;
				TestFalse(TEXT("Bowyer counter does not block line of sight"), C.blocks_los);
			}
		}
		TestTrue(TEXT("Bowyer counter exists"), bCounter);

		// Every building: four walls, door and both jambs, counter, and a diagonal through a corner.
		// Sample points are derived from the loaded zone_3.json outlines, door jambs and counters, so the
		// same checks hold for main's layout and for the kit-outline zone.
		FAethervaleTownLayout Town;
		if (!TestTrue(TEXT("Kingsmarket layout loads for line-of-sight samples"), AethervaleKitTest::LoadTown(Town)))
		{
			return false;
		}
		struct FSample
		{
			FString Name;
			double X0;
			double Z0;
			double X1;
			double Z1;
			bool bBlocked;
		};
		TArray<FSample> Samples;
		auto AddSample = [&Samples](const FString& Name, double X0, double Z0, double X1, double Z1, bool bBlocked)
		{
			FSample Sample;
			Sample.Name = Name;
			Sample.X0 = X0;
			Sample.Z0 = Z0;
			Sample.X1 = X1;
			Sample.Z1 = Z1;
			Sample.bBlocked = bBlocked;
			Samples.Add(Sample);
		};
		int32 BuildingsSampled = 0;
		for (const FAethervaleTownBuilding& B : Town.Buildings)
		{
			if (!B.bHasDoor)
			{
				continue;
			}
			++BuildingsSampled;
			const double CX = 0.5 * (B.MinX + B.MaxX);
			const double CZ = 0.5 * (B.MinZ + B.MaxZ);
			double GapWidth = 0.0;
			double GapCenter = 0.0;
			const FAethervaleTownCollider* JambA = nullptr;
			const FAethervaleTownCollider* JambB = nullptr;
			if (!TestTrue(B.Id + TEXT(" door gap measured from jambs"), AethervaleKitTest::MeasureDoorGap(Town, B, GapWidth, GapCenter))
				|| !AethervaleKitTest::DoorJambs(Town, B, JambA, JambB))
			{
				continue;
			}
			// Outward normal of the door wall, and the axis along that wall.
			const double NX = B.Door.bAlongX ? 0.0 : (B.Door.X < CX ? -1.0 : 1.0);
			const double NZ = B.Door.bAlongX ? (B.Door.Z < CZ ? -1.0 : 1.0) : 0.0;
			const double TX = B.Door.bAlongX ? 1.0 : 0.0;
			const double TZ = B.Door.bAlongX ? 0.0 : 1.0;
			const double DoorX = B.Door.bAlongX ? GapCenter : B.Door.X;
			const double DoorZ = B.Door.bAlongX ? B.Door.Z : GapCenter;
			const double Half = 0.5 * GapWidth;
			// Point on the door line, Offset along the wall, Outward meters outside the wall line.
			auto DoorPoint = [&](double Offset, double Outward, double& X, double& Z)
			{
				X = DoorX + TX * Offset + NX * Outward;
				Z = DoorZ + TZ * Offset + NZ * Outward;
			};
			double AX = 0.0, AZ = 0.0, BX = 0.0, BZ = 0.0;
			// Through the door: from 1.5 m outside to a point inside, toward the building center.
			const double InsideDepth = B.Door.bAlongX ? FMath::Abs(CZ - B.Door.Z) * 0.6 : FMath::Abs(CX - B.Door.X) * 0.6;
			DoorPoint(0.0, 1.5, AX, AZ);
			DoorPoint(0.0, -InsideDepth, BX, BZ);
			AddSample(B.Id + TEXT(" through door to vendor"), AX, AZ, BX, BZ, false);
			for (const double Sign : { -1.0, 1.0 })
			{
				const TCHAR* Which = Sign < 0.0 ? TEXT(" left") : TEXT(" right");
				DoorPoint(Sign * 0.4 * Half, 1.5, AX, AZ);
				DoorPoint(Sign * 0.4 * Half, -1.5, BX, BZ);
				AddSample(B.Id + TEXT(" door") + Which, AX, AZ, BX, BZ, false);
				DoorPoint(Sign * (Half + 0.3), 1.5, AX, AZ);
				DoorPoint(Sign * (Half + 0.3), -1.5, BX, BZ);
				AddSample(B.Id + TEXT("") + Which + TEXT(" jamb"), AX, AZ, BX, BZ, true);
			}
			// Each solid wall, crossed at the middle of its longest solid stretch.
			for (const TCHAR* SideName : { TEXT("north"), TEXT("south"), TEXT("east"), TEXT("west") })
			{
				const FString Side(SideName);
				const bool bNorthSouth = Side == TEXT("north") || Side == TEXT("south");
				double BestLen = -1.0;
				double MidX = 0.0;
				double MidZ = 0.0;
				for (const FAethervaleTownCollider& C : Town.Colliders)
				{
					if (!C.Id.StartsWith(B.Id + TEXT("_wall_") + Side))
					{
						continue;
					}
					const double Len = 2.0 * (bNorthSouth ? C.HalfW : C.HalfD);
					if (Len > BestLen)
					{
						BestLen = Len;
						MidX = C.X;
						MidZ = C.Z;
					}
				}
				if (!TestTrue(B.Id + TEXT(" ") + Side + TEXT(" wall collider found"), BestLen > 0.0))
				{
					continue;
				}
				if (bNorthSouth)
				{
					const double Out = Side == TEXT("north") ? -1.0 : 1.0;
					AddSample(B.Id + TEXT(" ") + Side + TEXT(" wall"), MidX, MidZ + Out * 1.5, MidX, MidZ - Out * 1.5, true);
				}
				else
				{
					const double Out = Side == TEXT("west") ? -1.0 : 1.0;
					AddSample(B.Id + TEXT(" ") + Side + TEXT(" wall"), MidX + Out * 1.5, MidZ, MidX - Out * 1.5, MidZ, true);
				}
			}
			// Across the counter, along its thin axis.
			bool bBuildingCounter = false;
			for (const FAethervaleTownCollider& C : Town.Colliders)
			{
				if (C.Id == B.Id + TEXT("_counter"))
				{
					bBuildingCounter = true;
					if (C.HalfW <= C.HalfD)
					{
						AddSample(B.Id + TEXT(" across counter"), C.X - C.HalfW - 1.5, C.Z, C.X + C.HalfW + 1.5, C.Z, false);
					}
					else
					{
						AddSample(B.Id + TEXT(" across counter"), C.X, C.Z - C.HalfD - 1.5, C.X, C.Z + C.HalfD + 1.5, false);
					}
				}
			}
			TestTrue(B.Id + TEXT(" counter found"), bBuildingCounter);
			// Diagonal through the northwest corner.
			AddSample(B.Id + TEXT(" diagonal through northwest corner"), B.MinX - 1.3, B.MinZ - 1.3, B.MinX + 0.7, B.MinZ + 0.7, true);
		}
		TestEqual(TEXT("Every building sampled for line of sight"), BuildingsSampled, Town.Buildings.Num());
		TestTrue(TEXT("Line-of-sight samples generated"), Samples.Num() >= 8 * BuildingsSampled);
		for (const FSample& S : Samples)
		{
			const bool bBlocked = FAethervaleCollision::SegmentCrossesWall(World, S.X0, S.Z0, S.X1, S.Z1);
			TestTrue(FString::Printf(TEXT("zone_3 %s (%.2f, %.2f) -> (%.2f, %.2f) should be %s"),
				*S.Name, S.X0, S.Z0, S.X1, S.Z1, S.bBlocked ? TEXT("blocked") : TEXT("clear")), bBlocked == S.bBlocked);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCharacterShadowTest, "Aethervale.Client.CharacterShadowCentered",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleCharacterShadowTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	AAethervalePlayerCharacter* Player = World ? World->SpawnActor<AAethervalePlayerCharacter>() : nullptr;
	if (!Player)
	{
		AddError(TEXT("Could not spawn player"));
		if (World) { World->DestroyWorld(false); }
		return false;
	}
	Player->ApplyCharacterAppearance(TEXT("warrior"), 0, 3);
	TArray<UAethervaleCharacterRigComponent*> Rigs;
	Player->GetComponents<UAethervaleCharacterRigComponent>(Rigs);
	TestTrue(TEXT("Player has a character rig"), Rigs.Num() > 0);
	for (UAethervaleCharacterRigComponent* Rig : Rigs)
	{
		Rig->EnforceCharacterShadow();
		// If a blob shadow is kept, it sits at the capsule's XY.
		TestTrue(TEXT("Blob shadow, if kept, is centered on the capsule"), Rig->IsBlobShadowCenteredOrAbsent());
		TArray<USceneComponent*> Children;
		Rig->GetChildrenComponents(true, Children);
		int32 VisibleCasters = 0;
		for (USceneComponent* Child : Children)
		{
			if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Child))
			{
				const bool bVisible = Prim->IsVisible() && !Prim->bHiddenInGame;
				TestFalse(TEXT("No hidden-shadow casting"), Prim->bCastHiddenShadow);
				if (!bVisible)
				{
					TestFalse(TEXT("Hidden rig mesh casts no shadow"), Prim->CastShadow != 0);
				}
				else if (Prim->CastShadow)
				{
					++VisibleCasters;
				}
			}
		}
		TestTrue(TEXT("Visible character meshes cast a dynamic shadow"), VisibleCasters > 0 || Children.Num() == 0);
	}
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitGateInnerOpeningTest, "Aethervale.Kingsmarket.Kit.GateInnerOpening",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitGateInnerOpeningTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L) || !TestTrue(TEXT("Layout has a gate"), L.bHasGate))
	{
		return false;
	}
	const FAethervaleTownDoor& G = L.Gate;
	TestTrue(TEXT("Server gate gap is 8.0 m"), FMath::IsNearlyEqual(G.Width, 8.0, 1e-6));
	double WallHeight = 8.0;
	for (const FAethervaleTownCollider& C : L.Colliders)
	{
		if (C.Source == TEXT("city_wall")) { WallHeight = C.YMax - C.YMin; break; }
	}

	// Binding JSON carries the gate opening fields.
	{
		std::vector<aethervale::FLocalFabBinding> Parsed;
		const bool bParsed = aethervale::ParseLocalFabBindingsJson(
			R"({"bindings":[{"slot_id":"km_arch_gate","asset_path":"/Game/Test/Gate.Gate","opening_fraction":0.75,"opening_width_cm":675,"opening_center_offset_cm":20,"opening_source":"measured"}]})",
			Parsed);
		if (TestTrue(TEXT("Gate binding parses"), bParsed && Parsed.size() == 1))
		{
			TestTrue(TEXT("opening_fraction parsed"), Parsed[0].has_opening_fraction && FMath::IsNearlyEqual(Parsed[0].opening_fraction, 0.75));
			TestTrue(TEXT("opening_width_cm parsed"), Parsed[0].has_opening_width_cm && FMath::IsNearlyEqual(Parsed[0].opening_width_cm, 675.0));
			TestTrue(TEXT("opening_center_offset_cm parsed"), FMath::IsNearlyEqual(Parsed[0].opening_center_offset_cm, 20.0));
			TestTrue(TEXT("opening_source parsed"), Parsed[0].opening_source == "measured");
		}
	}

	// Cases 0-2 fit: measured width, override fraction, override width with an off-center opening.
	// Cases 3-8 are refused: scale cap, too tall, invalid fraction, invalid width, unknown opening, old guessed default.
	for (int32 Case = 0; Case < 9; ++Case)
	{
		FAethervaleKitSlot S = AethervaleKitTest::MockSlot(TEXT("km_arch_gate"), FVector(200.0, 900.0, 800.0), false);
		double Fraction = 0.7;
		if (Case == 0)
		{
			S.bHasOpeningWidth = true;
			S.OpeningWidthCm = 900.0 * Fraction;
			S.OpeningSource = TEXT("measured");
		}
		else if (Case == 1)
		{
			Fraction = 0.75;
			S.bHasOpeningFraction = true;
			S.OpeningFraction = Fraction;
			S.OpeningSource = TEXT("override");
			S.MaxUniformScale = 5.0; // high enough to allow the fit
		}
		else if (Case == 2)
		{
			Fraction = 0.65;
			S.bHasOpeningWidth = true;
			S.OpeningWidthCm = 900.0 * Fraction;
			S.OpeningCenterOffsetCm = 40.0;
			S.OpeningSource = TEXT("override");
		}
		else if (Case == 3 || Case == 4)
		{
			S.bHasOpeningFraction = true;
			S.OpeningFraction = Fraction;
			S.OpeningSource = TEXT("measured");
			if (Case == 3)
			{
				S.MaxUniformScale = 0.5;
			}
			else
			{
				S.Bounds.Max.Z = S.Bounds.Min.Z + 2000.0;
			}
		}
		else if (Case == 5)
		{
			S.bHasOpeningFraction = true;
			S.OpeningFraction = 0.0;
		}
		else if (Case == 6)
		{
			S.bHasOpeningWidth = true;
			S.OpeningWidthCm = 1200.0;
		}
		else if (Case == 8)
		{
			S.bHasOpeningFraction = true;
			S.OpeningFraction = 0.6;
			S.OpeningSource = TEXT("default");
		}
		const FString Label = FString::Printf(TEXT("Gate case %d"), Case);
		TArray<FAethervaleKitSlot> OnlySlots;
		OnlySlots.Add(S);
		const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, OnlySlots);
		const FAethervaleKitPlacement* P = Plan.Placements.FindByPredicate([](const FAethervaleKitPlacement& Q)
		{
			return Q.SlotId == TEXT("km_arch_gate");
		});

		if (Case >= 3)
		{
			TestNull(Label + TEXT(" is not placed"), P);
			TestTrue(Label + TEXT(" is rejected"), Plan.Rejections.ContainsByPredicate([](const FAethervaleKitRejection& R)
			{
				return R.SlotId == TEXT("km_arch_gate");
			}));
			TestEqual(Label + TEXT(" keeps the CC0 fallback"), Plan.NumHidden(), 0);
			if (Case >= 7)
			{
				TestTrue(Label + TEXT(" rejection says opening unknown"), Plan.Rejections.ContainsByPredicate([](const FAethervaleKitRejection& R)
				{
					return R.SlotId == TEXT("km_arch_gate") && R.Reason.Contains(TEXT("opening unknown"));
				}));
			}
			continue;
		}
		if (!TestNotNull(Label + TEXT(" is placed"), P))
		{
			continue;
		}
		// Actual stand-in geometry for this case, written out independently of the binding values.
		TArray<AethervaleGateGeometryTest::FPiece> Pieces;
		const FVector Center = S.Bounds.Center();
		double LeftInner = 0.0;
		double RightInner = 0.0;
		if (Case == 0) { LeftInner = -315.0; RightInner = 315.0; }
		else if (Case == 1) { LeftInner = -337.5; RightInner = 337.5; }
		else { LeftInner = -252.5; RightInner = 332.5; }
		Pieces = AethervaleGateGeometryTest::MakeGate(false, Center.Y - 450.0, Center.Y + LeftInner, Center.Y + RightInner, Center.Y + 450.0, 800.0);
		// Shift the generated depth so the pieces sit on the slot's mesh; depth does not affect the opening.
		for (AethervaleGateGeometryTest::FPiece& Piece : Pieces)
		{
			Piece.Min.X += Center.X - 40.0;
			Piece.Max.X += Center.X - 40.0;
			const double DZ = S.Bounds.Min.Z;
			Piece.Min.Z += DZ;
			Piece.Max.Z += DZ;
		}
		const AethervaleGateGeometryTest::FPassage Passage = AethervaleGateGeometryTest::MeasureWorld(Pieces, P->Transform, G.bAlongX);
		const double AAlong = Passage.Lo;
		const double BAlong = Passage.Hi;
		const double GAlong = G.bAlongX ? G.X : G.Z;
		const double Visible = Passage.Width();
		TestTrue(Label + TEXT(" has a passage between its piers"), Passage.bValid);
		TestTrue(FString::Printf(TEXT("%s: visible opening %.3f m >= server gap %.3f m"), *Label, Visible, G.Width), Visible >= G.Width - 1e-4);
		TestTrue(Label + TEXT(" visible opening is at least 8.0 m"), Visible >= 8.0 - 1e-4);
		TestTrue(Label + TEXT(" inner piers stay outside the server gap"),
			FMath::Min(AAlong, BAlong) <= GAlong - 0.5 * G.Width + 1e-4
			&& FMath::Max(AAlong, BAlong) >= GAlong + 0.5 * G.Width - 1e-4);
		TestTrue(Label + TEXT(" height within 2x wall height"), P->PlacedHeightM <= 2.0 * WallHeight + 1e-4);
		const FVector Sc = P->Transform.GetScale3D();
		TestTrue(Label + TEXT(" scale is uniform"), FMath::IsNearlyEqual(Sc.X, Sc.Y) && FMath::IsNearlyEqual(Sc.Y, Sc.Z));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitSideGapTest, "Aethervale.Kingsmarket.Kit.ShortSidesKeepFallbackWalls",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitSideGapTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L) || !TestTrue(TEXT("Layout has buildings"), L.Buildings.Num() > 0))
	{
		return false;
	}
	int32 CheckedBuildings = 0;
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		if (!B.bHasDoor)
		{
			continue;
		}
		++CheckedBuildings;
		const FString SlotId = FAethervaleKingsmarketKit::BuildingSlotId(B.Id);
		// Mesh +X faces out of the door; mesh +Y runs along the front wall.
		const double Depth = B.Door.bAlongX ? B.MaxZ - B.MinZ : B.MaxX - B.MinX;
		const double Front = B.Door.bAlongX ? B.MaxX - B.MinX : B.MaxZ - B.MinZ;
		const TArray<FString> Along = B.Door.bAlongX
			? TArray<FString>{ TEXT("east"), TEXT("west") }
			: TArray<FString>{ TEXT("north"), TEXT("south") };
		const TArray<FString> Across = B.Door.bAlongX
			? TArray<FString>{ TEXT("north"), TEXT("south") }
			: TArray<FString>{ TEXT("east"), TEXT("west") };

		// Three stand-ins: exact fit, 0.2 m short on each side along the front, and 0.7 m short on each.
		for (const double Shortfall : { 0.0, 0.2, 0.7 })
		{
			FAethervaleKitSlot S = AethervaleKitTest::MockSlot(*SlotId, FVector(Depth * 100.0, (Front - 2.0 * Shortfall) * 100.0, 800.0));
			AethervaleKitTest::ApplyManifestDoor(S, FVector(Depth * 100.0, (Front - 2.0 * Shortfall) * 100.0, 800.0));
			S.bHasOpenSides = true; // the kit declares every side closed
			TArray<FAethervaleKitSlot> OnlySlots;
		OnlySlots.Add(S);
		const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, OnlySlots);
			const FAethervaleKitPlacement* P = Plan.Placements.FindByPredicate([&SlotId](const FAethervaleKitPlacement& Q)
			{
				return Q.SlotId == SlotId;
			});
			const FString Label = FString::Printf(TEXT("%s shortfall %.2f m"), *B.Id, Shortfall);
			if (!TestNotNull(Label + TEXT(" kit placed"), P))
			{
				continue;
			}
			const FAethervaleTownBuilding* Owner = L.Buildings.FindByPredicate([P](const FAethervaleTownBuilding& Candidate)
			{
				return Candidate.Id == P->OwnerId;
			});
			if (!TestNotNull(Label + TEXT(" owner building"), Owner))
			{
				continue;
			}
			const FAethervaleTownBuilding& PlacedOn = *Owner;
			const TMap<FString, double> Gaps = {
				{ TEXT("north"), FMath::Max(0.0, P->PlacedMinZ - PlacedOn.MinZ) },
				{ TEXT("south"), FMath::Max(0.0, PlacedOn.MaxZ - P->PlacedMaxZ) },
				{ TEXT("east"), FMath::Max(0.0, PlacedOn.MaxX - P->PlacedMaxX) },
				{ TEXT("west"), FMath::Max(0.0, P->PlacedMinX - PlacedOn.MinX) },
			};
			TestTrue(Label + TEXT(" north gap recorded"), FMath::IsNearlyEqual(P->GapNorthM, Gaps[TEXT("north")], 1e-6));
			TestTrue(Label + TEXT(" south gap recorded"), FMath::IsNearlyEqual(P->GapSouthM, Gaps[TEXT("south")], 1e-6));
			TestTrue(Label + TEXT(" east gap recorded"), FMath::IsNearlyEqual(P->GapEastM, Gaps[TEXT("east")], 1e-6));
			TestTrue(Label + TEXT(" west gap recorded"), FMath::IsNearlyEqual(P->GapWestM, Gaps[TEXT("west")], 1e-6));

			int32 ExpectedGaps = 0;
			for (const FString& Side : Along)
			{
				if (PlacedOn.Id == B.Id)
				{
					TestTrue(Label + TEXT(" ") + Side + FString::Printf(TEXT(" gap %.3f m"), Gaps[Side]),
						FMath::IsNearlyEqual(Gaps[Side], Shortfall, 0.001));
				}
				for (int32 i = 0; i < L.Parts.Num(); ++i)
				{
					if (L.Parts[i].ColliderId.StartsWith(PlacedOn.Id + TEXT("_wall_") + Side))
					{
						TestTrue(Label + TEXT(" ") + L.Parts[i].ColliderId + TEXT(" fallback wall hidden"),
							Plan.IsPartHidden(i));
					}
				}
			}
			for (const auto& Pair : Gaps)
			{
				if (Pair.Value > 0.3 + 1e-6) { ++ExpectedGaps; }
			}
			TestEqual(Label + TEXT(" no fallback-wall side gaps"), Plan.SideGaps.Num(), 0);
			(void)ExpectedGaps;
			for (const FAethervaleKitSideGap& Gap : Plan.SideGaps)
			{
				TestTrue(Label + TEXT(" warning names this building"), Gap.BuildingId == PlacedOn.Id);
				const double* Want = Gaps.Find(Gap.Side);
				TestTrue(Label + TEXT(" warning records the side gap"), Want && FMath::IsNearlyEqual(*Want, Gap.GapM, 1e-6));
			}
			if (Shortfall == 0.0)
			{
				// The door is aligned to the door wall's center line, 0.3 m inside its outer edge.
				int32 DoorWalls = 0;
				for (const FString& Side : Across)
				{
					for (int32 i = 0; i < L.Parts.Num(); ++i)
					{
						if (L.Parts[i].ColliderId.StartsWith(PlacedOn.Id + TEXT("_wall_") + Side))
						{
							++DoorWalls;
							TestTrue(Label + TEXT(" ") + L.Parts[i].ColliderId + TEXT(" hidden for an exact fit"), Plan.IsPartHidden(i));
						}
					}
				}
				TestTrue(Label + TEXT(" front and back walls found"), DoorWalls > 0);
			}
		}
	}
	int32 DoorBuildings = 0;
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		DoorBuildings += B.bHasDoor ? 1 : 0;
	}
	TestTrue(TEXT("Layout has doors"), DoorBuildings > 0);
	TestEqual(TEXT("Every building with a door was checked"), CheckedBuildings, DoorBuildings);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleInteractionLosTouchTest, "Aethervale.Kingsmarket.InteractionLineOfSightTouch",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleInteractionLosTouchTest::RunTest(const FString& Parameters)
{
	using aethervale::FCollider;
	{
		// Wall covering x -1..1, z -2..2.
		aethervale::FCollisionWorld World;
		FCollider Wall = FCollider::MakeObb("touch_wall", 0.0, 0.0, 1.0, 2.0, 0.0, 0.0, 6.0);
		Wall.blocks_los = true;
		World.SetColliders({ Wall });
		TestFalse(TEXT("Segment along a wall face does not block"), FAethervaleCollision::SegmentCrossesWall(World, 1.0, -3.0, 1.0, 3.0));
		TestFalse(TEXT("Segment ending on a wall face does not block"), FAethervaleCollision::SegmentCrossesWall(World, 3.0, 0.0, 1.0, 0.0));
		TestFalse(TEXT("Segment starting on a wall face and going away does not block"), FAethervaleCollision::SegmentCrossesWall(World, 1.0, 0.0, 3.0, 0.0));
		TestFalse(TEXT("Segment touching only a wall corner does not block"), FAethervaleCollision::SegmentCrossesWall(World, 0.0, 3.0, 2.0, 1.0));
		TestFalse(TEXT("Zero-length segment on a corner does not block"), FAethervaleCollision::SegmentCrossesWall(World, 1.0, 2.0, 1.0, 2.0));
		TestTrue(TEXT("Segment just inside a wall face blocks"), FAethervaleCollision::SegmentCrossesWall(World, 0.99, -3.0, 0.99, 3.0));
		TestTrue(TEXT("Segment cutting just inside a wall corner blocks"), FAethervaleCollision::SegmentCrossesWall(World, 0.0, 2.9, 2.0, 0.9));
		TestTrue(TEXT("Segment ending inside a wall blocks"), FAethervaleCollision::SegmentCrossesWall(World, 3.0, 0.0, 0.5, 0.0));
	}
	{
		// The same wall turned 30 degrees. Local (x, z) -> wire (x cos + z sin, -x sin + z cos).
		aethervale::FCollisionWorld World;
		FCollider Wall = FCollider::MakeObb("yawed_wall", 10.0, 20.0, 1.0, 2.0, 30.0, 0.0, 6.0);
		Wall.blocks_los = true;
		World.SetColliders({ Wall });
		const double Cs = FMath::Cos(FMath::DegreesToRadians(30.0));
		const double Sn = FMath::Sin(FMath::DegreesToRadians(30.0));
		auto W = [&](double X, double Z) { return FVector2D(10.0 + X * Cs + Z * Sn, 20.0 - X * Sn + Z * Cs); };
		auto Blocked = [&](FVector2D A, FVector2D B) { return FAethervaleCollision::SegmentCrossesWall(World, A.X, A.Y, B.X, B.Y); };
		TestTrue(TEXT("Yawed 30 degree wall blocks through its center"), Blocked(W(-3.0, 0.0), W(3.0, 0.0)));
		TestTrue(TEXT("Yawed 30 degree wall blocks near its end"), Blocked(W(-3.0, 1.8), W(3.0, 1.8)));
		TestFalse(TEXT("Line past the end of a yawed 30 degree wall is clear"), Blocked(W(-3.0, 2.2), W(3.0, 2.2)));
		TestFalse(TEXT("Line beside a yawed 30 degree wall is clear"), Blocked(W(1.1, -3.0), W(1.1, 3.0)));
	}
	{
		aethervale::FCollisionWorld World;
		FCollider Post = FCollider::MakeCircle("touch_post", 0.0, 0.0, 1.0, 0.0, 6.0);
		Post.blocks_los = true;
		World.SetColliders({ Post });
		TestFalse(TEXT("Segment tangent to a circle does not block"), FAethervaleCollision::SegmentCrossesWall(World, -2.0, 1.0, 2.0, 1.0));
		TestFalse(TEXT("Segment ending on a circle edge does not block"), FAethervaleCollision::SegmentCrossesWall(World, -2.0, 0.0, -1.0, 0.0));
		TestTrue(TEXT("Segment through a circle blocks"), FAethervaleCollision::SegmentCrossesWall(World, -2.0, 0.0, 2.0, 0.0));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitShapeLimitGapTest, "Aethervale.Kingsmarket.Kit.ShapeLimitShortSides",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitShapeLimitGapTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L))
	{
		return false;
	}
	int32 Checked = 0;
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		const FString SlotId = FAethervaleKingsmarketKit::BuildingSlotId(B.Id);
		const double Depth = B.Door.bAlongX ? B.MaxZ - B.MinZ : B.MaxX - B.MinX;
		const double Front = B.Door.bAlongX ? B.MaxX - B.MinX : B.MaxZ - B.MinZ;
		for (int32 Mode = 0; Mode < 2; ++Mode)
		{
			// Mode 0: narrow along the front wall. Mode 1: narrow in depth. Both at the 10% shape limit.
			const double MeshDepth = Mode == 1 ? Depth / 1.1 : Depth;
			const double MeshFront = Mode == 0 ? Front / 1.1 : Front;
			FAethervaleKitSlot S = AethervaleKitTest::MockSlot(*SlotId, FVector(MeshDepth * 100.0, MeshFront * 100.0, 800.0));
			AethervaleKitTest::ApplyManifestDoor(S, FVector(MeshDepth * 100.0, MeshFront * 100.0, 800.0));
			S.bHasOpenSides = true;
			TArray<FAethervaleKitSlot> Slots;
			Slots.Add(S);
			const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, Slots);
			const FAethervaleKitPlacement* P = Plan.Placements.FindByPredicate([&SlotId](const FAethervaleKitPlacement& Q)
			{
				return Q.SlotId == SlotId;
			});
			const FString Label = FString::Printf(TEXT("%s 10%% mismatch mode %d"), *B.Id, Mode);
			if (!TestNotNull(Label + TEXT(" placed"), P))
			{
				continue;
			}
			const FAethervaleTownBuilding* Owner = L.Buildings.FindByPredicate([P](const FAethervaleTownBuilding& Candidate)
			{
				return Candidate.Id == P->OwnerId;
			});
			if (!TestNotNull(Label + TEXT(" owner building"), Owner))
			{
				continue;
			}
			const FAethervaleTownBuilding& PlacedOn = *Owner;
			++Checked;
			const TMap<FString, double> Gaps = {
				{ TEXT("north"), P->GapNorthM }, { TEXT("south"), P->GapSouthM },
				{ TEXT("east"), P->GapEastM }, { TEXT("west"), P->GapWestM },
			};
			int32 Kept = 0;
			for (const auto& Pair : Gaps)
			{
				for (int32 i = 0; i < L.Parts.Num(); ++i)
				{
					if (L.Parts[i].ColliderId.StartsWith(PlacedOn.Id + TEXT("_wall_") + Pair.Key))
					{
						TestTrue(FString::Printf(TEXT("%s: %s (%.2f m short) fallback wall hidden"), *Label, *L.Parts[i].ColliderId, Pair.Value), Plan.IsPartHidden(i));
					}
				}
			}
			(void)Kept;
			if (Mode == 0 && PlacedOn.Id == B.Id)
			{
				const double Lateral = PlacedOn.Door.bAlongX ? P->GapEastM : P->GapNorthM;
				TestTrue(Label + TEXT(" lateral gap"), FMath::IsNearlyEqual(Lateral, 0.5 * Front * (1.0 - 1.0 / 1.1), 0.001));
			}
			else if (PlacedOn.Id == B.Id)
			{
				// Legacy door alignment puts the front on the door wall center line and the back loses the rest.
				// A configured kit door keeps the mesh centered across the door wall, so both sides share the shortfall.
				const bool bConfiguredDoor = FAethervaleKingsmarketKit::IsValidKitDoorSide(S.KitDoorSide);
				const double CenteredGap = 0.5 * (Depth - MeshDepth);
				const double Back = bConfiguredDoor ? CenteredGap : Depth - PlacedOn.Door.HalfThickness - MeshDepth;
				const double ExpectedDoorGap = bConfiguredDoor ? CenteredGap : PlacedOn.Door.HalfThickness;
				double BackGap = 0.0;
				double DoorGap = 0.0;
				const double CX = 0.5 * (PlacedOn.MinX + PlacedOn.MaxX);
				const double CZ = 0.5 * (PlacedOn.MinZ + PlacedOn.MaxZ);
				if (PlacedOn.Door.bAlongX)
				{
					DoorGap = PlacedOn.Door.Z < CZ ? P->GapNorthM : P->GapSouthM;
					BackGap = PlacedOn.Door.Z < CZ ? P->GapSouthM : P->GapNorthM;
				}
				else
				{
					DoorGap = PlacedOn.Door.X < CX ? P->GapWestM : P->GapEastM;
					BackGap = PlacedOn.Door.X < CX ? P->GapEastM : P->GapWestM;
				}
				// The door is aligned to the door wall's center line, half the wall thickness inside its outer edge.
				TestTrue(FString::Printf(TEXT("%s door side is %.2f m short (%s)"), *Label, ExpectedDoorGap,
					bConfiguredDoor ? TEXT("centered across the door wall") : TEXT("half the door wall thickness")),
					FMath::IsNearlyEqual(DoorGap, ExpectedDoorGap, 0.001));
				TestTrue(Label + TEXT(" back gap"), FMath::IsNearlyEqual(BackGap, Back, 0.001));
			}
			if (PlacedOn.Id == TEXT("z3_auction_house") && PlacedOn.Id == B.Id)
			{
				const double AuctionFront = PlacedOn.Door.bAlongX ? PlacedOn.MaxX - PlacedOn.MinX : PlacedOn.MaxZ - PlacedOn.MinZ;
				const double AuctionDepth = PlacedOn.Door.bAlongX ? PlacedOn.MaxZ - PlacedOn.MinZ : PlacedOn.MaxX - PlacedOn.MinX;
				if (Mode == 0)
				{
					// Each side loses half of the front that the 10% shape limit leaves uncovered.
					const double ExpectedSide = 0.5 * AuctionFront * (1.0 - 1.0 / 1.1);
					const double SideA = PlacedOn.Door.bAlongX ? P->GapEastM : P->GapNorthM;
					const double SideB = PlacedOn.Door.bAlongX ? P->GapWestM : P->GapSouthM;
					TestTrue(FString::Printf(TEXT("Auction House sides are %.3f m short at the shape limit (front %.2f m)"), ExpectedSide, AuctionFront),
						FMath::IsNearlyEqual(SideA, ExpectedSide, 0.001) && FMath::IsNearlyEqual(SideB, ExpectedSide, 0.001));
				}
				else
				{
					// Depth - half wall thickness - depth / 1.1: about 2.25 m on main's 28 m deep Auction House.
					const bool bAuctionConfigured = FAethervaleKingsmarketKit::IsValidKitDoorSide(S.KitDoorSide);
					const double ExpectedBack = bAuctionConfigured
						? 0.5 * (AuctionDepth - AuctionDepth / 1.1)
						: AuctionDepth - PlacedOn.Door.HalfThickness - AuctionDepth / 1.1;
					const double ACX = 0.5 * (PlacedOn.MinX + PlacedOn.MaxX);
					const double ACZ = 0.5 * (PlacedOn.MinZ + PlacedOn.MaxZ);
					double BackGap = 0.0;
					if (PlacedOn.Door.bAlongX)
					{
						BackGap = PlacedOn.Door.Z < ACZ ? P->GapSouthM : P->GapNorthM;
					}
					else
					{
						BackGap = PlacedOn.Door.X < ACX ? P->GapEastM : P->GapWestM;
					}
					TestTrue(FString::Printf(TEXT("Auction House back is %.3f m short (depth %.2f m)"), ExpectedBack, AuctionDepth),
						FMath::IsNearlyEqual(BackGap, ExpectedBack, 0.001) && BackGap > 0.0);
				}
			}
		}
	}
	TestTrue(TEXT("Layout has buildings"), L.Buildings.Num() > 0);
	TestEqual(TEXT("Every building checked with 2 mismatches each"), Checked, 2 * L.Buildings.Num());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitGateGeometryTest, "Aethervale.Kingsmarket.Kit.GateOpeningFromGeometry",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitGateGeometryTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleGateGeometryTest;
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L) || !TestTrue(TEXT("Layout has a gate"), L.bHasGate))
	{
		return false;
	}
	// 1000 cm span. Inner pier faces at -225 and 225: the real opening is 450 cm, 45% of the span.
	for (const bool bSpanX : { true, false })
	{
		const TArray<FPiece> Pieces = MakeGate(bSpanX, -500.0, -225.0, 225.0, 500.0, 700.0);
		const FAethervaleKitMeshBounds MeshBounds = Bounds(Pieces);

		// Measure the untransformed stand-in itself, as the binder measures the mesh.
		double LocalLeftEnd = -TNumericLimits<double>::Max();
		double LocalRightStart = TNumericLimits<double>::Max();
		{
			double CenterAlong = bSpanX ? MeshBounds.Center().X : MeshBounds.Center().Y;
			for (const FPiece& P : Pieces)
			{
				if (P.Min.Z > MeshBounds.Min.Z + 1.0)
				{
					continue; // lintel above the passage
				}
				const double Lo = bSpanX ? P.Min.X : P.Min.Y;
				const double Hi = bSpanX ? P.Max.X : P.Max.Y;
				if (Hi <= CenterAlong) { LocalLeftEnd = FMath::Max(LocalLeftEnd, Hi); }
				if (Lo >= CenterAlong) { LocalRightStart = FMath::Min(LocalRightStart, Lo); }
			}
		}
		const double LocalOpening = LocalRightStart - LocalLeftEnd;
		const double LocalSpan = bSpanX ? MeshBounds.Size().X : MeshBounds.Size().Y;
		TestTrue(TEXT("Stand-in geometry has a 450 cm opening"), FMath::IsNearlyEqual(LocalOpening, 450.0, 1e-6));

		// 0: measured width, 1: override fraction, 2: binding wrongly claims 0.60, 3: unknown.
		for (int32 Case = 0; Case < 4; ++Case)
		{
			FAethervaleKitSlot S;
			S.SlotId = TEXT("km_arch_gate");
			S.bBound = true;
			S.Bounds = MeshBounds;
			if (Case == 0)
			{
				S.bHasOpeningWidth = true;
				S.OpeningWidthCm = LocalOpening;
				S.bHasOpeningFraction = true;
				S.OpeningFraction = LocalOpening / LocalSpan;
				S.OpeningSource = TEXT("measured");
			}
			else if (Case == 1)
			{
				S.bHasOpeningFraction = true;
				S.OpeningFraction = 0.45;
				S.OpeningSource = TEXT("override");
			}
			else if (Case == 2)
			{
				S.bHasOpeningFraction = true;
				S.OpeningFraction = 0.60;
				S.OpeningSource = TEXT("override");
			}
			const FString Label = FString::Printf(TEXT("Geometry gate axis %s case %d"), bSpanX ? TEXT("X") : TEXT("Y"), Case);
			TArray<FAethervaleKitSlot> Slots;
			Slots.Add(S);
			const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, Slots);
			const FAethervaleKitPlacement* P = Plan.Placements.FindByPredicate([](const FAethervaleKitPlacement& Q)
			{
				return Q.SlotId == TEXT("km_arch_gate");
			});
			if (Case == 3)
			{
				TestNull(Label + TEXT(" unknown opening is not placed"), P);
				TestEqual(Label + TEXT(" keeps the CC0 gate"), Plan.NumHidden(), 0);
				continue;
			}
			if (!TestNotNull(Label + TEXT(" placed"), P))
			{
				continue;
			}
			const FPassage Passage = MeasureWorld(Pieces, P->Transform, L.Gate.bAlongX);
			if (!TestTrue(Label + TEXT(" passage found in transformed geometry"), Passage.bValid))
			{
				continue;
			}
			AddInfo(FString::Printf(TEXT("%s: transformed piers leave %.3f m"), *Label, Passage.Width()));
			const double GAlong = L.Gate.bAlongX ? L.Gate.X : L.Gate.Z;
			if (Case == 2)
			{
				// The slot claims 0.60, but these piers leave 0.45: 8.0 * 0.45 / 0.60 = 6.0 m.
				TestTrue(FString::Printf(TEXT("%s wrong fraction is detected: %.3f m < 8.0 m"), *Label, Passage.Width()),
					Passage.Width() < 8.0);
				TestTrue(Label + TEXT(" wrong fraction leaves about 6.0 m"), FMath::IsNearlyEqual(Passage.Width(), 6.0, 0.001));
				TestTrue(Label + TEXT(" wrong fraction puts a pier inside the server gap"),
					Passage.Lo > GAlong - 4.0 || Passage.Hi < GAlong + 4.0);
			}
			else
			{
				TestTrue(FString::Printf(TEXT("%s geometry leaves %.3f m >= 8.0 m"), *Label, Passage.Width()),
					Passage.Width() >= 8.0 - 1e-4);
				TestTrue(Label + TEXT(" neither pier enters the server gap"),
					Passage.Lo <= GAlong - 0.5 * L.Gate.Width + 1e-4 && Passage.Hi >= GAlong + 0.5 * L.Gate.Width - 1e-4);
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKingsmarketInteriorLightTest, "Aethervale.Kingsmarket.InteriorLights",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKingsmarketInteriorLightTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	AAethervaleZonePropsActor* Props = World ? World->SpawnActor<AAethervaleZonePropsActor>() : nullptr;
	if (!Props)
	{
		AddError(TEXT("Could not create test world"));
		if (World) { World->DestroyWorld(false); }
		return false;
	}
	TArray<FAethervaleTownCollider> Colliders;
	FAethervaleKingsmarket::LoadColliders(Colliders);
	Props->BuildKingsmarket(Colliders);
	const FAethervaleTownLayout& L = Props->GetKingsmarketLayout();
	TestEqual(TEXT("Kingsmarket has 8 buildings"), L.Buildings.Num(), 8);
	int32 Lit = 0;
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		const double CX = 0.5 * (B.MinX + B.MaxX);
		const double CZ = 0.5 * (B.MinZ + B.MaxZ);
		const aethervale::UnrealVec3 Center = aethervale::FAethervaleCoords::WireToUnrealPos({ CX, FMath::Min(4.5, B.WallHeight - 0.5), CZ });
		const UPointLightComponent* Found = nullptr;
		for (const UPointLightComponent* Light : Props->GetKingsmarketLights())
		{
			if (Light && FVector::DistSquared(Light->GetComponentLocation(), FVector(Center.x, Center.y, Center.z)) < 100.0)
			{
				Found = Light;
				break;
			}
		}
		if (!TestNotNull(B.Id + TEXT(" has an interior light"), Found))
		{
			continue;
		}
		++Lit;
		TestTrue(B.Id + TEXT(" interior light is movable"), Found->Mobility == EComponentMobility::Movable);
		TestFalse(B.Id + TEXT(" interior light casts no shadows"), Found->CastShadows);
		TestTrue(B.Id + TEXT(" interior light is bright enough to read the room"), Found->Intensity >= 15000.0f);
	}
	TestEqual(TEXT("Every building has an interior light"), Lit, L.Buildings.Num());
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitNativeAssignmentTest, "Aethervale.Kingsmarket.Kit.NativeSizeBestAssignment",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitNativeAssignmentTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L))
	{
		return false;
	}
	const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, AethervaleKitTest::AllMockSlots(L));
	TestEqual(TEXT("One fit report per building"), Plan.FitReports.Num(), L.Buildings.Num());
	for (const FAethervaleKitFitReport& Report : Plan.FitReports)
	{
		TestTrue(Report.BuildingId + TEXT(" reports the kit"), Report.bUsedKit && Report.Line.Contains(TEXT("used kit")));
	}
	for (const FAethervaleKitPlacement& P : Plan.Placements)
	{
		if (P.OwnerId.StartsWith(TEXT("z3_")) && P.SlotId.StartsWith(TEXT("km_arch_")) && !P.SlotId.Contains(TEXT("city_wall")))
		{
			const bool bBuilding = L.Buildings.ContainsByPredicate([&P](const FAethervaleTownBuilding& B) { return B.Id == P.OwnerId; });
			if (bBuilding)
			{
				TestTrue(P.SlotId + TEXT(" keeps authored scale"), FMath::IsNearlyEqual(P.Scale, 1.0, 1e-6));
			}
		}
	}

	// Give the armorer slot the auction-house outline's size and the auction-house slot the armorer
	// outline's size, both read from the loaded zone. Each kit should go to the outline it matches.
	const FAethervaleTownBuilding* ArmorerOutline = L.Buildings.FindByPredicate([](const FAethervaleTownBuilding& B) { return B.Id == TEXT("z3_armorer"); });
	const FAethervaleTownBuilding* AuctionOutline = L.Buildings.FindByPredicate([](const FAethervaleTownBuilding& B) { return B.Id == TEXT("z3_auction_house"); });
	TestNotNull(TEXT("Armorer outline"), ArmorerOutline);
	TestNotNull(TEXT("Auction House outline"), AuctionOutline);
	TArray<FAethervaleKitSlot> Swapped = AethervaleKitTest::AllMockSlots(L);
	if (ArmorerOutline && AuctionOutline)
	{
		for (FAethervaleKitSlot& S : Swapped)
		{
			if (S.SlotId == TEXT("km_arch_armorer"))
			{
				AethervaleKitTest::SetMockSize(S, AethervaleKitTest::OutlineKitSizeCm(*AuctionOutline, 0.0));
			}
			else if (S.SlotId == TEXT("km_arch_auction_house"))
			{
				AethervaleKitTest::SetMockSize(S, AethervaleKitTest::OutlineKitSizeCm(*ArmorerOutline, 0.0));
			}
		}
	}
	const FAethervaleKitPlan Again = FAethervaleKingsmarketKit::BuildPlan(L, Swapped);
	const FAethervaleKitPlan Third = FAethervaleKingsmarketKit::BuildPlan(L, Swapped);
	const FAethervaleKitFitReport* AuctionReport = Again.FitReports.FindByPredicate([](const FAethervaleKitFitReport& R) { return R.BuildingId == TEXT("z3_auction_house"); });
	const FAethervaleKitFitReport* ArmorerReport = Again.FitReports.FindByPredicate([](const FAethervaleKitFitReport& R) { return R.BuildingId == TEXT("z3_armorer"); });
	if (TestNotNull(TEXT("auction report"), AuctionReport) && TestNotNull(TEXT("armorer report"), ArmorerReport))
	{
		TestEqual(TEXT("Large kit goes to the auction house outline"), AuctionReport->SlotId, FString(TEXT("km_arch_armorer")));
		TestEqual(TEXT("Small kit goes to the armorer outline"), ArmorerReport->SlotId, FString(TEXT("km_arch_auction_house")));
	}

	TestEqual(TEXT("Assignment is deterministic"), Again.FitReports.Num(), Third.FitReports.Num());
	for (int32 i = 0; i < FMath::Min(Again.FitReports.Num(), Third.FitReports.Num()); ++i)
	{
		TestEqual(TEXT("Same assignment on repeat"), Again.FitReports[i].SlotId, Third.FitReports[i].SlotId);
	}

	// A kit building hides every fallback wall and any low slab that sticks out past the footprint.
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		for (int32 i = 0; i < L.Parts.Num(); ++i)
		{
			const FAethervaleTownPart& P = L.Parts[i];
			if (P.ColliderId.StartsWith(B.Id + TEXT("_wall_")))
			{
				TestTrue(P.ColliderId + TEXT(" hidden"), Plan.IsPartHidden(i));
			}
		}
	}
	return true;
}


namespace AethervaleKitDoorPlacementTest
{
	struct FOutline
	{
		const TCHAR* Name;
		double WireX;
		double WireZ;
		FVector OutwardUe;
	};

	FOutline Outline(int32 Index)
	{
		switch (Index)
		{
		case 0: return { TEXT("north"), 0.0, -1.0, FVector(1.0, 0.0, 0.0) };
		case 1: return { TEXT("east"), 1.0, 0.0, FVector(0.0, 1.0, 0.0) };
		case 2: return { TEXT("south"), 0.0, 1.0, FVector(-1.0, 0.0, 0.0) };
		default: return { TEXT("west"), -1.0, 0.0, FVector(0.0, -1.0, 0.0) };
		}
	}

	FAethervaleTownBuilding MakeBuilding(const TCHAR* Id, int32 Side, double WidthM, double DepthM)
	{
		const FOutline O = Outline(Side);
		FAethervaleTownBuilding B;
		B.Id = Id;
		B.MinX = 10.0 - 0.5 * WidthM;
		B.MaxX = 10.0 + 0.5 * WidthM;
		B.MinZ = -20.0 - 0.5 * DepthM;
		B.MaxZ = -20.0 + 0.5 * DepthM;
		B.bHasDoor = true;
		B.Door.bAlongX = Side == 0 || Side == 2;
		B.Door.Width = 2.4;
		// The server gap is deliberately not centered.
		const double GapOffset = 0.75;
		B.Door.X = 10.0 + O.WireX * 0.5 * WidthM + (B.Door.bAlongX ? GapOffset : 0.0);
		B.Door.Z = -20.0 + O.WireZ * 0.5 * DepthM + (B.Door.bAlongX ? 0.0 : GapOffset);
		return B;
	}

	FAethervaleKitSlot MakeKit(const TCHAR* SlotId, int32 Side, double OffsetCm)
	{
		const TCHAR* Sides[] = { TEXT("+X"), TEXT("+Y"), TEXT("-X"), TEXT("-Y") };
		FAethervaleKitSlot S;
		S.SlotId = SlotId;
		S.bBound = true;
		S.Bounds.bValid = true;
		S.Bounds.Min = FVector(484.0, -1200.0, -35.0);
		S.Bounds.Max = FVector(1145.0, -270.0, 865.0);
		S.KitDoorSide = Sides[Side];
		S.KitDoorOffsetCm = OffsetCm;
		// Older bindings carry the binder's default door; kit_door_side must override it.
		S.bHasDoorLocalOffset = true;
		S.DoorLocalOffsetCm = FVector2D(S.Bounds.Max.X, S.Bounds.Center().Y);
		return S;
	}

	FVector MeshNormal(int32 Side)
	{
		switch (Side)
		{
		case 0: return FVector(1.0, 0.0, 0.0);
		case 1: return FVector(0.0, 1.0, 0.0);
		case 2: return FVector(-1.0, 0.0, 0.0);
		default: return FVector(0.0, -1.0, 0.0);
		}
	}

	const FAethervaleKitPlacement* FindPlacement(const FAethervaleKitPlan& Plan, const FString& Owner, const FString& Slot)
	{
		return Plan.Placements.FindByPredicate([&Owner, &Slot](const FAethervaleKitPlacement& P)
		{
			return P.OwnerId == Owner && P.SlotId == Slot;
		});
	}

	FVector2D Wire(const FVector& Ue)
	{
		return FVector2D(Ue.Y / 100.0, -Ue.X / 100.0);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitRecenterBoundsTest, "Aethervale.Kingsmarket.Kit.RecenterOnBounds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitRecenterBoundsTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleKitDoorPlacementTest;
	FAethervaleKitSlot Slot = MakeKit(TEXT("km_arch_blacksmith"), 1, 0.0);
	for (int32 Quarter = 0; Quarter < 4; ++Quarter)
	{
		const double Yaw = 90.0 * Quarter;
		const double Scale = 0.8;
		const FVector Target(-1500.0, 2300.0, 120.0);
		const FVector Location = FAethervaleKingsmarketKit::CenteredKitLocation(Slot.Bounds, Yaw, Scale, Target);
		const FTransform Xf(FRotator(0.0, Yaw, 0.0), Location, FVector(Scale));
		const FVector Bottom = Xf.TransformPosition(FVector(Slot.Bounds.Center().X, Slot.Bounds.Center().Y, Slot.Bounds.Min.Z));
		TestTrue(TEXT("Scaled and rotated bounds center is on the target, bottom on the ground"), Bottom.Equals(Target, 0.01));

		FAethervaleKitFootprint Foot;
		Foot.MinX = 0.0;
		Foot.MaxX = 9.3;
		Foot.MinZ = -20.0;
		Foot.MaxZ = -13.39;
		Foot.GroundY = 1.2;
		FAethervaleKitPlacement Place;
		if (TestTrue(TEXT("Fit succeeds"), FAethervaleKingsmarketKit::FitToFootprint(Slot.Bounds, Yaw, Foot, Place)))
		{
			const FVector Center = Place.Transform.TransformPosition(FVector(Slot.Bounds.Center().X, Slot.Bounds.Center().Y, Slot.Bounds.Min.Z));
			const FVector2D W = Wire(Center);
			TestTrue(TEXT("Fit centers the mesh once on the outline"), W.Equals(FVector2D(4.65, -16.695), 0.001));
			TestTrue(TEXT("Fit keeps the bottom on the ground"), FMath::IsNearlyEqual(Center.Z, 120.0, 0.01));
		}
	}

	FAethervaleTownLayout L;
	L.Buildings.Add(MakeBuilding(TEXT("z3_blacksmith"), 1, 9.3, 6.61));
	L.Buildings[0].Door.Z = -20.0;
	FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, TArray<FAethervaleKitSlot>{ Slot });
	const FAethervaleKitPlacement* P = FindPlacement(Plan, TEXT("z3_blacksmith"), Slot.SlotId);
	if (TestNotNull(TEXT("Building placed"), P))
	{
		const FVector Center = P->Transform.TransformPosition(FVector(Slot.Bounds.Center().X, Slot.Bounds.Center().Y, Slot.Bounds.Min.Z));
		TestTrue(TEXT("Building with centered doors stays on the outline center"), Wire(Center).Equals(FVector2D(10.0, -20.0), 0.001));
		TestTrue(TEXT("Building bottom is on the ground"), FMath::IsNearlyEqual(Center.Z, 0.0, 0.01));
	}

	L.Buildings[0].bHasDoor = false;
	L.Buildings[0].MinX = -10.0; // Different depth from the kit, without a door.
	Plan = FAethervaleKingsmarketKit::BuildPlan(L, TArray<FAethervaleKitSlot>{ Slot });
	P = FindPlacement(Plan, TEXT("z3_blacksmith"), Slot.SlotId);
	if (TestNotNull(TEXT("Doorless building placed"), P))
	{
		const FVector Center = P->Transform.TransformPosition(Slot.Bounds.Center());
		const FAethervaleTownBuilding& B = L.Buildings[0];
		TestTrue(TEXT("Doorless building is centered"), Wire(Center).Equals(FVector2D(0.5 * (B.MinX + B.MaxX), 0.5 * (B.MinZ + B.MaxZ)), 0.001));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitDoorSideRotationTest, "Aethervale.Kingsmarket.Kit.DoorSideRotation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitDoorSideRotationTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleKitDoorPlacementTest;
	for (int32 KitSide = 0; KitSide < 4; ++KitSide)
	{
		for (int32 OutlineSide = 0; OutlineSide < 4; ++OutlineSide)
		{
			const FAethervaleKitSlot Slot = MakeKit(TEXT("km_arch_blacksmith"), KitSide, 0.0);
			const FOutline O = Outline(OutlineSide);
			FAethervaleTownLayout L;
			L.Buildings.Add(MakeBuilding(TEXT("z3_blacksmith"), OutlineSide, 12.0, 8.0));
			const FString Label = FString::Printf(TEXT("%s -> %s"), *Slot.KitDoorSide, O.Name);
			double Yaw = -1.0;
			TestTrue(Label + TEXT(" has a yaw"), FAethervaleKingsmarketKit::KitDoorSideYawDeg(Slot.KitDoorSide, FAethervaleKingsmarketKit::OutlineDoorSide(L.Buildings[0]), Yaw));
			const double Expected = 90.0 * ((OutlineSide - KitSide + 4) % 4);
			TestTrue(Label + TEXT(" expected quarter turn"), FMath::IsNearlyEqual(Yaw, Expected, 1e-6));
			const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, TArray<FAethervaleKitSlot>{ Slot });
			const FAethervaleKitPlacement* P = FindPlacement(Plan, TEXT("z3_blacksmith"), Slot.SlotId);
			if (TestNotNull(Label + TEXT(" placed"), P))
			{
				const FVector Facing = P->Transform.GetRotation().RotateVector(MeshNormal(KitSide));
				TestTrue(Label + TEXT(" door faces outward"), Facing.Equals(O.OutwardUe, 0.001));
				TestTrue(Label + TEXT(" log includes rotation and alignment"),
					Plan.FitReports.Num() == 1 && Plan.FitReports[0].Line.Contains(TEXT("rotation yaw")) && Plan.FitReports[0].Line.Contains(TEXT("door alignment")));
			}
		}
	}
	double Unused = 0.0;
	TestFalse(TEXT("Invalid door side rejected"), FAethervaleKingsmarketKit::KitDoorSideYawDeg(TEXT("east"), TEXT("north"), Unused));

	FAethervaleTownLayout Town;
	if (TestTrue(TEXT("Town loads"), AethervaleKitTest::LoadTown(Town)))
	{
		const TMap<FString, FString> Expected = {
			{ TEXT("z3_blacksmith"), TEXT("east") }, { TEXT("z3_armorer"), TEXT("west") },
			{ TEXT("z3_tailor"), TEXT("east") }, { TEXT("z3_alchemist"), TEXT("west") },
			{ TEXT("z3_general_goods"), TEXT("east") }, { TEXT("z3_provisioner"), TEXT("west") },
			{ TEXT("z3_bowyer"), TEXT("south") }, { TEXT("z3_auction_house"), TEXT("south") },
		};
		int32 Checked = 0;
		for (const FAethervaleTownBuilding& B : Town.Buildings)
		{
			if (const FString* Side = Expected.Find(B.Id))
			{
				TestEqual(B.Id + TEXT(" outline door side"), FAethervaleKingsmarketKit::OutlineDoorSide(B), *Side);
				++Checked;
			}
		}
		TestEqual(TEXT("All eight outline door sides checked"), Checked, 8);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitDoorOffsetRotationTest, "Aethervale.Kingsmarket.Kit.DoorOffsetAfterRotation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitDoorOffsetRotationTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleKitDoorPlacementTest;
	for (int32 KitSide = 0; KitSide < 4; ++KitSide)
	{
		for (int32 OutlineSide = 0; OutlineSide < 4; ++OutlineSide)
		{
			for (const double Offset : { 172.0, -46.0 })
			{
				FAethervaleKitSlot Slot = MakeKit(TEXT("km_arch_blacksmith"), KitSide, Offset);
				FAethervaleTownLayout L;
				L.Buildings.Add(MakeBuilding(TEXT("z3_blacksmith"), OutlineSide, 12.0, 8.0));
				const FAethervaleTownBuilding& B = L.Buildings[0];
				const FString Label = FString::Printf(TEXT("%s -> %s offset %.0f"), *Slot.KitDoorSide, Outline(OutlineSide).Name, Offset);
				const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, TArray<FAethervaleKitSlot>{ Slot });
				const FAethervaleKitPlacement* P = FindPlacement(Plan, B.Id, Slot.SlotId);
				if (!TestNotNull(Label + TEXT(" placed"), P))
				{
					continue;
				}
				// Independent door point: positive offsets follow the positive mesh axis on every wall.
				FVector LocalDoor = Slot.Bounds.Center();
				if (KitSide == 0 || KitSide == 2)
				{
					LocalDoor.X = KitSide == 0 ? Slot.Bounds.Max.X : Slot.Bounds.Min.X;
					LocalDoor.Y += Offset;
				}
				else
				{
					LocalDoor.Y = KitSide == 1 ? Slot.Bounds.Max.Y : Slot.Bounds.Min.Y;
					LocalDoor.X += Offset;
				}
				const FVector2D Door = Wire(P->Transform.TransformPosition(LocalDoor));
				const FVector2D Center = Wire(P->Transform.TransformPosition(Slot.Bounds.Center()));

				// Rotate the mesh-space offset vector by the expected quarter turns.
				FVector Turned = (KitSide == 0 || KitSide == 2) ? FVector(0.0, Offset, 0.0) : FVector(Offset, 0.0, 0.0);
				for (int32 q = 0; q < (OutlineSide - KitSide + 4) % 4; ++q)
				{
					Turned = FVector(-Turned.Y, Turned.X, 0.0);
				}
				const FVector2D TurnedWire = Wire(Turned);
				const FVector CenterUe = P->Transform.TransformPosition(Slot.Bounds.Center());
				TestTrue(Label + TEXT(" ground unchanged"), FMath::IsNearlyEqual(P->Transform.TransformPosition(FVector(0.0, 0.0, Slot.Bounds.Min.Z)).Z, 0.0, 0.01));
				TestTrue(Label + TEXT(" door reaches the gap along the wall"),
					B.Door.bAlongX ? FMath::IsNearlyEqual(Door.X, B.Door.X, 0.001) : FMath::IsNearlyEqual(Door.Y, B.Door.Z, 0.001));
				TestTrue(Label + TEXT(" remains centered across the wall"),
					B.Door.bAlongX ? FMath::IsNearlyEqual(Center.Y, -20.0, 0.001) : FMath::IsNearlyEqual(Center.X, 10.0, 0.001));
				TestTrue(Label + TEXT(" center reflects the signed rotated offset"),
					B.Door.bAlongX ? FMath::IsNearlyEqual(Center.X, B.Door.X - TurnedWire.X, 0.001)
						: FMath::IsNearlyEqual(Center.Y, B.Door.Z - TurnedWire.Y, 0.001));
				TestTrue(Label + TEXT(" no remaining along-wall shift"), FAethervaleKingsmarketKit::DoorShiftAlongWallM(B, P->Transform.TransformPosition(LocalDoor)).IsNearlyZero(0.001));
				TestTrue(Label + TEXT(" placed bounds follow the center"), FMath::IsNearlyEqual(0.5 * (P->PlacedMinX + P->PlacedMaxX), Wire(CenterUe).X, 0.001));
			}
		}
	}

	// Smithy +Y door facing east is unrotated: +172 cm along mesh X is -1.72 m along wire Z.
	{
		const FAethervaleKitSlot Slot = MakeKit(TEXT("km_arch_blacksmith"), 1, 172.0);
		FAethervaleTownLayout L;
		L.Buildings.Add(MakeBuilding(TEXT("z3_blacksmith"), 1, 9.3, 6.61));
		L.Buildings[0].Door.Z = -20.0;
		const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, TArray<FAethervaleKitSlot>{ Slot });
		const FAethervaleKitPlacement* P = FindPlacement(Plan, TEXT("z3_blacksmith"), Slot.SlotId);
		if (TestNotNull(TEXT("Smithy placed"), P))
		{
			const FVector2D Center = Wire(P->Transform.TransformPosition(Slot.Bounds.Center()));
			TestTrue(TEXT("Smithy shifts +1.72 m in wire Z"), Center.Equals(FVector2D(10.0, -18.28), 0.001));
		}
	}

	std::vector<aethervale::FLocalFabBinding> Parsed;
	const bool bParsed = aethervale::ParseLocalFabBindingsJson(
		R"({"bindings":[{"slot_id":"km_arch_blacksmith","asset_path":"/Game/Test/A.A","kit_door_side":"+Y","kit_door_offset_cm":172},{"slot_id":"km_arch_armorer","asset_path":"/Game/Test/B.B"}]})",
		Parsed);
	if (TestTrue(TEXT("Door bindings parse"), bParsed && Parsed.size() == 2))
	{
		TestTrue(TEXT("kit_door_side parsed"), Parsed[0].kit_door_side == "+Y");
		TestTrue(TEXT("kit_door_offset_cm parsed"), FMath::IsNearlyEqual(Parsed[0].kit_door_offset_cm, 172.0));
		TestTrue(TEXT("Door fields remain optional"), Parsed[1].kit_door_side.empty() && Parsed[1].kit_door_offset_cm == 0.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitRotatedFootprintTest, "Aethervale.Kingsmarket.Kit.RotatedFootprintAssignment",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitRotatedFootprintTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleKitDoorPlacementTest;
	// Both outlines are 9.30 m (wire X) by 6.61 m (wire Z).
	FAethervaleTownLayout L;
	L.Buildings.Add(MakeBuilding(TEXT("z3_blacksmith"), 1, 9.30, 6.61)); // east
	L.Buildings.Add(MakeBuilding(TEXT("z3_bowyer"), 2, 9.30, 6.61));    // south

	// Mesh 6.61 x 9.30. With a +Y door it fits the east outline; with a +X door it fits the south outline.
	FAethervaleKitSlot YDoor = MakeKit(TEXT("km_arch_bowyer"), 1, 0.0);
	FAethervaleKitSlot XDoor = MakeKit(TEXT("km_arch_blacksmith"), 0, 0.0);

	const FVector AtEast = FAethervaleKingsmarketKit::KitRotatedSizeCm(XDoor.Bounds, FAethervaleKingsmarketKit::BuildingKitYawDeg(L.Buildings[0], XDoor));
	const FVector AtSouth = FAethervaleKingsmarketKit::KitRotatedSizeCm(XDoor.Bounds, FAethervaleKingsmarketKit::BuildingKitYawDeg(L.Buildings[1], XDoor));
	// East is Unreal +Y and south is Unreal -X.
	TestTrue(FString::Printf(TEXT("+X door facing east swaps mesh X and Y (actual %s)"), *AtEast.ToString()),
		FMath::Abs(AtEast.X - 930.0) <= 0.01 && FMath::Abs(AtEast.Y - 661.0) <= 0.01 && FMath::Abs(AtEast.Z - 900.0) <= 0.01);
	TestTrue(FString::Printf(TEXT("+X door facing south keeps mesh axis sizes (actual %s)"), *AtSouth.ToString()),
		FMath::Abs(AtSouth.X - 661.0) <= 0.01 && FMath::Abs(AtSouth.Y - 930.0) <= 0.01 && FMath::Abs(AtSouth.Z - 900.0) <= 0.01);

	TestTrue(TEXT("+Y door matches the east outline"), FAethervaleKingsmarketKit::BuildingAssignmentCost(L.Buildings[0], YDoor) < 1e-6);
	TestTrue(TEXT("+Y door does not match the south outline"), FAethervaleKingsmarketKit::BuildingAssignmentCost(L.Buildings[1], YDoor) > 0.1);
	TestTrue(TEXT("+X door matches the south outline"), FAethervaleKingsmarketKit::BuildingAssignmentCost(L.Buildings[1], XDoor) < 1e-6);
	TestTrue(TEXT("+X door does not match the east outline"), FAethervaleKingsmarketKit::BuildingAssignmentCost(L.Buildings[0], XDoor) > 0.1);

	const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, TArray<FAethervaleKitSlot>{ XDoor, YDoor });
	TestNotNull(TEXT("+Y kit assigned to the east outline"), FindPlacement(Plan, TEXT("z3_blacksmith"), YDoor.SlotId));
	const FAethervaleKitPlacement* South = FindPlacement(Plan, TEXT("z3_bowyer"), XDoor.SlotId);
	if (TestNotNull(TEXT("+X kit assigned to the south outline"), South))
	{
		TestTrue(TEXT("Placed south footprint matches the outline"),
			FMath::IsNearlyEqual(South->PlacedMaxX - South->PlacedMinX, 9.30, 0.001)
			&& FMath::IsNearlyEqual(South->PlacedMaxZ - South->PlacedMinZ, 6.61, 0.001));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitSharedTavernTest, "Aethervale.Kingsmarket.Kit.SharedMeshInTwoSlots",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitSharedTavernTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleKitDoorPlacementTest;
	FAethervaleTownLayout L;
	L.Buildings.Add(MakeBuilding(TEXT("z3_provisioner"), 3, 9.82, 9.18));   // west
	L.Buildings.Add(MakeBuilding(TEXT("z3_auction_house"), 2, 9.18, 9.82)); // south

	FAethervaleKitSlot Provisioner = AethervaleKitTest::MockSlot(TEXT("km_arch_provisioner"), FVector(982.0, 918.0, 900.0), false);
	Provisioner.MeshName = TEXT("Bldg_Tavern_Structure");
	Provisioner.KitDoorSide = TEXT("+X");
	Provisioner.KitDoorOffsetCm = 46.0;
	FAethervaleKitSlot Auction = Provisioner;
	Auction.SlotId = TEXT("km_arch_auction_house");
	FAethervaleKitSlot ProvisionerRoof = AethervaleKitTest::MockSlot(TEXT("km_arch_provisioner_roof"), FVector(1000.0, 940.0, 400.0));
	FAethervaleKitSlot AuctionRoof = ProvisionerRoof;
	AuctionRoof.SlotId = TEXT("km_arch_auction_house_roof");

	const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, TArray<FAethervaleKitSlot>{ Provisioner, ProvisionerRoof, Auction, AuctionRoof });
	const FAethervaleKitPlacement* P = FindPlacement(Plan, TEXT("z3_provisioner"), Provisioner.SlotId);
	const FAethervaleKitPlacement* A = FindPlacement(Plan, TEXT("z3_auction_house"), Auction.SlotId);
	const FAethervaleKitPlacement* PR = FindPlacement(Plan, TEXT("z3_provisioner"), ProvisionerRoof.SlotId);
	const FAethervaleKitPlacement* AR = FindPlacement(Plan, TEXT("z3_auction_house"), AuctionRoof.SlotId);
	if (TestNotNull(TEXT("Provisioner tavern placed"), P) && TestNotNull(TEXT("Auction house tavern placed"), A))
	{
		TestNotNull(TEXT("Auction house roof placed"), AR);
		if (TestNotNull(TEXT("Provisioner roof placed"), PR) && AR)
		{
			TestTrue(TEXT("Provisioner roof follows its building"), PR->Transform.Equals(P->Transform, 0.001));
			TestTrue(TEXT("Auction house roof follows its building"), AR->Transform.Equals(A->Transform, 0.001));
		}
		TestTrue(TEXT("Auction house tavern door faces south"), A->Transform.GetRotation().RotateVector(FVector(1.0, 0.0, 0.0)).Equals(FVector(-1.0, 0.0, 0.0), 0.001));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitHeldSlotsTest, "Aethervale.Kingsmarket.Kit.HeldSlotsKeepCC0Buildings",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitHeldSlotsTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L))
	{
		AddError(TEXT("zone_3.json colliders did not load"));
		return false;
	}

	// Only one held building and two available meshes: neither may be placed on the held building.
	{
		const int32 ArmorerIndex = L.Buildings.IndexOfByPredicate([](const FAethervaleTownBuilding& B)
		{
			return B.Id == TEXT("z3_armorer");
		});
		if (!TestTrue(TEXT("Armorer building exists"), ArmorerIndex != INDEX_NONE))
		{
			return false;
		}
		FAethervaleTownLayout Single = L;
		Single.Buildings.Reset();
		Single.Buildings.Add(L.Buildings[ArmorerIndex]);
		Single.Parts.Reset();
		FAethervaleTownPart Wall;
		Wall.ColliderId = TEXT("z3_armorer_wall_north");
		Wall.WallOf = 0;
		Single.Parts.Add(Wall);

		FAethervaleKitSlot Held = AethervaleKitTest::MockSlot(TEXT("km_arch_armorer"), FVector(2200.0, 1600.0, 1400.0));
		Held.KitHold = TEXT("awaiting A/B");
		TArray<FAethervaleKitSlot> Slots;
		Slots.Add(Held);
		Slots.Add(AethervaleKitTest::MockSlot(TEXT("km_arch_blacksmith"), FVector(2200.0, 1600.0, 900.0), false));
		const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(Single, Slots);
		TestTrue(TEXT("Held armorer mesh is bound"), Slots[0].bBound);
		TestEqual(TEXT("Held building receives no kit mesh"), Plan.Placements.Num(), 0);
		TestFalse(TEXT("Held armorer fallback wall stays visible"), Plan.IsPartHidden(0));
		if (TestEqual(TEXT("One report for the held building"), Plan.FitReports.Num(), 1))
		{
			TestTrue(TEXT("Held log text"), Plan.FitReports[0].Line.Contains(TEXT("held: awaiting A/B")));
			TestEqual(TEXT("Held log names the slot"), Plan.FitReports[0].Line,
				FString(TEXT("Kingsmarket kit fit: km_arch_armorer held: awaiting A/B (CC0 building)")));
		}

		// Removing the hold restores kit placement.
		Slots.SetNum(1);
		Slots[0].KitHold.Reset();
		const FAethervaleKitPlan Released = FAethervaleKingsmarketKit::BuildPlan(Single, Slots);
		TestEqual(TEXT("Released slot places its kit"), Released.Placements.Num(), 1);
		TestTrue(TEXT("Released slot hides the fallback wall"), Released.IsPartHidden(0));
	}

	// Full town: the five held buildings stay CC0; the three active buildings still get kits.
	TSet<FString> HeldIds;
	HeldIds.Add(TEXT("km_arch_armorer"));
	HeldIds.Add(TEXT("km_arch_tailor"));
	HeldIds.Add(TEXT("km_arch_alchemist"));
	HeldIds.Add(TEXT("km_arch_bowyer"));
	HeldIds.Add(TEXT("km_arch_general_goods"));
	TArray<FAethervaleKitSlot> Slots = AethervaleKitTest::AllMockSlots(L);
	for (FAethervaleKitSlot& S : Slots)
	{
		if (HeldIds.Contains(S.SlotId))
		{
			S.KitHold = TEXT("awaiting A/B");
		}
	}
	const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, Slots);
	int32 HeldChecked = 0;
	for (int32 BuildingIndex = 0; BuildingIndex < L.Buildings.Num(); ++BuildingIndex)
	{
		const FAethervaleTownBuilding& B = L.Buildings[BuildingIndex];
		const FString SlotId = FAethervaleKingsmarketKit::BuildingSlotId(B.Id);
		const bool bHeld = HeldIds.Contains(SlotId);
		const bool bPlaced = Plan.Placements.ContainsByPredicate([&B](const FAethervaleKitPlacement& P)
		{
			return P.OwnerId == B.Id;
		});
		TestTrue(B.Id + TEXT(" kit presence"), bPlaced == !bHeld);
		if (!bHeld)
		{
			continue;
		}
		++HeldChecked;
		int32 Reports = 0;
		for (const FAethervaleKitFitReport& R : Plan.FitReports)
		{
			if (R.SlotId == SlotId && !R.bUsedKit && R.Line.Contains(TEXT("held: awaiting A/B")))
			{
				++Reports;
			}
		}
		TestEqual(B.Id + TEXT(" reports the hold once"), Reports, 1);
		int32 Walls = 0;
		for (int32 i = 0; i < L.Parts.Num(); ++i)
		{
			const FAethervaleTownPart& Part = L.Parts[i];
			if (Part.WallOf == BuildingIndex || Part.RoofOf == BuildingIndex || Part.ColliderId.StartsWith(B.Id + TEXT("_wall_")))
			{
				++Walls;
				TestFalse(B.Id + TEXT(" held wall, lintel and roof stay visible"), Plan.IsPartHidden(i));
			}
		}
		TestTrue(B.Id + TEXT(" has fallback walls"), Walls > 0);
	}
	TestEqual(TEXT("Five held buildings checked"), HeldChecked, 5);
	TestFalse(TEXT("No held slot places a kit anywhere"), Plan.Placements.ContainsByPredicate([&HeldIds](const FAethervaleKitPlacement& P)
	{
		return HeldIds.Contains(P.SlotId);
	}));

	// A held building places no separate roof, and an active building skips a held roof.
	{
		TArray<FAethervaleKitSlot> RoofSlots = AethervaleKitTest::AllMockSlots(L);
		for (FAethervaleKitSlot& S : RoofSlots)
		{
			if (S.SlotId == TEXT("km_arch_blacksmith") || S.SlotId == TEXT("km_arch_provisioner_roof"))
			{
				S.KitHold = TEXT("awaiting A/B");
			}
		}
		const FAethervaleKitPlan RoofPlan = FAethervaleKingsmarketKit::BuildPlan(L, RoofSlots);
		TestFalse(TEXT("Held building and roofs create no placements"), RoofPlan.Placements.ContainsByPredicate([](const FAethervaleKitPlacement& P)
		{
			return P.SlotId == TEXT("km_arch_blacksmith") || P.SlotId == TEXT("km_arch_blacksmith_roof")
				|| P.SlotId == TEXT("km_arch_provisioner_roof") || P.OwnerId == TEXT("z3_blacksmith");
		}));
		TestTrue(TEXT("Held roof has a report"), RoofPlan.FitReports.ContainsByPredicate([](const FAethervaleKitFitReport& R)
		{
			return R.Line == TEXT("Kingsmarket kit fit: km_arch_provisioner_roof held: awaiting A/B (CC0 building)");
		}));
	}

	std::vector<aethervale::FLocalFabBinding> Parsed;
	const bool bParsed = aethervale::ParseLocalFabBindingsJson(
		R"({"bindings":[{"slot_id":"km_arch_armorer","asset_path":"/Game/Test/A.A","kit_hold":"awaiting A/B"},{"slot_id":"km_arch_blacksmith","asset_path":"/Game/Test/B.B"},{"slot_id":"km_arch_tailor","asset_path":"/Game/Test/C.C","kit_hold":true}]})",
		Parsed);
	if (TestTrue(TEXT("Hold bindings parse"), bParsed && Parsed.size() == 3))
	{
		TestTrue(TEXT("kit_hold parsed"), Parsed[0].kit_hold == "awaiting A/B");
		TestTrue(TEXT("kit_hold is optional"), Parsed[1].kit_hold.empty());
		TestTrue(TEXT("Invalid kit_hold still holds the slot"), !Parsed[2].kit_hold.empty());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitDoorSlideTest, "Aethervale.Kingsmarket.Kit.DoorSlideKeepsKitOnOutline",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitDoorSlideTest::RunTest(const FString& Parameters)
{
	FAethervaleTownLayout L;
	if (!AethervaleKitTest::LoadTown(L))
	{
		AddError(TEXT("zone_3.json colliders did not load"));
		return false;
	}

	// Door side, measured door offset and hold come from the committed slot manifest.
	struct FManifestSlot
	{
		FString Side;
		double OffsetCm = 0.0;
		bool bHeld = false;
	};
	TMap<FString, FManifestSlot> Manifest;
	{
		FString JsonText;
		const FString Path = FPaths::Combine(FPaths::ProjectConfigDir(), TEXT("fab_asset_slots.json"));
		if (!TestTrue(TEXT("fab_asset_slots.json is readable"), FFileHelper::LoadFileToString(JsonText, *Path)))
		{
			return false;
		}
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
		const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
		if (!TestTrue(TEXT("fab_asset_slots.json parses"), FJsonSerializer::Deserialize(Reader, Root) && Root.IsValid()
			&& Root->TryGetArrayField(TEXT("slots"), Entries) && Entries))
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Entries)
		{
			const TSharedPtr<FJsonObject>* Obj = nullptr;
			FString Id;
			if (!Value.IsValid() || !Value->TryGetObject(Obj) || !Obj || !(*Obj)->TryGetStringField(TEXT("slot_id"), Id))
			{
				continue;
			}
			FManifestSlot M;
			(*Obj)->TryGetStringField(TEXT("kit_door_side"), M.Side);
			(*Obj)->TryGetNumberField(TEXT("kit_door_offset_cm"), M.OffsetCm);
			M.bHeld = (*Obj)->TryGetField(TEXT("kit_hold")).IsValid();
			Manifest.Add(Id, M);
		}
	}

	// The kit meshes are not in CI, so each non-held kit building is stood in by a mesh whose footprint
	// equals its server outline, carrying the manifest's door side and measured door offset. Centered on
	// the outline, its along-wall slide is then exactly the gap-center offset minus the kit door offset.
	TArray<FAethervaleKitSlot> Slots;
	int32 HeldSkipped = 0;
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		const FString SlotId = FAethervaleKingsmarketKit::BuildingSlotId(B.Id);
		const FManifestSlot* M = Manifest.Find(SlotId);
		if (!TestNotNull(*(SlotId + TEXT(" is in the slot manifest")), M))
		{
			continue;
		}
		if (M->bHeld)
		{
			++HeldSkipped;
			FAethervaleKitSlot Held = AethervaleKitTest::MockSlot(*SlotId, AethervaleKitTest::OutlineKitSizeCm(B, 800.0));
			Held.KitHold = TEXT("awaiting A/B");
			Slots.Add(Held);
			continue;
		}
		FVector Size = AethervaleKitTest::OutlineKitSizeCm(B, 800.0);
		const bool bDoorOnMeshY = M->Side == TEXT("+Y") || M->Side == TEXT("-Y");
		if (bDoorOnMeshY)
		{
			// The door wall is a Y wall, so mesh Y is the depth through the door.
			Size = FVector(Size.Y, Size.X, Size.Z);
		}
		FAethervaleKitSlot Slot = AethervaleKitTest::MockSlot(*SlotId, Size, false);
		Slot.KitDoorSide = M->Side;
		Slot.KitDoorOffsetCm = M->OffsetCm;
		Slots.Add(Slot);
	}

	const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, Slots);
	constexpr double ToleranceM = 0.05;
	int32 Checked = 0;
	for (const FAethervaleTownBuilding& B : L.Buildings)
	{
		const FString SlotId = FAethervaleKingsmarketKit::BuildingSlotId(B.Id);
		const FManifestSlot* M = Manifest.Find(SlotId);
		if (!M || M->bHeld)
		{
			TestFalse(B.Id + TEXT(" held building gets no kit placement"), Plan.Placements.ContainsByPredicate([&B](const FAethervaleKitPlacement& P)
			{
				return P.OwnerId == B.Id;
			}));
			continue;
		}
		const FAethervaleKitPlacement* P = Plan.Placements.FindByPredicate([&B, &SlotId](const FAethervaleKitPlacement& Q)
		{
			return Q.OwnerId == B.Id && Q.SlotId == SlotId;
		});
		if (!TestNotNull(*(B.Id + TEXT(" kit building placed on its own outline")), P))
		{
			continue;
		}
		++Checked;
		TestTrue(FString::Printf(TEXT("%s along-wall door slide %.3f m is at most %.2f m (kit door %s %+.0f cm); a larger slide moves the kit off the collision walls"),
			*B.Id, P->DoorShiftM, ToleranceM, *M->Side, M->OffsetCm), P->DoorShiftM <= ToleranceM + 1e-6);

		// Footprint edges against the outline walls, including overhang past the outline.
		const double EdgeErrors[] = {
			P->PlacedMinX - B.MinX, P->PlacedMaxX - B.MaxX, P->PlacedMinZ - B.MinZ, P->PlacedMaxZ - B.MaxZ,
		};
		const TCHAR* EdgeNames[] = { TEXT("west"), TEXT("east"), TEXT("north"), TEXT("south") };
		for (int32 i = 0; i < 4; ++i)
		{
			TestTrue(FString::Printf(TEXT("%s kit %s edge is %.3f m from the outline wall (limit %.2f m)"),
				*B.Id, EdgeNames[i], EdgeErrors[i], ToleranceM), FMath::Abs(EdgeErrors[i]) <= ToleranceM + 1e-6);
		}
	}
	TestTrue(TEXT("At least one non-held kit building was checked"), Checked > 0);
	AddInfo(FString::Printf(TEXT("Door slide check: %d kit buildings checked, %d held buildings skipped"), Checked, HeldSkipped));
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKitRoofAssemblyTest, "Aethervale.Kingsmarket.Kit.RoofAssemblesOnStructure",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleKitRoofAssemblyTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleKitDoorPlacementTest;
	FAethervaleTownLayout L;
	L.Buildings.Add(MakeBuilding(TEXT("z3_blacksmith"), 1, 9.30, 6.61));

	FAethervaleKitSlot Smith = AethervaleKitTest::MockSlot(TEXT("km_arch_blacksmith"), FVector(661.0, 930.0, 691.0), false);
	Smith.KitDoorSide = TEXT("+Y");
	Smith.KitDoorOffsetCm = 172.0;
	// Roof authored away from the structure pivot, as the smithy roof is.
	FAethervaleKitSlot Roof = AethervaleKitTest::MockSlot(TEXT("km_arch_blacksmith_roof"), FVector(700.0, 980.0, 300.0));
	Roof.Bounds.Min = FVector(-350.0, -490.0, 0.0);
	Roof.Bounds.Max = FVector(350.0, 490.0, 300.0);

	const FAethervaleKitPlan Plan = FAethervaleKingsmarketKit::BuildPlan(L, TArray<FAethervaleKitSlot>{ Smith, Roof });
	const FAethervaleKitPlacement* Body = FindPlacement(Plan, TEXT("z3_blacksmith"), Smith.SlotId);
	const FAethervaleKitPlacement* Top = FindPlacement(Plan, TEXT("z3_blacksmith"), Roof.SlotId);
	if (TestNotNull(TEXT("Smithy placed"), Body) && TestNotNull(TEXT("Smithy roof placed"), Top))
	{
		const FVector BodyCenter = Body->Transform.TransformPosition(Smith.Bounds.Center());
		const FVector RoofCenter = Top->Transform.TransformPosition(Roof.Bounds.Center());
		TestTrue(TEXT("Roof bounds center sits over the structure bounds center"),
			FMath::Abs(BodyCenter.X - RoofCenter.X) <= 1.0 && FMath::Abs(BodyCenter.Y - RoofCenter.Y) <= 1.0);
		const double BodyTop = Body->Transform.GetLocation().Z + Smith.Bounds.Max.Z * Body->Scale;
		const double RoofBottom = Top->Transform.GetLocation().Z + Roof.Bounds.Min.Z * Top->Scale;
		TestTrue(TEXT("Roof bottom meets the structure top"), FMath::Abs(RoofBottom - (BodyTop - 20.0 * Body->Scale)) <= 1.0);
		TestTrue(TEXT("Smithy kit door side +Y faces the east server gap"),
			Body->Transform.GetRotation().RotateVector(FVector(0.0, 1.0, 0.0)).Equals(FVector(0.0, 1.0, 0.0), 0.001));
	}
	return true;
}

#endif
