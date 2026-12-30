#pragma once

// Collider checks shared by the standalone core test and the UE automation test.
#include <cmath>
#include <string>
#include <vector>

#include "CollisionWorld.h"
#include "MovementSim.h"

namespace aethervale::collision_checks {

struct FCheck {
	bool ok;
	std::string what;
};

inline std::vector<FCheck> Run() {
	std::vector<FCheck> out;
	auto ok = [&](bool c, const char* what) { out.push_back({c, what}); };
	auto near_ = [&](double a, double b, const char* what) { out.push_back({std::fabs(a - b) < 1e-6, what}); };
	const double R = FCollisionConstants::PLAYER_COLLISION_RADIUS;

	FCollisionWorld w;
	std::string err;
	ok(w.LoadFromZoneJson("{\"zone_id\": 1, \"paths\": [[1, 2]], \"name\": \"a\\\"b\"}", &err) && w.IsEmpty(),
		"zone without colliders loads empty");
	ok(w.LoadFromZoneJson(R"({"colliders_version":1,"colliders":[
		{"id":"c","type":"circle","x":1,"z":2,"r":0.5,"y_min":-0.5,"y_max":1,"world_object_id":3000002,"source":"s"},
		{"id":"b","type":"obb","x":-4,"z":0,"half_w":2,"half_d":0.25,"yaw_deg":90,"y_min":-0.5,"y_max":2}]})", &err),
		"valid colliders load");
	ok(w.Colliders().size() == 2 && w.Colliders()[0].world_object_id == 3000002 && w.Colliders()[1].shape == EColliderShape::Obb,
		"collider fields parsed");
	if (w.Colliders().size() == 2) {
		near_(w.Colliders()[1].bounds_max.z, 2.0, "90 degree yaw turns local X onto Z");
		w.SetObjectActive(3000002, false);
		ok(!w.Colliders()[0].active && w.Colliders()[1].active, "door toggle affects only linked colliders");
	}
	ok(!w.LoadFromZoneJson("{\"colliders_version\":2,\"colliders\":[]}", &err) && w.IsEmpty(), "unknown version rejected");
	ok(!w.LoadFromZoneJson("{\"colliders\":[]}", &err), "colliders without version rejected");
	ok(!w.LoadFromZoneJson(R"({"colliders_version":1,"colliders":[{"id":"c","type":"circle","x":0,"z":0,"r":-1,"y_min":0,"y_max":1}]})", &err),
		"negative radius rejected");
	ok(!w.LoadFromZoneJson(R"({"colliders_version":1,"colliders":[{"id":"c","type":"blob","x":0,"z":0,"y_min":0,"y_max":1}]})", &err),
		"unknown type rejected");
	ok(!w.LoadFromZoneJson("{", &err), "broken JSON rejected");

	const FCollider wall = FCollider::MakeObb("wall", 0, 0, 3, 0.25, 0, -0.5, 2);
	ok(wall.OverlapsBand(0, 1.8), "band overlaps");
	ok(!wall.OverlapsBand(2, 1.8), "standing on top does not block");
	ok(!wall.OverlapsBand(-2.5, 2.0), "passing just under does not block");
	near_(wall.Gap({3.3, 0.65}, R).gap, 0.1, "rounded corner gap");

	w.SetColliders({wall});
	FCollisionVec2 p = w.Resolve({0, 1}, 0, {0, -0.7});
	near_(p.z, 0.25 + R, "head-on stop at inflated face");
	p = w.Resolve({0, 0.65}, 0, {0.3, -0.4});
	near_(p.x, 0.3, "slide keeps tangential motion");
	near_(p.z, 0.65, "slide stays on the face");
	p = w.Resolve({0, 5}, 0, {0, -10});
	near_(p.z, 0.65, "long fast move does not tunnel");
	p = w.Resolve({0, 1}, 3, {0, -2});
	near_(p.z, -1, "shape below the feet is ignored");
	p = w.Resolve({0, 0.1}, 0, {0.1, 0});
	near_(p.z, 0.65, "starting inside pushes out");

	w.SetColliders({FCollider::MakeCircle("c", 0, 0, 0.5, -0.5, 2)});
	p = w.Resolve({0, 2}, 0, {0, -3});
	near_(p.z, 0.5 + R, "head-on circle stop");

	w.SetColliders({wall, FCollider::MakeObb("side", 1, 2, 0.25, 3, 0, -0.5, 2)});
	p = w.Resolve({0, 1}, 0, {2, -2});
	near_(p.x, 0.75 - R, "corner stops on X");
	near_(p.z, 0.65, "corner stops on Z");

	// Yaw 0 faces -Z, so forward input runs into the wall.
	w.SetColliders({wall});
	FMovementPredictor pred;
	pred.SetCollisionWorld(&w);
	pred.Reset({0, 0, 1}, 0);
	FMoveInputCmd cmd;
	cmd.forward = 1;
	for (uint32_t i = 1; i <= 5; ++i) { cmd.seq = i; pred.ApplyLocalInput(cmd); }
	near_(pred.Position().z, 0.65, "prediction stops at the wall");
	const FReconcileResult rec = pred.Reconcile(1, {0, 0, 0.65}, 0);
	near_(rec.position.z, 0.65, "replay stops at the wall");
	near_(rec.error_meters, 0.0, "matching server position needs no correction");
	pred.SetCollisionWorld(nullptr);
	cmd.seq = 6;
	pred.ApplyLocalInput(cmd);
	near_(pred.Position().z, 0.65 - 0.35, "no collision world leaves movement unchanged");
	return out;
}

} // namespace aethervale::collision_checks
