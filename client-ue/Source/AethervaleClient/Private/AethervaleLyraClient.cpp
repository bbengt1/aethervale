#include "Modules/ModuleManager.h"
#include "AethervaleLyraClient.h"

#include "AethervaleAudioSubsystem.h"
#include "AethervaleConfigStore.h"
#include "AethervalePlayerCharacter.h"
#include "AethervaleRemoteCharacter.h"
#include "AethervaleScreenLabelComponent.h"

#include "Components/AudioComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Sound/SoundWaveProcedural.h"
#include "Interfaces/VoiceCodec.h"
#include "VoiceModule.h"

namespace
{
	int32 GLyraOverride = -1;

	std::string ToUtf8(const FString& S)
	{
		const FTCHARToUTF8 Conv(*S);
		return std::string(Conv.Get(), Conv.Length());
	}

	FString FromUtf8(const std::string& S)
	{
		const FUTF8ToTCHAR Conv(S.c_str(), static_cast<int32>(S.size()));
		return FString(Conv.Length(), Conv.Get());
	}

	double Now()
	{
		return FPlatformTime::Seconds();
	}
}

bool FAethervaleLyraFeature::IsEnabled()
{
	if (GLyraOverride >= 0)
	{
		return GLyraOverride == 1;
	}
	if (FParse::Param(FCommandLine::Get(), TEXT("AethervaleLyra")))
	{
		return true;
	}
	FAethervaleConfigStore Store;
	bool bEnabled = false;
	Store.GetBool(TEXT("Aethervale.Lyra"), TEXT("Enabled"), bEnabled);
	return bEnabled;
}

void FAethervaleLyraFeature::SetOverrideForTests(int32 Value)
{
	GLyraOverride = Value;
}

FLinearColor UAethervaleLyraClient::NpcChatColor()
{
	return FLinearColor(1.0f, 0.62f, 0.25f, 1.0f); // warm NPC orange
}

FLinearColor UAethervaleLyraClient::ThinkingChatColor()
{
	return FLinearColor(0.85f, 0.62f, 0.40f, 1.0f);
}

void UAethervaleLyraClient::OnChatSubmitted(const FString& Text, bool bLyraPresent, double DistanceToLyraMeters, TArray<FString>& OutLocalLines)
{
	if (!FAethervaleLyraFeature::IsEnabled())
	{
		return;
	}
	const aethervale::lyra::FTalkInput Talk = aethervale::lyra::ParseTalk(ToUtf8(Text));
	if (!Talk.bIsTalk || Talk.bEmpty)
	{
		return;
	}
	// A new question supersedes any earlier reply's audio and bubble.
	StopAudio();
	HideBubble();
	bAssemblerActive = false;

	const bool bFar = !bLyraPresent || DistanceToLyraMeters > aethervale::lyra::kTalkRangeMeters;
	std::vector<aethervale::lyra::FChatOut> Out;
	Conversation.OnTalkSent(Now(), bFar, Out);
	for (const aethervale::lyra::FChatOut& L : Out)
	{
		OutLocalLines.Add(FromUtf8(L.Line));
	}
}

FAethervaleLyraChatAction UAethervaleLyraClient::OnChatBroadcast(const FString& Channel, int64 FromEntityId, const FString& FromName, const FString& Text,
	bool bHasUtteranceId, uint64 UtteranceId)
{
	FAethervaleLyraChatAction Action;
	if (!FAethervaleLyraFeature::IsEnabled())
	{
		return Action;
	}
	aethervale::lyra::FChatOut Out;
	bool bReplace = false;
	if (!Conversation.OnChatBroadcast(Now(), ToUtf8(Channel), FromEntityId, ToUtf8(FromName), ToUtf8(Text), bHasUtteranceId, UtteranceId, Out, bReplace))
	{
		return Action;
	}
	Action.bConsumed = true;
	Action.bReplaceThinking = bReplace;
	if (!Out.Line.empty())
	{
		Action.bAppend = true;
		Action.Line = FromUtf8(Out.Line);
	}
	Action.Color = Out.Kind == aethervale::lyra::EChatKind::Thinking ? ThinkingChatColor() : NpcChatColor();

	if (Out.Kind == aethervale::lyra::EChatKind::Reply)
	{
		// A newer reply supersedes the previous utterance's audio.
		StopAudio();
		OpusDecoder.Reset(); // fresh decoder state for the new utterance
		bAssemblerActive = false;
		bAudioFailed = false;
		bStreamEnded = false;
		PendingPcm.Reset();
		PendingPcmOffset = 0;
		TotalDecodedSamples = 0;
		PendingBubbleText = Text;
		bBubblePending = true;
	}
	return Action;
}

