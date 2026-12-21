#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AethervaleTerrainActor.generated.h"

class UMaterialInterface;
class UProceduralMeshComponent;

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
/// using AethervaleCore::FHeightmapSampler and FAethervaleCoords (0.0 mm elevation parity with the server),
/// shaded with multi-layer PBR vertex-blended Shoreline, Dirt Paths, Valley Meadow, and Highland Cliff Rock.
UCLASS()
class AETHERVALECLIENT_API AAethervaleTerrainActor : public AActor
{
	GENERATED_BODY()

public:
	AAethervaleTerrainActor();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;

	bool BuildTerrainMesh();
	bool IsTerrainBuilt() const { return bTerrainBuilt; }

	const TArray<FAethervaleTerrainPath>& GetTerrainPaths() const { return TerrainPaths; }
	double GetWaterLevelMeters() const { return WaterLevelMeters; }
	int32 GetVertexCount() const { return BuiltVertexCount; }

	/// Loads the 4 dirt-path polylines and water_level from protocol/terrain/zone_1_heightmap.json,
	/// falling back to the canonical Zone 1 polylines if the JSON file cannot be read.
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
		const TArray<FAethervaleTerrainPath>& Paths);

private:
	UMaterialInterface* ResolveTerrainMaterial();

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UProceduralMeshComponent> TerrainMesh;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> CachedTerrainMaterial;

	TArray<FAethervaleTerrainPath> TerrainPaths;
	double WaterLevelMeters = -0.35;
	int32 BuiltVertexCount = 0;
	bool bTerrainBuilt = false;
};
