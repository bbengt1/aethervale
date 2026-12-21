#include "AethervalePlayerCharacter.h"

#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "InputCoreTypes.h"

#include "AethervaleCoords.h"

AAethervalePlayerCharacter::AAethervalePlayerCharacter()
{
	PrimaryActorTick.bCanEverTick = true;

	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;

	if (UCharacterMovementComponent* MoveComp = GetCharacterMovement())
	{
		MoveComp->GravityScale = 0.0f;
		MoveComp->SetMovementMode(MOVE_None);
	}

	CameraBoom = CreateDefaultSubobject<USpringArmComponent>(TEXT("CameraBoom"));
	CameraBoom->SetupAttachment(RootComponent);
	CameraBoom->TargetArmLength = TargetZoomCm;
	// Use absolute world rotation on the spring arm and keep bInherit* = true so
	// USpringArmComponent::GetTargetRotation() honors SetWorldRotation() instead of
	// snapping back to RelativeRotation.Yaw (which caused 20 Hz camera shake on A/D turn).
	CameraBoom->SetUsingAbsoluteRotation(true);
	CameraBoom->bUsePawnControlRotation = false;
	CameraBoom->bInheritPitch = true;
	CameraBoom->bInheritYaw = true;
	CameraBoom->bInheritRoll = true;
	CameraBoom->bDoCollisionTest = false;
	CameraBoom->SetRelativeLocation(FVector(0.0f, 0.0f, 120.0f));
	CameraBoom->SetWorldRotation(FRotator(CameraPitchDeg, 0.0f, 0.0f));

	FollowCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("FollowCamera"));
	FollowCamera->SetupAttachment(CameraBoom, USpringArmComponent::SocketName);
	FollowCamera->bUsePawnControlRotation = false;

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

void AAethervalePlayerCharacter::BeginPlay()
{
	Super::BeginPlay();

	if (UStaticMesh* CylinderMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder")))
	{
		if (BodyMesh)
		{
			BodyMesh->SetStaticMesh(CylinderMesh);
		}
	}
	if (UStaticMesh* SphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere")))
	{
		if (HeadMesh)
		{
			HeadMesh->SetStaticMesh(SphereMesh);
		}
	}
	if (UMaterialInterface* BaseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
	{
		if (BodyMesh)
		{
			if (UMaterialInstanceDynamic* BodyMat = UMaterialInstanceDynamic::Create(BaseMat, this))
			{
				BodyMat->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.20f, 0.46f, 0.88f, 1.0f));
				BodyMesh->SetMaterial(0, BodyMat);
			}
		}
		if (HeadMesh)
		{
			if (UMaterialInstanceDynamic* HeadMat = UMaterialInstanceDynamic::Create(BaseMat, this))
			{
				HeadMat->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.92f, 0.80f, 0.64f, 1.0f));
				HeadMesh->SetMaterial(0, HeadMat);
			}
		}
	}
}

void AAethervalePlayerCharacter::SetHeightmapSampler(const aethervale::FHeightmapSampler* InSampler)
{
	HeightmapSampler = InSampler;
}

void AAethervalePlayerCharacter::SetInputActive(bool bActive)
{
	bInputActive = bActive;
}

void AAethervalePlayerCharacter::ResetAuthoritativeState(const FVector& WirePos, double WireYawRad)
{
	CharYawRad = aethervale::FAethervaleCoords::NormalizeRadians(WireYawRad);
	Predictor.Reset({WirePos.X, WirePos.Y, WirePos.Z}, CharYawRad);
	MoveTickAccumulator = 0.0f;
	SyncActorToPredictedPose();
}

void AAethervalePlayerCharacter::ReconcileFromSnapshot(uint32 AckSeq, const FVector& AuthWirePos, double AuthWireYawRad)
{
	Predictor.Reconcile(AckSeq, {AuthWirePos.X, AuthWirePos.Y, AuthWirePos.Z}, AuthWireYawRad, HeightmapSampler);
	SyncActorToPredictedPose();
}

FVector AAethervalePlayerCharacter::GetPredictedWirePosition() const
{
	const aethervale::WireVec3& P = Predictor.Position();
	return FVector(P.x, P.y, P.z);
}

double AAethervalePlayerCharacter::GetPredictedWireYawRad() const
{
	return Predictor.YawRad();
}

