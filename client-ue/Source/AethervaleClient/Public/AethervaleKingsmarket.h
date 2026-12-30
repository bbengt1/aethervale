#pragma once

#include "CoreMinimal.h"
#include "IndoorCamera.h"

namespace aethervale
{
	class FHeightmapSampler;
}

/** Zone ids the client can load. Unknown ids fall back to Zone 1, as the server does. */
struct FAethervaleZones
{
	static constexpr int32 Starter = 1;
	static constexpr int32 Ashenwood = 2;
	static constexpr int32 Kingsmarket = 3;

	static constexpr bool IsKnown(int32 ZoneId) { return ZoneId >= Starter && ZoneId <= Kingsmarket; }
	static constexpr int32 Resolve(int32 ZoneId) { return IsKnown(ZoneId) ? ZoneId : Starter; }
};

/** One ADR-0022 collider from a zone file. Wire meters; HalfW runs along local X, HalfD along local Z. */
struct FAethervaleTownCollider
{
	FString Id;
	FString Source;
	bool bCircle = false;
	double X = 0.0;
	double Z = 0.0;
	double HalfW = 0.0; // radius for circles
	double HalfD = 0.0; // radius for circles
	double YawDeg = 0.0;
	double YMin = 0.0;
	double YMax = 0.0;
};

enum class EAethervaleTownPaint : uint8
{
	Stone, DarkStone, Paving, Plaster, Marble, Timber, DarkTimber, Iron, Water, Fire, Glow, Cloth, PortalGlow,
	Accent0, Accent1, Accent2, Accent3, Accent4, Accent5, Accent6, Accent7,
	Count
};

/** One primitive of the town, in wire meters. */
struct FAethervaleTownPart
{
	FString ColliderId;
	/** True for the single part that carries its collider's exact footprint. */
	bool bBody = false;
	bool bCylinder = false;
	/** Index of the building whose roof this belongs to, or INDEX_NONE. */
	int32 RoofOf = INDEX_NONE;
	/** Index of the building whose interior ceiling this is, or INDEX_NONE. */
	int32 CeilingOf = INDEX_NONE;
	/** Index of the building whose wall or door lintel this is, or INDEX_NONE. */
	int32 WallOf = INDEX_NONE;
	/** City wall, gate or gate tower part, including its upper decorations. */
	bool bFortification = false;
	EAethervaleTownPaint Paint = EAethervaleTownPaint::Stone;
	double X = 0.0;
	double Z = 0.0;
	double HalfW = 0.0;
	double HalfD = 0.0;
	double YawDeg = 0.0;
	double YMin = 0.0;
	double YMax = 0.0;
};

/** An opening between two wall pieces. */
struct FAethervaleTownDoor
{
	FString Owner;
	double X = 0.0;
	double Z = 0.0;
	double Width = 0.0;
	double HalfThickness = 0.0;
	/** True when the opening spans the X axis (a north or south wall). */
	bool bAlongX = true;
};

struct FAethervaleTownBuilding
{
	FString Id;
	FString Name;
	double MinX = 0.0;
	double MaxX = 0.0;
	double MinZ = 0.0;
	double MaxZ = 0.0;
	double WallHeight = 0.0;
	bool bHasDoor = false;
	FAethervaleTownDoor Door;
	/** Space between the inner wall faces, the floor and the ceiling. */
	aethervale::FInteriorBounds Interior;

	bool Contains(double X, double Z) const { return X >= MinX && X <= MaxX && Z >= MinZ && Z <= MaxZ; }
};

struct FAethervaleTownLight
{
	double X = 0.0;
	double Y = 0.0;
	double Z = 0.0;
	double RadiusMeters = 10.0;
};

struct FAethervaleTownPortal
{
	FString Id;
	int32 ToZoneId = 1;
	FVector2D WireXZ = FVector2D::ZeroVector;
	/** Zone the portal stands in. */
	int32 FromZoneId = 3;
};

struct FAethervaleTownLayout
{
	TArray<FAethervaleTownCollider> Colliders;
	TArray<FAethervaleTownPart> Parts;
	TArray<FAethervaleTownBuilding> Buildings;
	TArray<FAethervaleTownLight> Lights;
	bool bHasGate = false;
	FAethervaleTownDoor Gate;
	bool bHasSquare = false;
	double SquareMinX = 0.0;
	double SquareMaxX = 0.0;
	double SquareMinZ = 0.0;
	double SquareMaxZ = 0.0;
	bool bHasForge = false;
	FVector ForgeWire = FVector::ZeroVector; // wire x, y, z

	int32 FindBuildingAt(double X, double Z) const;
};

/** Builds Kingsmarket (Zone 3) from the colliders in protocol/terrain/zone_3.json. */
struct AETHERVALECLIENT_API FAethervaleKingsmarket
{
	/** Decor outside a collider footprint is either flat on the ground or above head height. */
	static constexpr double MaxFloorHeight = 0.1;
	static constexpr double MinOverheadHeight = 2.6;
	static constexpr double CeilingThickness = 0.20;

	static FString ZoneFilePath();
	static bool ParseColliders(const FString& Json, TArray<FAethervaleTownCollider>& OutColliders);
	static bool LoadColliders(TArray<FAethervaleTownCollider>& OutColliders);
	static FAethervaleTownLayout BuildLayout(const TArray<FAethervaleTownCollider>& Colliders);

	/** Loads zone_<id>_heightmap.r16. Zone 3 falls back to flat ground at 0 m while its file is absent. */
	static bool LoadHeightmap(int32 ZoneId, aethervale::FHeightmapSampler& OutSampler);

	/** Transform for a center-pivoted 100 cm engine cube or cylinder. */
	static FTransform PartTransform(const FAethervaleTownPart& Part);
	static FLinearColor PaintColor(EAethervaleTownPaint Paint);

	/** Every usable portal standing in ZoneId; entry 0 is the zone's default portal. */
	static const TArray<FAethervaleTownPortal>& GetZonePortals(int32 ZoneId);
	/** Return portals inside the south gate (Kingsmarket spec 3.3). */
	static const TArray<FAethervaleTownPortal>& GetPortals();
	static const FAethervaleTownPortal* FindPortalNear(const FVector2D& WireXZ, double RangeMeters);
	/** The Runestone Portals in Zones 1 and 2 that lead to Kingsmarket (server #202). */
	static const TArray<FAethervaleTownPortal>& GetEntrances();
	/** An entrance standing in FromZoneId within RangeMeters (planar X/Z), or null. */
	static const FAethervaleTownPortal* FindEntranceNear(int32 FromZoneId, const FVector2D& WireXZ, double RangeMeters);
};