void UAethervaleLyraClient::OnNpcVoicePayload(const FString& JsonPayload)
{
	if (!FAethervaleLyraFeature::IsEnabled())
	{
		return;
	}
	aethervale::lyra::FNpcVoiceChunk Chunk;
	const aethervale::lyra::EVoiceDecode Res = aethervale::lyra::DecodeNpcVoiceChunk(ToUtf8(JsonPayload), Chunk);
	if (Res == aethervale::lyra::EVoiceDecode::NotNpcVoice)
	{
		return;
	}
	// Client behavior rules 1 and 4. A chunk for an utterance with no current text reply (unknown,
	// ended, failed, or older than a newer reply) is ignored. A bad chunk for the current utterance
	// (unknown codec, sample_rate != 24000, malformed, over 8,192 decoded bytes, codec change, too
	// many buffered chunks) fails that utterance: its audio is stopped and discarded and later chunks
	// for it are dropped. The text stays and the connection stays open.
	const bool bCurrent = Chunk.utterance_id != 0
		? Conversation.AcceptsAudioFor(Chunk.utterance_id)
		: (Conversation.HasUtteranceId() && Conversation.IsAudioAllowed());
	if (!bCurrent)
	{
		return;
	}
	if (Chunk.npc_entity_id != aethervale::lyra::kLyraEntityId)
	{
		return; // not the NPC whose reply is playing
	}
	if (Res != aethervale::lyra::EVoiceDecode::Ok)
	{
		DiscardUtteranceAudio();
		return;
	}
	if (!bAssemblerActive)
	{
		Assembler.Begin(Chunk.utterance_id, Chunk.codec, Chunk.sample_rate);
		ActiveCodec = Chunk.codec;
		ActiveSampleRate = Chunk.sample_rate;
		bAssemblerActive = true;
		LastChunkTime = Now(); // a gap before chunk 0 also times out from here
	}
	const int32 NextBefore = Assembler.GetNextIndex();
	Assembler.Add(Chunk);
	if (Assembler.HasFailed())
	{
		DiscardUtteranceAudio();
		return;
	}

	// Decode everything that is now contiguous and in order.
	if (ActiveCodec == aethervale::lyra::EVoiceCodec::Pcm16)
	{
		std::vector<std::int16_t> Pcm;
		Assembler.DrainReady(Pcm);
		for (std::int16_t S : Pcm) { PendingPcm.Add(S); }
		TotalDecodedSamples += static_cast<int32>(Pcm.size());
	}
	else
	{
		std::vector<std::uint8_t> Bytes;
		while (Assembler.PopReadyEncoded(Bytes))
		{
			std::vector<std::int16_t> Pcm;
			if (!DecodeOpusChunk(Bytes, Pcm))
			{
				DiscardUtteranceAudio();
				return;
			}
			Assembler.NoteDecodedSamples(static_cast<std::int64_t>(Pcm.size()));
			for (std::int16_t S : Pcm) { PendingPcm.Add(S); }
			TotalDecodedSamples += static_cast<int32>(Pcm.size());
		}
	}
	if (Assembler.HasFailed())
	{
		DiscardUtteranceAudio();
		return;
	}
	// Only a chunk that moves playback forward refreshes the end timer. Chunks behind an unfilled
	// gap, and duplicates, do not, so an unfilled gap ends the utterance 2.0 s after the last
	// chunk that advanced it.
	if (Assembler.GetNextIndex() > NextBefore)
	{
		LastChunkTime = Now();
	}
	if (Assembler.IsComplete())
	{
		bStreamEnded = true;
	}
}

