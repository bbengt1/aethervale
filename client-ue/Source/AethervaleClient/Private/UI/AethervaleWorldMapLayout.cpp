#include "UI/AethervaleWorldMapLayout.h"

#include "UI/AethervaleMinimap.h"
#include "ZoneLinks.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	constexpr double AutoPlaceGapMeters = 40.0;

	FVector2D RotateXZ(FVector2D V, double Degrees)
	{
		if (FMath::IsNearlyZero(Degrees))
		{
			return V;
		}
		const double Rad = FMath::DegreesToRadians(Degrees);
		const double C = FMath::Cos(Rad);
		const double S = FMath::Sin(Rad);
		return FVector2D(V.X * C - V.Y * S, V.X * S + V.Y * C);
	}

	bool ReadNumber(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, double& Out)
	{
		return Obj.IsValid() && Obj->TryGetNumberField(Field, Out);
	}
}

FVector2D FAethervaleWorldZone::LocalToWorld(FVector2D LocalXZ) const
{
	return WorldOrigin + RotateXZ(LocalXZ, WorldRotationDeg);
}

void FAethervaleWorldZone::GetWorldBounds(FVector2D& OutMin, FVector2D& OutMax) const
{
	const FVector2D Corners[4] = {
		FVector2D(LocalMin.X, LocalMin.Y),
		FVector2D(LocalMax.X, LocalMin.Y),
		FVector2D(LocalMax.X, LocalMax.Y),
		FVector2D(LocalMin.X, LocalMax.Y),
	};
	OutMin = FVector2D(TNumericLimits<double>::Max(), TNumericLimits<double>::Max());
	OutMax = FVector2D(-TNumericLimits<double>::Max(), -TNumericLimits<double>::Max());
	for (const FVector2D& Corner : Corners)
	{
		const FVector2D W = LocalToWorld(Corner);
		OutMin.X = FMath::Min(OutMin.X, W.X);
		OutMin.Y = FMath::Min(OutMin.Y, W.Y);
		OutMax.X = FMath::Max(OutMax.X, W.X);
		OutMax.Y = FMath::Max(OutMax.Y, W.Y);
	}
}

FVector2D FAethervaleWorldMapLayout::WorldToCanvas(FVector2D WorldXZ) const
{
	return OriginPx + (WorldXZ - WorldMin) * PixelsPerMeter;
}

const FAethervaleWorldZoneRect* FAethervaleWorldMapLayout::FindZoneRect(int32 ZoneId) const
{
	return Zones.FindByPredicate([ZoneId](const FAethervaleWorldZoneRect& R) { return R.ZoneId == ZoneId; });
}

bool FAethervaleWorldMapData::ParseZoneFileName(const FString& FileName, int32& OutZoneId)
{
	const FString Lower = FileName.ToLower();
	if (!Lower.StartsWith(TEXT("zone_")) || !Lower.EndsWith(TEXT(".json")))
	{
		return false;
	}
	const FString Digits = Lower.Mid(5, Lower.Len() - 5 - 5);
	if (Digits.IsEmpty())
	{
		return false;
	}
	for (const TCHAR Ch : Digits)
	{
		if (!FChar::IsDigit(Ch))
		{
			return false;
		}
	}
	OutZoneId = FCString::Atoi(*Digits);
	return OutZoneId > 0;
}

