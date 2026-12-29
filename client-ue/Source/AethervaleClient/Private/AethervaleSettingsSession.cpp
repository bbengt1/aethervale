#include "AethervaleSettingsSession.h"

#include "AethervaleAudioSubsystem.h"
#include "AethervaleConfigStore.h"
#include "AethervaleGraphicsSettings.h"
#include "AethervalePlayerCharacter.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/GameUserSettings.h"
#include "GenericPlatform/GenericWindow.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/App.h"

namespace AethervaleSettingsImpl
{
	UGameUserSettings* EngineUserSettings()
	{
		return GEngine ? GEngine->GetGameUserSettings() : nullptr;
	}

	bool ValidResolution(FIntPoint R)
	{
		return R.X >= 640 && R.Y >= 480 && R.X <= 16384 && R.Y <= 16384;
	}

	EAethervaleWindowMode SanitizeMode(int32 Mode)
	{
		return (Mode >= 0 && Mode <= 2) ? static_cast<EAethervaleWindowMode>(Mode) : EAethervaleWindowMode::Windowed;
	}

	aethervale::audio::EAudioBus ToBus(EAethervaleSoundChannel Channel)
	{
		using aethervale::audio::EAudioBus;
		switch (Channel)
		{
		case EAethervaleSoundChannel::Music: return EAudioBus::Music;
		case EAethervaleSoundChannel::Ambient: return EAudioBus::Ambient;
		case EAethervaleSoundChannel::Effects: return EAudioBus::Sfx;
		default: return EAudioBus::Master;
		}
	}

	bool SameSound(const FAethervaleSoundSettings& A, const FAethervaleSoundSettings& B)
	{
		return A.Buses == B.Buses && A.UiVolume == B.UiVolume && A.bMuteInBackground == B.bMuteInBackground && A.NpcVoiceVolume == B.NpcVoiceVolume;
	}
}

float FAethervaleUserSettings::ClampUiScale(float Scale)
{
	return FMath::IsFinite(Scale) ? FMath::Clamp(Scale, MinUiScale, MaxUiScale) : 1.0f;
}

float FAethervaleUserSettings::LoadUiScale(const FString& IniPath)
{
	float Scale = 1.0f;
	FAethervaleConfigStore(IniPath).GetFloat(ConfigSection, TEXT("UiScale"), Scale);
	return ClampUiScale(Scale);
}

void FAethervaleUserSettings::SaveUiScale(float Scale, const FString& IniPath)
{
	FAethervaleConfigStore Store(IniPath);
	Store.SetFloat(ConfigSection, TEXT("UiScale"), ClampUiScale(Scale));
	Store.Flush();
}

float FAethervaleUserSettings::LoadMouseSensitivity(const FString& IniPath)
{
	float Scale = AAethervalePlayerCharacter::DefaultMouseSensitivityScale;
	FAethervaleConfigStore(IniPath).GetFloat(ConfigSection, TEXT("MouseSensitivityScale"), Scale);
	return AAethervalePlayerCharacter::ClampMouseSensitivityScale(Scale);
}

void FAethervaleUserSettings::SaveMouseSensitivity(float Scale, const FString& IniPath)
{
	FAethervaleConfigStore Store(IniPath);
	Store.SetFloat(ConfigSection, TEXT("MouseSensitivityScale"), AAethervalePlayerCharacter::ClampMouseSensitivityScale(Scale));
	Store.Flush();
}

bool FAethervaleUserSettings::LoadDisplayMode(FAethervaleDisplayMode& Out, const FString& IniPath)
{
	FAethervaleConfigStore Store(IniPath);
	FIntPoint R(0, 0);
	int32 Mode = 2;
	if (!Store.GetInt(ConfigSection, TEXT("DisplayWidth"), R.X) || !Store.GetInt(ConfigSection, TEXT("DisplayHeight"), R.Y)
		|| !AethervaleSettingsImpl::ValidResolution(R))
	{
		return false;
	}
	Store.GetInt(ConfigSection, TEXT("DisplayWindowMode"), Mode);
	Out.Resolution = R;
	Out.Mode = AethervaleSettingsImpl::SanitizeMode(Mode);
	return true;
}

void FAethervaleUserSettings::SaveDisplayMode(const FAethervaleDisplayMode& Mode, const FString& IniPath)
{
	FAethervaleConfigStore Store(IniPath);
	Store.SetInt(ConfigSection, TEXT("DisplayWidth"), Mode.Resolution.X);
	Store.SetInt(ConfigSection, TEXT("DisplayHeight"), Mode.Resolution.Y);
	Store.SetInt(ConfigSection, TEXT("DisplayWindowMode"), static_cast<int32>(Mode.Mode));
	Store.Flush();
}

