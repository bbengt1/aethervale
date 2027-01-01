#include "AethervaleKingsmarketKit.h"

#include "AethervaleCoords.h"

#include <cmath>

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
		{ TEXT("auction_house"), TEXT("km_arch_auction_house"), TEXT("km_arch_auction_house_roof") },
	};

	FVector WireToUe(double X, double Y, double Z)
	{
		const aethervale::UnrealVec3 U = aethervale::FAethervaleCoords::WireToUnrealPos({ X, Y, Z });
		return FVector(U.x, U.y, U.z);
	}

	/** Axis-aligned size, in cm, of the mesh bounds after a yaw rotation. */
	FVector RotatedSize(const FAethervaleKitMeshBounds& B, double YawDeg)
	{
		const FVector Size = B.Size();
		const double Quarter = std::round(YawDeg / 90.0);
		if (FMath::Abs(YawDeg - Quarter * 90.0) <= 1e-6)
		{
			return std::abs(std::fmod(Quarter, 2.0)) > 0.5 ? FVector(Size.Y, Size.X, Size.Z) : Size;
		}
		const double Rad = FMath::DegreesToRadians(YawDeg);
		const double C = FMath::Abs(FMath::Cos(Rad));
		const double S = FMath::Abs(FMath::Sin(Rad));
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

/** Separate roof slot that belongs to a kit structure slot, or empty. */
FString BuildingRoofSlotIdForSlot(const FString& StructureSlotId)
{
	for (const AethervaleKitDetail::FBuildingSlot& S : AethervaleKitDetail::BuildingSlots)
	{
		if (StructureSlotId == S.Slot)
		{
			return S.RoofSlot;
		}
	}
	return FString();
}

bool FAethervaleKingsmarketKit::IsValidKitDoorSide(const FString& Side)
{
	return Side.Equals(TEXT("+X"), ESearchCase::CaseSensitive) || Side.Equals(TEXT("-X"), ESearchCase::CaseSensitive)
		|| Side.Equals(TEXT("+Y"), ESearchCase::CaseSensitive) || Side.Equals(TEXT("-Y"), ESearchCase::CaseSensitive);
}

FString FAethervaleKingsmarketKit::OutlineDoorSide(const FAethervaleTownBuilding& Building)
{
	if (!Building.bHasDoor)
	{
		return FString();
	}
	if (Building.Door.bAlongX)
	{
		return Building.Door.Z < 0.5 * (Building.MinZ + Building.MaxZ) ? TEXT("north") : TEXT("south");
	}
	return Building.Door.X < 0.5 * (Building.MinX + Building.MaxX) ? TEXT("west") : TEXT("east");
}

bool FAethervaleKingsmarketKit::KitDoorSideYawDeg(const FString& KitSide, const FString& OutlineSide, double& OutYawDeg)
{
	if (!IsValidKitDoorSide(KitSide))
	{
		return false;
	}
	// Unreal quarter turns: +X -> +Y -> -X -> -Y. North is Unreal +X, east +Y, south -X, west -Y.
	const int32 From = KitSide.Equals(TEXT("+X"), ESearchCase::CaseSensitive) ? 0
		: KitSide.Equals(TEXT("+Y"), ESearchCase::CaseSensitive) ? 1
		: KitSide.Equals(TEXT("-X"), ESearchCase::CaseSensitive) ? 2 : 3;
	int32 To = INDEX_NONE;
	if (OutlineSide == TEXT("north"))
	{
		To = 0;
	}
	else if (OutlineSide == TEXT("east"))
	{
		To = 1;
	}
	else if (OutlineSide == TEXT("south"))
	{
		To = 2;
	}
	else if (OutlineSide == TEXT("west"))
	{
		To = 3;
	}
	if (To == INDEX_NONE)
	{
		return false;
	}
	OutYawDeg = 90.0 * static_cast<double>((To - From + 4) % 4);
	return true;
}

double FAethervaleKingsmarketKit::BuildingKitYawDeg(const FAethervaleTownBuilding& Building, const FAethervaleKitSlot& Slot)
{
	if (IsValidKitDoorSide(Slot.KitDoorSide))
	{
		double Yaw = 0.0;
		KitDoorSideYawDeg(Slot.KitDoorSide, OutlineDoorSide(Building), Yaw);
		return FRotator::NormalizeAxis(Yaw);
	}
	return DoorFacingYawDeg(Building, Slot.YawOffsetDeg);
}

FVector FAethervaleKingsmarketKit::KitRotatedSizeCm(const FAethervaleKitMeshBounds& Bounds, double YawDeg)
{
	return AethervaleKitDetail::RotatedSize(Bounds, YawDeg);
}

FVector FAethervaleKingsmarketKit::CenteredKitLocation(const FAethervaleKitMeshBounds& Bounds, double YawDeg, double Scale, const FVector& TargetUe)
{
	const FVector Center = Bounds.Center();
	const FVector ScaledCenter = FRotator(0.0, YawDeg, 0.0).RotateVector(FVector(Center.X * Scale, Center.Y * Scale, 0.0));
	return FVector(TargetUe.X - ScaledCenter.X, TargetUe.Y - ScaledCenter.Y, TargetUe.Z - Bounds.Min.Z * Scale);
}

FVector2D FAethervaleKingsmarketKit::DoorShiftAlongWallM(const FAethervaleTownBuilding& Building, const FVector& KitDoorUe)
{
	if (!Building.bHasDoor)
	{
		return FVector2D::ZeroVector;
	}
	// UE.x = -wire.z, UE.y = wire.x (cm).
	if (Building.Door.bAlongX)
	{
		return FVector2D(Building.Door.X - KitDoorUe.Y / 100.0, 0.0);
	}
	return FVector2D(0.0, Building.Door.Z + KitDoorUe.X / 100.0);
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
	// One uniform scale for every axis: the mesh keeps its authored shape.
	const double Scale = FMath::Min(FootD * CmPerMeter / Rot.X, FootW * CmPerMeter / Rot.Y);
	if (!(Scale > FitEpsilon) || !FMath::IsFinite(Scale))
	{
		return false;
	}

	const FRotator Rotation(0.0, YawDeg, 0.0);
	const FVector Target = WireToUe(0.5 * (Footprint.MinX + Footprint.MaxX), Footprint.GroundY, 0.5 * (Footprint.MinZ + Footprint.MaxZ));
	const FVector Location = CenteredKitLocation(Bounds, YawDeg, Scale, Target);

	OutPlacement.Scale = Scale;
	OutPlacement.YawDeg = FRotator::NormalizeAxis(YawDeg);
	OutPlacement.Transform = FTransform(Rotation, Location, FVector(Scale));
	OutPlacement.PlacedHeightM = Bounds.Size().Z * Scale / CmPerMeter;
	OutPlacement.ShapeRatio = ShapeRatioForFootprint(Bounds, YawDeg, Footprint);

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

double FAethervaleKingsmarketKit::ShapeRatioForFootprint(
	const FAethervaleKitMeshBounds& Bounds,
	double YawDeg,
	const FAethervaleKitFootprint& Footprint)
{
	using namespace AethervaleKitDetail;
	if (!Usable(Bounds))
	{
		return 1.0;
	}
	const double FootW = Footprint.MaxX - Footprint.MinX;
	const double FootD = Footprint.MaxZ - Footprint.MinZ;
	const FVector Rot = RotatedSize(Bounds, YawDeg);
	if (FootW <= FitEpsilon || FootD <= FitEpsilon || Rot.X <= FitEpsilon || Rot.Y <= FitEpsilon)
	{
		return 1.0;
	}
	const double ScaleAlongZ = FootD * CmPerMeter / Rot.X;
	const double ScaleAlongX = FootW * CmPerMeter / Rot.Y;
	return FMath::Max(ScaleAlongZ, ScaleAlongX) / FMath::Min(ScaleAlongZ, ScaleAlongX);
}

double FAethervaleKingsmarketKit::GateOpeningLocalCm(const FAethervaleKitSlot& Slot)
{
	const FVector Size = Slot.Bounds.Size();
	const double SpanCm = FMath::Max(Size.X, Size.Y);
	double Inner = 0.0;
	// A source other than measured or override (for example an old guessed default) is not trusted.
	if (!Slot.OpeningSource.IsEmpty() && Slot.OpeningSource != TEXT("measured") && Slot.OpeningSource != TEXT("override"))
	{
		return 0.0;
	}
	if (Slot.bHasOpeningFraction)
	{
		if (!FMath::IsFinite(Slot.OpeningFraction) || Slot.OpeningFraction <= 0.0 || Slot.OpeningFraction > 1.0)
		{
			return 0.0;
		}
		Inner = SpanCm * Slot.OpeningFraction;
	}
	else if (Slot.bHasOpeningWidth)
	{
		Inner = Slot.OpeningWidthCm;
	}
	if (!FMath::IsFinite(Inner) || Inner <= 0.0 || Inner > SpanCm + 0.5)
	{
		return 0.0;
	}
	return Inner;
}

FVector2D FAethervaleKingsmarketKit::DoorLocalCm(const FAethervaleKitSlot& Slot)
{
	if (IsValidKitDoorSide(Slot.KitDoorSide))
	{
		const FVector Center = Slot.Bounds.Center();
		const double Offset = FMath::IsFinite(Slot.KitDoorOffsetCm) ? Slot.KitDoorOffsetCm : 0.0;
		if (Slot.KitDoorSide.Equals(TEXT("+X"), ESearchCase::CaseSensitive))
		{
			return FVector2D(Slot.Bounds.Max.X, Center.Y + Offset);
		}
		if (Slot.KitDoorSide.Equals(TEXT("-X"), ESearchCase::CaseSensitive))
		{
			return FVector2D(Slot.Bounds.Min.X, Center.Y + Offset);
		}
		if (Slot.KitDoorSide.Equals(TEXT("+Y"), ESearchCase::CaseSensitive))
		{
			return FVector2D(Center.X + Offset, Slot.Bounds.Max.Y);
		}
		return FVector2D(Center.X + Offset, Slot.Bounds.Min.Y);
	}
	if (Slot.bHasDoorLocalOffset)
	{
		return Slot.DoorLocalOffsetCm;
	}
	// Default: the middle of the authored front (+X) face.
	return FVector2D(Slot.Bounds.Max.X, Slot.Bounds.Center().Y);
}

bool FAethervaleKingsmarketKit::ShouldShowNameplate(bool bBaseVisible, bool bLineOfSightBlocked)
{
	return bBaseVisible && !bLineOfSightBlocked;
}

bool FAethervaleKingsmarketKit::ShouldRecheckOcclusion(double NowSeconds, double LastCheckSeconds, double IntervalSeconds)
{
	return LastCheckSeconds < 0.0 || NowSeconds < LastCheckSeconds || NowSeconds - LastCheckSeconds >= IntervalSeconds;
}

namespace AethervaleKitDetail
{
	void UeToWire(const FVector& Ue, double& OutX, double& OutZ)
	{
		// UE.x = -wire.z, UE.y = wire.x (cm).
		OutX = Ue.Y / CmPerMeter;
		OutZ = -Ue.X / CmPerMeter;
	}

	/** Moves a placement horizontally by a wire-space delta and updates its placed bounds. */
	void ShiftPlacement(FAethervaleKitPlacement& Place, double DX, double DZ)
	{
		FVector Loc = Place.Transform.GetLocation();
		Loc.X += -DZ * CmPerMeter;
		Loc.Y += DX * CmPerMeter;
		Place.Transform.SetLocation(Loc);
		Place.PlacedMinX += DX;
		Place.PlacedMaxX += DX;
		Place.PlacedMinZ += DZ;
		Place.PlacedMaxZ += DZ;
	}

	void Reject(FAethervaleKitPlan& Plan, const FString& SlotId, const FString& OwnerId, const FString& Reason)
	{
		FAethervaleKitRejection R;
		R.SlotId = SlotId;
		R.OwnerId = OwnerId;
		R.Reason = Reason;
		Plan.Rejections.Add(R);
	}

	bool ShapeOk(double Ratio)
	{
		return Ratio <= FAethervaleKingsmarketKit::MaxShapeRatio + 1e-6;
	}

	double CapScale(double Scale, double Cap)
	{
		return Cap > 0.0 ? FMath::Min(Scale, Cap) : Scale;
	}

	/** Rescales a placement uniformly about its footprint center and ground, e.g. for a per-slot cap. */
	void RescalePlacement(FAethervaleKitPlacement& Place, const FAethervaleKitMeshBounds& Bounds, double NewScale, double GroundY)
	{
		if (FMath::IsNearlyEqual(NewScale, Place.Scale) || !(Place.Scale > 0.0))
		{
			return;
		}
		const double Factor = NewScale / Place.Scale;
		const FRotator Rotation = Place.Transform.Rotator();
		const double CX = 0.5 * (Place.PlacedMinX + Place.PlacedMaxX);
		const double CZ = 0.5 * (Place.PlacedMinZ + Place.PlacedMaxZ);
		const FVector Target = WireToUe(CX, GroundY, CZ);
		Place.Transform = FTransform(Rotation,
			FAethervaleKingsmarketKit::CenteredKitLocation(Bounds, Rotation.Yaw, NewScale, Target),
			FVector(NewScale));
		const double HalfW = 0.5 * (Place.PlacedMaxX - Place.PlacedMinX) * Factor;
		const double HalfD = 0.5 * (Place.PlacedMaxZ - Place.PlacedMinZ) * Factor;
		Place.PlacedMinX = CX - HalfW;
		Place.PlacedMaxX = CX + HalfW;
		Place.PlacedMinZ = CZ - HalfD;
		Place.PlacedMaxZ = CZ + HalfD;
		Place.Scale = NewScale;
		Place.PlacedHeightM *= Factor;
	}

	/** Collider ids whose fallback visuals belong to a building (its walls, and props standing inside it). */
	bool ColliderInsideBuilding(const FAethervaleTownCollider& C, const FAethervaleTownBuilding& B)
	{
		return C.X >= B.MinX - 0.01 && C.X <= B.MaxX + 0.01 && C.Z >= B.MinZ - 0.01 && C.Z <= B.MaxZ + 0.01;
	}

}

double FAethervaleKingsmarketKit::BuildingAssignmentCost(const FAethervaleTownBuilding& B, const FAethervaleKitSlot& Slot)
{
	using namespace AethervaleKitDetail;
	if (!Usable(Slot.Bounds))
	{
		return 1.0e6;
	}
	const FVector Rot = KitRotatedSizeCm(Slot.Bounds, BuildingKitYawDeg(B, Slot));
	const double KitW = Rot.Y / CmPerMeter;
	const double KitD = Rot.X / CmPerMeter;
	const double OutW = B.MaxX - B.MinX;
	const double OutD = B.MaxZ - B.MinZ;
	if (KitW <= FitEpsilon || KitD <= FitEpsilon || OutW <= FitEpsilon || OutD <= FitEpsilon)
	{
		return 1.0e6;
	}
	return FMath::Abs(FMath::Loge(KitW / OutW)) + FMath::Abs(FMath::Loge(KitD / OutD));
}

namespace AethervaleKitDetail
{
	/**
	 * Put a separate kit roof on its structure.
	 * The smithy and tavern roof meshes are not authored on the structure pivot, so copying the
	 * structure transform leaves the roof beside the walls. When the roof's horizontal bounds center
	 * differs from the structure's, align the centers and sit the roof bottom on the structure top.
	 * When the centers already agree, the pieces share a pivot and the copied transform is kept.
	 * If the roof's long axis is swapped relative to the structure, turn the roof 90 degrees first.
	 */
	void AssembleKitRoof(FAethervaleKitPlacement& RoofPlace, const FAethervaleKitSlot& Structure, const FAethervaleKitSlot& Roof)
	{
		if (!Structure.Bounds.bValid || !Roof.Bounds.bValid)
		{
			return;
		}
		const FVector StructSize = Structure.Bounds.Size();
		const FVector RoofSize = Roof.Bounds.Size();
		const bool bStructLongX = StructSize.X >= StructSize.Y;
		const bool bRoofLongX = RoofSize.X >= RoofSize.Y;
		double Yaw = RoofPlace.YawDeg;
		if (bStructLongX != bRoofLongX && FMath::Abs(StructSize.X - StructSize.Y) > 20.0 && FMath::Abs(RoofSize.X - RoofSize.Y) > 20.0)
		{
			Yaw = FRotator::NormalizeAxis(Yaw + 90.0);
		}
		const FVector StructCenter = Structure.Bounds.Center();
		const FVector RoofCenter = Roof.Bounds.Center();
		const double PivotDelta = FMath::Sqrt(FMath::Square(StructCenter.X - RoofCenter.X) + FMath::Square(StructCenter.Y - RoofCenter.Y));
		const bool bTurned = !FMath::IsNearlyEqual(Yaw, RoofPlace.YawDeg, 0.01);
		if (PivotDelta <= 25.0 && !bTurned)
		{
			return;
		}
		const double Scale = RoofPlace.Scale;
		const FVector StructCenterWorld = RoofPlace.Transform.TransformPosition(StructCenter);
		const FRotator Rotation(0.0, Yaw, 0.0);
		const FVector RoofCenterScaled = Rotation.RotateVector(FVector(RoofCenter.X * Scale, RoofCenter.Y * Scale, 0.0));
		const double StructTopZ = RoofPlace.Transform.GetLocation().Z + Structure.Bounds.Max.Z * Scale;
		// Eaves overlap the wall top slightly so the roof does not float above the walls.
		const double RoofBottomZ = StructTopZ - 20.0 * Scale;
		const FVector Location(
			StructCenterWorld.X - RoofCenterScaled.X,
			StructCenterWorld.Y - RoofCenterScaled.Y,
			RoofBottomZ - Roof.Bounds.Min.Z * Scale);
		RoofPlace.YawDeg = Yaw;
		RoofPlace.Transform = FTransform(Rotation, Location, FVector(Scale));
	}
}

FAethervaleKitPlan FAethervaleKingsmarketKit::BuildPlan(const FAethervaleTownLayout& Layout, const TArray<FAethervaleKitSlot>& Slots)
{
	using namespace AethervaleKitDetail;
	FAethervaleKitPlan Plan;
	Plan.HiddenParts.Init(false, Layout.Parts.Num());

	TSet<FString> SwappedBuildings;
	TSet<FString> BuildingsKeepingFallbackRoof;

	// Buildings: the server outlines are fitted to the art, not the art to the outlines.
	// Each bound kit building keeps its authored size (uniform scale 1) and is assigned to the outline
	// it matches best. Server Dev resizes each outline and door gap to the kit footprint.
	struct FKitCandidate
	{
		const FAethervaleKitSlot* Slot = nullptr;
		int32 Order = 0;
	};
	TMap<FString, FString> HeldSlots;
	for (const FAethervaleKitSlot& S : Slots)
	{
		if (!S.KitHold.IsEmpty() && !HeldSlots.Contains(S.SlotId))
		{
			HeldSlots.Add(S.SlotId, S.KitHold);
		}
	}

	TArray<FKitCandidate> Candidates;
	for (const FBuildingSlot& Def : BuildingSlots)
	{
		if (HeldSlots.Contains(FString(Def.Slot)))
		{
			continue;
		}
		if (const FAethervaleKitSlot* Slot = FindSlot(Slots, Def.Slot))
		{
			FKitCandidate C;
			C.Slot = Slot;
			C.Order = Candidates.Num();
			Candidates.Add(C);
		}
	}

	auto FootprintOf = [](const FAethervaleTownBuilding& B, FAethervaleKitFootprint& Foot)
	{
		Foot.MinX = B.MinX;
		Foot.MaxX = B.MaxX;
		Foot.MinZ = B.MinZ;
		Foot.MaxZ = B.MaxZ;
	};

	// Cost of putting one kit building on one outline: how far the kit's authored footprint, turned so its
	// door faces out of the outline's door, is from the outline, in log-size on each horizontal axis.
	// 0 means the outline already matches the kit. Unusable bounds cost a large constant.
	auto AssignCost = [](const FAethervaleTownBuilding& B, const FAethervaleKitSlot& Slot) -> double
	{
		return BuildingAssignmentCost(B, Slot);
	};

	const int32 NumBuildings = Layout.Buildings.Num();
	const int32 NumKits = Candidates.Num();
	TArray<bool> HeldBuildings;
	HeldBuildings.Init(false, NumBuildings);
	TSet<FString> HeldBuildingIds;
	int32 NumActiveBuildings = 0;
	for (int32 i = 0; i < NumBuildings; ++i)
	{
		const FString& Id = Layout.Buildings[i].Id;
		if (HeldSlots.Contains(BuildingSlotId(Id)))
		{
			HeldBuildings[i] = true;
			HeldBuildingIds.Add(Id);
		}
		else
		{
			++NumActiveBuildings;
		}
	}
	TArray<int32> BestAssign;
	BestAssign.Init(INDEX_NONE, NumBuildings);
	double BestCost = TNumericLimits<double>::Max();
	int32 BestKept = -1;
	TArray<int32> Current;
	Current.Init(INDEX_NONE, NumBuildings);
	TArray<bool> Used;
	Used.Init(false, NumKits);

	// Exhaustive search over assignments (at most 8 outlines and 8 kit buildings). Ties prefer the
	// assignment that keeps the most original slot-to-building pairs, then the lexicographically
	// smallest sequence of kit orders, so the result is deterministic.
	TFunction<void(int32, double, int32)> Search = [&](int32 BuildingIndex, double Cost, int32 Kept)
	{
		if (BuildingIndex == NumBuildings)
		{
			bool bBetter = Cost < BestCost - 1e-9;
			if (!bBetter && FMath::Abs(Cost - BestCost) <= 1e-9)
			{
				if (Kept > BestKept)
				{
					bBetter = true;
				}
				else if (Kept == BestKept)
				{
					for (int32 i = 0; i < NumBuildings; ++i)
					{
						const int32 A = Current[i] == INDEX_NONE ? MAX_int32 : Candidates[Current[i]].Order;
						const int32 Bb = BestAssign[i] == INDEX_NONE ? MAX_int32 : Candidates[BestAssign[i]].Order;
						if (A != Bb)
						{
							bBetter = A < Bb;
							break;
						}
					}
				}
			}
			if (bBetter)
			{
				BestCost = Cost;
				BestKept = Kept;
				BestAssign = Current;
			}
			return;
		};
		if (HeldBuildings[BuildingIndex])
		{
			Current[BuildingIndex] = INDEX_NONE;
			Search(BuildingIndex + 1, Cost, Kept);
			return;
		}
		// Leaving this outline without a kit is allowed only when there are fewer kits than outlines.
		if (NumKits < NumActiveBuildings)
		{
			Current[BuildingIndex] = INDEX_NONE;
			// Leaving an outline empty must cost more than any real assignment, so every bound kit is used.
			Search(BuildingIndex + 1, Cost + 1.0e5, Kept);
		}
		for (int32 k = 0; k < NumKits; ++k)
		{
			if (Used[k])
			{
				continue;
			}
			Used[k] = true;
			Current[BuildingIndex] = k;
			const FAethervaleTownBuilding& B = Layout.Buildings[BuildingIndex];
			const bool bOriginal = BuildingSlotId(B.Id) == Candidates[k].Slot->SlotId;
			Search(BuildingIndex + 1, Cost + AssignCost(B, *Candidates[k].Slot), Kept + (bOriginal ? 1 : 0));
			Used[k] = false;
		}
	};
	if (NumKits > 0)
	{
		Search(0, 0.0, 0);
	}

	for (int32 BuildingIndex = 0; BuildingIndex < NumBuildings; ++BuildingIndex)
	{
		const FAethervaleTownBuilding& B = Layout.Buildings[BuildingIndex];
		FAethervaleKitFitReport Report;
		Report.BuildingId = B.Id;
		if (HeldBuildings[BuildingIndex])
		{
			Report.SlotId = BuildingSlotId(B.Id);
			Report.bUsedKit = false;
			Report.Reason = HeldSlots.FindChecked(Report.SlotId);
			Report.Line = FString::Printf(TEXT("Kingsmarket kit fit: %s held: %s (CC0 building)"), *Report.SlotId, *Report.Reason);
			Plan.FitReports.Add(Report);
			continue;
		}
		const int32 KitIndex = BestAssign.IsValidIndex(BuildingIndex) ? BestAssign[BuildingIndex] : INDEX_NONE;
		const FAethervaleKitSlot* Slot = KitIndex != INDEX_NONE ? Candidates[KitIndex].Slot : nullptr;
		if (!Slot)
		{
			Report.bUsedKit = false;
			Report.Reason = NumKits == 0 ? TEXT("no kit building bound") : TEXT("no kit building left for this outline");
			Report.Line = FString::Printf(TEXT("Kingsmarket kit fit: building %s kit none fallback (%s)"), *B.Id, *Report.Reason);
			Plan.FitReports.Add(Report);
			continue;
		}
		Report.SlotId = Slot->SlotId;
		Report.MeshName = Slot->MeshName.IsEmpty() ? Slot->SlotId : Slot->MeshName;
		const double Yaw = BuildingKitYawDeg(B, *Slot);
		FAethervaleKitFootprint Foot;
		FootprintOf(B, Foot);
		FAethervaleKitPlacement Place;
		if (!FitToFootprint(Slot->Bounds, Yaw, Foot, Place))
		{
			Reject(Plan, Slot->SlotId, B.Id, TEXT("mesh bounds unusable"));
			Report.bUsedKit = false;
			Report.Reason = TEXT("mesh bounds unusable");
			Report.Line = FString::Printf(TEXT("Kingsmarket kit fit: building %s kit %s fallback (%s)"), *B.Id, *Report.MeshName, *Report.Reason);
			Plan.FitReports.Add(Report);
			continue;
		}
		// Authored size: uniform scale 1, unless the binding caps the uniform scale below 1.
		const double NativeScale = Slot->MaxUniformScale > 0.0 ? FMath::Min(1.0, Slot->MaxUniformScale) : 1.0;
		RescalePlacement(Place, Slot->Bounds, NativeScale, Foot.GroundY);

		// Door alignment: move the kit so its door lands on the collider door-gap center.
		if (B.bHasDoor)
		{
			const FVector2D DoorLocal = DoorLocalCm(*Slot);
			const FVector DoorUe = Place.Transform.TransformPosition(FVector(DoorLocal.X, DoorLocal.Y, 0.0));
			double DoorX = 0.0;
			double DoorZ = 0.0;
			UeToWire(DoorUe, DoorX, DoorZ);
			double DX = B.Door.X - DoorX;
			double DZ = B.Door.Z - DoorZ;
			if (IsValidKitDoorSide(Slot->KitDoorSide))
			{
				// Keep the centered position across the door wall; only slide along that wall.
				const FVector2D Along = DoorShiftAlongWallM(B, DoorUe);
				DX = Along.X;
				DZ = Along.Y;
			}
			Place.DoorShiftM = FMath::Sqrt(FMath::Square(DX) + FMath::Square(DZ));
			ShiftPlacement(Place, DX, DZ);
			const FVector DoorUe2 = Place.Transform.TransformPosition(FVector(DoorLocal.X, DoorLocal.Y, 0.0));
			UeToWire(DoorUe2, Place.DoorWireX, Place.DoorWireZ);
			Place.bHasDoor = true;
			Place.DoorAlignErrorM = FMath::Sqrt(FMath::Square(B.Door.X - Place.DoorWireX) + FMath::Square(B.Door.Z - Place.DoorWireZ));
		}
		Place.SlotId = Slot->SlotId;
		Place.OwnerId = B.Id;
		Place.GapWestM = FMath::Max(0.0, Place.PlacedMinX - B.MinX);
		Place.GapEastM = FMath::Max(0.0, B.MaxX - Place.PlacedMaxX);
		Place.GapNorthM = FMath::Max(0.0, Place.PlacedMinZ - B.MinZ);
		Place.GapSouthM = FMath::Max(0.0, B.MaxZ - Place.PlacedMaxZ);
		Plan.Placements.Add(Place);
		SwappedBuildings.Add(B.Id);

		bool bRoofCovered = Slot->bIncludesRoof;
		const FString RoofSlotId = BuildingRoofSlotIdForSlot(Slot->SlotId);
		if (!RoofSlotId.IsEmpty())
		{
			const FAethervaleKitSlot* Roof = HeldSlots.Contains(RoofSlotId) ? nullptr : FindSlot(Slots, RoofSlotId);
			if (Roof)
			{
				FAethervaleKitPlacement RoofPlace = Place;
				RoofPlace.SlotId = Roof->SlotId;
				RoofPlace.bHasDoor = false;
				AssembleKitRoof(RoofPlace, *Slot, *Roof);
				Plan.Placements.Add(RoofPlace);
				bRoofCovered = true;
			}
		}

		// The interior ceiling is hidden under every kit building, so it cannot stand in for a missing kit roof.
		if (!bRoofCovered)
		{
			BuildingsKeepingFallbackRoof.Add(B.Id);
		}

		const FVector KitSize = Slot->Bounds.Size() * NativeScale / CmPerMeter;
		Report.bUsedKit = true;
		Report.Reason = FString::Printf(
			TEXT("native scale %.3f, kit footprint %.2f x %.2f m (mesh x by y), outline %.2f x %.2f m, assigned by best footprint match%s"),
			NativeScale, KitSize.X, KitSize.Y, B.MaxX - B.MinX, B.MaxZ - B.MinZ,
			BuildingSlotId(B.Id) == Slot->SlotId ? TEXT("") : TEXT(", reassigned from its original outline"));
		const bool bConfiguredDoor = IsValidKitDoorSide(Slot->KitDoorSide);
		const FString OutlineSide = OutlineDoorSide(B);
		double CenterWireX = 0.0;
		double CenterWireZ = 0.0;
		UeToWire(Place.Transform.TransformPosition(Slot->Bounds.Center()), CenterWireX, CenterWireZ);
		FString Alignment = TEXT("no server door");
		if (Place.bHasDoor)
		{
			const double AlongError = B.Door.bAlongX ? B.Door.X - Place.DoorWireX : B.Door.Z - Place.DoorWireZ;
			const double SignedShift = B.Door.bAlongX
				? CenterWireX - 0.5 * (B.MinX + B.MaxX)
				: CenterWireZ - 0.5 * (B.MinZ + B.MaxZ);
			Alignment = FString::Printf(TEXT("%s, kit offset %.1f cm, along-wall shift %+.2f m, along-wall error %.2f m, total error %.2f m"),
				bConfiguredDoor ? TEXT("shifted along wall") : TEXT("legacy"),
				bConfiguredDoor && FMath::IsFinite(Slot->KitDoorOffsetCm) ? Slot->KitDoorOffsetCm : 0.0,
				SignedShift, FMath::Abs(AlongError), Place.DoorAlignErrorM);
		}
		Report.Reason += FString::Printf(
			TEXT(", rotation yaw %.1f deg, rotated footprint %.2f x %.2f m (wire x by z), door %s -> %s, door alignment: %s"),
			Place.YawDeg, Place.PlacedMaxX - Place.PlacedMinX, Place.PlacedMaxZ - Place.PlacedMinZ,
			bConfiguredDoor ? *Slot->KitDoorSide : TEXT("legacy"),
			OutlineSide.IsEmpty() ? TEXT("none") : *OutlineSide,
			*Alignment);
		Report.Line = FString::Printf(TEXT("Kingsmarket kit fit: building %s kit %s used kit (%s)"), *B.Id, *Report.MeshName, *Report.Reason);
		Plan.FitReports.Add(Report);
	}

	// Every other held slot (a separate roof, or a building missing from the layout) still gets one report line.
	for (const FBuildingSlot& Def : BuildingSlots)
	{
		for (const TCHAR* Id : { Def.Slot, Def.RoofSlot })
		{
			const FString HeldId(Id);
			const FString* Reason = HeldId.IsEmpty() ? nullptr : HeldSlots.Find(HeldId);
			if (!Reason)
			{
				continue;
			}
			const bool bReported = Plan.FitReports.ContainsByPredicate([&HeldId](const FAethervaleKitFitReport& R)
			{
				return R.SlotId == HeldId;
			});
			if (!bReported)
			{
				FAethervaleKitFitReport Report;
				Report.SlotId = HeldId;
				Report.Reason = *Reason;
				Report.Line = FString::Printf(TEXT("Kingsmarket kit fit: %s held: %s (CC0 building)"), *HeldId, **Reason);
				Plan.FitReports.Add(Report);
			}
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
			// Uniform scale from the wall thickness. Segments are repeated (never stretched) along the run.
			const double Scale = CapScale(Thick / MeshThick, WallSlot->MaxUniformScale);
			if (!(Scale > FitEpsilon) || !(MeshLen > FitEpsilon))
			{
				continue;
			}
			const double TileLen = MeshLen * Scale;
			// Space segments by their measured length minus a small overlap, and cover the whole run
			// (plus an overlap at both ends, where the run meets a tower, the gate or a corner).
			const double CoverLen = Length + 2.0 * WallSegmentOverlap * TileLen;
			const double Step = TileLen * (1.0 - WallSegmentOverlap);
			int32 Count = 1;
			if (CoverLen > TileLen)
			{
				Count = 1 + FMath::CeilToInt((CoverLen - TileLen) / FMath::Max(Step, 0.01) - 1e-6);
			}
			const double UsedStep = Count > 1 ? FMath::Min(Step, (CoverLen - TileLen) / (Count - 1)) : 0.0;
			const double Start = -0.5 * ((Count - 1) * UsedStep);
			const FRotator Rotation(0.0, Yaw, 0.0);
			const FVector Center = WallSlot->Bounds.Center();
			const FVector ScaledCenter = Rotation.RotateVector(FVector(Center.X, Center.Y, 0.0)) * Scale;
			for (int32 i = 0; i < Count; ++i)
			{
				const double Along = Start + i * UsedStep;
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
				Place.PlacedHeightM = Size.Z * Scale / CmPerMeter;
				const double HalfLen = 0.5 * TileLen;
				const double HalfThick = 0.5 * MeshThick * Scale;
				Place.PlacedMinX = WX - (bAlongX ? HalfLen : HalfThick);
				Place.PlacedMaxX = WX + (bAlongX ? HalfLen : HalfThick);
				Place.PlacedMinZ = WZ - (bAlongX ? HalfThick : HalfLen);
				Place.PlacedMaxZ = WZ + (bAlongX ? HalfThick : HalfLen);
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
				Reject(Plan, TowerSlotResolved->SlotId, C.Id, TEXT("mesh bounds unusable"));
				continue;
			}
			if (!ShapeOk(Place.ShapeRatio))
			{
				Reject(Plan, TowerSlotResolved->SlotId, C.Id, FString::Printf(
					TEXT("would need a %.0f%% shape change to fit its footprint (limit %.0f%%); keeping the CC0 fallback"),
					(Place.ShapeRatio - 1.0) * 100.0, (MaxShapeRatio - 1.0) * 100.0));
				continue;
			}
			RescalePlacement(Place, TowerSlotResolved->Bounds, CapScale(Place.Scale, TowerSlotResolved->MaxUniformScale), Foot.GroundY);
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
			if (!Usable(Gate->Bounds))
			{
				Reject(Plan, Gate->SlotId, TEXT("gate"), TEXT("mesh bounds unusable"));
			}
			else
			{
				const FVector Size = Gate->Bounds.Size();
				const bool bMeshLongX = Size.X >= Size.Y;
				// The arch spans the opening along the wall run. A wall run along wire X runs along Unreal Y.
				double Yaw = G.bAlongX ? 90.0 : 0.0;
				if (!bMeshLongX)
				{
					Yaw += 90.0;
				}
				Yaw += Gate->YawOffsetDeg;
				const double SpanCm = bMeshLongX ? Size.X : Size.Y;
				// Uniform scale from the inner arch opening, not the whole span, which can include piers or towers.
				const double InnerCm = GateOpeningLocalCm(*Gate);
				const double Scale = InnerCm > FitEpsilon ? G.Width * CmPerMeter / InnerCm : 0.0;
				double WallHeight = 8.0;
				for (const FAethervaleTownCollider& C : Layout.Colliders)
				{
					if (C.Source == TEXT("city_wall"))
					{
						WallHeight = C.YMax - C.YMin;
						break;
					}
				}
				const double Height = Size.Z * Scale / CmPerMeter;
				FVector OpeningCenter = Gate->Bounds.Center();
				if (bMeshLongX)
				{
					OpeningCenter.X += Gate->OpeningCenterOffsetCm;
				}
				else
				{
					OpeningCenter.Y += Gate->OpeningCenterOffsetCm;
				}
				if ((!Gate->bHasOpeningFraction && !Gate->bHasOpeningWidth)
					|| (!Gate->OpeningSource.IsEmpty() && Gate->OpeningSource != TEXT("measured") && Gate->OpeningSource != TEXT("override")))
				{
					Reject(Plan, Gate->SlotId, TEXT("gate"), TEXT("opening unknown; keeping the CC0 fallback"));
				}
				else if (!(Scale > FitEpsilon) || !FMath::IsFinite(Scale))
				{
					Reject(Plan, Gate->SlotId, TEXT("gate"), TEXT("invalid gate opening or scale; keeping the CC0 fallback"));
				}
				else if (!FMath::IsFinite(Gate->OpeningCenterOffsetCm)
					|| FMath::Abs(Gate->OpeningCenterOffsetCm) + 0.5 * InnerCm > 0.5 * SpanCm + 0.5)
				{
					Reject(Plan, Gate->SlotId, TEXT("gate"), TEXT("gate opening center lies outside the mesh; keeping the CC0 fallback"));
				}
				else if (Gate->MaxUniformScale > 0.0 && Scale > Gate->MaxUniformScale + 1e-9)
				{
					Reject(Plan, Gate->SlotId, TEXT("gate"), FString::Printf(
						TEXT("needs uniform scale %.3f for a %.2f m inner opening, above max_uniform_scale %.3f; keeping the CC0 fallback"),
						Scale, G.Width, Gate->MaxUniformScale));
				}
				else if (!(Height <= MaxGateHeightToWall * WallHeight + 1e-6))
				{
					Reject(Plan, Gate->SlotId, TEXT("gate"), FString::Printf(
						TEXT("needs height %.2f m for a %.2f m inner opening, above %.0fx the city wall height (%.2f m); keeping the CC0 fallback"),
						Height, G.Width, MaxGateHeightToWall, WallHeight));
				}
				else
				{
					const FRotator Rotation(0.0, Yaw, 0.0);
					const FVector Center = Gate->Bounds.Center();
					const FVector ScaledOpening = Rotation.RotateVector(FVector(OpeningCenter.X, OpeningCenter.Y, 0.0)) * Scale;
					const FVector Target = WireToUe(G.X, 0.0, G.Z);
					FAethervaleKitPlacement Place;
					Place.Scale = Scale;
					Place.YawDeg = FRotator::NormalizeAxis(Yaw);
					Place.GateOpeningM = InnerCm * Scale / CmPerMeter;
					Place.Transform = FTransform(Rotation,
						FVector(Target.X - ScaledOpening.X, Target.Y - ScaledOpening.Y, -Gate->Bounds.Min.Z * Scale),
						FVector(Scale));
					Place.PlacedHeightM = Height;
					double MeshX = G.X;
					double MeshZ = G.Z;
					UeToWire(Place.Transform.TransformPosition(FVector(Center.X, Center.Y, Gate->Bounds.Min.Z)), MeshX, MeshZ);
					const double HalfSpan = 0.5 * SpanCm * Scale / CmPerMeter;
					const double HalfDepth = 0.5 * (bMeshLongX ? Size.Y : Size.X) * Scale / CmPerMeter;
					Place.PlacedMinX = MeshX - (G.bAlongX ? HalfSpan : HalfDepth);
					Place.PlacedMaxX = MeshX + (G.bAlongX ? HalfSpan : HalfDepth);
					Place.PlacedMinZ = MeshZ - (G.bAlongX ? HalfDepth : HalfSpan);
					Place.PlacedMaxZ = MeshZ + (G.bAlongX ? HalfDepth : HalfSpan);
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
			if (!ShapeOk(Place.ShapeRatio))
			{
				Reject(Plan, Slot->SlotId, C.Id, FString::Printf(
					TEXT("would need a %.0f%% shape change to fit its footprint (limit %.0f%%); keeping the CC0 fallback"),
					(Place.ShapeRatio - 1.0) * 100.0, (MaxShapeRatio - 1.0) * 100.0));
				continue;
			}
			RescalePlacement(Place, Slot->Bounds, CapScale(Place.Scale, Slot->MaxUniformScale), Foot.GroundY);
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

	// Colliders that stand inside a swapped building (counters, forge, tables, racks, benches...).
	TMap<FString, FString> InteriorColliderBuilding;
	for (const FAethervaleTownCollider& C : Layout.Colliders)
	{
		if (C.Source == TEXT("city_wall") || C.Source == TEXT("gate_tower") || IsBuildingWallCollider(C.Id))
		{
			continue;
		}
		for (const FAethervaleTownBuilding& B : Layout.Buildings)
		{
			if (SwappedBuildings.Contains(B.Id) && ColliderInsideBuilding(C, B))
			{
				InteriorColliderBuilding.Add(C.Id, B.Id);
				break;
			}
		}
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
		else if (P.WallOf != INDEX_NONE && Layout.Buildings.IsValidIndex(P.WallOf))
		{
			// Building walls and door lintels. A fallback wall stays visible unless the kit covers that side.
			const FAethervaleTownBuilding& B = Layout.Buildings[P.WallOf];
			if (SwappedBuildings.Contains(B.Id))
			{
				// A kit building replaces the whole fallback shell: no fallback wall wraps the kit.
				bHide = true;
			}
		}
		else if (!P.ColliderId.IsEmpty())
		{
			if (IsBuildingWallCollider(P.ColliderId))
			{
				const FString BuildingId = BuildingOfWall(P.ColliderId);
				const FAethervaleTownBuilding* B = Layout.Buildings.FindByPredicate([&BuildingId](const FAethervaleTownBuilding& O) { return O.Id == BuildingId; });
				bHide = B && SwappedBuildings.Contains(BuildingId);
			}
			else if (SwappedCityWalls.Contains(P.ColliderId) || SwappedTowers.Contains(P.ColliderId) || SwappedDressing.Contains(P.ColliderId))
			{
				bHide = true;
			}
			else if (const FString* Owner = InteriorColliderBuilding.Find(P.ColliderId))
			{
				// Interior fallback props of a swapped building (forge and its chimney, counters, ...).
				bHide = SwappedBuildings.Contains(*Owner);
			}
		}
		else
		{
			// Untagged decor: building floors, ceilings, awnings, canopies, porch slabs, chimneys, columns,
			// wall battlements, tower flags, gate lintel, dressing tops.
			for (const FAethervaleTownBuilding& B : Layout.Buildings)
			{
				if (!SwappedBuildings.Contains(B.Id))
				{
					continue;
				}
				// The #240 interior ceiling is a flat slab. Kit buildings already have their own roof,
				// so hide that slab together with the placeholder roof.
				if (P.CeilingOf != INDEX_NONE || IsCeilingPart(P, B))
				{
					if (P.CeilingOf == INDEX_NONE || (Layout.Buildings.IsValidIndex(P.CeilingOf) && Layout.Buildings[P.CeilingOf].Id == B.Id))
					{
						bHide = true;
					}
					continue;
				}
				// Keep a neighboring held building's decor visible.
				const bool bNearHeld = Layout.Buildings.ContainsByPredicate([&P, &B, &HeldBuildingIds](const FAethervaleTownBuilding& H)
				{
					if (!HeldBuildingIds.Contains(H.Id))
					{
						return false;
					}
					auto Distance = [&P](const FAethervaleTownBuilding& O)
					{
						const double DX = FMath::Max(0.0, FMath::Max(O.MinX - P.X, P.X - O.MaxX));
						const double DZ = FMath::Max(0.0, FMath::Max(O.MinZ - P.Z, P.Z - O.MaxZ));
						return DX * DX + DZ * DZ;
					};
					const double HeldDistance = Distance(H);
					return HeldDistance <= 2.5 * 2.5 && HeldDistance <= Distance(B);
				});
				if (bNearHeld)
				{
					continue;
				}
				// Include pieces that stick out past the facade (awnings, porches, chimneys).
				constexpr double Margin = 2.5;
				const bool bNear = P.X >= B.MinX - Margin && P.X <= B.MaxX + Margin && P.Z >= B.MinZ - Margin && P.Z <= B.MaxZ + Margin;
				if (!bNear)
				{
					continue;
				}
				const bool bFloor = P.YMax <= FAethervaleKingsmarket::MaxFloorHeight + 0.001;
				const bool bInsideFootprint = P.X - P.HalfW >= B.MinX - 0.05 && P.X + P.HalfW <= B.MaxX + 0.05
					&& P.Z - P.HalfD >= B.MinZ - 0.05 && P.Z + P.HalfD <= B.MaxZ + 0.05;
				if (bFloor && bInsideFootprint)
				{
					continue; // interior floor stays, it is flat and keeps the doorway readable
				}
				if (P.Paint == EAethervaleTownPaint::Paving || P.Paint == EAethervaleTownPaint::PortalGlow)
				{
					continue;
				}
				bHide = true;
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
