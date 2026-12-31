#include "ZoneLinks.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace aethervale {
namespace zone_links_detail {

enum class JType { Null, Bool, Number, String, Array, Object };

struct JValue {
	JType type = JType::Null;
	bool b = false;
	double n = 0.0;
	bool is_int = false;
	int64_t i = 0;
	std::string s;
	std::vector<JValue> arr;
	std::vector<std::string> keys;
	std::vector<JValue> vals;

	const JValue* Find(const char* key) const {
		for (size_t idx = 0; idx < keys.size(); ++idx) {
			if (keys[idx] == key) {
				return &vals[idx];
			}
		}
		return nullptr;
	}
};

class JParser {
public:
	explicit JParser(const std::string& text) : t_(text) {}
	bool Parse(JValue& out) {
		if (!Value(out, 0)) {
			return false;
		}
		Ws();
		return i_ == t_.size();
	}

private:
	void Ws() {
		while (i_ < t_.size() && (t_[i_] == ' ' || t_[i_] == '\n' || t_[i_] == '\r' || t_[i_] == '\t')) {
			++i_;
		}
	}
	bool Eat(char c) {
		Ws();
		if (i_ < t_.size() && t_[i_] == c) {
			++i_;
			return true;
		}
		return false;
	}
	bool Lit(const char* w) {
		const std::string word(w);
		if (t_.compare(i_, word.size(), word) != 0) {
			return false;
		}
		i_ += word.size();
		return true;
	}
	bool Str(std::string& out) {
		if (!Eat('"')) {
			return false;
		}
		out.clear();
		while (i_ < t_.size()) {
			const char c = t_[i_++];
			if (c == '"') {
				return true;
			}
			if (c != '\\') {
				out.push_back(c);
				continue;
			}
			if (i_ >= t_.size()) {
				return false;
			}
			const char e = t_[i_++];
			switch (e) {
			case '"': case '\\': case '/': out.push_back(e); break;
			case 'b': out.push_back('\b'); break;
			case 'f': out.push_back('\f'); break;
			case 'n': out.push_back('\n'); break;
			case 'r': out.push_back('\r'); break;
			case 't': out.push_back('\t'); break;
			default: return false;
			}
		}
		return false;
	}
	bool Num(JValue& out) {
		Ws();
		const size_t start = i_;
		if (i_ < t_.size() && t_[i_] == '-') {
			++i_;
		}
		const size_t int_start = i_;
		while (i_ < t_.size() && t_[i_] >= '0' && t_[i_] <= '9') {
			++i_;
		}
		if (i_ == int_start) {
			return false;
		}
		bool has_frac_or_exp = false;
		if (i_ < t_.size() && t_[i_] == '.') {
			has_frac_or_exp = true;
			++i_;
			const size_t frac_start = i_;
			while (i_ < t_.size() && t_[i_] >= '0' && t_[i_] <= '9') {
				++i_;
			}
			if (i_ == frac_start) {
				return false;
			}
		}
		if (i_ < t_.size() && (t_[i_] == 'e' || t_[i_] == 'E')) {
			has_frac_or_exp = true;
			++i_;
			if (i_ < t_.size() && (t_[i_] == '+' || t_[i_] == '-')) {
				++i_;
			}
			const size_t exp_start = i_;
			while (i_ < t_.size() && t_[i_] >= '0' && t_[i_] <= '9') {
				++i_;
			}
			if (i_ == exp_start) {
				return false;
			}
		}
		const std::string slice = t_.substr(start, i_ - start);
		char* end_ptr = nullptr;
		const double val = std::strtod(slice.c_str(), &end_ptr);
		if (!end_ptr || static_cast<size_t>(end_ptr - slice.c_str()) != slice.size() || !std::isfinite(val)) {
			return false;
		}
		out.type = JType::Number;
		out.n = val;
		if (!has_frac_or_exp) {
			char* iend = nullptr;
			const long long iv = std::strtoll(slice.c_str(), &iend, 10);
			if (iend && static_cast<size_t>(iend - slice.c_str()) == slice.size()) {
				out.is_int = true;
				out.i = static_cast<int64_t>(iv);
			}
		}
		return true;
	}
	bool Value(JValue& out, int depth) {
		if (depth > 32) {
			return false;
		}
		Ws();
		if (i_ >= t_.size()) {
			return false;
		}
		const char c = t_[i_];
		if (c == '"') {
			out.type = JType::String;
			return Str(out.s);
		}
		if (c == '{') {
			++i_;
			out.type = JType::Object;
			if (Eat('}')) {
				return true;
			}
			for (;;) {
				std::string k;
				if (!Str(k) || !Eat(':')) {
					return false;
				}
				JValue v;
				if (!Value(v, depth + 1)) {
					return false;
				}
				out.keys.push_back(std::move(k));
				out.vals.push_back(std::move(v));
				if (Eat('}')) {
					return true;
				}
				if (!Eat(',')) {
					return false;
				}
			}
		}
		if (c == '[') {
			++i_;
			out.type = JType::Array;
			if (Eat(']')) {
				return true;
			}
			for (;;) {
				JValue v;
				if (!Value(v, depth + 1)) {
					return false;
				}
				out.arr.push_back(std::move(v));
				if (Eat(']')) {
					return true;
				}
				if (!Eat(',')) {
					return false;
				}
			}
		}
		if (c == 't' && Lit("true")) {
			out.type = JType::Bool;
			out.b = true;
			return true;
		}
		if (c == 'f' && Lit("false")) {
			out.type = JType::Bool;
			out.b = false;
			return true;
		}
		if (c == 'n' && Lit("null")) {
			out.type = JType::Null;
			return true;
		}
		if (c == '-' || (c >= '0' && c <= '9')) {
			return Num(out);
		}
		return false;
	}

