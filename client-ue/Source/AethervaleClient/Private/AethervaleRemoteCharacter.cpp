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
	ClassId = InitialState.ClassId;
	PrimaryColor = InitialState.PrimaryColor;

	if (NameplateText)
	{
		NameplateText->SetText(FText::FromString(DisplayName));
		NameplateText->SetTextRenderColor(AethervalePalettes::GetPaletteColor(PrimaryColor).ToFColor(true));
	}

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
	Interpolator.PushSnapshot(NowSeconds, {WirePos.X, WirePos.Y, WirePos.Z}, WireYawRad);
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
