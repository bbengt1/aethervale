#include "AethervaleKingsmarketKit.h"

#include "AethervaleCoords.h"

namespace AethervaleKitDetail
{
	constexpr double CmPerMeter = 100.0;
	constexpr double FitEpsilon = 1e-6;

	struct FBuildingSlot
	{
		const TCHAR* Suffix;
		const TCHAR* Slot;
		const TCHAR* RoofSlot;
	};

	const FBuildingSlot BuildingSlots[] = {
		{ TEXT("blacksmith"), TEXT("km_arch_blacksmith"), TEXT("km_arch_blacksmith_roof") },
		{ TEXT("armorer"), TEXT("km_arch_armorer"), TEXT("") },
		{ TEXT("tailor"), TEXT("km_arch_tailor"), TEXT("") },
		{ TEXT("alchemist"), TEXT("km_arch_alchemist"), TEXT("") },
		{ TEXT("bowyer"), TEXT("km_arch_bowyer"), TEXT("") },
		{ TEXT("general_goods"), TEXT("km_arch_general_goods"), TEXT("") },
		{ TEXT("provisioner"), TEXT("km_arch_provisioner"), TEXT("km_arch_provisioner_roof") },
		{ TEXT("auction_house"), TEXT("km_arch_auction_house"), TEXT("") },
	};

	FVector WireToUe(double X, double Y, double Z)
	{
		const aethervale::UnrealVec3 U = aethervale::FAethervaleCoords::WireToUnrealPos({ X, Y, Z });
		return FVector(U.x, U.y, U.z);
	}

	/** Axis-aligned size, in cm, of the mesh bounds after a yaw rotation. */
	FVector RotatedSize(const FAethervaleKitMeshBounds& B, double YawDeg)
	{
		const double Rad = FMath::DegreesToRadians(YawDeg);
		const double C = FMath::Abs(FMath::Cos(Rad));
		const double S = FMath::Abs(FMath::Sin(Rad));
		const FVector Size = B.Size();
		return FVector(Size.X * C + Size.Y * S, Size.X * S + Size.Y * C, Size.Z);
	}

	bool Usable(const FAethervaleKitMeshBounds& B)
	{
		if (!B.bValid)
		{
			return false;
		}
		const FVector Size = B.Size();
		return Size.X > 1.0 && Size.Y > 1.0 && Size.Z > 1.0;
	}

	const FAethervaleTownCollider* FindCollider(const FAethervaleTownLayout& L, const FString& Id)
	{
		return L.Colliders.FindByPredicate([&Id](const FAethervaleTownCollider& C) { return C.Id == Id; });
	}

	bool IsBuildingWallCollider(const FString& ColliderId)
	{
		return ColliderId.Contains(TEXT("_wall_")) && !ColliderId.Contains(TEXT("city_wall"));
	}

	FString BuildingOfWall(const FString& ColliderId)
	{
		const int32 At = ColliderId.Find(TEXT("_wall_"), ESearchCase::CaseSensitive);
		return At == INDEX_NONE ? FString() : ColliderId.Left(At);
	}

	/** A ceiling slab added by the roof work sits just under the wall top and spans the interior. */
	bool IsCeilingPart(const FAethervaleTownPart& P, const FAethervaleTownBuilding& B)
	{
		if (P.CeilingOf != INDEX_NONE)
		{
			return true;
		}
		if (P.RoofOf != INDEX_NONE || !P.ColliderId.IsEmpty() || P.bCylinder)
		{
			return false;
		}
		const double Thickness = P.YMax - P.YMin;
		return Thickness > 0.05 && Thickness <= 0.35
			&& FMath::IsNearlyEqual(P.YMax, B.WallHeight, 0.01)
			&& P.X > B.MinX && P.X < B.MaxX && P.Z > B.MinZ && P.Z < B.MaxZ
			&& P.HalfW > 1.0 && P.HalfD > 1.0;
	}

	bool NearDoor(const FAethervaleTownPart& P, const FAethervaleTownDoor& D)
	{
		return FMath::Abs(P.X - D.X) <= 0.5 * D.Width + 0.6 && FMath::Abs(P.Z - D.Z) <= 0.5 * D.Width + 0.6;
	}
}

int32 FAethervaleKitPlan::NumHidden() const
{
	int32 Count = 0;
	for (const bool bHidden : HiddenParts)
	{
		Count += bHidden ? 1 : 0;
	}
	return Count;
}

