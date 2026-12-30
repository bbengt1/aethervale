#include "AethervaleCameraBoom.h"

#include "GameFramework/Actor.h"

void UAethervaleCameraBoom::SetInterior(const AActor* InBuildingActor, const aethervale::FInteriorBounds& InSafeBounds)
{
	BuildingActor = InBuildingActor;
	SafeBounds = InSafeBounds;
	bInteriorConstrained = InBuildingActor != nullptr;
}

void UAethervaleCameraBoom::ClearInterior()
{
	BuildingActor.Reset();
	bInteriorConstrained = false;
}

void UAethervaleCameraBoom::UpdateDesiredArmLocation(bool bDoTrace, bool bDoLocationLag, bool bDoRotationLag, float DeltaTime)
{
	Super::UpdateDesiredArmLocation(bDoTrace, bDoLocationLag, bDoRotationLag, DeltaTime);
	const AActor* Building = BuildingActor.Get();
	if (!bInteriorConstrained || !Building)
	{
		return;
	}

	const FTransform BuildingTM = Building->GetActorTransform();
	const FTransform BoomTM = GetComponentTransform();
	const FVector CameraWorld = BoomTM.TransformPosition(RelativeSocketLocation);
	const FVector CameraLocal = BuildingTM.InverseTransformPosition(CameraWorld);
	const FVector AnchorLocal = BuildingTM.InverseTransformPosition(GetComponentLocation());
	using aethervale::FAethervaleCoords;
	const aethervale::WireVec3 Camera = FAethervaleCoords::UnrealToWirePos({CameraLocal.X, CameraLocal.Y, CameraLocal.Z});
	if (SafeBounds.Contains(Camera))
	{
		return;
	}
	const aethervale::WireVec3 Anchor = FAethervaleCoords::UnrealToWirePos({AnchorLocal.X, AnchorLocal.Y, AnchorLocal.Z});
	const aethervale::WireVec3 Fixed = aethervale::indoor_camera::Constrain(SafeBounds, Anchor, Camera);
	const aethervale::UnrealVec3 U = FAethervaleCoords::WireToUnrealPos(Fixed);
	const FVector FixedWorld = BuildingTM.TransformPosition(FVector(U.x, U.y, U.z));
	RelativeSocketLocation = FTransform(FRotator::ZeroRotator, FixedWorld).GetRelativeTransform(BoomTM).GetLocation();
	UpdateChildTransforms();
}
