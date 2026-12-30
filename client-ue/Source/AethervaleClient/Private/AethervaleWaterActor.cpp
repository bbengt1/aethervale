#include "AethervaleWaterActor.h"

#include "AethervaleTerrainActor.h"
#include "AethervaleKingsmarket.h"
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
	constexpr int32 WaterGridRes = 17;
	constexpr double PondHalfExtentCm = 1450.0; // 14.5 m half-size covers the full western pond basin
}

const TCHAR* AAethervaleWaterActor::AuthoredWaterMaterialPath = TEXT("/Game/Materials/M_Zone1_Water.M_Zone1_Water");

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

bool AAethervaleWaterActor::SetZoneId(int32 NewZoneId)
{
	const int32 ClampedZone = FAethervaleZones::Resolve(NewZoneId);
	if (ActiveZoneId == ClampedZone && bWaterBuilt)
	{
		return true;
	}
	ActiveZoneId = ClampedZone;
	bWaterBuilt = false;
	return BuildWaterSurface();
}

FVector AAethervaleWaterActor::GetPondCenterWorldLocation() const
{
	// Zone 1: western pond (-22, -0.35, 8); Zone 2: mossy creek basin (-42, -0.60, -12).
	const double CenterX = (ActiveZoneId == 2) ? -42.0 : -22.0;
	const double CenterZ = (ActiveZoneId == 2) ? -12.0 : 8.0;
	const aethervale::UnrealVec3 Center = aethervale::FAethervaleCoords::WireToUnrealPos({CenterX, WaterLevelMeters, CenterZ});
	return FVector(Center.x, Center.y, Center.z);
}

void AAethervaleWaterActor::EvaluateRippleAtLocalXY(
	double LocalX,
	double LocalY,
	float TimeSeconds,
	double& OutDeltaZCm,
	FVector& OutNormal,
	FVector& OutTangent)
{
	constexpr double K1 = 0.0045;
	constexpr double K2 = 0.0062;
	constexpr double Amp1 = 0.85;  // cm
	constexpr double Amp2 = 0.55;  // cm

	const double Phase1 = LocalX * K1 + LocalY * (K1 * 0.7) + static_cast<double>(TimeSeconds) * 1.45;
	const double Phase2 = -LocalX * (K2 * 0.6) + LocalY * K2 + static_cast<double>(TimeSeconds) * 1.95;

	OutDeltaZCm = FMath::Sin(Phase1) * Amp1 + FMath::Cos(Phase2) * Amp2;
	const double DzdX = FMath::Cos(Phase1) * Amp1 * K1 + FMath::Sin(Phase2) * Amp2 * (K2 * 0.6);
	const double DzdY = FMath::Cos(Phase1) * Amp1 * (K1 * 0.7) - FMath::Sin(Phase2) * Amp2 * K2;

	OutNormal = FVector(-DzdX * 2.5, -DzdY * 2.5, 1.0).GetSafeNormal();
	OutTangent = FVector(1.0, 0.0, DzdX).GetSafeNormal();
}

UMaterialInterface* AAethervaleWaterActor::ResolveWaterMaterial()
{
	if (CachedWaterMaterial)
	{
		return CachedWaterMaterial;
	}

	if (UMaterialInterface* AuthoredMat = LoadObject<UMaterialInterface>(nullptr, AuthoredWaterMaterialPath))
	{
		CachedWaterMaterial = AuthoredMat;
		ActiveMaterialMode = EAethervaleWaterMaterialMode::AuthoredPbr;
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
			ActiveMaterialMode = EAethervaleWaterMaterialMode::TransientTranslucent;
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
			ActiveMaterialMode = EAethervaleWaterMaterialMode::BasicShapeFallback;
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

	AAethervaleTerrainActor::LoadZonePaths(ActiveZoneId, &WaterLevelMeters);
	SetActorLocation(GetPondCenterWorldLocation());

	const int32 VertexCount = WaterGridRes * WaterGridRes;
	BaseVertices.SetNumUninitialized(VertexCount);
	AnimatedVertices.SetNumUninitialized(VertexCount);
	AnimatedNormals.SetNumUninitialized(VertexCount);
	AnimatedTangents.SetNumUninitialized(VertexCount);
	UVs.SetNumUninitialized(VertexCount);
	VertexColors.SetNumUninitialized(VertexCount);

	for (int32 Row = 0; Row < WaterGridRes; ++Row)
	{
		const double V = static_cast<double>(Row) / static_cast<double>(WaterGridRes - 1);
		const double LocalY = FMath::Lerp(-PondHalfExtentCm, PondHalfExtentCm, V);
		for (int32 Col = 0; Col < WaterGridRes; ++Col)
		{
			const double U = static_cast<double>(Col) / static_cast<double>(WaterGridRes - 1);
			const double LocalX = FMath::Lerp(-PondHalfExtentCm, PondHalfExtentCm, U);
			const int32 Idx = Row * WaterGridRes + Col;

			BaseVertices[Idx] = FVector(LocalX, LocalY, 0.0);
			AnimatedVertices[Idx] = BaseVertices[Idx];
			AnimatedNormals[Idx] = FVector::UpVector;
			AnimatedTangents[Idx] = FProcMeshTangent(FVector(1.0, 0.0, 0.0), false);
			UVs[Idx] = FVector2D(U * 4.0, V * 4.0);
			VertexColors[Idx] = FLinearColor(0.05f, 0.16f, 0.24f, 0.72f);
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

	WaterMesh->ClearAllMeshSections();
	WaterMesh->CreateMeshSection_LinearColor(0, AnimatedVertices, Triangles, AnimatedNormals, UVs, VertexColors, AnimatedTangents, false);

	if (UMaterialInterface* Mat = ResolveWaterMaterial())
	{
		WaterMesh->SetMaterial(0, Mat);
	}

	bWaterBuilt = true;
	return true;
}

void AAethervaleWaterActor::ApplyRippleAtTime(float TimeSeconds)
{
	RippleTime = TimeSeconds;
	UpdateRippleVertices(TimeSeconds);
}

void AAethervaleWaterActor::UpdateRippleVertices(float TimeSeconds)
{
	if (!bWaterBuilt || !WaterMesh || BaseVertices.Num() == 0)
	{
		return;
	}

	for (int32 i = 0; i < BaseVertices.Num(); ++i)
	{
		const double X = BaseVertices[i].X;
		const double Y = BaseVertices[i].Y;

		double Dz = 0.0;
		FVector Normal = FVector::UpVector;
		FVector Tangent = FVector(1.0, 0.0, 0.0);
		EvaluateRippleAtLocalXY(X, Y, TimeSeconds, Dz, Normal, Tangent);

		AnimatedVertices[i] = FVector(X, Y, Dz);
		AnimatedNormals[i] = Normal;
		AnimatedTangents[i] = FProcMeshTangent(Tangent, false);
	}

	WaterMesh->UpdateMeshSection_LinearColor(0, AnimatedVertices, AnimatedNormals, UVs, VertexColors, AnimatedTangents);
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
