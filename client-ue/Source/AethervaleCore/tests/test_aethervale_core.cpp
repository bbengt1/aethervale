
#include "LyraNpc.h"
#include "NpcInteraction.h"
#include "NpcTalkGesture.h"
// Standalone clang++ unit test (Tier 1 CI). UBT also compiles every .cpp under
// Source/AethervaleCore/, so the body is compiled out inside Unreal Engine builds.
#if !defined(__UNREAL__)

#include <cmath>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "AethervaleCoords.h"
#include "IndoorCamera.h"
#include "TileManifest.h"
#include "HeightmapSampler.h"
#include "ItemCatalog.h"
#include "MovementSim.h"
#include "ProtocolV5.h"
#include "CombatState.h"
#include "CharacterEnterRetry.h"
#include "RemoteInterpolator.h"
#include "AudioModel.h"
#include "AssetSlotResolver.h"
#include "BiomeScatter.h"
#include "ZoneLinks.h"
#include "GraphicsPresets.h"
#include "CollisionChecks.h"

namespace {

int g_failures = 0;

void Expect(bool cond, const std::string& msg) {
	if (!cond) {
		++g_failures;
		std::cerr << "ASSERTION FAILED: " << msg << "\n";
	}
}

void ExpectNear(double actual, double expected, double eps, const std::string& msg) {
	if (std::fabs(actual - expected) > eps) {
		++g_failures;
		std::cerr << "ASSERTION FAILED: " << msg
			<< " (expected " << expected << ", got " << actual
			<< ", diff " << std::fabs(actual - expected) << ")\n";
	}
}

void TestGraphicsPresets() {
	using namespace aethervale::gfx;
	Expect(ClampBenchmarkPreset(3, true) == EPreset::Medium, "mac benchmark clamps to Medium");
	Expect(ClampBenchmarkPreset(-1, true) == EPreset::Medium, "mac fallback is Medium");
	Expect(ClampBenchmarkPreset(0, true) == EPreset::Low, "weak mac may pick Low");
	Expect(ClampBenchmarkPreset(4, false) == EPreset::High, "non-mac ceiling");

	const FPresetSpec low = MakeSpec(0), med = MakeSpec(1), high = MakeSpec(2), epic = MakeSpec(3);
	Expect(!low.lumen_gi && !low.virtual_shadows && low.groundcover_cull_cm == 2500, "low spec");
	ExpectNear(low.shadow_distance_cm, 4000.0, 1e-3, "low shadow distance");
	Expect(med.lumen_gi && !med.lumen_reflections && med.wind_cutoff_cm == 2500 && med.groundcover_cull_cm == 3500, "medium spec");
	ExpectNear(med.screen_percentage, 75.0, 1e-3, "medium scale");
	Expect(high.lumen_reflections && high.groundcover_cull_cm == 4500, "high spec");
	float v = 0.0f;
	for (const FCVarRule& r : CVarRules()) {
		Expect(ResolveCVar(r, med, v), "medium resolves cvar");
		Expect(!ResolveCVar(r, epic, v), "epic keeps baseline");
	}
	Expect(ResolveCullEnd(epic, 18000, false) == 18000 && ResolveCullEnd(epic, 4500, true) == 4500, "epic cull");
	Expect(ResolveWindCutoff(epic, 4500) == 4500 && ResolveWindCutoff(med, 4500) == 2500, "wind cutoff");
	int kept = 0;
	for (int i = 0; i < 100; ++i) kept += KeepInstance(i, 0.7f) ? 1 : 0;
	Expect(kept == 70, "70% density");

	FGraphicsSettings g = DefaultsFor(EPreset::Medium);
	Expect(g.frame_cap == 60 && g.vsync && g.dynamic_resolution && g.motion_blur == 0.0f, "defaults");
	Expect(AntiAliasingCVar(g.anti_aliasing) == 4, "TSR default");
	ExpectNear(g.screen_percentage, 75.0, 1e-3, "medium default stores 75");
	Expect(EffectiveDynamicResolution(g), "medium TSR keeps dynamic resolution");
	for (EAntiAliasing aa : {EAntiAliasing::Fxaa, EAntiAliasing::Taa, EAntiAliasing::Off}) {
		FGraphicsSettings n = g;
		n.anti_aliasing = aa;
		ExpectNear(EffectiveScreenPercentage(n), 100.0, 1e-3, "non-TSR renders at 100%");
		Expect(!EffectiveDynamicResolution(n), "non-TSR disables dynamic resolution");
		ExpectNear(n.screen_percentage, 75.0, 1e-3, "stored percentage kept");
	}
	ExpectNear(EffectiveScreenPercentage(g), 75.0, 1e-3, "TSR uses stored percentage");
	Expect(ApplyCommand(g, "hello") == ECommandResult::NotHandled, "chat passes through");
	Expect(ApplyCommand(g, "/gfx") == ECommandResult::Status, "status");
	Expect(ApplyCommand(g, "/gfx cap unlimited") == ECommandResult::Changed && g.frame_cap == 0, "unlimited");
	Expect(ApplyCommand(g, "/gfx cap 45") == ECommandResult::Invalid, "bad cap");
	Expect(ApplyCommand(g, "/gfx aa fxaa") == ECommandResult::Changed && AntiAliasingCVar(g.anti_aliasing) == 1, "fxaa");
	Expect(ApplyCommand(g, "/gfx sharpen 9") == ECommandResult::Changed && g.sharpen == kMaxSharpen, "sharpen clamp");
	Expect(ApplyCommand(g, "/gfx shadows low") == ECommandResult::Changed && g.preset == EPreset::Custom, "custom");
	Expect(ApplyCommand(g, "/gfx epic") == ECommandResult::Changed && !g.dynamic_resolution && g.shadow_level == 3, "epic select");

	for (const char* cmd : {"/gfx cap 30", "/gfx vsync off", "/gfx dynres off", "/gfx aa fxaa", "/gfx blur 0.5",
		"/gfx sharpen 1", "/gfx scale 80", "/gfx foliage 0.5", "/gfx view 1.2", "/gfx shadows low", "/gfx gi high"}) {
		FGraphicsSettings c = DefaultsFor(EPreset::Medium);
		Expect(ApplyCommand(c, cmd) == ECommandResult::Changed && c.preset == EPreset::Custom, std::string("custom: ") + cmd);
		ApplyCommand(c, "/gfx medium");
		const FGraphicsSettings d = DefaultsFor(EPreset::Medium);
		Expect(c.preset == d.preset && c.frame_cap == d.frame_cap && c.vsync == d.vsync && c.dynamic_resolution == d.dynamic_resolution
			&& c.anti_aliasing == d.anti_aliasing && c.motion_blur == d.motion_blur && c.sharpen == d.sharpen
			&& c.screen_percentage == d.screen_percentage && c.foliage_density == d.foliage_density
			&& c.view_distance_scale == d.view_distance_scale && c.shadow_level == d.shadow_level && c.gi_level == d.gi_level, "named preset overwrites");
	}
	FFrameCapture cap;
	cap.Start(0.0f);
	for (int i = 0; i < 198; ++i) cap.Add(0.010f);
	cap.Add(0.200f);
	cap.Add(0.200f);
	const FCaptureResult cr = cap.Summarize();
	ExpectNear(cr.p99_ms, 10.0, 0.01, "p99");
	Expect(cr.hitches == 2, "hitches");

	Expect(IsFarForAnimation(41.0f, false) && !IsFarForAnimation(39.0f, false) && IsFarForAnimation(39.0f, true), "uro hysteresis");

	FDynamicResolution dr;
	dr.Reset(67.0f, 60);
	bool changed = false;
	for (int i = 0; i < 40; ++i) changed = dr.Update(0.016f, 30.0f) || changed;
	Expect(changed && dr.current_pct < 67.0f, "dynres drops");
	for (int i = 0; i < 400; ++i) dr.Update(0.016f, 5.0f);
	ExpectNear(dr.current_pct, 67.0, 1e-3, "dynres recovers");

	FFrameStats fs;
	for (int i = 0; i < 40; ++i) fs.Add(1.0f / 60.0f);
	ExpectNear(fs.fps, 60.0, 0.1, "fps stats");
}

void TestCoords() {
	using namespace aethervale;

	// Forward at yaw=0: wire (0, 0, -1) -> UE (100, 0, 0)
	const UnrealVec3 fwd = FAethervaleCoords::WireToUnrealPos({0.0, 0.0, -1.0});
	ExpectNear(fwd.x, 100.0, 1e-9, "forward -Z maps to UE +X (100 cm)");
	ExpectNear(fwd.y, 0.0, 1e-9, "forward Y is 0");
	ExpectNear(fwd.z, 0.0, 1e-9, "forward Z is 0");

	// Right at yaw=0: wire (1, 0, 0) -> UE (0, 100, 0)
	const UnrealVec3 right = FAethervaleCoords::WireToUnrealPos({1.0, 0.0, 0.0});
	ExpectNear(right.x, 0.0, 1e-9, "right X is 0");
	ExpectNear(right.y, 100.0, 1e-9, "right +X maps to UE +Y (100 cm)");
	ExpectNear(right.z, 0.0, 1e-9, "right Z is 0");

	// Up: wire (0, 1, 0) -> UE (0, 0, 100)
	const UnrealVec3 up = FAethervaleCoords::WireToUnrealPos({0.0, 1.0, 0.0});
	ExpectNear(up.x, 0.0, 1e-9, "up X is 0");
	ExpectNear(up.y, 0.0, 1e-9, "up Y is 0");
	ExpectNear(up.z, 100.0, 1e-9, "up +Y maps to UE +Z (100 cm)");

	// Yaw: turning left (+pi/2 rad) -> UE -90 deg
	ExpectNear(FAethervaleCoords::WireYawToUnrealDeg(FAethervaleCoords::kPi * 0.5), -90.0, 1e-9, "+pi/2 wire yaw -> -90 UE deg");
	ExpectNear(FAethervaleCoords::WireYawToUnrealDeg(-FAethervaleCoords::kPi * 0.5), 90.0, 1e-9, "-pi/2 wire yaw -> +90 UE deg");
	ExpectNear(FAethervaleCoords::UnrealDegToWireYaw(-90.0), FAethervaleCoords::kPi * 0.5, 1e-9, "-90 UE deg -> +pi/2 wire yaw");

	// Roundtrip bijection across arbitrary coordinates & yaws
	const std::vector<WireVec3> pts = {
		{0.0, 0.0, 0.0},
		{14.35, 6.1336, -19.72},
		{-28.0, 2.918, 22.0},
		{95.0, 23.479, -95.0},
	};
	for (const WireVec3& p : pts) {
		const WireVec3 rt = FAethervaleCoords::UnrealToWirePos(FAethervaleCoords::WireToUnrealPos(p));
		ExpectNear(rt.x, p.x, 1e-9, "roundtrip x");
		ExpectNear(rt.y, p.y, 1e-9, "roundtrip y");
		ExpectNear(rt.z, p.z, 1e-9, "roundtrip z");
	}
	for (double deg : {-179.5, -90.0, -12.345, 0.0, 45.0, 135.25, 179.5}) {
		const double rt_deg = FAethervaleCoords::WireYawToUnrealDeg(FAethervaleCoords::UnrealDegToWireYaw(deg));
		ExpectNear(rt_deg, deg, 1e-9, "yaw roundtrip deg");
	}
}

void TestHeightmapGoldenSamples(const std::string& r16_path) {
	using namespace aethervale;

	FHeightmapSampler sampler;
	Expect(sampler.LoadFromR16File(r16_path), "loaded zone_1_heightmap.r16 from " + r16_path);
	if (!sampler.IsLoaded()) {
		return;
	}

	struct GoldenSample {
		const char* label;
		double x;
		double z;
		double y;
	};
	const GoldenSample samples[14] = {
		{"origin_camp", 0.0, 0.0, 0.0},
		{"training_dummy", 8.0, -8.0, 0.0},
		{"camp_blend_edge", 16.0, 0.0, 0.624},
		{"pond_center", -22.0, 8.0, -1.283},
		{"pond_bank_east", -12.0, 6.0, -0.003},
		{"timber_wolf_1", 20.0, -20.0, 6.8},
		{"timber_wolf_2", -22.0, -18.0, 3.986},
		{"timber_wolf_3", 15.0, 24.0, 2.543},
		{"wild_boar_1", -28.0, 22.0, 2.918},
		{"wild_boar_2", 32.0, -30.0, 9.54},
		{"valley_rim_north", 0.0, -88.0, 6.079},
		{"valley_corner_ne", 95.0, -95.0, 23.479},
		{"subtexel_mid", 14.35, -19.72, 6.1336},
		{"subtexel_pond_slope", -17.6, 11.25, -1.1477},
	};

	for (const GoldenSample& gs : samples) {
		const double got = sampler.HeightAtWireMeters(gs.x, gs.z);
		ExpectNear(got, gs.y, 0.002, std::string("golden sample ") + gs.label);

		const UnrealVec3 ue = FAethervaleCoords::WireToUnrealPos({gs.x, gs.y, gs.z});
		const double got_ue_z = sampler.HeightAtUnrealCm(ue.x, ue.y);
		ExpectNear(got_ue_z, ue.z, 0.2, std::string("UE cm golden sample ") + gs.label);
	}
}

void TestProtocolV5() {
	using namespace aethervale;

	Expect(FProtocolV5::PROTOCOL_VERSION == 12, "PROTOCOL_VERSION == 12");
	const std::string hello = FProtocolV5::MakeHello();
	Expect(hello.find("\"type\":\"Hello\"") != std::string::npos, "Hello type");
	Expect(hello.find("\"protocol_version\":12") != std::string::npos, "Hello protocol_version 12");
	Expect(FProtocolV5::ExtractMessageType(hello) == "Hello", "ExtractMessageType(Hello)");

	const std::string login = FProtocolV5::MakeAuthLogin("hero@example.com", "p@ss\"word\\123");
	Expect(login.find("p@ss\\\"word\\\\123") != std::string::npos, "JSON escaping in AuthLogin");

	const std::string loot = FProtocolV5::MakeLootPickup(2000001);
	Expect(loot == "{\"type\":\"LootPickup\",\"zone_epoch\":0,\"loot_id\":2000001}", "LootPickup JSON");
	Expect(FProtocolV5::MakeItemEquip(3) == "{\"type\":\"ItemEquip\",\"zone_epoch\":0,\"bag_slot\":3}", "ItemEquip JSON");
	Expect(FProtocolV5::MakeItemUnequip("weapon") == "{\"type\":\"ItemUnequip\",\"zone_epoch\":0,\"equip_slot\":\"weapon\"}", "ItemUnequip JSON");
	Expect(FProtocolV5::MakeItemUse(0) == "{\"type\":\"ItemUse\",\"zone_epoch\":0,\"bag_slot\":0}", "ItemUse JSON");
	Expect(FProtocolV5::MakeItemDrop(15) == "{\"type\":\"ItemDrop\",\"zone_epoch\":0,\"bag_slot\":15}", "ItemDrop JSON");
	Expect(FProtocolV5::MakeTargetSelect(std::nullopt) == "{\"type\":\"TargetSelect\",\"zone_epoch\":0,\"target_id\":null}", "TargetSelect clear emits null");
	Expect(FProtocolV5::MakeTargetSelect(42) == "{\"type\":\"TargetSelect\",\"zone_epoch\":0,\"target_id\":42}", "TargetSelect entity emits id");
	Expect(FProtocolV5::MakeAbilityUse("mend") == "{\"type\":\"AbilityUse\",\"zone_epoch\":0,\"ability_id\":\"mend\",\"target_id\":null}", "AbilityUse self-cast emits null target_id");
	Expect(FProtocolV5::MakeAbilityUse("firebolt", 99) == "{\"type\":\"AbilityUse\",\"zone_epoch\":0,\"ability_id\":\"firebolt\",\"target_id\":99}", "AbilityUse targeted emits id");

	// Framing roundtrip + mid-frame split across TCP chunks
	const auto f1 = FProtocolV5::EncodeFrame(hello);
	const auto f2 = FProtocolV5::EncodeFrame(loot);
	Expect(f1.has_value() && f2.has_value(), "EncodeFrame succeeds");
	if (f1 && f2) {
		std::vector<uint8_t> combined = *f1;
		combined.insert(combined.end(), f2->begin(), f2->end());

		const size_t split = f1->size() + 5;
		std::vector<uint8_t> rx(combined.begin(), combined.begin() + static_cast<std::ptrdiff_t>(split));
		const FFrameDecodeResult r1 = FProtocolV5::DecodeFrames(rx);
		Expect(r1.error.empty(), "chunk 1 no error");
		Expect(r1.payloads.size() == 1 && r1.payloads[0] == hello, "chunk 1 decoded Hello");
		Expect(rx.size() == 5, "chunk 1 retained 5 trailing bytes");

		rx.insert(rx.end(), combined.begin() + static_cast<std::ptrdiff_t>(split), combined.end());
		const FFrameDecodeResult r2 = FProtocolV5::DecodeFrames(rx);
		Expect(r2.error.empty(), "chunk 2 no error");
		Expect(r2.payloads.size() == 1 && r2.payloads[0] == loot, "chunk 2 decoded LootPickup");
		Expect(rx.empty(), "buffer drained cleanly");
	}

	// Oversized frame rejection
	std::vector<uint8_t> oversized = {0x00, 0x01, 0x00, 0x01}; // 65537 > 65536
	const FFrameDecodeResult ro = FProtocolV5::DecodeFrames(oversized);
	Expect(ro.error == "frame_too_large", "oversized frame rejected");
}

void TestItemCatalog() {
	using namespace aethervale;

	Expect(FItemCatalog::AllItems().size() == 33, "33 canonical items (13 Zone 1 + 11 Zone 2 + 3 harvestables + 6 crafted)");
	Expect(FItemCatalog::BAG_CAPACITY == 16, "bag capacity == 16");

	const FItemDef* sword = FItemCatalog::Lookup("iron_broadsword");
	Expect(sword != nullptr && sword->CanEquipBy(ECharacterClass::Warrior), "warrior equips iron_broadsword");
	Expect(sword != nullptr && !sword->CanEquipBy(ECharacterClass::Mage), "mage cannot equip iron_broadsword");

	const FItemDef* hammer = FItemCatalog::Lookup("sunsteel_warhammer");
	Expect(hammer != nullptr && hammer->CanEquipBy(ECharacterClass::Cleric) && hammer->bonus_armor == 2, "cleric equips sunsteel_warhammer");

	const FItemDef* mana = FItemCatalog::Lookup("minor_mana_draught");
	Expect(mana != nullptr && mana->CanUseBy(ECharacterClass::Mage) && mana->CanUseBy(ECharacterClass::Cleric), "mana users can drink mana draught");
	Expect(mana != nullptr && !mana->CanUseBy(ECharacterClass::Warrior), "warrior cannot drink mana draught");

	const FItemDef* charm = FItemCatalog::Lookup("aether_charm");
	Expect(charm != nullptr && charm->rarity == EItemRarity::Rare && charm->CanEquipBy(ECharacterClass::Warrior), "aether_charm is universal rare trinket");

	const FEquipmentLoadout loadout{"direwolf_fang_blade", "boarhide_helm", "wolfhide_jerkin", "aether_charm"};
	const FEquipmentBonuses bonuses = FItemCatalog::ComputeBonuses(loadout);
	Expect(bonuses.bonus_hp == (15 + 18 + 20 + 15), "derived bonus_hp == 68");
	Expect(bonuses.bonus_power == (8 + 0 + 0 + 5), "derived bonus_power == 13");
	Expect(bonuses.bonus_armor == (0 + 3 + 2 + 2), "derived bonus_armor == 7");
}


void TestMovementAndInterpolation(const std::string& r16_path) {
	using namespace aethervale;

	FHeightmapSampler sampler;
	Expect(sampler.LoadFromR16File(r16_path), "movement test loaded heightmap");

	// Forward run at yaw=0 moves along -Z at 7.0 m/s * 0.05s = -0.35 m/tick
	const FMoveStepResult s1 = FMovementSim::StepMovement({0.0, 0.0, 0.0}, 0.0, 1, 0, true, 0.05, &sampler);
	ExpectNear(s1.position.x, 0.0, 1e-9, "forward step X == 0");
	ExpectNear(s1.position.z, -0.35, 1e-9, "forward step Z == -0.35");
	ExpectNear(s1.speed, 7.0, 1e-9, "forward run speed == 7.0");

	// Backpedal speed == 4.5 m/s
	const FMoveStepResult sb = FMovementSim::StepMovement({0.0, 0.0, 0.0}, 0.0, -1, 0, true, 0.05, &sampler);
	ExpectNear(sb.position.z, 0.225, 1e-9, "backpedal Z == +0.225");

	// Zone bounds clamping at +/-100 m
	const WireVec3 clamped = FMovementSim::ClampToZone({150.0, 0.0, -150.0});
	ExpectNear(clamped.x, 100.0, 1e-9, "clamp max X");
	ExpectNear(clamped.z, -100.0, 1e-9, "clamp min Z");

	// Predictor + reconciliation replay
	FMovementPredictor pred;
	pred.Reset({0.0, 0.0, 0.0}, 0.0);
	for (uint32_t seq = 1; seq <= 4; ++seq) {
		pred.ApplyLocalInput({seq, 1, 0, 0, 0.0, true, 0.05}, &sampler);
	}
	const FReconcileResult rec = pred.Reconcile(2, {0.0, 0.0, -0.70}, 0.0, &sampler);
	Expect(rec.replayed_inputs == 2, "replayed 2 unacked inputs");
	ExpectNear(rec.error_meters, 0.0, 1e-6, "exact ack gives 0 error");
	ExpectNear(rec.position.z, -1.40, 1e-6, "predicted z == -1.40");

	// Remote interpolator 100 ms buffer + yaw wraparound
	FRemoteInterpolator interp(0.10);
	interp.PushSnapshot(1.00, {0.0, 0.0, 0.0}, 3.0);
	interp.PushSnapshot(1.10, {10.0, 2.0, -4.0}, -3.0);
	const auto pose = interp.Sample(1.15);
	Expect(pose.has_value(), "interp sample present");
	if (pose) {
		ExpectNear(pose->position.x, 5.0, 1e-6, "interp midpoint X");
		ExpectNear(pose->position.y, 1.0, 1e-6, "interp midpoint Y");
		ExpectNear(pose->position.z, -2.0, 1e-6, "interp midpoint Z");
		// Shortest angle between +3.0 and -3.0 passes through +/-pi
		Expect(std::fabs(pose->yaw_rad) > 3.1, "interp yaw takes shortest path across pi");
	}
}


void TestCombatState() {
	using namespace aethervale;
	// Canonical 4 abilities per class
	const auto warrior = GetClassAbilities("warrior");
	const auto mage = GetClassAbilities("mage");
	const auto cleric = GetClassAbilities("cleric");
	Expect(warrior.size() == 4 && warrior[0].id == "heroic_strike", "warrior abilities");
	Expect(mage.size() == 4 && mage[0].id == "fireball", "mage abilities");
	Expect(cleric.size() == 4 && cleric[0].id == "smite", "cleric abilities");

	// Server-tick cooldown & GCD tracking
	FCooldownTracker cd;
	cd.RecordCooldown("heroic_strike", 130, 120);
	Expect(!cd.IsReady("heroic_strike", 100), "heroic_strike on CD at tick 100");
	ExpectNear(cd.GetRemainingSeconds("heroic_strike", 100, 20.0), 1.5, 1e-6, "heroic_strike 1.5s remaining");
	ExpectNear(cd.GetRemainingSeconds("whirlwind", 100, 20.0), 1.0, 1e-6, "whirlwind respects 1.0s GCD");
	Expect(cd.IsReady("whirlwind", 120), "whirlwind ready at tick 120");
	Expect(cd.IsReady("heroic_strike", 130), "heroic_strike ready at tick 130");

	// Deterministic Tab-target cycling (closest alive hostile NPC first, then cycle)
	const std::vector<FTargetCandidate> candidates = {
		{10, {2.0, 0.0, 0.0}, false, true},   // dead NPC (skip)
		{11, {3.0, 0.0, 0.0}, true, false},   // friendly player (skip)
		{12, {12.0, 0.0, 0.0}, true, true},   // farther alive NPC
		{13, {5.0, 0.0, 0.0}, true, true},    // closest alive NPC
		{14, {50.0, 0.0, 0.0}, true, true},   // out of range (skip)
	};
	const auto t1 = FTargetSelector::SelectNextTarget({0.0, 0.0, 0.0}, candidates, std::nullopt, 35.0);
	Expect(t1.has_value() && *t1 == 13, "first Tab picks closest alive hostile NPC (13)");
	const auto t2 = FTargetSelector::SelectNextTarget({0.0, 0.0, 0.0}, candidates, t1, 35.0);
	Expect(t2.has_value() && *t2 == 12, "second Tab cycles to next NPC (12)");
	const auto t3 = FTargetSelector::SelectNextTarget({0.0, 0.0, 0.0}, candidates, t2, 35.0);
	Expect(t3.has_value() && *t3 == 13, "third Tab wraps back to 13");
}


void TestTiledHeightmapAndWorldPartition(const std::string& r16_path) {
	using namespace aethervale;

	// Derive protocol/terrain/zone_1_tiles.json from the passed r16_path directory.
	const size_t sep = r16_path.find_last_of("/\\");
	const std::string dir = (sep == std::string::npos) ? "." : r16_path.substr(0, sep);
	const std::string manifest_path = dir + "/zone_1_tiles.json";

	FHeightmapSampler single;
	Expect(single.LoadFromR16File(r16_path), "single sampler load for tiled parity");

	FTiledHeightmap tiled;
	std::string err;
	Expect(tiled.LoadFromManifestFile(manifest_path, &err), "load zone_1_tiles.json manifest");
	Expect(tiled.TileCount() == 1, "zone_1_tiles.json has 1 tile");
	Expect(tiled.FindTile(0, 0) != nullptr, "tile (0,0) exists");
	ExpectNear(tiled.CellSpanMeters(), 255.0, 1e-6, "tile cell span is 255.0 m");

	// Exact <= 0.002 m parity with single-tile sampler across sample points.
	const std::pair<double, double> probes[] = {
		{0.0, 0.0}, {-22.0, 8.0}, {12.5, -18.25}, {-64.0, 48.0}, {90.0, 90.0}, {-128.0, -128.0}
	};
	for (const auto& [wx, wz] : probes) {
		const double h_single = single.HeightAtWireMeters(wx, wz);
		const double h_tiled = tiled.HeightAtWireMeters(wx, wz);
		ExpectNear(h_tiled, h_single, 0.002, "tiled (0,0) matches single heightmap <= 0.002 m");
	}

	// World Partition streaming cell & HLOD range checks.
	const auto [c0x, c0z] = tiled.WorldToCellCoord(0.0, 0.0);
	Expect(c0x == 0 && c0z == 0, "origin (0,0) maps to cell (0,0)");
	const auto [c1x, c1z] = tiled.WorldToCellCoord(130.0, 0.0);
	Expect(c1x == 1 && c1z == 0, "wx=130.0 maps to cell (1,0)");
	Expect(tiled.IsCellInStreamingRange(0, 0, 0.0, 0.0), "cell (0,0) in streaming range from origin");
	Expect(!tiled.ShouldUseHlod(0, 0, 0.0, 0.0), "cell (0,0) does not use HLOD from origin");
	Expect(!tiled.IsCellInStreamingRange(3, 0, 0.0, 0.0), "cell (3,0) outside streaming range");
	Expect(tiled.ShouldUseHlod(3, 0, 0.0, 0.0), "cell (3,0) uses HLOD at far view");

	// Synthetic 2x1 multi-tile seam parity test (pass + fail).
	TerrainTileManifest m2;
	m2.schema_version = 1;
	m2.zone_id = 99;
	m2.tile_samples = 4;
	m2.vertex_spacing = 1.0;
	m2.min_height = 0.0;
	m2.height_scale = 0.01;
	m2.origin_x = 0.0;
	m2.origin_z = 0.0;
	m2.tiles = {
		{0, 0, "t00.r16", ""},
		{1, 0, "t10.r16", ""}
	};
	auto make_tile = [](int32_t cx) {
		std::vector<uint16_t> s(16, 0);
		for (uint32_t gz = 0; gz < 4; ++gz) {
			for (uint32_t gx = 0; gx < 4; ++gx) {
				const uint32_t global_x = static_cast<uint32_t>(cx) * 3 + gx;
				s[gz * 4 + gx] = static_cast<uint16_t>(100 + global_x * 10 + gz * 5);
			}
		}
		return s;
	};

	FTiledHeightmap good_multi;
	Expect(good_multi.LoadFromManifestAndTiles(m2, {make_tile(0), make_tile(1)}, &err), "2x1 matching seam loads");
	Expect(good_multi.ValidateSeams().seams_checked == 1, "2x1 checked 1 seam");
	// Continuous height across x = 3.0 seam (shared column: global_x=3, gz=1 -> 135 * 0.01 = 1.35 m).
	ExpectNear(good_multi.HeightAtWireMeters(3.0, 1.0), 1.35, 1e-6, "exact height on shared seam");
	ExpectNear(good_multi.HeightAtWireMeters(3.5, 1.0), 1.40, 1e-6, "continuous height across seam into tile (1,0)");

	auto bad_t10 = make_tile(1);
	bad_t10[2 * 4 + 0] += 1; // corrupt shared west edge
	FTiledHeightmap bad_multi;
	Expect(!bad_multi.LoadFromManifestAndTiles(m2, {make_tile(0), bad_t10}, &err), "2x1 mismatched seam rejected");
}


void TestLocalMovementSmoother(const std::string& r16_path) {
	using namespace aethervale;

	FHeightmapSampler hm;
	Expect(hm.LoadFromR16File(r16_path), "smoother test heightmap loads");

	FMovementPredictor pred;
	const WireVec3 start{0.0, hm.HeightAtWireMeters(0.0, 0.0), 0.0};
	pred.Reset(start, 0.0);

	FLocalMovementSmoother smoother;
	smoother.Reset(start);

	// 1. Constant-velocity 60 FPS continuity across multiple 20 Hz simulation steps
	const double frame_dt = 1.0 / 60.0;
	double acc = FMovementSim::TICK_DT; // primed on idle -> moving transition
	uint32_t seq = 0;
	WireVec3 prev_vis = smoother.SampleVisualPosition(&hm);

	for (int frame = 0; frame < 18; ++frame) {
		acc += frame_dt;
		int steps = 0;
		while (acc >= FMovementSim::TICK_DT) {
			acc -= FMovementSim::TICK_DT;
			++steps;
			++seq;
			FMoveInputCmd cmd;
			cmd.seq = seq;
			cmd.forward = 1;
			cmd.run = true;
			cmd.yaw_rad = 0.0;
			cmd.dt = FMovementSim::TICK_DT;
			pred.ApplyLocalInput(cmd, &hm);
			smoother.OnSimulationStep(pred.Position());
		}
		if (steps > 0) {
			smoother.SyncStepRemainderAndDecay(acc, frame_dt);
		} else {
			smoother.AdvanceRenderFrame(frame_dt);
		}
		const WireVec3 vis = smoother.SampleVisualPosition(&hm);
		const double step_dz = prev_vis.z - vis.z; // moving along -Z at 7.0 m/s
		const double expected_dz = FMovementSim::RUN_SPEED * frame_dt;
		ExpectNear(step_dz, expected_dz, 1e-4, "60 FPS frame moves at exact 7.0 m/s with zero 20 Hz stutter");
		prev_vis = vis;
	}

	// 2. Mid-tick key release smoothly finishes gliding to exact predicted position
	for (int frame = 0; frame < 4; ++frame) {
		smoother.AdvanceRenderFrame(frame_dt);
	}
	const WireVec3 settled = smoother.SampleVisualPosition(&hm);
	ExpectNear(settled.z, pred.Position().z, 1e-6, "mid-tick release glides cleanly to exact predicted Z");
	Expect(!smoother.IsInterpolating(), "smoother stops interpolating after finishing final tick");

	// 3. Small server reconciliation (e.g. 0.35 m jitter) causes zero single-frame visual jump and decays smoothly
	const WireVec3 before_rec = smoother.SampleVisualPosition(&hm);
	const WireVec3 server_corrected{pred.Position().x, pred.Position().y, pred.Position().z + 0.35};
	smoother.OnReconcile(server_corrected, &hm);
	const WireVec3 right_after_rec = smoother.SampleVisualPosition(&hm);
	ExpectNear(right_after_rec.z, before_rec.z, 1e-6, "reconciliation absorbs 35 cm discrepancy with zero single-frame snap");
	Expect(std::fabs(smoother.VisualErrorOffset().z) > 0.30, "visual error offset captures reconciliation delta");

	for (int frame = 0; frame < 30; ++frame) {
		smoother.AdvanceRenderFrame(frame_dt);
	}
	const WireVec3 after_decay = smoother.SampleVisualPosition(&hm);
	ExpectNear(after_decay.z, server_corrected.z, 0.005, "visual error offset decays smoothly to server position within 0.5 s");

	// 4. Large teleport (> 3.0 m) snaps immediately instead of sliding across the zone
	const WireVec3 teleport_pos{15.0, hm.HeightAtWireMeters(15.0, -15.0), -15.0};
	smoother.OnReconcile(teleport_pos, &hm);
	const WireVec3 after_tp = smoother.SampleVisualPosition(&hm);
	ExpectNear(after_tp.x, teleport_pos.x, 1e-6, "large teleport snaps X immediately");
	ExpectNear(after_tp.z, teleport_pos.z, 1e-6, "large teleport snaps Z immediately");
}

void TestIndoorCamera() {
	using namespace aethervale;
	const FInteriorBounds room{{ -10.0, 0.05, -8.0 }, { 10.0, 5.8, 8.0 }};
	const FInteriorBounds safe = indoor_camera::SafeBounds(room);
	ExpectNear(indoor_camera::MaxHeight(room), 5.6, 1e-9, "indoor camera stays below ceiling");
	const WireVec3 center{0.0, 2.08, 0.0};
	ExpectNear(indoor_camera::ClampLength(safe, center, {1.0, 0.0, 0.0}, 6.0), 6.0, 1e-9,
		"unobstructed indoor camera keeps its length");
	ExpectNear(indoor_camera::ClampLength(safe, center, {1.0, 0.0, 0.0}, 14.0), 9.8, 1e-9,
		"indoor camera stops before wall");
	ExpectNear(indoor_camera::ClampLength(safe, center, {0.0, 1.0, 0.0}, 14.0), 3.52, 1e-9,
		"indoor camera stops before ceiling");

	bool allInside = true;
	const double coords[] = {-10.6, -10.0, -9.9, 0.0, 9.9, 10.0, 10.6};
	for (double x : coords) {
		for (int yaw = 0; yaw < 16; ++yaw) {
			for (double vertical : {-0.3, 0.0, 0.4, 0.95}) {
				const double angle = yaw * FAethervaleCoords::kPi / 8.0;
				const double horizontal = std::sqrt(1.0 - vertical * vertical);
				const WireVec3 dir{horizontal * std::cos(angle), vertical, horizontal * std::sin(angle)};
				const WireVec3 origin{x, 2.08, 1.0};
				const double len = indoor_camera::ClampLength(safe, origin, dir, 14.0);
				const WireVec3 end = indoor_camera::Advance(origin, dir, len);
				allInside = allInside && len >= 0.0 && len <= 14.0
					&& safe.Contains(indoor_camera::Constrain(safe, origin, end), 1e-8);
				if (safe.Contains(origin)) {
					allInside = allInside && safe.Contains(end, 1e-8);
				}
			}
		}
	}
	Expect(allInside, "indoor camera clamp contains every sampled camera position");
	const WireVec3 corrected = indoor_camera::Constrain(safe, center, {0.0, 9.0, 12.0});
	Expect(safe.Contains(corrected, 1e-8), "lagged camera is corrected into the interior");
}

} // namespace


