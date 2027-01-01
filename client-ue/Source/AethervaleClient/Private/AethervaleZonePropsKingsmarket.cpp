#include "AethervaleZonePropsActor.h"

#include "AethervaleKingsmarket.h"
#include "AethervaleKingsmarketKit.h"
#include "AethervaleFabAssetRegistry.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

#include "AethervaleCoords.h"

namespace
{
	TArray<FString> GLastKingsmarketKitFitReport;

	void PrintKingsmarketKitFitReport()
	{
		if (GLastKingsmarketKitFitReport.Num() == 0)
		{
			UE_LOG(LogTemp, Log, TEXT("Kingsmarket kit fit: no report yet (enter Kingsmarket first)"));
			return;
		}
		for (const FString& Line : GLastKingsmarketKitFitReport)
		{
			UE_LOG(LogTemp, Log, TEXT("%s"), *Line);
		}
	}

	FAutoConsoleCommand KingsmarketKitFitReportCommand(
		TEXT("av.KingsmarketKitReport"),
		TEXT("Print the last Kingsmarket kit fit report, one line per building."),
		FConsoleCommandDelegate::CreateStatic(&PrintKingsmarketKitFitReport));
}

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
	TownPartInstances.Reset();
	for (UStaticMeshComponent* Comp : TownKitMeshes)
	{
		if (Comp) { Comp->DestroyComponent(); }
	}
	TownKitMeshes.Reset();
	TownKitPlan = FAethervaleKitPlan();
	TownRoofVisibilityWrites = 0;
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
			const int32 RoofInstance = TownRoofs[Part.RoofOf]->AddInstance(FAethervaleKingsmarket::PartTransform(Part));
			TownPartInstances.Add(TPair<int32, int32>(-(Part.RoofOf + 1), RoofInstance));
			continue;
		}
		const bool bCameraBlocker = Part.CeilingOf != INDEX_NONE || Part.WallOf != INDEX_NONE || Part.bFortification;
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
		TownPartInstances.Add(TPair<int32, int32>(Bucket, Instance));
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
		// Runtime-spawned lights must be movable; a stationary light has no baked data here and stays dark.
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetIntensity(20000.0f);
		Light->SetAttenuationRadius(static_cast<float>(Lt.RadiusMeters * 100.0));
		Light->SetCastShadows(false);
		Light->SetIndirectLightingIntensity(1.0f);
		Light->ComponentTags.Add(FName(TEXT("KingsmarketInteriorLight")));
		if (GetWorld())
		{
			Light->RegisterComponent();
		}
		TownLights.Add(Light);
	}

	ApplyKingsmarketKit();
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
		// Only touch a roof whose visibility actually differs, so repeated calls do no render-state work.
		if (Roof && (!Roof->IsVisible() || Roof->bHiddenInGame))
		{
			Roof->SetVisibility(true, false);
			Roof->SetHiddenInGame(false);
			++TownRoofVisibilityWrites;
		}
	}
}

