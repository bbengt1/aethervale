#pragma once

#include "CoreMinimal.h"

/**
 * One zone as placed on the World view of the M map (M19.1 item 10, ADR-0022 §8).
 * Read from protocol/terrain/zone_<id>.json: "name", "bounds", and the optional
 * world placement fields "world_origin": [x, z] and "world_rotation" (degrees).
 */
struct AETHERVALECLIENT_API FAethervaleWorldZone
{
	int32 ZoneId = 0;
	/** Data name from the zone file (e.g. "Ashenwood Hollow"). */
	FString Name;
	/** Zone-local bounds (wire X/Z meters). */
	FVector2D LocalMin = FVector2D(-100.0, -100.0);
	FVector2D LocalMax = FVector2D(100.0, 100.0);
	/** World-space position of the zone's local origin (0, 0). */
	FVector2D WorldOrigin = FVector2D::ZeroVector;
	/** Rotation of the zone's local axes in world space, degrees, counter-clockwise from +X toward +Z. */
	double WorldRotationDeg = 0.0;
	/** False when the file had no "world_origin"; such zones are auto-placed east of the placed ones. */
	bool bHasWorldOrigin = false;

	FVector2D LocalCenter() const { return (LocalMin + LocalMax) * 0.5; }
	FVector2D LocalToWorld(FVector2D LocalXZ) const;
	/** World-space axis-aligned bounds of the (possibly rotated) zone rectangle. */
	void GetWorldBounds(FVector2D& OutMin, FVector2D& OutMax) const;
};

/** A zone rectangle projected onto the World view canvas, in canvas pixels. */
struct AETHERVALECLIENT_API FAethervaleWorldZoneRect
{
	int32 ZoneId = 0;
	FString Label;
	/** Corners in order (min_x,min_z), (max_x,min_z), (max_x,max_z), (min_x,max_z), then back to the first (closed loop). */
	TArray<FVector2D> CornersPx;
	/** Axis-aligned pixel bounds of the corners. */
	FVector2D MinPx = FVector2D::ZeroVector;
	FVector2D MaxPx = FVector2D::ZeroVector;
	FVector2D CenterPx = FVector2D::ZeroVector;
	bool bIsCurrentZone = false;
};

/** One walkable road corridor between two zones, loaded from protocol/terrain/zone_links.json (ADR-0023 §8.2, #222). */
struct AETHERVALECLIENT_API FAethervaleWorldLink
{
	FString Id;
	int32 ZoneIds[2] = {0, 0};
	FVector2D StartWorldXZ = FVector2D::ZeroVector;
	FVector2D EndWorldXZ = FVector2D::ZeroVector;
	double WidthMeters = 8.0;
};

/** One corridor projected onto the World view canvas, in canvas pixels. */
struct AETHERVALECLIENT_API FAethervaleWorldLinkQuad
{
	FString Id;
	int32 ZoneIds[2] = {0, 0};
	/** Closed 5-point outline: start-left, end-left, end-right, start-right, start-left. */
	TArray<FVector2D> CornersPx;
	FVector2D StartPx = FVector2D::ZeroVector;
	FVector2D EndPx = FVector2D::ZeroVector;
	FVector2D MidpointPx = FVector2D::ZeroVector;
};

/** Result of laying out every zone on the World view. */
struct AETHERVALECLIENT_API FAethervaleWorldMapLayout
{
	TArray<FAethervaleWorldZoneRect> Zones;
	TArray<FAethervaleWorldLinkQuad> Links;
	/** Pixels per meter (uniform, so zones keep their aspect ratio). */
	double PixelsPerMeter = 1.0;
	FVector2D WorldMin = FVector2D::ZeroVector;
	FVector2D WorldMax = FVector2D::ZeroVector;
	/** Pixel offset of WorldMin. */
	FVector2D OriginPx = FVector2D::ZeroVector;

	/** World (X, Z) -> canvas pixels. North (-Z) is up, East (+X) is right, matching the Zone view. */
	FVector2D WorldToCanvas(FVector2D WorldXZ) const;

	const FAethervaleWorldZoneRect* FindZoneRect(int32 ZoneId) const;
};

/**
 * Pure layout math + zone data loading for the World view. No Slate dependency, so it is unit tested headless.
 */
struct AETHERVALECLIENT_API FAethervaleWorldMapData
{
	/** Parses one zone_<id>.json document. FallbackZoneId is used when "zone_id" is missing. */
	static bool ParseZoneJson(const FString& Json, int32 FallbackZoneId, FAethervaleWorldZone& OutZone);

	/** True for "zone_<digits>.json" (not zone_<id>_heightmap.json / _tiles.json); returns the id. */
	static bool ParseZoneFileName(const FString& FileName, int32& OutZoneId);

	/** Loads every protocol/terrain/zone_<id>.json under TerrainDir, sorted by zone id, with unplaced zones auto-placed. */
	static TArray<FAethervaleWorldZone> LoadZonesFromDirectory(const FString& TerrainDir);

	/** protocol/terrain next to the project (../protocol/terrain relative to client-ue/), or empty if not found. */
	static FString FindTerrainDirectory();

	/** Loads the repository zone data (cached after the first successful load). */
	static const TArray<FAethervaleWorldZone>& GetZones();

	/** Parses protocol/terrain/zone_links.json via AethervaleCore::FZoneLinks (rejects unknown versions). */
	static bool ParseLinksJson(const FString& Json, TArray<FAethervaleWorldLink>& OutLinks);

	/** Loads protocol/terrain/zone_links.json under TerrainDir. */
	static TArray<FAethervaleWorldLink> LoadLinksFromDirectory(const FString& TerrainDir);

	/** Loads the repository corridor link data (cached after the first successful load). */
	static const TArray<FAethervaleWorldLink>& GetLinks();

	/** Places zones lacking "world_origin" in a row east of the placed zones (sorted by id), so new zones still show. */
	static void AutoPlaceMissingZones(TArray<FAethervaleWorldZone>& Zones);

	/** Fits all zones (and optional corridor links) into CanvasSizePx with PaddingPx on each side, uniform scale, centered. */
	static FAethervaleWorldMapLayout BuildLayout(
		const TArray<FAethervaleWorldZone>& Zones,
		int32 CurrentZoneId,
		FVector2D CanvasSizePx,
		double PaddingPx = 28.0,
		const TArray<FAethervaleWorldLink>* InLinks = nullptr);

	/** Player marker on the World view: the player's zone-local position mapped into CurrentZoneId's world placement. */
	static bool ComputePlayerMarker(
		const TArray<FAethervaleWorldZone>& Zones,
		const FAethervaleWorldMapLayout& Layout,
		int32 CurrentZoneId,
		FVector2D PlayerLocalXZ,
		FVector2D& OutPx);

	/** World-view arrow yaw (Unreal degrees) including CurrentZoneId's world_rotation (N31, #222). */
	static float ComputePlayerMarkerYawDeg(
		const TArray<FAethervaleWorldZone>& Zones,
		int32 CurrentZoneId,
		float LocalUnrealYawDeg);
};
