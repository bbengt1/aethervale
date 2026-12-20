#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "AethervaleCoreExport.h"
#include "AethervaleCoords.h"

namespace aethervale {

struct FAbilitySpec {
	std::string id;
	std::string display_name;
	uint32_t cooldown_ms = 0;
	bool requires_target = true;
};

struct FTargetCandidate {
	int64_t entity_id = 0;
	WireVec3 wire_pos{};
	bool is_alive = true;
	bool is_hostile_npc = false;
};

/// Canonical class ability catalog matching protocol/messages.md v0.5.
AETHERVALECORE_API std::vector<FAbilitySpec> GetClassAbilities(std::string_view class_id);

/// Tracks server-authoritative ability cooldowns and global cooldown (GCD) in server ticks.
class AETHERVALECORE_API FCooldownTracker {
public:
	static constexpr double DEFAULT_TICK_RATE_HZ = 20.0;

	void RecordCooldown(const std::string& ability_id, uint64_t ready_at_tick, uint64_t gcd_ready_at_tick);
	double GetRemainingSeconds(
		const std::string& ability_id,
		uint64_t current_server_tick,
		double tick_rate_hz = DEFAULT_TICK_RATE_HZ
	) const;
	bool IsReady(const std::string& ability_id, uint64_t current_server_tick) const;
	void Clear();

private:
	std::unordered_map<std::string, uint64_t> AbilityReadyTick;
	uint64_t GcdReadyTick = 0;
};

/// Deterministic WoW-style Tab-target selector over nearby alive hostile NPCs.
class AETHERVALECORE_API FTargetSelector {
public:
	static std::optional<int64_t> SelectNextTarget(
		const WireVec3& player_wire_pos,
		const std::vector<FTargetCandidate>& candidates,
		std::optional<int64_t> current_target_id,
		double max_range_m = 35.0
	);
};

} // namespace aethervale
