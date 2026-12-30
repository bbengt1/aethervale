#include "Misc/AutomationTest.h"

#include "AethervaleCollision.h"
#include "AethervaleKingsmarket.h"
#include "AethervaleLootActor.h"
#include "AethervalePlayerCharacter.h"
#include "AethervalePlayerController.h"
#include "AethervaleSlateWidgets.h"
#include "AethervaleWorldObjectActor.h"
#include "Engine/World.h"
#include "UI/AethervaleChatPanel.h"

#include <vector>

#if WITH_DEV_AUTOMATION_TESTS

struct FAethervaleLosParityTestAccess
{
	UWorld* World = nullptr;
	AAethervalePlayerController* PC = nullptr;
	AAethervalePlayerCharacter* Player = nullptr;
	TSharedPtr<SAethervaleZoneChatWidget> Hud;
	FVector2D Portal = FVector2D::ZeroVector;

	// Gate and seat tests use a point away from every portal.
	FVector2D Origin() const { return Portal + FVector2D(10.0, 0.0); }

	FAethervaleLosParityTestAccess()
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
		PC->ActiveZoneId = 1;
		PC->LocalEntityId = 1;
		Portal = FAethervaleKingsmarket::GetZonePortals(1)[0].WireXZ;
		Hud = SNew(SAethervaleZoneChatWidget);
		PC->ZoneChatWidget = Hud;
		Player->GetCollisionWorld().Clear();
	}

	~FAethervaleLosParityTestAccess()
	{
		if (PC)
		{
			PC->ZoneChatWidget.Reset();
			PC->SetPawn(nullptr);
		}
		Hud.Reset();
		if (World) { World->DestroyWorld(false); }
	}
	FAethervaleLosParityTestAccess(const FAethervaleLosParityTestAccess&) = delete;
	FAethervaleLosParityTestAccess& operator=(const FAethervaleLosParityTestAccess&) = delete;

	bool IsReady() const { return World && PC && Player && Hud.IsValid(); }

	void Move(const FVector2D& P)
	{
		Player->ResetAuthoritativeState(FVector(P.X, 0.0, P.Y), 0.0);
	}

	static aethervale::FCollider Box(const FVector2D& P, double HalfW, double HalfD, int64 ObjectId = 0, bool bBlocks = true)
	{
		aethervale::FCollider C = aethervale::FCollider::MakeObb("los_test", P.X, P.Y, HalfW, HalfD, 0.0, -1.0, 4.0);
		C.blocks_los = bBlocks;
		if (ObjectId != 0)
		{
			C.has_world_object = true;
			C.world_object_id = static_cast<uint64_t>(ObjectId);
		}
		return C;
	}

	void Walls(std::vector<aethervale::FCollider> Colliders)
	{
		Player->GetCollisionWorld().SetColliders(std::move(Colliders));
	}

	AAethervaleWorldObjectActor* AddObject(int64 Id, const TCHAR* Kind, const FVector2D& P)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AAethervaleWorldObjectActor* Obj = World->SpawnActor<AAethervaleWorldObjectActor>(
			AAethervaleWorldObjectActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		FAethervaleWorldObjectEntry E;
		E.ObjectId = Id;
		E.Kind = Kind;
		E.Name = FString::Printf(TEXT("Object %lld"), Id);
		E.State = E.Kind == TEXT("door") ? TEXT("closed") : TEXT("ready");
		E.WirePosition = FVector(P.X, 0.0, P.Y);
		Obj->InitWorldObject(E);
		PC->WorldObjectActors.Add(Id, Obj);
		return Obj;
	}

	void AddLoot(int64 Id, const FVector2D& P)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AAethervaleLootActor* Loot = World->SpawnActor<AAethervaleLootActor>(
			AAethervaleLootActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		FAethervaleLootDropData Drop;
		Drop.LootId = Id;
		Drop.Gold = 5;
		Drop.WirePosition = FVector(P.X, 0.0, P.Y);
		Loot->InitLootDrop(Drop);
		PC->LootActors.Add(Id, Loot);
	}

	int32 BlockedMessages() const
	{
		int32 Count = 0;
		const TSharedPtr<SAethervaleChatPanel> Chat = Hud->GetChatPanel();
		if (Chat.IsValid())
		{
			for (int32 i = 0; i < Chat->GetTotalLineCount(); ++i)
			{
				if (Chat->GetHistoryLine(i).Contains(TEXT("line of sight blocked"))) { ++Count; }
			}
		}
		return Count;
	}

	bool Picks(EAethervaleFocusKind ExpectedKind, int64 ExpectedId) const
	{
		EAethervaleFocusKind Kind = EAethervaleFocusKind::None;
		int64 Id = 0;
		const bool bFound = PC->FindNearestUsableWithin(5.0, Kind, Id);
		if (ExpectedKind == EAethervaleFocusKind::None) { return !bFound; }
		return bFound && Kind == ExpectedKind && Id == ExpectedId;
	}

	void Gates(FAutomationTestBase& T)
	{
		const FVector2D O = Origin();
		const int64 A = 3000004;
		const int64 B = 3000005;
		Move(O + FVector2D(-2.5, 0.0));
		AAethervaleWorldObjectActor* GateA = AddObject(A, TEXT("door"), O);

		const aethervale::FCollider Own = Box(O, 0.1, 1.0, A);
		const aethervale::FCollider Other = Box(O + FVector2D(-1.0, 0.0), 0.1, 1.0, B);

		Walls({Own});
		PC->SelectWorldObjectTarget(A);
		T.TestEqual(TEXT("Gate prompt shows through its own closed leaf"), PC->BuildCurrentInteractionPrompt(),
			FString(TEXT("[E] Open Object 3000004")));
		T.TestTrue(TEXT("Nearest picker selects the gate through its own leaf"), Picks(EAethervaleFocusKind::WorldObject, A));
		int32 Before = BlockedMessages();
		PC->ApplyWorldObjectInteractDecision(GateA, aethervale::interaction::EInteractDecision::Interact);
		T.TestEqual(TEXT("Using a gate through its own leaf is allowed"), BlockedMessages(), Before);
		PC->HandleLootNearby();
		T.TestEqual(TEXT("E uses a gate through its own leaf"), BlockedMessages(), Before);

		Walls({Own, Other});
		T.TestTrue(TEXT("Nearest picker finds nothing through the other gate"), Picks(EAethervaleFocusKind::None, 0));
		AddObject(B, TEXT("door"), O + FVector2D(-1.0, 0.0));
		T.TestFalse(TEXT("Another gate's closed leaf blocks"), PC->HasWorldObjectLineOfSight(GateA));
		PC->SelectWorldObjectTarget(A);
		T.TestTrue(TEXT("No prompt through another gate's closed leaf"), PC->BuildCurrentInteractionPrompt().IsEmpty());
		T.TestTrue(TEXT("Nearest picker skips the farther gate and selects the nearer one"),
			Picks(EAethervaleFocusKind::WorldObject, B));

		Before = BlockedMessages();
		PC->ApplyWorldObjectInteractDecision(GateA, aethervale::interaction::EInteractDecision::Interact);
		T.TestEqual(TEXT("Right-click interaction through another gate is refused"), BlockedMessages(), Before + 1);

		// An unlinked collider and a collider with the same source still block.
		aethervale::FCollider Unlinked = Box(O, 0.1, 1.0);
		Unlinked.world_object_id = static_cast<uint64_t>(A);
		Walls({Own, Unlinked});
		T.TestFalse(TEXT("An unlinked collider is not ignored"), PC->HasWorldObjectLineOfSight(GateA));

		Walls({Own, Other});
		FAethervaleWorldObjectEntry OpenB = PC->WorldObjectActors[B]->GetObjectEntry();
		OpenB.State = TEXT("open");
		Player->ApplyWorldObjectCollision(OpenB);
		T.TestFalse(TEXT("Opening the other gate clears the line of sight"), PC->BuildCurrentInteractionPrompt().IsEmpty());

		// The real Zone 1 sanctuary gate.
		T.TestTrue(TEXT("Zone 1 colliders load"), FAethervaleCollision::LoadZone(1, Player->GetCollisionWorld()));
		bool bLeafBlocks = false;
		for (const aethervale::FCollider& C : Player->GetCollisionWorld().Colliders())
		{
			if (C.has_world_object && C.world_object_id == static_cast<uint64_t>(A) && C.blocks_los) { bLeafBlocks = true; }
		}
		T.TestTrue(TEXT("Zone 1 sanctuary gate leaf blocks line of sight"), bLeafBlocks);
		FAethervaleWorldObjectEntry RealA = GateA->GetObjectEntry();
		RealA.WirePosition = FVector(0.0, 0.0, -14.0);
		GateA->ApplyUpdate(RealA);
		Move(FVector2D(0.0, -12.5));
		T.TestTrue(TEXT("Real sanctuary gate is usable"), PC->HasWorldObjectLineOfSight(GateA));
		T.TestFalse(TEXT("Real sanctuary gate blocks loot behind or inside its leaf"),
			PC->HasInteractionLineOfSight(0.0, -14.0));
	}

	void LootAndPortal(FAutomationTestBase& T)
	{
		// Loot is north of the player; the portal is east, so each can be blocked separately.
		const FVector2D P = Portal + FVector2D(-2.0, 0.0);
		const FVector2D L = P + FVector2D(0.0, 1.0);
		Move(P);
		AddLoot(77, L);

		int64 LootId = 77;
		auto Check = [&](const FString& What, bool bLootClear, bool bPortalClear,
						 EAethervaleFocusKind Kind, int64 Id)
		{
			PC->SelectLootTarget(LootId);
			T.TestEqual(What + TEXT(": loot prompt"), !PC->BuildCurrentInteractionPrompt().IsEmpty(), bLootClear);
			int32 Before = BlockedMessages();
			PC->InteractTargetedLoot();
			T.TestEqual(What + TEXT(": loot interaction"), BlockedMessages() - Before, bLootClear ? 0 : 1);

			PC->SelectPortalTarget(0);
			T.TestEqual(What + TEXT(": portal prompt"), !PC->BuildCurrentInteractionPrompt().IsEmpty(), bPortalClear);
			Before = BlockedMessages();
			PC->InteractTargetedPortal();
			T.TestEqual(What + TEXT(": portal interaction"), BlockedMessages() - Before, bPortalClear ? 0 : 1);

			T.TestTrue(What + TEXT(": nearest usable picker"), Picks(Kind, Id));
			T.TestEqual(What + TEXT(": nearest loot"), PC->FindNearestLootDropId(5.0), bLootClear ? LootId : static_cast<int64>(0));
		};

		const aethervale::FCollider LootWall = Box(P + FVector2D(0.0, 0.5), 0.25, 0.1);
		const aethervale::FCollider PortalWall = Box(P + FVector2D(1.0, 0.0), 0.1, 0.25);
		// Portals exclude no collider on the server, even one linked to a world object.
		const aethervale::FCollider PortalGate = Box(P + FVector2D(1.0, 0.0), 0.1, 0.25, 3000004);

		Walls({});
		Check(TEXT("Open"), true, true, EAethervaleFocusKind::Loot, 77);
		Walls({LootWall});
		Check(TEXT("Loot wall"), false, true, EAethervaleFocusKind::Portal, 0);
		Walls({PortalWall});
		Check(TEXT("Portal wall"), true, false, EAethervaleFocusKind::Loot, 77);
		Walls({LootWall, PortalWall});
		Check(TEXT("Both walls"), false, false, EAethervaleFocusKind::None, 0);
		Walls({LootWall, PortalGate});
		Check(TEXT("Portal behind a gate"), false, false, EAethervaleFocusKind::None, 0);

		aethervale::FCollider LootProp = LootWall;
		aethervale::FCollider PortalProp = PortalWall;
		LootProp.blocks_los = false;
		PortalProp.blocks_los = false;
		Walls({LootProp, PortalProp});
		Check(TEXT("Non-blocking colliders"), true, true, EAethervaleFocusKind::Loot, 77);

		// Faces lying exactly on both segments.
		const aethervale::FCollider LootFace = Box(P + FVector2D(-0.25, 0.5), 0.25, 0.25);
		const aethervale::FCollider PortalFace = Box(P + FVector2D(1.0, -0.25), 0.25, 0.25);
		Walls({LootFace, PortalFace});
		Check(TEXT("Touching faces"), true, true, EAethervaleFocusKind::Loot, 77);

		// Move loot onto the portal diagonal and touch only one corner of a wall.
		PC->LootActors.Empty();
		const FVector2D DiagPlayer = Portal + FVector2D(-2.0, -2.0);
		Move(DiagPlayer);
		LootId = 78;
		AddLoot(LootId, Portal + FVector2D(-0.5, -0.5));
		// x in [-1.5, -1], z in [-1, -0.5] relative to the portal: only corner (-1, -1) is on z = x.
		Walls({Box(Portal + FVector2D(-1.25, -0.75), 0.25, 0.25)});
		Check(TEXT("Touching a corner"), true, true, EAethervaleFocusKind::Loot, 78);
		Walls({Box(Portal + FVector2D(-1.25, -0.85), 0.25, 0.25)});
		Check(TEXT("Crossing near a corner"), false, false, EAethervaleFocusKind::None, 0);
	}

	void Sit(FAutomationTestBase& T)
	{
		const FVector2D O = Origin();
		Move(O);
		const int64 Near = 3000001;
		const int64 Far = 3000002;

		int64 Chosen = 0;
		T.TestTrue(TEXT("No seat nearby: sit on the ground"), PC->CheckEmoteSit(&Chosen) == EAethervaleEmoteSitCheck::Ground);

		AAethervaleWorldObjectActor* NearSeat = AddObject(Near, TEXT("seat"), O + FVector2D(1.0, 0.0));
		const aethervale::FCollider SeatOwn = Box(O + FVector2D(1.0, 0.0), 0.25, 0.25, Near, true);
		const aethervale::FCollider Wall = Box(O + FVector2D(0.5, 0.0), 0.1, 0.4);

		Walls({SeatOwn});
		T.TestTrue(TEXT("/sit ignores the seat's own collider"), PC->CheckEmoteSit(&Chosen) == EAethervaleEmoteSitCheck::Seat);
		T.TestEqual(TEXT("/sit chooses the seat"), Chosen, Near);
		PC->SelectWorldObjectTarget(Near);
		T.TestFalse(TEXT("Seat prompt ignores its own collider"), PC->BuildCurrentInteractionPrompt().IsEmpty());

		Walls({SeatOwn, Wall});
		T.TestTrue(TEXT("Seat behind a wall blocks /sit"), PC->CheckEmoteSit(&Chosen) == EAethervaleEmoteSitCheck::Blocked);
		T.TestTrue(TEXT("No prompt for a seat behind a wall"), PC->BuildCurrentInteractionPrompt().IsEmpty());
		T.TestTrue(TEXT("Nearest picker skips a seat behind a wall"), Picks(EAethervaleFocusKind::None, 0));
		int32 Before = BlockedMessages();
		PC->HandleChatSubmit(TEXT("/sit"));
		T.TestEqual(TEXT("/sit reports the blocked seat"), BlockedMessages(), Before + 1);
		PC->ApplyWorldObjectInteractDecision(NearSeat, aethervale::interaction::EInteractDecision::Interact);
		T.TestEqual(TEXT("Targeted seat interaction is refused"), BlockedMessages(), Before + 2);

		AAethervaleWorldObjectActor* FarSeat = AddObject(Far, TEXT("seat"), O + FVector2D(0.0, 2.0));
		T.TestTrue(TEXT("/sit uses a farther visible seat"), PC->CheckEmoteSit(&Chosen) == EAethervaleEmoteSitCheck::Seat);
		T.TestEqual(TEXT("Farther visible seat chosen"), Chosen, Far);
		T.TestTrue(TEXT("Nearest picker chooses the visible seat"), Picks(EAethervaleFocusKind::WorldObject, Far));

		Walls({});
		T.TestTrue(TEXT("In the open /sit finds a seat"), PC->CheckEmoteSit(&Chosen) == EAethervaleEmoteSitCheck::Seat);
		T.TestEqual(TEXT("In the open /sit chooses the nearest seat"), Chosen, Near);

		// Faces and corners do not block sitting.
		Walls({Box(O + FVector2D(0.5, -0.25), 0.25, 0.25)});
		T.TestTrue(TEXT("/sit through a touched face"), PC->CheckEmoteSit(&Chosen) == EAethervaleEmoteSitCheck::Seat && Chosen == Near);
		Walls({Box(O + FVector2D(0.5, 0.0), 0.1, 0.4, 0, false)});
		T.TestTrue(TEXT("/sit ignores a collider without blocks_los"), PC->CheckEmoteSit(&Chosen) == EAethervaleEmoteSitCheck::Seat && Chosen == Near);

		// Standing up never requires line of sight.
		Walls({Wall});
		if (T.TestNotNull(TEXT("Player rig"), Player->GetCharacterRig()))
		{
			Player->UpdateSeatedState(true);
			T.TestTrue(TEXT("/sit while seated stands up"), PC->CheckEmoteSit() == EAethervaleEmoteSitCheck::StandUp);
			Player->UpdateSeatedState(false);
		}
		FAethervaleWorldObjectEntry Own = NearSeat->GetObjectEntry();
		Own.OccupiedBy = 1;
		NearSeat->ApplyUpdate(Own);
		PC->SelectWorldObjectTarget(Near);
		T.TestEqual(TEXT("Own seat still offers to stand up"), PC->BuildCurrentInteractionPrompt(),
			FString(TEXT("[E] Stand Up (Object 3000001)")));

		// Occupied seats and seats beyond 2.5 m are not candidates: fall back to sitting on the ground.
		Own.OccupiedBy = 99;
		NearSeat->ApplyUpdate(Own);
		FAethervaleWorldObjectEntry Away = FarSeat->GetObjectEntry();
		Away.WirePosition = FVector(O.X, 0.0, O.Y + 2.6);
		FarSeat->ApplyUpdate(Away);
		T.TestTrue(TEXT("Only occupied or out-of-range seats: sit on the ground"),
			PC->CheckEmoteSit() == EAethervaleEmoteSitCheck::Ground);

		FAethervaleWorldObjectEntry Edge = NearSeat->GetObjectEntry();
		Edge.OccupiedBy = 0;
		Edge.WirePosition = FVector(O.X + 2.5, 0.0, O.Y);
		NearSeat->ApplyUpdate(Edge);
		T.TestTrue(TEXT("A blocked seat exactly 2.5 m away still counts"),
			PC->CheckEmoteSit() == EAethervaleEmoteSitCheck::Blocked);
	}
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLosParityGatesTest, "Aethervale.Interaction.LineOfSight264.Gates",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLosParityGatesTest::RunTest(const FString& Parameters)
{
	FAethervaleLosParityTestAccess F;
	if (!TestTrue(TEXT("Test world is ready"), F.IsReady())) { return false; }
	F.Gates(*this);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLosParityLootPortalTest, "Aethervale.Interaction.LineOfSight264.LootAndPortal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLosParityLootPortalTest::RunTest(const FString& Parameters)
{
	FAethervaleLosParityTestAccess F;
	if (!TestTrue(TEXT("Test world is ready"), F.IsReady())) { return false; }
	F.LootAndPortal(*this);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAethervaleLosParitySitTest, "Aethervale.Interaction.LineOfSight264.Sit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FAethervaleLosParitySitTest::RunTest(const FString& Parameters)
{
	FAethervaleLosParityTestAccess F;
	if (!TestTrue(TEXT("Test world is ready"), F.IsReady())) { return false; }
	F.Sit(*this);
	return true;
}

#endif
