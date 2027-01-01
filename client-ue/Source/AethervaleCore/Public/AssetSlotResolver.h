#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "AethervaleCoreExport.h"

namespace aethervale {

/// Three-tier runtime asset resolution priority (ADR-0017 Section 3).
enum class EAssetSlotTier : uint8_t {
	None = 0,
	LocalFab = 1,
	Cc0Baseline = 2,
	EngineFallback = 3,
};

struct AETHERVALECORE_API FAssetSlotDefinition {
	std::string slot_id;
	std::string cc0_baseline_path;
	std::string engine_fallback_path;
	double target_height_cm = 0.0;
	double default_yaw_offset_deg = 0.0;
	int32_t wpo_disable_distance_cm = 0;
	bool require_nanite = false;
};

struct AETHERVALECORE_API FLocalFabBinding {
	std::string slot_id;
	std::string asset_path;
	double scale_multiplier = 1.0;
	double forward_yaw_offset_deg = 0.0;
	double measured_height_cm = 0.0;
	int32_t wpo_disable_distance_cm = 0;
	bool nanite_enabled = true;
	bool ism_material_flags_ok = true;
	std::string anim_idle;
	std::string anim_walk;
	std::string anim_run;
	std::string anim_attack;
	std::string anim_death;

	// Kingsmarket architecture fit settings written by scripts/bind_fab_assets.py (#240).
	// The shared zone footprints stay authoritative; these only describe how a kit piece is fitted.
	std::string footprint_fit;
	double target_width_cm = 0.0;
	double target_depth_cm = 0.0;
	double yaw_offset_deg = 0.0;
	/// Door position in mesh-local cm ([x, y]); absent means the center of the mesh's +X front face.
	bool has_door_local_offset = false;
	double door_local_offset_x_cm = 0.0;
	double door_local_offset_y_cm = 0.0;
	/// Optional mesh-space door side and signed along-wall offset from the wall center.
	std::string kit_door_side;
	double kit_door_offset_cm = 0.0;
	/// Optional reason to keep the CC0 building instead of placing a kit mesh.
	std::string kit_hold;
	/// Gate inner opening: fraction of the longer horizontal mesh span, or width in unscaled mesh cm.
	/// opening_fraction wins when both are present; when neither is present the runtime uses its default.
	bool has_opening_fraction = false;
	double opening_fraction = 0.0;
	bool has_opening_width_cm = false;
	double opening_width_cm = 0.0;
	/// Offset of the inner opening center from the mesh bounds center, along the longer horizontal axis.
	double opening_center_offset_cm = 0.0;
	/// "measured" or "override"; empty when the binder did not record a source.
	std::string opening_source;
	/// Optional uniform-scale cap for this slot (0 = uncapped).
	double max_uniform_scale = 0.0;
	/// Full mesh bounds measured by the binder inside UE (absent in offline bindings).
	bool has_measured_bounds = false;
	/// Sides of the kit piece that are open (no wall): any of north, south, east, west (wire -z, +z, +x, -x).
	/// has_kit_open_sides is false when the binding does not say, which is treated as unknown.
	bool has_kit_open_sides = false;
	std::vector<std::string> kit_open_sides;
	double measured_bounds_min_cm[3] = {0.0, 0.0, 0.0};
	double measured_bounds_max_cm[3] = {0.0, 0.0, 0.0};
};

struct AETHERVALECORE_API FResolvedAssetSlot {
	std::string slot_id;
	EAssetSlotTier tier = EAssetSlotTier::None;
	std::string resolved_path;
	double scale_multiplier = 1.0;
	double forward_yaw_offset_deg = 0.0;
	int32_t wpo_disable_distance_cm = 0;
	bool nanite_enabled = false;
};

/// Computes a safely clamped uniform scale multiplier to normalize a mesh's measured Z height
/// (in centimeters) to the slot's target metric height. Returns 1.0 when either height is <= 0.
AETHERVALECORE_API double ComputeMetricScaleMultiplier(
	double MeasuredHeightCm,
	double TargetHeightCm,
	double MinClamp = 0.05,
	double MaxClamp = 25.0);

/// Wraps an arbitrary yaw offset in degrees into (-180.0, 180.0].
AETHERVALECORE_API double NormalizeForwardYawOffsetDeg(double RawYawDeg);

/// Maps an asset's authored forward axis ("+X", "+Y", "-X", "-Y") to the yaw offset needed
/// to align with Unreal Engine's native +X forward convention.
AETHERVALECORE_API double ComputeForwardYawOffsetForAxis(std::string_view ForwardAxis);

/// Deterministic 3-tier slot resolver (ADR-0017):
///   Tier 1: Local AAA Fab override (if present in LocalBinding and AssetExistsFn returns true)
///   Tier 2: CC0 / MIT Baseline (if Def.cc0_baseline_path exists)
///   Tier 3: Engine BasicShape / headless CI fallback
AETHERVALECORE_API FResolvedAssetSlot ResolveAssetSlot(
	const FAssetSlotDefinition& Def,
	const FLocalFabBinding* LocalBinding,
	const std::function<bool(const std::string&)>& AssetExistsFn);

/// Lightweight zero-dependency parser for the JSON emitted by scripts/bind_fab_assets.py
/// (client-ue/Saved/Config/AethervaleFabBindings.json).
AETHERVALECORE_API bool ParseLocalFabBindingsJson(
	std::string_view JsonText,
	std::vector<FLocalFabBinding>& OutBindings);

} // namespace aethervale
