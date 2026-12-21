#include "AethervaleWaterActor.h"

#include "AethervaleTerrainActor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "ProceduralMeshComponent.h"

#if WITH_EDITOR
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#endif

#include "AethervaleCoords.h"

namespace
{
	constexpr int32 WaterGridRes = 17;          // 16x16 quads (289 vertices)
	constexpr double WaterExtentCm = 3400.0;    // 34 m x 34 m covering western pond basin (-22, 8)
	constexpr double PondCenterWireX = -22.0;
	constexpr double PondCenterWireZ = 8.0;
}

AAethervaleWaterActor::AAethervaleWaterActor()
{
	PrimaryActorTick.bCanEverTick = true;

	WaterMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("WaterMesh"));
	SetRootComponent(WaterMesh);
	WaterMesh->SetCastShadow(false);
	WaterMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void AAethervaleWaterActor::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	if (!bWaterBuilt)
	{
		BuildWaterSurface();
	}
}

void AAethervaleWaterActor::BeginPlay()
{
	Super::BeginPlay();
	if (!bWaterBuilt)
	{
		BuildWaterSurface();
	}
}

FVector AAethervaleWaterActor::GetPondCenterWorldLocation() const
{
	const aethervale::UnrealVec3 CenterUe = aethervale::FAethervaleCoords::WireToUnrealPos(
		{PondCenterWireX, WaterLevelMeters, PondCenterWireZ});
	return FVector(CenterUe.x, CenterUe.y, CenterUe.z);
}

UMaterialInterface* AAethervaleWaterActor::ResolveWaterMaterial()
{
	if (CachedWaterMaterial)
	{
		return CachedWaterMaterial;
	}

	if (UMaterialInterface* AuthoredMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_Zone1_Water.M_Zone1_Water")))
	{
		CachedWaterMaterial = AuthoredMat;
		return CachedWaterMaterial;
	}

#if WITH_EDITOR
	if (FApp::CanEverRender() && !IsRunningCommandlet())
	{
		if (UMaterial* WaterMat = NewObject<UMaterial>(GetTransientPackage(), NAME_None, RF_Transient))
		{
			WaterMat->BlendMode = BLEND_Translucent;
			WaterMat->TranslucencyLightingMode = TLM_Surface;

			UMaterialExpressionConstant3Vector* ColorNode = NewObject<UMaterialExpressionConstant3Vector>(WaterMat);
			ColorNode->Constant = FLinearColor(0.045f, 0.145f, 0.21f, 1.0f);

			UMaterialExpressionConstant* RoughNode = NewObject<UMaterialExpressionConstant>(WaterMat);
			RoughNode->R = 0.08f;

			UMaterialExpressionConstant* SpecNode = NewObject<UMaterialExpressionConstant>(WaterMat);
			SpecNode->R = 0.85f;

			UMaterialExpressionConstant* OpacityNode = NewObject<UMaterialExpressionConstant>(WaterMat);
			OpacityNode->R = 0.72f;

			WaterMat->GetExpressionCollection().AddExpression(ColorNode);
			WaterMat->GetExpressionCollection().AddExpression(RoughNode);
			WaterMat->GetExpressionCollection().AddExpression(SpecNode);
			WaterMat->GetExpressionCollection().AddExpression(OpacityNode);

			WaterMat->GetEditorOnlyData()->BaseColor.Connect(0, ColorNode);
			WaterMat->GetEditorOnlyData()->Roughness.Connect(0, RoughNode);
			WaterMat->GetEditorOnlyData()->Specular.Connect(0, SpecNode);
			WaterMat->GetEditorOnlyData()->Opacity.Connect(0, OpacityNode);

			WaterMat->PreEditChange(nullptr);
			WaterMat->PostEditChange();

			CachedWaterMaterial = WaterMat;
			return CachedWaterMaterial;
		}
	}
#endif

	if (UMaterialInterface* BaseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
	{
		if (UMaterialInstanceDynamic* DynMat = UMaterialInstanceDynamic::Create(BaseMat, this))
		{
			DynMat->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.06f, 0.20f, 0.28f, 1.0f));
			CachedWaterMaterial = DynMat;
			return CachedWaterMaterial;
		}
	}

	return nullptr;
}

