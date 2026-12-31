#include "AethervaleTerrainActor.h"
#include "AethervaleCollision.h"
#include "ZoneLinks.h"
#include "AethervaleFabAssetRegistry.h"
#include "AethervaleKingsmarket.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "ProceduralMeshComponent.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if WITH_EDITOR
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionVertexColor.h"
#endif

#include "AethervaleCoords.h"
#include "HeightmapSampler.h"
#include "TileManifest.h"

namespace
{
	double DistancePointToSegment2D(double Px, double Pz, double Ax, double Az, double Bx, double Bz)
	{
		const double Abx = Bx - Ax;
		const double Abz = Bz - Az;
		const double LenSq = Abx * Abx + Abz * Abz;
		if (LenSq <= 1e-9)
		{
			return FMath::Sqrt((Px - Ax) * (Px - Ax) + (Pz - Az) * (Pz - Az));
		}
		const double T = FMath::Clamp(((Px - Ax) * Abx + (Pz - Az) * Abz) / LenSq, 0.0, 1.0);
		const double Cx = Ax + T * Abx;
		const double Cz = Az + T * Abz;
		return FMath::Sqrt((Px - Cx) * (Px - Cx) + (Pz - Cz) * (Pz - Cz));
	}

	double SmoothStep01(double Edge0, double Edge1, double X)
	{
		if (FMath::IsNearlyEqual(Edge0, Edge1))
		{
			return (X >= Edge1) ? 1.0 : 0.0;
		}
		const double T = FMath::Clamp((X - Edge0) / (Edge1 - Edge0), 0.0, 1.0);
		return T * T * (3.0 - 2.0 * T);
	}

	/// Deterministic continuous micro-variation in [-1, 1] for natural grass/dirt/rock color breakup.
	double TerrainMicroNoise(double WireX, double WireZ)
	{
		const double N1 = FMath::Sin(WireX * 0.27 + WireZ * 0.19) * FMath::Cos(WireZ * 0.31 - WireX * 0.13);
		const double N2 = FMath::Sin(WireX * 0.73 - WireZ * 0.61) * 0.5;
		const double N3 = FMath::Cos(WireX * 1.37 + WireZ * 1.11) * 0.25;
		return FMath::Clamp((N1 + N2 + N3) / 1.75, -1.0, 1.0);
	}

	TArray<FAethervaleTerrainPath> BuildFallbackZone1Paths()
	{
		TArray<FAethervaleTerrainPath> Paths;

		{
			FAethervaleTerrainPath P;
			P.Name = TEXT("camp_to_wolves_ne");
			P.WidthMeters = 3.4;
			P.PointsWireXZ = {FVector2D(0.0, 0.0), FVector2D(10.0, -10.0), FVector2D(20.0, -20.0), FVector2D(32.0, -30.0)};
			Paths.Add(MoveTemp(P));
		}
		{
			FAethervaleTerrainPath P;
			P.Name = TEXT("camp_to_wolves_nw");
			P.WidthMeters = 3.2;
			P.PointsWireXZ = {FVector2D(0.0, 0.0), FVector2D(-12.0, -9.0), FVector2D(-22.0, -18.0)};
			Paths.Add(MoveTemp(P));
		}
		{
			FAethervaleTerrainPath P;
			P.Name = TEXT("camp_to_pond_and_boars");
			P.WidthMeters = 3.0;
			P.PointsWireXZ = {FVector2D(0.0, 0.0), FVector2D(-10.0, 5.0), FVector2D(-16.0, 14.0), FVector2D(-28.0, 22.0)};
			Paths.Add(MoveTemp(P));
		}
		{
			FAethervaleTerrainPath P;
			P.Name = TEXT("camp_to_south_glade");
			P.WidthMeters = 3.0;
			P.PointsWireXZ = {FVector2D(0.0, 0.0), FVector2D(8.0, 12.0), FVector2D(15.0, 24.0)};
			Paths.Add(MoveTemp(P));
		}

		return Paths;
	}

