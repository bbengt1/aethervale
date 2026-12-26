#include "AethervaleAtmosphereActor.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/VolumetricCloudComponent.h"

namespace
{
	float WrapHour24(float Hours)
	{
		float H = FMath::Fmod(Hours, 24.0f);
		if (H < 0.0f)
		{
			H += 24.0f;
		}
		return H;
	}

	float SmoothStepF(float Edge0, float Edge1, float X)
	{
		if (FMath::IsNearlyEqual(Edge0, Edge1))
		{
			return (X >= Edge1) ? 1.0f : 0.0f;
		}
		const float T = FMath::Clamp((X - Edge0) / (Edge1 - Edge0), 0.0f, 1.0f);
		return T * T * (3.0f - 2.0f * T);
	}
}

AAethervaleAtmosphereActor::AAethervaleAtmosphereActor()
{
	PrimaryActorTick.bCanEverTick = true;

	AtmosphereRoot = CreateDefaultSubobject<USceneComponent>(TEXT("AtmosphereRoot"));
	SetRootComponent(AtmosphereRoot);

	SunLight = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("SunLight"));
	SunLight->SetupAttachment(AtmosphereRoot);
	SunLight->SetMobility(EComponentMobility::Movable);
	SunLight->SetAtmosphereSunLight(true);
	SunLight->SetAtmosphereSunLightIndex(0);
	SunLight->bCastVolumetricShadow = true;

	SkyAtmosphere = CreateDefaultSubobject<USkyAtmosphereComponent>(TEXT("SkyAtmosphere"));
	SkyAtmosphere->SetupAttachment(AtmosphereRoot);

	SkyLight = CreateDefaultSubobject<USkyLightComponent>(TEXT("SkyLight"));
	SkyLight->SetupAttachment(AtmosphereRoot);
	SkyLight->SetMobility(EComponentMobility::Movable);
	SkyLight->bRealTimeCapture = true;

	HeightFog = CreateDefaultSubobject<UExponentialHeightFogComponent>(TEXT("HeightFog"));
	HeightFog->SetupAttachment(AtmosphereRoot);

	VolumetricCloud = CreateDefaultSubobject<UVolumetricCloudComponent>(TEXT("VolumetricCloud"));
	VolumetricCloud->SetupAttachment(AtmosphereRoot);
	VolumetricCloud->SetLayerBottomAltitude(5.0f);
	VolumetricCloud->SetLayerHeight(10.0f);
	VolumetricCloud->SetTracingStartMaxDistance(350.0f);
	VolumetricCloud->SetTracingMaxDistance(50.0f);

	PostProcess = CreateDefaultSubobject<UPostProcessComponent>(TEXT("PostProcess"));
	PostProcess->SetupAttachment(AtmosphereRoot);
	PostProcess->bUnbound = true;

	ApplyTimeOfDay(DefaultTwilightHour);
}

void AAethervaleAtmosphereActor::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	ApplyAtmospherePreset(CurrentPreset);
}

void AAethervaleAtmosphereActor::BeginPlay()
{
	Super::BeginPlay();
	ApplyAtmospherePreset(CurrentPreset);
}

void AAethervaleAtmosphereActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bLiveClockSynced || DayLengthSeconds <= 1.0f || DeltaSeconds <= 0.0f)
	{
		return;
	}

	const float NextHour = WrapHour24(CurrentPreset.TimeOfDayHours + DeltaSeconds * (24.0f / DayLengthSeconds));
	CurrentPreset.TimeOfDayHours = NextHour;
	LiveApplyAccumulatorSec += DeltaSeconds;
	if (LiveApplyAccumulatorSec >= 0.25f)
	{
		LiveApplyAccumulatorSec = 0.0f;
		ApplyTimeOfDay(NextHour);
	}
}

