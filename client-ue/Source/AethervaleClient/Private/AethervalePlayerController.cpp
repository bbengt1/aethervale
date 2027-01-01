#include "AethervalePlayerController.h"

#include "AethervaleCollision.h"
#include "AethervaleLyraClient.h"
#include "LyraNpc.h"
#include "NpcTalkGesture.h"
#include "NpcInteraction.h"

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Kismet/KismetSystemLibrary.h"
#include "InputCoreTypes.h"
#include "Misc/Paths.h"

#include "AethervaleCombatVfxActor.h"
#include "AethervaleAtmosphereActor.h"
#include "AethervaleLootActor.h"
#include "AethervaleWorldObjectActor.h"
#include "UI/AethervaleCraftingWidget.h"
#include "UI/AethervaleVendorWidget.h"
#include "AethervaleTerrainActor.h"
#include "AethervaleWaterActor.h"
#include "AethervaleZonePropsActor.h"
#include "AethervaleKingsmarket.h"
#include "EngineUtils.h"
#include "AethervaleNetSubsystem.h"
#include "AethervaleAudioSubsystem.h"
#include "AethervalePlayerCharacter.h"
#include "AethervaleRemoteCharacter.h"
#include "AethervaleCharacterRigComponent.h"
#include "AethervaleSlateWidgets.h"
#include "AethervaleLoginStore.h"
#include "UI/AethervaleMinimap.h"
#include "UI/AethervaleZoneBanner.h"
#include "UI/AethervaleUITheme.h"
#include "UI/AethervalePerfWidgets.h"
#include "AethervaleGraphicsSettings.h"
#include "Misc/App.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "AethervaleCoords.h"
#include "UI/AethervaleSettingsWidget.h"
#include "AethervaleSettingsSession.h"

namespace
{
	UAethervaleAudioSubsystem* GetAudioSubsystem(const UObject* Context)
	{
		const UGameInstance* GI = Context ? Context->GetWorld() ? Context->GetWorld()->GetGameInstance() : nullptr : nullptr;
		return GI ? GI->GetSubsystem<UAethervaleAudioSubsystem>() : nullptr;
	}

	void PlayUiClickSound(const UObject* Context)
	{
		if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(Context))
		{
			Audio->PlayUiClick();
		}
	}
}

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

	{
		const FAethervaleLoginStore SavedLogin;
		if (SavedLogin.HasLastLogin())
		{
			LastLoginHost = SavedLogin.GetLastHost();
			LastLoginPort = SavedLogin.GetLastPort();
			LastLoginEmail = SavedLogin.GetLastEmail();
		}
	}

	if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		LocalChar->SetHeightmapSampler(&HeightmapSampler);
		LocalChar->LoadZoneCollision(ActiveZoneId);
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

UAethervaleNetSubsystem* AAethervalePlayerController::GetEnterRetryNet() const
{
#if WITH_DEV_AUTOMATION_TESTS
	if (UAethervaleNetSubsystem* TestNet = EnterRetryTestNet.Get())
	{
		return TestNet;
	}
#endif
	if (UGameInstance* GI = GetGameInstance())
	{
		return GI->GetSubsystem<UAethervaleNetSubsystem>();
	}
	return nullptr;
}

void AAethervalePlayerController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (CurrentPhase == EAethervaleClientPhase::CharacterSelect)
	{
		if (UAethervaleNetSubsystem* Net = GetEnterRetryNet())
		{
			Net->CancelCharacterEnterRetry();
		}
	}
	if (LyraClient)
	{
		LyraClient->ResetPlayback();
	}
	ClearActiveWidget();
	if (FpsOverlay.IsValid() && GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->RemoveViewportWidgetContent(FpsOverlay.ToSharedRef());
	}
	FpsOverlay.Reset();
#if WITH_EDITOR
	if (GIsEditor)
	{
		FAethervaleGraphics::Shutdown();
	}
#endif
	ClearRemoteEntities();
	ClearLootActors();
	ClearWorldObjectActors();
	Super::EndPlay(EndPlayReason);
}

bool AAethervalePlayerController::ShouldAutoCloseCrafting(const FVector& StationWirePos, const FVector& PlayerWirePos)
{
	// Wire coordinates are Y-up meters. The ground plane is X/Z.
	return aethervale::lyra::PlanarDistanceXZ(StationWirePos.X, StationWirePos.Z, PlayerWirePos.X, PlayerWirePos.Z) > 4.5;
}

void AAethervalePlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);
	TickLyra(DeltaTime);

	// Use the undilated wall-clock delta so the overlay and dynamic resolution see real frame times.
	const float RealDelta = static_cast<float>(FApp::GetDeltaTime());
	FAethervaleGraphics::TickDynamicResolution(RealDelta);
	if (FrameCapture.Add(RealDelta))
	{
		ReportFrameCapture();
	}
	if (FpsOverlay.IsValid())
	{
		FpsOverlay->AddFrame(RealDelta);
	}

	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->PollNetwork(DeltaTime);
		}
	}

	if (CurrentPhase == EAethervaleClientPhase::InWorld)
	{
		PollInWorldHotkeys();
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->TickSpellCast(DeltaTime);
			ZoneChatWidget->TickPartyInvite(DeltaTime);
			ZoneChatWidget->TickTradeInvite(DeltaTime);
			if (ZoneChatWidget->IsMailWindowOpen() && ZoneChatWidget->GetMailWindow().IsValid())
			{
				const TSharedPtr<SAethervaleMailWidget> MailWin = ZoneChatWidget->GetMailWindow();
				const int64 MailboxId = MailWin->GetState().GetMailboxObjectId();
				const TWeakObjectPtr<AAethervaleWorldObjectActor>* FoundBox = WorldObjectActors.Find(MailboxId);
				AAethervaleWorldObjectActor* BoxActor = FoundBox ? FoundBox->Get() : nullptr;
				AAethervalePlayerCharacter* MailChar = Cast<AAethervalePlayerCharacter>(GetPawn());
				if (!BoxActor || !MailChar || FAethervaleMailWindowState::ShouldAutoClose(true, MailChar->GetPredictedWirePosition(), BoxActor->GetWirePosition()))
				{
					ZoneChatWidget->CloseMailWindow();
				}
				else if (MailWin->ConsumeRefreshNeeded())
				{
					HandleMailRequestPage(MailWin->GetState().GetCurrentPage());
				}
			}
			if (ZoneChatWidget->IsAuctionHouseOpen() && ZoneChatWidget->GetAuctionWindow().IsValid()
				&& ZoneChatWidget->GetAuctionWindow()->ConsumeRefreshNeeded())
			{
				ZoneChatWidget->GetAuctionWindow()->RequestRefresh();
			}
			ZoneChatWidget->TickGuildInvite(DeltaTime);
			ZoneChatWidget->TickSettings(RealDelta);
			if (ZoneChatWidget->IsCraftingOpen())
			{
				const int64 StationId = ZoneChatWidget->GetActiveCraftingStationId();
				if (const TWeakObjectPtr<AAethervaleWorldObjectActor>* Found = WorldObjectActors.Find(StationId))
				{
					AAethervalePlayerCharacter* CraftChar = Cast<AAethervalePlayerCharacter>(GetPawn());
					if (AAethervaleWorldObjectActor* Station = Found->Get(); Station && CraftChar)
					{
						// Use the live predicted pawn position (same source as the [E] interact check).
						// LocalSelfState.WirePosition is only set on enter-world/zone-transfer, so it was stale
						// and closed the window the same frame it opened.
						if (ShouldAutoCloseCrafting(Station->GetWirePosition(), CraftChar->GetPredictedWirePosition()))
						{
							ZoneChatWidget->CloseCraftingStation();
						}
					}
					else
					{
						ZoneChatWidget->CloseCraftingStation();
					}
				}
				else
				{
					ZoneChatWidget->CloseCraftingStation();
				}
			}
		}
		RefreshInWorldHud();
		UpdateNpcInteraction();
		UpdateNpcTalkGestures();
		if (ZoneChatWidget.IsValid())
		{
			TickVendorWindow(DeltaTime);
		}
	}

	// Phase 14C: advance music/ambience crossfades and footstep cadence (null-safe).
	if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
	{
		const bool bInWorld = CurrentPhase == EAethervaleClientPhase::InWorld;
		float SpeedCm = 0.0f;
		if (bInWorld)
		{
			if (const APawn* LocalPawn = GetPawn())
			{
				const FVector Loc = LocalPawn->GetActorLocation();
				if (bHasLastAudioSamplePos && DeltaTime > KINDA_SMALL_NUMBER)
				{
					SpeedCm = static_cast<float>(FVector::Dist2D(Loc, LastAudioSamplePos) / DeltaTime);
				}
				LastAudioSamplePos = Loc;
				bHasLastAudioSamplePos = true;
			}
		}
		else
		{
			bHasLastAudioSamplePos = false;
		}
		Audio->TickAudio(DeltaTime, SpeedCm, bInWorld);
	}
}

void AAethervalePlayerController::TryLoadHeightmap()
{
	TryLoadHeightmapForZone(ActiveZoneId);
}

void AAethervalePlayerController::TryLoadHeightmapForZone(int32 ZoneId)
{
	const int32 ClampedZone = FAethervaleZones::Resolve(ZoneId);
	const FString RelativePath = FPaths::Combine(
		FPaths::ProjectDir(),
		FString::Printf(TEXT("../protocol/terrain/zone_%d_heightmap.r16"), ClampedZone));
	const FString FullPath = FPaths::ConvertRelativePathToFull(RelativePath);
	const FTCHARToUTF8 PathUtf8(*FullPath);
	if (!HeightmapSampler.LoadFromR16File(std::string(PathUtf8.Get(), PathUtf8.Length())) && ClampedZone == FAethervaleZones::Kingsmarket)
	{
		FAethervaleKingsmarket::LoadHeightmap(ClampedZone, HeightmapSampler);
	}
	if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		LocalChar->LoadZoneCollision(ClampedZone);
	}
}

void AAethervalePlayerController::ApplyZoneSwap(int32 NewZoneId, const FString& ZoneName)
{
	const int32 ClampedZone = FAethervaleZones::Resolve(NewZoneId);
	ActiveZoneId = ClampedZone;
	TryLoadHeightmapForZone(ClampedZone);
	if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
	{
		Audio->SetZone(ClampedZone);
	}

	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<AAethervaleTerrainActor> It(World); It; ++It)
		{
			It->SetZoneId(ClampedZone);
		}
		for (TActorIterator<AAethervaleWaterActor> It(World); It; ++It)
		{
			It->SetZoneId(ClampedZone);
		}
		for (TActorIterator<AAethervaleZonePropsActor> It(World); It; ++It)
		{
			It->SetZoneId(ClampedZone);
		}
		for (TActorIterator<AAethervaleAtmosphereActor> It(World); It; ++It)
		{
			It->SetZoneId(ClampedZone);
		}
	}

	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->SetZoneId(ClampedZone);
	}

	// ADR-0020: pre-warm PSOs the first time each zone loads.
	if (FAethervaleGraphics::IsActive() && !PsoWarmedZones.Contains(ClampedZone))
	{
		PsoWarmedZones.Add(ClampedZone);
		FAethervaleGraphics::PrewarmPsoCache(GetWorld());
	}
}

const FAethervaleTownPortal& AAethervalePlayerController::GetSelectedPortal() const
{
	const TArray<FAethervaleTownPortal>& Portals = FAethervaleKingsmarket::GetZonePortals(ActiveZoneId);
	return Portals.IsValidIndex(TargetedPortalIndex) ? Portals[TargetedPortalIndex] : Portals[0];
}

bool AAethervalePlayerController::IsNearActivePortal(FString* OutPortalId, FString* OutDestName) const
{
	const APawn* LocalPawn = GetPawn();
	if (!LocalPawn)
	{
		return false;
	}
	const FVector Pos = LocalPawn->GetActorLocation();
	const aethervale::WireVec3 WirePos = aethervale::FAethervaleCoords::UnrealToWirePos({Pos.X, Pos.Y, Pos.Z});
	const FAethervaleTownPortal* Best = nullptr;
	double BestDist = aethervale::interaction::kPortalInteractRangeMeters;
	for (const FAethervaleTownPortal& Portal : FAethervaleKingsmarket::GetZonePortals(ActiveZoneId))
	{
		const double DistMeters = aethervale::interaction::PlanarDistanceXZ(WirePos.x, WirePos.z, Portal.WireXZ.X, Portal.WireXZ.Y);
		if (DistMeters <= BestDist && HasInteractionLineOfSight(Portal.WireXZ.X, Portal.WireXZ.Y))
		{
			BestDist = DistMeters;
			Best = &Portal;
		}
	}
	if (!Best)
	{
		return false;
	}
	if (OutPortalId) { *OutPortalId = Best->Id; }
	if (OutDestName) { *OutDestName = FAethervaleMapProjection::GetZoneDisplayName(Best->ToZoneId); }
	return true;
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
	Net->OnNpcVoice.AddUObject(this, &AAethervalePlayerController::OnNetNpcVoice);
	Net->OnServerError.AddUObject(this, &AAethervalePlayerController::OnNetServerError);
	Net->OnEnterWorldStatus.AddUObject(this, &AAethervalePlayerController::OnNetEnterWorldStatus);
	Net->OnAbilityCooldown.AddUObject(this, &AAethervalePlayerController::OnNetAbilityCooldown);
	Net->OnCombatEvent.AddUObject(this, &AAethervalePlayerController::OnNetCombatEvent);
	Net->OnProgressionUpdate.AddUObject(this, &AAethervalePlayerController::OnNetProgressionUpdate);
	Net->OnInventorySync.AddUObject(this, &AAethervalePlayerController::OnNetInventorySync);
	Net->OnEquipmentUpdate.AddUObject(this, &AAethervalePlayerController::OnNetEquipmentUpdate);
	Net->OnLootSpawn.AddUObject(this, &AAethervalePlayerController::OnNetLootSpawn);
	Net->OnLootDespawn.AddUObject(this, &AAethervalePlayerController::OnNetLootDespawn);
	Net->OnQuestSync.AddUObject(this, &AAethervalePlayerController::OnNetQuestSync);
	Net->OnVendorCatalog.AddUObject(this, &AAethervalePlayerController::OnNetVendorCatalog);
	Net->OnServerErrorCode.AddUObject(this, &AAethervalePlayerController::OnNetServerErrorCode);
	Net->OnZoneTransfer.AddUObject(this, &AAethervalePlayerController::OnNetZoneTransfer);
	Net->OnEconomyResult.AddUObject(this, &AAethervalePlayerController::OnNetEconomyResult);
	Net->OnServerRequestError.AddUObject(this, &AAethervalePlayerController::OnNetServerRequestError);
	Net->OnTradeInvited.AddUObject(this, &AAethervalePlayerController::OnNetTradeInvited);
	Net->OnTradeState.AddUObject(this, &AAethervalePlayerController::OnNetTradeState);
	Net->OnTradeClosed.AddUObject(this, &AAethervalePlayerController::OnNetTradeClosed);
	Net->OnMailPage.AddUObject(this, &AAethervalePlayerController::OnNetMailPage);
	Net->OnMailDetail.AddUObject(this, &AAethervalePlayerController::OnNetMailDetail);
	Net->OnMailNotice.AddUObject(this, &AAethervalePlayerController::OnNetMailNotice);
	Net->OnMailBlockList.AddUObject(this, &AAethervalePlayerController::OnNetMailBlockList);
	Net->OnAuctionPage.AddUObject(this, &AAethervalePlayerController::OnNetAuctionPage);
	Net->OnAuctionUpdated.AddUObject(this, &AAethervalePlayerController::OnNetAuctionUpdated);
	Net->OnWorldTimeSync.AddUObject(this, &AAethervalePlayerController::OnNetWorldTimeSync);
	Net->OnWorldObjectSync.AddUObject(this, &AAethervalePlayerController::OnNetWorldObjectSync);
	Net->OnWorldObjectUpdate.AddUObject(this, &AAethervalePlayerController::OnNetWorldObjectUpdate);
	Net->OnPartyInviteReceived.AddUObject(this, &AAethervalePlayerController::OnNetPartyInviteReceived);
	Net->OnPartySync.AddUObject(this, &AAethervalePlayerController::OnNetPartySync);
	Net->OnWhisperReceived.AddUObject(this, &AAethervalePlayerController::OnNetWhisperReceived);
	Net->OnFriendListSync.AddUObject(this, &AAethervalePlayerController::OnNetFriendListSync);
	Net->OnGuildInviteReceived.AddUObject(this, &AAethervalePlayerController::OnNetGuildInviteReceived);
	Net->OnGuildSync.AddUObject(this, &AAethervalePlayerController::OnNetGuildSync);
	Net->OnCraftRecipesSync.AddUObject(this, &AAethervalePlayerController::OnNetCraftRecipesSync);
	Net->OnCraftResult.AddUObject(this, &AAethervalePlayerController::OnNetCraftResult);
}

void AAethervalePlayerController::ClearActiveWidget()
{
	if (ActiveViewportWidget.IsValid() && GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->RemoveViewportWidgetContent(ActiveViewportWidget.ToSharedRef());
	}
	if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsSettingsPanelOpen())
	{
		ZoneChatWidget->SetSettingsPanelOpen(false); // Drops an unconfirmed display change.
	}
	ActiveViewportWidget.Reset();
	LoginWidget.Reset();
	CharSelectWidget.Reset();
	ZoneChatWidget.Reset();
}

void AAethervalePlayerController::ShowPhaseWidget(EAethervaleClientPhase NewPhase)
{
	if (CurrentPhase == EAethervaleClientPhase::CharacterSelect && NewPhase != EAethervaleClientPhase::CharacterSelect)
	{
		if (UAethervaleNetSubsystem* Net = GetEnterRetryNet())
		{
			Net->CancelCharacterEnterRetry();
		}
	}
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
			.InitialHost(LastLoginHost)
			.InitialPort(LastLoginPort)
			.InitialEmail(LastLoginEmail)
			.LoginStore(MakeShared<FAethervaleLoginStore>())
			.OnLoginSubmitted_Lambda([this](const FString& Host, int32 Port, const FString& Email, const FString& Pass) {
				HandleLoginSubmit(Host, Port, Email, Pass, false);
			})
			.OnRegisterSubmitted_Lambda([this](const FString& Host, int32 Port, const FString& Email, const FString& Pass) {
				HandleLoginSubmit(Host, Port, Email, Pass, true);
			})
			.OnQuitGame_Lambda([this]() { HandleLoginQuitGame(); });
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
			.OnMouseSensitivityChanged_UObject(this, &AAethervalePlayerController::HandleMouseSensitivityChanged)
			.OnPartyMemberClicked_UObject(this, &AAethervalePlayerController::HandlePartyMemberClicked)
			.OnPartyKickClicked_UObject(this, &AAethervalePlayerController::HandlePartyKickClicked)
			.OnPartyLeaveClicked_UObject(this, &AAethervalePlayerController::HandlePartyLeaveClicked)
			.OnPartyInviteResponded_UObject(this, &AAethervalePlayerController::HandlePartyInviteResponded)
			.OnInviteTargetClicked_UObject(this, &AAethervalePlayerController::HandleInviteTargetClicked)
			.OnFriendAddClicked_UObject(this, &AAethervalePlayerController::HandleFriendAdd)
			.OnFriendRemoveClicked_UObject(this, &AAethervalePlayerController::HandleFriendRemove)
			.OnGuildCreateClicked_UObject(this, &AAethervalePlayerController::HandleGuildCreate)
			.OnGuildInviteClicked_UObject(this, &AAethervalePlayerController::HandleGuildInvite)
			.OnGuildInviteResponded_UObject(this, &AAethervalePlayerController::HandleGuildInviteResponded)
			.OnGuildKickClicked_UObject(this, &AAethervalePlayerController::HandleGuildKick)
			.OnGuildPromoteClicked_UObject(this, &AAethervalePlayerController::HandleGuildPromote)
			.OnGuildSetMotdClicked_UObject(this, &AAethervalePlayerController::HandleGuildSetMotd)
			.OnGuildLeaveClicked_UObject(this, &AAethervalePlayerController::HandleGuildLeave)
			.OnGuildDisbandClicked_UObject(this, &AAethervalePlayerController::HandleGuildDisband)
			.OnCraftClicked_UObject(this, &AAethervalePlayerController::HandleCraftRequested)
			.OnReturnToCharSelect_UObject(this, &AAethervalePlayerController::HandleReturnToCharSelect)
			.OnAbilitySlotClicked_UObject(this, &AAethervalePlayerController::HandleUseAbilitySlot)
			.OnClearTargetClicked_UObject(this, &AAethervalePlayerController::HandleClearTarget)
			.OnLootNearbyClicked_UObject(this, &AAethervalePlayerController::HandleLootNearby)
			.OnItemEquipClicked_UObject(this, &AAethervalePlayerController::HandleItemEquip)
			.OnItemUnequipClicked_UObject(this, &AAethervalePlayerController::HandleItemUnequip)
			.OnItemUseClicked_UObject(this, &AAethervalePlayerController::HandleItemUse)
			.OnItemDropClicked_UObject(this, &AAethervalePlayerController::HandleItemDrop)
			.OnQuestAcceptClicked_UObject(this, &AAethervalePlayerController::HandleQuestAccept)
			.OnQuestAbandonClicked_UObject(this, &AAethervalePlayerController::HandleQuestAbandon)
			.OnQuestTurnInClicked_UObject(this, &AAethervalePlayerController::HandleQuestTurnIn)
			.OnVendorBuyClicked_UObject(this, &AAethervalePlayerController::HandleVendorBuy)
			.OnVendorSellClicked_UObject(this, &AAethervalePlayerController::HandleVendorSell)
			.OnTradeInviteResponded_UObject(this, &AAethervalePlayerController::HandleTradeInviteResponded)
			.OnTradeSetOffer_UObject(this, &AAethervalePlayerController::HandleTradeSetOffer)
			.OnTradeConfirm_UObject(this, &AAethervalePlayerController::HandleTradeConfirm)
			.OnTradeCancel_UObject(this, &AAethervalePlayerController::HandleTradeCancel)
			.OnMailRequestPage_UObject(this, &AAethervalePlayerController::HandleMailRequestPage)
			.OnMailRead_UObject(this, &AAethervalePlayerController::HandleMailRead)
			.OnMailClaim_UObject(this, &AAethervalePlayerController::HandleMailClaim)
			.OnMailReturn_UObject(this, &AAethervalePlayerController::HandleMailReturn)
			.OnMailDelete_UObject(this, &AAethervalePlayerController::HandleMailDelete)
			.OnMailSend_UObject(this, &AAethervalePlayerController::HandleMailSend)
			.OnMailBlock_UObject(this, &AAethervalePlayerController::HandleMailBlock)
			.OnMailUnblock_UObject(this, &AAethervalePlayerController::HandleMailUnblock)
			.OnAuctionSearch_UObject(this, &AAethervalePlayerController::HandleAuctionSearch)
			.OnAuctionCreate_UObject(this, &AAethervalePlayerController::HandleAuctionCreate)
			.OnAuctionBid_UObject(this, &AAethervalePlayerController::HandleAuctionBid)
			.OnAuctionBuyout_UObject(this, &AAethervalePlayerController::HandleAuctionBuyout)
			.OnAuctionCancelListing_UObject(this, &AAethervalePlayerController::HandleAuctionCancelListing)
			.OnAuctionClose_UObject(this, &AAethervalePlayerController::HandleAuctionClose);
		ZoneChatWidget->SetMouseSensitivityScale(AAethervalePlayerCharacter::LoadMouseSensitivityScale());
		AttachSettings();
		ActiveViewportWidget = ZoneChatWidget;
		FInputModeGameAndUI Mode;
		Mode.SetHideCursorDuringCapture(false);
		SetInputMode(Mode);
	}

	if (ActiveViewportWidget.IsValid())
	{
		GEngine->GameViewport->AddViewportWidgetContent(ActiveViewportWidget.ToSharedRef(), 10);
	}
	SyncFpsOverlay();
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

