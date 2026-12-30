#include "AethervalePlayerController.h"

#include "AethervaleCharacterRigComponent.h"
#include "AethervalePlayerCharacter.h"
#include "AethervaleRemoteCharacter.h"
#include "AethervaleSlateWidgets.h"
#include "UI/AethervaleVendorWidget.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

struct FAethervaleVendorCatalogTestFixture
{
	static constexpr int64 VendorId = 1000200;
	static constexpr int64 OtherVendorId = 1000201;
	static constexpr int64 QuestNpcId = 1000202;

	UWorld* World = nullptr;
	AAethervalePlayerController* PC = nullptr;
	AAethervalePlayerCharacter* Player = nullptr;
	AAethervaleRemoteCharacter* Vendor = nullptr;
	AAethervaleRemoteCharacter* OtherVendor = nullptr;
	AAethervaleRemoteCharacter* QuestNpc = nullptr;
	TSharedPtr<SAethervaleZoneChatWidget> Hud;
	const FVector VendorWire = FVector(-42.0, 0.0, -14.0);

	FAethervaleVendorCatalogTestFixture()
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
		if (!PC || !Player)
		{
			return;
		}
		PC->SetPawn(Player);
		MovePlayer(FVector::ZeroVector);
		Hud = SNew(SAethervaleZoneChatWidget);
		PC->ZoneChatWidget = Hud;
		Vendor = SpawnNpc(VendorId, TEXT("vendor"));
		OtherVendor = SpawnNpc(OtherVendorId, TEXT("vendor"));
		QuestNpc = SpawnNpc(QuestNpcId, TEXT("quest_giver"));
	}

	~FAethervaleVendorCatalogTestFixture()
	{
		if (PC)
		{
			PC->ZoneChatWidget.Reset();
			PC->SetPawn(nullptr);
		}
		Hud.Reset();
		if (World)
		{
			World->DestroyWorld(false);
		}
	}

	FAethervaleVendorCatalogTestFixture(const FAethervaleVendorCatalogTestFixture&) = delete;
	FAethervaleVendorCatalogTestFixture& operator=(const FAethervaleVendorCatalogTestFixture&) = delete;

	bool IsReady() const
	{
		return World && PC && Player && Hud.IsValid() && Vendor && OtherVendor && QuestNpc;
	}

	AAethervaleRemoteCharacter* SpawnNpc(int64 Id, const TCHAR* Archetype)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AAethervaleRemoteCharacter* Npc = World->SpawnActor<AAethervaleRemoteCharacter>(
			AAethervaleRemoteCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		if (Npc)
		{
			if (UAethervaleCharacterRigComponent* Rig = Npc->GetCharacterRig())
			{
				Rig->SetForceProceduralRig(true);
			}
			FAethervaleEntityState State;
			State.EntityId = Id;
			State.Name = TEXT("Test NPC");
			State.EntityKind = TEXT("npc");
			State.Archetype = Archetype;
			State.WirePosition = VendorWire;
			State.Hp = 100;
			State.MaxHp = 100;
			Npc->InitEntity(State);
			PC->RemoteEntities.Add(Id, Npc);
		}
		return Npc;
	}

	void MovePlayer(const FVector& Offset)
	{
		Player->ResetAuthoritativeState(VendorWire + Offset, 0.0);
	}

	void Begin(AAethervaleRemoteCharacter* Npc)
	{
		PC->BeginNpcInteraction(Npc);
		PC->PendingVendorCatalogNpcId = Npc->GetEntityId();
	}

	void BeginWithoutRequest(AAethervaleRemoteCharacter* Npc)
	{
		PC->BeginNpcInteraction(Npc);
	}

	void End()
	{
		PC->EndNpcInteraction();
	}

	void Update()
	{
		PC->UpdateNpcInteraction();
	}

	int64 ActiveNpc() const
	{
		return PC->InteractingNpcId;
	}

	int64 PendingNpc() const
	{
		return PC->PendingVendorCatalogNpcId;
	}

	void SetPendingRefresh(int64 Id)
	{
		PC->PendingVendorRefreshNpcId = Id;
	}

	void Deliver(int64 Id = VendorId)
	{
		FAethervaleVendorCatalogData Catalog;
		Catalog.NpcEntityId = Id;
		Catalog.NpcName = TEXT("Test Vendor");
		FAethervaleVendorItem Item;
		Item.ItemId = TEXT("iron_broadsword");
		Item.BuyPrice = 30;
		Item.SellPrice = 12;
		Catalog.Items.Add(Item);
		PC->OnNetVendorCatalog(Catalog);
	}

	bool IsWindowOpen() const
	{
		return Hud->IsVendorPanelOpen()
			|| (Hud->GetVendorWindow().IsValid() && Hud->GetVendorWindow()->GetState().IsOpen());
	}
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleVendorLateCatalogTest, "Aethervale.UI.Vendor.LateCatalogAfterInteractionEnded",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleVendorLateCatalogTest::RunTest(const FString& Parameters)
{
	FAethervaleVendorCatalogTestFixture F;
	if (!TestTrue(TEXT("Vendor test world is ready"), F.IsReady()))
	{
		return false;
	}
	using Fixture = FAethervaleVendorCatalogTestFixture;

	// An unsolicited catalog without any interaction is ignored.
	F.Deliver();
	TestFalse(TEXT("No window without an interaction"), F.IsWindowOpen());

	// The interaction ends before the catalog arrives.
	F.Begin(F.Vendor);
	F.End();
	F.Deliver();
	TestFalse(TEXT("Late catalog after ending the interaction stays closed"), F.IsWindowOpen());
	TestEqual(TEXT("Pending request cleared"), F.PendingNpc(), static_cast<int64>(0));

	// Walking 6 m away along Z ends the interaction on the next update.
	F.Begin(F.Vendor);
	F.MovePlayer(FVector(0.0, 0.0, 6.0));
	F.Update();
	TestEqual(TEXT("Walking away ends the interaction"), F.ActiveNpc(), static_cast<int64>(0));
	F.Deliver();
	TestFalse(TEXT("Late catalog after walking away stays closed"), F.IsWindowOpen());

	// The catalog arrives after walking away but before the next update.
	F.MovePlayer(FVector::ZeroVector);
	F.Begin(F.Vendor);
	F.MovePlayer(FVector(0.0, 0.0, 6.0));
	F.Deliver();
	TestFalse(TEXT("Catalog arriving out of range before a tick stays closed"), F.IsWindowOpen());
	TestEqual(TEXT("Out-of-range catalog ends the interaction"), F.ActiveNpc(), static_cast<int64>(0));
	F.MovePlayer(FVector::ZeroVector);

	// Switching to a quest giver: the old catalog must not replace the quest dialog.
	F.Begin(F.Vendor);
	F.Hud->OpenQuestDialog(Fixture::QuestNpcId, TEXT("Test Quest Giver"));
	F.BeginWithoutRequest(F.QuestNpc);
	F.Deliver();
	TestFalse(TEXT("Old catalog does not open over another NPC"), F.IsWindowOpen());
	TestTrue(TEXT("Quest dialog remains open"), F.Hud->IsQuestDialogOpen());
	TestEqual(TEXT("Still interacting with the quest giver"), F.ActiveNpc(), Fixture::QuestNpcId);

	// Switching to another vendor: the old catalog is ignored and the new request stays pending.
	F.Hud->CloseQuestDialog();
	F.Begin(F.OtherVendor);
	F.Deliver(Fixture::VendorId);
	TestFalse(TEXT("Different vendor's catalog stays closed"), F.IsWindowOpen());
	TestEqual(TEXT("New vendor's request remains pending"), F.PendingNpc(), Fixture::OtherVendorId);

	// A late refresh after closing the vendor window must not reopen it.
	F.Deliver(Fixture::OtherVendorId);
	TestTrue(TEXT("Current vendor's catalog opens"), F.Hud->IsVendorPanelOpen());
	F.Update();
	F.SetPendingRefresh(Fixture::OtherVendorId);
	F.Hud->CloseVendorPanel();
	F.Deliver(Fixture::OtherVendorId);
	TestFalse(TEXT("Late refresh does not reopen a closed window"), F.IsWindowOpen());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleVendorActiveCatalogTest, "Aethervale.UI.Vendor.CatalogDuringActiveInteraction",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleVendorActiveCatalogTest::RunTest(const FString& Parameters)
{
	FAethervaleVendorCatalogTestFixture F;
	if (!TestTrue(TEXT("Vendor test world is ready"), F.IsReady()))
	{
		return false;
	}
	using Fixture = FAethervaleVendorCatalogTestFixture;
	TestFalse(TEXT("Initially closed"), F.IsWindowOpen());

	// Exactly 5 m on the ground plane is in range; height does not count.
	F.MovePlayer(FVector(0.0, 8.0, 5.0));
	F.Begin(F.Vendor);
	F.Update();
	F.Deliver();
	TestTrue(TEXT("Catalog opens the vendor window during an active interaction"), F.Hud->IsVendorPanelOpen());
	if (TestTrue(TEXT("Vendor window exists"), F.Hud->GetVendorWindow().IsValid()))
	{
		TestTrue(TEXT("Vendor window state is open"), F.Hud->GetVendorWindow()->GetState().IsOpen());
		TestEqual(TEXT("Window belongs to the active vendor"),
			F.Hud->GetVendorWindow()->GetState().GetNpcEntityId(), Fixture::VendorId);
	}
	TestEqual(TEXT("Interaction remains active"), F.ActiveNpc(), Fixture::VendorId);

	// Refreshing stock keeps the active window open.
	F.Update();
	F.SetPendingRefresh(Fixture::VendorId);
	F.Deliver();
	TestTrue(TEXT("Refresh keeps the active window open"), F.Hud->IsVendorPanelOpen());

	// A stale catalog from another vendor does not replace the active one.
	F.Deliver(Fixture::OtherVendorId);
	TestTrue(TEXT("Active window remains open"), F.Hud->IsVendorPanelOpen());
	if (F.Hud->GetVendorWindow().IsValid())
	{
		TestEqual(TEXT("Stale catalog does not replace the active vendor"),
			F.Hud->GetVendorWindow()->GetState().GetNpcEntityId(), Fixture::VendorId);
	}
	return true;
}

#endif
