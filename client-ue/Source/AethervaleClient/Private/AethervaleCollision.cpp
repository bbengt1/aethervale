#include "AethervaleCollision.h"

#include "AethervaleCoords.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Misc/Paths.h"

namespace AethervaleCollisionDetail
{
	TAutoConsoleVariable<int32> CVarCollisionDebug(
		TEXT("aethervale.Collision.Debug"),
		0,
		TEXT("Draw the prop colliders used for local movement prediction (0 = off, 1 = on)."),
		ECVF_Default);

	FVector ToUnreal(double X, double Y, double Z)
	{
		const aethervale::UnrealVec3 U = aethervale::FAethervaleCoords::WireToUnrealPos({X, Y, Z});
		return FVector(U.x, U.y, U.z);
	}
}

FString FAethervaleCollision::TerrainDir()
{
	return FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain")));
}

bool FAethervaleCollision::LoadZone(int32 ZoneId, aethervale::FCollisionWorld& OutWorld)
{
	const FString Path = FPaths::Combine(TerrainDir(), FString::Printf(TEXT("zone_%d.json"), ZoneId));
	std::string Error;
	if (!OutWorld.LoadFromZoneFile(std::string(TCHAR_TO_UTF8(*Path)), &Error))
	{
		UE_LOG(LogTemp, Warning, TEXT("Collision: could not load %s: %s"), *Path, UTF8_TO_TCHAR(Error.c_str()));
		return false;
	}
	UE_LOG(LogTemp, Log, TEXT("Collision: %d colliders for zone %d"), static_cast<int32>(OutWorld.Colliders().size()), ZoneId);
	return true;
}

void FAethervaleCollision::ApplyWorldObjectState(const FAethervaleWorldObjectEntry& Entry, aethervale::FCollisionWorld& World)
{
	if (Entry.Kind == TEXT("door"))
	{
		World.SetObjectActive(static_cast<uint64>(Entry.ObjectId), Entry.State == TEXT("closed"));
	}
}

void FAethervaleCollision::DrawDebugShapes(const UWorld* World, const aethervale::FCollisionWorld& Collision, const aethervale::WireVec3& Near)
{
	using namespace AethervaleCollisionDetail;
	if (!World || CVarCollisionDebug.GetValueOnGameThread() == 0)
	{
		return;
	}
	for (const aethervale::FCollider& C : Collision.Colliders())
	{
		// Zones hold hundreds of scenery shapes; draw only nearby ones.
		if (FMath::Abs(C.x - Near.x) > 40.0 || FMath::Abs(C.z - Near.z) > 40.0)
		{
			continue;
		}
		const FColor Color = C.active ? FColor::Green : FColor(128, 128, 128);
		const double MidY = 0.5 * (C.y_min + C.y_max);
		const double HalfH = 50.0 * (C.y_max - C.y_min);
		if (C.shape == aethervale::EColliderShape::Circle)
		{
			DrawDebugCylinder(World, ToUnreal(C.x, C.y_min, C.z), ToUnreal(C.x, C.y_max, C.z),
				static_cast<float>(C.r * 100.0), 16, Color, false, -1.0f, 0, 2.0f);
		}
		else
		{
			// Wire local Z is Unreal local X, wire local X is Unreal local Y.
			const FQuat Rot = FRotator(0.0, aethervale::FAethervaleCoords::WireYawToUnrealDeg(C.yaw), 0.0).Quaternion();
			DrawDebugBox(World, ToUnreal(C.x, MidY, C.z), FVector(C.half_d * 100.0, C.half_w * 100.0, HalfH),
				Rot, Color, false, -1.0f, 0, 2.0f);
		}
	}
}
