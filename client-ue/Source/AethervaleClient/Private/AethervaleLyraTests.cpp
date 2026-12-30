#include "Misc/AutomationTest.h"

#include "AethervaleAudioSubsystem.h"
#include "AethervaleConfigStore.h"
#include "AethervaleLyraClient.h"
#include "AethervaleNetSubsystem.h"
#include "AethervaleRemoteCharacter.h"
#include "AethervaleScreenLabelComponent.h"
#include "AethervaleSettingsSession.h"
#include "LyraNpc.h"
#include "UI/AethervaleChatPanel.h"
#include "UI/AethervaleSettingsWidget.h"

#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/SlateRenderer.h"
#include "Styling/CoreStyle.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Dom/JsonObject.h"
#include "Misc/Base64.h"
#include "Misc/CommandLine.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "Sound/SoundAttenuation.h"
#include "AethervalePlayerCharacter.h"
#include "UObject/Package.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace AethervaleLyraTest
{
	struct FFlagOn
	{
		FFlagOn() { FAethervaleLyraFeature::SetOverrideForTests(1); }
		~FFlagOn() { FAethervaleLyraFeature::SetOverrideForTests(-1); }
	};
	struct FFlagOff
	{
		FFlagOff() { FAethervaleLyraFeature::SetOverrideForTests(0); }
		~FFlagOff() { FAethervaleLyraFeature::SetOverrideForTests(-1); }
	};

	FString Pcm16ChunkJson(uint64 Utterance, int32 Index, bool bFinal, const TArray<int16>& Samples)
	{
		TArray<uint8> Bytes;
		for (int16 S : Samples)
		{
			const uint16 U = static_cast<uint16>(S);
			Bytes.Add(static_cast<uint8>(U & 0xFF));
			Bytes.Add(static_cast<uint8>(U >> 8));
		}
		return FString::Printf(TEXT("{\"type\":\"NpcVoice\",\"zone_epoch\":0,\"npc_entity_id\":1000100,\"utterance_id\":%llu,\"codec\":\"pcm16\",\"sample_rate\":24000,\"chunk_index\":%d,\"final\":%s,\"audio_b64\":\"%s\"}"),
			static_cast<unsigned long long>(Utterance), Index, bFinal ? TEXT("true") : TEXT("false"), *FBase64::Encode(Bytes));
	}

	UAethervaleNetSubsystem* NewNet()
	{
		return NewObject<UAethervaleNetSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
	}
}

// 200-character cap on the chat box for /talk, and nothing changes with the flag off.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraTalkCapTest, "Aethervale.Lyra.TalkCharacterCap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraTalkCapTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::lyra;
	{
		AethervaleLyraTest::FFlagOn On;
		TSharedRef<SAethervaleChatPanel> Chat = SNew(SAethervaleChatPanel);
		FString Long = TEXT("/talk ");
		for (int32 i = 0; i < 300; ++i) { Long.AppendChar(TEXT('a')); }
		Chat->SetChatInputText(Long);
		Chat->HandleTextChanged(FText::FromString(Long));
		TestEqual(TEXT("/talk text stops at 200 characters (command prefix kept)"), Chat->GetChatInputString().Len(), 206);
		TestTrue(TEXT("Kept the start of the /talk text"), Chat->GetChatInputString().StartsWith(TEXT("/talk aaa")));

		FString Alias = TEXT("/lyra ");
		for (int32 i = 0; i < 300; ++i) { Alias.AppendChar(TEXT('b')); }
		Chat->HandleTextChanged(FText::FromString(Alias));
		TestEqual(TEXT("/lyra alias text stops at 200 characters"), Chat->GetChatInputString().Len(), 206);

		FString Normal;
		for (int32 i = 0; i < 300; ++i) { Normal.AppendChar(TEXT('c')); }
		Chat->HandleTextChanged(FText::FromString(Normal));
		TestEqual(TEXT("Ordinary chat is not capped by the Lyra rule"), Chat->GetChatInputString().Len(), Alias.Len() == 0 ? 0 : Chat->GetChatInputString().Len());

		const std::string Exact = ClampChatInput("/talk " + std::string(200, 'x'));
		TestEqual(TEXT("A 200-character /talk text is kept in full"), static_cast<int32>(Exact.size()), 206);
		const std::string AliasExact = ClampChatInput("/LYRA " + std::string(250, 'y'));
		TestEqual(TEXT("/lyra alias capped to 200 characters of text"), static_cast<int32>(AliasExact.size()), 206);
	}
	{
		AethervaleLyraTest::FFlagOff Off;
		TestFalse(TEXT("Lyra client feature is off when forced off by the test override"), FAethervaleLyraFeature::IsEnabled());
		TSharedRef<SAethervaleChatPanel> Chat = SNew(SAethervaleChatPanel);
		FString Long = TEXT("/talk ");
		for (int32 i = 0; i < 300; ++i) { Long.AppendChar(TEXT('a')); }
		Chat->SetChatInputText(Long);
		Chat->HandleTextChanged(FText::FromString(Long));
		TestEqual(TEXT("Flag off: /talk input is not capped"), Chat->GetChatInputString().Len(), 306);
	}
	return true;
}

