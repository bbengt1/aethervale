#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "AethervaleCoreExport.h"

namespace aethervale {

struct FZoneLinkVec2 {
	double x = 0.0;
	double z = 0.0;
};

struct FZoneLinkProjection {
	double u = 0.0;
	double lat = 0.0;
};

/// One validated straight road corridor connecting two adjacent zones (ADR-0023 §8.1-8.2).
struct AETHERVALECORE_API FZoneLink {
	std::string id;
	uint32_t zone_ids[2] = {0, 0};
	double start_x = 0.0;
	double start_z = 0.0;
	double end_x = 0.0;
	double end_z = 0.0;
	double width = 8.0;
	double dir_x = 1.0;
	double dir_z = 0.0;
	double length = 40.0;

	/// Distance u along the link and lateral offset of a world point (wx, wz).
	FZoneLinkProjection Project(double wx, double wz) const noexcept;

	/// Returns the owning zone id for a world point strictly inside the corridor, or 0 if outside.
	uint32_t OwnerAtWorld(double wx, double wz) const noexcept;
};

/// Shared zone-border link table and movement constraint matching server/src/zone_links.rs 1:1.
class AETHERVALECORE_API FZoneLinks {
public:
	static constexpr uint32_t SUPPORTED_VERSION = 1;
	static constexpr double CORRIDOR_LENGTH = 40.0;
	static constexpr double HANDOFF_U = 20.0;
	static constexpr double SIDE_MARGIN = 0.4;
	static constexpr double CORE_MIN = -100.0;
	static constexpr double CORE_MAX = 100.0;
	static constexpr double EPS = 1e-6;

	FZoneLinks();

	/// Overrides or registers a zone's world_origin [x, z] in wire meters.
	void SetZoneOrigin(uint32_t zone_id, double origin_x, double origin_z);

	/// Parses and validates protocol/terrain/zone_links.json. Rejects any unknown version.
	bool ParseJson(const std::string& json, std::string* out_error = nullptr);

	/// Loads and validates a zone_links.json file from disk.
	bool LoadFromFile(const std::string& file_path, std::string* out_error = nullptr);

	void Clear() noexcept { links_.clear(); }
	bool IsEmpty() const noexcept { return links_.empty(); }
	const std::vector<FZoneLink>& Links() const noexcept { return links_; }
	const FZoneLink* FindLink(const std::string& id) const noexcept;

	FZoneLinkVec2 Origin(uint32_t zone_id) const noexcept;
	FZoneLinkVec2 ToWorld(uint32_t zone_id, double local_x, double local_z) const noexcept;
	FZoneLinkVec2 ToLocal(uint32_t zone_id, double world_x, double world_z) const noexcept;

	/// True when a local position is inside the zone core or a corridor attached to zone_id
	/// (keeping centers at least SIDE_MARGIN inside corridor sides).
	bool IsWalkable(uint32_t zone_id, double local_x, double local_z) const noexcept;

	/// True when a saved/authoritative local position is inside the core or an attached corridor.
	bool IsPositionAllowed(uint32_t zone_id, double local_x, double local_z) const noexcept;

	/// Constrains a move from -> to (local XZ) to the zone's core plus its corridors,
	/// keeping centers SIDE_MARGIN inside corridor sides and sliding along boundaries.
	FZoneLinkVec2 ConstrainMove(
		uint32_t zone_id,
		double from_x,
		double from_z,
		double to_x,
		double to_z
	) const noexcept;

	/// Clamps an authoritative/saved position into the zone's allowed area without collapsing
	/// valid corridor positions back to +-100.
	FZoneLinkVec2 ClampPosition(uint32_t zone_id, double local_x, double local_z) const noexcept;

private:
	bool CorridorContainsLocal(uint32_t zone_id, double local_x, double local_z, double margin) const noexcept;

	std::vector<FZoneLink> links_;
	std::vector<std::pair<uint32_t, FZoneLinkVec2>> origins_;
};

} // namespace aethervale
