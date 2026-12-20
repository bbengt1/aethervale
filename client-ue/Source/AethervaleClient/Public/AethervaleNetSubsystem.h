#pragma once

#include <cstdint>
#include <vector>

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "AethervaleClientTypes.h"
#include "AethervaleNetSubsystem.generated.h"

class FSocket;

DECLARE_MULTICAST_DELEGATE(FAethervaleSimpleNetEvent);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleStringNetEvent, const FString&);
DECLARE_MULTICAST_DELEGATE_TwoParams(FAethervaleWelcomeEvent, int32 /*ProtocolVersion*/, const FString& /*ServerVersion*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FAethervaleAuthOkEvent, int64 /*AccountId*/, const FString& /*Email*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleCharListEvent, const TArray<FAethervaleCharacterSummary>&);
DECLARE_MULTICAST_DELEGATE_TwoParams(FAethervaleEnterWorldEvent, int64 /*EntityId*/, const FAethervaleEntityState& /*SelfState*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleSnapshotEvent, const FAethervaleWorldSnapshotData&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleEntitySpawnEvent, const FAethervaleEntityState&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleEntityDespawnEvent, int64 /*EntityId*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervaleChatEvent, const FAethervaleChatEntry&);
DECLARE_MULTICAST_DELEGATE_OneParam(FAethervalePongEvent, double /*RttMs*/);

/**
 * Non-blocking TCP framed transport wired to AethervaleCore::FProtocolV5.
 * Connects to the authoritative Rust server (default 127.0.0.1:7777).
 */
UCLASS()
class AETHERVALECLIENT_API UAethervaleNetSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	bool ConnectToServer(const FString& Host, int32 Port);
	void Disconnect();
	bool IsConnected() const;

	void PollNetwork(float DeltaSeconds);

	// --- Canonical C -> S v0.5 senders ---
	bool SendHello();
	bool SendAuthRegister(const FString& Email, const FString& Password);
	bool SendAuthLogin(const FString& Email, const FString& Password);
	bool SendAuthLogout();
	bool SendCharacterList();
	bool SendCharacterCreate(const FString& Name, const FString& ClassId, int32 PrimaryColor, int32 AccentColor);
	bool SendCharacterDelete(int64 CharacterId);
	bool SendCharacterEnterWorld(int64 CharacterId);
	bool SendReturnToCharacterSelect();
	bool SendMoveInput(uint32 Seq, int32 Forward, int32 Strafe, int32 Turn, double YawRad, bool bRun);
	bool SendChatSend(const FString& Text, const FString& Channel = TEXT("zone"));
	bool SendPing();

	/** Public so UE Automation tests can drive S->C JSON decoding without a live socket. */
	bool ProcessServerPayload(const FString& JsonPayload);

	// --- Delegates ---
	FAethervaleSimpleNetEvent OnConnected;
	FAethervaleStringNetEvent OnDisconnected;
	FAethervaleWelcomeEvent OnWelcome;
	FAethervaleAuthOkEvent OnAuthOk;
	FAethervaleStringNetEvent OnAuthError;
	FAethervaleCharListEvent OnCharacterList;
	FAethervaleEnterWorldEvent OnEnterWorldOk;
	FAethervaleSnapshotEvent OnWorldSnapshot;
	FAethervaleEntitySpawnEvent OnEntitySpawn;
	FAethervaleEntityDespawnEvent OnEntityDespawn;
	FAethervaleChatEvent OnChatMessage;
	FAethervalePongEvent OnPong;
	FAethervaleStringNetEvent OnServerError;

	double GetLastRttMs() const { return LastRttMs; }

private:
	bool SendJsonPayload(const std::string& JsonPayload);
	static FAethervaleEntityState ParseEntityJson(const TSharedPtr<class FJsonObject>& Obj);
	static TArray<FAethervaleCharacterSummary> ParseCharacterListJson(const TSharedPtr<class FJsonObject>& Obj);

	FSocket* Socket = nullptr;
	bool bConnected = false;
	std::vector<uint8_t> RecvBuffer;

	float PingAccumulatorSec = 0.0f;
	uint64 PingNonce = 0;
	double LastRttMs = 0.0;
};
