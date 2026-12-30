#include "BiomeScatter.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace aethervale {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kRadToDeg = 180.0 / kPi;

/// Deterministic SplitMix64 PRNG — identical across Linux, macOS, and Windows.
class DeterministicRng {
public:
	explicit DeterministicRng(uint64_t seed) noexcept : state_(seed ? seed : 0x9E3779B97F4A7C15ULL) {}

	uint64_t NextU64() noexcept {
		uint64_t z = (state_ += 0x9E3779B97F4A7C15ULL);
		z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
		z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
		return z ^ (z >> 31);
	}

	double NextUnit() noexcept {
		// 53-bit precision uniform double in [0, 1).
		return static_cast<double>(NextU64() >> 11) * (1.0 / 9007199254740992.0);
	}

	double Range(double lo, double hi) noexcept {
		return lo + (hi - lo) * NextUnit();
	}

private:
	uint64_t state_;
};

struct Point2D {
	double x;
	double z;
};

/// Simple 2D spatial hash grid for O(1) Poisson-disk minimum-spacing checks.
class SpatialHash2D {
public:
	explicit SpatialHash2D(double cell_size) noexcept
		: cell_size_(std::max(0.5, cell_size)), inv_cell_(1.0 / cell_size_) {}

	bool HasNeighborWithin(double x, double z, double min_dist) const noexcept {
		const double min_dist_sq = min_dist * min_dist;
		const int32_t cx = CellCoord(x);
		const int32_t cz = CellCoord(z);
		const int32_t span = static_cast<int32_t>(std::ceil(min_dist * inv_cell_));
		for (int32_t dz = -span; dz <= span; ++dz) {
			for (int32_t dx = -span; dx <= span; ++dx) {
				const auto it = cells_.find(PackKey(cx + dx, cz + dz));
				if (it == cells_.end()) {
					continue;
				}
				for (const Point2D& p : it->second) {
					const double ddx = x - p.x;
					const double ddz = z - p.z;
					if (ddx * ddx + ddz * ddz < min_dist_sq) {
						return true;
					}
				}
			}
		}
		return false;
	}

	void Insert(double x, double z) {
		cells_[PackKey(CellCoord(x), CellCoord(z))].push_back({x, z});
	}

private:
	int32_t CellCoord(double v) const noexcept {
		return static_cast<int32_t>(std::floor(v * inv_cell_));
	}

	static uint64_t PackKey(int32_t cx, int32_t cz) noexcept {
		return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) |
		       static_cast<uint64_t>(static_cast<uint32_t>(cz));
	}

	double cell_size_;
	double inv_cell_;
	std::unordered_map<uint64_t, std::vector<Point2D>> cells_;
};

} // namespace

