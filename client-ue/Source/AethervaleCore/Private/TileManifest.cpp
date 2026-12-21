#include "TileManifest.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace aethervale {

namespace {

/// Minimal stdlib-only JSON cursor for parsing canonical zone_<id>_tiles.json manifests.
class JsonCursor {
public:
	explicit JsonCursor(const std::string& src) : src_(src) {}

	void SkipWs() noexcept {
		while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_]))) {
			++pos_;
		}
	}

	bool Consume(char expected) noexcept {
		SkipWs();
		if (pos_ < src_.size() && src_[pos_] == expected) {
			++pos_;
			return true;
		}
		return false;
	}

	char Peek() noexcept {
		SkipWs();
		return (pos_ < src_.size()) ? src_[pos_] : '\0';
	}

	bool ParseString(std::string& out) {
		SkipWs();
		if (pos_ >= src_.size() || src_[pos_] != '"') {
			return false;
		}
		++pos_;
		out.clear();
		while (pos_ < src_.size()) {
			const char ch = src_[pos_++];
			if (ch == '"') {
				return true;
			}
			if (ch == '\\') {
				if (pos_ >= src_.size()) {
					return false;
				}
				const char esc = src_[pos_++];
				switch (esc) {
					case '"': out.push_back('"'); break;
					case '\\': out.push_back('\\'); break;
					case '/': out.push_back('/'); break;
					case 'n': out.push_back('\n'); break;
					case 'r': out.push_back('\r'); break;
					case 't': out.push_back('\t'); break;
					default: out.push_back(esc); break;
				}
			} else {
				out.push_back(ch);
			}
		}
		return false;
	}

	bool ParseNumber(double& out) {
		SkipWs();
		if (pos_ >= src_.size()) {
			return false;
		}
		const char* start = src_.c_str() + pos_;
		char* end = nullptr;
		const double val = std::strtod(start, &end);
		if (end == start || !std::isfinite(val)) {
			return false;
		}
		pos_ = static_cast<size_t>(end - src_.c_str());
		out = val;
		return true;
	}

	bool SkipValue() {
		SkipWs();
		if (pos_ >= src_.size()) {
			return false;
		}
		const char ch = src_[pos_];
		if (ch == '"') {
			std::string dummy;
			return ParseString(dummy);
		}
		if (ch == '{') {
			++pos_;
			if (Consume('}')) {
				return true;
			}
			while (true) {
				std::string key;
				if (!ParseString(key) || !Consume(':') || !SkipValue()) {
					return false;
				}
				if (Consume('}')) {
					return true;
				}
				if (!Consume(',')) {
					return false;
				}
			}
		}
		if (ch == '[') {
			++pos_;
			if (Consume(']')) {
				return true;
			}
			while (true) {
				if (!SkipValue()) {
					return false;
				}
				if (Consume(']')) {
					return true;
				}
				if (!Consume(',')) {
					return false;
				}
			}
		}
		if (src_.compare(pos_, 4, "true") == 0) { pos_ += 4; return true; }
		if (src_.compare(pos_, 5, "false") == 0) { pos_ += 5; return true; }
		if (src_.compare(pos_, 4, "null") == 0) { pos_ += 4; return true; }
		double num = 0.0;
		return ParseNumber(num);
	}

private:
	const std::string& src_;
	size_t pos_ = 0;
};

bool IsSafeRelativeTileFilename(const std::string& file) {
	if (file.empty() || file[0] == '/' || file[0] == '\\') {
		return false;
	}
	if (file.size() >= 2 && std::isalpha(static_cast<unsigned char>(file[0])) && file[1] == ':') {
		return false;
	}
	if (file.find("..") != std::string::npos) {
		return false;
	}
	return true;
}

std::string ParentDirectory(const std::string& path) {
	const size_t sep = path.find_last_of("/\\");
	if (sep == std::string::npos) {
		return ".";
	}
	return path.substr(0, sep);
}

