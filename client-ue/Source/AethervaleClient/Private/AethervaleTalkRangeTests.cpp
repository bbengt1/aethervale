#include "Misc/AutomationTest.h"

#include "AethervaleCharacterRigComponent.h"
#include "AethervaleLyraClient.h"
#include "AethervalePlayerCharacter.h"
#include "AethervalePlayerController.h"
#include "AethervaleRemoteCharacter.h"
#include "AethervaleSlateWidgets.h"
#include "CombatState.h"
#include "Engine/World.h"
#include "LyraNpc.h"
#include "Misc/Paths.h"
#include "UI/AethervaleActionBar.h"

#if WITH_DEV_AUTOMATION_TESTS

struct FAethervaleTalkPlanarDistanceTestAccess
{
	UWorld* World = nullptr;
	AAethervalePlayerController* PC = nullptr;
	AAethervalePlayerCharacter* Player = nullptr;
	AAethervaleRemoteCharacter* Npc = nullptr;
	TSharedPtr<SAethervaleZoneChatWidget> Hud;
	const FVector Origin = FVector(10.0, 2.0, -20.0);

	FAethervaleTalkPlanarDistanceTestAccess()
	{
		World = UWorld::CreateWorld(EWorldType::Game, false);
	}
	FAethervaleTalkPlanarDistanceTestAccess(const FAethervaleTalkPlanarDistanceTestAccess&) = delete;
	FAethervaleTalkPlanarDistanceTestAccess& operator=(const FAethervaleTalkPlanarDistanceTestAccess&) = delete;

	~FAethervaleTalkPlanarDistanceTestAccess()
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