bool FAethervaleUserSettings::CanChangeDisplayMode()
{
	// Play-in-editor viewports belong to the editor, so only standalone games switch modes.
	return !GIsEditor && FApp::CanEverRender() && AethervaleSettingsImpl::EngineUserSettings() != nullptr;
}

FAethervaleDisplayMode FAethervaleUserSettings::GetEngineDisplayMode()
{
	FAethervaleDisplayMode Out;
	if (UGameUserSettings* User = AethervaleSettingsImpl::EngineUserSettings())
	{
		Out.Resolution = User->GetScreenResolution();
		Out.Mode = AethervaleSettingsImpl::SanitizeMode(static_cast<int32>(User->GetFullscreenMode()));
	}
	return Out;
}

void FAethervaleUserSettings::ApplyEngineDisplayMode(const FAethervaleDisplayMode& Mode)
{
	UGameUserSettings* User = AethervaleSettingsImpl::EngineUserSettings();
	if (!User || !CanChangeDisplayMode())
	{
		return;
	}
	User->SetScreenResolution(Mode.Resolution);
	User->SetFullscreenMode(EWindowMode::ConvertIntToWindowMode(static_cast<int32>(Mode.Mode)));
	// Resolution only: ApplyNonResolutionSettings would overwrite the 19A frame cap and VSync.
	User->ApplyResolutionSettings(false);
	User->ConfirmVideoMode();
}

TArray<FIntPoint> FAethervaleUserSettings::GetEngineResolutions()
{
	TArray<FIntPoint> Found;
	TArray<FIntPoint> Out;
	const FIntPoint Current = GetEngineDisplayMode().Resolution;
	FIntPoint Desktop = Current;
	if (UGameUserSettings* User = AethervaleSettingsImpl::EngineUserSettings())
	{
		Desktop = User->GetDesktopResolution();
	}
	if (CanChangeDisplayMode())
	{
		UKismetSystemLibrary::GetSupportedFullscreenResolutions(Found);
	}
	const FIntPoint Common[] = {FIntPoint(1280, 720), FIntPoint(1280, 800), FIntPoint(1440, 900), FIntPoint(1600, 900),
		FIntPoint(1680, 1050), FIntPoint(1920, 1080), FIntPoint(1920, 1200), FIntPoint(2560, 1440), FIntPoint(2560, 1600)};
	for (const FIntPoint& R : Common)
	{
		if (R.X <= Desktop.X && R.Y <= Desktop.Y)
		{
			Found.Add(R);
		}
	}
	Found.Add(Desktop);
	for (const FIntPoint& R : Found)
	{
		if (AethervaleSettingsImpl::ValidResolution(R) && R.X >= 1024)
		{
			Out.AddUnique(R);
		}
	}
	Out.AddUnique(Current);
	Out.Sort([](const FIntPoint& A, const FIntPoint& B) { return A.X != B.X ? A.X < B.X : A.Y < B.Y; });
	return Out;
}

void FAethervaleUserSettings::ApplySavedDisplayMode()
{
	FAethervaleDisplayMode Saved;
	if (CanChangeDisplayMode() && LoadDisplayMode(Saved) && Saved != GetEngineDisplayMode())
	{
		ApplyEngineDisplayMode(Saved);
	}
}

FString FAethervaleUserSettings::WindowModeName(EAethervaleWindowMode Mode)
{
	switch (Mode)
	{
	case EAethervaleWindowMode::Fullscreen: return TEXT("Fullscreen");
	case EAethervaleWindowMode::Borderless: return TEXT("Borderless");
	default: return TEXT("Windowed");
	}
}

bool FAethervaleSettingsSession::SameGraphics(const aethervale::gfx::FGraphicsSettings& A, const aethervale::gfx::FGraphicsSettings& B)
{
	return A.preset == B.preset && A.base_level == B.base_level && A.shadow_level == B.shadow_level && A.gi_level == B.gi_level
		&& A.screen_percentage == B.screen_percentage && A.foliage_density == B.foliage_density
		&& A.view_distance_scale == B.view_distance_scale && A.frame_cap == B.frame_cap && A.vsync == B.vsync
		&& A.dynamic_resolution == B.dynamic_resolution && A.show_fps == B.show_fps && A.anti_aliasing == B.anti_aliasing
		&& A.motion_blur == B.motion_blur && A.sharpen == B.sharpen;
}

