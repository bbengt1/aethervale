#include "AethervaleZonePropsActor.h"

#include "AethervaleScreenLabelComponent.h"
#include "UI/AethervaleMinimap.h"

#include "AethervaleTerrainActor.h"
#include "AethervaleCollision.h"
#include "AethervaleAtmosphereActor.h"
#include "AethervaleFabAssetRegistry.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/SoftObjectPtr.h"

#include "AethervaleCoords.h"
#include "BiomeScatter.h"
#include "HeightmapSampler.h"

namespace
{
	/// Null-safe soft-object loader that checks package existence before synchronous load so
	/// headless CI without external asset packs produces zero missing-asset warnings or errors.
	UStaticMesh* LoadOptionalMeshOrFallback(
		const TCHAR* OptionalPath,
		const TCHAR* FallbackPath,
		bool& bOutUsingOverride)
	{
		bOutUsingOverride = false;
		if (OptionalPath && FCString::Strlen(OptionalPath) > 0)
		{
			const FSoftObjectPath SoftPath(OptionalPath);
			const FString LongPackageName = SoftPath.GetLongPackageName();
			if (!LongPackageName.IsEmpty() && FPackageName::DoesPackageExist(LongPackageName))
			{
				TSoftObjectPtr<UStaticMesh> OptionalSoft(SoftPath);
				if (UStaticMesh* Optional = OptionalSoft.LoadSynchronous())
				{
					bOutUsingOverride = true;
					return Optional;
				}
			}
		}

		if (FallbackPath && FCString::Strlen(FallbackPath) > 0)
		{
			TSoftObjectPtr<UStaticMesh> FallbackSoft{FSoftObjectPath(FallbackPath)};
			return FallbackSoft.LoadSynchronous();
		}
		return nullptr;
	}

	bool IsMissingOrWorldGridMaterial(const UMaterialInterface* Mat)
	{
		if (!Mat)
		{
			return true;
		}
		const FString MatName = Mat->GetName();
		return MatName.Contains(TEXT("WorldGridMaterial"));
	}
}

AAethervaleZonePropsActor::AAethervaleZonePropsActor()
{
	PrimaryActorTick.bCanEverTick = true;

	PropsRoot = CreateDefaultSubobject<USceneComponent>(TEXT("PropsRoot"));
	SetRootComponent(PropsRoot);

	CampfireFlameMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("CampfireFlameMesh"));
	CampfireFlameMesh->SetupAttachment(PropsRoot);
	CampfireFlameMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	CampfireFlameMesh->SetCastShadow(false);
	CampfireFlameMesh->LDMaxDrawDistance = static_cast<float>(CampPropCullEndCm);

	CampfireLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("CampfireLight"));
	CampfireLight->SetupAttachment(PropsRoot);
	CampfireLight->SetLightColor(FLinearColor(1.0f, 0.56f, 0.18f));
	CampfireLight->SetIntensity(3600.0f);
	CampfireLight->SetAttenuationRadius(1150.0f);
	CampfireLight->SetSourceRadius(18.0f);
	CampfireLight->SetCastShadows(true);

	PortalCoreMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("PortalCoreMesh"));
	PortalCoreMesh->SetupAttachment(PropsRoot);
	PortalCoreMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	PortalCoreMesh->SetCastShadow(false);

	PortalRingMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("PortalRingMesh"));
	PortalRingMesh->SetupAttachment(PropsRoot);
	PortalRingMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	PortalRingMesh->SetCastShadow(true);

	PortalLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("PortalLight"));
	PortalLight->SetupAttachment(PropsRoot);
	PortalLight->SetLightColor(FLinearColor(0.24f, 0.88f, 0.80f));
	PortalLight->SetIntensity(4200.0f);
	PortalLight->SetAttenuationRadius(1400.0f);
	PortalLight->SetSourceRadius(28.0f);
	PortalLight->SetCastShadows(false);
}


double AAethervaleZonePropsActor::ComputeGroundedZOffset(double MeshMinZ, double ScaleZ, double EmbedCm)
{
	if (!FMath::IsFinite(MeshMinZ) || !FMath::IsFinite(ScaleZ) || !FMath::IsFinite(EmbedCm))
	{
		return 0.0;
	}
	// Instance Z is the mesh pivot; the mesh bottom sits at PivotZ + MeshMinZ * ScaleZ.
	// Solving for bottom == GroundZ - EmbedCm gives PivotZ = GroundZ - MeshMinZ * ScaleZ - EmbedCm.
	return -MeshMinZ * ScaleZ - FMath::Max(0.0, EmbedCm);
}

double AAethervaleZonePropsActor::ComputeGroundZOffset(
	const UStaticMesh* Mesh,
	double ScaleZ,
	double EmbedCm,
	double FallbackCenterOffsetCm)
{
	if (Mesh)
	{
		const FBox Box = Mesh->GetBoundingBox();
		if (Box.IsValid != 0)
		{
			return ComputeGroundedZOffset(static_cast<double>(Box.Min.Z), ScaleZ, EmbedCm);
		}
	}
	return FallbackCenterOffsetCm;
}

double AAethervaleZonePropsActor::ComputeSlopeSinkCm(double SlopeDeg, double FootprintRadiusCm)
{
	const double ClampedSlopeDeg = FMath::Clamp(SlopeDeg, 0.0, 45.0);
	if (ClampedSlopeDeg <= 0.5 || FootprintRadiusCm <= 0.0)
	{
		return 0.0;
	}
	return FMath::Tan(FMath::DegreesToRadians(ClampedSlopeDeg)) * FootprintRadiusCm;
}

namespace
{
	/// Terrain height (UE cm) at a planar offset from a sampled wire anchor. Offset props (second crate,
	/// campfire ring stones, portal pillars) must follow the slope at their own (X, Y) instead of
	/// inheriting the anchor prop's height, otherwise their downhill edge floats.
	/// ADR-0009: UE.X = -WireZ * 100, UE.Y = WireX * 100.
	double SampleGroundZAtUeOffset(
		const aethervale::FHeightmapSampler& Sampler,
		double AnchorWireX,
		double AnchorWireZ,
		double OffsetUeXCm,
		double OffsetUeYCm)
	{
		const double WireX = AnchorWireX + OffsetUeYCm * 0.01;
		const double WireZ = AnchorWireZ - OffsetUeXCm * 0.01;
		return Sampler.HeightAtWireMeters(WireX, WireZ) * 100.0;
	}

	double MeshMaxZOr(const UStaticMesh* Mesh, double FallbackMaxZ)
	{
		if (Mesh)
		{
			const FBox Box = Mesh->GetBoundingBox();
			if (Box.IsValid != 0)
			{
				return static_cast<double>(Box.Max.Z);
			}
		}
		return FallbackMaxZ;
	}
}

void AAethervaleZonePropsActor::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	if (!bPropsBuilt)
	{
		BuildZoneProps();
	}
}

void AAethervaleZonePropsActor::BeginPlay()
{
	Super::BeginPlay();
	if (!bPropsBuilt)
	{
		BuildZoneProps();
	}
}

static void ResolveFabPropTuning(
	const TCHAR* FabSlotId,
	double& OutScaleMult,
	int32& OutWpoDisableDistanceCm,
	bool& OutHasLocalFabBinding)
{
	OutScaleMult = 1.0;
	OutWpoDisableDistanceCm = 0;
	OutHasLocalFabBinding = false;
	if (!FabSlotId || !*FabSlotId)
	{
		return;
	}
	const aethervale::FLocalFabBinding* Binding = FAethervaleFabAssetRegistry::Get().FindBinding(FString(FabSlotId));
	if (!Binding || Binding->asset_path.empty())
	{
		return;
	}
	OutHasLocalFabBinding = true;
	OutScaleMult = FMath::Clamp(Binding->scale_multiplier, 0.05, 10.0);
	OutWpoDisableDistanceCm = FMath::Max(0, Binding->wpo_disable_distance_cm);
}

UStaticMesh* AAethervaleZonePropsActor::ResolvePropSlot(
	FName SlotName,
	const TCHAR* OverridePath,
	const TCHAR* FallbackPath,
	bool& bOutUsingOverride)
{
	// ADR-0017 Phase 16A: Tier 1 Local AAA Fab override check before Tier 2 CC0 / Tier 3 Engine fallback.
	FString FabSlotId;
	if (SlotName == TEXT("SM_Z2_Pine_Scots"))
	{
		FabSlotId = (ActiveZoneId == 2) ? TEXT("z2_pine_scots") : TEXT("z1_pine_tree");
	}
	else if (SlotName == TEXT("SM_PineCanopy"))
	{
		FabSlotId = TEXT("z1_pine_tree");
	}
	else if (SlotName == TEXT("SM_Z2_Pine_Subalpine"))
	{
		FabSlotId = TEXT("z2_pine_subalpine");
	}
	else if (SlotName == TEXT("SM_FoliageCluster"))
	{
		FabSlotId = TEXT("z1_oak_tree");
	}
	else if (SlotName == TEXT("SM_Z2_Fern_Sword"))
	{
		FabSlotId = (ActiveZoneId == 2) ? TEXT("z2_fern_sword") : TEXT("z1_shrub");
	}
	else if (SlotName == TEXT("SM_Shrub"))
	{
		FabSlotId = TEXT("z1_shrub");
	}
	else if (SlotName == TEXT("SM_Boulder"))
	{
		FabSlotId = TEXT("boulder");
	}
	else if (SlotName == TEXT("SM_Z2_Basalt_Columnar"))
	{
		FabSlotId = TEXT("z2_basalt_columnar");
	}
	else if (SlotName == TEXT("SM_Z2_Basalt_River"))
	{
		FabSlotId = TEXT("z2_basalt_river");
	}
	else if (SlotName == TEXT("SM_WoodCrate"))
	{
		FabSlotId = TEXT("wood_crate");
	}
	else if (SlotName == TEXT("SM_GrassClump"))
	{
		FabSlotId = TEXT("z1_grass_clump");
	}

	UStaticMesh* Resolved = nullptr;
	FString EffectiveOverridePath = OverridePath ? OverridePath : TEXT("");
	bOutUsingOverride = false;
	if (!FabSlotId.IsEmpty())
	{
		FString LocalFabPath;
		if (UStaticMesh* FabMesh = FAethervaleFabAssetRegistry::Get().TryLoadLocalFabStaticMesh(FabSlotId, &LocalFabPath))
		{
			Resolved = FabMesh;
			EffectiveOverridePath = MoveTemp(LocalFabPath);
			bOutUsingOverride = true;
		}
	}
	if (!Resolved)
	{
		Resolved = LoadOptionalMeshOrFallback(OverridePath, FallbackPath, bOutUsingOverride);
	}

	FAethervalePropSlotStatus Status;
	Status.SlotName = SlotName;
	Status.OverrideAssetPath = MoveTemp(EffectiveOverridePath);
	Status.FallbackAssetPath = FallbackPath ? FallbackPath : TEXT("");
	Status.bUsingOverride = bOutUsingOverride;
	Status.bResolvedNonNull = (Resolved != nullptr);
	PropSlotStatuses.Add(MoveTemp(Status));

	return Resolved;
}

