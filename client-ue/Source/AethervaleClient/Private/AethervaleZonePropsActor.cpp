#include "AethervaleZonePropsActor.h"

#include "AethervaleTerrainActor.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "Misc/Paths.h"

#include "AethervaleCoords.h"
#include "HeightmapSampler.h"

namespace
{
	struct FClearanceZone
	{
		double WireX;
		double WireZ;
		double RadiusMeters;
	};

	/// Canonical spawn & NPC anchor points in Zone 1 that scattered props must never block.
	const TArray<FClearanceZone>& GetZone1ClearanceZones()
	{
		static const TArray<FClearanceZone> Zones = {
			{  0.0,   0.0, 9.0 },  // Starter camp spawn clearing
			{  8.0,  -8.0, 5.5 },  // Training Dummy
			{ 20.0, -20.0, 5.5 },  // Timber Wolf 1
			{-22.0, -18.0, 5.5 },  // Timber Wolf 2
			{ 15.0,  24.0, 5.5 },  // Timber Wolf 3
			{-28.0,  22.0, 5.5 },  // Wild Boar 1
			{ 32.0, -30.0, 5.5 },  // Wild Boar 2
		};
		return Zones;
	}

	bool IsBlockedByClearanceOrPath(
		double WireX,
		double WireZ,
		double ExtraPathMarginMeters,
		const TArray<FAethervaleTerrainPath>& Paths)
	{
		for (const FClearanceZone& Z : GetZone1ClearanceZones())
		{
			const double Dx = WireX - Z.WireX;
			const double Dz = WireZ - Z.WireZ;
			if (Dx * Dx + Dz * Dz < Z.RadiusMeters * Z.RadiusMeters)
			{
				return true;
			}
		}

		double PathHalfWidth = 1.5;
		const double DistToPath = AAethervaleTerrainActor::ComputeMinDistanceToPathsMeters(
			WireX, WireZ, Paths, &PathHalfWidth);
		if (DistToPath < PathHalfWidth + ExtraPathMarginMeters)
		{
			return true;
		}

		return false;
	}

