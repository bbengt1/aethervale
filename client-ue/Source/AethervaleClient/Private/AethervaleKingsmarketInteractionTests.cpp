#include "Misc/AutomationTest.h"

#include "AethervaleCharacterRigComponent.h"
#include "AethervaleKingsmarket.h"
#include "AethervalePlayerCharacter.h"
#include "AethervalePlayerController.h"
#include "AethervaleRemoteCharacter.h"
#include "AethervaleSlateWidgets.h"
#include "AethervaleZonePropsActor.h"
#include "AethervaleCoords.h"
#include "Engine/World.h"
#include "UI/AethervaleVendorWidget.h"
#include "UI/AethervaleWorldMapLayout.h"

#if WITH_DEV_AUTOMATION_TESTS

struct FAethervaleKingsmarketInteractionTestAccess
{
	UWorld* World = nullptr;
	AAethervalePlayerController* PC = nullptr;
	AAethervalePlayerCharacter* Player = nullptr;
	TSharedPtr<SAethervaleZoneChatWidget> Hud;

	FAethervaleKingsmarketInteractionTestAccess()
	{
		World = UWorld::CreateWorld(EWorldType::Game, false);
		if (!World) { return; }
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		PC = World->SpawnActor<AAethervalePlayerController>(
			AAethervalePlayerController::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		Player = World->SpawnActor<AAethervalePlayerCharacter>(
			AAethervalePlayerCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		if (!PC || !Player) { return; }
		PC->SetPawn(Player);
		Hud = SNew(SAethervaleZoneChatWidget);
		PC->ZoneChatWidget = Hud;
	}

	~FAethervaleKingsmarketInteractionTestAccess()
	{
		if (PC)
		{
			PC->ZoneChatWidget.Reset();
			PC->SetPawn(nullptr);
		}
		Hud.Reset();
		if (World) { World->DestroyWorld(false); }
	}
	FAethervaleKingsmarketInteractionTestAccess(const FAethervaleKingsmarketInteractionTestAccess&) = delete;
	FAethervaleKingsmarketInteractionTestAccess& operator=(const FAethervaleKingsmarketInteractionTestAccess&) = delete;

	bool IsReady() const { return World && PC && Player && Hud.IsValid(); }

	void Clear()
	{
		PC->ClearPortalTarget();
		PC->SelectTargetById(0);
	}

	bool Portals(FAutomationTestBase& Test)
	{
		AAethervaleZonePropsActor* Props = World->SpawnActor<AAethervaleZonePropsActor>();
		if (!Test.TestNotNull(TEXT("Props spawned"), Props)) { return false; }
		Test.TestEqual(TEXT("Zone 1 portal to Kingsmarket"), FAethervaleKingsmarket::GetZonePortals(1)[1].Id, FString(TEXT("portal_z1_to_z3")));
		Test.TestTrue(TEXT("Zone 1 Kingsmarket portal at (-61, -52)"),
			FAethervaleKingsmarket::GetZonePortals(1)[1].WireXZ.Equals(FVector2D(-61.0, -52.0), 0.001));

		const TCHAR* Destinations[3][2] = {
			{ TEXT("Ashenwood Hollow"), TEXT("Kingsmarket") },
			{ TEXT("Aethervale Meadow"), TEXT("Kingsmarket") },
			{ TEXT("Aethervale Meadow"), TEXT("Ashenwood Hollow") },
		};
		for (int32 Zone = 1; Zone <= 3; ++Zone)
		{
			PC->ActiveZoneId = Zone;
			Test.TestTrue(TEXT("Zone props build"), Props->SetZoneId(Zone));
			const TArray<FAethervaleTownPortal>& Portals = FAethervaleKingsmarket::GetZonePortals(Zone);
			if (!Test.TestEqual(TEXT("Two portals per zone"), Portals.Num(), 2)) { return false; }
			for (int32 i = 0; i < 2; ++i)
			{
				const FString What = Portals[i].Id;
				const FVector2D At = Portals[i].WireXZ;
				Clear();

				Player->ResetAuthoritativeState(FVector(At.X, 0.0, At.Y + 5.5), 0.0);
				PC->HandleLootNearby();
				Test.TestFalse(What + TEXT(": nothing selected beyond 5 m"), PC->bPortalTargeted);

				Player->ResetAuthoritativeState(FVector(At.X, 8.0, At.Y + 1.0), 0.0);
				PC->UpdateNpcInteraction();
				Test.TestFalse(What + TEXT(": proximity does not select"), PC->bPortalTargeted);
				Test.TestTrue(What + TEXT(": no prompt before selection"), PC->BuildCurrentInteractionPrompt().IsEmpty());

				PC->HandleLootNearby();
				Test.TestTrue(What + TEXT(": first press selects"), PC->bPortalTargeted);
				Test.TestEqual(What + TEXT(": selected portal"), PC->GetSelectedPortal().Id, Portals[i].Id);
				Test.TestEqual(What + TEXT(": selected prompt"), PC->BuildCurrentInteractionPrompt(),
					FString::Printf(TEXT("[E] Enter Runestone Portal -> %s"), Destinations[Zone - 1][i]));
				Test.TestTrue(What + TEXT(": planar distance ignores height"), FMath::Abs(PC->DistanceToPortalMeters() - 1.0) < 0.01);

				const FBox Bounds = Props->GetPortalPickBounds(i);
				Test.TestTrue(What + TEXT(": has pick bounds"), Bounds.IsValid != 0);
				if (Bounds.IsValid)
				{
					const FVector Center = Bounds.GetCenter();
					const aethervale::WireVec3 W = aethervale::FAethervaleCoords::UnrealToWirePos({ Center.X, Center.Y, Center.Z });
					Test.TestTrue(What + TEXT(": pick bounds are at this portal"), FVector2D(W.x, W.z).Equals(At, 0.5));
				}

				Player->ResetAuthoritativeState(FVector(At.X, 0.0, At.Y + 4.7), 0.0);
				Test.TestTrue(What + TEXT(": outside use range along Z"), PC->DistanceToPortalMeters() > 4.5);
			}
		}
		Clear();
		Test.TestTrue(TEXT("Clearing removes the prompt"), PC->BuildCurrentInteractionPrompt().IsEmpty());
		return true;
	}

	bool Vendors(FAutomationTestBase& Test)
	{
		PC->ActiveZoneId = 3;
		for (int64 Id = 1000200; Id <= 1000207; ++Id)
		{
			const bool bAuctioneer = Id == FAethervaleVendorWindowState::AuctioneerEntityId;
			const FString What = FString::Printf(TEXT("NPC %lld"), Id);
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			AAethervaleRemoteCharacter* Npc = World->SpawnActor<AAethervaleRemoteCharacter>(
				AAethervaleRemoteCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
			if (!Test.TestNotNull(What, Npc)) { return false; }
			if (UAethervaleCharacterRigComponent* Rig = Npc->GetCharacterRig()) { Rig->SetForceProceduralRig(true); }
			FAethervaleEntityState State;
			State.EntityId = Id;
			State.Name = bAuctioneer ? TEXT("Aldous Goldquill") : TEXT("Kingsmarket Vendor");
			State.EntityKind = TEXT("npc");
			State.Archetype = bAuctioneer ? TEXT("guard") : TEXT("vendor");
			State.WirePosition = FVector(30.0, 0.0, 30.0);
			State.Hp = 100;
			State.MaxHp = 100;
			Npc->InitEntity(State);
			PC->RemoteEntities.Add(Id, Npc);

			Clear();
			Player->ResetAuthoritativeState(FVector(30.0, 0.0, 32.0), 0.0);
			PC->UpdateNpcInteraction();
			Test.TestEqual(What + TEXT(": proximity selects nothing"), PC->CurrentTargetId, static_cast<int64>(0));
			Test.TestTrue(What + TEXT(": no proximity prompt"), PC->BuildCurrentInteractionPrompt().IsEmpty());

			PC->HandleLootNearby();
			Test.TestEqual(What + TEXT(": first press selects"), PC->CurrentTargetId, Id);
			Test.TestEqual(What + TEXT(": first press does not interact"), PC->InteractingNpcId, static_cast<int64>(0));
			Test.TestEqual(What + TEXT(": prompt"), PC->BuildCurrentInteractionPrompt(),
				bAuctioneer ? FString(TEXT("[E] Browse the Auction House (Aldous Goldquill)")) : FString(TEXT("[E] Browse Kingsmarket Vendor")));

			PC->HandleLootNearby();
			if (bAuctioneer)
			{
				Test.TestEqual(TEXT("Auctioneer line"),
					FAethervaleVendorWindowState::PlaceholderLine(Id, State.Name),
					FString(TEXT("Aldous Goldquill: The Auction House opens soon.")));
				Test.TestFalse(TEXT("Auctioneer opens no vendor window"), Hud->IsVendorPanelOpen());
				Test.TestTrue(TEXT("Auctioneer opens the Auction House (#219)"), Hud->IsAuctionHouseOpen());
			}
			else
			{
				Test.TestEqual(What + TEXT(": second press starts interaction"), PC->InteractingNpcId, Id);
				FAethervaleVendorCatalogData Catalog;
				Catalog.NpcEntityId = Id;
				Catalog.NpcName = State.Name;
				PC->OnNetVendorCatalog(Catalog);
				Test.TestTrue(What + TEXT(": shared vendor window opens"), Hud->IsVendorPanelOpen());
				Player->ResetAuthoritativeState(FVector(30.0, 0.0, 36.0), 0.0);
				PC->UpdateNpcInteraction();
				Test.TestFalse(What + TEXT(": walking away closes the window"), Hud->IsVendorPanelOpen());
				Test.TestEqual(What + TEXT(": walking away ends the interaction"), PC->InteractingNpcId, static_cast<int64>(0));
			}
			Clear();
			PC->RemoteEntities.Remove(Id);
			Npc->Destroy();
		}
		return true;
	}
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKingsmarketPortalTargetingTest, "Aethervale.Kingsmarket.PortalTargeting",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleKingsmarketPortalTargetingTest::RunTest(const FString& Parameters)
{
	FAethervaleKingsmarketInteractionTestAccess F;
	return TestTrue(TEXT("Test world is ready"), F.IsReady()) && F.Portals(*this);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKingsmarketVendorInteractionTest, "Aethervale.Kingsmarket.VendorInteraction",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleKingsmarketVendorInteractionTest::RunTest(const FString& Parameters)
{
	FAethervaleKingsmarketInteractionTestAccess F;
	return TestTrue(TEXT("Test world is ready"), F.IsReady()) && F.Vendors(*this);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleKingsmarketWorldMapTest, "Aethervale.Kingsmarket.WorldMapOrigin",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleKingsmarketWorldMapTest::RunTest(const FString& Parameters)
{
	const FString Dir = FAethervaleWorldMapData::FindTerrainDirectory();
	const TArray<FAethervaleWorldZone> Zones = FAethervaleWorldMapData::LoadZonesFromDirectory(Dir);
	const FAethervaleWorldZone* City = Zones.FindByPredicate([](const FAethervaleWorldZone& Z) { return Z.ZoneId == 3; });
	if (!TestNotNull(TEXT("World map loads Zone 3"), City)) { return false; }
	TestEqual(TEXT("Zone 3 name"), City->Name, FString(TEXT("Kingsmarket")));
	TestTrue(TEXT("Zone 3 has a world origin"), City->bHasWorldOrigin);
	TestTrue(TEXT("Zone 3 world origin is [120, -240]"), City->WorldOrigin.Equals(FVector2D(120.0, -240.0), 0.001));
	const FAethervaleWorldMapLayout Layout = FAethervaleWorldMapData::BuildLayout(Zones, 3, FVector2D(1200.0, 800.0));
	const FAethervaleWorldZoneRect* Rect = Layout.FindZoneRect(3);
	if (TestNotNull(TEXT("Zone 3 is drawn"), Rect))
	{
		TestTrue(TEXT("Zone 3 is the current zone"), Rect->bIsCurrentZone);
	}
	FVector2D Marker;
	TestTrue(TEXT("Player marker in Zone 3"), FAethervaleWorldMapData::ComputePlayerMarker(Zones, Layout, 3, FVector2D(0.0, 60.0), Marker));
	return true;
}

#endif