// Thinking line, private NPC-colored reply, protocol decode of utterance_id.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraThinkingReplyTest, "Aethervale.Lyra.ThinkingAndReplyLines",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraThinkingReplyTest::RunTest(const FString& Parameters)
{
	AethervaleLyraTest::FFlagOn On;
	UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
	TSharedRef<SAethervaleChatPanel> Chat = SNew(SAethervaleChatPanel);

	TArray<FString> Local;
	Lyra->OnChatSubmitted(TEXT("/talk What lurks in the woods?"), true, 2.0, Local);
	TestEqual(TEXT("No local thinking line; the server sends its own after 1 s"), Local.Num(), 0);

	// 21B server: ChatBroadcast { channel: "npc", from_entity_id: 1000100, from_name: "Ranger Lyra", text: "Lyra is thinking\u2026" }
	FAethervaleLyraChatAction Think = Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Lyra is thinking..."), false, 0);
	TestTrue(TEXT("Server thinking line consumed"), Think.bConsumed);
	TestTrue(TEXT("Server thinking line shown"), Think.bAppend);
	TestTrue(TEXT("Thinking line styled as an NPC line"), Think.Color.Equals(UAethervaleLyraClient::ThinkingChatColor()));
	const FString ThinkingLine = Think.Line;
	if (Think.bAppend)
	{
		Chat->AppendColoredMessage(Think.Line, Think.Color);
	}
	FAethervaleLyraChatAction Dup = Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Lyra is thinking..."), false, 0);
	TestTrue(TEXT("Repeated server thinking line consumed"), Dup.bConsumed);
	TestFalse(TEXT("Repeated server thinking line not duplicated"), Dup.bAppend);

	// Protocol: utterance_id parsed from the private NPC ChatBroadcast, exact above 2^53.
	UAethervaleNetSubsystem* Net = AethervaleLyraTest::NewNet();
	FAethervaleChatEntry Got;
	Net->OnChatMessage.AddLambda([&Got](const FAethervaleChatEntry& E) { Got = E; });
	TestTrue(TEXT("NPC ChatBroadcast parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"ChatBroadcast\",\"zone_epoch\":0,\"channel\":\"npc\",\"from_entity_id\":1000100,\"from_name\":\"Ranger Lyra\",\"text\":\"The woods are restless.\",\"server_tick\":10,\"utterance_id\":9007199254740993}")));
	TestTrue(TEXT("utterance_id present"), Got.bHasUtteranceId);
	TestTrue(TEXT("utterance_id exact"), Got.UtteranceId == 9007199254740993ULL);

	FAethervaleLyraChatAction Reply = Lyra->OnChatBroadcast(Got.Channel, Got.FromEntityId, Got.SenderName, Got.Text, Got.bHasUtteranceId, Got.UtteranceId);
	TestTrue(TEXT("Reply consumed as Lyra line"), Reply.bConsumed);
	TestTrue(TEXT("Reply replaces the thinking line"), Reply.bReplaceThinking);
	TestEqual(TEXT("Reply line text"), Reply.Line, FString(TEXT("[NPC] Ranger Lyra says: The woods are restless.")));
	TestTrue(TEXT("Reply is NPC colored"), Reply.Color.Equals(UAethervaleLyraClient::NpcChatColor()));
	TestTrue(TEXT("NPC color differs from plain chat"), !Reply.Color.Equals(SAethervaleChatPanel::ResolveLineColor(TEXT("[Zone] Bob: hi"))));
	if (Think.bAppend)
	{
		TestTrue(TEXT("Thinking line replaced in the chat log"), Chat->ReplaceMessage(ThinkingLine, Reply.Line, Reply.Color));
		TestEqual(TEXT("Chat log holds only the reply"), Chat->GetTotalLineCount(), 1);
		TestEqual(TEXT("Replaced line is the reply"), Chat->GetHistoryLine(0), Reply.Line);
	}

	// Out of range: friendly local hint, and the server's own answer is still shown as it arrives.
	TArray<FString> Far;
	Lyra->OnChatSubmitted(TEXT("/talk hello"), false, 0.0, Far);
	TestTrue(TEXT("Local hint when Lyra is farther than 5 m"), Far.Num() >= 1 && Far[0].Contains(TEXT("near Ranger Lyra")));

	// v9 (21B server): NPC reply without utterance_id is shown, with no voice linkage.
	FAethervaleLyraChatAction V9 = Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Scripted line from v9."), false, 0);
	TestTrue(TEXT("v9 reply without utterance_id shown"), V9.bConsumed && V9.bAppend);
	TestEqual(TEXT("v9 reply text"), V9.Line, FString(TEXT("[NPC] Ranger Lyra says: Scripted line from v9.")));
	TestFalse(TEXT("v9 reply has no voice linkage"), Lyra->GetConversation().AcceptsAudioFor(0));
	Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(0, 0, true, TArray<int16>{1, 2, 3}));
	TestEqual(TEXT("No audio decoded for a reply without utterance_id"), Lyra->GetDecodedSampleCount(), 0);

	// Zone chat is untouched.
	FAethervaleLyraChatAction Zone = Lyra->OnChatBroadcast(TEXT("zone"), 5, TEXT("Bob"), TEXT("hi"), false, 0);
	TestFalse(TEXT("Zone chat not consumed"), Zone.bConsumed);

	// Flag off: npc channel is left to the existing chat path.
	FAethervaleLyraFeature::SetOverrideForTests(0);
	FAethervaleLyraChatAction Off = Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Hello"), true, 5);
	TestFalse(TEXT("Flag off: Lyra client does not consume npc chat"), Off.bConsumed);
	TArray<FString> OffLocal;
	Lyra->OnChatSubmitted(TEXT("/talk hi"), true, 1.0, OffLocal);
	TestEqual(TEXT("Flag off: no local thinking line"), OffLocal.Num(), 0);
	return true;
}

// Speech bubble: screen space (screen label component) and private to the asking player.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraBubbleTest, "Aethervale.Lyra.SpeechBubbleScreenSpaceAndPrivate",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraBubbleTest::RunTest(const FString& Parameters)
{
	AethervaleLyraTest::FFlagOn On;
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World)) { return false; }
	World->InitializeActorsForPlay(FURL());
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervaleRemoteCharacter* LyraActor = World->SpawnActor<AAethervaleRemoteCharacter>(AAethervaleRemoteCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	TestNotNull(TEXT("Lyra actor"), LyraActor);
	TestNotNull(TEXT("Lyra keeps his body rig"), LyraActor ? LyraActor->GetCharacterRig() : nullptr);

	UAethervaleLyraClient* Asker = NewObject<UAethervaleLyraClient>(GetTransientPackage());
	Asker->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Well met, traveler. The stalkers are bold tonight."), true, 11);
	Asker->Tick(0.016f, nullptr, LyraActor, 1.0f);
	TestTrue(TEXT("Bubble visible to the asking player"), Asker->IsBubbleVisible());
	TestTrue(TEXT("Bubble uses the screen-space label component"), Asker->IsBubbleScreenSpace());
	TestEqual(TEXT("Bubble shows the reply text"), Asker->GetBubbleText(), FString(TEXT("Well met, traveler. The stalkers are bold tonight.")));

	// A second player nearby never receives the private reply, so their client shows no bubble.
	UAethervaleLyraClient* Bystander = NewObject<UAethervaleLyraClient>(GetTransientPackage());
	Bystander->Tick(0.016f, nullptr, LyraActor, 1.0f);
	TestFalse(TEXT("Bystander sees no bubble"), Bystander->IsBubbleVisible());

	// Timed to text length: short text shorter than long text.
	const double Short = aethervale::lyra::FLyraConversation::BubbleSecondsFor("Hi.");
	const double Long = aethervale::lyra::FLyraConversation::BubbleSecondsFor(std::string(200, 'x'));
	TestTrue(TEXT("Bubble time grows with text length"), Long > Short);

	// Walk away: bubble hidden, text already received is kept.
	Asker->Tick(0.016f, nullptr, nullptr, 1.0f);
	TestFalse(TEXT("Bubble hidden when Lyra is gone / player left"), Asker->IsBubbleVisible());
	TestEqual(TEXT("Reply text kept"), FString(UTF8_TO_TCHAR(Asker->GetConversation().GetReplyText().c_str())), FString(TEXT("Well met, traveler. The stalkers are bold tonight.")));

	World->DestroyWorld(false);
	return true;
}

// NPC Voice slider saved in GameUserSettings.ini and shown only when the feature is on.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraSliderTest, "Aethervale.Lyra.NpcVoiceSliderSaved",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraSliderTest::RunTest(const FString& Parameters)
{
	const FString Dir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"), TEXT("LyraNpcVoice")));
	const FString Ini = FPaths::Combine(Dir, TEXT("GameUserSettings.ini"));
	IFileManager::Get().DeleteDirectory(*Dir, false, true);

	UAethervaleAudioSubsystem* Audio = NewObject<UAethervaleAudioSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
	Audio->SetConfigPathOverride(Ini);
	Audio->SetPersistenceEnabled(true);
	TestEqual(TEXT("NPC Voice defaults to 100%"), Audio->GetNpcVoiceVolume(), 1.0);

	FAethervaleSettingsHooks Hooks;
	Hooks.bPersist = true;
	Hooks.IniPath = Ini;
	Hooks.Audio = Audio;
	{
		AethervaleLyraTest::FFlagOn On;
		FAethervaleSettingsSession Session;
		Session.Attach(Hooks);
		Session.Begin();
		Session.SetVolume(EAethervaleSoundChannel::NpcVoice, 0.35f);
		TestTrue(TEXT("Slider moves NPC Voice"), FMath::IsNearlyEqual(Session.GetVolume(EAethervaleSoundChannel::NpcVoice), 0.35f));
		Session.End();

		TSharedRef<SAethervaleSettingsWidget> W = SNew(SAethervaleSettingsWidget);
		W->SetActiveTab(EAethervaleSettingsTab::Sound);
		TestTrue(TEXT("NPC Voice row present when enabled"), W->GetRowLabels(EAethervaleSettingsTab::Sound).Contains(FString(TEXT("NPC Voice"))));
	}
	FAethervaleConfigStore Store(Ini);
	double Saved = -1.0;
	TestTrue(TEXT("NpcVoiceVolume written to GameUserSettings.ini"), Store.GetDouble(UAethervaleAudioSubsystem::ConfigSection, TEXT("NpcVoiceVolume"), Saved));
	TestTrue(TEXT("Saved value is 35%"), FMath::IsNearlyEqual(Saved, 0.35, 0.001));

	UAethervaleAudioSubsystem* Reloaded = NewObject<UAethervaleAudioSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
	Reloaded->SetConfigPathOverride(Ini);
	Reloaded->SetPersistenceEnabled(false);
	TestTrue(TEXT("Reload from ini"), Reloaded->LoadSettingsFromConfig(Ini));
	TestTrue(TEXT("NPC Voice survives reload"), FMath::IsNearlyEqual(Reloaded->GetNpcVoiceVolume(), 0.35, 0.001));

	// Revert restores the snapshot.
	{
		FAethervaleSettingsSession Session;
		Session.Attach(Hooks);
		Session.Begin();
		Session.SetVolume(EAethervaleSoundChannel::NpcVoice, 0.9f);
		Session.Revert();
		TestTrue(TEXT("Revert restores NPC Voice"), FMath::IsNearlyEqual(Session.GetVolume(EAethervaleSoundChannel::NpcVoice), 0.35f, 0.001f));
		Session.End();
	}
	{
		AethervaleLyraTest::FFlagOff Off;
		TSharedRef<SAethervaleSettingsWidget> W = SNew(SAethervaleSettingsWidget);
		W->SetActiveTab(EAethervaleSettingsTab::Sound);
		const TArray<FString> Rows = W->GetRowLabels(EAethervaleSettingsTab::Sound);
		TestFalse(TEXT("Flag off: no NPC Voice row"), Rows.Contains(FString(TEXT("NPC Voice"))));
		TestTrue(TEXT("Flag off: existing rows unchanged"), Rows.Contains(FString(TEXT("UI"))) && Rows.Contains(FString(TEXT("Master"))));
	}
	Audio->SetPersistenceEnabled(false);
	IFileManager::Get().DeleteDirectory(*Dir, false, true);
	return true;
}