// ---------------------------------------------------------------------------
// Side quest 21C (ADR-0021): Ranger Lyra client core logic
// ---------------------------------------------------------------------------

static void TestNpcInteractionM191() {
	using namespace aethervale::interaction;
	// E with a targeted friendly NPC in range -> interact.
	Expect(DecideKeyInteract(true, true, 2.0) == EInteractDecision::Interact, "m19.1 interact: E, targeted friendly NPC in range");
	Expect(DecideKeyInteract(true, true, 5.0) == EInteractDecision::Interact, "m19.1 interact: E, exactly 5.0 m is in range");
	// E with a targeted friendly NPC out of range -> too far away.
	Expect(DecideKeyInteract(true, true, 5.01) == EInteractDecision::TooFarAway, "m19.1 interact: E, targeted friendly NPC out of range");
	Expect(DecideKeyInteract(true, true, 30.0) == EInteractDecision::TooFarAway, "m19.1 interact: E, targeted friendly NPC far away");
	// E with no target, even standing next to an NPC -> no NPC interaction (no proximity interact).
	Expect(DecideKeyInteract(false, false, 0.5) == EInteractDecision::None, "m19.1 interact: E, no target near NPC does nothing to NPCs");
	// E with a non-friendly target (mob, player, guard) -> no interaction.
	Expect(DecideKeyInteract(true, false, 1.0) == EInteractDecision::None, "m19.1 interact: E, non-friendly target does not interact");

	// Right-click on a friendly NPC.
	Expect(DecideRightClickInteract(true, 3.0) == EInteractDecision::Interact, "m19.1 interact: right-click friendly NPC in range");
	Expect(DecideRightClickInteract(true, 7.5) == EInteractDecision::TooFarAway, "m19.1 interact: right-click friendly NPC out of range");
	Expect(DecideRightClickInteract(false, 1.0) == EInteractDecision::None, "m19.1 interact: right-click elsewhere is not an interaction");

	// Click vs camera drag.
	Expect(IsRightClickNotDrag(100.0, 100.0, 104.0, 106.0), "m19.1 interact: right-click within 8 px is a click");
	Expect(IsRightClickNotDrag(100.0, 100.0, 108.0, 100.0), "m19.1 interact: right-click exactly 8 px is a click");
	Expect(!IsRightClickNotDrag(100.0, 100.0, 109.0, 100.0), "m19.1 interact: right-click drag over 8 px steers the camera");

	// Walking close no longer shows the NPC prompt.
	Expect(!ShouldShowFriendlyNpcProximityPrompt(true), "m19.1 interact: no proximity prompt near a friendly NPC");

	// World objects (Architect's M19.1 ruling): right-click or targeted E, each with its own range.
	Expect(DecideObjectInteract(true, true, 2.0, 2.5) == EInteractDecision::Interact, "m19.1 interact: targeted seat in range");
	Expect(DecideObjectInteract(true, true, 2.5, 2.5) == EInteractDecision::Interact, "m19.1 interact: seat exactly at 2.5 m");
	Expect(DecideObjectInteract(true, true, 2.6, 2.5) == EInteractDecision::TooFarAway, "m19.1 interact: targeted seat out of range");
	Expect(DecideObjectInteract(true, true, 3.0, 3.0) == EInteractDecision::Interact, "m19.1 interact: gate at 3.0 m");
	Expect(DecideObjectInteract(true, true, 3.5, 3.0) == EInteractDecision::TooFarAway, "m19.1 interact: gate out of range");
	Expect(DecideObjectInteract(true, true, 4.0, 4.0) == EInteractDecision::Interact, "m19.1 interact: crafting station at 4.0 m");
	Expect(DecideObjectInteract(true, true, 4.2, 4.0) == EInteractDecision::TooFarAway, "m19.1 interact: crafting station out of range");
	Expect(DecideObjectInteract(true, false, 1.0, 2.5) == EInteractDecision::None, "m19.1 interact: unusable object (occupied seat, depleted node) is not used");
	Expect(DecideObjectInteract(false, true, 1.0, 2.5) == EInteractDecision::None, "m19.1 interact: no targeted object -> no object interaction");
	// Wire coordinates are Y-up: planar distance uses X and Z.
	Expect(std::fabs(PlanarDistanceXZ(0.0, 0.0, 3.0, 4.0) - 5.0) < 1e-9, "m19.1 interact: planar X/Z distance");

	// Architect's ruling: E with nothing targeted never interacts; it only focuses.
	{
		FKeyPressInput Untargeted;
		Untargeted.bUsableWithinFocusRange = true;
		Expect(DecideKeyPress(Untargeted) == EKeyPressAction::FocusNearest, "m19.1 interact: untargeted E near a usable thing focuses it, never interacts");
		Expect(DecideKeyPress(Untargeted) != EKeyPressAction::Interact, "m19.1 interact: untargeted E never interacts");
		FKeyPressInput UntargetedNothing;
		Expect(DecideKeyPress(UntargetedNothing) == EKeyPressAction::Nothing, "m19.1 interact: untargeted E with nothing nearby does nothing");
		// Loot drops and portals are part of the nearest-usable search, so an untargeted press near one only selects it.
		UntargetedNothing.bUsableWithinFocusRange = true;
		Expect(DecideKeyPress(UntargetedNothing) == EKeyPressAction::FocusNearest, "m19.1 interact: untargeted E near loot or a portal only selects it");
		// F behaves exactly like E and uses the same decision: an untargeted F never interacts.
		FKeyPressInput UntargetedF;
		UntargetedF.bUsableWithinFocusRange = true;
		Expect(DecideKeyPress(UntargetedF) == EKeyPressAction::FocusNearest, "m19.1 interact: untargeted F only selects, never interacts");
		Expect(DecideKeyPress(UntargetedF) != EKeyPressAction::Interact, "m19.1 interact: untargeted F never interacts");
		FKeyPressInput SecondF;
		SecondF.bHasTarget = true;
		SecondF.bTargetUsable = true;
		SecondF.TargetDistanceMeters = 2.0;
		SecondF.TargetRangeMeters = 2.5;
		Expect(DecideKeyPress(SecondF) == EKeyPressAction::Interact, "m19.1 interact: second F uses the focused seat in range");

		// Second E: the focus made it the current target, so E now interacts if in range.
		FKeyPressInput Second;
		Second.bHasTarget = true;
		Second.bTargetUsable = true;
		Second.TargetDistanceMeters = 3.0;
		Second.TargetRangeMeters = kNpcInteractRangeMeters;
		Expect(DecideKeyPress(Second) == EKeyPressAction::Interact, "m19.1 interact: second E interacts with the focused target in range");
		Second.TargetDistanceMeters = 7.0;
		Expect(DecideKeyPress(Second) == EKeyPressAction::TooFarAway, "m19.1 interact: E with a target out of range shows too far away");
		Second.bTargetUsable = false;
		Second.TargetDistanceMeters = 1.0;
		Second.bUsableWithinFocusRange = true;
		Expect(DecideKeyPress(Second) == EKeyPressAction::Nothing, "m19.1 interact: E with a non-usable target does nothing and does not refocus");
		// Focus can pick an object up to 5 m away whose own range is smaller; the second E then reports too far.
		FKeyPressInput Seat;
		Seat.bHasTarget = true;
		Seat.bTargetUsable = true;
		Seat.TargetDistanceMeters = 4.0;
		Seat.TargetRangeMeters = 2.5;
		Expect(DecideKeyPress(Seat) == EKeyPressAction::TooFarAway, "m19.1 interact: second E on a focused seat beyond 2.5 m shows too far away");
	}
	// Prompts show only for the selected thing and always name [E].
	{
		const char* Actions[] = { "[E] Sit on Sanctuary Bench", "Loot #1: 5g, 1 item(s)", "Enter Runestone Portal -> Ashenwood Hollow", "Talk to Captain Aldric" };
		for (const char* Action : Actions) {
			Expect(BuildSelectedPrompt(false, true, Action).empty(), "m19.1 interact: no prompt for a nearby untargeted thing");
			const std::string Shown = BuildSelectedPrompt(true, true, Action);
			Expect(Shown.rfind("[E] ", 0) == 0 && Shown.find("[E] [E]") == std::string::npos, "m19.1 interact: selected thing shows an [E] prompt");
			Expect(BuildSelectedPrompt(true, false, Action).empty(), "m19.1 interact: selected unusable thing shows no prompt");
		}
		Expect(BuildSelectedPrompt(false, true, "[E] Sit on Sanctuary Bench").empty(), "m19.1 interact: no prompt for a nearby untargeted object");
		Expect(BuildSelectedPrompt(true, true, "[E] Sit on Sanctuary Bench") == "[E] Sit on Sanctuary Bench", "m19.1 interact: selected object prompt shows [E]");

		FKeyPressInput Loot;
		Loot.bHasTarget = true;
		Loot.bTargetUsable = true;
		Loot.TargetRangeMeters = kLootPickupRangeMeters;
		Loot.TargetDistanceMeters = PlanarDistanceXZ(0.0, 0.0, 0.0, 5.5);
		Expect(DecideKeyPress(Loot) == EKeyPressAction::TooFarAway, "m19.1 interact: loot 5.5 m away along Z is out of the server's 5 m range");
		Loot.TargetDistanceMeters = PlanarDistanceXZ(0.0, 0.0, 0.0, 5.0);
		Expect(DecideKeyPress(Loot) == EKeyPressAction::Interact, "m19.1 interact: loot exactly 5 m away along Z is in range");
	}
}

