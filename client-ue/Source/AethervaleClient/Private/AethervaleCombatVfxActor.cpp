#include "AethervaleCombatVfxActor.h"

#include "Components/PointLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "AethervaleScreenLabelComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

namespace
{
	void ApplyTintToMesh(UStaticMeshComponent* MeshComp, UObject* Outer, const FLinearColor& Color)
	{
		if (!MeshComp)
		{
			return;
		}
		if (UMaterialInterface* BaseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
		{
			if (UMaterialInstanceDynamic* DynMat = UMaterialInstanceDynamic::Create(BaseMat, Outer))
			{
				DynMat->SetVectorParameterValue(TEXT("Color"), Color);
				MeshComp->SetMaterial(0, DynMat);
			}
		}
	}
}

// ============================================================================
// AAethervaleCombatVfxActor
// ============================================================================

AAethervaleCombatVfxActor::AAethervaleCombatVfxActor()
{
	PrimaryActorTick.bCanEverTick = true;

	VfxRoot = CreateDefaultSubobject<USceneComponent>(TEXT("VfxRoot"));
	SetRootComponent(VfxRoot);

	PrimaryMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("PrimaryMesh"));
	PrimaryMesh->SetupAttachment(VfxRoot);
	PrimaryMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	PrimaryMesh->SetCastShadow(false);

	SecondaryMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("SecondaryMesh"));
	SecondaryMesh->SetupAttachment(VfxRoot);
	SecondaryMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SecondaryMesh->SetCastShadow(false);

	VfxLight = CreateDefaultSubobject<UPointLightComponent>(TEXT("VfxLight"));
	VfxLight->SetupAttachment(VfxRoot);
	VfxLight->SetCastShadows(false);
	VfxLight->SetAttenuationRadius(450.0f);
	VfxLight->SetIntensity(2400.0f);
}

EAethervaleVfxStyle AAethervaleCombatVfxActor::ResolveVfxStyle(
	const FString& AbilityId,
	const FString& EventKind,
	FLinearColor& OutColor)
{
	const FString Id = AbilityId.ToLower();
	const FString Kind = EventKind.ToLower();

	// Ranged spell projectiles
	if (Id.Contains(TEXT("fireball")))
	{
		OutColor = FLinearColor(1.0f, 0.38f, 0.06f, 1.0f);
		return EAethervaleVfxStyle::Projectile;
	}
	if (Id.Contains(TEXT("arcane_barrage")) || Id.Contains(TEXT("arcane_bolt")))
	{
		OutColor = FLinearColor(0.58f, 0.25f, 1.0f, 1.0f);
		return EAethervaleVfxStyle::Projectile;
	}
	if (Id.Contains(TEXT("smite")) || Id.Contains(TEXT("holy_bolt")))
	{
		OutColor = FLinearColor(1.0f, 0.88f, 0.32f, 1.0f);
		return EAethervaleVfxStyle::Projectile;
	}

	// AoE ground rings
	if (Id.Contains(TEXT("frost_nova")) || Id.Contains(TEXT("frost")))
	{
		OutColor = FLinearColor(0.28f, 0.82f, 1.0f, 1.0f);
		return EAethervaleVfxStyle::AoERing;
	}
	if (Id.Contains(TEXT("whirlwind")))
	{
		OutColor = FLinearColor(0.95f, 0.72f, 0.30f, 1.0f);
		return EAethervaleVfxStyle::AoERing;
	}

	// Heals, shields, and buff auras
	if (Kind == TEXT("heal") || Kind == TEXT("hot_tick") || Id.Contains(TEXT("heal")) || Id.Contains(TEXT("renew")))
	{
		OutColor = FLinearColor(0.18f, 0.92f, 0.42f, 1.0f);
		return EAethervaleVfxStyle::HealAura;
	}
	if (Id.Contains(TEXT("arcane_barrier")) || Id.Contains(TEXT("barrier")))
	{
		OutColor = FLinearColor(0.35f, 0.65f, 1.0f, 1.0f);
		return EAethervaleVfxStyle::HealAura;
	}
	if (Kind == TEXT("buff") || Id.Contains(TEXT("battle_shout")) || Id.Contains(TEXT("shout")))
	{
		OutColor = FLinearColor(1.0f, 0.68f, 0.16f, 1.0f);
		return EAethervaleVfxStyle::HealAura;
	}

	// DoT tick pulse
	if (Kind == TEXT("dot_tick"))
	{
		OutColor = FLinearColor(0.75f, 0.20f, 0.88f, 1.0f);
		return EAethervaleVfxStyle::MeleeImpact;
	}

	// Melee impacts (Heroic Strike, Shield Slam, NPC attacks)
	if (Id.Contains(TEXT("shield_slam")))
	{
		OutColor = FLinearColor(0.92f, 0.82f, 0.40f, 1.0f);
	}
	else if (Id.Contains(TEXT("heroic_strike")))
	{
		OutColor = FLinearColor(1.0f, 0.56f, 0.18f, 1.0f);
	}
	else
	{
		OutColor = FLinearColor(0.96f, 0.26f, 0.20f, 1.0f);
	}
	return EAethervaleVfxStyle::MeleeImpact;
}