int32 AAethervaleZonePropsActor::GetKingsmarketRoofVisibilityWrites() const
{
	return TownRoofVisibilityWrites;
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

namespace AethervaleTownKitDetail
{
	const TCHAR* const SlotIds[] = {
		TEXT("km_arch_blacksmith"), TEXT("km_arch_blacksmith_roof"),
		TEXT("km_arch_armorer"), TEXT("km_arch_tailor"), TEXT("km_arch_alchemist"),
		TEXT("km_arch_bowyer"), TEXT("km_arch_general_goods"),
		TEXT("km_arch_provisioner"), TEXT("km_arch_provisioner_roof"),
		TEXT("km_arch_auction_house"), TEXT("km_arch_auction_house_roof"),
		TEXT("km_arch_city_wall"), TEXT("km_arch_gate"), TEXT("km_arch_gate_tower"),
		TEXT("km_arch_market_cross"), TEXT("km_arch_well"), TEXT("km_arch_stall"), TEXT("km_arch_lantern"),
	};

	bool IncludesRoof(const FString& SlotId)
	{
		// Smithy and tavern structures ship without their slate roof.
		return SlotId != TEXT("km_arch_blacksmith") && SlotId != TEXT("km_arch_provisioner")
			&& SlotId != TEXT("km_arch_auction_house");
	}

	struct FManifestDoor
	{
		FString PreferredPath;
		FString Side;
		double OffsetCm = 0.0;
		FString Hold;
	};

	/** Door settings from the committed slot manifest, so they apply to existing local bindings of the same mesh. */
	TMap<FString, FManifestDoor> LoadManifestDoors()
	{
		TMap<FString, FManifestDoor> Result;
		FString JsonText;
		const FString Path = FPaths::Combine(FPaths::ProjectConfigDir(), TEXT("fab_asset_slots.json"));
		if (!FPaths::FileExists(Path) || !FFileHelper::LoadFileToString(JsonText, *Path))
		{
			return Result;
		}
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
		const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
		if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid()
			|| !Root->TryGetArrayField(TEXT("slots"), Entries) || !Entries)
		{
			UE_LOG(LogTemp, Warning, TEXT("Kingsmarket kit: could not read door settings from %s"), *Path);
			return Result;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Entries)
		{
			const TSharedPtr<FJsonObject>* Obj = nullptr;
			if (!Value.IsValid() || !Value->TryGetObject(Obj) || !Obj || !Obj->IsValid())
			{
				continue;
			}
			FString Id;
			FManifestDoor Door;
			if ((*Obj)->TryGetStringField(TEXT("slot_id"), Id) && (*Obj)->TryGetStringField(TEXT("preferred_object_path"), Door.PreferredPath))
			{
				(*Obj)->TryGetStringField(TEXT("kit_door_side"), Door.Side);
				(*Obj)->TryGetNumberField(TEXT("kit_door_offset_cm"), Door.OffsetCm);
				const TSharedPtr<FJsonValue> HoldValue = (*Obj)->TryGetField(TEXT("kit_hold"));
				if (HoldValue.IsValid())
				{
					if (HoldValue->Type == EJson::String)
					{
						Door.Hold = HoldValue->AsString();
					}
					if (Door.Hold.TrimStartAndEnd().IsEmpty())
					{
						Door.Hold = TEXT("invalid kit_hold");
					}
				}
				Result.Add(Id, Door);
			}
		}
		return Result;
	}
}

void AAethervaleZonePropsActor::ApplyKingsmarketKit()
{
	ApplyKingsmarketKitSlots(ResolveKingsmarketKitSlots());
}

