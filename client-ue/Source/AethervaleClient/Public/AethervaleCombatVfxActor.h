#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AethervaleCombatVfxActor.generated.h"

class UPointLightComponent;
class UStaticMeshComponent;
class UAethervaleScreenLabelComponent;

UENUM()
enum class EAethervaleVfxStyle : uint8
{
	Projectile,
	AoERing,
	HealAura,
	MeleeImpact
};

/// Lightweight, self-destroying 3D spell & combat VFX actor driven by authoritative S->C CombatEvent messages.
UCLASS()
class AETHERVALECLIENT_API AAethervaleCombatVfxActor : public AActor
{
	GENERATED_BODY()

public:
	AAethervaleCombatVfxActor();

	virtual void Tick(float DeltaSeconds) override;

	/// Deterministically maps an ability id and combat event kind to a 3D VFX style and primary color.
	static EAethervaleVfxStyle ResolveVfxStyle(
		const FString& AbilityId,
		const FString& EventKind,
		FLinearColor& OutColor);

	void InitializeEffect(
		const FString& AbilityId,
		const FString& EventKind,
		const FVector& InStartLocation,
		const FVector& InTargetLocation);

	EAethervaleVfxStyle GetVfxStyle() const { return VfxStyle; }
	bool IsFinished() const { return bInitialized && ElapsedSeconds >= LifetimeSeconds; }

private:
	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USceneComponent> VfxRoot;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> PrimaryMesh;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> SecondaryMesh;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UPointLightComponent> VfxLight;

	EAethervaleVfxStyle VfxStyle = EAethervaleVfxStyle::MeleeImpact;
	FLinearColor VfxColor = FLinearColor(1.0f, 0.8f, 0.25f, 1.0f);
	FVector StartLocation = FVector::ZeroVector;
	FVector TargetLocation = FVector::ZeroVector;
	float ElapsedSeconds = 0.0f;
	float LifetimeSeconds = 0.55f;
	bool bInitialized = false;
	bool bLocalTarget = false;
};

/// Billboarded, upright, rising/fading Floating Combat Text actor anchored above combat targets.
UCLASS()
class AETHERVALECLIENT_API AAethervaleFloatingCombatTextActor : public AActor
{
	GENERATED_BODY()

public:
	AAethervaleFloatingCombatTextActor();

	virtual void Tick(float DeltaSeconds) override;

	/// Formats damage/heal/DoT/HoT values into readable strings and distinct color palettes.
	static void FormatCombatText(
		const FString& EventKind,
		int32 Amount,
		bool bTargetIsLocalPlayer,
		FString& OutDisplayText,
		FColor& OutTextColor);

	void InitializeCombatText(
		const FString& EventKind,
		int32 Amount,
		bool bTargetIsLocalPlayer,
		const FVector& AnchorWorldLocation);

	const FString& GetDisplayText() const { return DisplayText; }
	FColor GetTextColor() const { return TextColor; }
	bool IsFinished() const { return bInitialized && ElapsedSeconds >= LifetimeSeconds; }
	UAethervaleScreenLabelComponent* GetTextWidget() const { return TextComp; }

private:
	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USceneComponent> TextRoot;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UAethervaleScreenLabelComponent> TextComp;

	FString DisplayText;
	FColor TextColor = FColor::Yellow;
	FVector BaseWorldLocation = FVector::ZeroVector;
	float ElapsedSeconds = 0.0f;
	float LifetimeSeconds = 1.15f;
	bool bInitialized = false;
	bool bLocalTarget = false;
};
