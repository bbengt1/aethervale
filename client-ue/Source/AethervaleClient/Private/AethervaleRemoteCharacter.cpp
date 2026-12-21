#include "AethervaleRemoteCharacter.h"

#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Components/TextRenderComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"

#include "AethervaleCoords.h"

AAethervaleRemoteCharacter::AAethervaleRemoteCharacter()
{
	PrimaryActorTick.bCanEverTick = true;

	if (UCharacterMovementComponent* MoveComp = GetCharacterMovement())
	{
		MoveComp->GravityScale = 0.0f;
		MoveComp->SetMovementMode(MOVE_None);
	}

	NameplateText = CreateDefaultSubobject<UTextRenderComponent>(TEXT("NameplateText"));
	NameplateText->SetupAttachment(RootComponent);
	NameplateText->SetRelativeLocation(FVector(0.0f, 0.0f, 125.0f));
	NameplateText->SetHorizontalAlignment(EHTA_Center);
	NameplateText->SetWorldSize(24.0f);

	BodyMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("BodyMesh"));
	BodyMesh->SetupAttachment(RootComponent);
	BodyMesh->SetRelativeLocation(FVector(0.0f, 0.0f, -20.0f));
	BodyMesh->SetRelativeScale3D(FVector(0.65f, 0.65f, 1.30f));
	BodyMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	HeadMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("HeadMesh"));
	HeadMesh->SetupAttachment(RootComponent);
	HeadMesh->SetRelativeLocation(FVector(0.0f, 0.0f, 64.0f));
	HeadMesh->SetRelativeScale3D(FVector(0.46f, 0.46f, 0.46f));
	HeadMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void AAethervaleRemoteCharacter::InitEntity(const FAethervaleEntityState& InitialState)
{
	EntityId = InitialState.EntityId;
	DisplayName = InitialState.Name.IsEmpty()
		? FString::Printf(TEXT("Entity_%lld"), EntityId)
		: InitialState.Name;
	EntityKind = InitialState.EntityKind.IsEmpty() ? TEXT("player") : InitialState.EntityKind;
	ClassId = InitialState.ClassId;
	PrimaryColor = InitialState.PrimaryColor;
	Hp = InitialState.Hp;
	MaxHp = FMath::Max(1, InitialState.MaxHp);
	Level = FMath::Max(1, InitialState.Level);
	EntityState = InitialState.State.IsEmpty() ? TEXT("alive") : InitialState.State;
	LatestWirePosition = InitialState.WirePosition;
	ActiveEffects = InitialState.Effects;

	EnsurePlaceholderVisuals();
	RefreshBodyColor();
	RefreshNameplate();

	Interpolator.Clear();
	PushServerSnapshot(FPlatformTime::Seconds(), InitialState.WirePosition, InitialState.WireYawRad);

	const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos(
		{InitialState.WirePosition.X, InitialState.WirePosition.Y, InitialState.WirePosition.Z}
	);
	const float CapsuleHalfH = GetCapsuleComponent() ? GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 88.0f;
	const float UeYawDeg = static_cast<float>(aethervale::FAethervaleCoords::WireYawToUnrealDeg(InitialState.WireYawRad));
	SetActorLocationAndRotation(FVector(UePos.x, UePos.y, UePos.z + CapsuleHalfH), FRotator(0.0f, UeYawDeg, 0.0f));
}

void AAethervaleRemoteCharacter::PushServerSnapshot(double NowSeconds, const FVector& WirePos, double WireYawRad)
{
	LatestWirePosition = WirePos;
	Interpolator.PushSnapshot(NowSeconds, {WirePos.X, WirePos.Y, WirePos.Z}, WireYawRad);
}

void AAethervaleRemoteCharacter::UpdateVitals(int32 NewHp, int32 NewMaxHp, const FString& NewState, const TArray<FAethervaleStatusEffect>& NewEffects)
{
	Hp = FMath::Max(0, NewHp);
	if (NewMaxHp > 0)
	{
		MaxHp = NewMaxHp;
	}
	if (!NewState.IsEmpty())
	{
		EntityState = NewState;
	}
	ActiveEffects = NewEffects;
	RefreshBodyColor();
	RefreshNameplate();
}