void AAethervaleCombatVfxActor::InitializeEffect(
	const FString& AbilityId,
	const FString& EventKind,
	const FVector& InStartLocation,
	const FVector& InTargetLocation)
{
	VfxStyle = ResolveVfxStyle(AbilityId, EventKind, VfxColor);
	StartLocation = InStartLocation + FVector(0.0, 0.0, 30.0);
	TargetLocation = InTargetLocation + FVector(0.0, 0.0, 30.0);
	ElapsedSeconds = 0.0f;
	bInitialized = true;

	UStaticMesh* SphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	UStaticMesh* CylinderMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	UStaticMesh* CubeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));

	const FLinearColor AccentColor(
		FMath::Min(1.0f, VfxColor.R + 0.25f),
		FMath::Min(1.0f, VfxColor.G + 0.25f),
		FMath::Min(1.0f, VfxColor.B + 0.25f),
		1.0f);

	switch (VfxStyle)
	{
		case EAethervaleVfxStyle::Projectile:
			LifetimeSeconds = 0.52f;
			SetActorLocation(StartLocation);
			if (PrimaryMesh)
			{
				PrimaryMesh->SetStaticMesh(SphereMesh);
				PrimaryMesh->SetRelativeScale3D(FVector(0.36f, 0.36f, 0.36f));
				ApplyTintToMesh(PrimaryMesh, this, VfxColor);
			}
			if (SecondaryMesh)
			{
				SecondaryMesh->SetStaticMesh(SphereMesh);
				SecondaryMesh->SetRelativeScale3D(FVector(0.18f, 0.18f, 0.18f));
				ApplyTintToMesh(SecondaryMesh, this, AccentColor);
			}
			break;

		case EAethervaleVfxStyle::AoERing:
			LifetimeSeconds = 0.65f;
			SetActorLocation(InStartLocation + FVector(0.0, 0.0, -72.0));
			if (PrimaryMesh)
			{
				PrimaryMesh->SetStaticMesh(CylinderMesh);
				PrimaryMesh->SetRelativeScale3D(FVector(0.8f, 0.8f, 0.08f));
				ApplyTintToMesh(PrimaryMesh, this, VfxColor);
			}
			if (SecondaryMesh)
			{
				SecondaryMesh->SetStaticMesh(CylinderMesh);
				SecondaryMesh->SetRelativeLocation(FVector(0.0, 0.0, 26.0));
				SecondaryMesh->SetRelativeScale3D(FVector(0.5f, 0.5f, 0.22f));
				ApplyTintToMesh(SecondaryMesh, this, AccentColor);
			}
			break;

		case EAethervaleVfxStyle::HealAura:
			LifetimeSeconds = 0.78f;
			SetActorLocation(InTargetLocation + FVector(0.0, 0.0, -68.0));
			if (PrimaryMesh)
			{
				PrimaryMesh->SetStaticMesh(CylinderMesh);
				PrimaryMesh->SetRelativeScale3D(FVector(1.05f, 1.05f, 0.10f));
				ApplyTintToMesh(PrimaryMesh, this, VfxColor);
			}
			if (SecondaryMesh)
			{
				SecondaryMesh->SetStaticMesh(SphereMesh);
				SecondaryMesh->SetRelativeLocation(FVector(0.0, 0.0, 45.0));
				SecondaryMesh->SetRelativeScale3D(FVector(0.32f, 0.32f, 0.32f));
				ApplyTintToMesh(SecondaryMesh, this, AccentColor);
			}
			break;

		case EAethervaleVfxStyle::MeleeImpact:
		default:
			LifetimeSeconds = 0.38f;
			SetActorLocation(TargetLocation);
			if (PrimaryMesh)
			{
				PrimaryMesh->SetStaticMesh(CubeMesh);
				PrimaryMesh->SetRelativeRotation(FRotator(28.0, 35.0, -24.0));
				PrimaryMesh->SetRelativeScale3D(FVector(0.95f, 0.10f, 0.16f));
				ApplyTintToMesh(PrimaryMesh, this, VfxColor);
			}
			if (SecondaryMesh)
			{
				SecondaryMesh->SetStaticMesh(SphereMesh);
				SecondaryMesh->SetRelativeScale3D(FVector(0.28f, 0.28f, 0.28f));
				ApplyTintToMesh(SecondaryMesh, this, AccentColor);
			}
			break;
	}

	if (VfxLight)
	{
		VfxLight->SetLightColor(VfxColor);
		VfxLight->SetIntensity(2800.0f);
	}
}

void AAethervaleCombatVfxActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!bInitialized)
	{
		return;
	}

	ElapsedSeconds += DeltaSeconds;
	const float T = FMath::Clamp(ElapsedSeconds / FMath::Max(0.05f, LifetimeSeconds), 0.0f, 1.0f);

	switch (VfxStyle)
	{
		case EAethervaleVfxStyle::Projectile:
		{
			// 0.0 -> 0.72: bolt travels from caster to target; 0.72 -> 1.0: impact burst flash
			if (T < 0.72f)
			{
				const float FlightT = T / 0.72f;
				const FVector Pos = FMath::Lerp(StartLocation, TargetLocation, FlightT)
					+ FVector(0.0, 0.0, FMath::Sin(FlightT * PI) * 28.0);
				SetActorLocation(Pos);
				if (PrimaryMesh)
				{
					PrimaryMesh->SetRelativeScale3D(FVector(0.36f, 0.36f, 0.36f));
				}
				if (SecondaryMesh)
				{
					SecondaryMesh->SetRelativeLocation(FVector(0.0, 0.0, 0.0));
					SecondaryMesh->SetRelativeScale3D(FVector(0.22f, 0.22f, 0.22f));
				}
			}
			else
			{
				const float BurstT = (T - 0.72f) / 0.28f;
				SetActorLocation(TargetLocation);
				const float BurstScale = FMath::Lerp(0.45f, 1.45f, BurstT) * (1.0f - BurstT * 0.45f);
				if (PrimaryMesh)
				{
					PrimaryMesh->SetRelativeScale3D(FVector(BurstScale));
				}
				if (SecondaryMesh)
				{
					SecondaryMesh->SetRelativeScale3D(FVector(BurstScale * 0.65f));
				}
			}
			break;
		}

		case EAethervaleVfxStyle::AoERing:
		{
			const float Radius = FMath::Lerp(0.8f, 6.4f, FMath::Sqrt(T));
			const float HeightScale = FMath::Lerp(0.16f, 0.02f, T);
			if (PrimaryMesh)
			{
				PrimaryMesh->SetRelativeScale3D(FVector(Radius, Radius, HeightScale));
			}
			if (SecondaryMesh)
			{
				SecondaryMesh->SetRelativeLocation(FVector(0.0, 0.0, 12.0 + T * 55.0));
				SecondaryMesh->SetRelativeScale3D(FVector(Radius * 0.65f, Radius * 0.65f, HeightScale * 1.4f));
			}
			break;
		}

		case EAethervaleVfxStyle::HealAura:
		{
			const float RiseZ = T * 165.0f;
			const float RingScale = FMath::Lerp(1.15f, 0.45f, T);
			if (PrimaryMesh)
			{
				PrimaryMesh->SetRelativeLocation(FVector(0.0, 0.0, RiseZ));
				PrimaryMesh->SetRelativeScale3D(FVector(RingScale, RingScale, 0.08f));
			}
			if (SecondaryMesh)
			{
				const float OrbitAngle = T * 2.0f * PI * 1.5f;
				SecondaryMesh->SetRelativeLocation(FVector(
					FMath::Cos(OrbitAngle) * 48.0 * (1.0f - T * 0.4f),
					FMath::Sin(OrbitAngle) * 48.0 * (1.0f - T * 0.4f),
					RiseZ + 28.0f));
				SecondaryMesh->SetRelativeScale3D(FVector(0.28f * (1.0f - T * 0.5f)));
			}
			break;
		}

		case EAethervaleVfxStyle::MeleeImpact:
		default:
		{
			const float SlashScale = FMath::Lerp(0.85f, 1.45f, T) * (1.0f - T * 0.55f);
			if (PrimaryMesh)
			{
				PrimaryMesh->SetRelativeRotation(FRotator(28.0 + T * 50.0, 35.0 + T * 90.0, -24.0));
				PrimaryMesh->SetRelativeScale3D(FVector(SlashScale * 1.2f, 0.08f, 0.14f));
			}
			if (SecondaryMesh)
			{
				SecondaryMesh->SetRelativeScale3D(FVector(SlashScale * 0.55f));
			}
			break;
		}
	}

	if (VfxLight)
	{
		VfxLight->SetIntensity(2800.0f * (1.0f - T));
	}

	if (ElapsedSeconds >= LifetimeSeconds && GetWorld())
	{
		Destroy();
	}
}