void AAethervalePlayerController::ClearLootActors()
{
	for (auto& Pair : LootActors)
	{
		if (AAethervaleLootActor* Actor = Pair.Value.Get())
		{
			Actor->Destroy();
		}
	}
	LootActors.Empty();
}

void AAethervalePlayerController::ClearWorldObjectActors()
{
	for (auto& Pair : WorldObjectActors)
	{
		if (AAethervaleWorldObjectActor* Actor = Pair.Value.Get())
		{
			Actor->Destroy();
		}
	}
	WorldObjectActors.Empty();
}

bool AAethervalePlayerController::IsChatInputFocused() const
{
	return ZoneChatWidget.IsValid() && ZoneChatWidget->IsChatInputFocused();
}

void AAethervalePlayerController::PollInWorldHotkeys()
{
	if (IsChatInputFocused())
	{
		return;
	}

	if (WasInputKeyJustPressed(EKeys::LeftMouseButton))
	{
		float MouseX = 0.0f;
		float MouseY = 0.0f;
		if (GetMousePosition(MouseX, MouseY))
		{
			LmbPressScreenPos = FVector2D(MouseX, MouseY);
			bLmbTrackingClick = true;
		}
	}
	if (bLmbTrackingClick && WasInputKeyJustReleased(EKeys::LeftMouseButton))
	{
		bLmbTrackingClick = false;
		float MouseX = 0.0f;
		float MouseY = 0.0f;
		if (GetMousePosition(MouseX, MouseY))
		{
			if (FVector2D::Distance(LmbPressScreenPos, FVector2D(MouseX, MouseY)) <= 8.0f)
			{
				HandleClickTarget();
			}
		}
	}

	// ADR-0022 section 2: a right-click (released within the same 8 px tolerance the left-click uses)
	// on a friendly NPC targets it and interacts. A right-click drag still steers the camera.
	if (WasInputKeyJustPressed(EKeys::RightMouseButton))
	{
		float MouseX = 0.0f;
		float MouseY = 0.0f;
		if (GetMousePosition(MouseX, MouseY))
		{
			RmbPressScreenPos = FVector2D(MouseX, MouseY);
			bRmbTrackingClick = true;
		}
	}
	if (bRmbTrackingClick && WasInputKeyJustReleased(EKeys::RightMouseButton))
	{
		bRmbTrackingClick = false;
		float MouseX = 0.0f;
		float MouseY = 0.0f;
		if (GetMousePosition(MouseX, MouseY)
			&& aethervale::interaction::IsRightClickNotDrag(RmbPressScreenPos.X, RmbPressScreenPos.Y, MouseX, MouseY))
		{
			HandleRightClickInteract();
		}
	}

	if (WasInputKeyJustPressed(EKeys::Tab)) { HandleCycleTarget(); }
	if (WasInputKeyJustPressed(FAethervaleHotkeys::Back()))
	{
		if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetSettingsWidget().IsValid()
			&& ZoneChatWidget->GetSettingsWidget()->IsAwaitingQuitGame())
		{
			ZoneChatWidget->GetSettingsWidget()->CancelQuitGame();
		}
		else if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsCraftingOpen())
		{
			ZoneChatWidget->CloseCraftingStation();
		}
		else if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsSocialPanelOpen())
		{
			ZoneChatWidget->SetSocialPanelOpen(false);
		}
		else if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsSettingsPanelOpen())
		{
			ZoneChatWidget->SetSettingsPanelOpen(false);
		}
		else if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsWorldMapOpen())
		{
			ZoneChatWidget->SetWorldMapOpen(false);
		}
		else if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsCharacterSheetOpen())
		{
			ZoneChatWidget->SetCharacterSheetOpen(false);
		}
		else if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsBagOpen())
		{
			ZoneChatWidget->SetBagOpen(false);
		}
		else if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsQuestDialogOpen())
		{
			ZoneChatWidget->CloseQuestDialog();
		}
		else if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsTradeWindowOpen())
		{
			if (ZoneChatWidget->GetTradeWindow().IsValid())
			{
				HandleTradeCancel(ZoneChatWidget->GetTradeWindow()->GetState().GetTradeId());
			}
			ZoneChatWidget->CloseTradeWindow();
		}
		else if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsMailWindowOpen())
		{
			ZoneChatWidget->CloseMailWindow();
		}
		else if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsAuctionHouseOpen())
		{
			HandleAuctionClose();
		}
		else if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsVendorPanelOpen())
		{
			ZoneChatWidget->CloseVendorPanel();
		}
		else if (CurrentTargetId != 0 || TargetedWorldObjectId != 0 || TargetedLootId != 0 || bPortalTargeted)
		{
			HandleClearTarget();
		}
		else if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->SetSettingsPanelOpen(true);
		}
	}
	if (WasInputKeyJustPressed(EKeys::M) && ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->ToggleWorldMap();
	}
	if (WasInputKeyJustPressed(EKeys::One)) { HandleUseAbilitySlot(0); }
	if (WasInputKeyJustPressed(EKeys::Two)) { HandleUseAbilitySlot(1); }
	if (WasInputKeyJustPressed(EKeys::Three)) { HandleUseAbilitySlot(2); }
	if (WasInputKeyJustPressed(EKeys::Four)) { HandleUseAbilitySlot(3); }
	if (WasInputKeyJustPressed(EKeys::E)) { HandleLootNearby(); }
	// Architect's ruling: F behaves exactly like E.
	if (WasInputKeyJustPressed(FAethervaleHotkeys::Interact())) { HandleLootNearby(); }
	if ((WasInputKeyJustPressed(EKeys::I) || WasInputKeyJustPressed(EKeys::B)) && ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->ToggleInventory();
	}
	if (WasInputKeyJustPressed(EKeys::C) && ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->ToggleCharacterSheet();
	}
	const FKey PanelKeys[] = {FAethervaleHotkeys::Social(), FAethervaleHotkeys::Settings(), FAethervaleHotkeys::FpsOverlay()};
	for (const FKey& Key : PanelKeys)
	{
		if (!WasInputKeyJustPressed(Key))
		{
			continue;
		}
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->HandlePanelHotkey(Key);
		}
		else if (Key == FAethervaleHotkeys::FpsOverlay())
		{
			HandleGraphicsCommand(TEXT("/gfx fps toggle"));
		}
	}
}

FString AAethervalePlayerController::FormatHudStatus(int32 InZoneId, double RttMs, const FVector& WirePos)
{
	const int32 ClampedZone = FAethervaleZones::Resolve(InZoneId);
	return FString::Printf(
		TEXT("Zone %d: %s | %.0f ms | Pos (%.1f, %.1f, %.1f)"),
		ClampedZone,
		*FAethervaleMapProjection::GetZoneDisplayName(ClampedZone),
		RttMs, WirePos.X, WirePos.Y, WirePos.Z
	);
}

void AAethervalePlayerController::RefreshInWorldHud()
{
	if (!ZoneChatWidget.IsValid())
	{
		return;
	}

	double RttMs = 0.0;
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			RttMs = Net->GetLastRttMs();
		}
	}

	if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		const FVector Pos = LocalChar->GetPredictedWirePosition();
		ZoneChatWidget->SetHudStatus(FormatHudStatus(ActiveZoneId, RttMs, Pos));
	}

	ZoneChatWidget->SetPlayerVitals(LocalSelfState);
	// Target Unit Frame (ADR-0014 Phase 13A)
	AAethervaleRemoteCharacter* ActiveTarget = nullptr;
	if (CurrentTargetId > 0)
	{
		if (TWeakObjectPtr<AAethervaleRemoteCharacter>* Found = RemoteEntities.Find(CurrentTargetId))
		{
			ActiveTarget = Found->Get();
		}
		if (ActiveTarget)
		{
			ZoneChatWidget->SetTargetEntityVitals(
				true,
				ActiveTarget->GetDisplayName(),
				ActiveTarget->GetLevel(),
				ActiveTarget->GetEntityKind(),
				ActiveTarget->GetArchetype(),
				ActiveTarget->GetHp(),
				ActiveTarget->GetMaxHp(),
				ActiveTarget->GetEntityState(),
				ActiveTarget->GetEffects());
		}
		else
		{
			CurrentTargetId = 0;
			ZoneChatWidget->SetTargetEntityVitals(false, FString(), 0, FString(), FString(), 0, 0, FString(), {});
		}
	}
	else
	{
		if (TargetedWorldObjectId != 0 && GetTargetedWorldObject() == nullptr)
		{
			ClearWorldObjectTarget();
			ClearLootTarget();
			ClearPortalTarget();
		}
		if (TargetedLootId != 0 && GetTargetedLoot() == nullptr)
		{
			ClearLootTarget();
		}
		ZoneChatWidget->SetTargetEntityVitals(false, FString(), 0, FString(), FString(), 0, 0, FString(), {});
	}

	// Ornate Action Bar with custom OnPaint cooldown sweep & state tinting
	double TargetDistanceMeters = 0.0;
	if (ActiveTarget)
	{
		if (const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
		{
			const FVector PlayerWire = LocalChar->GetPredictedWirePosition();
			const FVector TargetWire = ActiveTarget->GetLatestWirePosition();
			TargetDistanceMeters = aethervale::lyra::PlanarDistanceXZ(PlayerWire.X, PlayerWire.Z, TargetWire.X, TargetWire.Z);
		}
	}

	const FLinearColor ClassAccent = FAethervaleUITheme::GetClassColor(LocalSelfState.ClassId);
	TArray<FAethervaleActionSlotView> SlotViews;
	SlotViews.Reserve(SAethervaleActionBar::NumSlots);
	for (int32 i = 0; i < SAethervaleActionBar::NumSlots; ++i)
	{
		FAethervaleActionSlotView View;
		View.Keybind = FString::Printf(TEXT("%d"), i + 1);
		View.AccentColor = ClassAccent;
		if (static_cast<size_t>(i) < ClassAbilities.size())
		{
			const aethervale::FAbilitySpec& Spec = ClassAbilities[static_cast<size_t>(i)];
			View.bAssigned = true;
			View.AbilityId = UTF8_TO_TCHAR(Spec.id.c_str());
			View.DisplayName = UTF8_TO_TCHAR(Spec.display_name.c_str());
			{
				TArray<FString> Words;
				View.DisplayName.ParseIntoArrayWS(Words);
				if (Words.Num() >= 2 && Words[0].Len() > 0 && Words[1].Len() > 0)
				{
					View.ShortGlyph = (Words[0].Left(1) + Words[1].Left(1)).ToUpper();
					if (View.DisplayName.Len() > 9)
					{
						View.DisplayName = Words.Last();
					}
				}
				else
				{
					View.ShortGlyph = View.DisplayName.Left(2).ToUpper();
				}
			}
			View.RemainingCooldownSec = CooldownTracker.GetRemainingSeconds(
				Spec.id,
				static_cast<uint64_t>(FMath::Max<int64>(0, CurrentServerTick)));
			View.TotalCooldownSec = static_cast<double>(Spec.cooldown_ms) / 1000.0;
			View.bRequiresTarget = Spec.requires_target;
			View.bHasValidTarget = (!Spec.requires_target) || (ActiveTarget != nullptr && ActiveTarget->GetHp() > 0);
			const double MaxRange = LocalSelfState.ClassId.Equals(TEXT("warrior"), ESearchCase::IgnoreCase) ? 4.5 : 22.0;
			View.bOutOfRange = Spec.requires_target && ActiveTarget != nullptr && TargetDistanceMeters > MaxRange;
			View.bOutOfResource = (LocalSelfState.ResourceType.Equals(TEXT("mana"), ESearchCase::IgnoreCase) && LocalSelfState.Resource < 10);
		}
		SlotViews.Add(View);
	}
	ZoneChatWidget->SetActionBarSlots(SlotViews);

	// Update Minimap & World Map (ADR-0014 Phase 13B)
	if (const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		const FVector PlayerPos = LocalChar->GetPredictedWirePosition();
		const FVector2D PlayerXZ(PlayerPos.X, PlayerPos.Z);
		const float PlayerYawDeg = LocalChar->GetActorRotation().Yaw;

		// Determine active quest marker (! available, ? completed) for quest givers
		FString QuestGiverMarker;
		for (const FAethervaleQuestEntry& Q : CachedQuests)
		{
			if (Q.Status == TEXT("completed") || (Q.Status == TEXT("active") && Q.Progress >= Q.Required))
			{
				QuestGiverMarker = TEXT("?");
				break;
			}
			if (Q.Status == TEXT("available") && QuestGiverMarker.IsEmpty())
			{
				QuestGiverMarker = TEXT("!");
			}
		}

		TArray<FAethervaleMapBlip> MapBlips;
		MapBlips.Reserve(RemoteEntities.Num());
		for (const auto& Pair : RemoteEntities)
		{
			if (const AAethervaleRemoteCharacter* Remote = Pair.Value.Get())
			{
				const FVector RPos = Remote->GetLatestWirePosition();
				FAethervaleMapBlip Blip;
				Blip.WireXZ = FVector2D(RPos.X, RPos.Z);
				Blip.Label = Remote->GetDisplayName();
				Blip.EntityKind = Remote->GetEntityKind();
				Blip.Archetype = Remote->GetArchetype();
				Blip.bIsAlive = Remote->IsAlive();
				Blip.bIsTargeted = (Remote->GetEntityId() == CurrentTargetId);
				if (Remote->IsQuestGiver())
				{
					Blip.QuestMarker = QuestGiverMarker;
				}
				MapBlips.Add(MoveTemp(Blip));
			}
		}
		ZoneChatWidget->UpdateMapState(PlayerXZ, PlayerYawDeg, MapBlips);
	}

	// Interaction prompt only for the currently targeted/selected thing, never just for being nearby.
	const FString InteractionPrompt = BuildCurrentInteractionPrompt();
	ZoneChatWidget->SetNearbyLoot(!InteractionPrompt.IsEmpty(), InteractionPrompt);

	if (UWorld* World = GetWorld())
	{
		if (TActorIterator<AAethervaleAtmosphereActor> It(World); It)
		{
			const float Tod = It->GetTimeOfDayHours();
			const FString ClockStr = FString::Printf(
				TEXT("%s · %s"),
				*AAethervaleAtmosphereActor::FormatWorldClock(Tod),
				*AAethervaleAtmosphereActor::GetTimeOfDayPhaseLabel(Tod));
			ZoneChatWidget->SetWorldClockText(ClockStr);
			for (TActorIterator<AAethervaleZonePropsActor> PIt(World); PIt; ++PIt)
			{
				PIt->SetWorldTimeOfDay(Tod);
			}
		}
	}
}

int64 AAethervalePlayerController::FindNearestLootDropId(double MaxRangeMeters) const
{
	const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (!LocalChar)
	{
		return 0;
	}
	const FVector PlayerPos = LocalChar->GetPredictedWirePosition();
	const double MaxDistSq = MaxRangeMeters * MaxRangeMeters;
	double BestDistSq = MaxDistSq + 1.0;
	int64 BestLootId = 0;

	for (const auto& Pair : LootActors)
	{
		if (const AAethervaleLootActor* Actor = Pair.Value.Get())
		{
			const FVector DropPos = Actor->GetWirePosition();
			const double Dx = DropPos.X - PlayerPos.X;
			const double Dz = DropPos.Z - PlayerPos.Z;
			const double DistSq = Dx * Dx + Dz * Dz;
			if (DistSq <= MaxDistSq && DistSq < BestDistSq && HasInteractionLineOfSight(DropPos.X, DropPos.Z))
			{
				BestDistSq = DistSq;
				BestLootId = Pair.Key;
			}
		}
	}
	return BestLootId;
}

FString AAethervalePlayerController::ResolveEntityDisplayName(int64 EntityId) const
{
	if (EntityId == LocalEntityId)
	{
		return LocalSelfState.Name.IsEmpty() ? TEXT("You") : LocalSelfState.Name;
	}
	if (const TWeakObjectPtr<AAethervaleRemoteCharacter>* Found = RemoteEntities.Find(EntityId))
	{
		if (const AAethervaleRemoteCharacter* Actor = Found->Get())
		{
			return Actor->GetDisplayName();
		}
	}
	return FString::Printf(TEXT("Entity#%lld"), EntityId);
}

bool AAethervalePlayerController::ValidateLoginPort(int32 Port, SAethervaleLoginWidget* Widget)
{
	if (FAethervaleLoginStore::IsValidPort(Port))
	{
		return true;
	}
	if (Widget)
	{
		Widget->SetStatusText(FAethervaleLoginStore::InvalidPortMessage);
	}
	return false;
}

void AAethervalePlayerController::HandleLoginSubmit(const FString& Host, int32 Port, const FString& Email, const FString& Password, bool bRegister)
{
	if (!ValidateLoginPort(Port, LoginWidget.Get()))
	{
		return;
	}
	PendingAuthEmail = Email;
	PendingAuthPassword = Password;
	bPendingRegister = bRegister;
	LastLoginHost = Host.IsEmpty() ? TEXT("127.0.0.1") : Host;
	LastLoginPort = Port;
	LastLoginEmail = Email;
	bLoginErrorShown = false;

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
	if (UGameInstance* LogoutGI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* LogoutNet = LogoutGI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			LogoutNet->CancelCharacterEnterRetry();
		}
	}
	if (LyraClient)
	{
		LyraClient->ResetPlayback();
	}
	if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
	{
		Audio->StopWorldAudio();
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			DisconnectForLogout(Net);
		}
	}
	ClearRemoteEntities();
	ClearLootActors();
	ClearWorldObjectActors();
	ShowPhaseWidget(EAethervaleClientPhase::Login);
}

void AAethervalePlayerController::DisconnectForLogout(UAethervaleNetSubsystem* Net)
{
	if (Net && Net->IsConnected())
	{
		Net->SendAuthLogout();
		// Closing the connection makes the server save and despawn the character immediately.
		Net->Disconnect();
	}
}

void AAethervalePlayerController::HandleQuitGame()
{
	// Flush pending settings and drop any unconfirmed display change before leaving.
	if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsSettingsPanelOpen())
	{
		ZoneChatWidget->SetSettingsPanelOpen(false);
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			if (Net->IsConnected())
			{
				// Same logout path as the Character Select screen.
				HandleLogout();
			}
		}
	}
	// Graceful quit; in Play In Editor this only ends the play session.
	UKismetSystemLibrary::QuitGame(this, this, EQuitPreference::Quit, false);
}

void AAethervalePlayerController::HandleLoginQuitGame()
{
	UKismetSystemLibrary::QuitGame(this, this, EQuitPreference::Quit, false);
}

