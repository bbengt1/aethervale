#include "AethervaleZonePropsActor.h"

#include "AethervaleKingsmarket.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

#include "AethervaleCoords.h"
#include "HeightmapSampler.h"

namespace AethervaleTownPropsDetail
{
	FVector ToUnreal(double X, double Y, double Z)
	{
		const aethervale::UnrealVec3 U = aethervale::FAethervaleCoords::WireToUnrealPos({ X, Y, Z });
		return FVector(U.x, U.y, U.z);
	}
}

void AAethervaleZonePropsActor::ClearKingsmarket()
{
	for (UInstancedStaticMeshComponent* Comp : TownMeshes)
	{
		if (Comp) { Comp->DestroyComponent(); }
	}
	for (UInstancedStaticMeshComponent* Comp : TownRoofs)
	{
		if (Comp) { Comp->DestroyComponent(); }
	}
	for (UPointLightComponent* Light : TownLights)
	{
		if (Light) { Light->DestroyComponent(); }
	}
	TownMeshes.Reset();
	TownRoofs.Reset();
	TownLights.Reset();
	TownBodies.Reset();
	TownLayout = FAethervaleTownLayout();
}

void AAethervaleZonePropsActor::BuildKingsmarket(const TArray<FAethervaleTownCollider>& Colliders)
{
	ClearKingsmarket();
	TownLayout = FAethervaleKingsmarket::BuildLayout(Colliders);
	if (ActiveZoneId == FAethervaleZones::Kingsmarket)
	{
		// The first portal uses the shared portal meshes; draw the others here.
		const TArray<FAethervaleTownPortal>& Portals = FAethervaleKingsmarket::GetPortals();
		for (int32 i = 1; i < Portals.Num(); ++i)
		{
			auto AddPart = [this, &Portals, i](EAethervaleTownPaint Paint, bool bCyl, double DZ, double HW, double HD, double Y0, double Y1)
			{
				FAethervaleTownPart& P = TownLayout.Parts.AddDefaulted_GetRef();
				P.Paint = Paint;
				P.bCylinder = bCyl;
				P.X = Portals[i].WireXZ.X;
				P.Z = Portals[i].WireXZ.Y + DZ;
				P.HalfW = HW;
				P.HalfD = HD;
				P.YMin = Y0;
				P.YMax = Y1;
			};
			AddPart(EAethervaleTownPaint::DarkStone, false, -1.45, 0.31, 0.34, 0.0, 3.2);
			AddPart(EAethervaleTownPaint::DarkStone, false, 1.45, 0.31, 0.34, 0.0, 3.2);
			AddPart(EAethervaleTownPaint::DarkStone, false, 0.0, 0.36, 1.8, 3.1, 3.65);
			AddPart(EAethervaleTownPaint::PortalGlow, true, 0.0, 1.7, 1.7, 0.0, 0.08);
			AddPart(EAethervaleTownPaint::PortalGlow, false, 0.0, 0.08, 0.8, 0.6, 2.9);
		}
	}

	UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	UStaticMesh* Cylinder = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	auto MakeComp = [this](UStaticMesh* Mesh, EAethervaleTownPaint Paint, bool bShadow, bool bCameraBlocker) -> UInstancedStaticMeshComponent*
	{
		UInstancedStaticMeshComponent* Comp = NewObject<UInstancedStaticMeshComponent>(this);
		Comp->SetupAttachment(PropsRoot);
		Comp->SetStaticMesh(Mesh);
		Comp->SetCastShadow(bShadow);
		if (bCameraBlocker)
		{
			// Camera queries only: movement, NPC placement and interaction remain governed by the server colliders.
			Comp->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Comp->SetCollisionObjectType(ECC_WorldStatic);
			Comp->SetCollisionResponseToAllChannels(ECR_Ignore);
			Comp->SetCollisionResponseToChannel(ECC_Camera, ECR_Block);
			Comp->SetGenerateOverlapEvents(false);
			Comp->SetCanEverAffectNavigation(false);
		}
		else
		{
			Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		}
		Comp->SetCullDistances(0, 0); // the whole town stays visible
		if (GetWorld())
		{
			Comp->RegisterComponent();
		}
		if (BaseShapeMat)
		{
			if (UMaterialInstanceDynamic* Mat = UMaterialInstanceDynamic::Create(BaseShapeMat, this))
			{
				Mat->SetVectorParameterValue(TEXT("Color"), FAethervaleKingsmarket::PaintColor(Paint));
				Comp->SetMaterial(0, Mat);
			}
		}
		return Comp;
	};

	TMap<int32, int32> Buckets;
	TownRoofs.SetNum(TownLayout.Buildings.Num());
	for (const FAethervaleTownPart& Part : TownLayout.Parts)
	{
		if (Part.RoofOf != INDEX_NONE)
		{
			if (!TownRoofs[Part.RoofOf])
			{
				// One component per roof, tinted with the building's accent.
				const FAethervaleTownPart* Tinted = TownLayout.Parts.FindByPredicate([&Part](const FAethervaleTownPart& O)
				{
					return O.RoofOf == Part.RoofOf && O.Paint != EAethervaleTownPaint::DarkTimber;
				});
				TownRoofs[Part.RoofOf] = MakeComp(Cube, Tinted ? Tinted->Paint : Part.Paint, true, true);
			}
			TownRoofs[Part.RoofOf]->AddInstance(FAethervaleKingsmarket::PartTransform(Part));
			continue;
		}
		const bool bCameraBlocker = Part.CeilingOf != INDEX_NONE || Part.WallOf != INDEX_NONE;
		const int32 Key = (static_cast<int32>(Part.Paint) * 2 + (Part.bCylinder ? 1 : 0)) * 2 + (bCameraBlocker ? 1 : 0);
		int32 Bucket = INDEX_NONE;
		if (const int32* Found = Buckets.Find(Key))
		{
			Bucket = *Found;
		}
		else
		{
			const bool bShadow = Part.Paint != EAethervaleTownPaint::Paving && Part.Paint != EAethervaleTownPaint::Glow
				&& Part.Paint != EAethervaleTownPaint::Fire && Part.Paint != EAethervaleTownPaint::PortalGlow;
			Bucket = TownMeshes.Add(MakeComp(Part.bCylinder ? Cylinder : Cube, Part.Paint, bShadow, bCameraBlocker));
			Buckets.Add(Key, Bucket);
		}
		const int32 Instance = TownMeshes[Bucket]->AddInstance(FAethervaleKingsmarket::PartTransform(Part));
		if (Part.bBody)
		{
			TownBodies.Add(Part.ColliderId, TPair<int32, int32>(Bucket, Instance));
		}
	}

	for (const FAethervaleTownLight& Lt : TownLayout.Lights)
	{
		UPointLightComponent* Light = NewObject<UPointLightComponent>(this);
		Light->SetupAttachment(PropsRoot);
		Light->SetRelativeLocation(AethervaleTownPropsDetail::ToUnreal(Lt.X, Lt.Y, Lt.Z));
		Light->SetLightColor(FLinearColor(1.0f, 0.72f, 0.42f));
		Light->SetIntensity(6000.0f);
		Light->SetAttenuationRadius(static_cast<float>(Lt.RadiusMeters * 100.0));
		Light->SetCastShadows(false);
		if (GetWorld())
		{
			Light->RegisterComponent();
		}
		TownLights.Add(Light);
	}
}

