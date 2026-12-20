#include "AethervaleLootActor.h"

#include "Components/SceneComponent.h"
#include "Components/TextRenderComponent.h"
#include "AethervaleCoords.h"

AAethervaleLootActor::AAethervaleLootActor()
{
	PrimaryActorTick.bCanEverTick = false;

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