	TArray<FAethervaleTerrainPath> BuildFallbackZone2Paths()
	{
		TArray<FAethervaleTerrainPath> Paths;
		{
			FAethervaleTerrainPath P;
			P.Name = TEXT("sanctuary_to_northern_ruins");
			P.WidthMeters = 3.6;
			P.PointsWireXZ = {FVector2D(0.0, 0.0), FVector2D(0.0, -20.0), FVector2D(0.0, -40.0), FVector2D(0.0, -58.0)};
			Paths.Add(MoveTemp(P));
		}
		{
			FAethervaleTerrainPath P;
			P.Name = TEXT("sanctuary_to_east_stalkers");
			P.WidthMeters = 3.2;
			P.PointsWireXZ = {FVector2D(0.0, 0.0), FVector2D(14.0, -10.0), FVector2D(24.0, -18.0), FVector2D(36.0, -32.0)};
			Paths.Add(MoveTemp(P));
		}
		{
			FAethervaleTerrainPath P;
			P.Name = TEXT("sanctuary_to_west_golems");
			P.WidthMeters = 3.0;
			P.PointsWireXZ = {FVector2D(0.0, 0.0), FVector2D(-14.0, 12.0), FVector2D(-24.0, 18.0), FVector2D(-34.0, 24.0)};
			Paths.Add(MoveTemp(P));
		}
		{
			FAethervaleTerrainPath P;
			P.Name = TEXT("sanctuary_to_south_glade");
			P.WidthMeters = 3.0;
			P.PointsWireXZ = {FVector2D(0.0, 0.0), FVector2D(10.0, 14.0), FVector2D(18.0, 26.0)};
			Paths.Add(MoveTemp(P));
		}
		return Paths;
	}
}

const TCHAR* AAethervaleTerrainActor::AuthoredTerrainMaterialPath = TEXT("/Game/Materials/M_Zone1_Terrain.M_Zone1_Terrain");
const TCHAR* AAethervaleTerrainActor::TerrainTextureBasePath = TEXT("/Game/Environment/Terrain/Textures");

AAethervaleTerrainActor::AAethervaleTerrainActor()
{
	PrimaryActorTick.bCanEverTick = false;

	TerrainMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("TerrainMesh"));
	SetRootComponent(TerrainMesh);
	TerrainMesh->SetCastShadow(true);
}

void AAethervaleTerrainActor::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	if (!bTerrainBuilt)
	{
		BuildTerrainMesh();
	}
}

void AAethervaleTerrainActor::BeginPlay()
{
	Super::BeginPlay();
	if (!bTerrainBuilt)
	{
		BuildTerrainMesh();
	}
}

TArray<FAethervaleTerrainPath> AAethervaleTerrainActor::LoadZone1Paths(double* OutWaterLevelMeters)
{
	return LoadZonePaths(1, OutWaterLevelMeters);
}

TArray<FAethervaleTerrainPath> AAethervaleTerrainActor::LoadZonePaths(int32 ZoneId, double* OutWaterLevelMeters)
{
	const int32 ClampedZone = FAethervaleZones::Resolve(ZoneId);
	const double DefaultWater = (ClampedZone >= 2) ? -0.60 : -0.35;
	if (OutWaterLevelMeters)
	{
		*OutWaterLevelMeters = DefaultWater;
	}

	const FString JsonName = (ClampedZone == FAethervaleZones::Kingsmarket) ? TEXT("../protocol/terrain/zone_3.json") : (ClampedZone == 2) ? TEXT("../protocol/terrain/zone_2.json") : TEXT("../protocol/terrain/zone_1_heightmap.json");
	const FString RelativeJson = FPaths::Combine(FPaths::ProjectDir(), JsonName);
	const FString FullJson = FPaths::ConvertRelativePathToFull(RelativeJson);

	FString RawJson;
	if (!FFileHelper::LoadFileToString(RawJson, *FullJson))
	{
		return (ClampedZone == FAethervaleZones::Kingsmarket) ? TArray<FAethervaleTerrainPath>() : ((ClampedZone == FAethervaleZones::Kingsmarket) ? TArray<FAethervaleTerrainPath>() : ((ClampedZone == FAethervaleZones::Kingsmarket) ? TArray<FAethervaleTerrainPath>() : ((ClampedZone == 2) ? BuildFallbackZone2Paths() : BuildFallbackZone1Paths())));
	}

	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(RawJson);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return (ClampedZone == 2) ? BuildFallbackZone2Paths() : BuildFallbackZone1Paths();
	}

	double ParsedWater = DefaultWater;
	if (Root->TryGetNumberField(TEXT("water_level"), ParsedWater) && OutWaterLevelMeters)
	{
		*OutWaterLevelMeters = ParsedWater;
	}

	const TArray<TSharedPtr<FJsonValue>>* PathsArray = nullptr;
	if (!Root->TryGetArrayField(TEXT("paths"), PathsArray) || !PathsArray || PathsArray->Num() == 0)
	{
		return (ClampedZone == FAethervaleZones::Kingsmarket) ? TArray<FAethervaleTerrainPath>() : BuildFallbackZone1Paths();
	}

	TArray<FAethervaleTerrainPath> Result;
	Result.Reserve(PathsArray->Num());
	for (const TSharedPtr<FJsonValue>& EntryVal : *PathsArray)
	{
		const TSharedPtr<FJsonObject>* EntryObj = nullptr;
		if (!EntryVal.IsValid() || !EntryVal->TryGetObject(EntryObj) || !EntryObj || !EntryObj->IsValid())
		{
			continue;
		}

		FAethervaleTerrainPath Path;
		(*EntryObj)->TryGetStringField(TEXT("name"), Path.Name);
		(*EntryObj)->TryGetNumberField(TEXT("width"), Path.WidthMeters);

		const TArray<TSharedPtr<FJsonValue>>* PtsArray = nullptr;
		if ((*EntryObj)->TryGetArrayField(TEXT("points"), PtsArray) && PtsArray)
		{
			for (const TSharedPtr<FJsonValue>& PtVal : *PtsArray)
			{
				const TArray<TSharedPtr<FJsonValue>>* Pair = nullptr;
				if (PtVal.IsValid() && PtVal->TryGetArray(Pair) && Pair && Pair->Num() >= 2)
				{
					double Px = 0.0;
					double Pz = 0.0;
					if ((*Pair)[0]->TryGetNumber(Px) && (*Pair)[1]->TryGetNumber(Pz))
					{
						Path.PointsWireXZ.Add(FVector2D(Px, Pz));
					}
				}
			}
		}

		if (Path.PointsWireXZ.Num() >= 2)
		{
			Result.Add(MoveTemp(Path));
		}
	}

	return Result.Num() > 0 ? Result : ((ClampedZone == 2) ? BuildFallbackZone2Paths() : BuildFallbackZone1Paths());
}

