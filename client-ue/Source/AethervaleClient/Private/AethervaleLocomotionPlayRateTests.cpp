#include "AethervaleCharacterRigComponent.h"

#include "AethervalePlayerCharacter.h"
#include "Misc/AutomationTest.h"
#include "MovementSim.h"

#include <limits>

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	constexpr float PlayRateTestMetersToCm = 100.0f;
	float PlayRateTestSharedSpeedCm(double MetersPerSec)
	{
		return static_cast<float>(MetersPerSec) * PlayRateTestMetersToCm;
	}
}

// M19.1 item 2: play rate = ground speed / clip reference speed, clamped to [0.5, 1.5].
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLocomotionPlayRateMathTest, "Aethervale.Animation.LocomotionPlayRate.Math",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLocomotionPlayRateMathTest::RunTest(const FString& Parameters)
{
	using Rig = UAethervaleCharacterRigComponent;
	const float WalkRef = Rig::GetLocomotionClipReferenceSpeedCm(EAethervaleVisualArchetype::PlayerWarrior, EAethervaleAnimState::Walk);
	const float RunRef = Rig::GetLocomotionClipReferenceSpeedCm(EAethervaleVisualArchetype::PlayerWarrior, EAethervaleAnimState::Run);
	TestTrue(TEXT("Walk clip reference speed is positive"), WalkRef > 0.0f);
	TestTrue(TEXT("Run clip reference speed is faster than walk"), RunRef > WalkRef);

	// At the clip's authored speed the clip plays at its authored rate.
	TestTrue(TEXT("Walk clip at its reference speed plays at 1.0"), FMath::IsNearlyEqual(Rig::ComputeLocomotionPlayRate(WalkRef, WalkRef), 1.0f));
	TestTrue(TEXT("Run clip at its reference speed plays at 1.0"), FMath::IsNearlyEqual(Rig::ComputeLocomotionPlayRate(RunRef, RunRef), 1.0f));

	// Faster ground speed gives a higher rate (within the clamp).
	const float Slow = Rig::ComputeLocomotionPlayRate(WalkRef * 0.8f, WalkRef);
	const float Fast = Rig::ComputeLocomotionPlayRate(WalkRef * 1.2f, WalkRef);
	TestTrue(TEXT("Slower than reference plays slower"), Slow < 1.0f);
	TestTrue(TEXT("Faster than reference plays faster"), Fast > 1.0f);
	TestTrue(TEXT("Rate increases with ground speed"), Fast > Slow);

	// Clamp.
	TestEqual(TEXT("Very slow clamps to 0.5"), Rig::ComputeLocomotionPlayRate(1.0f, WalkRef), Rig::MinLocomotionPlayRate);
	TestEqual(TEXT("Very fast clamps to 1.5"), Rig::ComputeLocomotionPlayRate(10000.0f, WalkRef), Rig::MaxLocomotionPlayRate);
	TestEqual(TEXT("Invalid reference falls back to 1.0"), Rig::ComputeLocomotionPlayRate(250.0f, 0.0f), 1.0f);
	TestEqual(TEXT("NaN speed falls back to 1.0"), Rig::ComputeLocomotionPlayRate(std::numeric_limits<float>::quiet_NaN(), WalkRef), 1.0f);
	return true;
}