BiomeScatterConfig DefaultBiomeScatterConfig(uint32_t zone_id) {
	BiomeScatterConfig cfg;
	cfg.zone_id = (zone_id == 2) ? 2u : 1u;

	if (cfg.zone_id == 2) {
		// Zone 2: Ashenwood Hollow — misty highland pine forest (dense conifers + sword fern understory).
		cfg.seed = 0xAE74E21502ULL;
		cfg.bounds_min_m = -96.0;
		cfg.bounds_max_m = 96.0;
		cfg.canopy_min_spacing_m = 6.0;
		cfg.canopy_max_slope_deg = 32.0;
		cfg.pine_max_elevation_m = 24.0;
		cfg.oak_max_elevation_m = 20.0; // Zone 2 maps OakTree slot to Subalpine Pine.
		cfg.target_pines = 165;
		cfg.target_oaks = 85;
		cfg.target_boulders = 115;
		cfg.target_shrubs = 220;
		cfg.target_grass = 1000;

		// ADR-0016 §2.2 mandatory exclusion radii:
		// Sanctuary >= 12 m, NPCs >= 8 m, Runestone Portal >= 9 m.
		// Exact Zone 2 NPC, portal, and mob/boss anchors from server/src/zone/mod.rs
		cfg.exclusions = {
			{  0.0,   0.0, 12.0, false }, // Ashenwood sanctuary / spawn clearing
			{ -5.0,  -4.0, 10.5, false }, // Ranger Lyra (Quest Giver — extra crown clearance)
			{  5.0,  -4.0, 10.5, false }, // Quartermaster Bram (Vendor — extra crown clearance)
			{-14.0,  12.0,  9.5, false }, // Zone 2 Runestone Portal back to Zone 1
			{ 14.0,  12.0,  9.5, false }, // Zone 2 Runestone Portal to Kingsmarket (portal_z2_to_z3)
			{ 24.0, -18.0,  5.5, false }, // Ashen Stalker 1
			{-26.0, -22.0,  5.5, false }, // Ashen Stalker 2
			{ 18.0,  26.0,  5.5, false }, // Ashen Stalker 3
			{-34.0,  24.0,  5.5, false }, // Highland mob clearing 4
			{ 36.0, -32.0,  5.5, false }, // Highland mob clearing 5
			{  0.0, -58.0,  8.0, false }, // Hollow Ravager mini-boss arena
		};
	} else {
		// Zone 1: Aethervale Starter Valley — temperate fantasy valley woodland.
		cfg.seed = 0xAE74E21501ULL;
		cfg.bounds_min_m = -94.0;
		cfg.bounds_max_m = 94.0;
		cfg.canopy_min_spacing_m = 6.5;
		cfg.canopy_max_slope_deg = 32.0;
		cfg.pine_max_elevation_m = 20.0;
		cfg.oak_max_elevation_m = 11.5;
		cfg.target_pines = 120;
		cfg.target_oaks = 70;
		cfg.target_boulders = 95;
		cfg.target_shrubs = 180;
		cfg.target_grass = 1200;

		// ADR-0016 §2.2 mandatory exclusion radii:
		// Sanctuary >= 12 m, NPCs >= 8 m, Runestone Portal >= 9 m, plus combat clearings.
		cfg.exclusions = {
			{  0.0,   0.0, 12.0, false }, // Starter Sanctuary spawn clearing
			{ -4.5,  -3.5,  8.0, false }, // Captain Aldric (Quest Giver)
			{  4.5,  -3.5,  8.0, false }, // Merchant Mara (Vendor)
			{ 58.0, -52.0,  9.5, false }, // Zone 1 Runestone Portal to Ashenwood Hollow
			{-58.0, -52.0,  9.5, false }, // Zone 1 Runestone Portal to Kingsmarket (portal_z1_to_z3)
			{  8.0,  -8.0,  5.5, false }, // Training Dummy
			{ 20.0, -20.0,  5.5, false }, // Timber Wolf 1
			{-22.0, -18.0,  5.5, false }, // Timber Wolf 2
			{ 15.0,  24.0,  5.5, false }, // Timber Wolf 3
			{-28.0,  22.0,  5.5, false }, // Wild Boar 1
			{ 32.0, -30.0,  5.5, false }, // Wild Boar 2
		};
	}

	return cfg;
}

double SampleSlopeDegrees(
	const FHeightmapSampler& sampler,
	double wx,
	double wz,
	double step_m) noexcept {
	const double h = std::max(0.25, step_m);
	const double hx0 = sampler.HeightAtWireMeters(wx - h, wz);
	const double hx1 = sampler.HeightAtWireMeters(wx + h, wz);
	const double hz0 = sampler.HeightAtWireMeters(wx, wz - h);
	const double hz1 = sampler.HeightAtWireMeters(wx, wz + h);
	const double ddx = (hx1 - hx0) / (2.0 * h);
	const double ddz = (hz1 - hz0) / (2.0 * h);
	const double grad = std::sqrt(ddx * ddx + ddz * ddz);
	return std::atan(grad) * kRadToDeg;
}

double DistanceToSegment2D(
	double px,
	double pz,
	double ax,
	double az,
	double bx,
	double bz) noexcept {
	const double abx = bx - ax;
	const double abz = bz - az;
	const double len_sq = abx * abx + abz * abz;
	double t = 0.0;
	if (len_sq > 1e-12) {
		t = ((px - ax) * abx + (pz - az) * abz) / len_sq;
		t = std::clamp(t, 0.0, 1.0);
	}
	const double cx = ax + t * abx;
	const double cz = az + t * abz;
	const double dx = px - cx;
	const double dz = pz - cz;
	return std::sqrt(dx * dx + dz * dz);
}

