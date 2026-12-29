#include "AethervaleGraphicsSettings.h"

#include "AethervaleAtmosphereActor.h"
#include "AethervaleConfigStore.h"
#include "AethervaleZonePropsActor.h"
#include "Components/PrimitiveComponent.h"
#include "DynamicRHI.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "GameFramework/GameUserSettings.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/ConfigCacheIni.h"
#include "Scalability.h"
#include "ShaderPipelineCache.h"

DEFINE_LOG_CATEGORY_STATIC(LogAethervaleGraphics, Log, All);

namespace AethervaleGfxRuntime
{
	using namespace aethervale::gfx;

	struct FState
	{
		FGraphicsSettings Settings;
		FDynamicResolution DynRes;
		bool bActive = false;
		bool bCaptured = false;
		Scalability::FQualityLevels OriginalLevels;
		Scalability::FQualityLevels OriginalUserLevels;
		TMap<FString, FString> OriginalValues;
		TMap<FString, FString> EpicValues;
		TSet<FString> Touched;
	};

	FState& State()
	{
		static FState S;
		return S;
	}

	const TCHAR* const kExtraCVars[] = {
		TEXT("r.ScreenPercentage"),
		TEXT("r.Editor.Viewport.OverridePIEScreenPercentage"),
		TEXT("t.MaxFPS"),
		TEXT("r.VSync"),
		TEXT("r.VSyncEditor"),
		TEXT("r.AntiAliasingMethod"),
		TEXT("r.MotionBlurQuality"),
		TEXT("r.Tonemapper.Sharpen"),
		TEXT("r.Lumen.HardwareRayTracing"),
	};

	TArray<FString> ManagedCVars()
	{
		TArray<FString> Names;
		for (const FCVarRule& Rule : CVarRules())
		{
			Names.Add(FString(UTF8_TO_TCHAR(Rule.name)));
		}
		for (const TCHAR* Name : kExtraCVars)
		{
			Names.Add(Name);
		}
		return Names;
	}

	UGameUserSettings* UserSettings()
	{
		return GEngine ? GEngine->GetGameUserSettings() : nullptr;
	}

	void SetLevels(const Scalability::FQualityLevels& Levels)
	{
		Scalability::SetQualityLevels(Levels);
		if (UGameUserSettings* User = UserSettings())
		{
			User->ScalabilityQuality = Levels;
		}
	}

	void Capture(TMap<FString, FString>& Out)
	{
		Out.Reset();
		for (const FString& Name : ManagedCVars())
		{
			if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(*Name))
			{
				Out.Add(Name, CVar->GetString());
			}
		}
	}

	void EnsureCaptured()
	{
		FState& S = State();
		if (S.bCaptured)
		{
			return;
		}
		S.OriginalLevels = Scalability::GetQualityLevels();
		S.OriginalUserLevels = UserSettings() ? UserSettings()->ScalabilityQuality : S.OriginalLevels;
		Capture(S.OriginalValues);

		// Epic == the engine's Epic scalability plus this project's DefaultEngine.ini values.
		Scalability::FQualityLevels Epic = S.OriginalLevels;
		Epic.SetFromSingleQualityLevel(3);
		Epic.ResolutionQuality = S.OriginalLevels.ResolutionQuality;
		Scalability::SetQualityLevels(Epic);
		Capture(S.EpicValues);
		S.bCaptured = true;
	}

	bool CanWrite(IConsoleVariable* CVar)
	{
		if (!CVar || CVar->TestFlags(ECVF_ReadOnly))
		{
			return false;
		}
		const uint32 SetBy = static_cast<uint32>(CVar->GetFlags()) & static_cast<uint32>(ECVF_SetByMask);
		return SetBy <= static_cast<uint32>(ECVF_SetByCode);
	}

	// Keep the cvar's existing priority so later scalability changes are not rejected with warnings.
	// Every managed cvar is rewritten after each scalability change.
	EConsoleVariableFlags WritePriority(IConsoleVariable* CVar)
	{
		const uint32 SetBy = static_cast<uint32>(CVar->GetFlags()) & static_cast<uint32>(ECVF_SetByMask);
		return SetBy < static_cast<uint32>(ECVF_SetByScalability) ? ECVF_SetByScalability : static_cast<EConsoleVariableFlags>(SetBy);
	}

	void WriteCVar(const FString& Name, const FString& Value)
	{
		IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(*Name);
		if (!CanWrite(CVar) || FMath::IsNearlyEqual(CVar->GetFloat(), FCString::Atof(*Value), 0.001f))
		{
			return;
		}
		CVar->Set(*Value, WritePriority(CVar));
		State().Touched.Add(Name);
	}

	void WriteFloat(const TCHAR* Name, float Value)
	{
		WriteCVar(Name, FString::SanitizeFloat(Value));
	}

	void WriteInt(const TCHAR* Name, int32 Value)
	{
		WriteCVar(Name, FString::FromInt(Value));
	}

	void RestoreEpic(const FString& Name)
	{
		if (const FString* Value = State().EpicValues.Find(Name))
		{
			IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(*Name);
			if (CVar && CVar->GetString() == *Value)
			{
				return;
			}
			WriteCVar(Name, *Value);
		}
	}

	void ApplyScreenPercentage(float Pct)
	{
		if (Pct > 0.0f)
		{
			WriteInt(TEXT("r.Editor.Viewport.OverridePIEScreenPercentage"), 0);
			WriteFloat(TEXT("r.ScreenPercentage"), Pct);
		}
		else
		{
			RestoreEpic(TEXT("r.Editor.Viewport.OverridePIEScreenPercentage"));
			RestoreEpic(TEXT("r.ScreenPercentage"));
		}
	}

	FString OnOff(bool bOn) { return bOn ? TEXT("On") : TEXT("Off"); }
}