TArray<FAethervaleKitSlot> AAethervaleZonePropsActor::ResolveKingsmarketKitSlots() const
{
	TArray<FAethervaleKitSlot> Slots;
	const TMap<FString, AethervaleTownKitDetail::FManifestDoor> ManifestDoors = AethervaleTownKitDetail::LoadManifestDoors();
	const FAethervaleFabAssetRegistry& Registry = FAethervaleFabAssetRegistry::Get();
	for (const TCHAR* SlotId : AethervaleTownKitDetail::SlotIds)
	{
		FAethervaleKitSlot Slot;
		Slot.SlotId = SlotId;
		Slot.bIncludesRoof = AethervaleTownKitDetail::IncludesRoof(Slot.SlotId);
		const aethervale::FLocalFabBinding* Binding = Registry.FindBinding(Slot.SlotId);
		FString SourceSlotId = Slot.SlotId;
		// An older local binding may predate a change to the committed slot mesh. Reuse the binding of
		// another slot that already points at the requested mesh, including for a newly added roof slot.
		if (const AethervaleTownKitDetail::FManifestDoor* Wanted = ManifestDoors.Find(Slot.SlotId))
		{
			const bool bCurrent = Binding && FString(UTF8_TO_TCHAR(Binding->asset_path.c_str())).Equals(Wanted->PreferredPath, ESearchCase::IgnoreCase);
			if (!bCurrent && (Binding || Slot.SlotId.EndsWith(TEXT("_roof"))))
			{
				for (const TCHAR* OtherId : AethervaleTownKitDetail::SlotIds)
				{
					const aethervale::FLocalFabBinding* Other = Registry.FindBinding(FString(OtherId));
					if (Other && FString(UTF8_TO_TCHAR(Other->asset_path.c_str())).Equals(Wanted->PreferredPath, ESearchCase::IgnoreCase))
					{
						Binding = Other;
						SourceSlotId = OtherId;
						break;
					}
				}
			}
		}
		if (Binding)
		{
			// Architecture slots carry their door yaw in yaw_offset_deg; fall back to the forward-axis yaw.
			Slot.YawOffsetDeg = Binding->yaw_offset_deg != 0.0 ? Binding->yaw_offset_deg : Binding->forward_yaw_offset_deg;
			Slot.FitMode = UTF8_TO_TCHAR(Binding->footprint_fit.c_str());
			Slot.TargetWidthCm = Binding->target_width_cm;
			Slot.TargetDepthCm = Binding->target_depth_cm;
			Slot.MaxUniformScale = Binding->max_uniform_scale;
			Slot.bHasOpeningFraction = Binding->has_opening_fraction;
			Slot.OpeningFraction = Binding->opening_fraction;
			Slot.bHasOpeningWidth = Binding->has_opening_width_cm;
			Slot.OpeningWidthCm = Binding->opening_width_cm;
			Slot.OpeningCenterOffsetCm = Binding->opening_center_offset_cm;
			Slot.OpeningSource = UTF8_TO_TCHAR(Binding->opening_source.c_str());
			Slot.bHasOpenSides = Binding->has_kit_open_sides;
			for (const std::string& Side : Binding->kit_open_sides)
			{
				Slot.OpenSides.Add(UTF8_TO_TCHAR(Side.c_str()));
			}
			Slot.KitDoorSide = UTF8_TO_TCHAR(Binding->kit_door_side.c_str());
			Slot.KitDoorOffsetCm = Binding->kit_door_offset_cm;
			if (const AethervaleTownKitDetail::FManifestDoor* Manifest = ManifestDoors.Find(Slot.SlotId))
			{
				const FString BoundPath = UTF8_TO_TCHAR(Binding->asset_path.c_str());
				if (BoundPath.Equals(Manifest->PreferredPath, ESearchCase::IgnoreCase))
				{
					Slot.KitDoorSide = Manifest->Side;
					Slot.KitDoorOffsetCm = Manifest->OffsetCm;
				}
			}
			if (!Slot.KitDoorSide.IsEmpty() && !FAethervaleKingsmarketKit::IsValidKitDoorSide(Slot.KitDoorSide))
			{
				UE_LOG(LogTemp, Warning, TEXT("Kingsmarket kit: slot %s has invalid kit_door_side '%s'; using legacy door placement"),
					*Slot.SlotId, *Slot.KitDoorSide);
				Slot.KitDoorSide.Reset();
			}
			if (!FMath::IsFinite(Slot.KitDoorOffsetCm))
			{
				UE_LOG(LogTemp, Warning, TEXT("Kingsmarket kit: slot %s has invalid kit_door_offset_cm; using 0"), *Slot.SlotId);
				Slot.KitDoorOffsetCm = 0.0;
			}
			if (Binding->has_door_local_offset)
			{
			Slot.bHasDoorLocalOffset = true;
			Slot.DoorLocalOffsetCm = FVector2D(Binding->door_local_offset_x_cm, Binding->door_local_offset_y_cm);
			}
			if (UStaticMesh* Mesh = Registry.TryLoadLocalFabStaticMesh(SourceSlotId))
			{
				const FBox Box = Mesh->GetBoundingBox();
				Slot.Bounds.bValid = true;
				Slot.Bounds.Min = Box.Min;
				Slot.Bounds.Max = Box.Max;
				Slot.bBound = true;
				Slot.MeshName = Mesh->GetName();
				LoadedKitMeshes.Add(Slot.SlotId, Mesh);
			}
		}
		if (const aethervale::FLocalFabBinding* OwnBinding = Registry.FindBinding(Slot.SlotId))
		{
			Slot.KitHold = UTF8_TO_TCHAR(OwnBinding->kit_hold.c_str());
		}
		// The committed manifest decides the hold, including its removal, whether or not the mesh is bound.
		if (const AethervaleTownKitDetail::FManifestDoor* Manifest = ManifestDoors.Find(Slot.SlotId))
		{
			Slot.KitHold = Manifest->Hold;
		}
		Slots.Add(Slot);
	}
	return Slots;
}