static void TestNpcTalkGestureM191() {
	using namespace aethervale::npctalk;
	FNpcTalkInputs In;
	Expect(EvaluateTalkState(In) == ENpcTalkState::Idle, "m19.1 talk: nobody engaged -> idle");
	Expect(!ShouldPlayTalkingLoop(EvaluateTalkState(In)), "m19.1 talk: idle does not play talking loop");

	In.bDialogInteraction = true;
	Expect(EvaluateTalkState(In) == ENpcTalkState::Talking, "m19.1 talk: quest/vendor dialog open -> talking");
	In = FNpcTalkInputs{};
	In.bLyraAwaitingReply = true;
	Expect(EvaluateTalkState(In) == ENpcTalkState::Talking, "m19.1 talk: Lyra waiting for reply -> talking");
	In = FNpcTalkInputs{};
	In.bLyraBubbleVisible = true;
	Expect(EvaluateTalkState(In) == ENpcTalkState::Talking, "m19.1 talk: Lyra reply bubble -> talking");
	In = FNpcTalkInputs{};
	In.bLyraVoicePlaying = true;
	Expect(EvaluateTalkState(In) == ENpcTalkState::Talking, "m19.1 talk: Lyra voice playing -> talking");

	// Sequence: idle -> engaged -> idle again.
	In = FNpcTalkInputs{};
	Expect(EvaluateTalkState(In) == ENpcTalkState::Idle, "m19.1 talk: sequence starts idle");
	In.bDialogInteraction = true;
	Expect(EvaluateTalkState(In) == ENpcTalkState::Talking, "m19.1 talk: sequence engaged");
	In.bDialogInteraction = false;
	Expect(EvaluateTalkState(In) == ENpcTalkState::Idle, "m19.1 talk: sequence returns to idle after dialog closes");

	FTalkFacingTransition T = ComputeFacingTransition(false, true, false);
	Expect(T.bBeginFacing && !T.bEndFacing, "m19.1 talk: Lyra conversation start begins facing");
	T = ComputeFacingTransition(true, true, false);
	Expect(!T.bBeginFacing && !T.bEndFacing, "m19.1 talk: ongoing conversation keeps facing");
	T = ComputeFacingTransition(true, false, false);
	Expect(!T.bBeginFacing && T.bEndFacing, "m19.1 talk: conversation end returns to home facing");
	T = ComputeFacingTransition(false, true, true);
	Expect(!T.bBeginFacing, "m19.1 talk: dialog interaction already owns facing");
	T = ComputeFacingTransition(true, false, true);
	Expect(!T.bEndFacing, "m19.1 talk: dialog still open keeps facing when /talk ends");

	// Aldric, Mara and Bram engage through quest/vendor dialogs.
	{
		FNpcTalkInputs Dialog;
		Expect(DecideNpcFacing(IsEngagedWithLocalPlayer(Dialog), false, false) == EFacingAction::None,
			"m19.1 talk: idle non-Lyra NPC keeps home facing");
		Dialog.bDialogInteraction = true;
		Expect(DecideNpcFacing(IsEngagedWithLocalPlayer(Dialog), false, false) == EFacingAction::Begin,
			"m19.1 talk: non-Lyra NPC starts facing the player when its dialog opens");
		Expect(DecideNpcFacing(IsEngagedWithLocalPlayer(Dialog), true, true) == EFacingAction::Update,
			"m19.1 talk: non-Lyra NPC keeps facing the player during the dialog");
		Dialog.bDialogInteraction = false;
		Expect(DecideNpcFacing(IsEngagedWithLocalPlayer(Dialog), true, true) == EFacingAction::End,
			"m19.1 talk: non-Lyra NPC turns back after the dialog closes");
	}

	Expect(!IsWithinTalkRange(10.0, 26.0, 10.0, 20.0), "m19.1 talk: dx=0, dz=6 is out of Lyra's talk range");
	Expect(!IsWithinTalkRange(10.0, 14.0, 10.0, 20.0), "m19.1 talk: dx=0, dz=-6 is out of Lyra's talk range");
	Expect(IsWithinTalkRange(10.0, 25.0, 10.0, 20.0), "m19.1 talk: dx=0, dz=5 is within Lyra's talk range");
	Expect(IsWithinTalkRange(13.0, 24.0, 10.0, 20.0), "m19.1 talk: dx=3, dz=4 is within Lyra's talk range");
}

