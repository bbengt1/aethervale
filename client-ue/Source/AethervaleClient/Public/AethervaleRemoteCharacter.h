#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "AethervaleClientTypes.h"
#include "RemoteInterpolator.h"
#include "AethervaleRemoteCharacter.generated.h"

class UStaticMeshComponent;
class UTextRenderComponent;
class UMaterialInstanceDynamic;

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
	void UpdateVitals(int32 NewHp, int32 NewMaxHp, const FString& NewState, const TArray<FAethervaleStatusEffect>& NewEffects);
	void SetTargeted(bool bInTargeted);

	int64 GetEntityId() const { return EntityId; }
	const FString& GetDisplayName() const { return DisplayName; }
	const FString& GetEntityKind() const { return EntityKind; }
	FVector GetLatestWirePosition() const { return LatestWirePosition; }
	int32 GetHp() const { return Hp; }
	int32 GetMaxHp() const { return MaxHp; }
	int32 GetLevel() const { return Level; }
	const FString& GetEntityState() const { return EntityState; }
	const TArray<FAethervaleStatusEffect>& GetEffects() const { return ActiveEffects; }
	bool IsAlive() const { return EntityState != TEXT("dead") && Hp > 0; }
	bool IsHostileNpc() const { return EntityKind == TEXT("npc") || EntityKind == TEXT("mob"); }

protected:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale")
	TObjectPtr<UTextRenderComponent> NameplateText;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Visual")
	TObjectPtr<UStaticMeshComponent> BodyMesh;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Visual")
	TObjectPtr<UStaticMeshComponent> HeadMesh;

private:
	void RefreshNameplate();
	void EnsurePlaceholderVisuals();
	void RefreshBodyColor();

	int64 EntityId = 0;
	FString DisplayName;
	FString EntityKind = TEXT("player");
	FString ClassId;
	int32 PrimaryColor = 0;
	int32 Hp = 100;
	int32 MaxHp = 100;
	int32 Level = 1;
	FString EntityState = TEXT("alive");
	bool bIsTargeted = false;
	FVector LatestWirePosition = FVector::ZeroVector;
	TArray<FAethervaleStatusEffect> ActiveEffects;
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> BodyMaterial;

	aethervale::FRemoteInterpolator Interpolator;
};