UInstancedStaticMeshComponent* AAethervaleZonePropsActor::CreateHism(
	const TCHAR* Name,
	UStaticMesh* Mesh,
	bool bUsingOverride,
	const FLinearColor& TintColor,
	bool bCastShadow,
	int32 StartCullDistanceCm,
	int32 EndCullDistanceCm,
	int32 WpoDisableDistanceCm)
{
	// ADR-0016 Phase 15A: use UInstancedStaticMeshComponent (ISM) so Nanite handles GPU cluster LOD natively.
	UInstancedStaticMeshComponent* Hism = FindObject<UInstancedStaticMeshComponent>(this, Name);
	const bool bReused = (Hism != nullptr);
	if (!Hism)
	{
		Hism = NewObject<UInstancedStaticMeshComponent>(this, Name);
	}
	if (!Hism)
	{
		return nullptr;
	}
	if (bReused)
	{
		Hism->ClearInstances();
	}
	else
	{
		Hism->SetupAttachment(PropsRoot);
	}

	Hism->SetStaticMesh(Mesh);
	Hism->SetCastShadow(bCastShadow);
	Hism->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Hism->SetCullDistances(StartCullDistanceCm, EndCullDistanceCm);
	Hism->WorldPositionOffsetDisableDistance = FMath::Max(0, WpoDisableDistanceCm);
	if (!bReused && GetWorld())
	{
		Hism->RegisterComponent();
	}

	// Apply tinted BasicShapeMaterial on primitive fallbacks OR as a safety net when an override
	// mesh lacks a valid material (e.g. WorldGridMaterial checkerboard).
	const UMaterialInterface* ExistingMat = Hism->GetMaterial(0);
	const bool bNeedsFallbackMat = !bUsingOverride || IsMissingOrWorldGridMaterial(ExistingMat);
	if (bNeedsFallbackMat && BaseShapeMat)
	{
		if (UMaterialInstanceDynamic* DynMat = UMaterialInstanceDynamic::Create(BaseShapeMat, this))
		{
			DynMat->SetVectorParameterValue(TEXT("Color"), TintColor);
			const int32 NumMats = FMath::Max(1, Hism->GetNumMaterials());
			for (int32 SlotIdx = 0; SlotIdx < NumMats; ++SlotIdx)
			{
				Hism->SetMaterial(SlotIdx, DynMat);
			}
		}
	}

	return Hism;
}

void AAethervaleZonePropsActor::BuildStarterCamp(
	const aethervale::FHeightmapSampler& Sampler,
	UStaticMesh* CampfireMesh,
	bool bCampfireUsingOverride,
	bool bCampfireLogsUsingOverride,
	bool bSignpostUsingOverride,
	bool bTentUsingOverride)
{
	auto SampleWorldBase = [&Sampler](double WireX, double WireZ, double& OutGroundY) -> FVector
	{
		OutGroundY = Sampler.HeightAtWireMeters(WireX, WireZ);
		const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos({WireX, OutGroundY, WireZ});
		return FVector(UePos.x, UePos.y, UePos.z);
	};

	// 1. Starter Campfire at wire (-1.2, -5.2) — clear of (0,0) spawn, Captain Aldric (-4.5, -3.5), and Merchant Mara (4.5, -3.5).
	{
		constexpr double FireX = -1.2;
		constexpr double FireZ = -5.2;
		double GroundY = 0.0;
		const FVector FireBase = SampleWorldBase(FireX, FireZ, GroundY);
		PlacedProps.Add({EAethervalePropKind::CampLandmark, FireX, FireZ, GroundY, FireBase});

		// Ring of 8 river stones seated flush around the fire pit
		constexpr int32 StoneCount = 8;
		const UStaticMesh* StoneMesh = CampStoneHism ? CampStoneHism->GetStaticMesh() : nullptr;
		const double StoneZOffset = ComputeGroundZOffset(StoneMesh, 0.16, 4.0, bBoulderOverride ? -4.0 : 8.0);
		for (int32 i = 0; i < StoneCount; ++i)
		{
			const double Angle = (2.0 * PI * static_cast<double>(i)) / static_cast<double>(StoneCount);
			const double Dx = FMath::Cos(Angle) * 64.0;
			const double Dy = FMath::Sin(Angle) * 64.0;
			const double StoneGroundZ = SampleGroundZAtUeOffset(Sampler, FireX, FireZ, Dx, Dy);
			const FTransform StoneXf(
				FRotator(0.0, static_cast<double>(i) * 45.0, 0.0),
				FVector(FireBase.X + Dx, FireBase.Y + Dy, StoneGroundZ + StoneZOffset),
				FVector(0.28, 0.22, 0.16));
			if (CampStoneHism)
			{
				CampStoneHism->AddInstance(StoneXf);
			}
		}

		// Crossed charred firewood logs (or single authored SM_CampfireLogs bundle)
		if (CampfireLogsHism)
		{
			if (bCampfireLogsUsingOverride)
			{
				CampfireLogsHism->AddInstance(FTransform(
					FRotator(0.0, 25.0, 0.0),
					FireBase + FVector(0.0, 0.0, 6.0),
					FVector(1.0, 1.0, 1.0)));
			}
			else
			{
				CampfireLogsHism->AddInstance(FTransform(FRotator(18.0, 25.0, 80.0), FireBase + FVector(0.0, 0.0, 14.0), FVector(0.12, 0.12, 0.85)));
				CampfireLogsHism->AddInstance(FTransform(FRotator(-16.0, 115.0, 82.0), FireBase + FVector(0.0, 0.0, 16.0), FVector(0.12, 0.12, 0.85)));
				CampfireLogsHism->AddInstance(FTransform(FRotator(14.0, 205.0, 78.0), FireBase + FVector(0.0, 0.0, 15.0), FVector(0.11, 0.11, 0.80)));
			}
		}

		// Flame core + warm flickering point light
		if (CampfireFlameMesh)
		{
			if (CampfireMesh)
			{
				CampfireFlameMesh->SetStaticMesh(CampfireMesh);
			}
			CampfireBaseScale = bCampfireUsingOverride
				? FVector(1.0f, 1.0f, 1.0f)
				: FVector(0.45f, 0.45f, 0.72f);
			CampfireFlameMesh->SetWorldLocation(FireBase + FVector(0.0, 0.0, bCampfireUsingOverride ? 6.0 : 36.0));
			CampfireFlameMesh->SetWorldScale3D(CampfireBaseScale);
			const bool bFlameNeedsFallback = !bCampfireUsingOverride || IsMissingOrWorldGridMaterial(CampfireFlameMesh->GetMaterial(0));
			if (bFlameNeedsFallback && BaseShapeMat)
			{
				if (UMaterialInstanceDynamic* FlameMat = UMaterialInstanceDynamic::Create(BaseShapeMat, this))
				{
					FlameMat->SetVectorParameterValue(TEXT("Color"), FLinearColor(1.0f, 0.45f, 0.08f, 1.0f));
					CampfireFlameMesh->SetMaterial(0, FlameMat);
				}
			}
		}

		if (CampfireLight)
		{
			CampfireLight->SetWorldLocation(FireBase + FVector(0.0, 0.0, 95.0));
		}
	}

	// 2. Wooden Signpost at wire (6.4, 1.6) beside the east/south crossroads, clear of Merchant Mara (4.5, -3.5).
	{
		constexpr double SignX = 6.4;
		constexpr double SignZ = 1.6;
		double GroundY = 0.0;
		const FVector SignBase = SampleWorldBase(SignX, SignZ, GroundY);
		PlacedProps.Add({EAethervalePropKind::CampLandmark, SignX, SignZ, GroundY, SignBase});

		if (CampSignpostHism)
		{
			if (bSignpostUsingOverride)
			{
				CampSignpostHism->AddInstance(FTransform(
					FRotator(0.0, 15.0, 0.0),
					SignBase,
					FVector(1.0, 1.0, 1.0)));
			}
			else
			{
				// Upright post (240 cm tall) + directional sign planks
				CampSignpostHism->AddInstance(FTransform(FRotator::ZeroRotator, SignBase + FVector(0.0, 0.0, 120.0), FVector(0.16, 0.16, 2.40)));
				CampSignpostHism->AddInstance(FTransform(FRotator(0.0, 42.0, 0.0), SignBase + FVector(28.0, 22.0, 205.0), FVector(0.95, 0.08, 0.22)));
				CampSignpostHism->AddInstance(FTransform(FRotator(0.0, -38.0, 0.0), SignBase + FVector(-22.0, -24.0, 178.0), FVector(0.88, 0.08, 0.20)));
			}
		}
	}

	// 3. Camp Supply Crates at wire (-4.8, 2.6)
	{
		constexpr double CrateX = -4.8;
		constexpr double CrateZ = 2.6;
		double GroundY = 0.0;
		const FVector CrateBase = SampleWorldBase(CrateX, CrateZ, GroundY);
		PlacedProps.Add({EAethervalePropKind::CampLandmark, CrateX, CrateZ, GroundY, CrateBase});

		if (CampCrateHism)
		{
			const UStaticMesh* CrateMesh = CampCrateHism->GetStaticMesh();
			if (bCampCrateOverride)
			{
				double StackedZ = 34.0;
				if (CrateMesh)
				{
					const double MeshHeight = CrateMesh->GetBoundingBox().GetSize().Z;
					if (MeshHeight > 10.0)
					{
						StackedZ = MeshHeight - 3.0;
					}
				}
				const double CrateGroundOffsetZ = ComputeGroundZOffset(CrateMesh, 1.0, 2.0, -2.0);
				const double Crate2Z = ComputeGroundZOffset(CrateMesh, 0.82, 4.0, -2.0);
				const double Ground2Z = SampleGroundZAtUeOffset(Sampler, CrateX, CrateZ, 96.0, -32.0);
				CampCrateHism->AddInstance(FTransform(FRotator(0.0, 18.0, 0.0), CrateBase + FVector(0.0, 0.0, CrateGroundOffsetZ), FVector(1.0, 1.0, 1.0)));
				CampCrateHism->AddInstance(FTransform(FRotator(0.0, -26.0, 0.0), FVector(CrateBase.X + 96.0, CrateBase.Y - 32.0, Ground2Z + Crate2Z), FVector(0.82, 0.82, 0.82)));
				CampCrateHism->AddInstance(FTransform(FRotator(0.0, 7.0, 0.0), CrateBase + FVector(6.0, -4.0, StackedZ), FVector(0.68, 0.68, 0.68)));
			}
			else
			{
				const double CrateGroundOffsetZ = ComputeGroundZOffset(CrateMesh, 0.84, 0.0, 42.0);
				const double Crate2Z = ComputeGroundZOffset(CrateMesh, 0.68, 0.0, 34.0);
				const double Ground2Z = SampleGroundZAtUeOffset(Sampler, CrateX, CrateZ, 92.0, -32.0);
				CampCrateHism->AddInstance(FTransform(FRotator(0.0, 18.0, 0.0), CrateBase + FVector(0.0, 0.0, CrateGroundOffsetZ), FVector(0.84, 0.84, 0.84)));
				CampCrateHism->AddInstance(FTransform(FRotator(0.0, -26.0, 0.0), FVector(CrateBase.X + 92.0, CrateBase.Y - 32.0, Ground2Z + Crate2Z), FVector(0.68, 0.68, 0.68)));
				CampCrateHism->AddInstance(FTransform(FRotator(0.0, 7.0, 0.0), CrateBase + FVector(6.0, -4.0, 108.0), FVector(0.56, 0.56, 0.52)));
			}
		}
	}

	// 4. Camp A-Frame Canvas Shelter at wire (-6.6, -1.2) facing the campfire
	{
		constexpr double TentX = -6.6;
		constexpr double TentZ = -1.2;
		double GroundY = 0.0;
		const FVector TentBase = SampleWorldBase(TentX, TentZ, GroundY);
		PlacedProps.Add({EAethervalePropKind::CampLandmark, TentX, TentZ, GroundY, TentBase});

		if (CampTentHism)
		{
			if (bTentUsingOverride)
			{
				CampTentHism->AddInstance(FTransform(
					FRotator(0.0, 20.0, 0.0),
					TentBase,
					FVector(1.0, 1.0, 1.0)));
			}
			else
			{
				// Two angled canvas roof panels forming an A-frame tent
				CampTentHism->AddInstance(FTransform(FRotator(0.0, 20.0, 38.0), TentBase + FVector(-48.0, -18.0, 96.0), FVector(2.35, 0.08, 2.05)));
				CampTentHism->AddInstance(FTransform(FRotator(0.0, 20.0, -38.0), TentBase + FVector(48.0, 18.0, 96.0), FVector(2.35, 0.08, 2.05)));
			}
		}
		if (!bTentUsingOverride && CampWoodHism)
		{
			// Front & rear ridge poles for primitive A-frame fallback
			CampWoodHism->AddInstance(FTransform(FRotator(0.0, 20.0, 0.0), TentBase + FVector(105.0, 38.0, 96.0), FVector(0.10, 0.10, 1.92)));
			CampWoodHism->AddInstance(FTransform(FRotator(0.0, 20.0, 0.0), TentBase + FVector(-105.0, -38.0, 96.0), FVector(0.10, 0.10, 1.92)));
		}
	}
}

