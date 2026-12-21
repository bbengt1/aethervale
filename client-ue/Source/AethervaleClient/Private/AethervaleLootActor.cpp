#include "AethervaleLootActor.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/SceneComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Components/TextRenderComponent.h"
#include "AethervaleCoords.h"

AAethervaleLootActor::AAethervaleLootActor()
{
	PrimaryActorTick.bCanEverTick = true;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	LabelText = CreateDefaultSubobject<UTextRenderComponent>(TEXT("LabelText"));
	LabelText->SetupAttachment(Root);
	LabelText->SetRelativeLocation(FVector(0.0, 0.0, 90.0));
	LabelText->SetHorizontalAlignment(EHTA_Center);
	LabelText->SetWorldSize(22.0f);
	LabelText->SetTextRenderColor(FColor(245, 208, 72));
}

void AAethervaleLootActor::InitLootDrop(const FAethervaleLootDropData& InDropData)
{
	DropData = InDropData;

	const aethervale::UnrealVec3 UePos = aethervale::FAethervaleCoords::WireToUnrealPos(
		{DropData.WirePosition.X, DropData.WirePosition.Y, DropData.WirePosition.Z}
	);
	SetActorLocation(FVector(UePos.x, UePos.y, UePos.z));

	FString Summary = FString::Printf(TEXT("[Loot] %dg"), DropData.Gold);
	if (DropData.Items.Num() > 0)
	{
		Summary += FString::Printf(TEXT(" + %d item(s)"), DropData.Items.Num());
	}
	if (LabelText)
	{
		LabelText->SetText(FText::FromString(Summary));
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
					const FVector ToCam = CamMgr->GetCameraLocation() - LabelText->GetComponentLocation();
					if (!ToCam.IsNearlyZero())
					{
						FRotator FaceRot = ToCam.Rotation();
						FaceRot.Pitch = 0.0f;
						FaceRot.Roll = 0.0f;
						LabelText->SetWorldRotation(FaceRot);
					}
				}
			}
		}
	}
}
