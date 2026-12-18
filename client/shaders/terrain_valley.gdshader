shader_type spatial;
render_mode cull_back, diffuse_burley, specular_schlick_ggx;

// Stylized WoW-inspired fantasy valley terrain splat shader.
// Vertex color channels encode:
//   COLOR.r = dirt path / camp plaza weight
//   COLOR.g = pond shoreline / sandy bank weight
//   COLOR.b = warm meadow hue variation

uniform vec3 grass_lush : source_color = vec3(0.24, 0.45, 0.19);
uniform vec3 grass_sunlit : source_color = vec3(0.42, 0.56, 0.22);
uniform vec3 dirt_path : source_color = vec3(0.49, 0.37, 0.24);
uniform vec3 dirt_dark : source_color = vec3(0.35, 0.26, 0.17);
uniform vec3 rock_slope : source_color = vec3(0.42, 0.41, 0.39);
uniform vec3 rock_moss : source_color = vec3(0.30, 0.35, 0.28);
uniform vec3 sand_shore : source_color = vec3(0.66, 0.59, 0.42);
uniform vec3 pond_bed : source_color = vec3(0.22, 0.27, 0.22);

varying vec3 v_world_pos;
varying vec3 v_world_normal;
varying vec4 v_color;

float hash21(vec2 p) {
	p = fract(p * vec2(123.34, 456.21));
	p += dot(p, p + 45.32);
	return fract(p.x * p.y);
}

float value_noise(vec2 p) {
	vec2 i = floor(p);
	vec2 f = fract(p);
	vec2 u = f * f * (3.0 - 2.0 * f);
	float a = hash21(i);
	float b = hash21(i + vec2(1.0, 0.0));
	float c = hash21(i + vec2(0.0, 1.0));
	float d = hash21(i + vec2(1.0, 1.0));
	return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

float fbm(vec2 p) {
	float v = 0.0;
	float amp = 0.5;
	for (int i = 0; i < 3; i++) {
		v += amp * value_noise(p);
		p *= 2.07;
		amp *= 0.5;
	}
	return v;
}

void vertex() {
	v_world_pos = (MODEL_MATRIX * vec4(VERTEX, 1.0)).xyz;
	v_world_normal = normalize((MODEL_MATRIX * vec4(NORMAL, 0.0)).xyz);
	v_color = COLOR;
}

void fragment() {
	vec2 uv_macro = v_world_pos.xz * 0.045;
	vec2 uv_detail = v_world_pos.xz * 0.35;
	float n_macro = fbm(uv_macro);
	float n_detail = value_noise(uv_detail);
	float n_micro = value_noise(v_world_pos.xz * 1.4);

	// 1. Stylized meadow grass with sunlit hilltop warmth.
	float meadow_mix = clamp(v_color.b * 0.65 + n_macro * 0.55 + smoothstep(1.5, 7.5, v_world_pos.y) * 0.25, 0.0, 1.0);
	vec3 grass_col = mix(grass_lush, grass_sunlit, meadow_mix);
	grass_col *= mix(0.88, 1.08, n_detail * 0.6 + n_micro * 0.4);

	// 2. Warm dirt paths with pebbled noise variation.
	vec3 path_col = mix(dirt_dark, dirt_path, clamp(n_detail * 0.7 + n_micro * 0.3, 0.0, 1.0));
	float path_mask = smoothstep(0.18, 0.72, v_color.r + (n_detail - 0.5) * 0.22);

	// 3. Sandy pond bank & deeper wet pond bed.
	vec3 shore_col = mix(sand_shore, pond_bed, smoothstep(-0.35, -1.15, v_world_pos.y));
	shore_col *= mix(0.92, 1.06, n_micro);
	float shore_mask = smoothstep(0.15, 0.75, v_color.g + (n_detail - 0.5) * 0.15);

	// 4. Rocky cliff faces on steep slopes.
	float slope = 1.0 - clamp(v_world_normal.y, 0.0, 1.0);
	float rock_mask = smoothstep(0.13, 0.30, slope + (n_macro - 0.5) * 0.06);
	vec3 rock_col = mix(rock_moss, rock_slope, clamp(n_detail * 0.65 + n_micro * 0.35, 0.0, 1.0));

	vec3 col = mix(grass_col, path_col, path_mask);
	col = mix(col, shore_col, shore_mask);
	col = mix(col, rock_col, rock_mask);

	// Subtle height-based valley ambient grounding.
	col *= mix(0.92, 1.04, smoothstep(-1.5, 6.0, v_world_pos.y));

	ALBEDO = col;
	ROUGHNESS = mix(0.88, 0.76, rock_mask * 0.5 + shore_mask * 0.3);
	METALLIC = 0.0;
	SPECULAR = mix(0.22, 0.38, rock_mask);
}