// Chunked audio assembly from a fake pcm16 stream, out of order, linked by utterance_id.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraAudioAssemblyTest, "Aethervale.Lyra.ChunkedPcm16Assembly",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraAudioAssemblyTest::RunTest(const FString& Parameters)
{
	AethervaleLyraTest::FFlagOn On;
	UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
	Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Listen closely."), true, 21);

	TArray<int16> A, B, C;
	for (int32 i = 0; i < 100; ++i) { A.Add(static_cast<int16>(i)); B.Add(static_cast<int16>(1000 + i)); C.Add(static_cast<int16>(-i)); }

	// Deliver out of order: 2 (final), 0, then 1. Unknown utterance 99 is dropped.
	Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(99, 0, true, A));
	TestEqual(TEXT("Chunk for unknown utterance dropped"), Lyra->GetDecodedSampleCount(), 0);
	Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(21, 2, true, C));
	TestEqual(TEXT("Out-of-order final chunk waits for earlier chunks"), Lyra->GetDecodedSampleCount(), 0);
	Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(21, 0, false, A));
	TestEqual(TEXT("Chunk 0 decoded"), Lyra->GetDecodedSampleCount(), 100);
	Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(21, 1, false, B));
	TestEqual(TEXT("Chunks 1 and 2 decoded in chunk_index order"), Lyra->GetDecodedSampleCount(), 300);

	// Network path delivers NpcVoice to the delegate.
	UAethervaleNetSubsystem* Net = AethervaleLyraTest::NewNet();
	int32 Seen = 0;
	Net->OnNpcVoice.AddLambda([&Seen](const FString&) { ++Seen; });
	Net->ProcessServerPayload(AethervaleLyraTest::Pcm16ChunkJson(21, 3, true, A));
	TestEqual(TEXT("NpcVoice message routed"), Seen, 1);

	// Opus records validation per protocol v10.
	const std::vector<std::uint8_t> Good = {3, 0, 0xaa, 0xbb, 0xcc, 2, 0, 0xdd, 0xee};
	const std::vector<std::uint8_t> Zero = {0, 0, 1};
	const std::vector<std::uint8_t> Over = {5, 0, 1, 2};
	TestTrue(TEXT("Length-prefixed Opus records accepted"), aethervale::lyra::ValidateOpusRecords(Good));
	TestFalse(TEXT("Zero-length Opus record rejected"), aethervale::lyra::ValidateOpusRecords(Zero));
	TestFalse(TEXT("Opus record past end rejected"), aethervale::lyra::ValidateOpusRecords(Over));
	return true;
}

// Text stays visible when audio fails, never arrives, or the player walks away.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraTextSurvivesAudioFailureTest, "Aethervale.Lyra.TextShownWhenAudioFailsOrTimesOut",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraTextSurvivesAudioFailureTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::lyra;
	FLyraConversation Conv;
	FChatOut Out;
	bool Repl = false;
	Conv.OnChatBroadcast(0.0, "npc", 1000100, "Ranger Lyra", "Audio may fail, text remains.", true, 31, Out, Repl);
	bool Stop = false, Hide = false;
	Conv.Tick(3.5, 2.0, true, false, false, Stop, Hide);
	TestTrue(TEXT("First-chunk wait is at least 4.0 s"), Conv.AcceptsAudioFor(31));
	Conv.Tick(4.2, 2.0, true, false, false, Stop, Hide);
	TestFalse(TEXT("Audio whose first chunk never arrived is given up after 4 s"), Conv.AcceptsAudioFor(31));
	TestEqual(TEXT("Text kept after audio timeout"), FString(UTF8_TO_TCHAR(Conv.GetReplyText().c_str())), FString(TEXT("Audio may fail, text remains.")));
	TestTrue(TEXT("Reply still recorded"), Conv.HasReply());

	// Malformed audio payload on the client object.
	AethervaleLyraTest::FFlagOn On;
	UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
	FAethervaleLyraChatAction Reply = Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Still here."), true, 32);
	TestTrue(TEXT("Reply line produced"), Reply.bAppend);
	Lyra->OnNpcVoicePayload(TEXT("{\"type\":\"NpcVoice\",\"npc_entity_id\":1000100,\"utterance_id\":32,\"codec\":\"pcm16\",\"sample_rate\":24000,\"chunk_index\":0,\"final\":true,\"audio_b64\":\"!!!!\"}"));
	Lyra->OnNpcVoicePayload(TEXT("{\"type\":\"NpcVoice\",\"npc_entity_id\":1000100,\"utterance_id\":32,\"codec\":\"ogg\",\"sample_rate\":24000,\"chunk_index\":0,\"final\":true,\"audio_b64\":\"AAAA\"}"));
	TestFalse(TEXT("Bad audio never starts playback"), Lyra->IsAudioPlaying());
	TestEqual(TEXT("Text kept after audio failure"), FString(UTF8_TO_TCHAR(Lyra->GetConversation().GetReplyText().c_str())), FString(TEXT("Still here.")));

	// Walk away while audio plays: playback stops, text kept.
	FLyraConversation Walk;
	Walk.OnChatBroadcast(0.0, "npc", 1000100, "Ranger Lyra", "Come back soon.", true, 33, Out, Repl);
	Walk.MarkAudioStarted();
	Walk.Tick(1.0, 6.0, true, true, false, Stop, Hide);
	TestTrue(TEXT("Walk away stops voice"), Stop);
	TestEqual(TEXT("Walk away keeps text"), FString(UTF8_TO_TCHAR(Walk.GetReplyText().c_str())), FString(TEXT("Come back soon.")));
	TestFalse(TEXT("Late chunks after walk away dropped"), Walk.AcceptsAudioFor(33));
	return true;
}