bool FAethervaleGraphics::Load(aethervale::gfx::FGraphicsSettings& OutSettings, const TCHAR* Section, const FString& IniPath)
{
	using namespace aethervale::gfx;
	int32 Version = 0;
	FAethervaleConfigStore Store(IniPath);
	if (!Store.GetInt(Section, TEXT("Version"), Version) || Version < 1)
	{
		return false;
	}
	FGraphicsSettings G;
	int32 Preset = static_cast<int32>(G.preset);
	int32 Aa = static_cast<int32>(G.anti_aliasing);
	Store.GetInt(Section, TEXT("Preset"), Preset);
	Store.GetInt(Section, TEXT("BaseLevel"), G.base_level);
	Store.GetInt(Section, TEXT("ShadowLevel"), G.shadow_level);
	Store.GetInt(Section, TEXT("GiLevel"), G.gi_level);
	Store.GetFloat(Section, TEXT("ScreenPercentage"), G.screen_percentage);
	Store.GetFloat(Section, TEXT("FoliageDensity"), G.foliage_density);
	Store.GetFloat(Section, TEXT("ViewDistanceScale"), G.view_distance_scale);
	Store.GetInt(Section, TEXT("FrameCap"), G.frame_cap);
	Store.GetBool(Section, TEXT("VSync"), G.vsync);
	Store.GetBool(Section, TEXT("DynamicResolution"), G.dynamic_resolution);
	Store.GetBool(Section, TEXT("ShowFps"), G.show_fps);
	Store.GetInt(Section, TEXT("AntiAliasing"), Aa);
	Store.GetFloat(Section, TEXT("MotionBlur"), G.motion_blur);
	Store.GetFloat(Section, TEXT("Sharpen"), G.sharpen);
	G.preset = static_cast<EPreset>(Preset);
	G.anti_aliasing = SanitizeAntiAliasing(Aa);
	Sanitize(G);
	OutSettings = G;
	return true;
}

