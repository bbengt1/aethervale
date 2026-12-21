#include "AethervaleTerrainActor.h"

#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"
#include "ProceduralMeshComponent.h"

#include "AethervaleCoords.h"
#include "HeightmapSampler.h"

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

bool AAethervaleTerrainActor::BuildTerrainMesh()
{
	if (!TerrainMesh)
	{
		return false;
	}

	const FString RelativePath = FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain/zone_1_heightmap.r16"));
	const FString FullPath = FPaths::ConvertRelativePathToFull(RelativePath);
	const FTCHARToUTF8 PathUtf8(*FullPath);

	aethervale::FHeightmapSampler Sampler;
	if (!Sampler.LoadFromR16File(std::string(PathUtf8.Get(), PathUtf8.Length())))
	{
		return false;
	}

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
	TArray<FLinearColor> VertexColors;
	TArray<FProcMeshTangent> Tangents;

	Vertices.SetNumUninitialized(VertexCount);
	Normals.SetNumUninitialized(VertexCount);
	UVs.SetNumUninitialized(VertexCount);
	VertexColors.SetNumUninitialized(VertexCount);
	Triangles.Reserve(IndexCount);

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
			UVs[Idx] = FVector2D(
				static_cast<double>(Gx) / static_cast<double>(Width - 1),
				static_cast<double>(Gz) / static_cast<double>(Height - 1)
			);

			// Elevation-based tint (pond bed -> meadow -> highland)
			if (Wy < Cfg.water_level)
			{
				VertexColors[Idx] = FLinearColor(0.42f, 0.36f, 0.24f, 1.0f);
			}
			else if (Wy < 3.5)
			{
				VertexColors[Idx] = FLinearColor(0.22f, 0.42f, 0.18f, 1.0f);
			}
			else
			{
				VertexColors[Idx] = FLinearColor(0.32f, 0.35f, 0.28f, 1.0f);
			}
		}
	}

	// Central-difference surface normals pointing upward (+Z) in UE left-handed coordinates
	for (int32 Gz = 0; Gz < Height; ++Gz)
	{
		const int32 GzPrev = FMath::Max(0, Gz - 1);
		const int32 GzNext = FMath::Min(Height - 1, Gz + 1);
		for (int32 Gx = 0; Gx < Width; ++Gx)
		{
			const int32 GxPrev = FMath::Max(0, Gx - 1);
			const int32 GxNext = FMath::Min(Width - 1, Gx + 1);

			const FVector& Left = Vertices[Gz * Width + GxPrev];
			const FVector& Right = Vertices[Gz * Width + GxNext];
			const FVector& North = Vertices[GzPrev * Width + Gx];
			const FVector& South = Vertices[GzNext * Width + Gx];

			const double Dy = Right.Y - Left.Y;
			const double Dx = North.X - South.X;
			const double DzDy = (FMath::Abs(Dy) > 1e-3) ? ((Right.Z - Left.Z) / Dy) : 0.0;
			const double DzDx = (FMath::Abs(Dx) > 1e-3) ? ((North.Z - South.Z) / Dx) : 0.0;

			Normals[Gz * Width + Gx] = FVector(-DzDx, -DzDy, 1.0).GetSafeNormal();
		}
	}

	// Front-facing upward (+Z) winding in UE left-handed coordinates:
	// Gx increases along +Y and Gz increases along -X, so (I00, I11, I10) and
	// (I00, I01, I11) produce upward-facing triangles visible from above (+Z).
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

	TerrainMesh->ClearAllMeshSections();
	TerrainMesh->CreateMeshSection_LinearColor(0, Vertices, Triangles, Normals, UVs, VertexColors, Tangents, false);

	if (UMaterialInterface* BaseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
	{
		if (UMaterialInstanceDynamic* DynMat = UMaterialInstanceDynamic::Create(BaseMat, this))
		{
			DynMat->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.24f, 0.42f, 0.19f, 1.0f));
			TerrainMesh->SetMaterial(0, DynMat);
		}
	}

	bTerrainBuilt = true;
	return true;
}
