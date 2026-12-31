#pragma once

#include <cstdint>
#include <vector>

#include "AethervaleCoreExport.h"
#include "HeightmapSampler.h"

namespace aethervale {

enum class EBiomeLayer : uint8_t {
	Canopy = 0,
	Understory = 1,
	GroundCover = 2,
};

enum class EBiomePropKind : uint8_t {
	PineTree = 0,
	OakTree = 1,
	Boulder = 2,
	Shrub = 3,
	GrassClump = 4,
};

struct ExclusionCircle {
	double wire_x = 0.0;
	double wire_z = 0.0;
	double radius_meters = 8.0;
	bool canopy_only = false;
};

struct TrailSegment {
	double ax = 0.0;
	double az = 0.0;
	double bx = 0.0;
	double bz = 0.0;
	double half_width_meters = 5.0;
};

/// Authored collider that scattered solid props must avoid.
struct BiomeScatterObstacle {
	double wire_x = 0.0;
	double wire_z = 0.0;
	bool circle = true;
	double radius = 0.0;
	double half_w = 0.0;
	double half_d = 0.0;
	double yaw_deg = 0.0;
};

struct BiomeScatterConfig {
	uint32_t zone_id = 1;
	uint64_t seed = 0xAE74E21501ULL;

	double bounds_min_m = -96.0;
	double bounds_max_m = 96.0;

	double water_level_m = -0.35;
	double canopy_water_margin_m = 0.50;
	double understory_water_margin_m = 0.30;
	double boulder_water_margin_m = 0.08;

	// ADR-0016 §2.2: Poisson-disk canopy spacing 6-10 m, max canopy slope <= 32 deg.
	double canopy_min_spacing_m = 6.5;
	double canopy_max_slope_deg = 32.0;
	double understory_max_slope_deg = 36.0;
	double boulder_max_slope_deg = 42.0;

	double pine_max_elevation_m = 20.0;
	double oak_max_elevation_m = 11.5;

	// Ecological affinity ring around canopy trunks / boulder outcrops (ADR-0016: 1.5-4.5 m).
	double affinity_min_radius_m = 1.5;
	double affinity_max_radius_m = 4.5;

	// Mandatory minimum trail corridor half-width (ADR-0016: >= 5.0 m).
	double min_trail_corridor_m = 5.0;

	uint32_t target_pines = 120;
	uint32_t target_oaks = 70;
	uint32_t target_boulders = 95;
	uint32_t target_shrubs = 180;
	uint32_t target_grass = 360;

	std::vector<ExclusionCircle> exclusions;
	std::vector<TrailSegment> trails;
	std::vector<BiomeScatterObstacle> solid_obstacles;
};

struct BiomeScatterInstance {
	EBiomeLayer layer = EBiomeLayer::Canopy;
	EBiomePropKind kind = EBiomePropKind::PineTree;
	double wire_x = 0.0;
	double wire_y = 0.0;
	double wire_z = 0.0;
	double slope_deg = 0.0;
	double yaw_deg = 0.0;
	double pitch_deg = 0.0;
	double roll_deg = 0.0;
	double scale_x = 1.0;
	double scale_y = 1.0;
	double scale_z = 1.0;
	bool has_affinity_anchor = false;
	/// Original attempt index within this solid prop's layer, before any filtering.
	uint32_t scatter_index = 0;
};

struct BiomeScatterResult {
	uint32_t zone_id = 1;
	uint64_t seed = 0;
	std::vector<BiomeScatterInstance> instances;
	uint32_t canopy_count = 0;
	uint32_t understory_count = 0;
	uint32_t ground_cover_count = 0;
	uint32_t affinity_understory_count = 0;
};

/// Build the default ADR-0016 layered biome configuration for Zone 1 or Zone 2,
/// including sanctuary (>= 12 m), NPC (>= 8 m), and Runestone Portal (>= 9 m) exclusion masks.
AETHERVALECORE_API BiomeScatterConfig DefaultBiomeScatterConfig(uint32_t zone_id);

/// Compute terrain slope angle in degrees at wire coordinates (wx, wz) via central differences.
AETHERVALECORE_API double SampleSlopeDegrees(
	const FHeightmapSampler& sampler,
	double wx,
	double wz,
	double step_m = 1.0) noexcept;

/// Shortest 2D distance from point (px, pz) to segment [(ax, az), (bx, bz)].
AETHERVALECORE_API double DistanceToSegment2D(
	double px,
	double pz,
	double ax,
	double az,
	double bx,
	double bz) noexcept;

/// Returns true if wire point (wx, wz) falls inside any exclusion circle or trail corridor.
AETHERVALECORE_API bool IsExcludedByBiomeMasks(
	double wx,
	double wz,
	EBiomeLayer layer,
	const BiomeScatterConfig& cfg) noexcept;

/// Deterministically generate all four ADR-0016 ecological forest biome layers for a zone.
AETHERVALECORE_API BiomeScatterResult GenerateBiomeScatter(
	const FHeightmapSampler& sampler,
	const BiomeScatterConfig& cfg);

} // namespace aethervale