void AAethervaleRemoteCharacter::EnsurePlaceholderVisuals()
{
	if (BodyMesh && !BodyMesh->GetStaticMesh())
	{
		if (UStaticMesh* CylinderMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder")))
		{
			BodyMesh->SetStaticMesh(CylinderMesh);
		}
	}
	if (HeadMesh && !HeadMesh->GetStaticMesh())
	{
		if (UStaticMesh* SphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere")))
		{
			HeadMesh->SetStaticMesh(SphereMesh);
		}
	}
	if (!BodyMaterial)
	{
		if (UMaterialInterface* BaseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
		{
			if (BodyMesh)
			{
				BodyMaterial = UMaterialInstanceDynamic::Create(BaseMat, this);
				if (BodyMaterial)
				{
					BodyMesh->SetMaterial(0, BodyMaterial);
				}
			}
			if (HeadMesh)
			{
				if (UMaterialInstanceDynamic* HeadMat = UMaterialInstanceDynamic::Create(BaseMat, this))
				{
					const FLinearColor HeadTint = IsHostileNpc()
						? FLinearColor(0.68f, 0.25f, 0.20f, 1.0f)
						: FLinearColor(0.90f, 0.78f, 0.62f, 1.0f);
					HeadMat->SetVectorParameterValue(TEXT("Color"), HeadTint);
					HeadMesh->SetMaterial(0, HeadMat);
				}
			}
		}
	}
}

void AAethervaleRemoteCharacter::RefreshBodyColor()
{
	if (!BodyMaterial)
	{
		return;
	}
	FLinearColor Tint;
	if (!IsAlive())
	{
		Tint = FLinearColor(0.38f, 0.38f, 0.42f, 1.0f);
	}
	else if (IsHostileNpc())
	{
		Tint = FLinearColor(0.82f, 0.22f, 0.18f, 1.0f);
	}
	else
	{
		Tint = AethervalePalettes::GetPaletteColor(PrimaryColor);
	}
	BodyMaterial->SetVectorParameterValue(TEXT("Color"), Tint);
}

void AAethervaleRemoteCharacter::SetTargeted(bool bInTargeted)
{
	if (bIsTargeted == bInTargeted)
	{
		return;
	}
	bIsTargeted = bInTargeted;
	RefreshNameplate();
}

void AAethervaleRemoteCharacter::RefreshNameplate()
{
	if (!NameplateText)
	{
		return;
	}

	FString Label = IsAlive()
		? FString::Printf(TEXT("%s [L%d] %d/%d"), *DisplayName, Level, Hp, MaxHp)
		: FString::Printf(TEXT("%s [DEAD]"), *DisplayName);
	if (bIsTargeted)
	{
		Label = FString::Printf(TEXT("> %s <"), *Label);
	}
	NameplateText->SetText(FText::FromString(Label));

	if (bIsTargeted)
	{
		NameplateText->SetTextRenderColor(FColor(255, 224, 64));
	}
	else if (!IsAlive())
	{
		NameplateText->SetTextRenderColor(FColor(145, 145, 155));
	}
	else if (IsHostileNpc())
	{
		NameplateText->SetTextRenderColor(FColor(235, 95, 85));
	}
	else
	{
		NameplateText->SetTextRenderColor(AethervalePalettes::GetPaletteColor(PrimaryColor).ToFColor(true));
	}
}

void AAethervaleRemoteCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (const auto Sample = Interpolator.Sample(FPlatformTime::Seconds()); Sample.has_value())
	{
		const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos(Sample->position);
		const float CapsuleHalfH = GetCapsuleComponent() ? GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 88.0f;
		const float UeYawDeg = static_cast<float>(aethervale::FAethervaleCoords::WireYawToUnrealDeg(Sample->yaw_rad));
		SetActorLocationAndRotation(FVector(UePos.x, UePos.y, UePos.z + CapsuleHalfH), FRotator(0.0f, UeYawDeg, 0.0f));
	}

	// Keep floating nameplate facing the local player camera upright (UTextRenderComponent front is +X).
	if (NameplateText)
	{
		if (const UWorld* World = GetWorld())
		{
			if (const APlayerController* PC = World->GetFirstPlayerController())
			{
				if (const APlayerCameraManager* CamMgr = PC->PlayerCameraManager)
				{
					const FVector ToCam = CamMgr->GetCameraLocation() - NameplateText->GetComponentLocation();
					if (!ToCam.IsNearlyZero())
					{
						FRotator FaceRot = ToCam.Rotation();
						FaceRot.Pitch = 0.0f;
						FaceRot.Roll = 0.0f;
						NameplateText->SetWorldRotation(FaceRot);
					}
				}
			}
		}
	}
}
