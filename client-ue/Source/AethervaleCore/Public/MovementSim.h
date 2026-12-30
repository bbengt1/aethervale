#pragma once

#include <cstdint>
#include <deque>

#include "AethervaleCoords.h"
#include "AethervaleCoreExport.h"
#include "HeightmapSampler.h"

namespace aethervale {

class FCollisionWorld;
class FZoneLinks;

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
		const FHeightmapSampler* heightmap = nullptr,
		const FCollisionWorld* collision = nullptr,
		const FZoneLinks* zone_links = nullptr,
		uint32_t zone_id = 0
	) noexcept;
};

/// Client-side prediction & authoritative server reconciliation queue.
class AETHERVALECORE_API FMovementPredictor {
public:
	static constexpr size_t MAX_PENDING_INPUTS = 128;

	void Reset(const WireVec3& pos, double yaw_rad) noexcept;

	/// Colliders used by both local prediction and reconciliation replay (not owned; null = none).
	void SetCollisionWorld(const FCollisionWorld* collision) noexcept { collision_ = collision; }

	/// Walkable zone border corridors for the active zone (not owned; null or zone_id == 0 = core +-100 only).
	void SetZoneLinks(const FZoneLinks* zone_links, uint32_t zone_id) noexcept {
		zone_links_ = zone_links;
		zone_id_ = zone_id;
	}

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
	const FCollisionWorld* collision_ = nullptr;
	const FZoneLinks* zone_links_ = nullptr;
	uint32_t zone_id_ = 0;
};


/// Smooths 20 Hz predicted movement steps and authoritative server reconciliations
/// onto 60/120+ FPS render frames without discrete teleporting or rubber-band jolts.
class AETHERVALECORE_API FLocalMovementSmoother {
public:
	static constexpr double kErrorDecayRate = 14.0;
	static constexpr double kSnapThresholdMeters = 3.0;
	static constexpr double kErrorEpsilonMeters = 1e-4;

	void Reset(const WireVec3& pos) noexcept;

	/// Called whenever the 20 Hz movement predictor advances one fixed tick.
	void OnSimulationStep(const WireVec3& new_curr_pos) noexcept;

	/// Called immediately after FMovementPredictor::Reconcile() so any server
	/// correction is absorbed into an exponentially decaying visual offset.
	void OnReconcile(
		const WireVec3& new_curr_pos,
		const FHeightmapSampler* heightmap = nullptr
	) noexcept;

	/// Sets the sub-tick elapsed time within the current 50 ms step after a
	/// simulation step fired on this frame, and decays any reconciliation offset.
	void SyncStepRemainderAndDecay(double step_remainder_sec, double frame_dt) noexcept;

	/// Advances sub-tick interpolation and decays any reconciliation offset on
	/// render frames where no 20 Hz simulation step fired (including mid-tick release).
	void AdvanceRenderFrame(double frame_dt) noexcept;

	/// Evaluates the smooth render-frame position in Wire meters.
	WireVec3 SampleVisualPosition(const FHeightmapSampler* heightmap = nullptr) const noexcept;

	const WireVec3& VisualErrorOffset() const noexcept { return visual_error_offset_; }
	bool IsInterpolating() const noexcept { return interp_active_; }

private:
	WireVec3 SampleInterpolatedBase(const FHeightmapSampler* heightmap) const noexcept;
	void DecayVisualError(double frame_dt) noexcept;

	WireVec3 prev_pos_{};
	WireVec3 curr_pos_{};
	WireVec3 visual_error_offset_{};
	double step_elapsed_ = 0.0;
	bool interp_active_ = false;
};

} // namespace aethervale