bool AAethervaleWaterActor::BuildWaterSurface()
{
	if (!WaterMesh)
	{
		return false;
	}

	AAethervaleTerrainActor::LoadZone1Paths(&WaterLevelMeters);
	SetActorLocation(GetPondCenterWorldLocation());

	const int32 VertCount = WaterGridRes * WaterGridRes;
	BaseVertices.SetNumUninitialized(VertCount);
	AnimatedVertices.SetNumUninitialized(VertCount);
	AnimatedNormals.SetNumUninitialized(VertCount);
	UVs.SetNumUninitialized(VertCount);
	VertexColors.SetNumUninitialized(VertCount);

	const double HalfExtent = WaterExtentCm * 0.5;
	const double Step = WaterExtentCm / static_cast<double>(WaterGridRes - 1);

	for (int32 Row = 0; Row < WaterGridRes; ++Row)
	{
		for (int32 Col = 0; Col < WaterGridRes; ++Col)
		{
			const int32 Idx = Row * WaterGridRes + Col;
			const double LocalX = -HalfExtent + static_cast<double>(Col) * Step;
			const double LocalY = -HalfExtent + static_cast<double>(Row) * Step;

			BaseVertices[Idx] = FVector(LocalX, LocalY, 0.0);
			AnimatedVertices[Idx] = BaseVertices[Idx];
			AnimatedNormals[Idx] = FVector::UpVector;
			UVs[Idx] = FVector2D(
				static_cast<double>(Col) / static_cast<double>(WaterGridRes - 1),
				static_cast<double>(Row) / static_cast<double>(WaterGridRes - 1));
			VertexColors[Idx] = FLinearColor(0.06f, 0.18f, 0.25f, 0.72f);
		}
	}

	TArray<int32> Triangles;
	Triangles.Reserve((WaterGridRes - 1) * (WaterGridRes - 1) * 6);
	for (int32 Row = 0; Row < WaterGridRes - 1; ++Row)
	{
		for (int32 Col = 0; Col < WaterGridRes - 1; ++Col)
		{
			const int32 I00 = Row * WaterGridRes + Col;
			const int32 I10 = Row * WaterGridRes + (Col + 1);
			const int32 I01 = (Row + 1) * WaterGridRes + Col;
			const int32 I11 = (Row + 1) * WaterGridRes + (Col + 1);

			// Upward (+Z) winding in UE left-handed coordinates
			Triangles.Add(I00);
			Triangles.Add(I01);
			Triangles.Add(I11);

			Triangles.Add(I00);
			Triangles.Add(I11);
			Triangles.Add(I10);
		}
	}

	TArray<FProcMeshTangent> Tangents;
	WaterMesh->ClearAllMeshSections();
	WaterMesh->CreateMeshSection_LinearColor(0, AnimatedVertices, Triangles, AnimatedNormals, UVs, VertexColors, Tangents, false);

	if (UMaterialInterface* Mat = ResolveWaterMaterial())
	{
		WaterMesh->SetMaterial(0, Mat);
	}

	bWaterBuilt = true;
	return true;
}

void AAethervaleWaterActor::UpdateRippleVertices(float TimeSeconds)
{
	if (!bWaterBuilt || !WaterMesh || BaseVertices.Num() == 0)
	{
		return;
	}

	constexpr double K1 = 0.0045;
	constexpr double K2 = 0.0062;
	constexpr double Amp1 = 0.85;  // cm
	constexpr double Amp2 = 0.55;  // cm

	for (int32 i = 0; i < BaseVertices.Num(); ++i)
	{
		const double X = BaseVertices[i].X;
		const double Y = BaseVertices[i].Y;

		const double Phase1 = X * K1 + Y * (K1 * 0.7) + static_cast<double>(TimeSeconds) * 1.45;
		const double Phase2 = -X * (K2 * 0.6) + Y * K2 + static_cast<double>(TimeSeconds) * 1.95;

		const double Dz = FMath::Sin(Phase1) * Amp1 + FMath::Cos(Phase2) * Amp2;
		const double DzdX = FMath::Cos(Phase1) * Amp1 * K1 + FMath::Sin(Phase2) * Amp2 * (K2 * 0.6);
		const double DzdY = FMath::Cos(Phase1) * Amp1 * (K1 * 0.7) - FMath::Sin(Phase2) * Amp2 * K2;

		AnimatedVertices[i] = FVector(X, Y, Dz);
		AnimatedNormals[i] = FVector(-DzdX * 2.5, -DzdY * 2.5, 1.0).GetSafeNormal();
	}

	TArray<FProcMeshTangent> Tangents;
	WaterMesh->UpdateMeshSection_LinearColor(0, AnimatedVertices, AnimatedNormals, UVs, VertexColors, Tangents);
}

void AAethervaleWaterActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!bWaterBuilt || !FApp::CanEverRender() || IsRunningCommandlet())
	{
		return;
	}

	RippleTime += DeltaSeconds;
	UpdateRippleVertices(RippleTime);
}
