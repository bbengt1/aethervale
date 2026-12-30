#include "AethervaleRemoteCharacter.h"

#include "AethervaleKingsmarketKit.h"
#include "AethervaleZonePropsActor.h"
#include "EngineUtils.h"

#include "AethervaleCharacterRigComponent.h"
#include "AethervaleCoords.h"
#include "AethervaleGraphicsSettings.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/CapsuleComponent.h"
#include "AethervaleScreenLabelComponent.h"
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

	NameplateWidget = CreateDefaultSubobject<UAethervaleScreenLabelComponent>(TEXT("NameplateWidget"));
	NameplateWidget->SetupAttachment(RootComponent);
	NameplateWidget->SetRelativeLocation(FVector(0.0f, 0.0f, 130.0f));

	QuestMarkerWidget = CreateDefaultSubobject<UAethervaleScreenLabelComponent>(TEXT("QuestMarkerWidget"));
	QuestMarkerWidget->SetupAttachment(RootComponent);
	QuestMarkerWidget->SetRelativeLocation(FVector(0.0f, 0.0f, 158.0f));
	QuestMarkerWidget->SetVisibility(false);

	// Body rig (skeletal mesh or procedural fallback). PR #153 dropped this while retiring the
	// world-space nameplate components, which left remote NPCs, mobs and players invisible.
	CharacterRig = CreateDefaultSubobject<UAethervaleCharacterRigComponent>(TEXT("CharacterRig"));
	CharacterRig->SetupAttachment(RootComponent);
}

