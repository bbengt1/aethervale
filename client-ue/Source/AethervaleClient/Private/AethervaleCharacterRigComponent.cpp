#include "Components/DecalComponent.h"
#include "AethervaleCharacterRigComponent.h"
#include "AethervaleFabAssetRegistry.h"

#include "AethervaleAnimInstance.h"
#include "AethervaleClientTypes.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Rendering/MultiSizeIndexContainer.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkinWeightVertexBuffer.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Engine/SkeletalMeshSocket.h"
#include "GameFramework/Actor.h"
#include "MaterialShared.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

namespace
{
	// ADR-0018 Phase 17C: 0.1..3.0 m/s (10..300 cm/s) = Walk (patrols at 1.8 m/s), >= 3.0 m/s = Run.
	constexpr float WalkSpeedThresholdCm = 10.0f;
	constexpr float RunSpeedThresholdCm = 300.0f;
	constexpr float HitReactDurationSec = 0.42f;
}

namespace
{
	bool UsesUniversalCharacter(EAethervaleVisualArchetype Arch);
}

UAethervaleCharacterRigComponent::UAethervaleCharacterRigComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
}

EAethervaleVisualArchetype UAethervaleCharacterRigComponent::ResolveVisualArchetype(
	const FString& EntityKind,
	const FString& Archetype,
	const FString& ClassId,
	const FString& DisplayName)
{
	const FString KindLower = EntityKind.ToLower();
	const FString ArchLower = Archetype.ToLower();
	const FString ClassLower = ClassId.ToLower();
	const FString NameLower = DisplayName.ToLower();

	const bool bIsNpc = (KindLower == TEXT("npc") || KindLower == TEXT("mob"));
	if (bIsNpc || ArchLower == TEXT("training_dummy") || ArchLower == TEXT("timber_wolf") || ArchLower == TEXT("wild_boar")
		|| ArchLower == TEXT("quest_giver") || ArchLower == TEXT("vendor") || ArchLower == TEXT("guard"))
	{
		if (ArchLower == TEXT("guard"))
		{
			return EAethervaleVisualArchetype::PlayerWarrior;
		}
		if (ArchLower == TEXT("quest_giver") || NameLower.Contains(TEXT("aldric")) || NameLower.Contains(TEXT("captain")))
		{
			return EAethervaleVisualArchetype::NpcQuestGiver;
		}
		if (ArchLower == TEXT("vendor") || NameLower.Contains(TEXT("mara")) || NameLower.Contains(TEXT("merchant")))
		{
			return EAethervaleVisualArchetype::NpcVendor;
		}
		if (ArchLower.Contains(TEXT("dummy")) || NameLower.Contains(TEXT("dummy")))
		{
			return EAethervaleVisualArchetype::NpcTrainingDummy;
		}
		if (ArchLower.Contains(TEXT("boar")) || NameLower.Contains(TEXT("boar")))
		{
			return EAethervaleVisualArchetype::NpcWildBoar;
		}
		if (ArchLower.Contains(TEXT("wolf")) || NameLower.Contains(TEXT("wolf")))
		{
			return EAethervaleVisualArchetype::NpcTimberWolf;
		}
		return EAethervaleVisualArchetype::NpcTimberWolf;
	}

	if (ClassLower == TEXT("mage"))
	{
		return EAethervaleVisualArchetype::PlayerMage;
	}
	if (ClassLower == TEXT("cleric"))
	{
		return EAethervaleVisualArchetype::PlayerCleric;
	}
	return EAethervaleVisualArchetype::PlayerWarrior;
}


FString UAethervaleCharacterRigComponent::GetFabSlotIdForArchetype(EAethervaleVisualArchetype InArchetype)
{
	switch (InArchetype)
	{
	case EAethervaleVisualArchetype::PlayerWarrior:
		return TEXT("hero_warrior");
	case EAethervaleVisualArchetype::PlayerMage:
		return TEXT("hero_mage");
	case EAethervaleVisualArchetype::PlayerCleric:
		return TEXT("hero_cleric");
	case EAethervaleVisualArchetype::NpcQuestGiver:
		return TEXT("npc_ranger_lyra");
	case EAethervaleVisualArchetype::NpcVendor:
		return TEXT("npc_quartermaster_bram");
	case EAethervaleVisualArchetype::NpcTimberWolf:
		return TEXT("creature_timber_wolf");
	case EAethervaleVisualArchetype::NpcWildBoar:
		return TEXT("creature_wild_boar");
	case EAethervaleVisualArchetype::NpcTrainingDummy:
	default:
		return FString();
	}
}

FString UAethervaleCharacterRigComponent::GetOptionalSkeletalMeshAssetPath(EAethervaleVisualArchetype InArchetype)
{
	switch (InArchetype)
	{
	case EAethervaleVisualArchetype::PlayerWarrior:
	case EAethervaleVisualArchetype::PlayerMage:
	case EAethervaleVisualArchetype::PlayerCleric:
		// Quaternius Universal Base Characters (free Standard, CC0): Superhero Male body.
		return TEXT("/Game/QuaterniusTrial/Base/Superhero_Male_FullBody/SkeletalMeshes/SuperHero_Male.SuperHero_Male");
	case EAethervaleVisualArchetype::NpcTrainingDummy: return TEXT("/Game/Characters/SK_TrainingDummy.SK_TrainingDummy");
	case EAethervaleVisualArchetype::NpcTimberWolf: return TEXT("/Game/Characters/SK_TimberWolf.SK_TimberWolf");
	case EAethervaleVisualArchetype::NpcWildBoar: return TEXT("/Game/Characters/SK_WildBoar.SK_WildBoar");
	case EAethervaleVisualArchetype::NpcQuestGiver:
		// Universal Base Characters: Superhero Male body, dressed as a Male Peasant below.
		return TEXT("/Game/QuaterniusTrial/Base/Superhero_Male_FullBody/SkeletalMeshes/SuperHero_Male.SuperHero_Male");
	case EAethervaleVisualArchetype::NpcVendor:
		// Universal Base Characters: Superhero Female body, dressed as a Female Peasant below.
		return TEXT("/Game/QuaterniusTrial/Base/Superhero_Female_FullBody/SkeletalMeshes/Superhero_Female.Superhero_Female");
	default: return FString();
	}
}

FString UAethervaleCharacterRigComponent::GetOptionalAnimBlueprintAssetPath(EAethervaleVisualArchetype InArchetype)
{
	switch (InArchetype)
	{
	case EAethervaleVisualArchetype::PlayerWarrior:
	case EAethervaleVisualArchetype::PlayerMage:
	case EAethervaleVisualArchetype::PlayerCleric:
	case EAethervaleVisualArchetype::NpcQuestGiver:
	case EAethervaleVisualArchetype::NpcVendor:
		// Universal Base characters play Library 1 clips in single-node mode and need no AnimBP.
		return FString();
	case EAethervaleVisualArchetype::NpcTimberWolf:
		return TEXT("/Game/Characters/ABP_TimberWolf.ABP_TimberWolf_C");
	case EAethervaleVisualArchetype::NpcWildBoar:
		return TEXT("/Game/Characters/ABP_WildBoar.ABP_WildBoar_C");
	case EAethervaleVisualArchetype::NpcTrainingDummy:
		return TEXT("/Game/Characters/ABP_TrainingDummy.ABP_TrainingDummy_C");
	default:
		return FString();
	}
}

FString UAethervaleCharacterRigComponent::GetOptionalSkeletonAssetPath(EAethervaleVisualArchetype InArchetype)
{
	switch (InArchetype)
	{
	case EAethervaleVisualArchetype::PlayerWarrior:
	case EAethervaleVisualArchetype::PlayerMage:
	case EAethervaleVisualArchetype::PlayerCleric:
	case EAethervaleVisualArchetype::NpcQuestGiver:
	case EAethervaleVisualArchetype::NpcVendor:
		return TEXT("/Game/Characters/SKEL_Humanoid.SKEL_Humanoid");
	case EAethervaleVisualArchetype::NpcTimberWolf:
		return TEXT("/Game/Characters/SKEL_TimberWolf.SKEL_TimberWolf");
	case EAethervaleVisualArchetype::NpcWildBoar:
		return TEXT("/Game/Characters/SKEL_WildBoar.SKEL_WildBoar");
	case EAethervaleVisualArchetype::NpcTrainingDummy:
		return TEXT("/Game/Characters/SKEL_TrainingDummy.SKEL_TrainingDummy");
	default:
		return FString();
	}
}

bool UAethervaleCharacterRigComponent::ShouldUseSkeletalPath(const USkeletalMesh* LoadedMesh, const UClass* LoadedAnimBpClass)
{
	if (LoadedMesh == nullptr || LoadedMesh->GetSkeleton() == nullptr)
	{
		return false;
	}
	if (LoadedAnimBpClass == nullptr || !LoadedAnimBpClass->IsChildOf(UAnimInstance::StaticClass()))
	{
		return false;
	}
	return true;
}

float UAethervaleCharacterRigComponent::GetRecommendedNameplateOffsetZ(EAethervaleVisualArchetype InArchetype)
{
	switch (InArchetype)
	{
	case EAethervaleVisualArchetype::NpcTimberWolf: return 45.0f;
	case EAethervaleVisualArchetype::NpcWildBoar: return 40.0f;
	case EAethervaleVisualArchetype::NpcTrainingDummy: return 130.0f;
	default: return 130.0f;
	}
}

float UAethervaleCharacterRigComponent::GetNameplateOffsetZ() const
{
	float OffsetZ = GetRecommendedNameplateOffsetZ(VisualArchetype);
	if (IsUsingSkeletalMesh() && OptionalSkeletalMesh)
	{
		if (const USkinnedAsset* SkinnedAsset = OptionalSkeletalMesh->GetSkinnedAsset())
		{
			const FBoxSphereBounds LocalBounds = SkinnedAsset->GetBounds();
			if (LocalBounds.BoxExtent.Z > KINDA_SMALL_NUMBER)
			{
				const float MeshTopZ = GroundOffsetZ + LocalBounds.Origin.Z + LocalBounds.BoxExtent.Z + 24.0f;
				OffsetZ = FMath::Max(OffsetZ, MeshTopZ);
			}
		}
	}
	return OffsetZ;
}

void UAethervaleCharacterRigComponent::CacheEngineAssets()
{
	if (!CubeMesh)
	{
		CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	}
	if (!CylinderMesh)
	{
		CylinderMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	}
	if (!SphereMesh)
	{
		SphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	}
	if (!ConeMesh)
	{
		ConeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cone.Cone"));
	}
	if (!BaseMaterial)
	{
		BaseMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	}
}

void UAethervaleCharacterRigComponent::ClearBuiltParts()
{
	for (TObjectPtr<USceneComponent>& Part : BuiltParts)
	{
		if (Part)
		{
			Part->DestroyComponent();
		}
	}
	BuiltParts.Reset();
	DynamicMaterials.Reset();
	OriginalMaterialColors.Reset();

	if (OptionalSkeletalMesh && UniversalOverlayDelegateHandle.IsValid())
	{
		OptionalSkeletalMesh->UnregisterOnBoneTransformsFinalizedDelegate(UniversalOverlayDelegateHandle);
	}
	UniversalOverlayDelegateHandle.Reset();
	OptionalSkeletalMesh = nullptr;
	bUsingLocalFabRig = false;
	ActiveFabSlotId.Empty();
	SkeletalPoseOverlay = nullptr;
	PlayingSkeletalClip.Reset();
	RenderMode = EAethervaleRigRenderMode::Procedural;
	SwordParts.Reset();
	StaffParts.Reset();
	MaceParts.Reset();
	HammerParts.Reset();
	HelmParts.Reset();
	JerkinParts.Reset();
	CharmParts.Reset();
	EquipmentComponents.Reset();
	SwordMaterialIndices.Reset();
	StaffMaterialIndices.Reset();
	PelvisPivot = nullptr;
	TorsoPivot = nullptr;
	HeadPivot = nullptr;
	CapeOrTailPivot = nullptr;
	LeftShoulderPivot = nullptr;
	RightShoulderPivot = nullptr;
	LeftHipPivot = nullptr;
	RightHipPivot = nullptr;
	LeftKneePivot = nullptr;
	RightKneePivot = nullptr;
	FrontLeftLegPivot = nullptr;
	FrontRightLegPivot = nullptr;
	BackLeftLegPivot = nullptr;
	BackRightLegPivot = nullptr;
}

USceneComponent* UAethervaleCharacterRigComponent::CreateJoint(const TCHAR* Name, USceneComponent* Parent, const FVector& RelLoc)
{
	UObject* OuterObj = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
	USceneComponent* Joint = NewObject<USceneComponent>(OuterObj, MakeUniqueObjectName(OuterObj, USceneComponent::StaticClass(), Name));
	if (!Joint)
	{
		return nullptr;
	}
	Joint->SetupAttachment(Parent ? Parent : this);
	Joint->SetRelativeLocation(RelLoc);
	if (AActor* OwnerActor = GetOwner())
	{
		if (OwnerActor->GetWorld())
		{
			Joint->RegisterComponent();
		}
	}
	BuiltParts.Add(Joint);
	return Joint;
}

UStaticMeshComponent* UAethervaleCharacterRigComponent::AddPart(
	const TCHAR* Name,
	USceneComponent* Parent,
	UStaticMesh* Mesh,
	const FVector& RelLoc,
	const FRotator& RelRot,
	const FVector& RelScale,
	const FLinearColor& Color,
	bool bTrackAsPrimaryTint)
{
	(void)bTrackAsPrimaryTint;
	UObject* OuterObj = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
	UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(OuterObj, MakeUniqueObjectName(OuterObj, UStaticMeshComponent::StaticClass(), Name));
	if (!Comp)
	{
		return nullptr;
	}
	Comp->SetupAttachment(Parent ? Parent : this);
	Comp->SetRelativeLocation(RelLoc);
	Comp->SetRelativeRotation(RelRot);
	Comp->SetRelativeScale3D(RelScale);
	Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Comp->SetCastShadow(true);
	Comp->ComponentTags.AddUnique(FName(Name));

	if (Mesh)
	{
		Comp->SetStaticMesh(Mesh);
	}
	if (BaseMaterial)
	{
		if (UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(BaseMaterial, this))
		{
			Mid->SetVectorParameterValue(TEXT("Color"), Color);
			Comp->SetMaterial(0, Mid);
			DynamicMaterials.Add(Mid);
			OriginalMaterialColors.Add(Color);
		}
	}

	if (AActor* OwnerActor = GetOwner())
	{
		if (OwnerActor->GetWorld())
		{
			Comp->RegisterComponent();
		}
	}
	BuiltParts.Add(Comp);
	return Comp;
}

void UAethervaleCharacterRigComponent::ConfigureVisual(
	EAethervaleVisualArchetype InArchetype,
	int32 InPrimaryColor,
	int32 InAccentColor,
	float CapsuleHalfHeightCm)
{
	if (bBuiltOnce
		&& VisualArchetype == InArchetype
		&& PrimaryColorIndex == InPrimaryColor
		&& AccentColorIndex == InAccentColor
		&& FMath::IsNearlyEqual(GroundOffsetZ, -CapsuleHalfHeightCm))
	{
		return;
	}

	VisualArchetype = InArchetype;
	PrimaryColorIndex = InPrimaryColor;
	AccentColorIndex = InAccentColor;
	GroundOffsetZ = -CapsuleHalfHeightCm;
	SetRelativeLocation(FVector(0.0f, 0.0f, GroundOffsetZ));

	ClearBuiltParts();
	CacheEngineAssets();

	// ADR-0013 §1.3 atomic fallback: activate skeletal rig ONLY when BOTH mesh (with valid skeleton)
	// AND its paired Animation Blueprint class load cleanly; otherwise fall back to procedural rig.
	// Phase 16C/16D (ADR-0017): Tier 1 local Fab skeletal mesh takes priority when bound on disk.
	if (TryActivateLocalFabSkeletalRig(InArchetype))
	{
		EnforceCharacterShadow();
		return;
	}

	const FString OptionalPath = GetOptionalSkeletalMeshAssetPath(InArchetype);
	const FString AnimBpPath = GetOptionalAnimBlueprintAssetPath(InArchetype);
	const bool bUniversal = UsesUniversalCharacter(InArchetype);
	// Universal Base characters play Library 1 clips directly in single-node mode, so they do not
	// need ABP_Humanoid from the older character pack. Only the mesh and its skeleton are required.
	if (!bForceProceduralRig && !OptionalPath.IsEmpty() && (!AnimBpPath.IsEmpty() || bUniversal))
	{
		if (USkeletalMesh* LoadedSkel = LoadObject<USkeletalMesh>(nullptr, *OptionalPath, nullptr, LOAD_Quiet | LOAD_NoWarn))
		{
			UClass* LoadedAnimClass = AnimBpPath.IsEmpty() ? nullptr : LoadClass<UAnimInstance>(nullptr, *AnimBpPath, nullptr, LOAD_Quiet | LOAD_NoWarn, nullptr);
			if (TryActivateSkeletalRig(LoadedSkel, LoadedAnimClass))
			{
				bBuiltOnce = true;
				EnforceCharacterShadow();
				return;
			}
		}
	}

	switch (InArchetype)
	{
	case EAethervaleVisualArchetype::PlayerWarrior:
	case EAethervaleVisualArchetype::PlayerMage:
	case EAethervaleVisualArchetype::PlayerCleric:
	case EAethervaleVisualArchetype::NpcQuestGiver:
	case EAethervaleVisualArchetype::NpcVendor:
		BuildHumanoidRig(InArchetype);
		break;
	case EAethervaleVisualArchetype::NpcTrainingDummy:
		BuildTrainingDummyRig();
		break;
	case EAethervaleVisualArchetype::NpcTimberWolf:
		BuildTimberWolfRig();
		break;
	case EAethervaleVisualArchetype::NpcWildBoar:
		BuildWildBoarRig();
		break;
	}

	BuildProceduralEquipmentParts();
	RefreshEquipmentVisuals();

	bBuiltOnce = true;
	EnforceCharacterShadow();
	RefreshDeathTint();
	UpdateAnimation(0.0f, CurrentSpeedCmPerSec);
}