void FAethervaleGraphics::Save(const aethervale::gfx::FGraphicsSettings& Settings, const TCHAR* Section, const FString& IniPath)
{
	FAethervaleConfigStore Store(IniPath);
	if (!Store.IsValid())
	{
		return;
	}
	aethervale::gfx::FGraphicsSettings G = Settings;
	aethervale::gfx::Sanitize(G);
	Store.SetInt(Section, TEXT("Version"), 1);
	Store.SetInt(Section, TEXT("Preset"), static_cast<int32>(G.preset));
	Store.SetInt(Section, TEXT("BaseLevel"), G.base_level);
	Store.SetInt(Section, TEXT("ShadowLevel"), G.shadow_level);
	Store.SetInt(Section, TEXT("GiLevel"), G.gi_level);
	Store.SetFloat(Section, TEXT("ScreenPercentage"), G.screen_percentage);
	Store.SetFloat(Section, TEXT("FoliageDensity"), G.foliage_density);
	Store.SetFloat(Section, TEXT("ViewDistanceScale"), G.view_distance_scale);
	Store.SetInt(Section, TEXT("FrameCap"), G.frame_cap);
	Store.SetBool(Section, TEXT("VSync"), G.vsync);
	Store.SetBool(Section, TEXT("DynamicResolution"), G.dynamic_resolution);
	Store.SetBool(Section, TEXT("ShowFps"), G.show_fps);
	Store.SetInt(Section, TEXT("AntiAliasing"), static_cast<int32>(G.anti_aliasing));
	Store.SetFloat(Section, TEXT("MotionBlur"), G.motion_blur);
	Store.SetFloat(Section, TEXT("Sharpen"), G.sharpen);
	Store.Flush();
}

bool FAethervaleGraphics::GetFirstLaunchPreset(aethervale::gfx::EPreset& OutPreset, const FString& IniPath)
{
	FAethervaleConfigStore Store(IniPath);
	int32 Preset = -1;
	if (!Store.GetInt(DefaultConfigSection, TEXT("FirstLaunchPreset"), Preset) || Preset < 0 || Preset > 3)
	{
		return false;
	}
	OutPreset = static_cast<aethervale::gfx::EPreset>(Preset);
	return true;
}

void FAethervaleGraphics::RecordFirstLaunchPreset(aethervale::gfx::EPreset Preset, const FString& IniPath)
{
	FAethervaleConfigStore Store(IniPath);
	Store.SetInt(DefaultConfigSection, TEXT("FirstLaunchPreset"), static_cast<int32>(Preset));
	Store.Flush();
}

void FAethervaleGraphics::ClearSaved(const TCHAR* Section)
{
	if (GConfig && !GGameUserSettingsIni.IsEmpty())
	{
		GConfig->SetInt(Section, TEXT("Version"), 0, GGameUserSettingsIni);
		GConfig->Flush(false, GGameUserSettingsIni);
	}
}

aethervale::gfx::EPreset FAethervaleGraphics::ChooseFirstLaunchPreset()
{
	using namespace AethervaleGfxRuntime;
	const bool bIsMac = PLATFORM_MAC != 0;
	int32 BenchLevel = -1;
	UGameUserSettings* User = UserSettings();
	if (User && FApp::CanEverRender())
	{
		EnsureCaptured();
		User->RunHardwareBenchmark();
		if (User->GetLastGPUBenchmarkResult() > 0.0f)
		{
			const Scalability::FQualityLevels& Q = User->ScalabilityQuality;
			BenchLevel = FMath::Min3(Q.ShadowQuality, Q.GlobalIlluminationQuality, Q.EffectsQuality);
		}
	}
	const EPreset Chosen = ClampBenchmarkPreset(BenchLevel, bIsMac);
	UE_LOG(LogAethervaleGraphics, Log, TEXT("First-launch benchmark level %d -> preset %s"), BenchLevel, UTF8_TO_TCHAR(PresetName(Chosen)));
	return Chosen;
}

void FAethervaleGraphics::Initialize(UWorld* World)
{
	aethervale::gfx::FGraphicsSettings G;
	bool bPersist = false;
	if (!Load(G))
	{
		G = aethervale::gfx::DefaultsFor(ChooseFirstLaunchPreset());
		RecordFirstLaunchPreset(G.preset);
		bPersist = true;
	}
	Apply(G, World, bPersist);
}

void FAethervaleGraphics::Shutdown()
{
	using namespace AethervaleGfxRuntime;
	FState& S = State();
	if (!S.bCaptured)
	{
		return;
	}
	Scalability::SetQualityLevels(S.OriginalLevels);
	if (UGameUserSettings* User = UserSettings())
	{
		User->ScalabilityQuality = S.OriginalUserLevels;
	}
	for (const FString& Name : S.Touched)
	{
		const FString* Value = S.OriginalValues.Find(Name);
		IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(*Name);
		if (Value && CanWrite(CVar) && !FMath::IsNearlyEqual(CVar->GetFloat(), FCString::Atof(**Value), 0.001f))
		{
			CVar->Set(**Value, WritePriority(CVar));
		}
	}
	S = FState();
}

