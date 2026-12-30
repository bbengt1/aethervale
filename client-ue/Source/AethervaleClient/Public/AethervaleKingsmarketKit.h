#pragma once

#include "CoreMinimal.h"
#include "AethervaleKingsmarket.h"

/** Local-space bounds of a kit static mesh, in centimeters (UStaticMesh::GetBoundingBox). */
struct FAethervaleKitMeshBounds
{
	bool bValid = false;
	FVector Min = FVector::ZeroVector;
	FVector Max = FVector::ZeroVector;

	FVector Size() const { return Max - Min; }
	FVector Center() const { return 0.5 * (Min + Max); }
};

/** One resolved architecture slot. bBound is true only when the binding exists and its mesh loaded. */
struct FAethervaleKitSlot
{
	FString SlotId;
	bool bBound = false;
	/** Added to the yaw that turns the mesh's door toward the layout door. */
	double YawOffsetDeg = 0.0;
	/** False for structures shipped with a separate roof mesh (smithy, tavern). */
	bool bIncludesRoof = true;
	FAethervaleKitMeshBounds Bounds;
};

/** Axis-aligned wire-space rectangle a kit mesh must stay inside, plus the ground it stands on. */
struct FAethervaleKitFootprint
{
	double MinX = 0.0;
	double MaxX = 0.0;
	double MinZ = 0.0;
	double MaxZ = 0.0;
	double GroundY = 0.0;
};

/** Where one kit mesh goes. Transform is in Unreal space; the mesh is visual only. */
struct FAethervaleKitPlacement
{
	FString SlotId;
	FString OwnerId;
	FTransform Transform = FTransform::Identity;
	double Scale = 1.0;
	double YawDeg = 0.0;
	/** Placed bounds in wire meters, for footprint checks. */
	double PlacedMinX = 0.0;
	double PlacedMaxX = 0.0;
	double PlacedMinZ = 0.0;
	double PlacedMaxZ = 0.0;
};

/** Visual swap plan. Layout colliders, footprints and doors are never modified. */
struct FAethervaleKitPlan
{
	TArray<FAethervaleKitPlacement> Placements;
	/** Parallel to layout parts. True when the fallback part is hidden because a kit mesh replaced it. */
	TArray<bool> HiddenParts;

	int32 NumHidden() const;
	bool IsPartHidden(int32 PartIndex) const { return HiddenParts.IsValidIndex(PartIndex) && HiddenParts[PartIndex]; }
};

/**
 * Kingsmarket HD kit (#240): maps Fab "Medieval English Timber Town & Tavern" meshes onto the
 * existing Kingsmarket layout. Pure math, so automation tests cover it without the kit.
 */
struct AETHERVALECLIENT_API FAethervaleKingsmarketKit
{
	/** Architecture slot for a layout building id such as "z3_blacksmith", or empty. */
	static FString BuildingSlotId(const FString& BuildingId);
	/** Separate roof slot for a building whose structure has no roof, or empty. */
	static FString BuildingRoofSlotId(const FString& BuildingId);

	static constexpr const TCHAR* CityWallSlot = TEXT("km_arch_city_wall");
	static constexpr const TCHAR* GateSlot = TEXT("km_arch_gate");
	static constexpr const TCHAR* TowerSlot = TEXT("km_arch_gate_tower");

	/**
	 * Unreal yaw that turns the mesh's authored front (+X, plus YawOffsetDeg) toward the outside
	 * of the door. Outward is away from the building center through the door.
	 */
	static double DoorFacingYawDeg(const FAethervaleTownBuilding& Building, double YawOffsetDeg);

	/**
	 * Uniform scale and placement that keeps the rotated mesh bounds inside Footprint,
	 * centered on it, standing on GroundY. Returns false when the mesh bounds are unusable.
	 */
	static bool FitToFootprint(
		const FAethervaleKitMeshBounds& Bounds,
		double YawDeg,
		const FAethervaleKitFootprint& Footprint,
		FAethervaleKitPlacement& OutPlacement);

	/** Builds the swap plan from the layout and the resolved slots. Unbound slots change nothing. */
	static FAethervaleKitPlan BuildPlan(const FAethervaleTownLayout& Layout, const TArray<FAethervaleKitSlot>& Slots);

	static const FAethervaleKitSlot* FindSlot(const TArray<FAethervaleKitSlot>& Slots, const FString& SlotId);
};
