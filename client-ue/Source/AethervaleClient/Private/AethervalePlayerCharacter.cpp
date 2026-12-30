#include "AethervalePlayerCharacter.h"

#include "AethervaleCameraBoom.h"
#include "AethervaleCharacterRigComponent.h"
#include "AethervaleKingsmarket.h"
#include "AethervaleZonePropsActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "AethervaleCollision.h"
#include "AethervalePlayerController.h"
#include "AethervaleCoords.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "InputCoreTypes.h"
#include "Misc/ConfigCacheIni.h"

AAethervalePlayerCharacter::AAethervalePlayerCharacter()
{
	PrimaryActorTick.bCanEverTick = true;

	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;

	if (UCharacterMovementComponent* MoveComp = GetCharacterMovement())
	{
		MoveComp->GravityScale = 0.0f;
		MoveComp->SetWalkableFloorAngle(45.0f);
		MoveComp->SetMovementMode(MOVE_None);
	}

	CameraBoom = CreateDefaultSubobject<UAethervaleCameraBoom>(TEXT("CameraBoom"));
	CameraBoom->ProbeChannel = ECC_Camera;
	CameraBoom->ProbeSize = 12.0f;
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
	// Subtle high-responsiveness lag damps frame-time micro-jitter on sloped terrain
	// without making the WoW third-person camera feel floaty.
	CameraBoom->bEnableCameraLag = true;
	CameraBoom->CameraLagSpeed = 22.0f;
	CameraBoom->CameraLagMaxDistance = 35.0f;
	CameraBoom->SetRelativeLocation(FVector(0.0f, 0.0f, 120.0f));
	CameraBoom->SetWorldRotation(FRotator(CameraPitchDeg, 0.0f, 0.0f));

	FollowCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("FollowCamera"));
	FollowCamera->SetupAttachment(CameraBoom, USpringArmComponent::SocketName);
	FollowCamera->bUsePawnControlRotation = false;

	CharacterRig = CreateDefaultSubobject<UAethervaleCharacterRigComponent>(TEXT("CharacterRig"));
	CharacterRig->SetupAttachment(RootComponent);
}

void AAethervalePlayerCharacter::BeginPlay()
{
	Super::BeginPlay();

	if (CharacterRig)
	{
		const float CapsuleHalfH = GetCapsuleComponent() ? GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 88.0f;
		CharacterRig->ConfigureVisual(EAethervaleVisualArchetype::PlayerWarrior, 0, 3, CapsuleHalfH);
	}
	MouseSensitivityScale = LoadMouseSensitivityScale();
	LastActorWorldPos = GetActorLocation();
	bHasLastActorWorldPos = true;
}

void AAethervalePlayerCharacter::SetHeightmapSampler(const aethervale::FHeightmapSampler* InSampler)
{
	HeightmapSampler = InSampler;
}

void AAethervalePlayerCharacter::LoadZoneCollision(int32 ZoneId)
{
	FAethervaleCollision::LoadZone(ZoneId, CollisionWorld);
	Predictor.SetCollisionWorld(&CollisionWorld);
	if (!bZoneLinksLoaded)
	{
		bZoneLinksLoaded = FAethervaleCollision::LoadZoneLinks(ZoneLinks);
	}
	Predictor.SetZoneLinks(bZoneLinksLoaded ? &ZoneLinks : nullptr, static_cast<uint32_t>(FMath::Max(0, ZoneId)));
}

void AAethervalePlayerCharacter::ApplyWorldObjectCollision(const FAethervaleWorldObjectEntry& Entry)
{
	FAethervaleCollision::ApplyWorldObjectState(Entry, CollisionWorld);
}

void AAethervalePlayerCharacter::SetInputActive(bool bActive)
{
	bInputActive = bActive;
	if (!bActive)
	{
		bWasTranslatingLastFrame = false;
		MoveTickAccumulator = 0.0f;
	}
}

void AAethervalePlayerCharacter::ApplyCharacterAppearance(const FString& ClassId, int32 PrimaryColor, int32 AccentColor)
{
	if (!CharacterRig)
	{
		return;
	}
	const EAethervaleVisualArchetype Arch = UAethervaleCharacterRigComponent::ResolveVisualArchetype(
		TEXT("player"),
		TEXT("player"),
		ClassId,
		FString()
	);
	const float CapsuleHalfH = GetCapsuleComponent() ? GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 88.0f;
	CharacterRig->ConfigureVisual(Arch, PrimaryColor, AccentColor, CapsuleHalfH);
}

