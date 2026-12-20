#include "AethervaleGameMode.h"

#include "Engine/World.h"
#include "EngineUtils.h"

#include "AethervalePlayerCharacter.h"
#include "AethervalePlayerController.h"
#include "AethervaleTerrainActor.h"

AAethervaleGameMode::AAethervaleGameMode()
{
	DefaultPawnClass = AAethervalePlayerCharacter::StaticClass();
	PlayerControllerClass = AAethervalePlayerController::StaticClass();
}

void AAethervaleGameMode::StartPlay()
{
	Super::StartPlay();

	if (UWorld* World = GetWorld())
	{
		bool bHasTerrain = false;
		for (TActorIterator<AAethervaleTerrainActor> It(World); It; ++It)
		{
			bHasTerrain = true;
			break;
		}
		if (!bHasTerrain)
		{
			FActorSpawnParameters SpawnParams;
			SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			World->SpawnActor<AAethervaleTerrainActor>(AAethervaleTerrainActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
		}
	}
}
