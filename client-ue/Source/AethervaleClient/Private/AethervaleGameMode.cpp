#include "AethervaleGameMode.h"

#include "Components/LightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/StaticMeshActor.h"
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
		// Ensure Zone 1 procedural heightfield terrain exists in the level.
		const TActorIterator<AAethervaleTerrainActor> TerrainIt(World);
		if (!static_cast<bool>(TerrainIt))
		{
			FActorSpawnParameters SpawnParams;
			SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			World->SpawnActor<AAethervaleTerrainActor>(AAethervaleTerrainActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
		}

		// Hide any leftover default UE Basic-template Floor plane so it does not poke through the terrain.
		for (TActorIterator<AStaticMeshActor> MeshIt(World); MeshIt; ++MeshIt)
		{
			AStaticMeshActor* MeshActor = *MeshIt;
			if (MeshActor && MeshActor->GetName().Contains(TEXT("Floor")))
			{
				MeshActor->SetActorHiddenInGame(true);
				MeshActor->SetActorEnableCollision(false);
			}
		}

		// Keep only one active DirectionalLight to avoid UE's competing forward-shading directional light warning.
		bool bKeptPrimarySun = false;
		for (TActorIterator<ADirectionalLight> LightIt(World); LightIt; ++LightIt)
		{
			ADirectionalLight* DirLight = *LightIt;
			if (!DirLight)
			{
				continue;
			}
			if (!bKeptPrimarySun)
			{
				bKeptPrimarySun = true;
				continue;
			}
			if (ULightComponent* LightComp = DirLight->GetLightComponent())
			{
				LightComp->SetVisibility(false);
				LightComp->SetActive(false);
			}
		}
	}
}
