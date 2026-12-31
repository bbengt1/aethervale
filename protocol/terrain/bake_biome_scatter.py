#!/usr/bin/env python3
"""Bake the client's trees and boulders into biome_scatter_baked.json.

Run after changing client-ue/Source/AethervaleCore/Private/BiomeScatter.cpp,
a heightmap or zone paths, then rerun generate_zone_colliders.py.
CI runs it with --check.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
TERRAIN_DIR = HERE
CORE = HERE.parent.parent / "client-ue" / "Source" / "AethervaleCore"
OUT = HERE / "biome_scatter_baked.json"


def bake():
    cxx = os.environ.get("CXX") or shutil.which("clang++") or shutil.which("g++")
    lines = ["{"]
    with tempfile.TemporaryDirectory() as tmp:
        exe = os.path.join(tmp, "dump")
        subprocess.run([cxx, "-std=c++20", "-O1", f"-I{CORE / 'Public'}", str(HERE / "dump_biome_scatter.cpp"),
                        str(CORE / "Private" / "BiomeScatter.cpp"), str(CORE / "Private" / "HeightmapSampler.cpp"),
                        "-o", exe], check=True)
        for zone in (1, 2):
            meta = json.loads((TERRAIN_DIR / f"zone_{zone}_heightmap.json").read_text(encoding="utf-8"))
            segs = []
            for p in meta["paths"]:
                for a, b in zip(p["points"], p["points"][1:]):
                    segs.append(f"{a[0]} {a[1]} {b[0]} {b[1]} {p['width']}")
            res = subprocess.run([exe, str(zone), str(TERRAIN_DIR / meta["heightmap_file"]), str(meta["water_level"])],
                                 input="\n".join(segs), capture_output=True, text=True, check=True)
            rows = []
            for row in res.stdout.split("\n"):
                if row:
                    k, *v = row.split()
                    rows.append("    " + json.dumps([k] + [float(n) for n in v[:5]] + [int(v[5])]))
            lines.append(f'  "{zone}": [')
            lines.append(",\n".join(rows))
            lines.append("  ]" + ("," if zone == 1 else ""))
    lines.append("}")
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    text = bake()
    if args.check:
        if OUT.read_text(encoding="utf-8") != text:
            print("biome_scatter_baked.json is stale; run bake_biome_scatter.py", file=sys.stderr)
            return 1
        print("biome scatter bake is current")
    else:
        OUT.write_text(text, encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