bool FAethervaleWorldMapData::ParseZoneJson(const FString& Json, int32 FallbackZoneId, FAethervaleWorldZone& OutZone)
{
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return false;
	}

	FAethervaleWorldZone Zone;
	double ZoneIdNum = 0.0;
	Zone.ZoneId = ReadNumber(Root, TEXT("zone_id"), ZoneIdNum) ? static_cast<int32>(ZoneIdNum) : FallbackZoneId;
	if (Zone.ZoneId <= 0)
	{
		return false;
	}

	if (!Root->TryGetStringField(TEXT("name"), Zone.Name) || Zone.Name.IsEmpty())
	{
		Zone.Name = FString::Printf(TEXT("Zone %d"), Zone.ZoneId);
	}
	// Labels match the zone names used across the client UI (Zone 1 = "Aethervale Meadow", now also the
	// data name after #199). Unknown ids keep their data name, so new zones label themselves.
	if (Zone.ZoneId == 1 || Zone.ZoneId == 2)
	{
		Zone.Name = FAethervaleMapProjection::GetZoneDisplayName(Zone.ZoneId);
	}

	const TSharedPtr<FJsonObject>* Bounds = nullptr;
	if (Root->TryGetObjectField(TEXT("bounds"), Bounds) && Bounds && Bounds->IsValid())
	{
		double V = 0.0;
		if (ReadNumber(*Bounds, TEXT("min_x"), V)) { Zone.LocalMin.X = V; }
		if (ReadNumber(*Bounds, TEXT("min_z"), V)) { Zone.LocalMin.Y = V; }
		if (ReadNumber(*Bounds, TEXT("max_x"), V)) { Zone.LocalMax.X = V; }
		if (ReadNumber(*Bounds, TEXT("max_z"), V)) { Zone.LocalMax.Y = V; }
	}
	if (Zone.LocalMax.X <= Zone.LocalMin.X || Zone.LocalMax.Y <= Zone.LocalMin.Y)
	{
		return false;
	}

	// Optional world placement (ADR-0022 §8): "world_origin": [x, z] or {"x": .., "z": ..}.
	const TArray<TSharedPtr<FJsonValue>>* OriginArray = nullptr;
	const TSharedPtr<FJsonObject>* OriginObject = nullptr;
	if (Root->TryGetArrayField(TEXT("world_origin"), OriginArray) && OriginArray && OriginArray->Num() >= 2)
	{
		double X = 0.0;
		double Z = 0.0;
		if ((*OriginArray)[0].IsValid() && (*OriginArray)[1].IsValid()
			&& (*OriginArray)[0]->TryGetNumber(X) && (*OriginArray)[1]->TryGetNumber(Z))
		{
			Zone.WorldOrigin = FVector2D(X, Z);
			Zone.bHasWorldOrigin = true;
		}
	}
	else if (Root->TryGetObjectField(TEXT("world_origin"), OriginObject) && OriginObject && OriginObject->IsValid())
	{
		double X = 0.0;
		double Z = 0.0;
		if (ReadNumber(*OriginObject, TEXT("x"), X) && ReadNumber(*OriginObject, TEXT("z"), Z))
		{
			Zone.WorldOrigin = FVector2D(X, Z);
			Zone.bHasWorldOrigin = true;
		}
	}

	double Rotation = 0.0;
	if (ReadNumber(Root, TEXT("world_rotation"), Rotation))
	{
		Zone.WorldRotationDeg = Rotation;
	}

	OutZone = Zone;
	return true;
}

void FAethervaleWorldMapData::AutoPlaceMissingZones(TArray<FAethervaleWorldZone>& Zones)
{
	Zones.Sort([](const FAethervaleWorldZone& A, const FAethervaleWorldZone& B) { return A.ZoneId < B.ZoneId; });

	bool bAnyPlaced = false;
	double EastEdge = 0.0;
	double CenterZ = 0.0;
	int32 PlacedCount = 0;
	for (const FAethervaleWorldZone& Zone : Zones)
	{
		if (!Zone.bHasWorldOrigin)
		{
			continue;
		}
		FVector2D Min, Max;
		Zone.GetWorldBounds(Min, Max);
		EastEdge = bAnyPlaced ? FMath::Max(EastEdge, Max.X) : Max.X;
		CenterZ += (Min.Y + Max.Y) * 0.5;
		++PlacedCount;
		bAnyPlaced = true;
	}
	if (PlacedCount > 0)
	{
		CenterZ /= static_cast<double>(PlacedCount);
	}

	double Cursor = bAnyPlaced ? EastEdge + AutoPlaceGapMeters : 0.0;
	bool bFirstUnplaced = true;
	for (FAethervaleWorldZone& Zone : Zones)
	{
		if (Zone.bHasWorldOrigin)
		{
			continue;
		}
		const FVector2D Center = Zone.LocalCenter();
		const double HalfW = (Zone.LocalMax.X - Zone.LocalMin.X) * 0.5;
		const double WestEdge = (bFirstUnplaced && !bAnyPlaced) ? 0.0 : Cursor;
		// Put the zone's local center so its west edge lands on WestEdge, vertically centered on the placed zones.
		Zone.WorldOrigin = FVector2D(WestEdge + HalfW - Center.X, CenterZ - Center.Y);
		Zone.WorldRotationDeg = 0.0;
		Cursor = WestEdge + HalfW * 2.0 + AutoPlaceGapMeters;
		bFirstUnplaced = false;
	}
}

