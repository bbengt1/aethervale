#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "AethervaleClientTypes.h"
#include "HeightmapSampler.h"
#include "AethervalePlayerController.generated.h"

class AAethervaleRemoteCharacter;
class SAethervaleCharSelectWidget;
class SAethervaleLoginWidget;
class SAethervaleZoneChatWidget;
class SWidget;
class UAethervaleNetSubsystem;

/**
 * Drives the Aethervale client flow (Login -> CharacterSelect -> InWorld),
 * polls UAethervaleNetSubsystem, spawns/updates remote players, and hosts Slate UI.
 */
UCLASS()
class AETHERVALECLIENT_API AAethervalePlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AAethervalePlayerController();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void PlayerTick(float DeltaTime) override;

private:
	void BindNetEvents(UAethervaleNetSubsystem* Net);
	void ShowPhaseWidget(EAethervaleClientPhase NewPhase);
	void ClearActiveWidget();
	void ClearRemoteEntities();
	void TryLoadHeightmap();

	// --- UI actions ---
	void HandleLoginSubmit(const FString& Host, int32 Port, const FString& Email, const FString& Password, bool bRegister);
	void HandleCreateCharacter(const FString& Name, const FString& ClassId, int32 PrimaryColor, int32 AccentColor);
	void HandleEnterWorldRequest(int64 CharacterId);
	void HandleDeleteCharacter(int64 CharacterId);
	void HandleLogout();
	void HandleReturnToCharSelect();
	void HandleChatSubmit(const FString& Text);

	// --- Net callbacks ---
	void OnNetWelcome(int32 ProtocolVersion, const FString& ServerVersion);
	void OnNetAuthOk(int64 AccountId, const FString& Email);
	void OnNetAuthError(const FString& Message);
	void OnNetDisconnected(const FString& Reason);
	void OnNetCharacterList(const TArray<FAethervaleCharacterSummary>& Characters);
	void OnNetEnterWorldOk(int64 EntityId, const FAethervaleEntityState& SelfState);
	void OnNetWorldSnapshot(const FAethervaleWorldSnapshotData& Snapshot);
	void OnNetEntitySpawn(const FAethervaleEntityState& EntityState);
	void OnNetEntityDespawn(int64 EntityId);
	void OnNetChatMessage(const FAethervaleChatEntry& Entry);
	void OnNetServerError(const FString& Message);

	void UpsertRemoteEntity(const FAethervaleEntityState& State, double NowSeconds);

	EAethervaleClientPhase CurrentPhase = EAethervaleClientPhase::Login;
	int64 LocalEntityId = 0;

	FString PendingAuthEmail;
	FString PendingAuthPassword;
	bool bPendingRegister = false;

	aethervale::FHeightmapSampler HeightmapSampler;

	TMap<int64, TWeakObjectPtr<AAethervaleRemoteCharacter>> RemoteEntities;

	TSharedPtr<SWidget> ActiveViewportWidget;
	TSharedPtr<SAethervaleLoginWidget> LoginWidget;
	TSharedPtr<SAethervaleCharSelectWidget> CharSelectWidget;
	TSharedPtr<SAethervaleZoneChatWidget> ZoneChatWidget;
};