static void TestLyraNpcCore() {
	using namespace aethervale::lyra;
	Expect(IsTalkCommand("/talk hello"), "lyra: /talk is a talk command");
	Expect(IsTalkCommand("  /LYRA hello"), "lyra: /lyra alias, case-insensitive");
	Expect(!IsTalkCommand("/talkative"), "lyra: /talkative is not /talk");
	Expect(!IsTalkCommand("hello /talk"), "lyra: /talk must lead");

	const std::string Body200(200, 'a');
	Expect(ClampChatInput("/talk " + std::string(300, 'b')).size() == 206, "lyra: /talk text clamped to 200 chars, prefix kept");
	Expect(ClampChatInput("/lyra " + std::string(300, 'b')).size() == 206, "lyra: /lyra alias text clamped to 200 chars");
	Expect(ClampChatInput("/talk " + std::string(200, 'b')).size() == 206, "lyra: 200-char /talk text kept");
	Expect(ClampChatInput(std::string(300, 'c')) == std::string(300, 'c'), "lyra: normal chat is not clamped");
	Expect(!ParseTalk("/talk " + Body200).bTooLong && ParseTalk("/talk " + Body200 + "x").bTooLong, "lyra: message over 200 chars flagged; client still lets the server answer");
	Expect(!ParseTalk("/talk hello").bTooLong && ParseTalk("/talk hello").Message == "hello", "lyra: parse message");
	Expect(ParseTalk("/talk").bEmpty, "lyra: bare /talk is empty");

	// utterance ids above 2^53 stay exact
	FNpcVoiceChunk C;
	const std::string Json = "{\"type\":\"NpcVoice\",\"npc_entity_id\":1000100,\"utterance_id\":9007199254740993,\"codec\":\"pcm16\",\"sample_rate\":24000,\"chunk_index\":0,\"final\":true,\"audio_b64\":\"AQD//w==\"}";
	Expect(DecodeNpcVoiceChunk(Json, C) == EVoiceDecode::Ok, "lyra: decode NpcVoice");
	Expect(C.utterance_id == 9007199254740993ULL, "lyra: 64-bit utterance_id exact");
	Expect(C.codec == EVoiceCodec::Pcm16 && C.final_chunk && C.chunk_index == 0, "lyra: codec/final/index");
	Expect(C.audio.size() == 4 && C.audio[0] == 1 && C.audio[1] == 0 && C.audio[2] == 0xFF && C.audio[3] == 0xFF, "lyra: base64 pcm bytes");
	Expect(DecodeNpcVoiceChunk("{\"type\":\"ChatBroadcast\"}", C) == EVoiceDecode::NotNpcVoice, "lyra: other messages ignored");
	const std::string Big(12000, 'A');
	Expect(DecodeNpcVoiceChunk("{\"type\":\"NpcVoice\",\"npc_entity_id\":1000100,\"utterance_id\":1,\"chunk_index\":0,\"codec\":\"pcm16\",\"sample_rate\":24000,\"final\":true,\"audio_b64\":\"" + Big + "\"}", C) == EVoiceDecode::TooLarge, "lyra: chunk over 8 KiB rejected");
	Expect(DecodeNpcVoiceChunk("{\"type\":\"NpcVoice\",\"npc_entity_id\":1000100,\"utterance_id\":1,\"chunk_index\":0,\"codec\":\"mp3\",\"sample_rate\":24000,\"final\":true,\"audio_b64\":\"AAA=\"}", C) == EVoiceDecode::UnknownCodec, "lyra: unknown codec rejected");
	Expect(DecodeNpcVoiceChunk("{\"type\":\"NpcVoice\",\"npc_entity_id\":1000100,\"utterance_id\":1,\"chunk_index\":0,\"codec\":\"pcm16\",\"sample_rate\":48000,\"final\":true,\"audio_b64\":\"AAA=\"}", C) == EVoiceDecode::UnsupportedSampleRate, "lyra: sample_rate other than 24000 rejected");
	{
		// Exactly 8,192 decoded bytes is allowed; 8,194 is over NPC_VOICE_MAX_CHUNK_BYTES.
		std::vector<std::uint8_t> Ok(NPC_VOICE_MAX_CHUNK_BYTES, 0), Over(NPC_VOICE_MAX_CHUNK_BYTES + 2, 0);
		auto B64 = [](const std::vector<std::uint8_t>& B) {
			static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
			std::string O;
			for (std::size_t I = 0; I < B.size(); I += 3) {
				std::uint32_t V = B[I] << 16;
				if (I + 1 < B.size()) V |= B[I + 1] << 8;
				if (I + 2 < B.size()) V |= B[I + 2];
				O += T[(V >> 18) & 63]; O += T[(V >> 12) & 63];
				O += I + 1 < B.size() ? T[(V >> 6) & 63] : '=';
				O += I + 2 < B.size() ? T[V & 63] : '=';
			}
			return O;
		};
		const std::string Pre = "{\"type\":\"NpcVoice\",\"npc_entity_id\":1000100,\"utterance_id\":1,\"chunk_index\":0,\"codec\":\"pcm16\",\"sample_rate\":24000,\"final\":true,\"audio_b64\":\"";
		Expect(DecodeNpcVoiceChunk(Pre + B64(Ok) + "\"}", C) == EVoiceDecode::Ok && C.audio.size() == 8192, "lyra: 8,192-byte chunk accepted");
		Expect(DecodeNpcVoiceChunk(Pre + B64(Over) + "\"}", C) == EVoiceDecode::TooLarge, "lyra: 8,194-byte chunk rejected");
	}

	// assembly out of order
	auto Mk = [](int Idx, bool Fin, std::uint8_t V) {
		FNpcVoiceChunk K;
		K.utterance_id = 7;
		K.codec = EVoiceCodec::Pcm16;
		K.chunk_index = Idx;
		K.final_chunk = Fin;
		K.audio = {V, 0, V, 0};
		return K;
	};
	FVoiceAssembler A;
	A.Begin(7, EVoiceCodec::Pcm16, 24000);
	A.Add(Mk(2, true, 3));
	A.Add(Mk(0, false, 1));
	std::vector<std::int16_t> Pcm;
	A.DrainReady(Pcm);
	Expect(Pcm.size() == 2 && Pcm[0] == 1, "lyra: chunk 0 decoded, waits for gap at 1");
	Expect(!A.IsComplete(), "lyra: not complete while chunk 1 missing");
	A.Add(Mk(1, false, 2));
	A.DrainReady(Pcm);
	Expect(Pcm.size() == 6 && Pcm[2] == 2 && Pcm[4] == 3, "lyra: reordered by chunk_index");
	Expect(A.IsComplete(), "lyra: complete after final chunk drained");
	Expect(A.Add(Mk(1, false, 2)) == FVoiceAssembler::EAdd::Duplicate, "lyra: duplicate chunk ignored");

	// conversation
	FLyraConversation Conv;
	std::vector<FChatOut> Lines;
	Conv.OnTalkSent(0.0, false, Lines);
	Expect(Lines.empty(), "lyra: no local thinking line; server sends its own");
	FChatOut Out;
	bool Repl = false;
	Expect(Conv.OnChatBroadcast(0.5, "npc", 1000100, "Ranger Lyra", "Lyra is thinking\u2026", false, 0, Out, Repl) && !Out.Line.empty() && Out.Kind == EChatKind::Thinking, "lyra: server thinking line shown as NPC line");
	Expect(Conv.OnChatBroadcast(1.5, "npc", 1000100, "Ranger Lyra", "Well met, ranger.", true, 7, Out, Repl), "lyra: reply consumed");
	Expect(Repl, "lyra: reply replaces thinking line");
	Expect(Out.Line == "[NPC] Ranger Lyra says: Well met, ranger.", "lyra: NPC reply line format");
	Expect(Conv.AcceptsAudioFor(7) && !Conv.AcceptsAudioFor(8), "lyra: audio linked by utterance_id");
	Expect(Conv.IsBubbleVisible(), "lyra: bubble shown for reply");
	bool Stop = false, Hide = false;
	Conv.Tick(5.4, 2.0, true, false, false, Stop, Hide);
	Expect(Conv.AcceptsAudioFor(7), "lyra: first-chunk wait lasts at least 4.0 s");
	Conv.Tick(5.6, 2.0, true, false, false, Stop, Hide);
	Expect(!Conv.AcceptsAudioFor(7), "lyra: audio whose first chunk never arrived is given up after 4 s");
	{
		// Once the first chunk arrived, the 4 s first-chunk wait no longer applies.
		FLyraConversation Late;
		FChatOut O; bool R = false; bool S2 = false, H2 = false;
		Late.OnChatBroadcast(0.0, "npc", 1000100, "Ranger Lyra", "Late audio.", true, 12, O, R);
		Late.MarkFirstChunkReceived();
		Late.Tick(6.0, 2.0, true, false, false, S2, H2);
		Expect(Late.AcceptsAudioFor(12), "lyra: first chunk received keeps the utterance past 4 s");
	}
	Expect(std::fabs(PlanarDistanceXZ(0.0, 0.0, 3.0, 4.0) - 5.0) < 1e-9, "lyra: planar distance uses X and Z");
	Expect(Conv.GetReplyText() == "Well met, ranger.", "lyra: text stays when audio never arrives");
	Conv.Tick(30.0, 2.0, true, false, false, Stop, Hide);
	Expect(!Conv.IsBubbleVisible(), "lyra: bubble expires with text length");

	FLyraConversation Far;
	Lines.clear();
	Far.OnTalkSent(0.0, true, Lines);
	Expect(Lines.size() == 1 && Lines[0].Kind == EChatKind::Hint, "lyra: local hint when farther than 5 m");

	FLyraConversation Walk;
	Walk.OnChatBroadcast(0.0, "npc", 1000100, "Ranger Lyra", "Stay close.", true, 9, Out, Repl);
	Walk.MarkAudioStarted();
	Walk.Tick(0.5, 7.0, true, true, false, Stop, Hide);
	Expect(Stop && !Walk.IsBubbleVisible(), "lyra: walking away stops audio and hides bubble");
	Expect(Walk.GetReplyText() == "Stay close.", "lyra: text stays after walking away");
	Expect(!Walk.OnChatBroadcast(1.0, "zone", 5, "Bob", "hi", false, 0, Out, Repl), "lyra: zone chat not consumed");

	// Client behavior rule 3: end timeout is kVoiceEndTimeoutSec (2.0 s) from the last chunk that moved playback forward.
	Expect(kVoiceEndTimeoutSec == 2.0, "lyra: kVoiceEndTimeoutSec is 2.0");
	Expect(!IsVoiceEndTimedOut(2.9, 1.0, false), "lyra: no end timeout before 2.0 s");
	Expect(IsVoiceEndTimedOut(3.0, 1.0, false), "lyra: end timeout at 2.0 s after the last forward chunk");
	Expect(!IsVoiceEndTimedOut(10.0, 1.0, true), "lyra: completed utterance never times out");

	// Jitter buffer: start after NPC_VOICE_JITTER_CHUNKS (2) contiguous chunks, or the final chunk if shorter.
	{
		FVoiceAssembler J;
		J.Begin(7, EVoiceCodec::Pcm16, 24000);
		Expect(!J.ShouldStart(), "lyra: jitter: nothing received, no start");
		J.Add(Mk(0, false, 1));
		Expect(!J.ShouldStart(), "lyra: jitter: one chunk is not enough");
		J.Add(Mk(1, false, 2));
		Expect(J.ShouldStart(), "lyra: jitter: two chunks start playback");
		FVoiceAssembler Short;
		Short.Begin(7, EVoiceCodec::Pcm16, 24000);
		Short.Add(Mk(0, true, 1));
		Expect(Short.ShouldStart(), "lyra: jitter: single final chunk starts playback");
		FVoiceAssembler Gap;
		Gap.Begin(7, EVoiceCodec::Pcm16, 24000);
		Gap.Add(Mk(1, false, 1));
		Gap.Add(Mk(2, true, 2));
		Expect(!Gap.ShouldStart(), "lyra: jitter: chunks behind a gap at 0 do not start playback");
	}

	// Codec change partway through fails the utterance.
	{
		FVoiceAssembler Cc;
		Cc.Begin(7, EVoiceCodec::Pcm16, 24000);
		Cc.Add(Mk(0, false, 1));
		FNpcVoiceChunk Opus = Mk(1, true, 2);
		Opus.codec = EVoiceCodec::Opus;
		Expect(Cc.Add(Opus) == FVoiceAssembler::EAdd::Rejected && Cc.HasFailed(), "lyra: codec change fails the utterance");
	}

	// Memory: at most 16 chunks buffered ahead of the next index to play.
	{
		FVoiceAssembler M;
		M.Begin(7, EVoiceCodec::Pcm16, 24000);
		for (int K = 1; K <= 16; ++K) { M.Add(Mk(K, false, 1)); }
		Expect(!M.HasFailed(), "lyra: 16 chunks ahead of the gap buffered");
		M.Add(Mk(17, false, 1));
		Expect(M.HasFailed(), "lyra: 17th chunk ahead of the gap fails the utterance");
	}

	// Trim before the 200-character cap, like the server.
	Expect(ClampChatInput("/talk " + std::string(200, 'a') + "   ").size() == 209, "lyra: trailing spaces not counted toward the 200 cap");

	// A reply after the 8 s thinking timeout still replaces the thinking line.
	{
		FLyraConversation Late;
		std::vector<FChatOut> L;
		Late.OnTalkSent(0.0, false, L);
		FChatOut O;
		bool R = false;
		Late.OnChatBroadcast(1.0, "npc", 1000100, "Ranger Lyra", "Lyra is thinking\u2026", false, 0, O, R);
		bool S1 = false, H1 = false;
		Late.Tick(9.5, 2.0, true, false, false, S1, H1);
		Late.OnChatBroadcast(10.0, "npc", 1000100, "Ranger Lyra", "Sorry for the wait.", false, 0, O, R);
		Expect(R, "lyra: late reply still replaces the thinking line");
	}
}

void TestCharacterEnterRetry() {
	using aethervale::ECharacterRejectDecision;
	using aethervale::FCharacterEnterRetry;

	{
		FCharacterEnterRetry r;
		r.Begin(7);
		const double expected[] = {1000.0, 1500.0, 2250.0, 3000.0, 3000.0};
		for (int i = 0; i < 5; ++i) {
			Expect(r.OnReject("enter_world", "character_saving", std::nullopt, true) == ECharacterRejectDecision::Retry,
				"character retry: schedules each of five retries");
			ExpectNear(r.RemainingMs(), expected[i], 0.001, "character retry: default delay and backoff");
			Expect(!r.Advance(expected[i] - 1.0, true).has_value(), "character retry: waits for the full delay");
			const auto id = r.Advance(1.0, true);
			Expect(id.has_value() && *id == 7, "character retry: resends the same character");
			Expect(!r.Advance(10.0, true).has_value(), "character retry: sends a scheduled retry only once");
		}
		Expect(r.OnReject("enter_world", "character_saving", 1000.0, true) == ECharacterRejectDecision::Exhausted,
			"character retry: stops after five retries");
		Expect(!r.IsPending() && !r.Advance(10000.0, true).has_value(), "character retry: no sixth retry");

		r.Begin(8);
		Expect(r.OnReject("enter_world", "character_saving", 400.0, true) == ECharacterRejectDecision::Retry,
			"character retry: manual request resets the budget");
		ExpectNear(r.RemainingMs(), 400.0, 0.001, "character retry: honors server delay");
	}
	{
		FCharacterEnterRetry r;
		r.Begin(7);
		r.OnReject("enter_world", "character_saving", 4294967295.0, true);
		ExpectNear(r.RemainingMs(), 3000.0, 0.001, "character retry: caps a large server delay");
		for (const double bad : {-1.0, 1.5, 4294967296.0, std::numeric_limits<double>::quiet_NaN()}) {
			FCharacterEnterRetry b;
			b.Begin(7);
			b.OnReject("enter_world", "character_saving", bad, true);
			ExpectNear(b.RemainingMs(), 1000.0, 0.001, "character retry: invalid delay falls back to default");
		}
	}
	{
		FCharacterEnterRetry r;
		r.Begin(7);
		r.OnReject("enter_world", "character_saving", 1000.0, true);
		Expect(r.Cancel(), "character retry: cancel reports an active retry");
		Expect(!r.IsPending() && !r.Advance(5000.0, true).has_value(), "character retry: cancelled retry is not sent");

		r.Begin(7);
		r.Cancel();
		Expect(r.OnReject("enter_world", "character_saving", 1000.0, true) == ECharacterRejectDecision::Ignored,
			"character retry: late rejection after cancellation does not restart retries");

		r.Begin(7);
		r.OnReject("enter_world", "character_saving", 1000.0, true);
		Expect(!r.Advance(5000.0, false).has_value() && !r.IsPending(),
			"character retry: never sends on a dead connection");
		Expect(r.OnReject("enter_world", "character_saving", 1000.0, false) == ECharacterRejectDecision::Ignored,
			"character retry: disconnected rejection does not schedule");
	}
	{
		FCharacterEnterRetry r;
		r.Begin(7);
		r.Begin(7);
		r.Begin(8);
		Expect(r.OnReject("enter_world", "character_saving", 100.0, true) == ECharacterRejectDecision::Ignored,
			"character retry: earlier overlapping saving rejection is ignored");
		Expect(r.OnReject("create", "name_taken", std::nullopt, true) == ECharacterRejectDecision::Other,
			"character retry: create rejection does not consume an enter-world response");
		Expect(r.OutstandingCount() == 2, "character retry: two enter-world responses remain");
		Expect(r.OnReject("enter_world", "zone_full", std::nullopt, true) == ECharacterRejectDecision::Ignored,
			"character retry: earlier rejection for the same character is distinguished by sequence");
		Expect(!r.IsPending() && r.RetryCount() == 0 && r.Character() == 8,
			"character retry: stale rejections preserve the latest attempt");
		Expect(r.OnReject("enter_world", "account_already_logged_in", 1000.0, true) == ECharacterRejectDecision::Other,
			"character retry: account_already_logged_in does not schedule a retry");
		Expect(!r.IsPending() && !r.Advance(10000.0, true).has_value(),
			"character retry: account_already_logged_in sends nothing");

		r.Begin(7);
		r.Begin(8);
		Expect(r.OnReject("enter_world", "character_saving", 100.0, true) == ECharacterRejectDecision::Ignored,
			"character retry: old request remains stale");
		Expect(r.OnReject("enter_world", "character_saving", 400.0, true) == ECharacterRejectDecision::Retry,
			"character retry: latest request schedules its retry");
		ExpectNear(r.RemainingMs(), 400.0, 0.001, "character retry: latest request uses its own delay");
		const auto first = r.Advance(400.0, true);
		Expect(first.has_value() && *first == 8, "character retry: only latest character is retried");
		r.Begin(9);
		Expect(r.OnReject("enter_world", "character_saving", 1000.0, true) == ECharacterRejectDecision::Ignored,
			"character retry: rejection of an earlier automatic retry is ignored");
		Expect(r.OnReject("enter_world", "character_saving", 1000.0, true) == ECharacterRejectDecision::Retry,
			"character retry: replacement request can retry");

		r.Begin(10);
		r.Begin(11);
		r.Cancel();
		Expect(r.OnReject("enter_world", "character_saving", 1000.0, true) == ECharacterRejectDecision::Ignored
			&& r.OnReject("enter_world", "character_saving", 1000.0, true) == ECharacterRejectDecision::Ignored,
			"character retry: all late saving rejections after cancellation are ignored");
		Expect(r.OutstandingCount() == 0, "character retry: cancelled responses drain the queue");

		r.Begin(12);
		r.Begin(13);
		r.ClearConnection();
		r.Begin(14);
		Expect(r.OnReject("enter_world", "character_saving", 1000.0, true) == ECharacterRejectDecision::Retry,
			"character retry: reconnect discards requests from the old connection");
		const auto last = r.Advance(1000.0, true);
		Expect(last.has_value() && *last == 14, "character retry: reconnected request keeps its character");
	}
	{
		FCharacterEnterRetry r;
		r.Begin(7);
		Expect(r.OnReject("enter_world", "zone_join_failed", std::nullopt, true) == ECharacterRejectDecision::JoinFailed,
			"character retry: zone join failure is terminal");
		Expect(!r.IsPending() && !r.Character().has_value() && !r.Advance(10000.0, true).has_value(),
			"character retry: zone join failure schedules no retry");

		r.Begin(7);
		r.OnReject("enter_world", "character_saving", 1000.0, true);
		Expect(r.IsPending(), "character retry: saving retry is pending before zone join failure");
		Expect(r.OnReject("enter_world", "zone_join_failed", 1000.0, true) == ECharacterRejectDecision::JoinFailed,
			"character retry: zone join failure remains terminal even with a delay");
		Expect(!r.IsPending() && r.RetryCount() == 0 && !r.Advance(10000.0, true).has_value(),
			"character retry: zone join failure cancels pending retry");
		Expect(r.OnReject("enter_world", "character_saving", 1000.0, true) == ECharacterRejectDecision::Ignored
			&& !r.IsPending(), "character retry: late saving rejection cannot restart after zone join failure");

		r.Begin(7);
		r.OnReject("enter_world", "character_saving", 1000.0, true);
		r.Advance(1000.0, true);
		Expect(r.OnReject("enter_world", "zone_join_failed", std::nullopt, true) == ECharacterRejectDecision::JoinFailed
			&& !r.IsPending(), "character retry: zone join failure on a retry stops retrying");

		r.Begin(7);
		r.Begin(8);
		Expect(r.OnReject("enter_world", "zone_join_failed", std::nullopt, true) == ECharacterRejectDecision::Ignored
			&& r.Character() == 8, "character retry: stale zone join failure preserves latest request");
		Expect(r.OnReject("create", "zone_join_failed", std::nullopt, true) == ECharacterRejectDecision::Other
			&& r.Character() == 8, "character retry: other actions do not become zone join failures");
	}
	{
		FCharacterEnterRetry r;
		r.Begin(7);
		Expect(r.OnReject("enter_world", "zone_full", std::nullopt, true) == ECharacterRejectDecision::Other,
			"character retry: other reasons keep existing behavior");
		Expect(!r.IsPending(), "character retry: other reason schedules nothing");

		r.Begin(7);
		Expect(r.OnReject("create", "character_saving", 1000.0, true) == ECharacterRejectDecision::Other,
			"character retry: other actions keep existing behavior");
		Expect(r.OnReject("enter_world", "character_saving", 1000.0, true) == ECharacterRejectDecision::Retry,
			"character retry: original enter-world attempt remains active");
		Expect(r.OnReject("enter_world", "already_in_world", std::nullopt, true) == ECharacterRejectDecision::Other,
			"character retry: terminal rejection is reported");
		Expect(!r.IsPending(), "character retry: terminal rejection cancels pending retry");
	}
}

void TestCharacterLoadFailed() {
	using aethervale::ECharacterRejectDecision;
	using aethervale::FCharacterEnterRetry;

	// New reason code and legacy generic error, across initial, retried and pending attempts.
	{
		for (int state = 0; state < 3; ++state) {
			FCharacterEnterRetry r;
			r.Begin(7);
			if (state == 1 || state == 2) {
				r.OnReject("enter_world", "character_saving", 1000.0, true);
				if (state == 1) {
					r.Advance(1000.0, true);
				}
			}
			const std::optional<double> delay =
				state == 2 ? std::optional<double>(1000.0) : std::nullopt;
			Expect(r.OnReject("enter_world", "character_load_failed", delay, true) == ECharacterRejectDecision::LoadFailed,
				"character load: reason code is a terminal load failure");
			Expect(!r.Character().has_value(), "character load: clears the pending character");
			Expect(!r.IsPending() && r.RetryCount() == 0 && !r.Advance(10000.0, true).has_value(),
				"character load: never retries");

			Expect(r.OnReject("enter_world", "character_saving", 1000.0, true) == ECharacterRejectDecision::Ignored,
				"character load: later saving rejection is ignored");
			for (int i = 0; i < 2; ++i) {
				Expect(r.OnReject("enter_world", "character_saving", std::nullopt, true) != ECharacterRejectDecision::Retry,
					"character load: repeated stray saving rejections do not retry");
			}
			Expect(!r.Character().has_value() && !r.IsPending() && !r.Advance(10000.0, true).has_value(),
				"character load: later saving rejections leave no retry");

			r.Begin(8);
			Expect(r.Character() == 8, "character load: manual entry starts a new attempt");
			Expect(r.OnReject("enter_world", "character_saving", 1000.0, true) == ECharacterRejectDecision::Retry,
				"character load: manual entry can retry normally");
		}

		FCharacterEnterRetry r;
		r.Begin(7);
		r.Begin(8);
		Expect(r.OnReject("enter_world", "character_load_failed", std::nullopt, true) == ECharacterRejectDecision::Ignored,
			"character load: stale load failure is ignored");
		Expect(r.Character() == 8 && r.OutstandingCount() == 1,
			"character load: stale failure preserves the latest request");

		Expect(r.OnReject("create", "character_load_failed", std::nullopt, true) == ECharacterRejectDecision::Other
			&& r.Character() == 8, "character load: other actions do not become load failures");
		Expect(r.OnReject("enter_world", "character_saving", 1000.0, true) == ECharacterRejectDecision::Retry
			&& r.Character() == 8, "character load: latest request still retries");
	}

	{
		FCharacterEnterRetry r;
		r.Begin(7);
		Expect(r.OnReject("enter_world", "zone_join_failed", 1000.0, true) == ECharacterRejectDecision::JoinFailed,
			"character load: zone join failure keeps its own decision");
		Expect(!r.Character().has_value() && !r.IsPending() && r.RetryCount() == 0,
			"character load: zone join failure still clears the attempt");
		Expect(r.OnReject("enter_world", "character_saving", 1000.0, true) == ECharacterRejectDecision::Ignored
			&& !r.IsPending(), "character load: zone join failure still ignores a later saving rejection");

		r.Begin(9);
		r.Cancel();
		Expect(r.OnReject("enter_world", "character_load_failed", std::nullopt, true) == ECharacterRejectDecision::LoadFailed,
			"character load: failure after cancellation still reports the load message");
		Expect(!r.Character().has_value() && !r.IsPending(),
			"character load: failure after cancellation schedules nothing");
	}
}