void AAethervaleZonePropsActor::BuildKingsmarketZone(const aethervale::FHeightmapSampler& Sampler, UStaticMesh* CampfireMesh)
{
	TArray<FAethervaleTownCollider> Colliders;
	FAethervaleKingsmarket::LoadColliders(Colliders);
	BuildKingsmarket(Colliders);

	for (const FAethervaleTownCollider& C : TownLayout.Colliders)
	{
		const double Ground = Sampler.HeightAtWireMeters(C.X, C.Z);
		PlacedProps.Add({ EAethervalePropKind::CampLandmark, C.X, C.Z, Ground, AethervaleTownPropsDetail::ToUnreal(C.X, Ground, C.Z) });
	}

	// Reuse the campfire flame and light in the blacksmith's forge.
	const FVector Forge = AethervaleTownPropsDetail::ToUnreal(TownLayout.ForgeWire.X, TownLayout.ForgeWire.Y, TownLayout.ForgeWire.Z);
	if (CampfireFlameMesh)
	{
		if (CampfireMesh) { CampfireFlameMesh->SetStaticMesh(CampfireMesh); }
		if (!bCampfireOverride && BaseShapeMat)
		{
			if (UMaterialInstanceDynamic* FlameMat = UMaterialInstanceDynamic::Create(BaseShapeMat, this))
			{
				FlameMat->SetVectorParameterValue(TEXT("Color"), FLinearColor(1.0f, 0.45f, 0.08f, 1.0f));
				CampfireFlameMesh->SetMaterial(0, FlameMat);
			}
		}
		CampfireBaseScale = bCampfireOverride ? FVector(1.0f) : FVector(0.42f, 0.42f, 0.68f);
		CampfireFlameMesh->SetWorldLocation(Forge + FVector(0.0, 0.0, bCampfireOverride ? 0.0 : 30.0));
		CampfireFlameMesh->SetWorldScale3D(CampfireBaseScale);
		CampfireFlameMesh->SetVisibility(TownLayout.bHasForge, false);
	}
	if (CampfireLight)
	{
		CampfireLight->SetWorldLocation(Forge + FVector(0.0, 0.0, 80.0));
		CampfireLight->SetVisibility(TownLayout.bHasForge, false);
	}

	const FVector2D Portal = GetActivePortalWireLocation();
	BuildRunestonePortal(Sampler, Portal.X, Portal.Y, FLinearColor(0.22f, 0.90f, 0.76f, 1.0f));
	// The other return portals are drawn with the town geometry; record where they stand for targeting.
	const TArray<FAethervaleTownPortal>& ZonePortals = FAethervaleKingsmarket::GetZonePortals(FAethervaleZones::Kingsmarket);
	for (int32 i = 1; i < ZonePortals.Num(); ++i)
	{
		const FVector2D Other = ZonePortals[i].WireXZ;
		PortalBases.Add(AethervaleTownPropsDetail::ToUnreal(Other.X, Sampler.HeightAtWireMeters(Other.X, Other.Y), Other.Y));
	}
}

