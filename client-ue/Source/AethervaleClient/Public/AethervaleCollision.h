#pragma once

#include "CoreMinimal.h"
#include "AethervaleClientTypes.h"
#include "CollisionWorld.h"
#include "ZoneLinks.h"

class UWorld;

/** One scenery prop cleared for border corridors/approaches from protocol/terrain/zone_<id>.json. */
struct AETHERVALECLIENT_API FAethervaleClearedSceneryEntry
{
	FString Id;
	FString Kind;
	double WireX = 0.0;
	double WireZ = 0.0;
	double RadiusMeters = 0.0;
};

/** Data-driven scenery clearing helper (ADR-0023 §8.2, #222). */
struct AETHERVALECLIENT_API FAethervaleClearedScenery
{
	/** JSON array field name written by protocol/terrain/generate_zone_colliders.py into zone_<id>.json. */
	static constexpr const TCHAR* FieldName = TEXT("corridor_cleared_props");

	/** Parses cleared scenery entries from a zone_<id>.json string. Returns true if the JSON parsed cleanly. */
	static bool ParseFromZoneJson(const FString& Json, TArray<FAethervaleClearedSceneryEntry>& OutEntries);

	/** Loads cleared scenery entries for ZoneId from protocol/terrain/zone_<id>.json. */
	static TArray<FAethervaleClearedSceneryEntry> LoadForZone(int32 ZoneId);

	/** True when a biome scatter prop at (WireX, WireZ) matches a cleared scenery entry. */
	static bool IsPropCleared(
		const TArray<FAethervaleClearedSceneryEntry>& Cleared,
		const FString& PropKind,
		double WireX,
		double WireZ,
		double ToleranceMeters = 0.05);
};

/** UE glue for local movement prediction against prop colliders and zone border corridors (ADR-0022, ADR-0023). */
struct AETHERVALECLIENT_API FAethervaleCollision
{
	/** Absolute path of protocol/terrain next to the client project or staged launch directory. */
	static FString TerrainDir();
	/** Loads zone_<id>.json colliders. Logs and leaves the world empty on failure. */
	static bool LoadZone(int32 ZoneId, aethervale::FCollisionWorld& OutWorld);
	/** Loads protocol/terrain/zone_links.json and populates zone world origins. */
	static bool LoadZoneLinks(aethervale::FZoneLinks& OutLinks);
	/** Colliders linked to a door block only while the door is closed. */
	static void ApplyWorldObjectState(const FAethervaleWorldObjectEntry& Entry, aethervale::FCollisionWorld& World);
	/** Draws the shapes when aethervale.Collision.Debug is 1. */
	/**
	 * True when the 2D segment from (FromX, FromZ) to (ToX, ToZ) crosses a wall or building collider
	 * (city walls, gate towers, building walls). Mirrors the server line-of-sight rule for vendor,
	 * auctioneer, mailbox and NPC-talk interactions (#240).
	 */
	static bool SegmentCrossesWall(const aethervale::FCollisionWorld& Collision, double FromX, double FromZ, double ToX, double ToZ);
	/** Same test, ignoring only the colliders linked to the world object being used (#264). */
	static bool SegmentCrossesWall(const aethervale::FCollisionWorld& Collision, double FromX, double FromZ, double ToX, double ToZ, int64 IgnoreObjectId);

	static void DrawDebugShapes(const UWorld* World, const aethervale::FCollisionWorld& Collision, const aethervale::WireVec3& Near);
};
