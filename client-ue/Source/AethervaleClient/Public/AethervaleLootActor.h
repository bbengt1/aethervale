#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AethervaleClientTypes.h"
#include "AethervaleLootActor.generated.h"

class USceneComponent;
class UAethervaleScreenLabelComponent;

/**
 * World loot bag actor spawned from canonical v0.5 LootSpawn messages.
 */
UCLASS()
class AETHERVALECLIENT_API AAethervaleLootActor : public AActor
{
	GENERATED_BODY()

public:
	AAethervaleLootActor();

	virtual void Tick(float DeltaSeconds) override;

	void InitLootDrop(const FAethervaleLootDropData& InDropData);

	const FAethervaleLootDropData& GetDropData() const { return DropData; }
	int64 GetLootId() const { return DropData.LootId; }
	FVector GetWirePosition() const { return DropData.WirePosition; }

protected:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale")
	TObjectPtr<USceneComponent> Root;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale")
	TObjectPtr<UAethervaleScreenLabelComponent> LabelText;

public:
	UAethervaleScreenLabelComponent* GetLabelWidget() const { return LabelText; }

protected:

private:
	FAethervaleLootDropData DropData;
};
