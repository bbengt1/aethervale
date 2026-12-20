#include "AethervaleRemoteCharacter.h"

#include "Components/CapsuleComponent.h"
#include "Components/TextRenderComponent.h"
#include "GameFramework/CharacterMovementComponent.h"

#include "AethervaleCoords.h"

AAethervaleRemoteCharacter::AAethervaleRemoteCharacter()
{
	PrimaryActorTick.bCanEverTick = true;

	if (UCharacterMovementComponent* MoveComp = GetCharacterMovement())
	{
		MoveComp->GravityScale = 0.0f;
		MoveComp->SetMovementMode(MOVE_None);
	}

	NameplateText = CreateDefaultSubobject<UTextRenderComponent>(TEXT("NameplateText"));
	NameplateText->SetupAttachment(RootComponent);
	NameplateText->SetRelativeLocation(FVector(0.0f, 0.0f, 125.0f));
	NameplateText->SetHorizontalAlignment(EHTA_Center);
	NameplateText->SetWorldSize(24.0f);
}

void AAethervaleRemoteCharacter::InitEntity(const FAethervaleEntityState& InitialState)
{
	EntityId = InitialState.EntityId;
	DisplayName = InitialState.Name.IsEmpty()
		? FString::Printf(TEXT("Entity_%lld"), EntityId)
		: InitialState.Name;
	EntityKind = InitialState.EntityKind.IsEmpty() ? TEXT("player") : InitialState.EntityKind;
	ClassId = InitialState.ClassId;
	PrimaryColor = InitialState.PrimaryColor;
	Hp = InitialState.Hp;
	MaxHp = FMath::Max(1, InitialState.MaxHp);
	Level = FMath::Max(1, InitialState.Level);
	EntityState = InitialState.State.IsEmpty() ? TEXT("alive") : InitialState.State;
	LatestWirePosition = InitialState.WirePosition;
	ActiveEffects = InitialState.Effects;

	RefreshNameplate();

	Interpolator.Clear();
	PushServerSnapshot(FPlatformTime::Seconds(), InitialState.WirePosition, InitialState.WireYawRad);

	const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos(
		{InitialState.WirePosition.X, InitialState.WirePosition.Y, InitialState.WirePosition.Z}
	);
	const float CapsuleHalfH = GetCapsuleComponent() ? GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 88.0f;
	const float UeYawDeg = static_cast<float>(aethervale::FAethervaleCoords::WireYawToUnrealDeg(InitialState.WireYawRad));
	SetActorLocationAndRotation(FVector(UePos.x, UePos.y, UePos.z + CapsuleHalfH), FRotator(0.0f, UeYawDeg, 0.0f));
}

void AAethervaleRemoteCharacter::PushServerSnapshot(double NowSeconds, const FVector& WirePos, double WireYawRad)
{
	LatestWirePosition = WirePos;
	Interpolator.PushSnapshot(NowSeconds, {WirePos.X, WirePos.Y, WirePos.Z}, WireYawRad);
}

void AAethervaleRemoteCharacter::UpdateVitals(int32 NewHp, int32 NewMaxHp, const FString& NewState, const TArray<FAethervaleStatusEffect>& NewEffects)
{
	Hp = FMath::Max(0, NewHp);
	if (NewMaxHp > 0)
	{
		MaxHp = NewMaxHp;
	}
	if (!NewState.IsEmpty())
	{
		EntityState = NewState;
	}
	ActiveEffects = NewEffects;
	RefreshNameplate();
}

void AAethervaleRemoteCharacter::RefreshNameplate()
{
	if (!NameplateText)
	{
		return;
	}

	const FString Label = IsAlive()
		? FString::Printf(TEXT("%s [L%d] %d/%d"), *DisplayName, Level, Hp, MaxHp)
		: FString::Printf(TEXT("%s [DEAD]"), *DisplayName);
	NameplateText->SetText(FText::FromString(Label));

	if (!IsAlive())
	{
		NameplateText->SetTextRenderColor(FColor(145, 145, 155));
	}
	else if (IsHostileNpc())
	{
		NameplateText->SetTextRenderColor(FColor(235, 95, 85));
	}
	else
	{
		NameplateText->SetTextRenderColor(AethervalePalettes::GetPaletteColor(PrimaryColor).ToFColor(true));
	}
}

void AAethervaleRemoteCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	const auto Sample = Interpolator.Sample(FPlatformTime::Seconds());
	if (!Sample.has_value())
	{
		return;
	}

	const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos(Sample->position);
	const float CapsuleHalfH = GetCapsuleComponent() ? GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 88.0f;
	const float UeYawDeg = static_cast<float>(aethervale::FAethervaleCoords::WireYawToUnrealDeg(Sample->yaw_rad));
	SetActorLocationAndRotation(FVector(UePos.x, UePos.y, UePos.z + CapsuleHalfH), FRotator(0.0f, UeYawDeg, 0.0f));
}
