#include "AssetSlotResolver.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace aethervale {

namespace {

bool ExtractJsonStringField(std::string_view Obj, std::string_view Key, std::string& OutVal) {
	const std::string needle = "\"" + std::string(Key) + "\"";
	const size_t keyPos = Obj.find(needle);
	if (keyPos == std::string_view::npos) {
		return false;
	}
	const size_t colonPos = Obj.find(':', keyPos + needle.size());
	if (colonPos == std::string_view::npos) {
		return false;
	}
	size_t q1 = colonPos + 1;
	while (q1 < Obj.size() && std::isspace(static_cast<unsigned char>(Obj[q1]))) {
		++q1;
	}
	if (q1 >= Obj.size() || Obj[q1] != '"') {
		return false;
	}
	++q1;
	std::string result;
	while (q1 < Obj.size()) {
		const char c = Obj[q1++];
		if (c == '\\' && q1 < Obj.size()) {
			result.push_back(Obj[q1++]);
		} else if (c == '"') {
			OutVal = std::move(result);
			return true;
		} else {
			result.push_back(c);
		}
	}
	return false;
}

bool ExtractJsonNumberField(std::string_view Obj, std::string_view Key, double& OutVal) {
	const std::string needle = "\"" + std::string(Key) + "\"";
	const size_t keyPos = Obj.find(needle);
	if (keyPos == std::string_view::npos) {
		return false;
	}
	const size_t colonPos = Obj.find(':', keyPos + needle.size());
	if (colonPos == std::string_view::npos) {
		return false;
	}
	size_t p = colonPos + 1;
	while (p < Obj.size() && std::isspace(static_cast<unsigned char>(Obj[p]))) {
		++p;
	}
	if (p >= Obj.size()) {
		return false;
	}
	std::string numBuf;
	while (p < Obj.size()) {
		const char c = Obj[p];
		if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E') {
			numBuf.push_back(c);
			++p;
		} else {
			break;
		}
	}
	if (numBuf.empty()) {
		return false;
	}
	char* endPtr = nullptr;
	const double parsed = std::strtod(numBuf.c_str(), &endPtr);
	if (endPtr == numBuf.c_str() || !std::isfinite(parsed)) {
		return false;
	}
	OutVal = parsed;
	return true;
}

bool ExtractJsonBoolField(std::string_view Obj, std::string_view Key, bool& OutVal) {
	const std::string needle = "\"" + std::string(Key) + "\"";
	const size_t keyPos = Obj.find(needle);
	if (keyPos == std::string_view::npos) {
		return false;
	}
	const size_t colonPos = Obj.find(':', keyPos + needle.size());
	if (colonPos == std::string_view::npos) {
		return false;
	}
	size_t p = colonPos + 1;
	while (p < Obj.size() && std::isspace(static_cast<unsigned char>(Obj[p]))) {
		++p;
	}
	if (Obj.substr(p, 4) == "true") {
		OutVal = true;
		return true;
	}
	if (Obj.substr(p, 5) == "false") {
		OutVal = false;
		return true;
	}
	return false;
}

} // namespace

double ComputeMetricScaleMultiplier(
	double MeasuredHeightCm,
	double TargetHeightCm,
	double MinClamp,
	double MaxClamp) {
	if (!std::isfinite(MeasuredHeightCm) || !std::isfinite(TargetHeightCm) ||
	    MeasuredHeightCm <= 1e-3 || TargetHeightCm <= 1e-3) {
		return 1.0;
	}
	const double raw = TargetHeightCm / MeasuredHeightCm;
	return std::clamp(raw, MinClamp, MaxClamp);
}

double NormalizeForwardYawOffsetDeg(double RawYawDeg) {
	if (!std::isfinite(RawYawDeg)) {
		return 0.0;
	}
	double wrapped = std::fmod(RawYawDeg, 360.0);
	if (wrapped > 180.0) {
		wrapped -= 360.0;
	} else if (wrapped <= -180.0) {
		wrapped += 360.0;
	}
	if (std::abs(wrapped) < 1e-9) {
		return 0.0;
	}
	return wrapped;
}

