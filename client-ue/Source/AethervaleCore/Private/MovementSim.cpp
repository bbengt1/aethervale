#include "MovementSim.h"

#include <algorithm>
#include <cmath>

#include "CollisionWorld.h"
#include "ZoneLinks.h"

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
	const FHeightmapSampler* heightmap,
	const FCollisionWorld* collision,
	const FZoneLinks* zone_links,
	uint32_t zone_id
) noexcept {
	const double clean_yaw = FAethervaleCoords::NormalizeRadians(yaw_rad);
	const int32_t fwd = std::clamp(forward, -1, 1);
	const int32_t strf = std::clamp(strafe, -1, 1);
	const bool use_links = (zone_links != nullptr && !zone_links->IsEmpty() && zone_id != 0);

	WireVec3 next_pos = pos;
	if (use_links) {
		const FZoneLinkVec2 clamped = zone_links->ClampPosition(zone_id, pos.x, pos.z);
		next_pos.x = clamped.x;
		next_pos.z = clamped.z;
	} else {
		next_pos = ClampToZone(pos);
	}
	const double prev_x = next_pos.x;
	const double prev_z = next_pos.z;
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
		if (collision && !collision->IsEmpty()) {
			const FCollisionVec2 moved = collision->ResolveOnTerrain(
				{next_pos.x, next_pos.z}, next_pos.y, {dx * speed * dt, dz * speed * dt}, heightmap);
			next_pos.x = moved.x;
			next_pos.z = moved.z;
		} else {
			next_pos.x += dx * speed * dt;
			next_pos.z += dz * speed * dt;
		}
		if (use_links) {
			const FZoneLinkVec2 constrained = zone_links->ConstrainMove(zone_id, prev_x, prev_z, next_pos.x, next_pos.z);
			next_pos.x = constrained.x;
			next_pos.z = constrained.z;
		} else {
			next_pos = ClampToZone(next_pos);
		}
	}

	if (heightmap && heightmap->IsLoaded()) {
		next_pos.y = heightmap->HeightAtWireMeters(next_pos.x, next_pos.z);
	} else {
		next_pos.y = 0.0;
	}

	return {next_pos, clean_yaw, speed};
}

void FMovementPredictor::Reset(const WireVec3& pos, double yaw_rad) noexcept {
	if (zone_links_ && !zone_links_->IsEmpty() && zone_id_ != 0) {
		const FZoneLinkVec2 clamped = zone_links_->ClampPosition(zone_id_, pos.x, pos.z);
		position_ = {clamped.x, pos.y, clamped.z};
	} else {
		position_ = FMovementSim::ClampToZone(pos);
	}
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
		heightmap,
		collision_,
		zone_links_,
		zone_id_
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

	WireVec3 sim_pos = auth_pos;
	if (zone_links_ && !zone_links_->IsEmpty() && zone_id_ != 0) {
		const FZoneLinkVec2 clamped = zone_links_->ClampPosition(zone_id_, auth_pos.x, auth_pos.z);
		sim_pos.x = clamped.x;
		sim_pos.z = clamped.z;
	} else {
		sim_pos = FMovementSim::ClampToZone(auth_pos);
	}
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
			heightmap,
			collision_,
			zone_links_,
			zone_id_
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


void FLocalMovementSmoother::Reset(const WireVec3& pos) noexcept {
	prev_pos_ = pos;
	curr_pos_ = pos;
	visual_error_offset_ = {0.0, 0.0, 0.0};
	step_elapsed_ = 0.0;
	interp_active_ = false;
}

void FLocalMovementSmoother::OnSimulationStep(const WireVec3& new_curr_pos) noexcept {
	prev_pos_ = curr_pos_;
	curr_pos_ = new_curr_pos;
	step_elapsed_ = 0.0;
	interp_active_ = true;
}

WireVec3 FLocalMovementSmoother::SampleInterpolatedBase(const FHeightmapSampler* heightmap) const noexcept {
	const double alpha = interp_active_
		? std::clamp(step_elapsed_ / FMovementSim::TICK_DT, 0.0, 1.0)
		: 1.0;
	WireVec3 out{
		prev_pos_.x + (curr_pos_.x - prev_pos_.x) * alpha,
		prev_pos_.y + (curr_pos_.y - prev_pos_.y) * alpha,
		prev_pos_.z + (curr_pos_.z - prev_pos_.z) * alpha,
	};
	if (heightmap && heightmap->IsLoaded()) {
		out.y = heightmap->HeightAtWireMeters(out.x, out.z);
	}
	return out;
}

void FLocalMovementSmoother::DecayVisualError(double frame_dt) noexcept {
	const double dt = std::max(0.0, frame_dt);
	if (dt <= 0.0) {
		return;
	}
	const double decay = std::exp(-kErrorDecayRate * dt);
	visual_error_offset_.x *= decay;
	visual_error_offset_.y *= decay;
	visual_error_offset_.z *= decay;
	if (std::abs(visual_error_offset_.x) < kErrorEpsilonMeters &&
		std::abs(visual_error_offset_.y) < kErrorEpsilonMeters &&
		std::abs(visual_error_offset_.z) < kErrorEpsilonMeters) {
		visual_error_offset_ = {0.0, 0.0, 0.0};
	}
}

void FLocalMovementSmoother::OnReconcile(
	const WireVec3& new_curr_pos,
	const FHeightmapSampler* heightmap
) noexcept {
	const WireVec3 old_rendered = SampleVisualPosition(heightmap);

	const double dx = new_curr_pos.x - curr_pos_.x;
	const double dy = new_curr_pos.y - curr_pos_.y;
	const double dz = new_curr_pos.z - curr_pos_.z;
	prev_pos_.x += dx;
	prev_pos_.y += dy;
	prev_pos_.z += dz;
	curr_pos_ = new_curr_pos;

	const WireVec3 new_base = SampleInterpolatedBase(heightmap);
	const WireVec3 err{
		old_rendered.x - new_base.x,
		old_rendered.y - new_base.y,
		old_rendered.z - new_base.z,
	};
	const double err_len = std::sqrt(err.x * err.x + err.y * err.y + err.z * err.z);
	if (err_len > kSnapThresholdMeters) {
		Reset(new_curr_pos);
		return;
	}
	visual_error_offset_ = err;
}

void FLocalMovementSmoother::SyncStepRemainderAndDecay(double step_remainder_sec, double frame_dt) noexcept {
	if (interp_active_) {
		step_elapsed_ = std::clamp(step_remainder_sec, 0.0, FMovementSim::TICK_DT);
	}
	DecayVisualError(frame_dt);
}

void FLocalMovementSmoother::AdvanceRenderFrame(double frame_dt) noexcept {
	const double dt = std::max(0.0, frame_dt);
	if (interp_active_) {
		step_elapsed_ += dt;
		if (step_elapsed_ >= FMovementSim::TICK_DT) {
			step_elapsed_ = FMovementSim::TICK_DT;
			prev_pos_ = curr_pos_;
			interp_active_ = false;
		}
	}
	DecayVisualError(dt);
}

WireVec3 FLocalMovementSmoother::SampleVisualPosition(const FHeightmapSampler* heightmap) const noexcept {
	const WireVec3 base = SampleInterpolatedBase(heightmap);
	return {
		base.x + visual_error_offset_.x,
		base.y + visual_error_offset_.y,
		base.z + visual_error_offset_.z,
	};
}

} // namespace aethervale
