#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AethervaleAtmosphereActor.generated.h"

class UDirectionalLightComponent;
class UExponentialHeightFogComponent;
class UPostProcessComponent;
class USceneComponent;
class USkyAtmosphereComponent;
class USkyLightComponent;
class UVolumetricCloudComponent;

/// Parameterized atmosphere & Lumen lighting snapshot driven from a single time-of-day hour [0, 24).
USTRUCT()
struct AETHERVALECLIENT_API FAethervaleTimeOfDayPreset
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere)
	float TimeOfDayHours = 18.5f;

	UPROPERTY(EditAnywhere)
	float SunPitchDeg = -22.0f;

	UPROPERTY(EditAnywhere)
	float SunYawDeg = -38.0f;

	UPROPERTY(EditAnywhere)
	FLinearColor SunColor = FLinearColor(1.0f, 0.78f, 0.56f, 1.0f);

	UPROPERTY(EditAnywhere)
	float SunIntensity = 5.5f;

	UPROPERTY(EditAnywhere)
	FLinearColor SkyLightColor = FLinearColor(0.76f, 0.84f, 1.0f, 1.0f);

	UPROPERTY(EditAnywhere)
	float SkyLightIntensity = 0.85f;

	UPROPERTY(EditAnywhere)
	float FogDensity = 0.008f;

	UPROPERTY(EditAnywhere)
	float FogHeightFalloff = 0.25f;

	UPROPERTY(EditAnywhere)
	float FogStartDistanceCm = 1800.0f;

	UPROPERTY(EditAnywhere)
	FLinearColor FogInscatteringColor = FLinearColor(0.26f, 0.34f, 0.52f, 1.0f);

	UPROPERTY(EditAnywhere)
	bool bVolumetricFogEnabled = true;

	UPROPERTY(EditAnywhere)
	float VolumetricFogScatteringDistribution = 0.25f;

	UPROPERTY(EditAnywhere)
	float VolumetricFogExtinctionScale = 1.15f;

	UPROPERTY(EditAnywhere)
	float VolumetricFogDistanceCm = 16000.0f;

	UPROPERTY(EditAnywhere)
	float CloudLayerBottomAltitudeKm = 5.0f;

	UPROPERTY(EditAnywhere)
	float CloudLayerHeightKm = 10.0f;

	UPROPERTY(EditAnywhere)
	float CloudCoverage = 0.45f;

	UPROPERTY(EditAnywhere)
	float ExposureBias = 0.15f;
};

/// Zone 1 volumetric atmosphere and twilight Lumen lighting rig (ADR-0012 Section 2.4).
/// Structured around a single time-of-day parameter so a future day/night cycle can drive
/// sun angle, volumetric fog, volumetric clouds, and Lumen exposure without rewiring actors.
UCLASS()
class AETHERVALECLIENT_API AAethervaleAtmosphereActor : public AActor
{
	GENERATED_BODY()

public:
	static constexpr float DefaultTwilightHour = 18.5f;

	AAethervaleAtmosphereActor();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;

	/// Pure helper evaluating sun, sky, volumetric fog, volumetric clouds, and exposure for any hour in [0, 24).
	static FAethervaleTimeOfDayPreset EvaluateTimeOfDayPreset(float TimeOfDayHours);

	void ApplyTimeOfDay(float TimeOfDayHours);
	void ApplyAtmospherePreset(const FAethervaleTimeOfDayPreset& Preset);

	float GetTimeOfDayHours() const { return CurrentPreset.TimeOfDayHours; }
	const FAethervaleTimeOfDayPreset& GetCurrentPreset() const { return CurrentPreset; }

	UDirectionalLightComponent* GetSunLight() const { return SunLight; }
	USkyLightComponent* GetSkyLight() const { return SkyLight; }
	USkyAtmosphereComponent* GetSkyAtmosphere() const { return SkyAtmosphere; }
	UExponentialHeightFogComponent* GetHeightFog() const { return HeightFog; }
	UVolumetricCloudComponent* GetVolumetricCloud() const { return VolumetricCloud; }
	UPostProcessComponent* GetPostProcess() const { return PostProcess; }

private:
	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USceneComponent> AtmosphereRoot;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UDirectionalLightComponent> SunLight;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USkyAtmosphereComponent> SkyAtmosphere;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USkyLightComponent> SkyLight;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UExponentialHeightFogComponent> HeightFog;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UVolumetricCloudComponent> VolumetricCloud;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UPostProcessComponent> PostProcess;

	UPROPERTY(VisibleAnywhere)
	FAethervaleTimeOfDayPreset CurrentPreset;
};