void UAethervaleCharacterRigComponent::BuildHumanoidRig(EAethervaleVisualArchetype InArchetype)
{
	const bool bQuestGiver = (InArchetype == EAethervaleVisualArchetype::NpcQuestGiver);
	const bool bVendor = (InArchetype == EAethervaleVisualArchetype::NpcVendor);
	const bool bWarrior = (InArchetype == EAethervaleVisualArchetype::PlayerWarrior) || bQuestGiver;
	const bool bMage = (InArchetype == EAethervaleVisualArchetype::PlayerMage);
	const bool bCleric = (InArchetype == EAethervaleVisualArchetype::PlayerCleric);

	const FLinearColor Primary = bQuestGiver
		? FLinearColor(0.14f, 0.28f, 0.64f, 1.0f) // Captain Aldric royal blue armor
		: (bVendor ? FLinearColor(0.16f, 0.46f, 0.30f, 1.0f) // Merchant Mara emerald cloak
		           : AethervalePalettes::GetPaletteColor(PrimaryColorIndex));
	const FLinearColor Accent = bQuestGiver
		? FLinearColor(0.94f, 0.76f, 0.20f, 1.0f) // Gold crest & trim
		: (bVendor ? FLinearColor(0.84f, 0.56f, 0.20f, 1.0f) // Warm amber pack & trim
		           : AethervalePalettes::GetPaletteColor(AccentColorIndex));
	const FLinearColor SkinColor(0.90f, 0.76f, 0.62f, 1.0f);
	const FLinearColor SteelColor(0.66f, 0.70f, 0.75f, 1.0f);
	const FLinearColor GoldColor(0.92f, 0.76f, 0.28f, 1.0f);
	const FLinearColor LeatherColor(0.24f, 0.16f, 0.10f, 1.0f);
	const FLinearColor DarkTrouserColor(0.16f, 0.17f, 0.22f, 1.0f);
	const FLinearColor EyeColor(0.10f, 0.12f, 0.16f, 1.0f);

	PelvisRestLoc = FVector(0.0f, 0.0f, 90.0f);
	PelvisPivot = CreateJoint(TEXT("PelvisPivot"), this, PelvisRestLoc);

	// Legs & Boots (grounded at Z = 0 inside RigRoot)
	const float HipY = bWarrior ? 14.0f : 12.0f;
	LeftHipPivot = CreateJoint(TEXT("LeftHipPivot"), PelvisPivot, FVector(0.0f, -HipY, 0.0f));
	RightHipPivot = CreateJoint(TEXT("RightHipPivot"), PelvisPivot, FVector(0.0f, HipY, 0.0f));

	const FLinearColor LegColor = bWarrior ? SteelColor : DarkTrouserColor;
	const FLinearColor BootColor = bWarrior ? SteelColor * 0.85f : LeatherColor;

	AddPart(TEXT("LeftThigh"), LeftHipPivot, CylinderMesh, FVector(0.0f, 0.0f, -22.0f), FRotator::ZeroRotator, FVector(0.17f, 0.17f, 0.44f), LegColor);
	LeftKneePivot = CreateJoint(TEXT("LeftKneePivot"), LeftHipPivot, FVector(0.0f, 0.0f, -44.0f));
	AddPart(TEXT("LeftShin"), LeftKneePivot, CylinderMesh, FVector(0.0f, 0.0f, -20.0f), FRotator::ZeroRotator, FVector(0.15f, 0.15f, 0.42f), BootColor);
	AddPart(TEXT("LeftBoot"), LeftKneePivot, CubeMesh, FVector(6.0f, 0.0f, -41.0f), FRotator::ZeroRotator, FVector(0.24f, 0.14f, 0.10f), BootColor);

	AddPart(TEXT("RightThigh"), RightHipPivot, CylinderMesh, FVector(0.0f, 0.0f, -22.0f), FRotator::ZeroRotator, FVector(0.17f, 0.17f, 0.44f), LegColor);
	RightKneePivot = CreateJoint(TEXT("RightKneePivot"), RightHipPivot, FVector(0.0f, 0.0f, -44.0f));
	AddPart(TEXT("RightShin"), RightKneePivot, CylinderMesh, FVector(0.0f, 0.0f, -20.0f), FRotator::ZeroRotator, FVector(0.15f, 0.15f, 0.42f), BootColor);
	AddPart(TEXT("RightBoot"), RightKneePivot, CubeMesh, FVector(6.0f, 0.0f, -41.0f), FRotator::ZeroRotator, FVector(0.24f, 0.14f, 0.10f), BootColor);

	// Flowing robe / vestments lower skirt for Mage & Cleric
	if (bMage || bCleric)
	{
		AddPart(TEXT("RobeSkirt"), PelvisPivot, CylinderMesh, FVector(0.0f, 0.0f, -34.0f), FRotator::ZeroRotator, FVector(0.36f, 0.40f, 0.72f), Primary);
		AddPart(TEXT("RobeHem"), PelvisPivot, CylinderMesh, FVector(0.0f, 0.0f, -68.0f), FRotator::ZeroRotator, FVector(0.38f, 0.42f, 0.08f), Accent);
	}

	// Torso & Armor / Tunic
	TorsoPivot = CreateJoint(TEXT("TorsoPivot"), PelvisPivot, FVector(0.0f, 0.0f, 6.0f));
	const FVector ChestScale = bWarrior ? FVector(0.32f, 0.46f, 0.44f)
		: (bMage ? FVector(0.25f, 0.36f, 0.42f) : FVector(0.28f, 0.40f, 0.43f));
	AddPart(TEXT("Belt"), TorsoPivot, CubeMesh, FVector(0.0f, 0.0f, 2.0f), FRotator::ZeroRotator, FVector(ChestScale.X + 0.03f, ChestScale.Y - 0.04f, 0.11f), LeatherColor);
	AddPart(TEXT("BeltBuckle"), TorsoPivot, CubeMesh, FVector((ChestScale.X * 50.0f) + 2.0f, 0.0f, 2.0f), FRotator::ZeroRotator, FVector(0.04f, 0.09f, 0.08f), GoldColor);
	AddPart(TEXT("Chest"), TorsoPivot, CubeMesh, FVector(0.0f, 0.0f, 25.0f), FRotator::ZeroRotator, ChestScale, Primary, true);
	AddPart(TEXT("FrontTabard"), TorsoPivot, CubeMesh, FVector((ChestScale.X * 50.0f) + 1.5f, 0.0f, 4.0f), FRotator::ZeroRotator, FVector(0.03f, 0.18f, 0.56f), Accent);

	// Cape / Mantle on back
	CapeOrTailPivot = CreateJoint(TEXT("CapePivot"), TorsoPivot, FVector(-(ChestScale.X * 50.0f) - 1.0f, 0.0f, 42.0f));
	AddPart(
		TEXT("CapeMesh"),
		CapeOrTailPivot,
		CubeMesh,
		FVector(-4.0f, 0.0f, bMage ? -28.0f : -36.0f),
		FRotator(8.0f, 0.0f, 0.0f),
		FVector(0.03f, bWarrior ? 0.40f : 0.34f, bMage ? 0.58f : 0.74f),
		Accent
	);
	if (bVendor)
	{
		AddPart(TEXT("VendorPack"), TorsoPivot, CubeMesh, FVector(-22.0f, 0.0f, 24.0f), FRotator::ZeroRotator, FVector(0.22f, 0.32f, 0.38f), LeatherColor);
		AddPart(TEXT("VendorBedroll"), TorsoPivot, CylinderMesh, FVector(-22.0f, 0.0f, 46.0f), FRotator(0.0f, 0.0f, 90.0f), FVector(0.12f, 0.12f, 0.36f), Accent);
	}

	// Head & Class Headgear
	HeadPivot = CreateJoint(TEXT("HeadPivot"), TorsoPivot, FVector(0.0f, 0.0f, 50.0f));
	AddPart(TEXT("Neck"), HeadPivot, CylinderMesh, FVector(0.0f, 0.0f, 2.0f), FRotator::ZeroRotator, FVector(0.12f, 0.12f, 0.10f), SkinColor);
	AddPart(TEXT("Head"), HeadPivot, SphereMesh, FVector(0.0f, 0.0f, 15.0f), FRotator::ZeroRotator, FVector(0.25f, 0.23f, 0.27f), SkinColor);
	AddPart(TEXT("LeftEye"), HeadPivot, SphereMesh, FVector(11.0f, -4.5f, 16.5f), FRotator::ZeroRotator, FVector(0.035f, 0.035f, 0.035f), EyeColor);
	AddPart(TEXT("RightEye"), HeadPivot, SphereMesh, FVector(11.0f, 4.5f, 16.5f), FRotator::ZeroRotator, FVector(0.035f, 0.035f, 0.035f), EyeColor);

	if (bWarrior)
	{
		AddPart(TEXT("HelmDome"), HeadPivot, SphereMesh, FVector(-1.0f, 0.0f, 19.0f), FRotator::ZeroRotator, FVector(0.28f, 0.26f, 0.22f), SteelColor);
		AddPart(TEXT("HelmVisor"), HeadPivot, CubeMesh, FVector(8.0f, 0.0f, 20.0f), FRotator::ZeroRotator, FVector(0.16f, 0.26f, 0.06f), SteelColor * 0.85f);
		AddPart(TEXT("HelmCrest"), HeadPivot, CubeMesh, FVector(-2.0f, 0.0f, 32.0f), FRotator::ZeroRotator, FVector(0.26f, 0.05f, 0.11f), Accent);
	}
	else if (bMage)
	{
		AddPart(TEXT("HatBrim"), HeadPivot, CylinderMesh, FVector(0.0f, 0.0f, 25.0f), FRotator::ZeroRotator, FVector(0.50f, 0.50f, 0.03f), Primary);
		AddPart(TEXT("HatBand"), HeadPivot, CylinderMesh, FVector(0.0f, 0.0f, 27.5f), FRotator::ZeroRotator, FVector(0.27f, 0.27f, 0.05f), Accent);
		AddPart(TEXT("HatSpire"), HeadPivot, ConeMesh, FVector(-3.0f, 0.0f, 45.0f), FRotator(-12.0f, 0.0f, 0.0f), FVector(0.26f, 0.26f, 0.36f), Primary);
	}
	else if (bCleric)
	{
		AddPart(TEXT("CowlHood"), HeadPivot, SphereMesh, FVector(-3.0f, 0.0f, 18.0f), FRotator::ZeroRotator, FVector(0.30f, 0.29f, 0.30f), Primary);
		AddPart(TEXT("HolyCirclet"), HeadPivot, CylinderMesh, FVector(2.0f, 0.0f, 22.5f), FRotator::ZeroRotator, FVector(0.26f, 0.26f, 0.04f), GoldColor);
	}

	// Shoulders, Arms & Class Weapons/Offhands
	const float ShoulderY = bWarrior ? 29.0f : (bMage ? 23.0f : 26.0f);
	LeftShoulderPivot = CreateJoint(TEXT("LeftShoulderPivot"), TorsoPivot, FVector(0.0f, -ShoulderY, 41.0f));
	RightShoulderPivot = CreateJoint(TEXT("RightShoulderPivot"), TorsoPivot, FVector(0.0f, ShoulderY, 41.0f));

	const FVector PauldronScale = bWarrior ? FVector(0.24f, 0.24f, 0.20f) : FVector(0.18f, 0.18f, 0.14f);
	const FLinearColor PauldronColor = bWarrior ? SteelColor : Accent;
	const FLinearColor SleeveColor = bWarrior ? Primary : Primary * 0.92f;

	AddPart(TEXT("LeftPauldron"), LeftShoulderPivot, SphereMesh, FVector(0.0f, -2.0f, 2.0f), FRotator::ZeroRotator, PauldronScale, PauldronColor);
	AddPart(TEXT("LeftArm"), LeftShoulderPivot, CylinderMesh, FVector(0.0f, 0.0f, -24.0f), FRotator::ZeroRotator, FVector(0.13f, 0.13f, 0.46f), SleeveColor);
	AddPart(TEXT("LeftHand"), LeftShoulderPivot, SphereMesh, FVector(0.0f, 0.0f, -50.0f), FRotator::ZeroRotator, FVector(0.12f, 0.12f, 0.12f), SkinColor);

	AddPart(TEXT("RightPauldron"), RightShoulderPivot, SphereMesh, FVector(0.0f, 2.0f, 2.0f), FRotator::ZeroRotator, PauldronScale, PauldronColor);
	AddPart(TEXT("RightArm"), RightShoulderPivot, CylinderMesh, FVector(0.0f, 0.0f, -24.0f), FRotator::ZeroRotator, FVector(0.13f, 0.13f, 0.46f), SleeveColor);
	AddPart(TEXT("RightHand"), RightShoulderPivot, SphereMesh, FVector(0.0f, 0.0f, -50.0f), FRotator::ZeroRotator, FVector(0.12f, 0.12f, 0.12f), SkinColor);

	if (bWarrior)
	{
		// Heater Shield in Left Hand
		AddPart(TEXT("ShieldBody"), LeftShoulderPivot, CubeMesh, FVector(12.0f, -8.0f, -42.0f), FRotator::ZeroRotator, FVector(0.06f, 0.44f, 0.56f), Primary);
		AddPart(TEXT("ShieldEmblem"), LeftShoulderPivot, CubeMesh, FVector(15.5f, -8.0f, -42.0f), FRotator::ZeroRotator, FVector(0.03f, 0.20f, 0.26f), Accent);
		AddPart(TEXT("ShieldBoss"), LeftShoulderPivot, SphereMesh, FVector(17.0f, -8.0f, -42.0f), FRotator::ZeroRotator, FVector(0.08f, 0.12f, 0.12f), GoldColor);

		// Broadsword in Right Hand
		AddPart(TEXT("SwordHilt"), RightShoulderPivot, CylinderMesh, FVector(10.0f, 0.0f, -50.0f), FRotator(75.0f, 0.0f, 0.0f), FVector(0.04f, 0.04f, 0.22f), LeatherColor);
		AddPart(TEXT("SwordGuard"), RightShoulderPivot, CubeMesh, FVector(20.0f, 0.0f, -47.0f), FRotator(75.0f, 0.0f, 0.0f), FVector(0.05f, 0.24f, 0.05f), GoldColor);
		AddPart(TEXT("SwordBlade"), RightShoulderPivot, CubeMesh, FVector(56.0f, 0.0f, -37.0f), FRotator(75.0f, 0.0f, 0.0f), FVector(0.04f, 0.09f, 0.78f), SteelColor);
	}
	else if (bMage)
	{
		// Arcane Focus Orb in Left Hand
		AddPart(TEXT("ArcaneFocus"), LeftShoulderPivot, SphereMesh, FVector(14.0f, -3.0f, -46.0f), FRotator::ZeroRotator, FVector(0.14f, 0.14f, 0.14f), FLinearColor(0.28f, 0.84f, 1.0f, 1.0f));

		// Tall Arcane Staff in Right Hand — derive cradle and crystal from the rotated shaft tip
		// so the arcane orb always sits flush on top of the staff (negative pitch leans forward +X in UE).
		const FVector StaffCenter(14.0f, 4.0f, -20.0f);
		const FRotator StaffRot(-10.0f, 0.0f, 0.0f);
		const FVector StaffAxis = StaffRot.RotateVector(FVector::UpVector);
		const FVector StaffTip = StaffCenter + StaffAxis * 78.0f; // 100 cm cylinder * 1.56 Z / 2
		AddPart(TEXT("StaffShaft"), RightShoulderPivot, CylinderMesh, StaffCenter, StaffRot, FVector(0.05f, 0.05f, 1.56f), LeatherColor);
		AddPart(TEXT("StaffCradle"), RightShoulderPivot, ConeMesh, StaffTip + StaffAxis * 4.0f, FRotator(180.0f + StaffRot.Pitch, 0.0f, 0.0f), FVector(0.14f, 0.14f, 0.14f), GoldColor);
		AddPart(TEXT("StaffCrystal"), RightShoulderPivot, SphereMesh, StaffTip + StaffAxis * 14.0f, FRotator::ZeroRotator, FVector(0.18f, 0.18f, 0.22f), FLinearColor(0.32f, 0.90f, 1.0f, 1.0f));
	}
	else if (bCleric)
	{
		// Holy Tome in Left Hand
		AddPart(TEXT("HolyTome"), LeftShoulderPivot, CubeMesh, FVector(12.0f, -4.0f, -44.0f), FRotator(20.0f, 0.0f, 0.0f), FVector(0.18f, 0.24f, 0.06f), Accent);
		AddPart(TEXT("TomeClasp"), LeftShoulderPivot, CubeMesh, FVector(14.0f, -4.0f, -43.0f), FRotator(20.0f, 0.0f, 0.0f), FVector(0.12f, 0.06f, 0.07f), GoldColor);

		// War Mace in Right Hand
		AddPart(TEXT("MaceShaft"), RightShoulderPivot, CylinderMesh, FVector(16.0f, 2.0f, -44.0f), FRotator(70.0f, 0.0f, 0.0f), FVector(0.05f, 0.05f, 0.56f), LeatherColor);
		AddPart(TEXT("MaceHead"), RightShoulderPivot, SphereMesh, FVector(44.0f, 2.0f, -34.0f), FRotator::ZeroRotator, FVector(0.18f, 0.18f, 0.20f), GoldColor);
		AddPart(TEXT("MaceFlange"), RightShoulderPivot, CubeMesh, FVector(44.0f, 2.0f, -34.0f), FRotator(45.0f, 0.0f, 45.0f), FVector(0.24f, 0.06f, 0.24f), SteelColor);
	}
}

void UAethervaleCharacterRigComponent::BuildTrainingDummyRig()
{
	const FLinearColor WoodColor(0.36f, 0.23f, 0.12f, 1.0f);
	const FLinearColor StrawColor(0.76f, 0.64f, 0.36f, 1.0f);
	const FLinearColor RopeColor(0.26f, 0.19f, 0.11f, 1.0f);
	const FLinearColor TargetRed(0.84f, 0.18f, 0.16f, 1.0f);
	const FLinearColor TargetWhite(0.94f, 0.92f, 0.86f, 1.0f);

	// Grounded crossed timber base (does not tilt during wobble)
	AddPart(TEXT("BasePlankX"), this, CubeMesh, FVector(0.0f, 0.0f, 5.0f), FRotator::ZeroRotator, FVector(0.92f, 0.14f, 0.10f), WoodColor);
	AddPart(TEXT("BasePlankY"), this, CubeMesh, FVector(0.0f, 0.0f, 5.0f), FRotator::ZeroRotator, FVector(0.14f, 0.92f, 0.10f), WoodColor);

	// Pivoting post + straw torso + crossbar arms
	PelvisRestLoc = FVector(0.0f, 0.0f, 10.0f);
	PelvisPivot = CreateJoint(TEXT("DummyPivot"), this, PelvisRestLoc);

	AddPart(TEXT("CenterPost"), PelvisPivot, CylinderMesh, FVector(0.0f, 0.0f, 82.0f), FRotator::ZeroRotator, FVector(0.14f, 0.14f, 1.64f), WoodColor);
	AddPart(TEXT("StrawTorso"), PelvisPivot, CylinderMesh, FVector(0.0f, 0.0f, 106.0f), FRotator::ZeroRotator, FVector(0.48f, 0.36f, 0.68f), StrawColor);
	AddPart(TEXT("RopeLower"), PelvisPivot, CylinderMesh, FVector(0.0f, 0.0f, 86.0f), FRotator::ZeroRotator, FVector(0.50f, 0.38f, 0.05f), RopeColor);
	AddPart(TEXT("RopeUpper"), PelvisPivot, CylinderMesh, FVector(0.0f, 0.0f, 124.0f), FRotator::ZeroRotator, FVector(0.50f, 0.38f, 0.05f), RopeColor);

	// Bullseye target on chest (+X)
	AddPart(TEXT("BullseyeOuter"), PelvisPivot, CylinderMesh, FVector(24.5f, 0.0f, 106.0f), FRotator(90.0f, 0.0f, 0.0f), FVector(0.28f, 0.28f, 0.03f), TargetRed);
	AddPart(TEXT("BullseyeMid"), PelvisPivot, CylinderMesh, FVector(26.0f, 0.0f, 106.0f), FRotator(90.0f, 0.0f, 0.0f), FVector(0.16f, 0.16f, 0.03f), TargetWhite);
	AddPart(TEXT("BullseyeCore"), PelvisPivot, CylinderMesh, FVector(27.5f, 0.0f, 106.0f), FRotator(90.0f, 0.0f, 0.0f), FVector(0.07f, 0.07f, 0.03f), TargetRed);

	// Crossbar arms + practice bucklers
	AddPart(TEXT("Crossbar"), PelvisPivot, CubeMesh, FVector(0.0f, 0.0f, 126.0f), FRotator::ZeroRotator, FVector(0.10f, 1.36f, 0.10f), WoodColor);
	AddPart(TEXT("LeftBuckler"), PelvisPivot, CylinderMesh, FVector(6.0f, -62.0f, 126.0f), FRotator(90.0f, 0.0f, 0.0f), FVector(0.28f, 0.28f, 0.06f), WoodColor * 1.25f);
	AddPart(TEXT("RightBuckler"), PelvisPivot, CylinderMesh, FVector(6.0f, 62.0f, 126.0f), FRotator(90.0f, 0.0f, 0.0f), FVector(0.28f, 0.28f, 0.06f), WoodColor * 1.25f);

	// Burlap sack head + straw tuft
	AddPart(TEXT("SackHead"), PelvisPivot, SphereMesh, FVector(0.0f, 0.0f, 158.0f), FRotator::ZeroRotator, FVector(0.34f, 0.32f, 0.36f), StrawColor * 0.95f);
	AddPart(TEXT("StrawTuft"), PelvisPivot, ConeMesh, FVector(0.0f, 0.0f, 178.0f), FRotator::ZeroRotator, FVector(0.14f, 0.14f, 0.16f), StrawColor * 1.1f);
}

void UAethervaleCharacterRigComponent::BuildTimberWolfRig()
{
	const FLinearColor FurMain(0.36f, 0.38f, 0.42f, 1.0f);
	const FLinearColor FurRuff(0.56f, 0.57f, 0.60f, 1.0f);
	const FLinearColor FurDark(0.20f, 0.21f, 0.24f, 1.0f);
	const FLinearColor EyeAmber(0.96f, 0.68f, 0.14f, 1.0f);

	PelvisRestLoc = FVector(0.0f, 0.0f, 62.0f);
	PelvisPivot = CreateJoint(TEXT("WolfPelvis"), this, PelvisRestLoc);
	TorsoPivot = CreateJoint(TEXT("WolfTorso"), PelvisPivot, FVector::ZeroVector);

	AddPart(TEXT("WolfBody"), TorsoPivot, CubeMesh, FVector(0.0f, 0.0f, 0.0f), FRotator::ZeroRotator, FVector(0.92f, 0.34f, 0.36f), FurMain);
	AddPart(TEXT("WolfRuff"), TorsoPivot, SphereMesh, FVector(34.0f, 0.0f, 4.0f), FRotator::ZeroRotator, FVector(0.44f, 0.42f, 0.44f), FurRuff);

	HeadPivot = CreateJoint(TEXT("WolfHeadPivot"), TorsoPivot, FVector(46.0f, 0.0f, 14.0f));
	AddPart(TEXT("WolfNeck"), HeadPivot, CylinderMesh, FVector(4.0f, 0.0f, 0.0f), FRotator(55.0f, 0.0f, 0.0f), FVector(0.20f, 0.20f, 0.28f), FurMain);
	AddPart(TEXT("WolfSkull"), HeadPivot, SphereMesh, FVector(18.0f, 0.0f, 10.0f), FRotator::ZeroRotator, FVector(0.30f, 0.26f, 0.26f), FurMain);
	AddPart(TEXT("WolfSnout"), HeadPivot, CubeMesh, FVector(36.0f, 0.0f, 6.0f), FRotator::ZeroRotator, FVector(0.26f, 0.14f, 0.14f), FurRuff);
	AddPart(TEXT("WolfNose"), HeadPivot, SphereMesh, FVector(49.0f, 0.0f, 8.0f), FRotator::ZeroRotator, FVector(0.07f, 0.08f, 0.06f), FurDark);
	AddPart(TEXT("WolfEarL"), HeadPivot, ConeMesh, FVector(12.0f, -10.0f, 25.0f), FRotator(-10.0f, 0.0f, -14.0f), FVector(0.09f, 0.07f, 0.18f), FurDark);
	AddPart(TEXT("WolfEarR"), HeadPivot, ConeMesh, FVector(12.0f, 10.0f, 25.0f), FRotator(-10.0f, 0.0f, 14.0f), FVector(0.09f, 0.07f, 0.18f), FurDark);
	AddPart(TEXT("WolfEyeL"), HeadPivot, SphereMesh, FVector(28.0f, -8.0f, 14.0f), FRotator::ZeroRotator, FVector(0.05f, 0.05f, 0.05f), EyeAmber);
	AddPart(TEXT("WolfEyeR"), HeadPivot, SphereMesh, FVector(28.0f, 8.0f, 14.0f), FRotator::ZeroRotator, FVector(0.05f, 0.05f, 0.05f), EyeAmber);

	CapeOrTailPivot = CreateJoint(TEXT("WolfTailPivot"), TorsoPivot, FVector(-44.0f, 0.0f, 8.0f));
	AddPart(TEXT("WolfTail"), CapeOrTailPivot, ConeMesh, FVector(-20.0f, 0.0f, -6.0f), FRotator(-110.0f, 0.0f, 0.0f), FVector(0.14f, 0.14f, 0.52f), FurDark);

	// 4 articulated canine legs (paws touch Z = 0)
	FrontLeftLegPivot = CreateJoint(TEXT("WolfFL"), PelvisPivot, FVector(32.0f, -14.0f, -8.0f));
	FrontRightLegPivot = CreateJoint(TEXT("WolfFR"), PelvisPivot, FVector(32.0f, 14.0f, -8.0f));
	BackLeftLegPivot = CreateJoint(TEXT("WolfBL"), PelvisPivot, FVector(-32.0f, -14.0f, -8.0f));
	BackRightLegPivot = CreateJoint(TEXT("WolfBR"), PelvisPivot, FVector(-32.0f, 14.0f, -8.0f));

	auto BuildWolfLeg = [&](const TCHAR* Prefix, USceneComponent* Pivot)
	{
		AddPart(Prefix, Pivot, CylinderMesh, FVector(0.0f, 0.0f, -24.0f), FRotator::ZeroRotator, FVector(0.11f, 0.11f, 0.48f), FurMain);
		AddPart(TEXT("WolfPaw"), Pivot, SphereMesh, FVector(3.0f, 0.0f, -50.0f), FRotator::ZeroRotator, FVector(0.13f, 0.11f, 0.08f), FurDark);
	};
	BuildWolfLeg(TEXT("LegFL"), FrontLeftLegPivot);
	BuildWolfLeg(TEXT("LegFR"), FrontRightLegPivot);
	BuildWolfLeg(TEXT("LegBL"), BackLeftLegPivot);
	BuildWolfLeg(TEXT("LegBR"), BackRightLegPivot);
}

void UAethervaleCharacterRigComponent::BuildWildBoarRig()
{
	const FLinearColor HideBrown(0.32f, 0.20f, 0.13f, 1.0f);
	const FLinearColor ManeDark(0.16f, 0.11f, 0.08f, 1.0f);
	const FLinearColor SnoutTint(0.56f, 0.36f, 0.30f, 1.0f);
	const FLinearColor IvoryTusk(0.95f, 0.92f, 0.82f, 1.0f);
	const FLinearColor EyeDark(0.08f, 0.06f, 0.06f, 1.0f);

	PelvisRestLoc = FVector(0.0f, 0.0f, 52.0f);
	PelvisPivot = CreateJoint(TEXT("BoarPelvis"), this, PelvisRestLoc);
	TorsoPivot = CreateJoint(TEXT("BoarTorso"), PelvisPivot, FVector::ZeroVector);

	AddPart(TEXT("BoarBody"), TorsoPivot, SphereMesh, FVector(0.0f, 0.0f, 2.0f), FRotator::ZeroRotator, FVector(1.05f, 0.58f, 0.58f), HideBrown);
	AddPart(TEXT("BoarMane"), TorsoPivot, CubeMesh, FVector(6.0f, 0.0f, 28.0f), FRotator::ZeroRotator, FVector(0.70f, 0.12f, 0.14f), ManeDark);

	HeadPivot = CreateJoint(TEXT("BoarHeadPivot"), TorsoPivot, FVector(44.0f, 0.0f, 0.0f));
	AddPart(TEXT("BoarSkull"), HeadPivot, SphereMesh, FVector(12.0f, 0.0f, -2.0f), FRotator::ZeroRotator, FVector(0.42f, 0.36f, 0.36f), HideBrown);
	AddPart(TEXT("BoarSnout"), HeadPivot, CylinderMesh, FVector(32.0f, 0.0f, -6.0f), FRotator(90.0f, 0.0f, 0.0f), FVector(0.20f, 0.18f, 0.22f), SnoutTint);
	AddPart(TEXT("BoarTuskL"), HeadPivot, ConeMesh, FVector(28.0f, -13.0f, -6.0f), FRotator(35.0f, -25.0f, 0.0f), FVector(0.06f, 0.06f, 0.24f), IvoryTusk);
	AddPart(TEXT("BoarTuskR"), HeadPivot, ConeMesh, FVector(28.0f, 13.0f, -6.0f), FRotator(35.0f, 25.0f, 0.0f), FVector(0.06f, 0.06f, 0.24f), IvoryTusk);
	AddPart(TEXT("BoarEarL"), HeadPivot, ConeMesh, FVector(6.0f, -16.0f, 14.0f), FRotator(-25.0f, 0.0f, -30.0f), FVector(0.09f, 0.07f, 0.16f), ManeDark);
	AddPart(TEXT("BoarEarR"), HeadPivot, ConeMesh, FVector(6.0f, 16.0f, 14.0f), FRotator(-25.0f, 0.0f, 30.0f), FVector(0.09f, 0.07f, 0.16f), ManeDark);
	AddPart(TEXT("BoarEyeL"), HeadPivot, SphereMesh, FVector(24.0f, -12.0f, 4.0f), FRotator::ZeroRotator, FVector(0.05f, 0.05f, 0.05f), EyeDark);
	AddPart(TEXT("BoarEyeR"), HeadPivot, SphereMesh, FVector(24.0f, 12.0f, 4.0f), FRotator::ZeroRotator, FVector(0.05f, 0.05f, 0.05f), EyeDark);

	CapeOrTailPivot = CreateJoint(TEXT("BoarTailPivot"), TorsoPivot, FVector(-48.0f, 0.0f, 6.0f));
	AddPart(TEXT("BoarTail"), CapeOrTailPivot, CylinderMesh, FVector(-8.0f, 0.0f, -4.0f), FRotator(-125.0f, 0.0f, 0.0f), FVector(0.05f, 0.05f, 0.22f), ManeDark);

	// 4 sturdy boar legs (hooves touch Z = 0)
	FrontLeftLegPivot = CreateJoint(TEXT("BoarFL"), PelvisPivot, FVector(26.0f, -18.0f, -10.0f));
	FrontRightLegPivot = CreateJoint(TEXT("BoarFR"), PelvisPivot, FVector(26.0f, 18.0f, -10.0f));
	BackLeftLegPivot = CreateJoint(TEXT("BoarBL"), PelvisPivot, FVector(-26.0f, -18.0f, -10.0f));
	BackRightLegPivot = CreateJoint(TEXT("BoarBR"), PelvisPivot, FVector(-26.0f, 18.0f, -10.0f));

	auto BuildBoarLeg = [&](const TCHAR* Prefix, USceneComponent* Pivot)
	{
		AddPart(Prefix, Pivot, CylinderMesh, FVector(0.0f, 0.0f, -18.0f), FRotator::ZeroRotator, FVector(0.13f, 0.13f, 0.36f), HideBrown);
		AddPart(TEXT("BoarHoof"), Pivot, CylinderMesh, FVector(0.0f, 0.0f, -38.0f), FRotator::ZeroRotator, FVector(0.14f, 0.14f, 0.08f), ManeDark);
	};
	BuildBoarLeg(TEXT("BoarLegFL"), FrontLeftLegPivot);
	BuildBoarLeg(TEXT("BoarLegFR"), FrontRightLegPivot);
	BuildBoarLeg(TEXT("BoarLegBL"), BackLeftLegPivot);
	BuildBoarLeg(TEXT("BoarLegBR"), BackRightLegPivot);
}

