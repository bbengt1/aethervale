#include "Modules/ModuleManager.h"
#include "AethervaleLyraClient.h"
#include "AethervaleCoords.h"

#include "AethervaleAudioSubsystem.h"
#include "AethervaleConfigStore.h"
#include "AethervalePlayerCharacter.h"
#include "AethervaleRemoteCharacter.h"
#include "AethervaleScreenLabelComponent.h"

#include "Blueprint/WidgetLayoutLibrary.h"
#include "Components/AudioComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Sound/SoundWaveProcedural.h"
#include "Sound/SoundAttenuation.h"

// UE bundled libopus (Engine/Source/ThirdParty/libOpus). Called directly: the Voice module
// decoder needs [Voice] bEnabled and a different packet layout.
THIRD_PARTY_INCLUDES_START
extern "C"
{
#include "opus.h"
}
THIRD_PARTY_INCLUDES_END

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

bool FAethervaleLyraFeature::ResolveEnabled(const TCHAR* CmdLine, bool bHasIniValue, bool bIniEnabled)
{
	// Command line wins over the ini. If both flags are given, the opt-out wins.
	if (CmdLine != nullptr)
	{
		if (FParse::Param(CmdLine, TEXT("NoAethervaleLyra")))
		{
			return false;
		}
		if (FParse::Param(CmdLine, TEXT("AethervaleLyra")))
		{
			return true;
		}
	}
	// An explicit ini value wins over the default; the default is on.
	if (bHasIniValue)
	{
		return bIniEnabled;
	}
	return true;
}