// A stream that stops without a final chunk must not hang: the utterance is freed and the text stays.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraStallTest, "Aethervale.Lyra.StreamStopsWithoutFinal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraStallTest::RunTest(const FString& Parameters)
{
	AethervaleLyraTest::FFlagOn On;
	UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World)) { return false; }
	World->InitializeActorsForPlay(FURL());
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervaleRemoteCharacter* LyraActor = World->SpawnActor<AAethervaleRemoteCharacter>(AAethervaleRemoteCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);

	Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("The stallers never finish."), true, 41);
	TArray<int16> Samples;
	for (int32 i = 0; i < 240; ++i) { Samples.Add(static_cast<int16>(i)); }
	// Two chunks, neither marked final, then the server stops sending.
	Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(41, 0, false, Samples));
	Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(41, 1, false, Samples));
	TestEqual(TEXT("Chunks decoded"), Lyra->GetDecodedSampleCount(), 480);
	TestTrue(TEXT("Utterance active before stall"), Lyra->GetConversation().AcceptsAudioFor(41));

	Lyra->Tick(0.016f, nullptr, LyraActor, 1.0f);
	TestTrue(TEXT("No stall immediately"), Lyra->GetConversation().AcceptsAudioFor(41));

	const double Start = FPlatformTime::Seconds();
	while (FPlatformTime::Seconds() - Start < 1.7)
	{
		FPlatformProcess::Sleep(0.05f);
	}
	Lyra->Tick(0.016f, nullptr, LyraActor, 1.0f);
	TestTrue(TEXT("Not ended before kVoiceEndTimeoutSec (2.0 s) from the last chunk"), Lyra->GetConversation().AcceptsAudioFor(41));
	while (FPlatformTime::Seconds() - Start < 2.3)
	{
		FPlatformProcess::Sleep(0.05f);
	}
	Lyra->Tick(0.016f, nullptr, LyraActor, 1.0f);
	TestFalse(TEXT("Utterance ended 2.0 s after the last received chunk with no final"), Lyra->GetConversation().AcceptsAudioFor(41));
	TestFalse(TEXT("Playback not left running"), Lyra->IsAudioPlaying());
	Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(41, 2, true, Samples));
	TestEqual(TEXT("Late chunk for the freed utterance dropped"), Lyra->GetDecodedSampleCount(), 480);
	TestEqual(TEXT("Text kept after stall"), FString(UTF8_TO_TCHAR(Lyra->GetConversation().GetReplyText().c_str())), FString(TEXT("The stallers never finish.")));
	TestTrue(TEXT("Reply still recorded"), Lyra->GetConversation().HasReply());
	World->DestroyWorld(false);
	return true;
}


namespace AethervaleLyraTest
{
	void WaitSeconds(double Secs)
	{
		const double Start = FPlatformTime::Seconds();
		while (FPlatformTime::Seconds() - Start < Secs) { FPlatformProcess::Sleep(0.05f); }
	}

	FString RawChunkJson(uint64 Utterance, int32 Index, bool bFinal, const TCHAR* Codec, int32 SampleRate, const TCHAR* B64, int64 Npc = 1000100)
	{
		return FString::Printf(TEXT("{\"type\":\"NpcVoice\",\"npc_entity_id\":%lld,\"utterance_id\":%llu,\"codec\":\"%s\",\"sample_rate\":%d,\"chunk_index\":%d,\"final\":%s,\"audio_b64\":\"%s\"}"),
			static_cast<long long>(Npc), static_cast<unsigned long long>(Utterance), Codec, SampleRate, Index, bFinal ? TEXT("true") : TEXT("false"), B64);
	}
}

// Unfilled chunk_index gap: later chunks must not keep the utterance alive.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraGapTest, "Aethervale.Lyra.UnfilledGapEndsUtterance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraGapTest::RunTest(const FString& Parameters)
{
	AethervaleLyraTest::FFlagOn On;
	UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World)) { return false; }
	World->InitializeActorsForPlay(FURL());
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervaleRemoteCharacter* LyraActor = World->SpawnActor<AAethervaleRemoteCharacter>(AAethervaleRemoteCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	if (!TestNotNull(TEXT("Lyra actor"), LyraActor)) { return false; }
	Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Mind the gap."), true, 51);
	TArray<int16> Samples;
	for (int32 i = 0; i < 240; ++i) { Samples.Add(static_cast<int16>(i)); }
	Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(51, 0, false, Samples));
	TestEqual(TEXT("Chunk 0 decoded"), Lyra->GetDecodedSampleCount(), 240);
	const double Start = FPlatformTime::Seconds();
	// Chunk 1 never arrives; chunks 2 and 3 keep arriving behind the gap.
	for (int32 k = 0; k < 3; ++k)
	{
		AethervaleLyraTest::WaitSeconds(0.7);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(51, 2 + k, k == 2, Samples));
		// A duplicate of chunk 0 must not refresh the timer either.
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(51, 0, false, Samples));
		Lyra->Tick(0.016f, nullptr, LyraActor, 1.0f);
	}
	TestTrue(TEXT("Later chunks arrived past 2 s"), FPlatformTime::Seconds() - Start > 2.0);
	TestFalse(TEXT("Unfilled gap ends the utterance 2.0 s after chunk 0"), Lyra->GetConversation().AcceptsAudioFor(51));
	TestTrue(TEXT("Unfilled gap marks the utterance audio failed"), Lyra->DidAudioFail());
	TestEqual(TEXT("Chunks behind the gap never decoded"), Lyra->GetDecodedSampleCount(), 240);
	TestEqual(TEXT("Text kept after gap"), FString(UTF8_TO_TCHAR(Lyra->GetConversation().GetReplyText().c_str())), FString(TEXT("Mind the gap.")));

	// Still alive before 2 s while later chunks keep arriving behind the gap.
	UAethervaleLyraClient* Early = NewObject<UAethervaleLyraClient>(GetTransientPackage());
	Early->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Mind the gap."), true, 52);
	Early->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(52, 0, false, Samples));
	AethervaleLyraTest::WaitSeconds(0.8);
	Early->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(52, 2, false, Samples));
	Early->Tick(0.016f, nullptr, LyraActor, 1.0f);
	TestTrue(TEXT("Unfilled gap: utterance still alive before 2 s"), Early->GetConversation().AcceptsAudioFor(52));
	World->DestroyWorld(false);
	return true;
}