void AAethervalePlayerCharacter::UpdateAliveState(bool bAlive)
{
	if (CharacterRig)
	{
		CharacterRig->SetDead(!bAlive);
	}
}

void AAethervalePlayerCharacter::UpdateSeatedState(bool bSeated)
{
	if (CharacterRig)
	{
		CharacterRig->SetSeated(bSeated);
	}
}

void AAethervalePlayerCharacter::TriggerCombatAnimation(bool bIsSpellCast)
{
	if (CharacterRig)
	{
		CharacterRig->TriggerCombatAction(bIsSpellCast);
	}
}

void AAethervalePlayerCharacter::TriggerHitReact()
{
	if (CharacterRig)
	{
		CharacterRig->TriggerHitReact();
	}
}

void AAethervalePlayerCharacter::ResetAuthoritativeState(const FVector& WirePos, double WireYawRad)
{
	CharYawRad = aethervale::FAethervaleCoords::NormalizeRadians(WireYawRad);
	Predictor.Reset({WirePos.X, WirePos.Y, WirePos.Z}, CharYawRad);
	VisualSmoother.Reset(Predictor.Position());
	MoveTickAccumulator = 0.0f;
	bWasTranslatingLastFrame = false;
	SyncActorToVisualPose();
	LastActorWorldPos = GetActorLocation();
	bHasLastActorWorldPos = true;
	SmoothedHorizontalSpeedCm = 0.0f;
	UpdateIndoorCamera(0.0f);
	if (CharacterRig)
	{
		CharacterRig->SetHorizontalSpeedCmPerSec(0.0f);
	}
}