double ComputeForwardYawOffsetForAxis(std::string_view ForwardAxis) {
	std::string upper;
	upper.reserve(ForwardAxis.size());
	for (char c : ForwardAxis) {
		if (!std::isspace(static_cast<unsigned char>(c))) {
			upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
		}
	}
	if (upper == "+X" || upper == "X") {
		return 0.0;
	}
	if (upper == "+Y" || upper == "Y") {
		return -90.0;
	}
	if (upper == "-X") {
		return 180.0;
	}
	if (upper == "-Y") {
		return 90.0;
	}
	return 0.0;
}

FResolvedAssetSlot ResolveAssetSlot(
	const FAssetSlotDefinition& Def,
	const FLocalFabBinding* LocalBinding,
	const std::function<bool(const std::string&)>& AssetExistsFn) {
	FResolvedAssetSlot out;
	out.slot_id = Def.slot_id;
	out.wpo_disable_distance_cm = Def.wpo_disable_distance_cm;

	const auto exists = [&](const std::string& Path) -> bool {
		return !Path.empty() && AssetExistsFn && AssetExistsFn(Path);
	};

	// Tier 1: Local AAA Fab Pack
	if (LocalBinding != nullptr &&
	    LocalBinding->slot_id == Def.slot_id &&
	    exists(LocalBinding->asset_path)) {
		out.tier = EAssetSlotTier::LocalFab;
		out.resolved_path = LocalBinding->asset_path;
		const double rawScale = std::isfinite(LocalBinding->scale_multiplier) && LocalBinding->scale_multiplier > 0.0
			? LocalBinding->scale_multiplier
			: 1.0;
		out.scale_multiplier = std::clamp(rawScale, 0.05, 25.0);
		out.forward_yaw_offset_deg = NormalizeForwardYawOffsetDeg(LocalBinding->forward_yaw_offset_deg);
		out.wpo_disable_distance_cm = LocalBinding->wpo_disable_distance_cm > 0
			? LocalBinding->wpo_disable_distance_cm
			: Def.wpo_disable_distance_cm;
		out.nanite_enabled = LocalBinding->nanite_enabled;
		return out;
	}

	// Tier 2: Redistributable CC0 / MIT Baseline
	if (exists(Def.cc0_baseline_path)) {
		out.tier = EAssetSlotTier::Cc0Baseline;
		out.resolved_path = Def.cc0_baseline_path;
		out.scale_multiplier = 1.0;
		out.forward_yaw_offset_deg = NormalizeForwardYawOffsetDeg(Def.default_yaw_offset_deg);
		out.nanite_enabled = Def.require_nanite;
		return out;
	}

	// Tier 3: Headless Engine Fallback
	out.tier = EAssetSlotTier::EngineFallback;
	out.resolved_path = Def.engine_fallback_path;
	out.scale_multiplier = 1.0;
	out.forward_yaw_offset_deg = 0.0;
	out.nanite_enabled = false;
	return out;
}


/// Reads "key": [a, b] (two numbers). Returns false when absent or malformed.
bool ExtractJsonNumberPairField(std::string_view Obj, std::string_view Key, double& OutA, double& OutB) {
	const std::string needle = "\"" + std::string(Key) + "\"";
	size_t at = Obj.find(needle);
	if (at == std::string_view::npos) {
		return false;
	}
	at = Obj.find('[', at + needle.size());
	if (at == std::string_view::npos) {
		return false;
	}
	const size_t end = Obj.find(']', at);
	if (end == std::string_view::npos) {
		return false;
	}
	const std::string body(Obj.substr(at + 1, end - at - 1));
	const size_t comma = body.find(',');
	if (comma == std::string::npos) {
		return false;
	}
	try {
		OutA = std::stod(body.substr(0, comma));
		OutB = std::stod(body.substr(comma + 1));
	} catch (...) {
		return false;
	}
	return std::isfinite(OutA) && std::isfinite(OutB);
}

