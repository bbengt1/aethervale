#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AethervaleKingsmarket.h"
#include "AethervaleKingsmarketKit.h"
#include "GraphicsPresets.h"
#include "AethervaleZonePropsActor.generated.h"

class UInstancedStaticMeshComponent;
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
	CampLandmark,
	GrassClump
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

/// Resolution audit record for each ADR-0012 /Game/Props/SM_* override slot.
struct AETHERVALECLIENT_API FAethervalePropSlotStatus
{
	FName SlotName = NAME_None;
	FString OverrideAssetPath;
	FString FallbackAssetPath;
	bool bUsingOverride = false;
	bool bResolvedNonNull = false;
};

/// Per-HISM cull distance and instance telemetry (used by Phase 11B automation tests).
struct AETHERVALECLIENT_API FAethervaleHismCullConfig
{
	FName CategoryName = NAME_None;
	int32 StartCullDistanceCm = 0;
	int32 EndCullDistanceCm = 0;
	int32 WpoDisableDistanceCm = 0;
	int32 InstanceCount = 0;
	bool bUsingOverride = false;
};

/// Pre-M19 (Epic) state of one instanced mesh component, kept so presets can be switched live.
struct FAethervalePropGfxBaseline
{
	TWeakObjectPtr<UInstancedStaticMeshComponent> Comp;
	int32 StartCullCm = 0;
	int32 EndCullCm = 0;
	int32 WindCm = 0;
	bool bGroundCover = false;
	int32 InstancesPerProp = 0; // 0 = density never applies
	TArray<FTransform> Instances;
	float AppliedDensity = 1.0f;
};

/// Material binding audit record for each prop HISM / mesh component (used by Phase 11B regression tests).
struct AETHERVALECLIENT_API FAethervalePropMaterialAudit
{
	FName ComponentName = NAME_None;
	FString MaterialName;
	bool bHasNonNullMaterial = false;
	bool bIsWorldGridMaterial = false;
	bool bUsingOverride = false;
};

/// Deterministic, heightmap-grounded Zone 1 environment dressing actor using
/// UInstancedStaticMeshComponent for trees, boulders, shrubs, grass clumps,
/// and starter camp props with ADR-0012 soft override slots, LOD-ready meshes, and cull distances.
UCLASS()
class AETHERVALECLIENT_API AAethervaleZonePropsActor : public AActor
{
	GENERATED_BODY()

public:
	// ADR-0012 Section 2.1 canonical /Game/Props/SM_* override slots
	static constexpr const TCHAR* SlotPathTreeTrunk = TEXT("/Game/Props/SM_TreeTrunk.SM_TreeTrunk");
	static constexpr const TCHAR* SlotPathPineCanopy = TEXT("/Game/Props/SM_PineCanopy.SM_PineCanopy");
	static constexpr const TCHAR* SlotPathFoliageCluster = TEXT("/Game/Props/SM_FoliageCluster.SM_FoliageCluster");
	static constexpr const TCHAR* SlotPathBoulder = TEXT("/Game/Props/SM_Boulder.SM_Boulder");
	static constexpr const TCHAR* SlotPathWoodCrate = TEXT("/Game/Props/SM_WoodCrate.SM_WoodCrate");
	static constexpr const TCHAR* SlotPathGrassClump = TEXT("/Game/Props/SM_GrassClump.SM_GrassClump");
	static constexpr const TCHAR* SlotPathTent = TEXT("/Game/Props/SM_Tent.SM_Tent");
	static constexpr const TCHAR* SlotPathSignpost = TEXT("/Game/Props/SM_Signpost.SM_Signpost");
	static constexpr const TCHAR* SlotPathCampfire = TEXT("/Game/Props/SM_Campfire.SM_Campfire");
	static constexpr const TCHAR* SlotPathCampfireLogs = TEXT("/Game/Props/SM_CampfireLogs.SM_CampfireLogs");