void AAethervalePlayerCharacter::ReconcileFromSnapshot(uint32 AckSeq, const FVector& AuthWirePos, double AuthWireYawRad)
{
	Predictor.Reconcile(AckSeq, {AuthWirePos.X, AuthWirePos.Y, AuthWirePos.Z}, AuthWireYawRad, HeightmapSampler);
	VisualSmoother.OnReconcile(Predictor.Position(), HeightmapSampler);
	SyncActorToVisualPose();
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

void AAethervalePlayerCharacter::ComputeMovementInput(
	bool bW,
	bool bS,
	bool bA,
	bool bD,
	bool bQ,
	bool bE,
	bool bLmb,
	bool bRmb,
	bool bChatFocused,
	int32& OutForward,
	int32& OutStrafe,
	int32& OutTurn)
{
	(void)bE; // E is bound to loot/interact in AAethervalePlayerController::PollInWorldHotkeys.
	OutForward = 0;
	OutStrafe = 0;
	OutTurn = 0;
	if (bChatFocused)
	{
		return;
	}

	if (bW || (bLmb && bRmb))
	{
		OutForward += 1;
	}
	if (bS)
	{
		OutForward -= 1;
	}
	if (bRmb && bD)
	{
		OutStrafe += 1;
	}
	if (bQ || (bRmb && bA))
	{
		OutStrafe -= 1;
	}
	if (!bRmb)
	{
		if (bA)
		{
			OutTurn -= 1;
		}
		if (bD)
		{
			OutTurn += 1;
		}
	}
}

void AAethervalePlayerCharacter::UpdateWoWCamera(float DeltaSeconds, bool bIsMoving)
{
	APlayerController* PC = Cast<APlayerController>(GetController());
	const AAethervalePlayerController* AetherPC = Cast<AAethervalePlayerController>(PC);
	if (!PC || !bInputActive || (AetherPC && AetherPC->IsChatInputFocused()))
	{
		return;
	}

	const bool bLmb = PC->IsInputKeyDown(EKeys::LeftMouseButton);
	const bool bRmb = PC->IsInputKeyDown(EKeys::RightMouseButton);

	float MouseDX = 0.0f;
	float MouseDY = 0.0f;
	PC->GetInputMouseDelta(MouseDX, MouseDY);

	const float EffectiveYawDegPerDelta = MouseYawDegPerDelta * MouseSensitivityScale;
	const float EffectivePitchDegPerDelta = MousePitchDegPerDelta * MouseSensitivityScale;

	if (bRmb)
	{
		// When transitioning from LMB orbit to RMB steer, fold the current camera orbit
		// offset into character yaw so the camera never snaps back to 0 offset.
		if (FMath::Abs(CameraYawOffsetDeg) > KINDA_SMALL_NUMBER)
		{
			const double CamYawUeDeg = aethervale::FAethervaleCoords::WireYawToUnrealDeg(CharYawRad)
				+ static_cast<double>(CameraYawOffsetDeg);
			CharYawRad = aethervale::FAethervaleCoords::UnrealDegToWireYaw(CamYawUeDeg);
			CameraYawOffsetDeg = 0.0f;
		}
		// RMB drag steers both character yaw and camera (WoW-style)
		const double DeltaYawRad = -FMath::DegreesToRadians(static_cast<double>(MouseDX) * static_cast<double>(EffectiveYawDegPerDelta));
		CharYawRad = aethervale::FAethervaleCoords::NormalizeRadians(CharYawRad + DeltaYawRad);
		CameraPitchDeg = FMath::Clamp(CameraPitchDeg + MouseDY * EffectivePitchDegPerDelta, -75.0f, 15.0f);
	}
	else if (bLmb)
	{
		// LMB drag orbits camera freely around character
		CameraYawOffsetDeg = static_cast<float>(
			aethervale::FAethervaleCoords::NormalizeDegrees(
				static_cast<double>(CameraYawOffsetDeg) + static_cast<double>(MouseDX) * static_cast<double>(EffectiveYawDegPerDelta))
		);
		CameraPitchDeg = FMath::Clamp(CameraPitchDeg + MouseDY * EffectivePitchDegPerDelta, -75.0f, 15.0f);
	}
	else if (bIsMoving && FMath::Abs(CameraYawOffsetDeg) > KINDA_SMALL_NUMBER)
	{
		// Classic WoW auto-follow: smoothly recenter camera behind character while moving
		CameraYawOffsetDeg = FMath::FInterpTo(CameraYawOffsetDeg, 0.0f, DeltaSeconds, 6.0f);
		if (FMath::Abs(CameraYawOffsetDeg) < 0.1f)
		{
			CameraYawOffsetDeg = 0.0f;
		}
	}

	if (PC->WasInputKeyJustPressed(EKeys::MouseScrollUp))
	{
		TargetZoomCm = FMath::Clamp(TargetZoomCm - 80.0f, 250.0f, 1400.0f);
	}
	else if (PC->WasInputKeyJustPressed(EKeys::MouseScrollDown))
	{
		TargetZoomCm = FMath::Clamp(TargetZoomCm + 80.0f, 250.0f, 1400.0f);
	}

	SmoothedCameraZoomCm = FMath::FInterpTo(SmoothedCameraZoomCm, TargetZoomCm, DeltaSeconds, 12.0f);

	const float CharYawUeDeg = static_cast<float>(aethervale::FAethervaleCoords::WireYawToUnrealDeg(CharYawRad));
	CameraBoom->SetWorldRotation(FRotator(CameraPitchDeg, CharYawUeDeg + CameraYawOffsetDeg, 0.0f));
}

void AAethervalePlayerCharacter::UpdateIndoorCamera(float DeltaSeconds)
{
	if (!CameraBoom)
	{
		return;
	}
	UAethervaleCameraBoom* Boom = Cast<UAethervaleCameraBoom>(CameraBoom.Get());
	AAethervaleZonePropsActor* Props = CameraZoneProps.Get();
	if (!Props && GetWorld())
	{
		for (TActorIterator<AAethervaleZonePropsActor> It(GetWorld()); It; ++It)
		{
			if (IsValid(*It))
			{
				Props = *It;
				CameraZoneProps = Props;
				break;
			}
		}
	}

	int32 Inside = INDEX_NONE;
	const FAethervaleTownLayout* Layout = Props ? &Props->GetKingsmarketLayout() : nullptr;
	FTransform BuildingTM = FTransform::Identity;
	aethervale::WireVec3 Origin;
	if (Layout && Layout->Buildings.Num() > 0)
	{
		BuildingTM = Props->GetActorTransform();
		const FVector PlayerLocal = BuildingTM.InverseTransformPosition(GetActorLocation());
		const aethervale::WireVec3 Player = aethervale::FAethervaleCoords::UnrealToWirePos({PlayerLocal.X, PlayerLocal.Y, PlayerLocal.Z});
		Inside = Layout->FindBuildingAt(Player.x, Player.z);
		const FVector OriginLocal = BuildingTM.InverseTransformPosition(CameraBoom->GetComponentLocation());
		Origin = aethervale::FAethervaleCoords::UnrealToWirePos({OriginLocal.X, OriginLocal.Y, OriginLocal.Z});
		if (Inside != INDEX_NONE && Player.y > Layout->Buildings[Inside].WallHeight)
		{
			Inside = INDEX_NONE;
		}
	}

	// These camera-only colliders also keep the camera out of walls while leaving a building.
	CameraBoom->bDoCollisionTest = Layout && Layout->Buildings.Num() > 0;

	float Length = CameraBoom->TargetArmLength;
	const float Dt = FMath::Max(0.0f, DeltaSeconds);
	if (Inside != INDEX_NONE)
	{
		const aethervale::FInteriorBounds Safe = aethervale::indoor_camera::SafeBounds(Layout->Buildings[Inside].Interior);
		if (Boom)
		{
			Boom->SetInterior(Props, Safe);
		}
		const FVector Back = -CameraBoom->GetTargetRotation().Vector();
		const FVector LocalBack = BuildingTM.InverseTransformVectorNoScale(Back).GetSafeNormal();
		const aethervale::WireVec3 Direction{LocalBack.Y, LocalBack.Z, -LocalBack.X};
		const float SafeLength = static_cast<float>(
			aethervale::indoor_camera::ClampLength(Safe, Origin, Direction, SmoothedCameraZoomCm * 0.01) * 100.0);

		if (SafeLength < SmoothedCameraZoomCm - KINDA_SMALL_NUMBER)
		{
			bCameraRestricted = true;
		}
		if (!bCameraRestricted)
		{
			Length = SmoothedCameraZoomCm;
		}
		else if (Length >= SafeLength)
		{
			// Never let an obstructed camera pass through the ceiling or a wall.
			Length = SafeLength;
		}
		else
		{
			Length = FMath::Min(SafeLength, FMath::FInterpTo(Length, SafeLength, Dt, 12.0f));
		}
		if (bCameraRestricted && Length >= SmoothedCameraZoomCm - 0.5f)
		{
			Length = FMath::Min(SmoothedCameraZoomCm, SafeLength);
			bCameraRestricted = false;
		}
	}
	else
	{
		if (Boom)
		{
			Boom->ClearInterior();
		}
		if (bCameraRestricted)
		{
			Length = FMath::FInterpTo(Length, SmoothedCameraZoomCm, Dt, 5.0f);
			if (FMath::Abs(Length - SmoothedCameraZoomCm) < 0.5f)
			{
				Length = SmoothedCameraZoomCm;
				bCameraRestricted = false;
			}
		}
		else
		{
			Length = SmoothedCameraZoomCm;
		}
	}
	CameraBoom->TargetArmLength = Length;
}

void AAethervalePlayerCharacter::SyncActorToVisualPose()
{
	const aethervale::WireVec3 VisualWire = VisualSmoother.SampleVisualPosition(HeightmapSampler);
	const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos(VisualWire);
	const float CapsuleHalfH = GetCapsuleComponent() ? GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 88.0f;
	const float UeYawDeg = static_cast<float>(aethervale::FAethervaleCoords::WireYawToUnrealDeg(CharYawRad));

	SetActorLocation(FVector(UePos.x, UePos.y, UePos.z + CapsuleHalfH));
	SetActorRotation(FRotator(0.0f, UeYawDeg, 0.0f));
}

void AAethervalePlayerCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	FAethervaleCollision::DrawDebugShapes(GetWorld(), CollisionWorld, Predictor.Position());

	APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC || !bInputActive)
	{
		if (CharacterRig)
		{
			CharacterRig->SetHorizontalSpeedCmPerSec(0.0f);
		}
		UpdateIndoorCamera(DeltaSeconds);
		return;
	}

	// Clamp huge hitch frames so movement never bursts a flood of MoveInput packets.
	const float SafeDeltaSeconds = FMath::Clamp(DeltaSeconds, 0.0f, 0.1f);
	const AAethervalePlayerController* AetherPC = Cast<AAethervalePlayerController>(PC);
	const bool bChatFocused = AetherPC && AetherPC->IsChatInputFocused();

	if (!bChatFocused && (PC->WasInputKeyJustPressed(EKeys::LeftShift) || PC->WasInputKeyJustPressed(EKeys::RightShift)))
	{
		bRunEnabled = !bRunEnabled;
	}

	const bool bLmb = !bChatFocused && PC->IsInputKeyDown(EKeys::LeftMouseButton);
	const bool bRmb = !bChatFocused && PC->IsInputKeyDown(EKeys::RightMouseButton);

	int32 Forward = 0;
	int32 Strafe = 0;
	int32 Turn = 0;
	ComputeMovementInput(
		PC->IsInputKeyDown(EKeys::W),
		PC->IsInputKeyDown(EKeys::S),
		PC->IsInputKeyDown(EKeys::A),
		PC->IsInputKeyDown(EKeys::D),
		PC->IsInputKeyDown(EKeys::Q),
		PC->IsInputKeyDown(EKeys::E),
		bLmb,
		bRmb,
		bChatFocused,
		Forward,
		Strafe,
		Turn);

	if (Turn != 0)
	{
		CharYawRad = aethervale::FAethervaleCoords::NormalizeRadians(
			CharYawRad - static_cast<double>(Turn) * aethervale::FMovementSim::TURN_RATE * static_cast<double>(SafeDeltaSeconds)
		);
	}

	const bool bIsTranslating = (Forward != 0 || Strafe != 0);
	const bool bHasMovementInput = bIsTranslating || Turn != 0 || bRmb;

	// ADR-0013 §3.2: any movement input cancels persistent emotes (/sit, /dance) locally.
	if (bHasMovementInput && CharacterRig && UAethervaleCharacterRigComponent::IsPersistentEmote(CharacterRig->GetActiveEmote()))
	{
		CharacterRig->CancelEmote();
	}

	UpdateWoWCamera(SafeDeltaSeconds, bIsTranslating);

	constexpr float FixedDt = static_cast<float>(aethervale::FMovementSim::TICK_DT);
	int32 TranslationStepsThisFrame = 0;

	if (bHasMovementInput)
	{
		// Prime the accumulator on idle -> moving transition so the first 20 Hz step
		// fires immediately (0 ms input latency) and smoothly interpolates across this frame.
		if (bIsTranslating && !bWasTranslatingLastFrame && !VisualSmoother.IsInterpolating())
		{
			MoveTickAccumulator = FixedDt;
		}
		MoveTickAccumulator += SafeDeltaSeconds;

		int32 StepsThisFrame = 0;
		constexpr int32 MaxStepsPerFrame = 2;
		while (MoveTickAccumulator >= FixedDt && StepsThisFrame < MaxStepsPerFrame)
		{
			MoveTickAccumulator -= FixedDt;
			++StepsThisFrame;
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
			if (bIsTranslating)
			{
				VisualSmoother.OnSimulationStep(Predictor.Position());
				++TranslationStepsThisFrame;
			}

			if (OnMoveInputReady.IsBound())
			{
				OnMoveInputReady.Execute(Cmd.seq, Cmd.forward, Cmd.strafe, Cmd.turn, Cmd.yaw_rad, Cmd.run);
			}
		}
		if (MoveTickAccumulator >= FixedDt)
		{
			MoveTickAccumulator = FMath::Fmod(MoveTickAccumulator, FixedDt);
		}
	}
	else
	{
		MoveTickAccumulator = 0.0f;
	}

	bWasTranslatingLastFrame = bIsTranslating;

	if (TranslationStepsThisFrame > 0)
	{
		VisualSmoother.SyncStepRemainderAndDecay(MoveTickAccumulator, SafeDeltaSeconds);
	}
	else
	{
		VisualSmoother.AdvanceRenderFrame(SafeDeltaSeconds);
	}

	// Apply smooth interpolated position + per-frame yaw rotation every render frame
	SyncActorToVisualPose();

	// Drive Walk/Run animation smoothly from actual horizontal displacement
	if (CharacterRig && SafeDeltaSeconds > KINDA_SMALL_NUMBER)
	{
		const FVector CurrentPos = GetActorLocation();
		float InstantSpeed = 0.0f;
		if (bHasLastActorWorldPos)
		{
			InstantSpeed = FVector::Dist2D(CurrentPos, LastActorWorldPos) / SafeDeltaSeconds;
		}
		LastActorWorldPos = CurrentPos;
		bHasLastActorWorldPos = true;

		const float TargetSpeed = ComputeLocomotionAnimTargetSpeedCm(InstantSpeed, bIsTranslating, bRunEnabled);
		SmoothedHorizontalSpeedCm = FMath::FInterpTo(SmoothedHorizontalSpeedCm, TargetSpeed, SafeDeltaSeconds, 12.0f);
		CharacterRig->SetHorizontalSpeedCmPerSec(SmoothedHorizontalSpeedCm);
		CharacterRig->SetMovingBackward(Forward < 0);
	}

	UpdateIndoorCamera(DeltaSeconds);
}