const aethervale::gfx::FGraphicsSettings& FAethervaleGraphics::Get()
{
	return AethervaleGfxRuntime::State().Settings;
}

aethervale::gfx::FPresetSpec FAethervaleGraphics::GetActiveSpec()
{
	const AethervaleGfxRuntime::FState& S = AethervaleGfxRuntime::State();
	return S.bActive ? aethervale::gfx::Resolve(S.Settings) : aethervale::gfx::MakeSpec(3);
}

bool FAethervaleGraphics::IsActive()
{
	return AethervaleGfxRuntime::State().bActive;
}

void FAethervaleGraphics::Apply(const aethervale::gfx::FGraphicsSettings& Settings, UWorld* World, bool bPersist)
{
	using namespace AethervaleGfxRuntime;
	EnsureCaptured();
	FState& S = State();
	FGraphicsSettings G = Settings;
	Sanitize(G);
	const FPresetSpec Spec = Resolve(G);
	const bool bResetDynRes = !S.bActive || S.Settings.screen_percentage != G.screen_percentage
		|| S.Settings.frame_cap != G.frame_cap || S.Settings.dynamic_resolution != G.dynamic_resolution
		|| S.Settings.anti_aliasing != G.anti_aliasing;
	S.Settings = G;
	S.bActive = true;

	Scalability::FQualityLevels Levels = S.OriginalLevels;
	Levels.SetFromSingleQualityLevel(Spec.sg_general);
	Levels.ResolutionQuality = S.OriginalLevels.ResolutionQuality;
	Levels.ShadowQuality = Spec.sg_shadow;
	Levels.GlobalIlluminationQuality = Spec.sg_gi;
	Levels.ReflectionQuality = Spec.sg_reflection;
	SetLevels(Levels);

	for (const FCVarRule& Rule : CVarRules())
	{
		const FString Name(UTF8_TO_TCHAR(Rule.name));
		float Value = 0.0f;
		if (ResolveCVar(Rule, Spec, Value))
		{
			WriteFloat(*Name, Value);
		}
		else
		{
			RestoreEpic(Name);
		}
	}
#if PLATFORM_MAC
	WriteInt(TEXT("r.Lumen.HardwareRayTracing"), 0);
#else
	if (Spec.gi_level < 3)
	{
		WriteInt(TEXT("r.Lumen.HardwareRayTracing"), 0);
	}
	else
	{
		RestoreEpic(TEXT("r.Lumen.HardwareRayTracing"));
	}
#endif

	WriteInt(TEXT("t.MaxFPS"), G.frame_cap);
	WriteInt(TEXT("r.VSync"), G.vsync ? 1 : 0);
	WriteInt(TEXT("r.VSyncEditor"), G.vsync ? 1 : 0);
	WriteInt(TEXT("r.AntiAliasingMethod"), AntiAliasingCVar(G.anti_aliasing));
	WriteInt(TEXT("r.MotionBlurQuality"), MotionBlurQuality(G.motion_blur));
	WriteFloat(TEXT("r.Tonemapper.Sharpen"), G.sharpen);

	if (bResetDynRes)
	{
		S.DynRes.Reset(EffectiveScreenPercentage(G), G.frame_cap);
	}
	ApplyScreenPercentage(EffectiveDynamicResolution(G) ? S.DynRes.current_pct : EffectiveScreenPercentage(G));

	if (World)
	{
		for (TActorIterator<AAethervaleZonePropsActor> It(World); It; ++It)
		{
			It->ApplyGraphicsSpec(Spec);
		}
		for (TActorIterator<AAethervaleAtmosphereActor> It(World); It; ++It)
		{
			It->ApplyGraphicsSpec(Spec, G.motion_blur);
		}
	}

	if (bPersist)
	{
		Save(G);
	}
}

