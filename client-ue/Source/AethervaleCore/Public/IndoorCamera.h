#pragma once

#include "AethervaleCoords.h"

#include <algorithm>
#include <cmath>

namespace aethervale {

/// Axis-aligned interior in wire meters (Y up).
struct FInteriorBounds {
	WireVec3 min;
	WireVec3 max;

	bool Contains(const WireVec3& p, double eps = 0.0) const {
		return p.x >= min.x - eps && p.x <= max.x + eps
			&& p.y >= min.y - eps && p.y <= max.y + eps
			&& p.z >= min.z - eps && p.z <= max.z + eps;
	}
};

namespace indoor_camera {

/// Keeps the camera's near plane and collision probe away from walls, floor and ceiling.
constexpr double kMargin = 0.20;

inline double InsetAxis(double lo, double hi, double margin) {
	return std::min(std::max(0.0, margin), std::max(0.0, (hi - lo) * 0.5));
}

inline FInteriorBounds SafeBounds(const FInteriorBounds& b, double margin = kMargin) {
	FInteriorBounds r = b;
	const double mx = InsetAxis(b.min.x, b.max.x, margin);
	const double my = InsetAxis(b.min.y, b.max.y, margin);
	const double mz = InsetAxis(b.min.z, b.max.z, margin);
	r.min = {b.min.x + mx, b.min.y + my, b.min.z + mz};
	r.max = {b.max.x - mx, b.max.y - my, b.max.z - mz};
	return r;
}

inline double MaxHeight(const FInteriorBounds& b, double margin = kMargin) {
	return SafeBounds(b, margin).max.y;
}

inline WireVec3 ClampPoint(const FInteriorBounds& safe, const WireVec3& p) {
	return {
		std::clamp(p.x, safe.min.x, safe.max.x),
		std::clamp(p.y, safe.min.y, safe.max.y),
		std::clamp(p.z, safe.min.z, safe.max.z),
	};
}

inline WireVec3 Advance(const WireVec3& p, const WireVec3& d, double t) {
	return {p.x + d.x * t, p.y + d.y * t, p.z + d.z * t};
}

/// Longest boom up to desired whose end lies in safe. direction is a unit vector.
/// Returns zero when no part of the requested boom lies inside the safe bounds.
inline double ClampLength(const FInteriorBounds& safe, const WireVec3& origin,
	const WireVec3& direction, double desired) {
	const double limit = std::max(0.0, desired);
	const double o[3] = {origin.x, origin.y, origin.z};
	const double d[3] = {direction.x, direction.y, direction.z};
	const double lo[3] = {safe.min.x, safe.min.y, safe.min.z};
	const double hi[3] = {safe.max.x, safe.max.y, safe.max.z};
	double enter = 0.0;
	double exit = limit;
	for (int i = 0; i < 3; ++i) {
		if (std::abs(d[i]) < 1e-12) {
			if (o[i] < lo[i] || o[i] > hi[i]) {
				return 0.0;
			}
			continue;
		}
		double a = (lo[i] - o[i]) / d[i];
		double b = (hi[i] - o[i]) / d[i];
		if (a > b) {
			std::swap(a, b);
		}
		enter = std::max(enter, a);
		exit = std::min(exit, b);
		if (enter > exit) {
			return 0.0;
		}
	}
	return exit;
}

/// Corrects the rendered camera, including displacement from camera lag.
inline WireVec3 Constrain(const FInteriorBounds& safe, const WireVec3& anchor, const WireVec3& camera) {
	if (safe.Contains(camera)) {
		return camera;
	}
	const WireVec3 start = ClampPoint(safe, anchor);
	const WireVec3 delta{camera.x - start.x, camera.y - start.y, camera.z - start.z};
	const double len = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
	if (len < 1e-12) {
		return start;
	}
	const WireVec3 dir{delta.x / len, delta.y / len, delta.z / len};
	return ClampPoint(safe, Advance(start, dir, ClampLength(safe, start, dir, len)));
}

} // namespace indoor_camera
} // namespace aethervale
