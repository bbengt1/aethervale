#include "Misc/AutomationTest.h"

#include "AethervaleAtmosphereActor.h"
#include "AethervaleCharacterRigComponent.h"
#include "AethervaleGraphicsSettings.h"
#include "AethervaleRemoteCharacter.h"
#include "AethervaleZonePropsActor.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PostProcessComponent.h"
#include "Engine/World.h"
#include "GraphicsPresets.h"
#include "Scalability.h"
#include "UI/AethervalePerfWidgets.h"
#include "UObject/Package.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AethervaleGfxTest
{
	float CVar(const TCHAR* Name)
	{
		float V = -999.0f;
		FAethervaleGraphics::GetCVarFloat(Name, V);
		return V;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase19PerfPresetsTest,
	"Aethervale.Phase19A.ScalabilityPresets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase19PerfPresetsTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::gfx;
	using AethervaleGfxTest::CVar;
	auto ExpectCVar = [this](const TCHAR* Name, float Expected)
	{
		const FString What = FString::Printf(TEXT("%s == %g"), Name, Expected);
		TestNearlyEqual(*What, static_cast<double>(CVar(Name)), static_cast<double>(Expected), 0.01);
	};


	FAethervaleGraphics::Shutdown();
	const Scalability::FQualityLevels Before = Scalability::GetQualityLevels();

	for (int32 Level = 0; Level < 3; ++Level)
	{
		FGraphicsSettings G = DefaultsFor(static_cast<EPreset>(Level));
		G.dynamic_resolution = false;
		FAethervaleGraphics::Apply(G, nullptr, false);
		const FPresetSpec Spec = MakeSpec(Level);
		const Scalability::FQualityLevels Q = Scalability::GetQualityLevels();
		TestEqual(TEXT("sg shadow"), Q.ShadowQuality, Spec.sg_shadow);
		TestEqual(TEXT("sg gi"), Q.GlobalIlluminationQuality, Spec.sg_gi);
		TestEqual(TEXT("sg reflection"), Q.ReflectionQuality, Spec.sg_reflection);
		ExpectCVar(TEXT("r.ScreenPercentage"), Spec.screen_percentage);
		for (const FCVarRule& Rule : CVarRules())
		{
			float Expected = 0.0f;
			TestTrue(TEXT("rule resolves"), ResolveCVar(Rule, Spec, Expected));
			ExpectCVar(UTF8_TO_TCHAR(Rule.name), Expected);
		}
	}
	FAethervaleGraphics::Apply(DefaultsFor(EPreset::Low), nullptr, false);
	ExpectCVar(TEXT("r.Shadow.Virtual.Enable"), 0.0f);
	ExpectCVar(TEXT("r.Lumen.DiffuseIndirect.Allow"), 0.0f);
	FAethervaleGraphics::Apply(DefaultsFor(EPreset::Medium), nullptr, false);
	ExpectCVar(TEXT("r.Shadow.Virtual.SMRT.RayCountDirectional"), 1.0f);
	ExpectCVar(TEXT("r.ReflectionMethod"), 2.0f);
	ExpectCVar(TEXT("r.Lumen.HardwareRayTracing"), 0.0f);
	FAethervaleGraphics::Apply(DefaultsFor(EPreset::High), nullptr, false);
	ExpectCVar(TEXT("r.Shadow.Virtual.SMRT.RayCountDirectional"), 2.0f);

	// Epic restores the pre-M19 look from DefaultEngine.ini.
	FAethervaleGraphics::Apply(DefaultsFor(EPreset::Epic), nullptr, false);
	ExpectCVar(TEXT("r.DynamicGlobalIlluminationMethod"), 1.0f);
	ExpectCVar(TEXT("r.ReflectionMethod"), 1.0f);
	ExpectCVar(TEXT("r.Shadow.Virtual.Enable"), 1.0f);
	ExpectCVar(TEXT("r.Shadow.Virtual.SMRT.RayCountDirectional"), 4.0f);
	ExpectCVar(TEXT("r.Nanite.AllowMaskedMaterials"), 1.0f);
	TestEqual(TEXT("Epic scalability"), Scalability::GetQualityLevels().ShadowQuality, 3);
	for (const FCVarRule& Rule : CVarRules())
	{
		const FString Name(UTF8_TO_TCHAR(Rule.name));
		float Baseline = 0.0f;
		if (TestTrue(Name + TEXT(" has baseline"), FAethervaleGraphics::GetBaselineCVar(*Name, Baseline)))
		{
			ExpectCVar(*Name, Baseline);
		}
	}

	FString CustomReply;
	FAethervaleGraphics::HandleCommand(TEXT("/gfx foliage 0.5"), nullptr, CustomReply, false);
	TestTrue(TEXT("Changing one option yields Custom"), FAethervaleGraphics::Get().preset == EPreset::Custom);
	TestNearlyEqual(TEXT("Custom density"), static_cast<double>(FAethervaleGraphics::GetActiveSpec().foliage_density), 0.5, 0.001);
#if PLATFORM_MAC
	ExpectCVar(TEXT("r.Lumen.HardwareRayTracing"), 0.0f);
#endif

	FAethervaleGraphics::Shutdown();
	TestEqual(TEXT("Shutdown restores scalability"), Scalability::GetQualityLevels().ShadowQuality, Before.ShadowQuality);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase19SettingsPersistenceTest,
	"Aethervale.Phase19A.GraphicsPersistence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase19SettingsPersistenceTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::gfx;
	const TCHAR* Section = TEXT("/Script/AethervaleClient.AethervaleGraphicsSettingsTest");
	FAethervaleGraphics::ClearSaved(Section);
	FGraphicsSettings Loaded;
	TestFalse(TEXT("Nothing saved on first launch"), FAethervaleGraphics::Load(Loaded, Section));

	FGraphicsSettings G = DefaultsFor(EPreset::High);
	G.frame_cap = 120;
	G.vsync = false;
	G.dynamic_resolution = true;
	G.show_fps = true;
	G.anti_aliasing = EAntiAliasing::Fxaa;
	G.motion_blur = 0.25f;
	G.sharpen = 1.25f;
	FAethervaleGraphics::Save(G, Section);
	TestTrue(TEXT("Saved settings load"), FAethervaleGraphics::Load(Loaded, Section));
	TestTrue(TEXT("Preset persists"), Loaded.preset == EPreset::High);
	TestEqual(TEXT("Frame cap persists"), Loaded.frame_cap, 120);
	TestFalse(TEXT("VSync persists"), Loaded.vsync);
	TestTrue(TEXT("DynRes persists"), Loaded.dynamic_resolution);
	TestTrue(TEXT("Show FPS persists"), Loaded.show_fps);
	TestTrue(TEXT("AA persists"), Loaded.anti_aliasing == EAntiAliasing::Fxaa);
	TestNearlyEqual(TEXT("Blur persists"), static_cast<double>(Loaded.motion_blur), 0.25, 0.001);
	TestNearlyEqual(TEXT("Sharpen persists"), static_cast<double>(Loaded.sharpen), 1.25, 0.001);

	ApplyCommand(G, "/gfx shadows low");
	ApplyCommand(G, "/gfx cap unlimited");
	FAethervaleGraphics::Save(G, Section);
	TestTrue(TEXT("Custom loads"), FAethervaleGraphics::Load(Loaded, Section));
	TestTrue(TEXT("Custom persists"), Loaded.preset == EPreset::Custom);
	TestEqual(TEXT("Custom shadows persist"), Loaded.shadow_level, 0);
	TestEqual(TEXT("Unlimited persists"), Loaded.frame_cap, 0);
	FAethervaleGraphics::ClearSaved(Section);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase19WorldTuningTest,
	"Aethervale.Phase19A.WorldTuning",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase19WorldTuningTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::gfx;
	AAethervaleZonePropsActor* Props = NewObject<AAethervaleZonePropsActor>(GetTransientPackage());
	if (TestTrue(TEXT("Props build"), Props->BuildZoneProps()) && Props->GetGrassClumpHism() && Props->GetPineTrunkHism())
	{
		UInstancedStaticMeshComponent* Grass = Props->GetGrassClumpHism();
		UInstancedStaticMeshComponent* Trees = Props->GetPineTrunkHism();
		const int32 GrassCount = Grass->GetInstanceCount();
		const int32 TreeWind = Trees->WorldPositionOffsetDisableDistance;
		Props->ApplyGraphicsSpec(MakeSpec(1));
		TestEqual(TEXT("Medium groundcover cull"), Grass->InstanceEndCullDistance, 3500);
		TestEqual(TEXT("Medium wind cutoff"), Trees->WorldPositionOffsetDisableDistance, FMath::Min(TreeWind, 2500));
		TestTrue(TEXT("Medium thins foliage"), Grass->GetInstanceCount() < GrassCount);
		TestTrue(TEXT("Zone swap keeps preset"), Props->SetZoneId(2));
		TestEqual(TEXT("Zone 2 groundcover cull"), Props->GetGrassClumpHism()->InstanceEndCullDistance, 3500);
		Props->SetZoneId(1);
		Props->ApplyGraphicsSpec(MakeSpec(3));
		Grass = Props->GetGrassClumpHism();
		Trees = Props->GetPineTrunkHism();
		TestEqual(TEXT("Epic restores density"), Grass->GetInstanceCount(), GrassCount);
		TestEqual(TEXT("Epic restores cull"), Trees->InstanceEndCullDistance, 18000);
		TestEqual(TEXT("Epic restores wind"), Trees->WorldPositionOffsetDisableDistance, TreeWind);
	}

	AAethervaleAtmosphereActor* Atmo = NewObject<AAethervaleAtmosphereActor>(GetTransientPackage());
	if (Atmo && Atmo->GetPostProcess() && Atmo->GetSunLight())
	{
		const float BaseShadow = Atmo->GetSunLight()->DynamicShadowDistanceMovableLight;
		FPostProcessSettings& PP = Atmo->GetPostProcess()->Settings;
		Atmo->ApplyGraphicsSpec(MakeSpec(0), 0.0f);
		Atmo->ApplyTimeOfDay(12.0f);
		TestEqual(TEXT("Low uses SSGI"), PP.DynamicGlobalIlluminationMethod, EDynamicGlobalIlluminationMethod::ScreenSpace);
		TestEqual(TEXT("Low uses SSR"), PP.ReflectionMethod, EReflectionMethod::ScreenSpace);
		TestTrue(TEXT("Motion blur overridden"), PP.bOverride_MotionBlurAmount && PP.MotionBlurAmount == 0.0f);
		TestNearlyEqual(TEXT("Low shadow distance"), static_cast<double>(Atmo->GetSunLight()->DynamicShadowDistanceMovableLight), 4000.0, 0.5);
		Atmo->ApplyGraphicsSpec(MakeSpec(3), 0.0f);
		TestEqual(TEXT("Epic Lumen GI"), PP.DynamicGlobalIlluminationMethod, EDynamicGlobalIlluminationMethod::Lumen);
		TestEqual(TEXT("Epic Lumen reflections"), PP.ReflectionMethod, EReflectionMethod::Lumen);
		TestFalse(TEXT("Epic leaves Lumen tuning alone"), static_cast<bool>(PP.bOverride_LumenSceneDetail));
		TestNearlyEqual(TEXT("Epic shadow distance"), static_cast<double>(Atmo->GetSunLight()->DynamicShadowDistanceMovableLight), static_cast<double>(BaseShadow), 0.5);
	}

	TSharedRef<SAethervaleFpsOverlay> Overlay = SNew(SAethervaleFpsOverlay);
	TestFalse(TEXT("Overlay starts hidden"), Overlay->IsShown());
	Overlay->SetShown(true);
	for (int32 i = 0; i < 40; ++i)
	{
		Overlay->AddFrame(1.0f / 60.0f);
	}
	TestTrue(TEXT("Overlay shows FPS"), Overlay->GetDisplayText().StartsWith(TEXT("60 FPS")));

	FString Sent;
	TSharedRef<SAethervaleGraphicsQuickSettings> Panel = SNew(SAethervaleGraphicsQuickSettings)
		.OnCommand_Lambda([&Sent](const FString& Cmd) { Sent = Cmd; });
	Panel->SendCommand(SAethervaleGraphicsQuickSettings::NextCommand(TEXT("cap"), DefaultsFor(EPreset::Medium)));
	TestEqual(TEXT("Quick settings cycles cap"), Sent, FString(TEXT("/gfx cap 120")));

	TestEqual(TEXT("No world, no PSO gather"), FAethervaleGraphics::PrewarmPsoCache(nullptr), 0);
	if (UWorld* World = UWorld::CreateWorld(EWorldType::Game, false))
	{
		World->InitializeActorsForPlay(FURL());
		if (AAethervaleRemoteCharacter* Remote = World->SpawnActor<AAethervaleRemoteCharacter>())
		{
			Remote->UpdateAnimationLod(5000.0, 0.1f);
			TestTrue(TEXT("Far actor throttled"), Remote->IsFarAnimationLod());
			if (Remote->GetCharacterRig())
			{
				TestTrue(TEXT("Rig interval set"), Remote->GetCharacterRig()->GetFarAnimationInterval() > 0.0f);
			}
			Remote->UpdateAnimationLod(1000.0, 0.1f);
			TestFalse(TEXT("Near actor full rate"), Remote->IsFarAnimationLod());
			TestTrue(TEXT("PSO gather finds components"), FAethervaleGraphics::PrewarmPsoCache(World) > 0);
		}
		World->DestroyWorld(false);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase19MacClampTest,
	"Aethervale.Phase19A.MacDefaultPresetClamp",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase19MacClampTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::gfx;
	TestTrue(TEXT("Mac fallback is Medium"), ClampBenchmarkPreset(-1, true) == EPreset::Medium);
	TestTrue(TEXT("Weak Mac may pick Low"), ClampBenchmarkPreset(0, true) == EPreset::Low);
	for (int32 Bench = 1; Bench <= 4; ++Bench)
	{
		TestTrue(TEXT("Mac benchmark clamps to Medium"), ClampBenchmarkPreset(Bench, true) == EPreset::Medium);
	}
	for (int32 Bench = -1; Bench <= 10; ++Bench)
	{
		const EPreset Picked = ClampBenchmarkPreset(Bench, true);
		TestTrue(TEXT("Mac auto-detect never picks High or Epic"), Picked == EPreset::Low || Picked == EPreset::Medium);
	}
	FGraphicsSettings Manual = DefaultsFor(ClampBenchmarkPreset(4, true));
	ApplyCommand(Manual, "/gfx high");
	TestTrue(TEXT("High can be chosen manually"), Manual.preset == EPreset::High);
	ApplyCommand(Manual, "/gfx epic");
	TestTrue(TEXT("Epic can be chosen manually"), Manual.preset == EPreset::Epic);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase19PacingTest,
	"Aethervale.Phase19A.FramePacingAndBlurDefaults",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase19PacingTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::gfx;
	using AethervaleGfxTest::CVar;
	auto ExpectCVar = [this](const TCHAR* Name, float Expected)
	{
		const FString What = FString::Printf(TEXT("%s == %g"), Name, Expected);
		TestNearlyEqual(*What, static_cast<double>(CVar(Name)), static_cast<double>(Expected), 0.01);
	};
	FAethervaleGraphics::Shutdown();
	TestTrue(TEXT("DynRes default on for Low"), DefaultsFor(EPreset::Low).dynamic_resolution);
	// Frame pacing and clarity.
	FGraphicsSettings G = DefaultsFor(EPreset::Medium);
	TestEqual(TEXT("Default cap 60"), G.frame_cap, 60);
	TestTrue(TEXT("VSync default on"), G.vsync);
	TestTrue(TEXT("DynRes default on for Medium"), G.dynamic_resolution);
	TestFalse(TEXT("DynRes default off for High"), DefaultsFor(EPreset::High).dynamic_resolution);
	FAethervaleGraphics::Apply(G, nullptr, false);
	ExpectCVar(TEXT("r.MotionBlurQuality"), 0.0f);
	ExpectCVar(TEXT("r.AntiAliasingMethod"), 4.0f);
	ExpectCVar(TEXT("r.Tonemapper.Sharpen"), 0.5f);
	ExpectCVar(TEXT("t.MaxFPS"), 60.0f);
	ExpectCVar(TEXT("r.VSync"), 1.0f);

	const int32 Caps[] = {30, 120, 0};
	for (int32 Cap : Caps)
	{
		G.frame_cap = Cap;
		FAethervaleGraphics::Apply(G, nullptr, false);
		ExpectCVar(TEXT("t.MaxFPS"), static_cast<float>(Cap));
	}
	struct FAaCase { EAntiAliasing Aa; float Expected; };
	const FAaCase Cases[] = {{EAntiAliasing::Taa, 2.0f}, {EAntiAliasing::Fxaa, 1.0f}, {EAntiAliasing::Off, 0.0f}, {EAntiAliasing::Tsr, 4.0f}};
	for (const FAaCase& Case : Cases)
	{
		G.anti_aliasing = Case.Aa;
		FAethervaleGraphics::Apply(G, nullptr, false);
		ExpectCVar(TEXT("r.AntiAliasingMethod"), Case.Expected);
	}
	FString Reply;
	TestTrue(TEXT("/gfx handled"), FAethervaleGraphics::HandleCommand(TEXT("/gfx blur 0.5"), nullptr, Reply, false));
	ExpectCVar(TEXT("r.MotionBlurQuality"), 4.0f);
	TestFalse(TEXT("chat not handled"), FAethervaleGraphics::HandleCommand(TEXT("hello"), nullptr, Reply, false));


	FAethervaleGraphics::Shutdown();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase19CustomTest,
	"Aethervale.Phase19A.CustomPreset",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase19CustomTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::gfx;
	const TCHAR* Commands[] = {TEXT("/gfx cap 30"), TEXT("/gfx vsync off"), TEXT("/gfx dynres off"), TEXT("/gfx aa fxaa"),
		TEXT("/gfx blur 0.5"), TEXT("/gfx sharpen 1"), TEXT("/gfx scale 80"), TEXT("/gfx foliage 0.5"),
		TEXT("/gfx view 1.2"), TEXT("/gfx shadows low"), TEXT("/gfx gi high")};
	FAethervaleGraphics::Shutdown();
	FString Reply;
	const FGraphicsSettings D = DefaultsFor(EPreset::Medium);
	for (const TCHAR* Cmd : Commands)
	{
		FAethervaleGraphics::Apply(D, nullptr, false);
		FAethervaleGraphics::HandleCommand(Cmd, nullptr, Reply, false);
		TestTrue(FString(Cmd) + TEXT(" switches to Custom"), FAethervaleGraphics::Get().preset == EPreset::Custom);
	}
	FAethervaleGraphics::Apply(D, nullptr, false);
	for (const TCHAR* Cmd : Commands)
	{
		FAethervaleGraphics::HandleCommand(Cmd, nullptr, Reply, false);
	}
	FAethervaleGraphics::HandleCommand(TEXT("/gfx medium"), nullptr, Reply, false);
	const FGraphicsSettings& G = FAethervaleGraphics::Get();
	TestTrue(TEXT("Named preset replaces Custom"), G.preset == EPreset::Medium);
	TestTrue(TEXT("Named preset overwrites all settings"),
		G.frame_cap == D.frame_cap && G.vsync == D.vsync && G.dynamic_resolution == D.dynamic_resolution
		&& G.anti_aliasing == D.anti_aliasing && G.motion_blur == D.motion_blur && G.sharpen == D.sharpen
		&& G.screen_percentage == D.screen_percentage && G.foliage_density == D.foliage_density
		&& G.view_distance_scale == D.view_distance_scale && G.shadow_level == D.shadow_level && G.gi_level == D.gi_level);
	FAethervaleGraphics::HandleCommand(TEXT("/gfx fps"), nullptr, Reply, false);
	TestTrue(TEXT("FPS overlay toggle keeps the preset"), FAethervaleGraphics::Get().preset == EPreset::Medium);
	FAethervaleGraphics::Shutdown();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleM19NonTsrFullResolutionTest,
	"Aethervale.M19.NonTsrFullResolution",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleM19NonTsrFullResolutionTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::gfx;
	FAethervaleGraphics::Shutdown();

	// Medium stores 75% + dynamic resolution; FXAA, TAA and Off must render it at 100% without dynamic resolution.
	FGraphicsSettings Medium = DefaultsFor(EPreset::Medium);
	TestNearlyEqual(TEXT("Medium stores 75% screen percentage"), static_cast<double>(Medium.screen_percentage), 75.0, 0.001);
	TestTrue(TEXT("Medium defaults to dynamic resolution"), Medium.dynamic_resolution);
	FAethervaleGraphics::Apply(Medium, nullptr, false);
	TestNearlyEqual(TEXT("Medium + TSR keeps the stored 75%"), static_cast<double>(AethervaleGfxTest::CVar(TEXT("r.ScreenPercentage"))), 75.0, 0.01);

	const EAntiAliasing NonTsr[] = {EAntiAliasing::Fxaa, EAntiAliasing::Taa, EAntiAliasing::Off};
	for (EAntiAliasing Aa : NonTsr)
	{
		FGraphicsSettings G = Medium;
		G.anti_aliasing = Aa;
		FAethervaleGraphics::Apply(G, nullptr, false);
		const FString Mode(UTF8_TO_TCHAR(AntiAliasingName(Aa)));
		TestNearlyEqual(*FString::Printf(TEXT("%s renders at 100%% screen percentage"), *Mode),
			static_cast<double>(AethervaleGfxTest::CVar(TEXT("r.ScreenPercentage"))), 100.0, 0.01);
		TestNearlyEqual(*FString::Printf(TEXT("%s reports 100%% effective screen percentage"), *Mode),
			static_cast<double>(FAethervaleGraphics::GetCurrentScreenPercentage()), 100.0, 0.01);
		TestFalse(*FString::Printf(TEXT("%s turns dynamic resolution off"), *Mode), EffectiveDynamicResolution(G));
		TestNearlyEqual(*FString::Printf(TEXT("%s leaves the stored screen percentage alone"), *Mode),
			static_cast<double>(FAethervaleGraphics::Get().screen_percentage), 75.0, 0.01);
		TestTrue(*FString::Printf(TEXT("%s leaves the stored dynamic resolution setting alone"), *Mode), FAethervaleGraphics::Get().dynamic_resolution);

		// Dynamic resolution must not pull the percentage back down while a non-TSR mode is active.
		for (int32 i = 0; i < 120; ++i)
		{
			FAethervaleGraphics::TickDynamicResolution(0.016f);
		}
		TestNearlyEqual(*FString::Printf(TEXT("%s stays at 100%% after dynamic resolution ticks"), *Mode),
			static_cast<double>(AethervaleGfxTest::CVar(TEXT("r.ScreenPercentage"))), 100.0, 0.01);

		G.anti_aliasing = EAntiAliasing::Tsr;
		FAethervaleGraphics::Apply(G, nullptr, false);
		TestNearlyEqual(*FString::Printf(TEXT("Switching back from %s to TSR restores 75%%"), *Mode),
			static_cast<double>(AethervaleGfxTest::CVar(TEXT("r.ScreenPercentage"))), 75.0, 0.01);
	}

	// Custom stored value is preserved too.
	FGraphicsSettings Custom = DefaultsFor(EPreset::Medium);
	Custom.preset = EPreset::Custom;
	Custom.screen_percentage = 60.0f;
	Custom.dynamic_resolution = false;
	Custom.anti_aliasing = EAntiAliasing::Fxaa;
	FAethervaleGraphics::Apply(Custom, nullptr, false);
	TestNearlyEqual(TEXT("Custom + FXAA renders at 100%"), static_cast<double>(AethervaleGfxTest::CVar(TEXT("r.ScreenPercentage"))), 100.0, 0.01);
	Custom.anti_aliasing = EAntiAliasing::Tsr;
	FAethervaleGraphics::Apply(Custom, nullptr, false);
	TestNearlyEqual(TEXT("Custom + TSR restores the stored 60%"), static_cast<double>(AethervaleGfxTest::CVar(TEXT("r.ScreenPercentage"))), 60.0, 0.01);

	FAethervaleGraphics::Shutdown();
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