void UAethervaleCharacterRigComponent::SetHorizontalSpeedCmPerSec(float SpeedCmPerSec)
{
	CurrentSpeedCmPerSec = FMath::Max(0.0f, SpeedCmPerSec);
}

void UAethervaleCharacterRigComponent::TriggerCombatAction(bool bIsSpellCast)
{
	if (bIsDead)
	{
		return;
	}
	CancelEmote();
	bActionIsCast = bIsSpellCast;
	ActionDurationSec = bIsSpellCast ? 0.55f : 0.45f;
	ActionTimerSec = ActionDurationSec;
	CurrentAnimState = bIsSpellCast ? EAethervaleAnimState::Cast : EAethervaleAnimState::Attack;
	PlayingSkeletalClip.Empty();
}

void UAethervaleCharacterRigComponent::TriggerHitReact()
{
	if (bIsDead)
	{
		return;
	}
	HitReactTimerSec = HitReactDurationSec;
	PlayingSkeletalClip.Reset();
}

void UAethervaleCharacterRigComponent::SetDead(bool bInDead)
{
	if (bIsDead == bInDead)
	{
		return;
	}
	bIsDead = bInDead;
	if (bIsDead)
	{
		ActionTimerSec = 0.0f;
		HitReactTimerSec = 0.0f;
		CurrentAnimState = EAethervaleAnimState::Death;
	}
	else
	{
		DeathBlendAlpha = 0.0f;
		CurrentAnimState = EAethervaleAnimState::Idle;
	}
	RefreshDeathTint();
}

void UAethervaleCharacterRigComponent::SetSeated(bool bInSeated)
{
	if (bIsAuthoritativeSeated == bInSeated)
	{
		return;
	}
	bIsAuthoritativeSeated = bInSeated;
	if (bIsAuthoritativeSeated)
	{
		if (!bIsDead)
		{
			ActiveEmote = EAethervaleEmote::Sit;
			EmoteTimeSec = 0.0f;
			PlayingSkeletalClip.Empty();
			ActiveIdleVariation = EAethervaleIdleVariation::None;
			IdleVariationTimerSec = 0.0f;
		}
	}
	else if (ActiveEmote == EAethervaleEmote::Sit)
	{
		ActiveEmote = EAethervaleEmote::None;
		EmoteTimeSec = 0.0f;
		PlayingSkeletalClip.Empty();
	}
}

float UAethervaleCharacterRigComponent::GetSkeletalMeshForwardYawOffsetDeg(EAethervaleVisualArchetype InArchetype)
{
	if (UsesUniversalCharacter(InArchetype)
		|| InArchetype == EAethervaleVisualArchetype::NpcTimberWolf
		|| InArchetype == EAethervaleVisualArchetype::NpcWildBoar)
	{
		return -90.0f;
	}
	return 0.0f;
}

float UAethervaleCharacterRigComponent::GetTargetCreatureHeightCm(EAethervaleVisualArchetype InArchetype)
{
	switch (InArchetype)
	{
	case EAethervaleVisualArchetype::NpcWildBoar:
		return 95.0f;
	case EAethervaleVisualArchetype::NpcTimberWolf:
		return 100.0f;
	default:
		return 0.0f;
	}
}

float UAethervaleCharacterRigComponent::ComputeCreatureMeshScale(EAethervaleVisualArchetype InArchetype, float ImportedBoundsHeightCm)
{
	const float TargetHeightCm = GetTargetCreatureHeightCm(InArchetype);
	if (TargetHeightCm <= 0.0f || ImportedBoundsHeightCm <= KINDA_SMALL_NUMBER)
	{
		return 1.0f;
	}
	return FMath::Clamp(TargetHeightCm / ImportedBoundsHeightCm, 0.05f, 3.0f);
}

bool UAethervaleCharacterRigComponent::TryActivateLocalFabSkeletalRig(EAethervaleVisualArchetype InArchetype)
{
	const FString SlotId = GetFabSlotIdForArchetype(InArchetype);
	if (SlotId.IsEmpty())
	{
		return false;
	}

	double FabScale = 1.0;
	double FabYawDeg = 0.0;
	FString FabObjectPath;
	USkeletalMesh* LoadedMesh = FAethervaleFabAssetRegistry::Get().TryLoadLocalFabSkeletalMesh(
		SlotId,
		&FabScale,
		&FabYawDeg,
		&FabObjectPath);
	if (!LoadedMesh || !LoadedMesh->GetSkeleton())
	{
		return false;
	}

	UObject* OuterObj = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
	UAethervaleSkeletalMeshComponent* SkelComp = NewObject<UAethervaleSkeletalMeshComponent>(
		OuterObj,
		MakeUniqueObjectName(OuterObj, UAethervaleSkeletalMeshComponent::StaticClass(), TEXT("FabSkeletalMesh"))
	);
	if (!SkelComp)
	{
		return false;
	}

	SkelComp->SetupAttachment(this);
	SkelComp->SetSkeletalMesh(LoadedMesh);
	SkelComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SkelComp->SetCastShadow(true);

	const float ClampedScale = FMath::Clamp(static_cast<float>(FabScale), 0.05f, 10.0f);
	SkelComp->SetRelativeRotation(FRotator(0.0f, static_cast<float>(FabYawDeg), 0.0f));
	SkelComp->SetRelativeScale3D(FVector(ClampedScale));

	// Seat mesh feet/paws flush on the ground using its imported bounds.
	// Note: this RigComponent is already positioned at GroundOffsetZ (-CapsuleHalfHeightCm) by ConfigureVisual(),
	// so SkelComp only needs the local bounds-bottom correction (do not apply GroundOffsetZ twice).
	const FBoxSphereBounds MeshBounds = LoadedMesh->GetBounds();
	const float MinZ = static_cast<float>(MeshBounds.Origin.Z - MeshBounds.BoxExtent.Z) * ClampedScale;
	const float FabMeshZOffset = (MinZ < -2.0f || MinZ > 2.0f) ? -MinZ : 0.0f;
	SkelComp->SetRelativeLocation(FVector(0.0f, 0.0f, FabMeshZOffset));

	if (GetWorld())
	{
		SkelComp->RegisterComponent();
	}

	OptionalSkeletalMesh = SkelComp;
	RenderMode = EAethervaleRigRenderMode::Skeletal;
	bUsingLocalFabRig = true;
	bBuiltOnce = true;
	EnforceCharacterShadow();
	FabBaseYawDeg = static_cast<float>(FabYawDeg);
	FabBaseZOffsetCm = FabMeshZOffset;
	const aethervale::FLocalFabBinding* ActiveBinding = FAethervaleFabAssetRegistry::Get().FindBinding(SlotId);
	bFabHasDeathAnim = (ActiveBinding != nullptr && !ActiveBinding->anim_death.empty());
	ActiveFabSlotId = SlotId;
	PlayingSkeletalClip.Empty();
	BuiltParts.Add(OptionalSkeletalMesh);

	UE_LOG(
		LogTemp,
		Log,
		TEXT("AethervaleCharacterRig: Activated Tier 1 Fab skeletal mesh '%s' for slot '%s' (scale=%.3f yaw=%.1f)."),
		*FabObjectPath,
		*SlotId,
		ClampedScale,
		static_cast<float>(FabYawDeg));

	UpdateSkeletalPlayback();
	return true;
}

bool UAethervaleCharacterRigComponent::TryActivateSkeletalRig(USkeletalMesh* LoadedMesh, UClass* LoadedAnimBpClass)
{
	const bool bUniversalMeshOnly = UsesUniversalCharacter(VisualArchetype)
		&& LoadedMesh != nullptr && LoadedMesh->GetSkeleton() != nullptr;
	if (!bUniversalMeshOnly && !ShouldUseSkeletalPath(LoadedMesh, LoadedAnimBpClass))
	{
		return false;
	}

	UObject* OuterObj = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
	UAethervaleSkeletalMeshComponent* SkelComp = NewObject<UAethervaleSkeletalMeshComponent>(
		OuterObj,
		MakeUniqueObjectName(OuterObj, UAethervaleSkeletalMeshComponent::StaticClass(), TEXT("OptionalSkeletalMesh"))
	);
	if (!SkelComp)
	{
		return false;
	}

	SkelComp->SetupAttachment(this);
	SkelComp->SetSkeletalMesh(LoadedMesh);
	// Universal Base Characters (UAL1) and Quaternius quadruped creature rigs (SK_TimberWolf,
	// SK_WildBoar) are authored facing +Y in component space while UE actor forward is +X.
	const float MeshYawOffsetDeg = GetSkeletalMeshForwardYawOffsetDeg(VisualArchetype);
	if (!FMath::IsNearlyZero(MeshYawOffsetDeg))
	{
		SkelComp->SetRelativeRotation(FRotator(0.0f, MeshYawOffsetDeg, 0.0f));
	}
	const float ImportedHeightCm = LoadedMesh->GetImportedBounds().BoxExtent.Z * 2.0f;
	const float CreatureScale = ComputeCreatureMeshScale(VisualArchetype, ImportedHeightCm);
	if (!FMath::IsNearlyEqual(CreatureScale, 1.0f, 0.001f))
	{
		SkelComp->SetRelativeScale3D(FVector(CreatureScale));
	}
	if (LoadedAnimBpClass)
	{
		SkelComp->SetAnimInstanceClass(LoadedAnimBpClass);
	}
	SkelComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SkelComp->SetCastShadow(true);
	SkelComp->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
	SkelComp->bEnableUpdateRateOptimizations = true;

	if (AActor* OwnerActor = GetOwner(); OwnerActor && OwnerActor->GetWorld())
	{
		SkelComp->RegisterComponent();
	}
	else
	{
		SkelComp->AllocateTransformData();
	}

	OptionalSkeletalMesh = SkelComp;
	RenderMode = EAethervaleRigRenderMode::Skeletal;
	BuiltParts.Add(OptionalSkeletalMesh);

	if (!UsesUniversalCharacter(VisualArchetype))
	{
		ApplyPaletteTintToSkeletalMesh();
	}
	BuildSkeletalEquipmentParts();
	RefreshEquipmentVisuals();
	RefreshDeathTint();
	if (UsesUniversalCharacter(VisualArchetype))
	{
		// The Library 1 clips already pose this rig, and a poseable leader does not skin the
		// modular outfit pieces correctly, so draw the skeletal mesh itself and apply procedural
		// emote bone overlays directly on the leader's finalized component-space transforms.
		BuildUniversalOutfitParts();
		UniversalOverlayDelegateHandle = OptionalSkeletalMesh->RegisterOnBoneTransformsFinalizedDelegate(
			FOnBoneTransformsFinalizedMultiCast::FDelegate::CreateUObject(this, &UAethervaleCharacterRigComponent::OnUniversalBoneTransformsFinalized));
	}
	else
	{
		SetupSkeletalPoseOverlay(LoadedMesh);
	}
	UpdateSkeletalPlayback();
	return true;
}

void UAethervaleCharacterRigComponent::ApplyPaletteTintToSkeletalMesh()
{
	if (!OptionalSkeletalMesh)
	{
		return;
	}

	FLinearColor Primary = AethervalePalettes::GetPaletteColor(PrimaryColorIndex);
	FLinearColor Accent = AethervalePalettes::GetPaletteColor(AccentColorIndex);
	if (VisualArchetype == EAethervaleVisualArchetype::NpcQuestGiver)
	{
		Primary = FLinearColor(0.20f, 0.34f, 0.62f, 1.0f);
		Accent = FLinearColor(0.88f, 0.72f, 0.24f, 1.0f);
	}
	else if (VisualArchetype == EAethervaleVisualArchetype::NpcVendor)
	{
		Primary = FLinearColor(0.18f, 0.48f, 0.28f, 1.0f);
		Accent = FLinearColor(0.85f, 0.68f, 0.28f, 1.0f);
	}
	else if (VisualArchetype == EAethervaleVisualArchetype::NpcWildBoar)
	{
		Primary = FLinearColor(0.38f, 0.25f, 0.16f, 1.0f); // Warm russet-brown bristle hide
		Accent = FLinearColor(0.76f, 0.68f, 0.54f, 1.0f);  // Ivory-tan tusks & underbelly
	}
	else if (VisualArchetype == EAethervaleVisualArchetype::NpcTimberWolf)
	{
		Primary = FLinearColor(0.44f, 0.42f, 0.39f, 1.0f); // Warm timber-grey pelt
		Accent = FLinearColor(0.74f, 0.72f, 0.68f, 1.0f);  // Light cream ruff
	}

	const int32 NumMaterials = OptionalSkeletalMesh->GetNumMaterials();
	for (int32 SlotIdx = 0; SlotIdx < NumMaterials; ++SlotIdx)
	{
		UMaterialInterface* Mat = OptionalSkeletalMesh->GetMaterial(SlotIdx);
		if (Mat && VisualArchetype == EAethervaleVisualArchetype::NpcWildBoar && BaseMaterial && Mat != BaseMaterial)
		{
			// Imported FBX creature materials with no color/texture parameters bake near-black albedo;
			// fall back to tintable BaseMaterial so the lifted hide color renders cleanly.
			TArray<FMaterialParameterInfo> VecParams;
			TArray<FGuid> VecGuids;
			Mat->GetAllVectorParameterInfo(VecParams, VecGuids);
			TArray<FMaterialParameterInfo> TexParams;
			TArray<FGuid> TexGuids;
			Mat->GetAllTextureParameterInfo(TexParams, TexGuids);
			if (VecParams.IsEmpty() && TexParams.IsEmpty())
			{
				Mat = BaseMaterial;
			}
		}
		if (!Mat)
		{
			Mat = BaseMaterial;
		}
		if (!Mat)
		{
			continue;
		}
		// Pack materials may lack bUsedWithSkeletalMesh; requesting usage in editor/PIE sets the flag and compiles shaders.
		Mat->CheckMaterialUsage(MATUSAGE_SkeletalMesh);
		if (UMaterialInstanceDynamic* Mid = OptionalSkeletalMesh->CreateDynamicMaterialInstance(SlotIdx, Mat))
		{
			Mid->CheckMaterialUsage(MATUSAGE_SkeletalMesh);
			const FLinearColor SlotColor = (SlotIdx == 0) ? Primary : Accent;
			Mid->SetVectorParameterValue(TEXT("PrimaryColor"), Primary);
			Mid->SetVectorParameterValue(TEXT("AccentColor"), Accent);
			Mid->SetVectorParameterValue(TEXT("Color"), SlotColor);
			Mid->SetVectorParameterValue(TEXT("BaseColor"), SlotColor);
			Mid->SetVectorParameterValue(TEXT("BaseColorFactor"), SlotColor);
			DynamicMaterials.Add(Mid);
			OriginalMaterialColors.Add(SlotColor);
		}
	}
}

void UAethervaleCharacterRigComponent::RefreshDeathTint()
{
	const int32 Count = FMath::Min(DynamicMaterials.Num(), OriginalMaterialColors.Num());
	for (int32 i = 0; i < Count; ++i)
	{
		if (UMaterialInstanceDynamic* Mid = DynamicMaterials[i])
		{
			const FLinearColor& Base = OriginalMaterialColors[i];
			if (bIsDead)
			{
				const float Gray = Base.R * 0.30f + Base.G * 0.59f + Base.B * 0.11f;
				const FLinearColor DeadColor(Gray * 0.55f, Gray * 0.55f, Gray * 0.60f, 1.0f);
				Mid->SetVectorParameterValue(TEXT("Color"), DeadColor);
				Mid->SetVectorParameterValue(TEXT("PrimaryColor"), DeadColor);
			}
			else
			{
				Mid->SetVectorParameterValue(TEXT("Color"), Base);
				Mid->SetVectorParameterValue(TEXT("PrimaryColor"), Base);
			}
		}
	}
}

void UAethervaleCharacterRigComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (FarAnimIntervalSec > 0.0f)
	{
		FarAnimAccumSec += DeltaTime;
		if (FarAnimAccumSec < FarAnimIntervalSec)
		{
			return;
		}
		const float Step = FarAnimAccumSec;
		FarAnimAccumSec = 0.0f;
		UpdateAnimation(Step, CurrentSpeedCmPerSec);
		return;
	}
	UpdateAnimation(DeltaTime, CurrentSpeedCmPerSec);
}

void UAethervaleCharacterRigComponent::SetFarAnimationInterval(float IntervalSec)
{
	const float Interval = FMath::Max(0.0f, IntervalSec);
	USkeletalMeshComponent* Mesh = OptionalSkeletalMesh;
	if (Interval == FarAnimIntervalSec && (Interval <= 0.0f || FarAnimMesh.Get() == Mesh))
	{
		return;
	}
	if (USkeletalMeshComponent* Previous = FarAnimMesh.Get())
	{
		Previous->SetComponentTickInterval(0.0f);
		Previous->bEnableUpdateRateOptimizations = bSavedUro;
		Previous->ResumeClothingSimulation();
	}
	FarAnimMesh.Reset();
	FarAnimIntervalSec = Interval;
	FarAnimAccumSec = 0.0f;
	if (Interval > 0.0f && Mesh)
	{
		FarAnimMesh = Mesh;
		bSavedUro = Mesh->bEnableUpdateRateOptimizations;
		// A hidden driver mesh feeding a poseable overlay must keep evaluating, so only visible meshes use engine URO.
		if (Mesh->IsVisible())
		{
			Mesh->bEnableUpdateRateOptimizations = true;
		}
		Mesh->SetComponentTickInterval(Interval);
		Mesh->SuspendClothingSimulation();
	}
}

void UAethervaleCharacterRigComponent::UpdateAnimation(float DeltaSeconds, float HorizontalSpeedCmPerSec)
{
	CurrentSpeedCmPerSec = FMath::Max(0.0f, HorizontalSpeedCmPerSec);
	AnimTimeSec += FMath::Max(0.0f, DeltaSeconds);
	UpdateBehavior(DeltaSeconds);

	if (HitReactTimerSec > 0.0f)
	{
		HitReactTimerSec = FMath::Max(0.0f, HitReactTimerSec - DeltaSeconds);
	}

	if (bIsDead)
	{
		CurrentAnimState = EAethervaleAnimState::Death;
		DeathBlendAlpha = FMath::Clamp(DeathBlendAlpha + DeltaSeconds * 2.5f, 0.0f, 1.0f);
	}
	else
	{
		DeathBlendAlpha = 0.0f;
		auto ResolveLocomotionState = [this]() -> EAethervaleAnimState
		{
			if (bIsAuthoritativeSeated && !bIsDead)
			{
				return EAethervaleAnimState::Idle;
			}
			if (CurrentSpeedCmPerSec < WalkSpeedThresholdCm)
			{
				return EAethervaleAnimState::Idle;
			}
			// Backpedaling always uses the Walk clip played in reverse (even when bRunEnabled
			// is true and speed exceeds RunSpeedThresholdCm) instead of the forward jog clip.
			if (bMovingBackward)
			{
				return EAethervaleAnimState::Walk;
			}
			return (CurrentSpeedCmPerSec >= RunSpeedThresholdCm)
				? EAethervaleAnimState::Run
				: EAethervaleAnimState::Walk;
		};

		if (ActionTimerSec > 0.0f)
		{
			ActionTimerSec = FMath::Max(0.0f, ActionTimerSec - DeltaSeconds);
			if (ActionTimerSec > 0.0f)
			{
				CurrentAnimState = bActionIsCast ? EAethervaleAnimState::Cast : EAethervaleAnimState::Attack;
			}
			else
			{
				CurrentAnimState = ResolveLocomotionState();
			}
		}
		else
		{
			CurrentAnimState = ResolveLocomotionState();
		}
	}

	if (IsUsingSkeletalMesh())
	{
		if (UAethervaleAnimInstance* AnimInst = Cast<UAethervaleAnimInstance>(OptionalSkeletalMesh->GetAnimInstance()))
		{
			const float ActionAlpha = (ActionDurationSec > KINDA_SMALL_NUMBER && ActionTimerSec > 0.0f)
				? FMath::Clamp(1.0f - (ActionTimerSec / ActionDurationSec), 0.0f, 1.0f)
				: 0.0f;
			const float HitAlpha = (HitReactDurationSec > KINDA_SMALL_NUMBER)
				? FMath::Clamp(HitReactTimerSec / HitReactDurationSec, 0.0f, 1.0f)
				: 0.0f;
			AnimInst->AdvanceState(
				DeltaSeconds,
				CurrentSpeedCmPerSec,
				CurrentAnimState,
				bIsDead,
				ActionAlpha,
				HitAlpha,
				DeathBlendAlpha,
				VisualArchetype
			);
			AnimInst->SyncBehaviorState(ActiveEmote, ActiveIdleVariation, ActiveGesture, FacingYawOffsetDeg);
		}
		UpdateSkeletalPlayback();
		if (bUsingLocalFabRig && OptionalSkeletalMesh)
		{
			if (bIsDead && !bFabHasDeathAnim)
			{
				// Procedural side-collapse fallback when a Fab wildlife pack has no species-specific death clip.
				const float RollDeg = 88.0f * DeathBlendAlpha;
				const float CollapseLiftZ = 18.0f * DeathBlendAlpha;
				// Compose actor-space roll * local base yaw so +Y-forward meshes (-90 deg yaw) tip onto their side, not onto their tail.
				const FQuat BaseYaw = FRotator(0.0f, FabBaseYawDeg, 0.0f).Quaternion();
				const FQuat SideRoll = FRotator(0.0f, 0.0f, RollDeg).Quaternion();
				OptionalSkeletalMesh->SetRelativeRotation(SideRoll * BaseYaw);
				OptionalSkeletalMesh->SetRelativeLocation(FVector(0.0f, 0.0f, FabBaseZOffsetCm + CollapseLiftZ));
				OptionalSkeletalMesh->SetPlayRate(DeathBlendAlpha >= 0.9f ? 0.0f : 1.0f);
			}
			else
			{
				OptionalSkeletalMesh->SetRelativeRotation(FRotator(0.0f, FabBaseYawDeg, 0.0f));
				OptionalSkeletalMesh->SetRelativeLocation(FVector(0.0f, 0.0f, FabBaseZOffsetCm));
				OptionalSkeletalMesh->SetPlayRate(1.0f);
			}
		}
		else if (!bUsingLocalFabRig && UsesUniversalCharacter(VisualArchetype) && OptionalSkeletalMesh)
		{
			// UAL1 has no backward walk clip, so walking backward plays the walk in reverse
			// instead of the forward walk sliding backward (the moonwalk).
			const bool bReverse = bMovingBackward && !bIsDead && CurrentAnimState == EAethervaleAnimState::Walk;
			OptionalSkeletalMesh->SetPlayRate(bReverse ? -1.0f : 1.0f);
		}
		ApplySkeletalBehaviorOverlay();
		return;
	}

	const float SpeedNorm = FMath::Clamp(CurrentSpeedCmPerSec / 700.0f, 0.0f, 1.25f);
	if (VisualArchetype == EAethervaleVisualArchetype::NpcTrainingDummy)
	{
		ApplyTrainingDummyPose(AnimTimeSec);
	}
	else if (VisualArchetype == EAethervaleVisualArchetype::NpcTimberWolf || VisualArchetype == EAethervaleVisualArchetype::NpcWildBoar)
	{
		ApplyQuadrupedPose(AnimTimeSec, SpeedNorm);
	}
	else
	{
		ApplyHumanoidPose(AnimTimeSec, SpeedNorm);
	}
}