bool IsExcludedByBiomeMasks(
	double wx,
	double wz,
	EBiomeLayer layer,
	const BiomeScatterConfig& cfg) noexcept {
	for (const ExclusionCircle& ex : cfg.exclusions) {
		if (ex.canopy_only && layer != EBiomeLayer::Canopy) {
			continue;
		}
		const double dx = wx - ex.wire_x;
		const double dz = wz - ex.wire_z;
		if (dx * dx + dz * dz < ex.radius_meters * ex.radius_meters) {
			return true;
		}
	}

	const double min_corridor = std::max(0.0, cfg.min_trail_corridor_m);
	for (const TrailSegment& seg : cfg.trails) {
		const double half_w = std::max(seg.half_width_meters, min_corridor);
		if (DistanceToSegment2D(wx, wz, seg.ax, seg.az, seg.bx, seg.bz) < half_w) {
			return true;
		}
	}

	return false;
}

BiomeScatterResult GenerateBiomeScatter(
	const FHeightmapSampler& sampler,
	const BiomeScatterConfig& cfg) {
	BiomeScatterResult out;
	out.zone_id = cfg.zone_id;
	out.seed = cfg.seed;

	if (!sampler.IsLoaded() || cfg.bounds_max_m <= cfg.bounds_min_m) {
		return out;
	}

	DeterministicRng rng(cfg.seed);
	const double canopy_spacing = std::max(6.0, cfg.canopy_min_spacing_m);
	SpatialHash2D canopy_grid(canopy_spacing);
	SpatialHash2D boulder_grid(3.2);
	SpatialHash2D shrub_grid(1.6);

	std::vector<Point2D> affinity_anchors;
	affinity_anchors.reserve(cfg.target_pines + cfg.target_oaks + cfg.target_boulders);
	out.instances.reserve(
		cfg.target_pines + cfg.target_oaks + cfg.target_boulders + cfg.target_shrubs + cfg.target_grass);

	// Layer 1A: Primary Canopy — Pine / Highland Conifers
	uint32_t pines_placed = 0;
	const uint32_t pine_attempts = std::max(1200u, cfg.target_pines * 18u);
	for (uint32_t attempt = 0; attempt < pine_attempts && pines_placed < cfg.target_pines; ++attempt) {
		const double wx = rng.Range(cfg.bounds_min_m, cfg.bounds_max_m);
		const double wz = rng.Range(cfg.bounds_min_m, cfg.bounds_max_m);
		if (IsExcludedByBiomeMasks(wx, wz, EBiomeLayer::Canopy, cfg)) {
			continue;
		}
		if (canopy_grid.HasNeighborWithin(wx, wz, canopy_spacing)) {
			continue;
		}
		const double wy = sampler.HeightAtWireMeters(wx, wz);
		if (wy <= cfg.water_level_m + cfg.canopy_water_margin_m || wy > cfg.pine_max_elevation_m) {
			continue;
		}
		const double slope = SampleSlopeDegrees(sampler, wx, wz);
		if (slope > cfg.canopy_max_slope_deg) {
			continue;
		}

		const double scale = rng.Range(0.88, 1.48);
		BiomeScatterInstance inst;
		inst.layer = EBiomeLayer::Canopy;
		inst.kind = EBiomePropKind::PineTree;
		inst.wire_x = wx;
		inst.wire_y = wy;
		inst.wire_z = wz;
		inst.slope_deg = slope;
		inst.yaw_deg = rng.Range(0.0, 360.0);
		inst.scale_x = scale;
		inst.scale_y = scale;
		inst.scale_z = scale;

		canopy_grid.Insert(wx, wz);
		affinity_anchors.push_back({wx, wz});
		out.instances.push_back(inst);
		++out.canopy_count;
		++pines_placed;
	}

	// Layer 1B: Secondary Canopy — Valley Oaks (Zone 1) or Subalpine Pines (Zone 2)
	uint32_t oaks_placed = 0;
	const uint32_t oak_attempts = std::max(900u, cfg.target_oaks * 18u);
	for (uint32_t attempt = 0; attempt < oak_attempts && oaks_placed < cfg.target_oaks; ++attempt) {
		const double wx = rng.Range(cfg.bounds_min_m + 4.0, cfg.bounds_max_m - 4.0);
		const double wz = rng.Range(cfg.bounds_min_m + 4.0, cfg.bounds_max_m - 4.0);
		if (IsExcludedByBiomeMasks(wx, wz, EBiomeLayer::Canopy, cfg)) {
			continue;
		}
		if (canopy_grid.HasNeighborWithin(wx, wz, canopy_spacing)) {
			continue;
		}
		const double wy = sampler.HeightAtWireMeters(wx, wz);
		if (wy <= cfg.water_level_m + cfg.canopy_water_margin_m || wy > cfg.oak_max_elevation_m) {
			continue;
		}
		const double slope = SampleSlopeDegrees(sampler, wx, wz);
		if (slope > cfg.canopy_max_slope_deg) {
			continue;
		}

		const double scale = rng.Range(0.92, 1.38);
		BiomeScatterInstance inst;
		inst.layer = EBiomeLayer::Canopy;
		inst.kind = EBiomePropKind::OakTree;
		inst.wire_x = wx;
		inst.wire_y = wy;
		inst.wire_z = wz;
		inst.slope_deg = slope;
		inst.yaw_deg = rng.Range(0.0, 360.0);
		inst.scale_x = scale;
		inst.scale_y = scale;
		inst.scale_z = scale;

		canopy_grid.Insert(wx, wz);
		affinity_anchors.push_back({wx, wz});
		out.instances.push_back(inst);
		++out.canopy_count;
		++oaks_placed;
	}

	// Layer 3A: Boulders & Basalt Outcrops (placed before understory so ferns can cluster around rocks too)
	uint32_t boulders_placed = 0;
	const uint32_t boulder_attempts = std::max(800u, cfg.target_boulders * 14u);
	for (uint32_t attempt = 0; attempt < boulder_attempts && boulders_placed < cfg.target_boulders; ++attempt) {
		const double wx = rng.Range(cfg.bounds_min_m, cfg.bounds_max_m);
		const double wz = rng.Range(cfg.bounds_min_m, cfg.bounds_max_m);
		if (IsExcludedByBiomeMasks(wx, wz, EBiomeLayer::GroundCover, cfg)) {
			continue;
		}
		if (boulder_grid.HasNeighborWithin(wx, wz, 2.8)) {
			continue;
		}
		const double wy = sampler.HeightAtWireMeters(wx, wz);
		if (wy <= cfg.water_level_m + cfg.boulder_water_margin_m) {
			continue;
		}
		const double slope = SampleSlopeDegrees(sampler, wx, wz);
		if (slope > cfg.boulder_max_slope_deg) {
			continue;
		}

		BiomeScatterInstance inst;
		inst.layer = EBiomeLayer::GroundCover;
		inst.kind = EBiomePropKind::Boulder;
		inst.wire_x = wx;
		inst.wire_y = wy;
		inst.wire_z = wz;
		inst.slope_deg = slope;
		inst.yaw_deg = rng.Range(0.0, 360.0);
		inst.pitch_deg = rng.Range(-8.0, 8.0);
		inst.roll_deg = rng.Range(-8.0, 8.0);
		inst.scale_x = rng.Range(0.70, 2.05);
		inst.scale_y = rng.Range(0.65, 1.95);
		inst.scale_z = rng.Range(0.45, 1.25);

		boulder_grid.Insert(wx, wz);
		affinity_anchors.push_back({wx, wz});
		out.instances.push_back(inst);
		++out.ground_cover_count;
		++boulders_placed;
	}

	// Layer 2: Understory — Ferns & Woodland Shrubs (75% affinity ring 1.5-4.5 m around trunks/rocks, 25% shaded hollows)
	uint32_t shrubs_placed = 0;
	const uint32_t affinity_target = (cfg.target_shrubs * 3u) / 4u;
	const uint32_t shrub_attempts = std::max(1400u, cfg.target_shrubs * 14u);
	for (uint32_t attempt = 0; attempt < shrub_attempts && shrubs_placed < cfg.target_shrubs; ++attempt) {
		const bool use_affinity = (!affinity_anchors.empty() && shrubs_placed < affinity_target);
		double wx = 0.0;
		double wz = 0.0;
		if (use_affinity) {
			const size_t idx = static_cast<size_t>(rng.NextU64() % affinity_anchors.size());
			const Point2D& anchor = affinity_anchors[idx];
			const double angle = rng.Range(0.0, 2.0 * kPi);
			const double radius = rng.Range(cfg.affinity_min_radius_m, cfg.affinity_max_radius_m);
			wx = anchor.x + std::cos(angle) * radius;
			wz = anchor.z + std::sin(angle) * radius;
			if (wx < cfg.bounds_min_m || wx > cfg.bounds_max_m || wz < cfg.bounds_min_m || wz > cfg.bounds_max_m) {
				continue;
			}
		} else {
			wx = rng.Range(cfg.bounds_min_m + 4.0, cfg.bounds_max_m - 4.0);
			wz = rng.Range(cfg.bounds_min_m + 4.0, cfg.bounds_max_m - 4.0);
		}

		if (IsExcludedByBiomeMasks(wx, wz, EBiomeLayer::Understory, cfg)) {
			continue;
		}
		if (shrub_grid.HasNeighborWithin(wx, wz, 1.4)) {
			continue;
		}
		const double wy = sampler.HeightAtWireMeters(wx, wz);
		if (wy <= cfg.water_level_m + cfg.understory_water_margin_m) {
			continue;
		}
		const double slope = SampleSlopeDegrees(sampler, wx, wz);
		if (slope > cfg.understory_max_slope_deg) {
			continue;
		}

		const double s = rng.Range(0.70, 1.35);
		BiomeScatterInstance inst;
		inst.layer = EBiomeLayer::Understory;
		inst.kind = EBiomePropKind::Shrub;
		inst.wire_x = wx;
		inst.wire_y = wy;
		inst.wire_z = wz;
		inst.slope_deg = slope;
		inst.yaw_deg = rng.Range(0.0, 360.0);
		inst.scale_x = s;
		inst.scale_y = s;
		inst.scale_z = s * rng.Range(0.85, 1.15);
		inst.has_affinity_anchor = use_affinity;

		shrub_grid.Insert(wx, wz);
		out.instances.push_back(inst);
		++out.understory_count;
		if (use_affinity) {
			++out.affinity_understory_count;
		}
		++shrubs_placed;
	}

	// Layer 3B: Ground Cover — Dense Woodland Grass & Mossy Tufts (clustered around trunks/rocks + meadow contours)
	uint32_t grass_placed = 0;
	const uint32_t grass_affinity_target = (cfg.target_grass * 2u) / 3u;
	const uint32_t grass_attempts = std::max(2200u, cfg.target_grass * 12u);
	for (uint32_t attempt = 0; attempt < grass_attempts && grass_placed < cfg.target_grass; ++attempt) {
		const bool use_affinity = (!affinity_anchors.empty() && grass_placed < grass_affinity_target);
		double wx = 0.0;
		double wz = 0.0;
		if (use_affinity) {
			const size_t idx = static_cast<size_t>(rng.NextU64() % affinity_anchors.size());
			const Point2D& anchor = affinity_anchors[idx];
			const double angle = rng.Range(0.0, 2.0 * kPi);
			const double radius = rng.Range(1.2, 5.2);
			wx = anchor.x + std::cos(angle) * radius;
			wz = anchor.z + std::sin(angle) * radius;
			if (wx < cfg.bounds_min_m || wx > cfg.bounds_max_m || wz < cfg.bounds_min_m || wz > cfg.bounds_max_m) {
				continue;
			}
		} else {
			wx = rng.Range(cfg.bounds_min_m + 6.0, cfg.bounds_max_m - 6.0);
			wz = rng.Range(cfg.bounds_min_m + 6.0, cfg.bounds_max_m - 6.0);
		}

		if (IsExcludedByBiomeMasks(wx, wz, EBiomeLayer::GroundCover, cfg)) {
			continue;
		}
		const double wy = sampler.HeightAtWireMeters(wx, wz);
		if (wy <= cfg.water_level_m + cfg.understory_water_margin_m) {
			continue;
		}
		const double slope = SampleSlopeDegrees(sampler, wx, wz);
		if (slope > cfg.understory_max_slope_deg) {
			continue;
		}

		const double s = rng.Range(0.72, 1.38);
		BiomeScatterInstance inst;
		inst.layer = EBiomeLayer::GroundCover;
		inst.kind = EBiomePropKind::GrassClump;
		inst.wire_x = wx;
		inst.wire_y = wy;
		inst.wire_z = wz;
		inst.slope_deg = slope;
		inst.yaw_deg = rng.Range(0.0, 360.0);
		inst.scale_x = s;
		inst.scale_y = s;
		inst.scale_z = s * rng.Range(0.82, 1.22);
		inst.has_affinity_anchor = use_affinity;

		out.instances.push_back(inst);
		++out.ground_cover_count;
		++grass_placed;
	}

	return out;
}

} // namespace aethervale
