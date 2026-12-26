#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AethervaleTerrainActor.generated.h"

class UMaterialInterface;
class UProceduralMeshComponent;

/// Active material resolution tier for AAethervaleTerrainActor (ADR-0012 Phase 11A).
enum class EAethervaleTerrainMaterialMode : uint8
{
	None,
	AuthoredPbr,
	TransientVertexColor,
	BasicShapeFallback
};

/// One dirt path polyline loaded from protocol/terrain/zone_1_heightmap.json (wire meters: X, Z).
struct AETHERVALECLIENT_API FAethervaleTerrainPath
{
	FString Name;
	double WidthMeters = 3.0;
	TArray<FVector2D> PointsWireXZ;
};

/// Normalized 4-layer PBR blend weights for Zone 1 terrain.
struct AETHERVALECLIENT_API FAethervaleTerrainLayerWeights
{
	float Shoreline = 0.0f;
	float DirtPath = 0.0f;
	float Meadow = 1.0f;
	float CliffRock = 0.0f;
	float Roughness = 0.85f;
	FLinearColor BlendedAlbedo = FLinearColor(0.20f, 0.36f, 0.14f, 0.85f);
};

/// Runtime and editor procedural terrain actor built directly from protocol/terrain/zone_1_heightmap.r16
/// using AethervaleCore::FHeightmapSampler and FAethervaleCoords (<= 0.002 m elevation parity with the server).
/// Supplies per-vertex 4-layer weights in UV1 (Meadow, DirtPath) and UV2 (Shoreline, CliffRock), unit surface
/// tangents for normal-mapped PBR shading in /Game/Materials/M_Zone1_Terrain, and Milestone 9 blended albedo
/// + roughness in VertexColor (RGB = albedo, A = roughness) for null-safe fallback rendering.
UCLASS()
class AETHERVALECLIENT_API AAethervaleTerrainActor : public AActor
{
	GENERATED_BODY()

public:
	static const TCHAR* AuthoredTerrainMaterialPath;
	static const TCHAR* TerrainTextureBasePath;

	AAethervaleTerrainActor();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;

	bool BuildTerrainMesh();
	bool SetZoneId(int32 NewZoneId);
	int32 GetZoneId() const { return ActiveZoneId; }
	bool IsTerrainBuilt() const { return bTerrainBuilt; }

	UProceduralMeshComponent* GetTerrainMesh() const { return TerrainMesh.Get(); }
	UMaterialInterface* GetActiveMaterial() const { return CachedTerrainMaterial.Get(); }
	EAethervaleTerrainMaterialMode GetActiveMaterialMode() const { return ActiveMaterialMode; }

	const TArray<FAethervaleTerrainPath>& GetTerrainPaths() const { return TerrainPaths; }
	double GetWaterLevelMeters() const { return WaterLevelMeters; }
	int32 GetVertexCount() const { return BuiltVertexCount; }
	int32 GetLoadedTileCount() const { return LoadedTileCount; }
	bool IsLoadedFromTileManifest() const { return bLoadedFromTileManifest; }
	const TArray<FIntPoint>& GetLoadedCellCoords() const { return LoadedCellCoords; }
	double GetStreamingCellSizeMeters() const { return StreamingCellSizeMeters; }
	double GetStreamingLoadingRangeMeters() const { return StreamingLoadingRangeMeters; }
	double GetStreamingHlodRangeMeters() const { return StreamingHlodRangeMeters; }

	/// Maps wire coordinates (WireX, WireZ) in meters to a World Partition streaming cell coordinate (cx, cz).
	static FIntPoint ComputeStreamingCellCoord(
		double WireX,
		double WireZ,
		double OriginX = -128.0,
		double OriginZ = -128.0,
		double CellSizeMeters = 255.0);

	/// Loads the 4 dirt-path polylines and water_level from protocol/terrain/zone_1_heightmap.json,
	/// falling back to the canonical Zone 1 polylines if the JSON file cannot be read.
	static TArray<FAethervaleTerrainPath> LoadZonePaths(int32 ZoneId, double* OutWaterLevelMeters = nullptr);
	static TArray<FAethervaleTerrainPath> LoadZone1Paths(double* OutWaterLevelMeters = nullptr);

	/// Computes the shortest distance (in wire meters) from (WireX, WireZ) to any segment of any path.
	static double ComputeMinDistanceToPathsMeters(
		double WireX,
		double WireZ,
		const TArray<FAethervaleTerrainPath>& Paths,
		double* OutNearestHalfWidthMeters = nullptr);

	/// Evaluates the 4-layer PBR terrain blend weights, roughness, and final vertex color (RGB = albedo, A = roughness).
	static FAethervaleTerrainLayerWeights EvaluateTerrainLayers(
		double WireX,
		double WireZ,
		double WireY,
		double NormalZ,
		double WaterLevelMeters,
		const TArray<FAethervaleTerrainPath>& Paths,
		int32 ZoneId = 1);

private:
	UMaterialInterface* ResolveTerrainMaterial();

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UProceduralMeshComponent> TerrainMesh;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> CachedTerrainMaterial;

	EAethervaleTerrainMaterialMode ActiveMaterialMode = EAethervaleTerrainMaterialMode::None;
	TArray<FAethervaleTerrainPath> TerrainPaths;
	double WaterLevelMeters = -0.35;
	int32 BuiltVertexCount = 0;
	int32 LoadedTileCount = 0;
	bool bLoadedFromTileManifest = false;
	TArray<FIntPoint> LoadedCellCoords;
	double StreamingCellSizeMeters = 255.0;
	double StreamingLoadingRangeMeters = 384.0;
	double StreamingHlodRangeMeters = 768.0;
	int32 ActiveZoneId = 1;
	bool bTerrainBuilt = false;
};
