#pragma once

#include "CoreMinimal.h"
#include "AethervaleClientTypes.h"
#include "CollisionWorld.h"

class UWorld;

/** UE glue for local movement prediction against prop colliders (ADR-0022). */
struct AETHERVALECLIENT_API FAethervaleCollision
{
	/** Absolute path of protocol/terrain next to the client project. */
	static FString TerrainDir();
	/** Loads zone_<id>.json colliders. Logs and leaves the world empty on failure. */
	static bool LoadZone(int32 ZoneId, aethervale::FCollisionWorld& OutWorld);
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
