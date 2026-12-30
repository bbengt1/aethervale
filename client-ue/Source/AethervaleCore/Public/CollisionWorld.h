#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "AethervaleCoords.h"
#include "AethervaleCoreExport.h"

namespace aethervale {

class FHeightmapSampler;

/// Static prop collision (ADR-0022, M19.1). Line-for-line port of
/// server/src/collision/mod.rs; rules in protocol/collision.md, expected
/// results in protocol/terrain/collision_golden.json. Wire meters, Y-up.
struct FCollisionConstants {
	static constexpr int COLLIDERS_VERSION = 1;
	static constexpr double PLAYER_COLLISION_RADIUS = 0.4;
	static constexpr double PLAYER_COLLISION_HEIGHT = 1.8;
	static constexpr double NPC_COLLISION_RADIUS = 0.4;
	static constexpr double MAX_SUBSTEP = 0.25;
	static constexpr int MAX_SLIDE_ITERATIONS = 3;
	static constexpr double CONTACT_EPS = 1e-4;
	static constexpr double PUSH_OUT_EPS = 1e-3;
	static constexpr int MAX_PUSH_OUT_PASSES = 4;
	static constexpr double MAX_SUBSTEPS = 4096.0;
	static constexpr size_t MAX_CANDIDATES = 64;
};

struct FCollisionVec2 {
	double x = 0.0;
	double z = 0.0;
};

struct FCollisionBody {
	double radius = FCollisionConstants::PLAYER_COLLISION_RADIUS;
	double height = FCollisionConstants::PLAYER_COLLISION_HEIGHT;
};

enum class EColliderShape { Circle, Obb };

struct FColliderContact {
	double gap = 0.0;      ///< Signed gap; negative when overlapping.
	FCollisionVec2 normal; ///< Outward normal.
};

struct FColliderHit {
	bool hit = false;
	double t = 0.0;        ///< Fraction of the move in [0, 1).
	FCollisionVec2 normal;
};

struct AETHERVALECORE_API FCollider {
	std::string id;
	EColliderShape shape = EColliderShape::Circle;
	double x = 0.0;
	double z = 0.0;
	double r = 0.0;
	double half_w = 0.0; ///< Half size along local X.
	double half_d = 0.0; ///< Half size along local Z.
	double yaw = 0.0;    ///< Radians, same convention as movement yaw.
	double cos_yaw = 1.0;
	double sin_yaw = 0.0;
	double y_min = 0.0;
	double y_max = 0.0;
	bool has_world_object = false;
	uint64_t world_object_id = 0;
	std::string source;
	/// Server schema flag (#240): true for walls, building shells and city walls that block interaction line of sight.
	/// Missing in older zone files, which means false.
	bool blocks_los = false;
	bool active = true;
	FCollisionVec2 bounds_min;
	FCollisionVec2 bounds_max;

	static FCollider MakeCircle(const std::string& id, double x, double z, double r, double y_min, double y_max);
	static FCollider MakeObb(const std::string& id, double x, double z, double half_w, double half_d,
		double yaw_deg, double y_min, double y_max);

	/// Strict overlap of the body [y, y + height] with the band.
	bool OverlapsBand(double y, double height) const noexcept { return y < y_max && y + height > y_min; }
	FCollisionVec2 LocalToWorld(FCollisionVec2 v) const noexcept;
	FColliderContact Gap(FCollisionVec2 p, double radius) const noexcept;
	FColliderHit Sweep(FCollisionVec2 p, FCollisionVec2 d, double radius) const noexcept;
};

class AETHERVALECORE_API FCollisionWorld {
public:
	/// Parses the collider section of a zone file. No `colliders` key gives an
	/// empty world. On failure the world is left empty.
	bool LoadFromZoneJson(const std::string& json, std::string* out_error = nullptr);
	bool LoadFromZoneFile(const std::string& path, std::string* out_error = nullptr);
	void SetColliders(std::vector<FCollider> colliders);
	void Clear() noexcept { colliders_.clear(); }

	const std::vector<FCollider>& Colliders() const noexcept { return colliders_; }
	bool IsEmpty() const noexcept { return colliders_.empty(); }

	/// Enables or disables every collider linked to `object_id`.
	void SetObjectActive(uint64_t object_id, bool active) noexcept;
	void SetAllActive() noexcept;
	/// Whether a mover overlaps any collider linked to `object_id`, active or not.
	bool IsObjectOccupied(uint64_t object_id, FCollisionVec2 p, double y, FCollisionBody body = {}) const noexcept;

	bool IsOverlapping(FCollisionVec2 p, double y, FCollisionBody body = {}) const;
	FCollisionVec2 PushOut(FCollisionVec2 p, double y, FCollisionBody body = {}) const;
	/// Resolves a move from `p` by `d`; returns `p + d` when nothing is in the way.
	FCollisionVec2 Resolve(FCollisionVec2 p, double y, FCollisionVec2 d, FCollisionBody body = {}) const;
	/// Same, but each sub-step also blocks on colliders that overlap the body at
	/// the ground height of that sub-step's intended destination.
	FCollisionVec2 ResolveOnTerrain(FCollisionVec2 p, double y, FCollisionVec2 d, const FHeightmapSampler* terrain,
		FCollisionBody body = {}) const;

private:
	std::vector<size_t> Query(FCollisionVec2 lo, FCollisionVec2 hi, double y, FCollisionBody body,
		const double* destination_y = nullptr) const;
	std::vector<size_t> Around(FCollisionVec2 p, double reach, double y, FCollisionBody body,
		const double* destination_y = nullptr) const;

	std::vector<FCollider> colliders_;
};

struct FCollisionGoldenReport {
	bool loaded = false;
	int cases_run = 0;
	int cases_passed = 0;
	double tolerance = 0.0;
	std::vector<std::string> failures;
};

/// Runs every case of `<terrain_dir>/collision_golden.json` and checks that
/// its header constants equal ours.
AETHERVALECORE_API FCollisionGoldenReport RunCollisionGoldenFile(const std::string& terrain_dir);

} // namespace aethervale
