#include "AethervaleAudioSubsystem.h"
#include "AethervaleKingsmarket.h"

#include "AethervaleConfigStore.h"
#include "Components/AudioComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundWave.h"
#include "Sound/SoundWaveProcedural.h"

DEFINE_LOG_CATEGORY_STATIC(LogAethervaleAudio, Log, All);

namespace
{
	constexpr const TCHAR* kImportedAudioRoot = TEXT("/Game/Audio/Aethervale");

	uint16 ReadU16(const uint8* P) { return static_cast<uint16>(P[0] | (P[1] << 8)); }
	uint32 ReadU32(const uint8* P)
	{
		return static_cast<uint32>(P[0]) | (static_cast<uint32>(P[1]) << 8) | (static_cast<uint32>(P[2]) << 16) | (static_cast<uint32>(P[3]) << 24);
	}
}

UAethervaleAudioSubsystem* UAethervaleAudioSubsystem::Get(const UObject* WorldContextObject)
{
	if (!WorldContextObject || !GEngine)
	{
		return nullptr;
	}
	const UWorld* World = GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull);
	UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
	return GI ? GI->GetSubsystem<UAethervaleAudioSubsystem>() : nullptr;
}

void UAethervaleAudioSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	const FGuid FootstepSeed = FGuid::NewGuid();
	FootstepVariants.SetSeed(FootstepSeed.A ^ FootstepSeed.B ^ FootstepSeed.C ^ FootstepSeed.D);
	Voices.SetNum(4);
	LoadOrMigrateSettings(FString(), GetSettingsFilePath());
	PreviousUnfocusedVolume = FApp::GetUnfocusedVolumeMultiplier();
	bOwnsUnfocusedVolume = true;
	ApplyBackgroundMute();
	bPlaybackAvailable = HasAudioDevice();
	UE_LOG(LogAethervaleAudio, Log, TEXT("Aethervale audio subsystem initialized (playback %s)."),
		bPlaybackAvailable ? TEXT("available") : TEXT("unavailable - null-safe no-op"));
}

void UAethervaleAudioSubsystem::Deinitialize()
{
	for (int32 i = 0; i < Voices.Num(); ++i)
	{
		StopVoice(Voices[i]);
	}
	for (FAethervaleSfxVoice& SfxVoice : ActiveSfxVoices)
	{
		if (IsValid(SfxVoice.Component))
		{
			SfxVoice.Component->Stop();
		}
	}
	ActiveSfxVoices.Reset();
	if (bOwnsUnfocusedVolume)
	{
		FApp::SetUnfocusedVolumeMultiplier(PreviousUnfocusedVolume);
		bOwnsUnfocusedVolume = false;
	}
	Super::Deinitialize();
}

// --- Settings -----------------------------------------------------------------

FString UAethervaleAudioSubsystem::GetSettingsFilePath()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Config"), TEXT("AethervaleAudioSettings.json"));
}

bool UAethervaleAudioSubsystem::ParseSettingsJson(const FString& Json, aethervale::audio::FAudioSettings& Out)
{
	const FTCHARToUTF8 Utf8(*Json);
	return aethervale::audio::ParseAudioSettings(std::string_view(Utf8.Get(), Utf8.Length()), Out);
}

FString UAethervaleAudioSubsystem::SerializeSettingsJson(const aethervale::audio::FAudioSettings& In)
{
	const std::string Json = aethervale::audio::SerializeAudioSettings(In);
	return FString(UTF8_TO_TCHAR(Json.c_str()));
}

bool UAethervaleAudioSubsystem::LoadSettingsFromFile(const FString& Path)
{
	FString Json;
	if (!FPaths::FileExists(Path) || !FFileHelper::LoadFileToString(Json, *Path))
	{
		Settings = aethervale::audio::FAudioSettings{};
		return false;
	}
	aethervale::audio::FAudioSettings Loaded;
	if (!ParseSettingsJson(Json, Loaded))
	{
		UE_LOG(LogAethervaleAudio, Warning, TEXT("Ignoring malformed audio settings file %s; using defaults."), *Path);
		Settings = aethervale::audio::FAudioSettings{};
		return false;
	}
	Settings = Loaded;
	ApplyAllVolumes();
	return true;
}

bool UAethervaleAudioSubsystem::SaveSettingsToFile(const FString& Path) const
{
	const FString Dir = FPaths::GetPath(Path);
	if (!Dir.IsEmpty())
	{
		IFileManager::Get().MakeDirectory(*Dir, true);
	}
	return FFileHelper::SaveStringToFile(SerializeSettingsJson(Settings), *Path);
}

