#!/usr/bin/env python3
"""
Milestone 14 Phase 14C — audio pack validator & optional UE 5.9 SoundWave importer.

The runtime client (UAethervaleAudioSubsystem) loads the 16-bit PCM WAVs from
client-ue/Content/Audio/ directly, so NO Unreal import step is required to hear
music, ambience, and SFX. This script validates the installed assets-audio-v1 pack
(SHA-256 manifest, WAV format) and can optionally import the WAVs as
/Game/Audio/Aethervale/<name> USoundWave assets (used as a fallback by the subsystem).

Usage:
  # 1. Download + verify + extract the pack (SHA-256 checked before extraction):
  python3 scripts/fetch_assets.py --pack audio-music-sfx

  # 2. Offline validation (no Unreal Editor, no network):
  python3 client-ue/Scripts/build_audio_assets.py --dry-run

  # 3. Optional: import WAVs as USoundWave assets (only if you want /Game/Audio assets):
  "/Users/Shared/Epic Games/UE_5.9/Engine/Binaries/Mac/UnrealEditor-Cmd" \
    "$PWD/client-ue/Aethervale.uproject" \
    -ExecutePythonScript="$PWD/client-ue/Scripts/build_audio_assets.py --import-uassets" \
    -unattended -nopause -nosplash
  # Do NOT pass -NullRHI: keep the editor on its normal RHI path, matching the other builders.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import sys
import wave

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
CLIENT_UE_DIR = REPO_ROOT / "client-ue"
AUDIO_DIR = CLIENT_UE_DIR / "Content" / "Audio"
FOOTSTEP_DIR = CLIENT_UE_DIR / "Content" / "Footsteps"
FOOTSTEP_CLIPS = [f"sfx_footstep_{i:02d}" for i in range(1, 7)]
MANIFEST_PATH = CLIENT_UE_DIR / "Content" / "asset_manifest.json"
LICENSES_MD = CLIENT_UE_DIR / "Content" / "THIRD_PARTY_LICENSES.md"
GITIGNORE_PATH = CLIENT_UE_DIR / ".gitignore"
PACK_ID = "audio-music-sfx"
UE_AUDIO_PATH = "/Game/Audio/Aethervale"

EXPECTED_CLIPS = [
    "music_zone1_day", "music_zone1_night", "music_zone2_day", "music_zone2_night",
    "ambient_zone1_day", "ambient_zone1_night", "ambient_zone2_day", "ambient_zone2_night",
    "sfx_melee_swing", "sfx_melee_hit",
    "sfx_fireball_cast", "sfx_fireball_impact", "sfx_frost_nova", "sfx_arcane_cast",
    "sfx_arcane_impact", "sfx_smite", "sfx_heal", "sfx_level_up", "sfx_loot_pickup",
    "sfx_quest_accept", "sfx_quest_complete", "sfx_vendor_buy", "sfx_vendor_sell",
    "sfx_portal_activate", "sfx_ui_click",
] + FOOTSTEP_CLIPS


def clip_path(clip: str) -> pathlib.Path:
    if clip in FOOTSTEP_CLIPS and (FOOTSTEP_DIR / f"{clip}.wav").exists():
        return FOOTSTEP_DIR / f"{clip}.wav"
    return AUDIO_DIR / f"{clip}.wav"



def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def validate_repo_metadata() -> list[str]:
    errors: list[str] = []
    if not MANIFEST_PATH.exists():
        errors.append(f"Missing {MANIFEST_PATH}")
    else:
        manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
        pack = {p.get("id"): p for p in manifest.get("packs", [])}.get(PACK_ID)
        if not pack:
            errors.append(f"Pack {PACK_ID!r} not found in {MANIFEST_PATH}")
        else:
            if pack.get("license") != "MIT":
                errors.append(f"Pack {PACK_ID!r} license must be MIT, got {pack.get('license')!r}")
            if pack.get("extract_to") != "client-ue/Content/Audio":
                errors.append(f"Pack {PACK_ID!r} extract_to mismatch: {pack.get('extract_to')!r}")
            if "assets-audio-v1" not in str(pack.get("url", "")):
                errors.append(f"Pack {PACK_ID!r} url must point at the assets-audio-v1 release")
            if int(pack.get("bytes", 0)) <= 0:
                errors.append(f"Pack {PACK_ID!r} must be published (bytes > 0)")
    if not LICENSES_MD.exists() or "assets-audio-v1" not in LICENSES_MD.read_text(encoding="utf-8"):
        errors.append(f"{LICENSES_MD} missing assets-audio-v1 entry")
    if not GITIGNORE_PATH.exists() or "Content/Audio/" not in GITIGNORE_PATH.read_text(encoding="utf-8"):
        errors.append(f"{GITIGNORE_PATH} must ignore Content/Audio/")
    return errors


def check_wav(wav_path: pathlib.Path, manifest_file: pathlib.Path, per_file: dict) -> list[str]:
    errors: list[str] = []
    try:
        with wave.open(str(wav_path), "rb") as w:
            if w.getsampwidth() != 2 or w.getnchannels() not in (1, 2) or w.getcomptype() != "NONE":
                errors.append(f"{wav_path.name}: expected 16-bit PCM mono/stereo WAV")
            if w.getframerate() < 8000 or w.getnframes() <= 0:
                errors.append(f"{wav_path.name}: invalid sample rate or empty")
    except (wave.Error, EOFError) as exc:
        return [f"{wav_path.name}: unreadable WAV ({exc})"]
    entry = per_file.get(wav_path.name)
    if entry and entry.get("sha256") != sha256_file(wav_path):
        errors.append(f"{wav_path.name}: SHA-256 mismatch vs {manifest_file}")
    return errors


def read_manifest(manifest_file: pathlib.Path) -> dict:
    if manifest_file.exists():
        return {f["name"]: f for f in json.loads(manifest_file.read_text(encoding="utf-8")).get("files", [])}
    return {}


def validate_installed_pack() -> tuple[list[str], int]:
    errors: list[str] = []
    checked = 0

    # These recordings are committed, so validate them even on headless CI.
    bundled_manifest = FOOTSTEP_DIR / "AUDIO_MANIFEST.json"
    bundled = read_manifest(bundled_manifest)
    for clip in FOOTSTEP_CLIPS:
        path = FOOTSTEP_DIR / f"{clip}.wav"
        if not path.exists():
            errors.append(f"Missing committed footstep {path}")
            continue
        if path.name not in bundled:
            errors.append(f"{path.name}: missing from {bundled_manifest}")
        errors.extend(check_wav(path, bundled_manifest, bundled))
        checked += 1

    if not AUDIO_DIR.exists():
        return errors, checked
    manifest_file = AUDIO_DIR / "AUDIO_MANIFEST.json"
    per_file = read_manifest(manifest_file)
    for clip in EXPECTED_CLIPS:
        wav_path = AUDIO_DIR / f"{clip}.wav"
        if not wav_path.exists():
            # The published assets-audio-v1 pack predates the recorded footsteps.
            # Runtime playback uses the committed Content/Footsteps recordings.
            if clip in FOOTSTEP_CLIPS and wav_path.name not in per_file and (FOOTSTEP_DIR / f"{clip}.wav").exists():
                continue
            errors.append(f"Missing {wav_path.name} in {AUDIO_DIR}")
            continue
        wav_errors = check_wav(wav_path, manifest_file, per_file)
        errors.extend(wav_errors)
        if not any("unreadable WAV" in e for e in wav_errors) and clip not in FOOTSTEP_CLIPS:
            checked += 1
    return errors, checked


def run_dry_run() -> int:
    errors = validate_repo_metadata()
    pack_errors, checked = validate_installed_pack()
    errors.extend(pack_errors)
    if errors:
        for e in errors:
            print(f"[ERROR] {e}", file=sys.stderr)
        return 1
    state = f"{checked} installed WAV clips verified" if checked else "audio pack not installed (null-safe runtime fallback)"
    print(f"[OK] Phase 14C audio dry-run: manifest, licenses, .gitignore, and {len(EXPECTED_CLIPS)} clip ids validated; {state}.")
    return 0


def import_into_unreal() -> int:
    import unreal  # type: ignore

    errors, checked = validate_installed_pack()
    if errors or checked == 0:
        raise RuntimeError(f"Audio pack missing or invalid: {errors or 'not installed'}. Run the fetch_assets.py audio pack download first.")
    asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
    tasks = []
    for clip in EXPECTED_CLIPS:
        task = unreal.AssetImportTask()
        task.filename = str(clip_path(clip))
        task.destination_path = UE_AUDIO_PATH
        task.destination_name = clip
        task.replace_existing = True
        task.automated = True
        task.save = True
        tasks.append(task)
    asset_tools.import_asset_tasks(tasks)
    imported = 0
    for clip in EXPECTED_CLIPS:
        asset = unreal.EditorAssetLibrary.load_asset(f"{UE_AUDIO_PATH}/{clip}")
        if isinstance(asset, unreal.SoundWave):
            if clip.startswith(("music_", "ambient_")):
                asset.set_editor_property("looping", True)
            unreal.EditorAssetLibrary.save_loaded_asset(asset)
            imported += 1
        else:
            unreal.log_warning(f"[WARN] {clip} did not import as SoundWave")
    print(f"[OK] Imported {imported}/{len(EXPECTED_CLIPS)} audio clips into {UE_AUDIO_PATH}.")
    return 0 if imported == len(EXPECTED_CLIPS) else 1


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Phase 14C audio pack validator / optional SoundWave importer")
    parser.add_argument("--dry-run", action="store_true", help="Offline validation without Unreal Editor")
    parser.add_argument("--import-uassets", action="store_true", help="Import WAVs as /Game/Audio/Aethervale SoundWaves (inside UE)")
    args = parser.parse_args(argv)
    if args.import_uassets and not args.dry_run:
        return import_into_unreal()
    rc = run_dry_run()
    if rc == 0 and not args.dry_run:
        print("[OK] No import needed: UAethervaleAudioSubsystem loads Content/Audio/*.wav at runtime.")
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