bool ParseManifestJson(const std::string& json_text, TerrainTileManifest& out, std::string* out_error) {
	JsonCursor cur(json_text);
	if (!cur.Consume('{')) {
		if (out_error) { *out_error = "Manifest root must be a JSON object"; }
		return false;
	}

	bool has_tiles = false;
	if (!cur.Consume('}')) {
		while (true) {
			std::string key;
			if (!cur.ParseString(key) || !cur.Consume(':')) {
				if (out_error) { *out_error = "Malformed JSON key/value in tile manifest"; }
				return false;
			}

			double num = 0.0;
			if (key == "schema_version") {
				if (!cur.ParseNumber(num)) { return false; }
				out.schema_version = static_cast<uint32_t>(num);
			} else if (key == "zone_id") {
				if (!cur.ParseNumber(num)) { return false; }
				out.zone_id = static_cast<uint32_t>(num);
			} else if (key == "tile_samples") {
				if (!cur.ParseNumber(num)) { return false; }
				out.tile_samples = static_cast<uint32_t>(num);
			} else if (key == "vertex_spacing") {
				if (!cur.ParseNumber(out.vertex_spacing)) { return false; }
			} else if (key == "min_height") {
				if (!cur.ParseNumber(out.min_height)) { return false; }
			} else if (key == "height_scale") {
				if (!cur.ParseNumber(out.height_scale)) { return false; }
			} else if (key == "water_level") {
				if (!cur.ParseNumber(out.water_level)) { return false; }
			} else if (key == "origin_x") {
				if (!cur.ParseNumber(out.origin_x)) { return false; }
			} else if (key == "origin_z") {
				if (!cur.ParseNumber(out.origin_z)) { return false; }
			} else if (key == "world_partition") {
				if (!cur.Consume('{')) { return false; }
				if (!cur.Consume('}')) {
					while (true) {
						std::string wp_key;
						if (!cur.ParseString(wp_key) || !cur.Consume(':')) { return false; }
						if (wp_key == "cell_size_meters") {
							if (!cur.ParseNumber(out.world_partition.cell_size_meters)) { return false; }
						} else if (wp_key == "loading_range_meters") {
							if (!cur.ParseNumber(out.world_partition.loading_range_meters)) { return false; }
						} else if (wp_key == "hlod_range_meters") {
							if (!cur.ParseNumber(out.world_partition.hlod_range_meters)) { return false; }
						} else {
							if (!cur.SkipValue()) { return false; }
						}
						if (cur.Consume('}')) { break; }
						if (!cur.Consume(',')) { return false; }
					}
				}
			} else if (key == "tiles") {
				has_tiles = true;
				if (!cur.Consume('[')) { return false; }
				if (!cur.Consume(']')) {
					while (true) {
						if (!cur.Consume('{')) { return false; }
						TerrainTileEntry entry;
						if (!cur.Consume('}')) {
							while (true) {
								std::string tk;
								if (!cur.ParseString(tk) || !cur.Consume(':')) { return false; }
								if (tk == "cx") {
									if (!cur.ParseNumber(num)) { return false; }
									entry.cx = static_cast<int32_t>(num);
								} else if (tk == "cz") {
									if (!cur.ParseNumber(num)) { return false; }
									entry.cz = static_cast<int32_t>(num);
								} else if (tk == "file") {
									if (!cur.ParseString(entry.file)) { return false; }
								} else if (tk == "sha256") {
									if (!cur.ParseString(entry.sha256)) { return false; }
								} else {
									if (!cur.SkipValue()) { return false; }
								}
								if (cur.Consume('}')) { break; }
								if (!cur.Consume(',')) { return false; }
							}
						}
						out.tiles.push_back(std::move(entry));
						if (cur.Consume(']')) { break; }
						if (!cur.Consume(',')) { return false; }
					}
				}
			} else {
				if (!cur.SkipValue()) { return false; }
			}

			if (cur.Consume('}')) {
				break;
			}
			if (!cur.Consume(',')) {
				if (out_error) { *out_error = "Expected ',' or '}' in tile manifest"; }
				return false;
			}
		}
	}

	if (!has_tiles || out.tiles.empty()) {
		if (out_error) { *out_error = "Tile manifest must declare at least one tile"; }
		return false;
	}
	if (out.schema_version != 1 || out.tile_samples < 2 || out.vertex_spacing <= 0.0 || out.height_scale <= 0.0) {
		if (out_error) { *out_error = "Invalid tile manifest metadata values"; }
		return false;
	}
	return true;
}

} // namespace

double FTiledHeightmap::CellSpanMeters() const noexcept {
	return static_cast<double>(manifest_.tile_samples - 1) * manifest_.vertex_spacing;
}