/// Reads "key": [a, b, c] (three numbers).
bool ExtractJsonNumberTripleField(std::string_view Obj, std::string_view Key, double* Out) {
	const std::string needle = "\"" + std::string(Key) + "\"";
	size_t at = Obj.find(needle);
	if (at == std::string_view::npos) {
		return false;
	}
	at = Obj.find('[', at + needle.size());
	if (at == std::string_view::npos) {
		return false;
	}
	const size_t end = Obj.find(']', at);
	if (end == std::string_view::npos) {
		return false;
	}
	std::string body(Obj.substr(at + 1, end - at - 1));
	for (char& c : body) {
		if (c == ',') {
			c = ' ';
		}
	}
	std::istringstream in(body);
	double v[3];
	if (!(in >> v[0] >> v[1] >> v[2])) {
		return false;
	}
	for (int i = 0; i < 3; ++i) {
		if (!std::isfinite(v[i])) {
			return false;
		}
		Out[i] = v[i];
	}
	return true;
}


/// Reads "key": ["a", "b"]. Sets Present when the key exists. Returns the strings.
bool ExtractJsonStringArrayField(std::string_view Obj, std::string_view Key, std::vector<std::string>& Out, bool& Present) {
	Present = false;
	Out.clear();
	const std::string needle = "\"" + std::string(Key) + "\"";
	size_t at = Obj.find(needle);
	if (at == std::string_view::npos) {
		return false;
	}
	Present = true;
	at = Obj.find('[', at + needle.size());
	if (at == std::string_view::npos) {
		return false;
	}
	const size_t end = Obj.find(']', at);
	if (end == std::string_view::npos) {
		return false;
	}
	size_t p = at + 1;
	while (p < end) {
		const size_t q1 = Obj.find('"', p);
		if (q1 == std::string_view::npos || q1 >= end) {
			break;
		}
		const size_t q2 = Obj.find('"', q1 + 1);
		if (q2 == std::string_view::npos || q2 > end) {
			break;
		}
		Out.emplace_back(Obj.substr(q1 + 1, q2 - q1 - 1));
		p = q2 + 1;
	}
	return true;
}