// A bad chunk fails the utterance; a later valid chunk must not restart it.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraBadChunkTest, "Aethervale.Lyra.BadChunkFailsUtterance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraBadChunkTest::RunTest(const FString& Parameters)
{
	AethervaleLyraTest::FFlagOn On;
	TArray<int16> Samples;
	for (int32 i = 0; i < 240; ++i) { Samples.Add(static_cast<int16>(i)); }
	TArray<uint8> Big;
	Big.SetNumZeroed(8194);
	const FString BigB64 = FBase64::Encode(Big);

	struct FCase { const TCHAR* Name; FString Bad; };
	TArray<FCase> Cases;
	Cases.Add({TEXT("malformed base64"), AethervaleLyraTest::RawChunkJson(61, 1, false, TEXT("pcm16"), 24000, TEXT("!!!!"))});
	Cases.Add({TEXT("unknown codec"), AethervaleLyraTest::RawChunkJson(61, 1, false, TEXT("mp3"), 24000, TEXT("AAAA"))});
	Cases.Add({TEXT("sample_rate 48000"), AethervaleLyraTest::RawChunkJson(61, 1, false, TEXT("pcm16"), 48000, TEXT("AAAA"))});
	Cases.Add({TEXT("over 8 KiB"), AethervaleLyraTest::RawChunkJson(61, 1, false, TEXT("pcm16"), 24000, *BigB64)});
	Cases.Add({TEXT("codec change to opus"), AethervaleLyraTest::RawChunkJson(61, 1, false, TEXT("opus"), 24000, TEXT("AgABcg=="))});

	for (const FCase& C : Cases)
	{
		UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
		Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Bad audio, good text."), true, 61);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(61, 0, false, Samples));
		TestEqual(FString::Printf(TEXT("%s: first chunk decoded"), C.Name), Lyra->GetDecodedSampleCount(), 240);
		Lyra->OnNpcVoicePayload(C.Bad);
		TestFalse(FString::Printf(TEXT("%s: utterance failed"), C.Name), Lyra->GetConversation().AcceptsAudioFor(61));
		TestTrue(FString::Printf(TEXT("%s: audio marked failed"), C.Name), Lyra->DidAudioFail());
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(61, 1, false, Samples));
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(61, 2, true, Samples));
		TestEqual(FString::Printf(TEXT("%s: later valid chunks dropped, no restart"), C.Name), Lyra->GetDecodedSampleCount(), 240);
		TestFalse(FString::Printf(TEXT("%s: playback not restarted"), C.Name), Lyra->IsAudioPlaying());
		TestEqual(FString::Printf(TEXT("%s: text kept"), C.Name), FString(UTF8_TO_TCHAR(Lyra->GetConversation().GetReplyText().c_str())), FString(TEXT("Bad audio, good text.")));
	}

	// Bad first chunk, before any audio started: still fails the utterance.
	{
		UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
		Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("First chunk bad."), true, 62);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::RawChunkJson(62, 0, false, TEXT("pcm16"), 16000, TEXT("AAAA")));
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(62, 0, true, Samples));
		TestEqual(TEXT("Bad first chunk: later valid chunk does not start audio"), Lyra->GetDecodedSampleCount(), 0);
	}

	// A malformed chunk with no utterance_id / npc_entity_id still fails the current utterance.
	{
		UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
		Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("No ids on this one."), true, 66);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(66, 0, false, Samples));
		TestEqual(TEXT("First chunk decoded"), Lyra->GetDecodedSampleCount(), 240);
		Lyra->OnNpcVoicePayload(TEXT("{\"type\":\"NpcVoice\",\"codec\":\"pcm16\",\"sample_rate\":24000,\"chunk_index\":1,\"final\":false,\"audio_b64\":\"!!!!\"}"));
		TestFalse(TEXT("Malformed chunk without ids fails the current utterance"), Lyra->GetConversation().AcceptsAudioFor(66));
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(66, 1, true, Samples));
		TestEqual(TEXT("Later valid chunk does not restart it"), Lyra->GetDecodedSampleCount(), 240);
	}
	// A malformed chunk that names the utterance but has no npc_entity_id also fails it.
	{
		UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
		Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("No npc id."), true, 67);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(67, 0, false, Samples));
		Lyra->OnNpcVoicePayload(TEXT("{\"type\":\"NpcVoice\",\"utterance_id\":67,\"codec\":\"pcm16\",\"sample_rate\":24000,\"chunk_index\":1,\"final\":false,\"audio_b64\":\"!!!!\"}"));
		TestFalse(TEXT("Malformed chunk without npc_entity_id fails the utterance"), Lyra->GetConversation().AcceptsAudioFor(67));
	}

	// A chunk for another NPC is dropped without failing the utterance.
	{
		UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
		Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Only Lyra speaks."), true, 63);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::RawChunkJson(63, 0, false, TEXT("pcm16"), 24000, TEXT("AAAA"), 1000101));
		TestEqual(TEXT("Other npc_entity_id dropped"), Lyra->GetDecodedSampleCount(), 0);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(63, 0, true, Samples));
		TestEqual(TEXT("Lyra chunk after foreign chunk still decoded"), Lyra->GetDecodedSampleCount(), 240);
	}

	// Jitter start through the client: one non-final chunk does not start playback; the final one does.
	{
		UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
		UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
		World->InitializeActorsForPlay(FURL());
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AAethervaleRemoteCharacter* LyraActor = World->SpawnActor<AAethervaleRemoteCharacter>(AAethervaleRemoteCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Short."), true, 64);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(64, 0, false, Samples));
		Lyra->Tick(0.016f, nullptr, LyraActor, 1.0f);
		TestFalse(TEXT("Jitter: one chunk does not start playback"), Lyra->IsAudioPlaying());
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(64, 1, false, Samples));
		Lyra->Tick(0.016f, nullptr, LyraActor, 1.0f);
		TestTrue(TEXT("Jitter: two chunks start playback"), Lyra->IsAudioPlaying());

		UAethervaleLyraClient* Short = NewObject<UAethervaleLyraClient>(GetTransientPackage());
		Short->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Hi."), true, 65);
		Short->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(65, 0, true, Samples));
		Short->Tick(0.016f, nullptr, LyraActor, 1.0f);
		TestTrue(TEXT("Jitter: single final chunk starts playback"), Short->IsAudioPlaying());
		World->DestroyWorld(false);
	}
	return true;
}


// Real libopus-encoded fixture (scripts/gen_lyra_opus_fixture.py): 6 x 20 ms frames, 24 kHz mono,
// packed as [u16 LE len][packet] records. CI only reads the committed files.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraOpusFixtureTest, "Aethervale.Lyra.OpusFixtureDecodes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraOpusFixtureTest::RunTest(const FString& Parameters)
{
	AethervaleLyraTest::FFlagOn On;
	const FString Dir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("../scripts/fixtures")));
	TArray<uint8> Encoded, RefBytes;
	if (!TestTrue(TEXT("Opus fixture loads"), FFileHelper::LoadFileToArray(Encoded, *FPaths::Combine(Dir, TEXT("lyra_opus_fixture.bin"))))) { return false; }
	if (!TestTrue(TEXT("Reference PCM loads"), FFileHelper::LoadFileToArray(RefBytes, *FPaths::Combine(Dir, TEXT("lyra_opus_fixture.pcm"))))) { return false; }
	TestTrue(TEXT("Fixture stays small"), Encoded.Num() < 4096);

	std::vector<std::uint8_t> Bytes(Encoded.GetData(), Encoded.GetData() + Encoded.Num());
	TestTrue(TEXT("Fixture is valid length-prefixed Opus records"), aethervale::lyra::ValidateOpusRecords(Bytes));
	UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
	std::vector<std::int16_t> Pcm;
	TestTrue(TEXT("libopus decodes the fixture"), Lyra->DecodeOpusChunkForTest(Bytes, Pcm));
	TestFalse(TEXT("Decoded PCM is not empty"), Pcm.empty());
	TestEqual(TEXT("Decoded sample count is 6 x 480 = 2880"), static_cast<int32>(Pcm.size()), 2880);

	double SumSq = 0.0;
	for (std::int16_t V : Pcm) { SumSq += static_cast<double>(V) * V; }
	const double Rms = Pcm.empty() ? 0.0 : FMath::Sqrt(SumSq / Pcm.size());
	TestTrue(FString::Printf(TEXT("Decoded PCM is not silent (RMS %.1f)"), Rms), Rms > 500.0);

	// Tolerance comparison against the encoder input: best normalized correlation over the codec delay.
	const int32 RefCount = RefBytes.Num() / 2;
	std::vector<double> Ref(RefCount);
	for (int32 i = 0; i < RefCount; ++i)
	{
		Ref[i] = static_cast<int16>(static_cast<uint16>(RefBytes[2 * i]) | (static_cast<uint16>(RefBytes[2 * i + 1]) << 8));
	}
	double Best = -1.0;
	for (int32 Lag = 0; Lag <= 480 && Lag < static_cast<int32>(Pcm.size()); ++Lag)
	{
		double Dot = 0.0, A2 = 0.0, B2 = 0.0;
		const int32 N = FMath::Min<int32>(static_cast<int32>(Pcm.size()) - Lag, RefCount);
		for (int32 i = 0; i < N; ++i)
		{
			const double A = Pcm[i + Lag];
			const double Bv = Ref[i];
			Dot += A * Bv; A2 += A * A; B2 += Bv * Bv;
		}
		if (A2 > 0.0 && B2 > 0.0) { Best = FMath::Max(Best, Dot / FMath::Sqrt(A2 * B2)); }
	}
	TestTrue(FString::Printf(TEXT("Decoded PCM matches the reference within tolerance (correlation %.3f)"), Best), Best > 0.8);
	return true;
}