bool AAethervaleZonePropsActor::SetZoneId(int32 NewZoneId)
{
	const int32 ClampedZone = FAethervaleZones::Resolve(NewZoneId);
	if (ActiveZoneId == ClampedZone && bPropsBuilt)
	{
		return true;
	}
	ActiveZoneId = ClampedZone;
	bPropsBuilt = false;
	return BuildZoneProps();
}

void AAethervaleZonePropsActor::SetWorldTimeOfDay(float TimeOfDayHours)
{
	WorldTimeOfDayHours = FMath::Fmod(FMath::Fmod(TimeOfDayHours, 24.0f) + 24.0f, 24.0f);
	NightLightFactor = AAethervaleAtmosphereActor::EvaluateNightLightFactor(WorldTimeOfDayHours);
	if (CampfireLight)
	{
		const float BaseIntensity = (ActiveZoneId == 2) ? 3200.0f : 3600.0f;
		CampfireLight->SetIntensity(BaseIntensity * FMath::Lerp(0.55f, 1.85f, NightLightFactor));
	}
	if (PortalLight)
	{
		PortalLight->SetIntensity(4200.0f * FMath::Lerp(0.75f, 1.65f, NightLightFactor));
	}
	if (SecondaryPortalLight)
	{
		SecondaryPortalLight->SetIntensity(4200.0f * FMath::Lerp(0.75f, 1.65f, NightLightFactor));
	}
}

FVector2D AAethervaleZonePropsActor::GetActivePortalWireLocation() const
{
	if (ActiveZoneId == FAethervaleZones::Kingsmarket) { return FAethervaleKingsmarket::GetPortals()[0].WireXZ; }
	return (ActiveZoneId == 2) ? FVector2D(-14.0, 12.0) : FVector2D(58.0, -52.0);
}

void AAethervaleZonePropsActor::SetPortalTargeted(bool bInTargeted, int32 PortalIndex)
{
	if (!bInTargeted)
	{
		if (PortalTargetLabel)
		{
			PortalTargetLabel->SetVisibility(false);
		}
		return;
	}
	if (!PortalTargetLabel)
	{
		PortalTargetLabel = NewObject<UAethervaleScreenLabelComponent>(this, TEXT("PortalTargetLabel"));
		if (!PortalTargetLabel)
		{
			return;
		}
		PortalTargetLabel->SetupAttachment(GetRootComponent());
		PortalTargetLabel->RegisterComponent();
	}
	FVector Base = PortalLight ? PortalLight->GetComponentLocation() : GetActorLocation();
	FString DestName = GetActivePortalDestinationName();
	const TArray<FAethervaleTownPortal>& Portals = FAethervaleKingsmarket::GetZonePortals(ActiveZoneId);
	if (Portals.IsValidIndex(PortalIndex))
	{
		DestName = FAethervaleMapProjection::GetZoneDisplayName(Portals[PortalIndex].ToZoneId);
		if (PortalBases.IsValidIndex(PortalIndex))
		{
			Base = PortalBases[PortalIndex] + FVector(0.0, 0.0, 185.0);
		}
	}
	PortalTargetLabel->SetWorldLocation(Base + FVector(0.0, 0.0, 160.0));
	const float UiScale = FMath::Clamp(UAethervaleScreenLabelComponent::GetInterfaceUiScale(), 0.75f, 1.5f);
	PortalTargetLabel->SetLabel(
		FString::Printf(TEXT("> Runestone Portal -> %s <"), *DestName),
		FColor(255, 236, 120),
		FMath::Max(11, FMath::RoundToInt(14.0f * UiScale)));
	PortalTargetLabel->SetVisibility(true);
}

FBox AAethervaleZonePropsActor::GetPortalPickBounds(int32 PortalIndex) const
{
	FBox Bounds(ForceInit);
	if (PortalIndex != 0)
	{
		const TArray<FAethervaleTownPortal>& Portals = FAethervaleKingsmarket::GetZonePortals(ActiveZoneId);
		if (PortalIndex > 0 && Portals.IsValidIndex(PortalIndex) && PortalBases.IsValidIndex(PortalIndex))
		{
			const FVector B = PortalBases[PortalIndex];
			Bounds = FBox(B + FVector(-170.0, -170.0, 0.0), B + FVector(170.0, 170.0, 300.0));
		}
		return Bounds;
	}
	if (PortalRingMesh)
	{
		Bounds += PortalRingMesh->Bounds.GetBox();
	}
	if (PortalCoreMesh)
	{
		Bounds += PortalCoreMesh->Bounds.GetBox();
	}
	if (!Bounds.IsValid && PortalLight)
	{
		const FVector C = PortalLight->GetComponentLocation();
		Bounds = FBox(C - FVector(150.0, 150.0, 200.0), C + FVector(150.0, 150.0, 200.0));
	}
	return Bounds;
}

FString AAethervaleZonePropsActor::GetActivePortalId() const
{
	if (ActiveZoneId == FAethervaleZones::Kingsmarket) { return FAethervaleKingsmarket::GetPortals()[0].Id; }
	return (ActiveZoneId == 2) ? TEXT("portal_z2_to_z1") : TEXT("portal_z1_to_z2");
}

FString AAethervaleZonePropsActor::GetActivePortalDestinationName() const
{
	if (ActiveZoneId == FAethervaleZones::Kingsmarket) { return TEXT("Aethervale Meadow"); }
	return (ActiveZoneId == 2) ? TEXT("Aethervale Meadow") : TEXT("Ashenwood Hollow");
}

