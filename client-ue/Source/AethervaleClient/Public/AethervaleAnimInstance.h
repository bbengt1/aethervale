#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimInstance.h"
#include "AethervaleCharacterRigComponent.h"
#include "AethervaleAnimInstance.generated.h"

/**
 * C++ base Animation Instance for Aethervale skeletal character and creature rigs
 * (ADR-0013 Phase 12A).
 *
 * Drives Blueprint-readable locomotion, combat action, hit-react, and death state
 * variables from UAethervaleCharacterRigComponent (or directly in headless UE 5.9
 * automation tests without requiring cooked Animation Blueprints).
 */
UCLASS(Blueprintable, BlueprintType)
class AETHERVALECLIENT_API UAethervaleAnimInstance : public UAnimInstance
{
	GENERATED_BODY()

public:
	static constexpr float WalkThresholdCmPerSec = 25.0f;
	static constexpr float WalkReferenceSpeedCmPerSec = 250.0f;
	static constexpr float RunThresholdCmPerSec = 420.0f;
	static constexpr float RunReferenceSpeedCmPerSec = 700.0f;

	virtual void NativeUpdateAnimation(float DeltaSeconds) override;

	/** Deterministic state sync called by UAethervaleCharacterRigComponent and headless tests. */
	void AdvanceState(
		float DeltaSeconds,
		float InGroundSpeedCmPerSec,
		EAethervaleAnimState InAnimState,
		bool bInDead,
		float InActionAlpha,
		float InHitReactAlpha,
		float InDeathBlendAlpha,
		EAethervaleVisualArchetype InArchetype
	);

	/** Convenience standalone locomotion step for AnimBP preview or unit tests. */
	void StepLocomotionState(float DeltaSeconds, float InGroundSpeedCmPerSec, bool bInDead);

	/** Horizontal ground speed in UE cm/s (0 = Idle, 250 = Walk 2.5 m/s, 700 = Run 7.0 m/s). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	float GroundSpeedCmPerSec = 0.0f;

	/** Speed normalized against 7.0 m/s run speed (0.0 idle, ~0.36 walk, 1.0 run). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	float NormalizedSpeed = 0.0f;

	/** Accumulated animation time in seconds. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	float AnimElapsedTimeSec = 0.0f;

	/** Normalized one-shot attack/cast progress in [0, 1]. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	float ActionAlpha = 0.0f;

	/** Normalized additive hit-recoil alpha in [0, 1]. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	float HitReactAlpha = 0.0f;

	/** Normalized death collapse blend in [0, 1]. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	float DeathBlendAlpha = 0.0f;

	/** Current authoritative animation state. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	EAethervaleAnimState AnimState = EAethervaleAnimState::Idle;

	/** Owning character or creature visual archetype. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	EAethervaleVisualArchetype VisualArchetype = EAethervaleVisualArchetype::PlayerWarrior;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	bool bIsMoving = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	bool bIsRunning = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	bool bIsAttacking = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	bool bIsCasting = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	bool bIsHitReacting = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	bool bIsDead = false;

	/** Phase 12C behavior state mirrored from the rig for Animation Blueprint graphs. */
	void SyncBehaviorState(
		EAethervaleEmote InEmote,
		EAethervaleIdleVariation InIdleVariation,
		EAethervaleGesture InGesture,
		float InFacingYawOffsetDeg
	);

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	EAethervaleEmote ActiveEmote = EAethervaleEmote::None;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	EAethervaleIdleVariation ActiveIdleVariation = EAethervaleIdleVariation::None;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	EAethervaleGesture ActiveGesture = EAethervaleGesture::None;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale|Animation")
	float FacingYawOffsetDeg = 0.0f;
};