bool FTiledHeightmap::LoadFromManifestFile(const std::string& manifest_path, std::string* out_error) {
	std::ifstream in(manifest_path);
	if (!in.is_open()) {
		if (out_error) { *out_error = "Could not open tile manifest: " + manifest_path; }
		return false;
	}
	std::ostringstream ss;
	ss << in.rdbuf();

	TerrainTileManifest parsed;
	if (!ParseManifestJson(ss.str(), parsed, out_error)) {
		return false;
	}

	const std::string base_dir = ParentDirectory(manifest_path);
	const double cell_span = static_cast<double>(parsed.tile_samples - 1) * parsed.vertex_spacing;

	std::vector<LoadedTile> loaded;
	loaded.reserve(parsed.tiles.size());

	for (const TerrainTileEntry& entry : parsed.tiles) {
		if (!IsSafeRelativeTileFilename(entry.file)) {
			if (out_error) { *out_error = "Unsafe tile filename in manifest: " + entry.file; }
			return false;
		}
		for (const LoadedTile& existing : loaded) {
			if (existing.cx == entry.cx && existing.cz == entry.cz) {
				if (out_error) { *out_error = "Duplicate tile coordinate in manifest"; }
				return false;
			}
		}

		HeightmapConfig cfg;
		cfg.width = parsed.tile_samples;
		cfg.height = parsed.tile_samples;
		cfg.origin_x = parsed.origin_x + static_cast<double>(entry.cx) * cell_span;
		cfg.origin_z = parsed.origin_z + static_cast<double>(entry.cz) * cell_span;
		cfg.vertex_spacing = parsed.vertex_spacing;
		cfg.min_height = parsed.min_height;
		cfg.height_scale = parsed.height_scale;
		cfg.water_level = parsed.water_level;

		const std::string full_tile_path = base_dir + "/" + entry.file;
		LoadedTile tile;
		tile.cx = entry.cx;
		tile.cz = entry.cz;
		tile.file = entry.file;
		if (!tile.sampler.LoadFromR16File(full_tile_path, cfg)) {
			if (out_error) { *out_error = "Failed to load tile .r16 file: " + full_tile_path; }
			return false;
		}
		loaded.push_back(std::move(tile));
	}

	manifest_ = std::move(parsed);
	tiles_ = std::move(loaded);

	const SeamCheckResult seams = ValidateSeams();
	if (!seams.ok) {
		if (out_error) { *out_error = seams.error; }
		tiles_.clear();
		return false;
	}
	return true;
}

bool FTiledHeightmap::LoadFromManifestAndTiles(
	TerrainTileManifest manifest,
	std::vector<std::vector<uint16_t>> tile_samples,
	std::string* out_error)
{
	if (manifest.schema_version != 1 || manifest.tile_samples < 2 || manifest.vertex_spacing <= 0.0 ||
		manifest.tiles.empty() || manifest.tiles.size() != tile_samples.size()) {
		if (out_error) { *out_error = "Invalid manifest or mismatched tile sample count"; }
		return false;
	}

	const double cell_span = static_cast<double>(manifest.tile_samples - 1) * manifest.vertex_spacing;
	std::vector<LoadedTile> loaded;
	loaded.reserve(manifest.tiles.size());

	for (size_t i = 0; i < manifest.tiles.size(); ++i) {
		const TerrainTileEntry& entry = manifest.tiles[i];
		HeightmapConfig cfg;
		cfg.width = manifest.tile_samples;
		cfg.height = manifest.tile_samples;
		cfg.origin_x = manifest.origin_x + static_cast<double>(entry.cx) * cell_span;
		cfg.origin_z = manifest.origin_z + static_cast<double>(entry.cz) * cell_span;
		cfg.vertex_spacing = manifest.vertex_spacing;
		cfg.min_height = manifest.min_height;
		cfg.height_scale = manifest.height_scale;
		cfg.water_level = manifest.water_level;

		LoadedTile tile;
		tile.cx = entry.cx;
		tile.cz = entry.cz;
		tile.file = entry.file;
		if (!tile.sampler.LoadFromSamples(std::move(tile_samples[i]), cfg)) {
			if (out_error) { *out_error = "Failed to load in-memory tile samples"; }
			return false;
		}
		loaded.push_back(std::move(tile));
	}

	manifest_ = std::move(manifest);
	tiles_ = std::move(loaded);

	const SeamCheckResult seams = ValidateSeams();
	if (!seams.ok) {
		if (out_error) { *out_error = seams.error; }
		tiles_.clear();
		return false;
	}
	return true;
}

const FHeightmapSampler* FTiledHeightmap::FindTile(int32_t cx, int32_t cz) const noexcept {
	for (const LoadedTile& t : tiles_) {
		if (t.cx == cx && t.cz == cz) {
			return &t.sampler;
		}
	}
	return nullptr;
}