bool FAethervaleLyraFeature::IsEnabled()
{
	if (GLyraOverride >= 0)
	{
		return GLyraOverride == 1;
	}
	FAethervaleConfigStore Store;
	bool bIniEnabled = false;
	const bool bHasIniValue = Store.GetBool(TEXT("Aethervale.Lyra"), TEXT("Enabled"), bIniEnabled);
	return ResolveEnabled(FCommandLine::Get(), bHasIniValue, bIniEnabled);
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
	Conversation.StopAudioAllowed();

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
		DestroyOpusDecoder(); // fresh decoder state for the new utterance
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
	// Check the decode result first: a malformed chunk may lack npc_entity_id (it reads as 0),
	// and it must still fail the current utterance rather than be dropped as another NPC's chunk.
	if (Res != aethervale::lyra::EVoiceDecode::Ok)
	{
		// A bad chunk that names another NPC is not ours: drop it without failing Lyra's utterance.
		if (Chunk.npc_entity_id != 0 && Chunk.npc_entity_id != aethervale::lyra::kLyraEntityId)
		{
			return;
		}
		DiscardUtteranceAudio();
		return;
	}
	if (Chunk.npc_entity_id != aethervale::lyra::kLyraEntityId)
	{
		return; // not the NPC whose reply is playing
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
		// Same cap as pcm16: more than NPC_VOICE_MAX_UTTERANCE_SECS (20 s) + 1 s fails the utterance.
		if (ActiveSampleRate > 0 && static_cast<double>(TotalDecodedSamples) / ActiveSampleRate > aethervale::lyra::NPC_VOICE_MAX_UTTERANCE_SECS + 1.0)
		{
			Assembler.MarkFailed();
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
	Conversation.MarkFirstChunkReceived();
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
	if (OpusDecoder == nullptr)
	{
		int Err = OPUS_OK;
		OpusDecoder = opus_decoder_create(aethervale::lyra::NPC_VOICE_SAMPLE_RATE, 1, &Err);
		if (Err != OPUS_OK || OpusDecoder == nullptr)
		{
			OpusDecoder = nullptr;
			return false;
		}
	}

	// protocol v10: opus chunks are [u16 LE length N][N bytes packet] records, packed back to back.
	if (!aethervale::lyra::ValidateOpusRecords(Bytes))
	{
		return false;
	}
	// 120 ms is the largest Opus packet: 120 ms at 24 kHz is 2,880 samples.
	std::vector<std::int16_t> Frame(2880);
	std::size_t Off = 0;
	while (Off < Bytes.size())
	{
		const std::size_t N = static_cast<std::size_t>(Bytes[Off]) | (static_cast<std::size_t>(Bytes[Off + 1]) << 8);
		const int Got = opus_decode(OpusDecoder, Bytes.data() + Off + 2, static_cast<opus_int32>(N), Frame.data(), static_cast<int>(Frame.size()), 0);
		if (Got <= 0)
		{
			return false;
		}
		OutPcm.insert(OutPcm.end(), Frame.begin(), Frame.begin() + Got);
		Off += 2 + N;
	}
	return true;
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
	// Only the bubble is shortened; the chat line still carries the full reply.
	BubbleSourceText = Text;
	BubbleUiScale = FMath::Clamp(UAethervaleScreenLabelComponent::GetInterfaceUiScale(), 0.75f, 1.5f);
	Bubble->SetWrappedLabel(Text, FColor(255, 236, 190), FMath::Max(1, FMath::RoundToInt(14.0f * BubbleUiScale)),
		BubbleMaxWidth * BubbleUiScale, BubbleMaxLines);
	UpdateBubblePlacement(Lyra);
	Bubble->SetVisibility(true);
	Bubble->SetHiddenInGame(false);
}

void UAethervaleLyraClient::UpdateBubblePlacement(AAethervaleRemoteCharacter* Lyra)
{
	if (!IsValid(Bubble) || !IsValid(Lyra))
	{
		return;
	}
	const float UiScale = FMath::Clamp(UAethervaleScreenLabelComponent::GetInterfaceUiScale(), 0.75f, 1.5f);
	if (!FMath::IsNearlyEqual(UiScale, BubbleUiScale))
	{
		BubbleUiScale = UiScale;
		Bubble->SetWrappedLabel(BubbleSourceText, FColor(255, 236, 190), FMath::Max(1, FMath::RoundToInt(14.0f * UiScale)),
			BubbleMaxWidth * UiScale, BubbleMaxLines);
	}

	const UAethervaleScreenLabelComponent* Plate = Lyra->GetNameplateWidget();
	const UAethervaleScreenLabelComponent* Marker = Lyra->GetQuestMarkerWidget();
	// HasActiveQuestMarker stays true while the labels are briefly hidden by occlusion, so the bubble doesn't jump.
	const bool bMarker = IsValid(Marker) && (Lyra->HasActiveQuestMarker() || Marker->IsVisible());

	FVector Anchor = IsValid(Plate) ? Plate->GetRelativeLocation() : FVector(0.0f, 0.0f, 130.0f);
	if (bMarker)
	{
		// Highest point of the marker's bob (28 cm above the nameplate, +/- 4 cm).
		Anchor.Z += 32.0f;
		Anchor.Z = FMath::Max(Anchor.Z, Marker->GetRelativeLocation().Z);
	}
	if (!Bubble->GetRelativeLocation().Equals(Anchor, 0.01f))
	{
		Bubble->SetRelativeLocation(Anchor);
	}

	const FVector AnchorWorld = Bubble->GetComponentLocation();
	const UWorld* World = Lyra->GetWorld();
	const APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	FVector2D AnchorScreen = FVector2D::ZeroVector;
	const bool bProjected = PC && UWidgetLayoutLibrary::ProjectWorldLocationToWidgetPosition(PC, AnchorWorld, AnchorScreen, false);

	float Clearance = 0.0f;
	auto IncludeLabel = [&](const UAethervaleScreenLabelComponent* Label, float FallbackHeight, bool bHighest)
	{
		if (!IsValid(Label))
		{
			return;
		}
		float Height = static_cast<float>(Label->MeasureLabelSize().Y);
		if (Height <= 0.0f)
		{
			Height = FallbackHeight * UiScale;
		}
		float Above = 0.0f;
		if (!bHighest)
		{
			FVector2D LabelScreen = FVector2D::ZeroVector;
			if (bProjected && UWidgetLayoutLibrary::ProjectWorldLocationToWidgetPosition(PC, Label->GetComponentLocation(), LabelScreen, false))
			{
				Above = FMath::Min(0.0f, static_cast<float>(LabelScreen.Y - AnchorScreen.Y));
			}
		}
		Clearance = FMath::Max(Clearance, Above + Height * 0.5f);
	};
	IncludeLabel(Plate, 48.0f, !bMarker);
	if (bMarker)
	{
		IncludeLabel(Marker, 40.0f, true);
	}
	Bubble->SetBottomAnchoredSpacing(Clearance + 8.0f * UiScale);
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

	// Positional: without attenuation settings Unreal plays the sound in 2D. Full volume within
	// 5 m (the talk range), fading to silence at about 25 m. Distances are in cm.
	if (!IsValid(VoiceAttenuation))
	{
		VoiceAttenuation = NewObject<USoundAttenuation>(this);
	}
	FSoundAttenuationSettings& Att = VoiceAttenuation->Attenuation;
	Att.bSpatialize = true;
	Att.bAttenuate = true;
	Att.DistanceAlgorithm = EAttenuationDistanceModel::Linear;
	Att.AttenuationShape = EAttenuationShape::Sphere;
	Att.AttenuationShapeExtents = FVector(500.0f, 0.0f, 0.0f);
	Att.FalloffDistance = 2000.0f;

	VoiceComponent = UGameplayStatics::SpawnSoundAttached(VoiceWave, Lyra->GetRootComponent(), NAME_None,
		FVector::ZeroVector, FRotator::ZeroRotator, EAttachLocation::KeepRelativeOffset, false, FMath::Clamp(Gain, 0.0f, 1.0f), 1.0f, 0.0f, VoiceAttenuation, nullptr, false);
	if (VoiceComponent)
	{
		VoiceComponent->bAllowSpatialization = true;
		VoiceComponent->bAutoDestroy = false;
	}
	bAudioPlaying = true;
	PlaybackStartTime = Now();
	Conversation.MarkAudioStarted();
}

void UAethervaleLyraClient::BeginDestroy()
{
	// Safety net: free the libopus decoder even if ResetPlayback was never called. Idempotent.
	DestroyOpusDecoder();
	Super::BeginDestroy();
}

void UAethervaleLyraClient::DestroyOpusDecoder()
{
	if (OpusDecoder != nullptr)
	{
		opus_decoder_destroy(OpusDecoder);
		OpusDecoder = nullptr;
	}
}

void UAethervaleLyraClient::DiscardUtteranceAudio()
{
	StopAudio();
	bAssemblerActive = false;
	bStreamEnded = true;
	bAudioFailed = true;
	DestroyOpusDecoder();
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
			Dist = aethervale::lyra::PlanarDistanceXZ(PC->GetPredictedWirePosition().X, PC->GetPredictedWirePosition().Z, Lyra->GetLatestWirePosition().X, Lyra->GetLatestWirePosition().Z);
		}
		else if (LocalPawn)
		{
			// Actor locations are Unreal coordinates (Z-up, cm). Convert to wire (Y-up, m) and
			// measure the X/Z ground plane, as in the player-character path.
			const FVector P = LocalPawn->GetActorLocation();
			const FVector L = Lyra->GetActorLocation();
			const aethervale::WireVec3 PW = aethervale::FAethervaleCoords::UnrealToWirePos({P.X, P.Y, P.Z});
			const aethervale::WireVec3 LW = aethervale::FAethervaleCoords::UnrealToWirePos({L.X, L.Y, L.Z});
			Dist = aethervale::lyra::PlanarDistanceXZ(PW.x, PW.z, LW.x, LW.z);
		}
	}

	if (bBubblePending && Lyra)
	{
		ShowBubble(Lyra, PendingBubbleText);
		bBubblePending = false;
	}
	else if (Lyra && BubbleOwner.Get() == Lyra && IsBubbleVisible())
	{
		UpdateBubblePlacement(Lyra);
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
	DestroyOpusDecoder();
	Conversation.Reset();
}
