#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "AudioModel.h"
#include "AethervaleAudioSubsystem.generated.h"

class UAudioComponent;
class USoundBase;
class USoundWaveProcedural;

/** Decoded 16-bit PCM WAV clip held in memory (runtime-loaded from Content/Audio). */
struct FAethervalePcmClip
{
	TArray<uint8> Pcm;
	int32 SampleRate = 44100;
	int32 NumChannels = 1;
	float DurationSeconds = 0.0f;
	bool bLoaded = false;
};

/** One looping voice of a music/ambient layer (two per layer for crossfades). */
USTRUCT()
struct FAethervaleAudioVoice
{
	GENERATED_BODY()

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> Component = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> Procedural = nullptr;

	FString TrackId;
	TSharedPtr<FAethervalePcmClip> Clip;
	float FadeGain = 0.0f;
};

/** Paired one-shot SFX component + procedural wave so GC cleanup stays 1:1. */
USTRUCT()
struct FAethervaleSfxVoice
{
	GENERATED_BODY()

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> Component = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> Wave = nullptr;
};

/**
 * Milestone 14 Phase 14C (ADR-0015 §2.4): audio, music & SFX.
 *
 * - Master / Music / SFX / Ambient buses + mute, persisted to
 *   FPaths::ProjectSavedDir() / "Config" / "AethervaleAudioSettings.json".
 * - Zone- and time-of-day-aware music & ambience with 1.75 s equal-power crossfades.
 * - Gameplay SFX (footsteps, combat, level-up, loot, quests, vendor, portal, UI).
 * - Loads 16-bit PCM WAVs from Content/Audio at runtime (assets-audio-v1 pack),
 *   footstep recordings from the committed Content/Footsteps directory, or
 *   imported /Game/Audio/Aethervale/<name> USoundWave assets.
 * - Strictly null-safe: with no audio device (-nosound / headless CI) or no downloaded
 *   pack, every routing, volume, crossfade and persistence operation still runs and
 *   playback becomes a no-op.
 */
UCLASS()
class AETHERVALECLIENT_API UAethervaleAudioSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	/** Looks up the subsystem from any world context object; nullptr-safe. */
	static UAethervaleAudioSubsystem* Get(const UObject* WorldContextObject);

	// --- Settings ---
	const aethervale::audio::FAudioSettings& GetSettings() const { return Settings; }
	void SetBusVolume(aethervale::audio::EAudioBus Bus, double Value01);
	void SetBusVolumePercent(aethervale::audio::EAudioBus Bus, double Percent);
	double GetBusVolume(aethervale::audio::EAudioBus Bus) const { return Settings.GetBus(Bus); }
	void SetMuted(bool bMuted);
	bool ToggleMute();
	bool IsMuted() const { return Settings.muted; }
	float GetEffectiveGain(aethervale::audio::EAudioBus Bus) const;

	// --- Phase 19B (ADR-0020): UI bus, background mute, GameUserSettings.ini persistence ---
	static constexpr const TCHAR* ConfigSection = TEXT("/Script/AethervaleClient.AethervaleAudioSettings");
	static constexpr double DefaultUiVolume = 0.85;
	void SetUiVolume(double Value01);
	double GetUiVolume() const { return UiVolume; }
	float GetUiEffectiveGain() const;

	// --- Side quest 21C (ADR-0021): "NPC Voice" bus for Lyra's spoken replies ---
	static constexpr double DefaultNpcVoiceVolume = 1.0;
	void SetNpcVoiceVolume(double Value01);
	double GetNpcVoiceVolume() const { return NpcVoiceVolume; }
	/** Master x NPC Voice, 0 when muted. */
	float GetNpcVoiceEffectiveGain() const;
	/** Interface sounds routed to the UI bus instead of Effects. */
	static bool IsUiSound(aethervale::audio::EAudioSfx Sfx);
	float GetSfxGain(aethervale::audio::EAudioSfx Sfx) const;
	void SetMuteInBackground(bool bMute);
	bool GetMuteInBackground() const { return bMuteInBackground; }
	/** Replaces every sound setting at once and persists once. */
	void SetAllSettings(const aethervale::audio::FAudioSettings& InSettings, double InUiVolume, bool bInMuteInBackground);
	/** An empty IniPath means GameUserSettings.ini. Returns false (settings untouched) when nothing is saved. */
	bool LoadSettingsFromConfig(const FString& IniPath = FString());
	void SaveSettingsToConfig(const FString& IniPath = FString()) const;
	/**
	 * Startup load: prefers the ini, otherwise imports the pre-19B JSON once.
	 * Returns true only when that import happened.
	 */
	bool LoadOrMigrateSettings(const FString& IniPath, const FString& LegacyJsonPath);
	void SetConfigPathOverride(const FString& IniPath) { ConfigPathOverride = IniPath; }

	/** Handles /mute and /volume locally. Returns true if the text was an audio command; OutReply gets the system message. */
	bool HandleChatCommand(const FString& Text, FString& OutReply);

	static FString GetSettingsFilePath();
	bool LoadSettingsFromFile(const FString& Path);
	bool SaveSettingsToFile(const FString& Path) const;
	/** Parse/serialize helpers exposed for automation tests. */
	static bool ParseSettingsJson(const FString& Json, aethervale::audio::FAudioSettings& Out);
	static FString SerializeSettingsJson(const aethervale::audio::FAudioSettings& In);

	// --- World state ---
	void SetZone(int32 ZoneId);
	void SetTimeOfDayHours(float Hours);
	int32 GetZone() const { return CurrentZoneId; }
	float GetTimeOfDayHours() const { return CurrentTimeOfDayHours; }
	const FString& GetMusicTrack() const { return Voice(0).TrackId; }
	const FString& GetAmbientTrack() const { return Voice(2).TrackId; }
	const FString& GetOutgoingMusicTrack() const { return Voice(1).TrackId; }
	bool IsMusicCrossfading() const { return MusicFade.IsCrossfading(); }
	bool IsAmbientCrossfading() const { return AmbientFade.IsCrossfading(); }
	const aethervale::audio::FCrossfadeState& GetMusicFade() const { return MusicFade; }
	const aethervale::audio::FCrossfadeState& GetAmbientFade() const { return AmbientFade; }

	/** Stops music/ambience (e.g. on logout back to character select). */
	void StopWorldAudio();

	// --- SFX ---
	void PlaySfx(aethervale::audio::EAudioSfx Sfx, float VolumeScale = 1.0f);
	void PlayCombatEvent(const FString& Kind, const FString& AbilityId, bool bSourceIsLocal, bool bTargetIsLocal);
	void PlayUiClick() { PlaySfx(aethervale::audio::EAudioSfx::UiClick, 0.6f); }

	/** Advances crossfades, refills looping procedural buffers, drives footstep cadence. Call from PlayerTick. */
	void TickAudio(float DeltaSeconds, float LocalHorizontalSpeedCmPerSec, bool bInWorld);

	// --- Diagnostics / tests ---
	bool IsPlaybackAvailable() const { return bPlaybackAvailable; }
	int32 GetLoadedClipCount() const { return ClipCache.Num(); }
	int32 GetSfxPlayRequestCount() const { return SfxPlayRequests; }
	int32 GetSfxPlayedAudiblyCount() const { return SfxPlayedAudibly; }
	aethervale::audio::EAudioSfx GetLastRequestedSfx() const { return LastRequestedSfx; }
	/** When true, settings changes are not written to disk (automation tests). */
	void SetPersistenceEnabled(bool bEnabled) { bPersistenceEnabled = bEnabled; }
	/** Overrides the directory scanned for WAV files (tests). */
	void SetAudioDirectoryOverride(const FString& Dir);
	static bool DecodeWavPcm16(const TArray<uint8>& Bytes, FAethervalePcmClip& OutClip);
	static TArray<FString> GetAudioSearchDirectories();
	/** Configures a looping music/ambient procedural wave (PlayWhenSilent, indefinite duration, double-buffered). */
	static void ConfigureLoopingProceduralWave(USoundWaveProcedural* Proc, const FAethervalePcmClip& Clip);
	static constexpr int32 MaxConcurrentSfxVoices = 16;

