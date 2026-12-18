shader_type spatial;
render_mode blend_mix, depth_draw_opaque, cull_back, specular_schlick_ggx;

uniform vec3 shallow_color : source_color = vec3(0.16, 0.54, 0.56);
uniform vec3 deep_color : source_color = vec3(0.06, 0.24, 0.36);
uniform vec3 foam_color : source_color = vec3(0.84, 0.93, 0.95);
uniform float wave_speed : hint_range(0.1, 3.0) = 0.65;
uniform float wave_height : hint_range(0.0, 0.12) = 0.035;

varying vec3 v_world_pos;
varying float v_radial;

void vertex() {
	vec3 wp = (MODEL_MATRIX * vec4(VERTEX, 1.0)).xyz;
	float t = TIME * wave_speed;
	float ripple = sin(wp.x * 0.75 + t * 1.4) * cos(wp.z * 0.85 - t * 1.1) * wave_height;
	ripple += sin((wp.x + wp.z) * 1.4 - t * 2.0) * (wave_height * 0.45);
	VERTEX.y += ripple;
	v_world_pos = (MODEL_MATRIX * vec4(VERTEX, 1.0)).xyz;
	v_radial = length(UV * 2.0 - vec2(1.0));
}

void fragment() {
	float t = TIME * wave_speed;
	float r1 = sin(v_world_pos.x * 1.9 + t * 1.8) * cos(v_world_pos.z * 2.1 - t * 1.4);
	float r2 = sin((v_world_pos.x - v_world_pos.z) * 3.1 + t * 2.3);
	float shimmer = (r1 * 0.6 + r2 * 0.4) * 0.5 + 0.5;

	float fresnel = pow(1.0 - clamp(dot(normalize(NORMAL), normalize(VIEW)), 0.0, 1.0), 3.0);
	float edge = smoothstep(0.55, 0.96, v_radial + (shimmer - 0.5) * 0.08);

	vec3 col = mix(deep_color, shallow_color, clamp(edge * 0.7 + shimmer * 0.25, 0.0, 1.0));
	col = mix(col, vec3(0.75, 0.88, 0.98), fresnel * 0.45);
	float foam = smoothstep(0.84, 0.97, v_radial + sin(v_world_pos.x * 2.5 + t * 2.2) * 0.04);
	col = mix(col, foam_color, foam * 0.55);

	ALBEDO = col;
	ALPHA = mix(0.82, 0.48, edge);
	ROUGHNESS = mix(0.08, 0.22, shimmer * 0.5);
	METALLIC = 0.05;
	SPECULAR = 0.85;
}
