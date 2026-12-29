#pragma once

// ADR-0020 / Milestone 19 Phase 19A: engine-independent graphics preset model.
// Header-only so the standalone C++20 test build needs no extra translation unit.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <vector>

namespace aethervale::gfx {

enum class EPreset : int { Low = 0, Medium = 1, High = 2, Epic = 3, Custom = 4 };

/// Values match r.AntiAliasingMethod.
enum class EAntiAliasing : int { Off = 0, Fxaa = 1, Taa = 2, Tsr = 4 };

inline constexpr float kDefaultSharpen = 0.5f;
inline constexpr float kMaxSharpen = 2.0f;
inline constexpr float kMaxMotionBlur = 1.0f;
inline constexpr int kDefaultFrameCap = 60;
inline constexpr float kFarAnimDistanceM = 40.0f;
inline constexpr float kFarAnimHysteresisM = 3.0f;

inline int ClampLevel(int level) { return std::clamp(level, 0, 3); }

inline const char* PresetName(EPreset p) {
	switch (p) {
	case EPreset::Low: return "Low";
	case EPreset::Medium: return "Medium";
	case EPreset::High: return "High";
	case EPreset::Epic: return "Epic";
	default: return "Custom";
	}
}

inline const char* AntiAliasingName(EAntiAliasing aa) {
	switch (aa) {
	case EAntiAliasing::Off: return "Off";
	case EAntiAliasing::Fxaa: return "FXAA";
	case EAntiAliasing::Taa: return "TAA";
	default: return "TSR";
	}
}

inline int AntiAliasingCVar(EAntiAliasing aa) { return static_cast<int>(aa); }

inline EAntiAliasing SanitizeAntiAliasing(int v) {
	switch (v) {
	case 0: return EAntiAliasing::Off;
	case 1: return EAntiAliasing::Fxaa;
	case 2: return EAntiAliasing::Taa;
	default: return EAntiAliasing::Tsr;
	}
}

/// 0 means Unlimited. Anything outside 30/60/120/0 falls back to the default.
inline int SanitizeFrameCap(int cap) {
	return (cap == 0 || cap == 30 || cap == 60 || cap == 120) ? cap : kDefaultFrameCap;
}

inline float SanitizeRange(float v, float lo, float hi, float fallback) {
	return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}

/// Resolved per-level tuning. Zero-valued "keep" fields mean the pre-M19 (Epic) baseline.
struct FPresetSpec {
	int level = 3;
	int shadow_level = 3;
	int gi_level = 3;

	int sg_general = 3;
	int sg_shadow = 3;
	int sg_gi = 3;
	int sg_reflection = 3;

	float screen_percentage = 0.0f;   // 0 = engine automatic (baseline)
	float foliage_density = 1.0f;
	float view_distance_scale = 1.0f; // trees, boulders, shrubs, camp props
	int groundcover_cull_cm = 4500;
	int wind_cutoff_cm = 0;           // 0 = baseline
	float shadow_distance_cm = 0.0f;  // 0 = baseline

	bool lumen_gi = true;
	bool lumen_reflections = true;
	bool virtual_shadows = true;
	float lumen_scene_detail = 1.0f;
	float lumen_final_gather = 1.0f;
	float lumen_scene_lighting = 1.0f;
	float lumen_view_distance_cm = 20000.0f;