private:
	// GC-tracked voices: [0] music current, [1] music outgoing, [2] ambient current, [3] ambient outgoing.
	UPROPERTY(Transient)
	TArray<FAethervaleAudioVoice> Voices;


	void RefreshTargets(bool bImmediate);
	void UpdateLayer(int32 CurrentIndex, aethervale::audio::FCrossfadeState& Fade, aethervale::audio::EAudioBus Bus);
	FAethervaleAudioVoice& Voice(int32 Index);
	const FAethervaleAudioVoice& Voice(int32 Index) const;
	void StartVoice(FAethervaleAudioVoice& Voice, const FString& TrackId);
	void StopVoice(FAethervaleAudioVoice& Voice);
	void ApplyVoiceVolume(FAethervaleAudioVoice& Voice, aethervale::audio::EAudioBus Bus);
	void RefillLoopingVoice(FAethervaleAudioVoice& Voice, aethervale::audio::EAudioBus Bus);
	void PruneFinishedSfx();
	void ApplyAllVolumes();

	TSharedPtr<FAethervalePcmClip> FindClip(const FString& TrackId);
	USoundBase* FindImportedSound(const FString& TrackId);
	bool HasAudioDevice() const;
	void PersistIfEnabled();
	void ApplyBackgroundMute();

	double UiVolume = DefaultUiVolume;
	double NpcVoiceVolume = DefaultNpcVoiceVolume;
	bool bMuteInBackground = true;
	bool bOwnsUnfocusedVolume = false;
	float PreviousUnfocusedVolume = 0.0f;
	FString ConfigPathOverride;

	aethervale::audio::FAudioSettings Settings;
	aethervale::audio::FCrossfadeState MusicFade;
	aethervale::audio::FCrossfadeState AmbientFade;
	aethervale::audio::FFootstepCadence Footsteps;
	aethervale::audio::FFootstepVariantPicker FootstepVariants;


	UPROPERTY(Transient)
	TArray<FAethervaleSfxVoice> ActiveSfxVoices;

	TMap<FString, TSharedPtr<FAethervalePcmClip>> ClipCache;
	TSet<FString> MissingClips;

	UPROPERTY(Transient)
	TMap<FString, TObjectPtr<USoundBase>> ImportedSounds;

	FString AudioDirectoryOverride;
	int32 CurrentZoneId = 1;
	float CurrentTimeOfDayHours = 18.5f;
	bool bWorldAudioActive = false;
	bool bPlaybackAvailable = false;
	bool bPersistenceEnabled = true;
	int32 SfxPlayRequests = 0;
	int32 SfxPlayedAudibly = 0;
	aethervale::audio::EAudioSfx LastRequestedSfx = aethervale::audio::EAudioSfx::None;
	double LastFootstepTime = -1.0;
};
