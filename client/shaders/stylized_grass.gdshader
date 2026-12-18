shader_type spatial;
render_mode cull_disabled, diffuse_burley, specular_schlick_ggx;

uniform vec3 base_color : source_color = vec3(0.18, 0.36, 0.14);
uniform vec3 tip_color : source_color = vec3(0.46, 0.64, 0.22);
uniform float wind_strength : hint_range(0.0, 0.5) = 0.16;
uniform float wind_speed : hint_range(0.1, 4.0) = 1.65;

varying float v_height;
varying float v_gust;

void vertex() {
	v_height = clamp(1.0 - UV.y, 0.0, 1.0);
	vec3 world_origin = (MODEL_MATRIX * vec4(0.0, 0.0, 0.0, 1.0)).xyz;
	float phase = world_origin.x * 0.22 + world_origin.z * 0.18;
	float gust = sin(TIME * wind_speed + phase) * 0.65 + sin(TIME * (wind_speed * 1.9) + phase * 1.7) * 0.35;
	v_gust = gust * 0.5 + 0.5;
	float sway = v_height * v_height * wind_strength;
	VERTEX.x += gust * sway;
	VERTEX.z += gust * sway * 0.45;
	// Soft upward normal for stylized meadow shading without harsh blade self-shadowing.
	NORMAL = vec3(0.0, 1.0, 0.0);
}

void fragment() {
	vec3 col = mix(base_color, tip_color, smoothstep(0.1, 0.95, v_height));
	col *= mix(0.92, 1.08, v_gust);
	ALBEDO = col;
	ROUGHNESS = 0.85;
	SPECULAR = 0.15;
}
