#include "AethervaleRemoteCharacter.h"

#include "AethervaleCharacterRigComponent.h"
#include "AethervaleCoords.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/CapsuleComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"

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
	NameplateText->SetRelativeLocation(FVector(0.0f, 0.0f, 130.0f));
	NameplateText->SetHorizontalAlignment(EHTA_Center);
	NameplateText->SetWorldSize(24.0f);

	QuestMarkerText = CreateDefaultSubobject<UTextRenderComponent>(TEXT("QuestMarkerText"));
	QuestMarkerText->SetupAttachment(RootComponent);
	QuestMarkerText->SetRelativeLocation(FVector(0.0f, 0.0f, 162.0f));
	QuestMarkerText->SetHorizontalAlignment(EHTA_Center);
	QuestMarkerText->SetWorldSize(52.0f);
	QuestMarkerText->SetVisibility(false);

	CharacterRig = CreateDefaultSubobject<UAethervaleCharacterRigComponent>(TEXT("CharacterRig"));
	CharacterRig->SetupAttachment(RootComponent);
}

void AAethervaleRemoteCharacter::InitEntity(const FAethervaleEntityState& InitialState)
{
	EntityId = InitialState.EntityId;
	DisplayName = InitialState.Name.IsEmpty()
		? FString::Printf(TEXT("Entity_%lld"), EntityId)
		: InitialState.Name;
	EntityKind = InitialState.EntityKind.IsEmpty() ? TEXT("player") : InitialState.EntityKind;
	Archetype = InitialState.Archetype;
	ClassId = InitialState.ClassId;
	PrimaryColor = InitialState.PrimaryColor;
	AccentColor = InitialState.AccentColor;
	Hp = InitialState.Hp;
	MaxHp = FMath::Max(1, InitialState.MaxHp);
	Level = FMath::Max(1, InitialState.Level);
	EntityState = InitialState.State.IsEmpty() ? TEXT("alive") : InitialState.State;
	LatestWirePosition = InitialState.WirePosition;
	ActiveEffects = InitialState.Effects;

	const float CapsuleHalfH = GetCapsuleComponent() ? GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 88.0f;
	const EAethervaleVisualArchetype VisualArch = UAethervaleCharacterRigComponent::ResolveVisualArchetype(
		EntityKind,
		Archetype,
		ClassId,
		DisplayName
	);

	if (CharacterRig)
	{
		CharacterRig->ConfigureVisual(VisualArch, PrimaryColor, AccentColor, CapsuleHalfH);
		CharacterRig->SetBehaviorSeed(EntityId);
		CharacterRig->SetDead(!IsAlive());
		// v0.6.1: player Spawn may carry equipment; missing data keeps class-default gear.
		if (InitialState.bHasEquipment && EntityKind == TEXT("player"))
		{
			CharacterRig->ApplyEquipment(InitialState.Equipment);
		}
		else
		{
			CharacterRig->ApplyClassDefaultEquipment();
		}
	}
	if (NameplateText)
	{
		NameplateText->SetRelativeLocation(FVector(
			0.0f,
			0.0f,
			UAethervaleCharacterRigComponent::GetRecommendedNameplateOffsetZ(VisualArch)
		));
	}

	RefreshNameplate();

	Interpolator.Clear();
	PushServerSnapshot(FPlatformTime::Seconds(), InitialState.WirePosition, InitialState.WireYawRad);

	const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos(
		{InitialState.WirePosition.X, InitialState.WirePosition.Y, InitialState.WirePosition.Z}
	);
	const float UeYawDeg = static_cast<float>(aethervale::FAethervaleCoords::WireYawToUnrealDeg(InitialState.WireYawRad));
	const FVector SpawnLoc(UePos.x, UePos.y, UePos.z + CapsuleHalfH);
	SetActorLocationAndRotation(SpawnLoc, FRotator(0.0f, UeYawDeg, 0.0f));
	LastWorldPos = SpawnLoc;
	bHasLastWorldPos = true;
	SmoothedHorizontalSpeedCm = 0.0f;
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
	if (CharacterRig)
	{
		CharacterRig->SetDead(!IsAlive());
	}
	RefreshNameplate();
}

void AAethervaleRemoteCharacter::SetTargeted(bool bInTargeted)
{
	if (bIsTargeted == bInTargeted)
	{
		return;
	}
	bIsTargeted = bInTargeted;
	RefreshNameplate();
}

void AAethervaleRemoteCharacter::TriggerCombatAnimation(bool bIsSpellCast)
{
	if (CharacterRig)
	{
		CharacterRig->TriggerCombatAction(bIsSpellCast);
	}
}

void AAethervaleRemoteCharacter::TriggerHitReact()
{
	if (CharacterRig)
	{
		CharacterRig->TriggerHitReact();
	}
}