void AAethervaleRemoteCharacter::BeginPlay()
{
	Super::BeginPlay();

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
	if (NameplateWidget)
	{
		NameplateWidget->SetRelativeLocation(FVector(0.0f, 0.0f, NameplateZ));
	}
	if (QuestMarkerWidget)
	{
		QuestMarkerWidget->SetRelativeLocation(FVector(0.0f, 0.0f, NameplateZ + 28.0f));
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

void AAethervaleRemoteCharacter::SplitNameplateLabel(
	const FString& Label,
	FString& OutNameLine,
	FString& OutGuildLine,
	FString& OutDetailLine)
{
	TArray<FString> Lines;
	Label.ParseIntoArray(Lines, TEXT("\n"), false);
	OutNameLine = Lines.Num() > 0 ? Lines[0] : Label;
	OutGuildLine.Reset();
	OutDetailLine.Reset();
	if (Lines.Num() >= 3)
	{
		OutGuildLine = Lines[1];
		OutDetailLine = Lines[2];
	}
	else if (Lines.Num() == 2)
	{
		OutDetailLine = Lines[1];
	}
}

void AAethervaleRemoteCharacter::ComputeScreenNameplateFont(
	float DistCm,
	float UiScale,
	int32& OutNamePx,
	int32& OutDetailPx,
	float& OutOpacity)
{
	const float Scale = FMath::Clamp(UiScale, 0.75f, 1.5f);
	// Fixed WoW-like pixel sizes: 13 px name, 12 px level/hp. Shrink gently past 20 m, down to 90% at 45 m.
	const float DistAlpha = FMath::Clamp((DistCm - 2000.0f) / 2500.0f, 0.0f, 1.0f);
	const float Shrink = FMath::Lerp(1.0f, 0.9f, DistAlpha);
	OutNamePx = FMath::Max(11, FMath::RoundToInt(13.0f * Scale * Shrink));
	OutDetailPx = FMath::Max(10, FMath::RoundToInt(12.0f * Scale * Shrink));
	// Slight fade over the last 10 m before the 45 m cutoff; stays readable.
	const float FadeAlpha = FMath::Clamp((DistCm - 3500.0f) / 1000.0f, 0.0f, 1.0f);
	OutOpacity = FMath::Lerp(1.0f, 0.75f, FadeAlpha);
}

void AAethervaleRemoteCharacter::RefreshNameplate()
{
	if (!NameplateWidget)
	{
		return;
	}

	const FString Label = FormatNameplateLabel(DisplayName, GuildName, Level, Hp, MaxHp, bIsTargeted, IsAlive());
	FString NameLine, GuildLine, DetailLine;
	SplitNameplateLabel(Label, NameLine, GuildLine, DetailLine);

	const FColor LabelColor =
		ResolveNameplateColor(bIsTargeted, IsAlive(), IsFriendlyNpc(), IsHostileNpc(), PrimaryColor);
	int32 NamePx = 13;
	int32 DetailPx = 12;
	float Opacity = 1.0f;
	ComputeScreenNameplateFont(0.0f, UAethervaleScreenLabelComponent::GetInterfaceUiScale(), NamePx, DetailPx, Opacity);
	NameplateWidget->SetNameplateLines(NameLine, GuildLine, DetailLine, LabelColor, NamePx, DetailPx);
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

	if (!bLoggedInsideKitMesh && bHasLastWorldPos && (EntityKind == TEXT("npc") || EntityKind == TEXT("mob")))
	{
		CheckInsideKingsmarketKitMesh();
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

	// Screen-space nameplate: anchored above the head, hidden behind the camera, within 1.2 m of the
	// lens, beyond 45 m, or when world geometry blocks it. Fixed pixel font keeps it crisp at any distance.
	if (NameplateWidget)
	{
		if (const UWorld* World = GetWorld())
		{
			if (const APlayerController* PC = World->GetFirstPlayerController())
			{
				if (const APlayerCameraManager* CamMgr = PC->PlayerCameraManager)
				{
					const FVector CamLoc = CamMgr->GetCameraLocation();
					const FVector CamForward = CamMgr->GetCameraRotation().Vector();
					const FVector NameplateLoc = NameplateWidget->GetComponentLocation();
					bool bShowNameplate = true;
					float UnusedWorldSize = 0.0f;
					ComputeNameplateDisplay(CamLoc, CamForward, NameplateLoc, bShowNameplate, UnusedWorldSize);
					if (bShowNameplate)
					{
						// Line of sight from the camera to the NPC's head, rechecked a few times per second.
						const double Now = FPlatformTime::Seconds();
						if (FAethervaleKingsmarketKit::ShouldRecheckOcclusion(Now, LastNameplateOcclusionCheckSeconds, 0.25))
						{
							bNameplateOccluded = UAethervaleScreenLabelComponent::IsAnchorOccluded(World, CamLoc, NameplateLoc, this);
							LastNameplateOcclusionCheckSeconds = Now;
						}
						bShowNameplate = FAethervaleKingsmarketKit::ShouldShowNameplate(bShowNameplate, bNameplateOccluded);
					}
					NameplateWidget->SetVisibility(bShowNameplate, false);
					if (bShowNameplate)
					{
						const float DistCm = FVector::Dist(CamLoc, NameplateLoc);
						int32 NamePx = 13;
						int32 DetailPx = 12;
						float Opacity = 1.0f;
						ComputeScreenNameplateFont(DistCm, UAethervaleScreenLabelComponent::GetInterfaceUiScale(), NamePx, DetailPx, Opacity);
						const FString Label = FormatNameplateLabel(DisplayName, GuildName, Level, Hp, MaxHp, bIsTargeted, IsAlive());
						FString NameLine, GuildLine, DetailLine;
						SplitNameplateLabel(Label, NameLine, GuildLine, DetailLine);
						const FColor LabelColor =
							ResolveNameplateColor(bIsTargeted, IsAlive(), IsFriendlyNpc(), IsHostileNpc(), PrimaryColor);
						NameplateWidget->SetNameplateLines(NameLine, GuildLine, DetailLine, LabelColor, NamePx, DetailPx);
						NameplateWidget->SetLabelOpacity(Opacity);
					}
					if (QuestMarkerWidget)
					{
						const bool bMarkerWanted = bQuestMarkerActive && IsQuestGiver();
						QuestMarkerWidget->SetVisibility(bMarkerWanted && bShowNameplate, false);
						if (bMarkerWanted && bShowNameplate)
						{
							const float NameplateZ = NameplateWidget->GetRelativeLocation().Z;
							const float BobZ = NameplateZ + 28.0f + FMath::Sin(static_cast<float>(FPlatformTime::Seconds()) * 3.0f) * 4.0f;
							QuestMarkerWidget->SetRelativeLocation(FVector(0.0f, 0.0f, BobZ));
						}
					}
				}
			}
		}
	}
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
	if (!QuestMarkerWidget)
	{
		return;
	}
	if (!IsQuestGiver())
	{
		bQuestMarkerActive = false;
		QuestMarkerWidget->SetVisibility(false);
		return;
	}

	FString Symbol;
	FColor MarkerColor;
	if (ResolveQuestMarker(Quests, Symbol, MarkerColor))
	{
		const float UiScale = FMath::Clamp(UAethervaleScreenLabelComponent::GetInterfaceUiScale(), 0.75f, 1.5f);
		QuestMarkerWidget->SetLabel(Symbol, MarkerColor, FMath::Max(18, FMath::RoundToInt(26.0f * UiScale)));
		QuestMarkerWidget->SetVisibility(true);
		bQuestMarkerActive = true;
	}
	else
	{
		bQuestMarkerActive = false;
		QuestMarkerWidget->SetVisibility(false);
	}
}

void AAethervaleRemoteCharacter::ApplyEquipment(const FAethervaleEquipmentLoadout& Loadout)
{
	if (CharacterRig && EntityKind == TEXT("player"))
	{
		CharacterRig->ApplyEquipment(Loadout);
	}
}

void AAethervaleRemoteCharacter::CheckInsideKingsmarketKitMesh()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	const double WireX = LatestWirePosition.X;
	const double WireZ = LatestWirePosition.Z;
	for (TActorIterator<AAethervaleZonePropsActor> It(World); It; ++It)
	{
		const FAethervaleKitPlan& Plan = It->GetKingsmarketKitPlan();
		if (Plan.Placements.Num() == 0)
		{
			continue;
		}
		bLoggedInsideKitMesh = true;
		const FAethervaleTownLayout& Layout = It->GetKingsmarketLayout();
		for (const FAethervaleTownCollider& C : Layout.Colliders)
		{
			const bool bWall = C.Id.Contains(TEXT("_wall_"));
			if (!bWall || C.bCircle)
			{
				continue;
			}
			// Inside a wall or building collider footprint (the server keeps NPCs out of these).
			if (FMath::Abs(WireX - C.X) <= C.HalfW && FMath::Abs(WireZ - C.Z) <= C.HalfD)
			{
				FString Slot = TEXT("none");
				for (const FAethervaleKitPlacement& Place : Plan.Placements)
				{
					if (C.Id.StartsWith(Place.OwnerId) || Place.OwnerId == C.Id)
					{
						Slot = Place.SlotId;
						break;
					}
				}
				UE_LOG(LogTemp, Warning, TEXT("Kingsmarket kit: NPC %lld (%s) at wire (%.2f, %.2f) is inside wall collider %s (slot %s); hand these coordinates to Server Dev"),
					static_cast<long long>(EntityId), *DisplayName, WireX, WireZ, *C.Id, *Slot);
			}
		}
		return;
	}
}