	float far_anim_interval_s = 0.0f; // 0 = full rate (baseline)
	bool dynamic_resolution_default = false;
};

inline FPresetSpec MakeSpec(int level, int shadow_level, int gi_level) {
	FPresetSpec s;
	s.level = ClampLevel(level);
	s.shadow_level = ClampLevel(shadow_level);
	s.gi_level = ClampLevel(gi_level);

	static constexpr float kScreen[4] = {50.0f, 75.0f, 75.0f, 0.0f};
	static constexpr float kDensity[4] = {0.4f, 0.7f, 1.0f, 1.0f};
	static constexpr float kView[4] = {0.6f, 0.8f, 1.0f, 1.0f};
	static constexpr int kGround[4] = {2500, 3500, 4500, 4500};
	static constexpr int kWind[4] = {1500, 2500, 3500, 0};
	static constexpr float kAnim[4] = {1.0f / 10.0f, 1.0f / 15.0f, 1.0f / 20.0f, 0.0f};
	s.sg_general = s.level;
	s.screen_percentage = kScreen[s.level];
	s.foliage_density = kDensity[s.level];
	s.view_distance_scale = kView[s.level];
	s.groundcover_cull_cm = kGround[s.level];
	s.wind_cutoff_cm = kWind[s.level];
	s.far_anim_interval_s = kAnim[s.level];
	s.dynamic_resolution_default = s.level <= 1;

	// ShadowQuality@0 turns shadows off entirely, so Low borrows group 1 and swaps VSM for CSM.
	static constexpr int kSgShadow[4] = {1, 1, 2, 3};
	static constexpr float kShadowDist[4] = {4000.0f, 8000.0f, 12000.0f, 0.0f};
	s.sg_shadow = kSgShadow[s.shadow_level];
	s.virtual_shadows = s.shadow_level > 0;
	s.shadow_distance_cm = kShadowDist[s.shadow_level];

	// GlobalIlluminationQuality@1 disables Lumen, so Medium uses group 2 with reduced detail.
	static constexpr int kSgGi[4] = {0, 2, 2, 3};
	static constexpr int kSgRefl[4] = {1, 1, 2, 3};
	static constexpr float kDetail[4] = {0.5f, 0.5f, 0.75f, 1.0f};
	static constexpr float kGather[4] = {0.5f, 0.5f, 0.75f, 1.0f};
	static constexpr float kLighting[4] = {0.5f, 0.5f, 0.75f, 1.0f};
	static constexpr float kLumenDist[4] = {8000.0f, 10000.0f, 15000.0f, 20000.0f};
	s.sg_gi = kSgGi[s.gi_level];
	s.sg_reflection = kSgRefl[s.gi_level];
	s.lumen_gi = s.gi_level > 0;
	s.lumen_reflections = s.gi_level >= 2;
	s.lumen_scene_detail = kDetail[s.gi_level];
	s.lumen_final_gather = kGather[s.gi_level];
	s.lumen_scene_lighting = kLighting[s.gi_level];
	s.lumen_view_distance_cm = kLumenDist[s.gi_level];
	return s;
}

inline FPresetSpec MakeSpec(int level) { return MakeSpec(level, level, level); }

enum class ECVarGroup { General, Shadow, Gi };

/// One managed console variable. At level 3 (Epic) the captured pre-M19 value is restored.
struct FCVarRule {
	const char* name;
	ECVarGroup group;
	float values[3]; // Low, Medium, High
};

inline const std::vector<FCVarRule>& CVarRules() {
	static const std::vector<FCVarRule> rules = {
		{"r.Nanite.MaxPixelsPerEdge", ECVarGroup::General, {2.0f, 1.5f, 1.0f}},

		{"r.Shadow.Virtual.Enable", ECVarGroup::Shadow, {0.0f, 1.0f, 1.0f}},
		{"r.Shadow.Virtual.SMRT.RayCountDirectional", ECVarGroup::Shadow, {1.0f, 1.0f, 2.0f}},
		{"r.Shadow.Virtual.MaxPhysicalPages", ECVarGroup::Shadow, {512.0f, 1024.0f, 2048.0f}},
		{"r.ShadowQuality", ECVarGroup::Shadow, {2.0f, 3.0f, 5.0f}},
		{"r.Shadow.CSM.MaxCascades", ECVarGroup::Shadow, {2.0f, 2.0f, 4.0f}},
		{"r.Shadow.MaxCSMResolution", ECVarGroup::Shadow, {1024.0f, 1024.0f, 2048.0f}},
		{"r.Shadow.DistanceScale", ECVarGroup::Shadow, {1.0f, 1.0f, 1.0f}},

		{"r.DynamicGlobalIlluminationMethod", ECVarGroup::Gi, {2.0f, 1.0f, 1.0f}},
		{"r.ReflectionMethod", ECVarGroup::Gi, {2.0f, 2.0f, 1.0f}},
		{"r.Lumen.DiffuseIndirect.Allow", ECVarGroup::Gi, {0.0f, 1.0f, 1.0f}},
		{"r.Lumen.Reflections.Allow", ECVarGroup::Gi, {0.0f, 0.0f, 1.0f}},
		{"r.SSGI.Quality", ECVarGroup::Gi, {1.0f, 1.0f, 2.0f}},
		{"r.SSR.Quality", ECVarGroup::Gi, {1.0f, 2.0f, 2.0f}},
		{"r.Lumen.ScreenProbeGather.DownsampleFactor", ECVarGroup::Gi, {32.0f, 32.0f, 32.0f}},
		{"r.Lumen.ScreenProbeGather.TracingOctahedronResolution", ECVarGroup::Gi, {4.0f, 4.0f, 8.0f}},
		{"r.LumenScene.SurfaceCache.CardTexelDensityScale", ECVarGroup::Gi, {50.0f, 50.0f, 75.0f}},
		{"r.Lumen.Reflections.DownsampleFactor", ECVarGroup::Gi, {2.0f, 2.0f, 2.0f}},
	};
	return rules;
}

inline int GroupLevel(const FPresetSpec& s, ECVarGroup g) {
	switch (g) {
	case ECVarGroup::Shadow: return s.shadow_level;
	case ECVarGroup::Gi: return s.gi_level;
	default: return s.level;
	}
}

/// Returns false when the Epic baseline should be restored.
inline bool ResolveCVar(const FCVarRule& rule, const FPresetSpec& s, float& out_value) {
	const int level = GroupLevel(s, rule.group);
	if (level >= 3) return false;
	out_value = rule.values[level];
	return true;
}

/// First-launch preset from a hardware benchmark result (< 0 = unavailable).
/// macOS auto-picks only Low or Medium (High/Epic are manual-only); other platforms cap at High.
inline EPreset ClampBenchmarkPreset(int benchmark_level, bool is_mac) {
	const int ceiling = is_mac ? 1 : 2;
	if (benchmark_level < 0) return static_cast<EPreset>(ceiling);
	return static_cast<EPreset>(std::min(benchmark_level, ceiling));
}

struct FGraphicsSettings {
	EPreset preset = EPreset::Medium;
	int base_level = 1;
	int shadow_level = 1;
	int gi_level = 1;
	float screen_percentage = 75.0f;
	float foliage_density = 0.7f;
	float view_distance_scale = 0.8f;

