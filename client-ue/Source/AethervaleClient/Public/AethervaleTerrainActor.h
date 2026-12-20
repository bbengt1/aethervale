#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AethervaleTerrainActor.generated.h"

class UProceduralMeshComponent;

/// Runtime and editor procedural terrain actor built directly from protocol/terrain/zone_1_heightmap.r16
/// using AethervaleCore::FHeightmapSampler and FAethervaleCoords (0.0 mm elevation parity with the server).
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

private:
	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UProceduralMeshComponent> TerrainMesh;

	bool bTerrainBuilt = false;
};