void AAethervalePlayerController::HandleReturnToCharSelect()
{
	if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
	{
		Audio->StopWorldAudio();
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendReturnToCharacterSelect();
		}
	}
	CurrentTargetId = 0;
	ClearWorldObjectTarget();
	ClearLootTarget();
	ClearPortalTarget();
	CooldownTracker.Clear();
	ClearRemoteEntities();
	ClearLootActors();
	ClearWorldObjectActors();
	CachedPartyState = FAethervalePartySyncData();
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->UpdatePartyState(CachedPartyState, 0, ActiveZoneId);
		ZoneChatWidget->DismissPartyInvite();
		ZoneChatWidget->DismissTradeInvite();
		ZoneChatWidget->CloseTradeWindow();
		ZoneChatWidget->ResetMailAccountState();
		ZoneChatWidget->CloseAuctionHouse();
		ZoneChatWidget->DismissGuildInvite();
		ZoneChatWidget->CloseCraftingStation();
		ZoneChatWidget->SetSocialPanelOpen(false);
	}
	ShowPhaseWidget(EAethervaleClientPhase::CharacterSelect);
}

void AAethervalePlayerController::HandleChatSubmit(const FString& Text)
{
	const FString Trimmed = Text.TrimStartAndEnd();
	// Phase 19A: /gfx spot prints the viewpoint so perf captures can be repeated.
	if (Trimmed.Equals(TEXT("/gfx spot"), ESearchCase::IgnoreCase))
	{
		const AAethervalePlayerCharacter* SpotChar = Cast<AAethervalePlayerCharacter>(GetPawn());
		const UCameraComponent* SpotCam = SpotChar ? SpotChar->FindComponentByClass<UCameraComponent>() : nullptr;
		const USpringArmComponent* SpotBoom = SpotChar ? SpotChar->FindComponentByClass<USpringArmComponent>() : nullptr;
		if (SpotCam && SpotBoom && ZoneChatWidget.IsValid())
		{
			const FVector Loc = SpotChar->GetActorLocation();
			const aethervale::WireVec3 Wire = aethervale::FAethervaleCoords::UnrealToWirePos({Loc.X, Loc.Y, Loc.Z});
			const FRotator Rot = SpotCam->GetComponentRotation();
			FString Clock = TEXT("?");
			if (TActorIterator<AAethervaleAtmosphereActor> It(GetWorld()); It)
			{
				Clock = AAethervaleAtmosphereActor::FormatWorldClock(It->GetTimeOfDayHours());
			}
			ZoneChatWidget->AppendChatMessage(FString::Printf(
				TEXT("[System] Spot: Zone %d pos (%.1f, %.1f, %.1f) yaw %.0f pitch %.0f zoom %.0f cm time %s"),
				ActiveZoneId, Wire.x, Wire.y, Wire.z, Rot.Yaw, Rot.Pitch, SpotBoom->TargetArmLength, *Clock));
		}
		return;
	}
	if (Trimmed.Equals(TEXT("/gfx capture"), ESearchCase::IgnoreCase) || Trimmed.Equals(TEXT("/gfx capture run"), ESearchCase::IgnoreCase))
	{
		const bool bOpenEnded = Trimmed.EndsWith(TEXT("run"), ESearchCase::IgnoreCase);
		FrameCapture.Start(bOpenEnded ? 0.0f : 30.0f);
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(bOpenEnded ? TEXT("[System] Capture started. Type /gfx capture stop to finish.") : TEXT("[System] 30 s capture started."));
		}
		return;
	}
	if (Trimmed.Equals(TEXT("/gfx capture stop"), ESearchCase::IgnoreCase))
	{
		if (FrameCapture.active)
		{
			FrameCapture.active = false;
			ReportFrameCapture();
		}
		return;
	}
	// Phase 19A: /gfx is handled locally and never sent to the server.
	{
		FString GfxReply;
		if (FAethervaleGraphics::HandleCommand(Trimmed, GetWorld(), GfxReply))
		{
			SyncFpsOverlay();
			if (ZoneChatWidget.IsValid())
			{
				ZoneChatWidget->AppendChatMessage(FString::Printf(TEXT("[System] %s"), *GfxReply));
			}
			return;
		}
	}
	// Phase 14C: /mute and /volume are handled locally and never sent to the server.
	if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
	{
		FString AudioReply;
		if (Audio->HandleChatCommand(Trimmed, AudioReply))
		{
			if (ZoneChatWidget.IsValid())
			{
				ZoneChatWidget->AppendChatMessage(FString::Printf(TEXT("[System] %s"), *AudioReply));
			}
			return;
		}
	}

	// Phase 18B: Whispers (/w, /whisper, /r), Guild chat (/g, /guild), and social convenience commands (ADR-0019).
	{
		FString CmdKind, CmdTarget, CmdMsg;
		if (ParseSocialChatCommand(Trimmed, LastWhisperSender, CmdKind, CmdTarget, CmdMsg))
		{
			if (CmdKind == TEXT("whisper"))
			{
				if (CmdTarget.IsEmpty())
				{
					if (ZoneChatWidget.IsValid())
					{
						ZoneChatWidget->AppendChatMessage(TEXT("[System] Nobody has whispered you yet. Use /w <name> <message>."));
					}
					return;
				}
				if (CmdMsg.IsEmpty())
				{
					if (ZoneChatWidget.IsValid())
					{
						ZoneChatWidget->AppendChatMessage(TEXT("[System] Usage: /w <name> <message>"));
					}
					return;
				}
				if (UGameInstance* GI = GetGameInstance())
				{
					if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
					{
						Net->SendWhisper(CmdTarget, CmdMsg);
					}
				}
				return;
			}
			if (CmdKind == TEXT("guild"))
			{
				if (!CmdMsg.IsEmpty())
				{
					if (UGameInstance* GI = GetGameInstance())
					{
						if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
						{
							Net->SendChatSend(CmdMsg, TEXT("guild"));
						}
					}
				}
				return;
			}
		}
	}
	if (Trimmed.StartsWith(TEXT("/gcreate "), ESearchCase::IgnoreCase))
	{
		const FString GName = Trimmed.Mid(9).TrimStartAndEnd();
		if (!GName.IsEmpty()) { HandleGuildCreate(GName); }
		return;
	}
	if (Trimmed.StartsWith(TEXT("/ginvite "), ESearchCase::IgnoreCase))
	{
		const FString Target = Trimmed.Mid(9).TrimStartAndEnd();
		if (!Target.IsEmpty()) { HandleGuildInvite(Target); }
		return;
	}
	if (Trimmed.Equals(TEXT("/gleave"), ESearchCase::IgnoreCase))
	{
		HandleGuildLeave();
		return;
	}
	if (Trimmed.StartsWith(TEXT("/gkick "), ESearchCase::IgnoreCase))
	{
		const FString Target = Trimmed.Mid(7).TrimStartAndEnd();
		if (!Target.IsEmpty()) { HandleGuildKick(Target); }
		return;
	}
	if (Trimmed.StartsWith(TEXT("/gmotd "), ESearchCase::IgnoreCase))
	{
		HandleGuildSetMotd(Trimmed.Mid(7).TrimStartAndEnd());
		return;
	}
	if (Trimmed.Equals(TEXT("/gdisband"), ESearchCase::IgnoreCase))
	{
		HandleGuildDisband();
		return;
	}
	if (Trimmed.StartsWith(TEXT("/friend "), ESearchCase::IgnoreCase))
	{
		const FString Target = Trimmed.Mid(8).TrimStartAndEnd();
		if (!Target.IsEmpty()) { HandleFriendAdd(Target); }
		return;
	}
	if (Trimmed.StartsWith(TEXT("/unfriend "), ESearchCase::IgnoreCase))
	{
		const FString Target = Trimmed.Mid(10).TrimStartAndEnd();
		if (!Target.IsEmpty()) { HandleFriendRemove(Target); }
		return;
	}

	// Phase 17C: Party slash commands (/p, /party, /invite <name>, /leave, /kick <name>).
	if (Trimmed.StartsWith(TEXT("/p "), ESearchCase::IgnoreCase) ||
		Trimmed.StartsWith(TEXT("/party "), ESearchCase::IgnoreCase))
	{
		const int32 SpaceIdx = Trimmed.Find(TEXT(" "));
		const FString PartyMsg = (SpaceIdx != INDEX_NONE) ? Trimmed.Mid(SpaceIdx + 1).TrimStartAndEnd() : FString();
		if (!PartyMsg.IsEmpty())
		{
			if (UGameInstance* GI = GetGameInstance())
			{
				if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
				{
					Net->SendChatSend(PartyMsg, TEXT("party"));
				}
			}
		}
		return;
	}
	if (Trimmed.Equals(TEXT("/trade"), ESearchCase::IgnoreCase) || Trimmed.StartsWith(TEXT("/trade "), ESearchCase::IgnoreCase))
	{
		int64 TargetEntityId = 0;
		const FString ArgName = Trimmed.Len() > 6 ? Trimmed.Mid(6).TrimStartAndEnd() : FString();
		if (!ArgName.IsEmpty())
		{
			for (const auto& Pair : RemoteEntities)
			{
				if (AAethervaleRemoteCharacter* Remote = Pair.Value.Get())
				{
					if (Remote->GetEntityKind() == TEXT("player") && Remote->GetDisplayName().Equals(ArgName, ESearchCase::IgnoreCase))
					{
						TargetEntityId = Remote->GetEntityId();
						break;
					}
				}
			}
		}
		else if (CurrentTargetId > 0)
		{
			TargetEntityId = CurrentTargetId;
		}
		if (TargetEntityId > 0)
		{
			if (UGameInstance* GI = GetGameInstance())
			{
				if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
				{
					Net->SendTradeRequest(TargetEntityId);
				}
			}
		}
		else if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(TEXT("[Trade] Target a nearby player or use /trade <name>."));
		}
		return;
	}
	if (Trimmed.StartsWith(TEXT("/invite "), ESearchCase::IgnoreCase))
	{
		const FString TargetName = Trimmed.Mid(8).TrimStartAndEnd();
		if (!TargetName.IsEmpty())
		{
			HandleInviteTargetClicked(TargetName);
		}
		return;
	}
	if (Trimmed.Equals(TEXT("/leave"), ESearchCase::IgnoreCase))
	{
		HandlePartyLeaveClicked();
		return;
	}
	if (Trimmed.StartsWith(TEXT("/kick "), ESearchCase::IgnoreCase))
	{
		const FString KickName = Trimmed.Mid(6).TrimStartAndEnd();
		int64 FoundCharId = 0;
		for (const FAethervalePartyMemberData& M : CachedPartyState.Members)
		{
			if (M.Name.Equals(KickName, ESearchCase::IgnoreCase))
			{
				FoundCharId = M.CharacterId;
				break;
			}
		}
		if (FoundCharId > 0)
		{
			HandlePartyKickClicked(FoundCharId);
		}
		else if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(FString::Printf(TEXT("[System] No party member named '%s'."), *KickName));
		}
		return;
	}
	if (Trimmed.Equals(TEXT("/sit"), ESearchCase::IgnoreCase))
	{
		if (CheckEmoteSit() == EAethervaleEmoteSitCheck::Blocked)
		{
			if (ZoneChatWidget.IsValid())
			{
				ZoneChatWidget->AppendChatMessage(TEXT("[Error] The seat is out of range (line of sight blocked)."));
			}
			return;
		}
		if (UGameInstance* GI = GetGameInstance())
		{
			if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
			{
				Net->SendEmoteSit();
			}
		}
		return;
	}
	if (Trimmed.Equals(TEXT("/map"), ESearchCase::IgnoreCase))
	{
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->ToggleWorldMap();
		}
		return;
	}
	if (Trimmed.Equals(TEXT("/resetui"), ESearchCase::IgnoreCase))
	{
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->ResetHudLayout();
			ZoneChatWidget->AppendChatMessage(TEXT("[System] HUD layout reset to defaults."));
		}
		return;
	}

	// Side quest 21C: /talk goes to the server unchanged; locally show the range hint and thinking line.
	if (FAethervaleLyraFeature::IsEnabled() && LyraClient == nullptr)
	{
		GetLyraClient();
	}
	if (FAethervaleLyraFeature::IsEnabled() && LyraClient)
	{
		const FTCHARToUTF8 TalkUtf8(*Trimmed);
		if (aethervale::lyra::IsTalkCommand(std::string(TalkUtf8.Get(), TalkUtf8.Length())))
		{
			AAethervaleRemoteCharacter* Lyra = FindLyra();
			double Dist = 0.0;
			if (Lyra)
			{
				if (const AAethervalePlayerCharacter* PC = Cast<AAethervalePlayerCharacter>(GetPawn()))
				{
					Dist = aethervale::lyra::PlanarDistanceXZ(PC->GetPredictedWirePosition().X, PC->GetPredictedWirePosition().Z, Lyra->GetLatestWirePosition().X, Lyra->GetLatestWirePosition().Z);
				}
			}
			TArray<FString> LocalLines;
			LyraClient->OnChatSubmitted(Trimmed, Lyra != nullptr, Dist, LocalLines);
			if (ZoneChatWidget.IsValid())
			{
				for (const FString& L : LocalLines)
				{
					if (L.StartsWith(TEXT("[NPC]")))
					{
						ZoneChatWidget->AppendColoredChatMessage(L, UAethervaleLyraClient::ThinkingChatColor());
					}
					else
					{
						ZoneChatWidget->AppendChatMessage(L);
					}
				}
			}
		}
	}

	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendChatSend(Text, TEXT("zone"));
		}
	}
}

void AAethervalePlayerController::AttachSettings()
{
	TSharedPtr<SAethervaleSettingsWidget> Settings = ZoneChatWidget.IsValid() ? ZoneChatWidget->GetSettingsWidget() : nullptr;
	if (!Settings.IsValid())
	{
		return;
	}
	TWeakObjectPtr<AAethervalePlayerController> WeakThis(this);
	TWeakPtr<SAethervaleZoneChatWidget> WeakHud(ZoneChatWidget);
	FAethervaleSettingsHooks Hooks;
	Hooks.bUseEngineGraphics = true;
	Hooks.bPersist = true;
	Hooks.World = GetWorld();
	Hooks.Audio = GetAudioSubsystem(this);
	Hooks.bDisplayAvailable = FAethervaleUserSettings::CanChangeDisplayMode();
	Hooks.Resolutions = FAethervaleUserSettings::GetEngineResolutions();
	Hooks.ReadDisplay = []() { return FAethervaleUserSettings::GetEngineDisplayMode(); };
	Hooks.ApplyDisplay = [](const FAethervaleDisplayMode& Mode) { FAethervaleUserSettings::ApplyEngineDisplayMode(Mode); };
	Hooks.OnMouseSensitivity = [WeakThis](float Scale)
	{
		if (AAethervalePlayerController* Self = WeakThis.Get())
		{
			if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(Self->GetPawn()))
			{
				LocalChar->SetMouseSensitivityScale(Scale, false);
			}
		}
	};
	Hooks.OnUiScale = [WeakHud](float Scale)
	{
		if (TSharedPtr<SAethervaleZoneChatWidget> Hud = WeakHud.Pin()) { Hud->SetHudScale(Scale); }
	};
	Hooks.OnResetLayout = [WeakHud]()
	{
		if (TSharedPtr<SAethervaleZoneChatWidget> Hud = WeakHud.Pin()) { Hud->ResetHudLayout(); }
	};
	Hooks.OnShowFps = [WeakThis](bool)
	{
		if (AAethervalePlayerController* Self = WeakThis.Get()) { Self->SyncFpsOverlay(); }
	};
	Hooks.OnUiClick = [WeakThis]()
	{
		if (AAethervalePlayerController* Self = WeakThis.Get()) { PlayUiClickSound(Self); }
	};
	Settings->GetSession().Attach(Hooks);
	Settings->SetQuitGameHandler([WeakThis]()
	{
		if (AAethervalePlayerController* Self = WeakThis.Get())
		{
			Self->HandleQuitGame();
		}
	});
}

void AAethervalePlayerController::HandleGraphicsCommand(const FString& Command)
{
	FString Reply;
	FAethervaleGraphics::HandleCommand(Command, GetWorld(), Reply);
	SyncFpsOverlay();
}

void AAethervalePlayerController::ReportFrameCapture()
{
	const aethervale::gfx::FCaptureResult Res = FrameCapture.Summarize();
	const FString Line = FString::Printf(TEXT("Capture %.0f s: avg %.1f FPS | 1%% low %.1f FPS | p99 %.1f ms | worst %.1f ms | hitches >100 ms: %d | scale %.0f%%"),
		FrameCapture.total_s, Res.avg_fps, Res.low1_fps, Res.p99_ms, Res.worst_ms, Res.hitches, FAethervaleGraphics::GetCurrentScreenPercentage());
	UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->AppendChatMessage(FString(TEXT("[System] ")) + Line);
	}
}

void AAethervalePlayerController::SyncFpsOverlay()
{
	if (!GEngine || !GEngine->GameViewport || !FAethervaleGraphics::IsActive())
	{
		return;
	}
	if (!FpsOverlay.IsValid())
	{
		SAssignNew(FpsOverlay, SAethervaleFpsOverlay);
		GEngine->GameViewport->AddViewportWidgetContent(FpsOverlay.ToSharedRef(), 20);
	}
	FpsOverlay->SetShown(FAethervaleGraphics::Get().show_fps);
}

void AAethervalePlayerController::HandleMouseSensitivityChanged(float NewScale)
{
	const float Clamped = AAethervalePlayerCharacter::ClampMouseSensitivityScale(NewScale);
	AAethervalePlayerCharacter::SaveMouseSensitivityScale(Clamped);
	if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		LocalChar->SetMouseSensitivityScale(Clamped, false);
	}
}

void AAethervalePlayerController::HandleCycleTarget()
{
	const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (!LocalChar)
	{
		return;
	}
	const FVector PlayerPos = LocalChar->GetPredictedWirePosition();

	std::vector<aethervale::FTargetCandidate> Candidates;
	Candidates.reserve(RemoteEntities.Num());
	for (const auto& Pair : RemoteEntities)
	{
		if (const AAethervaleRemoteCharacter* Actor = Pair.Value.Get())
		{
			const FVector Pos = Actor->GetLatestWirePosition();
			Candidates.push_back({
				Actor->GetEntityId(),
				{Pos.X, Pos.Y, Pos.Z},
				Actor->IsAlive(),
				Actor->IsHostileNpc(),
			});
		}
	}

	const std::optional<int64_t> CurOpt = (CurrentTargetId > 0) ? std::optional<int64_t>(CurrentTargetId) : std::nullopt;
	const std::optional<int64_t> NextOpt = aethervale::FTargetSelector::SelectNextTarget(
		{PlayerPos.X, PlayerPos.Y, PlayerPos.Z},
		Candidates,
		CurOpt,
		35.0
	);

	SelectTargetById(NextOpt.has_value() ? *NextOpt : 0);
}

void AAethervalePlayerController::SelectTargetById(int64 NewTargetId)
{
	if (NewTargetId != 0)
	{
		ClearWorldObjectTarget();
		ClearLootTarget();
		ClearPortalTarget();
	}
	if (CurrentTargetId > 0 && CurrentTargetId != NewTargetId)
	{
		if (TWeakObjectPtr<AAethervaleRemoteCharacter>* OldFound = RemoteEntities.Find(CurrentTargetId))
		{
			if (AAethervaleRemoteCharacter* OldActor = OldFound->Get())
			{
				OldActor->SetTargeted(false);
			}
		}
	}

	CurrentTargetId = NewTargetId;

	if (CurrentTargetId > 0)
	{
		if (TWeakObjectPtr<AAethervaleRemoteCharacter>* NewFound = RemoteEntities.Find(CurrentTargetId))
		{
			if (AAethervaleRemoteCharacter* NewActor = NewFound->Get())
			{
				NewActor->SetTargeted(true);
			}
		}
	}

	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendTargetSelect(CurrentTargetId > 0 ? TOptional<int64>(CurrentTargetId) : TOptional<int64>());
		}
	}
}

void AAethervalePlayerController::HandleClickTarget()
{
	int64 PickedEntityId = 0;
	int64 PickedObjectId = 0;
	int64 PickedLootId = 0;
	bool bPickedPortal = false;
	int32 PickedPortalIndex = 0;
	PickUnderCursor(PickedEntityId, PickedObjectId, &PickedLootId, &bPickedPortal, &PickedPortalIndex);
	if (PickedLootId > 0)
	{
		SelectLootTarget(PickedLootId);
	}
	else if (bPickedPortal)
	{
		SelectPortalTarget(PickedPortalIndex);
	}
	else if (PickedObjectId > 0)
	{
		// M19.1 ruling: world objects can be targeted, so E can then interact with them.
		SelectWorldObjectTarget(PickedObjectId);
	}
	else if (PickedEntityId > 0)
	{
		SelectTargetById(PickedEntityId);
	}
}

void AAethervalePlayerController::HandleClearTarget()
{
	if (ZoneChatWidget.IsValid())
	{
		if (ZoneChatWidget->IsQuestDialogOpen())
		{
			ZoneChatWidget->CloseQuestDialog();
			return;
		}
		if (ZoneChatWidget->IsVendorPanelOpen())
		{
			ZoneChatWidget->CloseVendorPanel();
			return;
		}
	}
	if (TargetedWorldObjectId != 0)
	{
		ClearWorldObjectTarget();
		return;
	}
	if (TargetedLootId != 0)
	{
		ClearLootTarget();
		return;
	}
	if (bPortalTargeted)
	{
		ClearPortalTarget();
		return;
	}
	if (CurrentTargetId == 0)
	{
		return;
	}
	SelectTargetById(0);
}