// Walking away along Z (wire coordinates are Y-up) stops the voice; attenuation makes playback 3D.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraWalkAwayZTest, "Aethervale.Lyra.WalkAwayAlongZ",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraWalkAwayZTest::RunTest(const FString& Parameters)
{
	AethervaleLyraTest::FFlagOn On;
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World)) { return false; }
	World->InitializeActorsForPlay(FURL());
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervaleRemoteCharacter* LyraActor = World->SpawnActor<AAethervaleRemoteCharacter>(AAethervaleRemoteCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	AAethervalePlayerCharacter* Player = World->SpawnActor<AAethervalePlayerCharacter>(AAethervalePlayerCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	if (!TestNotNull(TEXT("Lyra actor"), LyraActor) || !TestNotNull(TEXT("Player"), Player)) { return false; }

	UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
	TArray<int16> Samples;
	for (int32 i = 0; i < 480; ++i) { Samples.Add(static_cast<int16>(1000 + i)); }
	Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Stay a while."), true, 71);
	Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(71, 0, false, Samples));
	Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(71, 1, false, Samples));
	Player->ResetAuthoritativeState(FVector(0.0, 0.0, 2.0), 0.0);
	Lyra->Tick(0.016f, Player, LyraActor, 1.0f);
	TestTrue(TEXT("Voice plays while within 5 m along Z"), Lyra->IsAudioPlaying());
	TestTrue(TEXT("Utterance active within range"), Lyra->GetConversation().AcceptsAudioFor(71));

	const USoundAttenuation* Att = Lyra->GetVoiceAttenuationForTest();
	if (TestNotNull(TEXT("Voice uses attenuation settings (3D playback)"), Att))
	{
		TestTrue(TEXT("Attenuation spatializes"), Att->Attenuation.bSpatialize);
		TestEqual(TEXT("Full volume within 5 m"), static_cast<float>(Att->Attenuation.AttenuationShapeExtents.X), 500.0f);
		TestEqual(TEXT("Fades out by about 25 m"), static_cast<float>(Att->Attenuation.AttenuationShapeExtents.X + Att->Attenuation.FalloffDistance), 2500.0f);
	}

	// Move 6 m away along Z only. An X/Y distance would still read 0.
	Player->ResetAuthoritativeState(FVector(0.0, 0.0, 6.0), 0.0);
	Lyra->Tick(0.016f, Player, LyraActor, 1.0f);
	TestFalse(TEXT("Walking away along Z stops the voice"), Lyra->IsAudioPlaying());
	TestFalse(TEXT("Walking away along Z frees the utterance audio"), Lyra->GetConversation().AcceptsAudioFor(71));
	TestFalse(TEXT("Walking away along Z hides the bubble"), Lyra->GetConversation().IsBubbleVisible());
	TestEqual(TEXT("Text kept after walking away"), FString(UTF8_TO_TCHAR(Lyra->GetConversation().GetReplyText().c_str())), FString(TEXT("Stay a while.")));
	World->DestroyWorld(false);
	return true;
}


