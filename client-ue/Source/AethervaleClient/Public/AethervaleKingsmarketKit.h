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
	/** Optional kit_hold reason. A held building slot keeps its CC0 building and takes no part in kit assignment. */
	FString KitHold;
	/** Optional kit_door_side: mesh-space side of the door ("+X", "-X", "+Y", "-Y"). Takes precedence over door_local_offset and yaw offsets. */
	FString KitDoorSide;
	/** kit_door_offset_cm: door minus wall center along the positive mesh axis of that wall (X for Y-walls, Y for X-walls). */
	double KitDoorOffsetCm = 0.0;
	/** Optional cap on the uniform scale (0 = uncapped). */
	/** Binding kit_open_sides: sides where the kit piece has no wall (north, south, east, west). */
	bool bHasOpenSides = false;
	TArray<FString> OpenSides;
	double MaxUniformScale = 0.0;
	/** Gate: inner arch opening as a fraction of the mesh span (longer horizontal axis). */
	bool bHasOpeningFraction = false;
	double OpeningFraction = 0.0;
	/** Gate: alternative inner opening width in unscaled mesh cm; OpeningFraction wins when both are set. */
	bool bHasOpeningWidth = false;
	double OpeningWidthCm = 0.0;
	/** Gate: inner opening center minus mesh bounds center, along the longer horizontal mesh axis. */
	double OpeningCenterOffsetCm = 0.0;
	/** Gate: "measured" or "override", as written by the binder. */
	FString OpeningSource;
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
	/** Distance from the fitted kit door to the server door-gap center before the door-alignment shift. */
	double DoorShiftM = 0.0;
	/** Ratio between the two horizontal per-axis scales a non-uniform fit would need (1 = same shape). */
	double ShapeRatio = 1.0;
	/** Gate: width of the visible inner arch opening after scaling, in meters. */
	double GateOpeningM = 0.0;
	/** Buildings: how far the placed kit stops short of each server footprint edge, in meters (0 if it reaches it). */
	double GapNorthM = 0.0;
	double GapSouthM = 0.0;
	double GapEastM = 0.0;
	double GapWestM = 0.0;
};

/** A bound slot that was not used, so its CC0 fallback stays visible. */
struct FAethervaleKitRejection
{
	FString SlotId;
	FString OwnerId;
	FString Reason;
};

/** A building side where the kit stops too far short of the server wall, so the fallback wall stays visible. */
struct FAethervaleKitSideGap
{
	FString BuildingId;
	FString Side;
	double GapM = 0.0;
};

/** One startup line per Kingsmarket building: which kit mesh it got, used kit or fallback, and why. */
struct FAethervaleKitFitReport
{
	FString BuildingId;
	FString SlotId;
	FString MeshName;
	bool bUsedKit = false;
	FString Reason;
	FString Line;
};

/** Visual swap plan. Layout colliders, footprints and doors are never modified. */
struct FAethervaleKitPlan
{
	TArray<FAethervaleKitPlacement> Placements;
	/** Parallel to layout parts. True when the fallback part is hidden because a kit mesh replaced it. */
	TArray<bool> HiddenParts;
	TArray<FAethervaleKitRejection> Rejections;
	TArray<FAethervaleKitSideGap> SideGaps;
	TArray<FAethervaleKitFitReport> FitReports;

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
	/** A fitted gate may be at most this many times the city wall height. */
	static constexpr double MaxGateHeightToWall = 2.0;
	/** Largest expected raw door shift; larger shifts are warned about at runtime and fail the door test. */
	static constexpr double MaxDoorShiftM = 1.0;
	/** Along-wall slide above this means the server door gap does not match the kit door; warned at runtime, fails DoorSlideKeepsKitOnOutline. */
	static constexpr double MaxAlignedDoorShiftM = 0.05;
	/** Largest shortfall between a kit building and a server footprint edge before the fallback wall is kept. */
	static constexpr double MaxCoveredSideGapM = 0.30;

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

	/** Gate inner opening in unscaled mesh cm, or zero when the binding has no known valid opening. */
	static double GateOpeningLocalCm(const FAethervaleKitSlot& Slot);

	/** True for "+X", "-X", "+Y" and "-Y" (case-sensitive). */
	static bool IsValidKitDoorSide(const FString& Side);
	/** Server outline door side: north, south, east or west; empty when the building has no door. */
	static FString OutlineDoorSide(const FAethervaleTownBuilding& Building);
	/** Unreal yaw (0, 90, 180 or 270) turning a mesh-space door side toward an outline door side. */
	static bool KitDoorSideYawDeg(const FString& KitSide, const FString& OutlineSide, double& OutYawDeg);
	/** Yaw used for both assignment and placement of a kit building. */
	static double BuildingKitYawDeg(const FAethervaleTownBuilding& Building, const FAethervaleKitSlot& Slot);
	/** Axis-aligned Unreal-space size, in cm, of the mesh bounds after a yaw rotation. */
	static FVector KitRotatedSizeCm(const FAethervaleKitMeshBounds& Bounds, double YawDeg);
	/** Footprint mismatch between a kit and an outline after the door-facing rotation. */
	static double BuildingAssignmentCost(const FAethervaleTownBuilding& Building, const FAethervaleKitSlot& Slot);
	/** Component location that puts the scaled, rotated mesh bounds center on TargetUe, with bounds min Z on TargetUe.Z. */
	static FVector CenteredKitLocation(const FAethervaleKitMeshBounds& Bounds, double YawDeg, double Scale, const FVector& TargetUe);
	/** Wire-space (X, Z) shift, in meters, that moves a placed kit door to the server door-gap center along the wall only. */
	static FVector2D DoorShiftAlongWallM(const FAethervaleTownBuilding& Building, const FVector& KitDoorUe);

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