void AAethervalePlayerController::HandleUseAbilitySlot(int32 SlotIndex)
{
	if (SlotIndex < 0 || static_cast<size_t>(SlotIndex) >= ClassAbilities.size())
	{
		return;
	}
	const aethervale::FAbilitySpec& Spec = ClassAbilities[static_cast<size_t>(SlotIndex)];
	const FString AbilityId(UTF8_TO_TCHAR(Spec.id.c_str()));
	const TOptional<int64> TargetOpt = (CurrentTargetId > 0) ? TOptional<int64>(CurrentTargetId) : TOptional<int64>();

	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendAbilityUse(AbilityId, TargetOpt);
			PlayUiClickSound(this);
			if (ZoneChatWidget.IsValid() && !LocalSelfState.ClassId.Equals(TEXT("warrior"), ESearchCase::IgnoreCase))
			{
				const FString DisplayName(UTF8_TO_TCHAR(Spec.display_name.c_str()));
				ZoneChatWidget->StartSpellCast(DisplayName, 0.55f);
			}
		}
	}
}

FString AAethervalePlayerController::BuildCurrentInteractionPrompt() const
{
	auto MakePrompt = [](bool bSelected, bool bUsable, const FString& Action) -> FString
	{
		if (!aethervale::interaction::ShouldShowSelectedPrompt(bSelected, bUsable) || Action.IsEmpty())
		{
			return FString();
		}
		return Action.StartsWith(TEXT("[E] ")) ? Action : FString(TEXT("[E] ")) + Action;
	};

	if (const AAethervaleLootActor* Loot = GetTargetedLoot())
	{
		const FAethervaleLootDropData& Drop = Loot->GetDropData();
		const FVector LootWire = Loot->GetWirePosition();
		return MakePrompt(true, HasInteractionLineOfSight(LootWire.X, LootWire.Z), FString::Printf(TEXT("Loot #%lld: %dg, %d item(s)"), Drop.LootId, Drop.Gold, Drop.Items.Num()));
	}
	if (bPortalTargeted)
	{
		const FAethervaleTownPortal& Portal = GetSelectedPortal();
		const FString DestName = FAethervaleMapProjection::GetZoneDisplayName(Portal.ToZoneId);
		return MakePrompt(true, HasInteractionLineOfSight(Portal.WireXZ.X, Portal.WireXZ.Y), FString::Printf(TEXT("Enter Runestone Portal -> %s"), *DestName));
	}
	if (const AAethervaleWorldObjectActor* Obj = GetTargetedWorldObject())
	{
		const bool bLos = HasWorldObjectLineOfSight(Obj);
		return MakePrompt(true, Obj->IsInteractable(LocalEntityId) && bLos, Obj->GetInteractPromptText(LocalEntityId));
	}
	if (CurrentTargetId > 0)
	{
		if (const TWeakObjectPtr<AAethervaleRemoteCharacter>* Found = RemoteEntities.Find(CurrentTargetId))
		{
			if (const AAethervaleRemoteCharacter* Npc = Found->Get())
			{
				if (!Npc->IsAlive())
				{
					return FString();
				}
				const FVector NpcWire = Npc->GetLatestWirePosition();
				const bool bLos = HasInteractionLineOfSight(NpcWire.X, NpcWire.Z);
				if (FAethervaleAuctionWindowState::IsAuctioneer(Npc->GetEntityId()))
				{
					return MakePrompt(true, bLos, FString::Printf(TEXT("Browse the Auction House (%s)"), *Npc->GetDisplayName()));
				}
				if (Npc->IsQuestGiver() || FAethervaleVendorWindowState::IsPlaceholderVendor(Npc->GetEntityId()))
				{
					return MakePrompt(true, bLos, FString::Printf(TEXT("Talk to %s"), *Npc->GetDisplayName()));
				}
				if (Npc->IsVendor())
				{
					return MakePrompt(true, bLos, FString::Printf(TEXT("Browse %s"), *Npc->GetDisplayName()));
				}
			}
		}
	}
	return FString();
}

void AAethervalePlayerController::HandleLootNearby()
{
	// Architect's M19.1 rulings: E and F behave the same. With a target set, the press interacts with
	// it (friendly NPC, seat, gate, harvest node, crafting station, loot drop or portal) when in range,
	// otherwise shows "too far away". With nothing targeted, the press never interacts: it focuses and
	// highlights the nearest usable thing within 5 m, and a second press (or a right-click) interacts.
	using aethervale::interaction::EKeyPressAction;
	aethervale::interaction::FKeyPressInput In;

	AAethervaleLootActor* TargetedLoot = GetTargetedLoot();
	if (TargetedLootId != 0 && !TargetedLoot)
	{
		ClearLootTarget();
	}
	AAethervaleWorldObjectActor* TargetedObj = GetTargetedWorldObject();
	AAethervaleRemoteCharacter* TargetNpc = nullptr;

	if (TargetedLoot)
	{
		In.bHasTarget = true;
		In.bTargetUsable = HasInteractionLineOfSight(TargetedLoot->GetWirePosition().X, TargetedLoot->GetWirePosition().Z);
		In.TargetDistanceMeters = DistanceToLootMeters(TargetedLoot);
		In.TargetRangeMeters = aethervale::interaction::kLootPickupRangeMeters;
	}
	else if (bPortalTargeted)
	{
		In.bHasTarget = true;
		In.bTargetUsable = HasInteractionLineOfSight(GetSelectedPortal().WireXZ.X, GetSelectedPortal().WireXZ.Y);
		In.TargetDistanceMeters = DistanceToPortalMeters();
		In.TargetRangeMeters = aethervale::interaction::kPortalInteractRangeMeters;
	}
	else if (TargetedObj)
	{
		In.bHasTarget = true;
		In.bTargetUsable = TargetedObj->IsInteractable(LocalEntityId) && HasWorldObjectLineOfSight(TargetedObj);
		In.TargetDistanceMeters = DistanceToWorldObjectMeters(TargetedObj);
		In.TargetRangeMeters = TargetedObj->GetInteractRangeMeters();
	}
	else if (CurrentTargetId > 0)
	{
		In.bHasTarget = true;
		if (TWeakObjectPtr<AAethervaleRemoteCharacter>* Found = RemoteEntities.Find(CurrentTargetId))
		{
			TargetNpc = Found->Get();
		}
		In.bTargetUsable = TargetNpc && TargetNpc->IsAlive() && (TargetNpc->IsQuestGiver() || TargetNpc->IsVendor()
			|| FAethervaleVendorWindowState::IsPlaceholderVendor(TargetNpc->GetEntityId()))
			&& HasInteractionLineOfSight(TargetNpc->GetLatestWirePosition().X, TargetNpc->GetLatestWirePosition().Z);
		In.TargetDistanceMeters = In.bTargetUsable ? DistanceToNpcMeters(TargetNpc) : 0.0;
		In.TargetRangeMeters = aethervale::interaction::kNpcInteractRangeMeters;
	}

	if (!In.bHasTarget)
	{
		EAethervaleFocusKind Kind = EAethervaleFocusKind::None;
		int64 Id = 0;
		In.bUsableWithinFocusRange = FindNearestUsableWithin(aethervale::interaction::kFocusRangeMeters, Kind, Id);
	}

	const EKeyPressAction Action = aethervale::interaction::DecideKeyPress(In);
	switch (Action)
	{
	case EKeyPressAction::Interact:
	case EKeyPressAction::TooFarAway:
	{
		if (TargetedLoot)
		{
			InteractTargetedLoot();
			return;
		}
		if (bPortalTargeted)
		{
			InteractTargetedPortal();
			return;
		}
		const aethervale::interaction::EInteractDecision Decision = Action == EKeyPressAction::Interact
			? aethervale::interaction::EInteractDecision::Interact
			: aethervale::interaction::EInteractDecision::TooFarAway;
		if (TargetedObj)
		{
			ApplyWorldObjectInteractDecision(TargetedObj, Decision);
		}
		else
		{
			ApplyNpcInteractDecision(TargetNpc, Decision);
		}
		return;
	}
	case EKeyPressAction::FocusNearest:
		FocusNearestUsable();
		return;
	case EKeyPressAction::Nothing:
	default:
		return;
	}
}

AAethervaleWorldObjectActor* AAethervalePlayerController::FindNearestWorldObject() const
{
	const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (!LocalChar)
	{
		return nullptr;
	}
	const FVector PlayerPos = LocalChar->GetPredictedWirePosition();
	double BestDistSq = TNumericLimits<double>::Max();
	AAethervaleWorldObjectActor* BestObj = nullptr;

	for (const auto& Pair : WorldObjectActors)
	{
		AAethervaleWorldObjectActor* Actor = Pair.Value.Get();
		if (!Actor || !Actor->IsInteractable(LocalEntityId))
		{
			continue;
		}
		const double MaxRange = Actor->GetInteractRangeMeters();
		const double MaxDistSq = MaxRange * MaxRange;
		const FVector ObjPos = Actor->GetWirePosition();
		const double Dx = ObjPos.X - PlayerPos.X;
		const double Dz = ObjPos.Z - PlayerPos.Z;
		const double DistSq = Dx * Dx + Dz * Dz;
		if (DistSq <= MaxDistSq && DistSq < BestDistSq && HasWorldObjectLineOfSight(Actor))
		{
			BestDistSq = DistSq;
			BestObj = Actor;
		}
	}
	return BestObj;
}

void AAethervalePlayerController::HandleInteractWorldObject()
{
	// F: nearest interactable world object in range (alias kept by the Architect's M19.1 ruling).
	InteractWorldObject(FindNearestWorldObject());
}

void AAethervalePlayerController::InteractWorldObject(AAethervaleWorldObjectActor* TargetObj)
{
	if (!TargetObj || !ZoneTransferGate.CanAcceptInteraction())
	{
		return;
	}
	if (!HasWorldObjectLineOfSight(TargetObj))
	{
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(FString::Printf(
				TEXT("[Error] %s is out of range (line of sight blocked)."), *TargetObj->GetObjectEntry().Name));
		}
		return;
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendWorldObjectInteract(TargetObj->GetObjectId());
			const FAethervaleWorldObjectEntry& ObjEntry = TargetObj->GetObjectEntry();
			if (ObjEntry.Kind == TEXT("crafting_station") && ZoneChatWidget.IsValid())
			{
				const TArray<FAethervaleCraftRecipe>& RecipesToUse =
					CachedCraftRecipes.Num() > 0 ? CachedCraftRecipes : Net->GetCachedCraftRecipes();
				ZoneChatWidget->OpenCraftingStation(ObjEntry.ObjectId, ObjEntry.Name, ObjEntry.StationKind, RecipesToUse);
			}
			else if (ObjEntry.Kind == TEXT("mailbox") && ZoneChatWidget.IsValid())
			{
				ZoneChatWidget->OpenMailWindowAtMailbox(ObjEntry.ObjectId, ObjEntry.Name);
				Net->SendMailList(0);
			}
			if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
			{
				if (UAethervaleCharacterRigComponent* LocalRig = LocalChar->FindComponentByClass<UAethervaleCharacterRigComponent>())
				{
					LocalRig->TriggerGesture(EAethervaleGesture::Interact);
				}
			}
		}
	}
}

void AAethervalePlayerController::HandleItemEquip(int32 BagSlot)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendItemEquip(BagSlot);
		}
	}
}

void AAethervalePlayerController::HandleItemUnequip(const FString& EquipSlot)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendItemUnequip(EquipSlot);
		}
	}
}

void AAethervalePlayerController::HandleItemUse(int32 BagSlot)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendItemUse(BagSlot);
		}
	}
}

void AAethervalePlayerController::HandleItemDrop(int32 BagSlot)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendItemDrop(BagSlot);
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
	FAethervaleLoginStore().RememberLogin(LastLoginHost, LastLoginPort, LastLoginEmail);
	ShowPhaseWidget(EAethervaleClientPhase::CharacterSelect);
	if (CharSelectWidget.IsValid())
	{
		CharSelectWidget->SetStatusText(FString::Printf(TEXT("Signed in as %s (Account #%lld)"), *Email, AccountId));
	}
}

void AAethervalePlayerController::OnNetAuthError(const FString& Message)
{
	if (LoginWidget.IsValid())
	{
		LoginWidget->SetStatusText(FString::Printf(TEXT("Auth error: %s"), *Message));
		bLoginErrorShown = true;
	}
}

void AAethervalePlayerController::OnNetDisconnected(const FString& Reason)
{
	if (bEnteredWorldThisConnection)
	{
		bReconnectPending = true;
		bEnteredWorldThisConnection = false;
	}
	if (LyraClient)
	{
		LyraClient->ResetPlayback();
	}
	CurrentTargetId = 0;
	ClearWorldObjectTarget();
	ClearLootTarget();
	ClearPortalTarget();
	CooldownTracker.Clear();
	ClearRemoteEntities();
	ClearLootActors();
	ClearWorldObjectActors();

	// If we are already on the login screen, keep the existing widget so the user's typed
	// Host/Port/Email (and any edits) survive. Otherwise rebuild it pre-filled with the last
	// submitted Host/Port/Email. The password is never restored.
	const bool bAlreadyOnLogin = CurrentPhase == EAethervaleClientPhase::Login && LoginWidget.IsValid();
	if (!bAlreadyOnLogin)
	{
		bLoginErrorShown = false;
		ShowPhaseWidget(EAethervaleClientPhase::Login);
	}
	if (LoginWidget.IsValid())
	{
		if (bAlreadyOnLogin && bLoginErrorShown)
		{
			// Keep a specific server rejection (e.g. HelloReject / AuthReject) visible and append the disconnect reason.
			LoginWidget->SetStatusText(FString::Printf(TEXT("%s (%s)"), *LoginWidget->GetStatusText(), *Reason));
		}
		else
		{
			LoginWidget->SetStatusText(Reason);
		}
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
	LocalSelfState = SelfState;
	CurrentTargetId = 0;
	ClearWorldObjectTarget();
	ClearLootTarget();
	ClearPortalTarget();
	CooldownTracker.Clear();

	const FTCHARToUTF8 ClassUtf8(*SelfState.ClassId);
	ClassAbilities = aethervale::GetClassAbilities(std::string_view(ClassUtf8.Get(), ClassUtf8.Length()));

	ClearRemoteEntities();
	ClearLootActors();
	ClearWorldObjectActors();
	ShowPhaseWidget(EAethervaleClientPhase::InWorld);
	const int32 SpawnZoneId = FAethervaleZones::Resolve(SelfState.ZoneId);
	ApplyZoneSwap(SpawnZoneId, FAethervaleMapProjection::GetZoneDisplayName(SpawnZoneId));

	// M19.1 item 9: zone entry banner on login (and on reconnect, unless disabled).
	const bool bReconnect = bReconnectPending;
	bReconnectPending = false;
	bEnteredWorldThisConnection = true;
	if (ZoneChatWidget.IsValid() && FAethervaleZoneBannerState::ShouldShowOnEnterWorld(bReconnect))
	{
		ZoneChatWidget->ShowZoneBanner(SpawnZoneId, FAethervaleMapProjection::GetZoneDisplayName(SpawnZoneId));
	}

	if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		LocalChar->ApplyCharacterAppearance(SelfState.ClassId, SelfState.PrimaryColor, SelfState.AccentColor);
		if (UAethervaleCharacterRigComponent* LocalRig = LocalChar->GetCharacterRig())
		{
			LocalRig->SetBehaviorSeed(EntityId);
		}
		if (bHasCachedInventory)
		{
			LocalChar->ApplyEquipment(CachedInventory.Equipment);
		}
		LocalChar->UpdateAliveState(SelfState.State != TEXT("dead") && SelfState.Hp > 0);
		LocalChar->UpdateSeatedState(SelfState.Posture == TEXT("seated"));
		LocalChar->ResetAuthoritativeState(SelfState.WirePosition, SelfState.WireYawRad);
	}
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->SetLocalCharacterName(SelfState.Name);
		ZoneChatWidget->UpdateFriends(CachedFriends);
		ZoneChatWidget->UpdateGuild(CachedGuild);
		ZoneChatWidget->AppendChatMessage(FString::Printf(
			TEXT("[System] Entered Zone %d: %s. Press Tab to target, 1-4 for abilities, E to interact/portal, M for map, I for bag, O for social."),
			SpawnZoneId,
			*FAethervaleMapProjection::GetZoneDisplayName(SpawnZoneId)));
	}
}

void AAethervalePlayerController::OnNetWorldSnapshot(const FAethervaleWorldSnapshotData& Snapshot)
{
	CurrentServerTick = Snapshot.ServerTick;
	const double NowSec = FPlatformTime::Seconds();
	for (const FAethervaleEntityState& Ent : Snapshot.Entities)
	{
		if (Ent.EntityId == LocalEntityId)
		{
			LocalSelfState.Hp = Ent.Hp;
			LocalSelfState.MaxHp = Ent.MaxHp;
			LocalSelfState.Resource = Ent.Resource;
			LocalSelfState.MaxResource = Ent.MaxResource;
			LocalSelfState.State = Ent.State;
			LocalSelfState.Posture = Ent.Posture;
			LocalSelfState.GuildName = Ent.GuildName;
			LocalSelfState.Effects = Ent.Effects;
			if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
			{
				LocalChar->UpdateAliveState(Ent.State != TEXT("dead") && Ent.Hp > 0);
				LocalChar->UpdateSeatedState(Ent.Posture == TEXT("seated"));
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
	if (EntityId == CurrentTargetId)
	{
		CurrentTargetId = 0;
	}
	if (TWeakObjectPtr<AAethervaleRemoteCharacter>* Found = RemoteEntities.Find(EntityId))
	{
		if (AAethervaleRemoteCharacter* Actor = Found->Get())
		{
			Actor->Destroy();
		}
		RemoteEntities.Remove(EntityId);
	}
}

void AAethervalePlayerController::PlayEmoteOnEntity(int64 EntityId, EAethervaleEmote Emote)
{
	if (EntityId <= 0 || Emote == EAethervaleEmote::None)
	{
		return;
	}
	if (EntityId == LocalEntityId)
	{
		if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
		{
			if (UAethervaleCharacterRigComponent* Rig = LocalChar->GetCharacterRig())
			{
				Rig->PlayEmote(Emote);
			}
		}
		return;
	}
	if (TWeakObjectPtr<AAethervaleRemoteCharacter>* Found = RemoteEntities.Find(EntityId))
	{
		if (AAethervaleRemoteCharacter* Remote = Found->Get())
		{
			if (Remote->GetEntityKind() == TEXT("player") && Remote->IsAlive())
			{
				if (UAethervaleCharacterRigComponent* Rig = Remote->GetCharacterRig())
				{
					Rig->PlayEmote(Emote);
				}
			}
		}
	}
}

void AAethervalePlayerController::OnNetChatMessage(const FAethervaleChatEntry& Entry)
{
	if (FAethervaleLyraFeature::IsEnabled() && Entry.Channel.Equals(TEXT("npc"), ESearchCase::IgnoreCase))
	{
		const FAethervaleLyraChatAction Action = GetLyraClient()->OnChatBroadcast(
			Entry.Channel, Entry.FromEntityId, Entry.SenderName, Entry.Text, Entry.bHasUtteranceId, Entry.UtteranceId);
		if (Action.bConsumed)
		{
			if (ZoneChatWidget.IsValid())
			{
				const FString Thinking = FString(UTF8_TO_TCHAR(aethervale::lyra::FLyraConversation::FormatThinkingLine().c_str()));
				bool bReplaced = false;
				if (Action.bReplaceThinking)
				{
					bReplaced = ZoneChatWidget->ReplaceChatMessage(Thinking, Action.bAppend ? Action.Line : FString(), Action.Color);
				}
				if (Action.bAppend && !bReplaced)
				{
					ZoneChatWidget->AppendColoredChatMessage(Action.Line, Action.Color);
				}
			}
			return;
		}
	}
	// ADR-0013 §3.2: emotes ride normal zone chat. The sender plays its emote only on receipt of
	// its own ChatBroadcast, so a rejected emote (e.g. rate_limited) never plays.
	const EAethervaleEmote Emote = UAethervaleCharacterRigComponent::ParseEmoteCommand(Entry.Text);
	if (Emote != EAethervaleEmote::None)
	{
		PlayEmoteOnEntity(Entry.FromEntityId, Emote);
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(UAethervaleCharacterRigComponent::FormatEmoteLine(Entry.SenderName, Emote));
		}
		return;
	}
	if (ZoneChatWidget.IsValid())
	{
		FString ChannelLabel = Entry.Channel;
		if (Entry.Channel.Equals(TEXT("party"), ESearchCase::IgnoreCase)) { ChannelLabel = TEXT("Party"); }
		else if (Entry.Channel.Equals(TEXT("guild"), ESearchCase::IgnoreCase)) { ChannelLabel = TEXT("Guild"); }
		const FString Line = FString::Printf(TEXT("[%s] %s: %s"), *ChannelLabel, *Entry.SenderName, *Entry.Text);
		ZoneChatWidget->AppendChatMessage(Line);
	}
}

void AAethervalePlayerController::BeginNpcInteraction(AAethervaleRemoteCharacter* Npc)
{
	if (!Npc)
	{
		return;
	}
	if (InteractingNpcId != 0 && InteractingNpcId != Npc->GetEntityId())
	{
		EndNpcInteraction();
	}
	InteractingNpcId = Npc->GetEntityId();
	bInteractionDialogSeen = false;
	InteractionElapsedSec = 0.0f;
	AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (UAethervaleCharacterRigComponent* NpcRig = Npc->GetCharacterRig())
	{
		NpcRig->BeginFaceTarget(LocalChar ? LocalChar->GetActorLocation() : Npc->GetActorLocation());
	}
	if (LocalChar)
	{
		if (UAethervaleCharacterRigComponent* LocalRig = LocalChar->GetCharacterRig())
		{
			LocalRig->TriggerGesture(EAethervaleGesture::Interact);
		}
	}
}

void AAethervalePlayerController::EndNpcInteraction()
{
	if (InteractingNpcId != 0)
	{
		if (TWeakObjectPtr<AAethervaleRemoteCharacter>* Found = RemoteEntities.Find(InteractingNpcId))
		{
			if (AAethervaleRemoteCharacter* Npc = Found->Get())
			{
				if (UAethervaleCharacterRigComponent* NpcRig = Npc->GetCharacterRig())
				{
					NpcRig->EndFaceTarget();
				}
			}
		}
	}
	InteractingNpcId = 0;
	bInteractionDialogSeen = false;
	InteractionElapsedSec = 0.0f;
}

void AAethervalePlayerController::UpdateNpcInteraction()
{
	UpdateNpcInteractionState(true);
}

void AAethervalePlayerController::UpdateNpcInteractionState(bool bAdvanceTime)
{
	// This is the single place that ends interactions and auto-closes their dialogs.
	// A vendor window left without its interaction (for example after a zone transfer) closes too.
	if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsVendorPanelOpen())
	{
		const TSharedPtr<SAethervaleVendorWidget> Vendor = ZoneChatWidget->GetVendorWindow();
		if (InteractingNpcId == 0
			|| (Vendor.IsValid() && Vendor->GetState().GetNpcEntityId() != InteractingNpcId))
		{
			ZoneChatWidget->CloseVendorPanel();
		}
	}
	if (InteractingNpcId == 0)
	{
		return;
	}
	AAethervaleRemoteCharacter* Npc = nullptr;
	if (TWeakObjectPtr<AAethervaleRemoteCharacter>* Found = RemoteEntities.Find(InteractingNpcId))
	{
		Npc = Found->Get();
	}
	AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (!Npc || !LocalChar)
	{
		if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsVendorPanelOpen())
		{
			ZoneChatWidget->CloseVendorPanel();
		}
		EndNpcInteraction();
		return;
	}

	const UWorld* World = GetWorld();
	if (bAdvanceTime)
	{
		InteractionElapsedSec += World ? World->GetDeltaSeconds() : 0.0f;
	}

	const bool bDialogOpen = ZoneChatWidget.IsValid()
		&& (ZoneChatWidget->IsQuestDialogOpen() || ZoneChatWidget->IsVendorPanelOpen() || ZoneChatWidget->IsAuctionHouseOpen());
	// An Auction House left without its interaction (for example after a zone transfer) closes too.
	if (ZoneChatWidget.IsValid() && ZoneChatWidget->IsAuctionHouseOpen() && InteractingNpcId == 0)
	{
		ZoneChatWidget->CloseAuctionHouse();
	}
	if (bDialogOpen)
	{
		bInteractionDialogSeen = true;
	}

	// Wire positions are Y-up meters; release when the player moves beyond 5.0 m on the X/Z ground plane (#203).
	const FVector PlayerWire = LocalChar->GetPredictedWirePosition();
	const FVector NpcWire = Npc->GetLatestWirePosition();
	const double DistMeters = aethervale::lyra::PlanarDistanceXZ(PlayerWire.X, PlayerWire.Z, NpcWire.X, NpcWire.Z);
	const bool bDialogClosed = bInteractionDialogSeen && !bDialogOpen;
	// Vendor catalog arrives asynchronously; if no dialog ever opens, release after a short grace period.
	const bool bNeverOpened = !bInteractionDialogSeen && InteractionElapsedSec > 8.0f;
	if (DistMeters > 5.0 || bDialogClosed || bNeverOpened || !Npc->IsAlive())
	{
		// Walking away closes the quest dialog and the vendor window as well as ending the interaction.
		if (ZoneChatWidget.IsValid())
		{
			if (DistMeters > 5.0 && ZoneChatWidget->IsQuestDialogOpen())
			{
				ZoneChatWidget->CloseQuestDialog();
			}
			if ((DistMeters > 5.0 || !Npc->IsAlive()) && ZoneChatWidget->IsVendorPanelOpen())
			{
				ZoneChatWidget->CloseVendorPanel();
			}
			// ADR-0023 §6: the Auction House needs the player within 5.0 m of the Auctioneer.
			if ((DistMeters > 5.0 || !Npc->IsAlive()) && ZoneChatWidget->IsAuctionHouseOpen())
			{
				ZoneChatWidget->CloseAuctionHouse();
			}
		}
		EndNpcInteraction();
		return;
	}

	if (bAdvanceTime)
	{
		if (UAethervaleCharacterRigComponent* NpcRig = Npc->GetCharacterRig())
		{
			NpcRig->UpdateFaceTarget(LocalChar->GetActorLocation());
		}
	}
}