	// Phase 14B: Zone 2 (Ashenwood Hollow) ProcThreeTree soft override slots (assets-zone2-v1)
	static constexpr const TCHAR* SlotPathZ2PineScots = TEXT("/Game/Props/Zone2/SM_Z2_Pine_Scots.SM_Z2_Pine_Scots");
	static constexpr const TCHAR* SlotPathZ2PineSubalpine = TEXT("/Game/Props/Zone2/SM_Z2_Pine_Subalpine.SM_Z2_Pine_Subalpine");
	static constexpr const TCHAR* SlotPathZ2FernSword = TEXT("/Game/Props/Zone2/SM_Z2_Fern_Sword.SM_Z2_Fern_Sword");
	static constexpr const TCHAR* SlotPathZ2BasaltColumnar = TEXT("/Game/Props/Zone2/SM_Z2_Basalt_Columnar.SM_Z2_Basalt_Columnar");
	static constexpr const TCHAR* SlotPathZ2BasaltRiver = TEXT("/Game/Props/Zone2/SM_Z2_Basalt_River.SM_Z2_Basalt_River");

	// ADR-0012 Section 2.2 per-category HISM cull distances (UE cm)
	static constexpr int32 TreeCullStartCm = 15000;     // 150 m
	static constexpr int32 TreeCullEndCm = 18000;       // 180 m
	static constexpr int32 BoulderCullStartCm = 12500;  // 125 m
	static constexpr int32 BoulderCullEndCm = 15000;    // 150 m
	static constexpr int32 CampPropCullStartCm = 10000; // 100 m
	static constexpr int32 CampPropCullEndCm = 12000;   // 120 m
	static constexpr int32 ShrubCullStartCm = 8500;     //  85 m
	static constexpr int32 ShrubCullEndCm = 11000;      // 110 m
	static constexpr int32 GrassCullStartCm = 3000;     //  30 m
	static constexpr int32 GrassCullEndCm = 4500;       //  45 m (ADR-0012: 35-50 m)

	// ADR-0016 Phase 15A: clamp wind WPO distance on forest ISMs to stop distant VSM page thrashing
	static constexpr int32 ForestWpoDisableDistanceCm = 4500;     // 45 m (canopy/trees)
	static constexpr int32 UnderstoryWpoDisableDistanceCm = 3500; // 35 m (ferns/shrubs/grass)

	AAethervaleZonePropsActor();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	bool BuildZoneProps();

	/// Applies per-preset foliage density, cull distances and wind cutoff (ADR-0020).
	void ApplyGraphicsSpec(const aethervale::gfx::FPresetSpec& Spec);
	bool SetZoneId(int32 NewZoneId);
	int32 GetZoneId() const { return ActiveZoneId; }
	void SetWorldTimeOfDay(float TimeOfDayHours);
	bool IsPropsBuilt() const { return bPropsBuilt; }

	FVector2D GetActivePortalWireLocation() const;
	FString GetActivePortalId() const;
	FString GetActivePortalDestinationName() const;
	UPointLightComponent* GetCampfireLight() const { return CampfireLight; }
	UPointLightComponent* GetPortalLight() const { return PortalLight; }

	/** M19.1: a targeted portal shows a "> Runestone Portal <" label above it. */
	void SetPortalTargeted(bool bInTargeted, int32 PortalIndex = 0);
	/** World-space bounds used to pick the portal under the cursor. */
	FBox GetPortalPickBounds(int32 PortalIndex = 0) const;

	/// Pure grounding helper: Z offset (UE cm) that puts a mesh's lowest point EmbedCm below the
	/// sampled terrain height. Works for center-pivoted primitives (MeshMinZ = -50) and
	/// bottom-pivoted authored meshes (MeshMinZ ~= 0) alike.
	static double ComputeGroundedZOffset(double MeshMinZ, double ScaleZ, double EmbedCm);

	/// Mesh-aware grounding: uses Mesh->GetBoundingBox().Min.Z when available, otherwise falls back
	/// to the legacy center-pivot offset.
	static double ComputeGroundZOffset(const UStaticMesh* Mesh, double ScaleZ, double EmbedCm, double FallbackCenterOffsetCm);

