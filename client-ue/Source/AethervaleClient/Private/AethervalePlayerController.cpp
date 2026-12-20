#include "AethervalePlayerController.h"

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Misc/Paths.h"

#include "AethervaleNetSubsystem.h"
#include "AethervalePlayerCharacter.h"
#include "AethervaleRemoteCharacter.h"
#include "AethervaleSlateWidgets.h"

AAethervalePlayerController::AAethervalePlayerController()
{
	bShowMouseCursor = true;
	bEnableClickEvents = true;
	bEnableMouseOverEvents = true;
}

void AAethervalePlayerController::BeginPlay()
{
	Super::BeginPlay();

	TryLoadHeightmap();

	if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		LocalChar->SetHeightmapSampler(&HeightmapSampler);
		LocalChar->SetInputActive(false);
		LocalChar->OnMoveInputReady.BindLambda(
			[this](uint32 Seq, int32 Forward, int32 Strafe, int32 Turn, double YawRad, bool bRun)
			{
				if (UGameInstance* GI = GetGameInstance())
				{
					if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
					{
						Net->SendMoveInput(Seq, Forward, Strafe, Turn, YawRad, bRun);
					}
				}
			}
		);
	}

	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			BindNetEvents(Net);
		}
	}

	ShowPhaseWidget(EAethervaleClientPhase::Login);
}

void AAethervalePlayerController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ClearActiveWidget();
	ClearRemoteEntities();
	Super::EndPlay(EndPlayReason);
}

void AAethervalePlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);

	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->PollNetwork(DeltaTime);

			if (CurrentPhase == EAethervaleClientPhase::InWorld && ZoneChatWidget.IsValid())
			{
				if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
				{
					const FVector Pos = LocalChar->GetPredictedWirePosition();
					ZoneChatWidget->SetHudStatus(FString::Printf(
						TEXT("Zone 1: Aethervale | %.0f ms | Pos (%.1f, %.1f, %.1f)"),
						Net->GetLastRttMs(),
						Pos.X,
						Pos.Y,
						Pos.Z
					));
				}
			}
		}
	}
}

void AAethervalePlayerController::TryLoadHeightmap()
{
	const FString RelativePath = FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain/zone_1_heightmap.r16"));
	const FString FullPath = FPaths::ConvertRelativePathToFull(RelativePath);
	const FTCHARToUTF8 PathUtf8(*FullPath);
	HeightmapSampler.LoadFromR16File(std::string(PathUtf8.Get(), PathUtf8.Length()));
}

void AAethervalePlayerController::BindNetEvents(UAethervaleNetSubsystem* Net)
{
	Net->OnWelcome.AddUObject(this, &AAethervalePlayerController::OnNetWelcome);
	Net->OnAuthOk.AddUObject(this, &AAethervalePlayerController::OnNetAuthOk);
	Net->OnAuthError.AddUObject(this, &AAethervalePlayerController::OnNetAuthError);
	Net->OnDisconnected.AddUObject(this, &AAethervalePlayerController::OnNetDisconnected);
	Net->OnCharacterList.AddUObject(this, &AAethervalePlayerController::OnNetCharacterList);
	Net->OnEnterWorldOk.AddUObject(this, &AAethervalePlayerController::OnNetEnterWorldOk);
	Net->OnWorldSnapshot.AddUObject(this, &AAethervalePlayerController::OnNetWorldSnapshot);
	Net->OnEntitySpawn.AddUObject(this, &AAethervalePlayerController::OnNetEntitySpawn);
	Net->OnEntityDespawn.AddUObject(this, &AAethervalePlayerController::OnNetEntityDespawn);
	Net->OnChatMessage.AddUObject(this, &AAethervalePlayerController::OnNetChatMessage);
	Net->OnServerError.AddUObject(this, &AAethervalePlayerController::OnNetServerError);
}

void AAethervalePlayerController::ClearActiveWidget()
{
	if (ActiveViewportWidget.IsValid() && GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->RemoveViewportWidgetContent(ActiveViewportWidget.ToSharedRef());
	}
	ActiveViewportWidget.Reset();
	LoginWidget.Reset();
	CharSelectWidget.Reset();
	ZoneChatWidget.Reset();
}

