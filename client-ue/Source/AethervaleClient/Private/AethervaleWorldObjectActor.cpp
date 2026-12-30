#include "AethervaleWorldObjectActor.h"

#include "AethervaleCoords.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "AethervaleScreenLabelComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

AAethervaleWorldObjectActor::AAethervaleWorldObjectActor()
{
	PrimaryActorTick.bCanEverTick = true;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	VisualRoot = CreateDefaultSubobject<USceneComponent>(TEXT("VisualRoot"));
	VisualRoot->SetupAttachment(Root);

	DoorPivot = CreateDefaultSubobject<USceneComponent>(TEXT("DoorPivot"));
	DoorPivot->SetupAttachment(VisualRoot);

	// Screen-space label: drawn after TSR/TAA so it stays crisp (Milestone 19 nameplate fix).
	LabelText = CreateDefaultSubobject<UAethervaleScreenLabelComponent>(TEXT("LabelText"));
	LabelText->SetupAttachment(Root);
	LabelText->SetRelativeLocation(FVector(0.0, 0.0, 145.0));
}

void AAethervaleWorldObjectActor::InitWorldObject(const FAethervaleWorldObjectEntry& InEntry)
{
	Entry = InEntry;

	const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos(
		{Entry.WirePosition.X, Entry.WirePosition.Y, Entry.WirePosition.Z}
	);
	const double UeYawDeg = aethervale::FAethervaleCoords::WireYawToUnrealDeg(Entry.WireYawRad);
	// Embed world objects slightly (-6 cm) so bench legs, stools, and gate posts stay grounded on slopes.
	SetActorLocationAndRotation(
		FVector(UePos.x, UePos.y, UePos.z - 6.0),
		FRotator(0.0, UeYawDeg, 0.0)
	);

	if (!bBuiltVisuals)
	{
		BuildVisualsForEntry();
		bBuiltVisuals = true;
	}

	// Snap initial door angle cleanly on first sync without a spurious swing.
	if (Entry.Kind == TEXT("door"))
	{
		TargetDoorAngleDeg = (Entry.State == TEXT("open")) ? 90.0f : 0.0f;
		CurrentDoorAngleDeg = TargetDoorAngleDeg;
		if (DoorPivot)
		{
			DoorPivot->SetRelativeRotation(FRotator(0.0f, CurrentDoorAngleDeg, 0.0f));
		}
	}

	RefreshStateVisuals();
}

void AAethervaleWorldObjectActor::ApplyUpdate(const FAethervaleWorldObjectEntry& InEntry)
{
	Entry = InEntry;
	RefreshStateVisuals();
}

double AAethervaleWorldObjectActor::GetInteractRangeMeters() const
{
	if (Entry.Kind == TEXT("mailbox"))
	{
		return 5.0;
	}
	if (Entry.Kind == TEXT("crafting_station"))
	{
		return 4.0;
	}
	if (Entry.Kind == TEXT("door"))
	{
		return 3.0;
	}
	return 2.5;
}

bool AAethervaleWorldObjectActor::IsInteractable(int64 LocalEntityId) const
{
	if (Entry.Kind == TEXT("seat"))
	{
		return Entry.OccupiedBy == 0 || (LocalEntityId > 0 && Entry.OccupiedBy == LocalEntityId);
	}
	if (Entry.Kind == TEXT("door"))
	{
		return true;
	}
	if (Entry.Kind == TEXT("harvest_node"))
	{
		return Entry.State == TEXT("ready");
	}
	if (Entry.Kind == TEXT("crafting_station") || Entry.Kind == TEXT("mailbox"))
	{
		return true;
	}
	return false;
}