void AAethervalePlayerController::UpdateNpcTalkGestures()
{
	// M19.1 item 5 (ADR-0022 section 6): friendly NPCs stand idle unless engaged with the local player.
	// Everything here is local: dialogs open on this client only, and Lyra's /talk replies (text and
	// voice) are sent by the server only to the asking player, so a bystander keeps seeing them idle.
	const AAethervaleRemoteCharacter* Lyra = FindLyra();
	const int64 LyraId = Lyra ? Lyra->GetEntityId() : 0;

	aethervale::npctalk::FNpcTalkInputs LyraTalk;
	if (Lyra && LyraClient && FAethervaleLyraFeature::IsEnabled())
	{
		const aethervale::lyra::FLyraConversation& Conv = LyraClient->GetConversation();
		// An out-of-range /talk is rejected by the server, so only count waiting while in range.
		bool bLyraInRange = false;
		if (const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
		{
			const FVector PlayerWire = LocalChar->GetPredictedWirePosition();
			const FVector LyraWire = Lyra->GetLatestWirePosition();
			bLyraInRange = aethervale::npctalk::IsWithinTalkRange(PlayerWire.X, PlayerWire.Z, LyraWire.X, LyraWire.Z);
		}
		LyraTalk.bLyraAwaitingReply = Conv.IsWaiting() && bLyraInRange;
		LyraTalk.bLyraBubbleVisible = LyraClient->IsBubbleVisible();
		LyraTalk.bLyraVoicePlaying = LyraClient->IsAudioPlaying();
	}
	const AAethervalePlayerCharacter* FacingPlayer = Cast<AAethervalePlayerCharacter>(GetPawn());

	for (const auto& Pair : RemoteEntities)
	{
		AAethervaleRemoteCharacter* Npc = Pair.Value.Get();
		if (!Npc || (!Npc->IsQuestGiver() && !Npc->IsVendor()))
		{
			continue;
		}
		UAethervaleCharacterRigComponent* Rig = Npc->GetCharacterRig();
		if (!Rig)
		{
			continue;
		}
		aethervale::npctalk::FNpcTalkInputs In;
		In.bDialogInteraction = InteractingNpcId != 0 && InteractingNpcId == Npc->GetEntityId();
		if (LyraId != 0 && Npc->GetEntityId() == LyraId)
		{
			In.bLyraAwaitingReply = LyraTalk.bLyraAwaitingReply;
			In.bLyraBubbleVisible = LyraTalk.bLyraBubbleVisible;
			In.bLyraVoicePlaying = LyraTalk.bLyraVoicePlaying;
		}
		const bool bTalking = Npc->IsAlive()
			&& aethervale::npctalk::ShouldPlayTalkingLoop(aethervale::npctalk::EvaluateTalkState(In));
		const bool bWasTalking = Rig->IsTalkingEngaged();
		if (bWasTalking != bTalking)
		{
			Rig->SetTalkingEngaged(bTalking);
		}

		// Every friendly NPC (Aldric, Mara, Bram, Lyra) faces the local player while engaged and
		// turns back to its home facing afterwards.
		switch (aethervale::npctalk::DecideNpcFacing(bTalking, bWasTalking, Rig->IsFacingTarget()))
		{
		case aethervale::npctalk::EFacingAction::Begin:
			if (FacingPlayer)
			{
				Rig->BeginFaceTarget(FacingPlayer->GetActorLocation());
			}
			break;
		case aethervale::npctalk::EFacingAction::Update:
			if (FacingPlayer)
			{
				Rig->UpdateFaceTarget(FacingPlayer->GetActorLocation());
			}
			break;
		case aethervale::npctalk::EFacingAction::End:
			Rig->EndFaceTarget();
			break;
		case aethervale::npctalk::EFacingAction::None:
		default:
			break;
		}
	}
}

void AAethervalePlayerController::OnNetEnterWorldStatus(const FString& Status)
{
	if (!CharSelectWidget.IsValid())
	{
		return;
	}
	if (!Status.IsEmpty())
	{
		CharSelectWidget->SetStatusText(Status);
	}
	else if (CharSelectWidget->GetStatusText().Equals(UTF8_TO_TCHAR("Finishing your last save\u2026"), ESearchCase::CaseSensitive))
	{
		CharSelectWidget->SetStatusText(FString());
	}
}

void AAethervalePlayerController::OnNetServerError(const FString& Message)
{
	if (LoginWidget.IsValid())
	{
		LoginWidget->SetStatusText(FString::Printf(TEXT("Server error: %s"), *Message));
		bLoginErrorShown = true;
	}
	else if (CharSelectWidget.IsValid())
	{
		if (Message.Equals(TEXT("Your character is still saving. Please try again in a moment."), ESearchCase::CaseSensitive)
			|| Message.Equals(TEXT("Couldn't enter the world. Please try again."), ESearchCase::CaseSensitive)
			|| Message.Equals(TEXT("Couldn't load your character. Please try again."), ESearchCase::CaseSensitive)
			|| Message.Equals(TEXT("This character has active auctions or mail with items or gold. Clear them before deleting."), ESearchCase::CaseSensitive)
			|| Message.Equals(TEXT("Couldn't save your change. Nothing was changed; please try again."), ESearchCase::CaseSensitive))
		{
			CharSelectWidget->SetStatusText(Message);
		}
		else
		{
			CharSelectWidget->SetStatusText(FString::Printf(TEXT("Server error: %s"), *Message));
		}
	}
	else if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->AppendChatMessage(FString::Printf(TEXT("[Error] %s"), *Message));
	}
}

void AAethervalePlayerController::OnNetAbilityCooldown(const FAethervaleAbilityCooldownData& Cooldown)
{
	const FTCHARToUTF8 IdUtf8(*Cooldown.AbilityId);
	CooldownTracker.RecordCooldown(
		std::string(IdUtf8.Get(), IdUtf8.Length()),
		static_cast<uint64_t>(FMath::Max<int64>(0, Cooldown.ReadyAtTick)),
		static_cast<uint64_t>(FMath::Max<int64>(0, Cooldown.GcdReadyAtTick))
	);
}

void AAethervalePlayerController::OnNetCombatEvent(const FAethervaleCombatEventData& Event)
{
	if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
	{
		Audio->PlayCombatEvent(Event.Kind, Event.AbilityId, Event.SourceId == LocalEntityId, Event.TargetId == LocalEntityId);
	}
	if (Event.ServerTick > CurrentServerTick)
	{
		CurrentServerTick = Event.ServerTick;
	}

	// Drive Attack/Cast and HitReact animations on source & target rigs (ADR-0010 Phase 9A)
	const bool bIsActiveAction = (Event.Kind == TEXT("damage") || Event.Kind == TEXT("heal") || Event.Kind == TEXT("buff"));
	if (bIsActiveAction && Event.SourceId > 0)
	{
		const FString AbilityLower = Event.AbilityId.ToLower();
		const bool bIsSpellCast = (Event.Kind == TEXT("heal"))
			|| AbilityLower.Contains(TEXT("fireball"))
			|| AbilityLower.Contains(TEXT("frost"))
			|| AbilityLower.Contains(TEXT("arcane"))
			|| AbilityLower.Contains(TEXT("smite"))
			|| AbilityLower.Contains(TEXT("heal"))
			|| AbilityLower.Contains(TEXT("renew"))
			|| AbilityLower.Contains(TEXT("holy"));

		if (Event.SourceId == LocalEntityId)
		{
			if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
			{
				LocalChar->TriggerCombatAnimation(bIsSpellCast);
			}
		}
		else if (TWeakObjectPtr<AAethervaleRemoteCharacter>* SrcFound = RemoteEntities.Find(Event.SourceId))
		{
			if (AAethervaleRemoteCharacter* SrcActor = SrcFound->Get())
			{
				SrcActor->TriggerCombatAnimation(bIsSpellCast);
			}
		}
	}

	if ((Event.Kind == TEXT("damage") || Event.Kind == TEXT("dot_tick")) && Event.TargetId > 0)
	{
		if (Event.TargetId == LocalEntityId)
		{
			if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
			{
				LocalChar->TriggerHitReact();
			}
		}
		else if (TWeakObjectPtr<AAethervaleRemoteCharacter>* DstFound = RemoteEntities.Find(Event.TargetId))
		{
			if (AAethervaleRemoteCharacter* DstActor = DstFound->Get())
			{
				DstActor->TriggerHitReact();
			}
		}
	}

	// Spawn 3D combat VFX & Floating Combat Text (ADR-0010 Phase 9C)
	if (UWorld* World = GetWorld())
	{
		auto FindEntityWorldLocation = [this](int64 EntityId, FVector& OutLoc) -> bool
		{
			if (EntityId <= 0)
			{
				return false;
			}
			if (EntityId == LocalEntityId)
			{
				if (APawn* LocalPawn = GetPawn())
				{
					OutLoc = LocalPawn->GetActorLocation();
					return true;
				}
				return false;
			}
			if (const TWeakObjectPtr<AAethervaleRemoteCharacter>* Found = RemoteEntities.Find(EntityId))
			{
				if (const AAethervaleRemoteCharacter* Actor = Found->Get())
				{
					OutLoc = Actor->GetActorLocation();
					return true;
				}
			}
			return false;
		};

		FVector SourceLoc = FVector::ZeroVector;
		FVector TargetLoc = FVector::ZeroVector;
		const bool bHasSource = FindEntityWorldLocation(Event.SourceId, SourceLoc);
		const bool bHasTarget = FindEntityWorldLocation(Event.TargetId, TargetLoc);

		const bool bShouldSpawnVfx = (Event.Kind == TEXT("damage")
			|| Event.Kind == TEXT("heal")
			|| Event.Kind == TEXT("buff")
			|| Event.Kind == TEXT("dot_tick")
			|| Event.Kind == TEXT("hot_tick"));

		if (bShouldSpawnVfx && (bHasSource || bHasTarget))
		{
			const FVector EffectiveStart = bHasSource ? SourceLoc : TargetLoc;
			const FVector EffectiveTarget = bHasTarget ? TargetLoc : SourceLoc;

			FActorSpawnParameters VfxSpawn;
			VfxSpawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			if (AAethervaleCombatVfxActor* Vfx = World->SpawnActor<AAethervaleCombatVfxActor>(
				AAethervaleCombatVfxActor::StaticClass(),
				EffectiveStart,
				FRotator::ZeroRotator,
				VfxSpawn))
			{
				Vfx->InitializeEffect(Event.AbilityId, Event.Kind, EffectiveStart, EffectiveTarget);
			}
		}

		const bool bShouldSpawnFct = Event.Amount > 0 && (Event.Kind == TEXT("damage")
			|| Event.Kind == TEXT("heal")
			|| Event.Kind == TEXT("dot_tick")
			|| Event.Kind == TEXT("hot_tick"));

		if (bShouldSpawnFct && bHasTarget)
		{
			FActorSpawnParameters FctSpawn;
			FctSpawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			if (AAethervaleFloatingCombatTextActor* Fct = World->SpawnActor<AAethervaleFloatingCombatTextActor>(
				AAethervaleFloatingCombatTextActor::StaticClass(),
				TargetLoc,
				FRotator::ZeroRotator,
				FctSpawn))
			{
				Fct->InitializeCombatText(Event.Kind, Event.Amount, Event.TargetId == LocalEntityId, TargetLoc);
			}
		}
	}

	if (ZoneChatWidget.IsValid())
	{
		const FString Src = ResolveEntityDisplayName(Event.SourceId);
		const FString Dst = ResolveEntityDisplayName(Event.TargetId);
		if (Event.Kind == TEXT("damage") || Event.Kind == TEXT("dot_tick"))
		{
			ZoneChatWidget->AppendChatMessage(FString::Printf(TEXT("[Combat] %s's %s hits %s for %d (%d/%d)"), *Src, *Event.AbilityId, *Dst, Event.Amount, Event.TargetHp, Event.TargetMaxHp));
		}
		else if (Event.Kind == TEXT("heal") || Event.Kind == TEXT("hot_tick"))
		{
			ZoneChatWidget->AppendChatMessage(FString::Printf(TEXT("[Combat] %s's %s heals %s for %d (%d/%d)"), *Src, *Event.AbilityId, *Dst, Event.Amount, Event.TargetHp, Event.TargetMaxHp));
		}
		else if (Event.Kind == TEXT("death"))
		{
			ZoneChatWidget->AppendChatMessage(FString::Printf(TEXT("[Combat] %s has been slain!"), *Dst));
		}
		else if (Event.Kind == TEXT("respawn"))
		{
			ZoneChatWidget->AppendChatMessage(FString::Printf(TEXT("[Combat] %s respawned."), *Dst));
		}
	}
}

void AAethervalePlayerController::OnNetProgressionUpdate(const FAethervaleProgressionData& Progression)
{
	if (Progression.EntityId == LocalEntityId)
	{
		LocalSelfState.Level = Progression.Level;
		LocalSelfState.Xp = Progression.Xp;
		LocalSelfState.XpToNext = Progression.XpToNext;
		LocalSelfState.MaxHp = Progression.MaxHp;
		if (Progression.bLeveledUp)
		{
			if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
			{
				Audio->PlaySfx(aethervale::audio::EAudioSfx::LevelUp);
			}
		}
		if (Progression.bLeveledUp && ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(FString::Printf(TEXT("[System] LEVEL UP! You reached Level %d (Max HP %d)."), Progression.Level, Progression.MaxHp));
		}
	}
}

void AAethervalePlayerController::OnNetInventorySync(const FAethervaleInventoryData& Inventory)
{
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->SetInventory(Inventory);
	}
	bHasCachedInventory = true;
	CachedInventory = Inventory;
	if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		LocalChar->ApplyEquipment(Inventory.Equipment);
	}
}

void AAethervalePlayerController::OnNetEquipmentUpdate(const FAethervaleEquipmentUpdateData& Update)
{
	if (Update.EntityId == LocalEntityId)
	{
		// The owner is driven exclusively by InventorySync.
		return;
	}
	if (TWeakObjectPtr<AAethervaleRemoteCharacter>* Existing = RemoteEntities.Find(Update.EntityId))
	{
		if (AAethervaleRemoteCharacter* Actor = Existing->Get())
		{
			Actor->ApplyEquipment(Update.Equipment);
		}
	}
}

void AAethervalePlayerController::OnNetLootSpawn(const FAethervaleLootDropData& Drop)
{
	if (UWorld* World = GetWorld())
	{
		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (AAethervaleLootActor* Spawned = World->SpawnActor<AAethervaleLootActor>(
			AAethervaleLootActor::StaticClass(),
			FVector::ZeroVector,
			FRotator::ZeroRotator,
			SpawnParams))
		{
			Spawned->InitLootDrop(Drop);
			LootActors.Add(Drop.LootId, Spawned);
		}
	}
}

void AAethervalePlayerController::OnNetLootDespawn(int64 LootId, const FString& Reason)
{
	if (TWeakObjectPtr<AAethervaleLootActor>* Found = LootActors.Find(LootId))
	{
		if (AAethervaleLootActor* Actor = Found->Get())
		{
			Actor->Destroy();
		}
		LootActors.Remove(LootId);
	}
	if (Reason == TEXT("looted") && ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->AppendChatMessage(FString::Printf(TEXT("[Loot] Collected loot drop #%lld."), LootId));
	}
	if (Reason == TEXT("looted") && PendingLootPickupId == LootId)
	{
		if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
		{
			Audio->PlaySfx(aethervale::audio::EAudioSfx::LootPickup);
		}
	}
	// ADR-0013 §3.4: brief loot/kneel gesture on the local player once its own pickup succeeds.
	if (Reason == TEXT("looted") && PendingLootPickupId == LootId)
	{
		PendingLootPickupId = 0;
		if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
		{
			if (UAethervaleCharacterRigComponent* LocalRig = LocalChar->GetCharacterRig())
			{
				LocalRig->TriggerGesture(EAethervaleGesture::Loot);
			}
		}
	}
}

void AAethervalePlayerController::UpsertRemoteEntity(const FAethervaleEntityState& State, double NowSeconds)
{
	if (TWeakObjectPtr<AAethervaleRemoteCharacter>* Existing = RemoteEntities.Find(State.EntityId))
	{
		if (AAethervaleRemoteCharacter* Actor = Existing->Get())
		{
			Actor->PushServerSnapshot(NowSeconds, State.WirePosition, State.WireYawRad);
			Actor->UpdateVitals(State.Hp, State.MaxHp, State.State, State.Effects);
			Actor->UpdateSeatedState(State.Posture == TEXT("seated"));
			Actor->UpdateGuildName(State.GuildName);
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
			Spawned->UpdateQuestMarker(CachedQuests);
		RemoteEntities.Add(State.EntityId, Spawned);
		}
	}
}

double AAethervalePlayerController::DistanceToNpcMeters(const AAethervaleRemoteCharacter* Npc) const
{
	const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (!LocalChar || !Npc)
	{
		return TNumericLimits<double>::Max();
	}
	// Wire positions are Y-up meters; the server range-checks the planar X/Z ground distance.
	const FVector PlayerPos = LocalChar->GetPredictedWirePosition();
	const FVector NpcPos = Npc->GetLatestWirePosition();
	return aethervale::interaction::PlanarDistanceXZ(PlayerPos.X, PlayerPos.Z, NpcPos.X, NpcPos.Z);
}