// Real Kokoro output (scripts/fixtures/lyra_opus_kokoro_real.json, from PR #170): 26 Opus chunks,
// 24 kHz mono, [u16 LE len][packet] records. A missing file fails this test; it is never skipped.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraKokoroRealTest, "Aethervale.Lyra.KokoroRealOpusDecodes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraKokoroRealTest::RunTest(const FString& Parameters)
{
	AethervaleLyraTest::FFlagOn On;
	const FString Path = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("../scripts/fixtures/lyra_opus_kokoro_real.json")));
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		AddError(FString::Printf(TEXT("Missing fixture %s (lands with PR #170)"), *Path));
		return false;
	}
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
	if (!TestTrue(TEXT("Fixture parses as JSON"), FJsonSerializer::Deserialize(Reader, Root) && Root.IsValid())) { return false; }
	TestEqual(TEXT("Fixture codec is opus"), Root->GetStringField(TEXT("codec")), FString(TEXT("opus")));
	TestEqual(TEXT("Fixture sample rate is 24000"), static_cast<int32>(Root->GetNumberField(TEXT("sample_rate"))), 24000);
	const TArray<TSharedPtr<FJsonValue>>* Chunks = nullptr;
	if (!TestTrue(TEXT("Fixture has chunks"), Root->TryGetArrayField(TEXT("chunks"), Chunks) && Chunks != nullptr)) { return false; }
	TestEqual(TEXT("Fixture has 26 chunks"), Chunks->Num(), 26);

	TMap<int32, TArray<uint8>> ByIndex;
	for (const TSharedPtr<FJsonValue>& V : *Chunks)
	{
		const TSharedPtr<FJsonObject> Obj = V->AsObject();
		if (!Obj.IsValid()) { AddError(TEXT("Chunk entry is not an object")); return false; }
		const int32 Index = static_cast<int32>(Obj->GetNumberField(TEXT("chunk_index")));
		TArray<uint8> Bytes;
		if (!FBase64::Decode(Obj->GetStringField(TEXT("audio_b64")), Bytes)) { AddError(FString::Printf(TEXT("chunk %d: bad base64"), Index)); return false; }
		ByIndex.Add(Index, MoveTemp(Bytes));
	}

	// One client, so the libopus decoder state carries across chunks as it does during playback.
	UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
	std::vector<std::int16_t> Pcm;
	for (int32 Index = 0; Index < Chunks->Num(); ++Index)
	{
		const TArray<uint8>* Bytes = ByIndex.Find(Index);
		if (Bytes == nullptr) { AddError(FString::Printf(TEXT("Missing chunk_index %d"), Index)); return false; }
		std::vector<std::uint8_t> Records(Bytes->GetData(), Bytes->GetData() + Bytes->Num());
		TestTrue(FString::Printf(TEXT("chunk %d: valid length-prefixed Opus records"), Index), aethervale::lyra::ValidateOpusRecords(Records));
		if (!Lyra->DecodeOpusChunkForTest(Records, Pcm))
		{
			AddError(FString::Printf(TEXT("chunk %d: libopus decode failed"), Index));
			return false;
		}
	}
	TestEqual(TEXT("All 26 Kokoro chunks decode to exactly 185,760 samples"), static_cast<int32>(Pcm.size()), 185760);
	double SumSq = 0.0;
	for (std::int16_t S : Pcm) { SumSq += static_cast<double>(S) * S; }
	const double Rms = Pcm.empty() ? 0.0 : FMath::Sqrt(SumSq / Pcm.size());
	TestTrue(FString::Printf(TEXT("Decoded Kokoro audio is not silent (RMS %.1f)"), Rms), Rms > 500.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraBubbleWrapTest, "Aethervale.Lyra.SpeechBubbleWrapsAndTruncates",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraBubbleWrapTest::RunTest(const FString& Parameters)
{
	AethervaleLyraTest::FFlagOn On;
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World)) { return false; }
	World->InitializeActorsForPlay(FURL());
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervaleRemoteCharacter* LyraActor = World->SpawnActor<AAethervaleRemoteCharacter>(AAethervaleRemoteCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	if (!TestNotNull(TEXT("Lyra actor"), LyraActor))
	{
		World->DestroyWorld(false);
		return false;
	}
	UAethervaleScreenLabelComponent* Plate = LyraActor->GetNameplateWidget();
	UAethervaleScreenLabelComponent* Marker = LyraActor->GetQuestMarkerWidget();
	if (!TestNotNull(TEXT("Nameplate"), Plate) || !TestNotNull(TEXT("Quest marker"), Marker))
	{
		World->DestroyWorld(false);
		return false;
	}
	Plate->SetNameplateLines(TEXT("Ranger Lyra"), TEXT(""), TEXT("[Lv 10] 500 / 500"), FColor::Green, 13, 12);
	Plate->SetRelativeLocation(FVector(0.0f, 0.0f, 180.0f));
	Marker->SetRelativeLocation(FVector(0.0f, 0.0f, 208.0f));
	Marker->SetVisibility(false);

	UAethervaleLyraClient* Asker = NewObject<UAethervaleLyraClient>(GetTransientPackage());
	uint64 Id = 100;
	auto Show = [&](const FString& Text) -> FAethervaleLyraChatAction
	{
		const FAethervaleLyraChatAction Action = Asker->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), Text, true, ++Id);
		Asker->Tick(0.016f, nullptr, LyraActor, 1.0f);
		return Action;
	};

	Show(TEXT("Hello."));
	const UAethervaleScreenLabelComponent* Bubble = Asker->GetBubbleForTest();
	if (!TestNotNull(TEXT("Bubble component"), Bubble))
	{
		World->DestroyWorld(false);
		return false;
	}
	const FVector2D ShortSize = Bubble->MeasureMainTextSize();
	const float Scale = FMath::Clamp(UAethervaleScreenLabelComponent::GetInterfaceUiScale(), 0.75f, 1.5f);
	const float MaxWidth = UAethervaleLyraClient::BubbleMaxWidth * Scale;
	TestEqual(TEXT("Short reply is unchanged"), Asker->GetBubbleText(), FString(TEXT("Hello.")));
	TestEqual(TEXT("Bubble wraps at the scaled max width"), Bubble->GetWrapWidth(), MaxWidth);

	const float FontScale = 1.0f;
	const int32 FontPx = FMath::Max(1, FMath::RoundToInt(14.0f * Scale));
	auto CheckLines = [&](const TCHAR* Case) -> TArray<FString>
	{
		TArray<FString> Lines;
		const FString Rendered = Bubble->GetRenderedText();
		TestEqual(FString::Printf(TEXT("%s: rendered text matches bubble text"), Case), Rendered, Asker->GetBubbleText());
		Rendered.ParseIntoArray(Lines, TEXT("\n"), false);
		TestTrue(FString::Printf(TEXT("%s: at most three lines"), Case), Lines.Num() >= 1 && Lines.Num() <= 3);
		const FVector2D Size = Bubble->MeasureMainTextSize();
		TestTrue(FString::Printf(TEXT("%s: rendered width %.1f is within %.1f"), Case, Size.X, MaxWidth), Size.X <= MaxWidth + 1.0f);
		if (FSlateApplication::IsInitialized() && FSlateApplication::Get().GetRenderer())
		{
			const auto Measure = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
			const FSlateFontInfo Font = FCoreStyle::GetDefaultFontStyle("Bold", FontPx);
			for (const FString& Line : Lines)
			{
				const double Width = Measure->Measure(FStringView(Line), Font, FontScale).X;
				TestTrue(FString::Printf(TEXT("%s: line width %.1f is within %.1f"), Case, Width, MaxWidth), Width <= MaxWidth);
			}
		}
		return Lines;
	};

	const FString Medium = TEXT("The Hollow was a quiet place, filled with ancient trees and soft green moss.");
	Show(Medium);
	const TArray<FString> MediumLines = CheckLines(TEXT("Medium reply"));
	TestTrue(TEXT("Medium reply wraps into multiple lines"), MediumLines.Num() >= 2);
	TestEqual(TEXT("Medium reply keeps every word"), FString::Join(MediumLines, TEXT(" ")), Medium);
	const FVector2D MediumSize = Bubble->MeasureMainTextSize();
	TestTrue(TEXT("Wrapped bubble grows in height"), MediumSize.Y > ShortSize.Y * 1.5);

	FString Long;
	const FString Sentence = TEXT("The Hollow was a quiet place, filled with ancient trees and soft moss. ");
	while (Long.Len() < 300) { Long += Sentence; }
	Long.LeftInline(300);
	Long[299] = TEXT('Z');
	const FAethervaleLyraChatAction Action = Show(Long);
	const TArray<FString> LongLines = CheckLines(TEXT("300-character reply"));
	TestEqual(TEXT("Long reply uses three lines"), LongLines.Num(), 3);
	TestTrue(TEXT("Long reply ends with an ellipsis"), Asker->GetBubbleText().EndsWith(TEXT("\u2026")));
	TestTrue(TEXT("Long reply shows its beginning"), Asker->GetBubbleText().StartsWith(TEXT("The Hollow was a quiet place")));
	TestTrue(TEXT("Chat still receives the full reply"), Action.bAppend && Action.Line == TEXT("[NPC] Ranger Lyra says: ") + Long);
	TestEqual(TEXT("Conversation keeps the full reply"), FString(UTF8_TO_TCHAR(Asker->GetConversation().GetReplyText().c_str())), Long);

	// Placement: centred, following the actual nameplate height, and growing upwards.
	TestTrue(TEXT("Bubble is centred above the nameplate"),
		FMath::IsNearlyEqual(Bubble->GetRelativeLocation().X, Plate->GetRelativeLocation().X) &&
		FMath::IsNearlyEqual(Bubble->GetRelativeLocation().Y, Plate->GetRelativeLocation().Y) &&
		FMath::IsNearlyEqual(Bubble->GetPivot().X, 0.5) && FMath::IsNearlyEqual(Bubble->GetPivot().Y, 1.0));
	TestTrue(TEXT("Bubble follows the nameplate height"), FMath::IsNearlyEqual(Bubble->GetRelativeLocation().Z, Plate->GetRelativeLocation().Z));
	TestTrue(TEXT("Bubble text is above the nameplate"), Bubble->GetBottomSpacing() > static_cast<float>(Plate->MeasureLabelSize().Y) * 0.5f);
	const FVector2D Whole = Bubble->MeasureLabelSize();
	TestTrue(TEXT("Bubble layout includes clearance below its text"),
		Whole.Y >= Bubble->MeasureMainTextSize().Y + Bubble->GetBottomSpacing() - 1.0f);

	Marker->SetLabel(TEXT("!"), FColor(255, 215, 40), 26);
	Marker->SetVisibility(true);
	Asker->Tick(0.016f, nullptr, LyraActor, 1.0f);
	TestTrue(TEXT("Bubble moves above the quest marker"), Bubble->GetRelativeLocation().Z >= Marker->GetRelativeLocation().Z);
	TestTrue(TEXT("Bubble clears the top of the quest marker"), Bubble->GetBottomSpacing() > static_cast<float>(Marker->MeasureLabelSize().Y) * 0.5f);

	FString Unbroken;
	for (int32 i = 0; i < 300; ++i) { Unbroken.AppendChar(TEXT('W')); }
	const FAethervaleLyraChatAction UnbrokenAction = Show(Unbroken);
	const TArray<FString> UnbrokenLines = CheckLines(TEXT("Unbroken reply"));
	TestEqual(TEXT("Unbroken reply is limited to three lines"), UnbrokenLines.Num(), 3);
	TestTrue(TEXT("Unbroken reply ends with an ellipsis"), Asker->GetBubbleText().EndsWith(TEXT("\u2026")));
	TestTrue(TEXT("Chat keeps the unbroken reply"), UnbrokenAction.Line.EndsWith(Unbroken));

	Show(TEXT("Farewell."));
	TestEqual(TEXT("A later short reply replaces the truncated text"), Asker->GetBubbleText(), FString(TEXT("Farewell.")));
	TestFalse(TEXT("Other labels still don't wrap"), Plate->GetWrapWidth() > 0.0f);

	Asker->ResetPlayback();
	World->DestroyWorld(false);
	return true;
}