float AAethervaleAtmosphereActor::EvaluateNightLightFactor(float TimeOfDayHours)
{
	const float Hour = WrapHour24(TimeOfDayHours);
	// Full night: [20:00, 05:30], smooth ramp at dusk [17:30, 20:00] and dawn [05:30, 07:30].
	if (Hour >= 20.0f || Hour <= 5.5f)
	{
		return 1.0f;
	}
	if (Hour > 5.5f && Hour < 7.5f)
	{
		return 1.0f - SmoothStepF(5.5f, 7.5f, Hour);
	}
	if (Hour > 17.5f && Hour < 20.0f)
	{
		return SmoothStepF(17.5f, 20.0f, Hour);
	}
	return 0.0f;
}

FString AAethervaleAtmosphereActor::FormatWorldClock(float TimeOfDayHours)
{
	const float Hour = WrapHour24(TimeOfDayHours);
	const int32 TotalMinutes = FMath::FloorToInt(Hour * 60.0f + 0.0001f) % (24 * 60);
	const int32 H = TotalMinutes / 60;
	const int32 M = TotalMinutes % 60;
	return FString::Printf(TEXT("%02d:%02d"), H, M);
}

FString AAethervaleAtmosphereActor::GetTimeOfDayPhaseLabel(float TimeOfDayHours)
{
	const float Hour = WrapHour24(TimeOfDayHours);
	if (Hour >= 5.5f && Hour < 8.0f)
	{
		return TEXT("Dawn");
	}
	if (Hour >= 8.0f && Hour < 17.0f)
	{
		return TEXT("Day");
	}
	if (Hour >= 17.0f && Hour < 20.0f)
	{
		return TEXT("Dusk");
	}
	return TEXT("Night");
}

