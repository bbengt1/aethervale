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
	static void DrawDebugShapes(const UWorld* World, const aethervale::FCollisionWorld& Collision, const aethervale::WireVec3& Near);
};
