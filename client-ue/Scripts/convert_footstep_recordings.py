#!/usr/bin/env python3
"""Convert Kenney RPG Audio CC0 footsteps into Aethervale runtime WAVs.

Requires ffmpeg and numpy only for reconversion; the game and generate_audio_pack.py
use the committed WAV files and need neither to load them.

Usage:
  python3 client-ue/Scripts/convert_footstep_recordings.py /path/to/RPGsounds_Kenney.zip
Accepts Kenney's current RPG Audio archive (Audio/footstepNN.ogg, License.txt) and
the original archive Kenney published on OpenGameArt (OGG/footstepNN.ogg, license.txt).
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import pathlib
import subprocess
import tempfile
import wave
import zipfile

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT_DIR = REPO_ROOT / "client-ue" / "Content" / "Footsteps"
SR = 44100
SOURCE_URL = "https://kenney.nl/assets/rpg-audio"
SELECTED = [0, 2, 4, 5, 6, 9]
LICENSE = """Aethervale footstep recordings
==============================

sfx_footstep_01.wav .. sfx_footstep_06.wav
Author: Kenney (Kenney Vleugels, www.kenney.nl)
Pack: RPG Audio
Source: https://kenney.nl/assets/rpg-audio
Original files: footstep00.ogg, footstep02.ogg, footstep04.ogg, footstep05.ogg,
                footstep06.ogg, footstep09.ogg (in that order)
License: CC0 1.0 Universal (Creative Commons Zero)
https://creativecommons.org/publicdomain/zero/1.0/

Converted to 44.1 kHz 16-bit mono PCM, filtered, trimmed, and normalized for
Aethervale. Attribution is appreciated but not required.
"""


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def process(data: bytes) -> bytes:
    import numpy as np

    with tempfile.NamedTemporaryFile(suffix=".ogg") as f:
        f.write(data)
        f.flush()
        p = subprocess.run(
            ["ffmpeg", "-v", "error", "-i", f.name,
             "-af", "pan=mono|c0=0.5*c0+0.5*c1,highpass=f=70,lowpass=f=5500",
             "-ar", str(SR), "-f", "f32le", "pipe:1"],
            capture_output=True, check=True,
        )
    x = np.frombuffer(p.stdout, dtype="<f4").astype(np.float64)
    if len(x) == 0 or not np.isfinite(x).all():
        raise ValueError("empty or invalid recording")

    hop = 441  # 10 ms windows
    count = int(math.ceil(len(x) / hop))
    padded = np.pad(x, (0, count * hop - len(x)))
    windows = np.sqrt(np.mean(padded.reshape(count, hop) ** 2, axis=1))
    threshold = max(float(windows.max()) * 10 ** (-32.0 / 20.0), 1e-6)
    active = np.flatnonzero(windows >= threshold)
    if len(active) == 0:
        raise ValueError("silent recording")
    start = max(0, int(active[0]) * hop - int(0.003 * SR))
    end = min(len(x), (int(active[-1]) + 1) * hop + int(0.010 * SR))
    y = x[start:end].copy()

    # Trim individual leading/trailing samples that remain very quiet.
    peak = float(np.max(np.abs(y)))
    audible = np.flatnonzero(np.abs(y) >= peak * 10 ** (-40.0 / 20.0))
    y = y[max(0, int(audible[0]) - int(0.002 * SR)):min(len(y), int(audible[-1]) + 1 + int(0.005 * SR))].copy()

    fade_in = min(int(0.003 * SR), len(y) // 4)
    fade_out = min(int(0.020 * SR), len(y) // 4)
    y[:fade_in] *= np.linspace(0.0, 1.0, fade_in)
    y[-fade_out:] *= np.linspace(1.0, 0.0, fade_out)

    # Match the loudest 100 ms, then cap peaks below the melee sound effects
    # (swing -9 dBFS, hit -5 dBFS).
    n = min(len(y), int(0.100 * SR))
    cumulative = np.concatenate(([0.0], np.cumsum(y * y)))
    loudness = math.sqrt(float(np.max((cumulative[n:] - cumulative[:-n]) / n)))
    gain = min(10 ** (-26.0 / 20.0) / loudness,
               10 ** (-11.5 / 20.0) / float(np.max(np.abs(y))))
    return np.clip(np.round(y * gain * 32767.0), -32768, 32767).astype("<i2").tobytes()


def convert(archive: pathlib.Path, out: pathlib.Path) -> None:
    files = []
    with zipfile.ZipFile(archive) as z:
        names = set(z.namelist())
        license_name = next((n for n in ("License.txt", "license.txt") if n in names), None)
        if license_name is None:
            raise ValueError("archive has no license file")
        license_text = z.read(license_name).decode("utf-8")
        if "CC0" not in license_text or "Kenney" not in license_text:
            raise ValueError("expected Kenney CC0 license in archive")

        pending = []
        for index, source_index in enumerate(SELECTED, start=1):
            source = next((f"{folder}/footstep{source_index:02d}.ogg"
                           for folder in ("Audio", "OGG")
                           if f"{folder}/footstep{source_index:02d}.ogg" in names), None)
            if source is None:
                raise ValueError(f"missing footstep{source_index:02d}.ogg")
            original = z.read(source)
            pending.append((f"sfx_footstep_{index:02d}.wav", source, original, process(original)))

    out.mkdir(parents=True, exist_ok=True)
    for name, source, original, pcm in pending:
        path = out / name
        with wave.open(str(path), "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(SR)
            w.writeframes(pcm)
        blob = path.read_bytes()
        files.append({
            "name": name,
            "sha256": sha256_bytes(blob),
            "bytes": len(blob),
            "seconds": round(len(pcm) / 2 / SR, 3),
            "loop": False,
            "license": "CC0-1.0",
            "author": "Kenney",
            "source_url": SOURCE_URL,
            "source_file": pathlib.PurePosixPath(source).name,
            "source_sha256": sha256_bytes(original),
        })
        print(f"[OK] {source} -> {name} ({len(blob)} bytes)")
    manifest = {
        "pack": "footstep-recordings",
        "sample_rate": SR,
        "channels": 1,
        "bits_per_sample": 16,
        "license": "CC0-1.0",
        "source_archive_sha256": sha256_bytes(archive.read_bytes()),
        "files": files,
    }
    (out / "AUDIO_MANIFEST.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    (out / "LICENSE-AUDIO.txt").write_text(LICENSE, encoding="utf-8")


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("archive", type=pathlib.Path)
    parser.add_argument("--out", type=pathlib.Path, default=OUT_DIR)
    args = parser.parse_args(argv)
    convert(args.archive, args.out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