	/// Extra vertical embed (UE cm) needed to keep a prop's downhill edge seated into a sloped hillside.
	static double ComputeSlopeSinkCm(double SlopeDeg, double FootprintRadiusCm);

	/// Replaces the Kingsmarket geometry with a town generated from these colliders.
	void BuildKingsmarket(const TArray<FAethervaleTownCollider>& Colliders);
	const FAethervaleTownLayout& GetKingsmarketLayout() const { return TownLayout; }
	/// World transform of the instance that carries ColliderId's footprint.
	bool GetKingsmarketBodyTransform(const FString& ColliderId, FTransform& OutTransform) const;
	int32 GetKingsmarketInstanceCount() const;
	/// Keeps every roof and ceiling visible, including the building the player is inside.
	void UpdateKingsmarketRoofs(double WireX, double WireZ);
	bool IsKingsmarketRoofHidden(int32 BuildingIndex) const;
	const UInstancedStaticMeshComponent* GetKingsmarketRoof(int32 BuildingIndex) const;
	/// How many times a roof's visibility was actually changed back to visible (QA nit: no writes when nothing changed).
	int32 GetKingsmarketRoofVisibilityWrites() const;
	/// Resolves local architecture bindings and swaps in kit meshes when they load.
	void ApplyKingsmarketKit();
	/// Applies an explicit slot table (automation tests pass mock bindings).
	void ApplyKingsmarketKitSlots(const TArray<FAethervaleKitSlot>& Slots);
	TArray<FAethervaleKitSlot> ResolveKingsmarketKitSlots() const;
	const TArray<TObjectPtr<UPointLightComponent>>& GetKingsmarketLights() const { return TownLights; }
	const FAethervaleKitPlan& GetKingsmarketKitPlan() const { return TownKitPlan; }
	int32 GetKingsmarketKitMeshCount() const { return TownKitMeshes.Num(); }
	bool IsKingsmarketFallbackPartHidden(int32 PartIndex) const;

	const TArray<FAethervalePlacedPropRecord>& GetPlacedProps() const { return PlacedProps; }
	int32 GetPropCountByKind(EAethervalePropKind Kind) const;

	const TArray<FAethervalePropSlotStatus>& GetPropSlotStatuses() const { return PropSlotStatuses; }
	TArray<FAethervaleHismCullConfig> GetHismCullConfigs() const;
	TArray<FAethervalePropMaterialAudit> GetPropMaterialAudits() const;

	UInstancedStaticMeshComponent* GetPineTrunkHism() const { return PineTrunkHism; }
	UInstancedStaticMeshComponent* GetPineCanopyLowerHism() const { return PineCanopyLowerHism; }
	UInstancedStaticMeshComponent* GetShrubHism() const { return ShrubHism; }
	UInstancedStaticMeshComponent* GetBoulderHism() const { return BoulderHism; }
	UInstancedStaticMeshComponent* GetGrassClumpHism() const { return GrassClumpHism; }
	UInstancedStaticMeshComponent* GetCampCrateHism() const { return CampCrateHism; }
	UInstancedStaticMeshComponent* GetCampTentHism() const { return CampTentHism; }
	UInstancedStaticMeshComponent* GetCampSignpostHism() const { return CampSignpostHism; }
	UInstancedStaticMeshComponent* GetCampfireLogsHism() const { return CampfireLogsHism; }
	UStaticMeshComponent* GetCampfireFlameMesh() const { return CampfireFlameMesh; }

private:
	UStaticMesh* ResolvePropSlot(
		FName SlotName,
		const TCHAR* OverridePath,
		const TCHAR* FallbackPath,
		bool& bOutUsingOverride);

	UInstancedStaticMeshComponent* CreateHism(
		const TCHAR* Name,
		UStaticMesh* Mesh,
		bool bUsingOverride,
		const FLinearColor& TintColor,
		bool bCastShadow,
		int32 StartCullDistanceCm,
		int32 EndCullDistanceCm,
		int32 WpoDisableDistanceCm = 0);