void UAethervaleAudioSubsystem::PersistIfEnabled()
{
	if (bPersistenceEnabled)
	{
		SaveSettingsToConfig(ConfigPathOverride);
	}
}

void UAethervaleAudioSubsystem::ApplyBackgroundMute()
{
	// The engine silences unfocused apps through this multiplier (default 0), so the toggle drives it.
	if (bOwnsUnfocusedVolume)
	{
		FApp::SetUnfocusedVolumeMultiplier(bMuteInBackground ? 0.0f : 1.0f);
	}
}

void UAethervaleAudioSubsystem::SetUiVolume(double Value01)
{
	UiVolume = FMath::IsFinite(Value01) ? FMath::Clamp(Value01, 0.0, 1.0) : DefaultUiVolume;
	PersistIfEnabled();
}

float UAethervaleAudioSubsystem::GetUiEffectiveGain() const
{
	return GetEffectiveGain(aethervale::audio::EAudioBus::Master) * static_cast<float>(UiVolume);
}

bool UAethervaleAudioSubsystem::IsUiSound(aethervale::audio::EAudioSfx Sfx)
{
	using aethervale::audio::EAudioSfx;
	return Sfx == EAudioSfx::UiClick || Sfx == EAudioSfx::QuestAccept || Sfx == EAudioSfx::VendorBuy || Sfx == EAudioSfx::VendorSell;
}

float UAethervaleAudioSubsystem::GetSfxGain(aethervale::audio::EAudioSfx Sfx) const
{
	return IsUiSound(Sfx) ? GetUiEffectiveGain() : GetEffectiveGain(aethervale::audio::EAudioBus::Sfx);
}

void UAethervaleAudioSubsystem::SetMuteInBackground(bool bMute)
{
	bMuteInBackground = bMute;
	ApplyBackgroundMute();
	PersistIfEnabled();
}

void UAethervaleAudioSubsystem::SetNpcVoiceVolume(double Value01)
{
	NpcVoiceVolume = FMath::IsFinite(Value01) ? FMath::Clamp(Value01, 0.0, 1.0) : DefaultNpcVoiceVolume;
	PersistIfEnabled();
}

float UAethervaleAudioSubsystem::GetNpcVoiceEffectiveGain() const
{
	return GetEffectiveGain(aethervale::audio::EAudioBus::Master) * static_cast<float>(NpcVoiceVolume);
}

void UAethervaleAudioSubsystem::SetAllSettings(const aethervale::audio::FAudioSettings& InSettings, double InUiVolume, bool bInMuteInBackground)
{
	Settings = InSettings;
	Settings.Sanitize();
	UiVolume = FMath::IsFinite(InUiVolume) ? FMath::Clamp(InUiVolume, 0.0, 1.0) : DefaultUiVolume;
	bMuteInBackground = bInMuteInBackground;
	ApplyBackgroundMute();
	ApplyAllVolumes();
	PersistIfEnabled();
}

bool UAethervaleAudioSubsystem::LoadOrMigrateSettings(const FString& IniPath, const FString& LegacyJsonPath)
{
	// Phase 19B: GameUserSettings.ini is authoritative; a pre-19B JSON file is migrated once.
	if (LoadSettingsFromConfig(IniPath) || !LoadSettingsFromFile(LegacyJsonPath))
	{
		return false;
	}
	UiVolume = Settings.sfx;
	SaveSettingsToConfig(IniPath);
	return true;
}

bool UAethervaleAudioSubsystem::LoadSettingsFromConfig(const FString& IniPath)
{
	FAethervaleConfigStore Store(IniPath);
	int32 Version = 0;
	if (!Store.GetInt(ConfigSection, TEXT("Version"), Version) || Version < 1)
	{
		return false;
	}
	aethervale::audio::FAudioSettings Loaded;
	Store.GetDouble(ConfigSection, TEXT("MasterVolume"), Loaded.master);
	Store.GetDouble(ConfigSection, TEXT("MusicVolume"), Loaded.music);
	Store.GetDouble(ConfigSection, TEXT("EffectsVolume"), Loaded.sfx);
	Store.GetDouble(ConfigSection, TEXT("AmbientVolume"), Loaded.ambient);
	Store.GetBool(ConfigSection, TEXT("Muted"), Loaded.muted);
	Loaded.Sanitize();
	Settings = Loaded;
	double LoadedUi = DefaultUiVolume;
	Store.GetDouble(ConfigSection, TEXT("UiVolume"), LoadedUi);
	UiVolume = FMath::IsFinite(LoadedUi) ? FMath::Clamp(LoadedUi, 0.0, 1.0) : DefaultUiVolume;
	double LoadedNpcVoice = DefaultNpcVoiceVolume;
	NpcVoiceVolume = Store.GetDouble(ConfigSection, TEXT("NpcVoiceVolume"), LoadedNpcVoice) && FMath::IsFinite(LoadedNpcVoice)
		? FMath::Clamp(LoadedNpcVoice, 0.0, 1.0) : DefaultNpcVoiceVolume;
	bMuteInBackground = true;
	Store.GetBool(ConfigSection, TEXT("MuteInBackground"), bMuteInBackground);
	ApplyBackgroundMute();
	ApplyAllVolumes();
	return true;
}