// M19.1 item 2: the rig's signed play rate tracks ground speed for walk, run, strafe and backpedal.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLocomotionPlayRateRigTest, "Aethervale.Animation.LocomotionPlayRate.WalkRunStrafeBackpedal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLocomotionPlayRateRigTest::RunTest(const FString& Parameters)
{
	using Rig = UAethervaleCharacterRigComponent;
	const float WalkSpeed = PlayRateTestSharedSpeedCm(aethervale::FMovementSim::WALK_SPEED);
	const float RunSpeed = PlayRateTestSharedSpeedCm(aethervale::FMovementSim::RUN_SPEED);
	const float BackpedalSpeed = PlayRateTestSharedSpeedCm(aethervale::FMovementSim::BACKPEDAL_SPEED);

	Rig* RigComp = NewObject<Rig>();
	if (!TestNotNull(TEXT("Rig created"), RigComp))
	{
		return false;
	}
	RigComp->SetForceProceduralRig(true);
	RigComp->ConfigureVisual(EAethervaleVisualArchetype::PlayerWarrior, 0, 0);

	const float WalkRef = Rig::GetLocomotionClipReferenceSpeedCm(EAethervaleVisualArchetype::PlayerWarrior, EAethervaleAnimState::Walk);
	const float RunRef = Rig::GetLocomotionClipReferenceSpeedCm(EAethervaleVisualArchetype::PlayerWarrior, EAethervaleAnimState::Run);

	// Walk forward at the shared walk speed (as #187 feeds it to the rig).
	const float WalkTarget = AAethervalePlayerCharacter::ComputeLocomotionAnimTargetSpeedCm(WalkSpeed, true, false);
	RigComp->SetMovingBackward(false);
	RigComp->UpdateAnimation(0.016f, WalkTarget);
	TestTrue(TEXT("Walk speed selects the walk clip"), RigComp->GetAnimState() == EAethervaleAnimState::Walk);
	const float WalkRate = RigComp->ComputeCurrentLocomotionPlayRate();
	const float ExpectedWalk = Rig::ComputeLocomotionPlayRate(WalkTarget, WalkRef);
	TestTrue(TEXT("Walk play rate tracks ground speed"), FMath::IsNearlyEqual(WalkRate, ExpectedWalk, 0.001f));
	TestTrue(TEXT("Walk play rate stays within limits"), WalkRate >= Rig::MinLocomotionPlayRate && WalkRate <= Rig::MaxLocomotionPlayRate);
	TestTrue(TEXT("Walk is faster than the authored walk clip, so the rate is above 1"), WalkRate > 1.0f);

	// Run forward at the shared run speed.
	const float RunTarget = AAethervalePlayerCharacter::ComputeLocomotionAnimTargetSpeedCm(RunSpeed, true, true);
	RigComp->UpdateAnimation(0.016f, RunTarget);
	TestTrue(TEXT("Run speed selects the run clip"), RigComp->GetAnimState() == EAethervaleAnimState::Run);
	const float RunRate = RigComp->ComputeCurrentLocomotionPlayRate();
	TestTrue(TEXT("Run play rate tracks ground speed"), FMath::IsNearlyEqual(RunRate, Rig::ComputeLocomotionPlayRate(RunTarget, RunRef), 0.001f));
	TestTrue(TEXT("Run play rate stays within limits"), RunRate >= Rig::MinLocomotionPlayRate && RunRate <= Rig::MaxLocomotionPlayRate);
	TestTrue(TEXT("Run clip plays faster than authored at run speed"), RunRate > 1.0f);

	// Strafing at walk speed uses the walk clip and the same planar-speed rate.
	RigComp->UpdateAnimation(0.016f, WalkTarget);
	TestTrue(TEXT("Strafe at walk speed selects the walk clip"), RigComp->GetAnimState() == EAethervaleAnimState::Walk);
	const float StrafeRate = RigComp->ComputeCurrentLocomotionPlayRate();
	TestTrue(TEXT("Strafe play rate matches forward walk at the same speed"), FMath::IsNearlyEqual(StrafeRate, WalkRate, 0.001f));

	// Backpedal: reversed walk clip, negative rate, magnitude from the walk reference.
	RigComp->SetMovingBackward(true);
	RigComp->UpdateAnimation(0.016f, BackpedalSpeed);
	TestTrue(TEXT("Backpedal selects the walk clip"), RigComp->GetAnimState() == EAethervaleAnimState::Walk);
	const float BackRate = RigComp->ComputeCurrentLocomotionPlayRate();
	TestTrue(TEXT("Backpedal plays the walk clip in reverse"), BackRate < 0.0f);
	TestTrue(TEXT("Backpedal rate magnitude tracks ground speed"),
		FMath::IsNearlyEqual(-BackRate, Rig::ComputeLocomotionPlayRate(BackpedalSpeed, WalkRef), 0.001f));
	TestTrue(TEXT("Backpedal rate stays within limits"), -BackRate >= Rig::MinLocomotionPlayRate && -BackRate <= Rig::MaxLocomotionPlayRate);

	// Slower-than-walk movement (NPC patrol at 180 cm/s) slows the walk clip, but not below the floor.
	RigComp->SetMovingBackward(false);
	RigComp->UpdateAnimation(0.016f, 180.0f);
	const float PatrolRate = RigComp->ComputeCurrentLocomotionPlayRate();
	TestTrue(TEXT("Patrol walk stays within limits"), PatrolRate >= Rig::MinLocomotionPlayRate && PatrolRate <= Rig::MaxLocomotionPlayRate);
	TestTrue(TEXT("Patrol walk is not faster than player walk"), PatrolRate <= WalkRate);

	// Standing still: idle clip at normal rate.
	RigComp->UpdateAnimation(0.016f, 0.0f);
	TestTrue(TEXT("Idle plays at 1.0"), FMath::IsNearlyEqual(RigComp->ComputeCurrentLocomotionPlayRate(), 1.0f));
	return true;
}

// M19.1 item 2: creatures use their own clip reference speeds, scaled with the drawn mesh.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLocomotionPlayRateCreatureTest, "Aethervale.Animation.LocomotionPlayRate.Creatures",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLocomotionPlayRateCreatureTest::RunTest(const FString& Parameters)
{
	using Rig = UAethervaleCharacterRigComponent;
	for (const EAethervaleVisualArchetype Arch : {EAethervaleVisualArchetype::NpcTimberWolf, EAethervaleVisualArchetype::NpcWildBoar})
	{
		const float WalkRef = Rig::GetLocomotionClipReferenceSpeedCm(Arch, EAethervaleAnimState::Walk);
		const float RunRef = Rig::GetLocomotionClipReferenceSpeedCm(Arch, EAethervaleAnimState::Run);
		TestTrue(TEXT("Creature walk reference positive"), WalkRef > 0.0f);
		TestTrue(TEXT("Creature run reference faster than walk"), RunRef > WalkRef);
		TestTrue(TEXT("Creature clip at its reference speed plays at 1.0"), FMath::IsNearlyEqual(Rig::ComputeLocomotionPlayRate(WalkRef, WalkRef), 1.0f));
	}
	// NPCs on the universal rig share the UAL1 reference speeds.
	TestEqual(TEXT("Quest giver uses the UAL1 walk reference"),
		Rig::GetLocomotionClipReferenceSpeedCm(EAethervaleVisualArchetype::NpcQuestGiver, EAethervaleAnimState::Walk),
		Rig::GetLocomotionClipReferenceSpeedCm(EAethervaleVisualArchetype::PlayerMage, EAethervaleAnimState::Walk));
	return true;
}

#endif
