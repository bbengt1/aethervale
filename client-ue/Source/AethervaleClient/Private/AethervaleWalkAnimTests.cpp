#include "Misc/AutomationTest.h"

#include "AethervaleCharacterRigComponent.h"
#include "AethervalePlayerCharacter.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "MovementSim.h"

#if WITH_DEV_AUTOMATION_TESTS

// Issue #186: the local player played the run clip while walking. The walk-mode floor on the
// animation speed was 320 cm/s, above the rig's 300 cm/s run threshold (lowered in #135).
// These tests use the shared movement speeds and let the rig itself decide Walk vs Run, so a
// later change to either the speeds or the threshold makes them fail.
namespace
{
	constexpr float AethervaleMetersToCm = 100.0f;

	UAethervaleCharacterRigComponent* SpawnWalkAnimTestRig(AActor* Owner)
	{
		UAethervaleCharacterRigComponent* Rig = NewObject<UAethervaleCharacterRigComponent>(Owner);
		Rig->SetForceProceduralRig(true);
		Rig->RegisterComponent();
		Rig->ConfigureVisual(EAethervaleVisualArchetype::PlayerWarrior, 0, 0, 88.0f);
		return Rig;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleWalkAnimSpeedFloorTest, "Aethervale.Locomotion.WalkModeAnimSpeedBelowRunThreshold",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleWalkAnimSpeedFloorTest::RunTest(const FString& Parameters)
{
	using aethervale::FMovementSim;
	const float WalkCm = static_cast<float>(FMovementSim::WALK_SPEED) * AethervaleMetersToCm;
	const float RunCm = static_cast<float>(FMovementSim::RUN_SPEED) * AethervaleMetersToCm;
	const float BackpedalCm = static_cast<float>(FMovementSim::BACKPEDAL_SPEED) * AethervaleMetersToCm;

	// Pure target-speed computation.
	const float WalkFromRest = AAethervalePlayerCharacter::ComputeLocomotionAnimTargetSpeedCm(0.0f, true, false);
	const float WalkAtSpeed = AAethervalePlayerCharacter::ComputeLocomotionAnimTargetSpeedCm(WalkCm, true, false);
	const float RunFromRest = AAethervalePlayerCharacter::ComputeLocomotionAnimTargetSpeedCm(0.0f, true, true);
	const float RunAtSpeed = AAethervalePlayerCharacter::ComputeLocomotionAnimTargetSpeedCm(RunCm, true, true);
	const float Idle = AAethervalePlayerCharacter::ComputeLocomotionAnimTargetSpeedCm(0.0f, false, false);

	TestEqual(TEXT("Walk mode floors at the shared walk speed"), WalkFromRest, WalkCm);
	TestEqual(TEXT("Walk mode at walk speed stays at the shared walk speed"), WalkAtSpeed, WalkCm);
	TestEqual(TEXT("Run mode floors at the shared run speed"), RunFromRest, RunCm);
	TestEqual(TEXT("Run mode at run speed stays at the shared run speed"), RunAtSpeed, RunCm);
	TestEqual(TEXT("Not translating and not moving gives zero"), Idle, 0.0f);
	// A measured speed above the gait floor (e.g. a reconciliation catch-up) is passed through.
	TestEqual(TEXT("Measured speed above the floor is kept"),
		AAethervalePlayerCharacter::ComputeLocomotionAnimTargetSpeedCm(RunCm, true, false), RunCm);

	UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestTrue(TEXT("Test world created"), TestWorld != nullptr))
	{
		return false;
	}
	AActor* Dummy = TestWorld->SpawnActor<AActor>();
	UAethervaleCharacterRigComponent* Rig = SpawnWalkAnimTestRig(Dummy);

	// Walk mode, forward: the rig must pick Walk, both on the first translating frame (measured
	// speed ~0, floor applies) and at steady walk speed.
	Rig->SetMovingBackward(false);
	Rig->UpdateAnimation(0.05f, WalkFromRest);
	TestEqual(TEXT("Walk mode forward (floor from rest) plays Walk"),
		static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Walk));
	Rig->UpdateAnimation(0.05f, WalkAtSpeed);
	TestEqual(TEXT("Walk mode forward at walk speed plays Walk"),
		static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Walk));

	// Walk mode, strafing: strafe doesn't set the backward flag, so the speed alone decides.
	// Strafing uses the same gait speed as forward (diagonal input is normalized), so the walk
	// floor applies unchanged and the rig must still pick Walk.
	Rig->SetMovingBackward(false);
	Rig->UpdateAnimation(0.05f, AAethervalePlayerCharacter::ComputeLocomotionAnimTargetSpeedCm(WalkCm, true, false));
	TestEqual(TEXT("Walk mode strafing plays Walk"),
		static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Walk));

	// Walk mode, backward: S sets Forward < 0, which flags backward; the rig uses the reversed walk clip.
	Rig->SetMovingBackward(true);
	Rig->UpdateAnimation(0.05f, WalkAtSpeed);
	TestEqual(TEXT("Walk mode backward plays Walk"),
		static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Walk));

	// Run mode, forward: must be Run.
	Rig->SetMovingBackward(false);
	Rig->UpdateAnimation(0.05f, RunFromRest);
	TestEqual(TEXT("Run mode forward (floor from rest) plays Run"),
		static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Run));
	Rig->UpdateAnimation(0.05f, RunAtSpeed);
	TestEqual(TEXT("Run mode forward at run speed plays Run"),
		static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Run));
	Rig->UpdateAnimation(0.05f, AAethervalePlayerCharacter::ComputeLocomotionAnimTargetSpeedCm(RunCm, true, true));
	TestEqual(TEXT("Run mode strafing plays Run"),
		static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Run));

	// Run mode, backward: backpedal moves at BACKPEDAL_SPEED, but the run floor lifts the anim
	// speed to RUN_SPEED; the backward flag must still keep it on the reversed walk clip.
	Rig->SetMovingBackward(true);
	Rig->UpdateAnimation(0.05f, AAethervalePlayerCharacter::ComputeLocomotionAnimTargetSpeedCm(BackpedalCm, true, true));
	TestEqual(TEXT("Run mode backpedal plays Walk (reversed)"),
		static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Walk));

	// Standing still returns to Idle.
	Rig->SetMovingBackward(false);
	Rig->UpdateAnimation(0.05f, Idle);
	TestEqual(TEXT("Standing still plays Idle"),
		static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Idle));

	TestWorld->DestroyWorld(false);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
