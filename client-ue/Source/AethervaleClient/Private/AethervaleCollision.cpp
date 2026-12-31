#include "AethervaleCollision.h"

#include "AethervaleCoords.h"
#include "UI/AethervaleWorldMapLayout.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace AethervaleCollisionDetail
{
	TAutoConsoleVariable<int32> CVarCollisionDebug(
		TEXT("aethervale.Collision.Debug"),
		0,
		TEXT("Draw the prop colliders used for local movement prediction (0 = off, 1 = on)."),
		ECVF_Default);

	TAutoConsoleVariable<int32> CVarShowColliders(
		TEXT("av.ShowColliders"),
		0,
		TEXT("Draw every shared server collider of the current zone as a debug box (0 = off, 1 = on). #240"),
		ECVF_Default);

	FVector ToUnreal(double X, double Y, double Z)
	{
		const aethervale::UnrealVec3 U = aethervale::FAethervaleCoords::WireToUnrealPos({X, Y, Z});
		return FVector(U.x, U.y, U.z);
	}

	FString NormalizeSceneryKind(const FString& RawKind)
	{
		FString Clean = RawKind.ToLower().TrimStartAndEnd();
		if (Clean.StartsWith(TEXT("scenery:")))
		{
			Clean = Clean.Mid(8);
		}
		return Clean;
	}
}

bool FAethervaleClearedScenery::ParseFromZoneJson(const FString& Json, TArray<FAethervaleClearedSceneryEntry>& OutEntries)
{
	OutEntries.Reset();
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
	if (!Root->TryGetArrayField(FieldName, Arr) || !Arr)
	{
		// Field absent in older zone files: valid JSON, zero cleared props.
		return true;
	}

	// Build collider id -> JSON object lookup when "colliders" is present so string IDs in
	// "corridor_cleared_props" resolve to exact (kind, x, z, r) from the shared zone file.
	TMap<FString, TSharedPtr<FJsonObject>> CollidersById;
	const TArray<TSharedPtr<FJsonValue>>* CollidersArr = nullptr;
	if (Root->TryGetArrayField(TEXT("colliders"), CollidersArr) && CollidersArr)
	{
		CollidersById.Reserve(CollidersArr->Num());
		for (const TSharedPtr<FJsonValue>& CVal : *CollidersArr)
		{
			if (!CVal.IsValid() || CVal->Type != EJson::Object)
			{
				continue;
			}
			const TSharedPtr<FJsonObject> CObj = CVal->AsObject();
			FString CId;
			if (CObj.IsValid() && CObj->TryGetStringField(TEXT("id"), CId) && !CId.IsEmpty())
			{
				CollidersById.Add(CId, CObj);
			}
		}
	}

	OutEntries.Reserve(Arr->Num());
	for (const TSharedPtr<FJsonValue>& Val : *Arr)
	{
		if (!Val.IsValid())
		{
			continue;
		}
		if (Val->Type == EJson::String)
		{
			const FString PropId = Val->AsString();
			const TSharedPtr<FJsonObject>* Found = CollidersById.Find(PropId);
			if (!Found || !Found->IsValid())
			{
				return false;
			}
			const TSharedPtr<FJsonObject>& Obj = *Found;
			double X = 0.0;
			double Z = 0.0;
			if (!Obj->TryGetNumberField(TEXT("x"), X) || !Obj->TryGetNumberField(TEXT("z"), Z) ||
				!FMath::IsFinite(X) || !FMath::IsFinite(Z))
			{
				continue;
			}
			FAethervaleClearedSceneryEntry Entry;
			Entry.Id = PropId;
			Entry.WireX = X;
			Entry.WireZ = Z;
			FString RawKind;
			if (Obj->TryGetStringField(TEXT("kind"), RawKind) || Obj->TryGetStringField(TEXT("source"), RawKind))
			{
				Entry.Kind = AethervaleCollisionDetail::NormalizeSceneryKind(RawKind);
			}
			double R = 0.0;
			if (Obj->TryGetNumberField(TEXT("r"), R) && FMath::IsFinite(R) && R > 0.0)
			{
				Entry.RadiusMeters = R;
			}
			OutEntries.Add(MoveTemp(Entry));
		}
		else if (Val->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> Obj = Val->AsObject();
			if (!Obj.IsValid())
			{
				continue;
			}
			double X = 0.0;
			double Z = 0.0;
			if (!Obj->TryGetNumberField(TEXT("x"), X) || !Obj->TryGetNumberField(TEXT("z"), Z))
			{
				continue;
			}
			if (!FMath::IsFinite(X) || !FMath::IsFinite(Z))
			{
				continue;
			}
			FAethervaleClearedSceneryEntry Entry;
			Entry.WireX = X;
			Entry.WireZ = Z;
			Obj->TryGetStringField(TEXT("id"), Entry.Id);
			FString RawKind;
			if (Obj->TryGetStringField(TEXT("kind"), RawKind) || Obj->TryGetStringField(TEXT("source"), RawKind))
			{
				Entry.Kind = AethervaleCollisionDetail::NormalizeSceneryKind(RawKind);
			}
			double R = 0.0;
			if (Obj->TryGetNumberField(TEXT("r"), R) && FMath::IsFinite(R) && R > 0.0)
			{
				Entry.RadiusMeters = R;
			}
			OutEntries.Add(MoveTemp(Entry));
		}
		else if (Val->Type == EJson::Array)
		{
			const TArray<TSharedPtr<FJsonValue>>& Tuple = Val->AsArray();
			if (Tuple.Num() >= 3 && Tuple[0].IsValid() && Tuple[0]->Type == EJson::String)
			{
				double X = 0.0;
				double Z = 0.0;
				if (Tuple[1].IsValid() && Tuple[2].IsValid() && Tuple[1]->TryGetNumber(X) && Tuple[2]->TryGetNumber(Z) &&
					FMath::IsFinite(X) && FMath::IsFinite(Z))
				{
					FAethervaleClearedSceneryEntry Entry;
					Entry.Kind = AethervaleCollisionDetail::NormalizeSceneryKind(Tuple[0]->AsString());
					Entry.WireX = X;
					Entry.WireZ = Z;
					OutEntries.Add(MoveTemp(Entry));
				}
			}
			else if (Tuple.Num() >= 2 && Tuple[0].IsValid() && Tuple[1].IsValid())
			{
				double X = 0.0;
				double Z = 0.0;
				if (Tuple[0]->TryGetNumber(X) && Tuple[1]->TryGetNumber(Z) &&
					FMath::IsFinite(X) && FMath::IsFinite(Z))
				{
					FAethervaleClearedSceneryEntry Entry;
					Entry.WireX = X;
					Entry.WireZ = Z;
					OutEntries.Add(MoveTemp(Entry));
				}
			}
		}
	}
	return true;
}

