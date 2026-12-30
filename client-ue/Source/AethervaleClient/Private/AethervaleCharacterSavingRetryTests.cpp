#include "Misc/AutomationTest.h"

#include "AethervaleNetSubsystem.h"
#include "AethervalePlayerController.h"
#include "AethervaleSlateWidgets.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "HAL/PlatformProcess.h"
#include "IPAddress.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "ProtocolV5.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#include "UObject/Package.h"

#include <vector>

#if WITH_DEV_AUTOMATION_TESTS

struct FAethervaleCharacterSavingRetryTestAccess
{
	static void Bind(AAethervalePlayerController* PC, UAethervaleNetSubsystem* Net,
		const TSharedPtr<SAethervaleCharSelectWidget>& Widget)
	{
		PC->CharSelectWidget = Widget;
		Net->OnServerError.AddUObject(PC, &AAethervalePlayerController::OnNetServerError);
		Net->OnEnterWorldStatus.AddUObject(PC, &AAethervalePlayerController::OnNetEnterWorldStatus);
	}

	static void SetLifecycleNet(AAethervalePlayerController* PC, UAethervaleNetSubsystem* Net)
	{
		PC->CurrentPhase = EAethervaleClientPhase::CharacterSelect;
		PC->EnterRetryTestNet = Net;
	}

	static void LeaveCharacterSelect(AAethervalePlayerController* PC)
	{
		PC->ShowPhaseWidget(EAethervaleClientPhase::Login);
	}

	static bool HasWidget(const AAethervalePlayerController* PC)
	{
		return PC->CharSelectWidget.IsValid();
	}

	static void Unbind(AAethervalePlayerController* PC, UAethervaleNetSubsystem* Net)
	{
		Net->OnServerError.RemoveAll(PC);
		Net->OnEnterWorldStatus.RemoveAll(PC);
		PC->CharSelectWidget.Reset();
	}
};