double AAethervaleTerrainActor::ComputeMinDistanceToPathsMeters(
	double WireX,
	double WireZ,
	const TArray<FAethervaleTerrainPath>& Paths,
	double* OutNearestHalfWidthMeters)
{
	double BestDist = 1e9;
	double BestHalfWidth = 1.5;

	for (const FAethervaleTerrainPath& Path : Paths)
	{
		const double HalfWidth = FMath::Max(0.5, Path.WidthMeters * 0.5);
		for (int32 i = 0; i + 1 < Path.PointsWireXZ.Num(); ++i)
		{
			const FVector2D& A = Path.PointsWireXZ[i];
			const FVector2D& B = Path.PointsWireXZ[i + 1];
			const double Dist = DistancePointToSegment2D(WireX, WireZ, A.X, A.Y, B.X, B.Y);
			if (Dist < BestDist)
			{
				BestDist = Dist;
				BestHalfWidth = HalfWidth;
			}
		}
	}

	if (OutNearestHalfWidthMeters)
	{
		*OutNearestHalfWidthMeters = BestHalfWidth;
	}
	return BestDist;
}

FAethervaleTerrainLayerWeights AAethervaleTerrainActor::EvaluateTerrainLayers(
	double WireX,
	double WireZ,
	double WireY,
	double NormalZ,
	double InWaterLevelMeters,
	const TArray<FAethervaleTerrainPath>& Paths,
	int32 ZoneId)
{
	FAethervaleTerrainLayerWeights Out;

	// 1. Shoreline / Pond Bed: below water_level + 0.40 m, fading softly up to water_level + 0.95 m.
	const double ShoreWeight = 1.0 - SmoothStep01(InWaterLevelMeters + 0.25, InWaterLevelMeters + 0.90, WireY);

	// 2. Dirt Paths: worn earth along the 4 polylines in zone_1_heightmap.json + starter camp hub clearing.
	double PathHalfWidth = 1.5;
	const double DistToPath = ComputeMinDistanceToPathsMeters(WireX, WireZ, Paths, &PathHalfWidth);
	double PathWeight = 1.0 - SmoothStep01(PathHalfWidth * 0.65, PathHalfWidth * 1.45, DistToPath);

	// Subtle worn earth around the (0, 0) starter camp hub (radius ~4.5 m)
	const double DistToCamp = FMath::Sqrt(WireX * WireX + WireZ * WireZ);
	const double CampDirtWeight = (1.0 - SmoothStep01(2.2, 5.2, DistToCamp)) * 0.65;
	PathWeight = FMath::Max(PathWeight, CampDirtWeight);

	// Suppress dirt path under deep water so pond bed stays shoreline sand.
	PathWeight *= (1.0 - ShoreWeight * 0.85);

	// 3. Highland Cliff Rock: exposed stone on steep slopes (Normal.Z < 0.78) and high valley rim peaks (> 14 m).
	const double SlopeRock = 1.0 - SmoothStep01(0.68, 0.84, NormalZ);
	const double RimRock = SmoothStep01(11.5, 19.5, WireY) * 0.55;
	const double CliffWeight = FMath::Clamp(FMath::Max(SlopeRock, RimRock) * (1.0 - PathWeight * 0.65), 0.0, 1.0);

	// 4. Valley Meadow Grass fills the remainder.
	double WShore = FMath::Clamp(ShoreWeight, 0.0, 1.0);
	double WDirt = FMath::Clamp(PathWeight * (1.0 - CliffWeight * 0.5), 0.0, 1.0);
	double WCliff = FMath::Clamp(CliffWeight * (1.0 - WShore * 0.5), 0.0, 1.0);
	double WMeadow = FMath::Max(0.0, 1.0 - FMath::Clamp(WShore + WDirt + WCliff, 0.0, 1.0));

	const double Sum = WShore + WDirt + WCliff + WMeadow;
	if (Sum > 1e-6)
	{
		WShore /= Sum;
		WDirt /= Sum;
		WCliff /= Sum;
		WMeadow /= Sum;
	}
	else
	{
		WMeadow = 1.0;
	}

	Out.Shoreline = static_cast<float>(WShore);
	Out.DirtPath = static_cast<float>(WDirt);
	Out.CliffRock = static_cast<float>(WCliff);
	Out.Meadow = static_cast<float>(WMeadow);

	// Rich twilight fantasy PBR layer palettes with deterministic micro-variation.
	const double Noise = TerrainMicroNoise(WireX, WireZ);
	const float Var = static_cast<float>(Noise * 0.045);

	// Wet dark pebble-sand below water, warmer dry sand near the waterline.
	const float Wetness = static_cast<float>(1.0 - SmoothStep01(InWaterLevelMeters - 0.35, InWaterLevelMeters + 0.30, WireY));
	const FLinearColor ShoreColor(
		FMath::Clamp(FMath::Lerp(0.46f, 0.24f, Wetness) + Var * 0.6f, 0.04f, 0.95f),
		FMath::Clamp(FMath::Lerp(0.40f, 0.21f, Wetness) + Var * 0.5f, 0.04f, 0.95f),
		FMath::Clamp(FMath::Lerp(0.28f, 0.16f, Wetness) + Var * 0.4f, 0.04f, 0.95f),
		1.0f);

	const FLinearColor DirtColor(
		FMath::Clamp(0.36f + Var * 0.8f, 0.05f, 0.95f),
		FMath::Clamp(0.25f + Var * 0.6f, 0.05f, 0.95f),
		FMath::Clamp(0.15f + Var * 0.4f, 0.05f, 0.95f),
		1.0f);

	// Meadow transitions subtly from lush valley emerald to slightly cooler highland sage.
	const float HighlandTint = static_cast<float>(SmoothStep01(2.0, 10.0, WireY));
	const FLinearColor MeadowColor(
		FMath::Clamp(FMath::Lerp(0.16f, 0.22f, HighlandTint) + Var * 0.7f, 0.04f, 0.95f),
		FMath::Clamp(FMath::Lerp(0.33f, 0.30f, HighlandTint) + Var * 1.0f, 0.06f, 0.95f),
		FMath::Clamp(FMath::Lerp(0.11f, 0.14f, HighlandTint) + Var * 0.5f, 0.04f, 0.95f),
		1.0f);

	const FLinearColor CliffColor(
		FMath::Clamp(0.26f + Var * 0.9f, 0.06f, 0.95f),
		FMath::Clamp(0.27f + Var * 0.9f, 0.06f, 0.95f),
		FMath::Clamp(0.29f + Var * 1.0f, 0.06f, 0.95f),
		1.0f);

	FLinearColor FinalShore = ShoreColor;
	FLinearColor FinalDirt = DirtColor;
	FLinearColor FinalMeadow = MeadowColor;
	FLinearColor FinalCliff = CliffColor;
	if (ZoneId == FAethervaleZones::Kingsmarket)
	{
		// Kingsmarket streets read as packed stone rather than dirt.
		FinalDirt = FLinearColor(
			FMath::Clamp(0.36f + Var * 0.6f, 0.05f, 0.90f),
			FMath::Clamp(0.33f + Var * 0.6f, 0.05f, 0.90f),
			FMath::Clamp(0.29f + Var * 0.6f, 0.05f, 0.90f),
			1.0f);
	}
	if (ZoneId == 2)
	{
		// Zone 2 (Ashenwood Hollow): cool basalt highlands, dark mossy pine floor, ash-earth roads, mossy creek bed.
		FinalShore = FLinearColor(
			FMath::Clamp(FMath::Lerp(0.24f, 0.14f, Wetness) + Var * 0.4f, 0.04f, 0.90f),
			FMath::Clamp(FMath::Lerp(0.27f, 0.18f, Wetness) + Var * 0.5f, 0.04f, 0.90f),
			FMath::Clamp(FMath::Lerp(0.22f, 0.16f, Wetness) + Var * 0.4f, 0.04f, 0.90f),
			1.0f);
		FinalDirt = FLinearColor(
			FMath::Clamp(0.23f + Var * 0.6f, 0.05f, 0.90f),
			FMath::Clamp(0.21f + Var * 0.5f, 0.05f, 0.90f),
			FMath::Clamp(0.19f + Var * 0.5f, 0.05f, 0.90f),
			1.0f);
		FinalMeadow = FLinearColor(
			FMath::Clamp(FMath::Lerp(0.10f, 0.15f, HighlandTint) + Var * 0.5f, 0.04f, 0.90f),
			FMath::Clamp(FMath::Lerp(0.21f, 0.20f, HighlandTint) + Var * 0.8f, 0.05f, 0.90f),
			FMath::Clamp(FMath::Lerp(0.13f, 0.17f, HighlandTint) + Var * 0.6f, 0.04f, 0.90f),
			1.0f);
		FinalCliff = FLinearColor(
			FMath::Clamp(0.16f + Var * 0.7f, 0.05f, 0.90f),
			FMath::Clamp(0.18f + Var * 0.7f, 0.05f, 0.90f),
			FMath::Clamp(0.22f + Var * 0.8f, 0.06f, 0.90f),
			1.0f);
	}

	const float R = FinalShore.R * Out.Shoreline + FinalDirt.R * Out.DirtPath + FinalMeadow.R * Out.Meadow + FinalCliff.R * Out.CliffRock;
	const float G = FinalShore.G * Out.Shoreline + FinalDirt.G * Out.DirtPath + FinalMeadow.G * Out.Meadow + FinalCliff.G * Out.CliffRock;
	const float B = FinalShore.B * Out.Shoreline + FinalDirt.B * Out.DirtPath + FinalMeadow.B * Out.Meadow + FinalCliff.B * Out.CliffRock;

	// Per-vertex PBR roughness stored in VertexColor.A (wet shoreline is glossier; grass/dirt/rock are matte).
	const float ShoreRough = FMath::Lerp(0.76f, 0.35f, Wetness);
	const float Rough = FMath::Clamp(
		ShoreRough * Out.Shoreline + 0.88f * Out.DirtPath + 0.84f * Out.Meadow + 0.92f * Out.CliffRock,
		0.25f,
		0.98f);

	Out.Roughness = Rough;
	Out.BlendedAlbedo = FLinearColor(R, G, B, Rough);
	return Out;
}