TArray<FAethervaleClearedSceneryEntry> FAethervaleClearedScenery::LoadForZone(int32 ZoneId)
{
	TArray<FAethervaleClearedSceneryEntry> Entries;
	const FString Path = FPaths::Combine(FAethervaleCollision::TerrainDir(), FString::Printf(TEXT("zone_%d.json"), ZoneId));
	FString Json;
	if (!FFileHelper::LoadFileToString(Json, *Path))
	{
		return Entries;
	}
	ParseFromZoneJson(Json, Entries);
	return Entries;
}

bool FAethervaleClearedScenery::IsPropCleared(
	const TArray<FAethervaleClearedSceneryEntry>& Cleared,
	const FString& PropKind,
	double WireX,
	double WireZ,
	double ToleranceMeters)
{
	if (Cleared.Num() == 0)
	{
		return false;
	}
	const FString CleanPropKind = AethervaleCollisionDetail::NormalizeSceneryKind(PropKind);
	const double TolSq = ToleranceMeters * ToleranceMeters;
	for (const FAethervaleClearedSceneryEntry& Entry : Cleared)
	{
		if (!Entry.Kind.IsEmpty() && !CleanPropKind.IsEmpty() && Entry.Kind != CleanPropKind)
		{
			continue;
		}
		const double Dx = WireX - Entry.WireX;
		const double Dz = WireZ - Entry.WireZ;
		if (Dx * Dx + Dz * Dz <= TolSq)
		{
			return true;
		}
	}
	return false;
}