void AAethervalePlayerController::ShowPhaseWidget(EAethervaleClientPhase NewPhase)
{
	CurrentPhase = NewPhase;
	ClearActiveWidget();

	if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		LocalChar->SetInputActive(NewPhase == EAethervaleClientPhase::InWorld);
	}

	if (!GEngine || !GEngine->GameViewport)
	{
		return;
	}

	if (NewPhase == EAethervaleClientPhase::Login)
	{
		SAssignNew(LoginWidget, SAethervaleLoginWidget)
			.OnLoginSubmitted_Lambda([this](const FString& Host, int32 Port, const FString& Email, const FString& Pass) {
				HandleLoginSubmit(Host, Port, Email, Pass, false);
			})
			.OnRegisterSubmitted_Lambda([this](const FString& Host, int32 Port, const FString& Email, const FString& Pass) {
				HandleLoginSubmit(Host, Port, Email, Pass, true);
			});
		ActiveViewportWidget = LoginWidget;
		SetInputMode(FInputModeUIOnly());
	}
	else if (NewPhase == EAethervaleClientPhase::CharacterSelect)
	{
		SAssignNew(CharSelectWidget, SAethervaleCharSelectWidget)
			.OnEnterWorld_UObject(this, &AAethervalePlayerController::HandleEnterWorldRequest)
			.OnDeleteCharacter_UObject(this, &AAethervalePlayerController::HandleDeleteCharacter)
			.OnCreateCharacter_UObject(this, &AAethervalePlayerController::HandleCreateCharacter)
			.OnLogout_UObject(this, &AAethervalePlayerController::HandleLogout);
		ActiveViewportWidget = CharSelectWidget;
		SetInputMode(FInputModeUIOnly());
	}
	else
	{
		SAssignNew(ZoneChatWidget, SAethervaleZoneChatWidget)
			.OnChatSubmitted_UObject(this, &AAethervalePlayerController::HandleChatSubmit)
			.OnReturnToCharSelect_UObject(this, &AAethervalePlayerController::HandleReturnToCharSelect);
		ActiveViewportWidget = ZoneChatWidget;
		FInputModeGameAndUI Mode;
		Mode.SetHideCursorDuringCapture(false);
		SetInputMode(Mode);
	}

	if (ActiveViewportWidget.IsValid())
	{
		GEngine->GameViewport->AddViewportWidgetContent(ActiveViewportWidget.ToSharedRef(), 10);
	}
}

void AAethervalePlayerController::ClearRemoteEntities()
{
	for (auto& Pair : RemoteEntities)
	{
		if (AAethervaleRemoteCharacter* Actor = Pair.Value.Get())
		{
			Actor->Destroy();
		}
	}
	RemoteEntities.Empty();
}

void AAethervalePlayerController::HandleLoginSubmit(const FString& Host, int32 Port, const FString& Email, const FString& Password, bool bRegister)
{
	PendingAuthEmail = Email;
	PendingAuthPassword = Password;
	bPendingRegister = bRegister;

	if (LoginWidget.IsValid())
	{
		LoginWidget->SetStatusText(FString::Printf(TEXT("Connecting to %s:%d..."), *Host, Port));
	}

	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->ConnectToServer(Host, Port);
		}
	}
}

void AAethervalePlayerController::HandleCreateCharacter(const FString& Name, const FString& ClassId, int32 PrimaryColor, int32 AccentColor)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendCharacterCreate(Name, ClassId, PrimaryColor, AccentColor);
		}
	}
}

void AAethervalePlayerController::HandleEnterWorldRequest(int64 CharacterId)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendCharacterEnterWorld(CharacterId);
		}
	}
}

void AAethervalePlayerController::HandleDeleteCharacter(int64 CharacterId)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendCharacterDelete(CharacterId);
		}
	}
}

void AAethervalePlayerController::HandleLogout()
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendAuthLogout();
			Net->Disconnect();
		}
	}
	ClearRemoteEntities();
	ShowPhaseWidget(EAethervaleClientPhase::Login);
}

void AAethervalePlayerController::HandleReturnToCharSelect()
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendReturnToCharacterSelect();
			Net->SendCharacterList();
		}
	}
	ClearRemoteEntities();
	ShowPhaseWidget(EAethervaleClientPhase::CharacterSelect);
}

void AAethervalePlayerController::HandleChatSubmit(const FString& Text)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendChatSend(Text, TEXT("zone"));
		}
	}
}

void AAethervalePlayerController::OnNetWelcome(int32 ProtocolVersion, const FString& ServerVersion)
{
	if (LoginWidget.IsValid())
	{
		LoginWidget->SetStatusText(FString::Printf(TEXT("Connected (v%d / %s). Authenticating..."), ProtocolVersion, *ServerVersion));
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			if (bPendingRegister)
			{
				Net->SendAuthRegister(PendingAuthEmail, PendingAuthPassword);
			}
			else
			{
				Net->SendAuthLogin(PendingAuthEmail, PendingAuthPassword);
			}
		}
	}
}