UMaterialInterface* AAethervaleTerrainActor::ResolveTerrainMaterial()
{
	if (CachedTerrainMaterial)
	{
		return CachedTerrainMaterial;
	}

	// 0. ADR-0017 Phase 16A: Tier 1 Local AAA Fab terrain material override if bound & present on disk.
	// If Zone 2 lacks its own dedicated Fab terrain material, reuse terrain_material_z1 before falling back to flat vertex color.
	const FString TerrainFabSlot = (ActiveZoneId == 2) ? TEXT("terrain_material_z2") : TEXT("terrain_material_z1");
	UMaterialInterface* FabTerrainMat = FAethervaleFabAssetRegistry::Get().TryLoadLocalFabMaterial(TerrainFabSlot);
	if (!FabTerrainMat && ActiveZoneId == 2)
	{
		FabTerrainMat = FAethervaleFabAssetRegistry::Get().TryLoadLocalFabMaterial(TEXT("terrain_material_z1"));
	}
	if (FabTerrainMat)
	{
		CachedTerrainMaterial = FabTerrainMat;
		ActiveMaterialMode = EAethervaleTerrainMaterialMode::AuthoredPbr;
		return CachedTerrainMaterial;
	}

	// 1. Prefer an authored PBR terrain material asset if present in /Game/Materials/.
	if (ActiveZoneId == 1)
	if (UMaterialInterface* AuthoredMat = LoadObject<UMaterialInterface>(nullptr, AuthoredTerrainMaterialPath))
	{
		CachedTerrainMaterial = AuthoredMat;
		ActiveMaterialMode = EAethervaleTerrainMaterialMode::AuthoredPbr;
		return CachedTerrainMaterial;
	}

#if WITH_EDITOR
	// 2. Build a lit PBR VertexColor material at runtime in Editor/PIE when rendering is available.
	//    Skip shader compilation under headless -NullRHI commandlets so CI stays fast and deterministic.
	if (FApp::CanEverRender() && !IsRunningCommandlet())
	{
		if (UMaterial* DynamicPbrMat = NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient))
		{
			UMaterialExpressionVertexColor* VertexColorNode = NewObject<UMaterialExpressionVertexColor>(DynamicPbrMat);
			UMaterialExpressionConstant* SpecularNode = NewObject<UMaterialExpressionConstant>(DynamicPbrMat);
			SpecularNode->R = 0.35f;

			DynamicPbrMat->GetExpressionCollection().AddExpression(VertexColorNode);
			DynamicPbrMat->GetExpressionCollection().AddExpression(SpecularNode);

			// VertexColor output 0 = RGB (blended 4-layer albedo), output 4 = Alpha (PBR roughness).
			DynamicPbrMat->GetEditorOnlyData()->BaseColor.Connect(0, VertexColorNode);
			DynamicPbrMat->GetEditorOnlyData()->Roughness.Connect(4, VertexColorNode);
			DynamicPbrMat->GetEditorOnlyData()->Specular.Connect(0, SpecularNode);

			DynamicPbrMat->PreEditChange(nullptr);
			DynamicPbrMat->PostEditChange();

			CachedTerrainMaterial = DynamicPbrMat;
			ActiveMaterialMode = EAethervaleTerrainMaterialMode::TransientVertexColor;
			return CachedTerrainMaterial;
		}
	}
