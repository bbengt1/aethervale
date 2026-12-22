#include "AethervaleAnimInstance.h"

#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"

void UAethervaleAnimInstance::NativeUpdateAnimation(float DeltaSeconds)
{
	Super::NativeUpdateAnimation(DeltaSeconds);

	const float ClampedDt = FMath::Max(0.0f, DeltaSeconds);
	AnimElapsedTimeSec += ClampedDt;

	// If no UAethervaleCharacterRigComponent is driving us directly (e.g. editor preview),
	// derive basic locomotion speed from the owning pawn velocity.
	if (const AActor* OwnerActor = GetOwningActor())
	{
		if (OwnerActor->FindComponentByClass<UAethervaleCharacterRigComponent>() == nullptr)
		{
			const FVector Velocity = OwnerActor->GetVelocity();
			const float HorizSpeed = FVector(Velocity.X, Velocity.Y, 0.0f).Size();
			StepLocomotionState(ClampedDt, HorizSpeed, bIsDead);
		}
	}
}

void UAethervaleAnimInstance::AdvanceState(
	float DeltaSeconds,
	float InGroundSpeedCmPerSec,
	EAethervaleAnimState InAnimState,
	bool bInDead,
	float InActionAlpha,
	float InHitReactAlpha,
	float InDeathBlendAlpha,
	EAethervaleVisualArchetype InArchetype)
{
	const float ClampedDt = FMath::Max(0.0f, DeltaSeconds);
	AnimElapsedTimeSec += ClampedDt;

	VisualArchetype = InArchetype;
	GroundSpeedCmPerSec = FMath::Max(0.0f, InGroundSpeedCmPerSec);
	NormalizedSpeed = FMath::Clamp(GroundSpeedCmPerSec / RunReferenceSpeedCmPerSec, 0.0f, 1.25f);
	bIsDead = bInDead;
	AnimState = bIsDead ? EAethervaleAnimState::Death : InAnimState;

	if (bIsDead)
	{
		bIsMoving = false;
		bIsRunning = false;
		bIsAttacking = false;
		bIsCasting = false;
		ActionAlpha = 0.0f;
		HitReactAlpha = 0.0f;
		bIsHitReacting = false;
		DeathBlendAlpha = FMath::Clamp(InDeathBlendAlpha, 0.0f, 1.0f);
		return;
	}

	bIsMoving = (GroundSpeedCmPerSec >= WalkThresholdCmPerSec);
	bIsRunning = (GroundSpeedCmPerSec >= RunThresholdCmPerSec);
	bIsAttacking = (AnimState == EAethervaleAnimState::Attack);
	bIsCasting = (AnimState == EAethervaleAnimState::Cast);
	ActionAlpha = (bIsAttacking || bIsCasting) ? FMath::Clamp(InActionAlpha, 0.0f, 1.0f) : 0.0f;
	HitReactAlpha = FMath::Clamp(InHitReactAlpha, 0.0f, 1.0f);
	bIsHitReacting = (HitReactAlpha > KINDA_SMALL_NUMBER);
	DeathBlendAlpha = 0.0f;
}

void UAethervaleAnimInstance::StepLocomotionState(float DeltaSeconds, float InGroundSpeedCmPerSec, bool bInDead)
{
	const float Speed = FMath::Max(0.0f, InGroundSpeedCmPerSec);
	const float NextDeathAlpha = bInDead
		? FMath::Clamp(DeathBlendAlpha + FMath::Max(0.0f, DeltaSeconds) * 2.5f, 0.0f, 1.0f)
		: 0.0f;

	EAethervaleAnimState DerivedState = EAethervaleAnimState::Idle;
	if (bInDead)
	{
		DerivedState = EAethervaleAnimState::Death;
	}
	else if (Speed >= RunThresholdCmPerSec)
	{
		DerivedState = EAethervaleAnimState::Run;
	}
	else if (Speed >= WalkThresholdCmPerSec)
	{
		DerivedState = EAethervaleAnimState::Walk;
	}

	AdvanceState(
		DeltaSeconds,
		Speed,
		DerivedState,
		bInDead,
		0.0f,
		0.0f,
		NextDeathAlpha,
		VisualArchetype
	);
}

void UAethervaleAnimInstance::SyncBehaviorState(
	EAethervaleEmote InEmote,
	EAethervaleIdleVariation InIdleVariation,
	EAethervaleGesture InGesture,
	float InFacingYawOffsetDeg)
{
	ActiveEmote = InEmote;
	ActiveIdleVariation = InIdleVariation;
	ActiveGesture = InGesture;
	FacingYawOffsetDeg = InFacingYawOffsetDeg;
}
