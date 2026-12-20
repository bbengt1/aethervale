#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "AethervaleGameMode.generated.h"

UCLASS()
class AETHERVALECLIENT_API AAethervaleGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AAethervaleGameMode();

	virtual void StartPlay() override;
};