FString AAethervaleWorldObjectActor::GetInteractPromptText(int64 LocalEntityId) const
{
	if (Entry.Kind == TEXT("mailbox"))
	{
		const FString Display = Entry.Name.IsEmpty() ? TEXT("Mailbox") : Entry.Name;
		return FString::Printf(TEXT("[E] Open %s"), *Display);
	}
	if (Entry.Kind == TEXT("seat"))
	{
		if (LocalEntityId > 0 && Entry.OccupiedBy == LocalEntityId)
		{
			return FString::Printf(TEXT("[E] Stand Up (%s)"), *Entry.Name);
		}
		if (Entry.OccupiedBy != 0)
		{
			return FString::Printf(TEXT("%s (Occupied)"), *Entry.Name);
		}
		return FString::Printf(TEXT("[E] Sit on %s"), *Entry.Name);
	}
	if (Entry.Kind == TEXT("door"))
	{
		const TCHAR* Verb = (Entry.State == TEXT("open")) ? TEXT("Close") : TEXT("Open");
		return FString::Printf(TEXT("[E] %s %s"), Verb, *Entry.Name);
	}
	if (Entry.Kind == TEXT("harvest_node"))
	{
		if (Entry.State != TEXT("ready"))
		{
			return FString();
		}
		return FString::Printf(TEXT("[E] Gather %s"), *Entry.Name);
	}
	if (Entry.Kind == TEXT("crafting_station"))
	{
		if (Entry.StationKind == TEXT("alchemy"))
		{
			return TEXT("[E] Craft (Alchemy)");
		}
		if (Entry.StationKind == TEXT("blacksmithing"))
		{
			return TEXT("[E] Craft (Blacksmithing)");
		}
		return FString::Printf(TEXT("[E] Craft (%s)"), *Entry.Name);
	}
	return FString::Printf(TEXT("[E] Interact: %s"), *Entry.Name);
}

bool AAethervaleWorldObjectActor::IsHarvestNodeVisible() const
{
	if (Entry.Kind != TEXT("harvest_node"))
	{
		return true;
	}
	return VisualRoot ? VisualRoot->IsVisible() : (Entry.State == TEXT("ready"));
}