	int frame_cap = kDefaultFrameCap;
	bool vsync = true;
	bool dynamic_resolution = true;
	bool show_fps = false;
	EAntiAliasing anti_aliasing = EAntiAliasing::Tsr;
	float motion_blur = 0.0f;
	float sharpen = kDefaultSharpen;
};

inline void SelectPreset(FGraphicsSettings& g, EPreset p) {
	if (p == EPreset::Custom) {
		g.preset = EPreset::Custom;
		return;
	}
	const FPresetSpec s = MakeSpec(static_cast<int>(p));
	g.preset = static_cast<EPreset>(s.level);
	g.base_level = s.level;
	g.shadow_level = s.level;
	g.gi_level = s.level;
	g.screen_percentage = s.screen_percentage;
	g.foliage_density = s.foliage_density;
	g.view_distance_scale = s.view_distance_scale;
	g.dynamic_resolution = s.dynamic_resolution_default;
	// A named preset overwrites every individual graphics setting. The FPS overlay is not one.
	g.frame_cap = kDefaultFrameCap;
	g.vsync = true;
	g.anti_aliasing = EAntiAliasing::Tsr;
	g.motion_blur = 0.0f;
	g.sharpen = kDefaultSharpen;
}

inline FGraphicsSettings DefaultsFor(EPreset p) {
	FGraphicsSettings g;
	SelectPreset(g, p == EPreset::Custom ? EPreset::Medium : p);
	return g;
}

inline void Sanitize(FGraphicsSettings& g) {
	const int p = static_cast<int>(g.preset);
	if (p < 0 || p > 4) g.preset = EPreset::Medium;
	g.base_level = ClampLevel(g.base_level);
	if (g.preset != EPreset::Custom) {
		// Named presets own the quality values; keep the remaining fields as given.
		const FPresetSpec s = MakeSpec(p < 0 || p > 4 ? 1 : p);
		g.base_level = g.shadow_level = g.gi_level = s.level;
		g.screen_percentage = s.screen_percentage;
		g.foliage_density = s.foliage_density;
		g.view_distance_scale = s.view_distance_scale;
	} else {
		g.shadow_level = ClampLevel(g.shadow_level);
		g.gi_level = ClampLevel(g.gi_level);
		if (g.screen_percentage != 0.0f) g.screen_percentage = SanitizeRange(g.screen_percentage, 25.0f, 100.0f, 75.0f);
		g.foliage_density = SanitizeRange(g.foliage_density, 0.1f, 1.0f, 0.7f);
		g.view_distance_scale = SanitizeRange(g.view_distance_scale, 0.4f, 1.5f, 0.8f);
	}
	g.frame_cap = SanitizeFrameCap(g.frame_cap);
	g.anti_aliasing = SanitizeAntiAliasing(static_cast<int>(g.anti_aliasing));
	g.motion_blur = SanitizeRange(g.motion_blur, 0.0f, kMaxMotionBlur, 0.0f);
	g.sharpen = SanitizeRange(g.sharpen, 0.0f, kMaxSharpen, kDefaultSharpen);
}

/// Only TSR reconstructs a lower-resolution frame temporally. FXAA, TAA and Off would just
/// stretch a sub-100% image, so those modes render at full resolution with dynamic resolution off.
inline bool AntiAliasingUpscales(EAntiAliasing aa) { return aa == EAntiAliasing::Tsr; }

inline bool EffectiveDynamicResolution(const FGraphicsSettings& g) {
	return g.dynamic_resolution && AntiAliasingUpscales(g.anti_aliasing);
}

/// Screen percentage actually rendered. Stored preset values are untouched, so returning to TSR restores them.
inline float EffectiveScreenPercentage(const FGraphicsSettings& g) {
	return AntiAliasingUpscales(g.anti_aliasing) ? g.screen_percentage : 100.0f;
}

inline FPresetSpec Resolve(const FGraphicsSettings& g) {
	FPresetSpec s = MakeSpec(g.base_level, g.shadow_level, g.gi_level);
	s.screen_percentage = g.screen_percentage;
	s.foliage_density = g.foliage_density;
	s.view_distance_scale = g.view_distance_scale;
	return s;
}

inline int MotionBlurQuality(float amount) { return amount > 0.0f ? 4 : 0; }

/// Cull end distance for one instanced mesh component.
inline int ResolveCullEnd(const FPresetSpec& s, int baseline_end_cm, bool groundcover) {
	if (groundcover) {
		const float base_scale = MakeSpec(s.level).view_distance_scale;
		const float extra = s.view_distance_scale / base_scale;
		return static_cast<int>(std::lround(static_cast<float>(s.groundcover_cull_cm) * extra));
	}
	return static_cast<int>(std::lround(static_cast<float>(baseline_end_cm) * s.view_distance_scale));
}

inline int ResolveCullStart(int baseline_start_cm, int baseline_end_cm, int new_end_cm) {
	if (new_end_cm == baseline_end_cm || baseline_end_cm <= 0) return baseline_start_cm;
	return static_cast<int>(std::lround(static_cast<double>(baseline_start_cm) * new_end_cm / baseline_end_cm));
}

inline int ResolveWindCutoff(const FPresetSpec& s, int baseline_cm) {
	if (baseline_cm <= 0 || s.wind_cutoff_cm <= 0) return baseline_cm;
	return std::min(baseline_cm, s.wind_cutoff_cm);
}

/// Deterministic, evenly spread thinning.
inline bool KeepInstance(int index, float density) {
	if (density >= 1.0f) return true;
	const double d = density;
	return std::floor((index + 1) * d + 1e-4) > std::floor(index * d + 1e-4);
}

inline bool IsFarForAnimation(float distance_m, bool was_far) {
	return was_far ? distance_m > kFarAnimDistanceM - kFarAnimHysteresisM : distance_m > kFarAnimDistanceM;
}

inline float FrameBudgetMs(int frame_cap) { return 1000.0f / static_cast<float>(frame_cap > 0 ? frame_cap : 60); }

/// Adaptive screen percentage. Steps down when GPU time exceeds the budget and back up with headroom.
struct FDynamicResolution {
	float max_pct = 100.0f;
	float min_pct = 50.0f;
	float current_pct = 100.0f;
	float budget_ms = 16.667f;
	float accum_s = 0.0f;
	float accum_ms = 0.0f;
	int samples = 0;

