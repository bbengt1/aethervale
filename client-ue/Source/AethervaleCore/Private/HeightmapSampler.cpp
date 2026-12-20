#include "HeightmapSampler.h"

#include <algorithm>
#include <cmath>
#include <fstream>

namespace aethervale {

bool FHeightmapSampler::LoadFromR16File(const std::string& r16_path, const HeightmapConfig& cfg) {
	std::ifstream in(r16_path, std::ios::binary | std::ios::ate);
	if (!in.is_open()) {
		return false;
	}
	const std::streamsize byte_count = in.tellg();
	const size_t expected_samples = static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height);
	if (byte_count < 0 || static_cast<size_t>(byte_count) != expected_samples * 2) {
		return false;
	}
	in.seekg(0, std::ios::beg);
	std::vector<uint8_t> raw(static_cast<size_t>(byte_count));
	if (!in.read(reinterpret_cast<char*>(raw.data()), byte_count)) {
		return false;
	}
	std::vector<uint16_t> parsed(expected_samples);
	for (size_t i = 0; i < expected_samples; ++i) {
		// Explicit little-endian decode (u16_le)
		parsed[i] = static_cast<uint16_t>(raw[i * 2]) |
			(static_cast<uint16_t>(raw[i * 2 + 1]) << 8);
	}
	return LoadFromSamples(std::move(parsed), cfg);
}

bool FHeightmapSampler::LoadFromSamples(std::vector<uint16_t> samples, const HeightmapConfig& cfg) {
	const size_t expected = static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height);
	if (cfg.width < 2 || cfg.height < 2 || cfg.vertex_spacing <= 0.0 || samples.size() != expected) {
		return false;
	}
	config_ = cfg;
	samples_ = std::move(samples);
	return true;
}

double FHeightmapSampler::SampleGrid(uint32_t gx, uint32_t gz) const noexcept {
	const uint32_t cx = std::min(gx, config_.width - 1);
	const uint32_t cz = std::min(gz, config_.height - 1);
	const uint16_t raw = samples_[static_cast<size_t>(cz) * config_.width + cx];
	return config_.min_height + static_cast<double>(raw) * config_.height_scale;
}

double FHeightmapSampler::HeightAtWireMeters(double wx, double wz) const noexcept {
	if (samples_.empty()) {
		return 0.0;
	}
	const double max_gx = static_cast<double>(config_.width - 1);
	const double max_gz = static_cast<double>(config_.height - 1);
	const double fx = std::clamp((wx - config_.origin_x) / config_.vertex_spacing, 0.0, max_gx);
	const double fz = std::clamp((wz - config_.origin_z) / config_.vertex_spacing, 0.0, max_gz);

	const uint32_t x0 = static_cast<uint32_t>(std::floor(fx));
	const uint32_t z0 = static_cast<uint32_t>(std::floor(fz));
	const uint32_t x1 = std::min(x0 + 1, config_.width - 1);
	const uint32_t z1 = std::min(z0 + 1, config_.height - 1);

	const double tx = fx - static_cast<double>(x0);
	const double tz = fz - static_cast<double>(z0);

	const double h00 = SampleGrid(x0, z0);
	const double h10 = SampleGrid(x1, z0);
	const double h01 = SampleGrid(x0, z1);
	const double h11 = SampleGrid(x1, z1);

	const double hx0 = h00 + (h10 - h00) * tx;
	const double hx1 = h01 + (h11 - h01) * tx;
	return hx0 + (hx1 - hx0) * tz;
}

double FHeightmapSampler::HeightAtUnrealCm(double ux_cm, double uy_cm) const noexcept {
	const WireVec3 w = FAethervaleCoords::UnrealToWirePos(UnrealVec3{ux_cm, uy_cm, 0.0});
	return HeightAtWireMeters(w.x, w.z) * FAethervaleCoords::METERS_TO_CM;
}

} // namespace aethervale
