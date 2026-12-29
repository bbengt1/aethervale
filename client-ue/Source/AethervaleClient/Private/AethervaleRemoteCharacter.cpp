#include "AethervaleRemoteCharacter.h"

#include "AethervaleCharacterRigComponent.h"
#include "AethervaleCoords.h"
#include "AethervaleGraphicsSettings.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/CapsuleComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/WidgetComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Text/STextBlock.h"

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
	NameplateText->SetVerticalAlignment(EVRTA_TextCenter);
	NameplateText->SetWorldSize(14.0f);

	NameplateShadowText = CreateDefaultSubobject<UTextRenderComponent>(TEXT("NameplateShadowText"));
	NameplateShadowText->SetupAttachment(NameplateText);
	NameplateShadowText->SetRelativeLocation(FVector(-1.2f, 1.0f, -1.1f));
	NameplateShadowText->SetHorizontalAlignment(EHTA_Center);
	NameplateShadowText->SetVerticalAlignment(EVRTA_TextCenter);
	NameplateShadowText->SetWorldSize(14.0f);
	NameplateShadowText->SetTextRenderColor(FColor(4, 6, 10, 255));

	NameplateBackplate = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("NameplateBackplate"));
	NameplateBackplate->SetupAttachment(RootComponent);
	// /Engine/BasicShapes/Plane faces +Z; UTextRenderComponent faces +X. Roll -90 with Yaw 90
	// maps the plane normal +Z onto +X so the front face looks at the camera, squarely behind the text.
	// (The previous Roll +90 mapped +Z onto -X, so the camera saw the culled back face and the plate vanished.)
	NameplateBackplate->SetRelativeRotation(GetNameplateBackplateRelativeRotation());
	NameplateBackplate->SetRelativeScale3D(FVector(1.4f, 0.42f, 1.0f));
	NameplateBackplate->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	NameplateBackplate->SetCastShadow(false);
	if (UStaticMesh* PlaneMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane")))
	{
		NameplateBackplate->SetStaticMesh(PlaneMesh);
	}
	NameplateBackplate->SetCollisionResponseToAllChannels(ECR_Ignore);
	NameplateBackplate->SetGenerateOverlapEvents(false);
	NameplateBackplate->SetReceivesDecals(false);
	NameplateBackplate->bAffectDynamicIndirectLighting = false;
	NameplateBackplate->bCastDynamicShadow = false;
	// Unlit emissive engine material keeps the obsidian plate a constant dark backing at night
	// instead of being shaded down to black or catching scene light. Fall back to the lit basic shape.
	UMaterialInterface* BaseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/EngineMaterials/EmissiveMeshMaterial.EmissiveMeshMaterial"));
	if (!BaseMat)
	{
		BaseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	}
	if (BaseMat)
	{
		if (UMaterialInstanceDynamic* BackMat = UMaterialInstanceDynamic::Create(BaseMat, this))
		{
			const FLinearColor Obsidian(0.012f, 0.016f, 0.026f, 1.0f);
			BackMat->SetVectorParameterValue(TEXT("Color"), Obsidian);
			BackMat->SetVectorParameterValue(TEXT("EmissiveColor"), Obsidian);
			NameplateBackplate->SetMaterial(0, BackMat);
		}
	}

	// DefaultTextMaterialOpaque is Default Lit, so the 3D text goes dim at night. Keep it as the
	// billboard anchor (and fallback), and draw the visible label with an unlit Slate text widget.
	NameplateText->SetCastShadow(false);
	NameplateShadowText->SetCastShadow(false);

	NameplateWidget = CreateDefaultSubobject<UWidgetComponent>(TEXT("NameplateWidget"));
	NameplateWidget->SetupAttachment(RootComponent);
	NameplateWidget->SetWidgetSpace(EWidgetSpace::World);
	NameplateWidget->SetDrawAtDesiredSize(true);
	NameplateWidget->SetPivot(FVector2D(0.5f, 0.5f));
	NameplateWidget->SetBlendMode(EWidgetBlendMode::Transparent);
	NameplateWidget->SetBackgroundColor(FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
	NameplateWidget->SetTwoSided(false);
	NameplateWidget->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	NameplateWidget->SetGenerateOverlapEvents(false);
	NameplateWidget->SetCastShadow(false);
	NameplateWidget->SetTickWhenOffscreen(false);

	QuestMarkerText = CreateDefaultSubobject<UTextRenderComponent>(TEXT("QuestMarkerText"));
	QuestMarkerText->SetupAttachment(RootComponent);
	QuestMarkerText->SetRelativeLocation(FVector(0.0f, 0.0f, 158.0f));
	QuestMarkerText->SetHorizontalAlignment(EHTA_Center);
	QuestMarkerText->SetWorldSize(32.0f);
	QuestMarkerText->SetVisibility(false);

	CharacterRig = CreateDefaultSubobject<UAethervaleCharacterRigComponent>(TEXT("CharacterRig"));
	CharacterRig->SetupAttachment(RootComponent);

	SyncNameplateAttachments();
}

void AAethervaleRemoteCharacter::BeginPlay()
{
	Super::BeginPlay();

	if (NameplateWidget && !NameplateSlateText.IsValid())
	{
		NameplateSlateText = SNew(STextBlock)
			.Justification(ETextJustify::Center)
			.Font(FCoreStyle::GetDefaultFontStyle("Bold", 16))
			.ShadowOffset(FVector2D(1.5f, 1.5f))
			.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.95f));
		NameplateWidget->SetSlateWidget(NameplateSlateText);
	}
	RefreshNameplate();
}

