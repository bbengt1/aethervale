#include "Misc/AutomationTest.h"

#include <initializer_list>

#include "AethervaleAudioSubsystem.h"
#include "AethervaleConfigStore.h"
#include "AethervaleGraphicsSettings.h"
#include "AethervaleSettingsSession.h"
#include "AethervaleSlateWidgets.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UI/AethervaleDraggableFrame.h"
#include "UI/AethervalePerfWidgets.h"
#include "UI/AethervaleSettingsWidget.h"
#include "UObject/Package.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AethervaleSettingsTest
{
	using FGfx = aethervale::gfx::FGraphicsSettings;

	/** Temporary settings files plus an audio subsystem that writes only to them. */
	struct FFixture
	{
		FString Dir;
		FString Ini;
		FString Layout;
		UAethervaleAudioSubsystem* Audio = nullptr;

		explicit FFixture(const TCHAR* Name)
		{
			Dir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"), Name));
			Ini = FPaths::Combine(Dir, TEXT("GameUserSettings.ini"));
			Layout = FPaths::Combine(Dir, TEXT("AethervaleHudLayout.json"));
			if (IFileManager::Get().DirectoryExists(*Dir))
			{
				IFileManager::Get().DeleteDirectory(*Dir, false, true);
			}
			Audio = NewAudio();
		}
		~FFixture()
		{
			Audio->SetPersistenceEnabled(false);
			IFileManager::Get().DeleteDirectory(*Dir, false, true);
		}
		UAethervaleAudioSubsystem* NewAudio() const
		{
			UAethervaleAudioSubsystem* A = NewObject<UAethervaleAudioSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
			A->SetConfigPathOverride(Ini);
			A->SetPersistenceEnabled(true);
			return A;
		}
		FAethervaleSettingsHooks Hooks() const
		{
			FAethervaleSettingsHooks H;
			H.bPersist = true;
			H.IniPath = Ini;
			H.Audio = Audio;
			return H;
		}
		TSharedRef<SAethervaleZoneChatWidget> NewHud() const
		{
			return SNew(SAethervaleZoneChatWidget).LayoutFilePath(Layout);
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervale19BTabsTest, "Aethervale.Phase19B.TabbedSettingsBuild",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervale19BTabsTest::RunTest(const FString& Parameters)
{
	AethervaleSettingsTest::FFixture F(TEXT("Phase19BTabs"));
	TSharedRef<SAethervaleZoneChatWidget> Hud = F.NewHud();
	TSharedPtr<SAethervaleSettingsWidget> W = Hud->GetSettingsWidget();
	if (!TestTrue(TEXT("HUD hosts the tabbed Settings window"), W.IsValid()))
	{
		return false;
	}
	TestFalse(TEXT("Starts closed"), W->IsOpen());
	Hud->SetSettingsPanelOpen(true);
	TestTrue(TEXT("Opens on Graphics"), W->IsTabVisible(EAethervaleSettingsTab::Graphics));

	auto Expect = [this, &W](EAethervaleSettingsTab Tab, std::initializer_list<const TCHAR*> Rows)
	{
		W->SetActiveTab(Tab);
		TestTrue(TEXT("Tab built"), W->IsTabBuilt(Tab));
		TestTrue(TEXT("Tab visible"), W->IsTabVisible(Tab));
		const TArray<FString> Labels = W->GetRowLabels(Tab);
		for (const TCHAR* Row : Rows)
		{
			TestTrue(FString::Printf(TEXT("Has row %s"), Row), Labels.Contains(FString(Row)));
		}
	};
	Expect(EAethervaleSettingsTab::Graphics, {TEXT("Quality Preset"), TEXT("Resolution"), TEXT("Window Mode"), TEXT("Screen Percentage"),
		TEXT("Frame Rate Cap"), TEXT("VSync"), TEXT("Dynamic Resolution"), TEXT("Anti-Aliasing"), TEXT("Motion Blur"), TEXT("Sharpening"),
		TEXT("View Distance"), TEXT("Foliage Density"), TEXT("Shadow Quality"), TEXT("Global Illumination"), TEXT("Show FPS [F11]")});
	Expect(EAethervaleSettingsTab::Sound, {TEXT("Master"), TEXT("Music"), TEXT("Ambient"), TEXT("Effects"), TEXT("UI"),
		TEXT("Mute All Sound"), TEXT("Mute when game is in background")});
	TestFalse(TEXT("Only one tab visible"), W->IsTabVisible(EAethervaleSettingsTab::Graphics));
	Expect(EAethervaleSettingsTab::Interface, {TEXT("Mouse Sensitivity"), TEXT("UI Scale"), TEXT("Show FPS [F11]"), TEXT("HUD Layout")});

	TestTrue(TEXT("Motion blur defaults to 0"), W->GetSession().GetGraphics().motion_blur == 0.0f);
	W->PressClose();
	TestFalse(TEXT("Close button closes the panel"), Hud->IsSettingsPanelOpen());
	Hud->SetSettingsPanelOpen(true);
	W->PressApply();
	TestFalse(TEXT("Apply closes the panel"), Hud->IsSettingsPanelOpen());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervale19BPersistenceTest, "Aethervale.Phase19B.SettingsPersistenceRoundTrip",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervale19BPersistenceTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::gfx;
	using AethervaleSettingsTest::FGfx;
	AethervaleSettingsTest::FFixture F(TEXT("Phase19BPersist"));

	// A sensitivity saved before 19B carries over.
	{
		FAethervaleConfigStore Legacy(F.Ini);
		Legacy.SetString(TEXT("/Script/AethervaleClient.AethervaleUserSettings"), TEXT("MouseSensitivityScale"), TEXT("1.650000"));
		Legacy.Flush();
	}
	FAethervaleGraphics::RecordFirstLaunchPreset(EPreset::Low, F.Ini);

	FAethervaleSettingsSession S;
	S.Attach(F.Hooks());
	S.Begin();
	TestTrue(TEXT("Legacy sensitivity kept"), S.GetMouseSensitivity() == 1.65f);
	TestEqual(TEXT("First-launch preset shown"), S.GetFirstLaunchLabel(), FString(TEXT("Low")));

	S.SelectPreset(EPreset::High);
	FGfx Loaded;
	TestTrue(TEXT("Named preset saved"), FAethervaleGraphics::Load(Loaded, FAethervaleGraphics::DefaultConfigSection, F.Ini));
	TestTrue(TEXT("Named preset round-trips"), FAethervaleSettingsSession::SameGraphics(Loaded, DefaultsFor(EPreset::High)));

	S.EditGraphics([](FGfx& G) { G.frame_cap = 120; G.vsync = false; G.dynamic_resolution = true; G.anti_aliasing = EAntiAliasing::Fxaa;
		G.motion_blur = 0.35f; G.sharpen = 1.15f; G.screen_percentage = 83.0f; G.foliage_density = 0.55f; G.view_distance_scale = 1.3f;
		G.shadow_level = 0; G.gi_level = 3; });
	S.SetShowFps(true);
	S.SetVolume(EAethervaleSoundChannel::Master, 0.45f);
	S.SetVolume(EAethervaleSoundChannel::Music, 0.3f);
	S.SetVolume(EAethervaleSoundChannel::Ambient, 0.1f);
	S.SetVolume(EAethervaleSoundChannel::Effects, 0.65f);
	S.SetVolume(EAethervaleSoundChannel::Ui, 0.2f);
	S.SetMuted(true);
	S.SetMuteInBackground(false);
	S.SetMouseSensitivity(2.35f);
	S.SetUiScale(1.15f);
	TestTrue(TEXT("Apply succeeds"), S.Apply());
	S.End();
	TestTrue(TEXT("Temp ini written"), FPaths::FileExists(F.Ini));

	UAethervaleAudioSubsystem* Reloaded = F.NewAudio();
	Reloaded->SetPersistenceEnabled(false);
	TestTrue(TEXT("Audio reloads"), Reloaded->LoadSettingsFromConfig(F.Ini));
	FAethervaleSettingsHooks H = F.Hooks();
	H.Audio = Reloaded;
	FAethervaleSettingsSession R;
	R.Attach(H);
	TestTrue(TEXT("Graphics round-trip exactly"), FAethervaleSettingsSession::SameGraphics(R.GetGraphics(), S.GetGraphics()));
	TestTrue(TEXT("Volumes round-trip exactly"), R.GetSound().Buses == S.GetSound().Buses);
	TestTrue(TEXT("UI volume round-trips exactly"), R.GetSound().UiVolume == S.GetSound().UiVolume);
	TestTrue(TEXT("Mute round-trips"), R.IsMuted());
	TestFalse(TEXT("Mute in background round-trips"), R.GetMuteInBackground());
	TestTrue(TEXT("Sensitivity round-trips exactly"), R.GetMouseSensitivity() == 2.35f);
	TestTrue(TEXT("UI scale round-trips exactly"), R.GetUiScale() == 1.15f);
	TestTrue(TEXT("Show FPS round-trips"), R.GetShowFps());
	TestEqual(TEXT("First-launch preset survives later saves"), R.GetFirstLaunchLabel(), FString(TEXT("Low")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervale19BGraphicsTest, "Aethervale.Phase19B.GraphicsLiveCustomAndRevert",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervale19BGraphicsTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::gfx;
	using AethervaleSettingsTest::FGfx;
	AethervaleSettingsTest::FFixture F(TEXT("Phase19BGraphics"));
	FAethervaleGraphics::Shutdown();
	const FGfx Start = DefaultsFor(EPreset::Medium);
	FAethervaleGraphics::Apply(Start, nullptr, false);

	FAethervaleSettingsHooks H = F.Hooks();
	H.bUseEngineGraphics = true;
	FAethervaleSettingsSession S;
	S.Attach(H);
	S.Begin();

	S.EditGraphics([](FGfx& G) { G.vsync = true; });
	TestEqual(TEXT("Re-picking the same value keeps the preset"), S.GetPresetLabel(), FString(TEXT("Medium")));
	S.EditGraphics([](FGfx& G) { G.frame_cap = 30; });
	TestEqual(TEXT("One change shows Custom"), S.GetPresetLabel(), FString(TEXT("Custom")));
	float Cap = 0.0f;
	FAethervaleGraphics::GetCVarFloat(TEXT("t.MaxFPS"), Cap);
	TestTrue(TEXT("Change applies live"), FMath::IsNearlyEqual(Cap, 30.0f));
	FGfx Loaded;
	FAethervaleGraphics::Load(Loaded, FAethervaleGraphics::DefaultConfigSection, F.Ini);
	TestTrue(TEXT("Custom change persists"), Loaded.preset == EPreset::Custom && Loaded.frame_cap == 30);

	S.SelectPreset(EPreset::Low);
	TestEqual(TEXT("Named preset replaces Custom"), S.GetPresetLabel(), FString(TEXT("Low")));
	TestTrue(TEXT("Named preset overwrites"), FAethervaleSettingsSession::SameGraphics(FAethervaleGraphics::Get(), DefaultsFor(EPreset::Low)));

	S.SetVolume(EAethervaleSoundChannel::Music, 0.1f);
	S.SetMouseSensitivity(2.0f);
	S.SetUiScale(1.25f);
	S.Revert();
	TestTrue(TEXT("Revert restores graphics"), FAethervaleSettingsSession::SameGraphics(FAethervaleGraphics::Get(), Start));
	FAethervaleGraphics::Load(Loaded, FAethervaleGraphics::DefaultConfigSection, F.Ini);
	TestTrue(TEXT("Revert persists"), FAethervaleSettingsSession::SameGraphics(Loaded, Start));
	TestTrue(TEXT("Revert restores sound"), F.Audio->GetSettings() == aethervale::audio::FAudioSettings{});
	TestTrue(TEXT("Revert restores sensitivity"), FAethervaleUserSettings::LoadMouseSensitivity(F.Ini) == 1.0f);
	TestTrue(TEXT("Revert restores UI scale"), FAethervaleUserSettings::LoadUiScale(F.Ini) == 1.0f);
	S.End();
	FAethervaleGraphics::Shutdown();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervale19BDisplayTest, "Aethervale.Phase19B.DisplayConfirmTimeout",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervale19BDisplayTest::RunTest(const FString& Parameters)
{
	AethervaleSettingsTest::FFixture F(TEXT("Phase19BDisplay"));
	FAethervaleDisplayMode Screen;
	FAethervaleSettingsHooks H = F.Hooks();
	H.bDisplayAvailable = true;
	H.Resolutions = {FIntPoint(1280, 720), FIntPoint(1920, 1080)};
	H.ReadDisplay = [&Screen]() { return Screen; };
	H.ApplyDisplay = [&Screen](const FAethervaleDisplayMode& M) { Screen = M; };
	const FAethervaleDisplayMode Original = Screen;

	TSharedRef<SAethervaleSettingsWidget> W = SNew(SAethervaleSettingsWidget);
	FAethervaleSettingsSession& S = W->GetSession();
	S.Attach(H);
	W->SetOpen(true);

	S.CycleResolution(-1);
	S.StageWindowMode(EAethervaleWindowMode::Fullscreen);
	TestTrue(TEXT("Display change waits for Apply"), Screen == Original);
	W->PressApply();
	TestTrue(TEXT("Apply asks for confirmation"), S.IsAwaitingDisplayConfirm() && W->IsOpen());
	TestTrue(TEXT("Display switched"), Screen.Resolution == FIntPoint(1280, 720) && Screen.Mode == EAethervaleWindowMode::Fullscreen);
	FAethervaleDisplayMode Saved;
	TestFalse(TEXT("Unconfirmed mode not saved"), FAethervaleUserSettings::LoadDisplayMode(Saved, F.Ini));
	W->TickSettings(14.5f);
	TestTrue(TEXT("Still waiting before 15 s"), S.IsAwaitingDisplayConfirm());
	W->TickSettings(0.6f);
	TestTrue(TEXT("Timeout reverts"), !S.IsAwaitingDisplayConfirm() && Screen == Original);

	S.StageResolution(FIntPoint(1280, 720));
	W->PressApply();
	W->PressRevertDisplay();
	TestTrue(TEXT("Revert button reverts"), Screen == Original);

	S.StageResolution(FIntPoint(1280, 720));
	W->PressApply();
	W->PressClose();
	TestTrue(TEXT("Closing reverts an unconfirmed mode"), Screen == Original);

	W->SetOpen(true);
	S.StageResolution(FIntPoint(1280, 720));
	W->PressApply();
	W->PressKeepDisplay();
	TestFalse(TEXT("Keep finishes Apply"), W->IsOpen());
	TestTrue(TEXT("Kept mode saved"), FAethervaleUserSettings::LoadDisplayMode(Saved, F.Ini) && Saved.Resolution == FIntPoint(1280, 720));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervale19BSoundTest, "Aethervale.Phase19B.SoundSlidersAndMuteSync",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervale19BSoundTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::audio;
	AethervaleSettingsTest::FFixture F(TEXT("Phase19BSound"));
	FAethervaleSettingsSession S;
	S.Attach(F.Hooks());
	S.Begin();

	S.SetVolume(EAethervaleSoundChannel::Master, 0.5f);
	S.SetVolume(EAethervaleSoundChannel::Effects, 0.5f);
	S.SetVolume(EAethervaleSoundChannel::Ui, 1.0f);
	TestTrue(TEXT("Effects bus independent"), FMath::IsNearlyEqual(F.Audio->GetSfxGain(EAudioSfx::MeleeHit), 0.25f));
	TestTrue(TEXT("UI bus independent"), FMath::IsNearlyEqual(F.Audio->GetSfxGain(EAudioSfx::UiClick), 0.5f));

	FString Reply;
	F.Audio->HandleChatCommand(TEXT("/volume music 25"), Reply);
	TestTrue(TEXT("/volume moves the slider"), FMath::IsNearlyEqual(S.GetVolume(EAethervaleSoundChannel::Music), 0.25f));
	F.Audio->HandleChatCommand(TEXT("/volume ui 40"), Reply);
	TestTrue(TEXT("/volume ui moves the slider"), FMath::IsNearlyEqual(S.GetVolume(EAethervaleSoundChannel::Ui), 0.4f));
	TestTrue(TEXT("/volume ui leaves Effects alone"), FMath::IsNearlyEqual(S.GetVolume(EAethervaleSoundChannel::Effects), 0.5f));
	F.Audio->HandleChatCommand(TEXT("/mute"), Reply);
	TestTrue(TEXT("/mute syncs the toggle"), S.IsMuted());
	TestTrue(TEXT("Mute silences UI"), FMath::IsNearlyZero(F.Audio->GetUiEffectiveGain()));
	TestTrue(TEXT("Mute keeps slider positions"), FMath::IsNearlyEqual(S.GetVolume(EAethervaleSoundChannel::Music), 0.25f));
	S.SetMuted(false);
	TestFalse(TEXT("Toggle syncs the subsystem"), F.Audio->IsMuted());

	UAethervaleAudioSubsystem* Reloaded = F.NewAudio();
	Reloaded->SetPersistenceEnabled(false);
	TestTrue(TEXT("Sound persisted without Apply"), Reloaded->LoadSettingsFromConfig(F.Ini));
	TestTrue(TEXT("Reloaded volumes match"), Reloaded->GetSettings() == F.Audio->GetSettings() && Reloaded->GetUiVolume() == F.Audio->GetUiVolume());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervale19BFpsTest, "Aethervale.Phase19B.FpsToggleSyncsWithF11",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervale19BFpsTest::RunTest(const FString& Parameters)
{
	AethervaleSettingsTest::FFixture F(TEXT("Phase19BFps"));
	FAethervaleGraphics::Shutdown();
	FAethervaleGraphics::Apply(aethervale::gfx::DefaultsFor(aethervale::gfx::EPreset::Medium), nullptr, false);
	TSharedRef<SAethervaleFpsOverlay> Overlay = SNew(SAethervaleFpsOverlay);
	TSharedRef<SAethervaleZoneChatWidget> Hud = F.NewHud();
	FAethervaleSettingsHooks H = F.Hooks();
	H.bUseEngineGraphics = true;
	H.OnShowFps = [Overlay](bool bShow) { Overlay->SetShown(bShow); };
	FAethervaleSettingsSession& S = Hud->GetSettingsWidget()->GetSession();
	S.Attach(H);
	Hud->SetSettingsPanelOpen(true);

	S.SetShowFps(true);
	TestTrue(TEXT("Toggle shows overlay"), Overlay->IsShown());
	TestEqual(TEXT("Toggle keeps preset"), S.GetPresetLabel(), FString(TEXT("Medium")));
	TestTrue(TEXT("F11 handled"), Hud->HandlePanelHotkey(EKeys::F11));
	TestTrue(TEXT("F11 clears toggle and overlay"), !S.GetShowFps() && !Overlay->IsShown());
	FString Reply;
	FAethervaleGraphics::HandleCommand(TEXT("/gfx fps on"), nullptr, Reply, false);
	TestTrue(TEXT("/gfx fps syncs toggle"), S.GetShowFps());
	Hud->SetSettingsPanelOpen(false);
	FAethervaleGraphics::Shutdown();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervale19BLayoutTest, "Aethervale.Phase19B.UiLayoutReset",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervale19BLayoutTest::RunTest(const FString& Parameters)
{
	AethervaleSettingsTest::FFixture F(TEXT("Phase19BLayout"));
	TSharedRef<SAethervaleZoneChatWidget> Hud = F.NewHud();
	const TArray<FString> Ids = Hud->GetDraggableFrameIds();
	const TCHAR* Required[] = {TEXT("player_frame"), TEXT("target_frame"), TEXT("party_frame"), TEXT("quest_tracker"),
		TEXT("minimap"), TEXT("chat_panel"), TEXT("bag_grid"), TEXT("action_bar")};
	for (const TCHAR* Id : Required)
	{
		TestTrue(FString::Printf(TEXT("%s is draggable"), Id), Ids.Contains(FString(Id)));
	}
	const FVector2D Offset(40.0, 25.0);
	for (const FString& Id : Ids)
	{
		Hud->MoveFrame(Id, Offset);
	}
	TMap<FString, FVector2D> Saved;
	TestTrue(TEXT("Offsets saved"), FAethervaleHudLayoutStore::LoadFromFile(F.Layout, Saved) && Saved.Num() == Ids.Num());
	TSharedRef<SAethervaleZoneChatWidget> Again = F.NewHud();
	TestTrue(TEXT("Offsets reload"), Again->GetFrameOffset(TEXT("chat_panel")).Equals(Offset, 0.01));

	FAethervaleSettingsSession& S = Hud->GetSettingsWidget()->GetSession();
	S.ConfirmLayoutReset();
	TestTrue(TEXT("No reset without a request"), Hud->GetFrameOffset(Ids[0]).Equals(Offset, 0.01));
	Hud->SetSettingsPanelOpen(true);
	Hud->GetSettingsWidget()->SetActiveTab(EAethervaleSettingsTab::Interface);
	S.RequestLayoutReset();
	TestTrue(TEXT("Reset asks first"), Hud->IsSettingsPanelOpen() && S.IsAwaitingLayoutReset());
	S.CancelLayoutReset();
	for (const FString& Id : Ids)
	{
		TestTrue(Id + TEXT(" unmoved after cancel"), Hud->GetFrameOffset(Id).Equals(Offset, 0.01));
	}
	S.RequestLayoutReset();
	S.ConfirmLayoutReset();
	for (const FString& Id : Ids)
	{
		TestTrue(Id + TEXT(" back at default"), Hud->GetFrameOffset(Id).Equals(FVector2D::ZeroVector, 0.01));
	}
	TestTrue(TEXT("Saved layout cleared"), FAethervaleHudLayoutStore::LoadFromFile(F.Layout, Saved) && Saved.Num() == 0);

	S.SetUiScale(1.25f);
	TestTrue(TEXT("UI scale reaches the HUD"), Hud->GetHudScale() == 1.25f);
	S.SetUiScale(9.0f);
	TestTrue(TEXT("UI scale clamps"), Hud->GetHudScale() == FAethervaleUserSettings::MaxUiScale);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervale19BKeysTest, "Aethervale.Phase19B.SettingsKeybinds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervale19BKeysTest::RunTest(const FString& Parameters)
{
	AethervaleSettingsTest::FFixture F(TEXT("Phase19BKeys"));
	TestTrue(TEXT("Settings on F10"), FAethervaleHotkeys::Settings() == EKeys::F10);
	TestTrue(TEXT("FPS on F11"), FAethervaleHotkeys::FpsOverlay() == EKeys::F11);
	TestTrue(TEXT("Social on O"), FAethervaleHotkeys::Social() == EKeys::O);
	TestTrue(TEXT("Interact on F"), FAethervaleHotkeys::Interact() == EKeys::F);
	TestTrue(TEXT("Back on Escape"), FAethervaleHotkeys::Back() == EKeys::Escape);

	TSharedRef<SAethervaleZoneChatWidget> Hud = F.NewHud();
	FAethervaleSettingsSession& S = Hud->GetSettingsWidget()->GetSession();
	Hud->HandlePanelHotkey(EKeys::F10);
	TestTrue(TEXT("F10 opens only Settings"), Hud->IsSettingsPanelOpen() && !Hud->IsSocialPanelOpen() && !S.GetShowFps());
	Hud->HandlePanelHotkey(EKeys::F10);
	TestFalse(TEXT("F10 closes Settings"), Hud->IsSettingsPanelOpen());
	Hud->HandlePanelHotkey(EKeys::O);
	TestTrue(TEXT("O opens only Social"), Hud->IsSocialPanelOpen() && !Hud->IsSettingsPanelOpen() && !S.GetShowFps());
	Hud->HandlePanelHotkey(EKeys::O);
	Hud->HandlePanelHotkey(EKeys::F11);
	TestTrue(TEXT("F11 toggles only FPS"), S.GetShowFps() && !Hud->IsSettingsPanelOpen() && !Hud->IsSocialPanelOpen());
	TestFalse(TEXT("F is not a panel key"), Hud->HandlePanelHotkey(EKeys::F));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervale19BAudioMigrationTest, "Aethervale.Phase19B.AudioSettingsMigration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervale19BAudioMigrationTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::audio;
	AethervaleSettingsTest::FFixture F(TEXT("Phase19BMigration"));
	const FString Json = FPaths::Combine(F.Dir, TEXT("AethervaleAudioSettings.json"));

	// Missing JSON: defaults, nothing written.
	TestFalse(TEXT("Missing JSON is not migrated"), F.Audio->LoadOrMigrateSettings(F.Ini, Json));
	TestTrue(TEXT("Missing JSON keeps defaults"), F.Audio->GetSettings() == FAudioSettings{});
	TestFalse(TEXT("Missing JSON writes no ini"), FPaths::FileExists(F.Ini));

	// Corrupt JSON: defaults, nothing written.
	IFileManager::Get().MakeDirectory(*F.Dir, true);
	TestTrue(TEXT("Corrupt JSON written"), FFileHelper::SaveStringToFile(FString(TEXT("{ nope")), *Json));
	TestFalse(TEXT("Corrupt JSON is not migrated"), F.Audio->LoadOrMigrateSettings(F.Ini, Json));
	TestTrue(TEXT("Corrupt JSON keeps defaults"), F.Audio->GetSettings() == FAudioSettings{});
	TestFalse(TEXT("Corrupt JSON writes no ini"), FPaths::FileExists(F.Ini));

	// Valid JSON carries over.
	FAudioSettings Legacy;
	Legacy.master = 0.5;
	Legacy.music = 0.25;
	Legacy.sfx = 0.75;
	Legacy.ambient = 0.125;
	Legacy.muted = true;
	FFileHelper::SaveStringToFile(UAethervaleAudioSubsystem::SerializeSettingsJson(Legacy), *Json);
	TestTrue(TEXT("Legacy JSON migrated"), F.Audio->LoadOrMigrateSettings(F.Ini, Json));
	TestTrue(TEXT("Volumes and mute carried over"), F.Audio->GetSettings() == Legacy);
	TestTrue(TEXT("UI volume starts at the old SFX volume"), F.Audio->GetUiVolume() == Legacy.sfx);

	// Later launches read the ini and ignore the JSON.
	F.Audio->SetBusVolume(EAudioBus::Music, 0.625);
	F.Audio->SetMuted(false);
	FAudioSettings Stale = Legacy;
	Stale.master = 0.1;
	FFileHelper::SaveStringToFile(UAethervaleAudioSubsystem::SerializeSettingsJson(Stale), *Json);
	UAethervaleAudioSubsystem* Next = F.NewAudio();
	Next->SetPersistenceEnabled(false);
	TestFalse(TEXT("Migration runs only once"), Next->LoadOrMigrateSettings(F.Ini, Json));
	TestTrue(TEXT("Newer ini values win"), Next->GetSettings() == F.Audio->GetSettings());
	TestFalse(TEXT("Unmute kept"), Next->IsMuted());
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
