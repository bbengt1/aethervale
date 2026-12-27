#include "AssetSlotResolver.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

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
			OutBindings.push_back(std::move(entry));
		}
	}
	return true;
}

} // namespace aethervale