void FAethervaleSettingsSession::Attach(const FAethervaleSettingsHooks& InHooks)
{
	Hooks = InHooks;
	FirstLaunchLabel.Reset();
	if (Hooks.bPersist)
	{
		MouseSensitivity = FAethervaleUserSettings::LoadMouseSensitivity(Hooks.IniPath);
		UiScale = FAethervaleUserSettings::LoadUiScale(Hooks.IniPath);
		if (!Hooks.bUseEngineGraphics)
		{
			FAethervaleGraphics::Load(LocalGraphics, FAethervaleGraphics::DefaultConfigSection, Hooks.IniPath);
		}
		aethervale::gfx::EPreset First = aethervale::gfx::EPreset::Medium;
		if (FAethervaleGraphics::GetFirstLaunchPreset(First, Hooks.IniPath))
		{
			FirstLaunchLabel = FString(UTF8_TO_TCHAR(aethervale::gfx::PresetName(First)));
		}
	}
	if (Hooks.ReadDisplay)
	{
		ActiveDisplay = Hooks.ReadDisplay();
	}
	else if (Hooks.bPersist)
	{
		FAethervaleUserSettings::LoadDisplayMode(ActiveDisplay, Hooks.IniPath);
	}
	StagedDisplay = ActiveDisplay;
	Hooks.Resolutions.AddUnique(ActiveDisplay.Resolution);
	if (Hooks.OnUiScale)
	{
		Hooks.OnUiScale(UiScale);
	}
}

void FAethervaleSettingsSession::Begin()
{
	if (bOpen)
	{
		return;
	}
	bOpen = true;
	if (Hooks.ReadDisplay)
	{
		ActiveDisplay = Hooks.ReadDisplay();
		Hooks.Resolutions.AddUnique(ActiveDisplay.Resolution);
	}
	StagedDisplay = ActiveDisplay;
	SnapshotGraphics = GetGraphics();
	SnapshotSound = GetSound();
	SnapshotSensitivity = MouseSensitivity;
	SnapshotUiScale = UiScale;
	SnapshotDisplay = ActiveDisplay;
}

void FAethervaleSettingsSession::End()
{
	RevertDisplayChanges();
	bAwaitingReset = false;
	bOpen = false;
}

void FAethervaleSettingsSession::Tick(float DeltaSeconds)
{
	if (!bAwaitingConfirm || !(DeltaSeconds > 0.0f))
	{
		return;
	}
	ConfirmRemaining -= DeltaSeconds;
	if (ConfirmRemaining <= 0.0f)
	{
		RevertDisplayChanges();
	}
}

const aethervale::gfx::FGraphicsSettings& FAethervaleSettingsSession::GetGraphics() const
{
	return Hooks.bUseEngineGraphics ? FAethervaleGraphics::Get() : LocalGraphics;
}

FString FAethervaleSettingsSession::GetPresetLabel() const
{
	return FString(UTF8_TO_TCHAR(aethervale::gfx::PresetName(GetGraphics().preset)));
}

FString FAethervaleSettingsSession::GetFirstLaunchLabel() const
{
	return FirstLaunchLabel;
}

void FAethervaleSettingsSession::PushGraphics(const aethervale::gfx::FGraphicsSettings& InG)
{
	aethervale::gfx::FGraphicsSettings G = InG;
	aethervale::gfx::Sanitize(G);
	if (Hooks.bUseEngineGraphics)
	{
		const bool bLive = Hooks.bPersist && Hooks.IniPath.IsEmpty();
		FAethervaleGraphics::Apply(G, Hooks.World.Get(), bLive);
		if (Hooks.bPersist && !bLive)
		{
			FAethervaleGraphics::Save(G, FAethervaleGraphics::DefaultConfigSection, Hooks.IniPath);
		}
	}
	else
	{
		LocalGraphics = G;
		if (Hooks.bPersist)
		{
			FAethervaleGraphics::Save(G, FAethervaleGraphics::DefaultConfigSection, Hooks.IniPath);
		}
	}
	if (Hooks.OnShowFps)
	{
		Hooks.OnShowFps(G.show_fps);
	}
}

void FAethervaleSettingsSession::SelectPreset(aethervale::gfx::EPreset Preset)
{
	if (Preset == aethervale::gfx::EPreset::Custom)
	{
		return;
	}
	aethervale::gfx::FGraphicsSettings G = GetGraphics();
	aethervale::gfx::SelectPreset(G, Preset);
	PushGraphics(G);
}