FString FAethervaleGraphics::Describe(const aethervale::gfx::FGraphicsSettings& G)
{
	using namespace AethervaleGfxRuntime;
	const FString Cap = G.frame_cap > 0 ? FString::FromInt(G.frame_cap) : FString(TEXT("Unlimited"));
	const FString Scale = G.screen_percentage > 0.0f ? FString::Printf(TEXT("%.0f%%"), G.screen_percentage) : FString(TEXT("Auto"));
	return FString::Printf(TEXT("Graphics: %s | Scale %s | Cap %s | VSync %s | DynRes %s | AA %s | Blur %.2f | Sharpen %.2f | FPS %s"),
		UTF8_TO_TCHAR(PresetName(G.preset)), *Scale, *Cap, *OnOff(G.vsync), *OnOff(G.dynamic_resolution),
		UTF8_TO_TCHAR(AntiAliasingName(G.anti_aliasing)), G.motion_blur, G.sharpen, *OnOff(G.show_fps));
}

bool FAethervaleGraphics::HandleCommand(const FString& Text, UWorld* World, FString& OutReply, bool bPersist)
{
	using namespace aethervale::gfx;
	FGraphicsSettings G = Get();
	const FTCHARToUTF8 Utf8(*Text);
	switch (ApplyCommand(G, std::string(Utf8.Get(), Utf8.Length())))
	{
	case ECommandResult::NotHandled:
		return false;
	case ECommandResult::Changed:
		Apply(G, World, bPersist);
		OutReply = Describe(Get());
		return true;
	case ECommandResult::Status:
		OutReply = Describe(G) + TEXT(" | ") + FString(UTF8_TO_TCHAR(CommandUsage()));
		return true;
	default:
		OutReply = FString(UTF8_TO_TCHAR(CommandUsage()));
		return true;
	}
}

float FAethervaleGraphics::GetGpuFrameMs()
{
	if (!FApp::CanEverRender())
	{
		return 0.0f;
	}
	return static_cast<float>(FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles(0)));
}

void FAethervaleGraphics::TickDynamicResolution(float DeltaSeconds)
{
	AethervaleGfxRuntime::FState& S = AethervaleGfxRuntime::State();
	if (S.bActive && EffectiveDynamicResolution(S.Settings) && S.DynRes.Update(DeltaSeconds, GetGpuFrameMs()))
	{
		AethervaleGfxRuntime::ApplyScreenPercentage(S.DynRes.current_pct);
	}
}

float FAethervaleGraphics::GetCurrentScreenPercentage()
{
	const AethervaleGfxRuntime::FState& S = AethervaleGfxRuntime::State();
	return EffectiveDynamicResolution(S.Settings) ? S.DynRes.current_pct : EffectiveScreenPercentage(S.Settings);
}

bool FAethervaleGraphics::GetCVarFloat(const TCHAR* Name, float& OutValue)
{
	IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(Name);
	if (!CVar)
	{
		return false;
	}
	OutValue = CVar->GetFloat();
	return true;
}

bool FAethervaleGraphics::GetBaselineCVar(const TCHAR* Name, float& OutValue)
{
	const FString* Value = AethervaleGfxRuntime::State().EpicValues.Find(Name);
	if (!Value)
	{
		return false;
	}
	OutValue = FCString::Atof(**Value);
	return true;
}

int32 FAethervaleGraphics::GetPendingPsoPrecompiles()
{
	return static_cast<int32>(FShaderPipelineCache::NumPrecompilesRemaining());
}

int32 FAethervaleGraphics::PrewarmPsoCache(UWorld* World)
{
	if (!World)
	{
		return 0;
	}
	const bool bCanRender = FApp::CanEverRender();
	if (bCanRender)
	{
		AethervaleGfxRuntime::WriteInt(TEXT("r.PSOPrecaching"), 1);
		FShaderPipelineCache::SetBatchMode(FShaderPipelineCache::BatchMode::Fast);
		FShaderPipelineCache::ResumeBatching();
	}
	int32 Gathered = 0;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		TArray<UPrimitiveComponent*> Prims;
		It->GetComponents<UPrimitiveComponent>(Prims);
		for (UPrimitiveComponent* Prim : Prims)
		{
			if (!Prim || !Prim->IsRegistered())
			{
				continue;
			}
			if (bCanRender)
			{
				Prim->PrecachePSOs();
			}
			++Gathered;
		}
	}
	UE_LOG(LogAethervaleGraphics, Log, TEXT("PSO pre-warm gathered %d components (%d cached precompiles pending)"), Gathered, GetPendingPsoPrecompiles());
	return Gathered;
}