UStaticMeshComponent* AAethervaleWorldObjectActor::AddPart(
	USceneComponent* ParentComp,
	const FName& PartName,
	UStaticMesh* Mesh,
	const FVector& RelLocation,
	const FRotator& RelRotation,
	const FVector& RelScale,
	const FLinearColor& Tint,
	bool bEnableCollision)
{
	if (!ParentComp || !Mesh)
	{
		return nullptr;
	}

	UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(this, PartName);
	if (!Comp)
	{
		return nullptr;
	}

	Comp->SetStaticMesh(Mesh);
	Comp->SetupAttachment(ParentComp);
	Comp->SetRelativeLocation(RelLocation);
	Comp->SetRelativeRotation(RelRotation);
	Comp->SetRelativeScale3D(RelScale);
	Comp->SetCollisionEnabled(bEnableCollision ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
	Comp->SetCastShadow(true);

	if (BaseMaterial)
	{
		if (UMaterialInstanceDynamic* DynMat = UMaterialInstanceDynamic::Create(BaseMaterial, this))
		{
			DynMat->SetVectorParameterValue(TEXT("Color"), Tint);
			DynMat->SetVectorParameterValue(TEXT("BaseColor"), Tint);
			Comp->SetMaterial(0, DynMat);
		}
	}

	Comp->RegisterComponent();
	return Comp;
}

void AAethervaleWorldObjectActor::BuildVisualsForEntry()
{
	UStaticMesh* CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	UStaticMesh* CylinderMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	UStaticMesh* SphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	UStaticMesh* ConeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cone.Cone"));

	BaseMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));

	const FLinearColor WarmWood(0.18f, 0.11f, 0.06f, 1.0f);
	const FLinearColor DarkWood(0.10f, 0.06f, 0.035f, 1.0f);
	const FLinearColor StonePlinth(0.22f, 0.23f, 0.24f, 1.0f);
	const FLinearColor IronDark(0.11f, 0.12f, 0.15f, 1.0f);

	if (Entry.Kind == TEXT("seat"))
	{
		if (Entry.TemplateId == TEXT("campfire_stool"))
		{
			AddPart(VisualRoot, TEXT("StoolBody"), CylinderMesh, FVector(0.0, 0.0, 21.0), FRotator::ZeroRotator, FVector(0.50, 0.50, 0.42), WarmWood, false);
			AddPart(VisualRoot, TEXT("StoolTop"), CylinderMesh, FVector(0.0, 0.0, 43.0), FRotator::ZeroRotator, FVector(0.56, 0.56, 0.06), DarkWood, false);
			if (LabelText) { LabelText->SetRelativeLocation(FVector(0.0, 0.0, 95.0)); }
		}
		else if (Entry.TemplateId == TEXT("tavern_chair"))
		{
			AddPart(VisualRoot, TEXT("ChairSeat"), CubeMesh, FVector(0.0, 0.0, 44.0), FRotator::ZeroRotator, FVector(0.56, 0.56, 0.08), WarmWood, false);
			AddPart(VisualRoot, TEXT("ChairBack"), CubeMesh, FVector(-24.0, 0.0, 76.0), FRotator::ZeroRotator, FVector(0.08, 0.56, 0.62), DarkWood, false);
			AddPart(VisualRoot, TEXT("ChairLegFL"), CubeMesh, FVector(22.0, -22.0, 22.0), FRotator::ZeroRotator, FVector(0.08, 0.08, 0.44), DarkWood, false);
			AddPart(VisualRoot, TEXT("ChairLegFR"), CubeMesh, FVector(22.0, 22.0, 22.0), FRotator::ZeroRotator, FVector(0.08, 0.08, 0.44), DarkWood, false);
			AddPart(VisualRoot, TEXT("ChairLegBL"), CubeMesh, FVector(-22.0, -22.0, 22.0), FRotator::ZeroRotator, FVector(0.08, 0.08, 0.44), DarkWood, false);
			AddPart(VisualRoot, TEXT("ChairLegBR"), CubeMesh, FVector(-22.0, 22.0, 22.0), FRotator::ZeroRotator, FVector(0.08, 0.08, 0.44), DarkWood, false);
			if (LabelText) { LabelText->SetRelativeLocation(FVector(0.0, 0.0, 125.0)); }
		}
		else
		{
			// sanctuary_bench / outpost_bench
			AddPart(VisualRoot, TEXT("BenchSeat"), CubeMesh, FVector(0.0, 0.0, 45.0), FRotator::ZeroRotator, FVector(0.52, 1.70, 0.10), WarmWood, false);
			AddPart(VisualRoot, TEXT("BenchBack"), CubeMesh, FVector(-22.0, 0.0, 78.0), FRotator(8.0f, 0.0f, 0.0f), FVector(0.08, 1.70, 0.42), DarkWood, false);
			AddPart(VisualRoot, TEXT("BenchLegL"), CubeMesh, FVector(0.0, -68.0, 22.0), FRotator::ZeroRotator, FVector(0.46, 0.12, 0.44), DarkWood, false);
			AddPart(VisualRoot, TEXT("BenchLegR"), CubeMesh, FVector(0.0, 68.0, 22.0), FRotator::ZeroRotator, FVector(0.46, 0.12, 0.44), DarkWood, false);
			if (LabelText) { LabelText->SetRelativeLocation(FVector(0.0, 0.0, 130.0)); }
		}
	}
	else if (Entry.Kind == TEXT("door"))
	{
		// Twin posts + stone plinths + flanking palisade rails + lintel + hinged gate leaf
		AddPart(VisualRoot, TEXT("PlinthLeft"), CubeMesh, FVector(0.0, -110.0, 24.0), FRotator::ZeroRotator, FVector(0.46, 0.46, 0.52), StonePlinth, true);
		AddPart(VisualRoot, TEXT("PlinthRight"), CubeMesh, FVector(0.0, 110.0, 24.0), FRotator::ZeroRotator, FVector(0.46, 0.46, 0.52), StonePlinth, true);
		AddPart(VisualRoot, TEXT("PostLeft"), CubeMesh, FVector(0.0, -110.0, 130.0), FRotator::ZeroRotator, FVector(0.28, 0.28, 2.60), DarkWood, true);
		AddPart(VisualRoot, TEXT("PostRight"), CubeMesh, FVector(0.0, 110.0, 130.0), FRotator::ZeroRotator, FVector(0.28, 0.28, 2.60), DarkWood, true);
		AddPart(VisualRoot, TEXT("Lintel"), CubeMesh, FVector(0.0, 0.0, 255.0), FRotator::ZeroRotator, FVector(0.32, 2.55, 0.24), DarkWood, false);
		// Flanking timber fence wings so the gate reads as an anchored outpost entrance
		AddPart(VisualRoot, TEXT("WingPostLeft"), CubeMesh, FVector(0.0, -245.0, 88.0), FRotator::ZeroRotator, FVector(0.22, 0.22, 1.80), DarkWood, true);
		AddPart(VisualRoot, TEXT("WingRailLeftTop"), CubeMesh, FVector(0.0, -178.0, 138.0), FRotator::ZeroRotator, FVector(0.12, 1.35, 0.14), WarmWood, false);
		AddPart(VisualRoot, TEXT("WingRailLeftBot"), CubeMesh, FVector(0.0, -178.0, 66.0), FRotator::ZeroRotator, FVector(0.12, 1.35, 0.14), WarmWood, false);
		AddPart(VisualRoot, TEXT("WingPostRight"), CubeMesh, FVector(0.0, 245.0, 88.0), FRotator::ZeroRotator, FVector(0.22, 0.22, 1.80), DarkWood, true);
		AddPart(VisualRoot, TEXT("WingRailRightTop"), CubeMesh, FVector(0.0, 178.0, 138.0), FRotator::ZeroRotator, FVector(0.12, 1.35, 0.14), WarmWood, false);
		AddPart(VisualRoot, TEXT("WingRailRightBot"), CubeMesh, FVector(0.0, 178.0, 66.0), FRotator::ZeroRotator, FVector(0.12, 1.35, 0.14), WarmWood, false);

		if (DoorPivot)
		{
			DoorPivot->SetRelativeLocation(FVector(0.0, -96.0, 0.0));
			if (UStaticMeshComponent* Leaf = AddPart(DoorPivot, TEXT("GateLeaf"), CubeMesh, FVector(0.0, 96.0, 112.0), FRotator::ZeroRotator, FVector(0.14, 1.92, 2.20), WarmWood, true))
			{
				DoorLeafParts.Add(Leaf);
			}
			if (UStaticMeshComponent* BraceTop = AddPart(DoorPivot, TEXT("GateBraceTop"), CubeMesh, FVector(0.0, 96.0, 175.0), FRotator::ZeroRotator, FVector(0.18, 1.94, 0.12), IronDark, false))
			{
				DoorLeafParts.Add(BraceTop);
			}
			if (UStaticMeshComponent* BraceBot = AddPart(DoorPivot, TEXT("GateBraceBot"), CubeMesh, FVector(0.0, 96.0, 52.0), FRotator::ZeroRotator, FVector(0.18, 1.94, 0.12), IronDark, false))
			{
				DoorLeafParts.Add(BraceBot);
			}
		}
		if (LabelText) { LabelText->SetRelativeLocation(FVector(0.0, 0.0, 290.0)); }
	}
	else if (Entry.Kind == TEXT("harvest_node"))
	{
		if (Entry.TemplateId == TEXT("iron_vein"))
		{
			const FLinearColor Basalt(0.18f, 0.19f, 0.22f, 1.0f);
			const FLinearColor IronGleam(0.56f, 0.62f, 0.72f, 1.0f);
			AddPart(VisualRoot, TEXT("OreRockMain"), SphereMesh, FVector(0.0, 0.0, 32.0), FRotator(0.0f, 18.0f, 0.0f), FVector(0.95, 0.80, 0.65), Basalt, false);
			AddPart(VisualRoot, TEXT("OreRockSide"), SphereMesh, FVector(34.0, 22.0, 20.0), FRotator::ZeroRotator, FVector(0.52, 0.48, 0.42), Basalt, false);
			AddPart(VisualRoot, TEXT("OreChunk1"), CubeMesh, FVector(-14.0, 18.0, 48.0), FRotator(22.0f, 35.0f, 12.0f), FVector(0.24, 0.20, 0.22), IronGleam, false);
			AddPart(VisualRoot, TEXT("OreChunk2"), CubeMesh, FVector(18.0, -16.0, 42.0), FRotator(-15.0f, 60.0f, 20.0f), FVector(0.22, 0.18, 0.20), IronGleam, false);
		}
		else if (Entry.TemplateId == TEXT("ashen_cap_mushroom"))
		{
			const FLinearColor Stem(0.76f, 0.73f, 0.68f, 1.0f);
			const FLinearColor VioletCap(0.46f, 0.28f, 0.74f, 1.0f);
			AddPart(VisualRoot, TEXT("ShroomStem1"), CylinderMesh, FVector(0.0, 0.0, 16.0), FRotator::ZeroRotator, FVector(0.14, 0.14, 0.32), Stem, false);
			AddPart(VisualRoot, TEXT("ShroomCap1"), SphereMesh, FVector(0.0, 0.0, 36.0), FRotator::ZeroRotator, FVector(0.44, 0.44, 0.22), VioletCap, false);
			AddPart(VisualRoot, TEXT("ShroomStem2"), CylinderMesh, FVector(24.0, 16.0, 12.0), FRotator(6.0f, 0.0f, -8.0f), FVector(0.10, 0.10, 0.24), Stem, false);
			AddPart(VisualRoot, TEXT("ShroomCap2"), SphereMesh, FVector(24.0, 16.0, 26.0), FRotator::ZeroRotator, FVector(0.32, 0.32, 0.16), VioletCap, false);
			AddPart(VisualRoot, TEXT("ShroomStem3"), CylinderMesh, FVector(-20.0, 18.0, 10.0), FRotator(-5.0f, 0.0f, 10.0f), FVector(0.09, 0.09, 0.20), Stem, false);
			AddPart(VisualRoot, TEXT("ShroomCap3"), SphereMesh, FVector(-20.0, 18.0, 22.0), FRotator::ZeroRotator, FVector(0.28, 0.28, 0.14), VioletCap, false);
		}
		else
		{
			// silverleaf_herb
			const FLinearColor HerbStem(0.24f, 0.56f, 0.34f, 1.0f);
			const FLinearColor SilverTip(0.62f, 0.90f, 0.80f, 1.0f);
			AddPart(VisualRoot, TEXT("HerbBase"), SphereMesh, FVector(0.0, 0.0, 14.0), FRotator::ZeroRotator, FVector(0.54, 0.54, 0.28), HerbStem, false);
			AddPart(VisualRoot, TEXT("HerbFrond1"), ConeMesh, FVector(12.0, 8.0, 30.0), FRotator(14.0f, 25.0f, 0.0f), FVector(0.18, 0.18, 0.42), SilverTip, false);
			AddPart(VisualRoot, TEXT("HerbFrond2"), ConeMesh, FVector(-12.0, 10.0, 28.0), FRotator(-12.0f, 140.0f, 0.0f), FVector(0.16, 0.16, 0.38), SilverTip, false);
			AddPart(VisualRoot, TEXT("HerbFrond3"), ConeMesh, FVector(0.0, -14.0, 32.0), FRotator(10.0f, -80.0f, 0.0f), FVector(0.18, 0.18, 0.44), SilverTip, false);
		}
		if (LabelText) { LabelText->SetRelativeLocation(FVector(0.0, 0.0, 95.0)); }
	}

	else if (Entry.Kind == TEXT("crafting_station"))
	{
		if (Entry.StationKind == TEXT("alchemy"))
		{
			// Grounded Alchemy Table: timber workbench + legs + glowing potion flasks + mortar/herbs
			AddPart(VisualRoot, TEXT("TableTop"), CubeMesh, FVector(0.0, 0.0, 82.0), FRotator::ZeroRotator, FVector(0.82, 1.55, 0.09), WarmWood, true);
			AddPart(VisualRoot, TEXT("TableShelf"), CubeMesh, FVector(0.0, 0.0, 28.0), FRotator::ZeroRotator, FVector(0.70, 1.38, 0.05), DarkWood, false);
			AddPart(VisualRoot, TEXT("LegFL"), CubeMesh, FVector(34.0, -68.0, 41.0), FRotator::ZeroRotator, FVector(0.10, 0.10, 0.82), DarkWood, false);
			AddPart(VisualRoot, TEXT("LegFR"), CubeMesh, FVector(34.0, 68.0, 41.0), FRotator::ZeroRotator, FVector(0.10, 0.10, 0.82), DarkWood, false);
			AddPart(VisualRoot, TEXT("LegBL"), CubeMesh, FVector(-34.0, -68.0, 41.0), FRotator::ZeroRotator, FVector(0.10, 0.10, 0.82), DarkWood, false);
			AddPart(VisualRoot, TEXT("LegBR"), CubeMesh, FVector(-34.0, 68.0, 41.0), FRotator::ZeroRotator, FVector(0.10, 0.10, 0.82), DarkWood, false);

			const FLinearColor EmeraldFlask(0.12f, 0.86f, 0.42f, 1.0f);
			const FLinearColor VioletFlask(0.68f, 0.24f, 0.94f, 1.0f);
			const FLinearColor CyanFlask(0.18f, 0.80f, 0.96f, 1.0f);
			const FLinearColor HerbGreen(0.18f, 0.48f, 0.22f, 1.0f);

			AddPart(VisualRoot, TEXT("FlaskEmerald"), SphereMesh, FVector(10.0, -38.0, 98.0), FRotator::ZeroRotator, FVector(0.22, 0.22, 0.26), EmeraldFlask, false);
			AddPart(VisualRoot, TEXT("FlaskEmeraldNeck"), CylinderMesh, FVector(10.0, -38.0, 114.0), FRotator::ZeroRotator, FVector(0.07, 0.07, 0.14), EmeraldFlask, false);
			AddPart(VisualRoot, TEXT("FlaskViolet"), SphereMesh, FVector(-8.0, -10.0, 100.0), FRotator::ZeroRotator, FVector(0.26, 0.26, 0.30), VioletFlask, false);
			AddPart(VisualRoot, TEXT("FlaskVioletNeck"), CylinderMesh, FVector(-8.0, -10.0, 118.0), FRotator::ZeroRotator, FVector(0.08, 0.08, 0.16), VioletFlask, false);
			AddPart(VisualRoot, TEXT("FlaskCyan"), ConeMesh, FVector(12.0, 18.0, 98.0), FRotator::ZeroRotator, FVector(0.20, 0.20, 0.26), CyanFlask, false);

			AddPart(VisualRoot, TEXT("MortarBase"), CylinderMesh, FVector(-4.0, 48.0, 93.0), FRotator::ZeroRotator, FVector(0.24, 0.24, 0.14), StonePlinth, false);
			AddPart(VisualRoot, TEXT("HerbBundle"), SphereMesh, FVector(16.0, 48.0, 92.0), FRotator::ZeroRotator, FVector(0.22, 0.28, 0.12), HerbGreen, false);

			if (LabelText) { LabelText->SetRelativeLocation(FVector(0.0, 0.0, 158.0)); }
		}
		else
		{
			// Grounded Blacksmith Forge: stone hearth + glowing ember bed + chimney hood + dark iron anvil
			const FLinearColor HearthStone(0.20f, 0.20f, 0.22f, 1.0f);
			const FLinearColor EmberGlow(0.98f, 0.38f, 0.06f, 1.0f);
			const FLinearColor HotCoal(0.96f, 0.68f, 0.14f, 1.0f);

			AddPart(VisualRoot, TEXT("ForgeHearthBase"), CubeMesh, FVector(-12.0, -24.0, 44.0), FRotator::ZeroRotator, FVector(1.10, 1.25, 0.88), HearthStone, true);
			AddPart(VisualRoot, TEXT("ForgeBackWall"), CubeMesh, FVector(-60.0, -24.0, 118.0), FRotator::ZeroRotator, FVector(0.22, 1.22, 0.90), HearthStone, false);
			AddPart(VisualRoot, TEXT("ForgeChimneyHood"), ConeMesh, FVector(-34.0, -24.0, 185.0), FRotator::ZeroRotator, FVector(0.95, 1.05, 0.85), IronDark, false);
			AddPart(VisualRoot, TEXT("ForgeChimneyFlue"), CylinderMesh, FVector(-34.0, -24.0, 240.0), FRotator::ZeroRotator, FVector(0.38, 0.38, 0.62), HearthStone, false);

			AddPart(VisualRoot, TEXT("ForgeEmbers"), CubeMesh, FVector(-6.0, -24.0, 90.0), FRotator::ZeroRotator, FVector(0.74, 0.86, 0.10), EmberGlow, false);
			AddPart(VisualRoot, TEXT("ForgeHotCoal"), SphereMesh, FVector(-2.0, -20.0, 96.0), FRotator::ZeroRotator, FVector(0.34, 0.42, 0.14), HotCoal, false);

			AddPart(VisualRoot, TEXT("AnvilStump"), CylinderMesh, FVector(18.0, 74.0, 28.0), FRotator::ZeroRotator, FVector(0.46, 0.46, 0.56), DarkWood, true);
			AddPart(VisualRoot, TEXT("AnvilFoot"), CubeMesh, FVector(18.0, 74.0, 62.0), FRotator::ZeroRotator, FVector(0.36, 0.50, 0.14), IronDark, false);
			AddPart(VisualRoot, TEXT("AnvilBody"), CubeMesh, FVector(18.0, 74.0, 76.0), FRotator::ZeroRotator, FVector(0.32, 0.68, 0.18), IronDark, false);
			AddPart(VisualRoot, TEXT("AnvilHorn"), ConeMesh, FVector(18.0, 114.0, 77.0), FRotator(0.0f, 0.0f, -90.0f), FVector(0.16, 0.16, 0.32), IronDark, false);

			if (LabelText) { LabelText->SetRelativeLocation(FVector(0.0, 0.0, 200.0)); }
		}
	}
	else if (Entry.Kind == TEXT("mailbox"))
	{
		const FLinearColor BrassTrim(0.84f, 0.66f, 0.22f, 1.0f);
		const FLinearColor RoyalBlue(0.16f, 0.30f, 0.56f, 1.0f);
		AddPart(VisualRoot, TEXT("MailboxPost"), CubeMesh, FVector(0.0, 0.0, 58.0), FRotator::ZeroRotator, FVector(0.18, 0.18, 1.16), DarkWood, true);
		AddPart(VisualRoot, TEXT("MailboxBase"), CubeMesh, FVector(0.0, 0.0, 8.0), FRotator::ZeroRotator, FVector(0.42, 0.42, 0.16), StonePlinth, false);
		AddPart(VisualRoot, TEXT("MailboxBody"), CubeMesh, FVector(0.0, 0.0, 128.0), FRotator::ZeroRotator, FVector(0.46, 0.54, 0.56), RoyalBlue, false);
		AddPart(VisualRoot, TEXT("MailboxRoof"), ConeMesh, FVector(0.0, 0.0, 168.0), FRotator::ZeroRotator, FVector(0.56, 0.62, 0.26), IronDark, false);
		AddPart(VisualRoot, TEXT("MailboxSlot"), CubeMesh, FVector(24.0, 0.0, 136.0), FRotator::ZeroRotator, FVector(0.04, 0.30, 0.07), BrassTrim, false);
		AddPart(VisualRoot, TEXT("MailboxEmblem"), SphereMesh, FVector(24.0, 0.0, 118.0), FRotator::ZeroRotator, FVector(0.05, 0.12, 0.12), BrassTrim, false);
		if (LabelText) { LabelText->SetRelativeLocation(FVector(0.0, 0.0, 208.0)); }
	}
}

