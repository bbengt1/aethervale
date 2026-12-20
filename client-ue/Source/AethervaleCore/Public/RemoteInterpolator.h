#pragma once

#include <cstddef>
#include <deque>
#include <optional>

#include "AethervaleCoords.h"
#include "AethervaleCoreExport.h"

namespace aethervale {

struct FRemoteSnapshot {
	double timestamp_sec = 0.0;
	WireVec3 position{};
	double yaw_rad = 0.0;
};

struct FInterpolatedPose {
	WireVec3 position{};
	double yaw_rad = 0.0;
};

/// 100 ms buffered snapshot interpolator for remote players and NPCs.
class AETHERVALECORE_API FRemoteInterpolator {
public:
	static constexpr double DEFAULT_INTERP_DELAY_SEC = 0.10;
	static constexpr size_t MAX_SNAPSHOTS = 32;

	explicit FRemoteInterpolator(double interp_delay_sec = DEFAULT_INTERP_DELAY_SEC) noexcept;

	void Clear() noexcept;
	void PushSnapshot(double timestamp_sec, const WireVec3& pos, double yaw_rad);
	std::optional<FInterpolatedPose> Sample(double now_sec) const noexcept;
	size_t SnapshotCount() const noexcept { return buffer_.size(); }

	static double LerpAngleRad(double a, double b, double t) noexcept;

private:
	double interp_delay_sec_ = DEFAULT_INTERP_DELAY_SEC;
	std::deque<FRemoteSnapshot> buffer_;
};

} // namespace aethervale
