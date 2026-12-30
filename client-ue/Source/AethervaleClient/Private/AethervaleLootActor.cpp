#include "AethervaleLootActor.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/SceneComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "AethervaleScreenLabelComponent.h"
#include "AethervaleCoords.h"

AAethervaleLootActor::AAethervaleLootActor()
{
	PrimaryActorTick.bCanEverTick = true;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	// Screen-space label: drawn after TSR/TAA so it stays crisp (Milestone 19 nameplate fix).
	LabelText = CreateDefaultSubobject<UAethervaleScreenLabelComponent>(TEXT("LabelText"));
	LabelText->SetupAttachment(Root);
	LabelText->SetRelativeLocation(FVector(0.0, 0.0, 90.0));
}

void AAethervaleLootActor::InitLootDrop(const FAethervaleLootDropData& InDropData)
{
	DropData = InDropData;

	const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos(
		{DropData.WirePosition.X, DropData.WirePosition.Y, DropData.WirePosition.Z}
	);
	SetActorLocation(FVector(UePos.x, UePos.y, UePos.z));

	LabelString = FString::Printf(TEXT("[Loot] %dg"), DropData.Gold);
	if (DropData.Items.Num() > 0)
	{
		LabelString += FString::Printf(TEXT(" + %d item(s)"), DropData.Items.Num());
	}
	ApplyLootLabel();
}

void AAethervaleLootActor::SetTargeted(bool bInTargeted)
{
	if (bTargeted == bInTargeted)
	{
		return;
	}
	bTargeted = bInTargeted;
	ApplyLootLabel();
}

void AAethervaleLootActor::ApplyLootLabel()
{
	if (LabelText)
	{
		const float UiScale = FMath::Clamp(UAethervaleScreenLabelComponent::GetInterfaceUiScale(), 0.75f, 1.5f);
		const FString Shown = bTargeted ? FString::Printf(TEXT("> %s <"), *LabelString) : LabelString;
		const FColor ShownColor = bTargeted ? FColor(255, 236, 120) : FColor(245, 208, 72);
		LabelText->SetLabel(Shown, ShownColor, FMath::Max(11, FMath::RoundToInt(14.0f * UiScale)));
	}
}

void AAethervaleLootActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (LabelText)
	{
		if (const UWorld* World = GetWorld())
		{
			if (const APlayerController* PC = World->GetFirstPlayerController())
			{
				if (const APlayerCameraManager* CamMgr = PC->PlayerCameraManager)
				{
					// Screen-space label needs no billboarding; hide it behind the camera or behind geometry.
					const FVector CamLoc = CamMgr->GetCameraLocation();
					const FVector LabelLoc = LabelText->GetComponentLocation();
					const bool bHidden = UAethervaleScreenLabelComponent::IsBehindCamera(CamLoc, CamMgr->GetCameraRotation().Vector(), LabelLoc)
						|| UAethervaleScreenLabelComponent::IsAnchorOccluded(World, CamLoc, LabelLoc, this);
					LabelText->SetVisibility(!bHidden);
				}
			}
		}
	}
}
