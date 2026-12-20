#pragma once

#include <cmath>
#include <numbers>

namespace aethervale {

struct WireVec3 {
	double x = 0.0;
	double y = 0.0;
	double z = 0.0;
};

struct UnrealVec3 {
	double x = 0.0;
	double y = 0.0;
	double z = 0.0;
};

/// Exact ADR-0009 coordinate conversion between:
///   - Aethervale Wire: Right-Handed, Y-up, meters (yaw=0 -> -Z, +yaw -> left/CCW)
///   - Unreal Engine 5.9: Left-Handed, Z-up, centimeters (Yaw=0 -> +X, +Yaw -> right/CW)
struct FAethervaleCoords {
	static constexpr double METERS_TO_CM = 100.0;
	static constexpr double CM_TO_METERS = 0.01;
	static constexpr double kPi = std::numbers::pi_v<double>;
	static constexpr double RAD_TO_DEG = 180.0 / kPi;
	static constexpr double DEG_TO_RAD = kPi / 180.0;

	static constexpr UnrealVec3 WireToUnrealPos(const WireVec3& w) noexcept {
		return UnrealVec3{
			-w.z * METERS_TO_CM,
			w.x * METERS_TO_CM,
			w.y * METERS_TO_CM,
		};
	}

	static constexpr WireVec3 UnrealToWirePos(const UnrealVec3& u) noexcept {
		return WireVec3{
			u.y * CM_TO_METERS,
			u.z * CM_TO_METERS,
			-u.x * CM_TO_METERS,
		};
	}

	static double NormalizeRadians(double rad) noexcept {
		double r = std::fmod(rad + kPi, 2.0 * kPi);
		if (r < 0.0) {
			r += 2.0 * kPi;
		}
		double out = r - kPi;
		// Normalize -pi to +pi for canonical stability if needed, or keep in [-pi, pi]
		return out;
	}

	static double NormalizeDegrees(double deg) noexcept {
		double d = std::fmod(deg + 180.0, 360.0);
		if (d < 0.0) {
			d += 360.0;
		}
		return d - 180.0;
	}

	static double WireYawToUnrealDeg(double wire_yaw_rad) noexcept {
		return NormalizeDegrees(-NormalizeRadians(wire_yaw_rad) * RAD_TO_DEG);
	}

	static double UnrealDegToWireYaw(double ue_yaw_deg) noexcept {
		return NormalizeRadians(-NormalizeDegrees(ue_yaw_deg) * DEG_TO_RAD);
	}

	static double PlanarDistanceMeters(const WireVec3& a, const WireVec3& b) noexcept {
		const double dx = a.x - b.x;
		const double dz = a.z - b.z;
		return std::sqrt(dx * dx + dz * dz);
	}
};

} // namespace aethervale