bool ParseLocalFabBindingsJson(
	std::string_view JsonText,
	std::vector<FLocalFabBinding>& OutBindings) {
	OutBindings.clear();
	const size_t bindingsKey = JsonText.find("\"bindings\"");
	if (bindingsKey == std::string_view::npos) {
		return false;
	}
	const size_t arrStart = JsonText.find('[', bindingsKey);
	if (arrStart == std::string_view::npos) {
		return false;
	}

	size_t pos = arrStart + 1;
	while (pos < JsonText.size()) {
		while (pos < JsonText.size() &&
		       (std::isspace(static_cast<unsigned char>(JsonText[pos])) || JsonText[pos] == ',')) {
			++pos;
		}
		if (pos >= JsonText.size() || JsonText[pos] == ']') {
			return true;
		}
		if (JsonText[pos] != '{') {
			return false;
		}
		const size_t objStart = pos;
		int depth = 0;
		bool inString = false;
		while (pos < JsonText.size()) {
			const char c = JsonText[pos++];
			if (c == '\\' && inString && pos < JsonText.size()) {
				++pos;
				continue;
			}
			if (c == '"') {
				inString = !inString;
			} else if (!inString) {
				if (c == '{') {
					++depth;
				} else if (c == '}') {
					--depth;
					if (depth == 0) {
						break;
					}
				}
			}
		}
		if (depth != 0) {
			return false;
		}
		const std::string_view objView = JsonText.substr(objStart, pos - objStart);
		FLocalFabBinding entry;
		if (ExtractJsonStringField(objView, "slot_id", entry.slot_id) &&
		    ExtractJsonStringField(objView, "asset_path", entry.asset_path)) {
			double tmpNum = 0.0;
			if (ExtractJsonNumberField(objView, "scale_multiplier", tmpNum)) {
				entry.scale_multiplier = tmpNum;
			}
			if (ExtractJsonNumberField(objView, "forward_yaw_offset_deg", tmpNum)) {
				entry.forward_yaw_offset_deg = tmpNum;
			}
			if (ExtractJsonNumberField(objView, "measured_height_cm", tmpNum)) {
				entry.measured_height_cm = tmpNum;
			}
			if (ExtractJsonNumberField(objView, "wpo_disable_distance_cm", tmpNum)) {
				entry.wpo_disable_distance_cm = static_cast<int32_t>(tmpNum);
			}
			bool tmpBool = false;
			if (ExtractJsonBoolField(objView, "nanite_enabled", tmpBool)) {
				entry.nanite_enabled = tmpBool;
			}
			if (ExtractJsonBoolField(objView, "ism_material_flags_ok", tmpBool)) {
				entry.ism_material_flags_ok = tmpBool;
			}
			ExtractJsonStringField(objView, "anim_idle", entry.anim_idle);
			ExtractJsonStringField(objView, "anim_walk", entry.anim_walk);
			ExtractJsonStringField(objView, "anim_run", entry.anim_run);
			ExtractJsonStringField(objView, "anim_attack", entry.anim_attack);
			ExtractJsonStringField(objView, "anim_death", entry.anim_death);
			ExtractJsonStringField(objView, "footprint_fit", entry.footprint_fit);
			if (ExtractJsonNumberField(objView, "target_width_cm", tmpNum)) {
				entry.target_width_cm = tmpNum;
			}
			if (ExtractJsonNumberField(objView, "target_depth_cm", tmpNum)) {
				entry.target_depth_cm = tmpNum;
			}
			if (ExtractJsonNumberField(objView, "yaw_offset_deg", tmpNum)) {
				entry.yaw_offset_deg = tmpNum;
			}
			if (ExtractJsonNumberField(objView, "max_uniform_scale", tmpNum)) {
				entry.max_uniform_scale = tmpNum;
			}
			// A present but non-numeric gate value is kept as invalid, so the runtime rejects the gate.
			if (objView.find("\"opening_fraction\"") != std::string_view::npos) {
				entry.has_opening_fraction = true;
				if (!ExtractJsonNumberField(objView, "opening_fraction", entry.opening_fraction)) {
					entry.opening_fraction = -1.0;
				}
			}
			if (objView.find("\"opening_width_cm\"") != std::string_view::npos) {
				entry.has_opening_width_cm = true;
				if (!ExtractJsonNumberField(objView, "opening_width_cm", entry.opening_width_cm)) {
					entry.opening_width_cm = -1.0;
				}
			}
			ExtractJsonStringField(objView, "opening_source", entry.opening_source);
			if (objView.find("\"opening_center_offset_cm\"") != std::string_view::npos) {
				if (!ExtractJsonNumberField(objView, "opening_center_offset_cm", entry.opening_center_offset_cm)) {
					entry.opening_center_offset_cm = std::numeric_limits<double>::quiet_NaN();
				}
			}
			entry.has_door_local_offset = ExtractJsonNumberPairField(
				objView, "door_local_offset", entry.door_local_offset_x_cm, entry.door_local_offset_y_cm);
			ExtractJsonStringArrayField(objView, "kit_open_sides", entry.kit_open_sides, entry.has_kit_open_sides);
			ExtractJsonStringField(objView, "kit_door_side", entry.kit_door_side);
			ExtractJsonNumberField(objView, "kit_door_offset_cm", entry.kit_door_offset_cm);
			if (objView.find("\"kit_hold\"") != std::string_view::npos) {
				if (!ExtractJsonStringField(objView, "kit_hold", entry.kit_hold) || entry.kit_hold.empty()) {
					entry.kit_hold = "invalid kit_hold";
				}
			}
			entry.has_measured_bounds =
				ExtractJsonNumberTripleField(objView, "measured_bounds_min_cm", entry.measured_bounds_min_cm) &&
				ExtractJsonNumberTripleField(objView, "measured_bounds_max_cm", entry.measured_bounds_max_cm);
			OutBindings.push_back(std::move(entry));
		}
	}
	return true;
}

} // namespace aethervale
