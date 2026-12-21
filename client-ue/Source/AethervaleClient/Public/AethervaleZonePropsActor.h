#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AethervaleZonePropsActor.generated.h"

class UHierarchicalInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UPointLightComponent;
class UStaticMesh;
class UStaticMeshComponent;

namespace aethervale
{
	class FHeightmapSampler;
}

UENUM()
enum class EAethervalePropKind : uint8
{
	PineTree,
	OakTree,
	Boulder,
	Shrub,
	CampLandmark
};

/// Grounding record for each deterministically placed prop (used by QA automation tests).
struct AETHERVALECLIENT_API FAethervalePlacedPropRecord
{
	EAethervalePropKind Kind = EAethervalePropKind::PineTree;
	double WireX = 0.0;
	double WireZ = 0.0;
	double GroundHeightMeters = 0.0;
	FVector WorldBaseLocation = FVector::ZeroVector;
};

/// Deterministic, heightmap-grounded Zone 1 environment dressing actor using
/// UHierarchicalInstancedStaticMeshComponent for trees, boulders, shrubs, and starter camp props.
UCLASS()
class AETHERVALECLIENT_API AAethervaleZonePropsActor : public AActor
{
	GENERATED_BODY()

public:
	AAethervaleZonePropsActor();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	bool BuildZoneProps();
	bool IsPropsBuilt() const { return bPropsBuilt; }

	const TArray<FAethervalePlacedPropRecord>& GetPlacedProps() const { return PlacedProps; }
	int32 GetPropCountByKind(EAethervalePropKind Kind) const;

private:
	UHierarchicalInstancedStaticMeshComponent* CreateHism(
		const TCHAR* Name,
		UStaticMesh* Mesh,
		const FLinearColor& TintColor,
		bool bCastShadow);

	void BuildStarterCamp(
		const aethervale::FHeightmapSampler& Sampler);

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USceneComponent> PropsRoot;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> PineTrunkHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> PineCanopyLowerHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> PineCanopyUpperHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> OakTrunkHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> OakCanopyHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> BoulderHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> ShrubHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> CampWoodHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> CampStoneHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UHierarchicalInstancedStaticMeshComponent> CampCanvasHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> CampfireFlameMesh;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UPointLightComponent> CampfireLight;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> BaseShapeMat;

	TArray<FAethervalePlacedPropRecord> PlacedProps;
	FVector CampfireBaseScale = FVector(0.45f, 0.45f, 0.72f);
	float FlickerTime = 0.0f;
	bool bPropsBuilt = false;
};