void UAethervaleAudioSubsystem::SaveSettingsToConfig(const FString& IniPath) const
{
	FAethervaleConfigStore Store(IniPath);
	Store.SetInt(ConfigSection, TEXT("Version"), 1);
	Store.SetDouble(ConfigSection, TEXT("MasterVolume"), Settings.master);
	Store.SetDouble(ConfigSection, TEXT("MusicVolume"), Settings.music);
	Store.SetDouble(ConfigSection, TEXT("EffectsVolume"), Settings.sfx);
	Store.SetDouble(ConfigSection, TEXT("AmbientVolume"), Settings.ambient);
	Store.SetDouble(ConfigSection, TEXT("UiVolume"), UiVolume);
	Store.SetDouble(ConfigSection, TEXT("NpcVoiceVolume"), NpcVoiceVolume);
	Store.SetBool(ConfigSection, TEXT("Muted"), Settings.muted);
	Store.SetBool(ConfigSection, TEXT("MuteInBackground"), bMuteInBackground);
	Store.Flush();
}

void UAethervaleAudioSubsystem::SetBusVolume(aethervale::audio::EAudioBus Bus, double Value01)
{
	Settings.SetBus(Bus, Value01);
	ApplyAllVolumes();
	PersistIfEnabled();
}

void UAethervaleAudioSubsystem::SetBusVolumePercent(aethervale::audio::EAudioBus Bus, double Percent)
{
	SetBusVolume(Bus, FMath::Clamp(Percent, 0.0, 100.0) / 100.0);
}

void UAethervaleAudioSubsystem::SetMuted(bool bMuted)
{
	Settings.muted = bMuted;
	ApplyAllVolumes();
	PersistIfEnabled();
}

bool UAethervaleAudioSubsystem::ToggleMute()
{
	SetMuted(!Settings.muted);
	return Settings.muted;
}

float UAethervaleAudioSubsystem::GetEffectiveGain(aethervale::audio::EAudioBus Bus) const
{
	return static_cast<float>(aethervale::audio::EffectiveBusGain(Settings, Bus));
}

bool UAethervaleAudioSubsystem::HandleChatCommand(const FString& Text, FString& OutReply)
{
	// "/volume ui <0-100>" reuses the core parser's validation by parsing it as the SFX bus.
	TArray<FString> Words;
	Text.ParseIntoArrayWS(Words);
	if (Words.Num() == 3 && Words[1].Equals(TEXT("ui"), ESearchCase::IgnoreCase)
		&& (Words[0].Equals(TEXT("/volume"), ESearchCase::IgnoreCase) || Words[0].Equals(TEXT("/vol"), ESearchCase::IgnoreCase)))
	{
		const FString Rewritten = FString(TEXT("/volume sfx ")) + Words[2];
		const FTCHARToUTF8 RewrittenUtf8(*Rewritten);
		const aethervale::audio::FAudioCommand UiCmd = aethervale::audio::ParseAudioCommand(std::string_view(RewrittenUtf8.Get(), RewrittenUtf8.Length()));
		if (UiCmd.kind == aethervale::audio::EAudioCommandKind::SetVolume)
		{
			SetUiVolume(UiCmd.value01);
			OutReply = FString::Printf(TEXT("UI volume set to %d%%.%s"), FMath::RoundToInt(static_cast<float>(UiVolume * 100.0)),
				Settings.muted ? TEXT(" (Sound is muted; type /mute to unmute.)") : TEXT(""));
			return true;
		}
	}
	const FTCHARToUTF8 Utf8(*Text);
	const aethervale::audio::FAudioCommand Cmd = aethervale::audio::ParseAudioCommand(std::string_view(Utf8.Get(), Utf8.Length()));
	if (Cmd.kind == aethervale::audio::EAudioCommandKind::NotAudioCommand)
	{
		return false;
	}
	const bool bChanges = Cmd.kind == aethervale::audio::EAudioCommandKind::ToggleMute
		|| Cmd.kind == aethervale::audio::EAudioCommandKind::SetMute
		|| Cmd.kind == aethervale::audio::EAudioCommandKind::SetVolume;
	const std::string Reply = aethervale::audio::ApplyAudioCommand(Cmd, Settings);
	if (bChanges)
	{
		ApplyAllVolumes();
		PersistIfEnabled();
	}
	OutReply = FString(UTF8_TO_TCHAR(Reply.c_str()));
	OutReply = OutReply.Replace(TEXT("sfx|ambient]"), TEXT("sfx|ambient|ui]"));
	if (Cmd.kind == aethervale::audio::EAudioCommandKind::ShowStatus)
	{
		OutReply = FString::Printf(TEXT("UI %d%% | "), FMath::RoundToInt(static_cast<float>(UiVolume * 100.0))) + OutReply;
	}
	return true;
}