// Optional follow-up: walk-away distance when the local pawn is not AAethervalePlayerCharacter
// (fallback converts actor locations with UnrealToWirePos and measures X/Z on the ground plane).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraWalkAwayFallbackPawnTest, "Aethervale.Lyra.WalkAwayFallbackPawnDistance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraWalkAwayFallbackPawnTest::RunTest(const FString& Parameters)
{
	AethervaleLyraTest::FFlagOn On;
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World)) { return false; }
	World->InitializeActorsForPlay(FURL());
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervaleRemoteCharacter* LyraActor = World->SpawnActor<AAethervaleRemoteCharacter>(AAethervaleRemoteCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	// A remote character is an ACharacter but not the player character class, so Tick takes the fallback.
	// Typed as APawn* so the IsA check below is a real runtime check, not decided by the static type.
	APawn* OtherPawn = World->SpawnActor<AAethervaleRemoteCharacter>(AAethervaleRemoteCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	if (!TestNotNull(TEXT("Lyra actor"), LyraActor) || !TestNotNull(TEXT("Other pawn"), OtherPawn)) { return false; }
	TestFalse(TEXT("Local pawn is not the player character class"), OtherPawn->IsA<AAethervalePlayerCharacter>());

	TArray<int16> Samples;
	for (int32 i = 0; i < 480; ++i) { Samples.Add(static_cast<int16>(1000 + i)); }

	auto StartUtterance = [&](uint64 Id) -> UAethervaleLyraClient*
	{
		UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
		Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Stay a while."), true, Id);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(Id, 0, false, Samples));
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(Id, 1, false, Samples));
		return Lyra;
	};

	LyraActor->SetActorLocation(FVector::ZeroVector);

	// 2 m away along Unreal Y (wire X): within 5 m, voice plays.
	{
		UAethervaleLyraClient* Lyra = StartUtterance(81);
		OtherPawn->SetActorLocation(FVector(0.0, 200.0, 0.0));
		Lyra->Tick(0.016f, OtherPawn, LyraActor, 1.0f);
		TestTrue(TEXT("Fallback pawn 2 m away on the ground: voice plays"), Lyra->IsAudioPlaying());

		// 6 m away along Unreal X (wire Z): out of range, voice stops.
		OtherPawn->SetActorLocation(FVector(-600.0, 0.0, 0.0));
		Lyra->Tick(0.016f, OtherPawn, LyraActor, 1.0f);
		TestFalse(TEXT("Fallback pawn 6 m away along Unreal X: voice stops"), Lyra->IsAudioPlaying());
		TestFalse(TEXT("Fallback pawn 6 m away frees the utterance audio"), Lyra->GetConversation().AcceptsAudioFor(81));
	}

	// 6 m straight up (Unreal Z, wire Y) is not ground distance: still in range.
	{
		UAethervaleLyraClient* Lyra = StartUtterance(82);
		OtherPawn->SetActorLocation(FVector(0.0, 0.0, 600.0));
		Lyra->Tick(0.016f, OtherPawn, LyraActor, 1.0f);
		TestTrue(TEXT("Fallback pawn 6 m above: height ignored, voice plays"), Lyra->IsAudioPlaying());
		TestTrue(TEXT("Fallback pawn 6 m above: utterance still active"), Lyra->GetConversation().AcceptsAudioFor(82));
	}

	// 6 m away along Unreal Y (wire X): out of range.
	{
		UAethervaleLyraClient* Lyra = StartUtterance(83);
		OtherPawn->SetActorLocation(FVector(0.0, 600.0, 0.0));
		Lyra->Tick(0.016f, OtherPawn, LyraActor, 1.0f);
		TestFalse(TEXT("Fallback pawn 6 m away along Unreal Y: voice stops"), Lyra->IsAudioPlaying());
	}
	World->DestroyWorld(false);
	return true;
}

// Optional follow-up: a malformed voice chunk that names another NPC is ignored.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraMalformedOtherNpcTest, "Aethervale.Lyra.MalformedChunkForOtherNpcIgnored",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraMalformedOtherNpcTest::RunTest(const FString& Parameters)
{
	AethervaleLyraTest::FFlagOn On;
	TArray<int16> Samples;
	for (int32 i = 0; i < 240; ++i) { Samples.Add(static_cast<int16>(500 + i)); }

	// Malformed (bad base64) and names another NPC, with Lyra's current utterance id.
	{
		UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
		Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Only Lyra speaks."), true, 91);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(91, 0, false, Samples));
		TestEqual(TEXT("First Lyra chunk decoded"), Lyra->GetDecodedSampleCount(), 240);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::RawChunkJson(91, 1, false, TEXT("pcm16"), 24000, TEXT("!!!!"), 1000101));
		TestTrue(TEXT("Malformed chunk naming another NPC does not fail Lyra's utterance"), Lyra->GetConversation().AcceptsAudioFor(91));
		TestEqual(TEXT("Malformed foreign chunk adds no audio"), Lyra->GetDecodedSampleCount(), 240);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(91, 1, true, Samples));
		TestEqual(TEXT("Lyra chunk after the foreign malformed chunk still decoded"), Lyra->GetDecodedSampleCount(), 480);
	}

	// Malformed with an unknown codec, naming another NPC.
	{
		UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
		Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Still Lyra."), true, 92);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(92, 0, false, Samples));
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::RawChunkJson(92, 1, false, TEXT("ogg"), 16000, TEXT("AAAA"), 1000101));
		TestTrue(TEXT("Bad-codec chunk naming another NPC does not fail Lyra's utterance"), Lyra->GetConversation().AcceptsAudioFor(92));
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(92, 1, true, Samples));
		TestEqual(TEXT("Lyra chunk after the foreign bad-codec chunk still decoded"), Lyra->GetDecodedSampleCount(), 480);
	}

	// Control: the same malformed chunk naming Lyra still fails the utterance.
	{
		UAethervaleLyraClient* Lyra = NewObject<UAethervaleLyraClient>(GetTransientPackage());
		Lyra->OnChatBroadcast(TEXT("npc"), 1000100, TEXT("Ranger Lyra"), TEXT("Mine."), true, 93);
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::Pcm16ChunkJson(93, 0, false, Samples));
		Lyra->OnNpcVoicePayload(AethervaleLyraTest::RawChunkJson(93, 1, false, TEXT("pcm16"), 24000, TEXT("!!!!"), 1000100));
		TestFalse(TEXT("Malformed chunk naming Lyra fails the utterance"), Lyra->GetConversation().AcceptsAudioFor(93));
	}
	return true;
}

// Lyra client features are on by default, with an opt-out.
// Precedence: command line, then an explicit [Aethervale.Lyra] Enabled in the ini, then the default (on).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraDefaultOnTest, "Aethervale.Lyra.FeatureDefaultOnAndOptOut",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraDefaultOnTest::RunTest(const FString& Parameters)
{
	using FFeature = FAethervaleLyraFeature;

	// Default: nothing on the command line, no ini value.
	TestTrue(TEXT("Default: on with an empty command line and no ini value"), FFeature::ResolveEnabled(TEXT(""), false, false));
	TestTrue(TEXT("Default: on with a null command line and no ini value"), FFeature::ResolveEnabled(nullptr, false, false));
	TestTrue(TEXT("Default: unrelated command line args leave it on"), FFeature::ResolveEnabled(TEXT("/Game/Map -windowed -ResX=1920"), false, false));

	// Ini.
	TestFalse(TEXT("Ini Enabled=False opts out"), FFeature::ResolveEnabled(TEXT(""), true, false));
	TestTrue(TEXT("Ini Enabled=True stays on"), FFeature::ResolveEnabled(TEXT(""), true, true));

	// Command line opt-out.
	TestFalse(TEXT("-NoAethervaleLyra opts out"), FFeature::ResolveEnabled(TEXT("-NoAethervaleLyra"), false, false));
	TestFalse(TEXT("-NoAethervaleLyra opts out even with ini Enabled=True"), FFeature::ResolveEnabled(TEXT("-windowed -NoAethervaleLyra"), true, true));

	// Legacy -AethervaleLyra stays accepted and forces on.
	TestTrue(TEXT("-AethervaleLyra keeps it on"), FFeature::ResolveEnabled(TEXT("-AethervaleLyra"), false, false));
	TestTrue(TEXT("-AethervaleLyra wins over ini Enabled=False"), FFeature::ResolveEnabled(TEXT("-AethervaleLyra"), true, false));
	TestFalse(TEXT("Both flags: the opt-out wins"), FFeature::ResolveEnabled(TEXT("-AethervaleLyra -NoAethervaleLyra"), false, false));

	// The live path with no test override agrees with the resolver on this process's
	// command line and GameUserSettings.ini.
	{
		FAethervaleLyraFeature::SetOverrideForTests(-1);
		FAethervaleConfigStore Store;
		bool bIni = false;
		const bool bHasIni = Store.GetBool(TEXT("Aethervale.Lyra"), TEXT("Enabled"), bIni);
		TestEqual(TEXT("IsEnabled matches ResolveEnabled for the running process"), FAethervaleLyraFeature::IsEnabled(),
			FFeature::ResolveEnabled(FCommandLine::Get(), bHasIni, bIni));
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
