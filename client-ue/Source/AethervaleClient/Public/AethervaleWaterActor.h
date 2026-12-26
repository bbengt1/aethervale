#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ProceduralMeshComponent.h"
#include "AethervaleWaterActor.generated.h"

class UMaterialInterface;

/// Active material resolution tier for AAethervaleWaterActor (ADR-0012 Phase 11A).
enum class EAethervaleWaterMaterialMode : uint8
{
	None,
	AuthoredPbr,
	TransientTranslucent,
	BasicShapeFallback
};

/// Animated translucent pond water plane positioned at Zone 1's water_level (-0.35 m -> Z = -35.0 cm)
/// covering the western pond basin (-22 m, 8 m) with dual-wave vertex ripples, unit tangents for
/// /Game/Materials/M_Zone1_Water normal-mapped ripples, and null-safe fallback materials.
UCLASS()
class AETHERVALECLIENT_API AAethervaleWaterActor : public AActor
{
	GENERATED_BODY()

public:
	static const TCHAR* AuthoredWaterMaterialPath;

	AAethervaleWaterActor();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	bool BuildWaterSurface();
	bool SetZoneId(int32 NewZoneId);
	int32 GetZoneId() const { return ActiveZoneId; }
	bool IsWaterBuilt() const { return bWaterBuilt; }

	UProceduralMeshComponent* GetWaterMesh() const { return WaterMesh.Get(); }
	UMaterialInterface* GetActiveMaterial() const { return CachedWaterMaterial.Get(); }
	EAethervaleWaterMaterialMode GetActiveMaterialMode() const { return ActiveMaterialMode; }
	int32 GetVertexCount() const { return BaseVertices.Num(); }

	double GetWaterLevelMeters() const { return WaterLevelMeters; }
	FVector GetPondCenterWorldLocation() const;

	/// Evaluates the dual-wave procedural ripple displacement (cm), upward normal, and surface tangent.
	static void EvaluateRippleAtLocalXY(
		double LocalX,
		double LocalY,
		float TimeSeconds,
		double& OutDeltaZCm,
		FVector& OutNormal,
		FVector& OutTangent);

	/// Applies ripple vertex animation at TimeSeconds (safe to call from headless automation tests).
	void ApplyRippleAtTime(float TimeSeconds);

private:
	UMaterialInterface* ResolveWaterMaterial();
	void UpdateRippleVertices(float TimeSeconds);

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UProceduralMeshComponent> WaterMesh;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> CachedWaterMaterial;

	EAethervaleWaterMaterialMode ActiveMaterialMode = EAethervaleWaterMaterialMode::None;

	TArray<FVector> BaseVertices;
	TArray<FVector> AnimatedVertices;
	TArray<FVector> AnimatedNormals;
	TArray<FProcMeshTangent> AnimatedTangents;
	TArray<FVector2D> UVs;
	TArray<FLinearColor> VertexColors;

	int32 ActiveZoneId = 1;
	double WaterLevelMeters = -0.35;
	float RippleTime = 0.0f;
	bool bWaterBuilt = false;
};