	const std::string& t_;
	size_t i_ = 0;
};

bool ReadVec2(const JValue* val, double& out_x, double& out_z) {
	if (!val || val->type != JType::Array || val->arr.size() != 2) {
		return false;
	}
	if (val->arr[0].type != JType::Number || val->arr[1].type != JType::Number) {
		return false;
	}
	out_x = val->arr[0].n;
	out_z = val->arr[1].n;
	return std::isfinite(out_x) && std::isfinite(out_z);
}

bool SetErr(std::string* out_error, const std::string& msg) {
	if (out_error) {
		*out_error = msg;
	}
	return false;
}

} // namespace zone_links_detail

FZoneLinkProjection FZoneLink::Project(double wx, double wz) const noexcept {
	const double dx = wx - start_x;
	const double dz = wz - start_z;
	return {
		dx * dir_x + dz * dir_z,
		-dx * dir_z + dz * dir_x,
	};
}

uint32_t FZoneLink::OwnerAtWorld(double wx, double wz) const noexcept {
	const FZoneLinkProjection p = Project(wx, wz);
	if (std::abs(p.lat) > width * 0.5 + FZoneLinks::EPS || p.u <= FZoneLinks::EPS || p.u >= length - FZoneLinks::EPS) {
		return 0;
	}
	return (p.u < FZoneLinks::HANDOFF_U) ? zone_ids[0] : zone_ids[1];
}

FZoneLinks::FZoneLinks() {
	// Canonical M20 zone world origins (ADR-0023 §8.2). Callers may override via SetZoneOrigin.
	origins_.push_back({1, {0.0, 0.0}});
	origins_.push_back({2, {240.0, 0.0}});
	origins_.push_back({3, {120.0, -240.0}});
}

void FZoneLinks::SetZoneOrigin(uint32_t zone_id, double origin_x, double origin_z) {
	for (auto& entry : origins_) {
		if (entry.first == zone_id) {
			entry.second = {origin_x, origin_z};
			return;
		}
	}
	origins_.push_back({zone_id, {origin_x, origin_z}});
}