#endif

	// 3. Null-safe fallback for headless Linux CI or non-editor builds without cooked M_Zone1_Terrain.
	if (UMaterialInterface* BaseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
	{
		if (UMaterialInstanceDynamic* DynMat = UMaterialInstanceDynamic::Create(BaseMat, this))
		{
			DynMat->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.20f, 0.35f, 0.14f, 1.0f));
			CachedTerrainMaterial = DynMat;
			ActiveMaterialMode = EAethervaleTerrainMaterialMode::BasicShapeFallback;
			return CachedTerrainMaterial;
		}
	}

	return nullptr;
}

FIntPoint AAethervaleTerrainActor::ComputeStreamingCellCoord(
	double WireX,
	double WireZ,
	double OriginX,
	double OriginZ,
	double CellSizeMeters)
{
	if (CellSizeMeters <= 0.0)
	{
		return FIntPoint(0, 0);
	}
	const int32 Cx = FMath::FloorToInt((WireX - OriginX) / CellSizeMeters);
	const int32 Cz = FMath::FloorToInt((WireZ - OriginZ) / CellSizeMeters);
	return FIntPoint(Cx, Cz);
}

bool AAethervaleTerrainActor::SetZoneId(int32 NewZoneId)
{
	const int32 ClampedZone = FAethervaleZones::Resolve(NewZoneId);
	if (ActiveZoneId == ClampedZone && bTerrainBuilt)
	{
		return true;
	}
	ActiveZoneId = ClampedZone;
	CachedTerrainMaterial = nullptr;
	ActiveMaterialMode = EAethervaleTerrainMaterialMode::None;
	bTerrainBuilt = false;
	return BuildTerrainMesh();
}