bool AAethervalePlayerController::PickUnderCursor(int64& OutEntityId, int64& OutObjectId, int64* OutLootId, bool* bOutPortal, int32* OutPortalIndex) const
{
	OutEntityId = 0;
	OutObjectId = 0;
	if (OutLootId) { *OutLootId = 0; }
	if (bOutPortal) { *bOutPortal = false; }
	if (OutPortalIndex) { *OutPortalIndex = 0; }
	FVector RayOrigin = FVector::ZeroVector;
	FVector RayDir = FVector::ForwardVector;
	if (!DeprojectMousePositionToWorld(RayOrigin, RayDir))
	{
		return false;
	}
	RayDir = RayDir.GetSafeNormal();

	// Same ray pick as left-click targeting.
	constexpr float MaxPickDistCm = 6000.0f;
	constexpr float PickRadiusCm = 110.0f;
	constexpr float PickRadiusSq = PickRadiusCm * PickRadiusCm;

	float BestEntityT = MaxPickDistCm;
	for (const auto& Pair : RemoteEntities)
	{
		const AAethervaleRemoteCharacter* Actor = Pair.Value.Get();
		if (!Actor)
		{
			continue;
		}
		const FVector Center = Actor->GetActorLocation();
		const FVector ToCenter = Center - RayOrigin;
		const float ProjT = FVector::DotProduct(ToCenter, RayDir);
		if (ProjT <= 0.0f || ProjT >= BestEntityT)
		{
			continue;
		}
		const FVector ClosestPt = RayOrigin + RayDir * ProjT;
		if (FVector::DistSquared(ClosestPt, Center) <= PickRadiusSq)
		{
			BestEntityT = ProjT;
			OutEntityId = Actor->GetEntityId();
		}
	}

	// World objects: ray vs the object's visible bounds, expanded a little so thin gates are easy to click.
	float BestObjectT = MaxPickDistCm;
	for (const auto& Pair : WorldObjectActors)
	{
		const AAethervaleWorldObjectActor* Obj = Pair.Value.Get();
		if (!Obj)
		{
			continue;
		}
		if (Obj->GetObjectEntry().Kind == TEXT("harvest_node") && !Obj->IsHarvestNodeVisible())
		{
			continue;
		}
		FBox Bounds = Obj->GetComponentsBoundingBox(true);
		if (!Bounds.IsValid)
		{
			Bounds = FBox(Obj->GetActorLocation() - FVector(60.0), Obj->GetActorLocation() + FVector(60.0));
		}
		Bounds = Bounds.ExpandBy(20.0);
		const FVector End = RayOrigin + RayDir * MaxPickDistCm;
		if (!FMath::LineBoxIntersection(Bounds, RayOrigin, End, End - RayOrigin))
		{
			continue;
		}
		// Entry distance along the ray (0 if the camera is inside the bounds), by the slab method.
		float EntryT = 0.0f;
		if (!Bounds.IsInsideOrOn(RayOrigin))
		{
			const FVector InvDir(
				FMath::Abs(RayDir.X) > KINDA_SMALL_NUMBER ? 1.0f / RayDir.X : 1.0e9f,
				FMath::Abs(RayDir.Y) > KINDA_SMALL_NUMBER ? 1.0f / RayDir.Y : 1.0e9f,
				FMath::Abs(RayDir.Z) > KINDA_SMALL_NUMBER ? 1.0f / RayDir.Z : 1.0e9f);
			const FVector T1 = (Bounds.Min - RayOrigin) * InvDir;
			const FVector T2 = (Bounds.Max - RayOrigin) * InvDir;
			const float TMin = FMath::Max3(FMath::Min(T1.X, T2.X), FMath::Min(T1.Y, T2.Y), FMath::Min(T1.Z, T2.Z));
			EntryT = FMath::Max(0.0f, TMin);
		}
		if (EntryT < BestObjectT)
		{
			BestObjectT = EntryT;
			OutObjectId = Obj->GetObjectId();
		}
	}

	auto RayBoxEntry = [&](FBox Bounds, float& OutT) -> bool
	{
		if (!Bounds.IsValid)
		{
			return false;
		}
		Bounds = Bounds.ExpandBy(20.0);
		const FVector End = RayOrigin + RayDir * MaxPickDistCm;
		if (!FMath::LineBoxIntersection(Bounds, RayOrigin, End, End - RayOrigin))
		{
			return false;
		}
		OutT = 0.0f;
		if (!Bounds.IsInsideOrOn(RayOrigin))
		{
			const FVector InvDir(
				FMath::Abs(RayDir.X) > KINDA_SMALL_NUMBER ? 1.0f / RayDir.X : 1.0e9f,
				FMath::Abs(RayDir.Y) > KINDA_SMALL_NUMBER ? 1.0f / RayDir.Y : 1.0e9f,
				FMath::Abs(RayDir.Z) > KINDA_SMALL_NUMBER ? 1.0f / RayDir.Z : 1.0e9f);
			const FVector T1 = (Bounds.Min - RayOrigin) * InvDir;
			const FVector T2 = (Bounds.Max - RayOrigin) * InvDir;
			const float TMin = FMath::Max3(FMath::Min(T1.X, T2.X), FMath::Min(T1.Y, T2.Y), FMath::Min(T1.Z, T2.Z));
			OutT = FMath::Max(0.0f, TMin);
		}
		return true;
	};

	float BestLootT = MaxPickDistCm;
	int64 BestLootId = 0;
	for (const auto& Pair : LootActors)
	{
		const AAethervaleLootActor* Loot = Pair.Value.Get();
		if (!Loot)
		{
			continue;
		}
		FBox Bounds = Loot->GetComponentsBoundingBox(true);
		if (!Bounds.IsValid)
		{
			Bounds = FBox(Loot->GetActorLocation() - FVector(40.0), Loot->GetActorLocation() + FVector(40.0, 40.0, 90.0));
		}
		float EntryT = 0.0f;
		if (RayBoxEntry(Bounds, EntryT) && EntryT < BestLootT)
		{
			BestLootT = EntryT;
			BestLootId = Loot->GetLootId();
		}
	}

	float BestPortalT = MaxPickDistCm;
	bool bPortalHit = false;
	int32 HitPortalIndex = 0;
	if (const AAethervaleZonePropsActor* Props = FindZoneProps())
	{
		const int32 PortalCount = FAethervaleKingsmarket::GetZonePortals(ActiveZoneId).Num();
		for (int32 PortalIndex = 0; PortalIndex < PortalCount; ++PortalIndex)
		{
			float EntryT = 0.0f;
			if (RayBoxEntry(Props->GetPortalPickBounds(PortalIndex), EntryT)
				&& (!bPortalHit || EntryT < BestPortalT))
			{
				BestPortalT = EntryT;
				bPortalHit = true;
				HitPortalIndex = PortalIndex;
			}
		}
	}

	// Keep only the closest hit among entity, world object, loot and portal.
	float BestT = MaxPickDistCm + 1.0f;
	int32 BestKind = 0; // 1 entity, 2 object, 3 loot, 4 portal
	if (OutEntityId > 0) { BestT = BestEntityT; BestKind = 1; }
	if (OutObjectId > 0 && (BestKind == 0 || BestObjectT < BestT)) { BestT = BestObjectT; BestKind = 2; }
	if (BestLootId > 0 && (BestKind == 0 || BestLootT < BestT)) { BestT = BestLootT; BestKind = 3; }
	if (bPortalHit && (BestKind == 0 || BestPortalT < BestT)) { BestT = BestPortalT; BestKind = 4; }
	if (BestKind != 1) { OutEntityId = 0; }
	if (BestKind != 2) { OutObjectId = 0; }
	if (OutLootId && BestKind == 3) { *OutLootId = BestLootId; }
	if (bOutPortal && BestKind == 4) { *bOutPortal = true; }
	if (OutPortalIndex && BestKind == 4) { *OutPortalIndex = HitPortalIndex; }
	return BestKind != 0;
}


AAethervaleLootActor* AAethervalePlayerController::GetTargetedLoot() const
{
	if (TargetedLootId == 0)
	{
		return nullptr;
	}
	if (const TWeakObjectPtr<AAethervaleLootActor>* Found = LootActors.Find(TargetedLootId))
	{
		return Found->Get();
	}
	return nullptr;
}

void AAethervalePlayerController::ClearLootTarget()
{
	if (AAethervaleLootActor* Loot = GetTargetedLoot())
	{
		Loot->SetTargeted(false);
	}
	TargetedLootId = 0;
}

void AAethervalePlayerController::SelectLootTarget(int64 LootId)
{
	if (LootId <= 0)
	{
		ClearLootTarget();
		return;
	}
	ClearPortalTarget();
	ClearWorldObjectTarget();
	if (CurrentTargetId != 0)
	{
		SelectTargetById(0);
	}
	if (TargetedLootId != LootId)
	{
		ClearLootTarget();
	}
	TargetedLootId = LootId;
	if (AAethervaleLootActor* Loot = GetTargetedLoot())
	{
		Loot->SetTargeted(true);
	}
}

AAethervaleZonePropsActor* AAethervalePlayerController::FindZoneProps() const
{
	if (const UWorld* World = GetWorld())
	{
		for (TActorIterator<AAethervaleZonePropsActor> It(World); It; ++It)
		{
			return *It;
		}
	}
	return nullptr;
}

void AAethervalePlayerController::ClearPortalTarget()
{
	if (bPortalTargeted)
	{
		if (AAethervaleZonePropsActor* Props = FindZoneProps())
		{
			Props->SetPortalTargeted(false);
		}
	}
	bPortalTargeted = false;
	TargetedPortalIndex = 0;
}

void AAethervalePlayerController::SelectPortalTarget(int32 PortalIndex)
{
	ClearLootTarget();
	ClearWorldObjectTarget();
	if (CurrentTargetId != 0)
	{
		SelectTargetById(0);
	}
	bPortalTargeted = true;
	TargetedPortalIndex = FAethervaleKingsmarket::GetZonePortals(ActiveZoneId).IsValidIndex(PortalIndex) ? PortalIndex : 0;
	if (AAethervaleZonePropsActor* Props = FindZoneProps())
	{
		Props->SetPortalTargeted(true, TargetedPortalIndex);
	}
}

double AAethervalePlayerController::DistanceToLootMeters(const AAethervaleLootActor* Loot) const
{
	const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (!LocalChar || !Loot)
	{
		return TNumericLimits<double>::Max();
	}
	const FVector P = LocalChar->GetPredictedWirePosition();
	const FVector L = Loot->GetWirePosition();
	return aethervale::interaction::PlanarDistanceXZ(P.X, P.Z, L.X, L.Z);
}

double AAethervalePlayerController::DistanceToPortalMeters() const
{
	const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (!LocalChar)
	{
		return TNumericLimits<double>::Max();
	}
	const FVector P = LocalChar->GetPredictedWirePosition();
	const FVector2D PortalXZ = GetSelectedPortal().WireXZ;
	return aethervale::interaction::PlanarDistanceXZ(P.X, P.Z, PortalXZ.X, PortalXZ.Y);
}

void AAethervalePlayerController::FocusNearestUsable()
{
	EAethervaleFocusKind Kind = EAethervaleFocusKind::None;
	int64 Id = 0;
	if (!FindNearestUsableWithin(aethervale::interaction::kFocusRangeMeters, Kind, Id))
	{
		return;
	}
	switch (Kind)
	{
	case EAethervaleFocusKind::Npc:
		SelectTargetById(Id);
		break;
	case EAethervaleFocusKind::WorldObject:
		SelectWorldObjectTarget(Id);
		break;
	case EAethervaleFocusKind::Loot:
		SelectLootTarget(Id);
		break;
	case EAethervaleFocusKind::Portal:
		SelectPortalTarget(static_cast<int32>(Id));
		break;
	default:
		break;
	}
}

void AAethervalePlayerController::InteractTargetedLoot()
{
	AAethervaleLootActor* Loot = GetTargetedLoot();
	if (!Loot)
	{
		ClearLootTarget();
		return;
	}
	// Server LOOT_PICKUP_RANGE is 5 m; beyond it, report too far and send nothing.
	if (DistanceToLootMeters(Loot) > aethervale::interaction::kLootPickupRangeMeters)
	{
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(TEXT("[Error] You are too far away to loot that."));
		}
		return;
	}
	if (!HasInteractionLineOfSight(Loot->GetWirePosition().X, Loot->GetWirePosition().Z))
	{
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(TEXT("[Error] Loot is out of range (line of sight blocked)."));
		}
		return;
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendLootPickup(Loot->GetLootId());
			PendingLootPickupId = Loot->GetLootId();
		}
	}
}

void AAethervalePlayerController::InteractTargetedPortal()
{
	// Existing portal use range is 4.5 m.
	if (DistanceToPortalMeters() > aethervale::interaction::kPortalInteractRangeMeters)
	{
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(TEXT("[Error] You are too far away to use the Runestone Portal."));
		}
		return;
	}
	// Use the selected portal itself: the same portal whose range was just checked.
	const FAethervaleTownPortal& SelectedPortal = GetSelectedPortal();
	const FString PortalId = SelectedPortal.Id;
	const FString DestName = FAethervaleMapProjection::GetZoneDisplayName(SelectedPortal.ToZoneId);
	// The server's PortalUse checks the portal position and excludes no collider.
	if (!HasInteractionLineOfSight(SelectedPortal.WireXZ.X, SelectedPortal.WireXZ.Y))
	{
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(TEXT("[Error] The Runestone Portal is out of range (line of sight blocked)."));
		}
		return;
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendPortalUse(PortalId);
			if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
			{
				Audio->PlaySfx(aethervale::audio::EAudioSfx::PortalActivate);
			}
			if (ZoneChatWidget.IsValid())
			{
				ZoneChatWidget->AppendChatMessage(FString::Printf(TEXT("[System] Channeling Runestone Portal to %s..."), *DestName));
			}
		}
	}
}

void AAethervalePlayerController::SelectWorldObjectTarget(int64 ObjectId)
{
	if (ObjectId <= 0)
	{
		ClearWorldObjectTarget();
		return;
	}
	ClearLootTarget();
	ClearPortalTarget();
	if (CurrentTargetId != 0)
	{
		SelectTargetById(0);
	}
	if (TargetedWorldObjectId != ObjectId)
	{
		if (AAethervaleWorldObjectActor* Prev = GetTargetedWorldObject())
		{
			Prev->SetTargeted(false);
		}
	}
	TargetedWorldObjectId = ObjectId;
	if (AAethervaleWorldObjectActor* Obj = GetTargetedWorldObject())
	{
		Obj->SetTargeted(true);
	}
}

void AAethervalePlayerController::ClearWorldObjectTarget()
{
	if (AAethervaleWorldObjectActor* Obj = GetTargetedWorldObject())
	{
		Obj->SetTargeted(false);
	}
	TargetedWorldObjectId = 0;
}

bool AAethervalePlayerController::FindNearestUsableWithin(double MaxRangeMeters, EAethervaleFocusKind& OutKind, int64& OutId) const
{
	OutKind = EAethervaleFocusKind::None;
	OutId = 0;
	const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (!LocalChar)
	{
		return false;
	}
	const FVector PlayerPos = LocalChar->GetPredictedWirePosition();
	double Best = MaxRangeMeters;
	auto Consider = [&](double Dist, EAethervaleFocusKind Kind, int64 Id)
	{
		if (Dist <= Best)
		{
			Best = Dist;
			OutKind = Kind;
			OutId = Id;
		}
	};

	for (const auto& Pair : RemoteEntities)
	{
		const AAethervaleRemoteCharacter* Actor = Pair.Value.Get();
		if (!Actor || !Actor->IsAlive() || (!Actor->IsQuestGiver() && !Actor->IsVendor()
				&& !FAethervaleVendorWindowState::IsPlaceholderVendor(Actor->GetEntityId())))
		{
			continue;
		}
		const FVector NpcPos = Actor->GetLatestWirePosition();
		if (!HasInteractionLineOfSight(NpcPos.X, NpcPos.Z))
		{
			continue;
		}
		Consider(aethervale::interaction::PlanarDistanceXZ(PlayerPos.X, PlayerPos.Z, NpcPos.X, NpcPos.Z), EAethervaleFocusKind::Npc, Actor->GetEntityId());
	}
	for (const auto& Pair : WorldObjectActors)
	{
		const AAethervaleWorldObjectActor* Obj = Pair.Value.Get();
		if (!Obj || !Obj->IsInteractable(LocalEntityId))
		{
			continue;
		}
		const FVector ObjPos = Obj->GetWirePosition();
		if (!HasWorldObjectLineOfSight(Obj))
		{
			continue;
		}
		Consider(aethervale::interaction::PlanarDistanceXZ(PlayerPos.X, PlayerPos.Z, ObjPos.X, ObjPos.Z), EAethervaleFocusKind::WorldObject, Obj->GetObjectId());
	}
	// Loot drops and portals are usable things too (Architect's ruling).
	for (const auto& Pair : LootActors)
	{
		const AAethervaleLootActor* Loot = Pair.Value.Get();
		if (!Loot)
		{
			continue;
		}
		const FVector LootPos = Loot->GetWirePosition();
		if (!HasInteractionLineOfSight(LootPos.X, LootPos.Z))
		{
			continue;
		}
		Consider(aethervale::interaction::PlanarDistanceXZ(PlayerPos.X, PlayerPos.Z, LootPos.X, LootPos.Z), EAethervaleFocusKind::Loot, Loot->GetLootId());
	}
	{
		const TArray<FAethervaleTownPortal>& Portals = FAethervaleKingsmarket::GetZonePortals(ActiveZoneId);
		for (int32 PortalIndex = 0; PortalIndex < Portals.Num(); ++PortalIndex)
		{
			const FVector2D PortalXZ = Portals[PortalIndex].WireXZ;
			if (!HasInteractionLineOfSight(PortalXZ.X, PortalXZ.Y))
			{
				continue;
			}
			Consider(aethervale::interaction::PlanarDistanceXZ(PlayerPos.X, PlayerPos.Z, PortalXZ.X, PortalXZ.Y), EAethervaleFocusKind::Portal, PortalIndex);
		}
	}
	return OutKind != EAethervaleFocusKind::None;
}

AAethervaleWorldObjectActor* AAethervalePlayerController::GetTargetedWorldObject() const
{
	if (TargetedWorldObjectId == 0)
	{
		return nullptr;
	}
	if (const TWeakObjectPtr<AAethervaleWorldObjectActor>* Found = WorldObjectActors.Find(TargetedWorldObjectId))
	{
		return Found->Get();
	}
	return nullptr;
}

double AAethervalePlayerController::DistanceToWorldObjectMeters(const AAethervaleWorldObjectActor* Obj) const
{
	const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (!LocalChar || !Obj)
	{
		return TNumericLimits<double>::Max();
	}
	const FVector PlayerPos = LocalChar->GetPredictedWirePosition();
	const FVector ObjPos = Obj->GetWirePosition();
	return aethervale::interaction::PlanarDistanceXZ(PlayerPos.X, PlayerPos.Z, ObjPos.X, ObjPos.Z);
}

void AAethervalePlayerController::ApplyWorldObjectInteractDecision(
	AAethervaleWorldObjectActor* Obj,
	aethervale::interaction::EInteractDecision Decision)
{
	if (!Obj)
	{
		return;
	}
	if (Decision == aethervale::interaction::EInteractDecision::TooFarAway)
	{
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(FString::Printf(
				TEXT("[Error] You are too far away to interact with %s."), *Obj->GetObjectEntry().Name));
		}
		return;
	}
	if (Decision == aethervale::interaction::EInteractDecision::Interact)
	{
		InteractWorldObject(Obj);
	}
}

void AAethervalePlayerController::ApplyNpcInteractDecision(
	AAethervaleRemoteCharacter* Npc,
	aethervale::interaction::EInteractDecision Decision)
{
	if (!Npc)
	{
		return;
	}
	if (Decision == aethervale::interaction::EInteractDecision::TooFarAway)
	{
		// Client-side range check with the server's 5.0 m INTERACT_RANGE; nothing is sent.
		// The server's own range checks stay in place for modified clients.
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(FString::Printf(TEXT("[Error] You are too far away to interact with %s."), *Npc->GetDisplayName()));
		}
		return;
	}
	if (Decision != aethervale::interaction::EInteractDecision::Interact)
	{
		return;
	}

	if (FAethervaleAuctionWindowState::IsAuctioneer(Npc->GetEntityId()))
	{
		// ADR-0023 §6: interacting with Aldous Goldquill opens the Auction House.
		if (Npc->IsAlive())
		{
			OpenAuctionHouseFor(Npc);
		}
	}
	else if (FAethervaleVendorWindowState::IsPlaceholderVendor(Npc->GetEntityId()))
	{
		if (Npc->IsAlive() && ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(TEXT("[Vendor] ") + FAethervaleVendorWindowState::PlaceholderLine(Npc->GetEntityId(), Npc->GetDisplayName()));
		}
	}
	else if (Npc->IsQuestGiver())
	{
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->SetQuests(CachedQuests);
			ZoneChatWidget->OpenQuestDialog(Npc->GetEntityId(), Npc->GetDisplayName());
		}
		BeginNpcInteraction(Npc);
	}
	else if (Npc->IsVendor())
	{
		if (UGameInstance* GI = GetGameInstance())
		{
			if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
			{
				if (Net->SendVendorCatalogRequest(Npc->GetEntityId()))
				{
					PendingVendorCatalogNpcId = Npc->GetEntityId();
				}
			}
		}
		BeginNpcInteraction(Npc);
	}
}