	void BuildStarterCamp(
		const aethervale::FHeightmapSampler& Sampler,
		UStaticMesh* CampfireMesh,
		bool bCampfireUsingOverride,
		bool bCampfireLogsUsingOverride,
		bool bSignpostUsingOverride,
		bool bTentUsingOverride);

	void BuildRunestonePortal(
		const aethervale::FHeightmapSampler& Sampler,
		double WireX,
		double WireZ,
		const FLinearColor& GlowColor,
		bool bSecondary = false);

	void BuildZone2Landmarks(
		const aethervale::FHeightmapSampler& Sampler,
		UStaticMesh* CampfireMesh,
		bool bCampfireUsingOverride,
		bool bCampfireLogsUsingOverride);

	void ClearKingsmarket();
	void BuildKingsmarketZone(const aethervale::FHeightmapSampler& Sampler, UStaticMesh* CampfireMesh);

	UPROPERTY(Transient)
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> TownMeshes;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> TownRoofs;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UPointLightComponent>> TownLights;
	FAethervaleTownLayout TownLayout;
	TMap<FString, TPair<int32, int32>> TownBodies; // collider id -> (TownMeshes index, instance index)
	TArray<TPair<int32, int32>> TownPartInstances; // part index -> (TownMeshes index, instance); roofs use -(roof + 1)
	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> TownKitMeshes;
	FAethervaleKitPlan TownKitPlan;
	UPROPERTY(Transient)
	mutable TMap<FString, TObjectPtr<UStaticMesh>> LoadedKitMeshes;
	int32 TownRoofVisibilityWrites = 0;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USceneComponent> PropsRoot;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> PineTrunkHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> PineCanopyLowerHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> PineCanopyUpperHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> OakTrunkHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> OakCanopyHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> BoulderHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> ShrubHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> GrassClumpHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> CampWoodHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> CampCrateHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> CampStoneHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> CampTentHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> CampSignpostHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UInstancedStaticMeshComponent> CampfireLogsHism;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> CampfireFlameMesh;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UPointLightComponent> CampfireLight;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> PortalCoreMesh;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> PortalRingMesh;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UPointLightComponent> PortalLight;

	UPROPERTY(Transient)
	TObjectPtr<class UAethervaleScreenLabelComponent> PortalTargetLabel;

	/** Glow of the additional portals in Zones 1 and 2 (the default portal keeps the shared meshes). */
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> SecondaryPortalCoreMesh;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> SecondaryPortalRingMesh;

	UPROPERTY(Transient)
	TObjectPtr<UPointLightComponent> SecondaryPortalLight;

	/** Ground position of each portal in the current zone, in GetZonePortals order. */
	TArray<FVector> PortalBases;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> BaseShapeMat;

	void CaptureGraphicsBaseline();
	TArray<FAethervalePropGfxBaseline> GfxBaselines;
	aethervale::gfx::FPresetSpec GfxSpec;
	bool bHasGfxSpec = false;

	TArray<FAethervalePlacedPropRecord> PlacedProps;
	TArray<FAethervalePropSlotStatus> PropSlotStatuses;
	FVector CampfireBaseScale = FVector(0.45f, 0.45f, 0.72f);
	int32 ActiveZoneId = 1;
	float WorldTimeOfDayHours = 18.5f;
	float NightLightFactor = 0.35f;
	float FlickerTime = 0.0f;
	bool bPropsBuilt = false;
	bool bPineTrunkOverride = false;
	bool bPineCanopyOverride = false;
	bool bFoliageOverride = false;
	bool bCampfireOverride = false;
	bool bBoulderOverride = false;
	bool bGrassOverride = false;
	bool bCampCrateOverride = false;
	bool bCampTentOverride = false;
	bool bCampSignpostOverride = false;
	bool bCampfireLogsOverride = false;
};