bool UAethervaleLyraClient::DecodeOpusChunk(const std::vector<std::uint8_t>& Bytes, std::vector<std::int16_t>& OutPcm)
{
	if (Bytes.empty())
	{
		return true;
	}
	if (!OpusDecoder.IsValid())
	{
		if (!FVoiceModule::IsAvailable())
		{
			FModuleManager::Get().LoadModule(TEXT("Voice"));
		}
		if (!FVoiceModule::IsAvailable())
		{
			return false;
		}
		OpusDecoder = FVoiceModule::Get().CreateVoiceDecoder(ActiveSampleRate, 1);
		if (!OpusDecoder.IsValid())
		{
			return false;
		}
	}

	// protocol v10: opus chunks are [u16 LE length N][N bytes packet] records, the same
	// framing Unreal's voice decoder reads. The core decoder already rejected malformed chunks.
	if (!aethervale::lyra::ValidateOpusRecords(Bytes))
	{
		return false;
	}
	TArray<uint8> Framed;
	Framed.Append(Bytes.data(), static_cast<int32>(Bytes.size()));

	// 120 ms is the largest Opus packet; size generously per input byte.
	TArray<uint8> Raw;
	Raw.SetNumUninitialized(FMath::Max<int32>(8192, static_cast<int32>(Bytes.size()) * 64));
	uint32 RawSize = static_cast<uint32>(Raw.Num());
	OpusDecoder->Decode(Framed.GetData(), static_cast<uint32>(Framed.Num()), Raw.GetData(), RawSize);
	if (RawSize == 0 || RawSize > static_cast<uint32>(Raw.Num()))
	{
		return false;
	}
	const int32 Samples = static_cast<int32>(RawSize / 2);
	const int16* Src = reinterpret_cast<const int16*>(Raw.GetData());
	OutPcm.insert(OutPcm.end(), Src, Src + Samples);
	return Samples > 0;
}

void UAethervaleLyraClient::ShowBubble(AAethervaleRemoteCharacter* Lyra, const FString& Text)
{
	if (!Lyra)
	{
		return;
	}
	if (!IsValid(Bubble) || BubbleOwner.Get() != Lyra)
	{
		HideBubble();
		Bubble = NewObject<UAethervaleScreenLabelComponent>(Lyra, TEXT("LyraSpeechBubble"));
		Bubble->SetupAttachment(Lyra->GetRootComponent());
		Bubble->SetRelativeLocation(FVector(0.0f, 0.0f, 150.0f));
		Bubble->RegisterComponent();
		BubbleOwner = Lyra;
	}
	// UAethervaleScreenLabelComponent is screen space (drawn after TSR), never world-space text.
	Bubble->SetLabel(Text, FColor(255, 236, 190), 14);
	Bubble->SetVisibility(true);
	Bubble->SetHiddenInGame(false);
}

void UAethervaleLyraClient::HideBubble()
{
	if (IsValid(Bubble))
	{
		Bubble->SetVisibility(false);
		Bubble->SetHiddenInGame(true);
	}
}

bool UAethervaleLyraClient::IsBubbleVisible() const
{
	return IsValid(Bubble) && Bubble->IsVisible() && !Bubble->bHiddenInGame && Conversation.IsBubbleVisible();
}

bool UAethervaleLyraClient::IsBubbleScreenSpace() const
{
	return IsValid(Bubble) && Bubble->IsScreenSpace();
}

FString UAethervaleLyraClient::GetBubbleText() const
{
	return IsValid(Bubble) ? Bubble->GetLabelString() : FString();
}

void UAethervaleLyraClient::StartAudio(AAethervaleRemoteCharacter* Lyra, float Gain)
{
	if (!Lyra)
	{
		return;
	}
	VoiceWave = NewObject<USoundWaveProcedural>(this);
	VoiceWave->SetSampleRate(ActiveSampleRate);
	VoiceWave->NumChannels = 1;
	VoiceWave->Duration = INDEFINITELY_LOOPING_DURATION;
	VoiceWave->SoundGroup = SOUNDGROUP_Voice;
	VoiceWave->bLooping = false;
	VoiceWave->VirtualizationMode = EVirtualizationMode::PlayWhenSilent;

	VoiceComponent = UGameplayStatics::SpawnSoundAttached(VoiceWave, Lyra->GetRootComponent(), NAME_None,
		FVector::ZeroVector, FRotator::ZeroRotator, EAttachLocation::KeepRelativeOffset, false, FMath::Clamp(Gain, 0.0f, 1.0f), 1.0f, 0.0f, nullptr, nullptr, false);
	if (VoiceComponent)
	{
		VoiceComponent->bAllowSpatialization = true;
		VoiceComponent->bAutoDestroy = false;
	}
	bAudioPlaying = true;
	PlaybackStartTime = Now();
	Conversation.MarkAudioStarted();
}

void UAethervaleLyraClient::DiscardUtteranceAudio()
{
	StopAudio();
	bAssemblerActive = false;
	bStreamEnded = true;
	bAudioFailed = true;
	OpusDecoder.Reset();
	Conversation.StopAudioAllowed(); // later chunks for this utterance are dropped; the text stays
}