bool FZoneLinks::ParseJson(const std::string& json, std::string* out_error) {
	using namespace zone_links_detail;
	JValue root;
	JParser parser(json);
	if (!parser.Parse(root) || root.type != JType::Object) {
		return SetErr(out_error, "zone_links.json: invalid JSON root object");
	}

	// Architect ruling: zone_links.json carries top-level "version": 1 (reject any unknown or missing version).
	const JValue* version_val = root.Find("version");
	if (!version_val || version_val->type != JType::Number || !version_val->is_int || version_val->i != static_cast<int64_t>(SUPPORTED_VERSION)) {
		return SetErr(out_error, "zone_links.json: unsupported or missing version (expected 1)");
	}

	const JValue* links_arr = root.Find("links");
	if (!links_arr || links_arr->type != JType::Array) {
		return SetErr(out_error, "zone_links.json: missing links array");
	}

	std::vector<FZoneLink> parsed;
	parsed.reserve(links_arr->arr.size());
	for (const JValue& item : links_arr->arr) {
		if (item.type != JType::Object) {
			return SetErr(out_error, "zone_links.json: link entry must be an object");
		}
		const JValue* id_val = item.Find("id");
		if (!id_val || id_val->type != JType::String || id_val->s.empty()) {
			return SetErr(out_error, "zone_links.json: link missing non-empty id");
		}
		for (const FZoneLink& existing : parsed) {
			if (existing.id == id_val->s) {
				return SetErr(out_error, "zone_links.json: duplicate link id " + id_val->s);
			}
		}

		const JValue* zids_val = item.Find("zone_ids");
		if (!zids_val || zids_val->type != JType::Array || zids_val->arr.size() != 2 ||
			!zids_val->arr[0].is_int || !zids_val->arr[1].is_int ||
			zids_val->arr[0].i <= 0 || zids_val->arr[1].i <= 0 ||
			zids_val->arr[0].i == zids_val->arr[1].i) {
			return SetErr(out_error, "zone_links.json: link " + id_val->s + " has invalid zone_ids");
		}

		double sx = 0.0, sz = 0.0, ex = 0.0, ez = 0.0;
		if (!ReadVec2(item.Find("start"), sx, sz) || !ReadVec2(item.Find("end"), ex, ez)) {
			return SetErr(out_error, "zone_links.json: link " + id_val->s + " has invalid start/end");
		}

		const JValue* width_val = item.Find("width");
		if (!width_val || width_val->type != JType::Number || !std::isfinite(width_val->n) ||
			width_val->n <= 2.0 * SIDE_MARGIN) {
			return SetErr(out_error, "zone_links.json: link " + id_val->s + " has invalid width");
		}

		const double dx = ex - sx;
		const double dz = ez - sz;
		const double len = std::hypot(dx, dz);
		if (!std::isfinite(len) || len <= EPS) {
			return SetErr(out_error, "zone_links.json: link " + id_val->s + " has zero length");
		}

		FZoneLink link;
		link.id = id_val->s;
		link.zone_ids[0] = static_cast<uint32_t>(zids_val->arr[0].i);
		link.zone_ids[1] = static_cast<uint32_t>(zids_val->arr[1].i);
		link.start_x = sx;
		link.start_z = sz;
		link.end_x = ex;
		link.end_z = ez;
		link.width = width_val->n;
		link.dir_x = dx / len;
		link.dir_z = dz / len;
		link.length = len;
		parsed.push_back(std::move(link));
	}

	links_ = std::move(parsed);
	return true;
}

bool FZoneLinks::LoadFromFile(const std::string& file_path, std::string* out_error) {
	std::ifstream in(file_path);
	if (!in.is_open()) {
		return zone_links_detail::SetErr(out_error, "could not open " + file_path);
	}
	std::ostringstream ss;
	ss << in.rdbuf();
	return ParseJson(ss.str(), out_error);
}

const FZoneLink* FZoneLinks::FindLink(const std::string& id) const noexcept {
	for (const FZoneLink& l : links_) {
		if (l.id == id) {
			return &l;
		}
	}
	return nullptr;
}

FZoneLinkVec2 FZoneLinks::Origin(uint32_t zone_id) const noexcept {
	for (const auto& entry : origins_) {
		if (entry.first == zone_id) {
			return entry.second;
		}
	}
	return {0.0, 0.0};
}

FZoneLinkVec2 FZoneLinks::ToWorld(uint32_t zone_id, double local_x, double local_z) const noexcept {
	const FZoneLinkVec2 o = Origin(zone_id);
	return {local_x + o.x, local_z + o.z};
}

FZoneLinkVec2 FZoneLinks::ToLocal(uint32_t zone_id, double world_x, double world_z) const noexcept {
	const FZoneLinkVec2 o = Origin(zone_id);
	return {world_x - o.x, world_z - o.z};
}

