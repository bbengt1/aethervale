#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AethervaleClientTypes.h"
#include "AethervaleWorldObjectActor.generated.h"

class USceneComponent;
class UStaticMesh;
class UStaticMeshComponent;
class UAethervaleScreenLabelComponent;
class UMaterialInterface;

/**
 * Interactive world object actor driven by Protocol v0.8 WorldObjectSync / WorldObjectUpdate
 * (ADR-0018: seats, doors/gates, and harvest nodes).
 */
UCLASS()
class AETHERVALECLIENT_API AAethervaleWorldObjectActor : public AActor
{
	GENERATED_BODY()

public:
	AAethervaleWorldObjectActor();

	virtual void Tick(float DeltaSeconds) override;

	void InitWorldObject(const FAethervaleWorldObjectEntry& InEntry);
	void ApplyUpdate(const FAethervaleWorldObjectEntry& InEntry);

	const FAethervaleWorldObjectEntry& GetObjectEntry() const { return Entry; }
	int64 GetObjectId() const { return Entry.ObjectId; }
	FVector GetWirePosition() const { return Entry.WirePosition; }

	/** Server-matching interaction radius in meters (2.5 seat/harvest, 3.0 door). */
	double GetInteractRangeMeters() const;

	/** True if this object can currently be interacted with by LocalEntityId. */
	bool IsInteractable(int64 LocalEntityId) const;

	/** Short HUD prompt text such as "[F] Sit on Sanctuary Bench" or "[F] Gather Silverleaf Herb". */
	FString GetInteractPromptText(int64 LocalEntityId) const;

	/** Targeted objects show "> Name <" on their label, like targeted NPCs. */
	void SetTargeted(bool bInTargeted);
	bool IsTargeted() const { return bTargeted; }

	/** Door swing progress in [0.0 = closed, 1.0 = fully open]. */
	float GetDoorOpenAlpha() const { return FMath::Clamp(CurrentDoorAngleDeg / 90.0f, 0.0f, 1.0f); }

	/** True while harvest node visual is visible (state == "ready"). */
	bool IsHarvestNodeVisible() const;

protected:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale")
	TObjectPtr<USceneComponent> Root;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale")
	TObjectPtr<USceneComponent> VisualRoot;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale")
	TObjectPtr<USceneComponent> DoorPivot;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale")
	TObjectPtr<UAethervaleScreenLabelComponent> LabelText;

public:
	UAethervaleScreenLabelComponent* GetLabelWidget() const { return LabelText; }

protected:

private:
	void BuildVisualsForEntry();
	void RefreshStateVisuals();
	void SetWorldObjectLabelText(const FString& Text);
	void SetWorldObjectLabelColor(const FColor& Color);
	void ApplyWorldObjectLabel();
	FString LabelString;
	FColor LabelColor = FColor(232, 240, 255);
	bool bTargeted = false;
	UStaticMeshComponent* AddPart(
		USceneComponent* ParentComp,
		const FName& PartName,
		UStaticMesh* Mesh,
		const FVector& RelLocation,
		const FRotator& RelRotation,
		const FVector& RelScale,
		const FLinearColor& Tint,
		bool bEnableCollision = false
	);

	FAethervaleWorldObjectEntry Entry;
	bool bBuiltVisuals = false;
	float CurrentDoorAngleDeg = 0.0f;
	float TargetDoorAngleDeg = 0.0f;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> DoorLeafParts;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInterface> BaseMaterial;
};
