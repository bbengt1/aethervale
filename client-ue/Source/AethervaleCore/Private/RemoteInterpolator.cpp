#include "RemoteInterpolator.h"

#include <algorithm>
#include <cmath>

namespace aethervale {

FRemoteInterpolator::FRemoteInterpolator(double interp_delay_sec) noexcept
	: interp_delay_sec_(std::max(0.0, interp_delay_sec)) {}

void FRemoteInterpolator::Clear() noexcept {
	buffer_.clear();
}

void FRemoteInterpolator::PushSnapshot(double timestamp_sec, const WireVec3& pos, double yaw_rad) {
	const double clean_yaw = FAethervaleCoords::NormalizeRadians(yaw_rad);
	if (!buffer_.empty() && timestamp_sec <= buffer_.back().timestamp_sec) {
		buffer_.back() = {timestamp_sec, pos, clean_yaw};
		return;
	}
	if (buffer_.size() >= MAX_SNAPSHOTS) {
		buffer_.pop_front();
	}
	buffer_.push_back({timestamp_sec, pos, clean_yaw});
}

double FRemoteInterpolator::LerpAngleRad(double a, double b, double t) noexcept {
	const double clamped_t = std::clamp(t, 0.0, 1.0);
	const double diff = FAethervaleCoords::NormalizeRadians(b - a);
	return FAethervaleCoords::NormalizeRadians(a + diff * clamped_t);
}

std::optional<FInterpolatedPose> FRemoteInterpolator::Sample(double now_sec) const noexcept {
	if (buffer_.empty()) {
		return std::nullopt;
	}
	if (buffer_.size() == 1) {
		return FInterpolatedPose{buffer_.front().position, buffer_.front().yaw_rad};
	}

	const double render_time = now_sec - interp_delay_sec_;
	if (render_time <= buffer_.front().timestamp_sec) {
		return FInterpolatedPose{buffer_.front().position, buffer_.front().yaw_rad};
	}
	if (render_time >= buffer_.back().timestamp_sec) {
		return FInterpolatedPose{buffer_.back().position, buffer_.back().yaw_rad};
	}

	for (size_t i = 0; i + 1 < buffer_.size(); ++i) {
		const FRemoteSnapshot& a = buffer_[i];
		const FRemoteSnapshot& b = buffer_[i + 1];
		if (render_time >= a.timestamp_sec && render_time <= b.timestamp_sec) {
			const double span = b.timestamp_sec - a.timestamp_sec;
			const double t = (span > 1e-9) ? std::clamp((render_time - a.timestamp_sec) / span, 0.0, 1.0) : 1.0;
			WireVec3 pos{
				a.position.x + (b.position.x - a.position.x) * t,
				a.position.y + (b.position.y - a.position.y) * t,
				a.position.z + (b.position.z - a.position.z) * t,
			};
			const double yaw = LerpAngleRad(a.yaw_rad, b.yaw_rad, t);
			return FInterpolatedPose{pos, yaw};
		}
	}

	return FInterpolatedPose{buffer_.back().position, buffer_.back().yaw_rad};
}

} // namespace aethervale