namespace AethervaleCharacterSavingRetryTest
{
	const TCHAR* const Saving = TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"enter_world\",\"reason\":\"character_saving\",\"retry_after_ms\":1000}");
	const TCHAR* const LoginOk = TEXT("{\"type\":\"LoginOk\",\"character_id\":7,\"entity_id\":101,\"zone_id\":1}");

	FString EnterPayload(int64 Id)
	{
		const std::string Payload = aethervale::FProtocolV5::MakeCharacterEnterWorld(static_cast<uint64>(Id));
		return FString(UTF8_TO_TCHAR(Payload.c_str()));
	}

	struct FLoopback
	{
		ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
		FSocket* Listener = nullptr;
		FSocket* Peer = nullptr;
		UAethervaleNetSubsystem* Net = nullptr;
		TArray<FString> Errors;
		TArray<FString> Statuses;
		std::vector<uint8_t> Buffer;

		FLoopback() = default;
		FLoopback(const FLoopback&) = delete;
		FLoopback& operator=(const FLoopback&) = delete;

		~FLoopback()
		{
			ClosePeer();
			if (Net)
			{
				Net->OnServerError.Clear();
				Net->OnEnterWorldStatus.Clear();
				Net->Disconnect();
			}
			if (Listener && Sockets)
			{
				Listener->Close();
				Sockets->DestroySocket(Listener);
			}
		}

		void ClosePeer()
		{
			if (Peer && Sockets)
			{
				Peer->Close();
				Sockets->DestroySocket(Peer);
				Peer = nullptr;
			}
			Buffer.clear();
		}

		bool Start()
		{
			if (!Sockets)
			{
				return false;
			}
			TSharedRef<FInternetAddr> Addr = Sockets->CreateInternetAddr();
			Listener = Sockets->CreateSocket(NAME_Stream, TEXT("AethervaleRetryTestListener"), Addr->GetProtocolType());
			if (!Listener)
			{
				return false;
			}
			FIPv4Address Ip;
			FIPv4Address::Parse(TEXT("127.0.0.1"), Ip);
			Addr->SetIp(Ip.Value);
			Addr->SetPort(0);
			if (!Listener->Bind(*Addr) || !Listener->Listen(4))
			{
				return false;
			}
			Net = NewObject<UAethervaleNetSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
			Net->OnServerError.AddLambda([this](const FString& Message) { Errors.Add(Message); });
			Net->OnEnterWorldStatus.AddLambda([this](const FString& Message) { Statuses.Add(Message); });
			return Connect();
		}

		bool Connect()
		{
			ClosePeer();
			if (!Net->ConnectToServer(TEXT("127.0.0.1"), Listener->GetPortNo()))
			{
				return false;
			}
			Peer = Listener->Accept(TEXT("AethervaleRetryTestPeer"));
			if (!Peer)
			{
				return false;
			}
			Peer->SetNonBlocking(true);
			return true;
		}

		/** Returns every CharacterEnterWorld payload received since the previous call. */
		TArray<FString> TakeEnterRequests()
		{
			TArray<FString> Requests;
			if (!Peer)
			{
				return Requests;
			}
			for (int32 Attempt = 0; Attempt < 2; ++Attempt)
			{
				if (Attempt > 0)
				{
					FPlatformProcess::Sleep(0.005f);
				}
				uint32 Pending = 0;
				while (Peer->HasPendingData(Pending) && Pending > 0)
				{
					uint8 Chunk[4096];
					int32 Read = 0;
					if (!Peer->Recv(Chunk, static_cast<int32>(sizeof(Chunk)), Read) || Read <= 0)
					{
						break;
					}
					Buffer.insert(Buffer.end(), Chunk, Chunk + Read);
				}
			}
			const aethervale::FFrameDecodeResult Decoded = aethervale::FProtocolV5::DecodeFrames(Buffer);
			for (const std::string& Payload : Decoded.payloads)
			{
				const FString Text(UTF8_TO_TCHAR(Payload.c_str()));
				if (Text.Contains(TEXT("\"CharacterEnterWorld\"")))
				{
					Requests.Add(Text);
				}
			}
			return Requests;
		}

		bool BeginRetry(int64 Id = 7)
		{
			return Net->SendCharacterEnterWorld(Id) && Net->ProcessServerPayload(Saving)
				&& Net->HasPendingCharacterEnterRetry();
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCharacterSavingRetrySchedulesTest, "Aethervale.Net.CharacterSavingRetry.SchedulesQuietRetry",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleCharacterSavingRetrySchedulesTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleCharacterSavingRetryTest;
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback connection opens"), Loop.Start()))
	{
		return false;
	}
	UAethervaleNetSubsystem* Net = Loop.Net;

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world exists"), World))
	{
		return false;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervalePlayerController* PC = World->SpawnActor<AAethervalePlayerController>(
		AAethervalePlayerController::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	if (!TestNotNull(TEXT("Player controller exists"), PC))
	{
		World->DestroyWorld(false);
		return false;
	}
	TSharedPtr<SAethervaleCharSelectWidget> Widget = SNew(SAethervaleCharSelectWidget);
	FAethervaleCharacterSavingRetryTestAccess::Bind(PC, Net, Widget);

	const FString Progress = UTF8_TO_TCHAR("Finishing your last save…");
	TestTrue(TEXT("Initial enter-world request is sent"), Net->SendCharacterEnterWorld(7));
	Loop.TakeEnterRequests();

	TestTrue(TEXT("character_saving reject parses"), Net->ProcessServerPayload(Saving));
	TestEqual(TEXT("No error is shown"), Loop.Errors.Num(), 0);
	TestTrue(TEXT("A retry is scheduled"), Net->HasPendingCharacterEnterRetry());
	TestTrue(TEXT("Retry waits for retry_after_ms"), FMath::IsNearlyEqual(Net->GetCharacterEnterRetryRemainingMs(), 1000.0, 0.01));
	TestTrue(TEXT("Character select shows the saving status"), Widget->GetStatusText().Equals(Progress));

	Net->PollNetwork(0.5f);
	TestTrue(TEXT("Nothing is resent before the delay"), Loop.TakeEnterRequests().IsEmpty());
	Net->PollNetwork(0.5f);
	TArray<FString> Sent = Loop.TakeEnterRequests();
	TestTrue(TEXT("The same character is resent after the delay"), Sent.Num() == 1 && Sent[0] == EnterPayload(7));
	TestFalse(TEXT("Sent retry is no longer pending"), Net->HasPendingCharacterEnterRetry());

	// Finish the outstanding automatic retry before starting independent manual attempts.
	Net->ProcessServerPayload(Saving);
	TestTrue(TEXT("Automatic retry can receive another saving rejection"), Net->HasPendingCharacterEnterRetry());

	// Older servers and missing or null fields use the 1000 ms default.
	const TCHAR* const Defaults[] = {
		TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"enter_world\",\"reason\":\"character_saving\"}"),
		TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"enter_world\",\"reason\":\"character_saving\",\"retry_after_ms\":null}")
	};
	for (const TCHAR* Payload : Defaults)
	{
		TestTrue(TEXT("New manual request is sent"), Net->SendCharacterEnterWorld(9));
		TestTrue(TEXT("Reject without a delay parses"), Net->ProcessServerPayload(Payload));
		TestTrue(TEXT("Missing delay schedules a retry"), Net->HasPendingCharacterEnterRetry());
		TestTrue(TEXT("Missing delay defaults to 1000 ms"), FMath::IsNearlyEqual(Net->GetCharacterEnterRetryRemainingMs(), 1000.0, 0.01));
	}
	TestEqual(TEXT("Default-delay retries also show no error"), Loop.Errors.Num(), 0);

	FAethervaleCharacterSavingRetryTestAccess::Unbind(PC, Net);
	Widget.Reset();
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCharacterSavingRetryLimitTest, "Aethervale.Net.CharacterSavingRetry.StopsAfterFiveRetries",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleCharacterSavingRetryLimitTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleCharacterSavingRetryTest;
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback connection opens"), Loop.Start()))
	{
		return false;
	}
	UAethervaleNetSubsystem* Net = Loop.Net;
	TestTrue(TEXT("Initial request is sent"), Net->SendCharacterEnterWorld(7));
	Loop.TakeEnterRequests();

	const float Delays[] = {1.0f, 1.5f, 2.25f, 3.0f, 3.0f};
	for (int32 Index = 0; Index < 5; ++Index)
	{
		Net->ProcessServerPayload(Saving);
		TestTrue(TEXT("Retry is pending"), Net->HasPendingCharacterEnterRetry());
		TestTrue(TEXT("Backoff delay is correct"),
			FMath::IsNearlyEqual(Net->GetCharacterEnterRetryRemainingMs(), static_cast<double>(Delays[Index]) * 1000.0, 0.01));
		TestEqual(TEXT("No error before retries are exhausted"), Loop.Errors.Num(), 0);
		Net->PollNetwork(Delays[Index]);
		const TArray<FString> Sent = Loop.TakeEnterRequests();
		TestTrue(TEXT("One retry is sent for the same character"), Sent.Num() == 1 && Sent[0] == EnterPayload(7));
	}

	Net->ProcessServerPayload(Saving);
	TestFalse(TEXT("No retry after the fifth retry is rejected"), Net->HasPendingCharacterEnterRetry());
	TestTrue(TEXT("Final error is shown"), Loop.Errors.Num() == 1
		&& Loop.Errors[0] == TEXT("Your character is still saving. Please try again in a moment."));
	Net->PollNetwork(10.0f);
	TestTrue(TEXT("No further request is sent"), Loop.TakeEnterRequests().IsEmpty());

	TestTrue(TEXT("Manual retry after exhaustion starts fresh"), Loop.BeginRetry(7));
	TestEqual(TEXT("Retry count resets"), Net->GetCharacterEnterRetryCount(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCharacterSavingRetryCancelTest, "Aethervale.Net.CharacterSavingRetry.Cancellation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleCharacterSavingRetryCancelTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleCharacterSavingRetryTest;
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback connection opens"), Loop.Start()))
	{
		return false;
	}
	UAethervaleNetSubsystem* Net = Loop.Net;

	{
		TestTrue(TEXT("Retry starts before choosing another character"), Loop.BeginRetry(7));
		Loop.TakeEnterRequests();
		Net->SendCharacterEnterWorld(8);
		TestFalse(TEXT("Choosing another character cancels the retry"), Net->HasPendingCharacterEnterRetry());
		Net->PollNetwork(10.0f);
		const TArray<FString> Sent = Loop.TakeEnterRequests();
		TestTrue(TEXT("Only the newly chosen character is sent"), Sent.Num() == 1 && Sent[0] == EnterPayload(8));
		// The server answers the newly chosen character before any later request.
		Net->SendReturnToCharacterSelect();
		Net->ProcessServerPayload(Saving);
	}
	{
		TestTrue(TEXT("Retry starts before going back"), Loop.BeginRetry(7));
		Net->SendReturnToCharacterSelect();
		TestFalse(TEXT("Going back cancels the retry"), Net->HasPendingCharacterEnterRetry());
		Loop.TakeEnterRequests();
		Net->PollNetwork(10.0f);
		TestTrue(TEXT("Going back sends no retry"), Loop.TakeEnterRequests().IsEmpty());
	}
	{
		TestTrue(TEXT("Retry starts before login succeeds"), Loop.BeginRetry(7));
		Net->ProcessServerPayload(LoginOk);
		TestFalse(TEXT("LoginOk cancels the retry"), Net->HasPendingCharacterEnterRetry());
		Loop.TakeEnterRequests();
		Net->PollNetwork(10.0f);
		TestTrue(TEXT("LoginOk sends no retry"), Loop.TakeEnterRequests().IsEmpty());
	}
	{
		Net->SendCharacterEnterWorld(7);
		Net->SendReturnToCharacterSelect();
		Net->ProcessServerPayload(Saving);
		TestFalse(TEXT("Late rejection after cancellation does not schedule a retry"), Net->HasPendingCharacterEnterRetry());
		TestEqual(TEXT("Late rejection after cancellation stays quiet"), Loop.Errors.Num(), 0);
	}
	{
		TestTrue(TEXT("Retry starts before logout"), Loop.BeginRetry(7));
		Net->SendAuthLogout();
		TestFalse(TEXT("Logout cancels the retry"), Net->HasPendingCharacterEnterRetry());
		Loop.TakeEnterRequests();
		Net->PollNetwork(10.0f);
		TestTrue(TEXT("Logout sends no retry"), Loop.TakeEnterRequests().IsEmpty());
	}
	{
		TestTrue(TEXT("Retry starts before disconnect"), Loop.BeginRetry(7));
		Net->Disconnect();
		TestFalse(TEXT("Disconnect cancels the retry"), Net->HasPendingCharacterEnterRetry());
		Loop.TakeEnterRequests();
		Net->PollNetwork(10.0f);
		TestTrue(TEXT("Disconnected client sends no retry"), Loop.TakeEnterRequests().IsEmpty());

		Net->ProcessServerPayload(Saving);
		TestFalse(TEXT("Disconnected rejection schedules nothing"), Net->HasPendingCharacterEnterRetry());

		if (!TestTrue(TEXT("Client reconnects"), Loop.Connect()))
		{
			return false;
		}
		Net->PollNetwork(10.0f);
		TestTrue(TEXT("Old retry is not sent on a new connection"), Loop.TakeEnterRequests().IsEmpty());
	}
	{
		TestTrue(TEXT("Retry starts before LoginOk arrives over the socket"), Loop.Connect() && Loop.BeginRetry(7));
		Loop.TakeEnterRequests();
		const FTCHARToUTF8 Utf8(LoginOk);
		const auto Frame = aethervale::FProtocolV5::EncodeFrame(std::string_view(Utf8.Get(), static_cast<size_t>(Utf8.Length())));
		int32 SentNow = 0;
		TestTrue(TEXT("Server sends LoginOk"), Frame.has_value()
			&& Loop.Peer->Send(Frame->data(), static_cast<int32>(Frame->size()), SentNow));
		FPlatformProcess::Sleep(0.01f);
		Net->PollNetwork(10.0f);
		TestFalse(TEXT("LoginOk received in the same poll cancels a due retry"), Net->HasPendingCharacterEnterRetry());
		TestTrue(TEXT("No retry is sent in the poll that receives LoginOk"), Loop.TakeEnterRequests().IsEmpty());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCharacterSavingRetryOtherRejectsTest, "Aethervale.Net.CharacterSavingRetry.OtherRejectionsUnchanged",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleCharacterSavingRetryOtherRejectsTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleCharacterSavingRetryTest;
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback connection opens"), Loop.Start()))
	{
		return false;
	}
	UAethervaleNetSubsystem* Net = Loop.Net;

	Net->SendCharacterEnterWorld(7);
	Net->ProcessServerPayload(TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"enter_world\",\"reason\":\"zone_full\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"create\",\"reason\":\"name_taken\"}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"delete\",\"reason\":\"character_saving\",\"retry_after_ms\":1000}"));
	Net->ProcessServerPayload(TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"enter_world\",\"reason\":\"already_in_world\",\"retry_after_ms\":200}"));

	const TCHAR* const Expected[] = {
		TEXT("enter_world rejected: zone_full"),
		TEXT("create rejected: name_taken"),
		TEXT("delete rejected: character_saving"),
		TEXT("enter_world rejected: already_in_world")
	};
	TestEqual(TEXT("Each other rejection reports an error"), Loop.Errors.Num(), 4);
	for (int32 Index = 0; Index < Loop.Errors.Num() && Index < 4; ++Index)
	{
		TestTrue(TEXT("Other rejection keeps its existing error text"), Loop.Errors[Index] == Expected[Index]);
	}
	TestFalse(TEXT("Other rejections schedule no retry"), Net->HasPendingCharacterEnterRetry());
	Loop.TakeEnterRequests();
	Net->PollNetwork(10.0f);
	TestTrue(TEXT("Other rejections send no retry"), Loop.TakeEnterRequests().IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCharacterSavingRetryAuthRejectTest, "Aethervale.Net.CharacterSavingRetry.AccountAlreadyLoggedInDoesNotRetry",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleCharacterSavingRetryAuthRejectTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleCharacterSavingRetryTest;
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback connection opens"), Loop.Start()))
	{
		return false;
	}
	UAethervaleNetSubsystem* Net = Loop.Net;
	TArray<FString> AuthErrors;
	const FDelegateHandle Handle = Net->OnAuthError.AddLambda([&AuthErrors](const FString& Reason) { AuthErrors.Add(Reason); });
	const TCHAR* const Reject = TEXT("{\"type\":\"AuthReject\",\"reason\":\"account_already_logged_in\",\"retry_after_ms\":1000}");

	for (int32 Case = 0; Case < 3; ++Case)
	{
		if (Case == 0)
		{
			TestTrue(TEXT("Login is sent"), Net->SendAuthLogin(TEXT("player@example.com"), TEXT("test-password")));
		}
		else if (Case == 1)
		{
			TestTrue(TEXT("Enter-world request is sent"), Net->SendCharacterEnterWorld(7));
		}
		else
		{
			// Answer the enter-world request left outstanding by the previous case.
			Net->ProcessServerPayload(Saving);
			TestTrue(TEXT("Retry starts before the auth rejection"), Loop.BeginRetry(7));
		}
		Loop.TakeEnterRequests();
		Loop.Statuses.Reset();

		TestTrue(TEXT("account_already_logged_in parses"), Net->ProcessServerPayload(Reject));
		TestTrue(TEXT("Auth rejection reaches the existing auth handler"),
			AuthErrors.Num() == Case + 1 && AuthErrors.Last() == TEXT("account_already_logged_in"));
		TestFalse(TEXT("Auth rejection leaves no pending retry"), Net->HasPendingCharacterEnterRetry());
		TestEqual(TEXT("Auth rejection resets the retry count"), Net->GetCharacterEnterRetryCount(), 0);
		TestFalse(TEXT("Auth rejection does not show retry progress"),
			Loop.Statuses.Contains(FString(UTF8_TO_TCHAR("Finishing your last save…"))));
		Net->PollNetwork(10.0f);
		TestTrue(TEXT("Auth rejection sends no retry"), Loop.TakeEnterRequests().IsEmpty());
	}
	TestEqual(TEXT("Auth rejection keeps its own error channel"), Loop.Errors.Num(), 0);
	Net->OnAuthError.Remove(Handle);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCharacterSavingRetryDestroyTest, "Aethervale.Net.CharacterSavingRetry.DestroyingOwnerCancelsRetry",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleCharacterSavingRetryDestroyTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleCharacterSavingRetryTest;
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback connection opens"), Loop.Start()))
	{
		return false;
	}
	UAethervaleNetSubsystem* Net = Loop.Net;
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world exists"), World))
	{
		return false;
	}

	for (int32 Case = 0; Case < 2; ++Case)
	{
		if (!Loop.Connect())
		{
			AddError(TEXT("Loopback reconnect failed"));
			World->DestroyWorld(false);
			return false;
		}
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AAethervalePlayerController* PC = World->SpawnActor<AAethervalePlayerController>(
			AAethervalePlayerController::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		if (!PC)
		{
			AddError(TEXT("Player controller could not be spawned"));
			World->DestroyWorld(false);
			return false;
		}
		TSharedPtr<SAethervaleCharSelectWidget> Widget = SNew(SAethervaleCharSelectWidget);
		const TWeakPtr<SAethervaleCharSelectWidget> WeakWidget = Widget;
		FAethervaleCharacterSavingRetryTestAccess::Bind(PC, Net, Widget);
		FAethervaleCharacterSavingRetryTestAccess::SetLifecycleNet(PC, Net);
		Widget.Reset();

		TestTrue(TEXT("Retry starts before closing character select"), Loop.BeginRetry(7));
		Loop.TakeEnterRequests();
		if (Case == 0)
		{
			FAethervaleCharacterSavingRetryTestAccess::LeaveCharacterSelect(PC);
		}
		else
		{
			PC->EndPlay(EEndPlayReason::Destroyed);
		}
		TestFalse(TEXT("Controller releases the character select widget"),
			FAethervaleCharacterSavingRetryTestAccess::HasWidget(PC));
		TestFalse(TEXT("Character select widget is destroyed"), WeakWidget.IsValid());
		TestFalse(TEXT("Closing or destroying the owner cancels the pending retry"), Net->HasPendingCharacterEnterRetry());
		TestEqual(TEXT("Retry count is cleared"), Net->GetCharacterEnterRetryCount(), 0);

		// Destroy the owner without removing its delegates first: Unreal must skip a dead UObject.
		const TWeakObjectPtr<AAethervalePlayerController> WeakPC(PC);
		PC->MarkAsGarbage();
		TestFalse(TEXT("Destroyed controller is no longer valid"), WeakPC.IsValid());

		Net->PollNetwork(10.0f);
		TestTrue(TEXT("No retry is sent after destruction"), Loop.TakeEnterRequests().IsEmpty());
		TestTrue(TEXT("Late rejection still parses"), Net->ProcessServerPayload(Saving));
		TestFalse(TEXT("Late rejection does not restart the retry"), Net->HasPendingCharacterEnterRetry());
		Net->OnEnterWorldStatus.Broadcast(TEXT("Status after destruction"));
		Net->OnServerError.Broadcast(TEXT("Error after destruction"));
		Net->PollNetwork(10.0f);
		TestTrue(TEXT("Late messages do not send a retry"), Loop.TakeEnterRequests().IsEmpty());
		TestFalse(TEXT("Destroyed widget is never recreated by a callback"), WeakWidget.IsValid());

		Net->OnServerError.RemoveAll(PC);
		Net->OnEnterWorldStatus.RemoveAll(PC);
	}

	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCharacterSavingRetryOverlapTest, "Aethervale.Net.CharacterSavingRetry.OverlappingRequestsIgnoreStaleRejects",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleCharacterSavingRetryOverlapTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleCharacterSavingRetryTest;
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback connection opens"), Loop.Start()))
	{
		return false;
	}
	UAethervaleNetSubsystem* Net = Loop.Net;
	const TCHAR* const ZoneFull = TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"enter_world\",\"reason\":\"zone_full\"}");
	const TCHAR* const LatestSaving = TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"enter_world\",\"reason\":\"character_saving\",\"retry_after_ms\":400}");

	for (const int64 Latest : {int64(8), int64(7)})
	{
		Loop.Errors.Reset();
		Loop.Statuses.Reset();
		TestTrue(TEXT("First request is sent"), Net->SendCharacterEnterWorld(7));
		TestTrue(TEXT("Second overlapping request is sent"), Net->SendCharacterEnterWorld(7));
		TestTrue(TEXT("Latest overlapping request is sent"), Net->SendCharacterEnterWorld(Latest));
		Loop.TakeEnterRequests();

		Net->ProcessServerPayload(Saving);
		TestFalse(TEXT("Earlier saving rejection does not start a retry"), Net->HasPendingCharacterEnterRetry());
		Net->ProcessServerPayload(TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"delete\",\"reason\":\"not_found\"}"));
		TestTrue(TEXT("Unrelated delete rejection is still reported"),
			Loop.Errors.Num() == 1 && Loop.Errors[0] == TEXT("delete rejected: not_found"));
		Loop.Errors.Reset();
		Net->ProcessServerPayload(ZoneFull);
		TestEqual(TEXT("Earlier terminal rejection does not show an error"), Loop.Errors.Num(), 0);
		TestEqual(TEXT("Earlier rejections do not change the retry status"), Loop.Statuses.Num(), 0);
		TestEqual(TEXT("Earlier rejections do not consume the retry budget"), Net->GetCharacterEnterRetryCount(), 0);

		Net->ProcessServerPayload(LatestSaving);
		TestTrue(TEXT("Latest rejection starts a retry"), Net->HasPendingCharacterEnterRetry());
		TestEqual(TEXT("Latest rejection uses the first retry"), Net->GetCharacterEnterRetryCount(), 1);
		TestTrue(TEXT("Latest rejection uses its own delay"),
			FMath::IsNearlyEqual(Net->GetCharacterEnterRetryRemainingMs(), 400.0, 0.01));
		Net->PollNetwork(0.4f);
		const TArray<FString> Sent = Loop.TakeEnterRequests();
		TestTrue(TEXT("Only the latest character is retried"), Sent.Num() == 1 && Sent[0] == EnterPayload(Latest));

		Net->ProcessServerPayload(ZoneFull);
		TestTrue(TEXT("Terminal rejection of the latest retry is reported"),
			Loop.Errors.Num() == 1 && Loop.Errors[0] == TEXT("enter_world rejected: zone_full"));
	}

	Loop.Errors.Reset();
	// After #217, legacy Error text ("failed to load character list" / "failed to load character")
	// does not trigger load-failure handling or consume the enter-world FIFO.
	Net->SendCharacterEnterWorld(7);
	Net->ProcessServerPayload(TEXT("{\"type\":\"Error\",\"code\":\"bad_message\",\"message\":\"failed to load character list\"}"));
	TestEqual(TEXT("Character list error text is reported as normal server error"), Loop.Errors.Num(), 1);
	TestTrue(TEXT("Character list error text preserves enter-world state"), Net->HasEnterWorldCharacter());
	Net->ProcessServerPayload(Saving);
	TestTrue(TEXT("Enter-world request can still retry after unrelated Error text"), Net->HasPendingCharacterEnterRetry());
	Net->CancelCharacterEnterRetry();

	// Entering the world clears outstanding overlap before returning to character select.
	Net->SendCharacterEnterWorld(7);
	Net->SendCharacterEnterWorld(9);
	Net->ProcessServerPayload(LoginOk);
	Net->ProcessServerPayload(TEXT("{\"type\":\"ReturnedToCharacterSelect\",\"characters\":[]}"));
	TestTrue(TEXT("New request after returning to character select retries normally"), Loop.BeginRetry(9));

	// Disconnect discards unanswered requests from the old connection.
	Net->SendCharacterEnterWorld(7);
	Net->SendCharacterEnterWorld(8);
	Net->Disconnect();
	if (!TestTrue(TEXT("Client reconnects"), Loop.Connect()))
	{
		return false;
	}
	TestTrue(TEXT("First rejection on the new connection belongs to its first request"), Loop.BeginRetry(10));
	Loop.TakeEnterRequests();
	Net->PollNetwork(10.0f);
	const TArray<FString> Sent = Loop.TakeEnterRequests();
	TestTrue(TEXT("Reconnected retry targets the new request"), Sent.Num() == 1 && Sent[0] == EnterPayload(10));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCharacterSavingRetryZoneJoinFailedTest, "Aethervale.Net.CharacterSavingRetry.ZoneJoinFailedNeverRetries",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleCharacterSavingRetryZoneJoinFailedTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleCharacterSavingRetryTest;
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback connection opens"), Loop.Start()))
	{
		return false;
	}
	UAethervaleNetSubsystem* Net = Loop.Net;
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world exists"), World))
	{
		return false;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervalePlayerController* PC = World->SpawnActor<AAethervalePlayerController>(
		AAethervalePlayerController::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	if (!PC)
	{
		AddError(TEXT("Player controller could not be spawned"));
		World->DestroyWorld(false);
		return false;
	}
	TSharedPtr<SAethervaleCharSelectWidget> Widget = SNew(SAethervaleCharSelectWidget);
	FAethervaleCharacterSavingRetryTestAccess::Bind(PC, Net, Widget);
	const FString Message = TEXT("Couldn't enter the world. Please try again.");
	const TCHAR* const JoinFailed = TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"enter_world\",\"reason\":\"zone_join_failed\"}");

	// Initial request, a retry already sent to the server, and a pending retry.
	for (int32 Case = 0; Case < 3; ++Case)
	{
		Widget->SetStatusText(FString());
		Loop.Errors.Reset();
		Loop.Statuses.Reset();
		if (Case == 0)
		{
			TestTrue(TEXT("Manual request is sent"), Net->SendCharacterEnterWorld(7));
		}
		else
		{
			TestTrue(TEXT("Saving retry starts"), Loop.BeginRetry(7));
			if (Case == 1)
			{
				Net->PollNetwork(1.0f);
				TestFalse(TEXT("Retry was sent"), Net->HasPendingCharacterEnterRetry());
			}
		}
		Loop.TakeEnterRequests();
		Loop.Statuses.Reset();

		TestTrue(TEXT("zone_join_failed parses"), Net->ProcessServerPayload(JoinFailed));
		TestTrue(TEXT("Character select shows a clear join failure message"), Widget->GetStatusText().Equals(Message));
		TestTrue(TEXT("Join failure reports one error"), Loop.Errors.Num() == 1 && Loop.Errors[0] == Message);
		TestFalse(TEXT("Join failure leaves no pending retry"), Net->HasPendingCharacterEnterRetry());
		TestEqual(TEXT("Join failure clears the retry count"), Net->GetCharacterEnterRetryCount(), 0);
		TestTrue(TEXT("Join failure shows no retry progress"), Loop.Statuses.IsEmpty());

		Net->PollNetwork(10.0f);
		TestTrue(TEXT("Join failure never sends an automatic retry"), Loop.TakeEnterRequests().IsEmpty());
		Net->ProcessServerPayload(Saving);
		TestFalse(TEXT("Late saving rejection does not restart retries"), Net->HasPendingCharacterEnterRetry());
		Net->PollNetwork(10.0f);
		TestTrue(TEXT("No retry is sent after a late rejection"), Loop.TakeEnterRequests().IsEmpty());
		TestTrue(TEXT("Character select keeps the join failure message"), Widget->GetStatusText().Equals(Message));
	}

	// Manual entry remains available after the failure.
	Loop.TakeEnterRequests();
	TestTrue(TEXT("Player can manually try again"), Net->SendCharacterEnterWorld(8));
	const TArray<FString> Sent = Loop.TakeEnterRequests();
	TestTrue(TEXT("Manual request sends the chosen character"), Sent.Num() == 1 && Sent[0] == EnterPayload(8));

	FAethervaleCharacterSavingRetryTestAccess::Unbind(PC, Net);
	Widget.Reset();
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleCharacterSavingRetryLoadFailedTest, "Aethervale.Net.CharacterSavingRetry.CharacterLoadFailedNeverRetries",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleCharacterSavingRetryLoadFailedTest::RunTest(const FString& Parameters)
{
	using namespace AethervaleCharacterSavingRetryTest;
	FLoopback Loop;
	if (!TestTrue(TEXT("Loopback connection opens"), Loop.Start()))
	{
		return false;
	}
	UAethervaleNetSubsystem* Net = Loop.Net;
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world exists"), World))
	{
		return false;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervalePlayerController* PC = World->SpawnActor<AAethervalePlayerController>(
		AAethervalePlayerController::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	if (!PC)
	{
		AddError(TEXT("Player controller could not be spawned"));
		World->DestroyWorld(false);
		return false;
	}
	TSharedPtr<SAethervaleCharSelectWidget> Widget = SNew(SAethervaleCharSelectWidget);
	FAethervaleCharacterSavingRetryTestAccess::Bind(PC, Net, Widget);

	const FString LoadMessage = TEXT("Couldn't load your character. Please try again.");
	const TCHAR* const LoadFailed =
		TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"enter_world\",\"reason\":\"character_load_failed\"}");
	// Failure modes: coded load failure, unexpected delay on that code, zone join failure.
	const TCHAR* const Failures[] = {
		LoadFailed,
		TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"enter_world\",\"reason\":\"character_load_failed\",\"retry_after_ms\":1000}"),
		TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"enter_world\",\"reason\":\"zone_join_failed\"}")
	};
	const FString ExpectedErrors[] = {
		LoadMessage,
		LoadMessage,
		TEXT("Couldn't enter the world. Please try again.")
	};
	const FString ExpectedStatuses[] = {
		LoadMessage,
		LoadMessage,
		TEXT("Couldn't enter the world. Please try again.")
	};

	bool bOk = true;
	for (int32 Kind = 0; Kind < 3 && bOk; ++Kind)
	{
		// Initial request, a retry already sent to the server, and a pending retry.
		for (int32 Case = 0; Case < 3; ++Case)
		{
			Net->Disconnect();
			if (!Loop.Connect())
			{
				AddError(TEXT("Loopback reconnect failed"));
				bOk = false;
				break;
			}
			Widget->SetStatusText(FString());
			Loop.Errors.Reset();

			if (Case == 0)
			{
				TestTrue(TEXT("Manual request is sent"), Net->SendCharacterEnterWorld(7));
			}
			else
			{
				TestTrue(TEXT("Saving retry starts"), Loop.BeginRetry(7));
				if (Case == 1)
				{
					Net->PollNetwork(1.0f);
					TestFalse(TEXT("Retry was sent"), Net->HasPendingCharacterEnterRetry());
				}
			}
			TestTrue(TEXT("An enter-world character is held before the failure"), Net->HasEnterWorldCharacter());
			Loop.TakeEnterRequests();
			Loop.Statuses.Reset();

			TestTrue(TEXT("Failure parses"), Net->ProcessServerPayload(Failures[Kind]));
			TestTrue(TEXT("Character select shows the matching failure message"),
				Widget->GetStatusText().Equals(ExpectedStatuses[Kind]));
			TestTrue(TEXT("Failure reports one error"),
				Loop.Errors.Num() == 1 && Loop.Errors[0] == ExpectedErrors[Kind]);
			TestFalse(TEXT("Failure clears the pending character"), Net->HasEnterWorldCharacter());
			TestFalse(TEXT("Failure leaves no pending retry"), Net->HasPendingCharacterEnterRetry());
			TestEqual(TEXT("Failure clears the retry count"), Net->GetCharacterEnterRetryCount(), 0);
			TestTrue(TEXT("Failure shows no retry progress"), Loop.Statuses.IsEmpty());

			Net->ProcessServerPayload(Saving);
			TestFalse(TEXT("Later saving rejection does not start a retry"), Net->HasPendingCharacterEnterRetry());
			TestFalse(TEXT("Later saving rejection does not restore the character"), Net->HasEnterWorldCharacter());
			TestEqual(TEXT("Later saving rejection is quiet"), Loop.Errors.Num(), 1);
			Net->PollNetwork(10.0f);
			TestTrue(TEXT("Failure never sends an automatic retry"), Loop.TakeEnterRequests().IsEmpty());
			TestTrue(TEXT("Character select keeps the failure message"),
				Widget->GetStatusText().Equals(ExpectedStatuses[Kind]));

			// The player can manually try again with a fresh retry budget.
			TestTrue(TEXT("Player can manually try again"), Net->SendCharacterEnterWorld(8));
			const TArray<FString> Manual = Loop.TakeEnterRequests();
			TestTrue(TEXT("Manual request sends the newly chosen character"),
				Manual.Num() == 1 && Manual[0] == EnterPayload(8));
			TestTrue(TEXT("Manual request holds the newly chosen character"), Net->HasEnterWorldCharacter());
			Net->ProcessServerPayload(Saving);
			TestTrue(TEXT("New manual attempt can retry"), Net->HasPendingCharacterEnterRetry());
			Net->PollNetwork(1.0f);
			const TArray<FString> Sent = Loop.TakeEnterRequests();
			TestTrue(TEXT("New attempt retries only the newly chosen character"),
				Sent.Num() == 1 && Sent[0] == EnterPayload(8));
		}
	}

	if (bOk)
	{
		Net->Disconnect();
		if (TestTrue(TEXT("Loopback reconnects for overlapping requests"), Loop.Connect()))
		{
			Loop.Errors.Reset();
			Net->SendCharacterEnterWorld(7);
			Net->SendCharacterEnterWorld(9);
			// The reason code, not accompanying text, identifies a load failure.
			Net->ProcessServerPayload(LoadFailed);
			TestEqual(TEXT("Earlier load failure is ignored"), Loop.Errors.Num(), 0);
			TestTrue(TEXT("Earlier load failure preserves the latest character"), Net->HasEnterWorldCharacter());
			Net->ProcessServerPayload(TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"enter_world\",\"reason\":\"character_load_failed\",\"message\":\"unrelated text\"}"));
			TestTrue(TEXT("Reason code alone identifies the load failure"),
				Loop.Errors.Num() == 1 && Loop.Errors[0] == LoadMessage);
			TestFalse(TEXT("Latest load failure clears the character"), Net->HasEnterWorldCharacter());

			Loop.Errors.Reset();
			Net->SendCharacterEnterWorld(10);
			// Legacy text does not turn a different coded rejection into a load failure.
			Net->ProcessServerPayload(TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"enter_world\",\"reason\":\"zone_join_failed\",\"message\":\"failed to load character\"}"));
			TestTrue(TEXT("Zone join failure keeps its own message"),
				Loop.Errors.Num() == 1 && Loop.Errors[0] == TEXT("Couldn't enter the world. Please try again."));

			// Negative test (#217): "failed to load character list" must never trigger load-failure handling.
			Loop.Errors.Reset();
			Widget->SetStatusText(FString());
			Net->SendCharacterEnterWorld(11);
			Net->ProcessServerPayload(TEXT("{\"type\":\"Error\",\"code\":\"bad_message\",\"message\":\"failed to load character list\"}"));
			TestTrue(TEXT("Character list error does not cancel enter-world character"), Net->HasEnterWorldCharacter());
			TestTrue(TEXT("Character list error does not use LoadMessage"),
				Loop.Errors.Num() == 1 && Loop.Errors[0] == TEXT("failed to load character list"));
			TestEqual(TEXT("Character select shows generic server error, not load failure"),
				Widget->GetStatusText(), FString(TEXT("Server error: failed to load character list")));
		}
		else
		{
			bOk = false;
		}
	}

	FAethervaleCharacterSavingRetryTestAccess::Unbind(PC, Net);
	Widget.Reset();
	World->DestroyWorld(false);
	return bOk;
}

#endif // WITH_DEV_AUTOMATION_TESTS