void UAethervaleCharacterRigComponent::ApplyHumanoidPose(float TimeSec, float SpeedNorm)
{
	if (!PelvisPivot)
	{
		return;
	}

	if (LeftKneePivot) LeftKneePivot->SetRelativeRotation(FRotator::ZeroRotator);
	if (RightKneePivot) RightKneePivot->SetRelativeRotation(FRotator::ZeroRotator);

	if (bIsDead)
	{
		const float CollapseZ = FMath::Lerp(PelvisRestLoc.Z, 18.0f, DeathBlendAlpha);
		PelvisPivot->SetRelativeLocation(FVector(0.0f, 0.0f, CollapseZ));
		PelvisPivot->SetRelativeRotation(FRotator(-85.0f * DeathBlendAlpha, 0.0f, 15.0f * DeathBlendAlpha));
		if (TorsoPivot) TorsoPivot->SetRelativeRotation(FRotator::ZeroRotator);
		if (LeftHipPivot) LeftHipPivot->SetRelativeRotation(FRotator(0.0f, 0.0f, -8.0f * DeathBlendAlpha));
		if (RightHipPivot) RightHipPivot->SetRelativeRotation(FRotator(0.0f, 0.0f, 8.0f * DeathBlendAlpha));
		if (LeftShoulderPivot) LeftShoulderPivot->SetRelativeRotation(FRotator(-20.0f * DeathBlendAlpha, 0.0f, -35.0f * DeathBlendAlpha));
		if (RightShoulderPivot) RightShoulderPivot->SetRelativeRotation(FRotator(-20.0f * DeathBlendAlpha, 0.0f, 35.0f * DeathBlendAlpha));
		return;
	}

	const bool bMoving = (CurrentSpeedCmPerSec >= WalkSpeedThresholdCm);
	const float StrideFreq = (CurrentAnimState == EAethervaleAnimState::Run) ? 10.5f : 6.8f;
	const float StrideAmp = bMoving ? FMath::Lerp(18.0f, 38.0f, FMath::Clamp(SpeedNorm, 0.0f, 1.0f)) : 0.0f;
	const float StrideWave = bMoving ? FMath::Sin(TimeSec * StrideFreq) : 0.0f;
	const float BounceZ = bMoving ? FMath::Abs(FMath::Cos(TimeSec * StrideFreq)) * (4.5f * FMath::Clamp(SpeedNorm, 0.25f, 1.0f)) : (FMath::Sin(TimeSec * 2.2f) * 1.4f);

	const float HitAlpha = HitReactTimerSec / HitReactDurationSec;
	const float HitFlinchPitch = (HitAlpha > 0.0f) ? (-14.0f * FMath::Sin(HitAlpha * PI)) : 0.0f;

	PelvisPivot->SetRelativeLocation(PelvisRestLoc + FVector(0.0f, 0.0f, BounceZ));
	PelvisPivot->SetRelativeRotation(FRotator::ZeroRotator);

	// Leg swing
	if (LeftHipPivot)
	{
		LeftHipPivot->SetRelativeRotation(FRotator(StrideWave * StrideAmp, 0.0f, 0.0f));
	}
	if (RightHipPivot)
	{
		RightHipPivot->SetRelativeRotation(FRotator(-StrideWave * StrideAmp, 0.0f, 0.0f));
	}

	// Torso forward lean & combat action
	float TorsoPitch = (bMoving ? (6.0f * FMath::Clamp(SpeedNorm, 0.0f, 1.0f)) : 0.0f) + HitFlinchPitch;
	float TorsoYaw = bMoving ? (-StrideWave * 5.0f) : 0.0f;
	float LeftArmPitch = bMoving ? (-StrideWave * StrideAmp * 0.75f) : (FMath::Sin(TimeSec * 2.2f) * 3.0f);
	float RightArmPitch = bMoving ? (StrideWave * StrideAmp * 0.75f) : (-FMath::Sin(TimeSec * 2.2f) * 3.0f);
	float LeftArmRoll = 0.0f;
	float RightArmRoll = 0.0f;

	if (ActionTimerSec > 0.0f)
	{
		const float Progress = 1.0f - (ActionTimerSec / FMath::Max(0.01f, ActionDurationSec));
		if (bActionIsCast)
		{
			// Spell cast: lift both arms & lean forward smoothly
			const float CastLift = FMath::Sin(Progress * PI);
			LeftArmPitch = 78.0f * CastLift;
			RightArmPitch = 84.0f * CastLift;
			LeftArmRoll = -16.0f * CastLift;
			RightArmRoll = 16.0f * CastLift;
			TorsoPitch += 10.0f * CastLift;
		}
		else
		{
			// Melee slash: quick windup then forward downward cleave
			const float Swing = (Progress < 0.30f)
				? FMath::Lerp(0.0f, 95.0f, Progress / 0.30f)
				: FMath::Lerp(95.0f, -38.0f, (Progress - 0.30f) / 0.70f);
			RightArmPitch = Swing;
			RightArmRoll = 18.0f * FMath::Sin(Progress * PI);
			TorsoYaw += FMath::Lerp(-16.0f, 22.0f, Progress);
			TorsoPitch += 12.0f * FMath::Sin(Progress * PI);
		}
	}

	if (TorsoPivot)
	{
		TorsoPivot->SetRelativeRotation(FRotator(TorsoPitch, TorsoYaw, 0.0f));
	}
	if (LeftShoulderPivot)
	{
		LeftShoulderPivot->SetRelativeRotation(FRotator(LeftArmPitch, 0.0f, LeftArmRoll));
	}
	if (RightShoulderPivot)
	{
		RightShoulderPivot->SetRelativeRotation(FRotator(RightArmPitch, 0.0f, RightArmRoll));
	}
	if (HeadPivot)
	{
		HeadPivot->SetRelativeRotation(FRotator(0.0f, FMath::Sin(TimeSec * 0.9f) * 4.0f, 0.0f));
	}
	if (CapeOrTailPivot)
	{
		const float CapeBillow = bMoving ? (14.0f + 16.0f * FMath::Clamp(SpeedNorm, 0.0f, 1.0f) + FMath::Sin(TimeSec * 9.0f) * 5.0f) : (FMath::Sin(TimeSec * 1.8f) * 3.0f);
		CapeOrTailPivot->SetRelativeRotation(FRotator(CapeBillow, 0.0f, 0.0f));
	}
	ApplyBehaviorOverlay();
}

void UAethervaleCharacterRigComponent::ApplyQuadrupedPose(float TimeSec, float SpeedNorm)
{
	if (!PelvisPivot)
	{
		return;
	}

	if (bIsDead)
	{
		const float CollapseZ = FMath::Lerp(PelvisRestLoc.Z, 18.0f, DeathBlendAlpha);
		PelvisPivot->SetRelativeLocation(FVector(0.0f, 0.0f, CollapseZ));
		PelvisPivot->SetRelativeRotation(FRotator(0.0f, 0.0f, 88.0f * DeathBlendAlpha));
		if (HeadPivot) HeadPivot->SetRelativeRotation(FRotator(-15.0f * DeathBlendAlpha, 0.0f, 0.0f));
		return;
	}

	const bool bMoving = (CurrentSpeedCmPerSec >= WalkSpeedThresholdCm);
	const float Freq = (CurrentAnimState == EAethervaleAnimState::Run) ? 12.0f : 7.5f;
	const float Amp = bMoving ? FMath::Lerp(18.0f, 40.0f, FMath::Clamp(SpeedNorm, 0.0f, 1.0f)) : 0.0f;
	const float WaveA = bMoving ? FMath::Sin(TimeSec * Freq) : 0.0f;
	const float WaveB = bMoving ? FMath::Sin(TimeSec * Freq + PI) : 0.0f;
	const float BounceZ = bMoving ? (FMath::Abs(FMath::Cos(TimeSec * Freq)) * 4.0f) : (FMath::Sin(TimeSec * 2.4f) * 1.2f);

	float LungeX = 0.0f;
	float HeadPitch = FMath::Sin(TimeSec * 1.6f) * 3.0f;
	if (ActionTimerSec > 0.0f)
	{
		const float Progress = 1.0f - (ActionTimerSec / FMath::Max(0.01f, ActionDurationSec));
		const float LungeWave = FMath::Sin(Progress * PI);
		LungeX = 22.0f * LungeWave;
		HeadPitch = -22.0f * LungeWave;
	}

	const float HitAlpha = HitReactTimerSec / HitReactDurationSec;
	const float HitBackX = (HitAlpha > 0.0f) ? (-10.0f * FMath::Sin(HitAlpha * PI)) : 0.0f;

	PelvisPivot->SetRelativeLocation(PelvisRestLoc + FVector(LungeX + HitBackX, 0.0f, BounceZ));
	PelvisPivot->SetRelativeRotation(FRotator::ZeroRotator);

	if (FrontLeftLegPivot) FrontLeftLegPivot->SetRelativeRotation(FRotator(WaveA * Amp, 0.0f, 0.0f));
	if (FrontRightLegPivot) FrontRightLegPivot->SetRelativeRotation(FRotator(WaveB * Amp, 0.0f, 0.0f));
	if (BackLeftLegPivot) BackLeftLegPivot->SetRelativeRotation(FRotator(WaveB * Amp, 0.0f, 0.0f));
	if (BackRightLegPivot) BackRightLegPivot->SetRelativeRotation(FRotator(WaveA * Amp, 0.0f, 0.0f));

	if (HeadPivot)
	{
		HeadPivot->SetRelativeRotation(FRotator(HeadPitch, FMath::Sin(TimeSec * 1.1f) * 4.0f, 0.0f));
	}
	if (CapeOrTailPivot)
	{
		const float TailWag = FMath::Sin(TimeSec * (bMoving ? 10.0f : 3.5f)) * (bMoving ? 18.0f : 10.0f);
		CapeOrTailPivot->SetRelativeRotation(FRotator(0.0f, TailWag, 0.0f));
	}
	ApplyBehaviorOverlay();
}

void UAethervaleCharacterRigComponent::ApplyTrainingDummyPose(float TimeSec)
{
	if (!PelvisPivot)
	{
		return;
	}
	PelvisPivot->SetRelativeLocation(PelvisRestLoc);

	if (HitReactTimerSec > 0.0f)
	{
		// Damped spring wobble when struck!
		const float Decay = HitReactTimerSec / HitReactDurationSec;
		const float WobblePitch = -18.0f * Decay * FMath::Sin((1.0f - Decay) * 18.0f);
		const float WobbleRoll = 8.0f * Decay * FMath::Cos((1.0f - Decay) * 14.0f);
		PelvisPivot->SetRelativeRotation(FRotator(WobblePitch, 0.0f, WobbleRoll));
	}
	else
	{
		const float GentleCreak = FMath::Sin(TimeSec * 1.3f) * 0.8f;
		PelvisPivot->SetRelativeRotation(FRotator(GentleCreak, 0.0f, 0.0f));
	}
}

namespace
{
	bool IsPlayerHumanoidArchetype(EAethervaleVisualArchetype Arch)
	{
		return Arch == EAethervaleVisualArchetype::PlayerWarrior
			|| Arch == EAethervaleVisualArchetype::PlayerMage
			|| Arch == EAethervaleVisualArchetype::PlayerCleric;
	}

	void SetGroupVisible(const TArray<TObjectPtr<UStaticMeshComponent>>& Group, bool bVisible)
	{
		for (const TObjectPtr<UStaticMeshComponent>& Part : Group)
		{
			if (Part)
			{
				Part->SetVisibility(bVisible, false);
			}
		}
	}
}

EAethervaleEquipmentVisual UAethervaleCharacterRigComponent::ResolveEquipmentVisual(const FString& ItemId)
{
	if (ItemId.IsEmpty()) { return EAethervaleEquipmentVisual::None; }
	if (ItemId == TEXT("iron_broadsword")) { return EAethervaleEquipmentVisual::IronBroadsword; }
	if (ItemId == TEXT("direwolf_fang_blade")) { return EAethervaleEquipmentVisual::DirewolfFangBlade; }
	if (ItemId == TEXT("apprentice_ash_staff")) { return EAethervaleEquipmentVisual::ApprenticeAshStaff; }
	if (ItemId == TEXT("runed_frost_staff")) { return EAethervaleEquipmentVisual::RunedFrostStaff; }
	if (ItemId == TEXT("sanctified_mace")) { return EAethervaleEquipmentVisual::SanctifiedMace; }
	if (ItemId == TEXT("sunsteel_warhammer")) { return EAethervaleEquipmentVisual::SunsteelWarhammer; }
	if (ItemId == TEXT("boarhide_helm")) { return EAethervaleEquipmentVisual::BoarhideHelm; }
	if (ItemId == TEXT("wolfhide_jerkin")) { return EAethervaleEquipmentVisual::WolfhideJerkin; }
	if (ItemId == TEXT("aether_charm")) { return EAethervaleEquipmentVisual::AetherCharm; }
	return EAethervaleEquipmentVisual::Unknown;
}

EAethervaleEquipmentVisual UAethervaleCharacterRigComponent::GetClassDefaultWeaponVisual(EAethervaleVisualArchetype InArchetype)
{
	switch (InArchetype)
	{
	case EAethervaleVisualArchetype::PlayerMage: return EAethervaleEquipmentVisual::ApprenticeAshStaff;
	case EAethervaleVisualArchetype::PlayerCleric: return EAethervaleEquipmentVisual::SanctifiedMace;
	case EAethervaleVisualArchetype::PlayerWarrior: return EAethervaleEquipmentVisual::IronBroadsword;
	default: return EAethervaleEquipmentVisual::None;
	}
}

UStaticMeshComponent* UAethervaleCharacterRigComponent::AddEquipmentPart(
	const TCHAR* Name,
	USceneComponent* Parent,
	FName SocketName,
	UStaticMesh* Mesh,
	const FVector& RelLoc,
	const FRotator& RelRot,
	const FVector& RelScale,
	const FLinearColor& Color,
	TArray<TObjectPtr<UStaticMeshComponent>>& Group)
{
	UObject* OuterObj = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
	UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(OuterObj, MakeUniqueObjectName(OuterObj, UStaticMeshComponent::StaticClass(), Name));
	if (!Comp)
	{
		return nullptr;
	}
	Comp->SetupAttachment(Parent ? Parent : this, SocketName);
	Comp->SetRelativeLocation(RelLoc);
	Comp->SetRelativeRotation(RelRot);
	Comp->SetRelativeScale3D(RelScale);
	Comp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Comp->SetCastShadow(true);
	Comp->ComponentTags.AddUnique(FName(Name));
	Comp->SetVisibility(false, false);
	if (Mesh)
	{
		Comp->SetStaticMesh(Mesh);
	}
	if (BaseMaterial)
	{
		if (UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(BaseMaterial, this))
		{
			Mid->SetVectorParameterValue(TEXT("Color"), Color);
			Comp->SetMaterial(0, Mid);
			DynamicMaterials.Add(Mid);
			OriginalMaterialColors.Add(Color);
		}
	}
	if (AActor* OwnerActor = GetOwner())
	{
		if (OwnerActor->GetWorld())
		{
			Comp->RegisterComponent();
		}
	}
	BuiltParts.Add(Comp);
	EquipmentComponents.Add(Comp);
	Group.Add(Comp);
	return Comp;
}

void UAethervaleCharacterRigComponent::ClearEquipmentComponents()
{
	SwordParts.Reset();
	StaffParts.Reset();
	MaceParts.Reset();
	HammerParts.Reset();
	HelmParts.Reset();
	JerkinParts.Reset();
	CharmParts.Reset();
	EquipmentComponents.Reset();
	SwordMaterialIndices.Reset();
	StaffMaterialIndices.Reset();
}

void UAethervaleCharacterRigComponent::BuildProceduralEquipmentParts()
{
	if (!IsPlayerHumanoidArchetype(VisualArchetype))
	{
		return;
	}

	const FLinearColor SteelColor(0.66f, 0.70f, 0.75f, 1.0f);
	const FLinearColor GoldColor(0.92f, 0.76f, 0.28f, 1.0f);
	const FLinearColor LeatherColor(0.24f, 0.16f, 0.10f, 1.0f);
	const FLinearColor HideColor(0.42f, 0.28f, 0.16f, 1.0f);
	const FLinearColor HideDark(0.30f, 0.20f, 0.12f, 1.0f);
	const FLinearColor AetherColor(0.30f, 0.85f, 0.95f, 1.0f);
	const FLinearColor SunsteelColor(0.98f, 0.82f, 0.36f, 1.0f);

	// Hide the Milestone 9 class-default weapon and warrior helm parts; equipment parts below
	// replace them so visibility follows the server-confirmed loadout.
	static const FName LegacyGearTags[] = {
		FName(TEXT("SwordHilt")), FName(TEXT("SwordGuard")), FName(TEXT("SwordBlade")),
		FName(TEXT("StaffShaft")), FName(TEXT("StaffCradle")), FName(TEXT("StaffCrystal")),
		FName(TEXT("MaceShaft")), FName(TEXT("MaceHead")), FName(TEXT("MaceFlange")),
		FName(TEXT("HelmDome")), FName(TEXT("HelmVisor")), FName(TEXT("HelmCrest")),
	};
	for (const TObjectPtr<USceneComponent>& Part : BuiltParts)
	{
		if (!Part)
		{
			continue;
		}
		for (const FName& Tag : LegacyGearTags)
		{
			if (Part->ComponentHasTag(Tag))
			{
				Part->SetVisibility(false, false);
				break;
			}
		}
	}

	USceneComponent* Hand = RightShoulderPivot ? RightShoulderPivot.Get() : this;

	// Sword (iron broadsword / direwolf fang blade share geometry, different tint)
	AddEquipmentPart(TEXT("EquipSwordHilt"), Hand, NAME_None, CylinderMesh, FVector(10.0f, 0.0f, -50.0f), FRotator(75.0f, 0.0f, 0.0f), FVector(0.04f, 0.04f, 0.22f), LeatherColor, SwordParts);
	AddEquipmentPart(TEXT("EquipSwordGuard"), Hand, NAME_None, CubeMesh, FVector(20.0f, 0.0f, -47.0f), FRotator(75.0f, 0.0f, 0.0f), FVector(0.05f, 0.24f, 0.05f), GoldColor, SwordParts);
	AddEquipmentPart(TEXT("EquipSwordBlade"), Hand, NAME_None, CubeMesh, FVector(56.0f, 0.0f, -37.0f), FRotator(75.0f, 0.0f, 0.0f), FVector(0.04f, 0.09f, 0.78f), SteelColor, SwordParts);
	SwordMaterialIndices.Add(DynamicMaterials.Num() - 1);

	// Staff (apprentice ash staff / runed frost staff share geometry, different crystal tint)
	const FVector StaffCenter(14.0f, 4.0f, -20.0f);
	const FRotator StaffRot(-10.0f, 0.0f, 0.0f);
	const FVector StaffAxis = StaffRot.RotateVector(FVector::UpVector);
	const FVector StaffTip = StaffCenter + StaffAxis * 78.0f;
	AddEquipmentPart(TEXT("EquipStaffShaft"), Hand, NAME_None, CylinderMesh, StaffCenter, StaffRot, FVector(0.05f, 0.05f, 1.56f), LeatherColor, StaffParts);
	AddEquipmentPart(TEXT("EquipStaffCradle"), Hand, NAME_None, ConeMesh, StaffTip + StaffAxis * 4.0f, FRotator(180.0f + StaffRot.Pitch, 0.0f, 0.0f), FVector(0.14f, 0.14f, 0.14f), GoldColor, StaffParts);
	AddEquipmentPart(TEXT("EquipStaffCrystal"), Hand, NAME_None, SphereMesh, StaffTip + StaffAxis * 14.0f, FRotator::ZeroRotator, FVector(0.18f, 0.18f, 0.22f), FLinearColor(0.32f, 0.90f, 1.0f, 1.0f), StaffParts);
	StaffMaterialIndices.Add(DynamicMaterials.Num() - 1);

	// Sanctified mace
	AddEquipmentPart(TEXT("EquipMaceShaft"), Hand, NAME_None, CylinderMesh, FVector(16.0f, 2.0f, -44.0f), FRotator(70.0f, 0.0f, 0.0f), FVector(0.05f, 0.05f, 0.56f), LeatherColor, MaceParts);
	AddEquipmentPart(TEXT("EquipMaceHead"), Hand, NAME_None, SphereMesh, FVector(44.0f, 2.0f, -34.0f), FRotator::ZeroRotator, FVector(0.18f, 0.18f, 0.20f), GoldColor, MaceParts);
	AddEquipmentPart(TEXT("EquipMaceFlange"), Hand, NAME_None, CubeMesh, FVector(44.0f, 2.0f, -34.0f), FRotator(45.0f, 0.0f, 45.0f), FVector(0.24f, 0.06f, 0.24f), SteelColor, MaceParts);

	// Sunsteel warhammer
	AddEquipmentPart(TEXT("EquipHammerShaft"), Hand, NAME_None, CylinderMesh, FVector(18.0f, 2.0f, -42.0f), FRotator(70.0f, 0.0f, 0.0f), FVector(0.055f, 0.055f, 0.64f), LeatherColor, HammerParts);
	AddEquipmentPart(TEXT("EquipHammerHead"), Hand, NAME_None, CubeMesh, FVector(48.0f, 2.0f, -31.0f), FRotator(70.0f, 0.0f, 0.0f), FVector(0.16f, 0.34f, 0.18f), SunsteelColor, HammerParts);

	// Boarhide helm on HeadPivot
	USceneComponent* Head = HeadPivot ? HeadPivot.Get() : this;
	AddEquipmentPart(TEXT("EquipHelmDome"), Head, NAME_None, SphereMesh, FVector(-1.0f, 0.0f, 19.0f), FRotator::ZeroRotator, FVector(0.29f, 0.27f, 0.22f), HideColor, HelmParts);
	AddEquipmentPart(TEXT("EquipHelmBand"), Head, NAME_None, CylinderMesh, FVector(0.0f, 0.0f, 15.0f), FRotator::ZeroRotator, FVector(0.28f, 0.26f, 0.05f), HideDark, HelmParts);
	AddEquipmentPart(TEXT("EquipHelmTuskL"), Head, NAME_None, ConeMesh, FVector(6.0f, -12.0f, 14.0f), FRotator(0.0f, 0.0f, 150.0f), FVector(0.04f, 0.04f, 0.12f), FLinearColor(0.92f, 0.88f, 0.76f, 1.0f), HelmParts);
	AddEquipmentPart(TEXT("EquipHelmTuskR"), Head, NAME_None, ConeMesh, FVector(6.0f, 12.0f, 14.0f), FRotator(0.0f, 0.0f, -150.0f), FVector(0.04f, 0.04f, 0.12f), FLinearColor(0.92f, 0.88f, 0.76f, 1.0f), HelmParts);

	// Wolfhide jerkin over torso
	USceneComponent* Torso = TorsoPivot ? TorsoPivot.Get() : this;
	AddEquipmentPart(TEXT("EquipJerkin"), Torso, NAME_None, CubeMesh, FVector(0.0f, 0.0f, 25.0f), FRotator::ZeroRotator, FVector(0.40f, 0.58f, 0.54f), HideColor, JerkinParts);
	AddEquipmentPart(TEXT("EquipJerkinTrim"), Torso, NAME_None, CubeMesh, FVector(20.5f, 0.0f, 25.0f), FRotator::ZeroRotator, FVector(0.02f, 0.10f, 0.50f), HideDark, JerkinParts);

	// Aether charm on belt (hip anchor on PelvisPivot)
	USceneComponent* Pelvis = PelvisPivot ? PelvisPivot.Get() : this;
	AddEquipmentPart(TEXT("EquipCharmCord"), Pelvis, NAME_None, CylinderMesh, FVector(4.0f, 17.0f, -4.0f), FRotator::ZeroRotator, FVector(0.015f, 0.015f, 0.10f), LeatherColor, CharmParts);
	AddEquipmentPart(TEXT("EquipCharmGem"), Pelvis, NAME_None, SphereMesh, FVector(4.0f, 17.0f, -12.0f), FRotator::ZeroRotator, FVector(0.07f, 0.07f, 0.09f), AetherColor, CharmParts);
}

