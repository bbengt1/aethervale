#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "AethervaleCoreExport.h"
#include "HeightmapSampler.h"

namespace aethervale {

struct TerrainTileEntry {
	int32_t cx = 0;
	int32_t cz = 0;
	std::string file;
	std::string sha256;
};

struct WorldPartitionGridConfig {
	double cell_size_meters = 255.0;
	double loading_range_meters = 384.0;
	double hlod_range_meters = 768.0;
};

struct TerrainTileManifest {
	uint32_t schema_version = 1;
	uint32_t zone_id = 1;
	uint32_t tile_samples = 256;
	double vertex_spacing = 1.0;
	double min_height = -10.0;
	double height_scale = 0.001;
	double water_level = -0.35;
	double origin_x = -128.0;
	double origin_z = -128.0;
	WorldPartitionGridConfig world_partition{};
	std::vector<TerrainTileEntry> tiles;
};

struct SeamCheckResult {
	bool ok = true;
	size_t seams_checked = 0;
	std::string error;
};

/// Pure C++20 chunked heightmap loader, seam validator, and World Partition grid helper (ADR-0012 Phase 11C).
class AETHERVALECORE_API FTiledHeightmap {
public:
	struct LoadedTile {
		int32_t cx = 0;
		int32_t cz = 0;
		std::string file;
		FHeightmapSampler sampler;
	};

	/// Load and parse protocol/terrain/zone_<id>_tiles.json, load each referenced .r16 tile,
	/// and verify byte-identical shared boundary vertices across all neighboring seams.
	bool LoadFromManifestFile(const std::string& manifest_path, std::string* out_error = nullptr);

	/// Load from an in-memory manifest and raw u16 sample arrays (for deterministic unit/automation tests).
	bool LoadFromManifestAndTiles(
		TerrainTileManifest manifest,
		std::vector<std::vector<uint16_t>> tile_samples,
		std::string* out_error = nullptr);

	bool IsLoaded() const noexcept { return !tiles_.empty(); }
	const TerrainTileManifest& Manifest() const noexcept { return manifest_; }
	const std::vector<LoadedTile>& Tiles() const noexcept { return tiles_; }
	size_t TileCount() const noexcept { return tiles_.size(); }
	double CellSpanMeters() const noexcept;

	/// Find a loaded tile by chunk coordinates (cx, cz), or nullptr if absent.
	const FHeightmapSampler* FindTile(int32_t cx, int32_t cz) const noexcept;

	/// Verify all shared east-west and north-south boundary vertices are byte-identical u16 values.
	SeamCheckResult ValidateSeams() const;

	/// Sample height (wire Y in meters) across the logical tiled heightfield.
	double HeightAtWireMeters(double wx, double wz) const noexcept;

	/// Sample height (UE Z in centimeters) across the logical tiled heightfield.
	double HeightAtUnrealCm(double ux_cm, double uy_cm) const noexcept;

	/// Map wire (x, z) meters to its World Partition streaming cell coordinate (cx, cz).
	std::pair<int32_t, int32_t> WorldToCellCoord(double wx, double wz) const noexcept;

	/// Check whether streaming cell (cx, cz) is within loading_range_meters of viewer (wx, wz).
	bool IsCellInStreamingRange(int32_t cx, int32_t cz, double viewer_wx, double viewer_wz) const noexcept;

	/// Check whether streaming cell (cx, cz) is beyond loading_range_meters but within hlod_range_meters.
	bool ShouldUseHlod(int32_t cx, int32_t cz, double viewer_wx, double viewer_wz) const noexcept;

private:
	double DistanceToCellMeters(int32_t cx, int32_t cz, double wx, double wz) const noexcept;

	TerrainTileManifest manifest_{};
	std::vector<LoadedTile> tiles_;
};

} // namespace aethervale
