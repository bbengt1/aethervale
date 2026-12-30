#include "CollisionWorld.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <utility>

#include "HeightmapSampler.h"
#include "MovementSim.h"

namespace aethervale {
namespace collision_detail {

using V2 = FCollisionVec2;
using K = FCollisionConstants;

double Dot(V2 a, V2 b) { return a.x * b.x + a.z * b.z; }
double Len(V2 a) { return std::sqrt(Dot(a, a)); }
V2 Add(V2 a, V2 b, double k) { return {a.x + b.x * k, a.z + b.z * k}; }
V2 ToLocal(V2 v, double c, double s) { return {v.x * c - v.z * s, v.x * s + v.z * c}; }

bool RayCircle(V2 p, V2 d, V2 c, double r, double& out_t) {
	const V2 m{p.x - c.x, p.z - c.z};
	const double b = Dot(m, d);
	if (b >= 0.0) return false;
	const double a = Dot(d, d);
	const double k = Dot(m, m) - r * r;
	const double disc = b * b - a * k;
	if (disc <= 0.0) return false;
	const double t = std::max((-b - std::sqrt(disc)) / a, 0.0);
	if (t < 1.0) { out_t = t; return true; }
	return false;
}

// ---- Minimal JSON DOM (no exceptions; UE builds disable them) ----

enum class JType { Null, Bool, Number, String, Array, Object };

struct JValue {
	JType type = JType::Null;
	bool b = false;
	double n = 0.0;
	std::string s;
	std::vector<JValue> arr;
	std::vector<std::string> keys;
	std::vector<JValue> vals;