FAethervaleTimeOfDayPreset AAethervaleAtmosphereActor::EvaluateTimeOfDayPreset(float TimeOfDayHours, int32 ZoneId)
{
	const float Hour = WrapHour24(TimeOfDayHours);

	FAethervaleTimeOfDayPreset Preset;
	Preset.TimeOfDayHours = Hour;

	// Canonical Zone 1 twilight anchor at 18.5h matches ADR-0012 Section 2.4 exactly.
	if (ZoneId == 1 && FMath::IsNearlyEqual(Hour, DefaultTwilightHour, 0.05f))
	{
		Preset.SunPitchDeg = -28.0f;
		Preset.SunYawDeg = -38.0f;
		Preset.SunColor = FLinearColor(1.0f, 0.90f, 0.78f, 1.0f);
		Preset.SunIntensity = 7.2f;
		Preset.SkyLightColor = FLinearColor(0.82f, 0.89f, 1.0f, 1.0f);
		Preset.SkyLightIntensity = 1.25f;
		Preset.FogDensity = 0.008f;
		Preset.FogHeightFalloff = 0.25f;
		Preset.FogStartDistanceCm = 1800.0f;
		Preset.FogInscatteringColor = FLinearColor(0.26f, 0.34f, 0.52f, 1.0f);
		Preset.bVolumetricFogEnabled = true;
		Preset.VolumetricFogScatteringDistribution = 0.25f;
		Preset.VolumetricFogExtinctionScale = 1.15f;
		Preset.VolumetricFogDistanceCm = 16000.0f;
		Preset.CloudLayerBottomAltitudeKm = 5.0f;
		Preset.CloudLayerHeightKm = 10.0f;
		Preset.CloudCoverage = 0.45f;
		Preset.ExposureBias = 0.30f;
		return Preset;
	}

	// Smooth solar elevation across [0, 24): sunrise ~6h, solar noon 12h, sunset ~18h, midnight 0h.
	const float SolarAngleRad = ((Hour - 6.0f) / 24.0f) * 2.0f * PI;
	const float SunElev = FMath::Sin(SolarAngleRad); // [-1, 1]
	const float DayFactor = FMath::Clamp((SunElev + 0.15f) / 1.15f, 0.0f, 1.0f);
	const float TwilightFactor = FMath::Clamp(1.0f - FMath::Abs(SunElev) * 2.5f, 0.0f, 1.0f);

	Preset.SunPitchDeg = FMath::Lerp(-12.0f, -68.0f, FMath::Clamp(SunElev, 0.0f, 1.0f));
	if (SunElev < 0.0f)
	{
		// Soft moonlight angle at night
		Preset.SunPitchDeg = FMath::Lerp(-18.0f, -45.0f, FMath::Clamp(-SunElev, 0.0f, 1.0f));
	}
	Preset.SunYawDeg = FMath::Fmod(-120.0f + Hour * 10.0f, 360.0f);

	const FLinearColor NightSun(0.52f, 0.64f, 0.90f, 1.0f);
	const FLinearColor TwilightSun(1.0f, 0.78f, 0.56f, 1.0f);
	const FLinearColor NoonSun(1.0f, 0.96f, 0.90f, 1.0f);
	const FLinearColor BaseSun = FMath::Lerp(NightSun, NoonSun, DayFactor);
	Preset.SunColor = FMath::Lerp(BaseSun, TwilightSun, TwilightFactor * 0.85f);
	// Night moonlight fill: lift the night floor so silhouettes and shadowed terrain stay readable,
	// blended by the night factor so Day is untouched and the ramp through Dusk/Dawn stays continuous.
	const float NightFill = EvaluateNightLightFactor(Hour);
	Preset.SunIntensity = FMath::Lerp(1.2f, 9.5f, DayFactor) + 1.1f * NightFill;

	Preset.SkyLightColor = FMath::Lerp(
		FLinearColor(0.45f, 0.55f, 0.78f, 1.0f),
		FLinearColor(0.88f, 0.93f, 1.0f, 1.0f),
		DayFactor);
	Preset.SkyLightIntensity = FMath::Lerp(0.45f, 1.10f, DayFactor) + 0.50f * NightFill;

	Preset.FogDensity = FMath::Lerp(0.011f, 0.0045f, DayFactor) + 0.002f * TwilightFactor;
	Preset.FogHeightFalloff = 0.25f;
	Preset.FogStartDistanceCm = FMath::Lerp(1200.0f, 2600.0f, DayFactor);
	Preset.FogInscatteringColor = FMath::Lerp(
		FLinearColor(0.14f, 0.20f, 0.35f, 1.0f),
		FLinearColor(0.48f, 0.58f, 0.76f, 1.0f),
		DayFactor);
	// Cool silver-blue ambient fog fill at night (still clearly darker and cooler than dusk).
	Preset.FogInscatteringColor = FMath::Lerp(
		Preset.FogInscatteringColor,
		FLinearColor(0.30f, 0.38f, 0.56f, 1.0f),
		0.55f * NightFill);

	Preset.bVolumetricFogEnabled = true;
	Preset.VolumetricFogScatteringDistribution = FMath::Lerp(0.18f, 0.32f, TwilightFactor);
	Preset.VolumetricFogExtinctionScale = FMath::Lerp(1.30f, 0.85f, DayFactor);
	Preset.VolumetricFogDistanceCm = 16000.0f;

	Preset.CloudLayerBottomAltitudeKm = 5.0f;
	Preset.CloudLayerHeightKm = 10.0f;
	Preset.CloudCoverage = FMath::Lerp(0.35f, 0.55f, TwilightFactor);
	Preset.ExposureBias = FMath::Lerp(0.35f, 0.0f, DayFactor) + 0.45f * NightFill;

	// Zone 2 (Ashenwood Hollow): cooler, mist-shrouded basalt highlands biome tint (ADR-0015 §2.3).
	if (ZoneId == 2)
	{
		Preset.SunColor = FLinearColor::LerpUsingHSV(Preset.SunColor, FLinearColor(0.76f, 0.88f, 0.96f, 1.0f), 0.22f);
		Preset.SunIntensity *= 0.88f;
		Preset.SkyLightColor = FLinearColor::LerpUsingHSV(Preset.SkyLightColor, FLinearColor(0.56f, 0.74f, 0.76f, 1.0f), 0.28f);
		Preset.FogDensity *= 1.38f;
		Preset.FogStartDistanceCm *= 0.78f;
		Preset.FogInscatteringColor = FLinearColor::LerpUsingHSV(
			Preset.FogInscatteringColor,
			FLinearColor(0.22f, 0.34f, 0.38f, 1.0f),
			0.42f);
		Preset.CloudCoverage = FMath::Clamp(Preset.CloudCoverage + 0.12f, 0.0f, 0.85f);
	}

	return Preset;
}

