#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AethervaleWaterActor.generated.h"

class UMaterialInterface;
class UProceduralMeshComponent;

/// Animated translucent pond water plane positioned at Zone 1's water_level (-0.35 m -> Z = -35.0 cm)
/// covering the western pond basin (-22 m, 8 m) with twilight specular reflections.
UCLASS()
class AETHERVALECLIENT_API AAethervaleWaterActor : public AActor
{
	GENERATED_BODY()

public:
	AAethervaleWaterActor();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	bool BuildWaterSurface();
	bool IsWaterBuilt() const { return bWaterBuilt; }

	double GetWaterLevelMeters() const { return WaterLevelMeters; }
	FVector GetPondCenterWorldLocation() const;

private:
	UMaterialInterface* ResolveWaterMaterial();
	void UpdateRippleVertices(float TimeSeconds);

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UProceduralMeshComponent> WaterMesh;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> CachedWaterMaterial;

	TArray<FVector> BaseVertices;
	TArray<FVector> AnimatedVertices;
	TArray<FVector> AnimatedNormals;
	TArray<FVector2D> UVs;
	TArray<FLinearColor> VertexColors;

	double WaterLevelMeters = -0.35;
	float RippleTime = 0.0f;
	bool bWaterBuilt = false;
};