void AAethervalePlayerController::HandleRightClickInteract()
{
	int64 PickedId = 0;
	int64 PickedObjectId = 0;
	int64 PickedLootId = 0;
	bool bPickedPortal = false;
	int32 PickedPortalIndex = 0;
	PickUnderCursor(PickedId, PickedObjectId, &PickedLootId, &bPickedPortal, &PickedPortalIndex);

	if (PickedLootId > 0)
	{
		// Right-clicking a loot drop targets it and picks it up (range checked).
		SelectLootTarget(PickedLootId);
		InteractTargetedLoot();
		return;
	}
	if (bPickedPortal)
	{
		// Right-clicking the portal targets it and uses it (range checked).
		SelectPortalTarget(PickedPortalIndex);
		InteractTargetedPortal();
		return;
	}
	if (PickedObjectId > 0)
	{
		// M19.1 ruling: right-clicking a seat, gate, harvest node or crafting station targets and uses it.
		AAethervaleWorldObjectActor* Obj = nullptr;
		if (TWeakObjectPtr<AAethervaleWorldObjectActor>* Found = WorldObjectActors.Find(PickedObjectId))
		{
			Obj = Found->Get();
		}
		if (!Obj)
		{
			return;
		}
		SelectWorldObjectTarget(PickedObjectId);
		const aethervale::interaction::EInteractDecision ObjDecision = aethervale::interaction::DecideObjectInteract(
			true, Obj->IsInteractable(LocalEntityId), DistanceToWorldObjectMeters(Obj), Obj->GetInteractRangeMeters());
		ApplyWorldObjectInteractDecision(Obj, ObjDecision);
		return;
	}

	if (PickedId <= 0)
	{
		return;
	}
	AAethervaleRemoteCharacter* Picked = nullptr;
	if (TWeakObjectPtr<AAethervaleRemoteCharacter>* Found = RemoteEntities.Find(PickedId))
	{
		Picked = Found->Get();
	}
	const bool bFriendly = Picked && Picked->IsAlive() && (Picked->IsQuestGiver() || Picked->IsVendor()
		|| FAethervaleVendorWindowState::IsPlaceholderVendor(Picked->GetEntityId()));
	const aethervale::interaction::EInteractDecision Decision = aethervale::interaction::DecideRightClickInteract(
		bFriendly, bFriendly ? DistanceToNpcMeters(Picked) : 0.0);
	if (Decision == aethervale::interaction::EInteractDecision::None)
	{
		// Right-clicking anything other than a friendly NPC or world object keeps today's behavior (camera only).
		return;
	}
	if (CurrentTargetId != PickedId)
	{
		SelectTargetById(PickedId);
	}
	ApplyNpcInteractDecision(Picked, Decision);
}

void AAethervalePlayerController::RefreshFriendlyNpcQuestMarkers()
{
	for (const auto& Pair : RemoteEntities)
	{
		if (AAethervaleRemoteCharacter* Actor = Pair.Value.Get())
		{
			if (Actor->IsQuestGiver())
			{
				Actor->UpdateQuestMarker(CachedQuests);
			}
		}
	}
}

void AAethervalePlayerController::HandleQuestAccept(int64 NpcEntityId, const FString& QuestId)
{
	if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
	{
		Audio->PlaySfx(aethervale::audio::EAudioSfx::QuestAccept);
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendQuestAccept(NpcEntityId, QuestId);
		}
	}
}

void AAethervalePlayerController::HandleQuestAbandon(const FString& QuestId)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendQuestAbandon(QuestId);
		}
	}
}

void AAethervalePlayerController::HandleQuestTurnIn(int64 NpcEntityId, const FString& QuestId)
{
	if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
	{
		Audio->PlaySfx(aethervale::audio::EAudioSfx::QuestComplete);
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendQuestTurnIn(NpcEntityId, QuestId);
		}
	}
}

void AAethervalePlayerController::HandleVendorBuy(int64 NpcEntityId, const FString& ItemId, int32 Quantity)
{
	if (!ZoneTransferGate.CanAcceptInteraction())
	{
		if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetVendorWindow().IsValid()) { ZoneChatWidget->GetVendorWindow()->FailSend(); }
		return;
	}
	UGameInstance* GI = GetGameInstance();
	UAethervaleNetSubsystem* Net = GI ? GI->GetSubsystem<UAethervaleNetSubsystem>() : nullptr;
	if (!Net || !Net->SendVendorBuy(NpcEntityId, ItemId, Quantity))
	{
		if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetVendorWindow().IsValid()) { ZoneChatWidget->GetVendorWindow()->FailSend(); }
		return;
	}
	if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
	{
		Audio->PlaySfx(aethervale::audio::EAudioSfx::VendorBuy);
	}
}

void AAethervalePlayerController::HandleVendorSell(int64 NpcEntityId, int32 BagSlot, int32 Quantity)
{
	UGameInstance* GI = GetGameInstance();
	UAethervaleNetSubsystem* Net = GI ? GI->GetSubsystem<UAethervaleNetSubsystem>() : nullptr;
	if (!Net || !Net->SendVendorSell(NpcEntityId, BagSlot, Quantity))
	{
		if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetVendorWindow().IsValid()) { ZoneChatWidget->GetVendorWindow()->FailSend(); }
		return;
	}
	if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
	{
		Audio->PlaySfx(aethervale::audio::EAudioSfx::VendorSell);
	}
}

void AAethervalePlayerController::OnNetQuestSync(const TArray<FAethervaleQuestEntry>& Quests)
{
	CachedQuests = Quests;
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->SetQuests(CachedQuests);
	}
	RefreshFriendlyNpcQuestMarkers();
}

void AAethervalePlayerController::OnNetVendorCatalog(const FAethervaleVendorCatalogData& Catalog)
{
	const bool bWasRefresh = PendingVendorRefreshNpcId != 0 && PendingVendorRefreshNpcId == Catalog.NpcEntityId;
	if (bWasRefresh)
	{
		PendingVendorRefreshNpcId = 0;
	}
	if (!ZoneChatWidget.IsValid())
	{
		return;
	}

	// Catalogs arrive asynchronously. Drop them unless the same vendor interaction is still active.
	// The player may have walked away or closed the dialog since the last tick.
	bool bActiveVendor = Catalog.NpcEntityId != 0 && InteractingNpcId == Catalog.NpcEntityId;
	if (bActiveVendor)
	{
		UpdateNpcInteractionState(false);
		bActiveVendor = InteractingNpcId == Catalog.NpcEntityId;
	}
	if (!bActiveVendor)
	{
		// Keep the pending request of a different NPC the player may have switched to.
		if (PendingVendorCatalogNpcId == Catalog.NpcEntityId)
		{
			PendingVendorCatalogNpcId = 0;
		}
		return;
	}

	PendingVendorCatalogNpcId = 0;
	// OpenVendorPanel shows the Auctioneer's line instead of a window.
	ZoneChatWidget->OpenVendorPanel(Catalog);
}

void AAethervalePlayerController::OnNetEconomyResult(const FAethervaleEconomyResultData& Result)
{
	if (!ZoneChatWidget.IsValid())
	{
		return;
	}
	if (ZoneChatWidget->GetVendorWindow().IsValid())
	{
		ZoneChatWidget->GetVendorWindow()->ApplyEconomyResult(Result.RequestId, Result.Status);
	}
	if (ZoneChatWidget->GetTradeWindow().IsValid())
	{
		ZoneChatWidget->GetTradeWindow()->ApplyEconomyResult(Result.RequestId, Result.Status);
	}
	if (ZoneChatWidget->GetMailWindow().IsValid())
	{
		ZoneChatWidget->GetMailWindow()->ApplyEconomyResult(Result.RequestId, Result.Status);
	}
	if (ZoneChatWidget->GetAuctionWindow().IsValid())
	{
		ZoneChatWidget->GetAuctionWindow()->ApplyEconomyResult(Result.RequestId, Result.Status);
	}
}

void AAethervalePlayerController::OnNetServerRequestError(const FString& Code, const FString& RequestId)
{
	if (!ZoneChatWidget.IsValid())
	{
		return;
	}
	if (ZoneChatWidget->GetTradeWindow().IsValid())
	{
		ZoneChatWidget->GetTradeWindow()->ApplyError(Code, RequestId);
	}
	if (ZoneChatWidget->GetMailWindow().IsValid())
	{
		ZoneChatWidget->GetMailWindow()->ApplyError(Code, RequestId);
	}
	if (ZoneChatWidget->GetAuctionWindow().IsValid() && ZoneChatWidget->GetAuctionWindow()->ApplyError(Code, RequestId))
	{
		return;
	}
}

void AAethervalePlayerController::OnNetServerErrorCode(const FString& Code, int32 RestockSeconds)
{
	// A catalog request to the placeholder Auctioneer comes back invalid_target: say his line instead.
	if (Code == TEXT("invalid_target") && FAethervaleVendorWindowState::IsPlaceholderVendor(PendingVendorCatalogNpcId))
	{
		if (ZoneChatWidget.IsValid())
		{
			ZoneChatWidget->AppendChatMessage(TEXT("[Vendor] ") + FAethervaleVendorWindowState::PlaceholderLine(PendingVendorCatalogNpcId, FString()));
		}
		PendingVendorCatalogNpcId = 0;
		return;
	}
	if (Code == TEXT("stale_state") || Code == TEXT("persistence_failed") || Code == TEXT("zone_loading"))
	{
		PendingLootPickupId = 0;
		PendingVendorCatalogNpcId = 0;
		PendingVendorRefreshNpcId = 0;
	}
	if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetVendorWindow().IsValid())
	{
		if (!ZoneChatWidget->GetVendorWindow()->ApplyError(Code, RestockSeconds)
			&& (Code == TEXT("out_of_range") || Code == TEXT("invalid_target") || Code == TEXT("caster_dead")))
		{
			PendingVendorRefreshNpcId = 0;
		}
	}
}

void AAethervalePlayerController::TickVendorWindow(float DeltaSeconds)
{
	if (!ZoneChatWidget.IsValid() || !ZoneChatWidget->IsVendorPanelOpen())
	{
		return;
	}
	const TSharedPtr<SAethervaleVendorWidget> Window = ZoneChatWidget->GetVendorWindow();
	if (!Window.IsValid())
	{
		return;
	}
	// UpdateNpcInteraction closes this window when the player leaves or the vendor is gone.
	const int64 NpcId = Window->GetState().GetNpcEntityId();
	Window->AdvanceTime(DeltaSeconds);
	if (Window->ConsumeTradeTimeout())
	{
		if (UGameInstance* GI = GetGameInstance())
		{
			if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
			{
				Net->MarkVendorRequestRetryable();
			}
		}
	}
	if (Window->ConsumeRefreshRequest())
	{
		UGameInstance* GI = GetGameInstance();
		UAethervaleNetSubsystem* Net = GI ? GI->GetSubsystem<UAethervaleNetSubsystem>() : nullptr;
		if (Net && Net->SendVendorCatalogRequest(NpcId))
		{
			PendingVendorRefreshNpcId = NpcId;
		}
	}
}

void AAethervalePlayerController::OnNetZoneTransfer(const FAethervaleZoneTransferData& Data)
{
	const uint64 TransferEpoch = static_cast<uint64>(FMath::Max<int64>(0, Data.TransferEpoch));
	ZoneTransferGate.BeginTransfer(TransferEpoch, Data.TransferReason, Data.LinkId);
	if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		LocalChar->SetInputActive(false);
	}
	if (LyraClient)
	{
		LyraClient->ResetPlayback();
	}
	EndNpcInteraction();
	CurrentTargetId = 0;
	ClearWorldObjectTarget();
	ClearLootTarget();
	ClearPortalTarget();
	PendingLootPickupId = 0;
	ClearRemoteEntities();
	ClearLootActors();
	ClearWorldObjectActors();
	PendingVendorCatalogNpcId = 0;
	PendingVendorRefreshNpcId = 0;
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->CloseVendorPanel();
		ZoneChatWidget->CloseCraftingStation();
		ZoneChatWidget->DismissTradeInvite();
		ZoneChatWidget->CloseTradeWindow();
		ZoneChatWidget->CloseMailWindow();
		ZoneChatWidget->CloseAuctionHouse();
	}

	LocalSelfState.ZoneId = Data.ToZoneId;
	LocalSelfState.WirePosition = Data.WirePosition;
	LocalSelfState.WireYawRad = Data.WireYawRad;

	const FString DisplayZoneName = Data.ZoneName.IsEmpty()
		? FAethervaleMapProjection::GetZoneDisplayName(Data.ToZoneId)
		: Data.ZoneName;
	ApplyZoneSwap(Data.ToZoneId, DisplayZoneName);

	// M19.1 item 9: zone entry banner on every zone change / portal.
	// Architect ruling: the banner names zones from the client's zone display table, so Zone 1 is
	// always "Aethervale Meadow" even when the server's zone_name differs. The chat line is unchanged.
	// ApplyZoneSwap clamps unknown ids the same way, so the banner matches the loaded zone.
	if (ZoneChatWidget.IsValid())
	{
		const int32 BannerZoneId = FAethervaleZones::Resolve(Data.ToZoneId);
		ZoneChatWidget->ShowZoneBanner(BannerZoneId, FAethervaleMapProjection::GetZoneDisplayName(BannerZoneId));
	}

	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<AAethervaleAtmosphereActor> It(World); It; ++It)
		{
			It->SyncWorldTime(Data.WorldTimeHours, Data.DayLengthSeconds);
		}
	}
	if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
	{
		Audio->SetTimeOfDayHours(Data.WorldTimeHours);
	}

	if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		LocalChar->ResetAuthoritativeState(Data.WirePosition, Data.WireYawRad);
	}

	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->AppendChatMessage(FString::Printf(
			TEXT("[System] Entered Zone %d: %s."),
			Data.ToZoneId,
			*DisplayZoneName));
	}

	// Protocol v12: acknowledge destination zone load with ZoneTransferReady.
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendZoneTransferReady(TransferEpoch);
		}
	}
	ZoneTransferGate.CompleteTransfer(TransferEpoch);
	if (AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		LocalChar->SetInputActive(CurrentPhase == EAethervaleClientPhase::InWorld && ZoneTransferGate.CanAcceptMovementInput());
	}
}

void AAethervalePlayerController::OnNetWorldTimeSync(const FAethervaleWorldTimeSyncData& Data)
{
	if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
	{
		Audio->SetTimeOfDayHours(Data.TimeOfDayHours);
	}
	if (UWorld* World = GetWorld())
	{
		for (TActorIterator<AAethervaleAtmosphereActor> It(World); It; ++It)
		{
			It->SyncWorldTime(Data.TimeOfDayHours, Data.DayLengthSeconds);
		}
		for (TActorIterator<AAethervaleZonePropsActor> It(World); It; ++It)
		{
			It->SetWorldTimeOfDay(Data.TimeOfDayHours);
		}
	}
	if (ZoneChatWidget.IsValid())
	{
		const FString ClockStr = FString::Printf(
			TEXT("%s · %s"),
			*AAethervaleAtmosphereActor::FormatWorldClock(Data.TimeOfDayHours),
			*AAethervaleAtmosphereActor::GetTimeOfDayPhaseLabel(Data.TimeOfDayHours));
		ZoneChatWidget->SetWorldClockText(ClockStr);
	}
}


void AAethervalePlayerController::OnNetWorldObjectSync(const FAethervaleWorldObjectSyncData& Data)
{
	ClearWorldObjectActors();

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervalePlayerCharacter* CollisionChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (CollisionChar)
	{
		CollisionChar->GetCollisionWorld().SetAllActive();
	}
	for (const FAethervaleWorldObjectEntry& Entry : Data.Objects)
	{
		if (CollisionChar)
		{
			CollisionChar->ApplyWorldObjectCollision(Entry);
		}
		if (AAethervaleWorldObjectActor* Spawned = World->SpawnActor<AAethervaleWorldObjectActor>(
			AAethervaleWorldObjectActor::StaticClass(),
			FVector::ZeroVector,
			FRotator::ZeroRotator,
			SpawnParams))
		{
			Spawned->InitWorldObject(Entry);
			WorldObjectActors.Add(Entry.ObjectId, Spawned);
		}
	}
}

void AAethervalePlayerController::OnNetWorldObjectUpdate(const FAethervaleWorldObjectEntry& Entry)
{
	if (AAethervalePlayerCharacter* CollisionChar = Cast<AAethervalePlayerCharacter>(GetPawn()))
	{
		CollisionChar->ApplyWorldObjectCollision(Entry);
	}
	if (TWeakObjectPtr<AAethervaleWorldObjectActor>* Found = WorldObjectActors.Find(Entry.ObjectId))
	{
		if (AAethervaleWorldObjectActor* Actor = Found->Get())
		{
			Actor->ApplyUpdate(Entry);
			return;
		}
		WorldObjectActors.Remove(Entry.ObjectId);
	}

	if (UWorld* World = GetWorld())
	{
		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (AAethervaleWorldObjectActor* Spawned = World->SpawnActor<AAethervaleWorldObjectActor>(
			AAethervaleWorldObjectActor::StaticClass(),
			FVector::ZeroVector,
			FRotator::ZeroRotator,
			SpawnParams))
		{
			Spawned->InitWorldObject(Entry);
			WorldObjectActors.Add(Entry.ObjectId, Spawned);
		}
	}
}

void AAethervalePlayerController::OnNetPartyInviteReceived(const FAethervalePartyInviteData& Invite)
{
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->ShowPartyInvite(Invite, 30.0f);
		ZoneChatWidget->AppendChatMessage(FString::Printf(
			TEXT("[Party] %s invited you to join their party."), *Invite.FromName));
	}
}

void AAethervalePlayerController::OnNetPartySync(const FAethervalePartySyncData& Party)
{
	const bool bWasInParty = (CachedPartyState.PartyId > 0 && CachedPartyState.Members.Num() >= 2);
	CachedPartyState = Party;
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->UpdatePartyState(CachedPartyState, LocalEntityId, ActiveZoneId);
		const bool bNowInParty = (CachedPartyState.PartyId > 0 && CachedPartyState.Members.Num() >= 2);
		if (bWasInParty && !bNowInParty)
		{
			ZoneChatWidget->AppendChatMessage(TEXT("[Party] You are no longer in a party."));
		}
	}
}

void AAethervalePlayerController::HandlePartyMemberClicked(int64 EntityId)
{
	if (EntityId <= 0 || EntityId == LocalEntityId)
	{
		return;
	}
	SelectTargetById(EntityId);
}

void AAethervalePlayerController::HandlePartyKickClicked(int64 CharacterId)
{
	if (CharacterId <= 0)
	{
		return;
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendPartyKick(CharacterId);
		}
	}
}

void AAethervalePlayerController::HandlePartyLeaveClicked()
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendPartyLeave();
		}
	}
}

void AAethervalePlayerController::HandlePartyInviteResponded(int64 InviteId, bool bAccept)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendPartyInviteResponse(InviteId, bAccept);
		}
	}
}

void AAethervalePlayerController::HandleInviteTargetClicked(const FString& TargetName)
{
	if (TargetName.IsEmpty())
	{
		return;
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendPartyInvite(TargetName);
			if (ZoneChatWidget.IsValid())
			{
				ZoneChatWidget->AppendChatMessage(FString::Printf(
					TEXT("[Party] Invited %s to your party."), *TargetName));
			}
		}
	}
}


// ============================================================================
// Phase 18B/18C: Whispers, Friends, Guilds & Crafting (ADR-0019)
// ============================================================================

bool AAethervalePlayerController::ParseSocialChatCommand(
	const FString& Input,
	const FString& InLastWhisperSender,
	FString& OutKind,
	FString& OutTarget,
	FString& OutMessage)
{
	OutKind.Empty();
	OutTarget.Empty();
	OutMessage.Empty();

	const FString Trimmed = Input.TrimStartAndEnd();
	if (Trimmed.StartsWith(TEXT("/w "), ESearchCase::IgnoreCase) ||
		Trimmed.StartsWith(TEXT("/whisper "), ESearchCase::IgnoreCase))
	{
		const int32 FirstSpace = Trimmed.Find(TEXT(" "));
		const FString Rest = (FirstSpace != INDEX_NONE) ? Trimmed.Mid(FirstSpace + 1).TrimStartAndEnd() : FString();
		const int32 SecondSpace = Rest.Find(TEXT(" "));
		OutKind = TEXT("whisper");
		if (SecondSpace != INDEX_NONE)
		{
			OutTarget = Rest.Left(SecondSpace).TrimStartAndEnd();
			OutMessage = Rest.Mid(SecondSpace + 1).TrimStartAndEnd();
		}
		else
		{
			OutTarget = Rest;
		}
		return true;
	}

	if (Trimmed.StartsWith(TEXT("/r "), ESearchCase::IgnoreCase) ||
		Trimmed.Equals(TEXT("/r"), ESearchCase::IgnoreCase))
	{
		OutKind = TEXT("whisper");
		OutTarget = InLastWhisperSender;
		OutMessage = Trimmed.Len() > 2 ? Trimmed.Mid(2).TrimStartAndEnd() : FString();
		return true;
	}

	if (Trimmed.StartsWith(TEXT("/g "), ESearchCase::IgnoreCase) ||
		Trimmed.StartsWith(TEXT("/guild "), ESearchCase::IgnoreCase))
	{
		const int32 FirstSpace = Trimmed.Find(TEXT(" "));
		OutKind = TEXT("guild");
		OutMessage = (FirstSpace != INDEX_NONE) ? Trimmed.Mid(FirstSpace + 1).TrimStartAndEnd() : FString();
		return true;
	}

	return false;
}