void AAethervaleRemoteCharacter::InitEntity(const FAethervaleEntityState& InitialState)
{
	EntityId = InitialState.EntityId;
	GuildName = InitialState.GuildName;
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
		CharacterRig->SetSeated(InitialState.Posture == TEXT("seated"));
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
	const float NameplateZ = CharacterRig
		? CharacterRig->GetNameplateOffsetZ()
		: UAethervaleCharacterRigComponent::GetRecommendedNameplateOffsetZ(VisualArch);
	if (NameplateText)
	{
		NameplateText->SetRelativeLocation(FVector(0.0f, 0.0f, NameplateZ));
	}
	if (QuestMarkerText)
	{
		QuestMarkerText->SetRelativeLocation(FVector(0.0f, 0.0f, NameplateZ + 28.0f));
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

void AAethervaleRemoteCharacter::UpdateGuildName(const FString& InGuildName)
{
	if (GuildName != InGuildName)
	{
		GuildName = InGuildName;
		RefreshNameplate();
	}
}

FString AAethervaleRemoteCharacter::FormatNameplateLabel(
	const FString& InDisplayName,
	const FString& InGuildName,
	int32 InLevel,
	int32 InHp,
	int32 InMaxHp,
	bool bInTargeted,
	bool bInAlive)
{
	const FString HeaderLine = bInTargeted
		? FString::Printf(TEXT("> %s <"), *InDisplayName)
		: InDisplayName;
	const FString DetailLine = bInAlive
		? FString::Printf(TEXT("[Lv %d] %d / %d"), InLevel, InHp, InMaxHp)
		: FString::Printf(TEXT("[Lv %d] DEAD"), InLevel);
	if (!InGuildName.IsEmpty())
	{
		return FString::Printf(TEXT("%s\n<%s>\n%s"), *HeaderLine, *InGuildName, *DetailLine);
	}
	return FString::Printf(TEXT("%s\n%s"), *HeaderLine, *DetailLine);
}

void AAethervaleRemoteCharacter::UpdateSeatedState(bool bSeated)
{
	if (CharacterRig)
	{
		CharacterRig->SetSeated(bSeated);
	}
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

	const FString Label = FormatNameplateLabel(DisplayName, GuildName, Level, Hp, MaxHp, bIsTargeted, IsAlive());
	NameplateText->SetText(FText::FromString(Label));
	if (NameplateShadowText)
	{
		NameplateShadowText->SetText(FText::FromString(Label));
	}

	const FColor LabelColor =
		ResolveNameplateColor(bIsTargeted, IsAlive(), IsFriendlyNpc(), IsHostileNpc(), PrimaryColor);
	NameplateText->SetTextRenderColor(LabelColor);

	if (NameplateSlateText.IsValid())
	{
		NameplateSlateText->SetText(FText::FromString(Label));
		NameplateSlateText->SetColorAndOpacity(FSlateColor(FLinearColor::FromSRGBColor(LabelColor)));
		// The unlit Slate label replaces the lit 3D text; keep the anchor and its children visible.
		NameplateText->SetVisibility(false, false);
		if (NameplateShadowText)
		{
			NameplateShadowText->SetVisibility(false, false);
		}
	}
	SyncNameplateAttachments();
}

void AAethervaleRemoteCharacter::UpdateAnimationLod(double DistanceCm, float IntervalSec)
{
	bFarAnimationLod = IntervalSec > 0.0f
		&& aethervale::gfx::IsFarForAnimation(static_cast<float>(DistanceCm / 100.0), bFarAnimationLod);
	if (CharacterRig)
	{
		CharacterRig->SetFarAnimationInterval(bFarAnimationLod ? IntervalSec : 0.0f);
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
		bool bMovingBackward = false;
		if (bHasLastWorldPos)
		{
			InstantSpeed = FVector::Dist2D(CurrentPos, LastWorldPos) / DeltaSeconds;
			const FVector Delta2D = (CurrentPos - LastWorldPos).GetSafeNormal2D();
			bMovingBackward = InstantSpeed > 10.0f && FVector::DotProduct(Delta2D, GetActorForwardVector().GetSafeNormal2D()) < -0.5f;
		}
		LastWorldPos = CurrentPos;
		bHasLastWorldPos = true;
		SmoothedHorizontalSpeedCm = FMath::FInterpTo(SmoothedHorizontalSpeedCm, InstantSpeed, DeltaSeconds, 10.0f);
		CharacterRig->SetHorizontalSpeedCmPerSec(SmoothedHorizontalSpeedCm);
		CharacterRig->SetMovingBackward(bMovingBackward);
	}

	if (FAethervaleGraphics::IsActive())
	{
		const UWorld* LodWorld = GetWorld();
		const APlayerController* LodPC = LodWorld ? LodWorld->GetFirstPlayerController() : nullptr;
		if (LodPC && LodPC->PlayerCameraManager)
		{
			UpdateAnimationLod(FVector::Dist(LodPC->PlayerCameraManager->GetCameraLocation(), GetActorLocation()),
				FAethervaleGraphics::GetActiveSpec().far_anim_interval_s);
		}
	}

	// Keep floating nameplate facing the local player camera upright (UTextRenderComponent front is +X),
	// hidden when behind or too close to the lens, and clamped in world size so near NPCs never blow up.
	if (NameplateText)
	{
		if (const UWorld* World = GetWorld())
		{
			if (const APlayerController* PC = World->GetFirstPlayerController())
			{
				if (const APlayerCameraManager* CamMgr = PC->PlayerCameraManager)
				{
					const FVector CamLoc = CamMgr->GetCameraLocation();
					const FVector CamForward = CamMgr->GetCameraRotation().Vector();
					const FVector NameplateLoc = NameplateText->GetComponentLocation();
					bool bShowNameplate = true;
					float DesiredWorldSize = 14.0f;
					ComputeNameplateDisplay(CamLoc, CamForward, NameplateLoc, bShowNameplate, DesiredWorldSize);
					const bool bUseSlateLabel = NameplateSlateText.IsValid();
					// Never re-show the lit 3D text once the unlit Slate label is drawing it (children keep their own visibility).
					NameplateText->SetVisibility(bShowNameplate && !bUseSlateLabel, false);
					if (NameplateShadowText)
					{
						NameplateShadowText->SetVisibility(bShowNameplate && !bUseSlateLabel, false);
					}
					if (NameplateWidget)
					{
						NameplateWidget->SetVisibility(bShowNameplate && bUseSlateLabel, false);
					}
					if (NameplateBackplate)
					{
						NameplateBackplate->SetVisibility(bShowNameplate);
					}
					if (bShowNameplate)
					{
						NameplateText->SetWorldSize(DesiredWorldSize);
						if (NameplateShadowText)
						{
							NameplateShadowText->SetWorldSize(DesiredWorldSize);
						}
						if (bUseSlateLabel)
						{
							// World-space widget: 1 Slate unit == 1 cm, so match the distance-clamped text world size.
							NameplateSlateText->SetFont(FCoreStyle::GetDefaultFontStyle(
								"Bold", FMath::Clamp(FMath::RoundToInt(DesiredWorldSize * 1.15f), 9, 20)));
						}
						if (NameplateBackplate)
						{
							const int32 MaxChars = FMath::Max(14, DisplayName.Len() + (bIsTargeted ? 4 : 0));
							const float PlateWidthScale = FMath::Clamp((MaxChars * DesiredWorldSize * 0.62f) / 100.0f, 0.9f, 3.2f);
							const float PlateHeightScale = FMath::Clamp((DesiredWorldSize * 2.85f) / 100.0f, 0.28f, 0.62f);
							NameplateBackplate->SetRelativeScale3D(FVector(PlateWidthScale, PlateHeightScale, 1.0f));
						}
						const FVector ToCam = CamLoc - NameplateLoc;
						if (!ToCam.IsNearlyZero())
						{
							FRotator FaceRot = ToCam.Rotation();
							FaceRot.Pitch = 0.0f;
							FaceRot.Roll = 0.0f;
							NameplateText->SetWorldRotation(FaceRot);
							if (QuestMarkerText && QuestMarkerText->IsVisible())
							{
								QuestMarkerText->SetWorldRotation(FaceRot);
								const float NameplateZ = NameplateText->GetRelativeLocation().Z;
								const float BobZ = NameplateZ + 28.0f + FMath::Sin(static_cast<float>(FPlatformTime::Seconds()) * 3.0f) * 4.0f;
								QuestMarkerText->SetRelativeLocation(FVector(0.0f, 0.0f, BobZ));
							}
						}
					}
					SyncNameplateAttachments();
				}
			}
		}
	}
}

void AAethervaleRemoteCharacter::SyncNameplateAttachments()
{
	if (!NameplateText)
	{
		return;
	}

	// Backplate and unlit label are siblings of NameplateText (not children), so hiding the lit 3D text
	// never hides them through attachment visibility. Follow the billboard transform explicitly.
	const FTransform TextXf = NameplateText->GetComponentTransform();
	if (NameplateBackplate)
	{
		const FVector PlateScale = NameplateBackplate->GetRelativeScale3D();
		FTransform PlateXf;
		PlateXf.SetRotation(TextXf.GetRotation() * GetNameplateBackplateRelativeRotation().Quaternion());
		PlateXf.SetLocation(TextXf.TransformPosition(FVector(-2.5f, 0.0f, 0.0f)));
		PlateXf.SetScale3D(PlateScale);
		NameplateBackplate->SetWorldTransform(PlateXf);
	}
	if (NameplateWidget)
	{
		FTransform WidgetXf;
		WidgetXf.SetRotation(TextXf.GetRotation());
		WidgetXf.SetLocation(TextXf.TransformPosition(FVector(0.6f, 0.0f, 0.0f)));
		NameplateWidget->SetWorldTransform(WidgetXf);
	}
}

FRotator AAethervaleRemoteCharacter::GetNameplateBackplateRelativeRotation()
{
	return FRotator(0.0f, 90.0f, -90.0f);
}

FColor AAethervaleRemoteCharacter::ResolveNameplateColor(
	bool bInTargeted,
	bool bInAlive,
	bool bInFriendlyNpc,
	bool bInHostileNpc,
	int32 InPrimaryColor)
{
	if (bInTargeted)
	{
		return FColor(255, 238, 96);
	}
	if (!bInAlive)
	{
		return FColor(195, 200, 212);
	}
	if (bInFriendlyNpc)
	{
		return FColor(125, 255, 165);
	}
	if (bInHostileNpc)
	{
		return FColor(255, 118, 108);
	}
	const FColor BaseColor = AethervalePalettes::GetPaletteColor(InPrimaryColor).ToFColor(true);
	return FColor(
		static_cast<uint8>(FMath::Clamp(BaseColor.R + 48, 0, 255)),
		static_cast<uint8>(FMath::Clamp(BaseColor.G + 48, 0, 255)),
		static_cast<uint8>(FMath::Clamp(BaseColor.B + 48, 0, 255)),
		255);
}

void AAethervaleRemoteCharacter::ComputeNameplateDisplay(
	const FVector& CamLoc,
	const FVector& CamForward,
	const FVector& NameplateLoc,
	bool& bOutVisible,
	float& OutWorldSize)
{
	const FVector FromCam = NameplateLoc - CamLoc;
	const float DistCm = FromCam.Size();
	const float ForwardDot = FVector::DotProduct(FromCam, CamForward.GetSafeNormal());
	if (ForwardDot <= 0.0f || DistCm < 120.0f || DistCm > 4500.0f)
	{
		bOutVisible = false;
		OutWorldSize = 0.0f;
		return;
	}

	bOutVisible = true;
	OutWorldSize = FMath::Clamp(DistCm * 0.02f, 8.0f, 16.0f);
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