	bool Setup(const TCHAR* Name, const TCHAR* Kind, const TCHAR* Archetype, int64 Id = 900203)
	{
		if (!World)
		{
			return false;
		}
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		PC = World->SpawnActor<AAethervalePlayerController>(
			AAethervalePlayerController::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		Player = World->SpawnActor<AAethervalePlayerCharacter>(
			AAethervalePlayerCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		Npc = World->SpawnActor<AAethervaleRemoteCharacter>(
			AAethervaleRemoteCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		if (!PC || !Player || !Npc || !Npc->GetCharacterRig())
		{
			return false;
		}
		FAethervaleEntityState State;
		State.EntityId = Id;
		State.Name = Name;
		State.EntityKind = Kind;
		State.Archetype = Archetype;
		State.Hp = 100;
		State.MaxHp = 100;
		State.WirePosition = Origin;
		Npc->GetCharacterRig()->SetForceProceduralRig(true);
		Npc->InitEntity(State);
		Player->ResetAuthoritativeState(Origin, 0.0);
		PC->Possess(Player);
		PC->RemoteEntities.Add(Id, Npc);

		const FString Layout = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"), TEXT("TalkRange203Layout.json"));
		Hud = SNew(SAethervaleZoneChatWidget).LayoutFilePath(Layout);
		PC->ZoneChatWidget = Hud;
		return true;
	}

	void MovePlayer(const FVector& Offset)
	{
		Player->ResetAuthoritativeState(Origin + Offset, 0.0);
	}

	void OpenDialog(bool bVendor)
	{
		MovePlayer(FVector::ZeroVector);
		PC->EndNpcInteraction();
		Hud->CloseQuestDialog();
		Hud->CloseVendorPanel();
		PC->BeginNpcInteraction(Npc);
		if (bVendor)
		{
			FAethervaleVendorCatalogData Catalog;
			Catalog.NpcEntityId = Npc->GetEntityId();
			Catalog.NpcName = Npc->GetDisplayName();
			Hud->OpenVendorPanel(Catalog);
		}
		else
		{
			Hud->OpenQuestDialog(Npc->GetEntityId(), Npc->GetDisplayName());
		}
		PC->UpdateNpcInteraction();
		PC->UpdateNpcTalkGestures();
	}

	bool RunDialogTest(FAutomationTestBase& Test, bool bVendor)
	{
		const bool bReady = bVendor
			? Setup(TEXT("Merchant Mara"), TEXT("npc"), TEXT("vendor"))
			: Setup(TEXT("Captain Aldric"), TEXT("npc"), TEXT("quest_giver"));
		if (!Test.TestTrue(TEXT("Test actors spawned"), bReady))
		{
			return false;
		}
		const FString What = bVendor ? TEXT("Vendor window") : TEXT("Quest dialog");
		for (const double Sign : { 1.0, -1.0 })
		{
			OpenDialog(bVendor);
			auto IsOpen = [&]() { return bVendor ? Hud->IsVendorPanelOpen() : Hud->IsQuestDialogOpen(); };
			Test.TestTrue(What + TEXT(" is open beside the NPC"), IsOpen());

			auto Walk = [&](const FVector& Offset)
			{
				MovePlayer(Offset);
				PC->UpdateNpcInteraction();
				PC->UpdateNpcTalkGestures();
			};

			Walk(FVector(0.0, 0.0, Sign * 5.0));
			Test.TestTrue(What + TEXT(" stays open exactly 5 m along Z only"), IsOpen());
			Test.TestEqual(What + TEXT(": interaction remains at 5 m"), PC->InteractingNpcId, Npc->GetEntityId());

			Walk(FVector(0.0, Sign * 8.0, 0.0));
			Test.TestTrue(What + TEXT(" ignores height difference"), IsOpen());

			Walk(FVector(0.0, 0.0, Sign * 6.0));
			Test.TestFalse(What + TEXT(" closes 6 m along Z only"), IsOpen());
			Test.TestEqual(What + TEXT(": interaction ends 6 m along Z only"), PC->InteractingNpcId, static_cast<int64>(0));
			Test.TestFalse(What + TEXT(": NPC stops talking out of range"), Npc->GetCharacterRig()->IsTalkingEngaged());
			Test.TestFalse(What + TEXT(": NPC turns back out of range"), Npc->GetCharacterRig()->IsFacingTarget());
		}
		return true;
	}

	bool RunLyraTest(FAutomationTestBase& Test)
	{
		if (!Test.TestTrue(TEXT("Test actors spawned"),
			Setup(TEXT("Ranger Lyra"), TEXT("npc"), TEXT("quest_giver"), aethervale::lyra::kLyraEntityId)))
		{
			return false;
		}
		FAethervaleLyraFeature::SetOverrideForTests(1);
		TArray<FString> Lines;
		PC->GetLyraClient()->OnChatSubmitted(TEXT("/talk hello"), true, 1.0, Lines);
		UAethervaleCharacterRigComponent* Rig = Npc->GetCharacterRig();
		Test.TestTrue(TEXT("Lyra is waiting to reply"), PC->GetLyraClient()->GetConversation().IsWaiting());

		auto Check = [&](const FVector& Offset, bool bExpected, const FString& Label)
		{
			MovePlayer(Offset);
			PC->UpdateNpcTalkGestures();
			Test.TestEqual(Label + TEXT(": talking"), Rig->IsTalkingEngaged(), bExpected);
			Test.TestEqual(Label + TEXT(": facing"), Rig->IsFacingTarget(), bExpected);
		};
		for (const double Sign : { 1.0, -1.0 })
		{
			Check(FVector(0.0, 0.0, Sign * 5.0), true, TEXT("Lyra at 5 m along Z"));
			Check(FVector(0.0, 0.0, Sign * 6.0), false, TEXT("Lyra at dx=0, dz=6"));
			Check(FVector(0.0, Sign * 8.0, 0.0), true, TEXT("Lyra, height difference only"));
		}
		FAethervaleLyraFeature::SetOverrideForTests(-1);
		return true;
	}

	bool RunActionBarTest(FAutomationTestBase& Test)
	{
		if (!Test.TestTrue(TEXT("Test actors spawned"), Setup(TEXT("Training Wolf"), TEXT("mob"), TEXT("wolf"))))
		{
			return false;
		}
		PC->LocalSelfState.Resource = 100;
		PC->CurrentTargetId = Npc->GetEntityId();
		aethervale::FAbilitySpec Targeted;
		Targeted.id = "test_targeted";
		Targeted.display_name = "Targeted";
		Targeted.requires_target = true;
		aethervale::FAbilitySpec Untargeted;
		Untargeted.id = "test_self";
		Untargeted.display_name = "Self";
		Untargeted.requires_target = false;
		PC->ClassAbilities = { Targeted, Untargeted };

		struct FClassCase
		{
			const TCHAR* ClassId;
			double Range;
			double Far;
		};
		const FClassCase Classes[] = {
			{ TEXT("warrior"), 4.5, 6.0 },
			{ TEXT("mage"), 22.0, 23.0 },
		};
		for (const FClassCase& C : Classes)
		{
			PC->LocalSelfState.ClassId = C.ClassId;
			for (const double Sign : { 1.0, -1.0 })
			{
				struct FOffsetCase
				{
					FVector Offset;
					bool bOutOfRange;
				};
				const FOffsetCase Offsets[] = {
					{ FVector(0.0, 0.0, Sign * C.Range), false },
					{ FVector(0.0, Sign * 30.0, 0.0), false },
					{ FVector(0.0, 0.0, Sign * C.Far), true },
					{ FVector::ZeroVector, false },
				};
				for (const FOffsetCase& O : Offsets)
				{
					MovePlayer(O.Offset);
					if (!Hud->ActionBarWidget.IsValid())
					{
						Test.AddError(TEXT("Action bar missing"));
						return false;
					}
					Hud->ActionBarWidget->UpdateSlots({});
					PC->RefreshInWorldHud();
					const auto& Slots = Hud->ActionBarWidget->Slots;
					if (!Test.TestTrue(TEXT("Action bar has two slots"),
						Slots.IsValidIndex(0) && Slots[0].IsValid() && Slots.IsValidIndex(1) && Slots[1].IsValid()))
					{
						return false;
					}
					const FString Label = FString::Printf(TEXT("%s target offset from player (%.1f, %.1f, %.1f)"),
						C.ClassId, -O.Offset.X, -O.Offset.Y, -O.Offset.Z);
					Test.TestTrue(Label + TEXT(": slot assigned"), Slots[0]->View.bAssigned);
					Test.TestEqual(Label + TEXT(": out-of-range tint"), Slots[0]->View.bOutOfRange, O.bOutOfRange);
					Test.TestFalse(Label + TEXT(": untargeted ability is never out of range"), Slots[1]->View.bOutOfRange);
				}
			}
		}
		return true;
	}
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleQuestDialogRangeAlongZTest, "Aethervale.TalkRange.QuestDialogAlongZ",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleQuestDialogRangeAlongZTest::RunTest(const FString& Parameters)
{
	FAethervaleTalkPlanarDistanceTestAccess F;
	return F.RunDialogTest(*this, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleVendorWindowRangeAlongZTest, "Aethervale.TalkRange.VendorWindowAlongZ",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleVendorWindowRangeAlongZTest::RunTest(const FString& Parameters)
{
	FAethervaleTalkPlanarDistanceTestAccess F;
	return F.RunDialogTest(*this, true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLyraTalkRangeAlongZTest, "Aethervale.TalkRange.LyraAlongZ",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLyraTalkRangeAlongZTest::RunTest(const FString& Parameters)
{
	FAethervaleTalkPlanarDistanceTestAccess F;
	return F.RunLyraTest(*this);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleActionBarTintAlongZTest, "Aethervale.TalkRange.ActionBarAlongZ",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleActionBarTintAlongZTest::RunTest(const FString& Parameters)
{
	FAethervaleTalkPlanarDistanceTestAccess F;
	return F.RunActionBarTest(*this);
}

#endif // WITH_DEV_AUTOMATION_TESTS