	UStaticMesh* LoadOptionalMeshOrFallback(const TCHAR* OptionalPath, const TCHAR* FallbackPath)
	{
		if (OptionalPath)
		{
			if (UStaticMesh* Optional = LoadObject<UStaticMesh>(nullptr, OptionalPath))
			{
				return Optional;
			}
		}
		return LoadObject<UStaticMesh>(nullptr, FallbackPath);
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

	CampfireLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("CampfireLight"));
	CampfireLight->SetupAttachment(PropsRoot);
	CampfireLight->SetLightColor(FLinearColor(1.0f, 0.56f, 0.18f));
	CampfireLight->SetIntensity(3600.0f);
	CampfireLight->SetAttenuationRadius(1150.0f);
	CampfireLight->SetSourceRadius(18.0f);
	CampfireLight->SetCastShadows(true);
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

UHierarchicalInstancedStaticMeshComponent* AAethervaleZonePropsActor::CreateHism(
	const TCHAR* Name,
	UStaticMesh* Mesh,
	const FLinearColor& TintColor,
	bool bCastShadow)
{
	UHierarchicalInstancedStaticMeshComponent* Hism = NewObject<UHierarchicalInstancedStaticMeshComponent>(this, Name);
	if (!Hism)
	{
		return nullptr;
	}

	Hism->SetupAttachment(PropsRoot);
	Hism->SetStaticMesh(Mesh);
	Hism->SetCastShadow(bCastShadow);
	Hism->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	if (GetWorld())
	{
		Hism->RegisterComponent();
	}

	if (BaseShapeMat)
	{
		if (UMaterialInstanceDynamic* DynMat = UMaterialInstanceDynamic::Create(BaseShapeMat, this))
		{
			DynMat->SetVectorParameterValue(TEXT("Color"), TintColor);
			Hism->SetMaterial(0, DynMat);
		}
	}

	return Hism;
}

void AAethervaleZonePropsActor::BuildStarterCamp(const aethervale::FHeightmapSampler& Sampler)
{
	auto SampleWorldBase = [&Sampler](double WireX, double WireZ, double& OutGroundY) -> FVector
	{
		OutGroundY = Sampler.HeightAtWireMeters(WireX, WireZ);
		const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos({WireX, OutGroundY, WireZ});
		return FVector(UePos.x, UePos.y, UePos.z);
	};

	// 1. Starter Campfire at wire (-3.6, -3.2) — clear of (0,0) spawn and all 4 paths.
	{
		constexpr double FireX = -3.6;
		constexpr double FireZ = -3.2;
		double GroundY = 0.0;
		const FVector FireBase = SampleWorldBase(FireX, FireZ, GroundY);
		PlacedProps.Add({EAethervalePropKind::CampLandmark, FireX, FireZ, GroundY, FireBase});

		// Ring of 8 river stones around the fire pit
		constexpr int32 StoneCount = 8;
		for (int32 i = 0; i < StoneCount; ++i)
		{
			const double Angle = (2.0 * PI * static_cast<double>(i)) / static_cast<double>(StoneCount);
			const FVector Offset(FMath::Cos(Angle) * 62.0, FMath::Sin(Angle) * 62.0, 8.0);
			const FTransform StoneXf(
				FRotator(0.0, static_cast<double>(i) * 45.0, 0.0),
				FireBase + Offset,
				FVector(0.28, 0.22, 0.16));
			if (CampStoneHism)
			{
				CampStoneHism->AddInstance(StoneXf);
			}
		}

		// Crossed charred firewood logs
		if (CampWoodHism)
		{
			CampWoodHism->AddInstance(FTransform(FRotator(18.0, 25.0, 80.0), FireBase + FVector(0.0, 0.0, 14.0), FVector(0.12, 0.12, 0.85)));
			CampWoodHism->AddInstance(FTransform(FRotator(-16.0, 115.0, 82.0), FireBase + FVector(0.0, 0.0, 16.0), FVector(0.12, 0.12, 0.85)));
			CampWoodHism->AddInstance(FTransform(FRotator(14.0, 205.0, 78.0), FireBase + FVector(0.0, 0.0, 15.0), FVector(0.11, 0.11, 0.80)));
		}

		// Flame core + warm flickering point light
		if (CampfireFlameMesh)
		{
			if (UStaticMesh* ConeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cone.Cone")))
			{
				CampfireFlameMesh->SetStaticMesh(ConeMesh);
			}
			CampfireFlameMesh->SetWorldLocation(FireBase + FVector(0.0, 0.0, 36.0));
			CampfireFlameMesh->SetWorldScale3D(CampfireBaseScale);
			if (BaseShapeMat)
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

	// 2. Wooden Signpost at wire (4.2, -2.0) beside the NE/South crossroads.
	{
		constexpr double SignX = 4.2;
		constexpr double SignZ = -2.0;
		double GroundY = 0.0;
		const FVector SignBase = SampleWorldBase(SignX, SignZ, GroundY);
		PlacedProps.Add({EAethervalePropKind::CampLandmark, SignX, SignZ, GroundY, SignBase});

		if (CampWoodHism)
		{
			// Upright post (240 cm tall)
			CampWoodHism->AddInstance(FTransform(FRotator::ZeroRotator, SignBase + FVector(0.0, 0.0, 120.0), FVector(0.16, 0.16, 2.40)));
			// Directional sign planks pointing toward NE wolves, NW wolves, and Pond/Boars
			CampWoodHism->AddInstance(FTransform(FRotator(0.0, 42.0, 0.0), SignBase + FVector(28.0, 22.0, 205.0), FVector(0.95, 0.08, 0.22)));
			CampWoodHism->AddInstance(FTransform(FRotator(0.0, -38.0, 0.0), SignBase + FVector(-22.0, -24.0, 178.0), FVector(0.88, 0.08, 0.20)));
		}
	}

	// 3. Camp Supply Crates at wire (-4.8, 2.6)
	{
		constexpr double CrateX = -4.8;
		constexpr double CrateZ = 2.6;
		double GroundY = 0.0;
		const FVector CrateBase = SampleWorldBase(CrateX, CrateZ, GroundY);
		PlacedProps.Add({EAethervalePropKind::CampLandmark, CrateX, CrateZ, GroundY, CrateBase});

		if (CampWoodHism)
		{
			CampWoodHism->AddInstance(FTransform(FRotator(0.0, 18.0, 0.0), CrateBase + FVector(0.0, 0.0, 42.0), FVector(0.84, 0.84, 0.84)));
			CampWoodHism->AddInstance(FTransform(FRotator(0.0, -26.0, 0.0), CrateBase + FVector(92.0, -32.0, 34.0), FVector(0.68, 0.68, 0.68)));
			CampWoodHism->AddInstance(FTransform(FRotator(0.0, 7.0, 0.0), CrateBase + FVector(6.0, -4.0, 108.0), FVector(0.56, 0.56, 0.52)));
		}
	}

	// 4. Camp A-Frame Canvas Shelter at wire (-6.6, -1.2) facing the campfire
	{
		constexpr double TentX = -6.6;
		constexpr double TentZ = -1.2;
		double GroundY = 0.0;
		const FVector TentBase = SampleWorldBase(TentX, TentZ, GroundY);
		PlacedProps.Add({EAethervalePropKind::CampLandmark, TentX, TentZ, GroundY, TentBase});

		if (CampCanvasHism)
		{
			// Two angled canvas roof panels forming an A-frame tent
			CampCanvasHism->AddInstance(FTransform(FRotator(0.0, 20.0, 38.0), TentBase + FVector(-48.0, -18.0, 96.0), FVector(2.35, 0.08, 2.05)));
			CampCanvasHism->AddInstance(FTransform(FRotator(0.0, 20.0, -38.0), TentBase + FVector(48.0, 18.0, 96.0), FVector(2.35, 0.08, 2.05)));
		}
		if (CampWoodHism)
		{
			// Front & rear ridge poles
			CampWoodHism->AddInstance(FTransform(FRotator(0.0, 20.0, 0.0), TentBase + FVector(105.0, 38.0, 96.0), FVector(0.10, 0.10, 1.92)));
			CampWoodHism->AddInstance(FTransform(FRotator(0.0, 20.0, 0.0), TentBase + FVector(-105.0, -38.0, 96.0), FVector(0.10, 0.10, 1.92)));
		}
	}
}

bool AAethervaleZonePropsActor::BuildZoneProps()
{
	const FString RelativePath = FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain/zone_1_heightmap.r16"));
	const FString FullPath = FPaths::ConvertRelativePathToFull(RelativePath);
	const FTCHARToUTF8 PathUtf8(*FullPath);

	aethervale::FHeightmapSampler Sampler;
	if (!Sampler.LoadFromR16File(std::string(PathUtf8.Get(), PathUtf8.Length())))
	{
		return false;
	}

	double WaterLevelMeters = -0.35;
	const TArray<FAethervaleTerrainPath> Paths = AAethervaleTerrainActor::LoadZone1Paths(&WaterLevelMeters);

	BaseShapeMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));

	UStaticMesh* CylinderMesh = LoadOptionalMeshOrFallback(TEXT("/Game/Props/SM_TreeTrunk.SM_TreeTrunk"), TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	UStaticMesh* ConeMesh = LoadOptionalMeshOrFallback(TEXT("/Game/Props/SM_PineCanopy.SM_PineCanopy"), TEXT("/Engine/BasicShapes/Cone.Cone"));
	UStaticMesh* SphereMesh = LoadOptionalMeshOrFallback(TEXT("/Game/Props/SM_FoliageCluster.SM_FoliageCluster"), TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	UStaticMesh* RockMesh = LoadOptionalMeshOrFallback(TEXT("/Game/Props/SM_Boulder.SM_Boulder"), TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	UStaticMesh* CubeMesh = LoadOptionalMeshOrFallback(TEXT("/Game/Props/SM_WoodCrate.SM_WoodCrate"), TEXT("/Engine/BasicShapes/Cube.Cube"));

	PineTrunkHism = CreateHism(TEXT("PineTrunkHism"), CylinderMesh, FLinearColor(0.20f, 0.13f, 0.08f, 1.0f), true);
	PineCanopyLowerHism = CreateHism(TEXT("PineCanopyLowerHism"), ConeMesh, FLinearColor(0.08f, 0.21f, 0.11f, 1.0f), true);
	PineCanopyUpperHism = CreateHism(TEXT("PineCanopyUpperHism"), ConeMesh, FLinearColor(0.11f, 0.26f, 0.13f, 1.0f), true);

	OakTrunkHism = CreateHism(TEXT("OakTrunkHism"), CylinderMesh, FLinearColor(0.24f, 0.16f, 0.10f, 1.0f), true);
	OakCanopyHism = CreateHism(TEXT("OakCanopyHism"), SphereMesh, FLinearColor(0.15f, 0.30f, 0.12f, 1.0f), true);

	BoulderHism = CreateHism(TEXT("BoulderHism"), RockMesh, FLinearColor(0.29f, 0.30f, 0.32f, 1.0f), true);
	ShrubHism = CreateHism(TEXT("ShrubHism"), SphereMesh, FLinearColor(0.14f, 0.28f, 0.11f, 1.0f), false);

	CampWoodHism = CreateHism(TEXT("CampWoodHism"), CubeMesh, FLinearColor(0.28f, 0.18f, 0.10f, 1.0f), true);
	CampStoneHism = CreateHism(TEXT("CampStoneHism"), RockMesh, FLinearColor(0.32f, 0.31f, 0.30f, 1.0f), true);
	CampCanvasHism = CreateHism(TEXT("CampCanvasHism"), CubeMesh, FLinearColor(0.62f, 0.54f, 0.40f, 1.0f), true);

	PlacedProps.Reset();

	// 1. Starter camp landmarks around (0, 0)
	BuildStarterCamp(Sampler);

	// 2. Deterministic seeded scatter across Zone 1 [-88, 88] m
	FRandomStream Rng(13370901);
	TArray<FVector2D> PlacedTreePositions;

	auto HasNearbyTree = [&PlacedTreePositions](double X, double Z, double MinDistSq) -> bool
	{
		for (const FVector2D& P : PlacedTreePositions)
		{
			const double Dx = X - P.X;
			const double Dz = Z - P.Y;
			if (Dx * Dx + Dz * Dz < MinDistSq)
			{
				return true;
			}
		}
		return false;
	};

	// Pine trees (conifers across mid-slopes and valley rim)
	int32 PinePlaced = 0;
	for (int32 Attempt = 0; Attempt < 600 && PinePlaced < 65; ++Attempt)
	{
		const double Wx = Rng.FRandRange(-88.0f, 88.0f);
		const double Wz = Rng.FRandRange(-88.0f, 88.0f);
		if (IsBlockedByClearanceOrPath(Wx, Wz, 2.2, Paths))
		{
			continue;
		}
		if (HasNearbyTree(Wx, Wz, 20.25)) // >= 4.5 m spacing
		{
			continue;
		}

		const double Wy = Sampler.HeightAtWireMeters(Wx, Wz);
		if (Wy < WaterLevelMeters + 0.50 || Wy > 18.0)
		{
			continue;
		}

		const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos({Wx, Wy, Wz});
		const FVector BaseLoc(UePos.x, UePos.y, UePos.z);
		const double Scale = Rng.FRandRange(0.85f, 1.45f);
		const double Yaw = Rng.FRandRange(0.0f, 360.0f);

		if (PineTrunkHism)
		{
			PineTrunkHism->AddInstance(FTransform(
				FRotator(0.0, Yaw, 0.0),
				BaseLoc + FVector(0.0, 0.0, 145.0 * Scale),
				FVector(0.36 * Scale, 0.36 * Scale, 3.10 * Scale)));
		}
		if (PineCanopyLowerHism)
		{
			PineCanopyLowerHism->AddInstance(FTransform(
				FRotator(0.0, Yaw, 0.0),
				BaseLoc + FVector(0.0, 0.0, 315.0 * Scale),
				FVector(2.35 * Scale, 2.35 * Scale, 2.90 * Scale)));
		}
		if (PineCanopyUpperHism)
		{
			PineCanopyUpperHism->AddInstance(FTransform(
				FRotator(0.0, Yaw + 28.0, 0.0),
				BaseLoc + FVector(0.0, 0.0, 485.0 * Scale),
				FVector(1.65 * Scale, 1.65 * Scale, 2.50 * Scale)));
		}

		PlacedTreePositions.Add(FVector2D(Wx, Wz));
		PlacedProps.Add({EAethervalePropKind::PineTree, Wx, Wz, Wy, BaseLoc});
		++PinePlaced;
	}

	// Oak / Broadleaf trees (valley meadows & gentle hills)
	int32 OakPlaced = 0;
	for (int32 Attempt = 0; Attempt < 450 && OakPlaced < 35; ++Attempt)
	{
		const double Wx = Rng.FRandRange(-78.0f, 78.0f);
		const double Wz = Rng.FRandRange(-78.0f, 78.0f);
		if (IsBlockedByClearanceOrPath(Wx, Wz, 2.4, Paths))
		{
			continue;
		}
		if (HasNearbyTree(Wx, Wz, 25.0)) // >= 5.0 m spacing
		{
			continue;
		}

		const double Wy = Sampler.HeightAtWireMeters(Wx, Wz);
		if (Wy < WaterLevelMeters + 0.45 || Wy > 9.5)
		{
			continue;
		}

		const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos({Wx, Wy, Wz});
		const FVector BaseLoc(UePos.x, UePos.y, UePos.z);
		const double Scale = Rng.FRandRange(0.90f, 1.35f);
		const double Yaw = Rng.FRandRange(0.0f, 360.0f);

		if (OakTrunkHism)
		{
			OakTrunkHism->AddInstance(FTransform(
				FRotator(0.0, Yaw, 0.0),
				BaseLoc + FVector(0.0, 0.0, 130.0 * Scale),
				FVector(0.46 * Scale, 0.46 * Scale, 2.70 * Scale)));
		}
		if (OakCanopyHism)
		{
			OakCanopyHism->AddInstance(FTransform(
				FRotator(0.0, Yaw, 0.0),
				BaseLoc + FVector(0.0, 0.0, 325.0 * Scale),
				FVector(2.80 * Scale, 2.65 * Scale, 2.15 * Scale)));
			OakCanopyHism->AddInstance(FTransform(
				FRotator(0.0, Yaw + 70.0, 0.0),
				BaseLoc + FVector(75.0 * Scale, -45.0 * Scale, 290.0 * Scale),
				FVector(1.85 * Scale, 1.85 * Scale, 1.55 * Scale)));
		}

		PlacedTreePositions.Add(FVector2D(Wx, Wz));
		PlacedProps.Add({EAethervalePropKind::OakTree, Wx, Wz, Wy, BaseLoc});
		++OakPlaced;
	}

	// Boulders / Highland rocks (slopes, shoreline banks, and rim outcrops)
	int32 BouldersPlaced = 0;
	for (int32 Attempt = 0; Attempt < 500 && BouldersPlaced < 55; ++Attempt)
	{
		const double Wx = Rng.FRandRange(-88.0f, 88.0f);
		const double Wz = Rng.FRandRange(-88.0f, 88.0f);
		if (IsBlockedByClearanceOrPath(Wx, Wz, 1.8, Paths))
		{
			continue;
		}

		const double Wy = Sampler.HeightAtWireMeters(Wx, Wz);
		if (Wy < WaterLevelMeters + 0.05)
		{
			continue;
		}

		const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos({Wx, Wy, Wz});
		const FVector BaseLoc(UePos.x, UePos.y, UePos.z);
		const double Sx = Rng.FRandRange(0.70f, 2.10f);
		const double Sy = Rng.FRandRange(0.65f, 1.95f);
		const double Sz = Rng.FRandRange(0.45f, 1.25f);
		const double Yaw = Rng.FRandRange(0.0f, 360.0f);

		if (BoulderHism)
		{
			// Sit slightly embedded so boulders never appear floating on slopes
			BoulderHism->AddInstance(FTransform(
				FRotator(Rng.FRandRange(-8.0f, 8.0f), Yaw, Rng.FRandRange(-8.0f, 8.0f)),
				BaseLoc + FVector(0.0, 0.0, Sz * 28.0),
				FVector(Sx, Sy, Sz)));
		}

		PlacedProps.Add({EAethervalePropKind::Boulder, Wx, Wz, Wy, BaseLoc});
		++BouldersPlaced;
	}

	// Shrubs / Meadow bushes
	int32 ShrubsPlaced = 0;
	for (int32 Attempt = 0; Attempt < 500 && ShrubsPlaced < 70; ++Attempt)
	{
		const double Wx = Rng.FRandRange(-82.0f, 82.0f);
		const double Wz = Rng.FRandRange(-82.0f, 82.0f);
		if (IsBlockedByClearanceOrPath(Wx, Wz, 1.6, Paths))
		{
			continue;
		}

		const double Wy = Sampler.HeightAtWireMeters(Wx, Wz);
		if (Wy < WaterLevelMeters + 0.35 || Wy > 11.0)
		{
			continue;
		}

		const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos({Wx, Wy, Wz});
		const FVector BaseLoc(UePos.x, UePos.y, UePos.z);
		const double S = Rng.FRandRange(0.55f, 1.15f);

		if (ShrubHism)
		{
			ShrubHism->AddInstance(FTransform(
				FRotator(0.0, Rng.FRandRange(0.0f, 360.0f), 0.0),
				BaseLoc + FVector(0.0, 0.0, 24.0 * S),
				FVector(1.05 * S, 0.95 * S, 0.65 * S)));
		}

		PlacedProps.Add({EAethervalePropKind::Shrub, Wx, Wz, Wy, BaseLoc});
		++ShrubsPlaced;
	}

	bPropsBuilt = true;
	return true;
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
		CampfireLight->SetIntensity(3600.0f * Pulse);
	}
	if (CampfireFlameMesh)
	{
		CampfireFlameMesh->SetWorldScale3D(FVector(
			CampfireBaseScale.X * (0.94f + 0.08f * Pulse),
			CampfireBaseScale.Y * (0.94f + 0.08f * Pulse),
			CampfireBaseScale.Z * Pulse));
	}
}