SeamCheckResult FTiledHeightmap::ValidateSeams() const {
	SeamCheckResult result;
	const uint32_t n = manifest_.tile_samples;
	for (const LoadedTile& tile : tiles_) {
		if (const FHeightmapSampler* east = FindTile(tile.cx + 1, tile.cz)) {
			++result.seams_checked;
			for (uint32_t gz = 0; gz < n; ++gz) {
				const uint16_t lhs = tile.sampler.RawSampleAt(n - 1, gz);
				const uint16_t rhs = east->RawSampleAt(0, gz);
				if (lhs != rhs) {
					result.ok = false;
					result.error = "East-West seam mismatch at gz=" + std::to_string(gz);
					return result;
				}
			}
		}
		if (const FHeightmapSampler* south = FindTile(tile.cx, tile.cz + 1)) {
			++result.seams_checked;
			for (uint32_t gx = 0; gx < n; ++gx) {
				const uint16_t top = tile.sampler.RawSampleAt(gx, n - 1);
				const uint16_t bot = south->RawSampleAt(gx, 0);
				if (top != bot) {
					result.ok = false;
					result.error = "North-South seam mismatch at gx=" + std::to_string(gx);
					return result;
				}
			}
		}
	}
	return result;
}

std::pair<int32_t, int32_t> FTiledHeightmap::WorldToCellCoord(double wx, double wz) const noexcept {
	const double span = CellSpanMeters();
	if (span <= 0.0) {
		return {0, 0};
	}
	const int32_t cx = static_cast<int32_t>(std::floor((wx - manifest_.origin_x) / span));
	const int32_t cz = static_cast<int32_t>(std::floor((wz - manifest_.origin_z) / span));
	return {cx, cz};
}

double FTiledHeightmap::DistanceToCellMeters(int32_t cx, int32_t cz, double wx, double wz) const noexcept {
	const double span = CellSpanMeters();
	const double min_x = manifest_.origin_x + static_cast<double>(cx) * span;
	const double max_x = min_x + span;
	const double min_z = manifest_.origin_z + static_cast<double>(cz) * span;
	const double max_z = min_z + span;

	const double dx = (wx < min_x) ? (min_x - wx) : ((wx > max_x) ? (wx - max_x) : 0.0);
	const double dz = (wz < min_z) ? (min_z - wz) : ((wz > max_z) ? (wz - max_z) : 0.0);
	return std::hypot(dx, dz);
}

bool FTiledHeightmap::IsCellInStreamingRange(int32_t cx, int32_t cz, double viewer_wx, double viewer_wz) const noexcept {
	return DistanceToCellMeters(cx, cz, viewer_wx, viewer_wz) <= manifest_.world_partition.loading_range_meters;
}

bool FTiledHeightmap::ShouldUseHlod(int32_t cx, int32_t cz, double viewer_wx, double viewer_wz) const noexcept {
	const double dist = DistanceToCellMeters(cx, cz, viewer_wx, viewer_wz);
	return dist > manifest_.world_partition.loading_range_meters &&
		dist <= manifest_.world_partition.hlod_range_meters;
}

double FTiledHeightmap::HeightAtWireMeters(double wx, double wz) const noexcept {
	if (tiles_.empty()) {
		return 0.0;
	}
	const auto [cx, cz] = WorldToCellCoord(wx, wz);
	if (const FHeightmapSampler* exact = FindTile(cx, cz)) {
		return exact->HeightAtWireMeters(wx, wz);
	}

	// Fallback to the nearest loaded tile if querying outside the loaded tile grid.
	const LoadedTile* best = &tiles_[0];
	double best_dist = DistanceToCellMeters(best->cx, best->cz, wx, wz);
	for (size_t i = 1; i < tiles_.size(); ++i) {
		const double d = DistanceToCellMeters(tiles_[i].cx, tiles_[i].cz, wx, wz);
		if (d < best_dist) {
			best_dist = d;
			best = &tiles_[i];
		}
	}
	return best->sampler.HeightAtWireMeters(wx, wz);
}

double FTiledHeightmap::HeightAtUnrealCm(double ux_cm, double uy_cm) const noexcept {
	const WireVec3 w = FAethervaleCoords::UnrealToWirePos(UnrealVec3{ux_cm, uy_cm, 0.0});
	return HeightAtWireMeters(w.x, w.z) * FAethervaleCoords::METERS_TO_CM;
}

} // namespace aethervale