void AAethervaleZonePropsActor::BuildRunestonePortal(
	const aethervale::FHeightmapSampler& Sampler,
	double WireX,
	double WireZ,
	const FLinearColor& GlowColor,
	bool bSecondary)
{
	const double GroundY = Sampler.HeightAtWireMeters(WireX, WireZ);
	const aethervale::UnrealVec3 Base = aethervale::FAethervaleCoords::WireToUnrealPos({WireX, GroundY, WireZ});
	const FVector PortalBase(Base.x, Base.y, Base.z);
	PlacedProps.Add({EAethervalePropKind::CampLandmark, WireX, WireZ, GroundY, PortalBase});
	PortalBases.Add(PortalBase);

	if (CampStoneHism)
	{
		// CampStoneHism is a center-pivoted sphere/cube fallback in Zone 1 but the bottom-pivoted
		// SM_Z2_Basalt_River in Zone 2, so every Z offset is derived from the actual mesh bounds.
		const UStaticMesh* StoneMesh = CampStoneHism->GetStaticMesh();
		constexpr double PillarScaleZ = 3.20;
		constexpr double PillarEmbedCm = 8.0;
		const double PillarZOffset = ComputeGroundZOffset(StoneMesh, PillarScaleZ, PillarEmbedCm, 155.0);
		const double PillarMaxZ = MeshMaxZOr(StoneMesh, 50.0);

		double LowestPillarTopZ = TNumericLimits<double>::Max();
		const double PillarOffsetsX[2] = { -145.0, 145.0 };
		const double PillarYaws[2] = { 12.0, -12.0 };
		for (int32 i = 0; i < 2; ++i)
		{
			const double PillarGroundZ = SampleGroundZAtUeOffset(Sampler, WireX, WireZ, PillarOffsetsX[i], 0.0);
			const double PillarOriginZ = PillarGroundZ + PillarZOffset;
			CampStoneHism->AddInstance(FTransform(
				FRotator(0.0, PillarYaws[i], 0.0),
				FVector(PortalBase.X + PillarOffsetsX[i], PortalBase.Y, PillarOriginZ),
				FVector(0.68, 0.62, PillarScaleZ)));
			LowestPillarTopZ = FMath::Min(LowestPillarTopZ, PillarOriginZ + PillarMaxZ * PillarScaleZ);
		}

		// Lintel rests on the shorter pillar top, overlapping it by ~12 cm so it never floats above
		// or clips through the pillars regardless of pivot or slope.
		constexpr double LintelScaleZ = 0.55;
		constexpr double LintelOverlapCm = 12.0;
		double LintelBottomLocalZ = -50.0 * LintelScaleZ; // center-pivot fallback: bottom is 27.5 cm below pivot
		if (StoneMesh)
		{
			const FBox StoneBox = StoneMesh->GetBoundingBox();
			if (StoneBox.IsValid != 0)
			{
				LintelBottomLocalZ = static_cast<double>(StoneBox.Min.Z) * LintelScaleZ;
			}
		}
		const double LintelOriginZ = LowestPillarTopZ - LintelOverlapCm - LintelBottomLocalZ;
		CampStoneHism->AddInstance(FTransform(
			FRotator(0.0, 0.0, 0.0),
			FVector(PortalBase.X, PortalBase.Y, LintelOriginZ),
			FVector(3.60, 0.72, LintelScaleZ)));

		// Portal dais / pedestal slab seated into the terrain.
		const double PedestalZOffset = ComputeGroundZOffset(StoneMesh, 0.28, 2.0, 12.0);
		CampStoneHism->AddInstance(FTransform(
			FRotator(0.0, 0.0, 0.0),
			PortalBase + FVector(0.0, 0.0, PedestalZOffset),
			FVector(3.80, 2.20, 0.28)));
	}

	UStaticMesh* SphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	UStaticMesh* CylinderMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));

	UStaticMeshComponent* Core = PortalCoreMesh;
	UStaticMeshComponent* Ring = PortalRingMesh;
	UPointLightComponent* GlowLight = PortalLight;
	if (bSecondary)
	{
		if (!SecondaryPortalCoreMesh)
		{
			SecondaryPortalCoreMesh = NewObject<UStaticMeshComponent>(this, TEXT("SecondaryPortalCoreMesh"));
			SecondaryPortalCoreMesh->SetMobility(EComponentMobility::Movable);
			SecondaryPortalCoreMesh->SetupAttachment(PropsRoot);
			SecondaryPortalCoreMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			SecondaryPortalCoreMesh->SetCastShadow(false);
		}
		if (!SecondaryPortalRingMesh)
		{
			SecondaryPortalRingMesh = NewObject<UStaticMeshComponent>(this, TEXT("SecondaryPortalRingMesh"));
			SecondaryPortalRingMesh->SetMobility(EComponentMobility::Movable);
			SecondaryPortalRingMesh->SetupAttachment(PropsRoot);
			SecondaryPortalRingMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			SecondaryPortalRingMesh->SetCastShadow(true);
		}
		if (!SecondaryPortalLight)
		{
			SecondaryPortalLight = NewObject<UPointLightComponent>(this, TEXT("SecondaryPortalLight"));
			SecondaryPortalLight->SetMobility(EComponentMobility::Movable);
			SecondaryPortalLight->SetupAttachment(PropsRoot);
			SecondaryPortalLight->SetAttenuationRadius(1400.0f);
			SecondaryPortalLight->SetSourceRadius(28.0f);
			SecondaryPortalLight->SetCastShadows(false);
		}
		// Tests may build props on an actor that has no world; register now or on a later build.
		if (GetWorld())
		{
			USceneComponent* SecondaryComponents[] = {
				SecondaryPortalCoreMesh.Get(), SecondaryPortalRingMesh.Get(), SecondaryPortalLight.Get() };
			for (USceneComponent* Comp : SecondaryComponents)
			{
				if (!Comp->IsRegistered()) { Comp->RegisterComponent(); }
			}
		}
		SecondaryPortalCoreMesh->SetVisibility(true);
		SecondaryPortalRingMesh->SetVisibility(true);
		SecondaryPortalLight->SetVisibility(true);
		Core = SecondaryPortalCoreMesh;
		Ring = SecondaryPortalRingMesh;
		GlowLight = SecondaryPortalLight;
	}
	if (Core && SphereMesh)
	{
		Core->SetStaticMesh(SphereMesh);
		Core->SetWorldLocation(PortalBase + FVector(0.0, 0.0, 175.0));
		Core->SetWorldScale3D(FVector(1.55, 0.22, 2.45));
		if (BaseShapeMat)
		{
			if (UMaterialInstanceDynamic* CoreMat = UMaterialInstanceDynamic::Create(BaseShapeMat, this))
			{
				CoreMat->SetVectorParameterValue(TEXT("Color"), GlowColor);
				Core->SetMaterial(0, CoreMat);
			}
		}
	}

	if (Ring && CylinderMesh)
	{
		Ring->SetStaticMesh(CylinderMesh);
		Ring->SetWorldLocation(PortalBase + FVector(0.0, 0.0, 18.0));
		Ring->SetWorldScale3D(FVector(3.40, 3.40, 0.14));
		if (BaseShapeMat)
		{
			if (UMaterialInstanceDynamic* RingMat = UMaterialInstanceDynamic::Create(BaseShapeMat, this))
			{
				RingMat->SetVectorParameterValue(TEXT("Color"), GlowColor * 0.55f);
				Ring->SetMaterial(0, RingMat);
			}
		}
	}

	if (GlowLight)
	{
		GlowLight->SetWorldLocation(PortalBase + FVector(0.0, 0.0, 185.0));
		GlowLight->SetLightColor(GlowColor);
		GlowLight->SetIntensity(4200.0f * FMath::Lerp(0.75f, 1.65f, NightLightFactor));
	}
}

void AAethervaleZonePropsActor::BuildZone2Landmarks(
	const aethervale::FHeightmapSampler& Sampler,
	UStaticMesh* CampfireMesh,
	bool bCampfireUsingOverride,
	bool bCampfireLogsUsingOverride)
{
	auto SampleWorldBase = [&Sampler](double WireX, double WireZ, double& OutGroundY) -> FVector
	{
		OutGroundY = Sampler.HeightAtWireMeters(WireX, WireZ);
		const aethervale::UnrealVec3 P = aethervale::FAethervaleCoords::WireToUnrealPos({WireX, OutGroundY, WireZ});
		return FVector(P.x, P.y, P.z);
	};

	// 1. Ashenwood Sanctuary stone hearth campfire at wire (0.0, 1.8)
	{
		constexpr double FireX = 0.0;
		constexpr double FireZ = 1.8;
		double GroundY = 0.0;
		const FVector FireBase = SampleWorldBase(FireX, FireZ, GroundY);
		PlacedProps.Add({EAethervalePropKind::CampLandmark, FireX, FireZ, GroundY, FireBase});

		constexpr int32 StoneCount = 8;
		const UStaticMesh* StoneMesh = CampStoneHism ? CampStoneHism->GetStaticMesh() : nullptr;
		const double StoneZOffset = ComputeGroundZOffset(StoneMesh, 0.18, 5.0, 8.0);
		for (int32 i = 0; i < StoneCount; ++i)
		{
			const double Angle = (2.0 * PI * static_cast<double>(i)) / static_cast<double>(StoneCount);
			const double Dx = FMath::Cos(Angle) * 68.0;
			const double Dy = FMath::Sin(Angle) * 68.0;
			const double StoneGroundZ = SampleGroundZAtUeOffset(Sampler, FireX, FireZ, Dx, Dy);
			if (CampStoneHism)
			{
				CampStoneHism->AddInstance(FTransform(
					FRotator(0.0, i * 45.0, 0.0),
					FVector(FireBase.X + Dx, FireBase.Y + Dy, StoneGroundZ + StoneZOffset),
					FVector(0.30, 0.24, 0.18)));
			}
		}

		if (CampfireLogsHism)
		{
			if (bCampfireLogsUsingOverride)
			{
				CampfireLogsHism->AddInstance(FTransform(FRotator(0.0, 15.0, 0.0), FireBase + FVector(0.0, 0.0, 6.0), FVector(1.0)));
			}
			else
			{
				CampfireLogsHism->AddInstance(FTransform(FRotator(18.0, 20.0, 80.0), FireBase + FVector(0.0, 0.0, 14.0), FVector(0.12, 0.12, 0.85)));
				CampfireLogsHism->AddInstance(FTransform(FRotator(-16.0, 110.0, 82.0), FireBase + FVector(0.0, 0.0, 16.0), FVector(0.12, 0.12, 0.85)));
			}
		}

		if (CampfireFlameMesh)
		{
			if (CampfireMesh)
			{
				CampfireFlameMesh->SetStaticMesh(CampfireMesh);
			}
			CampfireBaseScale = bCampfireUsingOverride ? FVector(1.0f) : FVector(0.42f, 0.42f, 0.68f);
			CampfireFlameMesh->SetWorldLocation(FireBase + FVector(0.0, 0.0, bCampfireUsingOverride ? 6.0 : 34.0));
			CampfireFlameMesh->SetWorldScale3D(CampfireBaseScale);
		}
		if (CampfireLight)
		{
			CampfireLight->SetWorldLocation(FireBase + FVector(0.0, 0.0, 95.0));
		}
	}

	// 2. Sanctuary supply crates around (7.0, 2.5)
	{
		double GroundY = 0.0;
		const FVector CrateBase = SampleWorldBase(7.0, 2.5, GroundY);
		PlacedProps.Add({EAethervalePropKind::CampLandmark, 7.0, 2.5, GroundY, CrateBase});
		if (CampCrateHism)
		{
			// Ground from the crate mesh bounds: SM_WoodCrate is bottom-pivoted, the Cube fallback is
			// center-pivoted (Min.Z = -50, so scale 0.84 -> +42 and scale 0.68 -> +34 as before).
			const UStaticMesh* CrateMesh = CampCrateHism->GetStaticMesh();
			const double CrateEmbedCm = bCampCrateOverride ? 3.0 : 0.0;
			const double Crate1Z = ComputeGroundZOffset(CrateMesh, 0.84, CrateEmbedCm, 42.0);
			const double Crate2Z = ComputeGroundZOffset(CrateMesh, 0.68, bCampCrateOverride ? 5.0 : 0.0, 34.0);
			const double Ground2Z = SampleGroundZAtUeOffset(Sampler, 7.0, 2.5, 92.0, -28.0);
			CampCrateHism->AddInstance(FTransform(FRotator(0.0, 22.0, 0.0), CrateBase + FVector(0.0, 0.0, Crate1Z), FVector(0.84, 0.84, 0.84)));
			CampCrateHism->AddInstance(FTransform(FRotator(0.0, -18.0, 0.0), FVector(CrateBase.X + 92.0, CrateBase.Y - 28.0, Ground2Z + Crate2Z), FVector(0.68, 0.68, 0.68)));
		}
	}

	// 3. Northern Ruins basalt colonnade around (0, -58)
	constexpr int32 PillarCount = 6;
	for (int32 i = 0; i < PillarCount; ++i)
	{
		const double Angle = (2.0 * PI * static_cast<double>(i)) / static_cast<double>(PillarCount) + 0.35;
		const double PX = FMath::Cos(Angle) * 11.5;
		const double PZ = -58.0 + FMath::Sin(Angle) * 11.5;
		double GroundY = 0.0;
		const FVector PillarBase = SampleWorldBase(PX, PZ, GroundY);
		PlacedProps.Add({EAethervalePropKind::CampLandmark, PX, PZ, GroundY, PillarBase});
		if (CampStoneHism)
		{
			const double HeightScale = (i % 2 == 0) ? 4.4 : 2.9;
			// Legacy offset HeightScale * 48 assumed a center-pivoted cube (bottom at -50 * scale);
			// SM_Z2_Basalt_River is bottom-pivoted, so derive the offset from the mesh bounds and
			// embed ~10 cm (plus a little extra for the 6 degree lean) so pillars never float.
			const UStaticMesh* StoneMesh = CampStoneHism->GetStaticMesh();
			const double PillarEmbedCm = ((i % 3 == 0) ? 16.0 : 10.0);
			const double PillarZOffset = ComputeGroundZOffset(StoneMesh, HeightScale, PillarEmbedCm, HeightScale * 48.0);
			CampStoneHism->AddInstance(FTransform(
				FRotator((i % 3 == 0) ? 6.0 : 0.0, i * 60.0, 0.0),
				PillarBase + FVector(0.0, 0.0, PillarZOffset),
				FVector(0.85, 0.85, HeightScale)));
		}
	}
}