FString FAethervaleCollision::TerrainDir()
{
	const FString Candidates[] = {
		FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain")),
		FPaths::Combine(FPaths::ProjectDir(), TEXT("protocol/terrain")),
		FPaths::Combine(FPaths::LaunchDir(), TEXT("protocol/terrain")),
		FPaths::Combine(FPaths::LaunchDir(), TEXT("../protocol/terrain")),
	};
	for (const FString& Raw : Candidates)
	{
		const FString Full = FPaths::ConvertRelativePathToFull(Raw);
		if (IFileManager::Get().DirectoryExists(*Full))
		{
			return Full;
		}
	}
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

bool FAethervaleCollision::LoadZoneLinks(aethervale::FZoneLinks& OutLinks)
{
	const FString Dir = TerrainDir();
	const TArray<FAethervaleWorldZone> Zones = FAethervaleWorldMapData::LoadZonesFromDirectory(Dir);
	for (const FAethervaleWorldZone& Z : Zones)
	{
		if (Z.ZoneId > 0 && Z.bHasWorldOrigin)
		{
			OutLinks.SetZoneOrigin(static_cast<uint32_t>(Z.ZoneId), Z.WorldOrigin.X, Z.WorldOrigin.Y);
		}
	}
	const FString Path = FPaths::Combine(Dir, TEXT("zone_links.json"));
	std::string Error;
	if (!OutLinks.LoadFromFile(std::string(TCHAR_TO_UTF8(*Path)), &Error))
	{
		UE_LOG(LogTemp, Warning, TEXT("ZoneLinks: could not load %s: %s"), *Path, UTF8_TO_TCHAR(Error.c_str()));
		return false;
	}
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
	const bool bShowAll = CVarShowColliders.GetValueOnGameThread() != 0;
	if (!World || (CVarCollisionDebug.GetValueOnGameThread() == 0 && !bShowAll))
	{
		return;
	}
	for (const aethervale::FCollider& C : Collision.Colliders())
	{
		// Zones hold hundreds of scenery shapes; draw only nearby ones unless av.ShowColliders is on.
		if (!bShowAll && (FMath::Abs(C.x - Near.x) > 40.0 || FMath::Abs(C.z - Near.z) > 40.0))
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


namespace AethervaleCollisionDetail
{
	/**
	 * Segment vs circle / oriented box in wire space. Mirrors the server's blocks_line_of_sight 2D test:
	 * only the open interior blocks, so a segment that merely touches a face or corner stays clear.
	 */
	bool SegmentHitsCollider(const aethervale::FCollider& C, double X0, double Z0, double X1, double Z1)
	{
		const double DX = X1 - X0;
		const double DZ = Z1 - Z0;
		double TMin = 0.0;
		double TMax = 1.0;
		if (C.shape == aethervale::EColliderShape::Circle)
		{
			const double FX = X0 - C.x;
			const double FZ = Z0 - C.z;
			const double A = DX * DX + DZ * DZ;
			const double FF = FX * FX + FZ * FZ;
			if (A <= 1e-18)
			{
				return FF < C.r * C.r;
			}
			const double B = FX * DX + FZ * DZ;
			const double Cc = FF - C.r * C.r;
			const double Disc = B * B - A * Cc;
			if (Disc <= 0.0)
			{
				return false;
			}
			const double Sq = FMath::Sqrt(Disc);
			TMin = FMath::Max(TMin, (-B - Sq) / A);
			TMax = FMath::Min(TMax, (-B + Sq) / A);
			return TMin < TMax;
		}
		// Into the box's local frame (inverse yaw).
		const double Cs = FMath::Cos(C.yaw);
		const double Sn = FMath::Sin(C.yaw);
		const double RX = X0 - C.x;
		const double RZ = Z0 - C.z;
		const double P[2] = { RX * Cs - RZ * Sn, RX * Sn + RZ * Cs };
		const double D[2] = { DX * Cs - DZ * Sn, DX * Sn + DZ * Cs };
		const double H[2] = { C.half_w, C.half_d };
		for (int32 Axis = 0; Axis < 2; ++Axis)
		{
			if (FMath::Abs(D[Axis]) <= 1e-18)
			{
				if (FMath::Abs(P[Axis]) >= H[Axis])
				{
					return false;
				}
				continue;
			}
			const double T0 = (-H[Axis] - P[Axis]) / D[Axis];
			const double T1 = (H[Axis] - P[Axis]) / D[Axis];
			TMin = FMath::Max(TMin, FMath::Min(T0, T1));
			TMax = FMath::Min(TMax, FMath::Max(T0, T1));
			if (TMin >= TMax)
			{
				return false;
			}
		}
		return TMin < TMax;
	}
}

bool FAethervaleCollision::SegmentCrossesWall(const aethervale::FCollisionWorld& Collision, double FromX, double FromZ, double ToX, double ToZ)
{
	for (const aethervale::FCollider& C : Collision.Colliders())
	{
		// Only colliders the server marks blocks_los count; a missing flag reads as false.
		if (!C.active || !C.blocks_los)
		{
			continue;
		}
		if (AethervaleCollisionDetail::SegmentHitsCollider(C, FromX, FromZ, ToX, ToZ))
		{
			return true;
		}
	}
	return false;
}

bool FAethervaleCollision::SegmentCrossesWall(const aethervale::FCollisionWorld& Collision, double FromX, double FromZ, double ToX, double ToZ, int64 IgnoreObjectId)
{
	for (const aethervale::FCollider& C : Collision.Colliders())
	{
		// Only colliders the server marks blocks_los count; a missing flag reads as false.
		if (!C.active || !C.blocks_los)
		{
			continue;
		}
		if (C.has_world_object && IgnoreObjectId >= 0 && C.world_object_id == static_cast<uint64_t>(IgnoreObjectId))
		{
			continue;
		}
		if (AethervaleCollisionDetail::SegmentHitsCollider(C, FromX, FromZ, ToX, ToZ))
		{
			return true;
		}
	}
	return false;
}