// --- Asset loading --------------------------------------------------------------

TArray<FString> UAethervaleAudioSubsystem::GetAudioSearchDirectories()
{
	TArray<FString> Dirs;
	Dirs.Add(FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Audio")));
	Dirs.Add(FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Audio"), TEXT("Aethervale")));
	return Dirs;
}

void UAethervaleAudioSubsystem::SetAudioDirectoryOverride(const FString& Dir)
{
	AudioDirectoryOverride = Dir;
	ClipCache.Reset();
	MissingClips.Reset();
}

bool UAethervaleAudioSubsystem::DecodeWavPcm16(const TArray<uint8>& Bytes, FAethervalePcmClip& OutClip)
{
	OutClip = FAethervalePcmClip{};
	if (Bytes.Num() < 44)
	{
		return false;
	}
	const uint8* D = Bytes.GetData();
	if (FMemory::Memcmp(D, "RIFF", 4) != 0 || FMemory::Memcmp(D + 8, "WAVE", 4) != 0)
	{
		return false;
	}
	int64 Offset = 12;
	bool bHaveFmt = false;
	uint16 Format = 0;
	uint16 Channels = 0;
	uint32 SampleRate = 0;
	uint16 BitsPerSample = 0;
	while (Offset + 8 <= Bytes.Num())
	{
		const uint8* Chunk = D + Offset;
		const uint32 ChunkSize = ReadU32(Chunk + 4);
		const int64 Body = Offset + 8;
		if (FMemory::Memcmp(Chunk, "fmt ", 4) == 0 && ChunkSize >= 16 && Body + 16 <= Bytes.Num())
		{
			Format = ReadU16(D + Body);
			Channels = ReadU16(D + Body + 2);
			SampleRate = ReadU32(D + Body + 4);
			BitsPerSample = ReadU16(D + Body + 14);
			bHaveFmt = true;
		}
		else if (FMemory::Memcmp(Chunk, "data", 4) == 0)
		{
			if (!bHaveFmt || Format != 1 || BitsPerSample != 16 || Channels < 1 || Channels > 2 || SampleRate < 8000)
			{
				return false;
			}
			const int64 Available = FMath::Min<int64>(ChunkSize, Bytes.Num() - Body);
			const int64 FrameBytes = 2 * Channels;
			const int64 Usable = (Available / FrameBytes) * FrameBytes;
			if (Usable <= 0)
			{
				return false;
			}
			OutClip.Pcm.SetNumUninitialized(static_cast<int32>(Usable));
			FMemory::Memcpy(OutClip.Pcm.GetData(), D + Body, Usable);
			OutClip.SampleRate = static_cast<int32>(SampleRate);
			OutClip.NumChannels = Channels;
			OutClip.DurationSeconds = static_cast<float>(Usable / FrameBytes) / static_cast<float>(SampleRate);
			OutClip.bLoaded = true;
			return true;
		}
		Offset = Body + ChunkSize + (ChunkSize & 1);
	}
	return false;
}

TSharedPtr<FAethervalePcmClip> UAethervaleAudioSubsystem::FindClip(const FString& TrackId)
{
	if (TrackId.IsEmpty() || MissingClips.Contains(TrackId))
	{
		return nullptr;
	}
	if (TSharedPtr<FAethervalePcmClip>* Found = ClipCache.Find(TrackId))
	{
		return *Found;
	}
	TArray<FString> Dirs;
	if (!AudioDirectoryOverride.IsEmpty())
	{
		Dirs.Add(AudioDirectoryOverride);
	}
	else
	{
		// Committed CC0 recordings work with the existing assets-audio-v1 pack.
		const FTCHARToUTF8 Utf8Track(*TrackId);
		if (aethervale::audio::IsFootstepVariantName(std::string_view(Utf8Track.Get(), static_cast<size_t>(Utf8Track.Length()))))
		{
			Dirs.Add(FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Footsteps")));
		}
		Dirs.Append(GetAudioSearchDirectories());
	}
	for (const FString& Dir : Dirs)
	{
		const FString Path = FPaths::Combine(Dir, TrackId + TEXT(".wav"));
		TArray<uint8> Bytes;
		if (FPaths::FileExists(Path) && FFileHelper::LoadFileToArray(Bytes, *Path))
		{
			TSharedPtr<FAethervalePcmClip> Clip = MakeShared<FAethervalePcmClip>();
			if (DecodeWavPcm16(Bytes, *Clip))
			{
				ClipCache.Add(TrackId, Clip);
				return Clip;
			}
			UE_LOG(LogAethervaleAudio, Warning, TEXT("Unsupported WAV (need 16-bit PCM mono/stereo): %s"), *Path);
		}
	}
	MissingClips.Add(TrackId);
	return nullptr;
}

USoundBase* UAethervaleAudioSubsystem::FindImportedSound(const FString& TrackId)
{
	if (TrackId.IsEmpty())
	{
		return nullptr;
	}
	if (TObjectPtr<USoundBase>* Found = ImportedSounds.Find(TrackId))
	{
		return Found->Get();
	}
	const FString ObjectPath = FString::Printf(TEXT("%s/%s.%s"), kImportedAudioRoot, *TrackId, *TrackId);
	USoundBase* Sound = LoadObject<USoundBase>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
	ImportedSounds.Add(TrackId, Sound);
	return Sound;
}

bool UAethervaleAudioSubsystem::HasAudioDevice() const
{
	const UGameInstance* GI = GetGameInstance();
	const UWorld* World = GI ? GI->GetWorld() : nullptr;
	if (!World || !GEngine || !GEngine->UseSound())
	{
		return false;
	}
	return World->GetAudioDeviceRaw() != nullptr;
}

// --- Voices -------------------------------------------------------------------

FAethervaleAudioVoice& UAethervaleAudioSubsystem::Voice(int32 Index)
{
	if (Voices.Num() != 4)
	{
		Voices.SetNum(4);
	}
	return Voices[FMath::Clamp(Index, 0, 3)];
}

const FAethervaleAudioVoice& UAethervaleAudioSubsystem::Voice(int32 Index) const
{
	static const FAethervaleAudioVoice Empty;
	return Voices.IsValidIndex(Index) ? Voices[Index] : Empty;
}

void UAethervaleAudioSubsystem::StopVoice(FAethervaleAudioVoice& V)
{
	if (IsValid(V.Component))
	{
		V.Component->Stop();
		V.Component->DestroyComponent();
	}
	V.Component = nullptr;
	V.Procedural = nullptr;
	V.Clip.Reset();
	V.TrackId.Reset();
	V.FadeGain = 0.0f;
}

void UAethervaleAudioSubsystem::StartVoice(FAethervaleAudioVoice& V, const FString& TrackId)
{
	StopVoice(V);
	V.TrackId = TrackId;
	if (TrackId.IsEmpty() || !bPlaybackAvailable)
	{
		return;
	}
	UGameInstance* GI = GetGameInstance();
	UWorld* World = GI ? GI->GetWorld() : nullptr;
	if (!World)
	{
		return;
	}

	USoundBase* Sound = nullptr;
	if (TSharedPtr<FAethervalePcmClip> Clip = FindClip(TrackId))
	{
		USoundWaveProcedural* Proc = NewObject<USoundWaveProcedural>(this);
		ConfigureLoopingProceduralWave(Proc, *Clip);
		V.Procedural = Proc;
		V.Clip = Clip;
		Sound = Proc;
	}
	else if (USoundBase* Imported = FindImportedSound(TrackId))
	{
		Imported->VirtualizationMode = EVirtualizationMode::PlayWhenSilent;
		if (USoundWave* Wave = Cast<USoundWave>(Imported))
		{
			Wave->bLooping = true;
		}
		Sound = Imported;
	}
	if (!Sound)
	{
		return; // asset absent: silent, state still tracked
	}
	V.Component = UGameplayStatics::SpawnSound2D(World, Sound, 0.01f, 1.0f, 0.0f, nullptr, true, false);
	if (IsValid(V.Component))
	{
		V.Component->bIsUISound = true;
		V.Component->bAllowSpatialization = false;
	}
}

void UAethervaleAudioSubsystem::ConfigureLoopingProceduralWave(USoundWaveProcedural* Proc, const FAethervalePcmClip& Clip)
{
	if (!IsValid(Proc))
	{
		return;
	}
	Proc->SetSampleRate(Clip.SampleRate);
	Proc->NumChannels = Clip.NumChannels;
	Proc->Duration = INDEFINITELY_LOOPING_DURATION;
	Proc->SoundGroup = SOUNDGROUP_Music;
	Proc->VirtualizationMode = EVirtualizationMode::PlayWhenSilent;
	Proc->bLooping = false;
	if (Clip.Pcm.Num() > 0)
	{
		// Queue two passes so the audio render thread never underruns before the next tick refill.
		Proc->QueueAudio(Clip.Pcm.GetData(), Clip.Pcm.Num());
		Proc->QueueAudio(Clip.Pcm.GetData(), Clip.Pcm.Num());
	}
}

void UAethervaleAudioSubsystem::RefillLoopingVoice(FAethervaleAudioVoice& V, aethervale::audio::EAudioBus Bus)
{
	if (IsValid(V.Procedural) && V.Clip.IsValid() && V.Clip->Pcm.Num() > 0)
	{
		const int32 ClipBytes = V.Clip->Pcm.Num();
		int32 Guard = 0;
		while (V.Procedural->GetAvailableAudioByteCount() < ClipBytes && Guard++ < 4)
		{
			V.Procedural->QueueAudio(V.Clip->Pcm.GetData(), ClipBytes);
		}
	}

	// Auto-recover if the audio mixer culled or stopped a looping voice (e.g. window focus loss or device hiccup).
	if (!bPlaybackAvailable || V.TrackId.IsEmpty())
	{
		return;
	}
	const float TargetGain = GetEffectiveGain(Bus) * V.FadeGain;
	if (TargetGain <= 0.0001f)
	{
		return;
	}
	if (IsValid(V.Component))
	{
		if (!V.Component->IsPlaying())
		{
			V.Component->Play(0.0f);
			ApplyVoiceVolume(V, Bus);
			UE_LOG(LogAethervaleAudio, Log, TEXT("Resumed stopped looping audio voice: %s"), *V.TrackId);
		}
	}
	else if (V.Clip.IsValid())
	{
		const FString TrackCopy = V.TrackId;
		const float SavedFadeGain = V.FadeGain;
		StartVoice(V, TrackCopy);
		V.FadeGain = SavedFadeGain;
		ApplyVoiceVolume(V, Bus);
		UE_LOG(LogAethervaleAudio, Log, TEXT("Respawned lost looping audio voice: %s"), *TrackCopy);
	}
}

void UAethervaleAudioSubsystem::PruneFinishedSfx()
{
	ActiveSfxVoices.RemoveAll([](const FAethervaleSfxVoice& S) {
		return !IsValid(S.Component) || !S.Component->IsPlaying();
	});
}

void UAethervaleAudioSubsystem::ApplyVoiceVolume(FAethervaleAudioVoice& V, aethervale::audio::EAudioBus Bus)
{
	if (IsValid(V.Component))
	{
		V.Component->SetVolumeMultiplier(FMath::Clamp(GetEffectiveGain(Bus) * V.FadeGain, 0.0f, 1.0f));
	}
}

void UAethervaleAudioSubsystem::ApplyAllVolumes()
{
	for (int32 i = 0; i < Voices.Num(); ++i)
	{
		ApplyVoiceVolume(Voices[i], i < 2 ? aethervale::audio::EAudioBus::Music : aethervale::audio::EAudioBus::Ambient);
	}
}

void UAethervaleAudioSubsystem::UpdateLayer(int32 CurrentIndex, aethervale::audio::FCrossfadeState& Fade, aethervale::audio::EAudioBus Bus)
{
	FString DesiredCurrent = UTF8_TO_TCHAR(Fade.current_track.c_str());
	FString DesiredOutgoing = UTF8_TO_TCHAR(Fade.outgoing_track.c_str());

	{
		FAethervaleAudioVoice& Cur = Voice(CurrentIndex);
		FAethervaleAudioVoice& Out = Voice(CurrentIndex + 1);
		if (Cur.TrackId != DesiredCurrent)
		{
			if (!DesiredCurrent.IsEmpty() && Out.TrackId == DesiredCurrent && !DesiredOutgoing.IsEmpty() && Cur.TrackId == DesiredOutgoing)
			{
				// Flipped back mid-fade: swap voices instead of restarting.
				Swap(Voices[CurrentIndex], Voices[CurrentIndex + 1]);
			}
			else
			{
				if (!DesiredOutgoing.IsEmpty() && Cur.TrackId == DesiredOutgoing)
				{
					StopVoice(Voice(CurrentIndex + 1));
					Swap(Voices[CurrentIndex], Voices[CurrentIndex + 1]);
				}
				else
				{
					StopVoice(Voice(CurrentIndex + 1));
				}
				StartVoice(Voice(CurrentIndex), DesiredCurrent);
			}
		}
		if (DesiredOutgoing.IsEmpty())
		{
			if (!Voice(CurrentIndex + 1).TrackId.IsEmpty() || IsValid(Voice(CurrentIndex + 1).Component))
			{
				StopVoice(Voice(CurrentIndex + 1));
			}
		}
		else if (Voice(CurrentIndex + 1).TrackId != DesiredOutgoing)
		{
			StartVoice(Voice(CurrentIndex + 1), DesiredOutgoing);
		}
	}

	Voice(CurrentIndex).FadeGain = static_cast<float>(Fade.CurrentGain());
	Voice(CurrentIndex + 1).FadeGain = static_cast<float>(Fade.OutgoingGain());
	ApplyVoiceVolume(Voice(CurrentIndex), Bus);
	ApplyVoiceVolume(Voice(CurrentIndex + 1), Bus);
	RefillLoopingVoice(Voice(CurrentIndex), Bus);
	RefillLoopingVoice(Voice(CurrentIndex + 1), Bus);
}

void UAethervaleAudioSubsystem::RefreshTargets(bool bImmediate)
{
	const std::string Music = aethervale::audio::SelectMusicTrack(CurrentZoneId, CurrentTimeOfDayHours);
	const std::string Ambient = aethervale::audio::SelectAmbientTrack(CurrentZoneId, CurrentTimeOfDayHours);
	if (bImmediate)
	{
		MusicFade = aethervale::audio::FCrossfadeState{};
		AmbientFade = aethervale::audio::FCrossfadeState{};
	}
	MusicFade.SetTarget(Music);
	AmbientFade.SetTarget(Ambient);
	UpdateLayer(0, MusicFade, aethervale::audio::EAudioBus::Music);
	UpdateLayer(2, AmbientFade, aethervale::audio::EAudioBus::Ambient);
}

void UAethervaleAudioSubsystem::SetZone(int32 ZoneId)
{
	const int32 Clamped = FAethervaleZones::Resolve(ZoneId);
	const bool bWasActive = bWorldAudioActive;
	CurrentZoneId = Clamped;
	bWorldAudioActive = true;
	bPlaybackAvailable = HasAudioDevice();
	RefreshTargets(!bWasActive);
}

void UAethervaleAudioSubsystem::SetTimeOfDayHours(float Hours)
{
	if (FMath::IsFinite(Hours))
	{
		CurrentTimeOfDayHours = Hours;
	}
	if (bWorldAudioActive)
	{
		RefreshTargets(false);
	}
}

void UAethervaleAudioSubsystem::StopWorldAudio()
{
	bWorldAudioActive = false;
	for (int32 i = 0; i < Voices.Num(); ++i)
	{
		StopVoice(Voices[i]);
	}
	MusicFade = aethervale::audio::FCrossfadeState{};
	AmbientFade = aethervale::audio::FCrossfadeState{};
	Footsteps.Reset();
}

void UAethervaleAudioSubsystem::TickAudio(float DeltaSeconds, float LocalHorizontalSpeedCmPerSec, bool bInWorld)
{
	if (!bInWorld)
	{
		if (bWorldAudioActive)
		{
			StopWorldAudio();
		}
		return;
	}
	if (!bWorldAudioActive)
	{
		bPlaybackAvailable = HasAudioDevice();
		bWorldAudioActive = true;
		RefreshTargets(true);
	}

	const double Dt = FMath::IsFinite(DeltaSeconds) ? FMath::Max(0.0f, DeltaSeconds) : 0.0;
	MusicFade.Tick(Dt);
	AmbientFade.Tick(Dt);
	UpdateLayer(0, MusicFade, aethervale::audio::EAudioBus::Music);
	UpdateLayer(2, AmbientFade, aethervale::audio::EAudioBus::Ambient);

	const double SpeedMps = FMath::IsFinite(LocalHorizontalSpeedCmPerSec) ? FMath::Max(0.0f, LocalHorizontalSpeedCmPerSec) / 100.0 : 0.0;
	const int32 Steps = Footsteps.Update(Dt, SpeedMps, true);
	for (int32 i = 0; i < Steps; ++i)
	{
		// PlaySfx applies the walk/run volume and pitch for the chosen recording.
		PlaySfx(Footsteps.LastStepWasRun() ? aethervale::audio::EAudioSfx::FootstepRun : aethervale::audio::EAudioSfx::FootstepWalk);
	}

	// Drop finished one-shot SFX components and their paired procedural waves.
	PruneFinishedSfx();
}

// --- SFX ----------------------------------------------------------------------

void UAethervaleAudioSubsystem::PlaySfx(aethervale::audio::EAudioSfx Sfx, float VolumeScale)
{
	if (Sfx == aethervale::audio::EAudioSfx::None || Sfx == aethervale::audio::EAudioSfx::Count)
	{
		return;
	}
	++SfxPlayRequests;
	LastRequestedSfx = Sfx;
	const bool bFootstep = aethervale::audio::IsFootstepSfx(Sfx);
	aethervale::audio::FFootstepChoice Footstep;
	if (bFootstep)
	{
		Footstep = FootstepVariants.Next(Sfx == aethervale::audio::EAudioSfx::FootstepRun);
	}
	if (!bPlaybackAvailable)
	{
		return;
	}
	const float Gain = GetSfxGain(Sfx) * FMath::Clamp(VolumeScale, 0.0f, 2.0f) * (bFootstep ? Footstep.volume : 1.0f);
	const float Pitch = bFootstep ? Footstep.pitch : 1.0f;
	if (Gain <= 0.0001f)
	{
		return;
	}
	UGameInstance* GI = GetGameInstance();
	UWorld* World = GI ? GI->GetWorld() : nullptr;
	if (!World)
	{
		return;
	}
	FString Name = UTF8_TO_TCHAR(bFootstep ? Footstep.name : aethervale::audio::SfxName(Sfx));
	TSharedPtr<FAethervalePcmClip> FoundClip = FindClip(Name);
	if (!FoundClip && bFootstep)
	{
		// If one recording is unavailable, use another recorded variant.
		for (int32 Offset = 1; Offset < aethervale::audio::kFootstepVariantCount && !FoundClip; ++Offset)
		{
			const int32 Index = (Footstep.index + Offset) % aethervale::audio::kFootstepVariantCount;
			const FString Alternative = UTF8_TO_TCHAR(aethervale::audio::FootstepVariantName(Index));
			FoundClip = FindClip(Alternative);
			if (FoundClip)
			{
				Name = Alternative;
			}
		}
	}
	if (TSharedPtr<FAethervalePcmClip> Clip = FoundClip)
	{
		PruneFinishedSfx();
		while (ActiveSfxVoices.Num() >= MaxConcurrentSfxVoices)
		{
			if (IsValid(ActiveSfxVoices[0].Component))
			{
				ActiveSfxVoices[0].Component->Stop();
			}
			ActiveSfxVoices.RemoveAt(0);
		}
		USoundWaveProcedural* Proc = NewObject<USoundWaveProcedural>(this);
		Proc->SetSampleRate(Clip->SampleRate);
		Proc->NumChannels = Clip->NumChannels;
		Proc->Duration = Clip->DurationSeconds;
		Proc->SoundGroup = SOUNDGROUP_Effects;
		Proc->bLooping = false;
		Proc->QueueAudio(Clip->Pcm.GetData(), Clip->Pcm.Num());
		if (UAudioComponent* Comp = UGameplayStatics::SpawnSound2D(World, Proc, Gain, Pitch, 0.0f, nullptr, true, true))
		{
			FAethervaleSfxVoice Entry;
			Entry.Component = Comp;
			Entry.Wave = Proc;
			ActiveSfxVoices.Add(Entry);
			++SfxPlayedAudibly;
		}
		return;
	}
	if (USoundBase* Imported = FindImportedSound(Name))
	{
		UGameplayStatics::PlaySound2D(World, Imported, Gain, Pitch);
		++SfxPlayedAudibly;
	}
}

void UAethervaleAudioSubsystem::PlayCombatEvent(const FString& Kind, const FString& AbilityId, bool bSourceIsLocal, bool bTargetIsLocal)
{
	const FTCHARToUTF8 KindUtf8(*Kind);
	const FTCHARToUTF8 AbilityUtf8(*AbilityId);
	const aethervale::audio::FCombatSfxChoice Choice = aethervale::audio::SelectCombatSfx(
		std::string_view(KindUtf8.Get(), KindUtf8.Length()),
		std::string_view(AbilityUtf8.Get(), AbilityUtf8.Length()));
	const bool bNearby = bSourceIsLocal || bTargetIsLocal;
	if (Choice.action != aethervale::audio::EAudioSfx::None)
	{
		PlaySfx(Choice.action, bSourceIsLocal ? 1.0f : (bNearby ? 0.7f : 0.4f));
	}
	if (Choice.impact != aethervale::audio::EAudioSfx::None)
	{
		PlaySfx(Choice.impact, bTargetIsLocal ? 1.0f : (bNearby ? 0.75f : 0.4f));
	}
}
