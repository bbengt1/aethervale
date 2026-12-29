#pragma once

#include "CoreMinimal.h"
#include "InputCoreTypes.h"
#include "AudioModel.h"
#include "GraphicsPresets.h"

class UAethervaleAudioSubsystem;
class UWorld;

/** Keys shared by the player controller and the Phase 19B keybind test. */
struct AETHERVALECLIENT_API FAethervaleHotkeys
{
	static FKey Settings() { return EKeys::F10; }
	static FKey FpsOverlay() { return EKeys::F11; }
	static FKey Social() { return EKeys::O; }
	static FKey Interact() { return EKeys::F; }
	static FKey Back() { return EKeys::Escape; }
};

/** Values match EWindowMode::Type. */
enum class EAethervaleWindowMode : int32 { Fullscreen = 0, Borderless = 1, Windowed = 2 };

struct FAethervaleDisplayMode
{
	FIntPoint Resolution = FIntPoint(1920, 1080);
	EAethervaleWindowMode Mode = EAethervaleWindowMode::Windowed;

	bool operator==(const FAethervaleDisplayMode& Other) const { return Resolution == Other.Resolution && Mode == Other.Mode; }
	bool operator!=(const FAethervaleDisplayMode& Other) const { return !(*this == Other); }
};

enum class EAethervaleSoundChannel : int32 { Master = 0, Music = 1, Ambient = 2, Effects = 3, Ui = 4, NpcVoice = 5 };

struct FAethervaleSoundSettings
{
	aethervale::audio::FAudioSettings Buses;
	double UiVolume = 0.85;
	bool bMuteInBackground = true;
	/** Side quest 21C: NPC Voice slider (Lyra). */
	double NpcVoiceVolume = 1.0;
};

/** Persistence and engine access for the settings that Phase 19A does not own. */
struct AETHERVALECLIENT_API FAethervaleUserSettings
{
	/** Same section and key the pre-19B mouse sensitivity used, so saved values carry over. */
	static constexpr const TCHAR* ConfigSection = TEXT("/Script/AethervaleClient.AethervaleUserSettings");
	static constexpr float MinUiScale = 0.75f;
	static constexpr float MaxUiScale = 1.5f;

	static float ClampUiScale(float Scale);
	static float LoadUiScale(const FString& IniPath = FString());
	static void SaveUiScale(float Scale, const FString& IniPath = FString());
	static float LoadMouseSensitivity(const FString& IniPath = FString());
	static void SaveMouseSensitivity(float Scale, const FString& IniPath = FString());

	static bool LoadDisplayMode(FAethervaleDisplayMode& Out, const FString& IniPath = FString());
	static void SaveDisplayMode(const FAethervaleDisplayMode& Mode, const FString& IniPath = FString());

	static bool CanChangeDisplayMode();
	static FAethervaleDisplayMode GetEngineDisplayMode();
	static void ApplyEngineDisplayMode(const FAethervaleDisplayMode& Mode);
	static TArray<FIntPoint> GetEngineResolutions();
	/** Re-applies a display mode the player confirmed in an earlier session. */
	static void ApplySavedDisplayMode();
	static FString WindowModeName(EAethervaleWindowMode Mode);
};

/** Wiring from a settings session to the running game. Defaults give an inert, in-memory session. */
struct FAethervaleSettingsHooks
{
	bool bUseEngineGraphics = false;
	bool bPersist = false;
	FString IniPath;
	TWeakObjectPtr<UWorld> World;
	TWeakObjectPtr<UAethervaleAudioSubsystem> Audio;

	bool bDisplayAvailable = false;
	TArray<FIntPoint> Resolutions;
	TFunction<FAethervaleDisplayMode()> ReadDisplay;
	TFunction<void(const FAethervaleDisplayMode&)> ApplyDisplay;

	TFunction<void(float)> OnMouseSensitivity;
	TFunction<void(float)> OnUiScale;
	TFunction<void(bool)> OnShowFps;
	TFunction<void()> OnResetLayout;
	TFunction<void()> OnUiClick;
};

/**
 * State behind the tabbed Settings window (ADR-0020 section 5).
 * Quality, sound and interface changes apply live. Resolution and window mode are
 * staged until Apply, then must be kept within 15 seconds. Revert restores the
 * snapshot taken when the window opened.
 */
