#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "GraphicsPresets.h"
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

	// ADR-0016 Phase 15C: Metal-tuned volumetric cloud raymarch & canopy lighting parameters
	UPROPERTY(EditAnywhere)
	float CloudViewSampleCountScale = 0.75f;

	UPROPERTY(EditAnywhere)
	float CloudShadowSampleCountScale = 0.60f;

	UPROPERTY(EditAnywhere)
	bool bLightShaftOcclusionEnabled = true;

	UPROPERTY(EditAnywhere)
	float LightShaftOcclusionMaskDarkness = 0.28f;

	UPROPERTY(EditAnywhere)
	bool bLightShaftBloomEnabled = true;

	UPROPERTY(EditAnywhere)
	float LightShaftBloomScale = 0.30f;

	UPROPERTY(EditAnywhere)
	FLinearColor LightShaftBloomTint = FLinearColor(1.0f, 0.88f, 0.68f, 1.0f);

	UPROPERTY(EditAnywhere)
	float VolumetricScatteringIntensity = 1.25f;

	UPROPERTY(EditAnywhere)
	FLinearColor CanopyBounceColor = FLinearColor(0.14f, 0.18f, 0.12f, 1.0f);

	UPROPERTY(EditAnywhere)
	float ExposureBias = 0.15f;
};

/// Multi-zone volumetric atmosphere and synchronized 24-hour Lumen day/night lighting rig
/// (ADR-0012 Section 2.4 & ADR-0015 Section 2.3).
UCLASS()
class AETHERVALECLIENT_API AAethervaleAtmosphereActor : public AActor
{
	GENERATED_BODY()

public:
	static constexpr float DefaultTwilightHour = 18.5f;
	static constexpr float DefaultDayLengthSeconds = 1200.0f;

	AAethervaleAtmosphereActor();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/// Pure helper evaluating sun, sky, volumetric fog, volumetric clouds, and exposure for any hour in [0, 24)
	/// and zone biome (1 = Aethervale Starter Valley, 2 = Ashenwood Hollow).
	static FAethervaleTimeOfDayPreset EvaluateTimeOfDayPreset(float TimeOfDayHours, int32 ZoneId = 1);

	/// Smooth nighttime practical light intensity multiplier in [0, 1] (0 at midday, 1 at night).
	static float EvaluateNightLightFactor(float TimeOfDayHours);

	/// Formats an hour in [0, 24) as zero-padded "HH:MM".
	static FString FormatWorldClock(float TimeOfDayHours);

	/// Returns the canonical phase label ("Dawn", "Day", "Dusk", "Night") per ADR-0015 §2.3.
	static FString GetTimeOfDayPhaseLabel(float TimeOfDayHours);

	void ApplyTimeOfDay(float TimeOfDayHours);

	/// Applies per-preset GI, reflection, shadow distance and motion blur overrides (ADR-0020).
	void ApplyGraphicsSpec(const aethervale::gfx::FPresetSpec& Spec, float MotionBlurAmount);
	void ApplyAtmospherePreset(const FAethervaleTimeOfDayPreset& Preset);

	/// Synchronizes the live world clock from a server WorldTimeSync or ZoneTransfer packet.
	void SyncWorldTime(float TimeOfDayHours, float InDayLengthSeconds);

	/// Switches biome tinting (1 = Starter Valley, 2 = Ashenwood Hollow) and reapplies lighting immediately.
	void SetZoneId(int32 NewZoneId);
	int32 GetZoneId() const { return ActiveZoneId; }

	float GetTimeOfDayHours() const { return CurrentPreset.TimeOfDayHours; }
	float GetDayLengthSeconds() const { return DayLengthSeconds; }
	const FAethervaleTimeOfDayPreset& GetCurrentPreset() const { return CurrentPreset; }

	UDirectionalLightComponent* GetSunLight() const { return SunLight; }
	USkyLightComponent* GetSkyLight() const { return SkyLight; }
	USkyAtmosphereComponent* GetSkyAtmosphere() const { return SkyAtmosphere; }
	UExponentialHeightFogComponent* GetHeightFog() const { return HeightFog; }
	UVolumetricCloudComponent* GetVolumetricCloud() const { return VolumetricCloud; }
	UPostProcessComponent* GetPostProcess() const { return PostProcess; }

private:
	void ApplyGraphicsOverrides();
	aethervale::gfx::FPresetSpec GfxSpec;
	float GfxMotionBlur = 0.0f;
	float BaselineShadowDistanceCm = 0.0f;
	bool bHasGfxSpec = false;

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

	int32 ActiveZoneId = 1;
	float DayLengthSeconds = DefaultDayLengthSeconds;
	bool bLiveClockSynced = false;
	float LiveApplyAccumulatorSec = 0.0f;
};