void FAethervaleSettingsSession::EditGraphics(TFunctionRef<void(aethervale::gfx::FGraphicsSettings&)> Edit)
{
	const aethervale::gfx::FGraphicsSettings Before = GetGraphics();
	aethervale::gfx::FGraphicsSettings G = Before;
	Edit(G);
	G.preset = aethervale::gfx::EPreset::Custom;
	aethervale::gfx::Sanitize(G);
	aethervale::gfx::FGraphicsSettings Probe = G;
	Probe.preset = Before.preset;
	if (SameGraphics(Probe, Before))
	{
		return; // Re-selecting the current value is not a change.
	}
	PushGraphics(G);
}

void FAethervaleSettingsSession::SetShowFps(bool bShow)
{
	aethervale::gfx::FGraphicsSettings G = GetGraphics();
	G.show_fps = bShow;
	PushGraphics(G);
}

void FAethervaleSettingsSession::StageResolution(FIntPoint Resolution)
{
	if (Hooks.bDisplayAvailable && !bAwaitingConfirm && AethervaleSettingsImpl::ValidResolution(Resolution))
	{
		StagedDisplay.Resolution = Resolution;
	}
}

void FAethervaleSettingsSession::CycleResolution(int32 Direction)
{
	const int32 Num = Hooks.Resolutions.Num();
	if (Num == 0)
	{
		return;
	}
	const int32 Index = FMath::Max(0, Hooks.Resolutions.IndexOfByKey(StagedDisplay.Resolution));
	StageResolution(Hooks.Resolutions[(Index + (Direction < 0 ? Num - 1 : 1)) % Num]);
}

void FAethervaleSettingsSession::StageWindowMode(EAethervaleWindowMode Mode)
{
	if (Hooks.bDisplayAvailable && !bAwaitingConfirm)
	{
		StagedDisplay.Mode = Mode;
	}
}

void FAethervaleSettingsSession::SwitchDisplay(const FAethervaleDisplayMode& Mode)
{
	ActiveDisplay = Mode;
	StagedDisplay = Mode;
	if (Hooks.ApplyDisplay)
	{
		Hooks.ApplyDisplay(Mode);
	}
}

void FAethervaleSettingsSession::KeepDisplayChanges()
{
	if (!bAwaitingConfirm)
	{
		return;
	}
	bAwaitingConfirm = false;
	ConfirmRemaining = 0.0f;
	if (Hooks.bPersist)
	{
		FAethervaleUserSettings::SaveDisplayMode(ActiveDisplay, Hooks.IniPath);
	}
}

void FAethervaleSettingsSession::RevertDisplayChanges()
{
	if (bAwaitingConfirm)
	{
		bAwaitingConfirm = false;
		ConfirmRemaining = 0.0f;
		SwitchDisplay(PreConfirmDisplay);
	}
	StagedDisplay = ActiveDisplay;
}

FAethervaleSoundSettings FAethervaleSettingsSession::GetSound() const
{
	if (const UAethervaleAudioSubsystem* Audio = Hooks.Audio.Get())
	{
		FAethervaleSoundSettings S;
		S.Buses = Audio->GetSettings();
		S.UiVolume = Audio->GetUiVolume();
		S.bMuteInBackground = Audio->GetMuteInBackground();
		S.NpcVoiceVolume = Audio->GetNpcVoiceVolume();
		return S;
	}
	return LocalSound;
}

void FAethervaleSettingsSession::PushSound(const FAethervaleSoundSettings& S)
{
	if (UAethervaleAudioSubsystem* Audio = Hooks.Audio.Get())
	{
		Audio->SetAllSettings(S.Buses, S.UiVolume, S.bMuteInBackground);
		Audio->SetNpcVoiceVolume(S.NpcVoiceVolume);
	}
	else
	{
		LocalSound = S;
	}
}

float FAethervaleSettingsSession::GetVolume(EAethervaleSoundChannel Channel) const
{
	const FAethervaleSoundSettings S = GetSound();
	if (Channel == EAethervaleSoundChannel::NpcVoice)
	{
		return static_cast<float>(S.NpcVoiceVolume);
	}
	return static_cast<float>(Channel == EAethervaleSoundChannel::Ui ? S.UiVolume : S.Buses.GetBus(AethervaleSettingsImpl::ToBus(Channel)));
}