class AETHERVALECLIENT_API FAethervaleSettingsSession
{
public:
	static constexpr float DisplayConfirmSeconds = 15.0f;

	void Attach(const FAethervaleSettingsHooks& InHooks);
	void Begin();
	/** Ends the session: keeps live changes, drops staged or unconfirmed display changes. */
	void End();
	bool IsOpen() const { return bOpen; }
	void Tick(float DeltaSeconds);

	// Graphics
	const aethervale::gfx::FGraphicsSettings& GetGraphics() const;
	FString GetPresetLabel() const;
	FString GetFirstLaunchLabel() const;
	void SelectPreset(aethervale::gfx::EPreset Preset);
	/** Changes one individual graphics setting and switches the preset to Custom. */
	void EditGraphics(TFunctionRef<void(aethervale::gfx::FGraphicsSettings&)> Edit);
	void SetShowFps(bool bShow);
	bool GetShowFps() const { return GetGraphics().show_fps; }

	// Display
	bool IsDisplayAvailable() const { return Hooks.bDisplayAvailable; }
	const FAethervaleDisplayMode& GetStagedDisplay() const { return StagedDisplay; }
	bool HasStagedDisplayChange() const { return StagedDisplay != ActiveDisplay; }
	void StageResolution(FIntPoint Resolution);
	void CycleResolution(int32 Direction);
	void StageWindowMode(EAethervaleWindowMode Mode);
	bool IsAwaitingDisplayConfirm() const { return bAwaitingConfirm; }
	float GetDisplayConfirmRemaining() const { return ConfirmRemaining; }
	void KeepDisplayChanges();
	void RevertDisplayChanges();

	// Sound
	FAethervaleSoundSettings GetSound() const;
	float GetVolume(EAethervaleSoundChannel Channel) const;
	void SetVolume(EAethervaleSoundChannel Channel, float Value01);
	bool IsMuted() const { return GetSound().Buses.muted; }
	void SetMuted(bool bMuted);
	bool GetMuteInBackground() const { return GetSound().bMuteInBackground; }
	void SetMuteInBackground(bool bMute);

	// Interface
	float GetMouseSensitivity() const { return MouseSensitivity; }
	void SetMouseSensitivity(float Scale);
	/** Adopts a value set elsewhere without persisting or notifying. */
	void AdoptMouseSensitivity(float Scale);
	float GetUiScale() const { return UiScale; }
	void SetUiScale(float Scale);
	void RequestLayoutReset() { bAwaitingReset = true; }
	bool IsAwaitingLayoutReset() const { return bAwaitingReset; }
	void ConfirmLayoutReset();
	void CancelLayoutReset() { bAwaitingReset = false; }

	/** Persists everything and starts any staged display change. Returns true when nothing awaits confirmation. */
	bool Apply();
	void Revert();
	void PlayClick() { if (Hooks.OnUiClick) { Hooks.OnUiClick(); } }

	static bool SameGraphics(const aethervale::gfx::FGraphicsSettings& A, const aethervale::gfx::FGraphicsSettings& B);

private:
	void PushGraphics(const aethervale::gfx::FGraphicsSettings& G);
	void PushSound(const FAethervaleSoundSettings& S);
	void SwitchDisplay(const FAethervaleDisplayMode& Mode);

	FAethervaleSettingsHooks Hooks;
	bool bOpen = false;

	aethervale::gfx::FGraphicsSettings LocalGraphics;
	FAethervaleSoundSettings LocalSound;
	float MouseSensitivity = 1.0f;
	float UiScale = 1.0f;
	FAethervaleDisplayMode ActiveDisplay;
	FAethervaleDisplayMode StagedDisplay;
	FString FirstLaunchLabel;

	aethervale::gfx::FGraphicsSettings SnapshotGraphics;
	FAethervaleSoundSettings SnapshotSound;
	float SnapshotSensitivity = 1.0f;
	float SnapshotUiScale = 1.0f;
	FAethervaleDisplayMode SnapshotDisplay;

	FAethervaleDisplayMode PreConfirmDisplay;
	bool bAwaitingConfirm = false;
	float ConfirmRemaining = 0.0f;
	bool bAwaitingReset = false;
};
