#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "AethervaleClientTypes.h"
#include "AethervaleCharacterRigComponent.generated.h"

class UStaticMesh;
class UStaticMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class USkeletalMesh;
class USkeletalMeshComponent;
class UAethervaleAnimInstance;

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

/** Resolved equipment visual for one item_id (ADR-0013 §2.2). */
UENUM(BlueprintType)
enum class EAethervaleEquipmentVisual : uint8
{
	None,
	IronBroadsword,
	DirewolfFangBlade,
	ApprenticeAshStaff,
	RunedFrostStaff,
	SanctifiedMace,
	SunsteelWarhammer,
	BoarhideHelm,
	WolfhideJerkin,
	AetherCharm,
	Unknown
};

/** Player emotes carried as zone chat slash commands (ADR-0013 §3.2). */
UENUM(BlueprintType)
enum class EAethervaleEmote : uint8
{
	None,
	Wave,
	Cheer,
	Bow,
	Sit,
	Dance
};

/** Idle variations and friendly-NPC ambient actions (ADR-0013 §3.1, §3.3). */
UENUM(BlueprintType)
enum class EAethervaleIdleVariation : uint8
{
	None,
	WeightShift,
	LookAround,
	Stretch,
	Sniff,
	HeadShake,
	EarFlick,
	Salute,
	TendWares
};

/** Short one-shot reactions (ADR-0013 §3.4). */
UENUM(BlueprintType)
enum class EAethervaleGesture : uint8
{
	None,
	Loot,
	Interact,
	Nod
};

UENUM(BlueprintType)
enum class EAethervaleRigRenderMode : uint8
{
	Procedural,
	Skeletal
};

/**
 * Modular articulated 3D character & creature rig with movement/combat/death animation
 * state machine and null-safe optional SkeletalMesh asset override support (ADR-0010 Phase 9A).
 */
