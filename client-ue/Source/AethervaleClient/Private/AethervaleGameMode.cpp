#include "AethervaleGameMode.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/LightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"

#include "AethervalePlayerCharacter.h"
#include "AethervalePlayerController.h"
#include "AethervaleTerrainActor.h"
#include "AethervaleWaterActor.h"
#include "AethervaleZonePropsActor.h"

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
		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

		// 1. Ensure Zone 1 procedural PBR heightfield terrain exists.
		if (!static_cast<bool>(TActorIterator<AAethervaleTerrainActor>(World)))
		{
			World->SpawnActor<AAethervaleTerrainActor>(
				AAethervaleTerrainActor::StaticClass(),
				FVector::ZeroVector,
				FRotator::ZeroRotator,
				SpawnParams);
		}

		// 2. Ensure Zone 1 translucent animated pond water actor exists at water_level = -0.35 m.
		if (!static_cast<bool>(TActorIterator<AAethervaleWaterActor>(World)))
		{
			World->SpawnActor<AAethervaleWaterActor>(
				AAethervaleWaterActor::StaticClass(),
				FVector::ZeroVector,
				FRotator::ZeroRotator,
				SpawnParams);
		}

		// 3. Ensure deterministic heightmap-grounded Zone 1 environment props & starter camp exist.
		if (!static_cast<bool>(TActorIterator<AAethervaleZonePropsActor>(World)))
		{
			World->SpawnActor<AAethervaleZonePropsActor>(
				AAethervaleZonePropsActor::StaticClass(),
				FVector::ZeroVector,
				FRotator::ZeroRotator,
				SpawnParams);
		}

		// 4. Hide any leftover default UE template Floor or legacy static PondWater plane.
		for (TActorIterator<AStaticMeshActor> MeshIt(World); MeshIt; ++MeshIt)
		{
			AStaticMeshActor* MeshActor = *MeshIt;
			if (!MeshActor)
			{
				continue;
			}
			const FString ActorName = MeshActor->GetName();
			if (ActorName.Contains(TEXT("Floor")) || ActorName.Contains(TEXT("Zone1_PondWater")))
			{
				MeshActor->SetActorHiddenInGame(true);
				MeshActor->SetActorEnableCollision(false);
			}
		}

		// 5. Tune single-sun twilight Lumen lighting (zero competing-directional-light warnings).
		ADirectionalLight* PrimarySun = nullptr;
		for (TActorIterator<ADirectionalLight> LightIt(World); LightIt; ++LightIt)
		{
			ADirectionalLight* DirLight = *LightIt;
			if (!DirLight)
			{
				continue;
			}
			if (!PrimarySun)
			{
				PrimarySun = DirLight;
				continue;
			}
			if (ULightComponent* ExtraComp = DirLight->GetLightComponent())
			{
				ExtraComp->SetVisibility(false);
				ExtraComp->SetActive(false);
			}
		}

		if (!PrimarySun)
		{
			PrimarySun = World->SpawnActor<ADirectionalLight>(
				ADirectionalLight::StaticClass(),
				FVector(0.0, 0.0, 5000.0),
				FRotator(-22.0, -38.0, 0.0),
				SpawnParams);
		}

		if (PrimarySun)
		{
			PrimarySun->SetActorRotation(FRotator(-22.0, -38.0, 0.0));
			if (UDirectionalLightComponent* SunComp = Cast<UDirectionalLightComponent>(PrimarySun->GetLightComponent()))
			{
				SunComp->SetLightColor(FLinearColor(1.0f, 0.78f, 0.56f));
				SunComp->SetIntensity(5.5f);
				SunComp->SetAtmosphereSunLight(true);
				SunComp->SetAtmosphereSunLightIndex(0);
			}
		}

		if (!static_cast<bool>(TActorIterator<ASkyAtmosphere>(World)))
		{
			World->SpawnActor<ASkyAtmosphere>(
				ASkyAtmosphere::StaticClass(),
				FVector::ZeroVector,
				FRotator::ZeroRotator,
				SpawnParams);
		}

		ASkyLight* SkyLight = nullptr;
		for (TActorIterator<ASkyLight> SkyIt(World); SkyIt; ++SkyIt)
		{
			SkyLight = *SkyIt;
			break;
		}
		if (!SkyLight)
		{
			SkyLight = World->SpawnActor<ASkyLight>(
				ASkyLight::StaticClass(),
				FVector(0.0, 0.0, 2000.0),
				FRotator::ZeroRotator,
				SpawnParams);
		}
		if (SkyLight)
		{
			if (USkyLightComponent* SkyComp = SkyLight->GetLightComponent())
			{
				SkyComp->bRealTimeCapture = true;
				SkyComp->SetLightColor(FLinearColor(0.76f, 0.84f, 1.0f));
				SkyComp->SetIntensity(0.85f);
			}
		}

		AExponentialHeightFog* FogActor = nullptr;
		for (TActorIterator<AExponentialHeightFog> FogIt(World); FogIt; ++FogIt)
		{
			FogActor = *FogIt;
			break;
		}
		if (!FogActor)
		{
			FogActor = World->SpawnActor<AExponentialHeightFog>(
				AExponentialHeightFog::StaticClass(),
				FVector::ZeroVector,
				FRotator::ZeroRotator,
				SpawnParams);
		}
		if (FogActor)
		{
			if (UExponentialHeightFogComponent* FogComp = FogActor->GetComponent())
			{
				FogComp->SetFogDensity(0.008f);
				FogComp->SetFogHeightFalloff(0.25f);
				FogComp->SetStartDistance(1800.0f);
				FogComp->SetFogInscatteringColor(FLinearColor(0.26f, 0.34f, 0.52f));
			}
		}
	}
}
