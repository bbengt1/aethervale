#include "Misc/AutomationTest.h"

#include "AethervaleCollision.h"
#include "AethervalePlayerCharacter.h"
#include "CollisionWorld.h"
#include "Engine/World.h"
#include "../../AethervaleCore/tests/CollisionChecks.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCollisionMathTest, "Aethervale.Collision.Math",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleCollisionMathTest::RunTest(const FString& Parameters)
{
	for (const aethervale::collision_checks::FCheck& Check : aethervale::collision_checks::Run())
	{
		TestTrue(FString(UTF8_TO_TCHAR(Check.what.c_str())), Check.ok);
	}
	return true;
}

// The same file the Rust server tests run.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCollisionGoldenTest, "Aethervale.Collision.Golden",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleCollisionGoldenTest::RunTest(const FString& Parameters)
{
	const aethervale::FCollisionGoldenReport Report =
		aethervale::RunCollisionGoldenFile(std::string(TCHAR_TO_UTF8(*FAethervaleCollision::TerrainDir())));
	TestTrue(TEXT("collision_golden.json loaded"), Report.loaded);
	for (const std::string& Failure : Report.failures)
	{
		AddError(FString(UTF8_TO_TCHAR(Failure.c_str())));
	}
	AddInfo(FString::Printf(TEXT("%d/%d golden collision cases passed"), Report.cases_passed, Report.cases_run));
	// AddInfo does not reach stdout; log the count so CI can confirm it.
	UE_LOG(LogTemp, Display, TEXT("Aethervale.Collision.Golden: %d/%d golden collision cases passed"), Report.cases_passed, Report.cases_run);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCollisionCharacterTest, "Aethervale.Collision.LocalCharacter",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleCollisionCharacterTest::RunTest(const FString& Parameters)
{
	for (int32 ZoneId = 1; ZoneId <= 2; ++ZoneId)
	{
		aethervale::FCollisionWorld Zone;
		TestTrue(FString::Printf(TEXT("Zone %d colliders load"), ZoneId), FAethervaleCollision::LoadZone(ZoneId, Zone));
	}

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World)) { return false; }
	World->InitializeActorsForPlay(FURL());
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervalePlayerCharacter* Player = World->SpawnActor<AAethervalePlayerCharacter>(
		AAethervalePlayerCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	if (!TestNotNull(TEXT("Player"), Player)) { World->DestroyWorld(false); return false; }

	Player->LoadZoneCollision(1);
	aethervale::FCollider Leaf = aethervale::FCollider::MakeObb("leaf", 0.0, 0.0, 1.0, 0.1, 0.0, -0.5, 2.0);
	Leaf.has_world_object = true;
	Leaf.world_object_id = 3000004;
	Player->GetCollisionWorld().SetColliders({Leaf});

	FAethervaleWorldObjectEntry Door;
	Door.ObjectId = 3000004;
	Door.Kind = TEXT("door");
	Door.State = TEXT("open");
	Player->ApplyWorldObjectCollision(Door);
	TestFalse(TEXT("Open door does not block"), Player->GetCollisionWorld().Colliders()[0].active);
	Door.State = TEXT("closed");
	Player->ApplyWorldObjectCollision(Door);
	TestTrue(TEXT("Closed door blocks"), Player->GetCollisionWorld().Colliders()[0].active);

	// An authoritative position is never moved by client collision on its own.
	Player->ResetAuthoritativeState(FVector(0.0, 0.0, 0.0), 0.0);
	Player->ReconcileFromSnapshot(0, FVector(0.0, 0.0, 0.0), 0.0);
	TestEqual(TEXT("Authoritative seat position kept"), Player->GetPredictedWirePosition().Z, 0.0);

	World->DestroyWorld(false);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
