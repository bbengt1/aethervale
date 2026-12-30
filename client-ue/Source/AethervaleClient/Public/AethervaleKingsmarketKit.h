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
	/** Mesh asset name, for the per-slot debug log. */
	FString MeshName;
	/** Binding "footprint_fit"; only "fit_to_bounds" (the default) is supported. */
	FString FitMode;
	/** Binding target footprint, cm. Informational: the layout footprint derived from zone_3.json is authoritative. */
	double TargetWidthCm = 0.0;
	double TargetDepthCm = 0.0;
	/** Door position in mesh-local cm. When unset, the center of the mesh's +X front face is used. */
	bool bHasDoorLocalOffset = false;
	FVector2D DoorLocalOffsetCm = FVector2D::ZeroVector;
	/** Optional cap on the uniform scale (0 = uncapped). */
	/** Binding kit_open_sides: sides where the kit piece has no wall (north, south, east, west). */
	bool bHasOpenSides = false;
	TArray<FString> OpenSides;
	double MaxUniformScale = 0.0;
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
	/** Placed vertical extent in meters above the ground. */
	double PlacedHeightM = 0.0;
	/** Buildings: fitted kit door in wire meters, and its distance to the collider door-gap center. */
	bool bHasDoor = false;
	double DoorWireX = 0.0;
	double DoorWireZ = 0.0;
	double DoorAlignErrorM = 0.0;
	/** Ratio between the two horizontal per-axis scales a non-uniform fit would need (1 = same shape). */
	double ShapeRatio = 1.0;
};

/** A bound slot that was not used, so its CC0 fallback stays visible. */
struct FAethervaleKitRejection
{
	FString SlotId;
	FString OwnerId;
	FString Reason;
};

/** Visual swap plan. Layout colliders, footprints and doors are never modified. */
struct FAethervaleKitPlan
{
	TArray<FAethervaleKitPlacement> Placements;
	/** Parallel to layout parts. True when the fallback part is hidden because a kit mesh replaced it. */
	TArray<bool> HiddenParts;
	TArray<FAethervaleKitRejection> Rejections;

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

	/** Largest ratio between per-axis fit scales before a piece is refused and the CC0 fallback stays. */
	static constexpr double MaxShapeRatio = 1.10;
	/** Fractional overlap between neighbouring city-wall segments, so joins never show a slit. */
	static constexpr double WallSegmentOverlap = 0.02;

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

	/** Ratio of the larger to the smaller per-axis horizontal scale needed to match Footprint exactly. */
	static double ShapeRatioForFootprint(
		const FAethervaleKitMeshBounds& Bounds,
		double YawDeg,
		const FAethervaleKitFootprint& Footprint);

	/** Mesh-local door point (cm) for a slot: its door_local_offset, or the center of the +X front face. */
	static FVector2D DoorLocalCm(const FAethervaleKitSlot& Slot);

	/** Builds the swap plan from the layout and the resolved slots. Unbound slots change nothing. */
	static FAethervaleKitPlan BuildPlan(const FAethervaleTownLayout& Layout, const TArray<FAethervaleKitSlot>& Slots);

	static const FAethervaleKitSlot* FindSlot(const TArray<FAethervaleKitSlot>& Slots, const FString& SlotId);

	/**
	 * Nameplate occlusion rule (pure): a nameplate is shown only when the base rules allow it and the
	 * camera has line of sight to the NPC's head.
	 */
	static bool ShouldShowNameplate(bool bBaseVisible, bool bLineOfSightBlocked);

	/** True when a throttle interval has elapsed since the last check (or the clock went backwards). */
	static bool ShouldRecheckOcclusion(double NowSeconds, double LastCheckSeconds, double IntervalSeconds);
};