bool AAethervaleZonePropsActor::BuildZoneProps()
{
	aethervale::FHeightmapSampler Sampler;
	if (!FAethervaleKingsmarket::LoadHeightmap(ActiveZoneId, Sampler))
	{
		return false;
	}

	double WaterLevelMeters = -0.35;
	const TArray<FAethervaleTerrainPath> Paths = AAethervaleTerrainActor::LoadZonePaths(ActiveZoneId, &WaterLevelMeters);

	BaseShapeMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));

	PropSlotStatuses.Reset();

	bPineCanopyOverride = false;
	bFoliageOverride = false;
	bCampfireOverride = false;

	bool bZ2SubalpineOverride = false;
	bool bZ2RiverStoneOverride = false;
	bool bUsingFullProcThreePine = false;
	bool bShrubUsingOverride = false;
	UStaticMesh* TreeTrunkMesh = ResolvePropSlot(TEXT("SM_TreeTrunk"), SlotPathTreeTrunk, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"), bPineTrunkOverride);
	// Phase 15C: prefer real Nanite ProcThreeTree Scots Pine in both Zone 1 and Zone 2 when imported;
	// fall back cleanly to SM_PineCanopy / primitive cone when absent (e.g. headless CI).
	// Phase 16B: resolve per-slot Fab scale & WPO tuning (defaults to 1.0x / existing Metal VSM clamp when unbound).
	double PineFabScale = 1.0;
	int32 PineFabWpoCm = 0;
	bool bPineHasFab = false;
	ResolveFabPropTuning(ActiveZoneId == 2 ? TEXT("z2_pine_scots") : TEXT("z1_pine_tree"), PineFabScale, PineFabWpoCm, bPineHasFab);

	double OakFabScale = 1.0;
	int32 OakFabWpoCm = 0;
	bool bOakHasFab = false;
	ResolveFabPropTuning(ActiveZoneId == 2 ? TEXT("z2_pine_subalpine") : TEXT("z1_oak_tree"), OakFabScale, OakFabWpoCm, bOakHasFab);

	double ShrubFabScale = 1.0;
	int32 ShrubFabWpoCm = 0;
	bool bShrubHasFab = false;
	ResolveFabPropTuning(ActiveZoneId == 2 ? TEXT("z2_fern_sword") : TEXT("z1_shrub"), ShrubFabScale, ShrubFabWpoCm, bShrubHasFab);

	double BoulderFabScale = 1.0;
	int32 BoulderFabWpoCm = 0;
	bool bBoulderHasFab = false;
	ResolveFabPropTuning(ActiveZoneId == 2 ? TEXT("z2_basalt_columnar") : TEXT("boulder"), BoulderFabScale, BoulderFabWpoCm, bBoulderHasFab);
	(void)bBoulderHasFab;

	double GrassFabScale = 1.0;
	int32 GrassFabWpoCm = 0;
	bool bGrassHasFab = false;
	ResolveFabPropTuning(TEXT("z1_grass_clump"), GrassFabScale, GrassFabWpoCm, bGrassHasFab);
	(void)bGrassHasFab;

	UStaticMesh* PineCanopyMesh = nullptr;
	if (ActiveZoneId == 2)
	{
		PineCanopyMesh = ResolvePropSlot(TEXT("SM_Z2_Pine_Scots"), SlotPathZ2PineScots, TEXT("/Engine/BasicShapes/Cone.Cone"), bPineCanopyOverride);
		bUsingFullProcThreePine = bPineCanopyOverride;
	}
	else if (bPineHasFab)
	{
		// Phase 16B: Tier 1 Fab full-tree pine takes priority over Zone 2 CC0 Scots Pine in Zone 1.
		PineCanopyMesh = ResolvePropSlot(TEXT("SM_PineCanopy"), SlotPathPineCanopy, TEXT("/Engine/BasicShapes/Cone.Cone"), bPineCanopyOverride);
		bUsingFullProcThreePine = bPineCanopyOverride;
	}
	else if (UStaticMesh* Z1NanitePine = LoadObject<UStaticMesh>(nullptr, SlotPathZ2PineScots))
	{
		PineCanopyMesh = Z1NanitePine;
		bPineCanopyOverride = true;
		bUsingFullProcThreePine = true;
		PropSlotStatuses.Add({FName(TEXT("SM_Z2_Pine_Scots")), SlotPathZ2PineScots, TEXT("/Engine/BasicShapes/Cone.Cone"), true, true});
	}
	else
	{
		PineCanopyMesh = ResolvePropSlot(TEXT("SM_PineCanopy"), SlotPathPineCanopy, TEXT("/Engine/BasicShapes/Cone.Cone"), bPineCanopyOverride);
	}
	UStaticMesh* OakCanopyMesh = (ActiveZoneId == 2)
		? ResolvePropSlot(TEXT("SM_Z2_Pine_Subalpine"), SlotPathZ2PineSubalpine, TEXT("/Engine/BasicShapes/Sphere.Sphere"), bZ2SubalpineOverride)
		: ResolvePropSlot(TEXT("SM_FoliageCluster"), SlotPathZ2PineSubalpine, TEXT("/Engine/BasicShapes/Sphere.Sphere"), bFoliageOverride);
	UStaticMesh* ShrubMesh = nullptr;
	if (ActiveZoneId == 2)
	{
		ShrubMesh = ResolvePropSlot(TEXT("SM_Z2_Fern_Sword"), SlotPathZ2FernSword, TEXT("/Engine/BasicShapes/Sphere.Sphere"), bFoliageOverride);
		bShrubUsingOverride = bFoliageOverride;
	}
	else if (bShrubHasFab)
	{
		ShrubMesh = ResolvePropSlot(TEXT("SM_Shrub"), SlotPathZ2FernSword, TEXT("/Engine/BasicShapes/Sphere.Sphere"), bShrubUsingOverride);
	}
	else if (UStaticMesh* Z1NaniteFern = LoadObject<UStaticMesh>(nullptr, SlotPathZ2FernSword))
	{
		ShrubMesh = Z1NaniteFern;
		bShrubUsingOverride = true;
		PropSlotStatuses.Add({FName(TEXT("SM_Z2_Fern_Sword")), SlotPathZ2FernSword, TEXT("/Engine/BasicShapes/Sphere.Sphere"), true, true});
	}
	else
	{
		ShrubMesh = OakCanopyMesh;
		bShrubUsingOverride = bFoliageOverride;
	}
	UStaticMesh* BoulderMesh = (ActiveZoneId == 2)
		? ResolvePropSlot(TEXT("SM_Z2_Basalt_Columnar"), SlotPathZ2BasaltColumnar, TEXT("/Engine/BasicShapes/Sphere.Sphere"), bBoulderOverride)
		: ResolvePropSlot(TEXT("SM_Boulder"), SlotPathBoulder, TEXT("/Engine/BasicShapes/Sphere.Sphere"), bBoulderOverride);
	UStaticMesh* CampStoneMesh = (ActiveZoneId == 2)
		? ResolvePropSlot(TEXT("SM_Z2_Basalt_River"), SlotPathZ2BasaltRiver, TEXT("/Engine/BasicShapes/Sphere.Sphere"), bZ2RiverStoneOverride)
		: BoulderMesh;
	UStaticMesh* WoodCrateMesh = ResolvePropSlot(TEXT("SM_WoodCrate"), SlotPathWoodCrate, TEXT("/Engine/BasicShapes/Cube.Cube"), bCampCrateOverride);
	UStaticMesh* GrassClumpMesh = ResolvePropSlot(TEXT("SM_GrassClump"), SlotPathGrassClump, TEXT("/Engine/BasicShapes/Cone.Cone"), bGrassOverride);
	UStaticMesh* TentMesh = ResolvePropSlot(TEXT("SM_Tent"), SlotPathTent, TEXT("/Engine/BasicShapes/Cube.Cube"), bCampTentOverride);
	UStaticMesh* SignpostMesh = ResolvePropSlot(TEXT("SM_Signpost"), SlotPathSignpost, TEXT("/Engine/BasicShapes/Cube.Cube"), bCampSignpostOverride);
	UStaticMesh* CampfireMesh = ResolvePropSlot(TEXT("SM_Campfire"), SlotPathCampfire, TEXT("/Engine/BasicShapes/Cone.Cone"), bCampfireOverride);
	UStaticMesh* CampfireLogsMesh = ResolvePropSlot(TEXT("SM_CampfireLogs"), SlotPathCampfireLogs, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"), bCampfireLogsOverride);

	const int32 EffectivePineWpoCm = (PineFabWpoCm > 0) ? FMath::Min(PineFabWpoCm, ForestWpoDisableDistanceCm) : ForestWpoDisableDistanceCm;
	const int32 EffectiveOakWpoCm = (OakFabWpoCm > 0) ? FMath::Min(OakFabWpoCm, ForestWpoDisableDistanceCm) : ForestWpoDisableDistanceCm;
	const int32 EffectiveShrubWpoCm = (ShrubFabWpoCm > 0) ? FMath::Min(ShrubFabWpoCm, UnderstoryWpoDisableDistanceCm) : UnderstoryWpoDisableDistanceCm;
	const int32 EffectiveGrassWpoCm = (GrassFabWpoCm > 0) ? FMath::Min(GrassFabWpoCm, UnderstoryWpoDisableDistanceCm) : UnderstoryWpoDisableDistanceCm;

	PineTrunkHism = CreateHism(TEXT("PineTrunkHism"), TreeTrunkMesh, bPineTrunkOverride, FLinearColor(0.20f, 0.13f, 0.08f, 1.0f), true, TreeCullStartCm, TreeCullEndCm, EffectivePineWpoCm);
	PineCanopyLowerHism = CreateHism(TEXT("PineCanopyLowerHism"), PineCanopyMesh, bPineCanopyOverride, FLinearColor(0.08f, 0.21f, 0.11f, 1.0f), true, TreeCullStartCm, TreeCullEndCm, EffectivePineWpoCm);
	PineCanopyUpperHism = CreateHism(TEXT("PineCanopyUpperHism"), PineCanopyMesh, bPineCanopyOverride, FLinearColor(0.11f, 0.26f, 0.13f, 1.0f), true, TreeCullStartCm, TreeCullEndCm, EffectivePineWpoCm);

	const bool bOakCanopyUsingOverride = (ActiveZoneId == 2) ? bZ2SubalpineOverride : bFoliageOverride;
	const bool bCampStoneUsingOverride = (ActiveZoneId == 2) ? bZ2RiverStoneOverride : bBoulderOverride;
	OakTrunkHism = CreateHism(TEXT("OakTrunkHism"), TreeTrunkMesh, bPineTrunkOverride, FLinearColor(0.24f, 0.16f, 0.10f, 1.0f), true, TreeCullStartCm, TreeCullEndCm, EffectiveOakWpoCm);
	OakCanopyHism = CreateHism(TEXT("OakCanopyHism"), OakCanopyMesh, bOakCanopyUsingOverride, FLinearColor(0.15f, 0.30f, 0.12f, 1.0f), true, TreeCullStartCm, TreeCullEndCm, EffectiveOakWpoCm);

	BoulderHism = CreateHism(TEXT("BoulderHism"), BoulderMesh, bBoulderOverride, FLinearColor(0.29f, 0.30f, 0.32f, 1.0f), true, BoulderCullStartCm, BoulderCullEndCm, BoulderFabWpoCm);
	ShrubHism = CreateHism(TEXT("ShrubHism"), ShrubMesh, bShrubUsingOverride, FLinearColor(0.14f, 0.28f, 0.11f, 1.0f), false, ShrubCullStartCm, ShrubCullEndCm, EffectiveShrubWpoCm);
	GrassClumpHism = CreateHism(TEXT("GrassClumpHism"), GrassClumpMesh, bGrassOverride, FLinearColor(0.16f, 0.31f, 0.10f, 1.0f), false, GrassCullStartCm, GrassCullEndCm, EffectiveGrassWpoCm);

	CampWoodHism = CreateHism(TEXT("CampWoodHism"), WoodCrateMesh, bCampCrateOverride, FLinearColor(0.28f, 0.18f, 0.10f, 1.0f), true, CampPropCullStartCm, CampPropCullEndCm);
	CampCrateHism = CreateHism(TEXT("CampCrateHism"), WoodCrateMesh, bCampCrateOverride, FLinearColor(0.32f, 0.21f, 0.12f, 1.0f), true, CampPropCullStartCm, CampPropCullEndCm);
	CampStoneHism = CreateHism(TEXT("CampStoneHism"), CampStoneMesh, bCampStoneUsingOverride, FLinearColor(0.32f, 0.31f, 0.30f, 1.0f), true, CampPropCullStartCm, CampPropCullEndCm);
	CampTentHism = CreateHism(TEXT("CampTentHism"), TentMesh, bCampTentOverride, FLinearColor(0.62f, 0.54f, 0.40f, 1.0f), true, CampPropCullStartCm, CampPropCullEndCm);
	CampSignpostHism = CreateHism(TEXT("CampSignpostHism"), SignpostMesh, bCampSignpostOverride, FLinearColor(0.30f, 0.19f, 0.11f, 1.0f), true, CampPropCullStartCm, CampPropCullEndCm);
	CampfireLogsHism = CreateHism(TEXT("CampfireLogsHism"), CampfireLogsMesh, bCampfireLogsOverride, FLinearColor(0.22f, 0.14f, 0.08f, 1.0f), true, CampPropCullStartCm, CampPropCullEndCm);

	PlacedProps.Reset();
	PortalBases.Reset();
	if (SecondaryPortalCoreMesh) { SecondaryPortalCoreMesh->SetVisibility(false); }
	if (SecondaryPortalRingMesh) { SecondaryPortalRingMesh->SetVisibility(false); }
	if (SecondaryPortalLight) { SecondaryPortalLight->SetVisibility(false); }
	if (TownMeshes.Num() > 0 || TownLayout.Colliders.Num() > 0)
	{
		ClearKingsmarket();
	}
	if (CampfireFlameMesh) { CampfireFlameMesh->SetVisibility(true, false); }
	if (CampfireLight) { CampfireLight->SetVisibility(true, false); }

	// 1. Zone landmarks + Runestone Portal
	if (ActiveZoneId == FAethervaleZones::Kingsmarket)
	{
		// No biome scatter in town: every solid object here comes from a collider.
		BuildKingsmarketZone(Sampler, CampfireMesh);
		bPropsBuilt = true;
		CaptureGraphicsBaseline();
		if (bHasGfxSpec)
		{
			ApplyGraphicsSpec(GfxSpec);
		}
		return true;
	}
	if (ActiveZoneId == 2)
	{
		BuildZone2Landmarks(
			Sampler,
			CampfireMesh,
			bCampfireOverride,
			bCampfireLogsOverride);
		BuildRunestonePortal(Sampler, -14.0, 12.0, FLinearColor(0.35f, 0.80f, 0.96f, 1.0f));
	}
	else
	{
		BuildStarterCamp(
			Sampler,
			CampfireMesh,
			bCampfireOverride,
			bCampfireLogsOverride,
			bCampSignpostOverride,
			bCampTentOverride);
		BuildRunestonePortal(Sampler, 58.0, -52.0, FLinearColor(0.22f, 0.90f, 0.76f, 1.0f));
	}
	// Runestone Portals to Kingsmarket (server #202), in royal gold.
	for (const FAethervaleTownPortal& Entrance : FAethervaleKingsmarket::GetEntrances())
	{
		if (Entrance.FromZoneId == ActiveZoneId)
		{
			BuildRunestonePortal(Sampler, Entrance.WireXZ.X, Entrance.WireXZ.Y, FLinearColor(0.95f, 0.78f, 0.30f, 1.0f), true);
		}
	}

	// 2. ADR-0016 Phase 15B: deterministic 4-layer forest biome scatter via AethervaleCore::BiomeScatter.
	aethervale::BiomeScatterConfig ScatterCfg = aethervale::DefaultBiomeScatterConfig(static_cast<uint32_t>(ActiveZoneId));
	ScatterCfg.water_level_m = WaterLevelMeters;
	for (const FAethervaleTerrainPath& Path : Paths)
	{
		const double PathHalfWidth = FMath::Max(Path.WidthMeters * 0.5 + 2.2, ScatterCfg.min_trail_corridor_m);
		for (int32 i = 0; i + 1 < Path.PointsWireXZ.Num(); ++i)
		{
			const FVector2D& A = Path.PointsWireXZ[i];
			const FVector2D& B = Path.PointsWireXZ[i + 1];
			ScatterCfg.trails.push_back({A.X, A.Y, B.X, B.Y, PathHalfWidth});
		}
	}

	const aethervale::BiomeScatterResult Scatter = aethervale::GenerateBiomeScatter(Sampler, ScatterCfg);
	const TArray<FAethervaleClearedSceneryEntry> ClearedScenery = FAethervaleClearedScenery::LoadForZone(ActiveZoneId);
	const UStaticMesh* BoulderStaticMesh = BoulderHism ? BoulderHism->GetStaticMesh() : nullptr;
	const UStaticMesh* ShrubStaticMesh = ShrubHism ? ShrubHism->GetStaticMesh() : nullptr;
	const UStaticMesh* GrassStaticMesh = GrassClumpHism ? GrassClumpHism->GetStaticMesh() : nullptr;

	for (const aethervale::BiomeScatterInstance& Inst : Scatter.instances)
	{
		if (ClearedScenery.Num() > 0)
		{
			FString PropKind;
			switch (Inst.kind)
			{
			case aethervale::EBiomePropKind::PineTree: PropKind = TEXT("pine"); break;
			case aethervale::EBiomePropKind::OakTree: PropKind = TEXT("oak"); break;
			case aethervale::EBiomePropKind::Boulder: PropKind = TEXT("boulder"); break;
			case aethervale::EBiomePropKind::Shrub: PropKind = TEXT("shrub"); break;
			case aethervale::EBiomePropKind::GrassClump: PropKind = TEXT("grass"); break;
			}
			if (FAethervaleClearedScenery::IsPropCleared(ClearedScenery, PropKind, Inst.wire_x, Inst.wire_z))
			{
				continue;
			}
		}
		const aethervale::UnrealVec3 UePos =
			aethervale::FAethervaleCoords::WireToUnrealPos({Inst.wire_x, Inst.wire_y, Inst.wire_z});
		const FVector BaseLoc(UePos.x, UePos.y, UePos.z);
		const double Scale = Inst.scale_x;
		const double Yaw = Inst.yaw_deg;
		const double Hx0 = Sampler.HeightAtWireMeters(Inst.wire_x - 0.5, Inst.wire_z);
		const double Hx1 = Sampler.HeightAtWireMeters(Inst.wire_x + 0.5, Inst.wire_z);
		const double Hz0 = Sampler.HeightAtWireMeters(Inst.wire_x, Inst.wire_z - 0.5);
		const double Hz1 = Sampler.HeightAtWireMeters(Inst.wire_x, Inst.wire_z + 0.5);
		const double Grad = FMath::Sqrt((Hx1 - Hx0) * (Hx1 - Hx0) + (Hz1 - Hz0) * (Hz1 - Hz0));
		const double SlopeDeg = FMath::RadiansToDegrees(FMath::Atan(Grad));

		switch (Inst.kind)
		{
		case aethervale::EBiomePropKind::PineTree:
		{
			const double TreeSlopeSink = ComputeSlopeSinkCm(SlopeDeg, 38.0 * Scale);
			if (PineTrunkHism && !bUsingFullProcThreePine)
			{
				if (bPineTrunkOverride)
				{
					// Bottom-pivoted 260 cm trunk; embed for slope grounding, keeping >= 2.8 m canopy clearance.
					PineTrunkHism->AddInstance(FTransform(
						FRotator(0.0, Yaw, 0.0),
						BaseLoc + FVector(0.0, 0.0, -14.0 * Scale - TreeSlopeSink),
						FVector(1.00 * Scale, 1.00 * Scale, 1.15 * Scale)));
				}
				else
				{
					PineTrunkHism->AddInstance(FTransform(
						FRotator(0.0, Yaw, 0.0),
						BaseLoc + FVector(0.0, 0.0, 150.0 * Scale - TreeSlopeSink),
						FVector(0.36 * Scale, 0.36 * Scale, 3.20 * Scale)));
				}
			}
			if (PineCanopyLowerHism)
			{
				if (bUsingFullProcThreePine)
				{
					const double PineEffScale = Scale * PineFabScale;
					PineCanopyLowerHism->AddInstance(FTransform(
						FRotator(0.0, Yaw, 0.0),
						BaseLoc + FVector(0.0, 0.0, -14.0 * Scale - TreeSlopeSink),
						FVector(PineEffScale, PineEffScale, PineEffScale)));
				}
				else if (bPineCanopyOverride)
				{
					PineCanopyLowerHism->AddInstance(FTransform(
						FRotator(0.0, Yaw, 0.0),
						BaseLoc + FVector(0.0, 0.0, 155.0 * Scale),
						FVector(1.18 * Scale, 1.18 * Scale, 1.28 * Scale)));
				}
				else
				{
					PineCanopyLowerHism->AddInstance(FTransform(
						FRotator(0.0, Yaw, 0.0),
						BaseLoc + FVector(0.0, 0.0, 325.0 * Scale),
						FVector(2.35 * Scale, 2.35 * Scale, 2.90 * Scale)));
				}
			}
			if (PineCanopyUpperHism && !bPineCanopyOverride)
			{
				PineCanopyUpperHism->AddInstance(FTransform(
					FRotator(0.0, Yaw + 28.0, 0.0),
					BaseLoc + FVector(0.0, 0.0, 495.0 * Scale),
					FVector(1.65 * Scale, 1.65 * Scale, 2.50 * Scale)));
			}
			PlacedProps.Add({EAethervalePropKind::PineTree, Inst.wire_x, Inst.wire_z, Inst.wire_y, BaseLoc});
			break;
		}
		case aethervale::EBiomePropKind::OakTree:
		{
			const bool bZ2FullSubalpine = (ActiveZoneId == 2 && bZ2SubalpineOverride) || (ActiveZoneId == 1 && bFoliageOverride);
			const double OakSlopeSink = ComputeSlopeSinkCm(SlopeDeg, 42.0 * Scale);
			if (OakTrunkHism && !bZ2FullSubalpine)
			{
				if (bPineTrunkOverride)
				{
					OakTrunkHism->AddInstance(FTransform(
						FRotator(0.0, Yaw, 0.0),
						BaseLoc + FVector(0.0, 0.0, -14.0 * Scale - OakSlopeSink),
						FVector(1.18 * Scale, 1.18 * Scale, 1.10 * Scale)));
				}
				else
				{
					OakTrunkHism->AddInstance(FTransform(
						FRotator(0.0, Yaw, 0.0),
						BaseLoc + FVector(0.0, 0.0, 145.0 * Scale - OakSlopeSink),
						FVector(0.46 * Scale, 0.46 * Scale, 2.90 * Scale)));
				}
			}
			if (OakCanopyHism)
			{
				if (bZ2FullSubalpine)
				{
					const double OakEffScale = Scale * OakFabScale;
					OakCanopyHism->AddInstance(FTransform(
						FRotator(0.0, Yaw, 0.0),
						BaseLoc + FVector(0.0, 0.0, -14.0 * Scale - OakSlopeSink),
						FVector(OakEffScale, OakEffScale, OakEffScale)));
				}
				else if (bOakCanopyUsingOverride)
				{
					OakCanopyHism->AddInstance(FTransform(
						FRotator(0.0, Yaw, 0.0),
						BaseLoc + FVector(0.0, 0.0, 225.0 * Scale),
						FVector(1.22 * Scale, 1.22 * Scale, 1.08 * Scale)));
				}
				else
				{
					OakCanopyHism->AddInstance(FTransform(
						FRotator(0.0, Yaw, 0.0),
						BaseLoc + FVector(0.0, 0.0, 340.0 * Scale),
						FVector(2.80 * Scale, 2.65 * Scale, 2.15 * Scale)));
					OakCanopyHism->AddInstance(FTransform(
						FRotator(0.0, Yaw + 70.0, 0.0),
						BaseLoc + FVector(75.0 * Scale, -45.0 * Scale, 305.0 * Scale),
						FVector(1.85 * Scale, 1.85 * Scale, 1.55 * Scale)));
				}
			}
			PlacedProps.Add({EAethervalePropKind::OakTree, Inst.wire_x, Inst.wire_z, Inst.wire_y, BaseLoc});
			break;
		}
		case aethervale::EBiomePropKind::Boulder:
		{
			// Keep giant Megascans/Fab boulders clear of the central hub (gates, benches, campfire, NPCs).
			const double HubDistSq = Inst.wire_x * Inst.wire_x + Inst.wire_z * Inst.wire_z;
			if (HubDistSq < 16.0 * 16.0)
			{
				break;
			}
			if (BoulderHism)
			{
				const double BoulderSx = Inst.scale_x * BoulderFabScale;
				const double BoulderSy = Inst.scale_y * BoulderFabScale;
				const double BoulderSz = Inst.scale_z * BoulderFabScale;
				double FootprintRadiusCm = 48.0 * FMath::Max(Inst.scale_x, Inst.scale_y);
				double ScaledHeightCm = 100.0 * BoulderSz;
				if (BoulderStaticMesh)
				{
					const FBox Box = BoulderStaticMesh->GetBoundingBox();
					if (Box.IsValid != 0)
					{
						const FVector Extent = Box.GetExtent();
						const double MeshHalfXY = FMath::Max(static_cast<double>(Extent.X) * BoulderSx, static_cast<double>(Extent.Y) * BoulderSy);
						FootprintRadiusCm = FMath::Max(FootprintRadiusCm, MeshHalfXY);
						ScaledHeightCm = FMath::Max(40.0, static_cast<double>(Extent.Z) * 2.0 * BoulderSz);
					}
				}
				const double SlopeSinkCm = ComputeSlopeSinkCm(SlopeDeg, FootprintRadiusCm);
				// Flat-bottomed photogrammetry boulders need deep embedding proportional to actual mesh bounds + slope drop.
				const double EmbedCm = bBoulderOverride
					? FMath::Clamp(ScaledHeightCm * 0.34 + SlopeSinkCm, 24.0, ScaledHeightCm * 0.72)
					: FMath::Min(72.0, 16.0 * Inst.scale_z + SlopeSinkCm);
				const double BoulderZOffset = ComputeGroundZOffset(
					BoulderStaticMesh, BoulderSz, EmbedCm,
					(bBoulderOverride ? (-14.0 * Inst.scale_z) : (Inst.scale_z * 28.0)) - FMath::Min(56.0, SlopeSinkCm));
				// Never pitch/roll flat-bottomed Fab/Megascans boulders, which lifts their scan underside off slopes.
				const FRotator BoulderRot = bBoulderOverride
					? FRotator(0.0, Yaw, 0.0)
					: FRotator(Inst.pitch_deg, Yaw, Inst.roll_deg);
				BoulderHism->AddInstance(FTransform(
					BoulderRot,
					BaseLoc + FVector(0.0, 0.0, BoulderZOffset),
					FVector(BoulderSx, BoulderSy, BoulderSz)));
			}
			PlacedProps.Add({EAethervalePropKind::Boulder, Inst.wire_x, Inst.wire_z, Inst.wire_y, BaseLoc});
			break;
		}
		case aethervale::EBiomePropKind::Shrub:
		{
			if (ShrubHism)
			{
				const FVector ShrubScale = bShrubUsingOverride
					? FVector(1.10 * Inst.scale_x * ShrubFabScale, 1.05 * Inst.scale_y * ShrubFabScale, 0.95 * Inst.scale_z * ShrubFabScale)
					: FVector(1.05 * Inst.scale_x, 0.95 * Inst.scale_y, 0.65 * Inst.scale_z);
				double ShrubFootprintCm = 42.0 * FMath::Max(Inst.scale_x, Inst.scale_y);
				if (ShrubStaticMesh)
				{
					const FBox SBox = ShrubStaticMesh->GetBoundingBox();
					if (SBox.IsValid != 0)
					{
						const FVector SExt = SBox.GetExtent();
						ShrubFootprintCm = FMath::Max(ShrubFootprintCm, FMath::Max(static_cast<double>(SExt.X) * ShrubScale.X, static_cast<double>(SExt.Y) * ShrubScale.Y));
					}
				}
				const double SlopeSinkCm = ComputeSlopeSinkCm(SlopeDeg, ShrubFootprintCm);
				const double EmbedCm = 12.0 * Inst.scale_z + SlopeSinkCm;
				const double ShrubZOffset = ComputeGroundZOffset(
					ShrubStaticMesh, ShrubScale.Z, EmbedCm,
					(bShrubUsingOverride ? (-8.0 * Inst.scale_z) : (24.0 * Inst.scale_z)) - SlopeSinkCm);
				ShrubHism->AddInstance(FTransform(
					FRotator(0.0, Yaw, 0.0),
					BaseLoc + FVector(0.0, 0.0, ShrubZOffset),
					ShrubScale));
			}
			PlacedProps.Add({EAethervalePropKind::Shrub, Inst.wire_x, Inst.wire_z, Inst.wire_y, BaseLoc});
			break;
		}
		case aethervale::EBiomePropKind::GrassClump:
		{
			if (GrassClumpHism)
			{
				const double GrassS = Inst.scale_x * 1.55 * GrassFabScale;
				const FVector GrassScale = bGrassOverride
					? FVector(GrassS, GrassS, GrassS)
					: FVector(0.22 * GrassS, 0.22 * GrassS, 0.34 * GrassS);
				const double SlopeSinkCm = ComputeSlopeSinkCm(SlopeDeg, 24.0 * GrassS);
				const double GrassZOffset = ComputeGroundZOffset(
					GrassStaticMesh, GrassScale.Z, 4.0 + SlopeSinkCm,
					(bGrassOverride ? -4.0 : (14.0 * GrassS)) - SlopeSinkCm);
				GrassClumpHism->AddInstance(FTransform(
					FRotator(0.0, Yaw, 0.0),
					BaseLoc + FVector(0.0, 0.0, GrassZOffset),
					GrassScale));
			}
			PlacedProps.Add({EAethervalePropKind::GrassClump, Inst.wire_x, Inst.wire_z, Inst.wire_y, BaseLoc});
			break;
		}
		}
	}

	// ADR-0016 Phase 15A: ISM needs no CPU HISM cluster tree rebuild (Nanite handles GPU culling).

	bPropsBuilt = true;
	CaptureGraphicsBaseline();
	if (bHasGfxSpec)
	{
		ApplyGraphicsSpec(GfxSpec);
	}
	return true;
}

void AAethervaleZonePropsActor::CaptureGraphicsBaseline()
{
	GfxBaselines.Reset();
	auto Add = [this](UInstancedStaticMeshComponent* Comp, int32 PropCount, bool bGroundCover)
	{
		if (!Comp)
		{
			return;
		}
		FAethervalePropGfxBaseline& B = GfxBaselines.AddDefaulted_GetRef();
		B.Comp = Comp;
		B.StartCullCm = Comp->InstanceStartCullDistance;
		B.EndCullCm = Comp->InstanceEndCullDistance;
		B.WindCm = Comp->WorldPositionOffsetDisableDistance;
		B.bGroundCover = bGroundCover;
		const int32 Count = Comp->GetInstanceCount();
		// Each prop of a kind adds the same number of instances, so whole trees thin together.
		if (PropCount > 0 && Count > 0 && Count % PropCount == 0)
		{
			B.InstancesPerProp = Count / PropCount;
			B.Instances.SetNum(Count);
			for (int32 i = 0; i < Count; ++i)
			{
				Comp->GetInstanceTransform(i, B.Instances[i], false);
			}
		}
	};
	// Trees have server colliders (ADR-0022), so density presets never hide them.
	Add(PineTrunkHism, 0, false);
	Add(PineCanopyLowerHism, 0, false);
	Add(PineCanopyUpperHism, 0, false);
	Add(OakTrunkHism, 0, false);
	Add(OakCanopyHism, 0, false);
	Add(ShrubHism, GetPropCountByKind(EAethervalePropKind::Shrub), false);
	Add(GrassClumpHism, GetPropCountByKind(EAethervalePropKind::GrassClump), true);
	Add(BoulderHism, 0, false);
	Add(CampWoodHism, 0, false);
	Add(CampCrateHism, 0, false);
	Add(CampStoneHism, 0, false);
	Add(CampTentHism, 0, false);
	Add(CampSignpostHism, 0, false);
	Add(CampfireLogsHism, 0, false);
}

void AAethervaleZonePropsActor::ApplyGraphicsSpec(const aethervale::gfx::FPresetSpec& Spec)
{
	namespace Gfx = aethervale::gfx;
	GfxSpec = Spec;
	bHasGfxSpec = true;
	for (FAethervalePropGfxBaseline& B : GfxBaselines)
	{
		UInstancedStaticMeshComponent* Comp = B.Comp.Get();
		if (!Comp)
		{
			continue;
		}
		const int32 EndCm = Gfx::ResolveCullEnd(GfxSpec, B.EndCullCm, B.bGroundCover);
		const int32 StartCm = Gfx::ResolveCullStart(B.StartCullCm, B.EndCullCm, EndCm);
		if (Comp->InstanceEndCullDistance != EndCm || Comp->InstanceStartCullDistance != StartCm)
		{
			Comp->SetCullDistances(StartCm, EndCm);
		}
		const int32 WindCm = Gfx::ResolveWindCutoff(GfxSpec, B.WindCm);
		if (Comp->WorldPositionOffsetDisableDistance != WindCm)
		{
			Comp->WorldPositionOffsetDisableDistance = WindCm;
			Comp->MarkRenderStateDirty();
		}
		if (B.InstancesPerProp > 0 && !FMath::IsNearlyEqual(B.AppliedDensity, GfxSpec.foliage_density))
		{
			B.AppliedDensity = GfxSpec.foliage_density;
			TArray<FTransform> Kept;
			Kept.Reserve(B.Instances.Num());
			for (int32 i = 0; i < B.Instances.Num(); ++i)
			{
				if (Gfx::KeepInstance(i / B.InstancesPerProp, GfxSpec.foliage_density))
				{
					Kept.Add(B.Instances[i]);
				}
			}
			Comp->ClearInstances();
			Comp->AddInstances(Kept, false);
		}
	}
}

int32 AAethervaleZonePropsActor::GetPropCountByKind(EAethervalePropKind Kind) const
{
	int32 Count = 0;
	for (const FAethervalePlacedPropRecord& Rec : PlacedProps)
	{
		if (Rec.Kind == Kind)
		{
			++Count;
		}
	}
	return Count;
}

TArray<FAethervaleHismCullConfig> AAethervaleZonePropsActor::GetHismCullConfigs() const
{
	TArray<FAethervaleHismCullConfig> Configs;
	auto Append = [&Configs](FName Category, const UInstancedStaticMeshComponent* Hism, bool bOverride)
	{
		if (!Hism)
		{
			return;
		}
		FAethervaleHismCullConfig Cfg;
		Cfg.CategoryName = Category;
		Cfg.StartCullDistanceCm = Hism->InstanceStartCullDistance;
		Cfg.EndCullDistanceCm = Hism->InstanceEndCullDistance;
		Cfg.WpoDisableDistanceCm = Hism->WorldPositionOffsetDisableDistance;
		Cfg.InstanceCount = Hism->GetInstanceCount();
		Cfg.bUsingOverride = bOverride;
		Configs.Add(Cfg);
	};

	Append(TEXT("Trees.PineTrunk"), PineTrunkHism, bPineTrunkOverride);
	Append(TEXT("Trees.OakTrunk"), OakTrunkHism, bPineTrunkOverride);
	Append(TEXT("Boulders"), BoulderHism, bBoulderOverride);
	Append(TEXT("Shrubs"), ShrubHism, bFoliageOverride);
	Append(TEXT("GrassClumps"), GrassClumpHism, bGrassOverride);
	Append(TEXT("Camp.Crates"), CampCrateHism, bCampCrateOverride);
	Append(TEXT("Camp.Tent"), CampTentHism, bCampTentOverride);
	Append(TEXT("Camp.Signpost"), CampSignpostHism, bCampSignpostOverride);
	Append(TEXT("Camp.FireLogs"), CampfireLogsHism, bCampfireLogsOverride);
	return Configs;
}

TArray<FAethervalePropMaterialAudit> AAethervaleZonePropsActor::GetPropMaterialAudits() const
{
	TArray<FAethervalePropMaterialAudit> Audits;
	auto AuditComp = [&Audits](FName Name, const UStaticMeshComponent* Comp, bool bOverride)
	{
		if (!Comp)
		{
			return;
		}
		const UMaterialInterface* Mat = Comp->GetMaterial(0);
		FAethervalePropMaterialAudit Rec;
		Rec.ComponentName = Name;
		Rec.MaterialName = Mat ? Mat->GetName() : TEXT("None");
		Rec.bHasNonNullMaterial = (Mat != nullptr);
		Rec.bIsWorldGridMaterial = IsMissingOrWorldGridMaterial(Mat);
		Rec.bUsingOverride = bOverride;
		Audits.Add(MoveTemp(Rec));
	};

	AuditComp(TEXT("PineTrunkHism"), PineTrunkHism, bPineTrunkOverride);
	AuditComp(TEXT("PineCanopyLowerHism"), PineCanopyLowerHism, bPineCanopyOverride);
	AuditComp(TEXT("OakTrunkHism"), OakTrunkHism, bPineTrunkOverride);
	AuditComp(TEXT("OakCanopyHism"), OakCanopyHism, bFoliageOverride);
	AuditComp(TEXT("BoulderHism"), BoulderHism, bBoulderOverride);
	AuditComp(TEXT("ShrubHism"), ShrubHism, bFoliageOverride);
	AuditComp(TEXT("GrassClumpHism"), GrassClumpHism, bGrassOverride);
	AuditComp(TEXT("CampCrateHism"), CampCrateHism, bCampCrateOverride);
	AuditComp(TEXT("CampStoneHism"), CampStoneHism, bBoulderOverride);
	AuditComp(TEXT("CampTentHism"), CampTentHism, bCampTentOverride);
	AuditComp(TEXT("CampSignpostHism"), CampSignpostHism, bCampSignpostOverride);
	AuditComp(TEXT("CampfireLogsHism"), CampfireLogsHism, bCampfireLogsOverride);
	AuditComp(TEXT("CampfireFlameMesh"), CampfireFlameMesh, bCampfireOverride);
	return Audits;
}

void AAethervaleZonePropsActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!bPropsBuilt || !FApp::CanEverRender() || IsRunningCommandlet())
	{
		return;
	}

	FlickerTime += DeltaSeconds;
	const float Pulse = 1.0f + 0.12f * FMath::Sin(FlickerTime * 7.3f) + 0.06f * FMath::Cos(FlickerTime * 13.1f);

	if (CampfireLight)
	{
		const float BaseIntensity = (ActiveZoneId == 2) ? 3200.0f : 3600.0f;
		CampfireLight->SetIntensity(BaseIntensity * FMath::Lerp(0.55f, 1.85f, NightLightFactor) * Pulse);
	}
	if (PortalLight)
	{
		const float PortalPulse = 1.0f + 0.14f * FMath::Sin(FlickerTime * 3.2f);
		PortalLight->SetIntensity(4200.0f * FMath::Lerp(0.75f, 1.65f, NightLightFactor) * PortalPulse);
	}
	if (PortalCoreMesh)
	{
		const float Shimmer = 1.0f + 0.04f * FMath::Sin(FlickerTime * 4.1f);
		PortalCoreMesh->SetWorldScale3D(FVector(1.55 * Shimmer, 0.22, 2.45 * Shimmer));
	}
	if (SecondaryPortalLight)
	{
		const float PortalPulse = 1.0f + 0.14f * FMath::Sin(FlickerTime * 3.2f);
		SecondaryPortalLight->SetIntensity(4200.0f * FMath::Lerp(0.75f, 1.65f, NightLightFactor) * PortalPulse);
	}
	if (SecondaryPortalCoreMesh && SecondaryPortalCoreMesh->IsVisible())
	{
		const float Shimmer = 1.0f + 0.04f * FMath::Sin(FlickerTime * 4.1f);
		SecondaryPortalCoreMesh->SetWorldScale3D(FVector(1.55 * Shimmer, 0.22, 2.45 * Shimmer));
	}
	if (CampfireFlameMesh)
	{
		CampfireFlameMesh->SetWorldScale3D(FVector(
			CampfireBaseScale.X * (0.94f + 0.08f * Pulse),
			CampfireBaseScale.Y * (0.94f + 0.08f * Pulse),
			CampfireBaseScale.Z * Pulse));
	}
}