	void Reset(float in_max_pct, int frame_cap) {
		max_pct = in_max_pct > 0.0f ? in_max_pct : 100.0f;
		min_pct = std::max(25.0f, std::min(max_pct, std::max(40.0f, max_pct * 0.7f)));
		current_pct = max_pct;
		budget_ms = FrameBudgetMs(frame_cap);
		accum_s = 0.0f;
		accum_ms = 0.0f;
		samples = 0;
	}

	/// gpu_ms <= 0 means GPU timing is unavailable; frame time is used instead.
	/// Returns true when current_pct changed.
	bool Update(float delta_s, float gpu_ms) {
		if (!(delta_s > 0.0f) || delta_s > 0.25f) return false; // ignore hitches
		const bool has_gpu = gpu_ms > 0.0f;
		accum_s += delta_s;
		accum_ms += has_gpu ? gpu_ms : delta_s * 1000.0f;
		++samples;
		if (accum_s < 0.5f) return false;
		const float avg = accum_ms / static_cast<float>(samples);
		accum_s = 0.0f;
		accum_ms = 0.0f;
		samples = 0;
		const float before = current_pct;
		const float over = has_gpu ? budget_ms * 0.95f : budget_ms * 1.1f;
		// A capped frame time never drops below budget, so without GPU timing probe upward slowly.
		const float under = has_gpu ? budget_ms * 0.75f : budget_ms * 1.03f;
		if (avg > over) {
			current_pct = std::max(min_pct, current_pct - 5.0f);
		} else if (avg < under) {
			current_pct = std::min(max_pct, current_pct + (has_gpu ? 2.5f : 1.0f));
		}
		return current_pct != before;
	}
};

/// Averages frame times over a short window for the FPS overlay.
struct FFrameStats {
	float accum_s = 0.0f;
	int frames = 0;
	float fps = 0.0f;
	float frame_ms = 0.0f;