void UAethervaleCharacterRigComponent::BuildSkeletalEquipmentParts()
{
	if (!IsPlayerHumanoidArchetype(VisualArchetype) || !OptionalSkeletalMesh)
	{
		return;
	}

	const FLinearColor SteelColor(0.66f, 0.70f, 0.75f, 1.0f);
	const FLinearColor GoldColor(0.92f, 0.76f, 0.28f, 1.0f);
	const FLinearColor LeatherColor(0.24f, 0.16f, 0.10f, 1.0f);
	const FLinearColor HideColor(0.42f, 0.28f, 0.16f, 1.0f);
	const FLinearColor HideDark(0.30f, 0.20f, 0.12f, 1.0f);
	const FLinearColor AetherColor(0.30f, 0.85f, 0.95f, 1.0f);
	const FLinearColor SunsteelColor(0.98f, 0.82f, 0.36f, 1.0f);

	USkeletalMeshComponent* Skel = OptionalSkeletalMesh;
	FName HandSocket = Skel->DoesSocketExist(FName(TEXT("socket_hand_r"))) ? FName(TEXT("socket_hand_r")) : NAME_None;
	if (HandSocket.IsNone() && UsesUniversalCharacter(VisualArchetype) && Skel->GetBoneIndex(FName(TEXT("hand_r"))) != INDEX_NONE)
	{
		// The Universal Base rig has no equipment sockets; attach held gear to the right hand bone.
		HandSocket = FName(TEXT("hand_r"));
	}
	const FName HeadSocket = Skel->DoesSocketExist(FName(TEXT("socket_head"))) ? FName(TEXT("socket_head")) : NAME_None;
	const FName TrinketSocket = Skel->DoesSocketExist(FName(TEXT("socket_trinket"))) ? FName(TEXT("socket_trinket")) : NAME_None;

	// When a socket is missing (partial pack), fall back to a fixed offset on the mesh component.
	const FVector HandBase = HandSocket.IsNone() ? FVector(10.0f, 30.0f, 100.0f) : FVector::ZeroVector;
	const FVector HeadBase = HeadSocket.IsNone() ? FVector(0.0f, 0.0f, 170.0f) : FVector::ZeroVector;
	const FVector TrinketBase = TrinketSocket.IsNone() ? FVector(0.0f, 18.0f, 95.0f) : FVector::ZeroVector;

	// Held gear is built along its local +Z. On the Universal Base hand_r bone, +Z runs down the
	// fingers, so an unrotated weapon hangs straight down past the boots. The bone's -X points out
	// to the character's left, not forward, so aim +Z along the idle-pose direction that is
	// character-forward and keep the guard across the character's left-right axis.
	// Old-rig sockets already orient gear, so they stay unrotated.
	const bool bUniversalHandBone = HandSocket == FName(TEXT("hand_r"));
	const FQuat GripQuat = bUniversalHandBone
		? FRotationMatrix::MakeFromZY(FVector(-0.018f, 0.849f, 0.528f), FVector(-0.985f, 0.076f, -0.155f)).ToQuat()
		: FQuat::Identity;
	const FRotator GripRot = GripQuat.Rotator();
	// hand_r sits at the wrist joint; the knuckles are about 12 cm further along the bone's +Z,
	// which runs down the fingers. Shift held gear halfway down so the grip sits in the palm.
	const FVector PalmOffset = bUniversalHandBone ? FVector(0.0f, 0.0f, 6.0f) : FVector::ZeroVector;
	auto GripLoc = [&GripQuat, &HandBase, &PalmOffset](const FVector& Offset) { return HandBase + PalmOffset + GripQuat.RotateVector(Offset); };

	AddEquipmentPart(TEXT("EquipSwordHilt"), Skel, HandSocket, CylinderMesh, GripLoc(FVector(0.0f, 0.0f, -6.0f)), GripRot, FVector(0.04f, 0.04f, 0.18f), LeatherColor, SwordParts);
	AddEquipmentPart(TEXT("EquipSwordGuard"), Skel, HandSocket, CubeMesh, GripLoc(FVector(0.0f, 0.0f, 4.0f)), GripRot, FVector(0.05f, 0.24f, 0.04f), GoldColor, SwordParts);
	AddEquipmentPart(TEXT("EquipSwordBlade"), Skel, HandSocket, CubeMesh, GripLoc(FVector(0.0f, 0.0f, 44.0f)), GripRot, FVector(0.04f, 0.09f, 0.76f), SteelColor, SwordParts);
	SwordMaterialIndices.Add(DynamicMaterials.Num() - 1);

	AddEquipmentPart(TEXT("EquipStaffShaft"), Skel, HandSocket, CylinderMesh, GripLoc(FVector(0.0f, 0.0f, 30.0f)), GripRot, FVector(0.05f, 0.05f, 1.56f), LeatherColor, StaffParts);
	AddEquipmentPart(TEXT("EquipStaffCrystal"), Skel, HandSocket, SphereMesh, GripLoc(FVector(0.0f, 0.0f, 116.0f)), GripRot, FVector(0.18f, 0.18f, 0.22f), FLinearColor(0.32f, 0.90f, 1.0f, 1.0f), StaffParts);
	StaffMaterialIndices.Add(DynamicMaterials.Num() - 1);

	AddEquipmentPart(TEXT("EquipMaceShaft"), Skel, HandSocket, CylinderMesh, GripLoc(FVector(0.0f, 0.0f, 18.0f)), GripRot, FVector(0.05f, 0.05f, 0.56f), LeatherColor, MaceParts);
	AddEquipmentPart(TEXT("EquipMaceHead"), Skel, HandSocket, SphereMesh, GripLoc(FVector(0.0f, 0.0f, 50.0f)), GripRot, FVector(0.18f, 0.18f, 0.20f), GoldColor, MaceParts);

	AddEquipmentPart(TEXT("EquipHammerShaft"), Skel, HandSocket, CylinderMesh, GripLoc(FVector(0.0f, 0.0f, 20.0f)), GripRot, FVector(0.055f, 0.055f, 0.64f), LeatherColor, HammerParts);
	AddEquipmentPart(TEXT("EquipHammerHead"), Skel, HandSocket, CubeMesh, GripLoc(FVector(0.0f, 0.0f, 56.0f)), GripRot, FVector(0.16f, 0.34f, 0.18f), SunsteelColor, HammerParts);

	AddEquipmentPart(TEXT("EquipHelmDome"), Skel, HeadSocket, SphereMesh, HeadBase + FVector(-1.0f, 0.0f, 6.0f), FRotator::ZeroRotator, FVector(0.29f, 0.27f, 0.22f), HideColor, HelmParts);
	AddEquipmentPart(TEXT("EquipHelmBand"), Skel, HeadSocket, CylinderMesh, HeadBase + FVector(0.0f, 0.0f, 2.0f), FRotator::ZeroRotator, FVector(0.28f, 0.26f, 0.05f), HideDark, HelmParts);

	// Chest armor: leader-pose skeletal piece when a chest asset exists; otherwise a skinned-looking
	// primitive torso shell attached to the body mesh (follows the component transform).
	AddEquipmentPart(TEXT("EquipJerkin"), Skel, NAME_None, CubeMesh, FVector(0.0f, 0.0f, 118.0f), FRotator::ZeroRotator, FVector(0.40f, 0.58f, 0.50f), HideColor, JerkinParts);

	AddEquipmentPart(TEXT("EquipCharmGem"), Skel, TrinketSocket, SphereMesh, TrinketBase + FVector(0.0f, 0.0f, -8.0f), FRotator::ZeroRotator, FVector(0.07f, 0.07f, 0.09f), AetherColor, CharmParts);
}

void UAethervaleCharacterRigComponent::ApplyEquipment(const FAethervaleEquipmentLoadout& Loadout)
{
	if (!IsPlayerHumanoidArchetype(VisualArchetype))
	{
		return;
	}

	FAethervaleEquipmentLoadout Next = bEquipmentKnown ? CurrentEquipment : FAethervaleEquipmentLoadout();

	auto AcceptSlot = [this](const FString& ItemId, const TCHAR* SlotName, bool bWeapon, bool bHead, bool bChest, bool bTrinket, FString& InOutCurrent)
	{
		const EAethervaleEquipmentVisual Visual = ResolveEquipmentVisual(ItemId);
		if (Visual == EAethervaleEquipmentVisual::Unknown)
		{
			UE_LOG(LogTemp, Warning, TEXT("Aethervale equipment: unknown item_id '%s' in slot %s ignored"), *ItemId, SlotName);
			return;
		}
		const bool bSlotMatches = (Visual == EAethervaleEquipmentVisual::None)
			|| (bWeapon && (Visual == EAethervaleEquipmentVisual::IronBroadsword || Visual == EAethervaleEquipmentVisual::DirewolfFangBlade
				|| Visual == EAethervaleEquipmentVisual::ApprenticeAshStaff || Visual == EAethervaleEquipmentVisual::RunedFrostStaff
				|| Visual == EAethervaleEquipmentVisual::SanctifiedMace || Visual == EAethervaleEquipmentVisual::SunsteelWarhammer))
			|| (bHead && Visual == EAethervaleEquipmentVisual::BoarhideHelm)
			|| (bChest && Visual == EAethervaleEquipmentVisual::WolfhideJerkin)
			|| (bTrinket && Visual == EAethervaleEquipmentVisual::AetherCharm);
		if (!bSlotMatches)
		{
			UE_LOG(LogTemp, Warning, TEXT("Aethervale equipment: item_id '%s' does not belong in slot %s; ignored"), *ItemId, SlotName);
			return;
		}
		InOutCurrent = ItemId;
	};

	AcceptSlot(Loadout.Weapon, TEXT("weapon"), true, false, false, false, Next.Weapon);
	AcceptSlot(Loadout.Head, TEXT("head"), false, true, false, false, Next.Head);
	AcceptSlot(Loadout.Chest, TEXT("chest"), false, false, true, false, Next.Chest);
	AcceptSlot(Loadout.Trinket, TEXT("trinket"), false, false, false, true, Next.Trinket);

	CurrentEquipment = Next;
	bEquipmentKnown = true;
	RefreshEquipmentVisuals();
}

void UAethervaleCharacterRigComponent::ApplyClassDefaultEquipment()
{
	bEquipmentKnown = false;
	CurrentEquipment = FAethervaleEquipmentLoadout();
	RefreshEquipmentVisuals();
}

void UAethervaleCharacterRigComponent::RefreshEquipmentVisuals()
{
	if (!IsPlayerHumanoidArchetype(VisualArchetype) || EquipmentComponents.Num() == 0)
	{
		return;
	}

	EAethervaleEquipmentVisual Weapon = GetClassDefaultWeaponVisual(VisualArchetype);
	bool bHelm = false;
	bool bJerkin = false;
	bool bCharm = false;
	bool bShowLegacyWarriorHelm = (VisualArchetype == EAethervaleVisualArchetype::PlayerWarrior);

	if (bEquipmentKnown)
	{
		Weapon = ResolveEquipmentVisual(CurrentEquipment.Weapon);
		if (Weapon == EAethervaleEquipmentVisual::Unknown)
		{
			Weapon = EAethervaleEquipmentVisual::None;
		}
		bHelm = ResolveEquipmentVisual(CurrentEquipment.Head) == EAethervaleEquipmentVisual::BoarhideHelm;
		bJerkin = ResolveEquipmentVisual(CurrentEquipment.Chest) == EAethervaleEquipmentVisual::WolfhideJerkin;
		bCharm = ResolveEquipmentVisual(CurrentEquipment.Trinket) == EAethervaleEquipmentVisual::AetherCharm;
		// Empty head slot shows nothing in that slot: hide the warrior's class-default helm too.
		bShowLegacyWarriorHelm = false;
	}

	const bool bSword = Weapon == EAethervaleEquipmentVisual::IronBroadsword || Weapon == EAethervaleEquipmentVisual::DirewolfFangBlade;
	const bool bStaff = Weapon == EAethervaleEquipmentVisual::ApprenticeAshStaff || Weapon == EAethervaleEquipmentVisual::RunedFrostStaff;
	SetGroupVisible(SwordParts, bSword);
	SetGroupVisible(StaffParts, bStaff);
	SetGroupVisible(MaceParts, Weapon == EAethervaleEquipmentVisual::SanctifiedMace);
	SetGroupVisible(HammerParts, Weapon == EAethervaleEquipmentVisual::SunsteelWarhammer);
	SetGroupVisible(HelmParts, bHelm);
	SetGroupVisible(JerkinParts, bJerkin);
	SetGroupVisible(CharmParts, bCharm);

	// Variant tints: fang blade gets a pale bone blade; frost staff gets a cool emissive crystal.
	const bool bFang = Weapon == EAethervaleEquipmentVisual::DirewolfFangBlade;
	for (int32 Idx : SwordMaterialIndices)
	{
		if (DynamicMaterials.IsValidIndex(Idx) && DynamicMaterials[Idx])
		{
			const FLinearColor Blade = bFang ? FLinearColor(0.86f, 0.84f, 0.74f, 1.0f) : FLinearColor(0.66f, 0.70f, 0.75f, 1.0f);
			DynamicMaterials[Idx]->SetVectorParameterValue(TEXT("Color"), Blade);
			if (OriginalMaterialColors.IsValidIndex(Idx)) { OriginalMaterialColors[Idx] = Blade; }
		}
	}
	const bool bFrost = Weapon == EAethervaleEquipmentVisual::RunedFrostStaff;
	for (int32 Idx : StaffMaterialIndices)
	{
		if (DynamicMaterials.IsValidIndex(Idx) && DynamicMaterials[Idx])
		{
			const FLinearColor Crystal = bFrost ? FLinearColor(0.55f, 0.80f, 1.0f, 1.0f) : FLinearColor(0.32f, 0.90f, 1.0f, 1.0f);
			DynamicMaterials[Idx]->SetVectorParameterValue(TEXT("Color"), Crystal);
			if (OriginalMaterialColors.IsValidIndex(Idx)) { OriginalMaterialColors[Idx] = Crystal; }
		}
	}

	if (RenderMode == EAethervaleRigRenderMode::Procedural && VisualArchetype == EAethervaleVisualArchetype::PlayerWarrior)
	{
		static const FName HelmTags[] = { FName(TEXT("HelmDome")), FName(TEXT("HelmVisor")), FName(TEXT("HelmCrest")) };
		for (const TObjectPtr<USceneComponent>& Part : BuiltParts)
		{
			if (!Part)
			{
				continue;
			}
			for (const FName& Tag : HelmTags)
			{
				if (Part->ComponentHasTag(Tag))
				{
					Part->SetVisibility(bShowLegacyWarriorHelm, false);
					break;
				}
			}
		}
	}

	VisibleWeapon = Weapon;
	bHeadEquipmentVisible = bHelm;
	bChestEquipmentVisible = bJerkin;
	bTrinketEquipmentVisible = bCharm;
	RefreshDeathTint();
}

// ---------------------------------------------------------------------------------------------
// Phase 12C — Behavior & Life Polish (ADR-0013 §3)
// ---------------------------------------------------------------------------------------------

namespace
{
	constexpr float IdleVariationMinDelaySec = 6.0f;
	constexpr float IdleVariationMaxDelaySec = 12.0f;
	constexpr float FacingMaxYawOffsetDeg = 150.0f;
	constexpr float FacingInterpSpeed = 4.0f;

	float OneShotDurationSec(EAethervaleEmote Emote)
	{
		switch (Emote)
		{
		case EAethervaleEmote::Wave: return 2.0f;
		case EAethervaleEmote::Cheer: return 1.8f;
		case EAethervaleEmote::Bow: return 2.2f;
		default: return 0.0f;
		}
	}

	/** Smooth 0->1->0 envelope over normalized progress. */
	float Envelope(float Alpha)
	{
		return FMath::Sin(FMath::Clamp(Alpha, 0.0f, 1.0f) * PI);
	}

	void AddBehaviorRotation(USceneComponent* Comp, float Pitch, float Yaw, float Roll)
	{
		if (Comp && (Pitch != 0.0f || Yaw != 0.0f || Roll != 0.0f))
		{
			Comp->SetRelativeRotation(Comp->GetRelativeRotation() + FRotator(Pitch, Yaw, Roll));
		}
	}
}

EAethervaleEmote UAethervaleCharacterRigComponent::ParseEmoteCommand(const FString& Text)
{
	const FString Cmd = Text.TrimStartAndEnd().ToLower();
	if (Cmd == TEXT("/wave")) { return EAethervaleEmote::Wave; }
	if (Cmd == TEXT("/cheer")) { return EAethervaleEmote::Cheer; }
	if (Cmd == TEXT("/bow")) { return EAethervaleEmote::Bow; }
	if (Cmd == TEXT("/sit")) { return EAethervaleEmote::Sit; }
	if (Cmd == TEXT("/dance")) { return EAethervaleEmote::Dance; }
	return EAethervaleEmote::None;
}

FString UAethervaleCharacterRigComponent::FormatEmoteLine(const FString& SenderName, EAethervaleEmote Emote)
{
	switch (Emote)
	{
	case EAethervaleEmote::Wave: return FString::Printf(TEXT("%s waves."), *SenderName);
	case EAethervaleEmote::Cheer: return FString::Printf(TEXT("%s cheers!"), *SenderName);
	case EAethervaleEmote::Bow: return FString::Printf(TEXT("%s bows."), *SenderName);
	case EAethervaleEmote::Sit: return FString::Printf(TEXT("%s sits down."), *SenderName);
	case EAethervaleEmote::Dance: return FString::Printf(TEXT("%s bursts into dance."), *SenderName);
	default: return FString();
	}
}

bool UAethervaleCharacterRigComponent::IsPersistentEmote(EAethervaleEmote Emote)
{
	return Emote == EAethervaleEmote::Sit || Emote == EAethervaleEmote::Dance;
}

void UAethervaleCharacterRigComponent::SetBehaviorSeed(int64 EntityId)
{
	const int32 Seed = static_cast<int32>((EntityId ^ (EntityId >> 32)) & 0x7fffffff);
	BehaviorRng.Initialize(Seed);
	bBehaviorSeeded = true;
	IdleElapsedSec = 0.0f;
	AmbientStep = 0;
	NextIdleVariationDelaySec = BehaviorRng.FRandRange(IdleVariationMinDelaySec, IdleVariationMaxDelaySec);
}

EAethervaleIdleVariation UAethervaleCharacterRigComponent::PickIdleVariation()
{
	if (!bBehaviorSeeded)
	{
		SetBehaviorSeed(0);
	}
	const float Roll = BehaviorRng.FRand();
	switch (VisualArchetype)
	{
	case EAethervaleVisualArchetype::NpcTrainingDummy:
		return EAethervaleIdleVariation::None;
	case EAethervaleVisualArchetype::NpcTimberWolf:
	case EAethervaleVisualArchetype::NpcWildBoar:
		if (Roll < 0.4f) { return EAethervaleIdleVariation::Sniff; }
		if (Roll < 0.7f) { return EAethervaleIdleVariation::HeadShake; }
		return EAethervaleIdleVariation::EarFlick;
	case EAethervaleVisualArchetype::NpcQuestGiver:
		// Guard idle: salute / inspect weapon, look-around, weight shift.
		AmbientStep = (AmbientStep + 1) % 3;
		if (AmbientStep == 1) { return EAethervaleIdleVariation::Salute; }
		if (AmbientStep == 2) { return EAethervaleIdleVariation::LookAround; }
		return EAethervaleIdleVariation::WeightShift;
	case EAethervaleVisualArchetype::NpcVendor:
		// Tending-wares loop with occasional look-around.
		AmbientStep = (AmbientStep + 1) % 3;
		if (AmbientStep == 0) { return EAethervaleIdleVariation::LookAround; }
		return EAethervaleIdleVariation::TendWares;
	default:
		if (Roll < 0.4f) { return EAethervaleIdleVariation::WeightShift; }
		if (Roll < 0.75f) { return EAethervaleIdleVariation::LookAround; }
		return EAethervaleIdleVariation::Stretch;
	}
}

void UAethervaleCharacterRigComponent::PlayEmote(EAethervaleEmote Emote)
{
	if (Emote == EAethervaleEmote::None || bIsDead)
	{
		return;
	}
	if (ActionTimerSec > 0.0f)
	{
		return;
	}
	ActiveEmote = Emote;
	EmoteTimeSec = 0.0f;
	PlayingSkeletalClip.Empty();
	ActiveIdleVariation = EAethervaleIdleVariation::None;
	IdleVariationTimerSec = 0.0f;
	IdleElapsedSec = 0.0f;
}

void UAethervaleCharacterRigComponent::CancelEmote()
{
	ActiveEmote = EAethervaleEmote::None;
	EmoteTimeSec = 0.0f;
}

void UAethervaleCharacterRigComponent::TriggerGesture(EAethervaleGesture Gesture)
{
	if (Gesture == EAethervaleGesture::None || bIsDead)
	{
		return;
	}
	ActiveGesture = Gesture;
	GestureDurationSec = (Gesture == EAethervaleGesture::Loot) ? 1.1f : 0.8f;
	GestureTimerSec = GestureDurationSec;
	PlayingSkeletalClip.Reset();
}

void UAethervaleCharacterRigComponent::BeginFaceTarget(const FVector& WorldLocation)
{
	bFacingTarget = true;
	FaceTargetWorld = WorldLocation;
	TriggerGesture(EAethervaleGesture::Nod);
}

void UAethervaleCharacterRigComponent::UpdateFaceTarget(const FVector& WorldLocation)
{
	if (bFacingTarget)
	{
		FaceTargetWorld = WorldLocation;
	}
}

void UAethervaleCharacterRigComponent::EndFaceTarget()
{
	bFacingTarget = false;
}

void UAethervaleCharacterRigComponent::UpdateFacing(float DeltaSeconds)
{
	float DesiredOffset = 0.0f;
	if (bFacingTarget && !bIsDead)
	{
		if (const AActor* OwnerActor = GetOwner())
		{
			const FVector ToTarget = FaceTargetWorld - OwnerActor->GetActorLocation();
			if (ToTarget.SizeSquared2D() > 1.0f)
			{
				const float TargetYaw = FMath::RadiansToDegrees(FMath::Atan2(ToTarget.Y, ToTarget.X));
				DesiredOffset = FMath::FindDeltaAngleDegrees(OwnerActor->GetActorRotation().Yaw, TargetYaw);
				DesiredOffset = FMath::Clamp(DesiredOffset, -FacingMaxYawOffsetDeg, FacingMaxYawOffsetDeg);
			}
		}
	}
	FacingYawOffsetDeg = FMath::FInterpTo(FacingYawOffsetDeg, DesiredOffset, FMath::Max(0.0f, DeltaSeconds), FacingInterpSpeed);
	if (FMath::Abs(FacingYawOffsetDeg) < 0.01f && DesiredOffset == 0.0f)
	{
		FacingYawOffsetDeg = 0.0f;
	}
	const FRotator Current = GetRelativeRotation();
	if (!FMath::IsNearlyEqual(Current.Yaw, FacingYawOffsetDeg, 0.001f))
	{
		SetRelativeRotation(FRotator(Current.Pitch, FacingYawOffsetDeg, Current.Roll));
	}
}

