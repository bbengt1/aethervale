#include "AethervaleGameMode.h"

#include "Components/LightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/SkyLight.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"

#include "AethervaleAtmosphereActor.h"
#include "AethervaleGraphicsSettings.h"
#include "AethervaleSettingsSession.h"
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
		// Note: Outliner labels ("Zone1_PondWater", "Floor") live in GetActorLabel() in editor
		// builds while GetName() is the UObject name (e.g. "StaticMeshActor_0"), so check both
		// plus the BasicShapes/Plane mesh at pond coordinates for packaged builds.
		for (TActorIterator<AStaticMeshActor> MeshIt(World); MeshIt; ++MeshIt)
		{
			AStaticMeshActor* MeshActor = *MeshIt;
			if (!MeshActor)
			{
				continue;
			}
			const FString ActorName = MeshActor->GetName();
			bool bIsLegacyFloorOrPond =
				ActorName.Contains(TEXT("Floor")) || ActorName.Contains(TEXT("Zone1_PondWater"));
#if WITH_EDITOR
			const FString ActorLabel = MeshActor->GetActorLabel();
			bIsLegacyFloorOrPond = bIsLegacyFloorOrPond
				|| ActorLabel.Contains(TEXT("Floor"))
				|| ActorLabel.Contains(TEXT("Zone1_PondWater"));
#endif
			if (!bIsLegacyFloorOrPond)
			{
				if (const UStaticMeshComponent* MeshComp = MeshActor->GetStaticMeshComponent())
				{
					if (const UStaticMesh* StaticMesh = MeshComp->GetStaticMesh())
					{
						const FString MeshPath = StaticMesh->GetPathName();
						const FVector Loc = MeshActor->GetActorLocation();
						if (MeshPath.Contains(TEXT("/Engine/BasicShapes/Plane"))
							&& FMath::IsNearlyEqual(Loc.Z, -35.0, 25.0)
							&& FVector2D::Distance(FVector2D(Loc.X, Loc.Y), FVector2D(-800.0, -2200.0)) < 3000.0)
						{
							bIsLegacyFloorOrPond = true;
						}
					}
				}
			}
			if (bIsLegacyFloorOrPond)
			{
				MeshActor->SetActorHiddenInGame(true);
				MeshActor->SetActorEnableCollision(false);
			}
		}

		// 5. Disable any legacy template atmosphere/light actors so AAethervaleAtmosphereActor is the
		//    sole authoritative twilight Lumen + volumetric cloud + volumetric fog rig (zero competing sun warnings).
		for (TActorIterator<ADirectionalLight> LightIt(World); LightIt; ++LightIt)
		{
			if (ADirectionalLight* DirLight = *LightIt)
			{
				if (ULightComponent* Comp = DirLight->GetLightComponent())
				{
					Comp->SetVisibility(false);
					Comp->SetActive(false);
				}
			}
		}
		for (TActorIterator<ASkyLight> SkyIt(World); SkyIt; ++SkyIt)
		{
			if (ASkyLight* LegacySky = *SkyIt)
			{
				LegacySky->SetActorHiddenInGame(true);
			}
		}
		for (TActorIterator<AExponentialHeightFog> FogIt(World); FogIt; ++FogIt)
		{
			if (AExponentialHeightFog* LegacyFog = *FogIt)
			{
				LegacyFog->SetActorHiddenInGame(true);
			}
		}
		for (TActorIterator<ASkyAtmosphere> AtmoIt(World); AtmoIt; ++AtmoIt)
		{
			if (ASkyAtmosphere* LegacyAtmo = *AtmoIt)
			{
				LegacyAtmo->SetActorHiddenInGame(true);
			}
		}
		for (TActorIterator<AVolumetricCloud> CloudIt(World); CloudIt; ++CloudIt)
		{
			if (AVolumetricCloud* LegacyCloud = *CloudIt)
			{
				LegacyCloud->SetActorHiddenInGame(true);
			}
		}

		// 6. Spawn parameterized volumetric atmosphere + twilight Lumen lighting rig (ADR-0012 Section 2.4).
		AAethervaleAtmosphereActor* Atmosphere = nullptr;
		if (TActorIterator<AAethervaleAtmosphereActor> AtmoActorIt(World); AtmoActorIt)
		{
			Atmosphere = *AtmoActorIt;
		}
		if (!Atmosphere)
		{
			Atmosphere = World->SpawnActor<AAethervaleAtmosphereActor>(
				AAethervaleAtmosphereActor::StaticClass(),
				FVector::ZeroVector,
				FRotator::ZeroRotator,
				SpawnParams);
		}
		if (Atmosphere)
		{
			Atmosphere->ApplyTimeOfDay(AAethervaleAtmosphereActor::DefaultTwilightHour);
		}

		// 7. ADR-0020 Phase 19A: apply saved graphics settings (or the first-launch preset).
		FAethervaleUserSettings::ApplySavedDisplayMode();
		FAethervaleGraphics::Initialize(World);
	}
}
