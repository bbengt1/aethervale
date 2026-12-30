#include "Misc/AutomationTest.h"

#include "AethervalePlayerCharacter.h"
#include "AethervalePlayerController.h"
#include "AethervaleRemoteCharacter.h"
#include "AethervaleSlateWidgets.h"
#include "CombatState.h"
#include "Engine/World.h"
#include "Misc/Paths.h"
#include "UI/AethervaleActionBar.h"

#if WITH_DEV_AUTOMATION_TESTS

struct FAethervalePlanarDistanceTestAccess
{
	UWorld* World = nullptr;
	AAethervalePlayerController* PC = nullptr;
	AAethervalePlayerCharacter* Player = nullptr;
	AAethervaleRemoteCharacter* Remote = nullptr;
	TSharedPtr<SAethervaleZoneChatWidget> Hud;
	FAethervaleEntityState State;
	const FVector Origin = FVector(10.0, 2.0, -20.0);

	explicit FAethervalePlanarDistanceTestAccess(bool bVendor)
	{
		World = UWorld::CreateWorld(EWorldType::Game, false);
		if (!World)
		{
			return;
		}
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		PC = World->SpawnActor<AAethervalePlayerController>(
			AAethervalePlayerController::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		Player = World->SpawnActor<AAethervalePlayerCharacter>(
			AAethervalePlayerCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		Remote = World->SpawnActor<AAethervaleRemoteCharacter>(
			AAethervaleRemoteCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		if (!IsReady())
		{
			return;
		}

		State.EntityId = 900203;
		State.Name = bVendor ? TEXT("Merchant Mara") : TEXT("Training Wolf");
		State.EntityKind = bVendor ? TEXT("npc") : TEXT("mob");
		State.Archetype = bVendor ? TEXT("vendor") : TEXT("wolf");
		State.Hp = 100;
		State.MaxHp = 100;
		State.WirePosition = Origin;
		Remote->InitEntity(State);
		Player->ResetAuthoritativeState(Origin, 0.0);
		PC->Possess(Player);
		PC->RemoteEntities.Add(State.EntityId, Remote);

		const FString Layout = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"), TEXT("PlanarDistance203Layout.json"));
		Hud = SNew(SAethervaleZoneChatWidget).LayoutFilePath(Layout);
		PC->ZoneChatWidget = Hud;
	}

	~FAethervalePlanarDistanceTestAccess()
	{
		if (PC)
		{
			PC->ZoneChatWidget.Reset();
		}
		Hud.Reset();
		if (World)
		{
			World->DestroyWorld(false);
		}
	}

	FAethervalePlanarDistanceTestAccess(const FAethervalePlanarDistanceTestAccess&) = delete;
	FAethervalePlanarDistanceTestAccess& operator=(const FAethervalePlanarDistanceTestAccess&) = delete;

	bool IsReady() const { return World && PC && Player && Remote; }

	void OpenVendor()
	{
		Player->ResetAuthoritativeState(Origin, 0.0);
		PC->BeginNpcInteraction(Remote);
		FAethervaleVendorCatalogData Catalog;
		Catalog.NpcEntityId = State.EntityId;
		Catalog.NpcName = State.Name;
		PC->OnNetVendorCatalog(Catalog);
		PC->UpdateNpcInteraction();
	}

	void MovePlayer(const FVector& Offset)
	{
		Player->ResetAuthoritativeState(Origin + Offset, 0.0);
		PC->UpdateNpcInteraction();
	}

	bool IsInteracting() const { return PC->InteractingNpcId == State.EntityId; }

	void TargetRemote(const FString& ClassId)
	{
		PC->LocalSelfState.ClassId = ClassId;
		PC->LocalSelfState.Resource = 100;
		PC->CurrentTargetId = State.EntityId;
		aethervale::FAbilitySpec Targeted;
		Targeted.id = "test_targeted";
		Targeted.display_name = "Targeted";
		Targeted.requires_target = true;
		aethervale::FAbilitySpec Untargeted;
		Untargeted.id = "test_self";
		Untargeted.display_name = "Self";
		Untargeted.requires_target = false;
		PC->ClassAbilities = { Targeted, Untargeted };
		Hud->ActionBarWidget->UpdateSlots({});
	}

	bool GetSlot(int32 Index, FAethervaleActionSlotView& Out) const
	{
		if (!Hud.IsValid() || !Hud->ActionBarWidget.IsValid()
			|| !Hud->ActionBarWidget->Slots.IsValidIndex(Index)
			|| !Hud->ActionBarWidget->Slots[Index].IsValid())
		{
			return false;
		}
		Out = Hud->ActionBarWidget->Slots[Index]->View;
		return Out.bAssigned;
	}

	void SetTargetOffset(const FVector& Offset)
	{
		State.WirePosition = Origin + Offset;
		Remote->InitEntity(State);
		// Clear the previous result so a missing HUD update cannot pass the test.
		Hud->ActionBarWidget->UpdateSlots({});
		PC->RefreshInWorldHud();
	}
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleVendorClosesAlongZTest,
	"Aethervale.PlanarDistance.VendorClosesAlongZ",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleVendorClosesAlongZTest::RunTest(const FString& Parameters)
{
	FAethervalePlanarDistanceTestAccess F(true);
	if (!TestTrue(TEXT("Test actors spawned"), F.IsReady()))
	{
		return false;
	}

	for (const double Sign : { 1.0, -1.0 })
	{
		F.OpenVendor();
		if (!TestTrue(TEXT("Vendor window opens beside the vendor"), F.Hud->IsVendorPanelOpen()))
		{
			return false;
		}

		F.MovePlayer(FVector(0.0, 0.0, Sign * 4.9));
		TestTrue(TEXT("Vendor window stays open 4.9 m along Z only"), F.Hud->IsVendorPanelOpen());
		F.MovePlayer(FVector(0.0, 0.0, Sign * 5.0));
		TestTrue(TEXT("Vendor window stays open exactly 5 m along Z only"), F.Hud->IsVendorPanelOpen());
		F.MovePlayer(FVector(0.0, Sign * 6.0, 0.0));
		TestTrue(TEXT("Height difference alone does not close the vendor window"), F.Hud->IsVendorPanelOpen());
		TestTrue(TEXT("NPC interaction remains active while in ground range"), F.IsInteracting());

		F.MovePlayer(FVector(0.0, 0.0, Sign * 6.0));
		TestFalse(TEXT("Vendor window closes 6 m along Z only"), F.Hud->IsVendorPanelOpen());
		TestFalse(TEXT("NPC interaction ends 6 m along Z only"), F.IsInteracting());

		F.OpenVendor();
		TestTrue(TEXT("Vendor window reopens"), F.Hud->IsVendorPanelOpen());
		F.MovePlayer(FVector(Sign * 6.0, 0.0, 0.0));
		TestFalse(TEXT("Vendor window closes 6 m along X only"), F.Hud->IsVendorPanelOpen());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleActionBarRangeAlongZTest,
	"Aethervale.PlanarDistance.ActionBarRangeAlongZ",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleActionBarRangeAlongZTest::RunTest(const FString& Parameters)
{
	FAethervalePlanarDistanceTestAccess F(false);
	if (!TestTrue(TEXT("Test actors spawned"), F.IsReady()))
	{
		return false;
	}

	struct FClassCase
	{
		const TCHAR* ClassId;
		double Range;
	};
	const FClassCase Classes[] = {
		{ TEXT("warrior"), 4.5 },
		{ TEXT("mage"), 22.0 },
	};
	for (const FClassCase& C : Classes)
	{
		F.TargetRemote(C.ClassId);
		for (const double Sign : { 1.0, -1.0 })
		{
			struct FOffsetCase
			{
				FVector Offset;
				bool bExpectOutOfRange;
			};
			const FOffsetCase Cases[] = {
				{ FVector(0.0, 0.0, Sign * (C.Range - 1.0)), false },
				{ FVector(0.0, 0.0, Sign * C.Range), false },
				{ FVector(0.0, Sign * (C.Range + 2.0), 0.0), false },
				{ FVector(0.0, 0.0, Sign * (C.Range + 2.0)), true },
				{ FVector(Sign * (C.Range + 2.0), 0.0, 0.0), true },
				{ FVector::ZeroVector, false },
			};
			for (const FOffsetCase& Offset : Cases)
			{
				F.SetTargetOffset(Offset.Offset);
				FAethervaleActionSlotView Targeted;
				FAethervaleActionSlotView Untargeted;
				if (!TestTrue(TEXT("HUD updated both action bar slots"), F.GetSlot(0, Targeted) && F.GetSlot(1, Untargeted)))
				{
					return false;
				}
				const FString Label = FString::Printf(TEXT("%s action bar range for offset (%.1f, %.1f, %.1f)"),
					C.ClassId, Offset.Offset.X, Offset.Offset.Y, Offset.Offset.Z);
				TestEqual(*Label, Targeted.bOutOfRange, Offset.bExpectOutOfRange);
				TestFalse(TEXT("Ability that needs no target is never out of range"), Untargeted.bOutOfRange);
			}
		}
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