void UAethervaleCharacterRigComponent::UpdateBehavior(float DeltaSeconds)
{
	const float Dt = FMath::Max(0.0f, DeltaSeconds);

	if (bIsDead)
	{
		CancelEmote();
		ActiveGesture = EAethervaleGesture::None;
		GestureTimerSec = 0.0f;
		ActiveIdleVariation = EAethervaleIdleVariation::None;
		IdleVariationTimerSec = 0.0f;
		IdleElapsedSec = 0.0f;
		UpdateFacing(Dt);
		return;
	}

	// Authoritative seated posture (Protocol v0.8) stays active until the server
	// clears it via SetSeated(false) — never cancel on the 1-frame snap velocity onto a bench.
	if (bIsAuthoritativeSeated && !bIsDead && ActiveEmote != EAethervaleEmote::Sit)
	{
		ActiveEmote = EAethervaleEmote::Sit;
		EmoteTimeSec = 0.0f;
		PlayingSkeletalClip.Empty();
	}

	// Persistent emotes cancel on movement; any emote yields to combat actions.
	if (ActiveEmote != EAethervaleEmote::None)
	{
		EmoteTimeSec += Dt;
		const bool bMovingNow = CurrentSpeedCmPerSec >= WalkSpeedThresholdCm;
		const float OneShot = OneShotDurationSec(ActiveEmote);
		const bool bAuthoritativeSitLocked = bIsAuthoritativeSeated && ActiveEmote == EAethervaleEmote::Sit;
		if (!bAuthoritativeSitLocked
			&& (ActionTimerSec > 0.0f
				|| (IsPersistentEmote(ActiveEmote) && bMovingNow)
				|| (OneShot > 0.0f && EmoteTimeSec >= OneShot)))
		{
			CancelEmote();
		}
	}

	if (GestureTimerSec > 0.0f)
	{
		GestureTimerSec = FMath::Max(0.0f, GestureTimerSec - Dt);
		if (GestureTimerSec <= 0.0f)
		{
			ActiveGesture = EAethervaleGesture::None;
		}
	}

	const bool bCanIdle = CurrentAnimState == EAethervaleAnimState::Idle
		&& CurrentSpeedCmPerSec < WalkSpeedThresholdCm
		&& ActiveEmote == EAethervaleEmote::None
		&& ActionTimerSec <= 0.0f
		&& VisualArchetype != EAethervaleVisualArchetype::NpcTrainingDummy;

	if (ActiveIdleVariation != EAethervaleIdleVariation::None)
	{
		IdleVariationTimerSec -= Dt;
		if (IdleVariationTimerSec <= 0.0f || !bCanIdle)
		{
			ActiveIdleVariation = EAethervaleIdleVariation::None;
			IdleVariationTimerSec = 0.0f;
			IdleElapsedSec = 0.0f;
		}
	}
	else if (bCanIdle)
	{
		IdleElapsedSec += Dt;
		if (IdleElapsedSec >= NextIdleVariationDelaySec)
		{
			ActiveIdleVariation = PickIdleVariation();
			IdleVariationDurationSec = (ActiveIdleVariation == EAethervaleIdleVariation::TendWares) ? 3.2f : 2.4f;
			IdleVariationTimerSec = IdleVariationDurationSec;
			IdleElapsedSec = 0.0f;
			if (!bBehaviorSeeded)
			{
				SetBehaviorSeed(0);
			}
			NextIdleVariationDelaySec = BehaviorRng.FRandRange(IdleVariationMinDelaySec, IdleVariationMaxDelaySec);
			if (ActiveIdleVariation != EAethervaleIdleVariation::None)
			{
				++IdleVariationCount;
			}
		}
	}
	else
	{
		IdleElapsedSec = 0.0f;
	}

	UpdateFacing(Dt);
}

void UAethervaleCharacterRigComponent::ApplyBehaviorOverlay()
{
	if (bIsDead || !PelvisPivot)
	{
		return;
	}

	const bool bQuadruped = VisualArchetype == EAethervaleVisualArchetype::NpcTimberWolf
		|| VisualArchetype == EAethervaleVisualArchetype::NpcWildBoar;
	const bool bInAction = ActionTimerSec > 0.0f;

	// Always-on subtle breathing while idle (humanoids and creatures).
	if (!bInAction && CurrentSpeedCmPerSec < WalkSpeedThresholdCm && TorsoPivot)
	{
		const float Breath = FMath::Sin(AnimTimeSec * 1.6f) * 0.6f;
		AddBehaviorRotation(TorsoPivot, Breath, 0.0f, 0.0f);
	}

	// Idle variation / ambient loop.
	if (ActiveIdleVariation != EAethervaleIdleVariation::None && IdleVariationDurationSec > 0.0f)
	{
		const float Alpha = 1.0f - FMath::Clamp(IdleVariationTimerSec / IdleVariationDurationSec, 0.0f, 1.0f);
		const float Env = Envelope(Alpha);
		const float T = IdleVariationDurationSec - IdleVariationTimerSec;
		switch (ActiveIdleVariation)
		{
		case EAethervaleIdleVariation::WeightShift:
			AddBehaviorRotation(PelvisPivot, 0.0f, 0.0f, 6.0f * Env);
			PelvisPivot->AddRelativeLocation(FVector(0.0f, 4.0f * Env, 0.0f));
			break;
		case EAethervaleIdleVariation::LookAround:
			AddBehaviorRotation(HeadPivot, 0.0f, 35.0f * FMath::Sin(Alpha * 2.0f * PI) * Env, 0.0f);
			break;
		case EAethervaleIdleVariation::Stretch:
			AddBehaviorRotation(LeftShoulderPivot, 0.0f, 0.0f, -120.0f * Env);
			AddBehaviorRotation(RightShoulderPivot, 0.0f, 0.0f, 120.0f * Env);
			AddBehaviorRotation(TorsoPivot, -8.0f * Env, 0.0f, 0.0f);
			break;
		case EAethervaleIdleVariation::Sniff:
			AddBehaviorRotation(HeadPivot, 28.0f * Env + 4.0f * FMath::Sin(T * 14.0f) * Env, 0.0f, 0.0f);
			break;
		case EAethervaleIdleVariation::HeadShake:
			AddBehaviorRotation(HeadPivot, 0.0f, 22.0f * FMath::Sin(T * 16.0f) * Env, 0.0f);
			break;
		case EAethervaleIdleVariation::EarFlick:
			AddBehaviorRotation(HeadPivot, 0.0f, 0.0f, 10.0f * FMath::Sin(T * 22.0f) * Env);
			break;
		case EAethervaleIdleVariation::Salute:
			AddBehaviorRotation(RightShoulderPivot, 110.0f * Env, 0.0f, -20.0f * Env);
			break;
		case EAethervaleIdleVariation::TendWares:
			AddBehaviorRotation(TorsoPivot, -18.0f * Env, 12.0f * FMath::Sin(T * 3.0f) * Env, 0.0f);
			AddBehaviorRotation(LeftShoulderPivot, 35.0f * Env, 0.0f, 0.0f);
			AddBehaviorRotation(RightShoulderPivot, 35.0f * Env + 10.0f * FMath::Sin(T * 5.0f) * Env, 0.0f, 0.0f);
			break;
		default:
			break;
		}
	}

	// Emotes (procedural-rig approximations).
	if (ActiveEmote != EAethervaleEmote::None && !bInAction && !bQuadruped)
	{
		const float T = EmoteTimeSec;
		switch (ActiveEmote)
		{
		case EAethervaleEmote::Wave:
		{
			const float Env = Envelope(T / FMath::Max(0.01f, OneShotDurationSec(ActiveEmote)));
			AddBehaviorRotation(RightShoulderPivot, 150.0f * Env, 0.0f, 20.0f * FMath::Sin(T * 12.0f) * Env);
			break;
		}
		case EAethervaleEmote::Cheer:
		{
			const float Env = Envelope(T / FMath::Max(0.01f, OneShotDurationSec(ActiveEmote)));
			AddBehaviorRotation(LeftShoulderPivot, 160.0f * Env, 0.0f, -10.0f * Env);
			AddBehaviorRotation(RightShoulderPivot, 160.0f * Env, 0.0f, 10.0f * Env);
			PelvisPivot->AddRelativeLocation(FVector(0.0f, 0.0f, 6.0f * FMath::Abs(FMath::Sin(T * 8.0f)) * Env));
			break;
		}
		case EAethervaleEmote::Bow:
		{
			const float Env = Envelope(T / FMath::Max(0.01f, OneShotDurationSec(ActiveEmote)));
			// Positive pitch leans the upward torso backward, so a forward bow is negative.
			AddBehaviorRotation(TorsoPivot, -45.0f * Env, 0.0f, 0.0f);
			AddBehaviorRotation(HeadPivot, -15.0f * Env, 0.0f, 0.0f);
			break;
		}
		case EAethervaleEmote::Sit:
		{
			const float Blend = FMath::Clamp(T / 0.5f, 0.0f, 1.0f);
			PelvisPivot->AddRelativeLocation(FVector(-6.0f * Blend, 0.0f, -38.0f * Blend));
			// Legs hang downward, so positive pitch swings them forward. Negative swung them behind the character.
			AddBehaviorRotation(LeftHipPivot, 85.0f * Blend, 0.0f, 0.0f);
			AddBehaviorRotation(RightHipPivot, 85.0f * Blend, 0.0f, 0.0f);
			// Counter the hip swing so the shins hang down instead of sticking straight out.
			AddBehaviorRotation(LeftKneePivot, -85.0f * Blend, 0.0f, 0.0f);
			AddBehaviorRotation(RightKneePivot, -85.0f * Blend, 0.0f, 0.0f);
			AddBehaviorRotation(LeftShoulderPivot, 20.0f * Blend, 0.0f, 0.0f);
			AddBehaviorRotation(RightShoulderPivot, 20.0f * Blend, 0.0f, 0.0f);
			break;
		}
		case EAethervaleEmote::Dance:
		{
			const float Blend = FMath::Clamp(T / 0.3f, 0.0f, 1.0f);
			const float Sway = FMath::Sin(T * 6.0f);
			AddBehaviorRotation(PelvisPivot, 0.0f, 18.0f * Sway * Blend, 6.0f * Sway * Blend);
			AddBehaviorRotation(LeftShoulderPivot, 70.0f * Blend, 0.0f, -30.0f * FMath::Sin(T * 6.0f + PI) * Blend);
			AddBehaviorRotation(RightShoulderPivot, 70.0f * Blend, 0.0f, 30.0f * Sway * Blend);
			PelvisPivot->AddRelativeLocation(FVector(0.0f, 0.0f, 4.0f * FMath::Abs(FMath::Sin(T * 6.0f)) * Blend));
			break;
		}
		default:
			break;
		}
	}

	// Short gestures.
	if (ActiveGesture != EAethervaleGesture::None && GestureDurationSec > 0.0f)
	{
		const float Alpha = 1.0f - FMath::Clamp(GestureTimerSec / GestureDurationSec, 0.0f, 1.0f);
		const float Env = Envelope(Alpha);
		switch (ActiveGesture)
		{
		case EAethervaleGesture::Loot:
			AddBehaviorRotation(TorsoPivot, -40.0f * Env, 0.0f, 0.0f);
			AddBehaviorRotation(RightShoulderPivot, 55.0f * Env, 0.0f, 0.0f);
			PelvisPivot->AddRelativeLocation(FVector(0.0f, 0.0f, -14.0f * Env));
			break;
		case EAethervaleGesture::Interact:
			AddBehaviorRotation(RightShoulderPivot, 45.0f * Env, 0.0f, 0.0f);
			AddBehaviorRotation(HeadPivot, 8.0f * Env, 0.0f, 0.0f);
			break;
		case EAethervaleGesture::Nod:
			AddBehaviorRotation(HeadPivot, 18.0f * FMath::Sin(Alpha * 2.0f * PI) * Env, 0.0f, 0.0f);
			break;
		default:
			break;
		}
	}
}

float UAethervaleCharacterRigComponent::GetProceduralTorsoPitchDeg() const
{
	return TorsoPivot ? TorsoPivot->GetRelativeRotation().Pitch : 0.0f;
}

float UAethervaleCharacterRigComponent::GetProceduralHeadPitchDeg() const
{
	return HeadPivot ? HeadPivot->GetRelativeRotation().Pitch : 0.0f;
}

float UAethervaleCharacterRigComponent::GetProceduralLeftHipPitchDeg() const
{
	return LeftHipPivot ? LeftHipPivot->GetRelativeRotation().Pitch : 0.0f;
}

float UAethervaleCharacterRigComponent::GetProceduralLeftKneePitchDeg() const
{
	return LeftKneePivot ? LeftKneePivot->GetRelativeRotation().Pitch : 0.0f;
}

FVector UAethervaleCharacterRigComponent::GetLeftLowerLegDirection() const
{
	if (!LeftKneePivot)
	{
		return FVector::ZeroVector;
	}
	// Walk relative rotations so this works for unregistered components in headless tests.
	FQuat Rotation = FQuat::Identity;
	for (const USceneComponent* Part = LeftKneePivot; Part && Part != this; Part = Part->GetAttachParent())
	{
		Rotation = Part->GetRelativeRotation().Quaternion() * Rotation;
	}
	return Rotation.RotateVector(FVector(0.0f, 0.0f, -1.0f)).GetSafeNormal();
}

namespace
{
	bool UsesUniversalCharacter(EAethervaleVisualArchetype Arch)
	{
		return Arch == EAethervaleVisualArchetype::PlayerWarrior
			|| Arch == EAethervaleVisualArchetype::PlayerMage
			|| Arch == EAethervaleVisualArchetype::PlayerCleric
			|| Arch == EAethervaleVisualArchetype::NpcQuestGiver
			|| Arch == EAethervaleVisualArchetype::NpcVendor;
	}

	const TCHAR* SkeletalClipPrefix(EAethervaleVisualArchetype InArchetype)
	{
		switch (InArchetype)
		{
		case EAethervaleVisualArchetype::PlayerWarrior: return TEXT("SK_Warrior");
		case EAethervaleVisualArchetype::PlayerMage: return TEXT("SK_Mage");
		case EAethervaleVisualArchetype::PlayerCleric: return TEXT("SK_Cleric");
		case EAethervaleVisualArchetype::NpcQuestGiver: return TEXT("SK_QuestGiver");
		case EAethervaleVisualArchetype::NpcVendor: return TEXT("SK_Vendor");
		case EAethervaleVisualArchetype::NpcTimberWolf: return TEXT("SK_TimberWolf");
		case EAethervaleVisualArchetype::NpcWildBoar: return TEXT("SK_WildBoar");
		default: return nullptr;
		}
	}

	FString MakeSkeletalClipPath(const TCHAR* Prefix, const TCHAR* Clip)
	{
		return FString::Printf(TEXT("/Game/Characters/%s%s.%s%s"), Prefix, Clip, Prefix, Clip);
	}
}

FString UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
	EAethervaleVisualArchetype InArchetype,
	EAethervaleAnimState InState,
	bool bInDead,
	bool bInHitReact,
	EAethervaleGesture InGesture,
	bool& bOutLoop,
	EAethervaleEmote InEmote,
	bool bInTalkingEngaged)
{
	bOutLoop = false;
	const TCHAR* Prefix = SkeletalClipPrefix(InArchetype);
	if (!Prefix)
	{
		return FString();
	}

	if (UsesUniversalCharacter(InArchetype))
	{
		// Universal Animation Library 1 (free Standard, CC0) clips on the shared 65-bone rig.
		const TCHAR* Base = TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/");
		bOutLoop = true;
		if (bInDead || InState == EAethervaleAnimState::Death)
		{
			bOutLoop = false;
			return FString(Base) + TEXT("UAL1_StandardDeath01.UAL1_StandardDeath01");
		}
		if (bInHitReact)
		{
			bOutLoop = false;
			return FString(Base) + TEXT("UAL1_StandardHit_Chest.UAL1_StandardHit_Chest");
		}
		if (InState == EAethervaleAnimState::Attack)
		{
			bOutLoop = false;
			return FString(Base) + TEXT("UAL1_StandardSword_Attack.UAL1_StandardSword_Attack");
		}
		if (InState == EAethervaleAnimState::Cast)
		{
			bOutLoop = false;
			return FString(Base) + TEXT("UAL1_StandardSpell_Simple_Shoot.UAL1_StandardSpell_Simple_Shoot");
		}
		if (InState == EAethervaleAnimState::Run)
		{
			return FString(Base) + TEXT("UAL1_StandardJog_Fwd_Loop.UAL1_StandardJog_Fwd_Loop");
		}
		if (InState == EAethervaleAnimState::Walk)
		{
			return FString(Base) + TEXT("UAL1_StandardWalk_Loop.UAL1_StandardWalk_Loop");
		}
		if (InGesture == EAethervaleGesture::Loot)
		{
			bOutLoop = false;
			return FString(Base) + TEXT("UAL1_StandardPickUp_Table.UAL1_StandardPickUp_Table");
		}
		if (InGesture == EAethervaleGesture::Interact)
		{
			bOutLoop = false;
			return FString(Base) + TEXT("UAL1_StandardInteract.UAL1_StandardInteract");
		}
		switch (InEmote)
		{
		case EAethervaleEmote::Dance:
			bOutLoop = true;
			return FString(Base) + TEXT("UAL1_StandardDance_Loop.UAL1_StandardDance_Loop");
		case EAethervaleEmote::Sit:
			bOutLoop = true;
			return FString(Base) + TEXT("UAL1_StandardSitting_Idle_Loop.UAL1_StandardSitting_Idle_Loop");
		default:
			// /wave, /cheer, and /bow stay on the base idle clip and apply direct Universal Base
			// bone transforms on the leader USkeletalMeshComponent so modular outfit followers
			// stay attached and animate with the arms and torso.
			break;
		}
		// M19.1 item 5: quest givers and vendors stand idle unless engaged with the local player.
		if (bInTalkingEngaged
			&& (InArchetype == EAethervaleVisualArchetype::NpcQuestGiver
				|| InArchetype == EAethervaleVisualArchetype::NpcVendor))
		{
			return FString(Base) + TEXT("UAL1_StandardIdle_Talking_Loop.UAL1_StandardIdle_Talking_Loop");
		}
		return FString(Base) + TEXT("UAL1_StandardIdle_Loop.UAL1_StandardIdle_Loop");
	}

	const bool bWolf = InArchetype == EAethervaleVisualArchetype::NpcTimberWolf;
	const bool bBoar = InArchetype == EAethervaleVisualArchetype::NpcWildBoar;

	if (bInDead || InState == EAethervaleAnimState::Death)
	{
		return MakeSkeletalClipPath(Prefix, TEXT("Death"));
	}
	if (bInHitReact)
	{
		if (bWolf)
		{
			return MakeSkeletalClipPath(Prefix, TEXT("Idle_HitReact_Left"));
		}
		if (!bBoar)
		{
			return MakeSkeletalClipPath(Prefix, TEXT("RecieveHit"));
		}
	}
	if (InGesture == EAethervaleGesture::Loot && !bWolf && !bBoar)
	{
		return MakeSkeletalClipPath(Prefix, TEXT("PickUp"));
	}
	if (InState == EAethervaleAnimState::Attack)
	{
		if (bWolf)
		{
			return MakeSkeletalClipPath(Prefix, TEXT("Attack"));
		}
		if (bBoar)
		{
			bOutLoop = true;
			return MakeSkeletalClipPath(Prefix, TEXT("Idle"));
		}
		if (InArchetype == EAethervaleVisualArchetype::PlayerWarrior)
		{
			return MakeSkeletalClipPath(Prefix, TEXT("Sword_Attack"));
		}
		if (InArchetype == EAethervaleVisualArchetype::NpcQuestGiver)
		{
			return MakeSkeletalClipPath(Prefix, TEXT("Attack"));
		}
		if (InArchetype == EAethervaleVisualArchetype::NpcVendor)
		{
			return MakeSkeletalClipPath(Prefix, TEXT("Punch"));
		}
		return MakeSkeletalClipPath(Prefix, TEXT("Staff_Attack"));
	}
	if (InState == EAethervaleAnimState::Cast)
	{
		if (InArchetype == EAethervaleVisualArchetype::PlayerMage || InArchetype == EAethervaleVisualArchetype::PlayerCleric)
		{
			return MakeSkeletalClipPath(Prefix, TEXT("Spell1"));
		}
	}
	if (InState == EAethervaleAnimState::Run)
	{
		bOutLoop = true;
		return MakeSkeletalClipPath(Prefix, bWolf ? TEXT("Gallop") : TEXT("Run"));
	}
	if (InState == EAethervaleAnimState::Walk)
	{
		bOutLoop = true;
		return MakeSkeletalClipPath(Prefix, TEXT("Walk"));
	}

	bOutLoop = true;
	return MakeSkeletalClipPath(Prefix, TEXT("Idle"));
}