void AAethervaleAtmosphereActor::ApplyTimeOfDay(float TimeOfDayHours)
{
	ApplyAtmospherePreset(EvaluateTimeOfDayPreset(TimeOfDayHours, ActiveZoneId));
}

void AAethervaleAtmosphereActor::SyncWorldTime(float TimeOfDayHours, float InDayLengthSeconds)
{
	DayLengthSeconds = FMath::Max(10.0f, InDayLengthSeconds);
	bLiveClockSynced = true;
	LiveApplyAccumulatorSec = 0.0f;
	ApplyTimeOfDay(TimeOfDayHours);
}

void AAethervaleAtmosphereActor::SetZoneId(int32 NewZoneId)
{
	const int32 ClampedZone = (NewZoneId == 2) ? 2 : 1;
	if (ActiveZoneId == ClampedZone)
	{
		return;
	}
	ActiveZoneId = ClampedZone;
	ApplyTimeOfDay(CurrentPreset.TimeOfDayHours);
}

void AAethervaleAtmosphereActor::ApplyAtmospherePreset(const FAethervaleTimeOfDayPreset& Preset)
{
	CurrentPreset = Preset;

	if (SunLight)
	{
		SunLight->SetRelativeRotation(FRotator(Preset.SunPitchDeg, Preset.SunYawDeg, 0.0f));
		SunLight->SetLightColor(Preset.SunColor);
		SunLight->SetIntensity(Preset.SunIntensity);
		SunLight->SetAtmosphereSunLight(true);
		SunLight->SetAtmosphereSunLightIndex(0);
	}

	if (SkyLight)
	{
		SkyLight->bRealTimeCapture = true;
		SkyLight->SetLightColor(Preset.SkyLightColor);
		SkyLight->SetIntensity(Preset.SkyLightIntensity);
	}

	if (HeightFog)
	{
		HeightFog->SetFogDensity(Preset.FogDensity);
		HeightFog->SetFogHeightFalloff(Preset.FogHeightFalloff);
		HeightFog->SetStartDistance(Preset.FogStartDistanceCm);
		HeightFog->SetFogInscatteringColor(Preset.FogInscatteringColor);
		HeightFog->SetVolumetricFog(Preset.bVolumetricFogEnabled);
		HeightFog->SetVolumetricFogScatteringDistribution(Preset.VolumetricFogScatteringDistribution);
		HeightFog->SetVolumetricFogAlbedo(Preset.FogInscatteringColor.ToFColor(true));
		HeightFog->SetVolumetricFogExtinctionScale(Preset.VolumetricFogExtinctionScale);
		HeightFog->SetVolumetricFogDistance(Preset.VolumetricFogDistanceCm);
	}

	if (VolumetricCloud)
	{
		VolumetricCloud->SetLayerBottomAltitude(Preset.CloudLayerBottomAltitudeKm);
		VolumetricCloud->SetLayerHeight(Preset.CloudLayerHeightKm);
		VolumetricCloud->SetGroundAlbedo(ActiveZoneId == 2 ? FColor(38, 46, 48, 255) : FColor(52, 62, 54, 255));
	}

	if (PostProcess)
	{
		PostProcess->bUnbound = true;
		PostProcess->Settings.bOverride_AutoExposureMinBrightness = true;
		PostProcess->Settings.AutoExposureMinBrightness = 0.25f;
		PostProcess->Settings.bOverride_AutoExposureMaxBrightness = true;
		PostProcess->Settings.AutoExposureMaxBrightness = 2.0f;
		PostProcess->Settings.bOverride_AutoExposureBias = true;
		PostProcess->Settings.AutoExposureBias = Preset.ExposureBias;
		PostProcess->Settings.bOverride_DynamicGlobalIlluminationMethod = true;
		PostProcess->Settings.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::Lumen;
		PostProcess->Settings.bOverride_ReflectionMethod = true;
		PostProcess->Settings.ReflectionMethod = EReflectionMethod::Lumen;
	}
}