TArray<FAethervaleWorldZone> FAethervaleWorldMapData::LoadZonesFromDirectory(const FString& TerrainDir)
{
	TArray<FAethervaleWorldZone> Zones;
	if (TerrainDir.IsEmpty() || !IFileManager::Get().DirectoryExists(*TerrainDir))
	{
		return Zones;
	}

	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *FPaths::Combine(TerrainDir, TEXT("zone_*.json")), true, false);
	for (const FString& File : Files)
	{
		int32 FileZoneId = 0;
		if (!ParseZoneFileName(File, FileZoneId))
		{
			continue;
		}
		FString Json;
		if (!FFileHelper::LoadFileToString(Json, *FPaths::Combine(TerrainDir, File)))
		{
			continue;
		}
		FAethervaleWorldZone Zone;
		if (ParseZoneJson(Json, FileZoneId, Zone))
		{
			Zones.Add(Zone);
		}
	}
	AutoPlaceMissingZones(Zones);
	return Zones;
}

FString FAethervaleWorldMapData::FindTerrainDirectory()
{
	const TArray<FString> Candidates = {
		FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain")),
		FPaths::Combine(FPaths::ProjectDir(), TEXT("protocol/terrain")),
		FPaths::Combine(FPaths::LaunchDir(), TEXT("protocol/terrain")),
		FPaths::Combine(FPaths::LaunchDir(), TEXT("../protocol/terrain")),
	};
	for (const FString& Candidate : Candidates)
	{
		const FString Full = FPaths::ConvertRelativePathToFull(Candidate);
		if (IFileManager::Get().DirectoryExists(*Full))
		{
			return Full;
		}
	}
	return FString();
}

const TArray<FAethervaleWorldZone>& FAethervaleWorldMapData::GetZones()
{
	static TArray<FAethervaleWorldZone> Cached;
	static bool bLoaded = false;
	if (!bLoaded)
	{
		Cached = LoadZonesFromDirectory(FindTerrainDirectory());
		bLoaded = Cached.Num() > 0;
	}
	return Cached;
}

bool FAethervaleWorldMapData::ParseLinksJson(const FString& Json, TArray<FAethervaleWorldLink>& OutLinks)
{
	OutLinks.Reset();
	aethervale::FZoneLinks Parsed;
	const FTCHARToUTF8 JsonUtf8(*Json);
	if (!Parsed.ParseJson(std::string(JsonUtf8.Get(), JsonUtf8.Length())))
	{
		return false;
	}
	OutLinks.Reserve(static_cast<int32>(Parsed.Links().size()));
	for (const aethervale::FZoneLink& L : Parsed.Links())
	{
		FAethervaleWorldLink Out;
		Out.Id = UTF8_TO_TCHAR(L.id.c_str());
		Out.ZoneIds[0] = static_cast<int32>(L.zone_ids[0]);
		Out.ZoneIds[1] = static_cast<int32>(L.zone_ids[1]);
		Out.StartWorldXZ = FVector2D(L.start_x, L.start_z);
		Out.EndWorldXZ = FVector2D(L.end_x, L.end_z);
		Out.WidthMeters = L.width;
		OutLinks.Add(MoveTemp(Out));
	}
	return true;
}

