#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "AethervaleClientTypes.h"
#include "RemoteInterpolator.h"
#include "AethervaleRemoteCharacter.generated.h"

class UAethervaleCharacterRigComponent;
class UAethervaleScreenLabelComponent;

/**
 * Remote player or NPC actor smoothly interpolated from authoritative server snapshots,
 * rendered via UAethervaleCharacterRigComponent (ADR-0010 Phase 9A).
 */
UCLASS()
class AETHERVALECLIENT_API AAethervaleRemoteCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	AAethervaleRemoteCharacter();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	void InitEntity(const FAethervaleEntityState& InitialState);
	void PushServerSnapshot(double NowSeconds, const FVector& WirePos, double WireYawRad);
	void UpdateVitals(int32 NewHp, int32 NewMaxHp, const FString& NewState, const TArray<FAethervaleStatusEffect>& NewEffects);
	void UpdateSeatedState(bool bSeated);
	void UpdateGuildName(const FString& InGuildName);
	void SetTargeted(bool bInTargeted);
	void TriggerCombatAnimation(bool bIsSpellCast);
	void TriggerHitReact();
	void UpdateQuestMarker(const TArray<FAethervaleQuestEntry>& Quests);
	/** Apply another player's equipment (Spawn.equipment or EquipmentUpdate). */
	void ApplyEquipment(const FAethervaleEquipmentLoadout& Loadout);
	UAethervaleCharacterRigComponent* GetCharacterRig() const { return CharacterRig; }

	/** Lowers the animation rate beyond 40 m (ADR-0020). IntervalSec 0 disables it. */
	void UpdateAnimationLod(double DistanceCm, float IntervalSec);
	bool IsFarAnimationLod() const { return bFarAnimationLod; }

	/** Resolves overhead quest marker symbol and color (priority: gold ? > gold ! > silver ?). */
	static bool ResolveQuestMarker(const TArray<FAethervaleQuestEntry>& Quests, FString& OutSymbol, FColor& OutColor);

	/** Computes nameplate visibility and distance-clamped world size relative to the camera. */
	static void ComputeNameplateDisplay(const FVector& CamLoc, const FVector& CamForward, const FVector& NameplateLoc, bool& bOutVisible, float& OutWorldSize);

	/** Resolves high-contrast foreground nameplate color for dusk/night and daylight legibility. */
	static FColor ResolveNameplateColor(bool bInTargeted, bool bInAlive, bool bInFriendlyNpc, bool bInHostileNpc, int32 InPrimaryColor);
	/** Formats the multi-line overhead nameplate (with optional <Guild Name> line, ADR-0019). */
	static FString FormatNameplateLabel(const FString& InDisplayName, const FString& InGuildName, int32 InLevel, int32 InHp, int32 InMaxHp, bool bInTargeted, bool bInAlive);

	UAethervaleScreenLabelComponent* GetNameplateWidget() const { return NameplateWidget; }
	UAethervaleScreenLabelComponent* GetQuestMarkerWidget() const { return QuestMarkerWidget; }
	bool HasActiveQuestMarker() const { return bQuestMarkerActive; }

	/**
	 * Fixed screen-space pixel font sizes (scaled by the Interface UI scale) for the overhead nameplate.
	 * Shrinks slightly with distance but never below the legible minimum.
	 */
	static void ComputeScreenNameplateFont(float DistCm, float UiScale, int32& OutNamePx, int32& OutDetailPx, float& OutOpacity);

	/** Splits FormatNameplateLabel output into name, optional <Guild Name> and detail lines. */
	static void SplitNameplateLabel(const FString& Label, FString& OutNameLine, FString& OutGuildLine, FString& OutDetailLine);

	int64 GetEntityId() const { return EntityId; }
	const FString& GetDisplayName() const { return DisplayName; }
	const FString& GetGuildName() const { return GuildName; }
	const FString& GetEntityKind() const { return EntityKind; }
	const FString& GetArchetype() const { return Archetype; }
	FVector GetLatestWirePosition() const { return LatestWirePosition; }
	int32 GetHp() const { return Hp; }
	int32 GetMaxHp() const { return MaxHp; }
	int32 GetLevel() const { return Level; }
	const FString& GetEntityState() const { return EntityState; }
	const TArray<FAethervaleStatusEffect>& GetEffects() const { return ActiveEffects; }
	bool IsAlive() const { return EntityState != TEXT("dead") && Hp > 0; }
	bool IsFriendlyNpc() const { return Archetype == TEXT("quest_giver") || Archetype == TEXT("vendor") || Archetype == TEXT("guard"); }
	bool IsGuard() const { return Archetype == TEXT("guard"); }
	bool IsQuestGiver() const { return Archetype == TEXT("quest_giver"); }
	bool IsVendor() const { return Archetype == TEXT("vendor"); }
	bool IsHostileNpc() const { return (EntityKind == TEXT("npc") || EntityKind == TEXT("mob")) && !IsFriendlyNpc(); }

protected:
	/** Screen-space Slate nameplate drawn after TSR/TAA, so it stays crisp while moving. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale")
	TObjectPtr<UAethervaleScreenLabelComponent> NameplateWidget;

	/** Screen-space quest marker (! / ?) above the nameplate. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Aethervale")
	TObjectPtr<UAethervaleScreenLabelComponent> QuestMarkerWidget;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Visual")
	TObjectPtr<UAethervaleCharacterRigComponent> CharacterRig;

private:
	void RefreshNameplate();

	/** Last quest state asked for a visible marker; Tick hides it together with the nameplate. */
	bool bQuestMarkerActive = false;

	int64 EntityId = 0;
	FString DisplayName;
	FString GuildName;
	FString EntityKind = TEXT("player");
	FString Archetype;
	FString ClassId;
	int32 PrimaryColor = 0;
	int32 AccentColor = 3;
	int32 Hp = 100;
	int32 MaxHp = 100;
	int32 Level = 1;
	FString EntityState = TEXT("alive");
	bool bIsTargeted = false;
	FVector LatestWirePosition = FVector::ZeroVector;
	TArray<FAethervaleStatusEffect> ActiveEffects;

	FVector LastWorldPos = FVector::ZeroVector;
	bool bHasLastWorldPos = false;
	bool bFarAnimationLod = false;
	float SmoothedHorizontalSpeedCm = 0.0f;

	/** Throttled nameplate line-of-sight result (#240). */
	double LastNameplateOcclusionCheckSeconds = -1.0;
	bool bNameplateOccluded = false;
	bool bLoggedInsideKitMesh = false;
	void CheckInsideKingsmarketKitMesh();

	aethervale::FRemoteInterpolator Interpolator;
};