void AAethervaleZonePropsActor::ApplyKingsmarketKitSlots(const TArray<FAethervaleKitSlot>& Slots)
{
	TownKitPlan = FAethervaleKingsmarketKit::BuildPlan(TownLayout, Slots);
	GLastKingsmarketKitFitReport.Reset();
	for (const FAethervaleKitFitReport& Report : TownKitPlan.FitReports)
	{
		GLastKingsmarketKitFitReport.Add(Report.Line);
		UE_LOG(LogTemp, Log, TEXT("%s"), *Report.Line);
	}
	for (const FAethervaleKitRejection& R : TownKitPlan.Rejections)
	{
		UE_LOG(LogTemp, Warning, TEXT("Kingsmarket kit: slot %s (%s) not used: %s"), *R.SlotId, *R.OwnerId, *R.Reason);
	}
	if (TownLayout.bHasGate)
	{
		if (const FAethervaleKitSlot* GateSlot = FAethervaleKingsmarketKit::FindSlot(Slots, FAethervaleKingsmarketKit::GateSlot))
		{
			const FAethervaleKitPlacement* GatePlace = TownKitPlan.Placements.FindByPredicate([](const FAethervaleKitPlacement& P)
			{
				return P.SlotId == FAethervaleKingsmarketKit::GateSlot;
			});
			if (GatePlace)
			{
				// A binding with a value but no recorded source is a hand-written explicit override.
				const TCHAR* Path = GateSlot->OpeningSource == TEXT("measured") ? TEXT("measured") : TEXT("override");
				const FVector GateSize = GateSlot->Bounds.Size();
				const double UnscaledOpeningCm = FAethervaleKingsmarketKit::GateOpeningLocalCm(*GateSlot);
				const double GateSpanCm = FMath::Max(GateSize.X, GateSize.Y);
				UE_LOG(LogTemp, Log, TEXT("Kingsmarket kit: slot %s gate opening %s; opening_fraction %.4f, unscaled inner opening %.2f cm, uniform scale %.4f, scaled inner opening %.2f m (server gap %.2f m)"),
					*GateSlot->SlotId, Path, UnscaledOpeningCm / GateSpanCm, UnscaledOpeningCm, GatePlace->Scale, GatePlace->GateOpeningM, TownLayout.Gate.Width);
			}
			else
			{
				const bool bKnown = FAethervaleKingsmarketKit::GateOpeningLocalCm(*GateSlot) > 0.0;
				const FString Path = !bKnown ? FString(TEXT("unknown")) : (GateSlot->OpeningSource == TEXT("measured") ? FString(TEXT("measured")) : FString(TEXT("override")));
				UE_LOG(LogTemp, Log, TEXT("Kingsmarket kit: slot %s gate opening %s; fallback to the CC0 gate"),
					*GateSlot->SlotId, *Path);
			}
		}
	}
	for (const FAethervaleKitSideGap& Gap : TownKitPlan.SideGaps)
	{
		UE_LOG(LogTemp, Warning, TEXT("Kingsmarket kit: building %s %s side is %.2f m short of the server footprint edge (limit %.2f m); keeping the CC0 fallback wall"),
			*Gap.BuildingId, *Gap.Side, Gap.GapM, FAethervaleKingsmarketKit::MaxCoveredSideGapM);
	}
	for (const FAethervaleKitPlacement& Place : TownKitPlan.Placements)
	{
		const FAethervaleKitSlot* Slot = Slots.FindByPredicate([&Place](const FAethervaleKitSlot& S) { return S.SlotId == Place.SlotId; });
		const FVector Size = Slot ? Slot->Bounds.Size() : FVector::ZeroVector;
		const FVector Sc = Place.Transform.GetScale3D();
		FString Detail;
		if (Place.bHasDoor)
		{
			Detail = FString::Printf(TEXT(" door (%.2f, %.2f) alignment error %.2f m, raw door shift %.2f m; gaps north %.2f m, south %.2f m, east %.2f m, west %.2f m"),
				Place.DoorWireX, Place.DoorWireZ, Place.DoorAlignErrorM, Place.DoorShiftM, Place.GapNorthM, Place.GapSouthM, Place.GapEastM, Place.GapWestM);
		}
		else if (Place.SlotId == FAethervaleKingsmarketKit::GateSlot)
		{
			Detail = FString::Printf(TEXT(" inner opening %.2f m"), Place.GateOpeningM);
		}
		UE_LOG(LogTemp, Log, TEXT("Kingsmarket kit: slot %s owner %s mesh %s bounds %.0fx%.0fx%.0f cm scale %.3f (%.3f %.3f %.3f) yaw %.1f%s"),
			*Place.SlotId, *Place.OwnerId, Slot ? *Slot->MeshName : TEXT("?"), Size.X, Size.Y, Size.Z,
			Place.Scale, Sc.X, Sc.Y, Sc.Z, Place.YawDeg,
			*Detail);
		if (Place.bHasDoor && !(Place.DoorShiftM <= FAethervaleKingsmarketKit::MaxAlignedDoorShiftM))
		{
			// Loud, but never fatal: the kit stays placed and the automation test DoorSlideKeepsKitOnOutline fails instead.
			UE_LOG(LogTemp, Warning, TEXT("Kingsmarket kit: WARNING building %s slot %s slid %.2f m along its door wall to reach the server door gap (limit %.2f m); the kit no longer sits on the collision walls. The server door gap must match the kit door offset"),
				*Place.OwnerId, *Place.SlotId, Place.DoorShiftM, FAethervaleKingsmarketKit::MaxAlignedDoorShiftM);
		}
	}
	if (TownKitPlan.Placements.Num() == 0)
	{
		return;
	}

	// Move replaced fallback parts into invisible components, keeping their full-size transforms.
	// These components block only camera queries; kit meshes themselves never collide.
	const FName HiddenTag(TEXT("KingsmarketHiddenCameraBlocker"));
	auto Resolve = [this](int32 Key) -> UInstancedStaticMeshComponent*
	{
		if (Key < 0)
		{
			const int32 Roof = -Key - 1;
			return TownRoofs.IsValidIndex(Roof) ? TownRoofs[Roof].Get() : nullptr;
		}
		return TownMeshes.IsValidIndex(Key) ? TownMeshes[Key].Get() : nullptr;
	};
	const int32 Count = FMath::Min(TownKitPlan.HiddenParts.Num(), TownPartInstances.Num());
	TArray<int32> Affected;
	for (int32 PartIndex = 0; PartIndex < Count; ++PartIndex)
	{
		if (!TownKitPlan.HiddenParts[PartIndex])
		{
			continue;
		}
		const int32 Key = TownPartInstances[PartIndex].Key;
		UInstancedStaticMeshComponent* Source = Resolve(Key);
		if (Source && !Source->ComponentTags.Contains(HiddenTag))
		{
			Affected.AddUnique(Key);
		}
	}

	for (const int32 Key : Affected)
	{
		UInstancedStaticMeshComponent* Source = Resolve(Key);
		if (!Source)
		{
			continue;
		}
		int32 HiddenKey = INDEX_NONE;
		UStaticMesh* Mesh = Source->GetStaticMesh();
		for (int32 i = 0; i < TownMeshes.Num(); ++i)
		{
			UInstancedStaticMeshComponent* Candidate = TownMeshes[i].Get();
			if (Candidate && Candidate->ComponentTags.Contains(HiddenTag) && Candidate->GetStaticMesh() == Mesh)
			{
				HiddenKey = i;
				break;
			}
		}
		if (HiddenKey == INDEX_NONE)
		{
			UInstancedStaticMeshComponent* Hidden = NewObject<UInstancedStaticMeshComponent>(this);
			Hidden->SetupAttachment(PropsRoot);
			Hidden->SetStaticMesh(Mesh);
			Hidden->ComponentTags.Add(HiddenTag);
			Hidden->SetVisibility(false, false);
			Hidden->SetHiddenInGame(true);
			Hidden->SetCastShadow(false);
			Hidden->bCastHiddenShadow = false;
			// Same camera-only profile as the building walls and roofs: no effect on movement or click picking.
			Hidden->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Hidden->SetCollisionObjectType(ECC_WorldStatic);
			Hidden->SetCollisionResponseToAllChannels(ECR_Ignore);
			Hidden->SetCollisionResponseToChannel(ECC_Camera, ECR_Block);
			Hidden->SetGenerateOverlapEvents(false);
			Hidden->SetCanEverAffectNavigation(false);
			Hidden->SetCullDistances(0, 0);
			if (GetWorld())
			{
				Hidden->RegisterComponent();
			}
			// Tracked here so body lookups and clearing the town include these instances.
			HiddenKey = TownMeshes.Add(Hidden);
		}
		UInstancedStaticMeshComponent* Hidden = TownMeshes[HiddenKey].Get();

		TArray<int32> Members;
		TArray<FTransform> Transforms;
		for (int32 PartIndex = 0; PartIndex < TownPartInstances.Num(); ++PartIndex)
		{
			const TPair<int32, int32>& Ref = TownPartInstances[PartIndex];
			if (Ref.Key != Key)
			{
				continue;
			}
			FTransform Xf = FAethervaleKingsmarket::PartTransform(TownLayout.Parts[PartIndex]);
			Source->GetInstanceTransform(Ref.Value, Xf, false);
			Members.Add(PartIndex);
			Transforms.Add(Xf);
		}
		Source->ClearInstances();
		for (int32 m = 0; m < Members.Num(); ++m)
		{
			const int32 PartIndex = Members[m];
			const bool bHide = TownKitPlan.IsPartHidden(PartIndex);
			if (bHide)
			{
				const int32 Instance = Hidden->AddInstance(Transforms[m]);
				TownPartInstances[PartIndex] = TPair<int32, int32>(HiddenKey, Instance);
			}
			else
			{
				const int32 Instance = Source->AddInstance(Transforms[m]);
				TownPartInstances[PartIndex] = TPair<int32, int32>(Key, Instance);
			}
			const FAethervaleTownPart& Part = TownLayout.Parts[PartIndex];
			if (Part.bBody)
			{
				TownBodies.Add(Part.ColliderId, TownPartInstances[PartIndex]);
			}
		}
	}

	const FAethervaleFabAssetRegistry& Registry = FAethervaleFabAssetRegistry::Get();
	for (const FAethervaleKitPlacement& Place : TownKitPlan.Placements)
	{
		UStaticMesh* Mesh = nullptr;
		if (TObjectPtr<UStaticMesh>* Found = LoadedKitMeshes.Find(Place.SlotId))
		{
			Mesh = Found->Get();
		}
		if (!Mesh)
		{
			Mesh = Registry.TryLoadLocalFabStaticMesh(Place.SlotId);
		}
		if (!Mesh)
		{
			continue;
		}
		UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(this);
		Comp->SetupAttachment(PropsRoot);
		Comp->SetStaticMesh(Mesh);
		Comp->SetMobility(EComponentMobility::Movable);
		// Block only the camera probe. Server walls stay the only movement collision.
		Comp->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Comp->SetCollisionObjectType(ECC_WorldStatic);
		Comp->SetCollisionResponseToAllChannels(ECR_Ignore);
		Comp->SetCollisionResponseToChannel(ECC_Camera, ECR_Block);
		Comp->SetGenerateOverlapEvents(false);
		Comp->SetCanEverAffectNavigation(false);
		Comp->SetCastShadow(true);
		if (GetWorld())
		{
			Comp->RegisterComponent();
		}
		Comp->SetWorldTransform(Place.Transform);
		TownKitMeshes.Add(Comp);
	}
}

bool AAethervaleZonePropsActor::IsKingsmarketFallbackPartHidden(int32 PartIndex) const
{
	return TownKitPlan.IsPartHidden(PartIndex);
}
