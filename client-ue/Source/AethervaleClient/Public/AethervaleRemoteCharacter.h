#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "AethervaleClientTypes.h"
#include "RemoteInterpolator.h"
#include "AethervaleRemoteCharacter.generated.h"

class UTextRenderComponent;

/**
 * Remote player or NPC actor smoothly interpolated from authoritative server snapshots.
 */
UCLASS()
class AETHERVALECLIENT_API AAethervaleRemoteCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	AAethervaleRemoteCharacter();

	virtual void Tick(float DeltaSeconds) override;

	void InitEntity(const FAethervaleEntityState& InitialState);
	void PushServerSnapshot(double NowSeconds, const FVector& WirePos, double WireYawRad);

	int64 GetEntityId() const { return EntityId; }
	const FString& GetDisplayName() const { return DisplayName; }

protected:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale")
	TObjectPtr<UTextRenderComponent> NameplateText;

private:
	int64 EntityId = 0;
	FString DisplayName;
	FString ClassId;
	int32 PrimaryColor = 0;
	aethervale::FRemoteInterpolator Interpolator;
};
