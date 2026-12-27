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