const FAethervaleKitSlot* FAethervaleKingsmarketKit::FindSlot(const TArray<FAethervaleKitSlot>& Slots, const FString& SlotId)
{
	if (SlotId.IsEmpty())
	{
		return nullptr;
	}
	return Slots.FindByPredicate([&SlotId](const FAethervaleKitSlot& S) { return S.bBound && S.SlotId == SlotId; });
}

FString FAethervaleKingsmarketKit::BuildingSlotId(const FString& BuildingId)
{
	for (const AethervaleKitDetail::FBuildingSlot& S : AethervaleKitDetail::BuildingSlots)
	{
		if (BuildingId.EndsWith(S.Suffix))
		{
			return S.Slot;
		}
	}
	return FString();
}

FString FAethervaleKingsmarketKit::BuildingRoofSlotId(const FString& BuildingId)
{
	for (const AethervaleKitDetail::FBuildingSlot& S : AethervaleKitDetail::BuildingSlots)
	{
		if (BuildingId.EndsWith(S.Suffix))
		{
			return S.RoofSlot;
		}
	}
	return FString();
}

double FAethervaleKingsmarketKit::DoorFacingYawDeg(const FAethervaleTownBuilding& Building, double YawOffsetDeg)
{
	double Yaw = YawOffsetDeg;
	if (Building.bHasDoor)
	{
		const double CX = 0.5 * (Building.MinX + Building.MaxX);
		const double CZ = 0.5 * (Building.MinZ + Building.MaxZ);
		// Outward points from the building center through the door.
		const double OutX = Building.Door.X - CX;
		const double OutZ = Building.Door.Z - CZ;
		// Wire (x, z) -> Unreal (y, -x): UE.x = -wire.z, UE.y = wire.x.
		const double UeX = -OutZ;
		const double UeY = OutX;
		if (FMath::Abs(UeX) > 1e-9 || FMath::Abs(UeY) > 1e-9)
		{
			Yaw += FMath::RadiansToDegrees(FMath::Atan2(UeY, UeX));
		}
	}
	return FRotator::NormalizeAxis(Yaw);
}

bool FAethervaleKingsmarketKit::FitToFootprint(
	const FAethervaleKitMeshBounds& Bounds,
	double YawDeg,
	const FAethervaleKitFootprint& Footprint,
	FAethervaleKitPlacement& OutPlacement)
{
	using namespace AethervaleKitDetail;
	if (!Usable(Bounds))
	{
		return false;
	}
	const double FootW = Footprint.MaxX - Footprint.MinX; // wire X -> Unreal Y
	const double FootD = Footprint.MaxZ - Footprint.MinZ; // wire Z -> Unreal X
	if (FootW <= FitEpsilon || FootD <= FitEpsilon)
	{
		return false;
	}
	const FVector Rot = RotatedSize(Bounds, YawDeg);
	// Rotated size is Unreal X (wire depth) and Unreal Y (wire width).
	const double Scale = FMath::Min(FootD * CmPerMeter / Rot.X, FootW * CmPerMeter / Rot.Y);
	if (!(Scale > FitEpsilon) || !FMath::IsFinite(Scale))
	{
		return false;
	}

	const FVector Center = Bounds.Center();
	const FRotator Rotation(0.0, YawDeg, 0.0);
	const FVector ScaledCenter = Rotation.RotateVector(FVector(Center.X, Center.Y, 0.0)) * Scale;
	const FVector Target = WireToUe(0.5 * (Footprint.MinX + Footprint.MaxX), Footprint.GroundY, 0.5 * (Footprint.MinZ + Footprint.MaxZ));
	const FVector Location(
		Target.X - ScaledCenter.X,
		Target.Y - ScaledCenter.Y,
		Footprint.GroundY * CmPerMeter - Bounds.Min.Z * Scale);

	OutPlacement.Scale = Scale;
	OutPlacement.YawDeg = FRotator::NormalizeAxis(YawDeg);
	OutPlacement.Transform = FTransform(Rotation, Location, FVector(Scale));

	const double PlacedD = Rot.X * Scale / CmPerMeter;
	const double PlacedW = Rot.Y * Scale / CmPerMeter;
	const double CX = 0.5 * (Footprint.MinX + Footprint.MaxX);
	const double CZ = 0.5 * (Footprint.MinZ + Footprint.MaxZ);
	OutPlacement.PlacedMinX = CX - 0.5 * PlacedW;
	OutPlacement.PlacedMaxX = CX + 0.5 * PlacedW;
	OutPlacement.PlacedMinZ = CZ - 0.5 * PlacedD;
	OutPlacement.PlacedMaxZ = CZ + 0.5 * PlacedD;
	return true;
}

