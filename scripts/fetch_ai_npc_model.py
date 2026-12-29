#!/usr/bin/env python3
"""Download a pinned Apache-2.0 GGUF for the AI NPC pilot and verify its SHA-256.

Weights are stored outside the repository and are never committed.

    python3 scripts/fetch_ai_npc_model.py                 # Qwen3-4B-Instruct-2507
    python3 scripts/fetch_ai_npc_model.py --model 1.7b    # smaller fallback
"""

from __future__ import annotations

import argparse
import hashlib
import pathlib
import sys
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[1]
MODELS = {
    "4b": {
        "repo": "unsloth/Qwen3-4B-Instruct-2507-GGUF",
        "rev": "a06e946bb6b655725eafa393f4a9745d460374c9",
        "file": "Qwen3-4B-Instruct-2507-Q4_K_M.gguf",
        "size": 2497281120,
        "sha256": "3605803b982cb64aead44f6c1b2ae36e3acdb41d8e46c8a94c6533bc4c67e597",
        "license": "Apache-2.0",
    },
    "1.7b": {
        "repo": "unsloth/Qwen3-1.7B-GGUF",
        "rev": "d7f544eead698dbd1f15126ef60b45a1e1933222",
        "file": "Qwen3-1.7B-Q4_K_M.gguf",
        "size": 1107409472,
        "sha256": "b139949c5bd74937ad8ed8c8cf3d9ffb1e99c866c823204dc42c0d91fa181897",
        "license": "Apache-2.0",
    },
}


def sha256_of(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def verified(path: pathlib.Path, spec: dict) -> bool:
    return path.is_file() and path.stat().st_size == spec["size"] and sha256_of(path) == spec["sha256"]


def fetch(spec: dict, dest: pathlib.Path, url: str | None = None) -> pathlib.Path:
    dest = dest.expanduser().resolve()
    if dest == ROOT or ROOT in dest.parents:
        raise SystemExit("refusing to store model weights inside the repository")
    dest.mkdir(parents=True, exist_ok=True)
    target = dest / spec["file"]
    if verified(target, spec):
        return target
    url = url or f"https://huggingface.co/{spec['repo']}/resolve/{spec['rev']}/{spec['file']}"
    part = target.with_suffix(".part")
    print(f"Downloading {spec['file']} ({spec['size'] / 1e9:.1f} GB, {spec['license']})...")
    try:
        with urllib.request.urlopen(url, timeout=60) as resp, part.open("wb") as out:
            for chunk in iter(lambda: resp.read(1 << 20), b""):
                out.write(chunk)
        if not verified(part, spec):
            raise SystemExit("SHA-256 or size mismatch; download discarded")
        part.replace(target)
    finally:
        part.unlink(missing_ok=True)
    return target


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--model", choices=sorted(MODELS), default="4b")
    ap.add_argument("--dest", type=pathlib.Path, default=pathlib.Path("~/.cache/aethervale/models"))
    a = ap.parse_args()
    print(f"Verified: {fetch(MODELS[a.model], a.dest)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