void AAethervalePlayerController::OnNetWhisperReceived(const FAethervaleWhisperMessage& Whisper)
{
	if (!Whisper.bOutgoing && !Whisper.FromName.IsEmpty())
	{
		LastWhisperSender = Whisper.FromName;
	}
	if (ZoneChatWidget.IsValid())
	{
		const FString Line = Whisper.bOutgoing
			? FString::Printf(TEXT("[To %s]: %s"), *Whisper.ToName, *Whisper.Message)
			: FString::Printf(TEXT("[From %s]: %s"), *Whisper.FromName, *Whisper.Message);
		ZoneChatWidget->AppendChatMessage(Line);
	}
}

void AAethervalePlayerController::OnNetFriendListSync(const TArray<FAethervaleFriendEntry>& Friends)
{
	CachedFriends = Friends;
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->UpdateFriends(CachedFriends);
	}
}

void AAethervalePlayerController::OnNetGuildInviteReceived(const FAethervaleGuildInvite& Invite)
{
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->ShowGuildInvite(Invite);
		ZoneChatWidget->AppendChatMessage(FString::Printf(
			TEXT("[Guild] %s invited you to join <%s>."), *Invite.InviterName, *Invite.GuildName));
	}
}

void AAethervalePlayerController::OnNetGuildSync(const FAethervaleGuildInfo& Guild)
{
	const bool bWasInGuild = CachedGuild.bInGuild;
	CachedGuild = Guild;
	LocalSelfState.GuildName = Guild.bInGuild ? Guild.Name : FString();
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->UpdateGuild(CachedGuild);
		if (bWasInGuild && !CachedGuild.bInGuild)
		{
			ZoneChatWidget->AppendChatMessage(TEXT("[Guild] You are no longer in a guild."));
		}
	}
}

void AAethervalePlayerController::OnNetCraftRecipesSync(const TArray<FAethervaleCraftRecipe>& Recipes)
{
	CachedCraftRecipes = Recipes;
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->UpdateCraftRecipes(CachedCraftRecipes);
	}
}

void AAethervalePlayerController::OnNetCraftResult(const FAethervaleCraftResult& Result)
{
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->ShowCraftResult(Result);
		if (Result.bSuccess)
		{
			ZoneChatWidget->AppendChatMessage(FString::Printf(
				TEXT("[System] Crafted %dx %s."),
				FMath::Max(1, Result.OutputQuantity),
				*SAethervaleCraftingWidget::ResolveItemDisplayName(Result.OutputItemId)));
		}
		else
		{
			ZoneChatWidget->AppendChatMessage(FString::Printf(
				TEXT("[Error] Crafting failed: %s"),
				Result.Error.IsEmpty() ? TEXT("unknown error") : *Result.Error));
		}
	}
}

void AAethervalePlayerController::HandleFriendAdd(const FString& TargetName)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendFriendAdd(TargetName);
		}
	}
}

void AAethervalePlayerController::HandleFriendRemove(const FString& TargetName)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendFriendRemove(TargetName);
		}
	}
}

void AAethervalePlayerController::HandleGuildCreate(const FString& GuildName)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendGuildCreate(GuildName);
		}
	}
}

void AAethervalePlayerController::HandleGuildInvite(const FString& TargetName)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendGuildInvite(TargetName);
		}
	}
}

void AAethervalePlayerController::HandleGuildInviteResponded(int64 GuildId, bool bAccept)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendGuildInviteResponse(GuildId, bAccept);
		}
	}
}

void AAethervalePlayerController::HandleGuildKick(const FString& TargetName)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendGuildKick(TargetName);
		}
	}
}

void AAethervalePlayerController::HandleGuildPromote(const FString& TargetName, const FString& Rank)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendGuildPromote(TargetName, Rank);
		}
	}
}

void AAethervalePlayerController::HandleGuildSetMotd(const FString& Motd)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendGuildSetMotd(Motd);
		}
	}
}

void AAethervalePlayerController::HandleGuildLeave()
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendGuildLeave();
		}
	}
}

void AAethervalePlayerController::HandleGuildDisband()
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendGuildDisband();
		}
	}
}

void AAethervalePlayerController::HandleCraftRequested(int64 StationObjectId, const FString& RecipeId)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendCraftRequest(StationObjectId, RecipeId);
		}
	}
}

// ---------------------------------------------------------------------------
// Side quest 21C (ADR-0021): Ranger Lyra client
// ---------------------------------------------------------------------------

UAethervaleLyraClient* AAethervalePlayerController::GetLyraClient()
{
	if (!LyraClient)
	{
		LyraClient = NewObject<UAethervaleLyraClient>(this);
	}
	return LyraClient;
}

AAethervaleRemoteCharacter* AAethervalePlayerController::FindLyra() const
{
	if (const TWeakObjectPtr<AAethervaleRemoteCharacter>* Found = RemoteEntities.Find(aethervale::lyra::kLyraEntityId))
	{
		return Found->Get();
	}
	for (const auto& Pair : RemoteEntities)
	{
		if (AAethervaleRemoteCharacter* R = Pair.Value.Get())
		{
			if (R->GetDisplayName().Equals(TEXT("Ranger Lyra"), ESearchCase::IgnoreCase))
			{
				return R;
			}
		}
	}
	return nullptr;
}

void AAethervalePlayerController::OnNetNpcVoice(const FString& JsonPayload)
{
	if (!FAethervaleLyraFeature::IsEnabled())
	{
		return;
	}
	GetLyraClient()->OnNpcVoicePayload(JsonPayload);
}

void AAethervalePlayerController::TickLyra(float DeltaSeconds)
{
	if (!LyraClient || !FAethervaleLyraFeature::IsEnabled())
	{
		return;
	}
	float Gain = 1.0f;
	if (UAethervaleAudioSubsystem* Audio = GetAudioSubsystem(this))
	{
		Gain = Audio->GetNpcVoiceEffectiveGain();
	}
	if (CurrentPhase != EAethervaleClientPhase::InWorld)
	{
		LyraClient->ResetPlayback();
		return;
	}
	LyraClient->Tick(DeltaSeconds, GetPawn(), FindLyra(), Gain);
}

bool AAethervalePlayerController::WorldObjectNeedsLineOfSight(const FString& Kind)
{
	// The server checks line of sight for every world object kind.
	return Kind.Equals(TEXT("mailbox"), ESearchCase::IgnoreCase)
		|| Kind.Equals(TEXT("door"), ESearchCase::IgnoreCase)
		|| Kind.Equals(TEXT("seat"), ESearchCase::IgnoreCase)
		|| Kind.Equals(TEXT("harvest_node"), ESearchCase::IgnoreCase)
		|| Kind.Equals(TEXT("crafting_station"), ESearchCase::IgnoreCase);
}

bool AAethervalePlayerController::HasInteractionLineOfSight(double TargetWireX, double TargetWireZ) const
{
	const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (!LocalChar)
	{
		return true;
	}
	const FVector PlayerPos = LocalChar->GetPredictedWirePosition();
	return !FAethervaleCollision::SegmentCrossesWall(const_cast<AAethervalePlayerCharacter*>(LocalChar)->GetCollisionWorld(), PlayerPos.X, PlayerPos.Z, TargetWireX, TargetWireZ);
}

bool AAethervalePlayerController::HasInteractionLineOfSight(double TargetWireX, double TargetWireZ, int64 IgnoreObjectId) const
{
	const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (!LocalChar)
	{
		return true;
	}
	const FVector PlayerPos = LocalChar->GetPredictedWirePosition();
	return !FAethervaleCollision::SegmentCrossesWall(const_cast<AAethervalePlayerCharacter*>(LocalChar)->GetCollisionWorld(), PlayerPos.X, PlayerPos.Z, TargetWireX, TargetWireZ, IgnoreObjectId);
}

bool AAethervalePlayerController::HasWorldObjectLineOfSight(const AAethervaleWorldObjectActor* Obj) const
{
	if (!Obj)
	{
		return false;
	}
	const FAethervaleWorldObjectEntry& Entry = Obj->GetObjectEntry();
	// Standing up from your own seat does not require line of sight on the server.
	if (Entry.Kind == TEXT("seat") && LocalEntityId > 0 && Entry.OccupiedBy == LocalEntityId)
	{
		return true;
	}
	if (!WorldObjectNeedsLineOfSight(Entry.Kind))
	{
		return true;
	}
	return HasInteractionLineOfSight(Entry.WirePosition.X, Entry.WirePosition.Z, Entry.ObjectId);
}

EAethervaleEmoteSitCheck AAethervalePlayerController::CheckEmoteSit(int64* OutSeatId) const
{
	if (OutSeatId)
	{
		*OutSeatId = 0;
	}
	const AAethervalePlayerCharacter* LocalChar = Cast<AAethervalePlayerCharacter>(GetPawn());
	if (!LocalChar)
	{
		return EAethervaleEmoteSitCheck::Ground;
	}
	const UAethervaleCharacterRigComponent* Rig = LocalChar->GetCharacterRig();
	const bool bSeated = Rig ? Rig->IsSeated() : LocalSelfState.Posture == TEXT("seated");
	if (bSeated)
	{
		return EAethervaleEmoteSitCheck::StandUp;
	}
	constexpr double SeatRangeMeters = 2.5;
	const FVector PlayerPos = LocalChar->GetPredictedWirePosition();
	bool bFoundVisible = false;
	bool bFoundBlocked = false;
	double BestDist = TNumericLimits<double>::Max();
	for (const auto& Pair : WorldObjectActors)
	{
		const AAethervaleWorldObjectActor* Obj = Pair.Value.Get();
		if (!Obj)
		{
			continue;
		}
		const FAethervaleWorldObjectEntry& Seat = Obj->GetObjectEntry();
		if (Seat.Kind != TEXT("seat") || Seat.OccupiedBy != 0)
		{
			continue;
		}
		const double Dist = aethervale::interaction::PlanarDistanceXZ(PlayerPos.X, PlayerPos.Z, Seat.WirePosition.X, Seat.WirePosition.Z);
		if (Dist > SeatRangeMeters)
		{
			continue;
		}
		if (!HasInteractionLineOfSight(Seat.WirePosition.X, Seat.WirePosition.Z, Seat.ObjectId))
		{
			bFoundBlocked = true;
			continue;
		}
		if (!bFoundVisible || Dist < BestDist)
		{
			bFoundVisible = true;
			BestDist = Dist;
			if (OutSeatId)
			{
				*OutSeatId = Seat.ObjectId;
			}
		}
	}
	if (bFoundVisible)
	{
		return EAethervaleEmoteSitCheck::Seat;
	}
	return bFoundBlocked ? EAethervaleEmoteSitCheck::Blocked : EAethervaleEmoteSitCheck::Ground;
}

void AAethervalePlayerController::OnNetTradeInvited(const FAethervaleTradeInvitedData& Invite)
{
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->ShowTradeInvite(Invite);
	}
}

void AAethervalePlayerController::OnNetTradeState(const FAethervaleTradeStateData& InState)
{
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->OpenTradeState(InState);
	}
}

void AAethervalePlayerController::OnNetTradeClosed(const FAethervaleTradeClosedData& InClosed)
{
	if (ZoneChatWidget.IsValid())
	{
		FString Summary;
		if (ZoneChatWidget->HandleTradeClosed(InClosed, Summary) && !Summary.IsEmpty())
		{
			ZoneChatWidget->AppendChatMessage(TEXT("[Trade] ") + Summary);
		}
	}
}

void AAethervalePlayerController::OnNetMailPage(const FAethervaleMailPageData& PageData)
{
	if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetMailWindow().IsValid())
	{
		ZoneChatWidget->GetMailWindow()->ApplyMailPage(PageData);
	}
}

void AAethervalePlayerController::OnNetMailDetail(const FAethervaleMailDetailData& Detail)
{
	if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetMailWindow().IsValid())
	{
		ZoneChatWidget->GetMailWindow()->ApplyMailDetail(Detail);
	}
}

void AAethervalePlayerController::OnNetMailNotice(const FAethervaleMailNoticeData& Notice)
{
	if (ZoneChatWidget.IsValid())
	{
		ZoneChatWidget->ApplyMailNotice(Notice);
	}
}

void AAethervalePlayerController::OnNetMailBlockList(const FAethervaleMailBlockListData& BlockList)
{
	if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetMailWindow().IsValid())
	{
		ZoneChatWidget->GetMailWindow()->ApplyBlockList(BlockList);
	}
}

void AAethervalePlayerController::HandleTradeInviteResponded(int64 TradeId, bool bAccept)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendTradeRespond(TradeId, bAccept);
		}
	}
}

void AAethervalePlayerController::HandleTradeSetOffer(int64 TradeId, const TArray<FAethervaleEconomyItemEntry>& Items, int32 Gold)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendTradeSetOffer(TradeId, Items, Gold);
		}
	}
}

void AAethervalePlayerController::HandleTradeConfirm(int64 TradeId, int64 Revision)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			const bool bSent = Net->SendTradeConfirm(TradeId, Revision);
			if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetTradeWindow().IsValid())
			{
				ZoneChatWidget->GetTradeWindow()->BeginConfirm(Net->GetLastEconomyRequestId());
				if (!bSent)
				{
					ZoneChatWidget->GetTradeWindow()->FailConfirmSend();
				}
			}
		}
	}
}

void AAethervalePlayerController::HandleTradeCancel(int64 TradeId)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendTradeCancel(TradeId);
		}
	}
}

void AAethervalePlayerController::HandleMailRequestPage(int32 Page)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendMailList(Page);
		}
	}
}

void AAethervalePlayerController::HandleMailRead(int64 MailId)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendMailRead(MailId);
		}
	}
}

void AAethervalePlayerController::HandleMailClaim(int64 MailId)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			const bool bSent = Net->SendMailClaim(MailId);
			if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetMailWindow().IsValid())
			{
				ZoneChatWidget->GetMailWindow()->BeginMutation(EAethervaleMailPendingAction::Claim, Net->GetLastEconomyRequestId());
				if (!bSent)
				{
					ZoneChatWidget->GetMailWindow()->FailMutationSend();
				}
			}
		}
	}
}

void AAethervalePlayerController::HandleMailReturn(int64 MailId)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			const bool bSent = Net->SendMailReturn(MailId);
			if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetMailWindow().IsValid())
			{
				ZoneChatWidget->GetMailWindow()->BeginMutation(EAethervaleMailPendingAction::Return, Net->GetLastEconomyRequestId());
				if (!bSent)
				{
					ZoneChatWidget->GetMailWindow()->FailMutationSend();
				}
			}
		}
	}
}

void AAethervalePlayerController::HandleMailDelete(int64 MailId)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			const bool bSent = Net->SendMailDelete(MailId);
			if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetMailWindow().IsValid())
			{
				ZoneChatWidget->GetMailWindow()->BeginMutation(EAethervaleMailPendingAction::Delete, Net->GetLastEconomyRequestId());
				if (!bSent)
				{
					ZoneChatWidget->GetMailWindow()->FailMutationSend();
				}
			}
		}
	}
}

void AAethervalePlayerController::HandleMailSend(
	const FString& Recipient,
	const FString& Subject,
	const FString& Body,
	const TArray<FAethervaleEconomyItemEntry>& Items,
	int32 Gold)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			const bool bSent = Net->SendMailSend(Recipient, Subject, Body, Items, Gold);
			if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetMailWindow().IsValid())
			{
				ZoneChatWidget->GetMailWindow()->BeginMutation(EAethervaleMailPendingAction::Send, Net->GetLastEconomyRequestId());
				if (!bSent)
				{
					ZoneChatWidget->GetMailWindow()->FailMutationSend();
				}
			}
		}
	}
}

void AAethervalePlayerController::HandleMailBlock(const FString& CharacterName)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendMailBlock(CharacterName);
		}
	}
}

void AAethervalePlayerController::HandleMailUnblock(const FString& CharacterName)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendMailUnblock(CharacterName);
		}
	}
}

void AAethervalePlayerController::OpenAuctionHouseFor(AAethervaleRemoteCharacter* Npc)
{
	if (!Npc || !ZoneChatWidget.IsValid() || !FAethervaleAuctionWindowState::IsAuctioneer(Npc->GetEntityId()))
	{
		return;
	}
	if (LocalSelfState.Hp <= 0)
	{
		ZoneChatWidget->AppendChatMessage(TEXT("[Auction House] ") + FAethervaleAuctionWindowState::ReasonToMessage(TEXT("caster_dead")));
		return;
	}
	ZoneChatWidget->OpenAuctionHouse(Npc->GetEntityId(), Npc->GetDisplayName());
	BeginNpcInteraction(Npc);
	HandleAuctionSearch(FString(), FString(), false, 0);
}

void AAethervalePlayerController::HandleAuctionSearch(const FString& Text, const FString& Kind, bool bMine, int32 Page)
{
	if (!ZoneChatWidget.IsValid() || !ZoneChatWidget->IsAuctionHouseOpen())
	{
		return;
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			Net->SendAuctionSearch(Text, Kind, bMine, Page);
		}
	}
}

void AAethervalePlayerController::HandleAuctionCreate(const FString& ItemId, int32 Quantity, int32 StartBid, bool bHasBuyout, int32 Buyout, int32 DurationHours)
{
	const TSharedPtr<SAethervaleAuctionWidget> Window = ZoneChatWidget.IsValid() ? ZoneChatWidget->GetAuctionWindow() : nullptr;
	if (!Window.IsValid() || !Window->IsOpen() || Window->GetState().IsInFlight())
	{
		return;
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			const bool bSent = Net->SendAuctionCreate(ItemId, Quantity, StartBid, bHasBuyout, Buyout, DurationHours);
			Window->BeginMutation(EAethervaleAuctionPendingAction::Create, Net->GetLastEconomyRequestId());
			if (!bSent)
			{
				Window->FailMutationSend();
			}
		}
	}
}

void AAethervalePlayerController::HandleAuctionBid(int64 AuctionId, int32 Amount, int64 ExpectedVersion)
{
	const TSharedPtr<SAethervaleAuctionWidget> Window = ZoneChatWidget.IsValid() ? ZoneChatWidget->GetAuctionWindow() : nullptr;
	if (!Window.IsValid() || !Window->IsOpen() || Window->GetState().IsInFlight())
	{
		return;
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			const bool bSent = Net->SendAuctionBid(AuctionId, Amount, ExpectedVersion);
			Window->BeginMutation(EAethervaleAuctionPendingAction::Bid, Net->GetLastEconomyRequestId());
			if (!bSent)
			{
				Window->FailMutationSend();
			}
		}
	}
}

void AAethervalePlayerController::HandleAuctionBuyout(int64 AuctionId, int64 ExpectedVersion)
{
	const TSharedPtr<SAethervaleAuctionWidget> Window = ZoneChatWidget.IsValid() ? ZoneChatWidget->GetAuctionWindow() : nullptr;
	if (!Window.IsValid() || !Window->IsOpen() || Window->GetState().IsInFlight())
	{
		return;
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			const bool bSent = Net->SendAuctionBuyout(AuctionId, ExpectedVersion);
			Window->BeginMutation(EAethervaleAuctionPendingAction::Buyout, Net->GetLastEconomyRequestId());
			if (!bSent)
			{
				Window->FailMutationSend();
			}
		}
	}
}

void AAethervalePlayerController::HandleAuctionCancelListing(int64 AuctionId, int64 ExpectedVersion)
{
	const TSharedPtr<SAethervaleAuctionWidget> Window = ZoneChatWidget.IsValid() ? ZoneChatWidget->GetAuctionWindow() : nullptr;
	if (!Window.IsValid() || !Window->IsOpen() || Window->GetState().IsInFlight())
	{
		return;
	}
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UAethervaleNetSubsystem* Net = GI->GetSubsystem<UAethervaleNetSubsystem>())
		{
			const bool bSent = Net->SendAuctionCancel(AuctionId, ExpectedVersion);
			Window->BeginMutation(EAethervaleAuctionPendingAction::Cancel, Net->GetLastEconomyRequestId());
			if (!bSent)
			{
				Window->FailMutationSend();
			}
		}
	}
}

void AAethervalePlayerController::HandleAuctionClose()
{
	if (ZoneChatWidget.IsValid())
	{
		const TSharedPtr<SAethervaleAuctionWidget> Window = ZoneChatWidget->GetAuctionWindow();
		const int64 AuctioneerId = Window.IsValid() ? Window->GetState().GetAuctioneerEntityId() : 0;
		ZoneChatWidget->CloseAuctionHouse();
		if (AuctioneerId != 0 && InteractingNpcId == AuctioneerId)
		{
			EndNpcInteraction();
		}
	}
}

void AAethervalePlayerController::OnNetAuctionPage(const FAethervaleAuctionPageData& PageData)
{
	if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetAuctionWindow().IsValid())
	{
		ZoneChatWidget->GetAuctionWindow()->ApplyAuctionPage(PageData);
	}
}

void AAethervalePlayerController::OnNetAuctionUpdated(const FAethervaleAuctionUpdatedData& Updated)
{
	if (ZoneChatWidget.IsValid() && ZoneChatWidget->GetAuctionWindow().IsValid())
	{
		ZoneChatWidget->GetAuctionWindow()->ApplyAuctionUpdated(Updated);
	}
}