static void TestProtocolV12Core() {
	using namespace aethervale;

	// 1. Every gameplay command serializes top-level zone_epoch (including MoveInput and zone-scoped ChatSend).
	const uint64_t ep = 7;
	const std::vector<std::pair<const char*, std::string>> gameplay_cmds = {
		{"MoveInput", FProtocolV5::MakeMoveInput(42, 1, 0, 0, 0.5, true, ep)},
		{"TargetSelect", FProtocolV5::MakeTargetSelect(101, ep)},
		{"AbilityUse", FProtocolV5::MakeAbilityUse("firebolt", 101, ep)},
		{"LootPickup", FProtocolV5::MakeLootPickup(2001, ep)},
		{"EmoteSit", FProtocolV5::MakeEmoteSit(ep)},
		{"ItemEquip", FProtocolV5::MakeItemEquip(2, ep)},
		{"ItemUnequip", FProtocolV5::MakeItemUnequip("weapon", ep)},
		{"ItemUse", FProtocolV5::MakeItemUse(0, ep)},
		{"ItemDrop", FProtocolV5::MakeItemDrop(1, ep)},
		{"QuestAccept", FProtocolV5::MakeQuestAccept(1000006, "q1", ep)},
		{"QuestAbandon", FProtocolV5::MakeQuestAbandon("q1", ep)},
		{"QuestTurnIn", FProtocolV5::MakeQuestTurnIn(1000006, "q1", ep)},
		{"VendorCatalogRequest", FProtocolV5::MakeVendorCatalogRequest(1000007, ep)},
		{"VendorBuy", FProtocolV5::MakeVendorBuy(1000007, "minor_healing_potion", 1, "req-a", ep)},
		{"VendorSell", FProtocolV5::MakeVendorSell(1000007, 0, 1, "req-b", ep)},
		{"PortalUse", FProtocolV5::MakePortalUse("portal_z1_to_z2", ep)},
		{"WorldObjectInteract", FProtocolV5::MakeWorldObjectInteract(3000001, ep)},
		{"CraftRequest", FProtocolV5::MakeCraftRequest(3000008, "craft_minor_healing_potion", ep)},
		{"ChatSend(zone)", FProtocolV5::MakeChatSend("hi", "zone", ep)},
		{"ChatSend(say)", FProtocolV5::MakeChatSend("hi", "say", ep)},
		{"ChatSend(yell)", FProtocolV5::MakeChatSend("hi", "yell", ep)},
	};
	for (const auto& [label, json] : gameplay_cmds) {
		Expect(json.find("\"zone_epoch\":7") != std::string::npos,
			std::string("gameplay command serializes zone_epoch: ") + label);
	}

	// Account-level commands omit zone_epoch; ZoneTransferReady carries transfer_epoch.
	Expect(FProtocolV5::MakeChatSend("hi", "party", ep).find("zone_epoch") == std::string::npos,
		"party ChatSend omits zone_epoch");
	Expect(FProtocolV5::MakeChatSend("hi", "guild", ep).find("zone_epoch") == std::string::npos,
		"guild ChatSend omits zone_epoch");
	Expect(FProtocolV5::MakeZoneTransferReady(3) ==
		"{\"type\":\"ZoneTransferReady\",\"transfer_epoch\":3}", "MakeZoneTransferReady");

	// 2. ADR-0023 §8.4 classification & filtering tables.
	const char* zone_scoped[] = {
		"Spawn", "Despawn", "WorldSnapshot", "CombatEvent", "LootSpawn", "LootDespawn",
		"WorldObjectSync", "WorldObjectUpdate", "VendorCatalog", "NpcVoice"
	};
	for (const char* t : zone_scoped) {
		Expect(FProtocolV5::ClassifyServerMessageEpoch(t) == EServerMessageEpochClass::ZoneScoped,
			std::string("ZoneScoped class: ") + t);
		Expect(FProtocolV5::EvaluateServerMessageEpoch(t, 4, 4) == EEpochFilterAction::Accept,
			std::string("ZoneScoped current epoch accepted: ") + t);
		Expect(FProtocolV5::EvaluateServerMessageEpoch(t, 3, 4) == EEpochFilterAction::DropStale,
			std::string("ZoneScoped stale epoch dropped: ") + t);
		Expect(FProtocolV5::EvaluateServerMessageEpoch(t, std::nullopt, 4) == EEpochFilterAction::RejectMissingEpoch,
			std::string("ZoneScoped missing epoch rejected: ") + t);
	}

	// Mixed: EquipmentUpdate
	{
		FServerEpochContext own_ctx{};
		own_ctx.entity_id = 101;
		own_ctx.local_entity_id = 101;
		FServerEpochContext other_ctx{};
		other_ctx.entity_id = 202;
		other_ctx.local_entity_id = 101;

		Expect(FProtocolV5::EvaluateServerMessageEpoch("EquipmentUpdate", std::nullopt, 2, own_ctx) == EEpochFilterAction::Accept,
			"Own EquipmentUpdate without epoch accepted");
		Expect(FProtocolV5::EvaluateServerMessageEpoch("EquipmentUpdate", std::nullopt, 2, other_ctx) == EEpochFilterAction::RejectMissingEpoch,
			"Other EquipmentUpdate without epoch rejected");
		Expect(FProtocolV5::EvaluateServerMessageEpoch("EquipmentUpdate", 2, 2, other_ctx) == EEpochFilterAction::Accept,
			"Other EquipmentUpdate with current epoch accepted");
		Expect(FProtocolV5::EvaluateServerMessageEpoch("EquipmentUpdate", 1, 2, other_ctx) == EEpochFilterAction::DropStale,
			"Other EquipmentUpdate with stale epoch dropped");
	}

	// Mixed: ChatBroadcast
	for (const char* ch : {"say", "yell", "zone", "npc"}) {
		FServerEpochContext ctx{};
		ctx.chat_channel = ch;
		Expect(FProtocolV5::EvaluateServerMessageEpoch("ChatBroadcast", std::nullopt, 2, ctx) == EEpochFilterAction::RejectMissingEpoch,
			std::string("Zone ChatBroadcast without epoch rejected: ") + ch);
		Expect(FProtocolV5::EvaluateServerMessageEpoch("ChatBroadcast", 2, 2, ctx) == EEpochFilterAction::Accept,
			std::string("Zone ChatBroadcast with current epoch accepted: ") + ch);
		Expect(FProtocolV5::EvaluateServerMessageEpoch("ChatBroadcast", 1, 2, ctx) == EEpochFilterAction::DropStale,
			std::string("Zone ChatBroadcast with stale epoch dropped: ") + ch);
	}
	for (const char* ch : {"party", "guild", "system"}) {
		FServerEpochContext ctx{};
		ctx.chat_channel = ch;
		Expect(FProtocolV5::EvaluateServerMessageEpoch("ChatBroadcast", std::nullopt, 2, ctx) == EEpochFilterAction::Accept,
			std::string("Account ChatBroadcast without epoch accepted: ") + ch);
	}

	// Mixed: CraftRecipesSync and Error
	for (const char* t : {"CraftRecipesSync", "Error"}) {
		Expect(FProtocolV5::EvaluateServerMessageEpoch(t, std::nullopt, 2) == EEpochFilterAction::Accept,
			std::string("Mixed without epoch accepted: ") + t);
		Expect(FProtocolV5::EvaluateServerMessageEpoch(t, 2, 2) == EEpochFilterAction::Accept,
			std::string("Mixed with current epoch accepted: ") + t);
		Expect(FProtocolV5::EvaluateServerMessageEpoch(t, 1, 2) == EEpochFilterAction::DropStale,
			std::string("Mixed with stale epoch dropped: ") + t);
	}

	// Account-level: always accepted
	const char* account_msgs[] = {
		"HelloAck", "HelloReject", "AuthOk", "AuthReject", "AuthLoggedOut",
		"CharacterListOk", "CharacterCreated", "CharacterDeleted", "CharacterActionReject",
		"ReturnedToCharacterSelect", "Pong", "WorldTimeSync", "AbilityCooldown",
		"ProgressionUpdate", "InventorySync", "QuestSync", "CraftResult",
		"WhisperReceived", "PartyInviteReceived", "PartySync", "FriendListSync",
		"GuildInviteReceived", "GuildSync", "EconomyResult"
	};
	for (const char* t : account_msgs) {
		Expect(FProtocolV5::ClassifyServerMessageEpoch(t) == EServerMessageEpochClass::AccountLevel,
			std::string("AccountLevel class: ") + t);
		Expect(FProtocolV5::EvaluateServerMessageEpoch(t, std::nullopt, 5) == EEpochFilterAction::Accept,
			std::string("AccountLevel always accepted: ") + t);
	}

	// 3. Economy request_id uniqueness (survives relog) & retry reuse rules.
	{
		std::unordered_set<std::string> seen;
		for (int i = 0; i < 128; ++i) {
			const std::string id = FProtocolV5::GenerateEconomyRequestId();
			Expect(FProtocolV5::IsValidRequestId(id), "Generated request_id is valid");
			Expect(id.size() == 36, "Generated request_id is UUID length");
			Expect(seen.insert(id).second, "Generated request_id is unique");
		}

		FVendorRequestTracker tracker;
		const FVendorRequestKey buy1{EVendorActionKind::Buy, 1000200, "minor_healing_potion", 0, 2};
		const FVendorRequestKey buy2{EVendorActionKind::Buy, 1000200, "minor_healing_potion", 0, 3};
		const std::string id1 = tracker.AcquireRequestId(buy1);
		tracker.MarkRetryableFailure();
		const std::string id1_retry = tracker.AcquireRequestId(buy1);
		Expect(id1_retry == id1, "Identical retry reuses request_id");

		tracker.MarkRetryableFailure();
		const std::string id2 = tracker.AcquireRequestId(buy2);
		Expect(id2 != id1, "Changed payload gets a fresh request_id");

		tracker.Complete(id2);
		const std::string id2_again = tracker.AcquireRequestId(buy2);
		Expect(id2_again != id2, "Completed request gets a fresh request_id on next purchase");

		// Simulated relog: Clear() does not reset UUID generator.
		tracker.Clear();
		const std::string after_relog = tracker.AcquireRequestId(buy1);
		Expect(after_relog != id1 && after_relog != id2 && after_relog != id2_again,
			"Relog produces a non-colliding request_id");
	}

	// 4. Unresolved vendor requests survive disconnect and relog for the same character.
	{
		const FVendorRequestKey buy1{EVendorActionKind::Buy, 1000200, "minor_healing_potion", 0, 2};
		const FVendorRequestKey buy2{EVendorActionKind::Buy, 1000200, "minor_healing_potion", 0, 3};

		FVendorRequestTracker tracker;
		tracker.OnEnterWorld(7);
		const std::string id1 = tracker.AcquireRequestId(buy1);
		const std::string payload1 = FProtocolV5::MakeVendorBuy(1000200, "minor_healing_potion", 2, id1, 0);
		tracker.SetPayload(id1, payload1);
		Expect(tracker.AcquireRequestId(buy1) == id1, "identical re-issue while unresolved reuses request_id");

		tracker.MarkRetryableFailure(); // disconnect
		tracker.OnEnterWorld(7);        // reconnect as the same character
		Expect(tracker.RetryableRequestId() == id1, "disconnect keeps in-flight request retryable");
		Expect(tracker.Payload(id1) == payload1, "disconnect keeps the exact request payload");
		Expect(tracker.MostRecentRequest().has_value() && *tracker.MostRecentRequest() == buy1,
			"same character relog keeps the request");

		const std::string different = tracker.AcquireRequestId(buy2);
		Expect(different != id1, "different request after relog gets a new request_id");
		const std::string retry = tracker.AcquireRequestId(buy1);
		Expect(retry == id1, "identical buy after same-character relog reuses request_id");

		tracker.Complete("unrelated");
		tracker.Complete("");
		Expect(tracker.Size() == 2, "unmatched EconomyResult does not clear requests");
		tracker.Complete(id1);
		const std::string after_result = tracker.AcquireRequestId(buy1);
		Expect(after_result != id1, "identical buy after EconomyResult gets a new request_id");

		tracker.OnError("", "insufficient_gold");
		tracker.OnError("", "not_in_party");
		tracker.OnError("different-request", "sold_out");
		Expect(tracker.Size() == 2, "errors without a matching request_id leave all requests");
		tracker.OnError(after_result, "sold_out");
		Expect(tracker.Size() == 1 && tracker.InFlightRequestId() == different, "final error leaves other unresolved requests");

		const std::string before_switch = tracker.AcquireRequestId(buy1);
		tracker.MarkRetryableFailure();
		tracker.OnEnterWorld(8);
		Expect(tracker.Size() == 0, "different character clears unresolved requests");
		Expect(tracker.AcquireRequestId(buy1) != before_switch, "different character gets a new request_id");

		FVendorRequestTracker conflict;
		conflict.OnEnterWorld(7);
		const std::string conflict_buy = conflict.AcquireRequestId(buy1);
		conflict.SetPayload(conflict_buy, "buy payload");
		conflict.OnError("unknown-request", "economy_conflict");
		conflict.OnError("", "economy_conflict");
		Expect(conflict.Size() == 1 && conflict.InFlightRequestId() == conflict_buy
			&& conflict.RetryableRequestId().empty() && conflict.Payload(conflict_buy) == "buy payload",
			"non-matching economy_conflict changes nothing");
		const FVendorRequestKey conflict_sell{EVendorActionKind::Sell, 1000200, std::string(), 0, 1};
		const std::string conflict_sell_id = conflict.AcquireRequestId(conflict_sell);
		conflict.OnError(conflict_buy, "economy_conflict");
		Expect(conflict.Size() == 2 && conflict.RetryableRequestId() == conflict_buy
			&& conflict.InFlightRequestId() == conflict_sell_id && conflict.Payload(conflict_buy) == "buy payload",
			"matching economy_conflict keeps only that request retryable");
		Expect(conflict.AcquireRequestId(buy1) == conflict_buy, "retry after economy_conflict reuses request_id");
		Expect(conflict.InFlightRequestId() == conflict_buy && conflict.RetryableRequestId().empty(),
			"retry after economy_conflict is in flight again");

		FVendorRequestTracker selling;
		selling.OnEnterWorld(7);
		const FVendorRequestKey sell{EVendorActionKind::Sell, 1000200, std::string(), 0, 1};
		const std::string sell1 = selling.AcquireRequestId(sell);
		selling.MarkRetryableFailure();
		selling.OnError("", "not_in_party");
		selling.OnError("", "empty_slot");
		Expect(selling.Size() == 1, "error before resending does not clear a request retained across disconnect");
		selling.OnEnterWorld(7);
		Expect(selling.AcquireRequestId(sell) == sell1, "identical sell after relog reuses request_id");
		selling.OnError(sell1, "persistence_failed");
		Expect(selling.Size() == 1 && selling.RetryableRequestId() == sell1,
			"matching persistence_failed keeps the request retryable");
		Expect(selling.AcquireRequestId(sell) == sell1, "retry after persistence_failed reuses request_id");
		selling.OnError(sell1, "empty_slot");
		Expect(selling.Size() == 0, "final error for in-flight request clears it");
		Expect(selling.AcquireRequestId(sell) != sell1, "identical sell after final error gets a new request_id");
	}
}

void TestInventoryActionResolution() {
	using namespace aethervale;
	using K = EInventoryActionKind;

	FInventoryActionTracker t;
	const auto add = [&t](K kind, const std::string& id, const std::string& target = "") {
		FInventoryAction a;
		a.kind = kind;
		a.request_id = id;
		a.target = target;
		a.payload = id;
		a.base_payload = id;
		t.Track(a);
	};
	const auto error = [&t](std::string_view code, std::string_view id = "", std::string_view command = "") {
		t.OnServerResponse("Error");
		t.OnActionError(id, code, command);
	};

	const K inventory_kinds[] = { K::Loot, K::Equip, K::Unequip, K::Use, K::Drop, K::Harvest };
	for (K kind : inventory_kinds) {
		t.Clear();
		add(kind, "first");
		add(kind, "second");
		t.OnServerResponse("InventorySync");
		Expect(!t.Contains("first") && t.Contains("second") && t.Size() == 1,
			"InventorySync clears the oldest pending action of its command");
		t.OnServerResponse("InventorySync");
		Expect(t.Size() == 0, "Next InventorySync clears the remaining action");
		Expect(t.OnConflict("first", "ItemEquip") == EInventoryErrorDecision::Show && t.WaitingCount() == 0,
			"A resolved action is never retried");
	}

	t.Clear();
	add(K::Equip, "equip1");
	add(K::Drop, "drop1");
	add(K::Equip, "equip2");
	error("cannot_equip");
	Expect(!t.Contains("equip1") && t.Contains("drop1") && t.Contains("equip2"),
		"Uncorrelated error clears only the oldest action for the matching command");
	error("persistence_failed", "", "ItemEquip");
	Expect(!t.Contains("equip2") && t.Contains("drop1"), "Error command selects the oldest matching action");
	error("chat_too_long");
	error("insufficient_gold", "vendor-1");
	error("economy_conflict", "vendor-2");
	Expect(t.Contains("drop1") && t.Size() == 1, "Errors for other systems keep inventory actions");
	error("empty_slot");
	Expect(t.Size() == 0, "Final error clears the remaining drop");

	t.Clear();
	add(K::Use, "use1");
	add(K::Use, "use2");
	t.OnServerResponse("EconomyResult");
	t.OnServerResponse("InventorySync");
	t.OnServerResponse("EconomyResult");
	t.OnServerResponse("TradeClosed");
	t.OnServerResponse("InventorySync");
	Expect(t.Size() == 2, "Vendor and trade inventory updates do not resolve inventory actions");

	t.OnServerResponse("EconomyResult");
	t.OnServerResponse("Pong");
	Expect(t.OnConflict("use1", "ItemUse") == EInventoryErrorDecision::RetryScheduled, "First conflict schedules a retry");
	t.OnServerResponse("InventorySync");
	Expect(t.Contains("use1") && !t.Contains("use2") && t.WaitingCount() == 1,
		"Success resolves an in-flight action and preserves a waiting retry");

	t.Clear();
	add(K::Equip, "equip");
	add(K::Craft, "craft1", "recipe");
	add(K::Craft, "craft2", "recipe");
	t.OnServerResponse("CraftResult", true);
	t.OnServerResponse("InventorySync");
	Expect(!t.Contains("craft1") && t.Contains("craft2") && t.Contains("equip"),
		"Craft success clears one craft and its secondary inventory update clears nothing else");
	t.OnServerResponse("CraftResult", false);
	Expect(t.Contains("craft2"), "Failed craft waits for its accompanying error");
	t.OnServerResponse("Error");
	Expect(t.OnConflict("craft2", "CraftRequest") == EInventoryErrorDecision::RetryScheduled,
		"Craft conflict schedules a retry after the failed CraftResult");
	Expect(t.Contains("craft2"), "Craft retry remains after conflict");
	t.Clear();
	add(K::Equip, "equip");
	add(K::Craft, "craft");
	t.OnServerResponse("CraftResult", false);
	error("out_of_range");
	Expect(!t.Contains("craft") && t.Contains("equip"), "Craft error clears the craft action");

	t.Clear();
	add(K::Equip, "equip");
	add(K::QuestTurnIn, "quest1", "q1");
	add(K::QuestTurnIn, "quest2", "q2");
	t.OnServerResponse("ProgressionUpdate");
	t.OnServerResponse("InventorySync");
	t.OnServerResponse("QuestSync");
	t.OnQuestSync({ "q1", "q2" });
	Expect(t.Contains("equip") && !t.Contains("quest1") && t.Contains("quest2"),
		"Quest turn-in response sequence clears exactly one quest");
	t.OnServerResponse("QuestSync");
	t.OnQuestSync({});
	Expect(t.Contains("quest2"), "Unrelated quest progress keeps a pending turn-in");
	t.OnServerResponse("QuestSync");
	t.OnQuestSync({ "q2" });
	Expect(!t.Contains("quest2") && t.Contains("equip"), "Completed QuestSync clears its quest turn-in");
	error("quest_not_ready");
	Expect(t.Contains("equip"), "Quest error does not clear an equip");

	t.Clear();
	add(K::Loot, "loot1");
	add(K::Loot, "loot2");
	t.OnServerResponse("InventorySync");
	error("inventory_full");
	Expect(!t.Contains("loot1") && t.Contains("loot2"), "Partial loot and its error resolve only one pickup");
	t.OnServerResponse("LootDespawn");
	Expect(t.Contains("loot2"), "Broadcast loot despawn does not resolve another pickup");

	t.Clear();
	add(K::Drop, "unanswered");
	t.OnServerResponse("Pong");
	t.Advance(FInventoryActionTracker::RESPONSE_TIMEOUT_MS - 1.0, t.ScheduleSequence());
	Expect(t.Size() == 1, "Unanswered action remains before ten seconds");
	t.Advance(1.0, t.ScheduleSequence());
	Expect(t.Size() == 0, "Unanswered action still expires after ten seconds");
}

