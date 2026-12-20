#pragma once

#include <cstdint>
#include <deque>

#include "AethervaleCoords.h"
#include "AethervaleCoreExport.h"
#include "HeightmapSampler.h"

namespace aethervale {

struct FMoveInputCmd {
	uint32_t seq = 0;
	int32_t forward = 0;
	int32_t strafe = 0;
	int32_t turn = 0;
	double yaw_rad = 0.0;
	bool run = true;
	double dt = 0.05;
};

struct FMoveStepResult {
	WireVec3 position{};
	double yaw_rad = 0.0;
	double speed = 0.0;
};

struct FReconcileResult {
	WireVec3 position{};
	double yaw_rad = 0.0;
	double error_meters = 0.0;
	uint32_t replayed_inputs = 0;
};

/// Authoritative movement math matching server/src/protocol/mod.rs & protocol.gd 1:1.
class AETHERVALECORE_API FMovementSim {
public:
	static constexpr double RUN_SPEED = 7.0;
	static constexpr double WALK_SPEED = 2.5;
	static constexpr double BACKPEDAL_SPEED = 4.5;
	static constexpr double TURN_RATE = FAethervaleCoords::kPi;
	static constexpr double TICK_DT = 0.05;
	static constexpr double ZONE_MIN_X = -100.0;
	static constexpr double ZONE_MAX_X = 100.0;
	static constexpr double ZONE_MIN_Z = -100.0;
	static constexpr double ZONE_MAX_Z = 100.0;
	static constexpr double INV_SQRT2 = 0.7071067811865475;

	static WireVec3 ForwardVector(double yaw_rad) noexcept;
	static WireVec3 RightVector(double yaw_rad) noexcept;
	static WireVec3 ClampToZone(const WireVec3& pos) noexcept;

	static FMoveStepResult StepMovement(
		const WireVec3& pos,
		double yaw_rad,
		int32_t forward,
		int32_t strafe,
		bool run,
		double dt = TICK_DT,
		const FHeightmapSampler* heightmap = nullptr
	) noexcept;
};

/// Client-side prediction & authoritative server reconciliation queue.
class AETHERVALECORE_API FMovementPredictor {
public:
	static constexpr size_t MAX_PENDING_INPUTS = 128;

	void Reset(const WireVec3& pos, double yaw_rad) noexcept;

	FMoveStepResult ApplyLocalInput(
		const FMoveInputCmd& cmd,
		const FHeightmapSampler* heightmap = nullptr
	);

	FReconcileResult Reconcile(
		uint32_t ack_seq,
		const WireVec3& auth_pos,
		double auth_yaw_rad,
		const FHeightmapSampler* heightmap = nullptr
	);

	const WireVec3& Position() const noexcept { return position_; }
	double YawRad() const noexcept { return yaw_rad_; }
	size_t PendingCount() const noexcept { return pending_.size(); }

private:
	WireVec3 position_{};
	double yaw_rad_ = 0.0;
	std::deque<FMoveInputCmd> pending_;
};

} // namespace aethervale