void AAethervalePlayerController::OnNetAuthOk(int64 AccountId, const FString& Email)
{
	ShowPhaseWidget(EAethervaleClientPhase::CharacterSelect);
	if (CharSelectWidget.IsValid())
	{
		CharSelectWidget->SetStatusText(FString::Printf(TEXT("Signed in as %s (Account #%lld)"), *Email, AccountId));
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendCharacterList();
		}
	}
}

void AAethervalePlayerController::OnNetAuthError(const FString& Message)
{
	if (LoginWidget.IsValid())
	{
		LoginWidget->SetStatusText(FString::Printf(TEXT("Auth error: %s"), *Message));
	}
}

void AAethervalePlayerController::OnNetDisconnected(const FString& Reason)
{
	ClearRemoteEntities();
	ShowPhaseWidget(EAethervaleClientPhase::Login);
	if (LoginWidget.IsValid())
	{
		LoginWidget->SetStatusText(Reason);
	}
}

void AAethervalePlayerController::OnNetCharacterList(const TArray<FAethervaleCharacterSummary>& Characters)
{
	if (CharSelectWidget.IsValid())
	{
		CharSelectWidget->SetCharacters(Characters);
	}
}

void AAethervalePlayerController::OnNetEnterWorldOk(int64 EntityId, const FAethervaleEntityState& SelfState)
{
	LocalEntityId = EntityId;
	ClearRemoteEntities();
	ShowPhaseWidget(EAethervaleClientPhase::InWorld);

	if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		LocalChar->ResetAuthoritativeState(SelfState.WirePosition, SelfState.WireYawRad);
	}
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->AppendChatMessage(TEXT("[System] Entered Zone 1: Aethervale."));
	}
}

void AAethervalePlayerController::OnNetWorldSnapshot(const FAethervaleWorldSnapshotData& Snapshot)
{
	const double NowSec = FPlatformTime::Seconds();
	for (const FAethervaleEntityState& Ent : Snapshot.Entities)
	{
		if (Ent.EntityId == LocalEntityId)
		{
			if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
			{
				LocalChar->ReconcileFromSnapshot(static_cast<uint32>(Snapshot.AckSeq), Ent.WirePosition, Ent.WireYawRad);
			}
		}
		else
		{
			UpsertRemoteEntity(Ent, NowSec);
		}
	}
}

void AAethervalePlayerController::OnNetEntitySpawn(const FAethervaleEntityState& EntityState)
{
	if (EntityState.EntityId == LocalEntityId)
	{
		return;
	}
	UpsertRemoteEntity(EntityState, FPlatformTime::Seconds());
}

void AAethervalePlayerController::OnNetEntityDespawn(int64 EntityId)
{
	if (TWeakObjectPtr<AAethervaleRemoteCharacter>* Found = RemoteEntities.Find(EntityId))
	{
		if (AAethervaleRemoteCharacter* Actor = Found->Get())
		{
			Actor->Destroy();
		}
		RemoteEntities.Remove(EntityId);
	}
}

void AAethervalePlayerController::OnNetChatMessage(const FAethervaleChatEntry& Entry)
{
	if (ZoneChatWidget.IsValid())
	{
		const FString Line = FString::Printf(TEXT("[%s] %s: %s"), *Entry.Channel, *Entry.SenderName, *Entry.Text);
		ZoneChatWidget->AppendChatMessage(Line);
	}
}

void AAethervalePlayerController::OnNetServerError(const FString& Message)
{
	if (LoginWidget.IsValid())
	{
		LoginWidget->SetStatusText(FString::Printf(TEXT("Server error: %s"), *Message));
	}
	else if (CharSelectWidget.IsValid())
	{
		CharSelectWidget->SetStatusText(FString::Printf(TEXT("Server error: %s"), *Message));
	}
	else if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->AppendChatMessage(FString::Printf(TEXT("[Error] %s"), *Message));
	}
}

void AAethervalePlayerController::UpsertRemoteEntity(const FAethervaleEntityState& State, double NowSeconds)
{
	if (TWeakObjectPtr<AAethervaleRemoteCharacter>* Existing = RemoteEntities.Find(State.EntityId))
	{
		if (AAethervaleRemoteCharacter* Actor = Existing->Get())
		{
			Actor->PushServerSnapshot(NowSeconds, State.WirePosition, State.WireYawRad);
			return;
		}
		RemoteEntities.Remove(State.EntityId);
	}

	if (UWorld* World = GetWorld())
	{
		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (AAethervaleRemoteCharacter* Spawned = World->SpawnActor<AAethervaleRemoteCharacter>(
			AAethervaleRemoteCharacter::StaticClass(),
			FVector::ZeroVector,
			FRotator::ZeroRotator,
			SpawnParams))
		{
			Spawned->InitEntity(State);
			RemoteEntities.Add(State.EntityId, Spawned);
		}
	}
}