void AAethervaleWorldObjectActor::RefreshStateVisuals()
{
	if (Entry.Kind == TEXT("door"))
	{
		const bool bOpen = (Entry.State == TEXT("open"));
		TargetDoorAngleDeg = bOpen ? 90.0f : 0.0f;
		if (DoorLeafParts.Num() > 0 && DoorLeafParts[0])
		{
			DoorLeafParts[0]->SetCollisionEnabled(bOpen ? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryAndPhysics);
		}
		if (LabelText)
		{
			LabelText->SetVisibility(true);
			SetWorldObjectLabelText(FString::Printf(TEXT("%s (%s)"), *Entry.Name, bOpen ? TEXT("Open") : TEXT("Closed")));
			SetWorldObjectLabelColor(bOpen ? FColor(160, 235, 180) : FColor(232, 224, 190));
		}
	}
	else if (Entry.Kind == TEXT("harvest_node"))
	{
		const bool bReady = (Entry.State == TEXT("ready"));
		if (VisualRoot)
		{
			VisualRoot->SetVisibility(bReady, true);
		}
		if (LabelText)
		{
			LabelText->SetVisibility(bReady);
			SetWorldObjectLabelText(Entry.Name);
			SetWorldObjectLabelColor(FColor(140, 245, 195));
		}
	}
	else if (Entry.Kind == TEXT("seat"))
	{
		if (LabelText)
		{
			LabelText->SetVisibility(true);
			const FString Label = (Entry.OccupiedBy != 0)
				? FString::Printf(TEXT("%s (Occupied)"), *Entry.Name)
				: Entry.Name;
			SetWorldObjectLabelText(Label);
			SetWorldObjectLabelColor(Entry.OccupiedBy != 0 ? FColor(180, 180, 195) : FColor(235, 225, 185));
		}
	}
	else if (Entry.Kind == TEXT("crafting_station"))
	{
		if (LabelText)
		{
			LabelText->SetVisibility(true);
			SetWorldObjectLabelText(Entry.Name);
			SetWorldObjectLabelColor(Entry.StationKind == TEXT("alchemy")
				? FColor(135, 245, 185)
				: FColor(255, 185, 110));
		}
	}
}