void FAethervaleSettingsSession::SetVolume(EAethervaleSoundChannel Channel, float Value01)
{
	const double V = FMath::IsFinite(Value01) ? FMath::Clamp(static_cast<double>(Value01), 0.0, 1.0) : 0.0;
	FAethervaleSoundSettings S = GetSound();
	if (Channel == EAethervaleSoundChannel::Ui)
	{
		S.UiVolume = V;
	}
	else if (Channel == EAethervaleSoundChannel::NpcVoice)
	{
		S.NpcVoiceVolume = V;
	}
	else
	{
		S.Buses.SetBus(AethervaleSettingsImpl::ToBus(Channel), V);
	}
	PushSound(S);
}

void FAethervaleSettingsSession::SetMuted(bool bMuted)
{
	FAethervaleSoundSettings S = GetSound();
	S.Buses.muted = bMuted;
	PushSound(S);
}

void FAethervaleSettingsSession::SetMuteInBackground(bool bMute)
{
	FAethervaleSoundSettings S = GetSound();
	S.bMuteInBackground = bMute;
	PushSound(S);
}

void FAethervaleSettingsSession::AdoptMouseSensitivity(float Scale)
{
	MouseSensitivity = AAethervalePlayerCharacter::ClampMouseSensitivityScale(Scale);
}

void FAethervaleSettingsSession::SetMouseSensitivity(float Scale)
{
	MouseSensitivity = AAethervalePlayerCharacter::ClampMouseSensitivityScale(Scale);
	if (Hooks.bPersist)
	{
		FAethervaleUserSettings::SaveMouseSensitivity(MouseSensitivity, Hooks.IniPath);
	}
	if (Hooks.OnMouseSensitivity)
	{
		Hooks.OnMouseSensitivity(MouseSensitivity);
	}
}

void FAethervaleSettingsSession::SetUiScale(float Scale)
{
	UiScale = FAethervaleUserSettings::ClampUiScale(Scale);
	if (Hooks.bPersist)
	{
		FAethervaleUserSettings::SaveUiScale(UiScale, Hooks.IniPath);
	}
	if (Hooks.OnUiScale)
	{
		Hooks.OnUiScale(UiScale);
	}
}

void FAethervaleSettingsSession::ConfirmLayoutReset()
{
	if (!bAwaitingReset)
	{
		return;
	}
	bAwaitingReset = false;
	if (Hooks.OnResetLayout)
	{
		Hooks.OnResetLayout();
	}
}

bool FAethervaleSettingsSession::Apply()
{
	if (bAwaitingConfirm)
	{
		return false;
	}
	if (Hooks.bPersist)
	{
		FAethervaleGraphics::Save(GetGraphics(), FAethervaleGraphics::DefaultConfigSection, Hooks.IniPath);
		FAethervaleUserSettings::SaveMouseSensitivity(MouseSensitivity, Hooks.IniPath);
		FAethervaleUserSettings::SaveUiScale(UiScale, Hooks.IniPath);
		if (UAethervaleAudioSubsystem* Audio = Hooks.Audio.Get())
		{
			Audio->SaveSettingsToConfig(Hooks.IniPath);
		}
	}
	if (HasStagedDisplayChange())
	{
		// Not persisted until the player keeps it, so a crash mid-switch cannot strand a bad mode.
		PreConfirmDisplay = ActiveDisplay;
		const FAethervaleDisplayMode Next = StagedDisplay;
		SwitchDisplay(Next);
		bAwaitingConfirm = true;
		ConfirmRemaining = DisplayConfirmSeconds;
		return false;
	}
	return true;
}

void FAethervaleSettingsSession::Revert()
{
	if (!bOpen)
	{
		return;
	}
	bAwaitingReset = false;
	RevertDisplayChanges();
	if (!SameGraphics(GetGraphics(), SnapshotGraphics))
	{
		PushGraphics(SnapshotGraphics);
	}
	if (!AethervaleSettingsImpl::SameSound(GetSound(), SnapshotSound))
	{
		PushSound(SnapshotSound);
	}
	if (MouseSensitivity != SnapshotSensitivity)
	{
		SetMouseSensitivity(SnapshotSensitivity);
	}
	if (UiScale != SnapshotUiScale)
	{
		SetUiScale(SnapshotUiScale);
	}
	if (ActiveDisplay != SnapshotDisplay)
	{
		SwitchDisplay(SnapshotDisplay);
		if (Hooks.bPersist)
		{
			FAethervaleUserSettings::SaveDisplayMode(ActiveDisplay, Hooks.IniPath);
		}
	}
}
