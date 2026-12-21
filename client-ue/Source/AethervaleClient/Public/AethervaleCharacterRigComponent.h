#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "AethervaleCharacterRigComponent.generated.h"

class UStaticMesh;
class UStaticMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class USkeletalMeshComponent;

UENUM(BlueprintType)
enum class EAethervaleVisualArchetype : uint8
{
	PlayerWarrior,
	PlayerMage,
	PlayerCleric,
	NpcTrainingDummy,
	NpcTimberWolf,
	NpcWildBoar,
	NpcQuestGiver,
	NpcVendor
};

UENUM(BlueprintType)
enum class EAethervaleAnimState : uint8
{
	Idle,
	Walk,
	Run,
	Attack,
	Cast,
	Death
};

/**
 * Modular articulated 3D character & creature rig with movement/combat/death animation
 * state machine and null-safe optional SkeletalMesh asset override support (ADR-0010 Phase 9A).
 */
UCLASS(ClassGroup = (Aethervale), meta = (BlueprintSpawnableComponent))
class AETHERVALECLIENT_API UAethervaleCharacterRigComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UAethervaleCharacterRigComponent();

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Resolve deterministic visual archetype from entity metadata and display name fallback. */
	static EAethervaleVisualArchetype ResolveVisualArchetype(
		const FString& EntityKind,
		const FString& Archetype,
		const FString& ClassId,
		const FString& DisplayName
	);

	/** Optional cooked SkeletalMesh soft-object path if an external asset pack is imported. */
	static FString GetOptionalSkeletalMeshAssetPath(EAethervaleVisualArchetype InArchetype);

	/** Recommended nameplate Z offset relative to the owning capsule center. */
	static float GetRecommendedNameplateOffsetZ(EAethervaleVisualArchetype InArchetype);

	/** Build or rebuild the articulated rig for the specified archetype and palette indices. */
	void ConfigureVisual(
		EAethervaleVisualArchetype InArchetype,
		int32 InPrimaryColor,
		int32 InAccentColor,
		float CapsuleHalfHeightCm = 88.0f
	);

	/** Update horizontal locomotion speed (cm/s) for Idle/Walk/Run transitions. */
	void SetHorizontalSpeedCmPerSec(float SpeedCmPerSec);

	/** Trigger a one-shot Attack or Cast combat animation. */
	void TriggerCombatAction(bool bIsSpellCast);

	/** Trigger a short additive hit recoil (or damped spring wobble on Training Dummy). */
	void TriggerHitReact();

	/** Transition into or out of Death pose. */
	void SetDead(bool bInDead);

	/** Advance animation state & joint transforms deterministically (also used by headless tests). */
	void UpdateAnimation(float DeltaSeconds, float HorizontalSpeedCmPerSec);

	EAethervaleVisualArchetype GetVisualArchetype() const { return VisualArchetype; }
	EAethervaleAnimState GetAnimState() const { return CurrentAnimState; }
	int32 GetBuiltPartCount() const { return BuiltParts.Num(); }
	bool IsDead() const { return bIsDead; }

private:
	void ClearBuiltParts();
	void BuildHumanoidRig(EAethervaleVisualArchetype InArchetype);
	void BuildTrainingDummyRig();
	void BuildTimberWolfRig();
	void BuildWildBoarRig();

	USceneComponent* CreateJoint(const TCHAR* Name, USceneComponent* Parent, const FVector& RelLoc);
	UStaticMeshComponent* AddPart(
		const TCHAR* Name,
		USceneComponent* Parent,
		UStaticMesh* Mesh,
		const FVector& RelLoc,
		const FRotator& RelRot,
		const FVector& RelScale,
		const FLinearColor& Color,
		bool bTrackAsPrimaryTint = false
	);
	void CacheEngineAssets();
	void RefreshDeathTint();
	void ApplyHumanoidPose(float TimeSec, float SpeedNorm);
	void ApplyQuadrupedPose(float TimeSec, float SpeedNorm);
	void ApplyTrainingDummyPose(float TimeSec);

	EAethervaleVisualArchetype VisualArchetype = EAethervaleVisualArchetype::PlayerWarrior;
	EAethervaleAnimState CurrentAnimState = EAethervaleAnimState::Idle;

	int32 PrimaryColorIndex = 0;
	int32 AccentColorIndex = 3;
	float GroundOffsetZ = -88.0f;

	float CurrentSpeedCmPerSec = 0.0f;
	float AnimTimeSec = 0.0f;
	float ActionTimerSec = 0.0f;
	float ActionDurationSec = 0.45f;
	bool bActionIsCast = false;
	float HitReactTimerSec = 0.0f;
	float DeathBlendAlpha = 0.0f;
	bool bIsDead = false;
	bool bBuiltOnce = false;

	// Shared engine primitive references (softly loaded with null checks)
	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> CubeMesh;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> CylinderMesh;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> SphereMesh;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> ConeMesh;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> BaseMaterial;

	// Optional external skeletal mesh if present in /Game/Characters/
	UPROPERTY(Transient)
	TObjectPtr<USkeletalMeshComponent> OptionalSkeletalMesh;

	// Joint hierarchy for procedural animation
	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> PelvisPivot;

	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> TorsoPivot;

	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> HeadPivot;

	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> CapeOrTailPivot;

	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> LeftShoulderPivot;

	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> RightShoulderPivot;

	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> LeftHipPivot;

	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> RightHipPivot;

	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> FrontLeftLegPivot;

	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> FrontRightLegPivot;

	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> BackLeftLegPivot;

	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> BackRightLegPivot;

	FVector PelvisRestLoc = FVector::ZeroVector;

	UPROPERTY(Transient)
	TArray<TObjectPtr<USceneComponent>> BuiltParts;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> DynamicMaterials;

	TArray<FLinearColor> OriginalMaterialColors;
};