TArray<FAethervaleWorldLink> FAethervaleWorldMapData::LoadLinksFromDirectory(const FString& TerrainDir)
{
	TArray<FAethervaleWorldLink> Links;
	if (TerrainDir.IsEmpty() || !IFileManager::Get().DirectoryExists(*TerrainDir))
	{
		return Links;
	}
	FString Json;
	if (!FFileHelper::LoadFileToString(Json, *FPaths::Combine(TerrainDir, TEXT("zone_links.json"))))
	{
		return Links;
	}
	ParseLinksJson(Json, Links);
	return Links;
}

const TArray<FAethervaleWorldLink>& FAethervaleWorldMapData::GetLinks()
{
	static TArray<FAethervaleWorldLink> Cached;
	static bool bLoaded = false;
	if (!bLoaded)
	{
		Cached = LoadLinksFromDirectory(FindTerrainDirectory());
		bLoaded = Cached.Num() > 0;
	}
	return Cached;
}

FAethervaleWorldMapLayout FAethervaleWorldMapData::BuildLayout(
	const TArray<FAethervaleWorldZone>& Zones,
	int32 CurrentZoneId,
	FVector2D CanvasSizePx,
	double PaddingPx,
	const TArray<FAethervaleWorldLink>* InLinks)
{
	FAethervaleWorldMapLayout Layout;
	if (Zones.Num() == 0 || CanvasSizePx.X <= 0.0 || CanvasSizePx.Y <= 0.0)
	{
		return Layout;
	}

	FVector2D WorldMin(TNumericLimits<double>::Max(), TNumericLimits<double>::Max());
	FVector2D WorldMax(-TNumericLimits<double>::Max(), -TNumericLimits<double>::Max());
	for (const FAethervaleWorldZone& Zone : Zones)
	{
		FVector2D Min, Max;
		Zone.GetWorldBounds(Min, Max);
		WorldMin.X = FMath::Min(WorldMin.X, Min.X);
		WorldMin.Y = FMath::Min(WorldMin.Y, Min.Y);
		WorldMax.X = FMath::Max(WorldMax.X, Max.X);
		WorldMax.Y = FMath::Max(WorldMax.Y, Max.Y);
	}

	const double Pad = FMath::Clamp(PaddingPx, 0.0, FMath::Min(CanvasSizePx.X, CanvasSizePx.Y) * 0.4);
	const double AvailX = FMath::Max(1.0, CanvasSizePx.X - 2.0 * Pad);
	const double AvailY = FMath::Max(1.0, CanvasSizePx.Y - 2.0 * Pad);
	const double SpanX = FMath::Max(1.0, WorldMax.X - WorldMin.X);
	const double SpanY = FMath::Max(1.0, WorldMax.Y - WorldMin.Y);
	const double Scale = FMath::Min(AvailX / SpanX, AvailY / SpanY);

	Layout.PixelsPerMeter = Scale;
	Layout.WorldMin = WorldMin;
	Layout.WorldMax = WorldMax;
	Layout.OriginPx = FVector2D(
		(CanvasSizePx.X - SpanX * Scale) * 0.5,
		(CanvasSizePx.Y - SpanY * Scale) * 0.5);

	for (const FAethervaleWorldZone& Zone : Zones)
	{
		FAethervaleWorldZoneRect Rect;
		Rect.CornersPx.Reserve(5);
		Rect.ZoneId = Zone.ZoneId;
		Rect.Label = Zone.Name;
		Rect.bIsCurrentZone = (Zone.ZoneId == CurrentZoneId);

		const FVector2D LocalCorners[4] = {
			FVector2D(Zone.LocalMin.X, Zone.LocalMin.Y),
			FVector2D(Zone.LocalMax.X, Zone.LocalMin.Y),
			FVector2D(Zone.LocalMax.X, Zone.LocalMax.Y),
			FVector2D(Zone.LocalMin.X, Zone.LocalMax.Y),
		};
		Rect.MinPx = FVector2D(TNumericLimits<double>::Max(), TNumericLimits<double>::Max());
		Rect.MaxPx = FVector2D(-TNumericLimits<double>::Max(), -TNumericLimits<double>::Max());
		for (const FVector2D& Local : LocalCorners)
		{
			const FVector2D Px = Layout.WorldToCanvas(Zone.LocalToWorld(Local));
			Rect.CornersPx.Add(Px);
			Rect.MinPx.X = FMath::Min(Rect.MinPx.X, Px.X);
			Rect.MinPx.Y = FMath::Min(Rect.MinPx.Y, Px.Y);
			Rect.MaxPx.X = FMath::Max(Rect.MaxPx.X, Px.X);
			Rect.MaxPx.Y = FMath::Max(Rect.MaxPx.Y, Px.Y);
		}
		// Copy first: adding an element of the same array is invalid if Add reallocates (TArray asserts on it).
		const FVector2D FirstCorner = Rect.CornersPx[0];
		Rect.CornersPx.Add(FirstCorner);
		Rect.CenterPx = Layout.WorldToCanvas(Zone.LocalToWorld(Zone.LocalCenter()));
		Layout.Zones.Add(Rect);
	}

	if (InLinks && InLinks->Num() > 0)
	{
		Layout.Links.Reserve(InLinks->Num());
		for (const FAethervaleWorldLink& Link : *InLinks)
		{
			const FVector2D Delta = Link.EndWorldXZ - Link.StartWorldXZ;
			const double Len = Delta.Size();
			if (Len <= KINDA_SMALL_NUMBER)
			{
				continue;
			}
			const FVector2D Dir = Delta / Len;
			const FVector2D Perp(-Dir.Y, Dir.X);
			const double HalfW = Link.WidthMeters * 0.5;

			FAethervaleWorldLinkQuad Quad;
			Quad.Id = Link.Id;
			Quad.ZoneIds[0] = Link.ZoneIds[0];
			Quad.ZoneIds[1] = Link.ZoneIds[1];
			Quad.StartPx = Layout.WorldToCanvas(Link.StartWorldXZ);
			Quad.EndPx = Layout.WorldToCanvas(Link.EndWorldXZ);
			Quad.MidpointPx = Layout.WorldToCanvas((Link.StartWorldXZ + Link.EndWorldXZ) * 0.5);
			Quad.CornersPx.Reserve(5);
			Quad.CornersPx.Add(Layout.WorldToCanvas(Link.StartWorldXZ + Perp * HalfW));
			Quad.CornersPx.Add(Layout.WorldToCanvas(Link.EndWorldXZ + Perp * HalfW));
			Quad.CornersPx.Add(Layout.WorldToCanvas(Link.EndWorldXZ - Perp * HalfW));
			Quad.CornersPx.Add(Layout.WorldToCanvas(Link.StartWorldXZ - Perp * HalfW));
			const FVector2D FirstCorner = Quad.CornersPx[0];
			Quad.CornersPx.Add(FirstCorner);
			Layout.Links.Add(MoveTemp(Quad));
		}
	}
	return Layout;
}