	bool Add(float delta_s) {
		if (!(delta_s > 0.0f)) return false;
		accum_s += delta_s;
		++frames;
		if (accum_s < 0.5f) return false;
		fps = static_cast<float>(frames) / accum_s;
		frame_ms = accum_s * 1000.0f / static_cast<float>(frames);
		accum_s = 0.0f;
		frames = 0;
		return true;
	}
};

struct FCaptureResult {
	float avg_fps = 0.0f;
	float low1_fps = 0.0f;
	float p99_ms = 0.0f;
	float worst_ms = 0.0f;
	int hitches = 0; // frames over 100 ms
};

/// Records frame times for a perf sample. duration_s <= 0 runs until stopped.
struct FFrameCapture {
	bool active = false;
	float duration_s = 0.0f;
	double total_s = 0.0;
	std::vector<float> frames_ms;

	void Start(float in_duration_s) {
		active = true;
		duration_s = in_duration_s;
		total_s = 0.0;
		frames_ms.clear();
	}
	/// Returns true when the timed window has just completed.
	bool Add(float delta_s) {
		if (!active || !(delta_s > 0.0f)) return false;
		frames_ms.push_back(delta_s * 1000.0f);
		total_s += delta_s;
		if (duration_s > 0.0f && total_s >= duration_s) {
			active = false;
			return true;
		}
		return false;
	}
	FCaptureResult Summarize() const {
		FCaptureResult r;
		if (frames_ms.empty()) return r;
		std::vector<float> sorted = frames_ms;
		std::sort(sorted.begin(), sorted.end());
		const size_t n = sorted.size();
		size_t idx = static_cast<size_t>(std::ceil(0.99 * static_cast<double>(n) - 1e-9));
		idx = std::clamp<size_t>(idx, 1, n) - 1;
		r.avg_fps = static_cast<float>(static_cast<double>(n) / total_s);
		r.p99_ms = sorted[idx];
		r.low1_fps = 1000.0f / r.p99_ms;
		r.worst_ms = sorted.back();
		r.hitches = static_cast<int>(std::count_if(sorted.begin(), sorted.end(), [](float ms) { return ms > 100.0f; }));
		return r;
	}
};

inline std::string Lower(std::string s) {
	for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return s;
}

inline std::vector<std::string> SplitWords(const std::string& text) {
	std::vector<std::string> out;
	std::string cur;
	for (char c : Lower(text)) {
		if (std::isspace(static_cast<unsigned char>(c))) {
			if (!cur.empty()) { out.push_back(cur); cur.clear(); }
		} else {
			cur.push_back(c);
		}
	}
	if (!cur.empty()) out.push_back(cur);
	return out;
}

inline bool ParseFloat(const std::string& s, float& out) {
	char* end = nullptr;
	const float v = std::strtof(s.c_str(), &end);
	if (s.empty() || end == nullptr || *end != '\0' || !std::isfinite(v)) return false;
	out = v;
	return true;
}

inline bool ParseBool(const std::string& s, bool current, bool& out) {
	if (s == "on" || s == "1" || s == "true") { out = true; return true; }
	if (s == "off" || s == "0" || s == "false") { out = false; return true; }
	if (s.empty() || s == "toggle") { out = !current; return true; }
	return false;
}

inline bool ParseLevel(const std::string& s, int& out) {
	static const char* names[4] = {"low", "medium", "high", "epic"};
	for (int i = 0; i < 4; ++i) {
		if (s == names[i]) { out = i; return true; }
	}
	return false;
}

inline const char* CommandUsage() {
	return "Usage: /gfx <low|medium|high|epic> | cap <30|60|120|unlimited> | vsync|dynres|fps [on|off] | "
		"aa <tsr|taa|fxaa|off> | blur <0-1> | sharpen <0-2> | scale <25-100> | foliage <0.1-1> | "
		"view <0.4-1.5> | shadows|gi <low|medium|high|epic> | spot | capture [stop]";
}

enum class ECommandResult { NotHandled, Status, Changed, Invalid };

/// Local "/gfx ..." command. Never sent to the server.
inline ECommandResult ApplyCommand(FGraphicsSettings& g, const std::string& text) {
	const std::vector<std::string> w = SplitWords(text);
	if (w.empty() || w[0] != "/gfx") return ECommandResult::NotHandled;
	if (w.size() == 1) return ECommandResult::Status;
	const std::string& key = w[1];
	const std::string val = w.size() > 2 ? w[2] : std::string();
	int level = 0;
	float f = 0.0f;
	bool ok = false;
	bool custom = false;

	if (ParseLevel(key, level)) {
		SelectPreset(g, static_cast<EPreset>(level));
		ok = true;
	} else if (key == "cap") {
		if (val == "unlimited" || val == "off" || val == "0") { g.frame_cap = 0; ok = true; }
		else if (val == "30" || val == "60" || val == "120") { g.frame_cap = std::atoi(val.c_str()); ok = true; }
	} else if (key == "vsync") {
		ok = ParseBool(val, g.vsync, g.vsync);
	} else if (key == "dynres") {
		ok = ParseBool(val, g.dynamic_resolution, g.dynamic_resolution);
	} else if (key == "fps") {
		ok = ParseBool(val, g.show_fps, g.show_fps);
	} else if (key == "aa") {
		ok = true;
		if (val == "tsr") g.anti_aliasing = EAntiAliasing::Tsr;
		else if (val == "taa") g.anti_aliasing = EAntiAliasing::Taa;
		else if (val == "fxaa") g.anti_aliasing = EAntiAliasing::Fxaa;
		else if (val == "off") g.anti_aliasing = EAntiAliasing::Off;
		else ok = false;
	} else if (key == "blur") {
		if (val == "off") { g.motion_blur = 0.0f; ok = true; }
		else if (ParseFloat(val, f)) { g.motion_blur = f; ok = true; }
	} else if (key == "sharpen") {
		if (ParseFloat(val, f)) { g.sharpen = f; ok = true; }
	} else if (key == "scale") {
		if (ParseFloat(val, f) && f > 0.0f) { g.screen_percentage = f; ok = custom = true; }
	} else if (key == "foliage") {
		if (ParseFloat(val, f)) { g.foliage_density = f; ok = custom = true; }
	} else if (key == "view") {
		if (ParseFloat(val, f)) { g.view_distance_scale = f; ok = custom = true; }
	} else if (key == "shadows") {
		if (ParseLevel(val, level)) { g.shadow_level = level; ok = custom = true; }
	} else if (key == "gi") {
		if (ParseLevel(val, level)) { g.gi_level = level; ok = custom = true; }
	}
	if (!ok) return ECommandResult::Invalid;
	// Any individual graphics setting switches to Custom; the FPS overlay toggle does not.
	if (custom || !(key == "fps" || ParseLevel(key, level))) g.preset = EPreset::Custom;
	Sanitize(g);
	return ECommandResult::Changed;
}

} // namespace aethervale::gfx