float AAethervalePlayerCharacter::ComputeLocomotionAnimTargetSpeedCm(float InstantSpeedCmPerSec, bool bTranslating, bool bRunEnabled)
{
	// Issue #186: derive the floor from the shared movement speeds instead of literals. The old
	// 320 cm/s walk floor predated #135, which lowered the rig's run threshold to 300 cm/s, so
	// walking was animated as running.
	constexpr float MetersToCm = 100.0f;
	const float GaitSpeedCm = static_cast<float>(
		(bRunEnabled ? aethervale::FMovementSim::RUN_SPEED : aethervale::FMovementSim::WALK_SPEED)) * MetersToCm;
	const float ExpectedKeySpeed = bTranslating ? GaitSpeedCm : 0.0f;
	const float MeasuredSpeed = FMath::IsFinite(InstantSpeedCmPerSec) ? FMath::Max(InstantSpeedCmPerSec, 0.0f) : 0.0f;
	return FMath::Max(MeasuredSpeed, ExpectedKeySpeed);
}

void AAethervalePlayerCharacter::ApplyEquipment(const FAethervaleEquipmentLoadout& Loadout)
{
	if (CharacterRig)
	{
		CharacterRig->ApplyEquipment(Loadout);
	}
}

namespace
{
	const TCHAR* AethervaleUserSettingsSection = TEXT("/Script/AethervaleClient.AethervaleUserSettings");
	const TCHAR* MouseSensitivityConfigKey = TEXT("MouseSensitivityScale");
}