bool FZoneLinks::CorridorContainsLocal(
	uint32_t zone_id,
	double local_x,
	double local_z,
	double margin
) const noexcept {
	const FZoneLinkVec2 w = ToWorld(zone_id, local_x, local_z);
	for (const FZoneLink& link : links_) {
		if (link.zone_ids[0] != zone_id && link.zone_ids[1] != zone_id) {
			continue;
		}
		const FZoneLinkProjection p = link.Project(w.x, w.z);
		if (std::abs(p.lat) <= link.width * 0.5 - margin + EPS &&
			p.u >= -EPS && p.u <= link.length + EPS) {
			return true;
		}
	}
	return false;
}

bool FZoneLinks::IsPositionAllowed(uint32_t zone_id, double local_x, double local_z) const noexcept {
	if (!std::isfinite(local_x) || !std::isfinite(local_z)) {
		return false;
	}
	const bool in_core = (local_x >= CORE_MIN && local_x <= CORE_MAX &&
		local_z >= CORE_MIN && local_z <= CORE_MAX);
	return in_core || CorridorContainsLocal(zone_id, local_x, local_z, 0.0);
}

bool FZoneLinks::IsWalkable(uint32_t zone_id, double local_x, double local_z) const noexcept {
	if (!std::isfinite(local_x) || !std::isfinite(local_z)) {
		return false;
	}
	const bool in_core = (local_x >= CORE_MIN - EPS && local_x <= CORE_MAX + EPS &&
		local_z >= CORE_MIN - EPS && local_z <= CORE_MAX + EPS);
	return in_core || CorridorContainsLocal(zone_id, local_x, local_z, SIDE_MARGIN);
}

FZoneLinkVec2 FZoneLinks::ClampPosition(uint32_t zone_id, double local_x, double local_z) const noexcept {
	if (!std::isfinite(local_x) || !std::isfinite(local_z)) {
		return {0.0, 0.0};
	}
	if (IsPositionAllowed(zone_id, local_x, local_z)) {
		return {local_x, local_z};
	}
	return {
		std::clamp(local_x, CORE_MIN, CORE_MAX),
		std::clamp(local_z, CORE_MIN, CORE_MAX),
	};
}

FZoneLinkVec2 FZoneLinks::ConstrainMove(
	uint32_t zone_id,
	double from_x,
	double from_z,
	double to_x,
	double to_z
) const noexcept {
	if (IsWalkable(zone_id, to_x, to_z)) {
		return {to_x, to_z};
	}
	if (!IsWalkable(zone_id, from_x, from_z)) {
		return ClampPosition(zone_id, to_x, to_z);
	}
	const double dx = to_x - from_x;
	const double dz = to_z - from_z;
	const double dist = std::hypot(dx, dz);
	const size_t steps = static_cast<size_t>(std::max(1.0, std::ceil(dist / 0.25)));
	FZoneLinkVec2 pos{from_x, from_z};
	for (size_t s = 0; s < steps; ++s) {
		const FZoneLinkVec2 target{
			pos.x + dx / static_cast<double>(steps),
			pos.z + dz / static_cast<double>(steps),
		};
		if (IsWalkable(zone_id, target.x, target.z)) {
			pos = target;
			continue;
		}
		const FZoneLinkVec2 try_x{target.x, pos.z};
		const FZoneLinkVec2 try_z{pos.x, target.z};
		const bool ok_x = IsWalkable(zone_id, try_x.x, try_x.z);
		const bool ok_z = IsWalkable(zone_id, try_z.x, try_z.z);
		if (ok_x && ok_z) {
			pos = (std::abs(try_x.x - pos.x) >= std::abs(try_z.z - pos.z)) ? try_x : try_z;
		} else if (ok_x) {
			pos = try_x;
		} else if (ok_z) {
			pos = try_z;
		} else {
			FZoneLinkVec2 best = pos;
			for (int i = 1; i <= 8; ++i) {
				const double t = static_cast<double>(i) / 8.0;
				const FZoneLinkVec2 p{
					pos.x + (target.x - pos.x) * t,
					pos.z + (target.z - pos.z) * t,
				};
				if (IsWalkable(zone_id, p.x, p.z)) {
					best = p;
				} else {
					break;
				}
			}
			pos = best;
		}
	}
	return pos;
}

} // namespace aethervale