void AAethervaleRemoteCharacter::RefreshNameplate()
{
	if (!NameplateText)
	{
		return;
	}

	FString Label = IsAlive()
		? FString::Printf(TEXT("%s [L%d] %d/%d"), *DisplayName, Level, Hp, MaxHp)
		: FString::Printf(TEXT("%s [DEAD]"), *DisplayName);
	if (bIsTargeted)
	{
		Label = FString::Printf(TEXT("> %s <"), *Label);
	}
	NameplateText->SetText(FText::FromString(Label));

	if (bIsTargeted)
	{
		NameplateText->SetTextRenderColor(FColor(255, 224, 64));
	}
	else if (!IsAlive())
	{
		NameplateText->SetTextRenderColor(FColor(145, 145, 155));
	}
	else if (IsFriendlyNpc())
	{
		NameplateText->SetTextRenderColor(FColor(75, 225, 115));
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

	if (const auto Sample = Interpolator.Sample(FPlatformTime::Seconds()); Sample.has_value())
	{
		const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos(Sample->position);
		const float CapsuleHalfH = GetCapsuleComponent() ? GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 88.0f;
		const float UeYawDeg = static_cast<float>(aethervale::FAethervaleCoords::WireYawToUnrealDeg(Sample->yaw_rad));
		SetActorLocationAndRotation(FVector(UePos.x, UePos.y, UePos.z + CapsuleHalfH), FRotator(0.0f, UeYawDeg, 0.0f));
	}

	if (CharacterRig && DeltaSeconds > KINDA_SMALL_NUMBER)
	{
		const FVector CurrentPos = GetActorLocation();
		float InstantSpeed = 0.0f;
		if (bHasLastWorldPos)
		{
			InstantSpeed = FVector::Dist2D(CurrentPos, LastWorldPos) / DeltaSeconds;
		}
		LastWorldPos = CurrentPos;
		bHasLastWorldPos = true;
		SmoothedHorizontalSpeedCm = FMath::FInterpTo(SmoothedHorizontalSpeedCm, InstantSpeed, DeltaSeconds, 10.0f);
		CharacterRig->SetHorizontalSpeedCmPerSec(SmoothedHorizontalSpeedCm);
	}

	// Keep floating nameplate facing the local player camera upright (UTextRenderComponent front is +X).
	if (NameplateText)
	{
		if (const UWorld* World = GetWorld())
		{
			if (const APlayerController* PC = World->GetFirstPlayerController())
			{
				if (const APlayerCameraManager* CamMgr = PC->PlayerCameraManager)
				{
					const FVector ToCam = CamMgr->GetCameraLocation() - NameplateText->GetComponentLocation();
					if (!ToCam.IsNearlyZero())
					{
						FRotator FaceRot = ToCam.Rotation();
						FaceRot.Pitch = 0.0f;
						FaceRot.Roll = 0.0f;
						NameplateText->SetWorldRotation(FaceRot);
						if (QuestMarkerText && QuestMarkerText->IsVisible())
						{
							QuestMarkerText->SetWorldRotation(FaceRot);
							const float NameplateZ = NameplateText ? NameplateText->GetRelativeLocation().Z : 130.0f;
							const float BobZ = NameplateZ + 32.0f + FMath::Sin(static_cast<float>(FPlatformTime::Seconds()) * 3.0f) * 4.0f;
							QuestMarkerText->SetRelativeLocation(FVector(0.0f, 0.0f, BobZ));
						}
					}
				}
			}
		}
	}
}

bool AAethervaleRemoteCharacter::ResolveQuestMarker(
	const TArray<FAethervaleQuestEntry>& Quests,
	FString& OutSymbol,
	FColor& OutColor)
{
	bool bHasReady = false;
	bool bHasAvailable = false;
	bool bHasInProgress = false;

	for (const FAethervaleQuestEntry& Q : Quests)
	{
		if (Q.Status == TEXT("ready"))
		{
			bHasReady = true;
		}
		else if (Q.Status == TEXT("available"))
		{
			bHasAvailable = true;
		}
		else if (Q.Status == TEXT("in_progress"))
		{
			bHasInProgress = true;
		}
	}

	if (bHasReady)
	{
		OutSymbol = TEXT("?");
		OutColor = FColor(255, 215, 40); // Gold ? (turn-in ready)
		return true;
	}
	if (bHasAvailable)
	{
		OutSymbol = TEXT("!");
		OutColor = FColor(255, 215, 40); // Gold ! (quest available)
		return true;
	}
	if (bHasInProgress)
	{
		OutSymbol = TEXT("?");
		OutColor = FColor(195, 208, 224); // Silver ? (in progress)
		return true;
	}

	OutSymbol.Reset();
	return false;
}

void AAethervaleRemoteCharacter::UpdateQuestMarker(const TArray<FAethervaleQuestEntry>& Quests)
{
	if (!QuestMarkerText)
	{
		return;
	}
	if (!IsQuestGiver())
	{
		QuestMarkerText->SetVisibility(false);
		return;
	}

	FString Symbol;
	FColor MarkerColor;
	if (ResolveQuestMarker(Quests, Symbol, MarkerColor))
	{
		QuestMarkerText->SetText(FText::FromString(Symbol));
		QuestMarkerText->SetTextRenderColor(MarkerColor);
		QuestMarkerText->SetVisibility(true);
	}
	else
	{
		QuestMarkerText->SetVisibility(false);
	}
}

void AAethervaleRemoteCharacter::ApplyEquipment(const FAethervaleEquipmentLoadout& Loadout)
{
	if (CharacterRig && EntityKind == TEXT("player"))
	{
		CharacterRig->ApplyEquipment(Loadout);
	}
}