float AAethervalePlayerCharacter::ClampMouseSensitivityScale(float InScale)
{
	if (!FMath::IsFinite(InScale))
	{
		return DefaultMouseSensitivityScale;
	}
	return FMath::Clamp(InScale, MinMouseSensitivityScale, MaxMouseSensitivityScale);
}

float AAethervalePlayerCharacter::LoadMouseSensitivityScale()
{
	float Stored = DefaultMouseSensitivityScale;
	if (GConfig && !GGameUserSettingsIni.IsEmpty())
	{
		GConfig->GetFloat(AethervaleUserSettingsSection, MouseSensitivityConfigKey, Stored, GGameUserSettingsIni);
	}
	return ClampMouseSensitivityScale(Stored);
}

void AAethervalePlayerCharacter::SaveMouseSensitivityScale(float InScale)
{
	const float Clamped = ClampMouseSensitivityScale(InScale);
	if (GConfig && !GGameUserSettingsIni.IsEmpty())
	{
		GConfig->SetFloat(AethervaleUserSettingsSection, MouseSensitivityConfigKey, Clamped, GGameUserSettingsIni);
		GConfig->Flush(false, GGameUserSettingsIni);
	}
}

void AAethervalePlayerCharacter::SetMouseSensitivityScale(float InScale, bool bPersist)
{
	MouseSensitivityScale = ClampMouseSensitivityScale(InScale);
	if (bPersist)
	{
		SaveMouseSensitivityScale(MouseSensitivityScale);
	}
}