void TestInventoryConflictWording() {
	using aethervale::FInventoryActionTracker;
	struct FCase { const char* command; const char* message; };
	const FCase cases[] = {
		{ "LootPickup", "Couldn't pick up that loot, a save was still in progress. Try again." },
		{ "ItemEquip", "Couldn't equip that item, a save was still in progress. Try again." },
		{ "ItemUnequip", "Couldn't unequip that item, a save was still in progress. Try again." },
		{ "ItemUse", "Couldn't use that item, a save was still in progress. Try again." },
		{ "ItemDrop", "Couldn't drop that item, a save was still in progress. Try again." },
		{ "WorldObjectInteract", "Couldn't harvest that resource, a save was still in progress. Try again." },
		{ "CraftRequest", "Couldn't craft that item, a save was still in progress. Try again." },
		{ "QuestTurnIn", "Couldn't turn in that quest, a save was still in progress. Try again." },
		{ "VendorBuy", "The merchant was busy. Please try again." },
		{ "VendorSell", "The merchant was busy. Please try again." },
		{ "", "The merchant was busy. Please try again." }
	};
	for (const FCase& c : cases) {
		Expect(FInventoryActionTracker::EconomyConflictMessage(c.command) == c.message,
			std::string("Conflict wording for ") + c.command);
	}
}

void TestInventoryRetrySendFailure() {
	using namespace aethervale;
	FInventoryActionTracker t;
	for (int i = 1; i <= 3; ++i) {
		FInventoryAction a;
		a.kind = EInventoryActionKind::Use;
		a.request_id = "retry-" + std::to_string(i);
		a.payload = "payload-" + std::to_string(i);
		a.base_payload = a.payload;
		t.Track(a);
		Expect(t.OnConflict(a.request_id, "ItemUse") == EInventoryErrorDecision::RetryScheduled,
			"Retry is scheduled for send failure test");
	}
	const std::vector<FInventoryAction> due = t.Advance(FInventoryActionTracker::RETRY_DELAY_MS, t.ScheduleSequence());
	Expect(due.size() == 3, "Three retries are due in the same poll");

	std::vector<std::string> attempted;
	std::vector<std::string> sent;
	std::vector<std::string> failed;
	t.ProcessDueRetries(
		due,
		[](const FInventoryAction&) { return EInventoryRetryCheck::Send; },
		[&](const FInventoryAction& a) {
			attempted.push_back(a.payload);
			if (a.request_id == "retry-1") { return false; }
			sent.push_back(a.payload);
			return true;
		},
		[&](const FInventoryAction& a) { failed.push_back(a.request_id); });

	Expect(attempted == std::vector<std::string>{ "payload-1", "payload-2", "payload-3" },
		"Every due retry is attempted in order after a send failure");
	Expect(sent == std::vector<std::string>{ "payload-2", "payload-3" },
		"Remaining retries are still sent after one send failure");
	Expect(failed == std::vector<std::string>{ "retry-1" }, "Failed retry is reported as an error");
	Expect(!t.Contains("retry-1") && t.Contains("retry-2") && t.Contains("retry-3"),
		"Only the retry that failed to send is removed");

	int stopped = 0;
	t.ProcessDueRetries(
		due,
		[](const FInventoryAction&) { return EInventoryRetryCheck::Stop; },
		[&](const FInventoryAction&) { ++stopped; return true; },
		[&](const FInventoryAction&) { ++stopped; });
	Expect(stopped == 0, "A session change still stops pending retries");
}

