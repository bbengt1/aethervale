#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SpringArmComponent.h"
#include "IndoorCamera.h"
#include "AethervaleCameraBoom.generated.h"

/** Existing third-person spring arm with a final indoor constraint after collision and lag. */
UCLASS()
class AETHERVALECLIENT_API UAethervaleCameraBoom : public USpringArmComponent
{
	GENERATED_BODY()

public:
	void SetInterior(const AActor* InBuildingActor, const aethervale::FInteriorBounds& InSafeBounds);
	void ClearInterior();
	bool IsInteriorConstrained() const { return bInteriorConstrained; }

protected:
	virtual void UpdateDesiredArmLocation(bool bDoTrace, bool bDoLocationLag, bool bDoRotationLag, float DeltaTime) override;

private:
	TWeakObjectPtr<const AActor> BuildingActor;
	aethervale::FInteriorBounds SafeBounds;
	bool bInteriorConstrained = false;
};