UCLASS()
class AETHERVALECLIENT_API UAethervaleSkeletalMeshComponent : public USkeletalMeshComponent
{
	GENERATED_BODY()

public:
	/** Commit edits made to GetEditableComponentSpaceTransforms() into the active read buffer. */
	void CommitEditableComponentSpaceTransforms()
	{
		bNeedToFlipSpaceBaseBuffers = true;
		FinalizeBoneTransform();
		MarkRenderDynamicDataDirty();
		UpdateChildTransforms();
	}
};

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

	/** Canonical ADR-0017 Fab slot id for a visual archetype (empty if none). */
	static FString GetFabSlotIdForArchetype(EAethervaleVisualArchetype InArchetype);

	/** True when the active skeletal mesh came from a Tier 1 local Fab binding. */
	bool IsUsingLocalFabRig() const { return bUsingLocalFabRig; }

	/** Optional Animation Blueprint class path paired with the skeletal mesh (ADR-0013 Phase 12A). */
	static FString GetOptionalAnimBlueprintAssetPath(EAethervaleVisualArchetype InArchetype);

	/** Optional shared USkeleton asset path for the archetype family (ADR-0013 Phase 12A). */
	static FString GetOptionalSkeletonAssetPath(EAethervaleVisualArchetype InArchetype);

	/** Atomic fallback gate: skeletal path activates ONLY when mesh, skeleton, and AnimBP all load cleanly. */
	static bool ShouldUseSkeletalPath(const USkeletalMesh* LoadedMesh, const UClass* LoadedAnimBpClass);

	/** Recommended nameplate Z offset relative to the owning capsule center. */
	static float GetRecommendedNameplateOffsetZ(EAethervaleVisualArchetype InArchetype);

	/** Instance nameplate Z offset relative to the owning capsule center (accounts for skeletal mesh bounds). */
	float GetNameplateOffsetZ() const;

	/** Build or rebuild the articulated rig for the specified archetype and palette indices. */
	void ConfigureVisual(
		EAethervaleVisualArchetype InArchetype,
		int32 InPrimaryColor,
		int32 InAccentColor,
		float CapsuleHalfHeightCm = 88.0f
	);

	/** Tests that assert procedural-rig behavior call this before ConfigureVisual so installed packs do not switch the rig to skeletal. */
	void SetForceProceduralRig(bool bForce) { bForceProceduralRig = bForce; }

	/** Update horizontal locomotion speed (cm/s) for Idle/Walk/Run transitions. */
	void SetHorizontalSpeedCmPerSec(float SpeedCmPerSec);

	/** True while the character is translating opposite its facing (walking backward). */
	void SetMovingBackward(bool bBackward) { bMovingBackward = bBackward; }

	/** Trigger a one-shot Attack or Cast combat animation. */
	void TriggerCombatAction(bool bIsSpellCast);

	/** Trigger a short additive hit recoil (or damped spring wobble on Training Dummy). */
	void TriggerHitReact();

	/** Transition into or out of Death pose. */
	void SetDead(bool bInDead);

	/** v0.8 authoritative posture sync (EntitySnapshot.posture == "seated", ADR-0018). */
	void SetSeated(bool bInSeated);
	bool IsSeated() const { return bIsAuthoritativeSeated; }

	/** Advance animation state & joint transforms deterministically (also used by headless tests). */
	void UpdateAnimation(float DeltaSeconds, float HorizontalSpeedCmPerSec);

	/** Map a canonical item_id to its equipment visual (empty string => None, unrecognized => Unknown). */
	static EAethervaleEquipmentVisual ResolveEquipmentVisual(const FString& ItemId);

	/** Class-default weapon visual shown while remote equipment data is unknown. */
	static EAethervaleEquipmentVisual GetClassDefaultWeaponVisual(EAethervaleVisualArchetype InArchetype);

	/**
	 * Apply a server-confirmed equipment loadout (ADR-0013 §2.3/§2.4). Idempotent.
	 * Empty slots render nothing (bare hands for weapon). Unknown item_ids are ignored with a warning.
	 */
	void ApplyEquipment(const FAethervaleEquipmentLoadout& Loadout);

	/** Revert to class-default gear (remote player whose equipment is unknown). */
	void ApplyClassDefaultEquipment();

	bool HasKnownEquipment() const { return bEquipmentKnown; }
	EAethervaleEquipmentVisual GetVisibleWeaponVisual() const { return VisibleWeapon; }
	bool IsHeadEquipmentVisible() const { return bHeadEquipmentVisible; }
	bool IsChestEquipmentVisible() const { return bChestEquipmentVisible; }
	bool IsTrinketEquipmentVisible() const { return bTrinketEquipmentVisible; }
	int32 GetEquipmentComponentCount() const { return EquipmentComponents.Num(); }

	// --- Phase 12C behavior & life polish (ADR-0013 §3) ---

	/** Parse a chat line as an emote command (trimmed, case-insensitive). Unknown text => None. */
	static EAethervaleEmote ParseEmoteCommand(const FString& Text);

	/** WoW-style emote chat line, e.g. "Brent waves." Empty for None. */
	static FString FormatEmoteLine(const FString& SenderName, EAethervaleEmote Emote);

	static bool IsPersistentEmote(EAethervaleEmote Emote);

	/** Seed idle-variation timing per entity so behavior is deterministic in tests. */
	void SetBehaviorSeed(int64 EntityId);

	/** Play an emote. Ignored while dead or mid Attack/Cast. */
	void PlayEmote(EAethervaleEmote Emote);
	void CancelEmote();

	void TriggerGesture(EAethervaleGesture Gesture);

	/** Friendly NPC: smoothly turn to face a world location (cosmetic; the actor never moves). */
	void BeginFaceTarget(const FVector& WorldLocation);
	void UpdateFaceTarget(const FVector& WorldLocation);
	void EndFaceTarget();

	/**
	 * M19.1 item 5 (ADR-0022 section 6): quest givers and vendors idle normally unless engaged
	 * with the local player, in which case they play the talking loop.
	 */
	void SetTalkingEngaged(bool bEngaged) { bTalkingEngaged = bEngaged; }
	bool IsTalkingEngaged() const { return bTalkingEngaged; }

	EAethervaleEmote GetActiveEmote() const { return ActiveEmote; }
	EAethervaleIdleVariation GetActiveIdleVariation() const { return ActiveIdleVariation; }
	EAethervaleGesture GetActiveGesture() const { return ActiveGesture; }
	float GetNextIdleVariationDelaySec() const { return NextIdleVariationDelaySec; }
	int32 GetIdleVariationCount() const { return IdleVariationCount; }
	bool IsFacingTarget() const { return bFacingTarget; }
	float GetFacingYawOffsetDeg() const { return FacingYawOffsetDeg; }

	/** Procedural-rig pose probes for direction tests. Pitch is degrees; negative torso pitch leans forward. */
	float GetProceduralTorsoPitchDeg() const;
	float GetProceduralHeadPitchDeg() const;
	float GetProceduralLeftHipPitchDeg() const;
	float GetProceduralLeftKneePitchDeg() const;
	/** Left lower-leg direction in this rig's space. Straight down is (0, 0, -1). */
	FVector GetLeftLowerLegDirection() const;

	/** Component-space relative yaw offset (degrees) to align an imported skeletal rig's forward axis with UE +X. */
	static float GetSkeletalMeshForwardYawOffsetDeg(EAethervaleVisualArchetype InArchetype);

	/** Target standing height (cm) for creature skeletal meshes, or 0.0f when no bounds normalization applies. */
	static float GetTargetCreatureHeightCm(EAethervaleVisualArchetype InArchetype);

	/** Computes uniform scale to normalize a creature skeletal mesh's imported full height to its archetype target. */
	static float ComputeCreatureMeshScale(EAethervaleVisualArchetype InArchetype, float ImportedBoundsHeightCm);

	/** Attempt to activate the skeletal rig atomically; returns false and leaves procedural fallback intact on partial/missing assets. */
	bool TryActivateLocalFabSkeletalRig(EAethervaleVisualArchetype InArchetype);
	bool TryActivateSkeletalRig(USkeletalMesh* LoadedMesh, UClass* LoadedAnimBpClass);

	EAethervaleVisualArchetype GetVisualArchetype() const { return VisualArchetype; }
	EAethervaleAnimState GetAnimState() const { return CurrentAnimState; }
	EAethervaleRigRenderMode GetRenderMode() const { return RenderMode; }
	bool IsUsingSkeletalMesh() const { return RenderMode == EAethervaleRigRenderMode::Skeletal && OptionalSkeletalMesh != nullptr; }
	USkeletalMeshComponent* GetOptionalSkeletalMeshComponent() const { return OptionalSkeletalMesh; }
	const FString& GetPlayingSkeletalClip() const { return PlayingSkeletalClip; }
	class UPoseableMeshComponent* GetSkeletalPoseOverlay() const { return SkeletalPoseOverlay; }

	/**
	 * Clip the skeletal rig should play for the current locomotion, combat, hit, or loot state.
	 * Returns an empty string when this archetype has no matching imported clip.
	 * bOutLoop is true for idle, walk, and run.
	 */
	static FString GetSkeletalClipAssetPath(
		EAethervaleVisualArchetype InArchetype,
		EAethervaleAnimState InState,
		bool bInDead,
		bool bInHitReact,
		EAethervaleGesture InGesture,
		bool& bOutLoop,
		EAethervaleEmote InEmote = EAethervaleEmote::None,
		bool bInTalkingEngaged = false);
	int32 GetBuiltPartCount() const { return BuiltParts.Num(); }

	// --- M19.1 item 2: locomotion play rate matched to ground speed ---

	/** Play-rate clamp so matched clips never look silly (slow motion or frantic). */
	static constexpr float MinLocomotionPlayRate = 0.5f;
	static constexpr float MaxLocomotionPlayRate = 1.5f;

	/**
	 * Authored ground speed (cm/s) of the locomotion clip this archetype plays for InState, at the
	 * scale the rig draws it. UAL1 values come from the root-motion versions of the clips
	 * (UAL1_StandardWalk_Loop 1.3 m / 1.333 s, UAL1_StandardJog_Fwd_Loop 5.0 m / 0.933 s).
	 * Creature clips are in place, so their values come from the planted-foot backward speed in the
	 * source glTF, multiplied by the rig's creature mesh scale (target height / imported height).
	 * Backpedaling plays the walk clip in reverse, so it uses the walk reference speed.
	 */
	static float GetLocomotionClipReferenceSpeedCm(EAethervaleVisualArchetype InArchetype, EAethervaleAnimState InState);

	/**
	 * Unsigned play rate = ground speed / clip reference speed, clamped to [MinLocomotionPlayRate,
	 * MaxLocomotionPlayRate]. Returns 1 when the reference speed is not positive or inputs are invalid.
	 */
	static float ComputeLocomotionPlayRate(float GroundSpeedCmPerSec, float ReferenceSpeedCmPerSec);

	/**
	 * Signed play rate for the clip currently shown: the matched rate for walk/run while alive and not
	 * in a combat action or hit react, negative when backpedaling on the reversed walk clip, else 1
	 * (or -1 for a reversed walk outside locomotion matching).
	 */
	float ComputeCurrentLocomotionPlayRate() const;
	bool IsDead() const { return bIsDead; }

	/** Distance-based animation update rate (ADR-0020). 0 restores full rate and cloth simulation. */
	void SetFarAnimationInterval(float IntervalSec);
	float GetFarAnimationInterval() const { return FarAnimIntervalSec; }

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
	void ApplyPaletteTintToSkeletalMesh();
	void BuildProceduralEquipmentParts();
	void BuildSkeletalEquipmentParts();
	UStaticMeshComponent* AddEquipmentPart(
		const TCHAR* Name,
		USceneComponent* Parent,
		FName SocketName,
		UStaticMesh* Mesh,
		const FVector& RelLoc,
		const FRotator& RelRot,
		const FVector& RelScale,
		const FLinearColor& Color,
		TArray<TObjectPtr<UStaticMeshComponent>>& Group
	);
	void RefreshEquipmentVisuals();
	void ClearEquipmentComponents();
	void RefreshDeathTint();
	void ApplyHumanoidPose(float TimeSec, float SpeedNorm);
	void ApplyQuadrupedPose(float TimeSec, float SpeedNorm);
	void ApplyTrainingDummyPose(float TimeSec);
	void UpdateBehavior(float DeltaSeconds);
	void ApplyBehaviorOverlay();
	void UpdateSkeletalPlayback();
	void SetupSkeletalPoseOverlay(USkeletalMesh* LoadedMesh);
	void BuildUniversalOutfitParts();

	/** Keep modular outfit pieces on the same clip, time, and play rate as the body. */
	void ApplySkeletalBehaviorOverlay();
	bool ShouldApplyUniversalBoneOverlay() const;
	void OnUniversalBoneTransformsFinalized();
	void ApplyUniversalBoneOverlay();
	void UpdateFacing(float DeltaSeconds);
	EAethervaleIdleVariation PickIdleVariation();

	EAethervaleVisualArchetype VisualArchetype = EAethervaleVisualArchetype::PlayerWarrior;
	EAethervaleAnimState CurrentAnimState = EAethervaleAnimState::Idle;
	EAethervaleRigRenderMode RenderMode = EAethervaleRigRenderMode::Procedural;

	bool bEquipmentKnown = false;
	FAethervaleEquipmentLoadout CurrentEquipment;
	EAethervaleEquipmentVisual VisibleWeapon = EAethervaleEquipmentVisual::None;
	bool bHeadEquipmentVisible = false;
	bool bChestEquipmentVisible = false;
	bool bTrinketEquipmentVisible = false;

	int32 PrimaryColorIndex = 0;
	int32 AccentColorIndex = 3;
	float GroundOffsetZ = -88.0f;

	float CurrentSpeedCmPerSec = 0.0f;
	bool bMovingBackward = false;
	float AnimTimeSec = 0.0f;
	float ActionTimerSec = 0.0f;
	float ActionDurationSec = 0.45f;
	bool bActionIsCast = false;
	float HitReactTimerSec = 0.0f;
	float DeathBlendAlpha = 0.0f;
	bool bIsDead = false;
	bool bIsAuthoritativeSeated = false;
	bool bBuiltOnce = false;
	bool bForceProceduralRig = false;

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

	/** Visible copy of the skeletal pose, so emotes and idle variations can offset bones. */
	UPROPERTY(Transient)
	TObjectPtr<class UPoseableMeshComponent> SkeletalPoseOverlay;

	FString PlayingSkeletalClip;
	FDelegateHandle UniversalOverlayDelegateHandle;
	bool bApplyingUniversalOverlay = false;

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
	TObjectPtr<USceneComponent> LeftKneePivot;

	UPROPERTY(Transient)
	TObjectPtr<USceneComponent> RightKneePivot;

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

	// Equipment visuals (ADR-0013 Phase 12B), grouped by resolved visual.
	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> SwordParts;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> StaffParts;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> MaceParts;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> HammerParts;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> HelmParts;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> JerkinParts;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> CharmParts;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> EquipmentComponents;

	// Parallel to the group arrays: material index into DynamicMaterials for tint swaps (-1 if none).
	TArray<int32> SwordMaterialIndices;
	TArray<int32> StaffMaterialIndices;

	TArray<FLinearColor> OriginalMaterialColors;

	// Phase 12C behavior state
	FRandomStream BehaviorRng;
	bool bBehaviorSeeded = false;
	float IdleElapsedSec = 0.0f;
	float NextIdleVariationDelaySec = 9.0f;
	EAethervaleIdleVariation ActiveIdleVariation = EAethervaleIdleVariation::None;
	float IdleVariationTimerSec = 0.0f;
	float IdleVariationDurationSec = 2.4f;
	int32 IdleVariationCount = 0;
	int32 AmbientStep = 0;
	EAethervaleEmote ActiveEmote = EAethervaleEmote::None;
	float EmoteTimeSec = 0.0f;
	EAethervaleGesture ActiveGesture = EAethervaleGesture::None;
	float GestureTimerSec = 0.0f;
	float GestureDurationSec = 0.8f;
	bool bFacingTarget = false;
	bool bTalkingEngaged = false;
	FVector FaceTargetWorld = FVector::ZeroVector;
	float FacingYawOffsetDeg = 0.0f;
	float FarAnimIntervalSec = 0.0f;
	float FarAnimAccumSec = 0.0f;
	bool bSavedUro = false;
	TWeakObjectPtr<USkeletalMeshComponent> FarAnimMesh;
	bool bUsingLocalFabRig = false;
	bool bFabHasDeathAnim = false;
	float FabBaseYawDeg = 0.0f;
	float FabBaseZOffsetCm = 0.0f;
	FString ActiveFabSlotId;
};