namespace
{
	// Return a transient copy of a Universal Base body mesh with triangles weighted to
	// outfit-covered bones collapsed so the wider base body does not poke through the
	// clothing. Hiding bones via HideBoneByName cascades to child bones (hiding heads and
	// hands), whereas masking only covered-bone triangles leaves heads, necks, hands, and
	// bare forearms intact and keeps LeaderPoseComponent working normally.
	USkeletalMesh* GetMaskedUniversalBodyMesh(USkeletalMesh* SourceMesh, EAethervaleVisualArchetype Archetype)
	{
		if (!SourceMesh)
		{
			return nullptr;
		}
		FSkeletalMeshRenderData* SourceRenderData = SourceMesh->GetResourceForRendering();
		if (!SourceRenderData || SourceRenderData->LODRenderData.Num() == 0)
		{
			return SourceMesh;
		}

		// Male Peasant wears short sleeves, so leave lowerarm_l/r visible; Ranger and
		// Female Peasant have full sleeves.
		const bool bCoverForearms = (Archetype != EAethervaleVisualArchetype::NpcQuestGiver);
		const FName CacheKey(*FString::Printf(
			TEXT("%s_%s"),
			*SourceMesh->GetPathName(),
			bCoverForearms ? TEXT("FullSleeves") : TEXT("ShortSleeves")));

		static TMap<FName, TWeakObjectPtr<USkeletalMesh>> MaskedMeshCache;
		if (const TWeakObjectPtr<USkeletalMesh>* Found = MaskedMeshCache.Find(CacheKey))
		{
			if (USkeletalMesh* Existing = Found->Get())
			{
				return Existing;
			}
		}

		USkeletalMesh* MaskedMesh = DuplicateObject<USkeletalMesh>(SourceMesh, GetTransientPackage());
		if (!MaskedMesh)
		{
			return SourceMesh;
		}
#if WITH_EDITOR
		if (!MaskedMesh->GetResourceForRendering())
		{
			MaskedMesh->Build();
		}
#endif
		FSkeletalMeshRenderData* RenderData = MaskedMesh->GetResourceForRendering();
		if (!RenderData || RenderData->LODRenderData.Num() == 0)
		{
			return SourceMesh;
		}

		TArray<FName> CoveredBoneNames = {
			TEXT("pelvis"), TEXT("spine_01"), TEXT("spine_02"), TEXT("spine_03"),
			TEXT("clavicle_l"), TEXT("clavicle_r"),
			TEXT("upperarm_l"), TEXT("upperarm_r"),
			TEXT("thigh_l"), TEXT("thigh_r"),
			TEXT("calf_l"), TEXT("calf_r"),
			TEXT("foot_l"), TEXT("foot_r"),
			TEXT("ball_l"), TEXT("ball_r"),
			TEXT("ball_leaf_l"), TEXT("ball_leaf_r"),
		};
		if (bCoverForearms)
		{
			CoveredBoneNames.Add(TEXT("lowerarm_l"));
			CoveredBoneNames.Add(TEXT("lowerarm_r"));
		}

		const FReferenceSkeleton& RefSkeleton = MaskedMesh->GetRefSkeleton();
		TSet<int32> CoveredBoneIndices;
		for (const FName& BoneName : CoveredBoneNames)
		{
			const int32 BoneIdx = RefSkeleton.FindBoneIndex(BoneName);
			if (BoneIdx != INDEX_NONE)
			{
				CoveredBoneIndices.Add(BoneIdx);
			}
		}
		if (CoveredBoneIndices.Num() == 0)
		{
			return SourceMesh;
		}

		MaskedMesh->ReleaseResources();
		MaskedMesh->ReleaseResourcesFence.Wait();

		int32 TotalMaskedTriangles = 0;
		for (FSkeletalMeshLODRenderData& LODData : RenderData->LODRenderData)
		{
			if (!LODData.MultiSizeIndexContainer.IsIndexBufferValid()
				|| LODData.SkinWeightVertexBuffer.GetNumVertices() == 0)
			{
				continue;
			}
			TArray<uint32> Indices;
			LODData.MultiSizeIndexContainer.GetIndexBuffer(Indices);
			const FSkinWeightVertexBuffer& SkinWeights = LODData.SkinWeightVertexBuffer;
			const uint32 MaxInfluences = SkinWeights.GetMaxBoneInfluences();
			const uint32 NumVerts = SkinWeights.GetNumVertices();

			int32 LODMasked = 0;
			for (const FSkelMeshRenderSection& Section : LODData.RenderSections)
			{
				for (uint32 Tri = 0; Tri < Section.NumTriangles; ++Tri)
				{
					const uint32 BaseIdx = Section.BaseIndex + Tri * 3;
					if (BaseIdx + 2 >= static_cast<uint32>(Indices.Num()))
					{
						break;
					}
					uint64 CoveredWeight = 0;
					uint64 TotalWeight = 0;
					for (uint32 Corner = 0; Corner < 3; ++Corner)
					{
						const uint32 VertIdx = Indices[BaseIdx + Corner];
						if (VertIdx >= NumVerts)
						{
							continue;
						}
						for (uint32 Inf = 0; Inf < MaxInfluences; ++Inf)
						{
							const uint16 Weight = SkinWeights.GetBoneWeight(VertIdx, Inf);
							if (Weight == 0)
							{
								continue;
							}
							const uint32 LocalBone = SkinWeights.GetBoneIndex(VertIdx, Inf);
							TotalWeight += Weight;
							if (Section.BoneMap.IsValidIndex(LocalBone)
								&& CoveredBoneIndices.Contains(static_cast<int32>(Section.BoneMap[LocalBone])))
							{
								CoveredWeight += Weight;
							}
						}
					}
					if (TotalWeight > 0 && CoveredWeight * 2 >= TotalWeight)
					{
						Indices[BaseIdx] = 0;
						Indices[BaseIdx + 1] = 0;
						Indices[BaseIdx + 2] = 0;
						++LODMasked;
					}
				}
			}
			if (LODMasked > 0)
			{
				LODData.MultiSizeIndexContainer.CopyIndexBuffer(Indices);
				TotalMaskedTriangles += LODMasked;
			}
		}

		MaskedMesh->InitResources();
		UE_LOG(LogTemp, Log, TEXT("AethervaleCharacterRigComponent: Masked %d covered triangles on %s (%s)"),
			TotalMaskedTriangles, *SourceMesh->GetName(), bCoverForearms ? TEXT("FullSleeves") : TEXT("ShortSleeves"));
		MaskedMeshCache.Add(CacheKey, MaskedMesh);
		return MaskedMesh;
	}
}

void UAethervaleCharacterRigComponent::BuildUniversalOutfitParts()
{
	if (!OptionalSkeletalMesh)
	{
		return;
	}

	// Eyes and eyebrows from the base character, plus the Modular Character Outfits Fantasy
	// Male Ranger pieces. Every piece shares the body's 65-bone rig and follows it by leader pose.
	TArray<const TCHAR*> PartPaths;
	if (VisualArchetype == EAethervaleVisualArchetype::NpcVendor)
	{
		PartPaths = {
			TEXT("/Game/QuaterniusTrial/Base/Superhero_Female_FullBody/SkeletalMeshes/Eyes.Eyes"),
			TEXT("/Game/QuaterniusTrial/Base/Superhero_Female_FullBody/SkeletalMeshes/Eyebrows.Eyebrows"),
			TEXT("/Game/QuaterniusTrial/Outfit/Female_Peasant/SkeletalMeshes/Female_Peasant_Arms.Female_Peasant_Arms"),
			TEXT("/Game/QuaterniusTrial/Outfit/Female_Peasant/SkeletalMeshes/Female_Peasant_Body.Female_Peasant_Body"),
			TEXT("/Game/QuaterniusTrial/Outfit/Female_Peasant/SkeletalMeshes/Female_Peasant_Feet.Female_Peasant_Feet"),
			TEXT("/Game/QuaterniusTrial/Outfit/Female_Peasant/SkeletalMeshes/Female_Peasant_Legs.Female_Peasant_Legs"),
		};
	}
	else if (VisualArchetype == EAethervaleVisualArchetype::NpcQuestGiver)
	{
		PartPaths = {
			TEXT("/Game/QuaterniusTrial/Base/Superhero_Male_FullBody/SkeletalMeshes/Eyes.Eyes"),
			TEXT("/Game/QuaterniusTrial/Base/Superhero_Male_FullBody/SkeletalMeshes/Eyebrows.Eyebrows"),
			TEXT("/Game/QuaterniusTrial/Outfit/Male_Peasant/SkeletalMeshes/Male_Peasant_Arms.Male_Peasant_Arms"),
			TEXT("/Game/QuaterniusTrial/Outfit/Male_Peasant/SkeletalMeshes/Male_Peasant_Body.Male_Peasant_Body"),
			TEXT("/Game/QuaterniusTrial/Outfit/Male_Peasant/SkeletalMeshes/Male_Peasant_Feet.Male_Peasant_Feet"),
			TEXT("/Game/QuaterniusTrial/Outfit/Male_Peasant/SkeletalMeshes/Male_Peasant_Legs.Male_Peasant_Legs"),
		};
	}
	else
	{
		PartPaths = {
			TEXT("/Game/QuaterniusTrial/Base/Superhero_Male_FullBody/SkeletalMeshes/Eyes.Eyes"),
			TEXT("/Game/QuaterniusTrial/Base/Superhero_Male_FullBody/SkeletalMeshes/Eyebrows.Eyebrows"),
			TEXT("/Game/QuaterniusTrial/Outfit/Male_Ranger/SkeletalMeshes/Male_Ranger_Acc_Pauldron.Male_Ranger_Acc_Pauldron"),
			TEXT("/Game/QuaterniusTrial/Outfit/Male_Ranger/SkeletalMeshes/Male_Ranger_Arms.Male_Ranger_Arms"),
			TEXT("/Game/QuaterniusTrial/Outfit/Male_Ranger/SkeletalMeshes/Male_Ranger_Arms_Bracer.Male_Ranger_Arms_Bracer"),
			TEXT("/Game/QuaterniusTrial/Outfit/Male_Ranger/SkeletalMeshes/Male_Ranger_Body.Male_Ranger_Body"),
			TEXT("/Game/QuaterniusTrial/Outfit/Male_Ranger/SkeletalMeshes/Male_Ranger_Body_Belts.Male_Ranger_Body_Belts"),
			TEXT("/Game/QuaterniusTrial/Outfit/Male_Ranger/SkeletalMeshes/Male_Ranger_Feet_Boots.Male_Ranger_Feet_Boots"),
			TEXT("/Game/QuaterniusTrial/Outfit/Male_Ranger/SkeletalMeshes/Male_Ranger_Feet_KneePads.Male_Ranger_Feet_KneePads"),
			TEXT("/Game/QuaterniusTrial/Outfit/Male_Ranger/SkeletalMeshes/Male_Ranger_Head_Hood.Male_Ranger_Head_Hood"),
			TEXT("/Game/QuaterniusTrial/Outfit/Male_Ranger/SkeletalMeshes/Male_Ranger_Legs.Male_Ranger_Legs"),
		};
	}
	USkinnedMeshComponent* Leader = OptionalSkeletalMesh.Get();
	UObject* OuterObj = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
	for (const TCHAR* Path : PartPaths)
	{
		USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr, Path, nullptr, LOAD_Quiet | LOAD_NoWarn);
		if (!Mesh)
		{
			continue;
		}
		USkeletalMeshComponent* Part = NewObject<USkeletalMeshComponent>(
			OuterObj,
			MakeUniqueObjectName(OuterObj, USkeletalMeshComponent::StaticClass(), TEXT("UniversalOutfitPart")));
		Part->SetupAttachment(Leader);
		Part->SetSkeletalMesh(Mesh);
		Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Part->SetCastShadow(true);
		if (AActor* OwnerActor = GetOwner(); OwnerActor && OwnerActor->GetWorld())
		{
			Part->RegisterComponent();
		}
		Part->SetRelativeTransform(FTransform::Identity);
		Part->SetLeaderPoseComponent(Leader, /*bForceUpdate=*/true);
		for (int32 SlotIdx = 0; SlotIdx < Part->GetNumMaterials(); ++SlotIdx)
		{
			if (UMaterialInterface* Mat = Part->GetMaterial(SlotIdx))
			{
				Mat->CheckMaterialUsage(MATUSAGE_SkeletalMesh);
			}
		}
		BuiltParts.Add(Part);
	}

	if (USkeletalMesh* BaseBodyMesh = OptionalSkeletalMesh->GetSkeletalMeshAsset())
	{
		if (USkeletalMesh* MaskedMesh = GetMaskedUniversalBodyMesh(BaseBodyMesh, VisualArchetype))
		{
			if (MaskedMesh != BaseBodyMesh)
			{
				OptionalSkeletalMesh->SetSkeletalMesh(MaskedMesh);
				// Re-bind leader pose followers after swapping the leader skeletal mesh asset.
				for (USceneComponent* Built : BuiltParts)
				{
					if (USkeletalMeshComponent* OutfitPart = Cast<USkeletalMeshComponent>(Built))
					{
						if (OutfitPart != OptionalSkeletalMesh)
						{
							OutfitPart->SetLeaderPoseComponent(OptionalSkeletalMesh, /*bForceUpdate=*/true);
						}
					}
				}
			}
		}
	}
}


void UAethervaleCharacterRigComponent::SetupSkeletalPoseOverlay(USkeletalMesh* LoadedMesh)
{
	if (!OptionalSkeletalMesh || !LoadedMesh || SkeletalPoseOverlay)
	{
		return;
	}

	UObject* OuterObj = GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this);
	UPoseableMeshComponent* Poseable = NewObject<UPoseableMeshComponent>(
		OuterObj,
		MakeUniqueObjectName(OuterObj, UPoseableMeshComponent::StaticClass(), TEXT("SkeletalPoseOverlay"))
	);
	if (!Poseable)
	{
		return;
	}

	Poseable->SetupAttachment(this);
	Poseable->SetSkinnedAssetAndUpdate(LoadedMesh);
	Poseable->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Poseable->SetCastShadow(true);
	Poseable->SetRelativeTransform(OptionalSkeletalMesh->GetRelativeTransform());

	if (AActor* OwnerActor = GetOwner(); OwnerActor && OwnerActor->GetWorld())
	{
		Poseable->RegisterComponent();
	}
	if (!Poseable->IsRegistered())
	{
		Poseable->AllocateTransformData();
	}

	const int32 NumMaterials = OptionalSkeletalMesh->GetNumMaterials();
	for (int32 SlotIdx = 0; SlotIdx < NumMaterials; ++SlotIdx)
	{
		UMaterialInterface* SlotMat = OptionalSkeletalMesh->GetMaterial(SlotIdx);
		if (SlotMat)
		{
			SlotMat->CheckMaterialUsage(MATUSAGE_SkeletalMesh);
		}
		Poseable->SetMaterial(SlotIdx, SlotMat);
	}

	TArray<USceneComponent*> Attached;
	OptionalSkeletalMesh->GetChildrenComponents(false, Attached);
	for (USceneComponent* Child : Attached)
	{
		if (!Child || Child == Poseable)
		{
			continue;
		}
		const FName Socket = Child->GetAttachSocketName();
		Child->AttachToComponent(Poseable, FAttachmentTransformRules::KeepRelativeTransform, Socket);
	}

	OptionalSkeletalMesh->SetVisibility(false, false);
	OptionalSkeletalMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	OptionalSkeletalMesh->bEnableUpdateRateOptimizations = false;

	SkeletalPoseOverlay = Poseable;
	BuiltParts.Add(SkeletalPoseOverlay);
}

void UAethervaleCharacterRigComponent::UpdateSkeletalPlayback()
{
	if (!OptionalSkeletalMesh)
	{
		return;
	}

	bool bLoop = true;
	FString ClipPath;
	if (bUsingLocalFabRig && !ActiveFabSlotId.IsEmpty())
	{
		if (const aethervale::FLocalFabBinding* FabBinding = FAethervaleFabAssetRegistry::Get().FindBinding(ActiveFabSlotId))
		{
			const auto PickClip = [](const std::string& Primary, const std::string& Fallback) -> FString
			{
				const std::string& Chosen = !Primary.empty() ? Primary : Fallback;
				return Chosen.empty() ? FString() : UTF8_TO_TCHAR(Chosen.c_str());
			};
			if (bIsDead)
			{
				bLoop = false;
				ClipPath = PickClip(FabBinding->anim_death, FabBinding->anim_idle);
			}
			else if (CurrentAnimState == EAethervaleAnimState::Attack || CurrentAnimState == EAethervaleAnimState::Cast)
			{
				bLoop = false;
				ClipPath = PickClip(FabBinding->anim_attack, FabBinding->anim_idle);
			}
			else if (CurrentAnimState == EAethervaleAnimState::Run)
			{
				bLoop = true;
				ClipPath = PickClip(FabBinding->anim_run, !FabBinding->anim_walk.empty() ? FabBinding->anim_walk : FabBinding->anim_idle);
			}
			else if (CurrentAnimState == EAethervaleAnimState::Walk)
			{
				bLoop = true;
				ClipPath = PickClip(FabBinding->anim_walk, !FabBinding->anim_run.empty() ? FabBinding->anim_run : FabBinding->anim_idle);
			}
			else
			{
				bLoop = true;
				ClipPath = PickClip(FabBinding->anim_idle, FabBinding->anim_walk);
			}
		}
	}
	else
	{
		ClipPath = GetSkeletalClipAssetPath(
			VisualArchetype,
			CurrentAnimState,
			bIsDead,
			HitReactTimerSec > 0.0f,
			ActiveGesture,
			bLoop,
			ActiveEmote,
			bTalkingEngaged);
	}
	if (ClipPath.IsEmpty() || ClipPath == PlayingSkeletalClip)
	{
		return;
	}

	UAnimSequence* Sequence = LoadObject<UAnimSequence>(nullptr, *ClipPath, nullptr, LOAD_Quiet | LOAD_NoWarn);
	if (!Sequence && ActiveEmote == EAethervaleEmote::Sit && UsesUniversalCharacter(VisualArchetype))
	{
		const FString IdleFallback = TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardIdle_Loop.UAL1_StandardIdle_Loop");
		if (IdleFallback != PlayingSkeletalClip)
		{
			Sequence = LoadObject<UAnimSequence>(nullptr, *IdleFallback, nullptr, LOAD_Quiet | LOAD_NoWarn);
			if (Sequence)
			{
				ClipPath = IdleFallback;
				bLoop = true;
			}
		}
	}
	if (!Sequence)
	{
		return;
	}

	OptionalSkeletalMesh->SetAnimationMode(EAnimationMode::AnimationSingleNode);
	OptionalSkeletalMesh->PlayAnimation(Sequence, bLoop);
	PlayingSkeletalClip = ClipPath;
}

bool UAethervaleCharacterRigComponent::ShouldApplyUniversalBoneOverlay() const
{
	if (bUsingLocalFabRig || !UsesUniversalCharacter(VisualArchetype) || !OptionalSkeletalMesh || bIsDead || ActionTimerSec > 0.0f)
	{
		return false;
	}
	const bool bAuthoritativeSit = bIsAuthoritativeSeated && ActiveEmote == EAethervaleEmote::Sit;
	if (!bAuthoritativeSit && CurrentSpeedCmPerSec >= WalkSpeedThresholdCm)
	{
		return false;
	}
	if (ActiveEmote == EAethervaleEmote::Sit && !PlayingSkeletalClip.Contains(TEXT("Sitting")))
	{
		return true;
	}
	return ActiveEmote == EAethervaleEmote::Wave
		|| ActiveEmote == EAethervaleEmote::Cheer
		|| ActiveEmote == EAethervaleEmote::Bow;
}

void UAethervaleCharacterRigComponent::OnUniversalBoneTransformsFinalized()
{
	if (bApplyingUniversalOverlay || !ShouldApplyUniversalBoneOverlay())
	{
		return;
	}
	ApplyUniversalBoneOverlay();
}

void UAethervaleCharacterRigComponent::ApplyUniversalBoneOverlay()
{
	if (bApplyingUniversalOverlay || !OptionalSkeletalMesh)
	{
		return;
	}
	USkeletalMesh* SkelMesh = OptionalSkeletalMesh->GetSkeletalMeshAsset();
	if (!SkelMesh)
	{
		return;
	}
	const TArray<FTransform>& ReadCS = OptionalSkeletalMesh->GetComponentSpaceTransforms();
	const FReferenceSkeleton& RefSkel = SkelMesh->GetRefSkeleton();
	const int32 NumBones = ReadCS.Num();
	if (NumBones <= 0 || NumBones > RefSkel.GetNum())
	{
		return;
	}

	TArray<FTransform>& EditCS = OptionalSkeletalMesh->GetEditableComponentSpaceTransforms();
	EditCS = ReadCS;

	TArray<FTransform> LocalTransforms;
	LocalTransforms.SetNumUninitialized(NumBones);
	for (int32 i = 0; i < NumBones; ++i)
	{
		const int32 ParentIdx = RefSkel.GetParentIndex(i);
		LocalTransforms[i] = (ParentIdx != INDEX_NONE && ParentIdx < i)
			? EditCS[i].GetRelativeTransform(EditCS[ParentIdx])
			: EditCS[i];
	}

	// Derive character-space axes directly from the live Universal Base pose.
	FVector CharacterUp(0.0f, 0.0f, 1.0f);
	FVector CharacterForward(0.0f, 1.0f, 0.0f);
	FVector CharacterRight(-1.0f, 0.0f, 0.0f);
	const int32 PelvisIdx = RefSkel.FindBoneIndex(FName(TEXT("pelvis")));
	const int32 HeadIdx = RefSkel.FindBoneIndex(FName(TEXT("Head")));
	const int32 ArmLIdx = RefSkel.FindBoneIndex(FName(TEXT("upperarm_l")));
	const int32 ArmRIdx = RefSkel.FindBoneIndex(FName(TEXT("upperarm_r")));
	if (PelvisIdx != INDEX_NONE && HeadIdx != INDEX_NONE && ArmLIdx != INDEX_NONE && ArmRIdx != INDEX_NONE
		&& PelvisIdx < NumBones && HeadIdx < NumBones && ArmLIdx < NumBones && ArmRIdx < NumBones)
	{
		const FVector Up = (EditCS[HeadIdx].GetLocation() - EditCS[PelvisIdx].GetLocation()).GetSafeNormal();
		FVector Right = EditCS[ArmRIdx].GetLocation() - EditCS[ArmLIdx].GetLocation();
		Right -= Up * FVector::DotProduct(Right, Up);
		if (!Up.IsNearlyZero() && Right.Normalize())
		{
			const FVector Forward = FVector::CrossProduct(Right, Up).GetSafeNormal();
			if (!Forward.IsNearlyZero())
			{
				CharacterUp = Up;
				CharacterRight = Right;
				CharacterForward = Forward;
			}
		}
	}

	auto AddBoneTranslation = [&](const TCHAR* BoneName, const FVector& DeltaCharSpace)
	{
		const int32 BoneIdx = RefSkel.FindBoneIndex(FName(BoneName));
		if (BoneIdx == INDEX_NONE || BoneIdx >= NumBones || DeltaCharSpace.IsNearlyZero())
		{
			return;
		}
		const FVector DeltaCS = CharacterForward * DeltaCharSpace.X + CharacterRight * DeltaCharSpace.Y + CharacterUp * DeltaCharSpace.Z;
		const int32 ParentIdx = RefSkel.GetParentIndex(BoneIdx);
		const FTransform ParentCS = (ParentIdx != INDEX_NONE && ParentIdx < BoneIdx)
			? EditCS[ParentIdx]
			: FTransform::Identity;
		const FVector LocalDelta = ParentCS.InverseTransformVectorNoScale(DeltaCS);
		LocalTransforms[BoneIdx].AddToTranslation(LocalDelta);
		EditCS[BoneIdx] = (ParentIdx != INDEX_NONE && ParentIdx < BoneIdx)
			? (LocalTransforms[BoneIdx] * EditCS[ParentIdx])
			: LocalTransforms[BoneIdx];
		for (int32 ChildIdx = BoneIdx + 1; ChildIdx < NumBones; ++ChildIdx)
		{
			const int32 ChildParent = RefSkel.GetParentIndex(ChildIdx);
			if (ChildParent >= BoneIdx)
			{
				EditCS[ChildIdx] = LocalTransforms[ChildIdx] * EditCS[ChildParent];
			}
		}
	};

	auto AddBoneRotation = [&](const TCHAR* BoneName, float PitchDeg, float YawDeg, float RollDeg)
	{
		const int32 BoneIdx = RefSkel.FindBoneIndex(FName(BoneName));
		if (BoneIdx == INDEX_NONE || BoneIdx >= NumBones)
		{
			return;
		}
		const FQuat DeltaRot = FRotator(PitchDeg, YawDeg, RollDeg).Quaternion();
		FVector Axis;
		float Angle = 0.0f;
		DeltaRot.ToAxisAndAngle(Axis, Angle);
		const FVector AxisCS = (CharacterForward * Axis.X + CharacterRight * Axis.Y + CharacterUp * Axis.Z).GetSafeNormal();
		if (AxisCS.IsNearlyZero() || FMath::IsNearlyZero(Angle))
		{
			return;
		}
		const FQuat DeltaCS(AxisCS, Angle);
		const int32 ParentIdx = RefSkel.GetParentIndex(BoneIdx);
		const FQuat ParentCS = (ParentIdx != INDEX_NONE && ParentIdx < BoneIdx)
			? EditCS[ParentIdx].GetRotation()
			: FQuat::Identity;
		const FQuat LocalDelta = (ParentCS.Inverse() * DeltaCS * ParentCS).GetNormalized();
		LocalTransforms[BoneIdx].SetRotation((LocalDelta * LocalTransforms[BoneIdx].GetRotation()).GetNormalized());
		EditCS[BoneIdx] = (ParentIdx != INDEX_NONE && ParentIdx < BoneIdx)
			? (LocalTransforms[BoneIdx] * EditCS[ParentIdx])
			: LocalTransforms[BoneIdx];
		for (int32 ChildIdx = BoneIdx + 1; ChildIdx < NumBones; ++ChildIdx)
		{
			const int32 ChildParent = RefSkel.GetParentIndex(ChildIdx);
			if (ChildParent >= BoneIdx)
			{
				EditCS[ChildIdx] = LocalTransforms[ChildIdx] * EditCS[ChildParent];
			}
		}
	};

	const float T = EmoteTimeSec;
	auto OneShotEnv = [T](float Duration)
	{
		const float Alpha = FMath::Clamp(T / FMath::Max(0.01f, Duration), 0.0f, 1.0f);
		return FMath::Sin(Alpha * PI);
	};

	switch (ActiveEmote)
	{
	case EAethervaleEmote::Wave:
	{
		const float Env = OneShotEnv(2.0f);
		AddBoneRotation(TEXT("spine_02"), 4.0f * Env, 6.0f * Env, -5.0f * Env);
		AddBoneRotation(TEXT("Head"), 5.0f * Env, -4.0f * Env, 6.0f * Env);
		AddBoneRotation(TEXT("upperarm_r"), 145.0f * Env, 0.0f, 28.0f * Env);
		AddBoneRotation(TEXT("lowerarm_r"), 25.0f * Env, 0.0f, -35.0f * Env + 24.0f * FMath::Sin(T * 12.0f) * Env);
		break;
	}
	case EAethervaleEmote::Cheer:
	{
		const float Env = OneShotEnv(2.0f);
		const float Pump = FMath::Sin(T * 10.0f) * Env;
		AddBoneRotation(TEXT("spine_01"), 6.0f * Env, 0.0f, 0.0f);
		AddBoneRotation(TEXT("spine_02"), 8.0f * Env, 0.0f, 0.0f);
		AddBoneRotation(TEXT("spine_03"), 6.0f * Env, 0.0f, 0.0f);
		AddBoneRotation(TEXT("Head"), 12.0f * Env, 0.0f, 0.0f);
		AddBoneRotation(TEXT("upperarm_l"), 155.0f * Env, 0.0f, -22.0f * Env + 8.0f * Pump);
		AddBoneRotation(TEXT("upperarm_r"), 155.0f * Env, 0.0f, 22.0f * Env - 8.0f * Pump);
		AddBoneRotation(TEXT("lowerarm_l"), 20.0f * Env + 16.0f * Pump, 0.0f, 12.0f * Env);
		AddBoneRotation(TEXT("lowerarm_r"), 20.0f * Env + 16.0f * Pump, 0.0f, -12.0f * Env);
		break;
	}
	case EAethervaleEmote::Bow:
	{
		const float Env = OneShotEnv(2.2f);
		AddBoneRotation(TEXT("spine_01"), -16.0f * Env, 0.0f, 0.0f);
		AddBoneRotation(TEXT("spine_02"), -18.0f * Env, 0.0f, 0.0f);
		AddBoneRotation(TEXT("spine_03"), -14.0f * Env, 0.0f, 0.0f);
		AddBoneRotation(TEXT("Head"), -15.0f * Env, 0.0f, 0.0f);
		break;
	}
	case EAethervaleEmote::Sit:
	{
		// Skip direct bone sit overlay if an authored sitting AnimSequence is playing.
		if (PlayingSkeletalClip.Contains(TEXT("Sitting")))
		{
			return;
		}
		const float Blend = FMath::Clamp(T / 0.35f, 0.0f, 1.0f);
		AddBoneTranslation(TEXT("pelvis"), FVector(-8.0f * Blend, 0.0f, -38.0f * Blend));
		AddBoneRotation(TEXT("thigh_l"), 85.0f * Blend, 0.0f, 0.0f);
		AddBoneRotation(TEXT("thigh_r"), 85.0f * Blend, 0.0f, 0.0f);
		AddBoneRotation(TEXT("calf_l"), -85.0f * Blend, 0.0f, 0.0f);
		AddBoneRotation(TEXT("calf_r"), -85.0f * Blend, 0.0f, 0.0f);
		AddBoneRotation(TEXT("spine_01"), 6.0f * Blend, 0.0f, 0.0f);
		AddBoneRotation(TEXT("upperarm_l"), 16.0f * Blend, 0.0f, -6.0f * Blend);
		AddBoneRotation(TEXT("upperarm_r"), 16.0f * Blend, 0.0f, 6.0f * Blend);
		break;
	}
	default:
		return;
	}

	bApplyingUniversalOverlay = true;
	if (UAethervaleSkeletalMeshComponent* AetherSkel = Cast<UAethervaleSkeletalMeshComponent>(OptionalSkeletalMesh.Get()))
	{
		AetherSkel->CommitEditableComponentSpaceTransforms();
	}
	else
	{
		OptionalSkeletalMesh->FinalizeBoneTransform();
		OptionalSkeletalMesh->MarkRenderDynamicDataDirty();
		OptionalSkeletalMesh->UpdateChildTransforms();
	}
	bApplyingUniversalOverlay = false;
	for (USceneComponent* Built : BuiltParts)
	{
		if (USkeletalMeshComponent* OutfitPart = Cast<USkeletalMeshComponent>(Built))
		{
			if (OutfitPart != OptionalSkeletalMesh)
			{
				OutfitPart->MarkRenderDynamicDataDirty();
			}
		}
	}
}