FAethervaleKitPlan FAethervaleKingsmarketKit::BuildPlan(const FAethervaleTownLayout& Layout, const TArray<FAethervaleKitSlot>& Slots)
{
	using namespace AethervaleKitDetail;
	FAethervaleKitPlan Plan;
	Plan.HiddenParts.Init(false, Layout.Parts.Num());

	TSet<FString> SwappedBuildings;
	TSet<FString> BuildingsKeepingFallbackRoof;

	for (const FAethervaleTownBuilding& B : Layout.Buildings)
	{
		const FAethervaleKitSlot* Slot = FindSlot(Slots, BuildingSlotId(B.Id));
		if (!Slot)
		{
			continue;
		}
		const double Yaw = DoorFacingYawDeg(B, Slot->YawOffsetDeg);
		FAethervaleKitFootprint Foot;
		Foot.MinX = B.MinX;
		Foot.MaxX = B.MaxX;
		Foot.MinZ = B.MinZ;
		Foot.MaxZ = B.MaxZ;
		FAethervaleKitPlacement Place;
		if (!FitToFootprint(Slot->Bounds, Yaw, Foot, Place))
		{
			continue;
		}
		Place.SlotId = Slot->SlotId;
		Place.OwnerId = B.Id;
		Plan.Placements.Add(Place);
		SwappedBuildings.Add(B.Id);

		bool bRoofCovered = Slot->bIncludesRoof;
		const FString RoofSlotId = BuildingRoofSlotId(B.Id);
		if (!RoofSlotId.IsEmpty())
		{
			if (const FAethervaleKitSlot* Roof = FindSlot(Slots, RoofSlotId))
			{
				FAethervaleKitPlacement RoofPlace;
				// The roof shares the structure's authored pivot, so reuse the structure transform.
				RoofPlace = Place;
				RoofPlace.SlotId = Roof->SlotId;
				Plan.Placements.Add(RoofPlace);
				bRoofCovered = true;
			}
		}

		bool bHasCeiling = false;
		for (const FAethervaleTownPart& P : Layout.Parts)
		{
			if (IsCeilingPart(P, B))
			{
				bHasCeiling = true;
				break;
			}
		}
		// Without a kit roof or an interior ceiling, keep the fallback roof so no sky shows inside.
		if (!bRoofCovered && !bHasCeiling)
		{
			BuildingsKeepingFallbackRoof.Add(B.Id);
		}
	}

	TSet<FString> SwappedCityWalls;
	if (const FAethervaleKitSlot* WallSlot = FindSlot(Slots, CityWallSlot))
	{
		for (const FAethervaleTownCollider& C : Layout.Colliders)
		{
			if (C.Source != TEXT("city_wall") || C.bCircle || !Usable(WallSlot->Bounds))
			{
				continue;
			}
			const bool bAlongX = C.HalfW >= C.HalfD;
			const double Length = 2.0 * (bAlongX ? C.HalfW : C.HalfD);
			const double Thick = 2.0 * (bAlongX ? C.HalfD : C.HalfW);
			const FVector Size = WallSlot->Bounds.Size();
			const bool bMeshLongX = Size.X >= Size.Y;
			// Wall running along wire X runs along Unreal Y; along wire Z runs along Unreal X.
			double Yaw = bAlongX ? 90.0 : 0.0;
			if (!bMeshLongX)
			{
				Yaw += 90.0;
			}
			Yaw += WallSlot->YawOffsetDeg;
			const double MeshLen = (bMeshLongX ? Size.X : Size.Y) / CmPerMeter;
			const double MeshThick = (bMeshLongX ? Size.Y : Size.X) / CmPerMeter;
			const double ScaleThick = Thick / MeshThick;
			const int32 Count = FMath::Max(1, FMath::RoundToInt(Length / FMath::Max(MeshLen * ScaleThick, 0.01)));
			const double ScaleLen = Length / (Count * MeshLen);
			const double Scale = FMath::Min(ScaleThick, ScaleLen);
			if (!(Scale > FitEpsilon))
			{
				continue;
			}
			const double TileLen = MeshLen * Scale;
			const double Start = -0.5 * Count * TileLen + 0.5 * TileLen;
			const FRotator Rotation(0.0, Yaw, 0.0);
			const FVector Center = WallSlot->Bounds.Center();
			const FVector ScaledCenter = Rotation.RotateVector(FVector(Center.X, Center.Y, 0.0)) * Scale;
			for (int32 i = 0; i < Count; ++i)
			{
				const double Along = Start + i * TileLen;
				const double WX = C.X + (bAlongX ? Along : 0.0);
				const double WZ = C.Z + (bAlongX ? 0.0 : Along);
				const FVector Target = WireToUe(WX, C.YMin, WZ);
				FAethervaleKitPlacement Place;
				Place.SlotId = WallSlot->SlotId;
				Place.OwnerId = C.Id;
				Place.Scale = Scale;
				Place.YawDeg = FRotator::NormalizeAxis(Yaw);
				Place.Transform = FTransform(Rotation,
					FVector(Target.X - ScaledCenter.X, Target.Y - ScaledCenter.Y, C.YMin * CmPerMeter - WallSlot->Bounds.Min.Z * Scale),
					FVector(Scale));
				Plan.Placements.Add(Place);
			}
			SwappedCityWalls.Add(C.Id);
		}
	}

	TSet<FString> SwappedTowers;
	if (const FAethervaleKitSlot* TowerSlotResolved = FindSlot(Slots, TowerSlot))
	{
		for (const FAethervaleTownCollider& C : Layout.Colliders)
		{
			if (C.Source != TEXT("gate_tower") || C.bCircle)
			{
				continue;
			}
			FAethervaleKitFootprint Foot;
			Foot.MinX = C.X - C.HalfW;
			Foot.MaxX = C.X + C.HalfW;
			Foot.MinZ = C.Z - C.HalfD;
			Foot.MaxZ = C.Z + C.HalfD;
			Foot.GroundY = C.YMin;
			FAethervaleKitPlacement Place;
			if (!FitToFootprint(TowerSlotResolved->Bounds, TowerSlotResolved->YawOffsetDeg, Foot, Place))
			{
				continue;
			}
			Place.SlotId = TowerSlotResolved->SlotId;
			Place.OwnerId = C.Id;
			Plan.Placements.Add(Place);
			SwappedTowers.Add(C.Id);
		}
	}

	bool bGateSwapped = false;
	if (Layout.bHasGate)
	{
		if (const FAethervaleKitSlot* Gate = FindSlot(Slots, GateSlot))
		{
			const FAethervaleTownDoor& G = Layout.Gate;
			FAethervaleKitFootprint Foot;
			if (G.bAlongX)
			{
				Foot.MinX = G.X - 0.5 * G.Width;
				Foot.MaxX = G.X + 0.5 * G.Width;
				Foot.MinZ = G.Z - G.HalfThickness;
				Foot.MaxZ = G.Z + G.HalfThickness;
			}
			else
			{
				Foot.MinX = G.X - G.HalfThickness;
				Foot.MaxX = G.X + G.HalfThickness;
				Foot.MinZ = G.Z - 0.5 * G.Width;
				Foot.MaxZ = G.Z + 0.5 * G.Width;
			}
			// Arch opening faces through the gate, along the passage (perpendicular to the wall run).
			double Yaw = G.bAlongX ? 0.0 : 90.0;
			Yaw += Gate->YawOffsetDeg;
			FAethervaleKitPlacement Place;
			if (FitToFootprint(Gate->Bounds, Yaw, Foot, Place))
			{
				// The gate opening is only as deep as the wall; let the arch span the opening width
				// without being squeezed by the thin wall depth.
				const FVector Rot = RotatedSize(Gate->Bounds, Yaw);
				const double WidthM = G.Width;
				const double AcrossCm = G.bAlongX ? Rot.Y : Rot.X;
				const double Scale = WidthM * CmPerMeter / FMath::Max(AcrossCm, 1.0);
				if (Scale > FitEpsilon)
				{
					const FRotator Rotation(0.0, Yaw, 0.0);
					const FVector Center = Gate->Bounds.Center();
					const FVector ScaledCenter = Rotation.RotateVector(FVector(Center.X, Center.Y, 0.0)) * Scale;
					const FVector Target = WireToUe(G.X, 0.0, G.Z);
					Place.Scale = Scale;
					Place.YawDeg = FRotator::NormalizeAxis(Yaw);
					Place.Transform = FTransform(Rotation,
						FVector(Target.X - ScaledCenter.X, Target.Y - ScaledCenter.Y, -Gate->Bounds.Min.Z * Scale),
						FVector(Scale));
					Place.SlotId = Gate->SlotId;
					Place.OwnerId = TEXT("gate");
					Plan.Placements.Add(Place);
					bGateSwapped = true;
				}
			}
		}
	}

	// Optional square dressing: replace the fallback visual of matching props, inside their own footprint.
	struct FDress
	{
		const TCHAR* Source;
		const TCHAR* Slot;
	};
	const FDress Dressings[] = {
		{ TEXT("fountain"), TEXT("km_arch_market_cross") },
		{ TEXT("well"), TEXT("km_arch_well") },
		{ TEXT("market_stall"), TEXT("km_arch_stall") },
		{ TEXT("lamp_post"), TEXT("km_arch_lantern") },
	};
	TSet<FString> SwappedDressing;
	for (const FDress& D : Dressings)
	{
		const FAethervaleKitSlot* Slot = FindSlot(Slots, D.Slot);
		if (!Slot)
		{
			continue;
		}
		for (const FAethervaleTownCollider& C : Layout.Colliders)
		{
			if (C.Source != D.Source)
			{
				continue;
			}
			FAethervaleKitFootprint Foot;
			Foot.MinX = C.X - C.HalfW;
			Foot.MaxX = C.X + C.HalfW;
			Foot.MinZ = C.Z - C.HalfD;
			Foot.MaxZ = C.Z + C.HalfD;
			Foot.GroundY = C.YMin;
			FAethervaleKitPlacement Place;
			if (!FitToFootprint(Slot->Bounds, C.YawDeg * -1.0 + Slot->YawOffsetDeg, Foot, Place))
			{
				continue;
			}
			Place.SlotId = Slot->SlotId;
			Place.OwnerId = C.Id;
			Plan.Placements.Add(Place);
			SwappedDressing.Add(C.Id);
		}
	}

	if (SwappedBuildings.Num() == 0 && SwappedCityWalls.Num() == 0 && SwappedTowers.Num() == 0 && !bGateSwapped && SwappedDressing.Num() == 0)
	{
		return Plan;
	}

	for (int32 i = 0; i < Layout.Parts.Num(); ++i)
	{
		const FAethervaleTownPart& P = Layout.Parts[i];
		bool bHide = false;

		if (P.RoofOf != INDEX_NONE)
		{
			if (Layout.Buildings.IsValidIndex(P.RoofOf))
			{
				const FString& Id = Layout.Buildings[P.RoofOf].Id;
				bHide = SwappedBuildings.Contains(Id) && !BuildingsKeepingFallbackRoof.Contains(Id);
			}
		}
		else if (!P.ColliderId.IsEmpty())
		{
			if (IsBuildingWallCollider(P.ColliderId))
			{
				bHide = SwappedBuildings.Contains(BuildingOfWall(P.ColliderId));
			}
			else if (SwappedCityWalls.Contains(P.ColliderId) || SwappedTowers.Contains(P.ColliderId) || SwappedDressing.Contains(P.ColliderId))
			{
				bHide = true;
			}
		}
		else
		{
			// Untagged decor: building floors, door lintels, wall battlements, tower flags, gate lintel, dressing tops.
			for (const FAethervaleTownBuilding& B : Layout.Buildings)
			{
				if (!SwappedBuildings.Contains(B.Id))
				{
					continue;
				}
				if (IsCeilingPart(P, B))
				{
					continue;
				}
				const bool bInside = P.X >= B.MinX - 0.6 && P.X <= B.MaxX + 0.6 && P.Z >= B.MinZ - 0.6 && P.Z <= B.MaxZ + 0.6;
				if (!bInside)
				{
					continue;
				}
				const bool bFloor = P.YMax <= FAethervaleKingsmarket::MaxFloorHeight + 0.001;
				if (bFloor)
				{
					continue; // interior floor stays, it is flat and keeps the doorway readable
				}
				if (B.bHasDoor && NearDoor(P, B.Door) && P.YMin >= 2.0)
				{
					bHide = true; // lintel
				}
			}
			for (const FAethervaleTownCollider& C : Layout.Colliders)
			{
				const bool bWallDecor = SwappedCityWalls.Contains(C.Id) || SwappedTowers.Contains(C.Id) || SwappedDressing.Contains(C.Id);
				if (!bWallDecor)
				{
					continue;
				}
				if (FMath::Abs(P.X - C.X) <= C.HalfW + 0.8 && FMath::Abs(P.Z - C.Z) <= C.HalfD + 0.8 && P.YMin >= C.YMax - 0.01)
				{
					bHide = true;
				}
			}
			if (bGateSwapped && Layout.bHasGate && NearDoor(P, Layout.Gate) && P.YMin >= 5.0)
			{
				bHide = true;
			}
		}
		Plan.HiddenParts[i] = bHide;
	}
	return Plan;
}