int main(int argc, char** argv) {
	const std::string r16_path = (argc > 1) ? argv[1] : "protocol/terrain/zone_1_heightmap.r16";
	TestCharacterEnterRetry();
	TestCharacterLoadFailed();
	TestCoords();
	TestIndoorCamera();
	TestHeightmapGoldenSamples(r16_path);
	TestProtocolV5();
	TestInventoryActionResolution();
	TestInventoryConflictWording();
	TestInventoryRetrySendFailure();
	TestItemCatalog();
	TestMovementAndInterpolation(r16_path);
	TestLocalMovementSmoother(r16_path);
	TestCombatState();
	TestTiledHeightmapAndWorldPartition(r16_path);

	// Phase 14B: Protocol v0.7 PortalUse + Zone 2 Tier-2 ItemCatalog + Zone 2 heightmap parity
	Expect(aethervale::FProtocolV5::MakePortalUse("portal_z1_to_z2") ==
		"{\"type\":\"PortalUse\",\"zone_epoch\":0,\"portal_id\":\"portal_z1_to_z2\"}", "MakePortalUse z1->z2");
	Expect(aethervale::FProtocolV5::MakePortalUse("portal_z2_to_z1") ==
		"{\"type\":\"PortalUse\",\"zone_epoch\":0,\"portal_id\":\"portal_z2_to_z1\"}", "MakePortalUse z2->z1");
	{
		const char* z2_items[] = {
			"greater_healing_potion", "greater_mana_draught", "ashen_fang", "mossy_core", "basalt_shard",
			"ashen_greatsword", "hollow_oak_staff", "dawnbreaker_mace",
			"ashen_scale_cuirass", "basalt_warden_helm", "basalt_signet"
		};
		for (const char* id : z2_items) {
			const auto* spec = aethervale::FItemCatalog::Lookup(id);
			Expect(spec != nullptr, std::string("Zone 2 item exists: ") + id);
		}
	}
	{
		std::string z2_r16 = r16_path;
		const auto pos = z2_r16.rfind("zone_1_heightmap.r16");
		if (pos != std::string::npos) {
			z2_r16.replace(pos, std::string("zone_1_heightmap.r16").size(), "zone_2_heightmap.r16");
			aethervale::FHeightmapSampler z2_sampler;
			Expect(z2_sampler.LoadFromR16File(z2_r16), "Load zone_2_heightmap.r16");
			const double creek_y = z2_sampler.HeightAtWireMeters(-42.0, -12.0);
			const double sanctuary_y = z2_sampler.HeightAtWireMeters(0.0, 0.0);
			Expect(creek_y < -0.60, "Zone 2 mossy creek basin below water_level (-0.60)");
			Expect(sanctuary_y > -0.60, "Zone 2 sanctuary above water_level");
			std::string z2_manifest = z2_r16;
			z2_manifest.replace(pos, std::string("zone_2_heightmap.r16").size(), "zone_2_tiles.json");
			aethervale::FTiledHeightmap z2_tiled;
			std::string z2_err;
			Expect(z2_tiled.LoadFromManifestFile(z2_manifest, &z2_err), "Load zone_2_tiles.json");
			const double tiled_sanc = z2_tiled.HeightAtWireMeters(0.0, 0.0);
			Expect(std::abs(tiled_sanc - sanctuary_y) < 1e-3, "Zone 2 tiled heightmap matches r16 at sanctuary");
		}
	}

	// ---- Milestone 14 Phase 14C: audio model (ADR-0015 §2.4) ----
	{
		using namespace aethervale::audio;
		// Settings defaults, clamping, effective gains
		FAudioSettings s;
		Expect(s.master == 0.80 && !s.muted, "audio default settings");
		s.SetBus(EAudioBus::Music, 1.7);
		Expect(s.music == 1.0, "audio bus clamps above 1");
		s.SetBus(EAudioBus::Music, -3.0);
		Expect(s.music == 0.0, "audio bus clamps below 0");
		s.SetBus(EAudioBus::Sfx, 0.5);
		s.master = 0.5;
		ExpectNear(EffectiveBusGain(s, EAudioBus::Sfx), 0.25, 1e-9, "effective sfx gain = master * sfx");
		s.muted = true;
		Expect(EffectiveBusGain(s, EAudioBus::Sfx) == 0.0 && EffectiveBusGain(s, EAudioBus::Master) == 0.0, "mute zeroes all buses");

		// JSON round-trip
		FAudioSettings a;
		a.master = 0.35; a.music = 0.2; a.sfx = 0.9; a.ambient = 0.0; a.muted = true;
		const std::string json = SerializeAudioSettings(a);
		FAudioSettings b;
		Expect(ParseAudioSettings(json, b), "audio settings JSON parses");
		Expect(a == b, "audio settings JSON round-trip");
		FAudioSettings c;
		Expect(!ParseAudioSettings("{ \"master\": ", c), "truncated audio JSON rejected");
		Expect(c == FAudioSettings{}, "rejected JSON leaves defaults");
		FAudioSettings d;
		Expect(ParseAudioSettings("{\"master\": 2.5, \"music\": -4, \"unknown\": 3}", d), "tolerant audio JSON parses");
		Expect(d.master == 1.0, "audio JSON clamps master > 1");
		Expect(d.music == 0.0, "audio JSON clamps music < 0");
		Expect(d.sfx == FAudioSettings{}.sfx, "missing audio JSON keys keep defaults");

		// Bus names
		EAudioBus bus = EAudioBus::Master;
		Expect(ParseBusName("SFX", bus) && bus == EAudioBus::Sfx, "parse bus sfx");
		Expect(ParseBusName("Ambience", bus) && bus == EAudioBus::Ambient, "parse bus ambience alias");
		Expect(!ParseBusName("voice", bus), "unknown bus rejected");

		// Chat commands
		FAudioSettings cs;
		FAudioCommand cmd = ParseAudioCommand("/mute");
		Expect(cmd.kind == EAudioCommandKind::ToggleMute, "/mute toggles");
		ApplyAudioCommand(cmd, cs);
		Expect(cs.muted, "/mute mutes");
		ApplyAudioCommand(ParseAudioCommand("/MUTE"), cs);
		Expect(!cs.muted, "/mute again unmutes");
		ApplyAudioCommand(ParseAudioCommand("/mute on"), cs);
		Expect(cs.muted, "/mute on");
		ApplyAudioCommand(ParseAudioCommand("/mute off"), cs);
		Expect(!cs.muted, "/mute off");
		cmd = ParseAudioCommand("/volume music 35");
		Expect(cmd.kind == EAudioCommandKind::SetVolume && cmd.bus == EAudioBus::Music, "/volume music 35 parsed");
		ApplyAudioCommand(cmd, cs);
		ExpectNear(cs.music, 0.35, 1e-9, "/volume music 35 sets 0.35");
		ApplyAudioCommand(ParseAudioCommand("/volume ambient 250"), cs);
		Expect(cs.ambient == 1.0, "/volume clamps > 100");
		ApplyAudioCommand(ParseAudioCommand("/volume sfx -5"), cs);
		Expect(cs.sfx == 0.0, "/volume clamps < 0");
		ApplyAudioCommand(ParseAudioCommand("/volume 50"), cs);
		ExpectNear(cs.master, 0.5, 1e-9, "/volume 50 sets master");
		Expect(ParseAudioCommand("/volume").kind == EAudioCommandKind::ShowStatus, "/volume shows status");
		Expect(ParseAudioCommand("/volume voice 10").kind == EAudioCommandKind::UsageError, "/volume unknown bus usage error");
		Expect(ParseAudioCommand("/volume music loud").kind == EAudioCommandKind::UsageError, "/volume non-numeric usage error");
		Expect(ParseAudioCommand("/wave").kind == EAudioCommandKind::NotAudioCommand, "/wave is not an audio command");
		Expect(ParseAudioCommand("hello /mute").kind == EAudioCommandKind::NotAudioCommand, "audio command must lead");

		// Phase + track selection
		Expect(PhaseForHour(6.0) == EAudioPhase::Dawn, "06:00 dawn");
		Expect(PhaseForHour(12.0) == EAudioPhase::Day, "12:00 day");
		Expect(PhaseForHour(18.5) == EAudioPhase::Dusk, "18:30 dusk");
		Expect(PhaseForHour(23.0) == EAudioPhase::Night && PhaseForHour(2.0) == EAudioPhase::Night, "night wraps midnight");
		Expect(PhaseForHour(26.0) == EAudioPhase::Night, "hour wraps > 24");
		Expect(SelectMusicTrack(1, 12.0) == "music_zone1_day", "zone1 day music");
		Expect(SelectMusicTrack(1, 6.0) == "music_zone1_day", "zone1 dawn uses day music");
		Expect(SelectMusicTrack(1, 17.0) == "music_zone1_night", "zone1 dusk switches to night music");
		Expect(SelectMusicTrack(2, 3.0) == "music_zone2_night", "zone2 night music");
		Expect(SelectAmbientTrack(2, 9.0) == "ambient_zone2_day", "zone2 day ambient");
		Expect(SelectAmbientTrack(7, 22.0) == "ambient_zone1_night", "unknown zone falls back to zone 1");
		Expect(AllMusicAndAmbientTracks().size() == 8, "8 music/ambient tracks");

		// Crossfade
		FCrossfadeState xf;
		Expect(xf.SetTarget("music_zone1_day"), "first track target");
		Expect(!xf.IsCrossfading() && xf.CurrentGain() == 1.0, "first track starts at full gain");
		Expect(!xf.SetTarget("music_zone1_day"), "same target is no-op");
		Expect(xf.SetTarget("music_zone2_day"), "zone change retargets");
		Expect(xf.IsCrossfading() && xf.outgoing_track == "music_zone1_day", "outgoing track recorded");
		Expect(xf.duration >= kMinCrossfadeSeconds && xf.duration <= kMaxCrossfadeSeconds, "crossfade within 1.5-2.0 s");
		xf.Tick(xf.duration * 0.5);
		ExpectNear(xf.CurrentGain() * xf.CurrentGain() + xf.OutgoingGain() * xf.OutgoingGain(), 1.0, 1e-9, "equal-power crossfade");
		xf.Tick(xf.duration);
		Expect(!xf.IsCrossfading() && xf.CurrentGain() == 1.0 && xf.OutgoingGain() == 0.0, "crossfade completes");
		xf.SetTarget("music_zone2_night", 10.0);
		Expect(xf.duration == kMaxCrossfadeSeconds, "crossfade duration clamped to 2.0 s");

		// Combat SFX mapping
		FCombatSfxChoice cc = SelectCombatSfx("damage", "heroic_strike");
		Expect(cc.action == EAudioSfx::MeleeSwing && cc.impact == EAudioSfx::MeleeHit, "melee swing/hit");
		cc = SelectCombatSfx("damage", "fireball");
		Expect(cc.action == EAudioSfx::SpellFireballCast && cc.impact == EAudioSfx::SpellFireballImpact, "fireball cast/impact");
		cc = SelectCombatSfx("damage", "frost_nova");
		Expect(cc.action == EAudioSfx::SpellFrostNova, "frost nova");
		cc = SelectCombatSfx("damage", "arcane_barrage");
		Expect(cc.action == EAudioSfx::SpellArcaneCast && cc.impact == EAudioSfx::SpellArcaneImpact, "arcane barrage");
		cc = SelectCombatSfx("damage", "smite");
		Expect(cc.action == EAudioSfx::SpellSmite, "smite");
		cc = SelectCombatSfx("heal", "flash_heal");
		Expect(cc.action == EAudioSfx::SpellHeal, "heal");
		cc = SelectCombatSfx("death", "fireball");
		Expect(cc.action == EAudioSfx::None && cc.impact == EAudioSfx::None, "death has no combat sfx");
		Expect(AllSfx().size() == static_cast<size_t>(EAudioSfx::Count) - 1, "all sfx enumerated");
		for (EAudioSfx sfx : AllSfx()) {
			Expect(std::string(SfxName(sfx)).rfind("sfx_", 0) == 0, "sfx name prefix");
		}

		// Footstep cadence
		FFootstepCadence fc;
		int walk_steps = 0;
		for (int i = 0; i < 100; ++i) walk_steps += fc.Update(0.05, 2.5); // 5 s walking
		Expect(walk_steps >= 8 && walk_steps <= 11, "walk cadence ~0.52 s/step over 5 s (got " + std::to_string(walk_steps) + ")");
		Expect(!fc.LastStepWasRun(), "walk steps are walk");
		fc.Reset();
		int run_steps = 0;
		for (int i = 0; i < 100; ++i) run_steps += fc.Update(0.05, 7.0); // 5 s running
		Expect(run_steps >= 13 && run_steps <= 17, "run cadence ~0.33 s/step over 5 s (got " + std::to_string(run_steps) + ")");
		Expect(fc.LastStepWasRun(), "run steps are run");
		Expect(fc.Update(0.05, 0.0) == 0, "standing still makes no footsteps");

		{
		// Recorded footstep variants
		Expect(std::string(SfxName(EAudioSfx::FootstepWalk)) == "sfx_footstep_01", "walk uses recorded footstep");
		Expect(std::string(SfxName(EAudioSfx::FootstepRun)) == "sfx_footstep_01", "run uses recorded footstep");
		Expect(std::string(FootstepVariantName(-1)).empty() && std::string(FootstepVariantName(kFootstepVariantCount)).empty(),
			"out-of-range footstep variant has no name");
		Expect(!IsFootstepVariantName("sfx_footstep_walk") && !IsFootstepVariantName("sfx_melee_hit"),
			"only recorded variants are footstep names");

		FFootstepVariantPicker picker(12345u);
		FFootstepVariantPicker step_same(12345u);
		FFootstepVariantPicker different(54321u);
		int counts[kFootstepVariantCount] = {};
		int previous = -1;
		bool no_repeats = true, in_range = true, deterministic = true;
		bool differs = false, pitch_varies = false, volume_varies = false;
		float first_walk_pitch = 0.0f, first_walk_volume = 0.0f;
		for (int i = 0; i < 3000; ++i) {
			const bool running = (i / 7) % 2 == 1;
			const FFootstepChoice step_c = picker.Next(running);
			const FFootstepChoice step_d = step_same.Next(running);
			const FFootstepChoice step_e = different.Next(running);
			no_repeats = no_repeats && step_c.index != previous;
			deterministic = deterministic && step_c.index == step_d.index && step_c.pitch == step_d.pitch && step_c.volume == step_d.volume;
			differs = differs || step_c.index != step_e.index || step_c.pitch != step_e.pitch;
			if (step_c.index < 0 || step_c.index >= kFootstepVariantCount) {
				in_range = false;
				break;
			}
			++counts[step_c.index];
			previous = step_c.index;
			const float base_pitch = running ? FFootstepVariantPicker::kRunPitch : FFootstepVariantPicker::kWalkPitch;
			const float base_volume = running ? FFootstepVariantPicker::kRunVolume : FFootstepVariantPicker::kWalkVolume;
			constexpr float eps = 0.00001f;
			in_range = in_range && std::isfinite(step_c.pitch) && std::isfinite(step_c.volume)
				&& step_c.pitch >= base_pitch * (1.0f - FFootstepVariantPicker::kPitchVariation) - eps
				&& step_c.pitch <= base_pitch * (1.0f + FFootstepVariantPicker::kPitchVariation) + eps
				&& step_c.volume >= base_volume * (1.0f - FFootstepVariantPicker::kVolumeVariation) - eps
				&& step_c.volume <= base_volume * (1.0f + FFootstepVariantPicker::kVolumeVariation) + eps
				&& step_c.volume > 0.0f && step_c.volume <= 1.0f
				&& std::string(step_c.name) == FootstepVariantName(step_c.index) && IsFootstepVariantName(step_c.name);
			if (i == 0) {
				first_walk_pitch = step_c.pitch;
				first_walk_volume = step_c.volume;
			} else if (!running) {
				pitch_varies = pitch_varies || step_c.pitch != first_walk_pitch;
				volume_varies = volume_varies || step_c.volume != first_walk_volume;
			}
		}
		Expect(no_repeats, "footstep variants never repeat on consecutive steps, including gait changes");
		Expect(in_range, "footstep variant, pitch and volume stay within range");
		Expect(deterministic, "footstep variants are deterministic for the same seed");
		Expect(differs, "different footstep seeds produce different sequences");
		Expect(pitch_varies && volume_varies, "footstep pitch and volume vary");
		for (int i = 0; i < kFootstepVariantCount; ++i) {
			Expect(counts[i] > 300, "every footstep variant is used");
		}
		Expect(FFootstepVariantPicker::kRunVolume > FFootstepVariantPicker::kWalkVolume
			&& FFootstepVariantPicker::kRunPitch > FFootstepVariantPicker::kWalkPitch, "running footsteps are louder and brighter");

		picker.SetSeed(12345u);
		FFootstepVariantPicker reset(12345u);
		const FFootstepChoice step_a = picker.Next(false);
		const FFootstepChoice step_b = reset.Next(false);
		Expect(step_a.index == step_b.index && step_a.pitch == step_b.pitch && step_a.volume == step_b.volume, "reseeding restarts footstep sequence");

		int calls = 0;
		FFootstepVariantPicker injected([&calls]() {
			++calls;
			return 0.0;
		}, 2);
		const FFootstepChoice low = injected.Next(false);
		const FFootstepChoice next_low = injected.Next(false);
		const FFootstepChoice third_low = injected.Next(false);
		Expect(low.index == 0 && next_low.index == 1 && third_low.index == 0 && calls == 9,
			"footstep picker uses injected random source");
		ExpectNear(low.pitch, 0.98 * 0.94, 0.00001, "lowest walking pitch");
		FFootstepVariantPicker high([]() { return 1.0; });
		const FFootstepChoice h1 = high.Next(true);
		const FFootstepChoice h2 = high.Next(true);
		Expect(h1.index == kFootstepVariantCount - 1 && h2.index == kFootstepVariantCount - 2,
			"upper random boundary stays in range and avoids repeats");
		FFootstepVariantPicker single(0u, 1);
		Expect(single.Next(false).index == 0 && single.Next(true).index == 0, "single footstep variant remains usable");
		FFootstepVariantPicker empty(0u, 0);
		Expect(empty.Next(false).index == -1, "empty footstep set returns no variant");
		}
	}


	// Phase 15B: AethervaleCore::BiomeScatter deterministic 4-layer biome tests
	{
		using namespace aethervale;

		FHeightmapSampler biome_sampler;
		if (argc > 1) {
			Expect(biome_sampler.LoadFromR16File(argv[1]), "BiomeScatter loads zone_1_heightmap.r16");
		} else {
			std::vector<uint16_t> flat(256u * 256u, static_cast<uint16_t>(12000));
			Expect(biome_sampler.LoadFromSamples(std::move(flat)), "BiomeScatter loads synthetic heightmap");
		}

		// Zone 1 scatter with real heightmap + sample trail corridor
		BiomeScatterConfig cfg1 = DefaultBiomeScatterConfig(1);
		cfg1.trails.push_back({ -40.0, 0.0, 40.0, 0.0, 5.0 });

		const BiomeScatterResult res1a = GenerateBiomeScatter(biome_sampler, cfg1);
		const BiomeScatterResult res1b = GenerateBiomeScatter(biome_sampler, cfg1);

		Expect(res1a.instances.size() == res1b.instances.size(), "BiomeScatter Zone 1 deterministic count");
		Expect(res1a.canopy_count >= 100, "BiomeScatter Zone 1 places >= 100 canopy trees");
		Expect(res1a.understory_count >= 100, "BiomeScatter Zone 1 places >= 100 understory ferns/shrubs");
		Expect(res1a.ground_cover_count >= 500, "BiomeScatter Zone 1 places >= 500 ground cover instances");
		Expect(res1a.affinity_understory_count >= res1a.understory_count / 2,
			"BiomeScatter Zone 1 understory uses trunk/outcrop ecological affinity");

		bool exact_match = (res1a.instances.size() == res1b.instances.size());
		for (size_t i = 0; exact_match && i < res1a.instances.size(); ++i) {
			const auto& a = res1a.instances[i];
			const auto& b = res1b.instances[i];
			if (a.kind != b.kind || a.wire_x != b.wire_x || a.wire_y != b.wire_y || a.wire_z != b.wire_z ||
			    a.yaw_deg != b.yaw_deg || a.scale_x != b.scale_x) {
				exact_match = false;
			}
		}
		Expect(exact_match, "BiomeScatter Zone 1 byte-for-byte deterministic transforms");

		// Verify all exclusion masks, waterline, slope, and canopy Poisson spacing
		std::vector<const BiomeScatterInstance*> canopies;
		for (const BiomeScatterInstance& inst : res1a.instances) {
			Expect(!IsExcludedByBiomeMasks(inst.wire_x, inst.wire_z, inst.layer, cfg1),
				"BiomeScatter instance outside all exclusion circles and trails");
			Expect(DistanceToSegment2D(inst.wire_x, inst.wire_z, -40.0, 0.0, 40.0, 0.0) >= 5.0 - 1e-6,
				"BiomeScatter instance respects >= 5 m trail corridor");
			Expect(inst.wire_y > cfg1.water_level_m, "BiomeScatter instance strictly above waterline");
			if (inst.layer == EBiomeLayer::Canopy) {
				Expect(inst.slope_deg <= cfg1.canopy_max_slope_deg + 1e-6, "Canopy slope <= 32 deg");
				canopies.push_back(&inst);
			}
		}

		bool spacing_ok = true;
		for (size_t i = 0; spacing_ok && i < canopies.size(); ++i) {
			for (size_t j = i + 1; j < canopies.size(); ++j) {
				const double dx = canopies[i]->wire_x - canopies[j]->wire_x;
				const double dz = canopies[i]->wire_z - canopies[j]->wire_z;
				if (dx * dx + dz * dz < (cfg1.canopy_min_spacing_m - 1e-6) * (cfg1.canopy_min_spacing_m - 1e-6)) {
					spacing_ok = false;
					break;
				}
			}
		}
		Expect(spacing_ok, "Canopy trees satisfy Poisson-disk >= 6.5 m spacing");

		// Zone 2 produces a distinct, denser conifer layout
		BiomeScatterConfig cfg2 = DefaultBiomeScatterConfig(2);
		const BiomeScatterResult res2 = GenerateBiomeScatter(biome_sampler, cfg2);
		Expect(res2.zone_id == 2 && res2.seed != res1a.seed, "Zone 2 uses distinct biome seed");
		Expect(res2.canopy_count >= 120, "Zone 2 places >= 120 highland conifers");
		Expect(!res2.instances.empty() && !res1a.instances.empty() &&
		       (res2.instances[0].wire_x != res1a.instances[0].wire_x ||
		        res2.instances[0].wire_z != res1a.instances[0].wire_z),
			"Zone 2 scatter differs from Zone 1");
	}


	// ---- ADR-0017 Phase 16A: 3-tier AssetSlotResolver (Fab -> CC0 -> Engine Fallback) ----
	{
		using namespace aethervale;

		Expect(std::abs(ComputeMetricScaleMultiplier(200.0, 100.0) - 0.5) < 1e-6, "Metric scale halves 200cm mesh to 100cm");
		Expect(std::abs(ComputeMetricScaleMultiplier(0.0, 100.0) - 1.0) < 1e-6, "Metric scale returns 1.0 on zero height");
		Expect(std::abs(ComputeMetricScaleMultiplier(1.0, 50000.0) - 25.0) < 1e-6, "Metric scale clamps upper bound");
		Expect(std::abs(NormalizeForwardYawOffsetDeg(270.0) - (-90.0)) < 1e-6, "Yaw normalizes 270 -> -90");
		Expect(std::abs(ComputeForwardYawOffsetForAxis("+X") - 0.0) < 1e-6, "+X forward axis -> 0 deg");
		Expect(std::abs(ComputeForwardYawOffsetForAxis("+Y") - (-90.0)) < 1e-6, "+Y forward axis -> -90 deg");

		FAssetSlotDefinition wolfDef;
		wolfDef.slot_id = "creature_timber_wolf";
		wolfDef.cc0_baseline_path = "/Game/Characters/Creatures/SK_TimberWolf.SK_TimberWolf";
		wolfDef.engine_fallback_path = "/Engine/BasicShapes/Cube.Cube";
		wolfDef.target_height_cm = 100.0;
		wolfDef.default_yaw_offset_deg = -90.0;
		wolfDef.wpo_disable_distance_cm = 0;

		FLocalFabBinding fabWolf;
		fabWolf.slot_id = "creature_timber_wolf";
		fabWolf.asset_path = "/Game/Fab/ForestAnimals/SK_Gray_Wolf.SK_Gray_Wolf";
		fabWolf.scale_multiplier = 0.92;
		fabWolf.forward_yaw_offset_deg = 0.0;
		fabWolf.nanite_enabled = false;

		// Tier 1 wins when Fab asset exists
		const FResolvedAssetSlot t1 = ResolveAssetSlot(
			wolfDef, &fabWolf,
			[&](const std::string& p) { return p == fabWolf.asset_path || p == wolfDef.cc0_baseline_path; });
		Expect(t1.tier == EAssetSlotTier::LocalFab, "Tier 1 LocalFab takes precedence over CC0");
		Expect(t1.resolved_path == fabWolf.asset_path, "Tier 1 resolves Fab path");
		Expect(std::abs(t1.scale_multiplier - 0.92) < 1e-6, "Tier 1 preserves metric scale multiplier");
		Expect(std::abs(t1.forward_yaw_offset_deg - 0.0) < 1e-6, "Tier 1 uses Fab +X yaw offset (0 deg)");

		// Tier 2 wins when Fab asset is absent on disk (fresh clone)
		const FResolvedAssetSlot t2 = ResolveAssetSlot(
			wolfDef, &fabWolf,
			[&](const std::string& p) { return p == wolfDef.cc0_baseline_path; });
		Expect(t2.tier == EAssetSlotTier::Cc0Baseline, "Missing Fab falls back cleanly to Tier 2 CC0");
		Expect(t2.resolved_path == wolfDef.cc0_baseline_path, "Tier 2 resolves CC0 baseline path");
		Expect(std::abs(t2.forward_yaw_offset_deg - (-90.0)) < 1e-6, "Tier 2 preserves default -90 deg yaw");

		// Tier 3 wins in zero-asset headless CI
		const FResolvedAssetSlot t3 = ResolveAssetSlot(
			wolfDef, nullptr,
			[](const std::string&) { return false; });
		Expect(t3.tier == EAssetSlotTier::EngineFallback, "Zero-asset CI falls back to Tier 3 EngineFallback");
		Expect(t3.resolved_path == wolfDef.engine_fallback_path, "Tier 3 resolves Engine BasicShape");

		// JSON round-trip parser matches bind_fab_assets.py output
		const std::string sampleJson = R"JSON({
			"schema_version": 1,
			"bindings": [
				{
					"slot_id": "z1_oak_tree",
					"asset_path": "/Game/Fab/Megaplants/SM_European_Oak.SM_European_Oak",
					"scale_multiplier": 1.15,
					"forward_yaw_offset_deg": 0.0,
					"measured_height_cm": 826.0,
					"nanite_enabled": true,
					"ism_material_flags_ok": true,
					"wpo_disable_distance_cm": 4500,
					"anim_idle": "/Game/ForestAnimalsPack/Anims/AS_Wolf_Idle.AS_Wolf_Idle",
					"anim_run": "/Game/ForestAnimalsPack/Anims/AS_Wolf_Run.AS_Wolf_Run"
				}
			]
		})JSON";
		std::vector<FLocalFabBinding> parsed;
		Expect(ParseLocalFabBindingsJson(sampleJson, parsed), "ParseLocalFabBindingsJson parses valid JSON");
		Expect(parsed.size() == 1 && parsed[0].slot_id == "z1_oak_tree", "Parsed 1 binding with expected slot_id");
		Expect(parsed[0].wpo_disable_distance_cm == 4500 && parsed[0].nanite_enabled, "Parsed WPO clamp and Nanite flag");
		Expect(parsed[0].anim_idle == "/Game/ForestAnimalsPack/Anims/AS_Wolf_Idle.AS_Wolf_Idle" && parsed[0].anim_run == "/Game/ForestAnimalsPack/Anims/AS_Wolf_Run.AS_Wolf_Run", "Parsed Fab anim clip paths");
	}

	// Phase 17B: Protocol v0.8 Living World & Social builders + harvestable items
	Expect(aethervale::FProtocolV5::MakeWorldObjectInteract(3000001) ==
		"{\"type\":\"WorldObjectInteract\",\"zone_epoch\":0,\"object_id\":3000001}", "MakeWorldObjectInteract");
	Expect(aethervale::FProtocolV5::MakeEmoteSit() ==
		"{\"type\":\"EmoteSit\",\"zone_epoch\":0}", "MakeEmoteSit");
	Expect(aethervale::FProtocolV5::MakePartyInvite("BuddyB") ==
		"{\"type\":\"PartyInvite\",\"target_name\":\"BuddyB\"}", "MakePartyInvite");
	Expect(aethervale::FProtocolV5::MakePartyInviteResponse(42, true) ==
		"{\"type\":\"PartyInviteResponse\",\"invite_id\":42,\"accept\":true}", "MakePartyInviteResponse accept");
	Expect(aethervale::FProtocolV5::MakePartyInviteResponse(42, false) ==
		"{\"type\":\"PartyInviteResponse\",\"invite_id\":42,\"accept\":false}", "MakePartyInviteResponse decline");
	Expect(aethervale::FProtocolV5::MakePartyLeave() ==
		"{\"type\":\"PartyLeave\"}", "MakePartyLeave");
	Expect(aethervale::FProtocolV5::MakePartyKick(7) ==
		"{\"type\":\"PartyKick\",\"target_character_id\":7}", "MakePartyKick");
	Expect(aethervale::FProtocolV5::MakeChatSend("Ready!", "party") ==
		"{\"type\":\"ChatSend\",\"channel\":\"party\",\"text\":\"Ready!\"}", "MakeChatSend party");
	{
		const auto* herb = aethervale::FItemCatalog::Lookup("silverleaf_herb");
		const auto* shroom = aethervale::FItemCatalog::Lookup("ashen_cap_mushroom");
		const auto* ore = aethervale::FItemCatalog::Lookup("iron_ore");
		Expect(herb != nullptr && herb->sell_value == 5 && herb->max_stack == 20, "silverleaf_herb catalog");
		Expect(shroom != nullptr && shroom->sell_value == 8 && shroom->max_stack == 20, "ashen_cap_mushroom catalog");
		Expect(ore != nullptr && ore->sell_value == 10 && ore->max_stack == 20, "iron_ore catalog");
	}


	// Phase 18B/18C: Protocol v0.9 Whispers, Friends, Guilds & Crafting builders + 6 crafted items
	Expect(aethervale::FProtocolV5::MakeWhisperSend("WhisperB", "Meet at Ashenwood?") ==
		"{\"type\":\"WhisperSend\",\"target_name\":\"WhisperB\",\"message\":\"Meet at Ashenwood?\"}", "MakeWhisperSend");
	Expect(aethervale::FProtocolV5::MakeFriendAdd("BuddyB") ==
		"{\"type\":\"FriendAdd\",\"target_name\":\"BuddyB\"}", "MakeFriendAdd");
	Expect(aethervale::FProtocolV5::MakeFriendRemove("BuddyB") ==
		"{\"type\":\"FriendRemove\",\"target_name\":\"BuddyB\"}", "MakeFriendRemove");
	Expect(aethervale::FProtocolV5::MakeFriendListRequest() ==
		"{\"type\":\"FriendListRequest\"}", "MakeFriendListRequest");
	Expect(aethervale::FProtocolV5::MakeGuildCreate("Silver Order") ==
		"{\"type\":\"GuildCreate\",\"name\":\"Silver Order\"}", "MakeGuildCreate");
	Expect(aethervale::FProtocolV5::MakeGuildInvite("BuddyB") ==
		"{\"type\":\"GuildInvite\",\"target_name\":\"BuddyB\"}", "MakeGuildInvite");
	Expect(aethervale::FProtocolV5::MakeGuildInviteResponse(77, true) ==
		"{\"type\":\"GuildInviteResponse\",\"guild_id\":77,\"accept\":true}", "MakeGuildInviteResponse accept");
	Expect(aethervale::FProtocolV5::MakeGuildInviteResponse(77, false) ==
		"{\"type\":\"GuildInviteResponse\",\"guild_id\":77,\"accept\":false}", "MakeGuildInviteResponse decline");
	Expect(aethervale::FProtocolV5::MakeGuildLeave() ==
		"{\"type\":\"GuildLeave\"}", "MakeGuildLeave");
	Expect(aethervale::FProtocolV5::MakeGuildKick("BuddyB") ==
		"{\"type\":\"GuildKick\",\"target_name\":\"BuddyB\"}", "MakeGuildKick");
	Expect(aethervale::FProtocolV5::MakeGuildPromote("BuddyB", "officer") ==
		"{\"type\":\"GuildPromote\",\"target_name\":\"BuddyB\",\"rank\":\"officer\"}", "MakeGuildPromote");
	Expect(aethervale::FProtocolV5::MakeGuildSetMotd("Raid at 8!") ==
		"{\"type\":\"GuildSetMotd\",\"motd\":\"Raid at 8!\"}", "MakeGuildSetMotd");
	Expect(aethervale::FProtocolV5::MakeGuildDisband() ==
		"{\"type\":\"GuildDisband\"}", "MakeGuildDisband");
	Expect(aethervale::FProtocolV5::MakeCraftRequest(3000008, "craft_minor_healing_potion") ==
		"{\"type\":\"CraftRequest\",\"zone_epoch\":0,\"station_object_id\":3000008,\"recipe_id\":\"craft_minor_healing_potion\"}", "MakeCraftRequest");
	Expect(aethervale::FProtocolV5::MakeChatSend("For the guild!", "guild") ==
		"{\"type\":\"ChatSend\",\"channel\":\"guild\",\"text\":\"For the guild!\"}", "MakeChatSend guild");
	{
		const auto* elixir = aethervale::FItemCatalog::Lookup("ashen_mana_elixir");
		const auto* salve = aethervale::FItemCatalog::Lookup("silverleaf_salve");
		const auto* blade = aethervale::FItemCatalog::Lookup("forged_iron_blade");
		const auto* helm = aethervale::FItemCatalog::Lookup("forged_iron_helm");
		const auto* chest = aethervale::FItemCatalog::Lookup("forged_iron_chestplate");
		const auto* greatsword = aethervale::FItemCatalog::Lookup("ashen_iron_greatsword");
		Expect(elixir != nullptr && elixir->restore_mana == 75 && elixir->requires_mana, "ashen_mana_elixir catalog");
		Expect(salve != nullptr && salve->heal_hp == 130 && !salve->requires_mana, "silverleaf_salve catalog");
		Expect(blade != nullptr && blade->bonus_hp == 15 && blade->bonus_power == 7 && blade->bonus_armor == 1, "forged_iron_blade catalog");
		Expect(helm != nullptr && helm->bonus_hp == 22 && helm->bonus_armor == 4, "forged_iron_helm catalog");
		Expect(chest != nullptr && chest->bonus_hp == 34 && chest->bonus_armor == 5, "forged_iron_chestplate catalog");
		Expect(greatsword != nullptr && greatsword->bonus_hp == 26 && greatsword->bonus_power == 14 && greatsword->bonus_armor == 2 && greatsword->rarity == aethervale::EItemRarity::Rare, "ashen_iron_greatsword catalog");
	}

	TestGraphicsPresets();

	for (const auto& c : aethervale::collision_checks::Run()) Expect(c.ok, "collision: " + c.what);
	{
		const aethervale::FCollisionGoldenReport golden = aethervale::RunCollisionGoldenFile("protocol/terrain");
		for (const std::string& f : golden.failures) Expect(false, "collision golden: " + f);
		std::cout << "collision golden: " << golden.cases_passed << "/" << golden.cases_run << " cases passed\n";
	}

	if (g_failures > 0) {
		std::cerr << "FAILED: " << g_failures << " assertion(s) failed.\n";
		return 1;
	}
		// Protocol v0.6 Quest & Vendor C->S builders (ensures linkage & exact JSON wire shape)
	Expect(aethervale::FProtocolV5::MakeQuestAccept(1000006, "training_grounds") ==
		"{\"type\":\"QuestAccept\",\"zone_epoch\":0,\"npc_entity_id\":1000006,\"quest_id\":\"training_grounds\"}", "MakeQuestAccept");
	Expect(aethervale::FProtocolV5::MakeQuestAbandon("training_grounds") ==
		"{\"type\":\"QuestAbandon\",\"zone_epoch\":0,\"quest_id\":\"training_grounds\"}", "MakeQuestAbandon");
	Expect(aethervale::FProtocolV5::MakeQuestTurnIn(1000006, "training_grounds") ==
		"{\"type\":\"QuestTurnIn\",\"zone_epoch\":0,\"npc_entity_id\":1000006,\"quest_id\":\"training_grounds\"}", "MakeQuestTurnIn");
	Expect(aethervale::FProtocolV5::MakeVendorCatalogRequest(1000007) ==
		"{\"type\":\"VendorCatalogRequest\",\"zone_epoch\":0,\"npc_entity_id\":1000007}", "MakeVendorCatalogRequest");
	Expect(aethervale::FProtocolV5::MakeVendorBuy(1000007, "minor_healing_potion", 2, "req-1") ==
		"{\"type\":\"VendorBuy\",\"zone_epoch\":0,\"npc_entity_id\":1000007,\"item_id\":\"minor_healing_potion\",\"quantity\":2,\"request_id\":\"req-1\"}", "MakeVendorBuy");
	Expect(aethervale::FProtocolV5::MakeVendorSell(1000007, 0, 1, "req-2") ==
		"{\"type\":\"VendorSell\",\"zone_epoch\":0,\"npc_entity_id\":1000007,\"bag_slot\":0,\"quantity\":1,\"request_id\":\"req-2\"}", "MakeVendorSell");

	// Protocol v12 Direct Trade & Mail C->S builders & FEconomyRequestTracker (#220)
	{
		using aethervale::FProtocolV5;
		using aethervale::FEconomyItemEntry;
		using aethervale::EServerMessageEpochClass;
		Expect(FProtocolV5::ClassifyServerMessageEpoch("MailBlockList") == EServerMessageEpochClass::AccountLevel,
			"MailBlockList is AccountLevel");
		Expect(FProtocolV5::MakeTradeRequest(42, 3) ==
			"{\"type\":\"TradeRequest\",\"zone_epoch\":3,\"target_entity_id\":42}", "MakeTradeRequest");
		Expect(FProtocolV5::MakeTradeRespond(7, true, 3) ==
			"{\"type\":\"TradeRespond\",\"zone_epoch\":3,\"trade_id\":7,\"accept\":true}", "MakeTradeRespond");
		Expect(FProtocolV5::MakeTradeSetOffer(7, {{"copper_ore", 5}, {"herb_leaf", 2}}, 150, 3) ==
			"{\"type\":\"TradeSetOffer\",\"zone_epoch\":3,\"trade_id\":7,\"items\":[{\"item_id\":\"copper_ore\",\"quantity\":5},{\"item_id\":\"herb_leaf\",\"quantity\":2}],\"gold\":150}",
			"MakeTradeSetOffer");
		Expect(FProtocolV5::MakeTradeConfirm(7, 2, "req-trade-1", 3) ==
			"{\"type\":\"TradeConfirm\",\"zone_epoch\":3,\"trade_id\":7,\"revision\":2,\"request_id\":\"req-trade-1\"}",
			"MakeTradeConfirm");
		Expect(FProtocolV5::MakeTradeCancel(7, 3) ==
			"{\"type\":\"TradeCancel\",\"zone_epoch\":3,\"trade_id\":7}", "MakeTradeCancel");
		Expect(FProtocolV5::MakeMailList(1, 4) ==
			"{\"type\":\"MailList\",\"zone_epoch\":4,\"page\":1}", "MakeMailList");
		Expect(FProtocolV5::MakeMailRead(99, 4) ==
			"{\"type\":\"MailRead\",\"zone_epoch\":4,\"mail_id\":99}", "MakeMailRead");
		Expect(FProtocolV5::MakeMailSend("Lyra", "Hi", "Line1\nLine2", {{"copper_ore", 3}}, 25, "req-mail-1", 4) ==
			"{\"type\":\"MailSend\",\"zone_epoch\":4,\"recipient_name\":\"Lyra\",\"subject\":\"Hi\",\"body\":\"Line1\\nLine2\",\"items\":[{\"item_id\":\"copper_ore\",\"quantity\":3}],\"gold\":25,\"request_id\":\"req-mail-1\"}",
			"MakeMailSend");
		Expect(FProtocolV5::MakeMailClaim(99, "req-claim", 4) ==
			"{\"type\":\"MailClaim\",\"zone_epoch\":4,\"mail_id\":99,\"request_id\":\"req-claim\"}", "MakeMailClaim");
		Expect(FProtocolV5::MakeMailReturn(99, "req-ret", 4) ==
			"{\"type\":\"MailReturn\",\"zone_epoch\":4,\"mail_id\":99,\"request_id\":\"req-ret\"}", "MakeMailReturn");
		Expect(FProtocolV5::MakeMailDelete(99, "req-del", 4) ==
			"{\"type\":\"MailDelete\",\"zone_epoch\":4,\"mail_id\":99,\"request_id\":\"req-del\"}", "MakeMailDelete");
		Expect(FProtocolV5::MakeMailBlock("Spammer") ==
			"{\"type\":\"MailBlock\",\"character_name\":\"Spammer\"}", "MakeMailBlock");
		Expect(FProtocolV5::MakeMailUnblock("Spammer", "req-unblk") ==
			"{\"type\":\"MailUnblock\",\"character_name\":\"Spammer\",\"request_id\":\"req-unblk\"}", "MakeMailUnblock");

		aethervale::FEconomyRequestTracker tracker;
		tracker.OnEnterWorld(10);
		const std::string id1 = tracker.AcquireRequestId("trade_confirm:7:2");
		Expect(FProtocolV5::IsValidRequestId(id1), "tracker id1 valid");
		Expect(tracker.AcquireRequestId("trade_confirm:7:2") == id1, "tracker reuses id for same key");
		tracker.OnError(id1, "economy_conflict");
		Expect(tracker.HasPending(id1) && tracker.IsRetryable(id1), "economy_conflict keeps id retryable");
		tracker.OnError(id1, "stale_state");
		Expect(!tracker.HasPending(id1), "stale_state drops id");
		const std::string id2 = tracker.AcquireRequestId("mail_claim:99");
		tracker.OnEnterWorld(10);
		Expect(tracker.HasPending(id2), "same character relog keeps pending");
		tracker.OnEnterWorld(11);
		Expect(!tracker.HasPending(id2), "different character clears pending");
	}

	TestProtocolV12Core();
	TestLyraNpcCore();
	if (g_failures > 0) {
		std::cerr << "FAILED: " << g_failures << " assertion(s) failed.\n";
		return 1;
	}
	TestNpcInteractionM191();
	TestNpcTalkGestureM191();
	
	// ---- M20 #222: Walkable zone borders (FZoneLinks parsing, bounds/margin, prediction) ----
	{
		using namespace aethervale;

		// 1. Version validation: accept version 1, reject unknown/missing/non-integer versions.
		FZoneLinks ver_test;
		std::string err;
		Expect(ver_test.ParseJson(R"JSON({"version":1,"links":[{"id":"z1_z2","zone_ids":[1,2],"start":[100,0],"end":[140,0],"width":8}]})JSON", &err),
			"FZoneLinks accepts version 1");
		Expect(ver_test.Links().size() == 1 && ver_test.Links()[0].id == "z1_z2", "Parsed z1_z2");
		Expect(!ver_test.ParseJson(R"JSON({"version":2,"links":[]})JSON", &err), "Rejects version 2");
		Expect(!ver_test.ParseJson(R"JSON({"version":0,"links":[]})JSON", &err), "Rejects version 0");
		Expect(!ver_test.ParseJson(R"JSON({"version":-1,"links":[]})JSON", &err), "Rejects version -1");
		Expect(!ver_test.ParseJson(R"JSON({"version":"1","links":[]})JSON", &err), "Rejects string version");
		Expect(!ver_test.ParseJson(R"JSON({"version":1.5,"links":[]})JSON", &err), "Rejects fractional version");
		Expect(!ver_test.ParseJson(R"JSON({"links":[]})JSON", &err), "Rejects missing version");
		Expect(!ver_test.ParseJson(R"JSON({"version":1,"links":[{"id":"bad","zone_ids":[1,1],"start":[100,0],"end":[140,0],"width":8}]})JSON", &err),
			"Rejects self-link");
		Expect(!ver_test.ParseJson(R"JSON({"version":1,"links":[{"id":"narrow","zone_ids":[1,2],"start":[100,0],"end":[140,0],"width":0.5}]})JSON", &err),
			"Rejects width <= 2*SIDE_MARGIN");

		// 2. Load repository protocol/terrain/zone_links.json relative to r16_path.
		std::string links_path = r16_path;
		const auto slash = links_path.rfind('/');
		links_path = (slash != std::string::npos) ? (links_path.substr(0, slash + 1) + "zone_links.json") : "protocol/terrain/zone_links.json";
		FZoneLinks repo_links;
		Expect(repo_links.LoadFromFile(links_path, &err), "Loaded repo protocol/terrain/zone_links.json: " + err);
		Expect(repo_links.Links().size() == 3, "Repo zone_links.json has 3 links");
		Expect(repo_links.FindLink("z1_z2") != nullptr && repo_links.FindLink("z1_z3") != nullptr && repo_links.FindLink("z2_z3") != nullptr,
			"Repo zone_links.json contains z1_z2, z1_z3, z2_z3");

		// 3. Corridor walkability & 0.4 m side margin (width 8 -> |lat| <= 3.6).
		Expect(repo_links.IsWalkable(1, 110.0, 0.0), "Zone 1 east corridor center is walkable");
		Expect(repo_links.IsWalkable(1, 110.0, 3.6), "Zone 1 east corridor lat=3.6 is walkable");
		Expect(!repo_links.IsWalkable(1, 110.0, 3.65), "Zone 1 east corridor lat=3.65 violates 0.4m margin");
		Expect(!repo_links.IsWalkable(1, 110.0, 20.0), "Closed east edge outside corridor is blocked");
		Expect(repo_links.IsWalkable(1, 35.0, -115.0), "Zone 1 south city corridor is walkable");
		Expect(repo_links.IsWalkable(2, -110.0, 0.0), "Zone 2 west corridor half is walkable");
		Expect(repo_links.IsWalkable(3, -85.0, 115.0), "Zone 3 west city corridor half is walkable");
		Expect(repo_links.IsWalkable(3, 90.0, 115.0), "Zone 3 east city corridor half is walkable");

		// 4. Sliding along corridor side wall keeps center <= 3.6 and advances along X.
		const FZoneLinkVec2 slid = repo_links.ConstrainMove(1, 105.0, 3.5, 108.0, 4.5);
		Expect(slid.x > 107.0 && slid.z <= 3.6 + 1e-5, "Corridor side wall slides forward while clamping lateral");

		// 5. FMovementPredictor allows walking past X=100 into Zone 1's east corridor and preserves corridor Reset/Reconcile.
		FHeightmapSampler z1_hm;
		Expect(z1_hm.LoadFromR16File(r16_path), "Loaded Zone 1 rebaked heightmap for corridor test");
		FMovementPredictor pred;
		pred.SetZoneLinks(&repo_links, 1);
		pred.Reset({99.5, z1_hm.HeightAtWireMeters(99.5, 0.0), 0.0}, -FAethervaleCoords::kPi * 0.5);
		// Facing +X (yaw = -pi/2 -> forward = (+1, 0, 0)): walk 40 ticks into corridor.
		for (uint32_t seq = 1; seq <= 40; ++seq) {
			pred.ApplyLocalInput({seq, 1, 0, 0, -FAethervaleCoords::kPi * 0.5, true, FMovementSim::TICK_DT}, &z1_hm);
		}
		Expect(pred.Position().x > 112.0, "Predictor walked into Zone 1 east corridor beyond X=100");
		Expect(std::abs(pred.Position().z) < 0.01, "Predictor stayed on corridor centerline");
		Expect(std::abs(pred.Position().y - z1_hm.HeightAtWireMeters(pred.Position().x, 0.0)) < 1e-4,
			"Predictor samples rebaked corridor height");

		// Reset at a corridor position (e.g. after ZoneTransfer into Zone 2 at local X=-120, Z=0) must NOT clamp to -100.
		pred.SetZoneLinks(&repo_links, 2);
		pred.Reset({-120.0, 14.9, 0.0}, -FAethervaleCoords::kPi * 0.5);
		Expect(std::abs(pred.Position().x - (-120.0)) < 1e-6, "Predictor Reset preserves corridor position in Zone 2");

		// 6. FCollisionWorld drops corridor_cleared_props and rejects unknown cleared IDs.
		FCollisionWorld cw_test;
		Expect(cw_test.LoadFromZoneJson(R"JSON({"colliders_version":1,"corridor_cleared_props":["a"],"colliders":[{"id":"a","type":"circle","x":1,"z":2,"r":0.5,"y_min":0,"y_max":2},{"id":"b","type":"circle","x":5,"z":6,"r":0.5,"y_min":0,"y_max":2}]})JSON", &err),
			"CollisionWorld loads with corridor_cleared_props");
		Expect(cw_test.Colliders().size() == 1 && cw_test.Colliders()[0].id == "b",
			"CollisionWorld dropped cleared prop 'a' and kept 'b'");
		Expect(!cw_test.LoadFromZoneJson(R"JSON({"colliders_version":1,"corridor_cleared_props":["unknown"],"colliders":[]})JSON", &err),
			"CollisionWorld rejects unknown corridor_cleared_props id");
	}

	std::cout << "OK: All AethervaleCore C++20 unit tests passed.\n";
	return 0;
}

#endif // !defined(__UNREAL__)
