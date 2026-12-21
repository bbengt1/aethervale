#include "Engine/GameInstance.h"
#include "Misc/AutomationTest.h"

#include "AethervaleCoords.h"
#include "AethervaleNetSubsystem.h"
#include "AethervaleCharacterRigComponent.h"
#include "ItemCatalog.h"
#include "MovementSim.h"
#include "ProtocolV5.h"
#include "CombatState.h"
#include "RemoteInterpolator.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleCoreBridgeTest,
	"Aethervale.Core.BridgeSmoke",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleCoreBridgeTest::RunTest(const FString& Parameters)
{
	using namespace aethervale;

	const WireVec3 WirePos{12.5, 3.25, -18.0};
	const UnrealVec3 UePos = FAethervaleCoords::WireToUnrealPos(WirePos);
	const WireVec3 RoundTrip = FAethervaleCoords::UnrealToWirePos(UePos);

	TestNearlyEqual(TEXT("Wire X roundtrip"), RoundTrip.x, WirePos.x, 1e-6);
	TestNearlyEqual(TEXT("Wire Y roundtrip"), RoundTrip.y, WirePos.y, 1e-6);
	TestNearlyEqual(TEXT("Wire Z roundtrip"), RoundTrip.z, WirePos.z, 1e-6);
	TestEqual(TEXT("Protocol v0.5 version"), FProtocolV5::PROTOCOL_VERSION, static_cast<uint32_t>(5));
	TestEqual(TEXT("Catalog item count"), static_cast<int32>(FItemCatalog::AllItems().size()), 13);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleMovementReconcileTest,
	"Aethervale.Core.MovementReconciliation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleMovementReconcileTest::RunTest(const FString& Parameters)
{
	using namespace aethervale;

	FMovementPredictor Pred;
	Pred.Reset({0.0, 0.0, 0.0}, 0.0);

	for (uint32_t Seq = 1; Seq <= 4; ++Seq)
	{
		FMoveInputCmd Cmd;
		Cmd.seq = Seq;
		Cmd.forward = 1;
		Cmd.run = true;
		Cmd.yaw_rad = 0.0;
		Cmd.dt = FMovementSim::TICK_DT;
		Pred.ApplyLocalInput(Cmd);
	}

	// Server acknowledges seq 2 at exact 2-tick forward position (z = -0.70 m)
	const FReconcileResult Rec = Pred.Reconcile(2, {0.0, 0.0, -0.70}, 0.0);
	TestEqual(TEXT("Replayed 2 unacked inputs"), Rec.replayed_inputs, 2u);
	TestNearlyEqual(TEXT("Zero prediction error on exact match"), Rec.error_meters, 0.0, 1e-6);
	TestNearlyEqual(TEXT("Final predicted Z is -1.40 m"), Rec.position.z, -1.40, 1e-6);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleRemoteInterpTest,
	"Aethervale.Core.RemoteInterpolation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleRemoteInterpTest::RunTest(const FString& Parameters)
{
	using namespace aethervale;

	FRemoteInterpolator Interp(0.10);
	Interp.PushSnapshot(1.00, {0.0, 0.0, 0.0}, 0.0);
	Interp.PushSnapshot(1.10, {10.0, 2.0, -4.0}, 1.0);

	// Render time = 1.15 - 0.10 = 1.05 (exact midpoint)
	const auto Pose = Interp.Sample(1.15);
	TestTrue(TEXT("Sample returns pose"), Pose.has_value());
	if (Pose.has_value())
	{
		TestNearlyEqual(TEXT("Midpoint X"), Pose->position.x, 5.0, 1e-6);
		TestNearlyEqual(TEXT("Midpoint Y"), Pose->position.y, 1.0, 1e-6);
		TestNearlyEqual(TEXT("Midpoint Z"), Pose->position.z, -2.0, 1e-6);
		TestNearlyEqual(TEXT("Midpoint Yaw"), Pose->yaw_rad, 0.5, 1e-6);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleNetJsonParsingTest,
	"Aethervale.Client.NetJsonParsing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleNetJsonParsingTest::RunTest(const FString& Parameters)
{
	UGameInstance* DummyGI = NewObject<UGameInstance>();
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(DummyGI);
	TestNotNull(TEXT("NetSubsystem instantiated"), Net);
	if (!Net)
	{
		return false;
	}

	// 1. HelloAck & HelloReject
	int32 GotProto = 0;
	FString GotTickInfo;
	Net->OnWelcome.AddLambda([&GotProto, &GotTickInfo](int32 Proto, const FString& Info) {
		GotProto = Proto;
		GotTickInfo = Info;
	});
	TestTrue(TEXT("HelloAck parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"HelloAck\",\"protocol_version\":5,\"server_tick_rate\":20}")
	));
	TestEqual(TEXT("HelloAck protocol_version == 5"), GotProto, 5);
	TestEqual(TEXT("HelloAck server_tick_rate == 20Hz"), GotTickInfo, TEXT("20Hz"));

	FString GotAuthErr;
	Net->OnAuthError.AddLambda([&GotAuthErr](const FString& Err) { GotAuthErr = Err; });
	TestTrue(TEXT("HelloReject parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"HelloReject\",\"reason\":\"unsupported_protocol_version\",\"supported_version\":5}")
	));
	TestTrue(TEXT("HelloReject reports reason"), GotAuthErr.Contains(TEXT("unsupported_protocol_version")));

	// 2. AuthReject & AuthOk (with embedded characters + nested appearance)
	TestTrue(TEXT("AuthReject parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"AuthReject\",\"reason\":\"invalid_credentials\"}")
	));
	TestEqual(TEXT("AuthReject reason"), GotAuthErr, TEXT("invalid_credentials"));

	int64 GotAccountId = 0;
	TArray<FAethervaleCharacterSummary> GotChars;
	Net->OnAuthOk.AddLambda([&GotAccountId](int64 AccId, const FString&) { GotAccountId = AccId; });
	Net->OnCharacterList.AddLambda([&GotChars](const TArray<FAethervaleCharacterSummary>& List) { GotChars = List; });
	TestTrue(TEXT("AuthOk parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"AuthOk\",\"account_id\":42,\"email\":\"hero@aethervale.test\",\"max_characters\":5,\"characters\":[{\"character_id\":7,\"name\":\"Aldric\",\"class_id\":\"warrior\",\"level\":1,\"zone_id\":1,\"appearance\":{\"primary_color\":2,\"accent_color\":3}}]}")
	));
	TestEqual(TEXT("AuthOk account_id == 42"), GotAccountId, int64(42));
	TestEqual(TEXT("AuthOk populates characters"), GotChars.Num(), 1);
	if (GotChars.Num() == 1)
	{
		TestEqual(TEXT("Character name"), GotChars[0].Name, TEXT("Aldric"));
		TestEqual(TEXT("Character class"), GotChars[0].ClassId, TEXT("warrior"));
		TestEqual(TEXT("Nested primary_color"), GotChars[0].PrimaryColor, 2);
		TestEqual(TEXT("Nested accent_color"), GotChars[0].AccentColor, 3);
	}

	// 3. CharacterListOk, ReturnedToCharacterSelect, CharacterActionReject
	GotChars.Empty();
	TestTrue(TEXT("CharacterListOk parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"CharacterListOk\",\"max_characters\":5,\"characters\":[{\"character_id\":8,\"name\":\"Lyra\",\"class_id\":\"mage\",\"level\":2,\"zone_id\":1,\"appearance\":{\"primary_color\":4,\"accent_color\":1}}]}")
	));
	TestEqual(TEXT("CharacterListOk count"), GotChars.Num(), 1);
	if (GotChars.Num() == 1)
	{
		TestEqual(TEXT("CharacterListOk name"), GotChars[0].Name, TEXT("Lyra"));
		TestEqual(TEXT("CharacterListOk primary_color"), GotChars[0].PrimaryColor, 4);
	}

	GotChars.Empty();
	TestTrue(TEXT("ReturnedToCharacterSelect parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"ReturnedToCharacterSelect\",\"max_characters\":5,\"characters\":[{\"character_id\":7,\"name\":\"Aldric\",\"class_id\":\"warrior\",\"level\":1,\"zone_id\":1,\"appearance\":{\"primary_color\":0,\"accent_color\":3}}]}")
	));
	TestEqual(TEXT("ReturnedToCharacterSelect count"), GotChars.Num(), 1);

	FString GotServerErr;
	Net->OnServerError.AddLambda([&GotServerErr](const FString& Err) { GotServerErr = Err; });
	TestTrue(TEXT("CharacterActionReject parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"CharacterActionReject\",\"action\":\"create\",\"reason\":\"name_taken\"}")
	));
	TestTrue(TEXT("CharacterActionReject reports reason"), GotServerErr.Contains(TEXT("name_taken")));

	// 4. LoginOk (top-level entity fields + nested appearance)
	int64 GotSelfId = 0;
	FAethervaleEntityState GotSelfState;
	Net->OnEnterWorldOk.AddLambda([&GotSelfId, &GotSelfState](int64 Id, const FAethervaleEntityState& State) {
		GotSelfId = Id;
		GotSelfState = State;
	});
	TestTrue(TEXT("LoginOk parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"LoginOk\",\"character_id\":7,\"entity_id\":101,\"zone_id\":1,\"server_tick\":50,\"name\":\"Aldric\",\"class_id\":\"warrior\",\"appearance\":{\"primary_color\":5,\"accent_color\":2},\"position\":{\"x\":1.5,\"y\":2.0,\"z\":-3.5},\"yaw\":0.5,\"hp\":120,\"max_hp\":120}")
	));
	TestEqual(TEXT("LoginOk entity_id == 101"), GotSelfId, int64(101));
	TestEqual(TEXT("LoginOk primary_color == 5"), GotSelfState.PrimaryColor, 5);
	TestEqual(TEXT("LoginOk accent_color == 2"), GotSelfState.AccentColor, 2);
	TestTrue(TEXT("LoginOk position.x"), FMath::IsNearlyEqual(GotSelfState.WirePosition.X, 1.5, 1e-4));

	// 5. WorldSnapshot (server_tick + last_processed_seq)
	FAethervaleWorldSnapshotData GotSnap;
	Net->OnWorldSnapshot.AddLambda([&GotSnap](const FAethervaleWorldSnapshotData& Snap) { GotSnap = Snap; });
	TestTrue(TEXT("WorldSnapshot parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"WorldSnapshot\",\"server_tick\":55,\"last_processed_seq\":12,\"entities\":[{\"entity_id\":101,\"position\":{\"x\":2.0,\"y\":2.0,\"z\":-3.0},\"yaw\":0.25,\"speed\":7.0,\"hp\":120,\"max_hp\":120}]}")
	));
	TestEqual(TEXT("WorldSnapshot server_tick == 55"), GotSnap.ServerTick, int64(55));
	TestEqual(TEXT("WorldSnapshot last_processed_seq == 12"), GotSnap.AckSeq, 12);
	TestEqual(TEXT("WorldSnapshot entity count == 1"), GotSnap.Entities.Num(), 1);

	// 6. Spawn & Despawn
	FAethervaleEntityState GotSpawn;
	Net->OnEntitySpawn.AddLambda([&GotSpawn](const FAethervaleEntityState& State) { GotSpawn = State; });
	TestTrue(TEXT("Spawn parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"Spawn\",\"entity_id\":202,\"kind\":\"player\",\"archetype\":\"player\",\"name\":\"Lyra\",\"class_id\":\"mage\",\"appearance\":{\"primary_color\":3,\"accent_color\":1},\"position\":{\"x\":5.0,\"y\":1.0,\"z\":4.0},\"yaw\":1.0,\"hp\":80,\"max_hp\":80,\"level\":1,\"state\":\"alive\"}")
	));
	TestEqual(TEXT("Spawn entity_id == 202"), GotSpawn.EntityId, int64(202));
	TestEqual(TEXT("Spawn primary_color == 3"), GotSpawn.PrimaryColor, 3);
	TestEqual(TEXT("Spawn accent_color == 1"), GotSpawn.AccentColor, 1);
	TestEqual(TEXT("Spawn archetype == player"), GotSpawn.Archetype, TEXT("player"));

	int64 GotDespawnId = 0;
	Net->OnEntityDespawn.AddLambda([&GotDespawnId](int64 Id) { GotDespawnId = Id; });
	TestTrue(TEXT("Despawn parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"Despawn\",\"entity_id\":202,\"reason\":\"left_zone\"}")
	));
	TestEqual(TEXT("Despawn entity_id == 202"), GotDespawnId, int64(202));

	// 7. ChatBroadcast (from_name)
	FAethervaleChatEntry GotChat;
	Net->OnChatMessage.AddLambda([&GotChat](const FAethervaleChatEntry& Entry) { GotChat = Entry; });
	TestTrue(TEXT("ChatBroadcast parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"ChatBroadcast\",\"channel\":\"zone\",\"from_entity_id\":101,\"from_name\":\"Aldric\",\"text\":\"Hello UE 5.9!\",\"server_tick\":60}")
	));
	TestEqual(TEXT("ChatBroadcast from_name"), GotChat.SenderName, TEXT("Aldric"));
	TestEqual(TEXT("ChatBroadcast text"), GotChat.Text, TEXT("Hello UE 5.9!"));

	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleCombatLootInventoryTest,
	"Aethervale.Client.CombatLootInventoryParsing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleCombatLootInventoryTest::RunTest(const FString& Parameters)
{
	UGameInstance* DummyGI = NewObject<UGameInstance>();
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(DummyGI);
	TestNotNull(TEXT("NetSubsystem instantiated"), Net);
	if (!Net)
	{
		return false;
	}

	// 1. AbilityCooldown + FCooldownTracker
	FAethervaleAbilityCooldownData GotCd;
	Net->OnAbilityCooldown.AddLambda([&GotCd](const FAethervaleAbilityCooldownData& Cd) { GotCd = Cd; });
	TestTrue(TEXT("AbilityCooldown parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"AbilityCooldown\",\"ability_id\":\"heroic_strike\",\"cooldown_ms\":1500,\"ready_at_tick\":130,\"gcd_ms\":1000,\"gcd_ready_at_tick\":120}")
	));
	TestEqual(TEXT("AbilityCooldown ability_id"), GotCd.AbilityId, TEXT("heroic_strike"));
	TestEqual(TEXT("AbilityCooldown ready_at_tick"), GotCd.ReadyAtTick, int64(130));

	aethervale::FCooldownTracker Tracker;
	Tracker.RecordCooldown("heroic_strike", static_cast<uint64_t>(GotCd.ReadyAtTick), static_cast<uint64_t>(GotCd.GcdReadyAtTick));
	TestTrue(TEXT("Cooldown 1.5s at tick 100"), FMath::IsNearlyEqual(Tracker.GetRemainingSeconds("heroic_strike", 100), 1.5, 1e-4));

	// 2. CombatEvent
	FAethervaleCombatEventData GotEv;
	Net->OnCombatEvent.AddLambda([&GotEv](const FAethervaleCombatEventData& Ev) { GotEv = Ev; });
	TestTrue(TEXT("CombatEvent parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"CombatEvent\",\"server_tick\":101,\"source_id\":101,\"target_id\":1000001,\"ability_id\":\"heroic_strike\",\"kind\":\"damage\",\"amount\":18,\"target_hp\":42,\"target_max_hp\":60}")
	));
	TestEqual(TEXT("CombatEvent amount == 18"), GotEv.Amount, 18);
	TestEqual(TEXT("CombatEvent target_hp == 42"), GotEv.TargetHp, 42);

	// 3. ProgressionUpdate
	FAethervaleProgressionData GotProg;
	Net->OnProgressionUpdate.AddLambda([&GotProg](const FAethervaleProgressionData& Prog) { GotProg = Prog; });
	TestTrue(TEXT("ProgressionUpdate parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"ProgressionUpdate\",\"entity_id\":101,\"level\":2,\"xp\":10,\"xp_to_next\":150,\"max_hp\":140,\"leveled_up\":true}")
	));
	TestEqual(TEXT("ProgressionUpdate level == 2"), GotProg.Level, 2);
	TestTrue(TEXT("ProgressionUpdate leveled_up"), GotProg.bLeveledUp);

	// 4. InventorySync
	FAethervaleInventoryData GotInv;
	Net->OnInventorySync.AddLambda([&GotInv](const FAethervaleInventoryData& Inv) { GotInv = Inv; });
	TestTrue(TEXT("InventorySync parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"InventorySync\",\"gold\":45,\"bag_capacity\":16,\"bag\":[{\"slot\":0,\"item_id\":\"minor_healing_potion\",\"quantity\":3}],\"equipment\":{\"weapon\":\"iron_broadsword\",\"head\":null,\"chest\":null,\"trinket\":null},\"stats\":{\"max_hp\":150,\"bonus_hp\":10,\"bonus_power\":4,\"bonus_armor\":2}}")
	));
	TestEqual(TEXT("InventorySync gold == 45"), GotInv.Gold, 45);
	TestEqual(TEXT("InventorySync bag count == 1"), GotInv.Bag.Num(), 1);
	TestEqual(TEXT("InventorySync weapon"), GotInv.Equipment.Weapon, TEXT("iron_broadsword"));
	TestEqual(TEXT("InventorySync bonus_power == 4"), GotInv.Stats.BonusPower, 4);

	// 5. LootSpawn & LootDespawn
	FAethervaleLootDropData GotDrop;
	Net->OnLootSpawn.AddLambda([&GotDrop](const FAethervaleLootDropData& Drop) { GotDrop = Drop; });
	TestTrue(TEXT("LootSpawn parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"LootSpawn\",\"loot_id\":501,\"owner_entity_id\":101,\"position\":{\"x\":4.5,\"y\":0.0,\"z\":-2.5},\"gold\":12,\"items\":[{\"item_id\":\"direwolf_fang_blade\",\"quantity\":1}]}")
	));
	TestEqual(TEXT("LootSpawn loot_id == 501"), GotDrop.LootId, int64(501));
	TestEqual(TEXT("LootSpawn gold == 12"), GotDrop.Gold, 12);
	TestEqual(TEXT("LootSpawn items count == 1"), GotDrop.Items.Num(), 1);

	int64 DespawnedLootId = 0;
	FString DespawnReason;
	Net->OnLootDespawn.AddLambda([&DespawnedLootId, &DespawnReason](int64 Id, const FString& Reason) {
		DespawnedLootId = Id;
		DespawnReason = Reason;
	});
	TestTrue(TEXT("LootDespawn parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"LootDespawn\",\"loot_id\":501,\"reason\":\"looted\"}")
	));
	TestEqual(TEXT("LootDespawn loot_id == 501"), DespawnedLootId, int64(501));
	TestEqual(TEXT("LootDespawn reason == looted"), DespawnReason, TEXT("looted"));

	// 6. Tab-Target Selector inside UE 5.9
	const std::vector<aethervale::FTargetCandidate> Candidates = {
		{1000002, {12.0, 0.0, 0.0}, true, true},
		{1000001, {4.0, 0.0, 0.0}, true, true},
	};
	const auto Pick = aethervale::FTargetSelector::SelectNextTarget({0.0, 0.0, 0.0}, Candidates, std::nullopt, 35.0);
	TestTrue(TEXT("TargetSelector picks closest NPC"), Pick.has_value() && *Pick == 1000001);

	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleCharacterRigVisualsTest,
	"Aethervale.Client.CharacterRigVisuals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleCharacterRigVisualsTest::RunTest(const FString& Parameters)
{
	// 1. Visual archetype resolution (player classes + NPC archetypes + display-name fallbacks)
	TestEqual(
		TEXT("Warrior resolves to PlayerWarrior"),
		static_cast<uint8>(UAethervaleCharacterRigComponent::ResolveVisualArchetype(TEXT("player"), TEXT("player"), TEXT("warrior"), TEXT("Aldric"))),
		static_cast<uint8>(EAethervaleVisualArchetype::PlayerWarrior)
	);
	TestEqual(
		TEXT("Mage resolves to PlayerMage"),
		static_cast<uint8>(UAethervaleCharacterRigComponent::ResolveVisualArchetype(TEXT("player"), TEXT("player"), TEXT("mage"), TEXT("Lyra"))),
		static_cast<uint8>(EAethervaleVisualArchetype::PlayerMage)
	);
	TestEqual(
		TEXT("Cleric resolves to PlayerCleric"),
		static_cast<uint8>(UAethervaleCharacterRigComponent::ResolveVisualArchetype(TEXT("player"), TEXT("player"), TEXT("cleric"), TEXT("Sera"))),
		static_cast<uint8>(EAethervaleVisualArchetype::PlayerCleric)
	);
	TestEqual(
		TEXT("training_dummy resolves to NpcTrainingDummy"),
		static_cast<uint8>(UAethervaleCharacterRigComponent::ResolveVisualArchetype(TEXT("npc"), TEXT("training_dummy"), TEXT(""), TEXT("Training Dummy"))),
		static_cast<uint8>(EAethervaleVisualArchetype::NpcTrainingDummy)
	);
	TestEqual(
		TEXT("timber_wolf resolves to NpcTimberWolf"),
		static_cast<uint8>(UAethervaleCharacterRigComponent::ResolveVisualArchetype(TEXT("npc"), TEXT("timber_wolf"), TEXT(""), TEXT("Timber Wolf"))),
		static_cast<uint8>(EAethervaleVisualArchetype::NpcTimberWolf)
	);
	TestEqual(
		TEXT("wild_boar resolves to NpcWildBoar"),
		static_cast<uint8>(UAethervaleCharacterRigComponent::ResolveVisualArchetype(TEXT("npc"), TEXT("wild_boar"), TEXT(""), TEXT("Wild Boar"))),
		static_cast<uint8>(EAethervaleVisualArchetype::NpcWildBoar)
	);
	TestEqual(
		TEXT("Empty archetype falls back to display name (Wild Boar)"),
		static_cast<uint8>(UAethervaleCharacterRigComponent::ResolveVisualArchetype(TEXT("npc"), TEXT(""), TEXT(""), TEXT("Wild Boar"))),
		static_cast<uint8>(EAethervaleVisualArchetype::NpcWildBoar)
	);

	// 2. Headless construction & grounding for all 6 archetypes
	const EAethervaleVisualArchetype AllArchetypes[] = {
		EAethervaleVisualArchetype::PlayerWarrior,
		EAethervaleVisualArchetype::PlayerMage,
		EAethervaleVisualArchetype::PlayerCleric,
		EAethervaleVisualArchetype::NpcTrainingDummy,
		EAethervaleVisualArchetype::NpcTimberWolf,
		EAethervaleVisualArchetype::NpcWildBoar
	};

	UAethervaleCharacterRigComponent* Rig = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
	TestNotNull(TEXT("CharacterRig constructed headlessly"), Rig);
	if (!Rig)
	{
		return false;
	}

	for (EAethervaleVisualArchetype Arch : AllArchetypes)
	{
		Rig->ConfigureVisual(Arch, 2, 4, 88.0f);
		TestTrue(TEXT("Archetype built articulated parts"), Rig->GetBuiltPartCount() >= 10);
		TestNearlyEqual(TEXT("Rig grounded at -CapsuleHalfHeight"), static_cast<double>(Rig->GetRelativeLocation().Z), -88.0, 1e-3);
	}

	// 3. Animation state machine transitions (Idle -> Walk -> Run -> Attack -> Cast -> Death -> Respawn)
	Rig->ConfigureVisual(EAethervaleVisualArchetype::PlayerMage, 4, 3, 88.0f);
	Rig->UpdateAnimation(0.05f, 0.0f);
	TestEqual(TEXT("Idle at 0 cm/s"), static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Idle));

	Rig->UpdateAnimation(0.05f, 200.0f);
	TestEqual(TEXT("Walk at 200 cm/s"), static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Walk));

	Rig->UpdateAnimation(0.05f, 650.0f);
	TestEqual(TEXT("Run at 650 cm/s"), static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Run));

	Rig->TriggerCombatAction(false);
	TestEqual(TEXT("Attack state on melee trigger"), static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Attack));
	Rig->UpdateAnimation(0.60f, 0.0f);
	TestEqual(TEXT("Returns to Idle after Attack expires"), static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Idle));

	Rig->TriggerCombatAction(true);
	TestEqual(TEXT("Cast state on spell trigger"), static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Cast));

	Rig->SetDead(true);
	Rig->UpdateAnimation(0.50f, 500.0f);
	TestEqual(TEXT("Death overrides locomotion"), static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Death));

	Rig->SetDead(false);
	Rig->UpdateAnimation(0.05f, 0.0f);
	TestEqual(TEXT("Respawn resets to Idle"), static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Idle));

	return true;
}

#endif