bool FAethervaleWorldMapData::ComputePlayerMarker(
	const TArray<FAethervaleWorldZone>& Zones,
	const FAethervaleWorldMapLayout& Layout,
	int32 CurrentZoneId,
	FVector2D PlayerLocalXZ,
	FVector2D& OutPx)
{
	const FAethervaleWorldZone* Zone = Zones.FindByPredicate(
		[CurrentZoneId](const FAethervaleWorldZone& Z) { return Z.ZoneId == CurrentZoneId; });
	if (!Zone || Layout.Zones.Num() == 0)
	{
		return false;
	}
	OutPx = Layout.WorldToCanvas(Zone->LocalToWorld(PlayerLocalXZ));
	return true;
}


float FAethervaleWorldMapData::ComputePlayerMarkerYawDeg(
	const TArray<FAethervaleWorldZone>& Zones,
	int32 CurrentZoneId,
	float LocalUnrealYawDeg)
{
	const FAethervaleWorldZone* Zone = Zones.FindByPredicate(
		[CurrentZoneId](const FAethervaleWorldZone& Z) { return Z.ZoneId == CurrentZoneId; });
	if (!Zone)
	{
		return LocalUnrealYawDeg;
	}
	return LocalUnrealYawDeg + static_cast<float>(Zone->WorldRotationDeg);
}
