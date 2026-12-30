#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "LyraNpc.h"
#include "AethervaleLyraClient.generated.h"

class AAethervaleRemoteCharacter;
class AActor;
class UAudioComponent;
class USoundWaveProcedural;
class UAethervaleScreenLabelComponent;
class USoundAttenuation;
struct OpusDecoder;

/**
 * Side quest 21 (ADR-0021) client feature flag.
 *
 * The Lyra client features (the /talk chat-box cap, the local range hint, the
 * thinking line, NPC-colored replies, the speech bubble, voice playback and the
 * NPC Voice slider) are ON by default. Turn them off with "-NoAethervaleLyra"
 * on the command line or "[Aethervale.Lyra] Enabled=False" in GameUserSettings.ini.
 * Precedence: command line, then an explicit ini value, then the default (on).
 * "-AethervaleLyra" is still accepted and forces the features on.
 */
struct AETHERVALECLIENT_API FAethervaleLyraFeature
{
	static bool IsEnabled();
	/**
	 * Pure decision used by IsEnabled (exposed for tests).
	 * CmdLine is the full command line, or null for none. bHasIniValue is true when
	 * [Aethervale.Lyra] Enabled is present in GameUserSettings.ini; bIniEnabled is its value.
	 */
	static bool ResolveEnabled(const TCHAR* CmdLine, bool bHasIniValue, bool bIniEnabled);
	/** Test override: 1 = force on, 0 = force off, -1 = no override. */
	static void SetOverrideForTests(int32 Value);
};

/** What the UI should do with a chat line produced by the Lyra client. */
struct FAethervaleLyraChatAction
{
	bool bConsumed = false;
	bool bAppend = false;
	bool bReplaceThinking = false;
	FString Line;
	FLinearColor Color = FLinearColor::White;
};

/**
 * Side quest 21C: Ranger Lyra conversation on the client.
 *
 * Owns the conversation state (core FLyraConversation), the private screen-space
 * speech bubble over Lyra and the positional voice playback. Everything is a
 * no-op unless FAethervaleLyraFeature::IsEnabled().
 */
UCLASS()
class AETHERVALECLIENT_API UAethervaleLyraClient : public UObject
{
	GENERATED_BODY()

public:
	// UObject: frees the Opus decoder if it is still alive.
	virtual void BeginDestroy() override;

	static FLinearColor NpcChatColor();
	static FLinearColor ThinkingChatColor();

	/** Called for a submitted chat line before it is sent. Returns local lines to show (hint, thinking). */
	void OnChatSubmitted(const FString& Text, bool bLyraPresent, double DistanceToLyraMeters, TArray<FString>& OutLocalLines);

	/** Called for every ChatBroadcast. Returns how the Lyra UI wants it displayed. */
	FAethervaleLyraChatAction OnChatBroadcast(const FString& Channel, int64 FromEntityId, const FString& FromName, const FString& Text,
		bool bHasUtteranceId, uint64 UtteranceId);

	/** Raw NpcVoice JSON payload from the server. */
	void OnNpcVoicePayload(const FString& JsonPayload);

	/** Per-frame update: distance checks, timeouts, bubble timer, streaming audio. */
	void Tick(float DeltaSeconds, AActor* LocalPawn, AAethervaleRemoteCharacter* Lyra, float NpcVoiceGain);

	/** Zone change, logout, disconnect. Stops audio and removes the bubble. */
	void ResetPlayback();

	// --- tests / diagnostics ---
	bool IsBubbleVisible() const;
	bool IsBubbleScreenSpace() const;
	FString GetBubbleText() const;
	const UAethervaleScreenLabelComponent* GetBubbleForTest() const { return Bubble; }

	/** Bubble width in Slate units (pixels at 1080p), before the interface UI scale. */
	static constexpr float BubbleMaxWidth = 480.0f;
	static constexpr int32 BubbleMaxLines = 3;
	bool IsAudioPlaying() const { return bAudioPlaying; }
	int32 GetQueuedSampleCount() const { return PendingPcm.Num() - PendingPcmOffset; }
	int32 GetDecodedSampleCount() const { return TotalDecodedSamples; }
	bool DidAudioFail() const { return bAudioFailed; }
	const aethervale::lyra::FLyraConversation& GetConversation() const { return Conversation; }
	/** Feeds one decoded pcm16 sample block straight to the streaming wave (tests). */
	void QueuePcmForTest(const TArray<int16>& Samples);

private:
	void ShowBubble(AAethervaleRemoteCharacter* Lyra, const FString& Text);
	void HideBubble();
	void UpdateBubblePlacement(AAethervaleRemoteCharacter* Lyra);
	void StartAudio(AAethervaleRemoteCharacter* Lyra, float Gain);
	void StopAudio();
	/** Stops and discards the current utterance's audio and frees it. The text stays. */
	void DiscardUtteranceAudio();
	void PumpAudio(AAethervaleRemoteCharacter* Lyra, float Gain);
	void DestroyOpusDecoder();
	bool DecodeOpusChunk(const std::vector<std::uint8_t>& Bytes, std::vector<std::int16_t>& OutPcm);

public:
	/** Test hook: decode one protocol v10 Opus chunk (length-prefixed records) with libopus. */
	bool DecodeOpusChunkForTest(const std::vector<std::uint8_t>& Bytes, std::vector<std::int16_t>& OutPcm) { return DecodeOpusChunk(Bytes, OutPcm); }
	const USoundAttenuation* GetVoiceAttenuationForTest() const { return VoiceAttenuation; }

private:

	aethervale::lyra::FLyraConversation Conversation;
	aethervale::lyra::FVoiceAssembler Assembler;
	bool bAssemblerActive = false;
	aethervale::lyra::EVoiceCodec ActiveCodec = aethervale::lyra::EVoiceCodec::Unknown;
	int32 ActiveSampleRate = 24000;

	TArray<int16> PendingPcm;
	int32 PendingPcmOffset = 0;
	int32 TotalDecodedSamples = 0;
	bool bAudioPlaying = false;
	bool bAudioFailed = false;
	bool bStreamEnded = false;
	bool bBubblePending = false;
	double LastChunkTime = 0.0;
	FString PendingBubbleText;
	FString BubbleSourceText;
	float BubbleUiScale = 1.0f;
	double PlaybackStartTime = 0.0;

	OpusDecoder* OpusDecoder = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<USoundAttenuation> VoiceAttenuation = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<UAethervaleScreenLabelComponent> Bubble = nullptr;

	UPROPERTY(Transient)
	TWeakObjectPtr<AAethervaleRemoteCharacter> BubbleOwner;

	UPROPERTY(Transient)
	TObjectPtr<USoundWaveProcedural> VoiceWave = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<UAudioComponent> VoiceComponent = nullptr;
};
