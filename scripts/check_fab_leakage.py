#!/usr/bin/env python3
"""CI guard for ADR-0017: prevent Fab asset leakage and enforce < 50 MB Content budget.

Checks:
1. Zero git-tracked files live under forbidden Fab directories:
   - client-ue/Content/Fab/
   - client-ue/Content/Megascans/
   - client-ue/Content/MetaHumans/
   - client-ue/Content/Paragon*
   - client-ue/Content/Frostscape/
   - client-ue/Content/FabOverrides/
   - client-ue/Content/MedievalEnglishTimberTown/
   - client-ue/Config/LocalFabBindings.json
2. Total byte size of all git-tracked files under client-ue/Content/ is strictly < 50 MB.
3. client-ue/Config/fab_asset_slots.json has a valid schema and unique slot_ids across all 4 pillars.
4. client-ue/Content/asset_manifest.json contains zero Fab URLs or non-open-source licenses.
5. No committed client-ue/Config/*.ini contains an
   [/Script/AndroidFileServerEditor.AndroidFileServerRuntimeSettings] section or a SecurityToken= line
   (Unreal writes these into local DefaultEngine.ini on import; they must never be committed).
"""

from __future__ import annotations

import argparse
import json
import math
import pathlib
import subprocess
import sys
from typing import Iterable


DEFAULT_REPO_ROOT = pathlib.Path(__file__).resolve().parents[1]
MAX_COMMITTED_CONTENT_BYTES = 50 * 1024 * 1024  # 50 MiB hard ceiling (ADR-0012 / ADR-0017)

FORBIDDEN_PREFIXES = (
    "client-ue/Content/Fab/",
    "client-ue/Content/Megascans/",
    "client-ue/Content/NorwayMaple/",
    "client-ue/Content/EuropeanHornbeam/",
    "client-ue/Content/Megaplant_Library/",
    "client-ue/Content/MSPresets/",
    "client-ue/Content/MetaHumans/",
    "client-ue/Content/Paragon",
    "client-ue/Content/Frostscape/",
    "client-ue/Content/FabOverrides/",
    "client-ue/Content/ElectricDreams",
    "client-ue/Content/ForestAnimals",
    "client-ue/Content/RipVertices",
    "client-ue/Config/LocalFabBindings.json",
    "client-ue/Content/MedievalEnglishTimberTown/",
)

REQUIRED_PILLARS = frozenset({"foliage", "terrain", "characters", "wildlife"})
# Optional pillars (#240 Kingsmarket HD architecture kit). Allowed, but not required to be present.
OPTIONAL_PILLARS = frozenset({"architecture"})
ALLOWED_PILLARS = REQUIRED_PILLARS | OPTIONAL_PILLARS
VALID_ASSET_KINDS = frozenset({"static_mesh", "skeletal_mesh", "material"})
OPEN_SOURCE_LICENSES = frozenset({"CC0-1.0", "MIT", "CC-BY-4.0"})


def list_tracked_files(repo_root: pathlib.Path) -> list[str]:
    proc = subprocess.run(
        ["git", "-C", str(repo_root), "ls-files", "-z"],
        check=True,
        capture_output=True,
    )
    raw = proc.stdout.decode("utf-8", errors="replace")
    return [entry for entry in raw.split("\0") if entry]


def find_forbidden_tracked_paths(tracked_files: Iterable[str]) -> list[str]:
    violations: list[str] = []
    for rel in tracked_files:
        norm = rel.replace("\\", "/")
        for prefix in FORBIDDEN_PREFIXES:
            if norm == prefix or norm.startswith(prefix):
                violations.append(norm)
                break
    return sorted(violations)


def compute_tracked_content_bytes(repo_root: pathlib.Path, tracked_files: Iterable[str]) -> int:
    total = 0
    for rel in tracked_files:
        norm = rel.replace("\\", "/")
        if not norm.startswith("client-ue/Content/"):
            continue
        full = repo_root / norm
        if full.is_file():
            total += full.stat().st_size
    return total