void UAethervaleCharacterRigComponent::ApplySkeletalBehaviorOverlay()
{
	if (UsesUniversalCharacter(VisualArchetype))
	{
		if (OptionalSkeletalMesh && ShouldApplyUniversalBoneOverlay())
		{
			// Re-evaluate the base clip into component space; FinalizeBoneTransform triggers
			// OnUniversalBoneTransformsFinalized once on the clean clip pose.
			OptionalSkeletalMesh->RefreshBoneTransforms();
		}
		return;
	}
	if (!OptionalSkeletalMesh || !SkeletalPoseOverlay)
	{
		return;
	}

	OptionalSkeletalMesh->TickAnimation(0.0f, false);
	OptionalSkeletalMesh->RefreshBoneTransforms();
	SkeletalPoseOverlay->CopyPoseFromSkeletalComponent(OptionalSkeletalMesh);
	// CopyPoseFromSkeletalComponent marks transforms dirty without rebuilding component-space transforms.
	// Refresh immediately so bone axis queries and parent transforms reflect the current frame's base pose,
	// not the previous frame's already-offset emote pose.
	SkeletalPoseOverlay->RefreshBoneTransforms();

	if (bIsDead)
	{
		return;
	}

	// Procedural offsets are authored in character space: +X forward, +Y right, +Z up.
	// Quaternius bones have their own rest orientations, so rebuild each offset around the
	// character axes in component space and convert it into the bone's parent space.
	FVector CharacterForward = FVector::ForwardVector;
	FVector CharacterRight = FVector::RightVector;
	FVector CharacterUp = FVector::UpVector;
	bool bHaveCharacterAxes = false;
	{
		const bool bQuad = VisualArchetype == EAethervaleVisualArchetype::NpcTimberWolf
			|| VisualArchetype == EAethervaleVisualArchetype::NpcWildBoar;
		const TCHAR* AxisHips = bQuad ? TEXT("Body") : TEXT("Hips");
		const TCHAR* AxisHead = TEXT("Head");
		const TCHAR* AxisLeft = bQuad ? TEXT("FrontUpperLeg_L") : TEXT("Shoulder_L");
		const TCHAR* AxisRight = bQuad ? TEXT("FrontUpperLeg_R") : TEXT("Shoulder_R");
		if (VisualArchetype == EAethervaleVisualArchetype::NpcWildBoar)
		{
			AxisHips = TEXT("Hips");
			AxisLeft = TEXT("FrontUpLeg_L");
			AxisRight = TEXT("FrontUpLeg_R");
		}
		if (SkeletalPoseOverlay->GetBoneIndex(FName(AxisHips)) != INDEX_NONE
			&& SkeletalPoseOverlay->GetBoneIndex(FName(AxisHead)) != INDEX_NONE
			&& SkeletalPoseOverlay->GetBoneIndex(FName(AxisLeft)) != INDEX_NONE
			&& SkeletalPoseOverlay->GetBoneIndex(FName(AxisRight)) != INDEX_NONE)
		{
			const FVector HipsLoc = SkeletalPoseOverlay->GetBoneLocationByName(AxisHips, EBoneSpaces::ComponentSpace);
			const FVector HeadLoc = SkeletalPoseOverlay->GetBoneLocationByName(AxisHead, EBoneSpaces::ComponentSpace);
			const FVector LeftLoc = SkeletalPoseOverlay->GetBoneLocationByName(AxisLeft, EBoneSpaces::ComponentSpace);
			const FVector RightLoc = SkeletalPoseOverlay->GetBoneLocationByName(AxisRight, EBoneSpaces::ComponentSpace);
			FVector Up = (HeadLoc - HipsLoc).GetSafeNormal();
			FVector Left = LeftLoc - RightLoc;
			Left = (Left - Up * FVector::DotProduct(Left, Up)).GetSafeNormal();
			if (!Up.IsNearlyZero() && !Left.IsNearlyZero())
			{
				// Pole targets sit in front of the knees, and Forward = Up x Left points that way.
				// Right is -Left (== Up x Forward in UE's left-handed coordinate system).
				CharacterUp = Up;
				CharacterForward = FVector::CrossProduct(Up, Left).GetSafeNormal();
				CharacterRight = -Left;
				bHaveCharacterAxes = !CharacterForward.IsNearlyZero() && !CharacterRight.IsNearlyZero();
			}
		}
	}

	const USkinnedAsset* SkinnedAsset = SkeletalPoseOverlay->GetSkinnedAsset();
	const FReferenceSkeleton* RefSkel = SkinnedAsset ? &SkinnedAsset->GetRefSkeleton() : nullptr;

	auto GetParentComponentTransform = [this, RefSkel](int32 Index) -> FTransform
	{
		if (RefSkel && Index != INDEX_NONE)
		{
			const int32 ParentIdx = RefSkel->GetParentIndex(Index);
			if (ParentIdx != INDEX_NONE)
			{
				const TArray<FTransform>& CSTransforms = SkeletalPoseOverlay->GetComponentSpaceTransforms();
				if (CSTransforms.IsValidIndex(ParentIdx))
				{
					return CSTransforms[ParentIdx];
				}
			}
		}
		return FTransform::Identity;
	};

	auto AddBoneRotation = [this, &GetParentComponentTransform, CharacterForward, CharacterRight, CharacterUp, bHaveCharacterAxes](const TCHAR* Bone, float Pitch, float Yaw, float Roll)
	{
		if (Pitch == 0.0f && Yaw == 0.0f && Roll == 0.0f)
		{
			return;
		}
		const int32 Index = SkeletalPoseOverlay->GetBoneIndex(FName(Bone));
		if (Index == INDEX_NONE || !SkeletalPoseOverlay->BoneSpaceTransforms.IsValidIndex(Index))
		{
			return;
		}
		FTransform& BoneTransform = SkeletalPoseOverlay->BoneSpaceTransforms[Index];
		FQuat Delta = FRotator(Pitch, Yaw, Roll).Quaternion();
		if (bHaveCharacterAxes)
		{
			FVector Axis;
			float Angle = 0.0f;
			Delta.ToAxisAndAngle(Axis, Angle);
			const FVector AxisCS = (CharacterForward * Axis.X + CharacterRight * Axis.Y + CharacterUp * Axis.Z).GetSafeNormal();
			if (!AxisCS.IsNearlyZero() && !FMath::IsNearlyZero(Angle))
			{
				const FQuat DeltaCS(AxisCS, Angle);
				const FQuat ParentCS = GetParentComponentTransform(Index).GetRotation();
				Delta = (ParentCS.Inverse() * DeltaCS * ParentCS).GetNormalized();
			}
		}
		BoneTransform.SetRotation((Delta * BoneTransform.GetRotation()).GetNormalized());
		SkeletalPoseOverlay->RefreshBoneTransforms();
	};

	auto AddBoneLocation = [this, &GetParentComponentTransform, CharacterForward, CharacterRight, CharacterUp, bHaveCharacterAxes](const TCHAR* Bone, const FVector& Delta)
	{
		const int32 Index = SkeletalPoseOverlay->GetBoneIndex(FName(Bone));
		if (Index == INDEX_NONE || !SkeletalPoseOverlay->BoneSpaceTransforms.IsValidIndex(Index))
		{
			return;
		}
		FTransform& BoneTransform = SkeletalPoseOverlay->BoneSpaceTransforms[Index];
		FVector LocalDelta = Delta;
		if (bHaveCharacterAxes)
		{
			const FVector DeltaCS = CharacterForward * Delta.X + CharacterRight * Delta.Y + CharacterUp * Delta.Z;
			const FTransform ParentCS = GetParentComponentTransform(Index);
			LocalDelta = ParentCS.InverseTransformVector(DeltaCS);
		}
		BoneTransform.AddToTranslation(LocalDelta);
		SkeletalPoseOverlay->RefreshBoneTransforms();
	};

	const bool bQuadruped = VisualArchetype == EAethervaleVisualArchetype::NpcTimberWolf
		|| VisualArchetype == EAethervaleVisualArchetype::NpcWildBoar;
	const bool bInAction = ActionTimerSec > 0.0f;
	const TCHAR* Hips = bQuadruped ? TEXT("Body") : TEXT("Hips");
	const TCHAR* Torso = TEXT("Torso");
	const TCHAR* Head = TEXT("Head");
	const TCHAR* LeftArm = bQuadruped ? TEXT("FrontUpperLeg_L") : TEXT("UpperArm_L");
	const TCHAR* RightArm = bQuadruped ? TEXT("FrontUpperLeg_R") : TEXT("UpperArm_R");
	const TCHAR* LeftLeg = bQuadruped ? TEXT("BackUpperLeg_L") : TEXT("UpperLeg_L");
	const TCHAR* RightLeg = bQuadruped ? TEXT("BackUpperLeg_R") : TEXT("UpperLeg_R");
	const TCHAR* LeftKnee = bQuadruped ? TEXT("BackLowerLeg_L") : TEXT("LowerLeg_L");
	const TCHAR* RightKnee = bQuadruped ? TEXT("BackLowerLeg_R") : TEXT("LowerLeg_R");
	if (VisualArchetype == EAethervaleVisualArchetype::NpcWildBoar)
	{
		Hips = TEXT("Hips");
		LeftArm = TEXT("FrontUpLeg_L");
		RightArm = TEXT("FrontUpLeg_R");
		LeftLeg = TEXT("BackUpLeg_L");
		RightLeg = TEXT("BackUpLeg_R");
		LeftKnee = TEXT("BackLowLeg_L");
		RightKnee = TEXT("BackLowLeg_R");
	}

	if (!bInAction && CurrentSpeedCmPerSec < WalkSpeedThresholdCm)
	{
		const float Breath = FMath::Sin(AnimTimeSec * 1.6f) * 0.6f;
		AddBoneRotation(Torso, Breath, 0.0f, 0.0f);
	}

	if (ActiveIdleVariation != EAethervaleIdleVariation::None && IdleVariationDurationSec > 0.0f)
	{
		const float Alpha = 1.0f - FMath::Clamp(IdleVariationTimerSec / IdleVariationDurationSec, 0.0f, 1.0f);
		const float Env = FMath::Sin(FMath::Clamp(Alpha, 0.0f, 1.0f) * PI);
		const float T = IdleVariationDurationSec - IdleVariationTimerSec;
		switch (ActiveIdleVariation)
		{
		case EAethervaleIdleVariation::WeightShift:
			AddBoneRotation(Hips, 0.0f, 0.0f, 6.0f * Env);
			AddBoneLocation(Hips, FVector(0.0f, 4.0f * Env, 0.0f));
			break;
		case EAethervaleIdleVariation::LookAround:
			AddBoneRotation(Head, 0.0f, 35.0f * FMath::Sin(Alpha * 2.0f * PI) * Env, 0.0f);
			break;
		case EAethervaleIdleVariation::Stretch:
			AddBoneRotation(LeftArm, 0.0f, 0.0f, -120.0f * Env);
			AddBoneRotation(RightArm, 0.0f, 0.0f, 120.0f * Env);
			AddBoneRotation(Torso, -8.0f * Env, 0.0f, 0.0f);
			break;
		case EAethervaleIdleVariation::Sniff:
			AddBoneRotation(Head, 28.0f * Env + 4.0f * FMath::Sin(T * 14.0f) * Env, 0.0f, 0.0f);
			break;
		case EAethervaleIdleVariation::HeadShake:
			AddBoneRotation(Head, 0.0f, 22.0f * FMath::Sin(T * 16.0f) * Env, 0.0f);
			break;
		case EAethervaleIdleVariation::EarFlick:
			AddBoneRotation(Head, 0.0f, 0.0f, 10.0f * FMath::Sin(T * 22.0f) * Env);
			break;
		case EAethervaleIdleVariation::Salute:
			AddBoneRotation(RightArm, 110.0f * Env, 0.0f, -20.0f * Env);
			break;
		case EAethervaleIdleVariation::TendWares:
			AddBoneRotation(Torso, -18.0f * Env, 12.0f * FMath::Sin(T * 3.0f) * Env, 0.0f);
			AddBoneRotation(LeftArm, 35.0f * Env, 0.0f, 0.0f);
			AddBoneRotation(RightArm, 35.0f * Env + 10.0f * FMath::Sin(T * 5.0f) * Env, 0.0f, 0.0f);
			break;
		default:
			break;
		}
	}

	if (ActiveEmote != EAethervaleEmote::None && !bInAction && !bQuadruped)
	{
		const float T = EmoteTimeSec;
		auto OneShotEnv = [T](float Duration)
		{
			const float Alpha = FMath::Clamp(T / FMath::Max(0.01f, Duration), 0.0f, 1.0f);
			return FMath::Sin(Alpha * PI);
		};
		switch (ActiveEmote)
		{
		case EAethervaleEmote::Wave:
		{
			const float Env = OneShotEnv(2.0f);
			AddBoneRotation(RightArm, 150.0f * Env, 0.0f, 20.0f * FMath::Sin(T * 12.0f) * Env);
			break;
		}
		case EAethervaleEmote::Cheer:
		{
			const float Env = OneShotEnv(2.0f);
			AddBoneRotation(LeftArm, 160.0f * Env, 0.0f, -10.0f * Env);
			AddBoneRotation(RightArm, 160.0f * Env, 0.0f, 10.0f * Env);
			AddBoneLocation(Hips, FVector(0.0f, 0.0f, 6.0f * FMath::Abs(FMath::Sin(T * 8.0f)) * Env));
			break;
		}
		case EAethervaleEmote::Bow:
		{
			const float Env = OneShotEnv(2.2f);
			AddBoneRotation(Torso, -45.0f * Env, 0.0f, 0.0f);
			AddBoneRotation(Head, -15.0f * Env, 0.0f, 0.0f);
			break;
		}
		case EAethervaleEmote::Sit:
		{
			const float Blend = FMath::Clamp(T / 0.5f, 0.0f, 1.0f);
			AddBoneLocation(Hips, FVector(-6.0f * Blend, 0.0f, -38.0f * Blend));
			AddBoneRotation(LeftLeg, 85.0f * Blend, 0.0f, 0.0f);
			AddBoneRotation(RightLeg, 85.0f * Blend, 0.0f, 0.0f);
			AddBoneRotation(LeftKnee, -85.0f * Blend, 0.0f, 0.0f);
			AddBoneRotation(RightKnee, -85.0f * Blend, 0.0f, 0.0f);
			AddBoneRotation(LeftArm, 20.0f * Blend, 0.0f, 0.0f);
			AddBoneRotation(RightArm, 20.0f * Blend, 0.0f, 0.0f);
			break;
		}
		case EAethervaleEmote::Dance:
		{
			const float Blend = FMath::Clamp(T / 0.3f, 0.0f, 1.0f);
			const float Sway = FMath::Sin(T * 6.0f);
			AddBoneRotation(Hips, 0.0f, 18.0f * Sway * Blend, 6.0f * Sway * Blend);
			AddBoneRotation(LeftArm, 70.0f * Blend, 0.0f, -30.0f * FMath::Sin(T * 6.0f + PI) * Blend);
			AddBoneRotation(RightArm, 70.0f * Blend, 0.0f, 30.0f * Sway * Blend);
			AddBoneLocation(Hips, FVector(0.0f, 0.0f, 4.0f * FMath::Abs(FMath::Sin(T * 6.0f)) * Blend));
			break;
		}
		default:
			break;
		}
	}

	if (ActiveGesture != EAethervaleGesture::None && GestureDurationSec > 0.0f && ActiveGesture != EAethervaleGesture::Loot)
	{
		const float Alpha = 1.0f - FMath::Clamp(GestureTimerSec / GestureDurationSec, 0.0f, 1.0f);
		const float Env = FMath::Sin(FMath::Clamp(Alpha, 0.0f, 1.0f) * PI);
		switch (ActiveGesture)
		{
		case EAethervaleGesture::Interact:
			AddBoneRotation(RightArm, 45.0f * Env, 0.0f, 0.0f);
			AddBoneRotation(Head, 8.0f * Env, 0.0f, 0.0f);
			break;
		case EAethervaleGesture::Nod:
			AddBoneRotation(Head, 18.0f * FMath::Sin(Alpha * 2.0f * PI) * Env, 0.0f, 0.0f);
			break;
		default:
			break;
		}
	}

	SkeletalPoseOverlay->MarkRefreshTransformDirty();
	SkeletalPoseOverlay->RefreshBoneTransforms();
}

namespace AethervaleRigShadowDetail
{
	bool IsBlobShadow(const USceneComponent* Comp)
	{
		if (!Comp)
		{
			return false;
		}
		const FString Name = Comp->GetName();
		if (Name.Contains(TEXT("BlobShadow")) || Name.Contains(TEXT("ShadowBlob")) || Name.Contains(TEXT("Blob")))
		{
			return true;
		}
		for (const FName& Tag : Comp->ComponentTags)
		{
			if (Tag.ToString().Contains(TEXT("BlobShadow")))
			{
				return true;
			}
		}
		return Comp->IsA<UDecalComponent>() && Name.Contains(TEXT("Shadow"));
	}
}

int32 UAethervaleCharacterRigComponent::CountBlobShadows() const
{
	int32 Count = 0;
	TArray<USceneComponent*> Children;
	GetChildrenComponents(true, Children);
	for (const USceneComponent* Child : Children)
	{
		Count += AethervaleRigShadowDetail::IsBlobShadow(Child) ? 1 : 0;
	}
	return Count;
}

bool UAethervaleCharacterRigComponent::IsBlobShadowCenteredOrAbsent() const
{
	TArray<USceneComponent*> Children;
	GetChildrenComponents(true, Children);
	const FVector CapsuleXY = GetOwner() ? GetOwner()->GetActorLocation() : GetComponentLocation();
	for (const USceneComponent* Child : Children)
	{
		if (AethervaleRigShadowDetail::IsBlobShadow(Child))
		{
			const FVector Loc = Child->GetComponentLocation();
			if (FMath::Abs(Loc.X - CapsuleXY.X) > 1.0 || FMath::Abs(Loc.Y - CapsuleXY.Y) > 1.0)
			{
				return false;
			}
		}
	}
	return true;
}

void UAethervaleCharacterRigComponent::EnforceCharacterShadow()
{
	TArray<USceneComponent*> Children;
	GetChildrenComponents(true, Children);
	const bool bHasBlob = CountBlobShadows() > 0;
	for (USceneComponent* Child : Children)
	{
		UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Child);
		if (!Prim)
		{
			continue;
		}
		if (AethervaleRigShadowDetail::IsBlobShadow(Prim))
		{
			// Keep a blob only as the fallback when nothing casts a dynamic shadow; center it on the capsule.
			const FVector Capsule = GetOwner() ? GetOwner()->GetActorLocation() : GetComponentLocation();
			FVector Loc = Prim->GetComponentLocation();
			Loc.X = Capsule.X;
			Loc.Y = Capsule.Y;
			Prim->SetWorldLocation(Loc);
			// Dynamic shadows are on, so the blob would be a second, offset shadow: hide it.
			Prim->SetVisibility(false, false);
			Prim->SetHiddenInGame(true);
			continue;
		}
		const bool bVisible = Prim->IsVisible() && !Prim->bHiddenInGame;
		Prim->SetCastShadow(bVisible);
		Prim->bCastDynamicShadow = bVisible;
		Prim->bCastHiddenShadow = false;
	}
	(void)bHasBlob;
	if (OptionalSkeletalMesh && SkeletalPoseOverlay)
	{
		// The pose overlay draws the body; the hidden source mesh must not add a second shadow.
		OptionalSkeletalMesh->SetCastShadow(false);
		OptionalSkeletalMesh->bCastHiddenShadow = false;
	}
}
