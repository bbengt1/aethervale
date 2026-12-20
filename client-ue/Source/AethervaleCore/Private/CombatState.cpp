#include "CombatState.h"

#include <algorithm>

namespace aethervale {

std::vector<FAbilitySpec> GetClassAbilities(std::string_view class_id) {
	if (class_id == "mage") {
		return {
			{"fireball", "Fireball", 2000, true},
			{"frost_nova", "Frost Nova", 10000, false},
			{"arcane_barrage", "Arcane Barrage", 4000, true},
			{"arcane_barrier", "Arcane Barrier", 12000, false},
		};
	}
	if (class_id == "cleric") {
		return {
			{"smite", "Smite", 1800, true},
			{"holy_burn", "Holy Burn", 6000, true},
			{"flash_heal", "Flash Heal", 3000, false},
			{"blessing_of_light", "Blessing of Light", 10000, false},
		};
	}
	// Default: warrior
	return {
		{"heroic_strike", "Heroic Strike", 1500, true},
		{"whirlwind", "Whirlwind", 5000, false},
		{"shield_wall", "Shield Wall", 15000, false},
		{"second_wind", "Second Wind", 12000, false},
	};
}

void FCooldownTracker::RecordCooldown(
	const std::string& ability_id,
	uint64_t ready_at_tick,
	uint64_t gcd_ready_at_tick
) {
	AbilityReadyTick[ability_id] = ready_at_tick;
	if (gcd_ready_at_tick > GcdReadyTick) {
		GcdReadyTick = gcd_ready_at_tick;
	}
}

double FCooldownTracker::GetRemainingSeconds(
	const std::string& ability_id,
	uint64_t current_server_tick,
	double tick_rate_hz
) const {
	uint64_t effective_ready = GcdReadyTick;
	const auto it = AbilityReadyTick.find(ability_id);
	if (it != AbilityReadyTick.end() && it->second > effective_ready) {
		effective_ready = it->second;
	}
	if (effective_ready <= current_server_tick || tick_rate_hz <= 0.0) {
		return 0.0;
	}
	return static_cast<double>(effective_ready - current_server_tick) / tick_rate_hz;
}

bool FCooldownTracker::IsReady(const std::string& ability_id, uint64_t current_server_tick) const {
	return GetRemainingSeconds(ability_id, current_server_tick) <= 0.0;
}

void FCooldownTracker::Clear() {
	AbilityReadyTick.clear();
	GcdReadyTick = 0;
}

std::optional<int64_t> FTargetSelector::SelectNextTarget(
	const WireVec3& player_wire_pos,
	const std::vector<FTargetCandidate>& candidates,
	std::optional<int64_t> current_target_id,
	double max_range_m
) {
	const double max_dist_sq = max_range_m * max_range_m;

	struct ScoredCandidate {
		int64_t entity_id;
		double dist_sq;
	};

	std::vector<ScoredCandidate> valid;
	valid.reserve(candidates.size());
	for (const FTargetCandidate& c : candidates) {
		if (!c.is_alive || !c.is_hostile_npc) {
			continue;
		}
		const double dx = c.wire_pos.x - player_wire_pos.x;
		const double dz = c.wire_pos.z - player_wire_pos.z;
		const double dist_sq = dx * dx + dz * dz;
		if (dist_sq <= max_dist_sq) {
			valid.push_back({c.entity_id, dist_sq});
		}
	}

	if (valid.empty()) {
		return std::nullopt;
	}

	std::sort(valid.begin(), valid.end(), [](const ScoredCandidate& a, const ScoredCandidate& b) {
		if (a.dist_sq != b.dist_sq) {
			return a.dist_sq < b.dist_sq;
		}
		return a.entity_id < b.entity_id;
	});

	if (current_target_id.has_value()) {
		for (size_t i = 0; i < valid.size(); ++i) {
			if (valid[i].entity_id == *current_target_id) {
				return valid[(i + 1) % valid.size()].entity_id;
			}
		}
	}

	return valid.front().entity_id;
}

} // namespace aethervale