def validate_fab_slots_schema(slots_path: pathlib.Path) -> list[str]:
    errors: list[str] = []
    if not slots_path.is_file():
        return [f"Missing slot manifest: {slots_path}"]
    try:
        data = json.loads(slots_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        return [f"Failed to parse {slots_path}: {exc}"]

    if data.get("schema_version") != 1:
        errors.append(f"Expected schema_version == 1 in {slots_path}")

    slots = data.get("slots")
    if not isinstance(slots, list) or not slots:
        errors.append("fab_asset_slots.json 'slots' must be a non-empty list")
        return errors

    seen_ids: set[str] = set()
    seen_pillars: set[str] = set()
    for idx, slot in enumerate(slots):
        if not isinstance(slot, dict):
            errors.append(f"slots[{idx}] must be an object")
            continue
        sid = slot.get("slot_id")
        pillar = slot.get("pillar")
        kind = slot.get("asset_kind")
        if not isinstance(sid, str) or not sid:
            errors.append(f"slots[{idx}] missing non-empty slot_id")
        elif sid in seen_ids:
            errors.append(f"Duplicate slot_id: {sid}")
        else:
            seen_ids.add(sid)

        if pillar not in ALLOWED_PILLARS:
            errors.append(f"slots[{idx}] ({sid}) has invalid pillar: {pillar!r}")
        else:
            seen_pillars.add(pillar)

        if kind not in VALID_ASSET_KINDS:
            errors.append(f"slots[{idx}] ({sid}) has invalid asset_kind: {kind!r}")

        if "kit_hold" in slot:
            hold = slot["kit_hold"]
            if not isinstance(hold, str) or not hold.strip() or "\n" in hold or "\r" in hold:
                errors.append(f"slots[{idx}] ({sid}) kit_hold must be a non-empty single-line string")
            if pillar != "architecture":
                errors.append(f"slots[{idx}] ({sid}) kit_hold is only supported for architecture slots")

        for req_key in ("cc0_baseline_path", "engine_fallback_path"):
            val = slot.get(req_key)
            if not isinstance(val, str) or not val.startswith("/"):
                errors.append(f"slots[{idx}] ({sid}) must provide UE object path for {req_key}")

        roots = slot.get("fab_search_roots")
        if not isinstance(roots, list) or not roots or not all(isinstance(r, str) and r.startswith("/Game/") for r in roots):
            errors.append(f"slots[{idx}] ({sid}) fab_search_roots must be non-empty /Game/... paths")

        if pillar == "architecture":
            fit = slot.get("footprint_fit")
            if fit not in ("fit_to_bounds", "target_size"):
                errors.append(f"slots[{idx}] ({sid}) architecture slot needs footprint_fit 'fit_to_bounds' or 'target_size'")
            for key in ("target_width_cm", "target_depth_cm", "yaw_offset_deg"):
                val = slot.get(key)
                if not isinstance(val, (int, float)) or isinstance(val, bool):
                    errors.append(f"slots[{idx}] ({sid}) architecture slot needs numeric {key}")
                elif key != "yaw_offset_deg" and val < 0:
                    errors.append(f"slots[{idx}] ({sid}) {key} must be >= 0")
            if "kit_door_side" in slot:
                side = slot["kit_door_side"]
                if not isinstance(side, str) or side not in ("+X", "-X", "+Y", "-Y"):
                    errors.append(f"slots[{idx}] ({sid}) kit_door_side must be one of +X, -X, +Y, -Y")
            if "kit_door_offset_cm" in slot:
                offset = slot["kit_door_offset_cm"]
                if not isinstance(offset, (int, float)) or isinstance(offset, bool) or not math.isfinite(offset):
                    errors.append(f"slots[{idx}] ({sid}) kit_door_offset_cm must be a finite number")
                if "kit_door_side" not in slot:
                    errors.append(f"slots[{idx}] ({sid}) kit_door_offset_cm requires kit_door_side")
            preferred = slot.get("preferred_object_path")
            if not isinstance(preferred, str) or not preferred.startswith("/Game/"):
                errors.append(f"slots[{idx}] ({sid}) architecture slot needs a /Game/... preferred_object_path")

    missing_pillars = sorted(REQUIRED_PILLARS - seen_pillars)
    if missing_pillars:
        errors.append(f"fab_asset_slots.json missing required pillars: {missing_pillars}")

    return errors


def validate_public_manifest_no_fab(manifest_path: pathlib.Path) -> list[str]:
    errors: list[str] = []
    if not manifest_path.is_file():
        return [f"Missing public asset manifest: {manifest_path}"]
    try:
        data = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        return [f"Failed to parse {manifest_path}: {exc}"]

    for pack in data.get("packs", []):
        pid = pack.get("id", "<unknown>")
        url = str(pack.get("url", "")).lower()
        lic = str(pack.get("license", ""))
        extract_to = str(pack.get("extract_to", "")).replace("\\", "/")
        if "fab.com" in url or "quixel.com" in url or "megascans" in url:
            errors.append(f"Public manifest pack {pid!r} references forbidden Fab/Quixel URL: {url}")
        if lic not in OPEN_SOURCE_LICENSES:
            errors.append(f"Public manifest pack {pid!r} has non-open-source license: {lic!r}")
        for prefix in FORBIDDEN_PREFIXES:
            if extract_to.startswith(prefix.rstrip("/")):
                errors.append(f"Public manifest pack {pid!r} extracts into forbidden Fab path: {extract_to}")
    return errors


ANDROID_FILE_SERVER_SECTION = "[/script/androidfileservereditor.androidfileserverruntimesettings]"


def find_local_secret_ini_lines(repo_root: pathlib.Path, tracked_files: Iterable[str]) -> list[str]:
    """Committed client-ue/Config/*.ini lines carrying local Android File Server settings or tokens."""
    findings: list[str] = []
    for rel in tracked_files:
        norm = rel.replace("\\", "/")
        if not norm.startswith("client-ue/Config/") or not norm.lower().endswith(".ini"):
            continue
        if norm.count("/") != 2:
            continue
        full = repo_root / norm
        if not full.is_file():
            continue
        try:
            text = full.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        for lineno, line in enumerate(text.splitlines(), start=1):
            stripped = line.strip().lower()
            if stripped == ANDROID_FILE_SERVER_SECTION or stripped.startswith("securitytoken="):
                findings.append(f"{norm}:{lineno}")
    return sorted(findings)


def run_guard(repo_root: pathlib.Path, max_content_bytes: int = MAX_COMMITTED_CONTENT_BYTES) -> list[str]:
    errors: list[str] = []
    tracked = list_tracked_files(repo_root)

    forbidden = find_forbidden_tracked_paths(tracked)
    for path in forbidden:
        errors.append(f"ADR-0017 violation: Fab asset or local binding is git-tracked: {path}")

    content_bytes = compute_tracked_content_bytes(repo_root, tracked)
    if content_bytes >= max_content_bytes:
        errors.append(
            f"Committed client-ue/Content size ({content_bytes:,} bytes) exceeds "
            f"50 MiB limit ({max_content_bytes:,} bytes)"
        )

    for hit in find_local_secret_ini_lines(repo_root, tracked):
        errors.append(f"Local Unreal Android File Server setting or SecurityToken is git-tracked: {hit}")

    errors.extend(validate_fab_slots_schema(repo_root / "client-ue" / "Config" / "fab_asset_slots.json"))
    errors.extend(validate_public_manifest_no_fab(repo_root / "client-ue" / "Content" / "asset_manifest.json"))
    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="ADR-0017 Fab leakage & Content budget CI guard.")
    parser.add_argument("--repo-root", type=pathlib.Path, default=DEFAULT_REPO_ROOT)
    args = parser.parse_args(argv)

    repo_root = args.repo_root.resolve()
    errors = run_guard(repo_root)
    if errors:
        for err in errors:
            print(f"[FAIL] {err}", file=sys.stderr)
        return 1

    tracked = list_tracked_files(repo_root)
    content_bytes = compute_tracked_content_bytes(repo_root, tracked)
    print(
        f"[OK] ADR-0017 Fab-leakage guard passed: 0 forbidden tracked files, "
        f"client-ue/Content = {content_bytes:,} bytes (< {MAX_COMMITTED_CONTENT_BYTES:,} bytes)."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