void AAethervaleWorldObjectActor::SetWorldObjectLabelText(const FString& Text)
{
	LabelString = Text;
	ApplyWorldObjectLabel();
}

void AAethervaleWorldObjectActor::SetWorldObjectLabelColor(const FColor& Color)
{
	LabelColor = Color;
	ApplyWorldObjectLabel();
}

void AAethervaleWorldObjectActor::SetTargeted(bool bInTargeted)
{
	if (bTargeted == bInTargeted)
	{
		return;
	}
	bTargeted = bInTargeted;
	ApplyWorldObjectLabel();
}

void AAethervaleWorldObjectActor::ApplyWorldObjectLabel()
{
	if (LabelText)
	{
		const float UiScale = FMath::Clamp(UAethervaleScreenLabelComponent::GetInterfaceUiScale(), 0.75f, 1.5f);
		const FString Shown = bTargeted ? FString::Printf(TEXT("> %s <"), *LabelString) : LabelString;
		const FColor ShownColor = bTargeted ? FColor(255, 236, 120) : LabelColor;
		LabelText->SetLabel(Shown, ShownColor, FMath::Max(11, FMath::RoundToInt(13.0f * UiScale)));
	}
}

void AAethervaleWorldObjectActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	// Smooth door swing animation
	if (Entry.Kind == TEXT("door") && DoorPivot && !FMath::IsNearlyEqual(CurrentDoorAngleDeg, TargetDoorAngleDeg, 0.25f))
	{
		CurrentDoorAngleDeg = FMath::FInterpConstantTo(CurrentDoorAngleDeg, TargetDoorAngleDeg, DeltaSeconds, 180.0f);
		DoorPivot->SetRelativeRotation(FRotator(0.0f, CurrentDoorAngleDeg, 0.0f));
	}

	// Billboard label toward active camera and hide beyond 8 m so hub nameplates stay uncluttered
	if (LabelText)
	{
		const bool bStateAllowsLabel = (Entry.Kind != TEXT("harvest_node")) || (Entry.State == TEXT("ready"));
		if (!bStateAllowsLabel)
		{
			LabelText->SetVisibility(false);
		}
		else if (const UWorld* World = GetWorld())
		{
			if (const APlayerController* PC = World->GetFirstPlayerController())
			{
				if (const APlayerCameraManager* CamMgr = PC->PlayerCameraManager)
				{
					const FVector CamLoc = CamMgr->GetCameraLocation();
					const FVector LabelLoc = LabelText->GetComponentLocation();
					// Keep the 8 m cutoff; screen-space labels also hide behind the camera or behind geometry.
					const bool bWithinLabelRange = FVector::DistSquared(CamLoc, LabelLoc) <= (800.0 * 800.0);
					const bool bHidden = !bWithinLabelRange
						|| UAethervaleScreenLabelComponent::IsBehindCamera(CamLoc, CamMgr->GetCameraRotation().Vector(), LabelLoc)
						|| UAethervaleScreenLabelComponent::IsAnchorOccluded(World, CamLoc, LabelLoc, this);
					LabelText->SetVisibility(!bHidden);
					if (!bHidden)
					{
						ApplyWorldObjectLabel();
					}
				}
			}
		}
	}
}
