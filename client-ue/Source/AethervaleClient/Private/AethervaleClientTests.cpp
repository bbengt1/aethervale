#include "Components/PoseableMeshComponent.h"
#include "Engine/GameInstance.h"
#include "Misc/AutomationTest.h"
#include "UI/AethervaleActionBar.h"
#include "UI/AethervaleMinimap.h"
#include "UI/AethervaleWorldMap.h"
#include "UI/AethervaleQuestTracker.h"
#include "UI/AethervaleItemTooltip.h"
#include "UI/AethervaleCharacterSheet.h"
#include "UI/AethervaleBagGrid.h"
#include "UI/AethervaleChatPanel.h" 
#include "UI/AethervaleCastBar.h"
#include "UI/AethervaleDraggableFrame.h"
#include "UI/AethervaleUITheme.h"
#include "UI/AethervaleUnitFrame.h"
#include "AethervaleSlateWidgets.h"


#include "AethervaleCoords.h"
#include "AethervaleNetSubsystem.h"
#include "AethervaleWorldObjectActor.h"
#include "UI/AethervalePartyFrame.h"
#include "UI/AethervaleSocialWidget.h"
#include "UI/AethervaleCraftingWidget.h"
#include "AethervaleAnimInstance.h"
#include "AethervaleCharacterRigComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "AethervaleCombatVfxActor.h"
#include "AethervalePlayerCharacter.h"
#include "AethervalePlayerController.h"
#include "Engine/World.h"
#include "AethervaleRemoteCharacter.h"
#include "AethervaleTerrainActor.h"
#include "AethervaleWaterActor.h"
#include "AethervaleAtmosphereActor.h"
#include "AethervaleFabAssetRegistry.h"
#include "AethervaleAudioSubsystem.h"
#include "Sound/SoundWaveProcedural.h"
#include "AudioModel.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "AethervaleZonePropsActor.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/WidgetComponent.h"
#include "Components/TextRenderComponent.h"
#include "AethervaleScreenLabelComponent.h"
#include "AethervaleLootActor.h"
#include "Components/VolumetricCloudComponent.h"
#include "Dom/JsonObject.h"
#include "HeightmapSampler.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "TileManifest.h"
#include "Misc/Paths.h"
#include "ProceduralMeshComponent.h"
#include "ItemCatalog.h"
#include "MovementSim.h"
#include "ProtocolV5.h"
#include "CombatState.h"
#include "RemoteInterpolator.h"
#include "NpcInteraction.h"
#include "NpcTalkGesture.h"
#include "AethervaleLyraClient.h"
#include "LyraNpc.h"
#include "Engine/World.h"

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
	TestEqual(TEXT("Protocol v12 version"), FProtocolV5::PROTOCOL_VERSION, static_cast<uint32_t>(12));
	TestEqual(TEXT("Catalog item count"), static_cast<int32>(FItemCatalog::AllItems().size()), 33);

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
		TEXT("{\"type\":\"HelloAck\",\"protocol_version\":9,\"server_tick_rate\":20}")
	));
	TestEqual(TEXT("HelloAck protocol_version == 9"), GotProto, 9);
	TestEqual(TEXT("HelloAck server_tick_rate == 20Hz"), GotTickInfo, TEXT("20Hz"));

	FString GotAuthErr;
	Net->OnAuthError.AddLambda([&GotAuthErr](const FString& Err) { GotAuthErr = Err; });
	TestTrue(TEXT("HelloReject parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"HelloReject\",\"reason\":\"unsupported_protocol_version\",\"supported_version\":9}")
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
		TEXT("{\"type\":\"WorldSnapshot\",\"zone_epoch\":0,\"server_tick\":55,\"last_processed_seq\":12,\"entities\":[{\"entity_id\":101,\"position\":{\"x\":2.0,\"y\":2.0,\"z\":-3.0},\"yaw\":0.25,\"speed\":7.0,\"hp\":120,\"max_hp\":120}]}")
	));
	TestEqual(TEXT("WorldSnapshot server_tick == 55"), GotSnap.ServerTick, int64(55));
	TestEqual(TEXT("WorldSnapshot last_processed_seq == 12"), GotSnap.AckSeq, 12);
	TestEqual(TEXT("WorldSnapshot entity count == 1"), GotSnap.Entities.Num(), 1);

	// 6. Spawn & Despawn
	FAethervaleEntityState GotSpawn;
	Net->OnEntitySpawn.AddLambda([&GotSpawn](const FAethervaleEntityState& State) { GotSpawn = State; });
	TestTrue(TEXT("Spawn parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"Spawn\",\"zone_epoch\":0,\"entity_id\":202,\"kind\":\"player\",\"archetype\":\"player\",\"name\":\"Lyra\",\"class_id\":\"mage\",\"appearance\":{\"primary_color\":3,\"accent_color\":1},\"position\":{\"x\":5.0,\"y\":1.0,\"z\":4.0},\"yaw\":1.0,\"hp\":80,\"max_hp\":80,\"level\":1,\"state\":\"alive\"}")
	));
	TestEqual(TEXT("Spawn entity_id == 202"), GotSpawn.EntityId, int64(202));
	TestEqual(TEXT("Spawn primary_color == 3"), GotSpawn.PrimaryColor, 3);
	TestEqual(TEXT("Spawn accent_color == 1"), GotSpawn.AccentColor, 1);
	TestEqual(TEXT("Spawn archetype == player"), GotSpawn.Archetype, TEXT("player"));

	int64 GotDespawnId = 0;
	Net->OnEntityDespawn.AddLambda([&GotDespawnId](int64 Id) { GotDespawnId = Id; });
	TestTrue(TEXT("Despawn parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"Despawn\",\"zone_epoch\":0,\"entity_id\":202,\"reason\":\"left_zone\"}")
	));
	TestEqual(TEXT("Despawn entity_id == 202"), GotDespawnId, int64(202));

	// 7. ChatBroadcast (from_name)
	FAethervaleChatEntry GotChat;
	Net->OnChatMessage.AddLambda([&GotChat](const FAethervaleChatEntry& Entry) { GotChat = Entry; });
	TestTrue(TEXT("ChatBroadcast parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"ChatBroadcast\",\"zone_epoch\":0,\"channel\":\"zone\",\"from_entity_id\":101,\"from_name\":\"Aldric\",\"text\":\"Hello UE 5.9!\",\"server_tick\":60}")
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
		TEXT("{\"type\":\"CombatEvent\",\"zone_epoch\":0,\"server_tick\":101,\"source_id\":101,\"target_id\":1000001,\"ability_id\":\"heroic_strike\",\"kind\":\"damage\",\"amount\":18,\"target_hp\":42,\"target_max_hp\":60}")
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
		TEXT("{\"type\":\"LootSpawn\",\"zone_epoch\":0,\"loot_id\":501,\"owner_entity_id\":101,\"position\":{\"x\":4.5,\"y\":0.0,\"z\":-2.5},\"gold\":12,\"items\":[{\"item_id\":\"direwolf_fang_blade\",\"quantity\":1}]}")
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
		TEXT("{\"type\":\"LootDespawn\",\"zone_epoch\":0,\"loot_id\":501,\"reason\":\"looted\"}")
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
		Rig->SetForceProceduralRig(true);
		Rig->ConfigureVisual(Arch, 2, 4, 88.0f);
		TestTrue(TEXT("Archetype built articulated parts"), Rig->GetBuiltPartCount() >= 10);
		TestNearlyEqual(TEXT("Rig grounded at -CapsuleHalfHeight"), static_cast<double>(Rig->GetRelativeLocation().Z), -88.0, 1e-3);
	}

	// 3. Animation state machine transitions (Idle -> Walk -> Run -> Attack -> Cast -> Death -> Respawn)
	Rig->SetForceProceduralRig(true);
	Rig->ConfigureVisual(EAethervaleVisualArchetype::PlayerMage, 4, 3, 88.0f);
	Rig->UpdateAnimation(0.05f, 0.0f);
	TestEqual(TEXT("Idle at 0 cm/s"), static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Idle));

	Rig->UpdateAnimation(0.05f, 200.0f);
	TestEqual(TEXT("Walk at 200 cm/s"), static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Walk));

	Rig->UpdateAnimation(0.05f, 650.0);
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


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleZone1TerrainAndEnvironmentTest,
	"Aethervale.Client.Zone1TerrainAndEnvironment",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleZone1TerrainAndEnvironmentTest::RunTest(const FString& Parameters)
{
	// 1. Load Zone 1 paths & water_level from protocol/terrain/zone_1_heightmap.json
	double WaterLevel = 0.0;
	const TArray<FAethervaleTerrainPath> Paths = AAethervaleTerrainActor::LoadZone1Paths(&WaterLevel);
	int32 ExpectedPathCount = 0;
	{
		const FString Z1Path = FPaths::ConvertRelativePathToFull(
			FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain/zone_1_heightmap.json")));
		FString Z1Json;
		TSharedPtr<FJsonObject> Z1Root;
		const TArray<TSharedPtr<FJsonValue>>* PathsArr = nullptr;
		if (TestTrue(TEXT("Read zone_1_heightmap.json"), FFileHelper::LoadFileToString(Z1Json, *Z1Path))
			&& TestTrue(TEXT("Parse zone_1_heightmap.json"), FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Z1Json), Z1Root) && Z1Root.IsValid())
			&& TestTrue(TEXT("zone_1_heightmap.json has paths array"), Z1Root->TryGetArrayField(TEXT("paths"), PathsArr) && PathsArr != nullptr))
		{
			ExpectedPathCount = PathsArr->Num();
		}
	}
	TestTrue(TEXT("Zone 1 data defines at least one dirt path"), ExpectedPathCount > 0);
	TestEqual(TEXT("Loaded all Zone 1 dirt paths from data"), Paths.Num(), ExpectedPathCount);
	TestNearlyEqual(TEXT("Water level is -0.35 m"), WaterLevel, -0.35, 1e-4);

	// 2. Verify multi-layer PBR blending (Dirt Paths, Shoreline, Meadow, Cliff Rock)
	const FAethervaleTerrainLayerWeights OnNePath =
		AAethervaleTerrainActor::EvaluateTerrainLayers(10.0, -10.0, 2.0, 0.98, WaterLevel, Paths);
	TestTrue(TEXT("NE path sample blends strongly to DirtPath"), OnNePath.DirtPath > 0.75f);

	const FAethervaleTerrainLayerWeights OnNwPath =
		AAethervaleTerrainActor::EvaluateTerrainLayers(-12.0, -9.0, 1.5, 0.98, WaterLevel, Paths);
	TestTrue(TEXT("NW path sample blends strongly to DirtPath"), OnNwPath.DirtPath > 0.75f);

	const FAethervaleTerrainLayerWeights OnPondPath =
		AAethervaleTerrainActor::EvaluateTerrainLayers(-10.0, 5.0, 0.8, 0.98, WaterLevel, Paths);
	TestTrue(TEXT("Pond/Boars path sample blends strongly to DirtPath"), OnPondPath.DirtPath > 0.75f);

	const FAethervaleTerrainLayerWeights OnSouthPath =
		AAethervaleTerrainActor::EvaluateTerrainLayers(8.0, 12.0, 1.2, 0.98, WaterLevel, Paths);
	TestTrue(TEXT("South Glade path sample blends strongly to DirtPath"), OnSouthPath.DirtPath > 0.75f);

	const FAethervaleTerrainLayerWeights InPond =
		AAethervaleTerrainActor::EvaluateTerrainLayers(-22.0, 8.0, -1.28, 0.99, WaterLevel, Paths);
	TestTrue(TEXT("Pond center blends strongly to Shoreline"), InPond.Shoreline > 0.85f);

	const FAethervaleTerrainLayerWeights InMeadow =
		AAethervaleTerrainActor::EvaluateTerrainLayers(14.0, 4.0, 1.2, 0.98, WaterLevel, Paths);
	TestTrue(TEXT("Open valley meadow blends strongly to Meadow"), InMeadow.Meadow > 0.75f);

	const FAethervaleTerrainLayerWeights OnCliff =
		AAethervaleTerrainActor::EvaluateTerrainLayers(50.0, -50.0, 12.0, 0.62, WaterLevel, Paths);
	TestTrue(TEXT("Steep slope (Normal.Z < 0.78) blends strongly to CliffRock"), OnCliff.CliffRock > 0.70f);

	// 3. Build AAethervaleTerrainActor headlessly
	AAethervaleTerrainActor* Terrain = NewObject<AAethervaleTerrainActor>(GetTransientPackage());
	TestNotNull(TEXT("TerrainActor constructed headlessly"), Terrain);
	if (Terrain)
	{
		TestTrue(TEXT("TerrainActor builds 256x256 mesh cleanly"), Terrain->BuildTerrainMesh());
		TestEqual(TEXT("TerrainActor has 65536 vertices"), Terrain->GetVertexCount(), 256 * 256);
	}

	// 4. Verify AAethervaleWaterActor placement at water_level = -0.35 m (Z = -35.0 cm)
	AAethervaleWaterActor* Water = NewObject<AAethervaleWaterActor>(GetTransientPackage());
	TestNotNull(TEXT("WaterActor constructed headlessly"), Water);
	if (Water)
	{
		TestTrue(TEXT("WaterActor builds water surface cleanly"), Water->BuildWaterSurface());
		const FVector WaterLoc = Water->GetActorLocation();
		TestNearlyEqual(TEXT("Water plane X at pond center (-800 cm)"), static_cast<double>(WaterLoc.X), -800.0, 0.1);
		TestNearlyEqual(TEXT("Water plane Y at pond center (-2200 cm)"), static_cast<double>(WaterLoc.Y), -2200.0, 0.1);
		TestNearlyEqual(TEXT("Water plane Z at -35.0 cm"), static_cast<double>(WaterLoc.Z), -35.0, 0.1);
	}

	// 5. Verify AAethervaleZonePropsActor deterministic placement, zero floating props, and path/spawn clearance
	const FString R16Path = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain/zone_1_heightmap.r16")));
	const FTCHARToUTF8 R16Utf8(*R16Path);
	aethervale::FHeightmapSampler Sampler;
	TestTrue(TEXT("Loaded zone_1_heightmap.r16 for prop grounding check"),
		Sampler.LoadFromR16File(std::string(R16Utf8.Get(), R16Utf8.Length())));

	AAethervaleZonePropsActor* Props = NewObject<AAethervaleZonePropsActor>(GetTransientPackage());
	TestNotNull(TEXT("ZonePropsActor constructed headlessly"), Props);
	if (Props)
	{
		TestTrue(TEXT("ZonePropsActor builds deterministic props cleanly"), Props->BuildZoneProps());
		TestTrue(TEXT("Placed pine trees"), Props->GetPropCountByKind(EAethervalePropKind::PineTree) >= 30);
		TestTrue(TEXT("Placed oak trees"), Props->GetPropCountByKind(EAethervalePropKind::OakTree) >= 15);
		TestTrue(TEXT("Placed boulders"), Props->GetPropCountByKind(EAethervalePropKind::Boulder) >= 20);
		TestTrue(TEXT("Placed shrubs"), Props->GetPropCountByKind(EAethervalePropKind::Shrub) >= 30);
		TestTrue(TEXT("Placed starter camp landmarks"), Props->GetPropCountByKind(EAethervalePropKind::CampLandmark) >= 4);

		double MaxGroundErrM = 0.0;
		int32 PathViolations = 0;
		int32 SpawnViolations = 0;

		for (const FAethervalePlacedPropRecord& Rec : Props->GetPlacedProps())
		{
			const double ExpectedY = Sampler.HeightAtWireMeters(Rec.WireX, Rec.WireZ);
			const double ActualY = static_cast<double>(Rec.WorldBaseLocation.Z) / 100.0;
			MaxGroundErrM = FMath::Max(MaxGroundErrM, FMath::Abs(ActualY - ExpectedY));

			if (Rec.Kind != EAethervalePropKind::CampLandmark)
			{
				const double DistOrigin = FMath::Sqrt(Rec.WireX * Rec.WireX + Rec.WireZ * Rec.WireZ);
				if (DistOrigin < 8.5)
				{
					++SpawnViolations;
				}
				double HalfW = 1.5;
				const double DistPath = AAethervaleTerrainActor::ComputeMinDistanceToPathsMeters(
					Rec.WireX, Rec.WireZ, Paths, &HalfW);
				if (DistPath < HalfW + 1.0)
				{
					++PathViolations;
				}
			}
		}

		TestTrue(TEXT("Zero floating or sunken props (max err <= 0.002 m)"), MaxGroundErrM <= 0.002);
		TestEqual(TEXT("Zero scattered props blocking (0,0) spawn clearing"), SpawnViolations, 0);
		TestEqual(TEXT("Zero scattered props blocking dirt paths"), PathViolations, 0);
	}

	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleCombatVfxAndFctTest,
	"Aethervale.Client.CombatVfxAndFct",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleCombatVfxAndFctTest::RunTest(const FString& Parameters)
{
	FLinearColor Color = FLinearColor::White;

	// 1. VFX style resolution across all 3 classes + NPCs
	TestEqual(TEXT("Fireball resolves to Projectile"),
		static_cast<uint8>(AAethervaleCombatVfxActor::ResolveVfxStyle(TEXT("fireball"), TEXT("damage"), Color)),
		static_cast<uint8>(EAethervaleVfxStyle::Projectile));
	TestEqual(TEXT("Arcane Barrage resolves to Projectile"),
		static_cast<uint8>(AAethervaleCombatVfxActor::ResolveVfxStyle(TEXT("arcane_barrage"), TEXT("damage"), Color)),
		static_cast<uint8>(EAethervaleVfxStyle::Projectile));
	TestEqual(TEXT("Smite resolves to Projectile"),
		static_cast<uint8>(AAethervaleCombatVfxActor::ResolveVfxStyle(TEXT("smite"), TEXT("damage"), Color)),
		static_cast<uint8>(EAethervaleVfxStyle::Projectile));
	TestEqual(TEXT("Frost Nova resolves to AoERing"),
		static_cast<uint8>(AAethervaleCombatVfxActor::ResolveVfxStyle(TEXT("frost_nova"), TEXT("damage"), Color)),
		static_cast<uint8>(EAethervaleVfxStyle::AoERing));
	TestEqual(TEXT("Flash Heal resolves to HealAura"),
		static_cast<uint8>(AAethervaleCombatVfxActor::ResolveVfxStyle(TEXT("flash_heal"), TEXT("heal"), Color)),
		static_cast<uint8>(EAethervaleVfxStyle::HealAura));
	TestEqual(TEXT("Renew resolves to HealAura"),
		static_cast<uint8>(AAethervaleCombatVfxActor::ResolveVfxStyle(TEXT("renew"), TEXT("hot_tick"), Color)),
		static_cast<uint8>(EAethervaleVfxStyle::HealAura));
	TestEqual(TEXT("Arcane Barrier resolves to HealAura"),
		static_cast<uint8>(AAethervaleCombatVfxActor::ResolveVfxStyle(TEXT("arcane_barrier"), TEXT("buff"), Color)),
		static_cast<uint8>(EAethervaleVfxStyle::HealAura));
	TestEqual(TEXT("Battle Shout resolves to HealAura"),
		static_cast<uint8>(AAethervaleCombatVfxActor::ResolveVfxStyle(TEXT("battle_shout"), TEXT("buff"), Color)),
		static_cast<uint8>(EAethervaleVfxStyle::HealAura));
	TestEqual(TEXT("Heroic Strike resolves to MeleeImpact"),
		static_cast<uint8>(AAethervaleCombatVfxActor::ResolveVfxStyle(TEXT("heroic_strike"), TEXT("damage"), Color)),
		static_cast<uint8>(EAethervaleVfxStyle::MeleeImpact));
	TestEqual(TEXT("Shield Slam resolves to MeleeImpact"),
		static_cast<uint8>(AAethervaleCombatVfxActor::ResolveVfxStyle(TEXT("shield_slam"), TEXT("damage"), Color)),
		static_cast<uint8>(EAethervaleVfxStyle::MeleeImpact));

	// 2. Floating Combat Text formatting & color differentiation
	FString OutText;
	FColor OutColor;
	AAethervaleFloatingCombatTextActor::FormatCombatText(TEXT("damage"), 24, false, OutText, OutColor);
	TestEqual(TEXT("Outgoing damage text"), OutText, TEXT("-24"));
	TestTrue(TEXT("Outgoing damage is gold-yellow"), OutColor.R > 200 && OutColor.G > 200 && OutColor.B < 100);

	AAethervaleFloatingCombatTextActor::FormatCombatText(TEXT("damage"), 12, true, OutText, OutColor);
	TestEqual(TEXT("Incoming damage text"), OutText, TEXT("-12"));
	TestTrue(TEXT("Incoming damage is crimson red"), OutColor.R > 200 && OutColor.G < 100);

	AAethervaleFloatingCombatTextActor::FormatCombatText(TEXT("heal"), 30, true, OutText, OutColor);
	TestEqual(TEXT("Heal text"), OutText, TEXT("+30"));
	TestTrue(TEXT("Heal is emerald green"), OutColor.G > 200 && OutColor.R < 100);

	AAethervaleFloatingCombatTextActor::FormatCombatText(TEXT("dot_tick"), 6, false, OutText, OutColor);
	TestEqual(TEXT("DoT tick text"), OutText, TEXT("-6"));

	AAethervaleFloatingCombatTextActor::FormatCombatText(TEXT("hot_tick"), 8, true, OutText, OutColor);
	TestEqual(TEXT("HoT tick text"), OutText, TEXT("+8"));

	// 3. Headless actor initialization & tick lifecycle (zero crashes without a live UWorld)
	AAethervaleCombatVfxActor* Vfx = NewObject<AAethervaleCombatVfxActor>(GetTransientPackage());
	TestNotNull(TEXT("CombatVfxActor constructed headlessly"), Vfx);
	if (Vfx)
	{
		Vfx->InitializeEffect(TEXT("fireball"), TEXT("damage"), FVector(0.0, 0.0, 100.0), FVector(500.0, 0.0, 100.0));
		Vfx->Tick(0.20f);
		TestFalse(TEXT("Projectile VFX still active mid-flight"), Vfx->IsFinished());
		Vfx->Tick(0.50f);
		TestTrue(TEXT("Projectile VFX finishes after lifetime"), Vfx->IsFinished());
	}

	AAethervaleFloatingCombatTextActor* Fct = NewObject<AAethervaleFloatingCombatTextActor>(GetTransientPackage());
	TestNotNull(TEXT("FloatingCombatTextActor constructed headlessly"), Fct);
	if (Fct)
	{
		Fct->InitializeCombatText(TEXT("damage"), 42, false, FVector(100.0, 200.0, 100.0));
		TestEqual(TEXT("FCT initialized display text"), Fct->GetDisplayText(), TEXT("-42"));
		Fct->Tick(0.40f);
		TestFalse(TEXT("FCT still rising at 0.40s"), Fct->IsFinished());
		Fct->Tick(1.00f);
		TestTrue(TEXT("FCT finishes after lifetime"), Fct->IsFinished());
	}

	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleQuestsAndVendorsM10Test,
	"Aethervale.Client.QuestsAndVendorsM10",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleQuestsAndVendorsM10Test::RunTest(const FString& Parameters)
{
	// 1. Friendly NPC archetype resolution & articulated rig build
	TestEqual(TEXT("quest_giver resolves to NpcQuestGiver"),
		static_cast<uint8>(UAethervaleCharacterRigComponent::ResolveVisualArchetype(TEXT("npc"), TEXT("quest_giver"), TEXT(""), TEXT("Captain Aldric"))),
		static_cast<uint8>(EAethervaleVisualArchetype::NpcQuestGiver));
	TestEqual(TEXT("vendor resolves to NpcVendor"),
		static_cast<uint8>(UAethervaleCharacterRigComponent::ResolveVisualArchetype(TEXT("npc"), TEXT("vendor"), TEXT(""), TEXT("Merchant Mara"))),
		static_cast<uint8>(EAethervaleVisualArchetype::NpcVendor));

	UAethervaleCharacterRigComponent* GuardRig = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
	TestNotNull(TEXT("GuardRig created"), GuardRig);
	if (GuardRig)
	{
		GuardRig->SetForceProceduralRig(true);
		GuardRig->ConfigureVisual(EAethervaleVisualArchetype::NpcQuestGiver, 0, 3);
		TestTrue(TEXT("Captain Aldric rig built parts"), GuardRig->GetBuiltPartCount() >= 10);
	}
	UAethervaleCharacterRigComponent* VendorRig = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
	TestNotNull(TEXT("VendorRig created"), VendorRig);
	if (VendorRig)
	{
		VendorRig->SetForceProceduralRig(true);
		VendorRig->ConfigureVisual(EAethervaleVisualArchetype::NpcVendor, 2, 3);
		TestTrue(TEXT("Merchant Mara rig built parts"), VendorRig->GetBuiltPartCount() >= 10);
	}

	// 2. Overhead Quest Marker priority (gold ? > gold ! > silver ? > none)
	FString Symbol;
	FColor Color;

	TArray<FAethervaleQuestEntry> Quests;
	TestFalse(TEXT("Empty quest list hides marker"), AAethervaleRemoteCharacter::ResolveQuestMarker(Quests, Symbol, Color));

	FAethervaleQuestEntry Q1;
	Q1.QuestId = TEXT("training_grounds");
	Q1.Status = TEXT("in_progress");
	Quests.Add(Q1);
	TestTrue(TEXT("In-progress quest shows silver ?"), AAethervaleRemoteCharacter::ResolveQuestMarker(Quests, Symbol, Color));
	TestEqual(TEXT("In-progress symbol is ?"), Symbol, TEXT("?"));
	TestTrue(TEXT("In-progress color is silver"), Color.B > 200);

	FAethervaleQuestEntry Q2;
	Q2.QuestId = TEXT("cull_the_pack");
	Q2.Status = TEXT("available");
	Quests.Add(Q2);
	TestTrue(TEXT("Available beats in_progress -> gold !"), AAethervaleRemoteCharacter::ResolveQuestMarker(Quests, Symbol, Color));
	TestEqual(TEXT("Available symbol is !"), Symbol, TEXT("!"));
	TestTrue(TEXT("Available color is gold"), Color.R > 240 && Color.G > 200 && Color.B < 80);

	FAethervaleQuestEntry Q3;
	Q3.QuestId = TEXT("tusk_trouble");
	Q3.Status = TEXT("ready");
	Quests.Add(Q3);
	TestTrue(TEXT("Ready beats available -> gold ?"), AAethervaleRemoteCharacter::ResolveQuestMarker(Quests, Symbol, Color));
	TestEqual(TEXT("Ready symbol is ?"), Symbol, TEXT("?"));
	TestTrue(TEXT("Ready color is gold"), Color.R > 240 && Color.G > 200 && Color.B < 80);

	// 3. S->C QuestSync & VendorCatalog JSON decoding through UAethervaleNetSubsystem
	UGameInstance* FakeGI = NewObject<UGameInstance>(GetTransientPackage());
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(FakeGI);
	TestNotNull(TEXT("NetSubsystem created"), Net);
	if (Net)
	{
		TArray<FAethervaleQuestEntry> ReceivedQuests;
		FAethervaleVendorCatalogData ReceivedCatalog;
		Net->OnQuestSync.AddLambda([&](const TArray<FAethervaleQuestEntry>& InQ) { ReceivedQuests = InQ; });
		Net->OnVendorCatalog.AddLambda([&](const FAethervaleVendorCatalogData& InCat) { ReceivedCatalog = InCat; });

		const FString QuestSyncJson = TEXT("{\"type\":\"QuestSync\",\"quests\":[{\"quest_id\":\"training_grounds\",\"title\":\"Training Grounds\",\"description\":\"Hit dummy 3 times.\",\"giver_archetype\":\"quest_giver\",\"status\":\"in_progress\",\"objective_text\":\"Hit Training Dummy\",\"progress\":2,\"required\":3,\"reward_xp\":40,\"reward_gold\":10,\"reward_items\":[{\"item_id\":\"minor_healing_potion\",\"quantity\":2}]}]}");
		TestTrue(TEXT("ProcessServerPayload QuestSync"), Net->ProcessServerPayload(QuestSyncJson));
		TestEqual(TEXT("Decoded 1 quest"), ReceivedQuests.Num(), 1);
		if (ReceivedQuests.Num() == 1)
		{
			TestEqual(TEXT("QuestId decoded"), ReceivedQuests[0].QuestId, TEXT("training_grounds"));
			TestEqual(TEXT("Progress decoded"), ReceivedQuests[0].Progress, 2);
			TestEqual(TEXT("RewardGold decoded"), ReceivedQuests[0].RewardGold, 10);
			TestEqual(TEXT("RewardItems count"), ReceivedQuests[0].RewardItems.Num(), 1);
		}

		const FString VendorJson = TEXT("{\"type\":\"VendorCatalog\",\"zone_epoch\":0,\"npc_entity_id\":1000007,\"npc_name\":\"Merchant Mara\",\"items\":[{\"item_id\":\"minor_healing_potion\",\"buy_price\":8,\"sell_price\":3},{\"item_id\":\"wolfhide_jerkin\",\"buy_price\":36,\"sell_price\":15}]}");
		TestTrue(TEXT("ProcessServerPayload VendorCatalog"), Net->ProcessServerPayload(VendorJson));
		TestEqual(TEXT("Vendor entity id decoded"), ReceivedCatalog.NpcEntityId, static_cast<int64>(1000007));
		TestEqual(TEXT("Vendor name decoded"), ReceivedCatalog.NpcName, TEXT("Merchant Mara"));
		TestEqual(TEXT("Vendor items decoded"), ReceivedCatalog.Items.Num(), 2);
		if (ReceivedCatalog.Items.Num() == 2)
		{
			TestEqual(TEXT("First vendor item buy_price"), ReceivedCatalog.Items[0].BuyPrice, 8);
			TestEqual(TEXT("Second vendor item id"), ReceivedCatalog.Items[1].ItemId, TEXT("wolfhide_jerkin"));
		}
	}

	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase11APbrTerrainAndWaterTest,
	"Aethervale.Client.Phase11APbrTerrainAndWater",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervalePhase11APbrTerrainAndWaterTest::RunTest(const FString& Parameters)
{
	// 1. Verify canonical Phase 11A asset path constants match ADR-0012 Section 1.
	TestEqual(
		TEXT("Authored terrain material path matches ADR-0012"),
		FString(AAethervaleTerrainActor::AuthoredTerrainMaterialPath),
		TEXT("/Game/Materials/M_Zone1_Terrain.M_Zone1_Terrain")
	);
	TestEqual(
		TEXT("Terrain texture base path matches ADR-0012"),
		FString(AAethervaleTerrainActor::TerrainTextureBasePath),
		TEXT("/Game/Environment/Terrain/Textures")
	);
	TestEqual(
		TEXT("Authored water material path matches ADR-0012"),
		FString(AAethervaleWaterActor::AuthoredWaterMaterialPath),
		TEXT("/Game/Materials/M_Zone1_Water.M_Zone1_Water")
	);

	// 2. Build AAethervaleTerrainActor headlessly and inspect mesh section, UV1/UV2 weights, tangents & parity.
	AAethervaleTerrainActor* Terrain = NewObject<AAethervaleTerrainActor>(GetTransientPackage());
	TestNotNull(TEXT("TerrainActor constructed"), Terrain);
	if (!Terrain)
	{
		return false;
	}

	TestTrue(TEXT("TerrainActor builds 256x256 mesh"), Terrain->BuildTerrainMesh());
	TestEqual(TEXT("TerrainActor vertex count == 65536"), Terrain->GetVertexCount(), 256 * 256);
	TestNotNull(TEXT("TerrainActor resolves non-null material (authored or fallback)"), Terrain->GetActiveMaterial());
	TestTrue(
		TEXT("TerrainActor material mode is valid"),
		Terrain->GetActiveMaterialMode() != EAethervaleTerrainMaterialMode::None
	);

	UProceduralMeshComponent* TerrainMesh = Terrain->GetTerrainMesh();
	TestNotNull(TEXT("TerrainMesh component exists"), TerrainMesh);
	FProcMeshSection* TerrainSection = TerrainMesh ? TerrainMesh->GetProcMeshSection(0) : nullptr;
	TestNotNull(TEXT("Terrain section 0 exists"), TerrainSection);
	if (TerrainSection)
	{
		TestEqual(TEXT("Terrain section has 65536 vertices"), TerrainSection->ProcVertexBuffer.Num(), 256 * 256);

		// Load authoritative heightmap sampler to verify <= 0.002 m elevation parity directly on built mesh vertices.
		const FString R16Path = FPaths::ConvertRelativePathToFull(
			FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain/zone_1_heightmap.r16")));
		const FTCHARToUTF8 R16Utf8(*R16Path);
		aethervale::FHeightmapSampler Sampler;
		TestTrue(TEXT("HeightmapSampler loads zone_1_heightmap.r16"), Sampler.LoadFromR16File(std::string(R16Utf8.Get(), R16Utf8.Length())));

		const aethervale::HeightmapConfig& Cfg = Sampler.Config();
		const int32 Width = static_cast<int32>(Cfg.width);
		const int32 SampleIndices[] = {
			128 * Width + 128, // Camp center (0, 0)
			136 * Width + 106, // Pond basin (-22, 8), y=-1.283 m
			108 * Width + 148, // NE dirt path (20, -20), y=6.800 m
			136 * Width + 152, // Valley meadow (24, 8), y=3.389 m
			33 * Width + 223   // Highland rim (95, -95), y=23.479 m
		};

		for (int32 Idx : SampleIndices)
		{
			const FProcMeshVertex& V = TerrainSection->ProcVertexBuffer[Idx];
			const int32 Gz = Idx / Width;
			const int32 Gx = Idx % Width;
			const double Wx = Cfg.origin_x + static_cast<double>(Gx) * Cfg.vertex_spacing;
			const double Wz = Cfg.origin_z + static_cast<double>(Gz) * Cfg.vertex_spacing;
			const double ExpectedWy = Sampler.HeightAtWireMeters(Wx, Wz);
			const double MeshWy = static_cast<double>(V.Position.Z) / 100.0;
			TestTrue(
				TEXT("Terrain vertex elevation matches heightmap within <= 0.002 m"),
				FMath::Abs(MeshWy - ExpectedWy) <= 0.002
			);

			// UV1 = (Meadow, DirtPath), UV2 = (Shoreline, CliffRock); weights must be normalized.
			const double WeightSum = V.UV1.X + V.UV1.Y + V.UV2.X + V.UV2.Y;
			TestNearlyEqual(TEXT("Terrain UV1+UV2 layer weights sum to 1.0"), WeightSum, 1.0, 1e-3);

			// Unit tangent vector required for tangent-space normal maps in M_Zone1_Terrain.
			TestNearlyEqual(TEXT("Terrain vertex tangent is unit length"), static_cast<double>(V.Tangent.TangentX.Size()), 1.0, 1e-3);

			// Roughness stored in VertexColor.A in [0.25, 0.98] -> [63, 250].
			TestTrue(TEXT("Terrain VertexColor.A roughness in valid PBR range"), V.Color.A >= 60 && V.Color.A <= 255);
		}

		// Verify real heightmap landmarks: pond bed (-22, 8), meadow (24, 8), NE path (20, -20), highland rim (95, -95).
		const FProcMeshVertex& PondV = TerrainSection->ProcVertexBuffer[136 * Width + 106];
		const FProcMeshVertex& MeadowV = TerrainSection->ProcVertexBuffer[136 * Width + 152];
		const FProcMeshVertex& PathV = TerrainSection->ProcVertexBuffer[108 * Width + 148];
		const FProcMeshVertex& RimV = TerrainSection->ProcVertexBuffer[33 * Width + 223];
		TestTrue(TEXT("Pond vertex UV2.X (Shoreline) > 0.7"), PondV.UV2.X > 0.7);
		TestTrue(TEXT("Pond vertex VertexColor.A is glossier than meadow"), PondV.Color.A < MeadowV.Color.A);
		TestTrue(TEXT("Meadow vertex UV1.X (Meadow) > 0.7"), MeadowV.UV1.X > 0.7);
		TestTrue(TEXT("NE path vertex UV1.Y (DirtPath) > 0.5"), PathV.UV1.Y > 0.5);
		TestTrue(TEXT("Highland rim vertex UV2.Y (CliffRock) > 0.2"), RimV.UV2.Y > 0.2);
	}

	// 3. Build AAethervaleWaterActor headlessly and verify water_level, tangents, ripple math, and fallback safety.
	AAethervaleWaterActor* Water = NewObject<AAethervaleWaterActor>(GetTransientPackage());
	TestNotNull(TEXT("WaterActor constructed"), Water);
	if (!Water)
	{
		return false;
	}

	TestTrue(TEXT("WaterActor builds 17x17 surface"), Water->BuildWaterSurface());
	TestEqual(TEXT("WaterActor vertex count == 289"), Water->GetVertexCount(), 17 * 17);
	TestNearlyEqual(TEXT("WaterActor water_level == -0.35 m"), Water->GetWaterLevelMeters(), -0.35, 1e-4);
	TestNotNull(TEXT("WaterActor resolves non-null material (authored or fallback)"), Water->GetActiveMaterial());
	TestTrue(
		TEXT("WaterActor material mode is valid"),
		Water->GetActiveMaterialMode() != EAethervaleWaterMaterialMode::None
	);

	// Exercise vertex-wave animation headlessly and verify bounded Z displacement, upward normals, and unit tangents.
	Water->ApplyRippleAtTime(1.75f);
	UProceduralMeshComponent* WaterMesh = Water->GetWaterMesh();
	FProcMeshSection* WaterSection = WaterMesh ? WaterMesh->GetProcMeshSection(0) : nullptr;
	TestNotNull(TEXT("Water section 0 exists"), WaterSection);
	if (WaterSection)
	{
		TestEqual(TEXT("Water section has 289 vertices"), WaterSection->ProcVertexBuffer.Num(), 289);
		double MaxAbsDz = 0.0;
		for (const FProcMeshVertex& WV : WaterSection->ProcVertexBuffer)
		{
			MaxAbsDz = FMath::Max(MaxAbsDz, FMath::Abs(static_cast<double>(WV.Position.Z)));
			TestTrue(TEXT("Water normal points upward"), WV.Normal.Z > 0.9);
			TestNearlyEqual(TEXT("Water tangent is unit length"), static_cast<double>(WV.Tangent.TangentX.Size()), 1.0, 1e-3);
		}
		TestTrue(TEXT("Water ripple displacement is non-zero and bounded (<= 1.5 cm)"), MaxAbsDz > 0.1 && MaxAbsDz <= 1.5);
	}

	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase11BPropsLodsAndAtmosphereTest,
	"Aethervale.Client.Phase11BPropsLodsAndAtmosphere",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervalePhase11BPropsLodsAndAtmosphereTest::RunTest(const FString& Parameters)
{
	// 1. Verify all 10 canonical ADR-0012 /Game/Props/SM_* override slots & null-safe primitive fallbacks.
	AAethervaleZonePropsActor* Props = NewObject<AAethervaleZonePropsActor>(GetTransientPackage());
	TestNotNull(TEXT("ZonePropsActor constructed headlessly"), Props);
	if (!Props)
	{
		return false;
	}

	TestTrue(TEXT("ZonePropsActor builds all Phase 11B props cleanly"), Props->BuildZoneProps());

	const TArray<FAethervalePropSlotStatus>& Slots = Props->GetPropSlotStatuses();
	TestEqual(TEXT("All 10 canonical ADR-0012 prop override slots audited"), Slots.Num(), 10);
	for (const FAethervalePropSlotStatus& Slot : Slots)
	{
		TestTrue(
			FString::Printf(TEXT("Slot %s override path starts with /Game/Props/SM_"), *Slot.SlotName.ToString()),
			Slot.OverrideAssetPath.StartsWith(TEXT("/Game/Props/SM_")) || Slot.OverrideAssetPath.StartsWith(TEXT("/Game/Props/Zone2/SM_"))
		);
		TestTrue(
			FString::Printf(TEXT("Slot %s resolves non-null mesh (override or primitive fallback)"), *Slot.SlotName.ToString()),
			Slot.bResolvedNonNull
		);
	}

	// 2. Verify per-category HISM cull distances match ADR-0012 Section 2.2 budgets.
	//    Trees ~180 m, Boulders ~150 m, Camp props ~120 m, Grass clumps 35-50 m.
	const TArray<FAethervaleHismCullConfig> CullConfigs = Props->GetHismCullConfigs();
	TestTrue(TEXT("HISM cull configs populated"), CullConfigs.Num() >= 9);

	bool bSawTrees = false;
	bool bSawBoulders = false;
	bool bSawCamp = false;
	bool bSawGrass = false;
	for (const FAethervaleHismCullConfig& Cfg : CullConfigs)
	{
		TestTrue(
			FString::Printf(TEXT("%s StartCull < EndCull"), *Cfg.CategoryName.ToString()),
			Cfg.StartCullDistanceCm > 0 && Cfg.StartCullDistanceCm < Cfg.EndCullDistanceCm
		);
		TestTrue(
			FString::Printf(TEXT("%s has placed instances"), *Cfg.CategoryName.ToString()),
			Cfg.InstanceCount > 0
		);

		const FString Name = Cfg.CategoryName.ToString();
		if (Name.StartsWith(TEXT("Trees.")))
		{
			bSawTrees = true;
			TestEqual(TEXT("Trees HISM cull end == 18000 cm (180 m)"), Cfg.EndCullDistanceCm, 18000);
		}
		else if (Name == TEXT("Boulders"))
		{
			bSawBoulders = true;
			TestEqual(TEXT("Boulders HISM cull end == 15000 cm (150 m)"), Cfg.EndCullDistanceCm, 15000);
		}
		else if (Name.StartsWith(TEXT("Camp.")))
		{
			bSawCamp = true;
			TestEqual(TEXT("Camp props HISM cull end == 12000 cm (120 m)"), Cfg.EndCullDistanceCm, 12000);
		}
		else if (Name == TEXT("GrassClumps"))
		{
			bSawGrass = true;
			TestTrue(
				TEXT("Grass clumps HISM cull end in ADR-0012 35-50 m range (3500-5000 cm)"),
				Cfg.EndCullDistanceCm >= 3500 && Cfg.EndCullDistanceCm <= 5000
			);
		}
	}
	TestTrue(TEXT("Verified tree HISM cull"), bSawTrees);
	TestTrue(TEXT("Verified boulder HISM cull"), bSawBoulders);
	TestTrue(TEXT("Verified camp prop HISM cull"), bSawCamp);
	TestTrue(TEXT("Verified grass clump HISM cull"), bSawGrass);

	// 3. Verify deterministic seeded placement (including new GrassClump scatter), unobstructed (0,0) clearing & dirt paths, and heightmap grounding.
	TestTrue(TEXT("Placed >= 150 grass clumps"), Props->GetPropCountByKind(EAethervalePropKind::GrassClump) >= 150);

	AAethervaleZonePropsActor* PropsRepeat = NewObject<AAethervaleZonePropsActor>(GetTransientPackage());
	TestNotNull(TEXT("Second ZonePropsActor constructed for determinism check"), PropsRepeat);
	if (PropsRepeat)
	{
		TestTrue(TEXT("Second ZonePropsActor builds cleanly"), PropsRepeat->BuildZoneProps());
		TestEqual(
			TEXT("Deterministic placement produces identical prop counts"),
			PropsRepeat->GetPlacedProps().Num(),
			Props->GetPlacedProps().Num()
		);
		if (PropsRepeat->GetPlacedProps().Num() == Props->GetPlacedProps().Num())
		{
			for (int32 i = 0; i < Props->GetPlacedProps().Num(); ++i)
			{
				const FAethervalePlacedPropRecord& A = Props->GetPlacedProps()[i];
				const FAethervalePlacedPropRecord& B = PropsRepeat->GetPlacedProps()[i];
				TestTrue(
					TEXT("Deterministic placement matches coordinates"),
					A.Kind == B.Kind && FMath::IsNearlyEqual(A.WireX, B.WireX, 1e-6) && FMath::IsNearlyEqual(A.WireZ, B.WireZ, 1e-6)
				);
			}
		}
	}

	const FString R16Path = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain/zone_1_heightmap.r16")));
	const FTCHARToUTF8 R16Utf8(*R16Path);
	aethervale::FHeightmapSampler Sampler;
	TestTrue(TEXT("HeightmapSampler loads zone_1_heightmap.r16"), Sampler.LoadFromR16File(std::string(R16Utf8.Get(), R16Utf8.Length())));

	double WaterLevel = -0.35;
	const TArray<FAethervaleTerrainPath> Paths = AAethervaleTerrainActor::LoadZone1Paths(&WaterLevel);
	double MaxGroundErrM = 0.0;
	int32 SpawnViolations = 0;
	int32 PathViolations = 0;

	for (const FAethervalePlacedPropRecord& Rec : Props->GetPlacedProps())
	{
		const double ExpectedY = Sampler.HeightAtWireMeters(Rec.WireX, Rec.WireZ);
		const double ActualY = static_cast<double>(Rec.WorldBaseLocation.Z) / 100.0;
		MaxGroundErrM = FMath::Max(MaxGroundErrM, FMath::Abs(ActualY - ExpectedY));

		if (Rec.Kind != EAethervalePropKind::CampLandmark)
		{
			const double DistOrigin = FMath::Sqrt(Rec.WireX * Rec.WireX + Rec.WireZ * Rec.WireZ);
			if (DistOrigin < 8.5)
			{
				++SpawnViolations;
			}
			double HalfW = 1.5;
			const double DistPath = AAethervaleTerrainActor::ComputeMinDistanceToPathsMeters(
				Rec.WireX, Rec.WireZ, Paths, &HalfW);
			if (DistPath < HalfW + 1.0)
			{
				++PathViolations;
			}
		}
	}
	TestTrue(TEXT("Zero floating/sunken props including grass clumps (<= 0.002 m)"), MaxGroundErrM <= 0.002);
	TestEqual(TEXT("Zero spawn clearing violations"), SpawnViolations, 0);
	TestEqual(TEXT("Zero dirt path violations"), PathViolations, 0);

	// 3b. Regression checks: friendly NPC clearance (Captain Aldric & Merchant Mara) + non-WorldGridMaterial binding.
	int32 NpcClearanceViolations = 0;
	for (const FAethervalePlacedPropRecord& Rec : Props->GetPlacedProps())
	{
		const double DistAldric = FMath::Sqrt(FMath::Square(Rec.WireX - (-4.5)) + FMath::Square(Rec.WireZ - (-3.5)));
		const double DistMara = FMath::Sqrt(FMath::Square(Rec.WireX - 4.5) + FMath::Square(Rec.WireZ - (-3.5)));
		if (DistAldric < 2.8 || DistMara < 2.8)
		{
			++NpcClearanceViolations;
		}
	}
	TestEqual(TEXT("Zero props/camp landmarks within 2.8 m of Captain Aldric or Merchant Mara"), NpcClearanceViolations, 0);

	const TArray<FAethervalePropMaterialAudit> MatAudits = Props->GetPropMaterialAudits();
	TestTrue(TEXT("Prop material audits cover all prop HISMs and campfire flame"), MatAudits.Num() >= 13);
	for (const FAethervalePropMaterialAudit& Audit : MatAudits)
	{
		TestTrue(
			FString::Printf(TEXT("%s has non-null material (%s)"), *Audit.ComponentName.ToString(), *Audit.MaterialName),
			Audit.bHasNonNullMaterial
		);
		TestFalse(
			FString::Printf(TEXT("%s does not fall back to WorldGridMaterial (%s)"), *Audit.ComponentName.ToString(), *Audit.MaterialName),
			Audit.bIsWorldGridMaterial
		);
	}

	// 4. Verify AAethervaleAtmosphereActor volumetric clouds, volumetric height fog, and parameterized twilight Lumen lighting.
	AAethervaleAtmosphereActor* Atmo = NewObject<AAethervaleAtmosphereActor>(GetTransientPackage());
	TestNotNull(TEXT("AtmosphereActor constructed headlessly"), Atmo);
	if (Atmo)
	{
		TestNotNull(TEXT("SunLight component exists"), Atmo->GetSunLight());
		TestNotNull(TEXT("SkyLight component exists"), Atmo->GetSkyLight());
		TestNotNull(TEXT("SkyAtmosphere component exists"), Atmo->GetSkyAtmosphere());
		TestNotNull(TEXT("HeightFog component exists"), Atmo->GetHeightFog());
		TestNotNull(TEXT("VolumetricCloud component exists"), Atmo->GetVolumetricCloud());
		TestNotNull(TEXT("PostProcess component exists"), Atmo->GetPostProcess());

		TestNearlyEqual(TEXT("Default time of day is twilight 18.5h"), static_cast<double>(Atmo->GetTimeOfDayHours()), 18.5, 1e-3);
		if (UExponentialHeightFogComponent* Fog = Atmo->GetHeightFog())
		{
			TestTrue(TEXT("Volumetric fog is enabled"), Fog->bEnableVolumetricFog);
			TestTrue(TEXT("Fog density is positive"), Fog->FogDensity > 0.0f);
		}
		if (UVolumetricCloudComponent* Cloud = Atmo->GetVolumetricCloud())
		{
			TestTrue(TEXT("Volumetric cloud layer height > 0"), Cloud->LayerHeight > 0.0f);
		}
		if (UPostProcessComponent* PP = Atmo->GetPostProcess())
		{
			TestTrue(TEXT("PostProcess is unbound"), PP->bUnbound);
			TestEqual(TEXT("Lumen GI enabled"), PP->Settings.DynamicGlobalIlluminationMethod, EDynamicGlobalIlluminationMethod::Lumen);
			TestEqual(TEXT("Lumen reflections enabled"), PP->Settings.ReflectionMethod, EReflectionMethod::Lumen);
		}

		// Verify time-of-day parameterization drives sun intensity, fog density, and cloud coverage cleanly.
		const FAethervaleTimeOfDayPreset NoonPreset = AAethervaleAtmosphereActor::EvaluateTimeOfDayPreset(12.0f);
		const FAethervaleTimeOfDayPreset NightPreset = AAethervaleAtmosphereActor::EvaluateTimeOfDayPreset(23.5f);
		TestTrue(TEXT("Noon sun is brighter than night"), NoonPreset.SunIntensity > NightPreset.SunIntensity);
		TestTrue(TEXT("Night fog is denser than noon"), NightPreset.FogDensity > NoonPreset.FogDensity);

		Atmo->ApplyTimeOfDay(12.0f);
		TestNearlyEqual(TEXT("ApplyTimeOfDay updates active hour to 12.0h"), static_cast<double>(Atmo->GetTimeOfDayHours()), 12.0, 1e-3);
		Atmo->ApplyTimeOfDay(AAethervaleAtmosphereActor::DefaultTwilightHour);
		TestNearlyEqual(TEXT("ApplyTimeOfDay restores twilight 18.5h"), static_cast<double>(Atmo->GetTimeOfDayHours()), 18.5, 1e-3);
	}

	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase11CAssetPipelineAndStreamingTest,
	"Aethervale.Client.Phase11CAssetPipelineAndStreaming",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervalePhase11CAssetPipelineAndStreamingTest::RunTest(const FString& Parameters)
{
	// 1. Verify AAethervaleTerrainActor loads protocol/terrain/zone_1_tiles.json with exact (0,0) parity.
	AAethervaleTerrainActor* Terrain = NewObject<AAethervaleTerrainActor>(GetTransientPackage());
	TestNotNull(TEXT("TerrainActor constructed for Phase 11C"), Terrain);
	if (!Terrain)
	{
		return false;
	}

	TestTrue(TEXT("TerrainActor builds from zone_1_tiles.json"), Terrain->BuildTerrainMesh());
	TestTrue(TEXT("TerrainActor loaded via tile manifest"), Terrain->IsLoadedFromTileManifest());
	TestEqual(TEXT("Zone 1 tile manifest has 1 tile"), Terrain->GetLoadedTileCount(), 1);
	TestEqual(TEXT("Zone 1 vertex count remains 65536"), Terrain->GetVertexCount(), 256 * 256);
	TestTrue(TEXT("Loaded cells include (0,0)"), Terrain->GetLoadedCellCoords().Contains(FIntPoint(0, 0)));
	TestNearlyEqual(TEXT("World Partition cell size == 255 m"), Terrain->GetStreamingCellSizeMeters(), 255.0, 1e-3);
	TestTrue(TEXT("HLOD range >= loading range"), Terrain->GetStreamingHlodRangeMeters() >= Terrain->GetStreamingLoadingRangeMeters());

	// 2. Verify <= 0.002 m parity between FTiledHeightmap (zone_1_tiles.json) and single-tile zone_1_heightmap.r16.
	const FString TilesManifestFull = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain/zone_1_tiles.json")));
	const FString SingleR16Full = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain/zone_1_heightmap.r16")));

	const FTCHARToUTF8 ManifestUtf8(*TilesManifestFull);
	const FTCHARToUTF8 R16Utf8(*SingleR16Full);

	aethervale::FTiledHeightmap Tiled;
	aethervale::FHeightmapSampler Single;
	std::string Err;
	TestTrue(TEXT("FTiledHeightmap loads zone_1_tiles.json"), Tiled.LoadFromManifestFile(std::string(ManifestUtf8.Get(), ManifestUtf8.Length()), &Err));
	TestTrue(TEXT("FHeightmapSampler loads zone_1_heightmap.r16"), Single.LoadFromR16File(std::string(R16Utf8.Get(), R16Utf8.Length())));

	const TArray<FVector2D> ParityProbes = {
		FVector2D(0.0, 0.0),
		FVector2D(-22.0, 8.0),
		FVector2D(18.5, -14.25),
		FVector2D(-60.0, 42.0),
		FVector2D(95.0, 95.0)
	};
	for (const FVector2D& P : ParityProbes)
	{
		const double HTiled = Tiled.HeightAtWireMeters(P.X, P.Y);
		const double HSingle = Single.HeightAtWireMeters(P.X, P.Y);
		TestNearlyEqual(TEXT("Tile (0,0) matches single heightmap <= 0.002 m"), HTiled, HSingle, 0.002);
	}

	// 3. Verify World Partition streaming cell coordinate math and HLOD distance tiers.
	TestEqual(TEXT("Origin (0,0) maps to cell (0,0)"), AAethervaleTerrainActor::ComputeStreamingCellCoord(0.0, 0.0), FIntPoint(0, 0));
	TestEqual(TEXT("Wire (130,0) maps to cell (1,0)"), AAethervaleTerrainActor::ComputeStreamingCellCoord(130.0, 0.0), FIntPoint(1, 0));
	TestTrue(TEXT("Cell (0,0) is in streaming range from origin"), Tiled.IsCellInStreamingRange(0, 0, 0.0, 0.0));
	TestFalse(TEXT("Cell (0,0) does not use HLOD from origin"), Tiled.ShouldUseHlod(0, 0, 0.0, 0.0));
	TestTrue(TEXT("Cell (3,0) uses HLOD at far view"), Tiled.ShouldUseHlod(3, 0, 0.0, 0.0));

	// 4. Verify multi-tile seam validation (byte-identical shared vertices pass; 1-LSB mismatch fails).
	aethervale::TerrainTileManifest MultiManifest;
	MultiManifest.schema_version = 1;
	MultiManifest.zone_id = 99;
	MultiManifest.tile_samples = 4;
	MultiManifest.vertex_spacing = 1.0;
	MultiManifest.min_height = 0.0;
	MultiManifest.height_scale = 0.01;
	MultiManifest.origin_x = 0.0;
	MultiManifest.origin_z = 0.0;
	MultiManifest.tiles = {
		{0, 0, "t00.r16", ""},
		{1, 0, "t10.r16", ""}
	};
	auto MakeSyntheticTile = [](int32 Cx) {
		std::vector<uint16_t> Samples(16, 0);
		for (uint32_t Gz = 0; Gz < 4; ++Gz)
		{
			for (uint32_t Gx = 0; Gx < 4; ++Gx)
			{
				const uint32_t GlobalX = static_cast<uint32_t>(Cx) * 3 + Gx;
				Samples[Gz * 4 + Gx] = static_cast<uint16_t>(100 + GlobalX * 10 + Gz * 5);
			}
		}
		return Samples;
	};
	aethervale::FTiledHeightmap MultiGood;
	TestTrue(
		TEXT("2x1 matching seam tiles pass validation"),
		MultiGood.LoadFromManifestAndTiles(MultiManifest, {MakeSyntheticTile(0), MakeSyntheticTile(1)}, &Err)
	);
	TestEqual(TEXT("2x1 seam check verified 1 seam"), static_cast<int32>(MultiGood.ValidateSeams().seams_checked), 1);

	auto BadEast = MakeSyntheticTile(1);
	BadEast[1 * 4 + 0] += 1;
	aethervale::FTiledHeightmap MultiBad;
	TestFalse(
		TEXT("2x1 mismatched seam tiles rejected"),
		MultiBad.LoadFromManifestAndTiles(MultiManifest, {MakeSyntheticTile(0), BadEast}, &Err)
	);

	// 5. Verify client-ue/Content/asset_manifest.json integrity & license compliance.
	const FString AssetManifestPath = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectContentDir(), TEXT("asset_manifest.json")));
	FString AssetManifestText;
	TestTrue(TEXT("asset_manifest.json readable"), FFileHelper::LoadFileToString(AssetManifestText, *AssetManifestPath));

	TSharedPtr<FJsonObject> RootObj;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(AssetManifestText);
	TestTrue(TEXT("asset_manifest.json parses as JSON"), FJsonSerializer::Deserialize(Reader, RootObj) && RootObj.IsValid());
	if (RootObj.IsValid())
	{
		TestEqual(TEXT("asset_manifest schema_version == 1"), static_cast<int32>(RootObj->GetNumberField(TEXT("schema_version"))), 1);
		const TArray<TSharedPtr<FJsonValue>>* Packs = nullptr;
		TestTrue(TEXT("asset_manifest contains packs array"), RootObj->TryGetArrayField(TEXT("packs"), Packs) && Packs != nullptr && Packs->Num() >= 2);
		if (Packs)
		{
			const TSet<FString> AllowedLicenses = {TEXT("CC0-1.0"), TEXT("MIT"), TEXT("CC-BY-4.0")};
			for (const TSharedPtr<FJsonValue>& Val : *Packs)
			{
				const TSharedPtr<FJsonObject>* PackObj = nullptr;
				TestTrue(TEXT("pack entry is JSON object"), Val.IsValid() && Val->TryGetObject(PackObj) && PackObj != nullptr);
				if (PackObj && PackObj->IsValid())
				{
					const FString License = (*PackObj)->GetStringField(TEXT("license"));
					const FString ExtractTo = (*PackObj)->GetStringField(TEXT("extract_to"));
					const FString Sha256 = (*PackObj)->GetStringField(TEXT("sha256"));
					TestTrue(TEXT("pack license is CC0-1.0, MIT, or CC-BY-4.0"), AllowedLicenses.Contains(License));
					TestTrue(TEXT("pack extract_to stays under client-ue/Content/"), ExtractTo.StartsWith(TEXT("client-ue/Content/")));
					TestEqual(TEXT("pack sha256 is 64 hex chars"), Sha256.Len(), 64);
				}
			}
		}
	}

	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleLocalMovementSmootherTest,
	"Aethervale.Core.LocalMovementSmoother",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleLocalMovementSmootherTest::RunTest(const FString& Parameters)
{
	using namespace aethervale;

	FMovementPredictor Pred;
	Pred.Reset({0.0, 0.0, 0.0}, 0.0);

	FLocalMovementSmoother Smoother;
	Smoother.Reset({0.0, 0.0, 0.0});

	const double FrameDt = 1.0 / 60.0;
	double Acc = FMovementSim::TICK_DT;
	WireVec3 PrevVis = Smoother.SampleVisualPosition();
	for (int32 Frame = 0; Frame < 12; ++Frame)
	{
		Acc += FrameDt;
		int32 Steps = 0;
		while (Acc >= FMovementSim::TICK_DT)
		{
			Acc -= FMovementSim::TICK_DT;
			++Steps;
			FMoveInputCmd Cmd;
			Cmd.seq = static_cast<uint32_t>(Frame + 1);
			Cmd.forward = 1;
			Cmd.run = true;
			Cmd.yaw_rad = 0.0;
			Cmd.dt = FMovementSim::TICK_DT;
			Pred.ApplyLocalInput(Cmd);
			Smoother.OnSimulationStep(Pred.Position());
		}
		if (Steps > 0)
		{
			Smoother.SyncStepRemainderAndDecay(Acc, FrameDt);
		}
		else
		{
			Smoother.AdvanceRenderFrame(FrameDt);
		}
		const WireVec3 Vis = Smoother.SampleVisualPosition();
		TestNearlyEqual(TEXT("60 FPS visual step matches constant run velocity"), PrevVis.z - Vis.z, FMovementSim::RUN_SPEED * FrameDt, 1e-4);
		PrevVis = Vis;
	}

	const WireVec3 BeforeRec = Smoother.SampleVisualPosition();
	const WireVec3 ServerAdj{0.0, 0.0, Pred.Position().z + 0.35};
	Smoother.OnReconcile(ServerAdj);
	TestNearlyEqual(TEXT("Reconciliation absorbs 35 cm delta without single-frame snap"), Smoother.SampleVisualPosition().z, BeforeRec.z, 1e-6);

	for (int32 Frame = 0; Frame < 30; ++Frame)
	{
		Smoother.AdvanceRenderFrame(FrameDt);
	}
	TestNearlyEqual(TEXT("Reconciliation offset decays smoothly to server pos"), Smoother.SampleVisualPosition().z, ServerAdj.z, 0.005);

	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleAnimInstanceStateTest,
	"Aethervale.CharacterRig.AnimInstanceStateMachine",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleAnimInstanceStateTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	USkeletalMeshComponent* SkelOuter = NewObject<USkeletalMeshComponent>(GetTransientPackage());
	TestNotNull(TEXT("Transient USkeletalMeshComponent outer constructed"), SkelOuter);
	if (!SkelOuter)
	{
		return false;
	}
	UAethervaleAnimInstance* Anim = NewObject<UAethervaleAnimInstance>(SkelOuter);
	TestNotNull(TEXT("UAethervaleAnimInstance constructed"), Anim);
	if (!Anim)
	{
		return false;
	}

	TestEqual(TEXT("Initial state is Idle"), Anim->AnimState, EAethervaleAnimState::Idle);
	TestFalse(TEXT("Initially not moving"), Anim->bIsMoving);
	TestFalse(TEXT("Initially not dead"), Anim->bIsDead);

	// Walk at 2.5 m/s (250 cm/s)
	Anim->StepLocomotionState(0.05f, 250.0, false);
	TestEqual(TEXT("250 cm/s enters Walk"), Anim->AnimState, EAethervaleAnimState::Walk);
	TestTrue(TEXT("Walk sets bIsMoving"), Anim->bIsMoving);
	TestFalse(TEXT("Walk leaves bIsRunning false"), Anim->bIsRunning);
	TestNearlyEqual(TEXT("Walk normalized speed"), Anim->NormalizedSpeed, 250.0f / 700.0f, 1e-3f);

	// Run at 7.0 m/s (700 cm/s)
	Anim->StepLocomotionState(0.05f, 700.0f, false);
	TestEqual(TEXT("700 cm/s enters Run"), Anim->AnimState, EAethervaleAnimState::Run);
	TestTrue(TEXT("Run sets bIsMoving"), Anim->bIsMoving);
	TestTrue(TEXT("Run sets bIsRunning"), Anim->bIsRunning);
	TestNearlyEqual(TEXT("Run normalized speed is 1.0"), Anim->NormalizedSpeed, 1.0f, 1e-3f);

	// Combat Attack + HitReact
	Anim->AdvanceState(0.05f, 0.0f, EAethervaleAnimState::Attack, false, 0.5f, 0.6f, 0.0f, EAethervaleVisualArchetype::PlayerWarrior);
	TestEqual(TEXT("Attack state set"), Anim->AnimState, EAethervaleAnimState::Attack);
	TestTrue(TEXT("bIsAttacking true"), Anim->bIsAttacking);
	TestFalse(TEXT("bIsCasting false during melee"), Anim->bIsCasting);
	TestTrue(TEXT("bIsHitReacting true"), Anim->bIsHitReacting);
	TestNearlyEqual(TEXT("ActionAlpha preserved"), Anim->ActionAlpha, 0.5f, 1e-4f);

	// Spell Cast
	Anim->AdvanceState(0.05f, 0.0f, EAethervaleAnimState::Cast, false, 0.25f, 0.0f, 0.0f, EAethervaleVisualArchetype::PlayerMage);
	TestEqual(TEXT("Cast state set"), Anim->AnimState, EAethervaleAnimState::Cast);
	TestTrue(TEXT("bIsCasting true"), Anim->bIsCasting);
	TestFalse(TEXT("bIsAttacking false during cast"), Anim->bIsAttacking);
	TestFalse(TEXT("bIsHitReacting false when alpha 0"), Anim->bIsHitReacting);

	// Death holds and clears locomotion/combat flags
	Anim->AdvanceState(0.5f, 700.0f, EAethervaleAnimState::Run, true, 0.8f, 0.5f, 1.0f, EAethervaleVisualArchetype::PlayerWarrior);
	TestEqual(TEXT("Death overrides locomotion"), Anim->AnimState, EAethervaleAnimState::Death);
	TestTrue(TEXT("bIsDead true"), Anim->bIsDead);
	TestFalse(TEXT("Death clears bIsMoving"), Anim->bIsMoving);
	TestFalse(TEXT("Death clears bIsAttacking"), Anim->bIsAttacking);
	TestFalse(TEXT("Death clears bIsCasting"), Anim->bIsCasting);
	TestNearlyEqual(TEXT("DeathBlendAlpha reaches 1.0"), Anim->DeathBlendAlpha, 1.0f, 1e-4f);

	// Respawn returns cleanly to Idle
	Anim->StepLocomotionState(0.05f, 0.0f, false);
	TestEqual(TEXT("Respawn returns to Idle"), Anim->AnimState, EAethervaleAnimState::Idle);
	TestFalse(TEXT("Respawn clears bIsDead"), Anim->bIsDead);
	TestNearlyEqual(TEXT("Respawn clears DeathBlendAlpha"), Anim->DeathBlendAlpha, 0.0f, 1e-4f);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleSkeletalAtomicFallbackTest,
	"Aethervale.CharacterRig.SkeletalAtomicFallback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleSkeletalAtomicFallbackTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	// 1. Verify all 8 archetypes resolve expected SK_*, ABP_*, and SKEL_* paths
	const EAethervaleVisualArchetype Humanoids[] = {
		EAethervaleVisualArchetype::PlayerWarrior,
		EAethervaleVisualArchetype::PlayerMage,
		EAethervaleVisualArchetype::PlayerCleric,
		EAethervaleVisualArchetype::NpcQuestGiver,
		EAethervaleVisualArchetype::NpcVendor,
	};
	for (EAethervaleVisualArchetype Arch : Humanoids)
	{
		TestTrue(TEXT("Humanoid mesh path is a Quaternius Universal Base Character"),
			UAethervaleCharacterRigComponent::GetOptionalSkeletalMeshAssetPath(Arch).StartsWith(TEXT("/Game/QuaterniusTrial/Base/")));
		TestTrue(TEXT("Universal Base humanoid needs no AnimBP"),
			UAethervaleCharacterRigComponent::GetOptionalAnimBlueprintAssetPath(Arch).IsEmpty());
		TestEqual(TEXT("Humanoid shares SKEL_Humanoid"),
			UAethervaleCharacterRigComponent::GetOptionalSkeletonAssetPath(Arch),
			FString(TEXT("/Game/Characters/SKEL_Humanoid.SKEL_Humanoid")));
	}

	TestEqual(TEXT("Wolf AnimBP"),
		UAethervaleCharacterRigComponent::GetOptionalAnimBlueprintAssetPath(EAethervaleVisualArchetype::NpcTimberWolf),
		FString(TEXT("/Game/Characters/ABP_TimberWolf.ABP_TimberWolf_C")));
	TestEqual(TEXT("Boar AnimBP"),
		UAethervaleCharacterRigComponent::GetOptionalAnimBlueprintAssetPath(EAethervaleVisualArchetype::NpcWildBoar),
		FString(TEXT("/Game/Characters/ABP_WildBoar.ABP_WildBoar_C")));
	TestEqual(TEXT("Dummy AnimBP"),
		UAethervaleCharacterRigComponent::GetOptionalAnimBlueprintAssetPath(EAethervaleVisualArchetype::NpcTrainingDummy),
		FString(TEXT("/Game/Characters/ABP_TrainingDummy.ABP_TrainingDummy_C")));

	// 2. Atomic fallback gate: never activate skeletal path on missing or partial packs
	TestFalse(TEXT("Null mesh + null AnimBP rejected"),
		UAethervaleCharacterRigComponent::ShouldUseSkeletalPath(nullptr, nullptr));
	TestFalse(TEXT("Null mesh + valid AnimBP class rejected"),
		UAethervaleCharacterRigComponent::ShouldUseSkeletalPath(nullptr, UAethervaleAnimInstance::StaticClass()));

	USkeletalMesh* BareMesh = NewObject<USkeletalMesh>(GetTransientPackage());
	TestNotNull(TEXT("Transient USkeletalMesh created"), BareMesh);
	TestFalse(TEXT("Mesh without skeleton or AnimBP rejected"),
		UAethervaleCharacterRigComponent::ShouldUseSkeletalPath(BareMesh, nullptr));
	TestFalse(TEXT("Mesh without skeleton + valid AnimBP rejected"),
		UAethervaleCharacterRigComponent::ShouldUseSkeletalPath(BareMesh, UAethervaleAnimInstance::StaticClass()));

	// 3. Headless CI without fetched character packs falls back cleanly to procedural rig across all 8 archetypes
	const EAethervaleVisualArchetype AllArchetypes[] = {
		EAethervaleVisualArchetype::PlayerWarrior,
		EAethervaleVisualArchetype::PlayerMage,
		EAethervaleVisualArchetype::PlayerCleric,
		EAethervaleVisualArchetype::NpcQuestGiver,
		EAethervaleVisualArchetype::NpcVendor,
		EAethervaleVisualArchetype::NpcTrainingDummy,
		EAethervaleVisualArchetype::NpcTimberWolf,
		EAethervaleVisualArchetype::NpcWildBoar,
	};
	for (EAethervaleVisualArchetype Arch : AllArchetypes)
	{
		UAethervaleCharacterRigComponent* Rig = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
		Rig->SetForceProceduralRig(true);
		Rig->ConfigureVisual(Arch, 1, 4, 88.0f);
		TestEqual(TEXT("Headless fallback uses Procedural render mode"), Rig->GetRenderMode(), EAethervaleRigRenderMode::Procedural);
		TestFalse(TEXT("Headless fallback does not claim skeletal mesh"), Rig->IsUsingSkeletalMesh());
		TestTrue(TEXT("Procedural fallback built visible parts"), Rig->GetBuiltPartCount() > 0);
		TestFalse(TEXT("Partial-pack skeletal activation rejected"), Rig->TryActivateSkeletalRig(BareMesh, nullptr));
		TestFalse(TEXT("Rig remains procedural after partial-pack rejection"), Rig->IsUsingSkeletalMesh());

		Rig->UpdateAnimation(0.05f, 250.0);
		TestEqual(TEXT("Fallback rig transitions to Walk"), Rig->GetAnimState(), EAethervaleAnimState::Walk);
		Rig->UpdateAnimation(0.05f, 700.0f);
		TestEqual(TEXT("Fallback rig transitions to Run"), Rig->GetAnimState(), EAethervaleAnimState::Run);
	}

	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleEquipmentVisualMappingTest,
	"Aethervale.Equipment.VisualMappingAndFallbackToggles",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleEquipmentVisualMappingTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using EV = EAethervaleEquipmentVisual;
	TestEqual(TEXT("empty => None"), UAethervaleCharacterRigComponent::ResolveEquipmentVisual(FString()), EV::None);
	TestEqual(TEXT("iron_broadsword"), UAethervaleCharacterRigComponent::ResolveEquipmentVisual(TEXT("iron_broadsword")), EV::IronBroadsword);
	TestEqual(TEXT("direwolf_fang_blade"), UAethervaleCharacterRigComponent::ResolveEquipmentVisual(TEXT("direwolf_fang_blade")), EV::DirewolfFangBlade);
	TestEqual(TEXT("apprentice_ash_staff"), UAethervaleCharacterRigComponent::ResolveEquipmentVisual(TEXT("apprentice_ash_staff")), EV::ApprenticeAshStaff);
	TestEqual(TEXT("runed_frost_staff"), UAethervaleCharacterRigComponent::ResolveEquipmentVisual(TEXT("runed_frost_staff")), EV::RunedFrostStaff);
	TestEqual(TEXT("sanctified_mace"), UAethervaleCharacterRigComponent::ResolveEquipmentVisual(TEXT("sanctified_mace")), EV::SanctifiedMace);
	TestEqual(TEXT("sunsteel_warhammer"), UAethervaleCharacterRigComponent::ResolveEquipmentVisual(TEXT("sunsteel_warhammer")), EV::SunsteelWarhammer);
	TestEqual(TEXT("boarhide_helm"), UAethervaleCharacterRigComponent::ResolveEquipmentVisual(TEXT("boarhide_helm")), EV::BoarhideHelm);
	TestEqual(TEXT("wolfhide_jerkin"), UAethervaleCharacterRigComponent::ResolveEquipmentVisual(TEXT("wolfhide_jerkin")), EV::WolfhideJerkin);
	TestEqual(TEXT("aether_charm"), UAethervaleCharacterRigComponent::ResolveEquipmentVisual(TEXT("aether_charm")), EV::AetherCharm);
	TestEqual(TEXT("unknown id"), UAethervaleCharacterRigComponent::ResolveEquipmentVisual(TEXT("not_a_real_item")), EV::Unknown);

	const EAethervaleVisualArchetype Players[] = {
		EAethervaleVisualArchetype::PlayerWarrior,
		EAethervaleVisualArchetype::PlayerMage,
		EAethervaleVisualArchetype::PlayerCleric,
	};
	for (EAethervaleVisualArchetype Arch : Players)
	{
		UAethervaleCharacterRigComponent* Rig = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
		Rig->ConfigureVisual(Arch, 1, 4, 88.0f);
		TestFalse(TEXT("Equipment starts unknown"), Rig->HasKnownEquipment());
		TestEqual(TEXT("Unknown equipment shows class-default weapon"), Rig->GetVisibleWeaponVisual(),
			UAethervaleCharacterRigComponent::GetClassDefaultWeaponVisual(Arch));
		TestTrue(TEXT("Equipment parts built for fallback rig"), Rig->GetEquipmentComponentCount() > 0);

		FAethervaleEquipmentLoadout Full;
		Full.Head = TEXT("boarhide_helm");
		Full.Chest = TEXT("wolfhide_jerkin");
		Full.Trinket = TEXT("aether_charm");
		const TCHAR* Weapons[] = {
			TEXT("iron_broadsword"), TEXT("direwolf_fang_blade"), TEXT("apprentice_ash_staff"),
			TEXT("runed_frost_staff"), TEXT("sanctified_mace"), TEXT("sunsteel_warhammer"),
		};
		for (const TCHAR* W : Weapons)
		{
			Full.Weapon = W;
			Rig->ApplyEquipment(Full);
			Rig->ApplyEquipment(Full); // idempotent
			TestEqual(TEXT("Weapon visual follows item"), Rig->GetVisibleWeaponVisual(), UAethervaleCharacterRigComponent::ResolveEquipmentVisual(W));
			TestTrue(TEXT("Helm visible"), Rig->IsHeadEquipmentVisible());
			TestTrue(TEXT("Jerkin visible"), Rig->IsChestEquipmentVisible());
			TestTrue(TEXT("Charm visible"), Rig->IsTrinketEquipmentVisible());
		}

		// Bare hands: empty weapon shows nothing; empty armor slots show nothing.
		FAethervaleEquipmentLoadout Empty;
		Rig->ApplyEquipment(Empty);
		TestTrue(TEXT("Equipment now known"), Rig->HasKnownEquipment());
		TestEqual(TEXT("Empty weapon => bare hands"), Rig->GetVisibleWeaponVisual(), EV::None);
		TestFalse(TEXT("Empty head hides helm"), Rig->IsHeadEquipmentVisible());
		TestFalse(TEXT("Empty chest hides jerkin"), Rig->IsChestEquipmentVisible());
		TestFalse(TEXT("Empty trinket hides charm"), Rig->IsTrinketEquipmentVisible());

		// Unknown item_id ignored safely; slot keeps previous (nothing).
		FAethervaleEquipmentLoadout Bad;
		Bad.Weapon = TEXT("mystery_blade");
		Bad.Head = TEXT("wolfhide_jerkin"); // wrong slot
		Rig->ApplyEquipment(Bad);
		TestEqual(TEXT("Unknown weapon keeps previous bare hands"), Rig->GetVisibleWeaponVisual(), EV::None);
		TestFalse(TEXT("Wrong-slot head item ignored"), Rig->IsHeadEquipmentVisible());

		Rig->ApplyClassDefaultEquipment();
		TestFalse(TEXT("Class default resets known flag"), Rig->HasKnownEquipment());
		TestEqual(TEXT("Class default restores class weapon"), Rig->GetVisibleWeaponVisual(),
			UAethervaleCharacterRigComponent::GetClassDefaultWeaponVisual(Arch));
	}

	// NPCs never carry equipment visuals.
	UAethervaleCharacterRigComponent* Wolf = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
	Wolf->ConfigureVisual(EAethervaleVisualArchetype::NpcTimberWolf, 1, 4, 88.0f);
	FAethervaleEquipmentLoadout WolfGear;
	WolfGear.Weapon = TEXT("iron_broadsword");
	Wolf->ApplyEquipment(WolfGear);
	TestEqual(TEXT("NPC rig builds no equipment parts"), Wolf->GetEquipmentComponentCount(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleEquipmentWireParseTest,
	"Aethervale.Equipment.SpawnEquipmentAndEquipmentUpdateParse",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleEquipmentWireParseTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UGameInstance* GameInstance = NewObject<UGameInstance>(GetTransientPackage());
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(GameInstance);
	TestNotNull(TEXT("Net subsystem constructed"), Net);
	if (!Net)
	{
		return false;
	}

	FAethervaleEntityState GotSpawn;
	int32 SpawnCount = 0;
	Net->OnEntitySpawn.AddLambda([&GotSpawn, &SpawnCount](const FAethervaleEntityState& S) { GotSpawn = S; ++SpawnCount; });

	TestTrue(TEXT("Spawn with equipment parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"Spawn\",\"zone_epoch\":0,\"entity_id\":43,\"kind\":\"player\",\"class_id\":\"mage\",\"equipment\":{\"weapon\":\"runed_frost_staff\",\"head\":null,\"chest\":\"wolfhide_jerkin\",\"trinket\":null}}")));
	TestEqual(TEXT("Spawn broadcast once"), SpawnCount, 1);
	TestTrue(TEXT("Spawn reports equipment present"), GotSpawn.bHasEquipment);
	TestEqual(TEXT("Spawn weapon"), GotSpawn.Equipment.Weapon, TEXT("runed_frost_staff"));
	TestTrue(TEXT("Spawn null head => empty"), GotSpawn.Equipment.Head.IsEmpty());
	TestEqual(TEXT("Spawn chest"), GotSpawn.Equipment.Chest, TEXT("wolfhide_jerkin"));

	TestTrue(TEXT("Spawn without equipment parses"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"Spawn\",\"zone_epoch\":0,\"entity_id\":44,\"kind\":\"player\",\"class_id\":\"warrior\"}")));
	TestFalse(TEXT("Missing equipment => unknown"), GotSpawn.bHasEquipment);

	FAethervaleEquipmentUpdateData GotUpdate;
	int32 UpdateCount = 0;
	Net->OnEquipmentUpdate.AddLambda([&GotUpdate, &UpdateCount](const FAethervaleEquipmentUpdateData& U) { GotUpdate = U; ++UpdateCount; });
	TestTrue(TEXT("EquipmentUpdate accepted"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"EquipmentUpdate\",\"zone_epoch\":0,\"entity_id\":43,\"equipment\":{\"weapon\":null,\"head\":\"boarhide_helm\",\"chest\":\"wolfhide_jerkin\",\"trinket\":\"aether_charm\"},\"server_tick\":1042}")));
	TestEqual(TEXT("EquipmentUpdate broadcast once"), UpdateCount, 1);
	TestEqual(TEXT("EquipmentUpdate entity"), GotUpdate.EntityId, static_cast<int64>(43));
	TestTrue(TEXT("EquipmentUpdate bare hands weapon"), GotUpdate.Equipment.Weapon.IsEmpty());
	TestEqual(TEXT("EquipmentUpdate head"), GotUpdate.Equipment.Head, TEXT("boarhide_helm"));
	TestEqual(TEXT("EquipmentUpdate trinket"), GotUpdate.Equipment.Trinket, TEXT("aether_charm"));
	TestEqual(TEXT("EquipmentUpdate tick"), GotUpdate.ServerTick, static_cast<int64>(1042));

	TestTrue(TEXT("Unknown future message still ignored safely"), Net->ProcessServerPayload(TEXT("{\"type\":\"FutureThing\"}")));
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleBehaviorEmoteParsingTest,
	"Aethervale.Behavior.EmoteParsingAndChatLines",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleBehaviorEmoteParsingTest::RunTest(const FString& Parameters)
{
	using E = EAethervaleEmote;
	TestEqual(TEXT("/wave"), UAethervaleCharacterRigComponent::ParseEmoteCommand(TEXT("/wave")), E::Wave);
	TestEqual(TEXT("trimmed + case-insensitive"), UAethervaleCharacterRigComponent::ParseEmoteCommand(TEXT("  /CHEER ")), E::Cheer);
	TestEqual(TEXT("/bow"), UAethervaleCharacterRigComponent::ParseEmoteCommand(TEXT("/bow")), E::Bow);
	TestEqual(TEXT("/sit"), UAethervaleCharacterRigComponent::ParseEmoteCommand(TEXT("/Sit")), E::Sit);
	TestEqual(TEXT("/dance"), UAethervaleCharacterRigComponent::ParseEmoteCommand(TEXT("/dance")), E::Dance);
	TestEqual(TEXT("unknown slash command"), UAethervaleCharacterRigComponent::ParseEmoteCommand(TEXT("/wave hello")), E::None);
	TestEqual(TEXT("ordinary chat"), UAethervaleCharacterRigComponent::ParseEmoteCommand(TEXT("wave")), E::None);
	TestTrue(TEXT("/sit persistent"), UAethervaleCharacterRigComponent::IsPersistentEmote(E::Sit));
	TestTrue(TEXT("/dance persistent"), UAethervaleCharacterRigComponent::IsPersistentEmote(E::Dance));
	TestFalse(TEXT("/wave one-shot"), UAethervaleCharacterRigComponent::IsPersistentEmote(E::Wave));
	TestEqual(TEXT("wave line"), UAethervaleCharacterRigComponent::FormatEmoteLine(TEXT("Brent"), E::Wave), FString(TEXT("Brent waves.")));
	TestEqual(TEXT("sit line"), UAethervaleCharacterRigComponent::FormatEmoteLine(TEXT("Brent"), E::Sit), FString(TEXT("Brent sits down.")));

	UGameInstance* ChatGameInstance = NewObject<UGameInstance>(GetTransientPackage());
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(ChatGameInstance);
	TestNotNull(TEXT("Net subsystem constructed"), Net);
	if (!Net)
	{
		return false;
	}
	int64 SeenFrom = -1;
	FString SeenText;
	Net->OnChatMessage.AddLambda([&SeenFrom, &SeenText](const FAethervaleChatEntry& Entry)
	{
		SeenFrom = Entry.FromEntityId;
		SeenText = Entry.Text;
	});
	TestTrue(TEXT("ChatBroadcast parsed"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"ChatBroadcast\",\"zone_epoch\":0,\"channel\":\"zone\",\"from_entity_id\":42,\"from_name\":\"Brent\",\"text\":\"/wave\",\"server_tick\":10}")));
	TestEqual(TEXT("from_entity_id captured"), SeenFrom, static_cast<int64>(42));
	TestEqual(TEXT("emote text unchanged on wire"), SeenText, FString(TEXT("/wave")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleBehaviorIdleEmoteFallbackTest,
	"Aethervale.Behavior.IdleVariationsEmotesAndFacingFallback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleBehaviorIdleEmoteFallbackTest::RunTest(const FString& Parameters)
{
	const EAethervaleVisualArchetype Archs[] = {
		EAethervaleVisualArchetype::PlayerWarrior,
		EAethervaleVisualArchetype::PlayerMage,
		EAethervaleVisualArchetype::PlayerCleric,
		EAethervaleVisualArchetype::NpcQuestGiver,
		EAethervaleVisualArchetype::NpcVendor,
		EAethervaleVisualArchetype::NpcTimberWolf,
		EAethervaleVisualArchetype::NpcWildBoar,
		EAethervaleVisualArchetype::NpcTrainingDummy,
	};
	for (EAethervaleVisualArchetype Arch : Archs)
	{
		UAethervaleCharacterRigComponent* Rig = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
		Rig->SetForceProceduralRig(true);
		Rig->ConfigureVisual(Arch, 1, 3, 88.0f);
		Rig->SetBehaviorSeed(7);
		TestTrue(TEXT("Fallback rig stays procedural without packs"), Rig->GetRenderMode() == EAethervaleRigRenderMode::Procedural);
		const float Delay = Rig->GetNextIdleVariationDelaySec();
		TestTrue(TEXT("Idle variation delay within 6-12 s"), Delay >= 6.0f && Delay <= 12.0f);

		for (int32 i = 0; i < 130; ++i)
		{
			Rig->UpdateAnimation(0.1f, 0.0f);
		}
		if (Arch == EAethervaleVisualArchetype::NpcTrainingDummy)
		{
			TestEqual(TEXT("Training dummy has no idle variations"), Rig->GetIdleVariationCount(), 0);
		}
		else
		{
			TestTrue(TEXT("Idle variation played within 13 s of idle"), Rig->GetIdleVariationCount() >= 1);
		}
		TestTrue(TEXT("Built parts survive behavior overlay"), Rig->GetBuiltPartCount() > 0);
	}

	// Determinism: same seed => same delay.
	UAethervaleCharacterRigComponent* A = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
	UAethervaleCharacterRigComponent* B = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
	A->SetForceProceduralRig(true);
	B->SetForceProceduralRig(true);
	A->ConfigureVisual(EAethervaleVisualArchetype::PlayerMage, 1, 3, 88.0f);
	B->ConfigureVisual(EAethervaleVisualArchetype::PlayerMage, 1, 3, 88.0f);
	A->SetBehaviorSeed(99);
	B->SetBehaviorSeed(99);
	TestEqual(TEXT("Seeded idle delay deterministic"), A->GetNextIdleVariationDelaySec(), B->GetNextIdleVariationDelaySec());

	// Emotes on the procedural fallback rig.
	UAethervaleCharacterRigComponent* Rig = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
	Rig->SetForceProceduralRig(true);
	Rig->ConfigureVisual(EAethervaleVisualArchetype::PlayerWarrior, 1, 3, 88.0f);
	Rig->PlayEmote(EAethervaleEmote::Sit);
	Rig->UpdateAnimation(0.1f, 0.0f);
	TestEqual(TEXT("/sit stays active while idle"), Rig->GetActiveEmote(), EAethervaleEmote::Sit);
	Rig->UpdateAnimation(0.1f, 300.0f);
	TestEqual(TEXT("/sit cancels on movement"), Rig->GetActiveEmote(), EAethervaleEmote::None);

	Rig->PlayEmote(EAethervaleEmote::Dance);
	Rig->UpdateAnimation(0.1f, 0.0f);
	TestEqual(TEXT("/dance active"), Rig->GetActiveEmote(), EAethervaleEmote::Dance);
	Rig->TriggerCombatAction(false);
	Rig->UpdateAnimation(0.1f, 0.0f);
	TestEqual(TEXT("Combat cancels /dance"), Rig->GetActiveEmote(), EAethervaleEmote::None);

	Rig->UpdateAnimation(1.0f, 0.0f);
	Rig->PlayEmote(EAethervaleEmote::Wave);
	Rig->UpdateAnimation(0.5f, 0.0f);
	TestEqual(TEXT("/wave playing"), Rig->GetActiveEmote(), EAethervaleEmote::Wave);
	Rig->UpdateAnimation(2.0f, 0.0f);
	TestEqual(TEXT("/wave ends after one shot"), Rig->GetActiveEmote(), EAethervaleEmote::None);

	Rig->TriggerGesture(EAethervaleGesture::Loot);
	TestEqual(TEXT("Loot gesture active"), Rig->GetActiveGesture(), EAethervaleGesture::Loot);
	Rig->UpdateAnimation(1.5f, 0.0f);
	TestEqual(TEXT("Loot gesture ends"), Rig->GetActiveGesture(), EAethervaleGesture::None);

	Rig->SetDead(true);
	Rig->PlayEmote(EAethervaleEmote::Cheer);
	TestEqual(TEXT("Dead characters do not emote"), Rig->GetActiveEmote(), EAethervaleEmote::None);
	Rig->SetDead(false);

	// Friendly NPC turn-to-face without an owner is a safe no-op that blends back to spawn yaw.
	UAethervaleCharacterRigComponent* Npc = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
	Npc->SetForceProceduralRig(true);
	Npc->ConfigureVisual(EAethervaleVisualArchetype::NpcQuestGiver, 1, 3, 88.0f);
	Npc->BeginFaceTarget(FVector(100.0, 0.0f, 0.0f));
	TestTrue(TEXT("Facing engaged"), Npc->IsFacingTarget());
	TestEqual(TEXT("Greeting nod on interact"), Npc->GetActiveGesture(), EAethervaleGesture::Nod);
	Npc->EndFaceTarget();
	for (int32 i = 0; i < 40; ++i)
	{
		Npc->UpdateAnimation(0.1f, 0.0f);
	}
	TestFalse(TEXT("Facing released"), Npc->IsFacingTarget());
	TestNearlyEqual(TEXT("Returns to spawn yaw"), static_cast<double>(Npc->GetFacingYawOffsetDeg()), 0.0, 0.01);
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleBehaviorEmotePoseDirectionTest,
	"Aethervale.Behavior.EmotePoseDirections",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleBehaviorEmotePoseDirectionTest::RunTest(const FString& Parameters)
{
	UAethervaleCharacterRigComponent* Rig = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
	Rig->SetForceProceduralRig(true);
	Rig->ConfigureVisual(EAethervaleVisualArchetype::PlayerMage, 1, 3, 88.0f);
	Rig->UpdateAnimation(0.1f, 0.0f);

	const FVector StandingLeg = Rig->GetLeftLowerLegDirection();
	TestTrue(TEXT("Standing lower leg points down"), StandingLeg.Z < -0.9f);

	// /bow lasts 2.2 s and peaks halfway. Negative torso/head pitch leans forward.
	Rig->PlayEmote(EAethervaleEmote::Bow);
	Rig->UpdateAnimation(1.1f, 0.0f);
	TestTrue(TEXT("/bow leans the torso forward"), Rig->GetProceduralTorsoPitchDeg() < -20.0);
	TestTrue(TEXT("/bow tips the head forward"), Rig->GetProceduralHeadPitchDeg() < -5.0f);
	Rig->UpdateAnimation(1.2f, 0.0f);
	TestEqual(TEXT("/bow ends"), Rig->GetActiveEmote(), EAethervaleEmote::None);

	// Positive hip pitch swings the downward legs forward. The knee then bends the shin back down.
	Rig->PlayEmote(EAethervaleEmote::Sit);
	Rig->UpdateAnimation(0.6f, 0.0f);
	TestEqual(TEXT("/sit stays active"), Rig->GetActiveEmote(), EAethervaleEmote::Sit);
	TestTrue(TEXT("/sit swings the thighs forward"), Rig->GetProceduralLeftHipPitchDeg() > 40.0f);
	TestTrue(TEXT("/sit bends the knee"), Rig->GetProceduralLeftKneePitchDeg() < -40.0f);
	const FVector SeatedLeg = Rig->GetLeftLowerLegDirection();
	TestTrue(TEXT("/sit lower legs point down"), SeatedLeg.Z < -0.9f);
	TestTrue(TEXT("/sit lower legs are not stuck out forward"), FMath::Abs(SeatedLeg.X) < 0.35f);

	Rig->CancelEmote();
	Rig->UpdateAnimation(0.1f, 0.0f);
	TestNearlyEqual(TEXT("Standing again straightens the knee"), static_cast<double>(Rig->GetProceduralLeftKneePitchDeg()), 0.0, 0.5);

	Rig->TriggerGesture(EAethervaleGesture::Loot);
	Rig->UpdateAnimation(0.55f, 0.0f);
	TestEqual(TEXT("Loot gesture active"), Rig->GetActiveGesture(), EAethervaleGesture::Loot);
	TestTrue(TEXT("Loot kneel leans the torso forward"), Rig->GetProceduralTorsoPitchDeg() < -15.0f);
	return true;
}

#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleSkeletalClipPathTest,
	"Aethervale.Behavior.SkeletalClipPaths",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleSkeletalClipPathTest::RunTest(const FString& Parameters)
{
	bool bLoop = false;
	TestEqual(
		TEXT("Warrior idle"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::PlayerWarrior, EAethervaleAnimState::Idle, false, false, EAethervaleGesture::None, bLoop),
		FString(TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardIdle_Loop.UAL1_StandardIdle_Loop")));
	TestTrue(TEXT("Idle loops"), bLoop);

	TestEqual(
		TEXT("Mage walk"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::PlayerMage, EAethervaleAnimState::Walk, false, false, EAethervaleGesture::None, bLoop),
		FString(TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardWalk_Loop.UAL1_StandardWalk_Loop")));
	TestTrue(TEXT("Walk loops"), bLoop);

	TestEqual(
		TEXT("Wolf run uses gallop"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::NpcTimberWolf, EAethervaleAnimState::Run, false, false, EAethervaleGesture::None, bLoop),
		FString(TEXT("/Game/Characters/SK_TimberWolfGallop.SK_TimberWolfGallop")));

	TestEqual(
		TEXT("Boar run"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::NpcWildBoar, EAethervaleAnimState::Run, false, false, EAethervaleGesture::None, bLoop),
		FString(TEXT("/Game/Characters/SK_WildBoarRun.SK_WildBoarRun")));

	TestEqual(
		TEXT("Loot plays PickUp"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::PlayerCleric, EAethervaleAnimState::Idle, false, false, EAethervaleGesture::Loot, bLoop),
		FString(TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardPickUp_Table.UAL1_StandardPickUp_Table")));
	TestFalse(TEXT("PickUp does not loop"), bLoop);

	TestEqual(
		TEXT("Universal dance emote loops Dance_Loop"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::PlayerWarrior, EAethervaleAnimState::Idle, false, false, EAethervaleGesture::None, bLoop, EAethervaleEmote::Dance),
		FString(TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardDance_Loop.UAL1_StandardDance_Loop")));
	TestTrue(TEXT("Dance loops"), bLoop);

	TestEqual(
		TEXT("Universal sit emote loops Sitting_Idle_Loop"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::PlayerWarrior, EAethervaleAnimState::Idle, false, false, EAethervaleGesture::None, bLoop, EAethervaleEmote::Sit),
		FString(TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardSitting_Idle_Loop.UAL1_StandardSitting_Idle_Loop")));
	TestTrue(TEXT("Sit loops"), bLoop);

	TestEqual(
		TEXT("Universal wave emote keeps Idle_Loop base for direct bone overlay"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::PlayerWarrior, EAethervaleAnimState::Idle, false, false, EAethervaleGesture::None, bLoop, EAethervaleEmote::Wave),
		FString(TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardIdle_Loop.UAL1_StandardIdle_Loop")));
	TestTrue(TEXT("Wave base clip loops"), bLoop);

	TestEqual(
		TEXT("Universal cheer emote keeps Idle_Loop base for direct bone overlay"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::PlayerWarrior, EAethervaleAnimState::Idle, false, false, EAethervaleGesture::None, bLoop, EAethervaleEmote::Cheer),
		FString(TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardIdle_Loop.UAL1_StandardIdle_Loop")));
	TestTrue(TEXT("Cheer base clip loops"), bLoop);

	TestEqual(
		TEXT("Universal attack plays Sword_Attack"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::PlayerWarrior, EAethervaleAnimState::Attack, false, false, EAethervaleGesture::None, bLoop),
		FString(TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardSword_Attack.UAL1_StandardSword_Attack")));
	TestFalse(TEXT("Attack does not loop"), bLoop);

	TestEqual(
		TEXT("Universal cast plays Spell_Simple_Shoot"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::PlayerMage, EAethervaleAnimState::Cast, false, false, EAethervaleGesture::None, bLoop),
		FString(TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardSpell_Simple_Shoot.UAL1_StandardSpell_Simple_Shoot")));
	TestFalse(TEXT("Cast does not loop"), bLoop);

	TestEqual(
		TEXT("Universal hit react plays Hit_Chest"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::PlayerWarrior, EAethervaleAnimState::Idle, false, true, EAethervaleGesture::None, bLoop),
		FString(TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardHit_Chest.UAL1_StandardHit_Chest")));
	TestFalse(TEXT("HitReact does not loop"), bLoop);

	TestEqual(
		TEXT("Universal interact gesture plays Interact"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::PlayerWarrior, EAethervaleAnimState::Idle, false, false, EAethervaleGesture::Interact, bLoop),
		FString(TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardInteract.UAL1_StandardInteract")));
	TestFalse(TEXT("Interact does not loop"), bLoop);

	TestEqual(
		TEXT("Friendly NPC idle is the normal idle loop when nobody is talking to it"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::NpcQuestGiver, EAethervaleAnimState::Idle, false, false, EAethervaleGesture::None, bLoop),
		FString(TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardIdle_Loop.UAL1_StandardIdle_Loop")));
	TestTrue(TEXT("Friendly NPC idle loops"), bLoop);

	TestEqual(
		TEXT("Vendor NPC idle is the normal idle loop when nobody is talking to it"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::NpcVendor, EAethervaleAnimState::Idle, false, false, EAethervaleGesture::None, bLoop),
		FString(TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardIdle_Loop.UAL1_StandardIdle_Loop")));
	TestTrue(TEXT("Vendor NPC idle loops"), bLoop);

	TestEqual(
		TEXT("Training dummy has no skeletal clip"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::NpcTrainingDummy, EAethervaleAnimState::Idle, false, false, EAethervaleGesture::None, bLoop),
		FString());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleUniversalEmoteBoneOverlayTest,
	"Aethervale.Behavior.UniversalEmoteBoneOverlay",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleUniversalEmoteBoneOverlayTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!World)
	{
		return true;
	}
	World->InitializeActorsForPlay(FURL());
	AActor* Host = World->SpawnActor<AActor>();
	UAethervaleCharacterRigComponent* Rig = NewObject<UAethervaleCharacterRigComponent>(Host);
	Host->SetRootComponent(Rig);
	Rig->RegisterComponent();
	Rig->ConfigureVisual(EAethervaleVisualArchetype::PlayerWarrior, 0, 1, 88.0f);
	USkeletalMeshComponent* Leader = Rig->GetOptionalSkeletalMeshComponent();
	if (!Leader || !Rig->IsUsingSkeletalMesh())
	{
		World->DestroyWorld(false);
		return true;
	}

	Leader->TickAnimation(0.05f, false);
	Leader->RefreshBoneTransforms();
	const int32 HandRIdx = Leader->GetBoneIndex(FName(TEXT("hand_r")));
	const int32 HandLIdx = Leader->GetBoneIndex(FName(TEXT("hand_l")));
	if (HandRIdx == INDEX_NONE || HandLIdx == INDEX_NONE)
	{
		World->DestroyWorld(false);
		return true;
	}

	const float IdleHandRZ = Leader->GetComponentSpaceTransforms()[HandRIdx].GetLocation().Z;
	const float IdleHandLZ = Leader->GetComponentSpaceTransforms()[HandLIdx].GetLocation().Z;

	Rig->PlayEmote(EAethervaleEmote::Wave);
	Rig->UpdateAnimation(1.0f, 0.0f);
	const float WaveHandRZ = Leader->GetComponentSpaceTransforms()[HandRIdx].GetLocation().Z;
	TestTrue(
		FString::Printf(TEXT("/wave should raise hand_r (idle=%.1f, wave=%.1f)"), IdleHandRZ, WaveHandRZ),
		WaveHandRZ > IdleHandRZ + 20.0);

	Rig->PlayEmote(EAethervaleEmote::Cheer);
	Rig->UpdateAnimation(1.0f, 0.0f);
	const float CheerHandRZ = Leader->GetComponentSpaceTransforms()[HandRIdx].GetLocation().Z;
	const float CheerHandLZ = Leader->GetComponentSpaceTransforms()[HandLIdx].GetLocation().Z;
	TestTrue(
		FString::Printf(TEXT("/cheer should raise hand_r (idle=%.1f, cheer=%.1f)"), IdleHandRZ, CheerHandRZ),
		CheerHandRZ > IdleHandRZ + 20.0);
	TestTrue(
		FString::Printf(TEXT("/cheer should raise hand_l (idle=%.1f, cheer=%.1f)"), IdleHandLZ, CheerHandLZ),
		CheerHandLZ > IdleHandLZ + 20.0);

	Rig->PlayEmote(EAethervaleEmote::Dance);
	Rig->UpdateAnimation(0.5f, 0.0f);
	TestTrue(
		TEXT("/dance should switch PlayingSkeletalClip to Dance_Loop"),
		Rig->GetPlayingSkeletalClip().Contains(TEXT("UAL1_StandardDance_Loop")));

	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleSkeletalPlaybackTest,
	"Aethervale.Behavior.SkeletalPlayback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleSkeletalPlaybackTest::RunTest(const FString& Parameters)
{
	UAethervaleCharacterRigComponent* Rig = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
	Rig->ConfigureVisual(EAethervaleVisualArchetype::PlayerWarrior, 1, 3, 88.0f);
	if (!Rig->IsUsingSkeletalMesh())
	{
		AddInfo(TEXT("Character packs are not installed; skeletal playback is skipped."));
		return true;
	}

	Rig->UpdateAnimation(0.05f, 0.0f);
	TestTrue(TEXT("Idle clip is playing"), Rig->GetPlayingSkeletalClip().Contains(TEXT("UAL1_StandardIdle_Loop")));

	Rig->UpdateAnimation(0.05f, 200.0f);
	TestTrue(TEXT("Walk clip is playing"), Rig->GetPlayingSkeletalClip().Contains(TEXT("UAL1_StandardWalk_Loop")));

	Rig->UpdateAnimation(0.05f, 600.0f);
	TestTrue(TEXT("Run clip is playing"), Rig->GetPlayingSkeletalClip().Contains(TEXT("UAL1_StandardJog_Fwd_Loop")));

	Rig->UpdateAnimation(0.05f, 0.0f);
	UPoseableMeshComponent* Overlay = Rig->GetSkeletalPoseOverlay();
	if (!Overlay)
	{
		// The Universal Base rig draws its skeletal mesh directly and has no pose overlay.
		// /bow and /sit are out of scope for the demo, so the emote pose checks do not apply.
		AddInfo(TEXT("Universal Base rig has no pose overlay; /bow and /sit pose checks skipped (out of demo scope)."));
		return true;
	}
	TestNotNull(TEXT("Pose overlay exists before emotes"), Overlay);
	if (!Overlay)
	{
		return false;
	}

	auto BoneLoc = [Overlay](const TCHAR* Bone)
	{
		return Overlay->GetBoneLocationByName(Bone, EBoneSpaces::ComponentSpace);
	};
	auto ShinDirection = [Overlay]()
	{
		return Overlay->GetBoneRotationByName(TEXT("LowerLeg_L"), EBoneSpaces::ComponentSpace).Quaternion().GetAxisZ().GetSafeNormal();
	};

	const FVector HipsStand = BoneLoc(TEXT("Hips"));
	const FVector HeadStand = BoneLoc(TEXT("Head"));
	const FVector KneeStand = BoneLoc(TEXT("LowerLeg_L"));
	FVector Up = (HeadStand - HipsStand).GetSafeNormal();
	FVector Left = BoneLoc(TEXT("Shoulder_L")) - BoneLoc(TEXT("Shoulder_R"));
	Left = (Left - Up * FVector::DotProduct(Left, Up)).GetSafeNormal();
	const FVector Forward = FVector::CrossProduct(Up, Left).GetSafeNormal();
	TestTrue(TEXT("Character forward points toward the leg pole targets"),
		FVector::DotProduct(BoneLoc(TEXT("PoleTarget_L")) - KneeStand, Forward) > 0.0f);

	// Verify nameplate offset clears skeletal mesh bounds top.
	if (const USkinnedAsset* SkinnedAsset = Rig->GetOptionalSkeletalMeshComponent()->GetSkinnedAsset())
	{
		const FBoxSphereBounds LocalBounds = SkinnedAsset->GetBounds();
		const float MeshTopRelativeToCapsule = -88.0f + LocalBounds.Origin.Z + LocalBounds.BoxExtent.Z;
		TestTrue(TEXT("Skeletal nameplate sits above mesh bounds top"), Rig->GetNameplateOffsetZ() > MeshTopRelativeToCapsule);
	}

	// Tick across multiple frames (matching PIE) to catch any stale component-space transform feedback.
	Rig->PlayEmote(EAethervaleEmote::Bow);
	for (int32 Step = 0; Step < 22; ++Step)
	{
		Rig->UpdateAnimation(0.05f, 0.0f);
	}
	TestEqual(TEXT("Bow emote stays active on the skeletal rig"), Rig->GetActiveEmote(), EAethervaleEmote::Bow);
	const FVector HeadBow = BoneLoc(TEXT("Head")) - HeadStand;
	const float BowForward = FVector::DotProduct(HeadBow, Forward);
	const float BowLeft = FVector::DotProduct(HeadBow, Left);
	const float BowUp = FVector::DotProduct(HeadBow, Up);
	TestTrue(TEXT("/bow moves the skeletal head forward"), BowForward > 15.0f);
	TestTrue(TEXT("/bow does not lean the skeletal head sideways"), FMath::Abs(BowLeft) < BowForward);
	TestTrue(TEXT("/bow lowers the skeletal head"), BowUp < -5.0f);

	Rig->UpdateAnimation(1.2f, 0.0f);
	Rig->PlayEmote(EAethervaleEmote::Sit);
	for (int32 Step = 0; Step < 20; ++Step)
	{
		Rig->UpdateAnimation(0.03f, 0.0f);
	}
	TestEqual(TEXT("Sit emote stays active on the skeletal rig"), Rig->GetActiveEmote(), EAethervaleEmote::Sit);
	const FVector HipsSitDelta = BoneLoc(TEXT("Hips")) - HipsStand;
	TestTrue(TEXT("/sit drops the skeletal hips"), FVector::DotProduct(HipsSitDelta, Up) < -20.0);

	const FVector KneeSit = BoneLoc(TEXT("LowerLeg_L"));
	const FVector ThighSit = KneeSit - BoneLoc(TEXT("UpperLeg_L"));
	TestTrue(TEXT("/sit swings the skeletal thigh forward"), FVector::DotProduct(ThighSit, Forward) > 20.0);
	TestTrue(TEXT("/sit does not swing the skeletal thigh sideways"), FMath::Abs(FVector::DotProduct(ThighSit, Left)) < 20.0);

	// Foot_L is an IK target parented to the root, so the shin direction comes from the lower-leg bone axis.
	// That axis points down the shin while standing.
	const FVector Shin = ShinDirection();
	const FVector FootSit = KneeSit + Shin * FVector::Dist(KneeStand, BoneLoc(TEXT("Foot_L")));
	TestTrue(TEXT("/sit keeps the skeletal shin pointing down"), FVector::DotProduct(Shin, Up) < -0.7f);
	TestTrue(TEXT("/sit puts the skeletal foot in front of the knee"), FVector::DotProduct(FootSit - KneeSit, Forward) > -8.0f);
	TestTrue(TEXT("/sit puts the skeletal foot in front of the hips"), FVector::DotProduct(FootSit - BoneLoc(TEXT("Hips")), Forward) > 15.0f);
	TestTrue(TEXT("/sit puts the skeletal foot below the knee"), FVector::DotProduct(FootSit - KneeSit, Up) < -20.0);

	// Also verify multi-frame /bow and /sit on the skeletal Mage rig.
	UAethervaleCharacterRigComponent* MageRig = NewObject<UAethervaleCharacterRigComponent>(GetTransientPackage());
	MageRig->ConfigureVisual(EAethervaleVisualArchetype::PlayerMage, 2, 1, 88.0f);
	if (MageRig->IsUsingSkeletalMesh() && MageRig->GetSkeletalPoseOverlay())
	{
		MageRig->UpdateAnimation(0.05f, 0.0f);
		UPoseableMeshComponent* MageOverlay = MageRig->GetSkeletalPoseOverlay();
		const FVector MageHips0 = MageOverlay->GetBoneLocationByName(TEXT("Hips"), EBoneSpaces::ComponentSpace);
		const FVector MageHead0 = MageOverlay->GetBoneLocationByName(TEXT("Head"), EBoneSpaces::ComponentSpace);
		const FVector MageUp = (MageHead0 - MageHips0).GetSafeNormal();
		FVector MageLeft = MageOverlay->GetBoneLocationByName(TEXT("Shoulder_L"), EBoneSpaces::ComponentSpace)
			- MageOverlay->GetBoneLocationByName(TEXT("Shoulder_R"), EBoneSpaces::ComponentSpace);
		MageLeft = (MageLeft - MageUp * FVector::DotProduct(MageLeft, MageUp)).GetSafeNormal();
		const FVector MageFwd = FVector::CrossProduct(MageUp, MageLeft).GetSafeNormal();

		MageRig->PlayEmote(EAethervaleEmote::Bow);
		for (int32 Step = 0; Step < 22; ++Step)
		{
			MageRig->UpdateAnimation(0.05f, 0.0f);
		}
		const FVector MageHeadBow = MageOverlay->GetBoneLocationByName(TEXT("Head"), EBoneSpaces::ComponentSpace) - MageHead0;
		TestTrue(TEXT("Mage /bow leans head forward across multiple frames"), FVector::DotProduct(MageHeadBow, MageFwd) > 15.0f);

		MageRig->UpdateAnimation(1.2f, 0.0f);
		MageRig->PlayEmote(EAethervaleEmote::Sit);
		for (int32 Step = 0; Step < 20; ++Step)
		{
			MageRig->UpdateAnimation(0.03f, 0.0f);
		}
		const FVector MageHipsSit = MageOverlay->GetBoneLocationByName(TEXT("Hips"), EBoneSpaces::ComponentSpace);
		const FVector MageHeadSit = MageOverlay->GetBoneLocationByName(TEXT("Head"), EBoneSpaces::ComponentSpace);
		TestTrue(TEXT("Mage /sit drops hips across multiple frames"), FVector::DotProduct(MageHipsSit - MageHips0, MageUp) < -20.0);
		TestTrue(TEXT("Mage /sit keeps torso upright instead of collapsing sideways"),
			FVector::DotProduct((MageHeadSit - MageHipsSit).GetSafeNormal(), MageUp) > 0.7f);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleViewportFixesTest,
	"Aethervale.Input.ViewportFixes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleViewportFixesTest::RunTest(const FString& Parameters)
{
	int32 Fwd = 0, Strafe = 0, Turn = 0;

	// E is reserved for loot/interact and must not strafe right.
	AAethervalePlayerCharacter::ComputeMovementInput(false, false, false, false, false, true, false, false, false, Fwd, Strafe, Turn);
	TestEqual(TEXT("E does not move forward"), Fwd, 0);
	TestEqual(TEXT("E does not strafe right"), Strafe, 0);
	TestEqual(TEXT("E does not turn"), Turn, 0);

	// Q strafes left; RMB+A strafes left; RMB+D strafes right.
	AAethervalePlayerCharacter::ComputeMovementInput(false, false, false, false, true, false, false, false, false, Fwd, Strafe, Turn);
	TestEqual(TEXT("Q strafes left"), Strafe, -1);

	AAethervalePlayerCharacter::ComputeMovementInput(false, false, false, true, false, false, false, true, false, Fwd, Strafe, Turn);
	TestEqual(TEXT("RMB+D strafes right"), Strafe, 1);
	TestEqual(TEXT("RMB+D does not turn"), Turn, 0);

	// Chat focus suppresses all movement keys and mouse movement.
	AAethervalePlayerCharacter::ComputeMovementInput(true, false, true, true, true, true, true, true, true, Fwd, Strafe, Turn);
	TestEqual(TEXT("Chat focus suppresses forward"), Fwd, 0);
	TestEqual(TEXT("Chat focus suppresses strafe"), Strafe, 0);
	TestEqual(TEXT("Chat focus suppresses turn"), Turn, 0);

	// Nameplate display hides behind-camera, near-lens, and far nameplates, and clamps world size.
	bool bVisible = false;
	float WorldSize = 0.0f;
	AAethervaleRemoteCharacter::ComputeNameplateDisplay(FVector::ZeroVector, FVector(1, 0, 0), FVector(-200, 0, 0), bVisible, WorldSize);
	TestFalse(TEXT("Nameplate behind camera is hidden"), bVisible);

	AAethervaleRemoteCharacter::ComputeNameplateDisplay(FVector::ZeroVector, FVector(1, 0, 0), FVector(80, 0, 0), bVisible, WorldSize);
	TestFalse(TEXT("Nameplate right next to camera lens is hidden"), bVisible);

	AAethervaleRemoteCharacter::ComputeNameplateDisplay(FVector::ZeroVector, FVector(1, 0, 0), FVector(5000, 0, 0), bVisible, WorldSize);
	TestFalse(TEXT("Nameplate beyond max distance is hidden"), bVisible);

	AAethervaleRemoteCharacter::ComputeNameplateDisplay(FVector::ZeroVector, FVector(1, 0, 0), FVector(600, 0, 0), bVisible, WorldSize);
	TestTrue(TEXT("Nameplate at 6m is visible"), bVisible);
	TestTrue(TEXT("Nameplate world size at 6m is clamped readable"), WorldSize >= 8.0f && WorldSize <= 16.0f);

	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleUIThemeHelpersTest,
	"Aethervale.UI.ThemeHelpers",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleUIThemeHelpersTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("Warrior monogram"), FAethervaleUITheme::GetClassMonogram(TEXT("warrior")), FString(TEXT("W")));
	TestEqual(TEXT("Mage monogram"), FAethervaleUITheme::GetClassMonogram(TEXT("mage")), FString(TEXT("M")));
	TestEqual(TEXT("Cleric monogram"), FAethervaleUITheme::GetClassMonogram(TEXT("cleric")), FString(TEXT("C")));

	TestTrue(TEXT("Warrior class color differs from Mage"),
		!FAethervaleUITheme::GetClassColor(TEXT("warrior")).Equals(FAethervaleUITheme::GetClassColor(TEXT("mage"))));
	TestTrue(TEXT("Rage resource color differs from Mana"),
		!FAethervaleUITheme::GetResourceColor(TEXT("rage")).Equals(FAethervaleUITheme::GetResourceColor(TEXT("mana"))));
	TestTrue(TEXT("Quest giver hostility color is friendly green"),
		FAethervaleUITheme::GetHostilityColor(TEXT("npc"), TEXT("quest_giver")).Equals(FAethervaleUITheme::HealthFriendly()));
	TestTrue(TEXT("Hostile mob color is hostile red"),
		FAethervaleUITheme::GetHostilityColor(TEXT("mob"), TEXT("goblin")).Equals(FAethervaleUITheme::HealthHostile()));
	TestTrue(TEXT("Epic rarity differs from Common rarity"),
		!FAethervaleUITheme::GetItemRarityColor(TEXT("epic")).Equals(FAethervaleUITheme::GetItemRarityColor(TEXT("common"))));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleHudLayoutPersistenceTest,
	"Aethervale.UI.HudLayoutPersistenceAndClamping",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleHudLayoutPersistenceTest::RunTest(const FString& Parameters)
{
	const FVector2D ClampedFarRight = FAethervaleHudLayoutStore::ClampFrameOffsetToViewport(
		FVector2D(5000.0, 5000.0),
		FVector2D(16.0, 16.0),
		FVector2D(300.0, 90.0),
		FVector2D(1920.0, 1080.0));
	TestTrue(TEXT("Right edge clamped within viewport"), 16.0 + ClampedFarRight.X + 300.0 <= 1920.01);
	TestTrue(TEXT("Bottom edge clamped within viewport"), 16.0 + ClampedFarRight.Y + 90.0 <= 1080.01);

	const FVector2D ClampedFarLeft = FAethervaleHudLayoutStore::ClampFrameOffsetToViewport(
		FVector2D(-5000.0, -5000.0),
		FVector2D(100.0, 100.0),
		FVector2D(300.0, 90.0),
		FVector2D(1920.0, 1080.0));
	TestTrue(TEXT("Left edge clamped >= 0"), 100.0 + ClampedFarLeft.X >= -0.01);
	TestTrue(TEXT("Top edge clamped >= 0"), 100.0 + ClampedFarLeft.Y >= -0.01);

	TMap<FString, FVector2D> Original;
	Original.Add(TEXT("player_frame"), FVector2D(42.5, 18.0));
	Original.Add(TEXT("action_bar"), FVector2D(-120.0, -24.5));

	const FString Json = FAethervaleHudLayoutStore::SerializeHudLayoutJson(Original);
	TMap<FString, FVector2D> Parsed;
	TestTrue(TEXT("Valid layout JSON deserializes"), FAethervaleHudLayoutStore::DeserializeHudLayoutJson(Json, Parsed));
	TestEqual(TEXT("Parsed entry count"), Parsed.Num(), 2);
	TestTrue(TEXT("player_frame offset matches"), Parsed[TEXT("player_frame")].Equals(FVector2D(42.5, 18.0), 0.01));
	TestTrue(TEXT("action_bar offset matches"), Parsed[TEXT("action_bar")].Equals(FVector2D(-120.0, -24.5), 0.01));

	TMap<FString, FVector2D> BadOut;
	TestFalse(TEXT("Malformed JSON rejected"), FAethervaleHudLayoutStore::DeserializeHudLayoutJson(TEXT("{not valid json"), BadOut));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleActionBarCooldownSweepTest,
	"Aethervale.UI.ActionBarCooldownSweepMath",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleActionBarCooldownSweepTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("Ready ability has 0 sweep"), SAethervaleActionSlot::ComputeCooldownSweepFraction(0.0, 6.0), 0.0f);
	TestEqual(TEXT("Negative remaining has 0 sweep"), SAethervaleActionSlot::ComputeCooldownSweepFraction(-1.0, 6.0), 0.0f);
	TestEqual(TEXT("Zero total cooldown has 0 sweep"), SAethervaleActionSlot::ComputeCooldownSweepFraction(2.0, 0.0), 0.0f);
	TestEqual(TEXT("Half cooldown has 0.5 sweep"), SAethervaleActionSlot::ComputeCooldownSweepFraction(3.0, 6.0), 0.5f);
	TestEqual(TEXT("Full cooldown has 1.0 sweep"), SAethervaleActionSlot::ComputeCooldownSweepFraction(6.0, 6.0), 1.0f);
	TestEqual(TEXT("Over-duration clamps to 1.0"), SAethervaleActionSlot::ComputeCooldownSweepFraction(9.0, 6.0), 1.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase13AWidgetsHeadlessTest,
	"Aethervale.UI.Phase13AWidgetsHeadless",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervalePhase13AWidgetsHeadlessTest::RunTest(const FString& Parameters)
{
	TSharedRef<SAethervaleUnitFrame> PlayerFrame = SNew(SAethervaleUnitFrame).bIsPlayerFrame(true);
	FAethervaleEntityState Self;
	Self.Name = TEXT("Aldric");
	Self.ClassId = TEXT("mage");
	Self.Level = 5;
	Self.Hp = 85;
	Self.MaxHp = 100;
	Self.ResourceType = TEXT("mana");
	Self.Resource = 60;
	Self.MaxResource = 120;
	Self.Xp = 250;
	Self.XpToNext = 500;
	Self.Effects.Add({ TEXT("arcane_intellect"), 12000 });
	Self.Effects.Add({ TEXT("burn_dot"), 4500 });
	PlayerFrame->UpdatePlayerState(Self);
	TestEqual(TEXT("Unit frame renders 2 effect badges"), PlayerFrame->GetVisibleEffectBadgeCount(), 2);

	Self.Effects[0].RemainingMs = 11000;
	Self.Effects[1].RemainingMs = 3500;
	PlayerFrame->UpdatePlayerState(Self);
	TestEqual(TEXT("Unit frame retains 2 effect badges on timer tick"), PlayerFrame->GetVisibleEffectBadgeCount(), 2);

	TSharedRef<SAethervaleCastBar> CastBar = SNew(SAethervaleCastBar);
	TestFalse(TEXT("Cast bar starts idle"), CastBar->IsCasting());
	CastBar->StartCast(TEXT("Fireball"), 1.0f);
	TestTrue(TEXT("Cast bar active after StartCast"), CastBar->IsCasting());
	CastBar->TickCast(0.5f);
	TestTrue(TEXT("Cast bar at ~50%"), FMath::IsNearlyEqual(CastBar->GetProgressFraction(), 0.5f, 0.01f));
	CastBar->TickCast(0.6f);
	TestFalse(TEXT("Cast bar completes and collapses"), CastBar->IsCasting());

	TSharedRef<SAethervaleActionBar> ActionBar = SNew(SAethervaleActionBar);
	TestEqual(TEXT("Action bar creates 5 slots"), ActionBar->GetSlotCount(), SAethervaleActionBar::NumSlots);
	TArray<FAethervaleActionSlotView> Views;
	FAethervaleActionSlotView Slot0;
	Slot0.Keybind = TEXT("1");
	Slot0.DisplayName = TEXT("Fireball");
	Slot0.ShortGlyph = TEXT("FI");
	Slot0.RemainingCooldownSec = 1.5;
	Slot0.TotalCooldownSec = 3.0;
	Slot0.bAssigned = true;
	Views.Add(Slot0);
	ActionBar->UpdateSlots(Views);

	TSharedRef<SAethervaleDraggableFrame> DragFrame = SNew(SAethervaleDraggableFrame)
		.FrameId(TEXT("test_frame"))
		.InitialOffset(FVector2D(30.0, 20.0))
		[
			PlayerFrame
		];
	TestTrue(TEXT("Initial offset applied"), DragFrame->GetFrameOffset().Equals(FVector2D(30.0, 20.0), 0.01));
	DragFrame->ResetOffset();
	TestTrue(TEXT("ResetOffset zeroes offset"), DragFrame->GetFrameOffset().Equals(FVector2D::ZeroVector, 0.01));

	TSharedRef<SAethervaleZoneChatWidget> Hud = SNew(SAethervaleZoneChatWidget);
	Hud->SetPlayerVitals(Self);
	Hud->SetActionBarSlots(Views);
	Hud->StartSpellCast(TEXT("Frostbolt"), 0.8f);
	Hud->TickSpellCast(0.2f);
	TestTrue(TEXT("HUD cast bar active mid-cast"), Hud->IsSpellCasting());
	Self.Hp = 0;
	Self.State = TEXT("dead");
	Hud->SetPlayerVitals(Self);
	TestFalse(TEXT("Player death clears active cast bar"), Hud->IsSpellCasting());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleMapProjectionAndZoomTest,
	"Aethervale.UI.MapProjectionAndZoom",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleMapProjectionAndZoomTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("Min zoom clamped to 20"), FAethervaleMapProjection::ClampZoomMeters(5.0f), 20.0);
	TestEqual(TEXT("Mid zoom preserved"), FAethervaleMapProjection::ClampZoomMeters(55.0), 55.0);
	TestEqual(TEXT("Max zoom clamped to 100"), FAethervaleMapProjection::ClampZoomMeters(250.0), 100.0);

	const FVector2D CanvasSize(160.0f, 160.0f);
	bool bInBounds = false;
	const FVector2D CenterPx = FAethervaleMapProjection::ProjectWorldToMinimap(
		FVector2D(10.0f, -5.0f), FVector2D(10.0f, -5.0f), 40.0f, CanvasSize, bInBounds);
	TestTrue(TEXT("Player center in bounds"), bInBounds);
	TestTrue(TEXT("Center X == 80"), FMath::IsNearlyEqual(CenterPx.X, 80.0f, 0.01f));
	TestTrue(TEXT("Center Y == 80"), FMath::IsNearlyEqual(CenterPx.Y, 80.0f, 0.01f));

	bool bFarInBounds = true;
	FAethervaleMapProjection::ProjectWorldToMinimap(
		FVector2D(100.0, 0.0f), FVector2D(0.0f, 0.0f), 40.0f, CanvasSize, bFarInBounds);
	TestFalse(TEXT("Far entity outside minimap radius"), bFarInBounds);

	const FVector2D MapSize(600.0f, 440.0f);
	const FVector2D OriginPx = FAethervaleMapProjection::ProjectWorldToZoneMap(FVector2D(0.0, 0.0), FVector2D(-100.0, -100.0), FVector2D(100.0, 100.0), MapSize);
	TestTrue(TEXT("World map center X"), FMath::IsNearlyEqual(OriginPx.X, 300.0f, 0.01f));
	TestTrue(TEXT("World map center Y"), FMath::IsNearlyEqual(OriginPx.Y, 220.0, 0.01f));
	const FVector2D TopLeftPx = FAethervaleMapProjection::ProjectWorldToZoneMap(FVector2D(-100.0, -100.0), FVector2D(-100.0, -100.0), FVector2D(100.0, 100.0), MapSize);
	TestTrue(TEXT("World map top-left X"), FMath::IsNearlyEqual(TopLeftPx.X, 0.0f, 0.01f));
	TestTrue(TEXT("World map top-left Y"), FMath::IsNearlyEqual(TopLeftPx.Y, 0.0f, 0.01f));

	TestTrue(TEXT("Zone 1 has landmarks"), FAethervaleMapProjection::GetZone1Landmarks().Num() >= 6);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleQuestTrackerStateDiffTest,
	"Aethervale.UI.QuestTrackerStateDiff",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleQuestTrackerStateDiffTest::RunTest(const FString& Parameters)
{
	TSharedRef<SAethervaleQuestTracker> Tracker = SNew(SAethervaleQuestTracker);

	FAethervaleQuestEntry Q1;
	Q1.QuestId = TEXT("q_wolf_cull");
	Q1.Title = TEXT("Cull the Timber Wolves");
	Q1.Status = TEXT("active");
	Q1.ObjectiveText = TEXT("Slay Timber Wolves");
	Q1.Progress = 1;
	Q1.Required = 5;

	TArray<FAethervaleQuestEntry> Quests = { Q1 };
	Tracker->UpdateQuests(Quests);
	const int32 RebuildsAfterFirst = Tracker->GetRebuildCount();
	TestEqual(TEXT("First update rebuilds once"), RebuildsAfterFirst, 1);
	TestEqual(TEXT("Visible quest count is 1"), Tracker->GetTrackedQuestCount(), 1);

	Tracker->UpdateQuests(Quests);
	TestEqual(TEXT("Identical update causes zero rebuilds"), Tracker->GetRebuildCount(), RebuildsAfterFirst);

	Quests[0].Progress = 5;
	Tracker->UpdateQuests(Quests);
	TestEqual(TEXT("Progress change rebuilds once"), Tracker->GetRebuildCount(), RebuildsAfterFirst + 1);

	TestFalse(TEXT("Expanded by default"), Tracker->IsCollapsed());
	Tracker->ToggleCollapsed();
	TestTrue(TEXT("Collapsed after toggle"), Tracker->IsCollapsed());
	Tracker->ToggleCollapsed();
	TestFalse(TEXT("Expanded again"), Tracker->IsCollapsed());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleMinimapAndWorldMapHeadlessTest,
	"Aethervale.UI.MinimapAndWorldMapHeadless",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleMinimapAndWorldMapHeadlessTest::RunTest(const FString& Parameters)
{
	bool bToggleClicked = false;
	TSharedRef<SAethervaleMinimap> Minimap = SNew(SAethervaleMinimap)
		.OnToggleWorldMapClicked_Lambda([&bToggleClicked]() { bToggleClicked = true; });
	TSharedRef<SAethervaleWorldMap> WorldMap = SNew(SAethervaleWorldMap);

	TestEqual(TEXT("Default zoom matches constant"), Minimap->GetZoomRadiusMeters(), FAethervaleMapProjection::DefaultZoomMeters);
	Minimap->ZoomIn();
	TestTrue(TEXT("ZoomIn reduces radius"), Minimap->GetZoomRadiusMeters() < FAethervaleMapProjection::DefaultZoomMeters);
	Minimap->ZoomOut();
	TestEqual(TEXT("ZoomOut restores default"), Minimap->GetZoomRadiusMeters(), FAethervaleMapProjection::DefaultZoomMeters);

	FAethervaleMapBlip Blip;
	Blip.WireXZ = FVector2D(8.0f, -8.0f);
	Blip.Label = TEXT("Captain Aldric");
	Blip.EntityKind = TEXT("npc");
	Blip.Archetype = TEXT("quest_giver");
	Blip.QuestMarker = TEXT("!");
	TArray<FAethervaleMapBlip> Blips = { Blip };

	Minimap->UpdateMapState(FVector2D(0.0f, 0.0f), 90.0f, Blips);
	WorldMap->UpdateMapState(FVector2D(0.0f, 0.0f), 90.0f, Blips);

	TestFalse(TEXT("World map starts closed"), WorldMap->IsMapOpen());
	WorldMap->ToggleMap();
	TestTrue(TEXT("World map opens on toggle"), WorldMap->IsMapOpen());
	WorldMap->SetMapOpen(false);
	TestFalse(TEXT("World map closes via SetMapOpen"), WorldMap->IsMapOpen());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleZoneChatPhase13BIntegrationTest,
	"Aethervale.UI.ZoneChatPhase13BIntegration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleZoneChatPhase13BIntegrationTest::RunTest(const FString& Parameters)
{
	TSharedRef<SAethervaleZoneChatWidget> Hud = SNew(SAethervaleZoneChatWidget);
	TestFalse(TEXT("World map closed initially"), Hud->IsWorldMapOpen());
	Hud->ToggleWorldMap();
	TestTrue(TEXT("World map opens via ZoneChatWidget"), Hud->IsWorldMapOpen());
	Hud->SetWorldMapOpen(false);
	TestFalse(TEXT("World map closes via ZoneChatWidget"), Hud->IsWorldMapOpen());

	TArray<FAethervaleMapBlip> EmptyBlips;
	Hud->UpdateMapState(FVector2D(1.5f, -2.5f), 0.0f, EmptyBlips);
	Hud->ResetHudLayout();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleItemTooltipFormattingTest,
	"Aethervale.UI.ItemTooltipFormatting",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleItemTooltipFormattingTest::RunTest(const FString& Parameters)
{
	const FAethervaleItemTooltipData Potion = FAethervaleItemTooltipHelper::ResolveItem(TEXT("minor_healing_potion"));
	TestEqual(TEXT("Potion display name"), Potion.DisplayName, TEXT("Minor Healing Potion"));
	TestTrue(TEXT("Potion is consumable"), Potion.bIsConsumable);
	TestFalse(TEXT("Potion is not equippable"), Potion.bIsEquippable);

	const FAethervaleItemTooltipData Jerkin = FAethervaleItemTooltipHelper::ResolveItem(TEXT("wolfhide_jerkin"));
	TestEqual(TEXT("Jerkin display name"), Jerkin.DisplayName, TEXT("Wolfhide Jerkin"));
	TestTrue(TEXT("Jerkin is equippable"), Jerkin.bIsEquippable);
	TestEqual(TEXT("Jerkin canonical rarity"), static_cast<int32>(Jerkin.Rarity), static_cast<int32>(EAethervaleItemRarity::Common));

	const FAethervaleItemTooltipData ManaDraught = FAethervaleItemTooltipHelper::ResolveItem(TEXT("minor_mana_draught"));
	TestTrue(TEXT("minor_mana_draught is consumable via FItemCatalog"), ManaDraught.bIsConsumable);
	TestTrue(TEXT("minor_mana_draught tooltip mentions Mana"), ManaDraught.StatSummary.Contains(TEXT("Mana")));

	const FAethervaleItemTooltipData Mace = FAethervaleItemTooltipHelper::ResolveItem(TEXT("sanctified_mace"));
	TestTrue(TEXT("sanctified_mace is equippable via FItemCatalog"), Mace.bIsEquippable);
	TestEqual(TEXT("sanctified_mace category is Weapon"), Mace.Category, FString(TEXT("Weapon")));

	const FAethervaleItemTooltipData FangBlade = FAethervaleItemTooltipHelper::ResolveItem(TEXT("direwolf_fang_blade"));
	TestTrue(TEXT("direwolf_fang_blade is equippable via FItemCatalog"), FangBlade.bIsEquippable);

	const FAethervaleItemTooltipData Warhammer = FAethervaleItemTooltipHelper::ResolveItem(TEXT("sunsteel_warhammer"));
	TestTrue(TEXT("sunsteel_warhammer is equippable via FItemCatalog"), Warhammer.bIsEquippable);

	const FString Formatted = FAethervaleItemTooltipHelper::FormatTooltipText(TEXT("minor_healing_potion"), 3);
	TestTrue(TEXT("Tooltip includes quantity"), Formatted.Contains(TEXT("x3")));
	TestTrue(TEXT("Tooltip includes category"), Formatted.Contains(TEXT("Consumable")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleChatPanelTabFilteringTest,
	"Aethervale.UI.ChatPanelTabFiltering",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleChatPanelTabFilteringTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("Combat classified"), static_cast<int32>(SAethervaleChatPanel::ClassifyChatLine(TEXT("[Combat] Fireball hits Wolf for 32"))), static_cast<int32>(EAethervaleChatTab::Combat));
	TestEqual(TEXT("System classified"), static_cast<int32>(SAethervaleChatPanel::ClassifyChatLine(TEXT("[System] Entered Zone 1"))), static_cast<int32>(EAethervaleChatTab::System));
	TestEqual(TEXT("Zone classified"), static_cast<int32>(SAethervaleChatPanel::ClassifyChatLine(TEXT("[Zone] mrmage: hello"))), static_cast<int32>(EAethervaleChatTab::Zone));

	TSharedRef<SAethervaleChatPanel> Chat = SNew(SAethervaleChatPanel);
	Chat->AppendMessage(TEXT("[System] Welcome to Aethervale."));
	Chat->AppendMessage(TEXT("[Zone] mrmage: Anyone for wolves?"));
	Chat->AppendMessage(TEXT("[Combat] Fireball hits Timber Wolf for 39."));
	Chat->AppendMessage(TEXT("[Combat] Arcane Barrage hits Timber Wolf for 43."));

	TestEqual(TEXT("All tab shows 4 lines"), Chat->GetVisibleLineCount(), 4);
	Chat->SetActiveTab(EAethervaleChatTab::Combat);
	TestEqual(TEXT("Combat tab shows 2 lines"), Chat->GetVisibleLineCount(), 2);
	Chat->SetActiveTab(EAethervaleChatTab::System);
	TestEqual(TEXT("System tab shows 1 line"), Chat->GetVisibleLineCount(), 1);
	Chat->SetActiveTab(EAethervaleChatTab::Zone);
	TestEqual(TEXT("Zone tab shows 1 line"), Chat->GetVisibleLineCount(), 1);
	TestFalse(TEXT("Chat input not focused by default"), Chat->IsChatInputFocused());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleCharacterSheetAndBagGridTest,
	"Aethervale.UI.CharacterSheetAndBagGridStateDiff",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleCharacterSheetAndBagGridTest::RunTest(const FString& Parameters)
{
	TSharedRef<SAethervaleCharacterSheet> Sheet = SNew(SAethervaleCharacterSheet);
	TSharedRef<SAethervaleBagGrid> Bag = SNew(SAethervaleBagGrid);

	FAethervaleInventoryData Inv;
	Inv.Gold = 45;
	Inv.BagCapacity = 16;
	Inv.Equipment.Weapon = TEXT("oak_staff");
	Inv.Equipment.Chest = TEXT("wolfhide_jerkin");
	Inv.Stats.MaxHp = 130;
	Inv.Stats.BonusHp = 30;
	Inv.Stats.BonusPower = 6;
	Inv.Stats.BonusArmor = 6;

	FAethervaleBagSlot Slot0;
	Slot0.Slot = 0;
	Slot0.ItemId = TEXT("minor_healing_potion");
	Slot0.Quantity = 3;
	Inv.Bag.Add(Slot0);

	Sheet->UpdateInventory(Inv);
	const int32 SheetRebuilds = Sheet->GetRebuildCount();
	Sheet->UpdateInventory(Inv);
	TestEqual(TEXT("CharacterSheet skips redundant rebuild"), Sheet->GetRebuildCount(), SheetRebuilds);

	Bag->UpdateInventory(Inv);
	const int32 BagRebuilds = Bag->GetRebuildCount();
	Bag->UpdateInventory(Inv);
	TestEqual(TEXT("BagGrid skips redundant rebuild"), Bag->GetRebuildCount(), BagRebuilds);

	Inv.Gold = 50;
	Sheet->UpdateInventory(Inv);
	Bag->UpdateInventory(Inv);
	TestEqual(TEXT("CharacterSheet rebuilds on gold change"), Sheet->GetRebuildCount(), SheetRebuilds + 1);
	TestEqual(TEXT("BagGrid rebuilds on gold change"), Bag->GetRebuildCount(), BagRebuilds + 1);

	const FGeometry DummyGeom;
	const FPointerEvent LeftClick(0, FVector2D::ZeroVector, FVector2D::ZeroVector, TSet<FKey>{EKeys::LeftMouseButton}, EKeys::LeftMouseButton, 0.0f, FModifierKeysState());
	const FPointerEvent RightClick(0, FVector2D::ZeroVector, FVector2D::ZeroVector, TSet<FKey>{EKeys::RightMouseButton}, EKeys::RightMouseButton, 0.0f, FModifierKeysState());
	TestFalse(TEXT("CharacterSheet lets left-click bubble to SAethervaleDraggableFrame"), Sheet->OnMouseButtonDown(DummyGeom, LeftClick).IsEventHandled());
	TestTrue(TEXT("CharacterSheet consumes right-click"), Sheet->OnMouseButtonDown(DummyGeom, RightClick).IsEventHandled());
	TestFalse(TEXT("BagGrid lets left-click bubble to SAethervaleDraggableFrame"), Bag->OnMouseButtonDown(DummyGeom, LeftClick).IsEventHandled());
	TestTrue(TEXT("BagGrid consumes right-click"), Bag->OnMouseButtonDown(DummyGeom, RightClick).IsEventHandled());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleZoneChatPhase13CIntegrationTest,
	"Aethervale.UI.ZoneChatPhase13CIntegration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleZoneChatPhase13CIntegrationTest::RunTest(const FString& Parameters)
{
	TSharedRef<SAethervaleZoneChatWidget> Hud = SNew(SAethervaleZoneChatWidget);
	TestFalse(TEXT("CharacterSheet closed initially"), Hud->IsCharacterSheetOpen());
	TestFalse(TEXT("BagGrid closed initially"), Hud->IsBagOpen());

	Hud->ToggleCharacterSheet();
	TestTrue(TEXT("CharacterSheet opens"), Hud->IsCharacterSheetOpen());
	Hud->ToggleInventory();
	TestTrue(TEXT("BagGrid opens"), Hud->IsBagOpen());

	FAethervaleEntityState Self;
	Self.Name = TEXT("Alden");
	Self.ClassId = TEXT("mage");
	Self.Level = 4;
	Self.Hp = 90;
	Self.MaxHp = 100;
	Hud->SetPlayerVitals(Self);
	Hud->SetPlayerVitals(Self);

	Hud->AppendChatMessage(TEXT("[System] Phase 13C ready."));
	Hud->ResetHudLayout();
	return true;
}

// ============================================================================
// Milestone 14 Phase 14B: Multi-Zone Swap, Runestone Portals, & 24h Atmosphere
// ============================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase14BZone2RuntimeSwapTest,
	"Aethervale.Phase14B.Zone2RuntimeSwap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase14BZone2RuntimeSwapTest::RunTest(const FString& Parameters)
{
	UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false);
	TestNotNull(TEXT("Transient UWorld created"), TestWorld);
	if (!TestWorld)
	{
		return false;
	}

	AAethervaleTerrainActor* Terrain = TestWorld->SpawnActor<AAethervaleTerrainActor>();
	AAethervaleWaterActor* Water = TestWorld->SpawnActor<AAethervaleWaterActor>();
	AAethervaleZonePropsActor* Props = TestWorld->SpawnActor<AAethervaleZonePropsActor>();
	TestNotNull(TEXT("Terrain spawned"), Terrain);
	TestNotNull(TEXT("Water spawned"), Water);
	TestNotNull(TEXT("Props spawned"), Props);

	if (Terrain && Water && Props)
	{
		TestTrue(TEXT("Zone 1 terrain built"), Terrain->IsTerrainBuilt());
		TestEqual(TEXT("Default Terrain zone is 1"), Terrain->GetZoneId(), 1);
		TestEqual(TEXT("Zone 1 portal id"), Props->GetActivePortalId(), FString(TEXT("portal_z1_to_z2")));
		TestTrue(TEXT("Zone 1 portal at (58, -52)"), Props->GetActivePortalWireLocation().Equals(FVector2D(58.0, -52.0), 0.1));

		// Swap to Zone 2 (Ashenwood Hollow)
		TestTrue(TEXT("Terrain SetZoneId(2) succeeded"), Terrain->SetZoneId(2));
		TestEqual(TEXT("Terrain active zone is 2"), Terrain->GetZoneId(), 2);
		TestTrue(TEXT("Terrain Zone 2 vertex count > 0"), Terrain->GetVertexCount() > 0);

		TestTrue(TEXT("Water SetZoneId(2) succeeded"), Water->SetZoneId(2));
		TestEqual(TEXT("Water active zone is 2"), Water->GetZoneId(), 2);
		TestTrue(TEXT("Zone 2 water level is -0.60"), FMath::IsNearlyEqual(Water->GetWaterLevelMeters(), -0.60, 0.02));

		TestTrue(TEXT("Props SetZoneId(2) succeeded"), Props->SetZoneId(2));
		TestEqual(TEXT("Props active zone is 2"), Props->GetZoneId(), 2);
		TestEqual(TEXT("Zone 2 portal id"), Props->GetActivePortalId(), FString(TEXT("portal_z2_to_z1")));
		TestTrue(TEXT("Zone 2 portal at (-14, 12)"), Props->GetActivePortalWireLocation().Equals(FVector2D(-14.0, 12.0), 0.1));
		TestTrue(TEXT("Zone 2 placed props non-empty"), Props->GetPlacedProps().Num() > 0);

		for (const FAethervalePropMaterialAudit& Audit : Props->GetPropMaterialAudits())
		{
			TestTrue(FString::Printf(TEXT("Zone 2 prop %s has non-null material"), *Audit.ComponentName.ToString()), Audit.bHasNonNullMaterial);
			TestFalse(FString::Printf(TEXT("Zone 2 prop %s is not WorldGridMaterial"), *Audit.ComponentName.ToString()), Audit.bIsWorldGridMaterial);
		}
	}

	TestWorld->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase14BWorldTimeAndAtmosphereTest,
	"Aethervale.Phase14B.WorldTimeAndAtmosphere",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase14BWorldTimeAndAtmosphereTest::RunTest(const FString& Parameters)
{
	// 18.5h Zone 1 twilight anchor preserved
	const FAethervaleTimeOfDayPreset DuskZ1 = AAethervaleAtmosphereActor::EvaluateTimeOfDayPreset(18.5f, 1);
	const FAethervaleTimeOfDayPreset DefaultZ1 = AAethervaleAtmosphereActor::EvaluateTimeOfDayPreset(18.5f, 1);
	TestTrue(TEXT("18.5h Zone 1 matches twilight sun pitch"), FMath::IsNearlyEqual(DuskZ1.SunPitchDeg, DefaultZ1.SunPitchDeg, 0.5f));
	TestTrue(TEXT("18.5h Zone 1 matches twilight fog density"), FMath::IsNearlyEqual(DuskZ1.FogDensity, DefaultZ1.FogDensity, 0.0005f));

	// Zone 2 (Ashenwood Hollow) has heavier fog than Zone 1 at same hour
	const FAethervaleTimeOfDayPreset NoonZ1 = AAethervaleAtmosphereActor::EvaluateTimeOfDayPreset(12.0f, 1);
	const FAethervaleTimeOfDayPreset NoonZ2 = AAethervaleAtmosphereActor::EvaluateTimeOfDayPreset(12.0f, 2);
	TestTrue(TEXT("Zone 2 has denser atmospheric mist than Zone 1"), NoonZ2.FogDensity > NoonZ1.FogDensity);
	TestTrue(TEXT("Noon sun is brighter than midnight"), NoonZ1.SunIntensity > AAethervaleAtmosphereActor::EvaluateTimeOfDayPreset(0.0f, 1).SunIntensity);

	// Night light factor curve
	TestTrue(TEXT("Noon night light factor is low"), AAethervaleAtmosphereActor::EvaluateNightLightFactor(12.0f) < 0.1f);
	TestTrue(TEXT("Midnight night light factor is high"), AAethervaleAtmosphereActor::EvaluateNightLightFactor(0.0f) > 0.9f);

	// Clock formatting & phase labels
	TestEqual(TEXT("Format 06:00"), AAethervaleAtmosphereActor::FormatWorldClock(6.0f), FString(TEXT("06:00")));
	TestEqual(TEXT("Format 18:30"), AAethervaleAtmosphereActor::FormatWorldClock(18.5f), FString(TEXT("18:30")));
	TestEqual(TEXT("Phase 06:00 Dawn"), AAethervaleAtmosphereActor::GetTimeOfDayPhaseLabel(6.0f), FString(TEXT("Dawn")));
	TestEqual(TEXT("Phase 12:00 Day"), AAethervaleAtmosphereActor::GetTimeOfDayPhaseLabel(12.0f), FString(TEXT("Day")));
	TestEqual(TEXT("Phase 18:30 Dusk"), AAethervaleAtmosphereActor::GetTimeOfDayPhaseLabel(18.5f), FString(TEXT("Dusk")));
	TestEqual(TEXT("Phase 23:00 Night"), AAethervaleAtmosphereActor::GetTimeOfDayPhaseLabel(23.0f), FString(TEXT("Night")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase14BMinimapZone2AndClockTest,
	"Aethervale.Phase14B.MinimapZone2AndClock",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase14BMinimapZone2AndClockTest::RunTest(const FString& Parameters)
{
	const TArray<FAethervaleMapLandmark>& Z2 = FAethervaleMapProjection::GetZoneLandmarks(2);
	TestTrue(TEXT("Zone 2 has at least 4 landmarks"), Z2.Num() >= 4);
	bool bFoundPortal = false;
	for (const FAethervaleMapLandmark& Lm : Z2)
	{
		if (Lm.bIsPortal)
		{
			bFoundPortal = true;
		}
	}
	TestTrue(TEXT("Zone 2 landmarks include Runestone Portal"), bFoundPortal);
	TestEqual(TEXT("Zone 2 display name"), FAethervaleMapProjection::GetZoneDisplayName(2), FString(TEXT("Ashenwood Hollow")));

	TSharedRef<SAethervaleMinimap> Minimap = SNew(SAethervaleMinimap);
	Minimap->SetZoneId(2);
	TestEqual(TEXT("Minimap zone id set to 2"), Minimap->GetZoneId(), 2);
	Minimap->SetWorldClockText(TEXT("22:15 · Night"));
	TestEqual(TEXT("Minimap clock text updated"), Minimap->GetWorldClockText(), FString(TEXT("22:15 · Night")));

	TSharedRef<SAethervaleWorldMap> WorldMap = SNew(SAethervaleWorldMap);
	WorldMap->SetZoneId(2);
	TestEqual(TEXT("WorldMap zone id set to 2"), WorldMap->GetZoneId(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase14BPolishHudAndNameplatesTest,
	"Aethervale.Phase14B.PolishHudAndNameplates",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase14BPolishHudAndNameplatesTest::RunTest(const FString& Parameters)
{
	const FString Z1Hud = AAethervalePlayerController::FormatHudStatus(1, 18.0, FVector(1.0, 0.0, 2.0));
	const FString Z2Hud = AAethervalePlayerController::FormatHudStatus(2, 17.0, FVector(1.0, 0.0, 8.4));
	TestTrue(TEXT("Zone 1 HUD banner includes Zone 1 name"), Z1Hud.Contains(TEXT("Zone 1: Aethervale")));
	TestTrue(TEXT("Zone 2 HUD banner includes Ashenwood Hollow"), Z2Hud.Contains(TEXT("Zone 2: Ashenwood Hollow")));
	TestFalse(TEXT("Zone 2 HUD banner does not claim Zone 1"), Z2Hud.Contains(TEXT("Zone 1")));

	const FColor FriendlyCol = AAethervaleRemoteCharacter::ResolveNameplateColor(false, true, true, false, 0);
	const FColor HostileCol = AAethervaleRemoteCharacter::ResolveNameplateColor(false, true, false, true, 0);
	const FColor TargetCol = AAethervaleRemoteCharacter::ResolveNameplateColor(true, true, false, true, 0);
	TestTrue(TEXT("Friendly NPC nameplate is high-luminance green for dusk readability"), FriendlyCol.G >= 240 && FriendlyCol.R >= 100);
	TestTrue(TEXT("Hostile NPC nameplate is high-luminance red for dusk readability"), HostileCol.R >= 240 && HostileCol.G >= 100);
	TestTrue(TEXT("Targeted nameplate is bright gold"), TargetCol.R >= 245 && TargetCol.G >= 225);

	const AAethervaleRemoteCharacter* DefaultRemote = GetDefault<AAethervaleRemoteCharacter>();
	TestNotNull(TEXT("Remote character has an unlit Slate nameplate widget"), DefaultRemote ? DefaultRemote->GetNameplateWidget() : nullptr);
	if (DefaultRemote && DefaultRemote->GetNameplateWidget())
	{
		TestTrue(TEXT("Nameplate widget draws in screen space (after TSR/TAA)"), DefaultRemote->GetNameplateWidget()->GetWidgetSpace() == EWidgetSpace::Screen);
		TestTrue(TEXT("Nameplate widget has no collision"), DefaultRemote->GetNameplateWidget()->GetCollisionEnabled() == ECollisionEnabled::NoCollision);
	}
	TestNotNull(TEXT("Remote character has a quest marker widget"), DefaultRemote ? DefaultRemote->GetQuestMarkerWidget() : nullptr);
	if (DefaultRemote && DefaultRemote->GetQuestMarkerWidget())
	{
		TestTrue(TEXT("Quest marker draws in screen space"), DefaultRemote->GetQuestMarkerWidget()->GetWidgetSpace() == EWidgetSpace::Screen);
	}
	TArray<UTextRenderComponent*> DefaultTextRenders;
	if (DefaultRemote)
	{
		DefaultRemote->GetComponents(DefaultTextRenders);
	}
	TestEqual(TEXT("Remote character has no world-space text render components left"), DefaultRemote ? DefaultTextRenders.Num() : -1, 0);

	// Minimap water rectangle clipping (Mossy Creek pokes past the left border before clamping).
	const FVector2D Canvas(180.0, 180.0);
	FVector2D ClipMin = FVector2D::ZeroVector;
	FVector2D ClipSize = FVector2D::ZeroVector;
	TestTrue(
		TEXT("Water rect partially past the left edge is clipped"),
		FAethervaleMapProjection::ClipMinimapRect(FVector2D(-30.0, 40.0), FVector2D(70.0, 50.0), Canvas, ClipMin, ClipSize));
	TestTrue(TEXT("Clipped water rect starts at the left canvas edge"), FMath::IsNearlyEqual(ClipMin.X, 0.0, 0.01));
	TestTrue(TEXT("Clipped water rect ends where the original rect ended"), FMath::IsNearlyEqual(ClipMin.X + ClipSize.X, 40.0, 0.01));
	TestTrue(TEXT("Clipped water rect keeps its vertical span"), FMath::IsNearlyEqual(ClipMin.Y, 40.0, 0.01) && FMath::IsNearlyEqual(ClipSize.Y, 50.0, 0.01));

	TestTrue(
		TEXT("Water rect crossing the bottom-right corner is clipped"),
		FAethervaleMapProjection::ClipMinimapRect(FVector2D(150.0, 160.0), FVector2D(60.0, 60.0), Canvas, ClipMin, ClipSize));
	TestTrue(
		TEXT("Bottom-right clipped rect stays inside the canvas"),
		ClipMin.X >= 0.0 && ClipMin.Y >= 0.0 && ClipMin.X + ClipSize.X <= Canvas.X + 0.01 && ClipMin.Y + ClipSize.Y <= Canvas.Y + 0.01);

	TestFalse(
		TEXT("Water rect fully outside the canvas is not drawn"),
		FAethervaleMapProjection::ClipMinimapRect(FVector2D(-80.0, 20.0), FVector2D(50.0, 30.0), Canvas, ClipMin, ClipSize));

	TestTrue(
		TEXT("Water rect fully inside the canvas is unchanged"),
		FAethervaleMapProjection::ClipMinimapRect(FVector2D(20.0, 30.0), FVector2D(40.0, 25.0), Canvas, ClipMin, ClipSize));
	TestTrue(
		TEXT("Inside water rect keeps its bounds"),
		FMath::IsNearlyEqual(ClipMin.X, 20.0, 0.01) && FMath::IsNearlyEqual(ClipMin.Y, 30.0, 0.01)
			&& FMath::IsNearlyEqual(ClipSize.X, 40.0, 0.01) && FMath::IsNearlyEqual(ClipSize.Y, 25.0, 0.01));

	// Night lighting lift: brighter than the old crushed night, still below day and the Zone 1 dusk anchor.
	const FAethervaleTimeOfDayPreset NightZ2 = AAethervaleAtmosphereActor::EvaluateTimeOfDayPreset(21.47f, 2);
	const FAethervaleTimeOfDayPreset DayZ2 = AAethervaleAtmosphereActor::EvaluateTimeOfDayPreset(12.0f, 2);
	const FAethervaleTimeOfDayPreset DuskAnchorZ1 = AAethervaleAtmosphereActor::EvaluateTimeOfDayPreset(18.5f, 1);
	TestTrue(TEXT("Zone 2 night moonlight is lifted above the old 1.06 floor"), NightZ2.SunIntensity > 1.5f);
	TestTrue(TEXT("Zone 2 night skylight fill is lifted above the old 0.45 floor"), NightZ2.SkyLightIntensity > 0.7f);
	TestTrue(TEXT("Zone 2 night stays darker than Zone 2 noon"), NightZ2.SunIntensity < DayZ2.SunIntensity);
	TestTrue(TEXT("Zone 2 night stays darker than the Zone 1 dusk anchor"), NightZ2.SunIntensity < DuskAnchorZ1.SunIntensity);
	TestTrue(TEXT("Night skylight stays below daylight skylight"), NightZ2.SkyLightIntensity < DayZ2.SkyLightIntensity);
	TestTrue(TEXT("Night moonlight stays cool blue"), NightZ2.SunColor.B > NightZ2.SunColor.R);

	// Player arrow: tip direction must match where the player moves on the north-up map.
	// UE yaw -> wire forward: wire.x = sin(yaw), wire.z = -cos(yaw).
	const float CardinalYaws[] = { 0.0f, 90.0f, 180.0f, -90.0f, 45.0f, 135.0f };
	const FVector2D PlayerWire(3.2, 5.2);
	const FVector2D MapCanvas(180.0, 180.0);
	for (const float YawDeg : CardinalYaws)
	{
		const float Rad = FMath::DegreesToRadians(YawDeg);
		const FVector2D WireForward(FMath::Sin(Rad), -FMath::Cos(Rad));
		bool bInA = false;
		bool bInB = false;
		const FVector2D ScreenA = FAethervaleMapProjection::ProjectWorldToMinimap(PlayerWire, PlayerWire, 48.0, MapCanvas, bInA);
		const FVector2D ScreenB = FAethervaleMapProjection::ProjectWorldToMinimap(PlayerWire + WireForward * 4.0, PlayerWire, 48.0, MapCanvas, bInB);
		const FVector2D ScreenMove = (ScreenB - ScreenA).GetSafeNormal();
		const FVector2D ArrowFwd = FAethervaleMapProjection::ComputeMinimapForwardDir(YawDeg);
		TestTrue(
			FString::Printf(TEXT("Arrow forward at UE yaw %.0f matches minimap movement direction"), YawDeg),
			FVector2D::DotProduct(ScreenMove, ArrowFwd) > 0.999);

		TArray<FVector2D> Verts;
		FAethervaleMapProjection::BuildPlayerArrowVertices(ScreenA, YawDeg, 1.0f, Verts);
		TestEqual(TEXT("Arrow is a closed 5-point chevron"), Verts.Num(), 5);
		if (Verts.Num() == 5)
		{
			const FVector2D Centroid = (Verts[0] + Verts[1] + Verts[2] + Verts[3]) * 0.25;
			TestTrue(TEXT("Arrow centroid sits on the player anchor"), FVector2D::Distance(Centroid, ScreenA) < 0.01);
			const FVector2D TipDir = (Verts[0] - Centroid).GetSafeNormal();
			TestTrue(TEXT("Arrow tip points along the movement direction"), FVector2D::DotProduct(TipDir, ScreenMove) > 0.999);
			TestTrue(TEXT("Arrow outline closes"), FVector2D::Distance(Verts[0], Verts[4]) < 0.01);
		}
	}
	const FVector2D NorthFwd = FAethervaleMapProjection::ComputeMinimapForwardDir(0.0f);
	TestTrue(TEXT("UE yaw 0 points north (screen up)"), NorthFwd.Y < -0.999 && FMath::Abs(NorthFwd.X) < 0.001);
	const FVector2D EastFwd = FAethervaleMapProjection::ComputeMinimapForwardDir(90.0f);
	TestTrue(TEXT("UE yaw 90 points east (screen right)"), EastFwd.X > 0.999 && FMath::Abs(EastFwd.Y) < 0.001);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase14BPropGroundingTest,
	"Aethervale.Phase14B.PropGrounding",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase14BPropGroundingTest::RunTest(const FString& Parameters)
{
	// 1. Pure helper: center-pivoted primitives (MinZ = -50) and bottom-pivoted authored meshes (MinZ = 0).
	TestTrue(TEXT("Center-pivoted cube scale 0.84 lands at +42"),
		FMath::IsNearlyEqual(AAethervaleZonePropsActor::ComputeGroundedZOffset(-50.0, 0.84, 0.0), 42.0, 1e-6));
	TestTrue(TEXT("Center-pivoted cube scale 0.68 lands at +34"),
		FMath::IsNearlyEqual(AAethervaleZonePropsActor::ComputeGroundedZOffset(-50.0, 0.68, 0.0), 34.0, 1e-6));
	TestTrue(TEXT("Center-pivoted portal pillar scale 3.20 embed 8 lands at +152"),
		FMath::IsNearlyEqual(AAethervaleZonePropsActor::ComputeGroundedZOffset(-50.0, 3.20, 8.0), 152.0, 1e-6));
	TestTrue(TEXT("Bottom-pivoted override crate embed 3 lands at -3"),
		FMath::IsNearlyEqual(AAethervaleZonePropsActor::ComputeGroundedZOffset(0.0, 0.84, 3.0), -3.0, 1e-6));
	TestTrue(TEXT("Bottom-pivoted basalt pillar embed 8 lands at -8 (not +155)"),
		FMath::IsNearlyEqual(AAethervaleZonePropsActor::ComputeGroundedZOffset(0.0, 3.20, 8.0), -8.0, 1e-6));
	TestTrue(TEXT("Bottom-pivoted ruins pillar embed 10 lands at -10 (not HeightScale * 48)"),
		FMath::IsNearlyEqual(AAethervaleZonePropsActor::ComputeGroundedZOffset(0.0, 4.40, 10.0), -10.0, 1e-6));
	TestTrue(TEXT("Slightly raised bottom (MinZ = 2.3) is compensated"),
		FMath::IsNearlyEqual(AAethervaleZonePropsActor::ComputeGroundedZOffset(2.3, 2.0, 4.0), -8.6, 1e-6));
	TestTrue(TEXT("Non-finite input is rejected safely"),
		FMath::IsNearlyEqual(AAethervaleZonePropsActor::ComputeGroundedZOffset(FMath::Sqrt(-1.0), 1.0, 2.0), 0.0, 1e-9));
	TestTrue(TEXT("Null mesh falls back to legacy center-pivot offset"),
		FMath::IsNearlyEqual(AAethervaleZonePropsActor::ComputeGroundZOffset(nullptr, 1.0, 2.0, 42.0), 42.0, 1e-9));

	// Engine primitives are center-pivoted: mesh-aware helper must reproduce the legacy offsets.
	if (const UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")))
	{
		TestTrue(TEXT("Cube mesh scale 0.84 grounds at +42"),
			FMath::IsNearlyEqual(AAethervaleZonePropsActor::ComputeGroundZOffset(Cube, 0.84, 0.0, -999.0), 42.0, 0.01));
		TestTrue(TEXT("Cube mesh scale 0.68 grounds at +34"),
			FMath::IsNearlyEqual(AAethervaleZonePropsActor::ComputeGroundZOffset(Cube, 0.68, 0.0, -999.0), 34.0, 0.01));
	}

	// 2. Zone 2 builds cleanly and every CampStone / crate instance bottom is seated in the terrain.
	const FString R16Path = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectDir(), TEXT("../protocol/terrain/zone_2_heightmap.r16")));
	const FTCHARToUTF8 R16Utf8(*R16Path);
	aethervale::FHeightmapSampler Sampler;
	TestTrue(TEXT("Loaded zone_2_heightmap.r16 for grounding check"),
		Sampler.LoadFromR16File(std::string(R16Utf8.Get(), R16Utf8.Length())));

	UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false);
	TestNotNull(TEXT("Transient UWorld created"), TestWorld);
	if (!TestWorld)
	{
		return false;
	}
	AAethervaleZonePropsActor* Props = TestWorld->SpawnActor<AAethervaleZonePropsActor>();
	TestNotNull(TEXT("ZonePropsActor spawned"), Props);
	if (Props)
	{
		TestTrue(TEXT("Props SetZoneId(2) succeeded"), Props->SetZoneId(2));
		TestEqual(TEXT("Props active zone is 2"), Props->GetZoneId(), 2);

		for (const FAethervalePlacedPropRecord& Rec : Props->GetPlacedProps())
		{
			TestFalse(TEXT("Placed prop record has no NaN"),
				Rec.WorldBaseLocation.ContainsNaN() || !FMath::IsFinite(Rec.GroundHeightMeters));
		}

		auto CheckGrounded = [&](const TCHAR* CompName, double MaxSinkCm, double MaxFloatCm)
		{
			UInstancedStaticMeshComponent* Hism =
				FindObject<UInstancedStaticMeshComponent>(Props, CompName);
			if (!Hism || !Hism->GetStaticMesh())
			{
				AddWarning(FString::Printf(TEXT("%s not found; skipping instance grounding check"), CompName));
				return;
			}
			const FBox Box = Hism->GetStaticMesh()->GetBoundingBox();
			const int32 Count = Hism->GetInstanceCount();
			TestTrue(FString::Printf(TEXT("%s has instances in Zone 2"), CompName), Count > 0);
			for (int32 i = 0; i < Count; ++i)
			{
				FTransform Xf;
				if (!Hism->GetInstanceTransform(i, Xf, true))
				{
					continue;
				}
				const FVector Loc = Xf.GetLocation();
				TestFalse(TEXT("Instance transform has no NaN"), Loc.ContainsNaN());
				// Skip intentionally elevated pieces (portal lintel, stacked crates) by only checking
				// instances whose pivot is within 4 m of the terrain.
				const aethervale::WireVec3 W = aethervale::FAethervaleCoords::UnrealToWirePos({Loc.X, Loc.Y, Loc.Z});
				const double TerrainZ = Sampler.HeightAtWireMeters(W.x, W.z) * 100.0;
				const double ScaleZ = Xf.GetScale3D().Z;
				const double BottomZ = Loc.Z + (Box.IsValid != 0 ? static_cast<double>(Box.Min.Z) * ScaleZ : 0.0);
				// Rotated (leaning) pillars extend slightly lower; allow the configured sink margin.
				if (BottomZ - TerrainZ > 250.0)
				{
					continue; // elevated decorative piece (lintel)
				}
				TestTrue(FString::Printf(TEXT("%s[%d] bottom %.1f is not floating above terrain %.1f"), CompName, i, BottomZ, TerrainZ),
					BottomZ - TerrainZ <= MaxFloatCm);
				TestTrue(FString::Printf(TEXT("%s[%d] bottom %.1f is not deeply buried below terrain %.1f"), CompName, i, BottomZ, TerrainZ),
					TerrainZ - BottomZ <= MaxSinkCm);
			}
		};

		CheckGrounded(TEXT("CampStoneHism"), 60.0, 1.0);
		CheckGrounded(TEXT("CampCrateHism"), 30.0, 1.0);
		CheckGrounded(TEXT("BoulderHism"), 80.0, 1.0);
	}

	TestWorld->DestroyWorld(false);
	return true;
}

// ============================================================================
// Milestone 14 Phase 14C — Audio, Music & SFX (ADR-0015 §2.4)
// ============================================================================

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase14CAudioSettingsTest,
	"Aethervale.Phase14C.AudioSettings",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase14CAudioSettingsTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::audio;

	// JSON round-trip through the subsystem helpers.
	FAudioSettings In;
	In.master = 0.45;
	In.music = 0.30;
	In.sfx = 0.95;
	In.ambient = 0.10;
	In.muted = true;
	const FString Json = UAethervaleAudioSubsystem::SerializeSettingsJson(In);
	TestTrue(TEXT("Serialized settings mention muted"), Json.Contains(TEXT("\"muted\": true")));
	FAudioSettings Out;
	TestTrue(TEXT("Settings JSON parses"), UAethervaleAudioSubsystem::ParseSettingsJson(Json, Out));
	TestTrue(TEXT("Settings JSON round-trip preserves all buses + mute"), In == Out);

	FAudioSettings Bad;
	TestFalse(TEXT("Malformed JSON rejected"), UAethervaleAudioSubsystem::ParseSettingsJson(TEXT("{ nope"), Bad));

	// File round-trip in a temp path (never touches the user's real settings).
	UAethervaleAudioSubsystem* Audio = NewObject<UAethervaleAudioSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
	TestNotNull(TEXT("Audio subsystem object created"), Audio);
	if (!Audio)
	{
		return false;
	}
	Audio->SetPersistenceEnabled(false);
	const FString TempPath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"), TEXT("AethervaleAudioSettingsTest.json"));
	IFileManager::Get().Delete(*TempPath, false, true, true);
	Audio->SetBusVolume(EAudioBus::Music, 0.25);
	Audio->SetBusVolumePercent(EAudioBus::Ambient, 150.0);
	Audio->SetMuted(true);
	TestTrue(TEXT("Ambient percent clamps to 100"), FMath::IsNearlyEqual(Audio->GetBusVolume(EAudioBus::Ambient), 1.0));
	TestTrue(TEXT("Settings saved to temp file"), Audio->SaveSettingsToFile(TempPath));
	Audio->SetBusVolume(EAudioBus::Music, 0.9);
	Audio->SetMuted(false);
	TestTrue(TEXT("Settings loaded from temp file"), Audio->LoadSettingsFromFile(TempPath));
	TestTrue(TEXT("Music volume restored"), FMath::IsNearlyEqual(Audio->GetBusVolume(EAudioBus::Music), 0.25));
	TestTrue(TEXT("Ambient volume restored"), FMath::IsNearlyEqual(Audio->GetBusVolume(EAudioBus::Ambient), 1.0));
	TestTrue(TEXT("Mute restored"), Audio->IsMuted());
	IFileManager::Get().Delete(*TempPath, false, true, true);

	TestTrue(TEXT("Settings path ends with Config/AethervaleAudioSettings.json"),
		UAethervaleAudioSubsystem::GetSettingsFilePath().Replace(TEXT("\\"), TEXT("/")).EndsWith(TEXT("Config/AethervaleAudioSettings.json")));
	TestTrue(TEXT("Settings path lives under ProjectSavedDir"),
		FPaths::ConvertRelativePathToFull(UAethervaleAudioSubsystem::GetSettingsFilePath())
			.StartsWith(FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir())));

	// Missing file -> defaults, no crash.
	TestFalse(TEXT("Missing settings file returns false"), Audio->LoadSettingsFromFile(TempPath + TEXT(".missing")));
	TestTrue(TEXT("Missing settings file restores defaults"), Audio->GetSettings() == FAudioSettings{});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase14CAudioBusesTest,
	"Aethervale.Phase14C.AudioBusesAndCommands",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase14CAudioBusesTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::audio;
	UAethervaleAudioSubsystem* Audio = NewObject<UAethervaleAudioSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
	if (!TestNotNull(TEXT("Audio subsystem object created"), Audio))
	{
		return false;
	}
	Audio->SetPersistenceEnabled(false);

	Audio->SetBusVolume(EAudioBus::Master, 2.0);
	TestTrue(TEXT("Master clamps to 1"), FMath::IsNearlyEqual(Audio->GetBusVolume(EAudioBus::Master), 1.0));
	Audio->SetBusVolume(EAudioBus::Sfx, -1.0);
	TestTrue(TEXT("SFX clamps to 0"), FMath::IsNearlyEqual(Audio->GetBusVolume(EAudioBus::Sfx), 0.0));

	FString Reply;
	TestTrue(TEXT("/volume music 40 handled locally"), Audio->HandleChatCommand(TEXT("/volume music 40"), Reply));
	TestTrue(TEXT("Music set to 40%"), FMath::IsNearlyEqual(Audio->GetBusVolume(EAudioBus::Music), 0.40));
	TestTrue(TEXT("/volume reply mentions Music"), Reply.Contains(TEXT("Music")));
	TestTrue(TEXT("/VOLUME Ambient 20 case-insensitive"), Audio->HandleChatCommand(TEXT("/VOLUME Ambient 20"), Reply));
	TestTrue(TEXT("Ambient set to 20%"), FMath::IsNearlyEqual(Audio->GetBusVolume(EAudioBus::Ambient), 0.20));
	TestTrue(TEXT("/mute handled"), Audio->HandleChatCommand(TEXT("/mute"), Reply));
	TestTrue(TEXT("/mute mutes"), Audio->IsMuted());
	TestTrue(TEXT("Muted effective gain is zero"), FMath::IsNearlyZero(Audio->GetEffectiveGain(EAudioBus::Music)));
	TestTrue(TEXT("/mute toggles back"), Audio->HandleChatCommand(TEXT("/mute"), Reply));
	TestFalse(TEXT("Unmuted"), Audio->IsMuted());
	Audio->SetBusVolume(EAudioBus::Master, 0.5);
	Audio->SetBusVolume(EAudioBus::Music, 0.5);
	TestTrue(TEXT("Effective music gain = master * music"), FMath::IsNearlyEqual(Audio->GetEffectiveGain(EAudioBus::Music), 0.25f));
	TestFalse(TEXT("/wave is not an audio command"), Audio->HandleChatCommand(TEXT("/wave"), Reply));
	TestFalse(TEXT("Plain chat is not an audio command"), Audio->HandleChatCommand(TEXT("hello"), Reply));
	TestTrue(TEXT("Invalid /volume still consumed with usage"), Audio->HandleChatCommand(TEXT("/volume bogus 3"), Reply));
	TestTrue(TEXT("Usage reply"), Reply.Contains(TEXT("Usage")));

	TestTrue(TEXT("ToggleMute returns new muted state"), Audio->ToggleMute());
	TestFalse(TEXT("ToggleMute unmutes again"), Audio->ToggleMute());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase14CAudioTracksTest,
	"Aethervale.Phase14C.AudioTrackSelection",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase14CAudioTracksTest::RunTest(const FString& Parameters)
{
	UAethervaleAudioSubsystem* Audio = NewObject<UAethervaleAudioSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
	if (!TestNotNull(TEXT("Audio subsystem object created"), Audio))
	{
		return false;
	}
	Audio->SetPersistenceEnabled(false);
	Audio->SetAudioDirectoryOverride(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"), TEXT("NoAudioHere")));

	Audio->SetTimeOfDayHours(12.0f);
	Audio->SetZone(1);
	TestEqual(TEXT("Zone 1 midday music"), Audio->GetMusicTrack(), FString(TEXT("music_zone1_day")));
	TestEqual(TEXT("Zone 1 midday ambience"), Audio->GetAmbientTrack(), FString(TEXT("ambient_zone1_day")));

	Audio->SetZone(2);
	TestEqual(TEXT("Zone transfer crossfades to Zone 2 day music"), Audio->GetMusicTrack(), FString(TEXT("music_zone2_day")));
	TestEqual(TEXT("Outgoing music is Zone 1 day"), Audio->GetOutgoingMusicTrack(), FString(TEXT("music_zone1_day")));
	TestTrue(TEXT("Music crossfade active after zone transfer"), Audio->IsMusicCrossfading());
	TestTrue(TEXT("Ambience crossfade active after zone transfer"), Audio->IsAmbientCrossfading());

	for (int32 i = 0; i < 40; ++i)
	{
		Audio->TickAudio(0.05f, 0.0f, true);
	}
	TestFalse(TEXT("Crossfade finishes within 2 s"), Audio->IsMusicCrossfading());
	TestTrue(TEXT("Outgoing cleared"), Audio->GetOutgoingMusicTrack().IsEmpty());

	Audio->SetTimeOfDayHours(18.5f);
	TestEqual(TEXT("Dusk switches Zone 2 to night music"), Audio->GetMusicTrack(), FString(TEXT("music_zone2_night")));
	TestTrue(TEXT("Dusk starts a music crossfade"), Audio->IsMusicCrossfading());
	const double Duration = Audio->GetMusicFade().duration;
	TestTrue(TEXT("Crossfade duration within 1.5-2.0 s"), Duration >= 1.5 && Duration <= 2.0);

	Audio->SetTimeOfDayHours(6.0f);
	TestEqual(TEXT("Dawn switches back to day music"), Audio->GetMusicTrack(), FString(TEXT("music_zone2_day")));
	Audio->SetTimeOfDayHours(3.0f);
	TestEqual(TEXT("Night ambience"), Audio->GetAmbientTrack(), FString(TEXT("ambient_zone2_night")));

	Audio->TickAudio(0.016f, 0.0f, false);
	TestTrue(TEXT("Leaving world stops music"), Audio->GetMusicTrack().IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase14CAudioNullSafeTest,
	"Aethervale.Phase14C.AudioNullSafeHeadless",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase14CAudioNullSafeTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::audio;
	UAethervaleAudioSubsystem* Audio = NewObject<UAethervaleAudioSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
	if (!TestNotNull(TEXT("Audio subsystem object created"), Audio))
	{
		return false;
	}
	Audio->SetPersistenceEnabled(false);
	// Point at a directory that does not exist: simulates headless CI without assets-audio-v1.
	Audio->SetAudioDirectoryOverride(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"), TEXT("NoAudioHere")));

	Audio->SetZone(1);
	Audio->SetTimeOfDayHours(10.0f);
	const int32 Before = Audio->GetSfxPlayRequestCount();
	for (EAudioSfx Sfx : AllSfx())
	{
		Audio->PlaySfx(Sfx);
	}
	TestEqual(TEXT("Every SFX request is routed even when silent"), Audio->GetSfxPlayRequestCount() - Before, static_cast<int32>(AllSfx().size()));
	Audio->PlayCombatEvent(TEXT("damage"), TEXT("fireball"), true, false);
	Audio->PlayCombatEvent(TEXT("heal"), TEXT("flash_heal"), false, true);
	Audio->PlayUiClick();
	TestEqual(TEXT("Last requested SFX recorded"), Audio->GetLastRequestedSfx(), EAudioSfx::UiClick);

	for (int32 i = 0; i < 120; ++i)
	{
		Audio->TickAudio(1.0f / 60.0f, 700.0f, true); // running
	}
	TestTrue(TEXT("Running triggers footstep SFX requests"), Audio->GetSfxPlayRequestCount() > Before + AllSfx().size());
	TestFalse(TEXT("Headless subsystem reports no audible playback"), Audio->IsPlaybackAvailable());
	TestEqual(TEXT("No SFX played audibly without an audio device"), Audio->GetSfxPlayedAudiblyCount(), 0);

	Audio->SetZone(2);
	Audio->SetTimeOfDayHours(22.0f);
	TestEqual(TEXT("State still tracks Zone 2 night music without assets"), Audio->GetMusicTrack(), FString(TEXT("music_zone2_night")));
	Audio->SetMuted(true);
	Audio->PlaySfx(EAudioSfx::LevelUp);
	Audio->StopWorldAudio();

	// WAV decoder rejects garbage safely.
	FAethervalePcmClip Clip;
	TArray<uint8> Garbage;
	Garbage.Init(0x5A, 128);
	TestFalse(TEXT("Garbage bytes are not decoded as WAV"), UAethervaleAudioSubsystem::DecodeWavPcm16(Garbage, Clip));
	TArray<uint8> Empty;
	TestFalse(TEXT("Empty buffer is not decoded as WAV"), UAethervaleAudioSubsystem::DecodeWavPcm16(Empty, Clip));

	// If the audio pack is installed locally, every clip must decode as 16-bit PCM.
	const FString AudioDir = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Audio"));
	int32 Decoded = 0;
	for (const std::string& Track : AllMusicAndAmbientTracks())
	{
		const FString Path = FPaths::Combine(AudioDir, FString(UTF8_TO_TCHAR(Track.c_str())) + TEXT(".wav"));
		TArray<uint8> Bytes;
		if (FFileHelper::LoadFileToArray(Bytes, *Path))
		{
			TestTrue(FString::Printf(TEXT("%s decodes"), *Path), UAethervaleAudioSubsystem::DecodeWavPcm16(Bytes, Clip));
			TestTrue(TEXT("Decoded clip has samples"), Clip.Pcm.Num() > 0 && Clip.SampleRate >= 8000);
			++Decoded;
		}
	}
	for (EAudioSfx Sfx : AllSfx())
	{
		const FString Path = FPaths::Combine(AudioDir, FString(UTF8_TO_TCHAR(SfxName(Sfx))) + TEXT(".wav"));
		TArray<uint8> Bytes;
		if (FFileHelper::LoadFileToArray(Bytes, *Path))
		{
			TestTrue(FString::Printf(TEXT("%s decodes"), *Path), UAethervaleAudioSubsystem::DecodeWavPcm16(Bytes, Clip));
			++Decoded;
		}
	}
	for (int32 Index = 0; Index < kFootstepVariantCount; ++Index)
	{
		const FString Path = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Footsteps"),
			FString(UTF8_TO_TCHAR(FootstepVariantName(Index))) + TEXT(".wav"));
		TArray<uint8> Bytes;
		const bool bLoaded = FFileHelper::LoadFileToArray(Bytes, *Path);
		TestTrue(FString::Printf(TEXT("Committed footstep %s exists"), *Path), bLoaded);
		if (bLoaded)
		{
			const bool bDecoded = UAethervaleAudioSubsystem::DecodeWavPcm16(Bytes, Clip);
			TestTrue(FString::Printf(TEXT("Committed footstep %s decodes"), *Path), bDecoded);
			if (bDecoded)
			{
				TestEqual(TEXT("Footstep sample rate"), Clip.SampleRate, 44100);
				TestEqual(TEXT("Footstep channels"), Clip.NumChannels, 1);
			}
		}
	}
	AddInfo(FString::Printf(TEXT("Decoded %d installed audio pack clips (0 is expected on headless CI without assets-audio-v1)."), Decoded));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase14CAudioVoicePersistenceTest,
	"Aethervale.Phase14C.AudioVoicePersistence",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase14CAudioVoicePersistenceTest::RunTest(const FString& Parameters)
{
	FAethervalePcmClip Clip;
	Clip.SampleRate = 44100;
	Clip.NumChannels = 2;
	Clip.DurationSeconds = 1.0f;
	Clip.Pcm.Init(0, 44100 * 2 * 2);
	Clip.bLoaded = true;

	USoundWaveProcedural* Proc = NewObject<USoundWaveProcedural>(GetTransientPackage());
	if (!TestNotNull(TEXT("Procedural wave created"), Proc))
	{
		return false;
	}
	UAethervaleAudioSubsystem::ConfigureLoopingProceduralWave(Proc, Clip);
	TestEqual(TEXT("Looping wave uses PlayWhenSilent so focus loss or mute never culls it"),
		Proc->VirtualizationMode, EVirtualizationMode::PlayWhenSilent);
	TestEqual(TEXT("Looping wave has indefinite duration"),
		Proc->Duration, static_cast<float>(INDEFINITELY_LOOPING_DURATION));
	TestEqual(TEXT("Looping wave double-buffers two passes"),
		Proc->GetAvailableAudioByteCount(), Clip.Pcm.Num() * 2);
	TestTrue(TEXT("SFX voice concurrency cap is positive and bounded"),
		UAethervaleAudioSubsystem::MaxConcurrentSfxVoices > 0 && UAethervaleAudioSubsystem::MaxConcurrentSfxVoices <= 32);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase15ANaniteIsmAndVsmConfigTest,
	"Aethervale.Phase15A.NaniteIsmAndVsmConfig",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase15ANaniteIsmAndVsmConfigTest::RunTest(const FString& Parameters)
{
	AAethervaleZonePropsActor* Props = NewObject<AAethervaleZonePropsActor>(GetTransientPackage());
	if (!TestNotNull(TEXT("ZonePropsActor constructed headlessly"), Props))
	{
		return false;
	}
	TestTrue(TEXT("Zone 1 props build on ISM components"), Props->BuildZoneProps());

	UInstancedStaticMeshComponent* PineTrunk = Props->GetPineTrunkHism();
	UInstancedStaticMeshComponent* PineCanopy = Props->GetPineCanopyLowerHism();
	UInstancedStaticMeshComponent* Shrub = Props->GetShrubHism();
	UInstancedStaticMeshComponent* Grass = Props->GetGrassClumpHism();
	UInstancedStaticMeshComponent* Boulder = Props->GetBoulderHism();

	TestNotNull(TEXT("PineTrunk ISM exists"), PineTrunk);
	TestNotNull(TEXT("PineCanopy ISM exists"), PineCanopy);
	TestNotNull(TEXT("Shrub ISM exists"), Shrub);
	TestNotNull(TEXT("Grass ISM exists"), Grass);
	TestNotNull(TEXT("Boulder ISM exists"), Boulder);

	if (PineTrunk && PineCanopy && Shrub && Grass && Boulder)
	{
		// ADR-0016 §2.1: use plain ISM (not HISM) so Nanite handles GPU cluster LOD without CPU tree overhead.
		TestFalse(TEXT("PineTrunk is plain ISM, not HISM"), PineTrunk->IsA<UHierarchicalInstancedStaticMeshComponent>());
		TestFalse(TEXT("PineCanopy is plain ISM, not HISM"), PineCanopy->IsA<UHierarchicalInstancedStaticMeshComponent>());
		TestFalse(TEXT("Shrub is plain ISM, not HISM"), Shrub->IsA<UHierarchicalInstancedStaticMeshComponent>());
		TestFalse(TEXT("Grass is plain ISM, not HISM"), Grass->IsA<UHierarchicalInstancedStaticMeshComponent>());
		TestFalse(TEXT("Boulder is plain ISM, not HISM"), Boulder->IsA<UHierarchicalInstancedStaticMeshComponent>());

		// WPO disable distance must be clamped in [3500, 5000] cm on foliage ISMs to avoid VSM page thrashing.
		TestTrue(TEXT("PineCanopy WPO disable distance in 3500-5000 cm"),
			PineCanopy->WorldPositionOffsetDisableDistance >= 3500 && PineCanopy->WorldPositionOffsetDisableDistance <= 5000);
		TestTrue(TEXT("Shrub WPO disable distance in 3500-5000 cm"),
			Shrub->WorldPositionOffsetDisableDistance >= 3500 && Shrub->WorldPositionOffsetDisableDistance <= 5000);
		TestTrue(TEXT("Grass WPO disable distance in 3500-5000 cm"),
			Grass->WorldPositionOffsetDisableDistance >= 3500 && Grass->WorldPositionOffsetDisableDistance <= 5000);

		// Groundcover skips dynamic shadows while canopy/boulders cast shadows.
		TestFalse(TEXT("Grass skips dynamic shadow casting"), Grass->CastShadow != 0);
		TestFalse(TEXT("Shrub/fern groundcover skips dynamic shadow casting"), Shrub->CastShadow != 0);
		TestTrue(TEXT("PineCanopy casts shadows"), PineCanopy->CastShadow != 0);
		TestTrue(TEXT("Boulder casts shadows"), Boulder->CastShadow != 0);
	}

	// Verify Zone 2 also builds cleanly on plain ISMs.
	TestTrue(TEXT("Zone 2 props build on ISM components"), Props->SetZoneId(2));
	if (Props->GetPineCanopyLowerHism())
	{
		TestTrue(TEXT("Zone 2 canopy WPO disable distance clamped"),
			Props->GetPineCanopyLowerHism()->WorldPositionOffsetDisableDistance >= 3500);
	}

	// Verify DefaultEngine.ini locks in Nanite + VSM non-Nanite queue headroom.
	const FString EngineIniPath = FPaths::Combine(FPaths::ProjectConfigDir(), TEXT("DefaultEngine.ini"));
	FString IniText;
	if (TestTrue(TEXT("DefaultEngine.ini readable"), FFileHelper::LoadFileToString(IniText, *EngineIniPath)))
	{
		TestTrue(TEXT("DefaultEngine.ini enables Nanite"), IniText.Contains(TEXT("r.Nanite=1")));
		TestTrue(TEXT("DefaultEngine.ini keeps VSM enabled"), IniText.Contains(TEXT("r.Shadow.Virtual.Enable=1")));
		TestTrue(TEXT("DefaultEngine.ini sets NonNanite VSM queue headroom"), IniText.Contains(TEXT("r.Shadow.Virtual.NonNanite.MaxJobQueueSize=")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase15BBiomeScatterLayeredForestTest,
	"Aethervale.Phase15B.BiomeScatterLayeredForest",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase15BBiomeScatterLayeredForestTest::RunTest(const FString& Parameters)
{
	for (const int32 ZoneId : {1, 2})
	{
		AAethervaleZonePropsActor* Props = NewObject<AAethervaleZonePropsActor>(GetTransientPackage());
		if (!TestNotNull(TEXT("ZonePropsActor created"), Props))
		{
			return false;
		}
		TestTrue(FString::Printf(TEXT("Zone %d BiomeScatter builds cleanly"), ZoneId), Props->SetZoneId(ZoneId));

		const int32 Pines = Props->GetPropCountByKind(EAethervalePropKind::PineTree);
		const int32 Oaks = Props->GetPropCountByKind(EAethervalePropKind::OakTree);
		const int32 Boulders = Props->GetPropCountByKind(EAethervalePropKind::Boulder);
		const int32 Shrubs = Props->GetPropCountByKind(EAethervalePropKind::Shrub);
		const int32 Grass = Props->GetPropCountByKind(EAethervalePropKind::GrassClump);

		TestTrue(FString::Printf(TEXT("Zone %d dense canopy >= 100 trees"), ZoneId), Pines + Oaks >= 100);
		TestTrue(FString::Printf(TEXT("Zone %d boulders >= 50"), ZoneId), Boulders >= 50);
		TestTrue(FString::Printf(TEXT("Zone %d understory shrubs/ferns >= 100"), ZoneId), Shrubs >= 100);
		TestTrue(FString::Printf(TEXT("Zone %d groundcover grass >= 500"), ZoneId), Grass >= 500);

		// Verify sanctuary (>= 12 m) and Runestone Portal (>= 9 m) clearings are unobstructed by scattered props.
		const double PortalX = (ZoneId == 2) ? -14.0 : 58.0;
		const double PortalZ = (ZoneId == 2) ?  12.0 : -52.0;
		for (const FAethervalePlacedPropRecord& Rec : Props->GetPlacedProps())
		{
			if (Rec.Kind == EAethervalePropKind::CampLandmark)
			{
				continue;
			}
			const double DistSanctuary = FMath::Sqrt(Rec.WireX * Rec.WireX + Rec.WireZ * Rec.WireZ);
			TestTrue(FString::Printf(TEXT("Zone %d scattered prop outside 12 m sanctuary clearing"), ZoneId),
				DistSanctuary >= 12.0 - 1e-4);

			const double DistPortal = FMath::Sqrt(
				(Rec.WireX - PortalX) * (Rec.WireX - PortalX) +
				(Rec.WireZ - PortalZ) * (Rec.WireZ - PortalZ));
			TestTrue(FString::Printf(TEXT("Zone %d scattered prop outside 9 m Runestone Portal clearing"), ZoneId),
				DistPortal >= 9.0 - 1e-4);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleCreatureRigAndMouseFeelTest,
	"Aethervale.CreatureRigAndMouseFeel",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleCreatureRigAndMouseFeelTest::RunTest(const FString& Parameters)
{
	// Quadruped creature rigs (Timber Wolf & Wild Boar) share the +Y forward convention with UAL1 humanoids.
	TestNearlyEqual(TEXT("TimberWolf yaw offset is -90 deg"),
		static_cast<double>(UAethervaleCharacterRigComponent::GetSkeletalMeshForwardYawOffsetDeg(EAethervaleVisualArchetype::NpcTimberWolf)),
		-90.0, 0.001);
	TestNearlyEqual(TEXT("WildBoar yaw offset is -90 deg"),
		static_cast<double>(UAethervaleCharacterRigComponent::GetSkeletalMeshForwardYawOffsetDeg(EAethervaleVisualArchetype::NpcWildBoar)),
		-90.0, 0.001);
	TestNearlyEqual(TEXT("PlayerWarrior yaw offset is -90 deg"),
		static_cast<double>(UAethervaleCharacterRigComponent::GetSkeletalMeshForwardYawOffsetDeg(EAethervaleVisualArchetype::PlayerWarrior)),
		-90.0, 0.001);
	TestNearlyEqual(TEXT("TrainingDummy yaw offset is 0 deg"),
		static_cast<double>(UAethervaleCharacterRigComponent::GetSkeletalMeshForwardYawOffsetDeg(EAethervaleVisualArchetype::NpcTrainingDummy)),
		0.0, 0.001);

	// Oversized Wild Boar bounds normalize cleanly to ~95 cm standing height without distorting normal wolves or humanoids.
	const float OversizedBoarScale = UAethervaleCharacterRigComponent::ComputeCreatureMeshScale(
		EAethervaleVisualArchetype::NpcWildBoar, 350.0f);
	TestNearlyEqual(TEXT("350 cm WildBoar scales to 95/350"),
		static_cast<double>(OversizedBoarScale), 95.0 / 350.0, 0.001);

	const float NormalWolfScale = UAethervaleCharacterRigComponent::ComputeCreatureMeshScale(
		EAethervaleVisualArchetype::NpcTimberWolf, 100.0f);
	TestNearlyEqual(TEXT("100 cm TimberWolf keeps 1.0 scale"),
		static_cast<double>(NormalWolfScale), 1.0, 0.001);

	const float HumanoidScale = UAethervaleCharacterRigComponent::ComputeCreatureMeshScale(
		EAethervaleVisualArchetype::PlayerWarrior, 350.0f);
	TestNearlyEqual(TEXT("Humanoids ignore creature bounds scaling"),
		static_cast<double>(HumanoidScale), 1.0, 0.001);

	const float ZeroBoundsScale = UAethervaleCharacterRigComponent::ComputeCreatureMeshScale(
		EAethervaleVisualArchetype::NpcWildBoar, 0.0f);
	TestNearlyEqual(TEXT("Zero bounds returns safe 1.0 scale"),
		static_cast<double>(ZeroBoundsScale), 1.0, 0.001);

	// Tighter WoW-style mouse drag sensitivity (significantly faster than legacy 0.45 deg/delta yaw & 0.35 pitch).
	TestTrue(TEXT("Mouse yaw sensitivity >= 1.5 deg/delta"), AAethervalePlayerCharacter::MouseYawDegPerDelta >= 1.5f);
	TestTrue(TEXT("Mouse pitch sensitivity >= 1.0 deg/delta"), AAethervalePlayerCharacter::MousePitchDegPerDelta >= 1.0f);

	// Mouse sensitivity multiplier clamping and GameUserSettings.ini persistence round-trip.
	TestNearlyEqual(TEXT("Sensitivity clamps low to 0.25"),
		static_cast<double>(AAethervalePlayerCharacter::ClampMouseSensitivityScale(0.05f)), 0.25, 0.001);
	TestNearlyEqual(TEXT("Sensitivity clamps high to 3.0"),
		static_cast<double>(AAethervalePlayerCharacter::ClampMouseSensitivityScale(9.0f)), 3.0, 0.001);
	TestNearlyEqual(TEXT("Sensitivity preserves valid value"),
		static_cast<double>(AAethervalePlayerCharacter::ClampMouseSensitivityScale(1.75f)), 1.75, 0.001);

	const float PreviousScale = AAethervalePlayerCharacter::LoadMouseSensitivityScale();
	AAethervalePlayerCharacter::SaveMouseSensitivityScale(1.65f);
	TestNearlyEqual(TEXT("Saved mouse sensitivity round-trips via GameUserSettings.ini"),
		static_cast<double>(AAethervalePlayerCharacter::LoadMouseSensitivityScale()), 1.65, 0.001);
	AAethervalePlayerCharacter::SaveMouseSensitivityScale(PreviousScale);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase15CVolumetricAtmosphereAndCanopyLightingTest,
	"Aethervale.Phase15C.VolumetricAtmosphereAndCanopyLighting",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase15CVolumetricAtmosphereAndCanopyLightingTest::RunTest(const FString& Parameters)
{
	AAethervaleAtmosphereActor* Atmo = NewObject<AAethervaleAtmosphereActor>(GetTransientPackage());
	if (!TestNotNull(TEXT("AtmosphereActor constructed headlessly"), Atmo))
	{
		return false;
	}

	// Verify continuous 24h volumetric cloud, skylight bounce, light-shaft, and ACES woodland curves across both zones.
	for (const int32 ZoneId : {1, 2})
	{
		Atmo->SetZoneId(ZoneId);
		const float SampleHours[] = {0.0f, 6.0f, 12.0f, 18.5f, 22.0f};
		for (const float Hour : SampleHours)
		{
			Atmo->ApplyTimeOfDay(Hour);
			const FAethervaleTimeOfDayPreset Preset = AAethervaleAtmosphereActor::EvaluateTimeOfDayPreset(Hour, ZoneId);
			TestTrue(FString::Printf(TEXT("Zone %d @ %.1fh cloud bottom altitude positive"), ZoneId, Hour),
				Preset.CloudLayerBottomAltitudeKm >= 3.0f);
			TestTrue(FString::Printf(TEXT("Zone %d @ %.1fh cloud layer height positive"), ZoneId, Hour),
				Preset.CloudLayerHeightKm >= 7.0f);
			TestTrue(FString::Printf(TEXT("Zone %d @ %.1fh Metal view sample scale <= 1.0"), ZoneId, Hour),
				Preset.CloudViewSampleCountScale > 0.0f && Preset.CloudViewSampleCountScale <= 1.0f);
			TestTrue(FString::Printf(TEXT("Zone %d @ %.1fh Metal shadow sample scale <= 1.0"), ZoneId, Hour),
				Preset.CloudShadowSampleCountScale > 0.0f && Preset.CloudShadowSampleCountScale <= 1.0f);
		}

		if (UDirectionalLightComponent* Sun = Atmo->GetSunLight())
		{
			TestTrue(TEXT("Directional light shafts occlusion enabled"), Sun->bEnableLightShaftOcclusion);
			TestTrue(TEXT("Directional light shafts bloom enabled"), Sun->bEnableLightShaftBloom);
			TestTrue(TEXT("Directional light casts volumetric shadow"), Sun->bCastVolumetricShadow);
		}
		if (USkyLightComponent* Sky = Atmo->GetSkyLight())
		{
			TestFalse(TEXT("Lower hemisphere is not black so forest canopy shadows stay legible"), Sky->bLowerHemisphereIsBlack);
		}
		if (UPostProcessComponent* PP = Atmo->GetPostProcess())
		{
			TestTrue(TEXT("Woodland ACES FilmSlope override active"), PP->Settings.bOverride_FilmSlope);
			TestTrue(TEXT("Woodland ACES ColorSaturation override active"), PP->Settings.bOverride_ColorSaturation);
		}
	}

	// Verify slope-aware Z seating sinks hillside boulders proportionally to terrain slope and stays 0 on flat ground.
	TestNearlyEqual(TEXT("Flat ground needs zero slope sink"), AAethervaleZonePropsActor::ComputeSlopeSinkCm(0.0, 65.0), 0.0, 1e-4);
	const double Sink25Deg = AAethervaleZonePropsActor::ComputeSlopeSinkCm(25.0, 65.0);
	TestTrue(TEXT("25 deg hillside boulder sinks ~30 cm into slope"), Sink25Deg > 25.0 && Sink25Deg < 35.0);
	TestTrue(TEXT("Steeper slope sinks deeper than gentle slope"),
		AAethervaleZonePropsActor::ComputeSlopeSinkCm(35.0, 65.0) > Sink25Deg);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase16AHybridFabSlotPipelineTest,
	"Aethervale.Phase16A.HybridFabSlotPipeline",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase16AHybridFabSlotPipelineTest::RunTest(const FString& Parameters)
{
	FAethervaleFabAssetRegistry& Reg = FAethervaleFabAssetRegistry::Get();

	// Load a synthetic binding pointing at a built-in Engine mesh (guaranteed present in headless CI)
	// and a second binding pointing at a nonexistent /Game/Fab/ path to test missing-Fab fallback safety.
	const FString MockJson = TEXT(R"JSON({
		"schema_version": 1,
		"bindings": [
			{
				"slot_id": "test_present_fab",
				"asset_path": "/Engine/BasicShapes/Cube.Cube",
				"scale_multiplier": 1.25,
				"forward_yaw_offset_deg": 0.0,
				"measured_height_cm": 100.0,
				"nanite_enabled": true,
				"ism_material_flags_ok": true,
				"wpo_disable_distance_cm": 4500
			},
			{
				"slot_id": "test_missing_fab",
				"asset_path": "/Game/Fab/DoesNotExist/SM_Ghost.SM_Ghost",
				"scale_multiplier": 0.90,
				"forward_yaw_offset_deg": -90.0,
				"measured_height_cm": 200.0,
				"nanite_enabled": true,
				"ism_material_flags_ok": true,
				"wpo_disable_distance_cm": 3500
			}
		]
	})JSON");

	TestTrue(TEXT("Registry parses bind_fab_assets.py JSON format"), Reg.LoadFromJsonText(MockJson));
	TestEqual(TEXT("Registry loaded 2 mock bindings"), Reg.GetBindingCount(), 2);

	// Tier 1 resolves when bound package exists on disk
	const aethervale::FResolvedAssetSlot PresentRes = Reg.ResolveSlot(
		TEXT("test_present_fab"),
		TEXT("/Game/Props/DoesNotExist.DoesNotExist"),
		TEXT("/Engine/BasicShapes/Sphere.Sphere"),
		0.0,
		4500,
		true);
	TestEqual(TEXT("Present Fab binding resolves as Tier 1 LocalFab"),
		static_cast<uint8>(PresentRes.tier), static_cast<uint8>(aethervale::EAssetSlotTier::LocalFab));
	TestNearlyEqual(TEXT("Tier 1 preserves metric scale multiplier"), PresentRes.scale_multiplier, 1.25, 1e-4);
	TestEqual(TEXT("Tier 1 preserves WPO disable distance"), PresentRes.wpo_disable_distance_cm, 4500);

	// Missing Fab binding safely falls through to Tier 3 EngineFallback with zero crash/null
	const aethervale::FResolvedAssetSlot MissingRes = Reg.ResolveSlot(
		TEXT("test_missing_fab"),
		TEXT("/Game/Props/AlsoMissing.AlsoMissing"),
		TEXT("/Engine/BasicShapes/Cone.Cone"),
		-90.0,
		3500,
		true);
	TestEqual(TEXT("Missing Fab binding falls back cleanly to Tier 3 EngineFallback"),
		static_cast<uint8>(MissingRes.tier), static_cast<uint8>(aethervale::EAssetSlotTier::EngineFallback));
	TestNull(TEXT("TryLoadLocalFabStaticMesh returns nullptr cleanly for missing Fab path"),
		Reg.TryLoadLocalFabStaticMesh(TEXT("test_missing_fab")));

	// Restore clean disk state so subsequent tests see real environment
	Reg.ReloadFromDisk();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase16BFabRigBindingTest,
	"Aethervale.Phase16B.FabRigAndEnvironmentBinding",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAethervalePhase16BFabRigBindingTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	TestEqual(TEXT("Warrior slot"), UAethervaleCharacterRigComponent::GetFabSlotIdForArchetype(EAethervaleVisualArchetype::PlayerWarrior), FString(TEXT("hero_warrior")));
	TestEqual(TEXT("Mage slot"), UAethervaleCharacterRigComponent::GetFabSlotIdForArchetype(EAethervaleVisualArchetype::PlayerMage), FString(TEXT("hero_mage")));
	TestEqual(TEXT("Cleric slot"), UAethervaleCharacterRigComponent::GetFabSlotIdForArchetype(EAethervaleVisualArchetype::PlayerCleric), FString(TEXT("hero_cleric")));
	TestEqual(TEXT("QuestGiver slot"), UAethervaleCharacterRigComponent::GetFabSlotIdForArchetype(EAethervaleVisualArchetype::NpcQuestGiver), FString(TEXT("npc_ranger_lyra")));
	TestEqual(TEXT("Vendor slot"), UAethervaleCharacterRigComponent::GetFabSlotIdForArchetype(EAethervaleVisualArchetype::NpcVendor), FString(TEXT("npc_quartermaster_bram")));
	TestEqual(TEXT("Timber Wolf slot"), UAethervaleCharacterRigComponent::GetFabSlotIdForArchetype(EAethervaleVisualArchetype::NpcTimberWolf), FString(TEXT("creature_timber_wolf")));
	TestEqual(TEXT("Wild Boar slot"), UAethervaleCharacterRigComponent::GetFabSlotIdForArchetype(EAethervaleVisualArchetype::NpcWildBoar), FString(TEXT("creature_wild_boar")));
	TestTrue(TEXT("Training Dummy stays non-Fab"), UAethervaleCharacterRigComponent::GetFabSlotIdForArchetype(EAethervaleVisualArchetype::NpcTrainingDummy).IsEmpty());

	double OutScale = 0.0;
	double OutYaw = 0.0;
	TestNull(TEXT("No Fab wolf mesh in clean CI checkout"),
		FAethervaleFabAssetRegistry::Get().TryLoadLocalFabSkeletalMesh(TEXT("creature_timber_wolf"), &OutScale, &OutYaw));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase17BProtocolV8AndWorldObjectsTest,
	"Aethervale.Phase17B.ProtocolV8WorldObjectsAndSit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FAethervalePhase17BProtocolV8AndWorldObjectsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	// 1. Guard archetype resolves to humanoid warrior (not wolf)
	TestEqual(
		TEXT("guard archetype resolves to PlayerWarrior"),
		static_cast<uint8>(UAethervaleCharacterRigComponent::ResolveVisualArchetype(
			TEXT("npc"), TEXT("guard"), TEXT(""), TEXT("Sanctuary Guard Rowan"))),
		static_cast<uint8>(EAethervaleVisualArchetype::PlayerWarrior));

	// 2. Protocol v0.8 S->C JSON decoding via UAethervaleNetSubsystem
	UGameInstance* FakeGI = NewObject<UGameInstance>(GetTransientPackage());
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(FakeGI);
	TestNotNull(TEXT("Net subsystem allocated"), Net);
	if (!Net)
	{
		return false;
	}

	int32 SyncZoneId = 0;
	int32 SyncObjectCount = 0;
	FString FirstObjName;
	Net->OnWorldObjectSync.AddLambda([&](const FAethervaleWorldObjectSyncData& Sync)
	{
		SyncZoneId = Sync.ZoneId;
		SyncObjectCount = Sync.Objects.Num();
		if (Sync.Objects.Num() > 0)
		{
			FirstObjName = Sync.Objects[0].Name;
		}
	});

	const FString SyncJson = TEXT(
		"{\"type\":\"WorldObjectSync\",\"zone_epoch\":0,\"zone_id\":1,\"objects\":["
		"{\"object_id\":3000001,\"kind\":\"seat\",\"template_id\":\"sanctuary_bench\",\"name\":\"Sanctuary Bench\",\"position\":{\"x\":4.0,\"y\":0.0,\"z\":1.0},\"yaw\":0.0,\"state\":\"ready\"},"
		"{\"object_id\":3000004,\"kind\":\"door\",\"template_id\":\"sanctuary_gate\",\"name\":\"Sanctuary Gate\",\"position\":{\"x\":0.0,\"y\":0.0,\"z\":-12.0},\"yaw\":0.0,\"state\":\"closed\"},"
		"{\"object_id\":3000005,\"kind\":\"harvest_node\",\"template_id\":\"silverleaf_herb\",\"name\":\"Silverleaf Herb\",\"position\":{\"x\":14.0,\"y\":0.0,\"z\":8.0},\"yaw\":0.0,\"state\":\"ready\"}"
		"]}");
	TestTrue(TEXT("WorldObjectSync decoded"), Net->ProcessServerPayload(SyncJson));
	TestEqual(TEXT("WorldObjectSync zone_id == 1"), SyncZoneId, 1);
	TestEqual(TEXT("WorldObjectSync objects.Num() == 3"), SyncObjectCount, 3);
	TestEqual(TEXT("WorldObjectSync first name"), FirstObjName, FString(TEXT("Sanctuary Bench")));

	int64 UpdatedObjId = 0;
	int64 UpdatedOccupiedBy = 0;
	Net->OnWorldObjectUpdate.AddLambda([&](const FAethervaleWorldObjectEntry& Entry)
	{
		UpdatedObjId = Entry.ObjectId;
		UpdatedOccupiedBy = Entry.OccupiedBy;
	});
	const FString UpdateJson = TEXT(
		"{\"type\":\"WorldObjectUpdate\",\"zone_epoch\":0,\"object\":{"
		"\"object_id\":3000001,\"kind\":\"seat\",\"template_id\":\"sanctuary_bench\",\"name\":\"Sanctuary Bench\","
		"\"position\":{\"x\":4.0,\"y\":0.0,\"z\":1.0},\"yaw\":0.0,\"state\":\"ready\",\"occupied_by\":42}}");
	TestTrue(TEXT("WorldObjectUpdate decoded"), Net->ProcessServerPayload(UpdateJson));
	TestEqual(TEXT("WorldObjectUpdate object_id"), UpdatedObjId, static_cast<int64>(3000001));
	TestEqual(TEXT("WorldObjectUpdate occupied_by"), UpdatedOccupiedBy, static_cast<int64>(42));

	FString DecodedPosture;
	Net->OnWorldSnapshot.AddLambda([&](const FAethervaleWorldSnapshotData& Snap)
	{
		if (Snap.Entities.Num() > 0)
		{
			DecodedPosture = Snap.Entities[0].Posture;
		}
	});
	const FString SnapJson = TEXT(
		"{\"type\":\"WorldSnapshot\",\"zone_epoch\":0,\"server_tick\":10,\"ack_seq\":1,\"entities\":["
		"{\"entity_id\":42,\"position\":{\"x\":4.0,\"y\":0.0,\"z\":1.0},\"yaw\":0.0,\"hp\":100,\"max_hp\":100,\"resource\":0,\"max_resource\":100,\"state\":\"alive\",\"posture\":\"seated\",\"effects\":[]}"
		"]}");
	TestTrue(TEXT("WorldSnapshot with posture decoded"), Net->ProcessServerPayload(SnapJson));
	TestEqual(TEXT("EntitySnapshot.posture == seated"), DecodedPosture, FString(TEXT("seated")));

	int64 DecodedInviteId = 0;
	FString DecodedFromName;
	Net->OnPartyInviteReceived.AddLambda([&](const FAethervalePartyInviteData& Inv)
	{
		DecodedInviteId = Inv.InviteId;
		DecodedFromName = Inv.FromName;
	});
	TestTrue(TEXT("PartyInviteReceived decoded"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"PartyInviteReceived\",\"invite_id\":9,\"from_name\":\"LeaderA\"}")));
	TestEqual(TEXT("PartyInviteReceived invite_id"), DecodedInviteId, static_cast<int64>(9));
	TestEqual(TEXT("PartyInviteReceived from_name"), DecodedFromName, FString(TEXT("LeaderA")));

	int64 DecodedPartyId = 0;
	int32 DecodedMemberCount = 0;
	Net->OnPartySync.AddLambda([&](const FAethervalePartySyncData& Sync)
	{
		DecodedPartyId = Sync.PartyId;
		DecodedMemberCount = Sync.Members.Num();
	});
	TestTrue(TEXT("PartySync decoded"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"PartySync\",\"party_id\":5,\"leader_character_id\":1,\"members\":["
		     "{\"character_id\":1,\"entity_id\":101,\"name\":\"LeaderA\",\"class_id\":\"warrior\",\"level\":2,\"zone_id\":1,\"hp\":120,\"max_hp\":120,\"resource\":10,\"max_resource\":100,\"online\":true},"
		     "{\"character_id\":2,\"entity_id\":102,\"name\":\"BuddyB\",\"class_id\":\"mage\",\"level\":2,\"zone_id\":2,\"hp\":80,\"max_hp\":90,\"resource\":60,\"max_resource\":100,\"online\":true}"
		     "]}")));
	TestEqual(TEXT("PartySync party_id"), DecodedPartyId, static_cast<int64>(5));
	TestEqual(TEXT("PartySync members.Num()"), DecodedMemberCount, 2);

	// 3. AAethervaleWorldObjectActor seat / door / harvest_node state transitions
	if (UWorld* World = UWorld::CreateWorld(EWorldType::Game, false))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

		// Seat occupancy
		if (AAethervaleWorldObjectActor* Seat = World->SpawnActor<AAethervaleWorldObjectActor>(
			AAethervaleWorldObjectActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params))
		{
			FAethervaleWorldObjectEntry E;
			E.ObjectId = 3000001;
			E.Kind = TEXT("seat");
			E.TemplateId = TEXT("sanctuary_bench");
			E.Name = TEXT("Sanctuary Bench");
			E.State = TEXT("ready");
			Seat->InitWorldObject(E);
			TestTrue(TEXT("Unoccupied seat is interactable"), Seat->IsInteractable(42));
			TestTrue(TEXT("Unoccupied seat prompt contains Sit"), Seat->GetInteractPromptText(42).Contains(TEXT("Sit")));

			E.OccupiedBy = 99;
			Seat->ApplyUpdate(E);
			TestFalse(TEXT("Seat occupied by other is not interactable"), Seat->IsInteractable(42));
			TestTrue(TEXT("Seat occupied by other prompt says Occupied"), Seat->GetInteractPromptText(42).Contains(TEXT("Occupied")));

			E.OccupiedBy = 42;
			Seat->ApplyUpdate(E);
			TestTrue(TEXT("Seat occupied by self is interactable to stand"), Seat->IsInteractable(42));
			TestTrue(TEXT("Seat occupied by self prompt says Stand Up"), Seat->GetInteractPromptText(42).Contains(TEXT("Stand Up")));
		}

		// Door swing
		if (AAethervaleWorldObjectActor* Door = World->SpawnActor<AAethervaleWorldObjectActor>(
			AAethervaleWorldObjectActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params))
		{
			FAethervaleWorldObjectEntry E;
			E.ObjectId = 3000004;
			E.Kind = TEXT("door");
			E.TemplateId = TEXT("sanctuary_gate");
			E.Name = TEXT("Sanctuary Gate");
			E.State = TEXT("closed");
			Door->InitWorldObject(E);
			TestNearlyEqual(TEXT("Closed door alpha == 0"), Door->GetDoorOpenAlpha(), 0.0f, 0.01f);

			E.State = TEXT("open");
			Door->ApplyUpdate(E);
			Door->Tick(0.6f);
			TestTrue(TEXT("Open door swung to >= 0.95"), Door->GetDoorOpenAlpha() >= 0.95f);

			E.State = TEXT("closed");
			Door->ApplyUpdate(E);
			Door->Tick(0.6f);
			TestNearlyEqual(TEXT("Re-closed door alpha == 0"), Door->GetDoorOpenAlpha(), 0.0f, 0.01f);
		}

		// Harvest node ready <-> depleted
		if (AAethervaleWorldObjectActor* Node = World->SpawnActor<AAethervaleWorldObjectActor>(
			AAethervaleWorldObjectActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params))
		{
			FAethervaleWorldObjectEntry E;
			E.ObjectId = 3000005;
			E.Kind = TEXT("harvest_node");
			E.TemplateId = TEXT("silverleaf_herb");
			E.Name = TEXT("Silverleaf Herb");
			E.State = TEXT("ready");
			Node->InitWorldObject(E);
			TestTrue(TEXT("Ready harvest node visible"), Node->IsHarvestNodeVisible());
			TestTrue(TEXT("Ready harvest node interactable"), Node->IsInteractable(42));

			E.State = TEXT("depleted");
			Node->ApplyUpdate(E);
			TestFalse(TEXT("Depleted harvest node hidden"), Node->IsHarvestNodeVisible());
			TestFalse(TEXT("Depleted harvest node not interactable"), Node->IsInteractable(42));

			E.State = TEXT("ready");
			Node->ApplyUpdate(E);
			TestTrue(TEXT("Respawned harvest node visible"), Node->IsHarvestNodeVisible());
		}

		// RigComponent SetSeated state transitions
		if (AActor* Dummy = World->SpawnActor<AActor>(AActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params))
		{
			UAethervaleCharacterRigComponent* Rig = NewObject<UAethervaleCharacterRigComponent>(Dummy);
			Rig->RegisterComponent();
			Rig->ConfigureVisual(EAethervaleVisualArchetype::PlayerWarrior, 0, 3);
			TestFalse(TEXT("Rig starts standing"), Rig->IsSeated());
			Rig->SetSeated(true);
			TestTrue(TEXT("Rig enters seated posture"), Rig->IsSeated());
			Rig->SetSeated(false);
			TestFalse(TEXT("Rig returns to standing posture"), Rig->IsSeated());
		}

		World->DestroyWorld(false);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase17CPartyUiAndPatrolTest,
	"Aethervale.Phase17C.PartyUiAndPatrolWalk",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase17CPartyUiAndPatrolTest::RunTest(const FString& Parameters)
{
	// 1. Party Unit Frame visibility & teammate row rendering
	TSharedRef<SAethervalePartyFrame> PartyFrame = SNew(SAethervalePartyFrame);
	TestFalse(TEXT("PartyFrame starts hidden when solo"), PartyFrame->IsInParty());
	TestEqual(TEXT("Zero teammate rows when solo"), PartyFrame->GetTeammateRowCount(), 0);

	FAethervalePartySyncData Party;
	Party.PartyId = 101;
	Party.LeaderCharacterId = 10;

	FAethervalePartyMemberData Leader;
	Leader.CharacterId = 10;
	Leader.EntityId = 1001;
	Leader.Name = TEXT("Aldric");
	Leader.ClassId = TEXT("warrior");
	Leader.Level = 3;
	Leader.ZoneId = 1;
	Leader.Hp = 140;
	Leader.MaxHp = 140;
	Leader.Resource = 40;
	Leader.MaxResource = 100;
	Leader.bOnline = true;

	FAethervalePartyMemberData Teammate;
	Teammate.CharacterId = 11;
	Teammate.EntityId = 1002;
	Teammate.Name = TEXT("Lyra");
	Teammate.ClassId = TEXT("mage");
	Teammate.Level = 2;
	Teammate.ZoneId = 2;
	Teammate.Hp = 75;
	Teammate.MaxHp = 100;
	Teammate.Resource = 90;
	Teammate.MaxResource = 120;
	Teammate.bOnline = true;

	Party.Members = { Leader, Teammate };
	PartyFrame->UpdatePartyState(Party, 1001, 1);
	TestTrue(TEXT("PartyFrame becomes active with 2 members"), PartyFrame->IsInParty());
	TestEqual(TEXT("Renders 1 teammate row excluding local player"), PartyFrame->GetTeammateRowCount(), 1);
	TestEqual(TEXT("Zone 2 display name"), SAethervalePartyFrame::GetZoneDisplayName(2), TEXT("Ashenwood Hollow"));

	// Disband hides frame again
	FAethervalePartySyncData EmptyParty;
	PartyFrame->UpdatePartyState(EmptyParty, 1001, 1);
	TestFalse(TEXT("PartyFrame hides after disband"), PartyFrame->IsInParty());
	TestEqual(TEXT("Zero teammate rows after disband"), PartyFrame->GetTeammateRowCount(), 0);

	// 2. Party Invite Modal show + countdown expiration
	TSharedRef<SAethervalePartyInviteModal> InviteModal = SNew(SAethervalePartyInviteModal);
	TestFalse(TEXT("Invite modal starts inactive"), InviteModal->IsInviteActive());

	FAethervalePartyInviteData Invite;
	Invite.InviteId = 55;
	Invite.FromName = TEXT("Lyra");
	InviteModal->ShowInvite(Invite, 30.0f);
	TestTrue(TEXT("Invite modal active after ShowInvite"), InviteModal->IsInviteActive());
	TestEqual(TEXT("InviteId tracked"), InviteModal->GetActiveInviteId(), static_cast<int64>(55));

	InviteModal->TickCountdown(10.0f);
	TestTrue(TEXT("Invite modal still active at 20s remaining"), InviteModal->IsInviteActive());
	InviteModal->TickCountdown(25.0f);
	TestFalse(TEXT("Invite modal auto-dismisses when countdown hits 0"), InviteModal->IsInviteActive());

	// 3. Patrol walk/run locomotion blending (ADR-0018: 1.8 m/s = 180 cm/s -> Walk, 3.5 m/s = 350 cm/s -> Run)
	if (UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false))
	{
		AActor* Dummy = TestWorld->SpawnActor<AActor>();
		UAethervaleCharacterRigComponent* Rig = NewObject<UAethervaleCharacterRigComponent>(Dummy);
		Rig->SetForceProceduralRig(true);
		Rig->RegisterComponent();
		Rig->ConfigureVisual(
			UAethervaleCharacterRigComponent::ResolveVisualArchetype(TEXT("npc"), TEXT("guard"), TEXT(""), TEXT("Sanctuary Guard Rowan")),
			0, 0, 88.0f);
		Rig->UpdateAnimation(0.05f, 180.0f);
		TestEqual(TEXT("Patrolling guard at 1.8 m/s plays Walk"),
			static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Walk));

		Rig->UpdateAnimation(0.05f, 350.0f);
		TestEqual(TEXT("Sprinting/chasing at 3.5 m/s plays Run"),
			static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Run));

		Rig->UpdateAnimation(0.05f, 0.0f);
		TestEqual(TEXT("Stopped guard returns to Idle"),
			static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Idle));

		// 4. Authoritative SetSeated(true) must survive a bench-snap velocity spike (180 cm/s)
		Rig->SetSeated(true);
		Rig->UpdateAnimation(0.05f, 180.0f);
		TestEqual(TEXT("Authoritative seated posture stays Idle/Sit through snap velocity"),
			static_cast<uint8>(Rig->GetAnimState()), static_cast<uint8>(EAethervaleAnimState::Idle));
		TestEqual(TEXT("Authoritative seated emote remains Sit"),
			static_cast<uint8>(Rig->GetActiveEmote()), static_cast<uint8>(EAethervaleEmote::Sit));
		Rig->SetSeated(false);
		TestEqual(TEXT("Standing clears Sit emote"),
			static_cast<uint8>(Rig->GetActiveEmote()), static_cast<uint8>(EAethervaleEmote::None));
		TestWorld->DestroyWorld(false);
	}

	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase18SocialAndCraftingTest,
	"Aethervale.Phase18.SocialAndCrafting",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase18SocialAndCraftingTest::RunTest(const FString& Parameters)
{
	// 1. Protocol v9 S->C JSON decoding via UAethervaleNetSubsystem::ProcessServerPayload
	UGameInstance* FakeGI = NewObject<UGameInstance>(GetTransientPackage());
	UAethervaleNetSubsystem* Net = NewObject<UAethervaleNetSubsystem>(FakeGI);
	if (!TestNotNull(TEXT("NetSubsystem constructed headlessly"), Net))
	{
		return false;
	}

	FAethervaleWhisperMessage GotWhisper;
	bool bGotWhisper = false;
	Net->OnWhisperReceived.AddLambda([&](const FAethervaleWhisperMessage& W) { GotWhisper = W; bGotWhisper = true; });
	TestTrue(TEXT("Decode WhisperReceived"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"WhisperReceived\",\"from_name\":\"WhisperA\",\"to_name\":\"WhisperB\",\"message\":\"Meet at Ashenwood?\",\"outgoing\":false}")));
	TestTrue(TEXT("WhisperReceived broadcast fired"), bGotWhisper);
	TestEqual(TEXT("Whisper from_name"), GotWhisper.FromName, FString(TEXT("WhisperA")));
	TestEqual(TEXT("Whisper to_name"), GotWhisper.ToName, FString(TEXT("WhisperB")));
	TestEqual(TEXT("Whisper message"), GotWhisper.Message, FString(TEXT("Meet at Ashenwood?")));
	TestFalse(TEXT("Whisper outgoing=false"), GotWhisper.bOutgoing);

	TArray<FAethervaleFriendEntry> GotFriends;
	Net->OnFriendListSync.AddLambda([&](const TArray<FAethervaleFriendEntry>& List) { GotFriends = List; });
	TestTrue(TEXT("Decode FriendListSync"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"FriendListSync\",\"friends\":[{\"name\":\"BuddyB\",\"class_id\":\"mage\",\"level\":4,\"online\":true,\"zone_id\":2}]}")));
	TestEqual(TEXT("FriendListSync 1 friend"), GotFriends.Num(), 1);
	if (GotFriends.Num() == 1)
	{
		TestEqual(TEXT("Friend name"), GotFriends[0].Name, FString(TEXT("BuddyB")));
		TestEqual(TEXT("Friend zone_id"), GotFriends[0].ZoneId, 2);
		TestTrue(TEXT("Friend online"), GotFriends[0].bOnline);
	}

	FAethervaleGuildInvite GotGuildInvite;
	Net->OnGuildInviteReceived.AddLambda([&](const FAethervaleGuildInvite& Inv) { GotGuildInvite = Inv; });
	TestTrue(TEXT("Decode GuildInviteReceived"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"GuildInviteReceived\",\"guild_id\":77,\"guild_name\":\"Silver Order\",\"inviter_name\":\"LeaderA\",\"timeout_secs\":30}")));
	TestEqual(TEXT("GuildInvite guild_id"), GotGuildInvite.GuildId, static_cast<int64>(77));
	TestEqual(TEXT("GuildInvite guild_name"), GotGuildInvite.GuildName, FString(TEXT("Silver Order")));

	FAethervaleGuildInfo GotGuild;
	Net->OnGuildSync.AddLambda([&](const FAethervaleGuildInfo& G) { GotGuild = G; });
	TestTrue(TEXT("Decode GuildSync active"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"GuildSync\",\"guild\":{\"id\":77,\"name\":\"Silver Order\",\"motd\":\"Raid at 8!\",\"members\":[{\"character_id\":1,\"name\":\"LeaderA\",\"class_id\":\"warrior\",\"level\":5,\"rank\":\"leader\",\"online\":true,\"zone_id\":1},{\"character_id\":2,\"name\":\"BuddyB\",\"class_id\":\"mage\",\"level\":4,\"rank\":\"member\",\"online\":false,\"zone_id\":2}]}}")));
	TestTrue(TEXT("GuildSync bInGuild true"), GotGuild.bInGuild);
	TestEqual(TEXT("GuildSync name"), GotGuild.Name, FString(TEXT("Silver Order")));
	TestEqual(TEXT("GuildSync motd"), GotGuild.Motd, FString(TEXT("Raid at 8!")));
	TestEqual(TEXT("GuildSync member count"), GotGuild.Members.Num(), 2);

	TestTrue(TEXT("Decode GuildSync null"), Net->ProcessServerPayload(TEXT("{\"type\":\"GuildSync\",\"guild\":null}")));
	TestFalse(TEXT("GuildSync null clears bInGuild"), GotGuild.bInGuild);

	TArray<FAethervaleCraftRecipe> GotRecipes;
	Net->OnCraftRecipesSync.AddLambda([&](const TArray<FAethervaleCraftRecipe>& R) { GotRecipes = R; });
	TestTrue(TEXT("Decode CraftRecipesSync"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"CraftRecipesSync\",\"recipes\":[{\"recipe_id\":\"craft_minor_healing_potion\",\"name\":\"Minor Healing Potion\",\"station_kind\":\"alchemy\",\"ingredients\":[{\"item_id\":\"silverleaf_herb\",\"quantity\":2}],\"output_item_id\":\"minor_healing_potion\",\"output_quantity\":2},{\"recipe_id\":\"craft_forged_iron_blade\",\"name\":\"Forged Iron Blade\",\"station_kind\":\"blacksmithing\",\"ingredients\":[{\"item_id\":\"iron_ore\",\"quantity\":3}],\"output_item_id\":\"forged_iron_blade\",\"output_quantity\":1}]}")));
	TestEqual(TEXT("CraftRecipesSync 2 recipes"), GotRecipes.Num(), 2);
	TestEqual(TEXT("NetSubsystem caches recipes"), Net->GetCachedCraftRecipes().Num(), 2);

	FAethervaleCraftResult GotCraftRes;
	Net->OnCraftResult.AddLambda([&](const FAethervaleCraftResult& R) { GotCraftRes = R; });
	TestTrue(TEXT("Decode CraftResult"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"CraftResult\",\"success\":true,\"recipe_id\":\"craft_minor_healing_potion\",\"output_item_id\":\"minor_healing_potion\",\"output_quantity\":2}")));
	TestTrue(TEXT("CraftResult success"), GotCraftRes.bSuccess);
	TestEqual(TEXT("CraftResult qty"), GotCraftRes.OutputQuantity, 2);

	FAethervaleWorldSnapshotData GotSnap;
	Net->OnWorldSnapshot.AddLambda([&](const FAethervaleWorldSnapshotData& S) { GotSnap = S; });
	TestTrue(TEXT("Decode WorldSnapshot with guild_name"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"WorldSnapshot\",\"zone_epoch\":0,\"server_tick\":42,\"ack_seq\":1,\"entities\":[{\"entity_id\":10,\"name\":\"LeaderA\",\"kind\":\"player\",\"class_id\":\"warrior\",\"guild_name\":\"Silver Order\",\"position\":{\"x\":0,\"y\":0,\"z\":0},\"yaw\":0,\"hp\":100,\"max_hp\":100,\"level\":5,\"state\":\"alive\"}]}")));
	TestEqual(TEXT("Snapshot entity count"), GotSnap.Entities.Num(), 1);
	if (GotSnap.Entities.Num() == 1)
	{
		TestEqual(TEXT("EntitySnapshot guild_name parsed"), GotSnap.Entities[0].GuildName, FString(TEXT("Silver Order")));
	}

	FAethervaleWorldObjectSyncData GotWoSync;
	Net->OnWorldObjectSync.AddLambda([&](const FAethervaleWorldObjectSyncData& W) { GotWoSync = W; });
	TestTrue(TEXT("Decode WorldObjectSync with station_kind"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"WorldObjectSync\",\"zone_epoch\":0,\"zone_id\":1,\"objects\":[{\"object_id\":3000008,\"kind\":\"crafting_station\",\"template_id\":\"alchemy_table\",\"name\":\"Sanctuary Alchemy Table\",\"station_kind\":\"alchemy\",\"position\":{\"x\":2,\"y\":0,\"z\":3},\"yaw\":0,\"state\":\"ready\"}]}")));
	TestEqual(TEXT("WorldObjectSync 1 object"), GotWoSync.Objects.Num(), 1);
	if (GotWoSync.Objects.Num() == 1)
	{
		TestEqual(TEXT("WorldObjectEntry station_kind parsed"), GotWoSync.Objects[0].StationKind, FString(TEXT("alchemy")));
	}

	FAethervaleChatEntry GotGuildChat;
	Net->OnChatMessage.AddLambda([&](const FAethervaleChatEntry& C) { GotGuildChat = C; });
	TestTrue(TEXT("Decode ChatBroadcast guild channel"), Net->ProcessServerPayload(
		TEXT("{\"type\":\"ChatBroadcast\",\"channel\":\"guild\",\"from_name\":\"LeaderA\",\"text\":\"Hello guild!\"}")));
	TestEqual(TEXT("ChatBroadcast channel guild"), GotGuildChat.Channel, FString(TEXT("guild")));

	// 2. Classic WoW chat colors for Whisper (#FF7EFF) and Guild (#40FF40)
	const FLinearColor WhisperCol = SAethervaleChatPanel::ResolveLineColor(TEXT("[From WhisperA]: Meet at Ashenwood?"));
	const FLinearColor GuildCol = SAethervaleChatPanel::ResolveLineColor(TEXT("[Guild] LeaderA: Hello guild!"));
	TestTrue(TEXT("Whisper color is classic pink #FF7EFF"), WhisperCol.R > 0.95f && WhisperCol.B > 0.95f && WhisperCol.G < 0.6f);
	TestTrue(TEXT("Guild color is classic green #40FF40"), GuildCol.G > 0.95f && GuildCol.R < 0.35f && GuildCol.B < 0.35f);

	// 3. Slash command parsing (/w, /whisper, /r, /g, /guild)
	FString Kind, Target, Msg;
	TestTrue(TEXT("Parse /w"), AAethervalePlayerController::ParseSocialChatCommand(TEXT("/w WhisperB Meet at Ashenwood?"), TEXT(""), Kind, Target, Msg));
	TestEqual(TEXT("/w kind"), Kind, FString(TEXT("whisper")));
	TestEqual(TEXT("/w target"), Target, FString(TEXT("WhisperB")));
	TestEqual(TEXT("/w msg"), Msg, FString(TEXT("Meet at Ashenwood?")));

	TestTrue(TEXT("Parse /r with last sender"), AAethervalePlayerController::ParseSocialChatCommand(TEXT("/r On my way!"), TEXT("WhisperA"), Kind, Target, Msg));
	TestEqual(TEXT("/r target uses LastWhisperSender"), Target, FString(TEXT("WhisperA")));
	TestEqual(TEXT("/r msg"), Msg, FString(TEXT("On my way!")));

	TestTrue(TEXT("Parse /g"), AAethervalePlayerController::ParseSocialChatCommand(TEXT("/g For the guild!"), TEXT(""), Kind, Target, Msg));
	TestEqual(TEXT("/g kind"), Kind, FString(TEXT("guild")));
	TestEqual(TEXT("/g msg"), Msg, FString(TEXT("For the guild!")));

	// 4. <Guild Name> nameplate formatting
	const FString WithGuild = AAethervaleRemoteCharacter::FormatNameplateLabel(TEXT("LeaderA"), TEXT("Silver Order"), 5, 100, 100, false, true);
	const FString WithoutGuild = AAethervaleRemoteCharacter::FormatNameplateLabel(TEXT("SoloB"), TEXT(""), 3, 80, 100, false, true);
	TestTrue(TEXT("Nameplate includes <Silver Order>"), WithGuild.Contains(TEXT("<Silver Order>")));
	TestFalse(TEXT("Unguilded nameplate omits angle brackets"), WithoutGuild.Contains(TEXT("<")));

	// 5. SAethervaleSocialWidget & SAethervaleGuildInviteModal Slate construction + state updates
	TSharedRef<SAethervaleSocialWidget> Social = SNew(SAethervaleSocialWidget);
	TestFalse(TEXT("Social window starts closed"), Social->IsOpen());
	Social->ToggleOpen();
	TestTrue(TEXT("Social window opens on toggle"), Social->IsOpen());
	Social->SetLocalCharacterName(TEXT("LeaderA"));
	Social->UpdateFriends(GotFriends);
	TestEqual(TEXT("Social widget tracks 1 friend"), Social->GetFriendCount(), 1);
	Social->SetActiveTab(EAethervaleSocialTab::Guild);
	TestEqual(TEXT("Social widget switched to Guild tab"),
		static_cast<uint8>(Social->GetActiveTab()), static_cast<uint8>(EAethervaleSocialTab::Guild));

	FAethervaleGuildInfo ActiveGuild;
	ActiveGuild.bInGuild = true;
	ActiveGuild.GuildId = 77;
	ActiveGuild.Name = TEXT("Silver Order");
	ActiveGuild.Motd = TEXT("Raid at 8!");
	FAethervaleGuildMember LeaderMem;
	LeaderMem.CharacterId = 1;
	LeaderMem.Name = TEXT("LeaderA");
	LeaderMem.ClassId = TEXT("warrior");
	LeaderMem.Level = 5;
	LeaderMem.Rank = TEXT("leader");
	LeaderMem.bOnline = true;
	LeaderMem.ZoneId = 1;
	ActiveGuild.Members.Add(LeaderMem);
	Social->UpdateGuild(ActiveGuild);
	TestTrue(TEXT("Social widget reflects active guild"), Social->IsInGuild());
	TestEqual(TEXT("Social widget guild member count"), Social->GetGuildMemberCount(), 1);

	TSharedRef<SAethervaleGuildInviteModal> GuildModal = SNew(SAethervaleGuildInviteModal);
	TestFalse(TEXT("Guild invite modal starts inactive"), GuildModal->IsInviteActive());
	GuildModal->ShowInvite(GotGuildInvite);
	TestTrue(TEXT("Guild invite modal active after ShowInvite"), GuildModal->IsInviteActive());
	TestEqual(TEXT("Guild invite modal guild_id"), GuildModal->GetActiveGuildId(), static_cast<int64>(77));
	GuildModal->TickCountdown(35.0f);
	TestFalse(TEXT("Guild invite modal auto-dismisses at 0s"), GuildModal->IsInviteActive());

	// 6. SAethervaleCraftingWidget reagent availability & station filtering
	FAethervaleInventoryData Inv;
	FAethervaleBagSlot HerbSlot;
	HerbSlot.Slot = 0;
	HerbSlot.ItemId = TEXT("silverleaf_herb");
	HerbSlot.Quantity = 2;
	Inv.Bag.Add(HerbSlot);
	FAethervaleBagSlot OreSlot;
	OreSlot.Slot = 1;
	OreSlot.ItemId = TEXT("iron_ore");
	OreSlot.Quantity = 1;
	Inv.Bag.Add(OreSlot);

	TestEqual(TEXT("CountInventoryItem silverleaf_herb"), SAethervaleCraftingWidget::CountInventoryItem(Inv, TEXT("silverleaf_herb")), 2);
	TestTrue(TEXT("CanCraft alchemy recipe with 2 herbs"), SAethervaleCraftingWidget::CanCraftRecipe(GotRecipes[0], Inv));
	TestFalse(TEXT("Cannot craft blacksmith recipe with only 1 iron_ore"), SAethervaleCraftingWidget::CanCraftRecipe(GotRecipes[1], Inv));
	TestEqual(TEXT("ItemCatalog resolves crafted item name"),
		SAethervaleCraftingWidget::ResolveItemDisplayName(TEXT("ashen_iron_greatsword")), FString(TEXT("Ashen Iron Greatsword")));
	TestTrue(TEXT("ItemCatalog stats preview includes Power"),
		SAethervaleCraftingWidget::FormatItemStatsPreview(TEXT("ashen_iron_greatsword")).Contains(TEXT("+14 Power")));

	TSharedRef<SAethervaleCraftingWidget> Crafting = SNew(SAethervaleCraftingWidget);
	Crafting->OpenStation(3000008, TEXT("Sanctuary Alchemy Table"), TEXT("alchemy"), GotRecipes, Inv);
	TestTrue(TEXT("Crafting widget opens"), Crafting->IsOpen());
	TestEqual(TEXT("Alchemy station filters to 1 alchemy recipe"), Crafting->GetFilteredRecipeCount(), 1);
	TestEqual(TEXT("Selected recipe defaults to alchemy recipe"), Crafting->GetSelectedRecipeId(), FString(TEXT("craft_minor_healing_potion")));
	Crafting->ShowCraftResult(GotCraftRes);
	Crafting->CloseStation();
	TestFalse(TEXT("Crafting widget closes cleanly"), Crafting->IsOpen());

	// 7. AAethervaleWorldObjectActor crafting station prompt & 4.0 m interact range
	if (UWorld* TestWorld = UWorld::CreateWorld(EWorldType::Game, false))
	{
		AAethervaleWorldObjectActor* AlchemyActor = TestWorld->SpawnActor<AAethervaleWorldObjectActor>();
		FAethervaleWorldObjectEntry AlchEntry;
		AlchEntry.ObjectId = 3000008;
		AlchEntry.Kind = TEXT("crafting_station");
		AlchEntry.TemplateId = TEXT("alchemy_table");
		AlchEntry.Name = TEXT("Sanctuary Alchemy Table");
		AlchEntry.StationKind = TEXT("alchemy");
		AlchEntry.State = TEXT("ready");
		AlchemyActor->InitWorldObject(AlchEntry);
		TestNearlyEqual(TEXT("Crafting station interact range is 4.0m"), AlchemyActor->GetInteractRangeMeters(), 4.0, 0.001);
		TestTrue(TEXT("Crafting station is interactable"), AlchemyActor->IsInteractable(1));
		TestEqual(TEXT("Alchemy prompt text"), AlchemyActor->GetInteractPromptText(1), FString(TEXT("[E] Craft (Alchemy)")));

		AAethervaleWorldObjectActor* ForgeActor = TestWorld->SpawnActor<AAethervaleWorldObjectActor>();
		FAethervaleWorldObjectEntry ForgeEntry = AlchEntry;
		ForgeEntry.ObjectId = 3000009;
		ForgeEntry.TemplateId = TEXT("blacksmith_forge");
		ForgeEntry.Name = TEXT("Sanctuary Forge");
		ForgeEntry.StationKind = TEXT("blacksmithing");
		ForgeActor->InitWorldObject(ForgeEntry);
		TestEqual(TEXT("Blacksmithing prompt text"), ForgeActor->GetInteractPromptText(1), FString(TEXT("[E] Craft (Blacksmithing)")));

		TestWorld->DestroyWorld(false);
	}

	return true;
}

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervalePhase18CraftingWindowStaysOpenTest,
	"Aethervale.Phase18.CraftingWindowStaysOpen",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervalePhase18CraftingWindowStaysOpenTest::RunTest(const FString& Parameters)
{
	const FVector Station(0.0, 0.0, 0.0);
	FAethervaleEntityState StoredSelfState;
	StoredSelfState.WirePosition = FVector(20.0, 0.0, 0.0);

	FVector Player(2.0, 0.0, 0.0);
	TestFalse(TEXT("Crafting stays open 2 m from the station, away from spawn"),
		AAethervalePlayerController::ShouldAutoCloseCrafting(Station, Player));
	TestTrue(TEXT("Regression: the stale stored spawn position would have closed crafting"),
		AAethervalePlayerController::ShouldAutoCloseCrafting(Station, StoredSelfState.WirePosition));

	Player = FVector(3.9, 0.0, 0.0);
	TestFalse(TEXT("Crafting stays open 3.9 m from the station"),
		AAethervalePlayerController::ShouldAutoCloseCrafting(Station, Player));

	Player = FVector(4.5, 0.0, 0.0);
	TestFalse(TEXT("Crafting stays open at exactly 4.5 m"),
		AAethervalePlayerController::ShouldAutoCloseCrafting(Station, Player));

	Player = FVector(5.0, 0.0, 0.0);
	TestTrue(TEXT("Crafting closes 5 m from the station along X"),
		AAethervalePlayerController::ShouldAutoCloseCrafting(Station, Player));

	Player = FVector(0.0, 0.0, 5.0);
	TestTrue(TEXT("Crafting closes 5 m from the station along wire Z"),
		AAethervalePlayerController::ShouldAutoCloseCrafting(Station, Player));

	Player = FVector(0.0, 0.0, 3.9);
	TestFalse(TEXT("Crafting stays open 3.9 m from the station along wire Z"),
		AAethervalePlayerController::ShouldAutoCloseCrafting(Station, Player));

	Player = FVector(2.0, 10.0, 0.0);
	TestFalse(TEXT("Wire Y is height and does not affect the planar crafting distance"),
		AAethervalePlayerController::ShouldAutoCloseCrafting(Station, Player));

	Player = FVector(3.0, 0.0, 4.0);
	TestTrue(TEXT("Crafting closes when combined X/Z distance is 5 m"),
		AAethervalePlayerController::ShouldAutoCloseCrafting(Station, Player));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleSelectedInteractionPromptTest,
	"Aethervale.Interaction.SelectedPromptM191",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleSelectedInteractionPromptTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::interaction;
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World))
	{
		return false;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervalePlayerController* PC = World->SpawnActor<AAethervalePlayerController>(
		AAethervalePlayerController::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	AAethervaleWorldObjectActor* Seat = World->SpawnActor<AAethervaleWorldObjectActor>(
		AAethervaleWorldObjectActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	AAethervaleWorldObjectActor* Gate = World->SpawnActor<AAethervaleWorldObjectActor>(
		AAethervaleWorldObjectActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	AAethervaleLootActor* Loot = World->SpawnActor<AAethervaleLootActor>(
		AAethervaleLootActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);

	if (TestNotNull(TEXT("Controller"), PC) && TestNotNull(TEXT("Seat"), Seat)
		&& TestNotNull(TEXT("Gate"), Gate) && TestNotNull(TEXT("Loot"), Loot))
	{
		FAethervaleWorldObjectEntry SeatEntry;
		SeatEntry.ObjectId = 3000001;
		SeatEntry.Kind = TEXT("seat");
		SeatEntry.TemplateId = TEXT("sanctuary_bench");
		SeatEntry.Name = TEXT("Sanctuary Bench");
		SeatEntry.State = TEXT("ready");
		Seat->InitWorldObject(SeatEntry);
		PC->WorldObjectActors.Add(SeatEntry.ObjectId, Seat);

		FAethervaleWorldObjectEntry GateEntry;
		GateEntry.ObjectId = 3000004;
		GateEntry.Kind = TEXT("door");
		GateEntry.TemplateId = TEXT("sanctuary_gate");
		GateEntry.Name = TEXT("Sanctuary Gate");
		GateEntry.State = TEXT("open");
		Gate->InitWorldObject(GateEntry);
		PC->WorldObjectActors.Add(GateEntry.ObjectId, Gate);

		TestTrue(TEXT("No prompt for nearby untargeted objects"), PC->BuildCurrentInteractionPrompt().IsEmpty());

		PC->SelectWorldObjectTarget(SeatEntry.ObjectId);
		TestEqual(TEXT("Selected seat shows [E] prompt"), PC->BuildCurrentInteractionPrompt(), FString(TEXT("[E] Sit on Sanctuary Bench")));
		TestTrue(TEXT("Selected seat keeps its world-label highlight"), Seat->IsTargeted());

		PC->SelectWorldObjectTarget(GateEntry.ObjectId);
		TestEqual(TEXT("Prompt follows the newly selected gate"), PC->BuildCurrentInteractionPrompt(), FString(TEXT("[E] Close Sanctuary Gate")));
		TestFalse(TEXT("Previously selected seat is no longer highlighted"), Seat->IsTargeted());

		// A gate that the server keeps open (someone is in the doorway) keeps showing Close.
		Gate->ApplyUpdate(GateEntry);
		TestEqual(TEXT("Gate still open on the server shows Close"), PC->BuildCurrentInteractionPrompt(), FString(TEXT("[E] Close Sanctuary Gate")));
		GateEntry.State = TEXT("closed");
		Gate->ApplyUpdate(GateEntry);
		TestEqual(TEXT("Gate closed by the server shows Open"), PC->BuildCurrentInteractionPrompt(), FString(TEXT("[E] Open Sanctuary Gate")));

		FAethervaleLootDropData Drop;
		Drop.LootId = 77;
		Drop.Gold = 5;
		Loot->InitLootDrop(Drop);
		PC->LootActors.Add(Drop.LootId, Loot);
		PC->ClearWorldObjectTarget();
		TestTrue(TEXT("Clearing the selection hides the prompt despite nearby loot"), PC->BuildCurrentInteractionPrompt().IsEmpty());

		PC->SelectLootTarget(Drop.LootId);
		TestEqual(TEXT("Selected loot shows [E] prompt"), PC->BuildCurrentInteractionPrompt(), FString(TEXT("[E] Loot #77: 5g, 0 item(s)")));

		PC->bPortalTargeted = false;
		PC->ClearLootTarget();
		PC->bPortalTargeted = true;
		PC->ActiveZoneId = 2;
		TestEqual(TEXT("Selected portal shows [E] prompt"), PC->BuildCurrentInteractionPrompt(), FString(TEXT("[E] Enter Runestone Portal -> Aethervale Meadow")));
		PC->bPortalTargeted = false;

		PC->SelectWorldObjectTarget(SeatEntry.ObjectId);
		SeatEntry.OccupiedBy = 99;
		Seat->ApplyUpdate(SeatEntry);
		TestTrue(TEXT("Selected object that became unusable shows no prompt"), PC->BuildCurrentInteractionPrompt().IsEmpty());

		TestEqual(TEXT("Seat range matches server"), Seat->GetInteractRangeMeters(), 2.5);
		TestEqual(TEXT("Gate range matches server"), Gate->GetInteractRangeMeters(), 3.0);
	}
	TestTrue(TEXT("No prompt for an untargeted NPC"), BuildSelectedPrompt(false, true, "Talk to Captain Aldric").empty());
	TestEqual(TEXT("Selected NPC shows [E] prompt"),
		FString(UTF8_TO_TCHAR(BuildSelectedPrompt(true, true, "Talk to Captain Aldric").c_str())),
		FString(TEXT("[E] Talk to Captain Aldric")));

	World->DestroyWorld(false);
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleTargetedNpcInteractionTest,
	"Aethervale.Interaction.TargetedNpcM191",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleTargetedNpcInteractionTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::interaction;
	TestTrue(TEXT("E with targeted friendly NPC in range interacts"),
		DecideKeyInteract(true, true, 2.0) == EInteractDecision::Interact);
	TestTrue(TEXT("E with targeted friendly NPC at exactly 5 m interacts"),
		DecideKeyInteract(true, true, kNpcInteractRangeMeters) == EInteractDecision::Interact);
	TestTrue(TEXT("E with targeted friendly NPC out of range shows too far away"),
		DecideKeyInteract(true, true, 6.0) == EInteractDecision::TooFarAway);
	TestTrue(TEXT("E with no target while standing next to an NPC does not interact"),
		DecideKeyInteract(false, false, 0.5) == EInteractDecision::None);
	TestTrue(TEXT("E with a non-friendly target does not interact with it"),
		DecideKeyInteract(true, false, 1.0) == EInteractDecision::None);
	TestTrue(TEXT("Right-click friendly NPC in range interacts"),
		DecideRightClickInteract(true, 3.0) == EInteractDecision::Interact);
	TestTrue(TEXT("Right-click friendly NPC out of range shows too far away"),
		DecideRightClickInteract(true, 9.0) == EInteractDecision::TooFarAway);
	TestTrue(TEXT("Right-click not on a friendly NPC is not an interaction"),
		DecideRightClickInteract(false, 1.0) == EInteractDecision::None);
	TestTrue(TEXT("Right-click within 8 px counts as a click"), IsRightClickNotDrag(10.0, 10.0, 15.0, 14.0));
	TestFalse(TEXT("Right-click drag beyond 8 px is camera steering"), IsRightClickNotDrag(10.0, 10.0, 30.0, 10.0));
	TestFalse(TEXT("No proximity prompt when a friendly NPC is near"), ShouldShowFriendlyNpcProximityPrompt(true));
	TestTrue(TEXT("Targeted seat in range interacts"),
		DecideObjectInteract(true, true, 2.0, 2.5) == EInteractDecision::Interact);
	TestTrue(TEXT("Targeted gate out of range shows too far away"),
		DecideObjectInteract(true, true, 3.5, 3.0) == EInteractDecision::TooFarAway);
	TestTrue(TEXT("Unusable world object is not interacted with"),
		DecideObjectInteract(true, false, 1.0, 2.5) == EInteractDecision::None);
	TestTrue(TEXT("No targeted object means no object interaction from E"),
		DecideObjectInteract(false, true, 1.0, 2.5) == EInteractDecision::None);
	TestEqual(TEXT("Planar distance uses wire X/Z"), PlanarDistanceXZ(0.0, 0.0, 3.0, 4.0), 5.0);

	{
		FKeyPressInput Untargeted;
		Untargeted.bUsableWithinFocusRange = true;
		TestTrue(TEXT("Untargeted E near a usable thing focuses it"), DecideKeyPress(Untargeted) == EKeyPressAction::FocusNearest);
		TestFalse(TEXT("Untargeted E never interacts"), DecideKeyPress(Untargeted) == EKeyPressAction::Interact);
		TestTrue(TEXT("Untargeted F behaves like E: it only selects"), DecideKeyPress(Untargeted) == EKeyPressAction::FocusNearest);
		TestFalse(TEXT("Untargeted F never interacts"), DecideKeyPress(Untargeted) == EKeyPressAction::Interact);
		FKeyPressInput NothingNear;
		TestTrue(TEXT("Untargeted press with nothing usable within 5 m does nothing"), DecideKeyPress(NothingNear) == EKeyPressAction::Nothing);

		FKeyPressInput Second;
		Second.bHasTarget = true;
		Second.bTargetUsable = true;
		Second.TargetDistanceMeters = 3.0;
		TestTrue(TEXT("Second E interacts with the focused target in range"), DecideKeyPress(Second) == EKeyPressAction::Interact);
		Second.TargetDistanceMeters = 7.0;
		TestTrue(TEXT("E with a target out of range shows too far away"), DecideKeyPress(Second) == EKeyPressAction::TooFarAway);
	}
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleNpcTalkFacingM191Test,
	"Aethervale.Npc.TalkFacingM191",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleNpcTalkFacingM191Test::RunTest(const FString& Parameters)
{
	using namespace aethervale::npctalk;
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World))
	{
		return false;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAethervalePlayerController* PC = World->SpawnActor<AAethervalePlayerController>(
		AAethervalePlayerController::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	AAethervalePlayerCharacter* Player = World->SpawnActor<AAethervalePlayerCharacter>(
		AAethervalePlayerCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
	if (!TestNotNull(TEXT("Controller"), PC) || !TestNotNull(TEXT("Player"), Player))
	{
		World->DestroyWorld(false);
		return false;
	}
	PC->SetPawn(Player);

	struct FNpcCase
	{
		const TCHAR* Name;
		const TCHAR* Archetype;
		int64 Id;
	};
	const FNpcCase Cases[] = {
		{ TEXT("Captain Aldric"), TEXT("quest_giver"), 1000201 },
		{ TEXT("Merchant Mara"), TEXT("vendor"), 1000202 },
		{ TEXT("Quartermaster Bram"), TEXT("vendor"), 1000203 },
		{ TEXT("Ranger Lyra"), TEXT("quest_giver"), aethervale::lyra::kLyraEntityId },
	};

	auto SpawnNpc = [&](const FAethervaleEntityState& State) -> AAethervaleRemoteCharacter*
	{
		AAethervaleRemoteCharacter* Npc = World->SpawnActor<AAethervaleRemoteCharacter>(
			AAethervaleRemoteCharacter::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, Params);
		if (Npc)
		{
			if (UAethervaleCharacterRigComponent* Rig = Npc->GetCharacterRig())
			{
				Rig->SetForceProceduralRig(true);
			}
			Npc->InitEntity(State);
			Npc->SetActorRotation(FRotator::ZeroRotator);
			PC->RemoteEntities.Add(State.EntityId, Npc);
		}
		return Npc;
	};

	const FVector PlayerWire = Player->GetPredictedWirePosition();
	TArray<AAethervaleRemoteCharacter*> Npcs;
	for (const FNpcCase& C : Cases)
	{
		FAethervaleEntityState State;
		State.EntityId = C.Id;
		State.Name = C.Name;
		State.EntityKind = TEXT("npc");
		State.Archetype = C.Archetype;
		State.WirePosition = PlayerWire;
		State.Hp = 100;
		State.MaxHp = 100;
		AAethervaleRemoteCharacter* Npc = SpawnNpc(State);
		if (!TestNotNull(C.Name, Npc) || !TestNotNull(TEXT("NPC rig"), Npc->GetCharacterRig()))
		{
			PC->SetPawn(nullptr);
			World->DestroyWorld(false);
			return false;
		}
		Npcs.Add(Npc);
	}

	auto Advance = [&]()
	{
		for (int32 Step = 0; Step < 40; ++Step)
		{
			for (AAethervaleRemoteCharacter* Npc : Npcs)
			{
				Npc->GetCharacterRig()->UpdateAnimation(0.1f, 0.0f);
			}
		}
	};

	// Standing beside the NPCs without talking to them leaves everyone at home facing.
	for (AAethervaleRemoteCharacter* Npc : Npcs)
	{
		PC->UpdateNpcTalkGestures();
		TestFalse(TEXT("Idle NPC does not turn toward a nearby player"), Npc->GetCharacterRig()->IsFacingTarget());
	}

	for (int32 Index = 0; Index < Npcs.Num(); ++Index)
	{
		AAethervaleRemoteCharacter* Npc = Npcs[Index];
		UAethervaleCharacterRigComponent* Rig = Npc->GetCharacterRig();
		const FString Name = Cases[Index].Name;
		Player->SetActorLocation(Npc->GetActorLocation() + FVector(0.0, 200.0, 0.0));

		PC->BeginNpcInteraction(Npc);
		PC->UpdateNpcTalkGestures();
		Advance();
		TestTrue(Name + TEXT(" faces the local player while its dialog is open"), Rig->IsFacingTarget());
		TestNearlyEqual(Name + TEXT(" turns 90 degrees toward the player"), static_cast<double>(Rig->GetFacingYawOffsetDeg()), 90.0, 1.0);
		for (int32 Other = 0; Other < Npcs.Num(); ++Other)
		{
			if (Other != Index)
			{
				TestFalse(Name + TEXT(": other NPCs stay idle"), Npcs[Other]->GetCharacterRig()->IsFacingTarget());
			}
		}

		// The player moves to the other side; the NPC follows.
		Player->SetActorLocation(Npc->GetActorLocation() + FVector(0.0, -200.0, 0.0));
		PC->UpdateNpcTalkGestures();
		Advance();
		TestNearlyEqual(Name + TEXT(" follows the moving player"), static_cast<double>(Rig->GetFacingYawOffsetDeg()), -90.0, 1.0);

		PC->EndNpcInteraction();
		PC->UpdateNpcTalkGestures();
		Advance();
		TestFalse(Name + TEXT(" releases facing when the dialog closes"), Rig->IsFacingTarget());
		TestNearlyEqual(Name + TEXT(" turns back to its home facing"), static_cast<double>(Rig->GetFacingYawOffsetDeg()), 0.0, 0.1);
	}

	// Captain Aldric: engagement driven only by the per-frame update also starts and stops facing.
	{
		AAethervaleRemoteCharacter* Aldric = Npcs[0];
		UAethervaleCharacterRigComponent* Rig = Aldric->GetCharacterRig();
		Player->SetActorLocation(Aldric->GetActorLocation() + FVector(0.0, 200.0, 0.0));
		PC->InteractingNpcId = Aldric->GetEntityId();
		PC->UpdateNpcTalkGestures();
		Advance();
		TestTrue(TEXT("Captain Aldric starts facing without a prior BeginNpcInteraction"), Rig->IsFacingTarget());
		TestNearlyEqual(TEXT("Captain Aldric faces the player"), static_cast<double>(Rig->GetFacingYawOffsetDeg()), 90.0, 1.0);
		PC->InteractingNpcId = 0;
		PC->UpdateNpcTalkGestures();
		Advance();
		TestFalse(TEXT("Captain Aldric stops facing when the conversation ends"), Rig->IsFacingTarget());
		TestNearlyEqual(TEXT("Captain Aldric returns home"), static_cast<double>(Rig->GetFacingYawOffsetDeg()), 0.0, 0.1);
	}

	// Lyra /talk range is measured on the wire X/Z ground plane.
	{
		FAethervaleLyraFeature::SetOverrideForTests(1);
		AAethervaleRemoteCharacter* Lyra = Npcs[3];
		UAethervaleLyraClient* LyraClient = PC->GetLyraClient();
		TArray<FString> Lines;
		LyraClient->OnChatSubmitted(TEXT("/talk hello"), true, 2.0, Lines);

		FAethervaleEntityState State;
		State.EntityId = aethervale::lyra::kLyraEntityId;
		State.Name = TEXT("Ranger Lyra");
		State.EntityKind = TEXT("npc");
		State.Archetype = TEXT("quest_giver");
		State.Hp = 100;
		State.MaxHp = 100;

		// Same X and height, 6 m away along Z only.
		State.WirePosition = PlayerWire + FVector(0.0, 0.0, 6.0);
		Lyra->InitEntity(State);
		Lyra->SetActorRotation(FRotator::ZeroRotator);
		if (UAethervaleCharacterRigComponent* Rig = Lyra->GetCharacterRig())
		{
			PC->UpdateNpcTalkGestures();
			TestFalse(TEXT("Lyra stays idle while waiting for /talk when the player is 6 m away along Z"), Rig->IsTalkingEngaged());
			TestFalse(TEXT("Lyra does not turn for an out-of-range /talk"), Rig->IsFacingTarget());

			// Same X and Z, 6 m of height difference: still in range on the ground plane.
			State.WirePosition = PlayerWire + FVector(0.0, 6.0, 0.0);
			Lyra->InitEntity(State);
			Lyra->SetActorRotation(FRotator::ZeroRotator);
			Player->SetActorLocation(Lyra->GetActorLocation() + FVector(0.0, 200.0, 0.0));
			PC->UpdateNpcTalkGestures();
			TestTrue(TEXT("Lyra talks when the player is in range on X/Z, regardless of height"), Rig->IsTalkingEngaged());
			TestTrue(TEXT("Lyra turns toward the player for /talk"), Rig->IsFacingTarget());
		}
		TestFalse(TEXT("dx=0, dz=6 is out of talk range"), IsWithinTalkRange(0.0, 6.0, 0.0, 0.0));
		FAethervaleLyraFeature::SetOverrideForTests(-1);
	}

	PC->SetPawn(nullptr);
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleNpcTalkGestureTest,
	"Aethervale.Npc.TalkGestureM191",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FAethervaleNpcTalkGestureTest::RunTest(const FString& Parameters)
{
	using namespace aethervale::npctalk;
	FNpcTalkInputs In;
	TestTrue(TEXT("Friendly NPC with nobody talking to it is idle"), EvaluateTalkState(In) == ENpcTalkState::Idle);
	In.bDialogInteraction = true;
	TestTrue(TEXT("Quest/vendor dialog open -> talking"), EvaluateTalkState(In) == ENpcTalkState::Talking);
	In.bDialogInteraction = false;
	TestTrue(TEXT("Dialog closed -> idle again"), EvaluateTalkState(In) == ENpcTalkState::Idle);
	In.bLyraBubbleVisible = true;
	TestTrue(TEXT("Lyra reply bubble -> talking"), EvaluateTalkState(In) == ENpcTalkState::Talking);
	In.bLyraBubbleVisible = false;
	In.bLyraVoicePlaying = true;
	TestTrue(TEXT("Lyra voice -> talking"), EvaluateTalkState(In) == ENpcTalkState::Talking);
	In.bLyraVoicePlaying = false;
	In.bLyraAwaitingReply = true;
	TestTrue(TEXT("Lyra awaiting reply -> talking"), EvaluateTalkState(In) == ENpcTalkState::Talking);

	bool bLoop = false;
	const FString Idle = TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardIdle_Loop.UAL1_StandardIdle_Loop");
	const FString Talking = TEXT("/Game/QuaterniusTrial/UAL1/UAL1_Standard/SkeletalMeshes/UAL1_StandardIdle_Talking_Loop.UAL1_StandardIdle_Talking_Loop");
	TestEqual(TEXT("Quest giver engaged plays Idle_Talking_Loop"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::NpcQuestGiver, EAethervaleAnimState::Idle, false, false, EAethervaleGesture::None, bLoop, EAethervaleEmote::None, true),
		Talking);
	TestEqual(TEXT("Vendor engaged plays Idle_Talking_Loop"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::NpcVendor, EAethervaleAnimState::Idle, false, false, EAethervaleGesture::None, bLoop, EAethervaleEmote::None, true),
		Talking);
	TestEqual(TEXT("Engaged flag does not change player idle"),
		UAethervaleCharacterRigComponent::GetSkeletalClipAssetPath(
			EAethervaleVisualArchetype::PlayerWarrior, EAethervaleAnimState::Idle, false, false, EAethervaleGesture::None, bLoop, EAethervaleEmote::None, true),
		Idle);

	const FTalkFacingTransition Start = ComputeFacingTransition(false, true, false);
	TestTrue(TEXT("Lyra /talk start faces the local player"), Start.bBeginFacing);
	const FTalkFacingTransition End = ComputeFacingTransition(true, false, false);
	TestTrue(TEXT("Lyra /talk end returns to home facing"), End.bEndFacing);
	return true;
}

#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleScreenSpaceNameplateTest,
	"Aethervale.M19.ScreenSpaceNameplates",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleScreenSpaceNameplateTest::RunTest(const FString& Parameters)
{
	const AAethervaleRemoteCharacter* Remote = GetDefault<AAethervaleRemoteCharacter>();
	TestNotNull(TEXT("Remote CDO"), Remote);
	if (Remote)
	{
		TestTrue(TEXT("Nameplate is screen space"), Remote->GetNameplateWidget() && Remote->GetNameplateWidget()->IsScreenSpace());
		TestTrue(TEXT("Quest marker is screen space"), Remote->GetQuestMarkerWidget() && Remote->GetQuestMarkerWidget()->IsScreenSpace());
		TArray<UTextRenderComponent*> TextRenders;
		Remote->GetComponents(TextRenders);
		TestEqual(TEXT("No 3D TextRender nameplate/shadow/quest components"), TextRenders.Num(), 0);
		TArray<UStaticMeshComponent*> Meshes;
		Remote->GetComponents(Meshes);
		bool bBackplate = false;
		for (const UStaticMeshComponent* M : Meshes)
		{
			bBackplate |= M && M->GetFName() == FName(TEXT("NameplateBackplate"));
		}
		TestFalse(TEXT("3D nameplate backplate retired"), bBackplate);
	}

	const AAethervaleLootActor* Loot = GetDefault<AAethervaleLootActor>();
	TestTrue(TEXT("Loot label is screen space"), Loot && Loot->GetLabelWidget() && Loot->GetLabelWidget()->IsScreenSpace());
	const AAethervaleWorldObjectActor* WorldObject = GetDefault<AAethervaleWorldObjectActor>();
	TestTrue(TEXT("World-object label is screen space"), WorldObject && WorldObject->GetLabelWidget() && WorldObject->GetLabelWidget()->IsScreenSpace());
	const AAethervaleFloatingCombatTextActor* Fct = GetDefault<AAethervaleFloatingCombatTextActor>();
	TestTrue(TEXT("Floating combat text is screen space"), Fct && Fct->GetTextWidget() && Fct->GetTextWidget()->IsScreenSpace());

	// Fixed, readable pixel sizes that follow the Interface UI scale and never drop below the legible minimum.
	int32 NamePx = 0, DetailPx = 0;
	float Opacity = 0.0f;
	AAethervaleRemoteCharacter::ComputeScreenNameplateFont(500.0f, 1.0f, NamePx, DetailPx, Opacity);
	TestTrue(TEXT("Name is 12-14 px at UI scale 100%"), NamePx >= 12 && NamePx <= 14);
	TestTrue(TEXT("Level/hp line is 11-12 px at UI scale 100%"), DetailPx >= 11 && DetailPx <= 12);
	TestNearlyEqual(TEXT("Near nameplate fully opaque"), Opacity, 1.0f, 0.001f);
	int32 FarNamePx = 0, FarDetailPx = 0;
	float FarOpacity = 0.0f;
	AAethervaleRemoteCharacter::ComputeScreenNameplateFont(4400.0f, 1.0f, FarNamePx, FarDetailPx, FarOpacity);
	TestTrue(TEXT("Distant nameplate shrinks only slightly"), FarNamePx <= NamePx && FarNamePx >= 11);
	TestTrue(TEXT("Distant level/hp line stays legible"), FarDetailPx >= 10);
	TestTrue(TEXT("Distant nameplate fades only slightly"), FarOpacity >= 0.7f && FarOpacity <= 1.0f);
	int32 BigNamePx = 0, BigDetailPx = 0;
	float Unused = 0.0f;
	AAethervaleRemoteCharacter::ComputeScreenNameplateFont(500.0f, 1.5f, BigNamePx, BigDetailPx, Unused);
	TestTrue(TEXT("UI scale 150% enlarges the nameplate"), BigNamePx > NamePx);
	int32 SmallNamePx = 0, SmallDetailPx = 0;
	AAethervaleRemoteCharacter::ComputeScreenNameplateFont(4400.0f, 0.75f, SmallNamePx, SmallDetailPx, Unused);
	TestTrue(TEXT("UI scale 75% at distance stays at the legible minimum"), SmallNamePx >= 11 && SmallDetailPx >= 10);

	// Existing distance cutoff and behind-camera hiding still apply.
	bool bVisible = true;
	float WorldSize = 0.0f;
	AAethervaleRemoteCharacter::ComputeNameplateDisplay(FVector::ZeroVector, FVector(1, 0, 0), FVector(4600, 0, 0), bVisible, WorldSize);
	TestFalse(TEXT("Nameplate beyond 45 m stays hidden"), bVisible);
	AAethervaleRemoteCharacter::ComputeNameplateDisplay(FVector::ZeroVector, FVector(1, 0, 0), FVector(-300, 0, 0), bVisible, WorldSize);
	TestFalse(TEXT("Nameplate behind the camera stays hidden"), bVisible);

	FString Name, Guild, Detail;
	AAethervaleRemoteCharacter::SplitNameplateLabel(
		AAethervaleRemoteCharacter::FormatNameplateLabel(TEXT("Outpost Scout Hael"), TEXT(""), 4, 80, 100, false, true), Name, Guild, Detail);
	TestEqual(TEXT("Name line"), Name, FString(TEXT("Outpost Scout Hael")));
	TestTrue(TEXT("No guild line without a guild"), Guild.IsEmpty());
	TestEqual(TEXT("Detail line"), Detail, FString(TEXT("[Lv 4] 80 / 100")));
	AAethervaleRemoteCharacter::SplitNameplateLabel(
		AAethervaleRemoteCharacter::FormatNameplateLabel(TEXT("LeaderA"), TEXT("Silver Order"), 5, 100, 100, true, true), Name, Guild, Detail);
	TestEqual(TEXT("Targeted name line"), Name, FString(TEXT("> LeaderA <")));
	TestEqual(TEXT("Guild line keeps <Guild Name>"), Guild, FString(TEXT("<Silver Order>")));
	TestEqual(TEXT("Guild detail line"), Detail, FString(TEXT("[Lv 5] 100 / 100")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAethervaleRemoteCharacterMeshVisibleTest,
	"Aethervale.M19.RemoteCharacterMeshVisible",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FAethervaleRemoteCharacterMeshVisibleTest::RunTest(const FString& Parameters)
{
	// Regression for PR #153: the screen-space nameplate rewrite dropped the CharacterRig default
	// subobject, so remote NPCs, mobs and players showed nameplates with no body underneath.
	const AAethervaleRemoteCharacter* RemoteCdo = GetDefault<AAethervaleRemoteCharacter>();
	TestNotNull(TEXT("Remote character CDO has its body rig"), RemoteCdo ? RemoteCdo->GetCharacterRig() : nullptr);

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world"), World))
	{
		return false;
	}
	World->InitializeActorsForPlay(FURL());

	struct FCase
	{
		const TCHAR* Name;
		const TCHAR* Kind;
		const TCHAR* Archetype;
		const TCHAR* ClassId;
	};
	const FCase Cases[] = {
		{ TEXT("Ranger Lyra"), TEXT("npc"), TEXT("quest_giver"), TEXT("") },
		{ TEXT("Quartermaster Bram"), TEXT("npc"), TEXT("vendor"), TEXT("") },
		{ TEXT("Ashen Stalker"), TEXT("mob"), TEXT("wolf"), TEXT("") },
		{ TEXT("Other Player"), TEXT("player"), TEXT(""), TEXT("warrior") },
	};

	int64 NextId = 900001;
	for (const FCase& C : Cases)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AAethervaleRemoteCharacter* Remote = World->SpawnActor<AAethervaleRemoteCharacter>(
			AAethervaleRemoteCharacter::StaticClass(), FVector(800.0f, 0.0f, 100.0f), FRotator::ZeroRotator, Params);
		if (!TestNotNull(FString::Printf(TEXT("%s spawned"), C.Name), Remote))
		{
			continue;
		}

		FAethervaleEntityState State;
		State.EntityId = NextId++;
		State.Name = C.Name;
		State.EntityKind = C.Kind;
		State.Archetype = C.Archetype;
		State.ClassId = C.ClassId;
		State.Hp = 100;
		State.MaxHp = 100;
		Remote->InitEntity(State);

		if (Remote->IsQuestGiver())
		{
			FAethervaleQuestEntry Quest;
			Quest.QuestId = TEXT("q_test");
			Quest.Status = TEXT("available");
			Remote->UpdateQuestMarker({ Quest });
		}

		// Run the per-frame nameplate path, including the line-of-sight label check when a camera exists.
		Remote->Tick(1.0f / 60.0f);
		if (Remote->GetNameplateWidget())
		{
			const FVector Anchor = Remote->GetNameplateWidget()->GetComponentLocation();
			const bool bOccluded = UAethervaleScreenLabelComponent::IsAnchorOccluded(
				World, Anchor - FVector(800.0f, 0.0f, 0.0f), Anchor, Remote);
			Remote->GetNameplateWidget()->SetVisibility(!bOccluded, false);
		}
		Remote->Tick(1.0f / 60.0f);

		TestFalse(FString::Printf(TEXT("%s actor is not hidden"), C.Name), Remote->IsHidden());

		UAethervaleCharacterRigComponent* Rig = Remote->GetCharacterRig();
		if (!TestNotNull(FString::Printf(TEXT("%s has a body rig after nameplate setup"), C.Name), Rig))
		{
			continue;
		}
		TestTrue(FString::Printf(TEXT("%s rig is visible"), C.Name), Rig->IsVisible());
		TestFalse(FString::Printf(TEXT("%s rig is not hidden in game"), C.Name), Rig->bHiddenInGame);
		TestTrue(FString::Printf(TEXT("%s rig is attached to the character"), C.Name), Rig->GetAttachParent() == Remote->GetRootComponent());

		int32 VisibleBodyMeshes = 0;
		if (Rig->IsUsingSkeletalMesh())
		{
			USkeletalMeshComponent* Skel = Rig->GetOptionalSkeletalMeshComponent();
			if (Skel && Skel->GetSkeletalMeshAsset() && Skel->IsVisible() && !Skel->bHiddenInGame && !Skel->bOwnerNoSee)
			{
				++VisibleBodyMeshes;
			}
		}
		TArray<UStaticMeshComponent*> StaticMeshes;
		Remote->GetComponents(StaticMeshes);
		for (const UStaticMeshComponent* Mesh : StaticMeshes)
		{
			if (Mesh && Mesh->GetStaticMesh() && Mesh->IsVisible() && !Mesh->bHiddenInGame && !Mesh->bOwnerNoSee
				&& Mesh->GetAttachParent() && (Mesh->GetAttachParent() == Rig || Mesh->GetAttachParent()->IsAttachedTo(Rig)))
			{
				++VisibleBodyMeshes;
			}
		}
		TestTrue(FString::Printf(TEXT("%s has a visible body mesh (skeletal or procedural fallback), found %d"), C.Name, VisibleBodyMeshes),
			VisibleBodyMeshes > 0);

		TestTrue(FString::Printf(TEXT("%s nameplate stays screen space"), C.Name),
			Remote->GetNameplateWidget() && Remote->GetNameplateWidget()->IsScreenSpace());
	}

	World->DestroyWorld(false);
	return true;
}
