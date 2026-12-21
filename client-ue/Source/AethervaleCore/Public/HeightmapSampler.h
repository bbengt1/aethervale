#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "AethervaleCoords.h"
#include "AethervaleCoreExport.h"

namespace aethervale {

struct HeightmapConfig {
	uint32_t width = 256;
	uint32_t height = 256;
	double origin_x = -128.0;
	double origin_z = -128.0;
	double vertex_spacing = 1.0;
	double min_height = -10.0;
	double height_scale = 0.001;
	double water_level = -0.35;
};

/// Pure C++20 bilinear heightmap sampler matching ADR-0007 / server/src/terrain/mod.rs.
class AETHERVALECORE_API FHeightmapSampler {
public:
	bool LoadFromR16File(const std::string& r16_path, const HeightmapConfig& cfg = HeightmapConfig{});
	bool LoadFromSamples(std::vector<uint16_t> samples, const HeightmapConfig& cfg = HeightmapConfig{});

	bool IsLoaded() const noexcept { return !samples_.empty(); }
	const HeightmapConfig& Config() const noexcept { return config_; }
	uint16_t RawSampleAt(uint32_t gx, uint32_t gz) const noexcept {
		const uint32_t cx = (gx < config_.width) ? gx : (config_.width - 1);
		const uint32_t cz = (gz < config_.height) ? gz : (config_.height - 1);
		return samples_[static_cast<size_t>(cz) * config_.width + cx];
	}

	/// Sample height (wire Y in meters) at wire coordinates (x, z) in meters.
	double HeightAtWireMeters(double wx, double wz) const noexcept;

	/// Sample height (UE Z in centimeters) at UE coordinates (ux, uy) in centimeters.
	double HeightAtUnrealCm(double ux_cm, double uy_cm) const noexcept;

private:
	double SampleGrid(uint32_t gx, uint32_t gz) const noexcept;

	HeightmapConfig config_{};
	std::vector<uint16_t> samples_;
};

} // namespace aethervale
