#include "MovementSim.h"

#include <algorithm>
#include <cmath>

namespace aethervale {

WireVec3 FMovementSim::ForwardVector(double yaw_rad) noexcept {
	return {-std::sin(yaw_rad), 0.0, -std::cos(yaw_rad)};
}

WireVec3 FMovementSim::RightVector(double yaw_rad) noexcept {
	return {std::cos(yaw_rad), 0.0, -std::sin(yaw_rad)};
}

WireVec3 FMovementSim::ClampToZone(const WireVec3& pos) noexcept {
	return {
		std::clamp(pos.x, ZONE_MIN_X, ZONE_MAX_X),
		pos.y,
		std::clamp(pos.z, ZONE_MIN_Z, ZONE_MAX_Z),
	};
}

FMoveStepResult FMovementSim::StepMovement(
	const WireVec3& pos,
	double yaw_rad,
	int32_t forward,
	int32_t strafe,
	bool run,
	double dt,
	const FHeightmapSampler* heightmap
) noexcept {
	const double clean_yaw = FAethervaleCoords::NormalizeRadians(yaw_rad);
	const int32_t fwd = std::clamp(forward, -1, 1);
	const int32_t strf = std::clamp(strafe, -1, 1);

	WireVec3 next_pos = ClampToZone(pos);
	double speed = 0.0;

	if (fwd != 0 || strf != 0) {
		speed = WALK_SPEED;
		if (run) {
			speed = (fwd == -1) ? BACKPEDAL_SPEED : RUN_SPEED;
		}
		const WireVec3 f_vec = ForwardVector(clean_yaw);
		const WireVec3 r_vec = RightVector(clean_yaw);
		double dx = f_vec.x * static_cast<double>(fwd) + r_vec.x * static_cast<double>(strf);
		double dz = f_vec.z * static_cast<double>(fwd) + r_vec.z * static_cast<double>(strf);
		if (fwd != 0 && strf != 0) {
			dx *= INV_SQRT2;
			dz *= INV_SQRT2;
		}
		next_pos.x += dx * speed * dt;
		next_pos.z += dz * speed * dt;
		next_pos = ClampToZone(next_pos);
	}

	if (heightmap && heightmap->IsLoaded()) {
		next_pos.y = heightmap->HeightAtWireMeters(next_pos.x, next_pos.z);
	} else {
		next_pos.y = 0.0;
	}

	return {next_pos, clean_yaw, speed};
}

void FMovementPredictor::Reset(const WireVec3& pos, double yaw_rad) noexcept {
	position_ = FMovementSim::ClampToZone(pos);
	yaw_rad_ = FAethervaleCoords::NormalizeRadians(yaw_rad);
	pending_.clear();
}

FMoveStepResult FMovementPredictor::ApplyLocalInput(
	const FMoveInputCmd& cmd,
	const FHeightmapSampler* heightmap
) {
	const FMoveStepResult step = FMovementSim::StepMovement(
		position_,
		cmd.yaw_rad,
		cmd.forward,
		cmd.strafe,
		cmd.run,
		cmd.dt,
		heightmap
	);
	position_ = step.position;
	yaw_rad_ = step.yaw_rad;

	if (pending_.size() >= MAX_PENDING_INPUTS) {
		pending_.pop_front();
	}
	pending_.push_back(cmd);
	return step;
}

FReconcileResult FMovementPredictor::Reconcile(
	uint32_t ack_seq,
	const WireVec3& auth_pos,
	double auth_yaw_rad,
	const FHeightmapSampler* heightmap
) {
	const WireVec3 prev_pos = position_;

	while (!pending_.empty() && pending_.front().seq <= ack_seq) {
		pending_.pop_front();
	}

	WireVec3 sim_pos = FMovementSim::ClampToZone(auth_pos);
	if (heightmap && heightmap->IsLoaded()) {
		sim_pos.y = heightmap->HeightAtWireMeters(sim_pos.x, sim_pos.z);
	}
	double sim_yaw = FAethervaleCoords::NormalizeRadians(auth_yaw_rad);

	uint32_t replayed = 0;
	for (const FMoveInputCmd& cmd : pending_) {
		const FMoveStepResult step = FMovementSim::StepMovement(
			sim_pos,
			cmd.yaw_rad,
			cmd.forward,
			cmd.strafe,
			cmd.run,
			cmd.dt,
			heightmap
		);
		sim_pos = step.position;
		sim_yaw = step.yaw_rad;
		++replayed;
	}

	const double dx = sim_pos.x - prev_pos.x;
	const double dy = sim_pos.y - prev_pos.y;
	const double dz = sim_pos.z - prev_pos.z;
	const double err = std::sqrt(dx * dx + dy * dy + dz * dz);

	position_ = sim_pos;
	yaw_rad_ = sim_yaw;
	return {position_, yaw_rad_, err, replayed};
}

} // namespace aethervale
