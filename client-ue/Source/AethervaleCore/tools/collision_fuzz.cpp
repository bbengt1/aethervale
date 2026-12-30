// QA driver: resolves randomized collision cases with the client port
// FCollisionWorld (AethervaleCore). Same input/output format as
// server/examples/collision_fuzz.rs.
//
// Usage: collision_fuzz CASES.json OUT.json
//
// Input: {"cases": [{"colliders": [...], "open_doors": [id, ...],
//   "start": [x, y, z], "move": [dx, dz], "body": "player"|"npc"}, ...]}.
// Output: {"results": [[x, z], ...]} in the same order.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "CollisionWorld.h"

namespace {

struct Json {
	enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
	double num = 0.0;
	bool b = false;
	std::string str;
	std::vector<Json> arr;
	std::map<std::string, Json> obj;
	const Json* get(const std::string& k) const {
		auto it = obj.find(k);
		return it == obj.end() ? nullptr : &it->second;
	}
	double numOr(const std::string& k, double d) const {
		const Json* v = get(k);
		return v ? v->num : d;
	}
};

struct Parser {
	const std::string& s;
	size_t i = 0;
	explicit Parser(const std::string& in) : s(in) {}
	void ws() {
		while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i;
	}
	[[noreturn]] void fail(const char* m) {
		std::fprintf(stderr, "json error at %zu: %s\n", i, m);
		std::exit(2);
	}
	Json value() {
		ws();
		if (i >= s.size()) fail("unexpected end");
		char c = s[i];
		Json v;
		if (c == '{') {
			v.type = Json::Obj;
			++i;
			ws();
			if (s[i] == '}') { ++i; return v; }
			for (;;) {
				ws();
				std::string k = string();
				ws();
				if (s[i] != ':') fail("expected :");
				++i;
				v.obj[k] = value();
				ws();
				if (s[i] == ',') { ++i; continue; }
				if (s[i] == '}') { ++i; break; }
				fail("expected , or }");
			}
			return v;
		}
		if (c == '[') {
			v.type = Json::Arr;
			++i;
			ws();
			if (s[i] == ']') { ++i; return v; }
			for (;;) {
				v.arr.push_back(value());
				ws();
				if (s[i] == ',') { ++i; continue; }
				if (s[i] == ']') { ++i; break; }
				fail("expected , or ]");
			}
			return v;
		}
		if (c == '"') { v.type = Json::Str; v.str = string(); return v; }
		if (s.compare(i, 4, "true") == 0) { i += 4; v.type = Json::Bool; v.b = true; return v; }
		if (s.compare(i, 5, "false") == 0) { i += 5; v.type = Json::Bool; return v; }
		if (s.compare(i, 4, "null") == 0) { i += 4; return v; }
		char* end = nullptr;
		v.num = std::strtod(s.c_str() + i, &end);
		if (end == s.c_str() + i) fail("bad value");
		i = static_cast<size_t>(end - s.c_str());
		v.type = Json::Num;
		return v;
	}
	std::string string() {
		if (s[i] != '"') fail("expected string");
		++i;
		std::string out;
		while (i < s.size() && s[i] != '"') {
			if (s[i] == '\\') { ++i; }
			out.push_back(s[i++]);
		}
		++i;
		return out;
	}
};

std::string readFile(const char* path) {
	std::ifstream f(path);
	if (!f) { std::fprintf(stderr, "cannot read %s\n", path); std::exit(2); }
	std::stringstream ss;
	ss << f.rdbuf();
	return ss.str();
}

} // namespace

int main(int argc, char** argv) {
	using namespace aethervale;
	if (argc != 3) {
		std::fprintf(stderr, "usage: collision_fuzz CASES.json OUT.json\n");
		return 2;
	}
	const std::string text = readFile(argv[1]);
	Parser p(text);
	Json root = p.value();
	const Json* cases = root.get("cases");
	if (!cases) { std::fprintf(stderr, "missing cases\n"); return 2; }
	std::ofstream out(argv[2]);
	out << "{\"results\":[";
	bool first = true;
	for (const Json& cs : cases->arr) {
		std::vector<FCollider> cols;
		for (const Json& d : cs.get("colliders")->arr) {
			const std::string id = d.get("id") ? d.get("id")->str : "";
			const std::string type = d.get("type")->str;
			FCollider c;
			if (type == "circle") {
				c = FCollider::MakeCircle(id, d.numOr("x", 0), d.numOr("z", 0), d.numOr("r", 0),
					d.numOr("y_min", 0), d.numOr("y_max", 0));
			} else {
				c = FCollider::MakeObb(id, d.numOr("x", 0), d.numOr("z", 0), d.numOr("half_w", 0),
					d.numOr("half_d", 0), d.numOr("yaw_deg", 0), d.numOr("y_min", 0), d.numOr("y_max", 0));
			}
			if (const Json* w = d.get("world_object_id")) {
				c.has_world_object = true;
				c.world_object_id = static_cast<uint64_t>(w->num);
			}
			cols.push_back(c);
		}
		FCollisionWorld world;
		world.SetColliders(std::move(cols));
		if (const Json* od = cs.get("open_doors")) {
			for (const Json& id : od->arr) world.SetObjectActive(static_cast<uint64_t>(id.num), false);
		}
		FCollisionBody body;
		if (const Json* b = cs.get("body")) {
			if (b->str == "npc") body.radius = FCollisionConstants::NPC_COLLISION_RADIUS;
		}
		const Json& st = *cs.get("start");
		const Json& mv = *cs.get("move");
		FCollisionVec2 r = world.Resolve({st.arr[0].num, st.arr[2].num}, st.arr[1].num,
			{mv.arr[0].num, mv.arr[1].num}, body);
		if (!first) out << ",";
		first = false;
		char buf[128];
		std::snprintf(buf, sizeof buf, "[%.17g,%.17g]", r.x, r.z);
		out << buf;
	}
	out << "]}\n";
	return 0;
}
