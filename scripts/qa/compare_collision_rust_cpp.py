#!/usr/bin/env python3
"""Compare the server (Rust) and client (C++ FCollisionWorld) collision code.

Generates random cases from a fixed seed, runs both drivers on the same file
and fails if any resolved position differs by more than 1 mm.

Usage (from the repo root):
  cargo build --manifest-path server/Cargo.toml --example collision_fuzz
  c++ -std=c++20 -O2 -Iclient-ue/Source/AethervaleCore/Public \\
    client-ue/Source/AethervaleCore/tools/collision_fuzz.cpp \\
    client-ue/Source/AethervaleCore/Private/CollisionWorld.cpp \\
    client-ue/Source/AethervaleCore/Private/MovementSim.cpp \\
    client-ue/Source/AethervaleCore/Private/HeightmapSampler.cpp -o /tmp/collision_fuzz_cpp
  python3 scripts/qa/compare_collision_rust_cpp.py --cpp /tmp/collision_fuzz_cpp

Options: --seed (default 1911), --cases (default 2000), --tolerance (0.001),
--rust PATH, --cpp PATH, --keep DIR (keep the generated cases and outputs).
"""
import argparse
import json
import math
import os
import random
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def r6(v):
    return round(v, 6)


def random_collider(rng, i, cx, cz):
    x = r6(cx + rng.uniform(-4.0, 4.0))
    z = r6(cz + rng.uniform(-4.0, 4.0))
    # Height bands: most overlap the body, some sit above or below it.
    band = rng.random()
    if band < 0.7:
        y_min, y_max = r6(rng.uniform(-1.0, 0.2)), r6(rng.uniform(0.5, 4.0))
    elif band < 0.85:
        y_min, y_max = r6(rng.uniform(1.8, 3.0)), r6(rng.uniform(3.5, 6.0))  # overhead
    else:
        y_min, y_max = r6(rng.uniform(-4.0, -2.0)), r6(rng.uniform(-1.9, 0.3))  # low
    c = {"id": f"c{i}", "x": x, "z": z, "y_min": y_min, "y_max": y_max}
    if rng.random() < 0.55:
        c["type"] = "circle"
        c["r"] = r6(rng.uniform(0.12, 1.6))
    else:
        c["type"] = "obb"
        c["half_w"] = r6(rng.uniform(0.08, 3.0))
        c["half_d"] = r6(rng.uniform(0.06, 1.5))
        c["yaw_deg"] = r6(rng.uniform(-180.0, 180.0))
    if rng.random() < 0.15:
        c["world_object_id"] = 3000000 + i
    return c


def generate(seed, n):
    rng = random.Random(seed)
    cases = []
    zones = []
    for z in (1, 2):
        p = os.path.join(ROOT, "protocol", "terrain", f"zone_{z}.json")
        if os.path.exists(p):
            with open(p) as f:
                zones.append(json.load(f).get("colliders", []))
    for k in range(n):
        if zones and rng.random() < 0.2:
            # Real zone data around a random collider.
            cols = rng.choice(zones)
            anchor = rng.choice(cols)
            cx, cz = anchor["x"], anchor["z"]
            colliders = cols
        else:
            cx, cz = 0.0, 0.0
            count = rng.randint(1, 7)
            colliders = [random_collider(rng, i, cx, cz) for i in range(count)]
        # Start: near the cluster, sometimes inside a shape.
        spread = 1.0 if rng.random() < 0.35 else 5.0
        sx = cx + rng.uniform(-spread, spread)
        sz = cz + rng.uniform(-spread, spread)
        ysel = rng.random()
        if ysel < 0.75:
            sy = rng.uniform(-0.5, 1.5)
        elif ysel < 0.9:
            sy = rng.uniform(1.5, 4.0)
        else:
            sy = rng.uniform(-3.0, -0.5)
        # Move: walk/run tick, bursts of 3 inputs, large dt.
        speed = rng.choice([2.5, 7.0, 7.0, 4.5])
        dt = rng.choice([0.05, 0.05, 0.15, 0.25, 0.5, 1.0, 2.0])
        length = speed * dt
        if rng.random() < 0.6:
            # Aim at a nearby collider centre (head-on / through).
            tgt = rng.choice(colliders)
            ang = math.atan2(tgt["z"] - sz, tgt["x"] - sx) + rng.uniform(-0.6, 0.6)
        else:
            ang = rng.uniform(-math.pi, math.pi)
        case = {
            "name": f"case_{k}",
            "colliders": colliders,
            "start": [r6(sx), r6(sy), r6(sz)],
            "move": [r6(math.cos(ang) * length), r6(math.sin(ang) * length)],
            "body": "npc" if rng.random() < 0.2 else "player",
        }
        doors = [c["world_object_id"] for c in colliders if "world_object_id" in c]
        if doors and rng.random() < 0.5:
            case["open_doors"] = rng.sample(doors, rng.randint(1, len(doors)))
        cases.append(case)
    return {"seed": seed, "cases": cases}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seed", type=int, default=1911)
    ap.add_argument("--cases", type=int, default=2000)
    ap.add_argument("--tolerance", type=float, default=0.001)
    ap.add_argument("--rust", default=os.path.join(ROOT, "server", "target", "debug", "examples", "collision_fuzz"))
    ap.add_argument("--cpp", default="/tmp/collision_fuzz_cpp")
    ap.add_argument("--keep")
    a = ap.parse_args()
    t0 = time.time()
    data = generate(a.seed, a.cases)
    work = a.keep or tempfile.mkdtemp(prefix="collision-fuzz-")
    os.makedirs(work, exist_ok=True)
    cases_path = os.path.join(work, "cases.json")
    with open(cases_path, "w") as f:
        json.dump(data, f)
    outs = {}
    for name, exe in (("rust", a.rust), ("cpp", a.cpp)):
        if not os.path.exists(exe):
            print(f"missing {name} driver: {exe}")
            return 2
        out = os.path.join(work, f"{name}.json")
        subprocess.run([exe, cases_path, out], check=True)
        with open(out) as f:
            outs[name] = json.load(f)["results"]
    bad = []
    worst = 0.0
    for i, case in enumerate(data["cases"]):
        r, c = outs["rust"][i], outs["cpp"][i]
        d = math.hypot(r[0] - c[0], r[1] - c[1])
        worst = max(worst, d)
        if not (d <= a.tolerance):
            bad.append((i, d))
    dt = time.time() - t0
    print(f"{a.cases} cases, seed {a.seed}: max Rust/C++ difference {worst * 1000:.4f} mm, {len(bad)} over {a.tolerance * 1000:.1f} mm ({dt:.1f} s)")
    if bad:
        i, d = bad[0]
        print(f"first failing case #{i} differs by {d * 1000:.4f} mm")
        print(json.dumps(data["cases"][i], indent=1))
        print("rust:", outs["rust"][i], "cpp:", outs["cpp"][i])
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