void UAethervaleLyraClient::StopAudio()
{
	if (IsValid(VoiceComponent))
	{
		VoiceComponent->Stop();
		VoiceComponent->DestroyComponent();
	}
	VoiceComponent = nullptr;
	VoiceWave = nullptr;
	PendingPcm.Reset();
	PendingPcmOffset = 0;
	bAudioPlaying = false;
}

void UAethervaleLyraClient::QueuePcmForTest(const TArray<int16>& Samples)
{
	PendingPcm.Append(Samples);
}

void UAethervaleLyraClient::PumpAudio(AAethervaleRemoteCharacter* Lyra, float Gain)
{
	const int32 Available = PendingPcm.Num() - PendingPcmOffset;
	if (!bAudioPlaying)
	{
		const bool bJitterReady = Assembler.ShouldStart() || bStreamEnded;
		if (Available > 0 && bJitterReady && Lyra && Conversation.IsAudioAllowed())
		{
			StartAudio(Lyra, Gain);
		}
		else
		{
			return;
		}
	}
	if (IsValid(VoiceComponent))
	{
		VoiceComponent->SetVolumeMultiplier(FMath::Clamp(Gain, 0.0f, 1.0f));
	}
	if (VoiceWave && Available > 0)
	{
		VoiceWave->QueueAudio(reinterpret_cast<const uint8*>(PendingPcm.GetData() + PendingPcmOffset), Available * static_cast<int32>(sizeof(int16)));
		PendingPcmOffset = PendingPcm.Num();
	}
	if (PendingPcmOffset > 0 && PendingPcmOffset == PendingPcm.Num() && PendingPcm.Num() > 4096)
	{
		PendingPcm.Reset();
		PendingPcmOffset = 0;
	}
	// Finished when the stream ended and playback time has covered the decoded audio.
	if (bStreamEnded && PendingPcmOffset >= PendingPcm.Num() && ActiveSampleRate > 0)
	{
		const double Played = Now() - PlaybackStartTime;
		const double Len = static_cast<double>(TotalDecodedSamples) / ActiveSampleRate;
		if (Played >= Len + 0.25)
		{
			StopAudio();
			bAssemblerActive = false;
			Conversation.StopAudioAllowed();
		}
	}
}

void UAethervaleLyraClient::Tick(float DeltaSeconds, AActor* LocalPawn, AAethervaleRemoteCharacter* Lyra, float NpcVoiceGain)
{
	if (!FAethervaleLyraFeature::IsEnabled())
	{
		return;
	}
	const double T = Now();
	bool bPresent = Lyra != nullptr;
	double Dist = 0.0;
	if (Lyra)
	{
		if (const AAethervalePlayerCharacter* PC = Cast<AAethervalePlayerCharacter>(LocalPawn))
		{
			Dist = FVector::Dist2D(PC->GetPredictedWirePosition(), Lyra->GetLatestWirePosition());
		}
		else if (LocalPawn)
		{
			Dist = FVector::Dist(LocalPawn->GetActorLocation(), Lyra->GetActorLocation()) / 100.0;
		}
	}

	if (bBubblePending && Lyra)
	{
		ShowBubble(Lyra, PendingBubbleText);
		bBubblePending = false;
	}

	// Client behavior rule 3: the server may stop mid-stream without a final chunk. The utterance
	// ends when no final arrives within kVoiceEndTimeoutSec (2.0 s) of the last chunk that moved playback forward, and likewise when a chunk_index gap is never filled. Buffered audio is discarded,
	// the utterance is freed, and the text stays.
	if (bAssemblerActive && aethervale::lyra::IsVoiceEndTimedOut(T, LastChunkTime, Assembler.IsComplete()))
	{
		DiscardUtteranceAudio();
	}

	PumpAudio(Lyra, NpcVoiceGain);

	bool bStop = false;
	bool bHide = false;
	Conversation.Tick(T, Dist, bPresent, bAudioPlaying, false, bStop, bHide);
	if (bStop || (!bPresent && bAudioPlaying))
	{
		StopAudio();
		bAssemblerActive = false;
	}
	if (bHide || (!Conversation.IsBubbleVisible() && IsValid(Bubble) && Bubble->IsVisible()))
	{
		HideBubble();
		bBubblePending = false;
	}
}

void UAethervaleLyraClient::ResetPlayback()
{
	StopAudio();
	if (IsValid(Bubble))
	{
		Bubble->DestroyComponent();
	}
	Bubble = nullptr;
	BubbleOwner = nullptr;
	bBubblePending = false;
	bAssemblerActive = false;
	OpusDecoder.Reset();
	Conversation.Reset();
}