void AAethervalePlayerCharacter::UpdateWoWCamera(float DeltaSeconds)
{
	APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC || !bInputActive)
	{
		return;
	}

	const bool bLmb = PC->IsInputKeyDown(EKeys::LeftMouseButton);
	const bool bRmb = PC->IsInputKeyDown(EKeys::RightMouseButton);

	float MouseDX = 0.0f;
	float MouseDY = 0.0f;
	PC->GetInputMouseDelta(MouseDX, MouseDY);

	if (bRmb)
	{
		// RMB drag steers both character yaw and camera (WoW-style)
		const double DeltaYawRad = -static_cast<double>(MouseDX) * 0.008;
		CharYawRad = aethervale::FAethervaleCoords::NormalizeRadians(CharYawRad + DeltaYawRad);
		CameraYawOffsetDeg = 0.0f;
		CameraPitchDeg = FMath::Clamp(CameraPitchDeg + MouseDY * 0.35f, -75.0f, 15.0f);
	}
	else if (bLmb)
	{
		// LMB drag orbits camera freely around character
		CameraYawOffsetDeg += MouseDX * 0.45f;
		CameraPitchDeg = FMath::Clamp(CameraPitchDeg + MouseDY * 0.35f, -75.0f, 15.0f);
	}

	if (PC->WasInputKeyJustPressed(EKeys::MouseScrollUp))
	{
		TargetZoomCm = FMath::Clamp(TargetZoomCm - 80.0f, 250.0f, 1400.0f);
	}
	else if (PC->WasInputKeyJustPressed(EKeys::MouseScrollDown))
	{
		TargetZoomCm = FMath::Clamp(TargetZoomCm + 80.0f, 250.0f, 1400.0f);
	}

	CameraBoom->TargetArmLength = FMath::FInterpTo(CameraBoom->TargetArmLength, TargetZoomCm, DeltaSeconds, 12.0f);

	const float CharYawUeDeg = static_cast<float>(aethervale::FAethervaleCoords::WireYawToUnrealDeg(CharYawRad));
	CameraBoom->SetWorldRotation(FRotator(CameraPitchDeg, CharYawUeDeg + CameraYawOffsetDeg, 0.0f));
}

void AAethervalePlayerCharacter::SyncActorToPredictedPose()
{
	const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos(Predictor.Position());
	const float CapsuleHalfH = GetCapsuleComponent() ? GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 88.0f;
	const float UeYawDeg = static_cast<float>(aethervale::FAethervaleCoords::WireYawToUnrealDeg(CharYawRad));

	SetActorLocation(FVector(UePos.x, UePos.y, UePos.z + CapsuleHalfH));
	SetActorRotation(FRotator(0.0f, UeYawDeg, 0.0f));
}

void AAethervalePlayerCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC || !bInputActive)
	{
		return;
	}

	if (PC->WasInputKeyJustPressed(EKeys::LeftShift) || PC->WasInputKeyJustPressed(EKeys::RightShift))
	{
		bRunEnabled = !bRunEnabled;
	}

	const bool bLmb = PC->IsInputKeyDown(EKeys::LeftMouseButton);
	const bool bRmb = PC->IsInputKeyDown(EKeys::RightMouseButton);

	int32 Forward = 0;
	int32 Strafe = 0;
	int32 Turn = 0;

	if (PC->IsInputKeyDown(EKeys::W) || (bLmb && bRmb))
	{
		Forward += 1;
	}
	if (PC->IsInputKeyDown(EKeys::S))
	{
		Forward -= 1;
	}
	if (PC->IsInputKeyDown(EKeys::E) || (bRmb && PC->IsInputKeyDown(EKeys::D)))
	{
		Strafe += 1;
	}
	if (PC->IsInputKeyDown(EKeys::Q) || (bRmb && PC->IsInputKeyDown(EKeys::A)))
	{
		Strafe -= 1;
	}
	if (!bRmb)
	{
		if (PC->IsInputKeyDown(EKeys::A))
		{
			Turn -= 1;
		}
		if (PC->IsInputKeyDown(EKeys::D))
		{
			Turn += 1;
		}
	}

	if (Turn != 0)
	{
		CharYawRad = aethervale::FAethervaleCoords::NormalizeRadians(
			CharYawRad - static_cast<double>(Turn) * aethervale::FMovementSim::TURN_RATE * static_cast<double>(DeltaSeconds)
		);
		const float SmoothYawDeg = static_cast<float>(aethervale::FAethervaleCoords::WireYawToUnrealDeg(CharYawRad));
		SetActorRotation(FRotator(0.0f, SmoothYawDeg, 0.0f));
	}

	UpdateWoWCamera(DeltaSeconds);

	MoveTickAccumulator += DeltaSeconds;
	constexpr float FixedDt = static_cast<float>(aethervale::FMovementSim::TICK_DT);
	while (MoveTickAccumulator >= FixedDt)
	{
		MoveTickAccumulator -= FixedDt;
		if (Forward != 0 || Strafe != 0 || Turn != 0 || bRmb)
		{
			++NextInputSeq;
			aethervale::FMoveInputCmd Cmd;
			Cmd.seq = NextInputSeq;
			Cmd.forward = FMath::Clamp(Forward, -1, 1);
			Cmd.strafe = FMath::Clamp(Strafe, -1, 1);
			Cmd.turn = FMath::Clamp(Turn, -1, 1);
			Cmd.yaw_rad = CharYawRad;
			Cmd.run = bRunEnabled;
			Cmd.dt = aethervale::FMovementSim::TICK_DT;

			Predictor.ApplyLocalInput(Cmd, HeightmapSampler);
			SyncActorToPredictedPose();

			if (OnMoveInputReady.IsBound())
			{
				OnMoveInputReady.Execute(Cmd.seq, Cmd.forward, Cmd.strafe, Cmd.turn, Cmd.yaw_rad, Cmd.run);
			}
		}
	}
}