	const JValue* Find(const char* key) const {
		for (size_t i = 0; i < keys.size(); ++i) if (keys[i] == key) return &vals[i];
		return nullptr;
	}
	/// Like Find, but treats JSON null as absent (serde Option).
	const JValue* Opt(const char* key) const {
		const JValue* v = Find(key);
		return (v && v->type != JType::Null) ? v : nullptr;
	}
};

class JParser {
public:
	explicit JParser(const std::string& text) : t_(text) {}
	bool Parse(JValue& out) {
		if (!Value(out, 0)) return false;
		Ws();
		return i_ == t_.size();
	}
private:
	void Ws() { while (i_ < t_.size() && (t_[i_] == ' ' || t_[i_] == '\n' || t_[i_] == '\r' || t_[i_] == '\t')) ++i_; }
	bool Eat(char c) { Ws(); if (i_ < t_.size() && t_[i_] == c) { ++i_; return true; } return false; }
	bool Lit(const char* w) {
		const std::string word(w);
		if (t_.compare(i_, word.size(), word) != 0) return false;
		i_ += word.size();
		return true;
	}
	bool Str(std::string& out) {
		if (!Eat('"')) return false;
		while (i_ < t_.size()) {
			const char c = t_[i_++];
			if (c == '"') return true;
			if (c != '\\') { out.push_back(c); continue; }
			if (i_ >= t_.size()) return false;
			const char e = t_[i_++];
			switch (e) {
			case '"': case '\\': case '/': out.push_back(e); break;
			case 'b': out.push_back('\b'); break;
			case 'f': out.push_back('\f'); break;
			case 'n': out.push_back('\n'); break;
			case 'r': out.push_back('\r'); break;
			case 't': out.push_back('\t'); break;
			case 'u': {
				if (i_ + 4 > t_.size()) return false;
				const unsigned long cp = std::strtoul(t_.substr(i_, 4).c_str(), nullptr, 16);
				i_ += 4;
				if (cp < 0x80) out.push_back(static_cast<char>(cp));
				else if (cp < 0x800) {
					out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
					out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
				} else {
					out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
					out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
					out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
				}
				break;
			}
			default: return false;
			}
		}
		return false;
	}
	bool Value(JValue& v, int depth) {
		if (depth > 64) return false;
		Ws();
		if (i_ >= t_.size()) return false;
		const char c = t_[i_];
		if (c == '{') {
			++i_;
			v.type = JType::Object;
			if (Eat('}')) return true;
			do {
				std::string key;
				JValue child;
				if (!Str(key) || !Eat(':') || !Value(child, depth + 1)) return false;
				v.keys.push_back(std::move(key));
				v.vals.push_back(std::move(child));
			} while (Eat(','));
			return Eat('}');
		}
		if (c == '[') {
			++i_;
			v.type = JType::Array;
			if (Eat(']')) return true;
			do {
				JValue child;
				if (!Value(child, depth + 1)) return false;
				v.arr.push_back(std::move(child));
			} while (Eat(','));
			return Eat(']');
		}
		if (c == '"') { v.type = JType::String; return Str(v.s); }
		if (c == 't') { v.type = JType::Bool; v.b = true; return Lit("true"); }
		if (c == 'f') { v.type = JType::Bool; v.b = false; return Lit("false"); }
		if (c == 'n') { v.type = JType::Null; return Lit("null"); }
		if (c == '-' || (c >= '0' && c <= '9')) {
			const char* start = t_.c_str() + i_;
			char* end = nullptr;
			v.n = std::strtod(start, &end);
			if (end == start) return false;
			i_ += static_cast<size_t>(end - start);
			v.type = JType::Number;
			return true;
		}
		return false;
	}
	const std::string& t_;
	size_t i_ = 0;
};

bool ReadFile(const std::string& path, std::string& out) {
	std::ifstream in(path, std::ios::binary);
	if (!in) return false;
	std::ostringstream ss;
	ss << in.rdbuf();
	out = ss.str();
	return true;
}

bool Num(const JValue& o, const char* key, double& out) {
	const JValue* v = o.Find(key);
	if (!v || v->type != JType::Number || !std::isfinite(v->n)) return false;
	out = v->n;
	return true;
}

bool Vec(const JValue& o, const char* key, size_t n, double* out) {
	const JValue* v = o.Find(key);
	if (!v || v->type != JType::Array || v->arr.size() != n) return false;
	for (size_t i = 0; i < n; ++i) {
		if (v->arr[i].type != JType::Number) return false;
		out[i] = v->arr[i].n;
	}
	return true;
}

bool Fail(std::string* err, const std::string& msg) {
	if (err) *err = msg;
	return false;
}

bool IsU64(const JValue& v) { return v.type == JType::Number && v.n >= 0.0 && v.n == std::floor(v.n); }

bool ParseCollider(const JValue& o, FCollider& out, std::string* err) {
	static const char* const kKnown[] = {"id", "type", "x", "z", "r", "half_w", "half_d", "yaw_deg",
		"y_min", "y_max", "world_object_id", "source", "blocks_los"};
	if (o.type != JType::Object) return Fail(err, "collider is not an object");
	for (const std::string& k : o.keys) {
		bool known = false;
		for (const char* name : kKnown) if (k == name) { known = true; break; }
		if (!known) return Fail(err, "unknown collider field '" + k + "'");
	}
	const JValue* id = o.Find("id");
	const JValue* type = o.Find("type");
	if (!id || id->type != JType::String || id->s.empty()) return Fail(err, "collider with missing or empty id");
	const std::string who = "collider '" + id->s + "': ";
	if (!type || type->type != JType::String) return Fail(err, who + "missing type");
	double x, z, y_min, y_max;
	if (!Num(o, "x", x) || !Num(o, "z", z) || !Num(o, "y_min", y_min) || !Num(o, "y_max", y_max))
		return Fail(err, who + "x, z, y_min and y_max must be finite numbers");
	if (y_min >= y_max) return Fail(err, who + "y_min must be < y_max");
	if (type->s == "circle") {
		double r;
		if (o.Opt("half_w") || o.Opt("half_d") || o.Opt("yaw_deg")) return Fail(err, who + "circle takes only r");
		if (!Num(o, "r", r) || r <= 0.0) return Fail(err, who + "r must be > 0");
		out = FCollider::MakeCircle(id->s, x, z, r, y_min, y_max);
	} else if (type->s == "obb") {
		double hw, hd, deg;
		if (o.Opt("r")) return Fail(err, who + "obb does not take r");
		if (!Num(o, "half_w", hw) || hw <= 0.0) return Fail(err, who + "half_w must be > 0");
		if (!Num(o, "half_d", hd) || hd <= 0.0) return Fail(err, who + "half_d must be > 0");
		if (!Num(o, "yaw_deg", deg)) return Fail(err, who + "missing yaw_deg");
		out = FCollider::MakeObb(id->s, x, z, hw, hd, deg, y_min, y_max);
	} else {
		return Fail(err, who + "unknown type '" + type->s + "'");
	}
	if (const JValue* w = o.Opt("world_object_id")) {
		if (!IsU64(*w)) return Fail(err, who + "invalid world_object_id");
		out.has_world_object = true;
		out.world_object_id = static_cast<uint64_t>(w->n);
	}
	if (const JValue* s = o.Opt("source")) {
		if (s->type != JType::String) return Fail(err, who + "invalid source");
		out.source = s->s;
	}
	if (const JValue* b = o.Opt("blocks_los")) {
		if (b->type != JType::Bool) return Fail(err, who + "blocks_los must be a boolean");
		out.blocks_los = b->b;
	}
	return true;
}

bool ParseColliders(const JValue& arr, std::vector<FCollider>& out, std::string* err) {
	if (arr.type != JType::Array) return Fail(err, "colliders is not an array");
	for (const JValue& item : arr.arr) {
		FCollider c;
		if (!ParseCollider(item, c, err)) return false;
		for (const FCollider& prev : out) if (prev.id == c.id) return Fail(err, "duplicate collider id '" + c.id + "'");
		out.push_back(std::move(c));
	}
	return true;
}

} // namespace collision_detail

FCollider FCollider::MakeCircle(const std::string& in_id, double in_x, double in_z, double in_r, double in_y_min, double in_y_max) {
	FCollider c;
	c.id = in_id; c.shape = EColliderShape::Circle;
	c.x = in_x; c.z = in_z; c.r = in_r; c.y_min = in_y_min; c.y_max = in_y_max;
	c.bounds_min = {in_x - in_r, in_z - in_r};
	c.bounds_max = {in_x + in_r, in_z + in_r};
	return c;
}

FCollider FCollider::MakeObb(const std::string& in_id, double in_x, double in_z, double in_half_w, double in_half_d,
	double yaw_deg, double in_y_min, double in_y_max) {
	FCollider c;
	c.id = in_id; c.shape = EColliderShape::Obb;
	c.x = in_x; c.z = in_z; c.half_w = in_half_w; c.half_d = in_half_d; c.y_min = in_y_min; c.y_max = in_y_max;
	c.yaw = yaw_deg * (FAethervaleCoords::kPi / 180.0);
	c.cos_yaw = std::cos(c.yaw);
	c.sin_yaw = std::sin(c.yaw);
	const double ex = std::fabs(c.cos_yaw) * in_half_w + std::fabs(c.sin_yaw) * in_half_d;
	const double ez = std::fabs(c.sin_yaw) * in_half_w + std::fabs(c.cos_yaw) * in_half_d;
	c.bounds_min = {in_x - ex, in_z - ez};
	c.bounds_max = {in_x + ex, in_z + ez};
	return c;
}

FCollisionVec2 FCollider::LocalToWorld(FCollisionVec2 v) const noexcept {
	return {v.x * cos_yaw + v.z * sin_yaw, -v.x * sin_yaw + v.z * cos_yaw};
}

FColliderContact FCollider::Gap(FCollisionVec2 p, double radius) const noexcept {
	namespace cd = collision_detail;
	const FCollisionVec2 rel{p.x - x, p.z - z};
	if (shape == EColliderShape::Circle) {
		const double d = cd::Len(rel);
		const FCollisionVec2 n = d > 1e-9 ? FCollisionVec2{rel.x / d, rel.z / d} : FCollisionVec2{0.0, -1.0};
		return {d - r - radius, n};
	}
	const FCollisionVec2 l = cd::ToLocal(rel, cos_yaw, sin_yaw);
	const FCollisionVec2 q{l.x - std::clamp(l.x, -half_w, half_w), l.z - std::clamp(l.z, -half_d, half_d)};
	const double d = cd::Len(q);
	if (d > 1e-12) return {d - radius, LocalToWorld({q.x / d, q.z / d})};
	// Inside the box: nearest face; ties prefer the front (-Z).
	const FColliderContact faces[4] = {
		{half_d + l.z, {0.0, -1.0}},
		{half_d - l.z, {0.0, 1.0}},
		{half_w + l.x, {-1.0, 0.0}},
		{half_w - l.x, {1.0, 0.0}},
	};
	FColliderContact best = faces[0];
	for (int i = 1; i < 4; ++i) if (faces[i].gap < best.gap - 1e-9) best = faces[i];
	return {-best.gap - radius, LocalToWorld(best.normal)};
}

FColliderHit FCollider::Sweep(FCollisionVec2 p, FCollisionVec2 d, double radius) const noexcept {
	namespace cd = collision_detail;
	const FColliderContact start = Gap(p, radius);
	if (start.gap <= FCollisionConstants::CONTACT_EPS) {
		if (cd::Dot(d, start.normal) < -1e-9) return {true, 0.0, start.normal};
		return {};
	}
	double t = 1.0;
	if (shape == EColliderShape::Circle) {
		if (!cd::RayCircle(p, d, {x, z}, r + radius, t)) return {};
	} else {
		const FCollisionVec2 lp = cd::ToLocal({p.x - x, p.z - z}, cos_yaw, sin_yaw);
		const FCollisionVec2 ld = cd::ToLocal(d, cos_yaw, sin_yaw);
		const double signs[2] = {-1.0, 1.0};
		for (double s : signs) {
			if (ld.x * s < 0.0) {
				const double f = (s * (half_w + radius) - lp.x) / ld.x;
				if (f >= 0.0 && f < t && std::fabs(lp.z + ld.z * f) <= half_d) t = f;
			}
			if (ld.z * s < 0.0) {
				const double f = (s * (half_d + radius) - lp.z) / ld.z;
				if (f >= 0.0 && f < t && std::fabs(lp.x + ld.x * f) <= half_w) t = f;
			}
		}
		for (double sx : signs) {
			for (double sz : signs) {
				double f;
				if (cd::RayCircle(lp, ld, {sx * half_w, sz * half_d}, radius, f)) t = std::min(t, f);
			}
		}
		if (t >= 1.0) return {};
	}
	return {true, t, Gap(cd::Add(p, d, t), radius).normal};
}

bool FCollisionWorld::LoadFromZoneJson(const std::string& json, std::string* out_error) {
	namespace cd = collision_detail;
	colliders_.clear();
	cd::JValue root;
	if (!cd::JParser(json).Parse(root) || root.type != cd::JType::Object) return cd::Fail(out_error, "invalid zone JSON");
	const cd::JValue* ver = root.Opt("colliders_version");
	const cd::JValue* arr = root.Opt("colliders");
	const cd::JValue* cleared_val = root.Opt("corridor_cleared_props");
	std::vector<std::string> cleared_ids;
	if (cleared_val) {
		if (cleared_val->type != cd::JType::Array) return cd::Fail(out_error, "corridor_cleared_props must be an array");
		cleared_ids.reserve(cleared_val->arr.size());
		for (const cd::JValue& item : cleared_val->arr) {
			if (item.type != cd::JType::String) return cd::Fail(out_error, "corridor_cleared_props entries must be strings");
			cleared_ids.push_back(item.s);
		}
	}
	if (!ver && !arr) {
		if (!cleared_ids.empty()) return cd::Fail(out_error, "corridor_cleared_props requires colliders");
		return true;
	}
	if (ver) {
		if (!cd::IsU64(*ver)) return cd::Fail(out_error, "invalid colliders_version");
		if (ver->n != FCollisionConstants::COLLIDERS_VERSION) return cd::Fail(out_error, "unsupported colliders_version");
	}
	if (!ver || !arr) return cd::Fail(out_error, "colliders_version and colliders must appear together");
	std::vector<FCollider> parsed;
	if (!cd::ParseColliders(*arr, parsed, out_error)) return false;
	if (!cleared_ids.empty()) {
		std::set<std::string> cleared_set;
		for (const std::string& id : cleared_ids) {
			const bool found = std::any_of(parsed.begin(), parsed.end(), [&](const FCollider& c) { return c.id == id; });
			if (!found) return cd::Fail(out_error, "corridor_cleared_props names unknown collider '" + id + "'");
			cleared_set.insert(id);
		}
		parsed.erase(
			std::remove_if(parsed.begin(), parsed.end(), [&](const FCollider& c) { return cleared_set.count(c.id) > 0; }),
			parsed.end());
	}
	colliders_ = std::move(parsed);
	return true;
}

bool FCollisionWorld::LoadFromZoneFile(const std::string& path, std::string* out_error) {
	colliders_.clear();
	std::string text;
	if (!collision_detail::ReadFile(path, text)) return collision_detail::Fail(out_error, "cannot read " + path);
	return LoadFromZoneJson(text, out_error);
}

void FCollisionWorld::SetColliders(std::vector<FCollider> colliders) { colliders_ = std::move(colliders); }

void FCollisionWorld::SetObjectActive(uint64_t object_id, bool active) noexcept {
	for (FCollider& c : colliders_) if (c.has_world_object && c.world_object_id == object_id) c.active = active;
}

void FCollisionWorld::SetAllActive() noexcept {
	for (FCollider& c : colliders_) c.active = true;
}

bool FCollisionWorld::IsObjectOccupied(uint64_t object_id, FCollisionVec2 p, double y, FCollisionBody body) const noexcept {
	for (const FCollider& c : colliders_)
		if (c.has_world_object && c.world_object_id == object_id && c.OverlapsBand(y, body.height)
			&& c.Gap(p, body.radius).gap < -FCollisionConstants::PUSH_OUT_EPS) return true;
	return false;
}

// Same candidate set, in the same (index) order, as the server's grid query.
std::vector<size_t> FCollisionWorld::Query(FCollisionVec2 lo, FCollisionVec2 hi, double y, FCollisionBody body,
	const double* destination_y) const {
	std::vector<size_t> out;
	const auto blocks = [y, destination_y, body](const FCollider& c) {
		const double y0 = y;
		if (!destination_y) return c.OverlapsBand(y0, body.height);
		const double y1 = *destination_y;
		return (y0 < c.y_max && y0 + body.height > c.y_min) || (y1 < c.y_max && y1 + body.height > c.y_min);
	};
	for (size_t i = 0; i < colliders_.size(); ++i) {
		const FCollider& c = colliders_[i];
		if (!c.active || !blocks(c)
			|| c.bounds_max.x < lo.x || c.bounds_min.x > hi.x
			|| c.bounds_max.z < lo.z || c.bounds_min.z > hi.z) continue;
		out.push_back(i);
	}
	if (out.size() > FCollisionConstants::MAX_CANDIDATES) {
		out.clear();
		for (size_t i = 0; i < colliders_.size(); ++i)
			if (colliders_[i].active && blocks(colliders_[i])) out.push_back(i);
	}
	return out;
}

std::vector<size_t> FCollisionWorld::Around(FCollisionVec2 p, double reach, double y, FCollisionBody body,
	const double* destination_y) const {
	const double m = reach + body.radius + 0.01;
	return Query({p.x - m, p.z - m}, {p.x + m, p.z + m}, y, body, destination_y);
}

bool FCollisionWorld::IsOverlapping(FCollisionVec2 p, double y, FCollisionBody body) const {
	for (size_t i : Around(p, 0.0, y, body))
		if (colliders_[i].Gap(p, body.radius).gap < -FCollisionConstants::PUSH_OUT_EPS) return true;
	return false;
}

FCollisionVec2 FCollisionWorld::PushOut(FCollisionVec2 p, double y, FCollisionBody body) const {
	for (int pass = 0; pass < FCollisionConstants::MAX_PUSH_OUT_PASSES; ++pass) {
		bool moved = false;
		for (size_t i : Around(p, 0.0, y, body)) {
			const FColliderContact c = colliders_[i].Gap(p, body.radius);
			if (c.gap < -FCollisionConstants::PUSH_OUT_EPS) {
				p = collision_detail::Add(p, c.normal, -c.gap);
				moved = true;
			}
		}
		if (!moved) break;
	}
	return p;
}

FCollisionVec2 FCollisionWorld::Resolve(FCollisionVec2 p, double y, FCollisionVec2 d, FCollisionBody body) const {
	return ResolveOnTerrain(p, y, d, nullptr, body);
}

FCollisionVec2 FCollisionWorld::ResolveOnTerrain(FCollisionVec2 p, double y, FCollisionVec2 d,
	const FHeightmapSampler* terrain, FCollisionBody body) const {
	namespace cd = collision_detail;
	using K = FCollisionConstants;
	const double dist = cd::Len(d);
	if (colliders_.empty() || dist <= 0.0) return cd::Add(p, d, 1.0);
	const bool has_terrain = terrain && terrain->IsLoaded();
	const double m = body.radius + 0.01;
	const FCollisionVec2 lo{std::min(p.x, p.x + d.x) - m, std::min(p.z, p.z + d.z) - m};
	const FCollisionVec2 hi{std::max(p.x, p.x + d.x) + m, std::max(p.z, p.z + d.z) + m};
	// With terrain, a collider clear at the initial height may still block a later sub-step.
	if (!has_terrain && Query(lo, hi, y, body).empty()) return cd::Add(p, d, 1.0);

	const double steps = std::clamp(std::ceil(dist / K::MAX_SUBSTEP - 1e-6), 1.0, K::MAX_SUBSTEPS);
	const FCollisionVec2 sub{d.x / steps, d.z / steps};
	const double sub_len = dist / steps;
	FCollisionVec2 pos = p;
	bool touched = false;
	double y0 = y;
	for (int step = 0; step < static_cast<int>(steps); ++step) {
		// Fix both heights before any push-out. Push-out, cancellation and sliding
		// all use these same heights for this sub-step.
		const FCollisionVec2 destination = cd::Add(pos, sub, 1.0);
		const double y1 = has_terrain ? terrain->HeightAtWireMeters(destination.x, destination.z) : y0;
		const auto blocks = [&](const FCollider& c) {
			return c.active && (c.OverlapsBand(y0, body.height) || c.OverlapsBand(y1, body.height));
		};

		// At most one push per sub-step: the first overlapping collider in file order.
		bool cancelled = false;
		for (size_t i = 0; i < colliders_.size(); ++i) {
			const FCollider& collider = colliders_[i];
			if (!blocks(collider)) continue;
			const FColliderContact contact = collider.Gap(pos, body.radius);
			if (contact.gap >= -K::PUSH_OUT_EPS) continue;

			// Gap() gives the shortest horizontal way out of the grown shape.
			const FCollisionVec2 pushed = cd::Add(pos, contact.normal, -contact.gap);
			touched = true;
			for (size_t j = 0; j < colliders_.size(); ++j) {
				if (j == i || !blocks(colliders_[j])) continue;
				if (colliders_[j].Gap(pushed, body.radius).gap < -K::PUSH_OUT_EPS) {
					cancelled = true;
					break;
				}
			}
			if (!cancelled) pos = pushed;
			break;
		}
		if (cancelled) {
			// Cancel the whole sub-step; the next sub-step starts here again.
			if (has_terrain) y0 = terrain->HeightAtWireMeters(pos.x, pos.z);
			continue;
		}

		const std::vector<size_t> cands = Around(pos, sub_len, y0, body, has_terrain ? &y1 : nullptr);
		FCollisionVec2 rem = sub;
		bool has_prev = false;
		FCollisionVec2 prev;
		for (int iter = 0; iter < K::MAX_SLIDE_ITERATIONS; ++iter) {
			if (cands.empty()) { pos = cd::Add(pos, rem, 1.0); break; }
			FColliderHit hit;
			const FCollider* hit_c = nullptr;
			for (size_t i : cands) {
				const FColliderHit h = colliders_[i].Sweep(pos, rem, body.radius);
				if (h.hit && (!hit_c || h.t < hit.t)) { hit = h; hit_c = &colliders_[i]; }
			}
			if (!hit_c) { pos = cd::Add(pos, rem, 1.0); break; }
			touched = true;
			pos = cd::Add(pos, rem, hit.t);
			const double gap = hit_c->Gap(pos, body.radius).gap;
			if (gap < 0.0) pos = cd::Add(pos, hit.normal, -gap);
			rem = {rem.x * (1.0 - hit.t), rem.z * (1.0 - hit.t)};
			const double into = cd::Dot(rem, hit.normal);
			if (into < 0.0) rem = cd::Add(rem, hit.normal, -into);
			if ((has_prev && cd::Dot(rem, prev) < -1e-9) || cd::Len(rem) < 1e-9) break;
			has_prev = true;
			prev = hit.normal;
		}
		// The next sub-step starts where this one actually ended.
		if (has_terrain) y0 = terrain->HeightAtWireMeters(pos.x, pos.z);
	}
	return touched ? pos : cd::Add(p, d, 1.0);
}

FCollisionGoldenReport RunCollisionGoldenFile(const std::string& terrain_dir) {
	namespace cd = collision_detail;
	using K = FCollisionConstants;
	FCollisionGoldenReport rep;
	const std::string path = terrain_dir + "/collision_golden.json";
	std::string text;
	cd::JValue root;
	if (!cd::ReadFile(path, text)) { rep.failures.push_back("cannot read " + path); return rep; }
	if (!cd::JParser(text).Parse(root) || root.type != cd::JType::Object) { rep.failures.push_back("invalid JSON in " + path); return rep; }
	const cd::JValue* consts = root.Find("constants");
	const cd::JValue* cases = root.Find("cases");
	double version = 0.0;
	if (!cd::Num(root, "version", version) || version != 1.0 || !consts || !cases || cases->type != cd::JType::Array
		|| !cd::Num(root, "tolerance", rep.tolerance) || rep.tolerance <= 0.0 || rep.tolerance > 0.001) {
		rep.failures.push_back("unexpected golden file header in " + path);
		return rep;
	}
	rep.loaded = true;

	const std::pair<const char*, double> expected_consts[] = {
		{"PLAYER_COLLISION_RADIUS", K::PLAYER_COLLISION_RADIUS},
		{"PLAYER_COLLISION_HEIGHT", K::PLAYER_COLLISION_HEIGHT},
		{"NPC_COLLISION_RADIUS", K::NPC_COLLISION_RADIUS},
		{"MAX_SUBSTEP", K::MAX_SUBSTEP},
		{"MAX_SLIDE_ITERATIONS", static_cast<double>(K::MAX_SLIDE_ITERATIONS)},
		{"CONTACT_EPS", K::CONTACT_EPS},
		{"PUSH_OUT_EPS", K::PUSH_OUT_EPS},
		{"WALK_SPEED", FMovementSim::WALK_SPEED},
		{"RUN_SPEED", FMovementSim::RUN_SPEED},
		{"player_radius", K::PLAYER_COLLISION_RADIUS},
		{"player_height", K::PLAYER_COLLISION_HEIGHT},
	};
	for (const auto& [name, mine] : expected_consts) {
		double theirs = 0.0;
		if (!cd::Num(*consts, name, theirs) || theirs != mine)
			rep.failures.push_back(std::string("constant ") + name + " differs from the golden header");
	}
	for (const std::string& key : consts->keys) {
		bool known = false;
		for (const auto& e : expected_consts) if (key == e.first) known = true;
		if (!known) rep.failures.push_back("golden constant " + key + " is not mirrored by the client");
	}

	std::map<int, FHeightmapSampler> terrains;
	for (const cd::JValue& cs : cases->arr) {
		++rep.cases_run;
		const cd::JValue* name_v = cs.Find("name");
		const std::string name = name_v ? name_v->s : std::string("<unnamed>");
		FCollisionWorld world;
		std::string err;
		double zone = 0.0;
		const FHeightmapSampler* terrain = nullptr;
		bool ok = true;
		if (const cd::JValue* arr = cs.Opt("colliders")) {
			std::vector<FCollider> list;
			ok = cd::ParseColliders(*arr, list, &err);
			world.SetColliders(std::move(list));
		} else if (cd::Num(cs, "zone", zone)) {
			ok = world.LoadFromZoneFile(terrain_dir + "/zone_" + std::to_string(static_cast<int>(zone)) + ".json", &err);
			if (ok && zone >= 1.0 && zone <= 1000.0) {
				const int zone_id = static_cast<int>(zone);
				auto found = terrains.find(zone_id);
				if (found == terrains.end()) {
					found = terrains.emplace(zone_id, FHeightmapSampler{}).first;
					const std::string zone_name = std::to_string(zone_id);
					const std::string base = terrain_dir + "/zone_" + zone_name + "_heightmap";
					// Zones 1 and 2 keep their metadata in a separate file; Zone 3 stores it
					// at the top level of zone_3.json.
					const std::string meta_path = zone_id == 3 ? terrain_dir + "/zone_3.json" : base + ".json";
					HeightmapConfig cfg;
					cd::JValue meta;
					std::string meta_text;
					bool meta_ok = cd::ReadFile(meta_path, meta_text) && cd::JParser(meta_text).Parse(meta)
						&& meta.type == cd::JType::Object;
					double width = 0.0, height = 0.0;
					if (meta_ok) {
						meta_ok = cd::Num(meta, "width", width) && cd::Num(meta, "height", height)
							&& width >= 2.0 && width <= 65536.0 && width == std::floor(width)
							&& height >= 2.0 && height <= 65536.0 && height == std::floor(height)
							&& cd::Num(meta, "origin_x", cfg.origin_x)
							&& cd::Num(meta, "origin_z", cfg.origin_z)
							&& cd::Num(meta, "vertex_spacing", cfg.vertex_spacing) && cfg.vertex_spacing > 0.0
							&& cd::Num(meta, "min_height", cfg.min_height)
							&& cd::Num(meta, "height_scale", cfg.height_scale);
					}
					std::string r16_path = base + ".r16";
					if (meta_ok && zone_id == 3) {
						const cd::JValue* file = meta.Find("heightmap_file");
						const cd::JValue* format = meta.Find("format");
						meta_ok = file && file->type == cd::JType::String && !file->s.empty()
							&& file->s.find('/') == std::string::npos
							&& format && format->type == cd::JType::String && format->s == "u16_le"
							&& cd::Num(meta, "water_level", cfg.water_level);
						if (meta_ok) r16_path = terrain_dir + "/" + file->s;
					}
					if (meta_ok) {
						cfg.width = static_cast<uint32_t>(width);
						cfg.height = static_cast<uint32_t>(height);
						found->second.LoadFromR16File(r16_path, cfg);
					}
				}
				if (found->second.IsLoaded()) terrain = &found->second;
			}
			if (!terrain) ok = cd::Fail(&err, "cannot load zone heightmap");
		} else {
			ok = cd::Fail(&err, "no colliders or zone");
		}
		const cd::JValue* req = cs.Opt("close_request");
		if (ok && req) {
			const cd::JValue* door = req->Find("door");
			const cd::JValue* occ = req->Find("occupants");
			const cd::JValue* want_closed = req->Find("expected_closed");
			if (!door || !cd::IsU64(*door) || !occ || occ->type != cd::JType::Array || !want_closed || want_closed->type != cd::JType::Bool) {
				ok = cd::Fail(&err, "bad close_request");
			} else {
				const uint64_t id = static_cast<uint64_t>(door->n);
				world.SetObjectActive(id, false);
				bool occupied = false;
				for (const cd::JValue& o : occ->arr) {
					if (o.arr.size() != 3) { ok = cd::Fail(&err, "bad close_request occupant"); break; }
					if (world.IsObjectOccupied(id, {o.arr[0].n, o.arr[2].n}, o.arr[1].n)) occupied = true;
				}
				if (ok && occupied == want_closed->b) ok = cd::Fail(&err, "close_request outcome differs");
				world.SetObjectActive(id, !occupied);
			}
		}
		if (ok) {
			if (const cd::JValue* doors = cs.Opt("open_doors")) {
				for (const cd::JValue& door : doors->arr) world.SetObjectActive(static_cast<uint64_t>(door.n), false);
			}
		}
		double start[3], move[2], want[3];
		if (ok && (!cd::Vec(cs, "start", 3, start) || !cd::Vec(cs, "move", 2, move) || !cd::Vec(cs, "expected", 3, want)))
			ok = cd::Fail(&err, "bad start, move or expected");
		double dt = 0.0;
		const cd::JValue* run = cs.Find("run");
		if (ok && (!run || run->type != cd::JType::Bool || !cd::Num(cs, "dt", dt))) ok = cd::Fail(&err, "bad run or dt");
		if (ok) {
			const double speed = run->b ? FMovementSim::RUN_SPEED : FMovementSim::WALK_SPEED;
			if (std::fabs(std::hypot(move[0], move[1]) - speed * dt) >= 1e-4) ok = cd::Fail(&err, "move length is not speed * dt");
		}
		if (!ok) { rep.failures.push_back(name + ": " + err); continue; }
		const FCollisionVec2 got = world.ResolveOnTerrain({start[0], start[2]}, start[1], {move[0], move[1]}, terrain);
		const double dx = got.x - want[0];
		const double dz = got.z - want[2];
		if (const cd::JValue* pred = cs.Opt("client_predicted")) {
			// A client one tick late on a gate close; `expected` wins on reconciliation.
			double stale[3];
			const cd::JValue* doors = pred->Find("open_doors");
			if (!doors || !cd::Vec(*pred, "position", 3, stale)) { rep.failures.push_back(name + ": bad client_predicted"); continue; }
			for (const cd::JValue& door : doors->arr) world.SetObjectActive(static_cast<uint64_t>(door.n), false);
			const FCollisionVec2 q = world.ResolveOnTerrain({start[0], start[2]}, start[1], {move[0], move[1]}, terrain);
			FMovementPredictor predictor;
			predictor.SetCollisionWorld(&world);
			predictor.Reset({q.x, start[1], q.z}, 0.0);
			const WireVec3 fixed = predictor.Reconcile(1, {got.x, start[1], got.z}, 0.0).position;
			if (std::hypot(q.x - stale[0], q.z - stale[2]) > rep.tolerance || std::hypot(fixed.x - want[0], fixed.z - want[2]) > rep.tolerance) {
				rep.failures.push_back(name + ": client_predicted or its reconciliation differs");
				continue;
			}
		}
		if (std::sqrt(dx * dx + dz * dz) <= rep.tolerance && std::fabs(start[1] - want[1]) <= rep.tolerance) {
			++rep.cases_passed;
		} else {
			char buf[200];
			std::snprintf(buf, sizeof(buf), ": expected (%.5f, %.5f, %.5f), got (%.5f, %.5f, %.5f)",
				want[0], want[1], want[2], got.x, start[1], got.z);
			rep.failures.push_back(name + buf);
		}
	}
	if (rep.cases_run < 20) rep.failures.push_back("golden file has fewer than 20 cases");
	return rep;
}

} // namespace aethervale
