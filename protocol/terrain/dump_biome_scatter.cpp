// Dumps the solid instances (trees, boulders) of the client's deterministic
// biome scatter, so generate_zone_colliders.py can bake them into colliders.
// Mirrors AAethervaleZonePropsActor::BuildZoneProps. See bake_biome_scatter.py.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iostream>

#include "BiomeScatter.h"

int main(int argc, char** argv) {
	if (argc < 4) return 2;
	using namespace aethervale;
	FHeightmapSampler sampler;
	if (!sampler.LoadFromR16File(argv[2])) return 1;
	const uint32_t zone = static_cast<uint32_t>(std::atoi(argv[1]));
	BiomeScatterConfig cfg = DefaultBiomeScatterConfig(zone);
	cfg.water_level_m = std::atof(argv[3]);
	double ax, az, bx, bz, width;
	while (std::cin >> ax >> az >> bx >> bz >> width) {
		cfg.trails.push_back({ax, az, bx, bz, std::max(width * 0.5 + 2.2, cfg.min_trail_corridor_m)});
	}
	const char* names[] = {"pine", "oak", "boulder"};
	for (const BiomeScatterInstance& i : GenerateBiomeScatter(sampler, cfg).instances) {
		const int k = static_cast<int>(i.kind);
		if (k > 2) continue;
		if (i.kind == EBiomePropKind::Boulder && i.wire_x * i.wire_x + i.wire_z * i.wire_z < 16.0 * 16.0) continue;
		std::printf("%s %.3f %.3f %.3f %.3f %.3f %u\n", names[k], i.wire_x, i.wire_z, i.scale_x, i.scale_y, i.scale_z,
	            static_cast<unsigned int>(i.scatter_index));
	}
	return 0;
}