// ============================================================================
// AAethervaleFloatingCombatTextActor
// ============================================================================

AAethervaleFloatingCombatTextActor::AAethervaleFloatingCombatTextActor()
{
	PrimaryActorTick.bCanEverTick = true;

	TextRoot = CreateDefaultSubobject<USceneComponent>(TEXT("TextRoot"));
	SetRootComponent(TextRoot);

	// Screen-space text: drawn after TSR/TAA so rising damage numbers stay crisp.
	TextComp = CreateDefaultSubobject<UAethervaleScreenLabelComponent>(TEXT("CombatText"));
	TextComp->SetupAttachment(TextRoot);
	TextComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

namespace
{
	int32 CombatFontPx(float BasePx, float SizeFactor)
	{
		const float UiScale = FMath::Clamp(UAethervaleScreenLabelComponent::GetInterfaceUiScale(), 0.75f, 1.5f);
		return FMath::Max(12, FMath::RoundToInt(BasePx * UiScale * SizeFactor));
	}
}

void AAethervaleFloatingCombatTextActor::FormatCombatText(
	const FString& EventKind,
	int32 Amount,
	bool bTargetIsLocalPlayer,
	FString& OutDisplayText,
	FColor& OutTextColor)
{
	const FString Kind = EventKind.ToLower();
	const int32 AbsAmount = FMath::Abs(Amount);

	if (Kind == TEXT("heal"))
	{
		OutDisplayText = FString::Printf(TEXT("+%d"), AbsAmount);
		OutTextColor = FColor(72, 240, 120); // Vibrant emerald heal
	}
	else if (Kind == TEXT("hot_tick"))
	{
		OutDisplayText = FString::Printf(TEXT("+%d"), AbsAmount);
		OutTextColor = FColor(125, 245, 175); // Soft mint HoT tick
	}
	else if (Kind == TEXT("dot_tick"))
	{
		OutDisplayText = FString::Printf(TEXT("-%d"), AbsAmount);
		OutTextColor = bTargetIsLocalPlayer
			? FColor(255, 110, 85)    // Incoming DoT
			: FColor(205, 130, 255);  // Outgoing DoT purple
	}
	else
	{
		OutDisplayText = FString::Printf(TEXT("-%d"), AbsAmount);
		OutTextColor = bTargetIsLocalPlayer
			? FColor(255, 72, 72)     // Incoming NPC hit (crimson)
			: FColor(255, 224, 72);   // Outgoing player damage (bright gold)
	}
}

void AAethervaleFloatingCombatTextActor::InitializeCombatText(
	const FString& EventKind,
	int32 Amount,
	bool bTargetIsLocalPlayer,
	const FVector& AnchorWorldLocation)
{
	FormatCombatText(EventKind, Amount, bTargetIsLocalPlayer, DisplayText, TextColor);

	// Slight deterministic-safe horizontal spread so rapid multi-hits stay readable
	const float JitterX = FMath::FRandRange(-24.0f, 24.0f);
	const float JitterY = FMath::FRandRange(-24.0f, 24.0f);
	BaseWorldLocation = AnchorWorldLocation + FVector(JitterX, JitterY, 145.0);
	SetActorLocation(BaseWorldLocation);

	if (TextComp)
	{
		bLocalTarget = bTargetIsLocalPlayer;
		TextComp->SetLabel(DisplayText, TextColor, CombatFontPx(bTargetIsLocalPlayer ? 24.0f : 22.0f, 1.0f));
	}

	ElapsedSeconds = 0.0f;
	bInitialized = true;
}

void AAethervaleFloatingCombatTextActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!bInitialized)
	{
		return;
	}

	ElapsedSeconds += DeltaSeconds;
	const float T = FMath::Clamp(ElapsedSeconds / FMath::Max(0.05f, LifetimeSeconds), 0.0f, 1.0f);

	// Smooth ease-out rise above target (+105 cm total)
	const float RiseCm = 105.0f * (1.0f - (1.0f - T) * (1.0f - T));
	SetActorLocation(BaseWorldLocation + FVector(0.0, 0.0, RiseCm));

	if (TextComp)
	{
		// Screen-space text needs no billboarding; hide it if the anchor goes behind the camera.
		if (UWorld* World = GetWorld())
		{
			if (APlayerController* PC = World->GetFirstPlayerController())
			{
				FVector CamLoc;
				FRotator CamRot;
				PC->GetPlayerViewPoint(CamLoc, CamRot);
				TextComp->SetVisibility(!UAethervaleScreenLabelComponent::IsBehindCamera(CamLoc, CamRot.Vector(), TextComp->GetComponentLocation()));
			}
		}

		// Subtle pop-in then fade/shrink during the final 35% of lifetime
		const float SizeFactor = (T < 0.15f)
			? FMath::Lerp(0.75f, 1.15f, T / 0.15f)
			: (T > 0.65f ? FMath::Lerp(1.0f, 0.45f, (T - 0.65f) / 0.35f) : 1.0f);
		TextComp->SetLabel(DisplayText, TextColor, CombatFontPx(bLocalTarget ? 24.0f : 22.0f, SizeFactor));

		const uint8 Alpha = static_cast<uint8>(FMath::Clamp(1.0f - FMath::Max(0.0f, (T - 0.55f) / 0.45f), 0.0f, 1.0f) * 255.0f);
		TextComp->SetLabelOpacity(static_cast<float>(Alpha) / 255.0f);
	}

	if (ElapsedSeconds >= LifetimeSeconds && GetWorld())
	{
		Destroy();
	}
}