bool AAethervaleTerrainActor::BuildTerrainMesh()
{
	if (!TerrainMesh)
	{
		return false;
	}

	const FString ManifestName = FString::Printf(TEXT("../protocol/terrain/zone_%d_tiles.json"), ActiveZoneId);
	const FString ManifestRelPath = FPaths::Combine(FPaths::ProjectDir(), ManifestName);
	const FString ManifestFullPath = FPaths::ConvertRelativePathToFull(ManifestRelPath);
	const FTCHARToUTF8 ManifestUtf8(*ManifestFullPath);

	aethervale::FTiledHeightmap TiledHeightmap;
	std::string ManifestErr;
	const bool bHasTileManifest = TiledHeightmap.LoadFromManifestFile(
		std::string(ManifestUtf8.Get(), ManifestUtf8.Length()),
		&ManifestErr);

	aethervale::FHeightmapSampler FallbackSampler;
	if (!bHasTileManifest)
	{
		if (!FAethervaleKingsmarket::LoadHeightmap(ActiveZoneId, FallbackSampler))
		{
			return false;
		}
	}

	TerrainPaths = LoadZonePaths(ActiveZoneId, &WaterLevelMeters);
	TArray<FAethervaleTerrainPath> ShadingPaths = TerrainPaths;
	{
		aethervale::FZoneLinks CorridorLinks;
		if (FAethervaleCollision::LoadZoneLinks(CorridorLinks))
		{
			const uint32_t ActiveZoneU32 = static_cast<uint32_t>(FMath::Max(1, ActiveZoneId));
			for (const aethervale::FZoneLink& Link : CorridorLinks.Links())
			{
				if (Link.zone_ids[0] != ActiveZoneU32 && Link.zone_ids[1] != ActiveZoneU32)
				{
					continue;
				}
				const aethervale::FZoneLinkVec2 LocalStart = CorridorLinks.ToLocal(ActiveZoneU32, Link.start_x, Link.start_z);
				const aethervale::FZoneLinkVec2 LocalEnd = CorridorLinks.ToLocal(ActiveZoneU32, Link.end_x, Link.end_z);
				FAethervaleTerrainPath CorridorPath;
				CorridorPath.Name = UTF8_TO_TCHAR(Link.id.c_str());
				CorridorPath.WidthMeters = Link.width;
				CorridorPath.PointsWireXZ.Add(FVector2D(LocalStart.x, LocalStart.z));
				CorridorPath.PointsWireXZ.Add(FVector2D(LocalEnd.x, LocalEnd.z));
				ShadingPaths.Add(MoveTemp(CorridorPath));
			}
		}
	}
	TerrainMesh->ClearAllMeshSections();
	LoadedCellCoords.Reset();
	BuiltVertexCount = 0;
	LoadedTileCount = 0;
	bLoadedFromTileManifest = bHasTileManifest;

	UMaterialInterface* TerrainMat = ResolveTerrainMaterial();

	auto BuildSectionFromSampler = [&](int32 SectionIndex, const aethervale::FHeightmapSampler& Sampler, FIntPoint CellCoord) -> bool
	{
		const aethervale::HeightmapConfig& Cfg = Sampler.Config();
		const int32 Width = static_cast<int32>(Cfg.width);
		const int32 Height = static_cast<int32>(Cfg.height);
		if (Width < 2 || Height < 2)
		{
			return false;
		}

		const int32 VertexCount = Width * Height;
		const int32 IndexCount = (Width - 1) * (Height - 1) * 6;

		TArray<FVector> Vertices;
		TArray<int32> Triangles;
		TArray<FVector> Normals;
		TArray<FVector2D> UVs;
		TArray<FVector2D> UV1; // L0 Meadow (X), L1 DirtPath (Y)
		TArray<FVector2D> UV2; // L2 Shoreline Sand (X), L3 CliffRock (Y)
		TArray<FVector2D> UV3;
		TArray<FLinearColor> VertexColors;
		TArray<FProcMeshTangent> Tangents;
		TArray<double> WireHeights;

		Vertices.SetNumUninitialized(VertexCount);
		Normals.SetNumUninitialized(VertexCount);
		UVs.SetNumUninitialized(VertexCount);
		UV1.SetNumUninitialized(VertexCount);
		UV2.SetNumUninitialized(VertexCount);
		VertexColors.SetNumUninitialized(VertexCount);
		Tangents.SetNumUninitialized(VertexCount);
		WireHeights.SetNumUninitialized(VertexCount);
		Triangles.Reserve(IndexCount);

		// Pass 1: exact heightfield vertices + UVs (<= 0.002 m parity with server).
		for (int32 Gz = 0; Gz < Height; ++Gz)
		{
			const double Wz = Cfg.origin_z + static_cast<double>(Gz) * Cfg.vertex_spacing;
			for (int32 Gx = 0; Gx < Width; ++Gx)
			{
				const double Wx = Cfg.origin_x + static_cast<double>(Gx) * Cfg.vertex_spacing;
				const double Wy = Sampler.HeightAtWireMeters(Wx, Wz);
				const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos({Wx, Wy, Wz});

				const int32 Idx = Gz * Width + Gx;
				Vertices[Idx] = FVector(UePos.x, UePos.y, UePos.z);
				WireHeights[Idx] = Wy;
				// World-metric UV0 tiling (2.5 m / 250 cm per repeat) so Megascans PBR ground materials
				// render at physical leaf/soil scale seamlessly across terrain tile boundaries.
				constexpr double TerrainUvTileMeters = 2.5;
				UVs[Idx] = FVector2D(
					Wx / TerrainUvTileMeters,
					Wz / TerrainUvTileMeters
				);
			}
		}

		// Pass 2: central-difference surface normals pointing upward (+Z) in UE left-handed coordinates,
		// followed by multi-layer PBR shading using (WireX, WireZ, WireY, Normal.Z, TerrainPaths).
		for (int32 Gz = 0; Gz < Height; ++Gz)
		{
			const int32 GzPrev = FMath::Max(0, Gz - 1);
			const int32 GzNext = FMath::Min(Height - 1, Gz + 1);
			const double Wz = Cfg.origin_z + static_cast<double>(Gz) * Cfg.vertex_spacing;

			for (int32 Gx = 0; Gx < Width; ++Gx)
			{
				const int32 GxPrev = FMath::Max(0, Gx - 1);
				const int32 GxNext = FMath::Min(Width - 1, Gx + 1);
				const double Wx = Cfg.origin_x + static_cast<double>(Gx) * Cfg.vertex_spacing;

				const FVector& Left = Vertices[Gz * Width + GxPrev];
				const FVector& Right = Vertices[Gz * Width + GxNext];
				const FVector& North = Vertices[GzPrev * Width + Gx];
				const FVector& South = Vertices[GzNext * Width + Gx];

				const double Dy = Right.Y - Left.Y;
				const double Dx = North.X - South.X;
				const double DzDy = (FMath::Abs(Dy) > 1e-3) ? ((Right.Z - Left.Z) / Dy) : 0.0;
				const double DzDx = (FMath::Abs(Dx) > 1e-3) ? ((North.Z - South.Z) / Dx) : 0.0;

				const FVector Normal = FVector(-DzDx, -DzDy, 1.0).GetSafeNormal();
				const FVector TangentDir = FVector(1.0, 0.0, DzDx).GetSafeNormal();
				const int32 Idx = Gz * Width + Gx;
				Normals[Idx] = Normal;
				Tangents[Idx] = FProcMeshTangent(TangentDir, false);

				const FAethervaleTerrainLayerWeights Layers = EvaluateTerrainLayers(
					Wx,
					Wz,
					WireHeights[Idx],
					Normal.Z,
					WaterLevelMeters,
					ShadingPaths,
					ActiveZoneId);
				VertexColors[Idx] = Layers.BlendedAlbedo;
				UV1[Idx] = FVector2D(Layers.Meadow, Layers.DirtPath);
				UV2[Idx] = FVector2D(Layers.Shoreline, Layers.CliffRock);
			}
		}

		// Pass 3: upward-facing (+Z) triangle winding in UE left-handed coordinates.
		for (int32 Gz = 0; Gz < Height - 1; ++Gz)
		{
			for (int32 Gx = 0; Gx < Width - 1; ++Gx)
			{
				const int32 I00 = Gz * Width + Gx;
				const int32 I10 = Gz * Width + (Gx + 1);
				const int32 I01 = (Gz + 1) * Width + Gx;
				const int32 I11 = (Gz + 1) * Width + (Gx + 1);

				Triangles.Add(I00);
				Triangles.Add(I11);
				Triangles.Add(I10);

				Triangles.Add(I00);
				Triangles.Add(I01);
				Triangles.Add(I11);
			}
		}

		TerrainMesh->CreateMeshSection_LinearColor(SectionIndex, Vertices, Triangles, Normals, UVs, UV1, UV2, UV3, VertexColors, Tangents, false);
		if (TerrainMat)
		{
			TerrainMesh->SetMaterial(SectionIndex, TerrainMat);
		}

		BuiltVertexCount += VertexCount;
		LoadedCellCoords.Add(CellCoord);
		++LoadedTileCount;
		return true;
	};

	if (bHasTileManifest)
	{
		const aethervale::TerrainTileManifest& Manifest = TiledHeightmap.Manifest();
		StreamingCellSizeMeters = Manifest.world_partition.cell_size_meters;
		StreamingLoadingRangeMeters = Manifest.world_partition.loading_range_meters;
		StreamingHlodRangeMeters = Manifest.world_partition.hlod_range_meters;

		int32 SectionIdx = 0;
		for (const aethervale::FTiledHeightmap::LoadedTile& Tile : TiledHeightmap.Tiles())
		{
			if (!BuildSectionFromSampler(SectionIdx++, Tile.sampler, FIntPoint(Tile.cx, Tile.cz)))
			{
				return false;
			}
		}
	}
	else
	{
		StreamingCellSizeMeters = static_cast<double>(FallbackSampler.Config().width - 1) * FallbackSampler.Config().vertex_spacing;
		StreamingLoadingRangeMeters = 384.0;
		StreamingHlodRangeMeters = 768.0;
		if (!BuildSectionFromSampler(0, FallbackSampler, FIntPoint(0, 0)))
		{
			return false;
		}
	}

	bTerrainBuilt = (LoadedTileCount > 0);
	return bTerrainBuilt;
}