bool AAethervaleZonePropsActor::GetKingsmarketBodyTransform(const FString& ColliderId, FTransform& OutTransform) const
{
	const TPair<int32, int32>* Found = TownBodies.Find(ColliderId);
	return Found && TownMeshes.IsValidIndex(Found->Key) && TownMeshes[Found->Key]
		&& TownMeshes[Found->Key]->GetInstanceTransform(Found->Value, OutTransform, true);
}

int32 AAethervaleZonePropsActor::GetKingsmarketInstanceCount() const
{
	int32 Count = 0;
	for (const UInstancedStaticMeshComponent* Comp : TownMeshes) { Count += Comp ? Comp->GetInstanceCount() : 0; }
	for (const UInstancedStaticMeshComponent* Comp : TownRoofs) { Count += Comp ? Comp->GetInstanceCount() : 0; }
	return Count;
}

void AAethervaleZonePropsActor::UpdateKingsmarketRoofs(double WireX, double WireZ)
{
	(void)WireX;
	(void)WireZ;
	for (UInstancedStaticMeshComponent* Roof : TownRoofs)
	{
		if (Roof)
		{
			Roof->SetVisibility(true, false);
			Roof->SetHiddenInGame(false);
		}
	}
}

bool AAethervaleZonePropsActor::IsKingsmarketRoofHidden(int32 BuildingIndex) const
{
	const UInstancedStaticMeshComponent* Roof = GetKingsmarketRoof(BuildingIndex);
	return Roof && (!Roof->IsVisible() || Roof->bHiddenInGame);
}

const UInstancedStaticMeshComponent* AAethervaleZonePropsActor::GetKingsmarketRoof(int32 BuildingIndex) const
{
	return TownRoofs.IsValidIndex(BuildingIndex) ? TownRoofs[BuildingIndex].Get() : nullptr;
}
