#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "CollisionWorld.h"
#include "HeightmapSampler.h"
#include "MovementSim.h"
#include "ZoneLinks.h"
#include "AethervaleClientTypes.h"
#include "AethervalePlayerCharacter.generated.h"

class USpringArmComponent;
class UCameraComponent;
class UAethervaleCharacterRigComponent;
class AAethervaleZonePropsActor;

DECLARE_DELEGATE_SixParams(
	FAethervaleMoveInputDelegate,
	uint32 /*Seq*/,
	int32 /*Forward*/,
	int32 /*Strafe*/,
	int32 /*Turn*/,
	double /*YawRad*/,
	bool /*bRun*/
);

/**
 * Local player character with WoW-style third-person spring-arm camera
 * (LMB orbit, RMB steer, scroll zoom), 20 Hz MoveInput prediction,
 * authoritative server reconciliation via AethervaleCore::FMovementPredictor,
 * and modular articulated fantasy rig/animations (ADR-0010 Phase 9A).
 */
UCLASS()
class AETHERVALECLIENT_API AAethervalePlayerCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	AAethervalePlayerCharacter();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	void SetHeightmapSampler(const aethervale::FHeightmapSampler* InSampler);
	/** Loads the zone's prop colliders for local prediction (ADR-0022). */
	void LoadZoneCollision(int32 ZoneId);
	void ApplyWorldObjectCollision(const FAethervaleWorldObjectEntry& Entry);
	aethervale::FCollisionWorld& GetCollisionWorld() { return CollisionWorld; }
	const aethervale::FZoneLinks& GetZoneLinks() const { return ZoneLinks; }
	void SetInputActive(bool bActive);
	void ApplyCharacterAppearance(const FString& ClassId, int32 PrimaryColor, int32 AccentColor);
	void UpdateAliveState(bool bAlive);
	void UpdateSeatedState(bool bSeated);
	void TriggerCombatAnimation(bool bIsSpellCast);
	void TriggerHitReact();
	/** Apply server-confirmed equipment from InventorySync (ADR-0013 §2.3). */
	void ApplyEquipment(const FAethervaleEquipmentLoadout& Loadout);
	UAethervaleCharacterRigComponent* GetCharacterRig() const { return CharacterRig; }
	void ResetAuthoritativeState(const FVector& WirePos, double WireYawRad);
	void ReconcileFromSnapshot(uint32 AckSeq, const FVector& AuthWirePos, double AuthWireYawRad);

	FVector GetPredictedWirePosition() const;
	double GetPredictedWireYawRad() const;

	/** Tighter WoW-style base mouse drag sensitivity (degrees per UE GetInputMouseDelta unit). */
	static constexpr float MouseYawDegPerDelta = 2.0f;
	static constexpr float MousePitchDegPerDelta = 1.4f;
	static constexpr float MinMouseSensitivityScale = 0.25f;
	static constexpr float MaxMouseSensitivityScale = 3.0f;
	static constexpr float DefaultMouseSensitivityScale = 1.0f;

	/** Clamp, load, and save user mouse sensitivity multiplier in GameUserSettings.ini. */
	static float ClampMouseSensitivityScale(float InScale);
	static float LoadMouseSensitivityScale();
	static void SaveMouseSensitivityScale(float InScale);
	float GetMouseSensitivityScale() const { return MouseSensitivityScale; }
	void SetMouseSensitivityScale(float InScale, bool bPersist = true);

	/** Maps raw key/mouse state into movement axes (E is reserved for loot; chat focus suppresses all movement). */
	static void ComputeMovementInput(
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
		int32& OutTurn);

	/**
	 * Issue #186: target horizontal speed (cm/s) the local character feeds to its locomotion animation.
	 * While translating, the measured speed is floored at the gait's shared movement speed
	 * (FMovementSim::RUN_SPEED or WALK_SPEED, m/s, converted to cm/s) so the clip doesn't stall
	 * between 20 Hz simulation steps. Walk mode floors at WALK_SPEED (250 cm/s), below the rig's
	 * run threshold, so walking forward, backward, or strafing plays the walk clip.
	 */
	static float ComputeLocomotionAnimTargetSpeedCm(float InstantSpeedCmPerSec, bool bTranslating, bool bRunEnabled);

	FAethervaleMoveInputDelegate OnMoveInputReady;

protected:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera")
	TObjectPtr<USpringArmComponent> CameraBoom;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Camera")
	TObjectPtr<UCameraComponent> FollowCamera;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Visual")
	TObjectPtr<UAethervaleCharacterRigComponent> CharacterRig;

private:
	friend struct FAethervaleKingsmarketCameraTestAccess;
	void UpdateWoWCamera(float DeltaSeconds, bool bIsMoving);
	void UpdateIndoorCamera(float DeltaSeconds);
	void SyncActorToVisualPose();

	TWeakObjectPtr<AAethervaleZonePropsActor> CameraZoneProps;

	const aethervale::FHeightmapSampler* HeightmapSampler = nullptr;
	aethervale::FMovementPredictor Predictor;
	aethervale::FCollisionWorld CollisionWorld;
	aethervale::FZoneLinks ZoneLinks;
	bool bZoneLinksLoaded = false;
	aethervale::FLocalMovementSmoother VisualSmoother;

	bool bInputActive = false;
	bool bRunEnabled = true;
	bool bWasTranslatingLastFrame = false;
	uint32 NextInputSeq = 0;
	float MoveTickAccumulator = 0.0f;

	FVector LastActorWorldPos = FVector::ZeroVector;
	bool bHasLastActorWorldPos = false;
	float SmoothedHorizontalSpeedCm = 0.0f;

	double CharYawRad = 0.0;
	float CameraYawOffsetDeg = 0.0f;
	float CameraPitchDeg = -22.0f;
	float TargetZoomCm = 600.0f;
	/** User zoom before indoor constraints; TargetArmLength is the resulting camera distance. */
	float SmoothedCameraZoomCm = 600.0f;
	bool bCameraRestricted = false;
	float MouseSensitivityScale = DefaultMouseSensitivityScale;
};
