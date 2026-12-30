#!/usr/bin/env python3
r"""
Milestone 14 Phase 14C — procedural CC0/MIT audio pack generator (assets-audio-v1).

Synthesizes Aethervale music loops, zone ambience loops, and most gameplay SFX from
scratch with numpy, combines them with the committed Kenney CC0 footstep recordings
from client-ue/Content/Footsteps, writes 16-bit PCM mono WAVs plus a
SHA-256 manifest and license notice, and packages them as a deterministic tar.gz for
the external GitHub Release \`assets-audio-v1\`. Nothing produced here is committed to git.

Usage:
  python3 client-ue/Scripts/generate_audio_pack.py --out /tmp/aethervale-audio
  python3 client-ue/Scripts/generate_audio_pack.py --out /tmp/aethervale-audio --archive /tmp/audio-music-sfx-1.0.0.tar.gz
  python3 client-ue/Scripts/generate_audio_pack.py --dry-run     # CI: validate catalog only
"""

from __future__ import annotations

import argparse
import gzip
import hashlib
import io
import json
import math
import pathlib
import shutil
import sys
import tarfile
import wave

PACK_ID = "audio-music-sfx"
PACK_VERSION = "1.0.0"
ARCHIVE_NAME = f"{PACK_ID}-{PACK_VERSION}.tar.gz"
SAMPLE_RATE = 44100
LOOP_SECONDS = 32.0
SEED = 0xAE7E12A1E

MUSIC_AMBIENT = [
    "music_zone1_day",
    "music_zone1_night",
    "music_zone2_day",
    "music_zone2_night",
    "ambient_zone1_day",
    "ambient_zone1_night",
    "ambient_zone2_day",
    "ambient_zone2_night",
]

SFX = [
    "sfx_melee_swing",
    "sfx_melee_hit",
    "sfx_fireball_cast",
    "sfx_fireball_impact",
    "sfx_frost_nova",
    "sfx_arcane_cast",
    "sfx_arcane_impact",
    "sfx_smite",
    "sfx_heal",
    "sfx_level_up",
    "sfx_loot_pickup",
    "sfx_quest_accept",
    "sfx_quest_complete",
    "sfx_vendor_buy",
    "sfx_vendor_sell",
    "sfx_portal_activate",
    "sfx_ui_click",
]

FOOTSTEPS = [f"sfx_footstep_{i:02d}" for i in range(1, 7)]
FOOTSTEP_DIR = pathlib.Path(__file__).resolve().parents[1] / "Content" / "Footsteps"
LEGACY_FOOTSTEPS = ("sfx_footstep_walk", "sfx_footstep_run")

LICENSE_TEXT = """Aethervale Audio Pack (assets-audio-v1)
=======================================

All WAV files in this archive except sfx_footstep_01.wav .. sfx_footstep_06.wav
were synthesized procedurally from scratch by the Aethervale Project
(bbengt1/aethervale) using client-ue/Scripts/generate_audio_pack.py.

License: MIT (same as the Aethervale repository LICENSE).
You may use, copy, modify, and redistribute these synthesized sounds under the MIT License.

""" + (FOOTSTEP_DIR / "LICENSE-AUDIO.txt").read_text(encoding="utf-8")


def midi_hz(m: float) -> float:
    return 440.0 * (2.0 ** ((m - 69.0) / 12.0))


def synth_all() -> dict:
    import numpy as np

    rng = np.random.default_rng(SEED)
    sr = SAMPLE_RATE

    def t_axis(seconds: float):
        return np.arange(int(round(seconds * sr))) / sr

    def env_adsr(n: int, attack: float, decay: float, sustain: float, release: float):
        t = np.arange(n) / sr
        total = n / sr
        e = np.ones(n)
        a = max(attack, 1e-4)
        e = np.where(t < a, t / a, e)
        d_end = a + max(decay, 1e-4)
        e = np.where((t >= a) & (t < d_end), 1.0 - (1.0 - sustain) * (t - a) / max(decay, 1e-4), e)
        e = np.where(t >= d_end, sustain, e)
        r_start = max(total - release, 0.0)
        rel = np.where(t > r_start, np.clip((total - t) / max(release, 1e-4), 0.0, 1.0), 1.0)
        return e * rel

    def lowpass(x, cutoff_hz: float, poles: int = 2):
        # FFT-domain gentle low-pass (zero-phase), fine for offline synthesis.
        n = len(x)
        spec = np.fft.rfft(x)
        f = np.fft.rfftfreq(n, 1.0 / sr)
        h = 1.0 / np.sqrt(1.0 + (f / max(cutoff_hz, 1.0)) ** (2 * poles))
        return np.fft.irfft(spec * h, n)

    def highpass(x, cutoff_hz: float, poles: int = 2):
        n = len(x)
        spec = np.fft.rfft(x)
        f = np.fft.rfftfreq(n, 1.0 / sr)
        ratio = (f / max(cutoff_hz, 1.0)) ** poles
        h = ratio / np.sqrt(1.0 + ratio ** 2)
        return np.fft.irfft(spec * h, n)

    def bandpass(x, lo: float, hi: float):
        return lowpass(highpass(x, lo), hi)

    def periodic_noise(n: int, lo: float, hi: float):
        # Random-phase spectrum limited to [lo, hi] -> perfectly loopable noise.
        spec = np.zeros(n // 2 + 1, dtype=complex)
        f = np.fft.rfftfreq(n, 1.0 / sr)
        mask = (f >= lo) & (f <= hi)
        mag = np.zeros_like(f)
        mag[mask] = 1.0 / np.sqrt(np.maximum(f[mask], 20.0) / 100.0)  # gentle pink tilt
        phase = rng.uniform(0, 2 * math.pi, size=len(f))
        spec = mag * np.exp(1j * phase)
        spec[0] = 0
        y = np.fft.irfft(spec, n)
        return y / (np.max(np.abs(y)) + 1e-9)

    def loop_lfo(n: int, cycles: int, phase: float = 0.0):
        return np.sin(2 * math.pi * cycles * np.arange(n) / n + phase)

    def add_looped(buf, start: int, sig):
        n = len(buf)
        idx = (np.arange(len(sig)) + start) % n
        np.add.at(buf, idx, sig)

    def tone(freq: float, seconds: float, harmonics, attack: float, decay_rate: float):
        t = t_axis(seconds)
        y = np.zeros_like(t)
        for k, amp in enumerate(harmonics, start=1):
            y += amp * np.sin(2 * math.pi * freq * k * t) * np.exp(-decay_rate * (k - 1) * 0.35 * t)
        y *= np.exp(-decay_rate * t)
        a = max(int(attack * sr), 1)
        y[:a] *= np.linspace(0.0, 1.0, a)
        r = max(int(0.05 * sr), 1)
        y[-r:] *= np.linspace(1.0, 0.0, r)
        return y

    def pad_chord(midis, seconds: float, brightness: float):
        t = t_axis(seconds)
        y = np.zeros_like(t)
        for m in midis:
            f = midi_hz(m)
            # Quantize frequency to loop grid so wrapped tails stay phase-continuous.
            f = round(f * LOOP_SECONDS) / LOOP_SECONDS
            for det in (-0.15, 0.15):
                fd = round((f + det) * LOOP_SECONDS) / LOOP_SECONDS
                y += np.sin(2 * math.pi * fd * t)
                y += brightness * 0.35 * np.sin(2 * math.pi * 2 * fd * t)
                y += brightness * 0.12 * np.sin(2 * math.pi * 3 * fd * t)
        # Smooth attack/release so chord changes crossfade.
        a = int(2.5 * sr)
        e = np.ones_like(t)
        e[:a] = 0.5 - 0.5 * np.cos(math.pi * np.linspace(0, 1, a))
        e[-a:] *= 0.5 + 0.5 * np.cos(math.pi * np.linspace(0, 1, a))
        return y * e / max(len(midis), 1)

    def normalize(x, peak_db: float):
        peak = np.max(np.abs(x)) + 1e-12
        return x * ((10 ** (peak_db / 20.0)) / peak)

    def reverb_loop(x, decay_s: float, mix: float):
        n = len(x)
        ir_len = min(n, int(decay_s * sr))
        tt = np.arange(ir_len) / sr
        ir = rng.standard_normal(ir_len) * np.exp(-3.0 * tt / decay_s)
        ir = lowpass(ir, 5000.0)
        ir[0] = 0.0
        wet = np.fft.irfft(np.fft.rfft(x) * np.fft.rfft(ir, n), n)
        wet /= np.max(np.abs(wet)) + 1e-9
        wet *= np.max(np.abs(x)) + 1e-9
        return (1 - mix) * x + mix * wet

    def reverb_oneshot(x, decay_s: float, mix: float):
        ir_len = int(decay_s * sr)
        tt = np.arange(ir_len) / sr
        ir = rng.standard_normal(ir_len) * np.exp(-4.0 * tt / decay_s)
        ir = lowpass(ir, 6000.0)
        wet = np.convolve(x, ir)[: len(x) + ir_len // 2]
        wet /= np.max(np.abs(wet)) + 1e-9
        wet *= np.max(np.abs(x)) + 1e-9
        dry = np.concatenate([x, np.zeros(len(wet) - len(x))])
        y = (1 - mix) * dry + mix * wet
        r = int(0.03 * sr)
        y[-r:] *= np.linspace(1, 0, r)
        return y

    # ---------------- Music ----------------
    # Chord progressions (MIDI note numbers), 4 chords x 8 s = 32 s loop.
    PROGRESSIONS = {
        "music_zone1_day": dict(chords=[[50, 57, 62, 66], [47, 54, 59, 62], [43, 50, 55, 59], [45, 52, 57, 61]],
                                scale=[74, 76, 78, 81, 83, 86], bright=0.9, melody_prob=0.55, bass=38, bell=False),
        "music_zone1_night": dict(chords=[[47, 54, 57, 62], [43, 50, 54, 57], [50, 57, 61, 64], [45, 52, 55, 59]],
                                  scale=[69, 71, 74, 76, 78], bright=0.35, melody_prob=0.30, bass=35, bell=False),
        "music_zone2_day": dict(chords=[[45, 52, 59, 60], [41, 48, 53, 57], [48, 55, 60, 64], [40, 47, 52, 55]],
                                scale=[69, 72, 74, 76, 79], bright=0.55, melody_prob=0.40, bass=33, bell=False),
        "music_zone2_night": dict(chords=[[38, 45, 52, 53], [34, 41, 46, 53], [41, 48, 53, 56], [36, 43, 48, 52]],
                                  scale=[62, 65, 67, 69, 72], bright=0.25, melody_prob=0.22, bass=26, bell=True),
    }

    def music(name: str):
        cfg = PROGRESSIONS[name]
        n = int(LOOP_SECONDS * sr)
        buf = np.zeros(n)
        chord_len = LOOP_SECONDS / len(cfg["chords"])
        for i, chord in enumerate(cfg["chords"]):
            start = int(i * chord_len * sr) - int(1.0 * sr)
            add_looped(buf, start % n, pad_chord(chord, chord_len + 2.0, cfg["bright"]))
        # Soft bass drone following chord roots
        for i, chord in enumerate(cfg["chords"]):
            root = chord[0] - 12
            start = int(i * chord_len * sr)
            b = tone(midi_hz(root), chord_len + 1.0, [1.0, 0.25], 0.8, 0.15) * 0.45
            add_looped(buf, start, b)
        # Gentle plucked melody / bells
        step = 1.0
        tpos = 0.0
        while tpos < LOOP_SECONDS:
            if rng.random() < cfg["melody_prob"]:
                m = int(rng.choice(cfg["scale"]))
                if cfg["bell"]:
                    sig = tone(midi_hz(m), 4.0, [1.0, 0.0, 0.25, 0.0, 0.08], 0.005, 1.1) * 0.22
                else:
                    sig = tone(midi_hz(m), 2.6, [1.0, 0.45, 0.18, 0.08], 0.004, 1.8) * 0.28
                add_looped(buf, int(tpos * sr), sig)
            tpos += step
        buf = reverb_loop(buf, 3.0, 0.35)
        buf *= 0.92 + 0.08 * loop_lfo(n, 2)
        return normalize(buf, -6.0)

    # ---------------- Ambience ----------------
    def chirp(seconds: float, f0: float, f1: float, vibrato: float = 0.0):
        t = t_axis(seconds)
        f = f0 + (f1 - f0) * (t / max(seconds, 1e-3))
        if vibrato > 0:
            f = f + vibrato * np.sin(2 * math.pi * 28.0 * t)
        phase = 2 * math.pi * np.cumsum(f) / sr
        y = np.sin(phase)
        e = np.sin(math.pi * np.clip(t / seconds, 0, 1)) ** 1.5
        return y * e

    def bird_song():
        parts = []
        notes = int(rng.integers(2, 6))
        base = rng.uniform(2800, 5200)
        for _ in range(notes):
            d = rng.uniform(0.06, 0.16)
            parts.append(chirp(d, base * rng.uniform(0.9, 1.1), base * rng.uniform(0.85, 1.25), vibrato=rng.uniform(0, 120)))
            parts.append(np.zeros(int(rng.uniform(0.03, 0.09) * sr)))
        return np.concatenate(parts) * 0.35

    def cricket(seconds: float = 0.35):
        t = t_axis(seconds)
        f = 4600.0
        carrier = np.sin(2 * math.pi * f * t)
        pulses = (np.sin(2 * math.pi * 32.0 * t) > 0.2).astype(float)
        e = np.sin(math.pi * t / seconds)
        return carrier * pulses * e * 0.12

    def ambient(name: str):
        n = int(LOOP_SECONDS * sr)
        zone2 = "zone2" in name
        night = name.endswith("night")
        if not night:
            wind = periodic_noise(n, 80, 900 if not zone2 else 1400)
            leaves = periodic_noise(n, 1800, 7000)
            gust = 0.55 + 0.45 * (0.5 + 0.5 * loop_lfo(n, 3 if zone2 else 2))
            buf = wind * gust * (0.55 if not zone2 else 0.75) + leaves * gust * (0.10 if not zone2 else 0.16)
            # Birds (zone 1 lively, zone 2 sparse)
            count = 26 if not zone2 else 12
            for _ in range(count):
                add_looped(buf, int(rng.uniform(0, n)), bird_song() * (1.0 if not zone2 else 0.7))
            if not zone2:
                # Soft brook near the valley pond
                brook = periodic_noise(n, 600, 4000) * (0.7 + 0.3 * loop_lfo(n, 7))
                buf += brook * 0.10
            else:
                # Distant low hollow drone
                buf += 0.05 * np.sin(2 * math.pi * round(55.0 * LOOP_SECONDS) / LOOP_SECONDS * np.arange(n) / sr)
        else:
            wind = periodic_noise(n, 60, 700 if not zone2 else 1100)
            gust = 0.6 + 0.4 * (0.5 + 0.5 * loop_lfo(n, 2))
            buf = wind * gust * (0.45 if not zone2 else 0.7)
            count = 40 if not zone2 else 22
            for _ in range(count):
                add_looped(buf, int(rng.uniform(0, n)), cricket(rng.uniform(0.25, 0.45)))
            # Occasional owl (zone 1) / low hollow moan (zone 2)
            for _ in range(3 if not zone2 else 2):
                if not zone2:
                    owl = np.concatenate([chirp(0.28, 420, 400), np.zeros(int(0.12 * sr)), chirp(0.42, 400, 360)]) * 0.25
                else:
                    owl = chirp(2.2, 140, 110, vibrato=3.0) * 0.18
                add_looped(buf, int(rng.uniform(0, n)), owl)
        return normalize(buf, -9.0)

    # ---------------- SFX ----------------
    def noise(seconds: float):
        return rng.standard_normal(int(seconds * sr))

    def sfx(name: str):
        if name == "sfx_melee_swing":
            dur = 0.28
            x = bandpass(noise(dur), 500, 3500)
            t = t_axis(dur)
            e = np.sin(math.pi * t / dur) ** 2
            return normalize(x * e, -9.0)
        if name == "sfx_melee_hit":
            dur = 0.32
            t = t_axis(dur)
            body = np.sin(2 * math.pi * 120 * t * (1 - 0.3 * t)) * np.exp(-t * 18)
            crack = bandpass(noise(dur), 1200, 6000) * np.exp(-t * 45)
            return normalize(body + 0.7 * crack, -5.0)
        if name == "sfx_fireball_cast":
            dur = 0.6
            t = t_axis(dur)
            x = bandpass(noise(dur), 300, 2500)
            f = 220 + 380 * t / dur
            tone_ = np.sin(2 * math.pi * np.cumsum(f) / sr)
            e = np.sin(math.pi * t / dur) ** 1.2
            return normalize((0.8 * x + 0.5 * tone_) * e, -7.0)
        if name == "sfx_fireball_impact":
            dur = 0.8
            t = t_axis(dur)
            boom = np.sin(2 * math.pi * 70 * t) * np.exp(-t * 7)
            roar = lowpass(noise(dur), 1400) * np.exp(-t * 6)
            return normalize(reverb_oneshot(boom + 0.9 * roar, 0.6, 0.3), -4.0)
        if name == "sfx_frost_nova":
            dur = 1.0
            t = t_axis(dur)
            y = np.zeros_like(t)
            for f in (1568, 2093, 2637, 3136):
                y += np.sin(2 * math.pi * f * t + rng.uniform(0, 6)) * np.exp(-t * 4.0)
            shimmer = highpass(noise(dur), 5000) * np.exp(-t * 5) * 0.5
            crack = bandpass(noise(dur), 2000, 8000) * np.exp(-t * 30) * 0.8
            e = np.minimum(t / 0.01, 1.0)
            return normalize(reverb_oneshot((y * 0.35 + shimmer + crack) * e, 0.8, 0.3), -6.0)
        if name == "sfx_arcane_cast":
            dur = 0.55
            t = t_axis(dur)
            f = 520 + 260 * np.sin(2 * math.pi * 7 * t) + 300 * t / dur
            y = np.sin(2 * math.pi * np.cumsum(f) / sr) + 0.3 * np.sin(4 * math.pi * np.cumsum(f) / sr)
            e = np.sin(math.pi * t / dur) ** 1.3
            return normalize(y * e, -8.0)
        if name == "sfx_arcane_impact":
            dur = 0.5
            t = t_axis(dur)
            y = np.sin(2 * math.pi * 880 * t) * np.exp(-t * 9) + 0.5 * np.sin(2 * math.pi * 1320 * t) * np.exp(-t * 12)
            zap = bandpass(noise(dur), 1500, 7000) * np.exp(-t * 25)
            return normalize(y + 0.5 * zap, -6.0)
        if name == "sfx_smite":
            dur = 0.9
            t = t_axis(dur)
            y = np.zeros_like(t)
            for f, a in ((523.25, 1.0), (659.25, 0.7), (783.99, 0.6), (1046.5, 0.4)):
                y += a * np.sin(2 * math.pi * f * t) * np.exp(-t * 3.5)
            air = highpass(noise(dur), 4000) * np.exp(-t * 6) * 0.25
            e = np.minimum(t / 0.015, 1.0)
            return normalize(reverb_oneshot((y + air) * e, 0.9, 0.35), -6.0)
        if name == "sfx_heal":
            dur = 1.2
            y = np.zeros(int(dur * sr))
            for i, m in enumerate((72, 76, 79, 84)):
                sig = tone(midi_hz(m), 0.8, [1.0, 0.2, 0.05], 0.01, 3.0) * 0.5
                start = int(i * 0.11 * sr)
                y[start:start + len(sig)] += sig[: len(y) - start]
            return normalize(reverb_oneshot(y, 1.0, 0.35), -7.0)
        if name == "sfx_level_up":
            dur = 2.2
            y = np.zeros(int(dur * sr))
            for i, m in enumerate((60, 64, 67, 72, 76)):
                sig = tone(midi_hz(m), 1.6, [1.0, 0.5, 0.25, 0.1], 0.005, 2.0) * 0.5
                start = int(i * 0.12 * sr)
                y[start:start + len(sig)] += sig[: len(y) - start]
            return normalize(reverb_oneshot(y, 1.4, 0.35), -4.0)
        if name == "sfx_loot_pickup":
            y = np.zeros(int(0.45 * sr))
            for i, m in enumerate((88, 93)):
                sig = tone(midi_hz(m), 0.3, [1.0, 0.3], 0.002, 12.0) * 0.6
                start = int(i * 0.07 * sr)
                y[start:start + len(sig)] += sig[: len(y) - start]
            clink = bandpass(noise(0.05), 3000, 9000) * np.exp(-t_axis(0.05) * 80) * 0.3
            y[: len(clink)] += clink
            return normalize(y, -9.0)
        if name == "sfx_quest_accept":
            y = np.zeros(int(0.9 * sr))
            for i, m in enumerate((67, 72)):
                sig = tone(midi_hz(m), 0.7, [1.0, 0.35, 0.12], 0.004, 4.0) * 0.55
                start = int(i * 0.16 * sr)
                y[start:start + len(sig)] += sig[: len(y) - start]
            return normalize(reverb_oneshot(y, 0.6, 0.25), -7.0)
        if name == "sfx_quest_complete":
            y = np.zeros(int(1.8 * sr))
            for i, m in enumerate((72, 76, 79, 84)):
                sig = tone(midi_hz(m), 1.2, [1.0, 0.4, 0.2, 0.08], 0.004, 2.4) * 0.5
                start = int(i * 0.14 * sr)
                y[start:start + len(sig)] += sig[: len(y) - start]
            return normalize(reverb_oneshot(y, 1.2, 0.35), -5.0)
        if name in ("sfx_vendor_buy", "sfx_vendor_sell"):
            y = np.zeros(int(0.6 * sr))
            coins = (93, 98, 96) if name == "sfx_vendor_buy" else (96, 91)
            for i, m in enumerate(coins):
                d = 0.28
                tt = t_axis(d)
                sig = (np.sin(2 * math.pi * midi_hz(m) * tt) + 0.5 * np.sin(2 * math.pi * midi_hz(m) * 2.76 * tt)) * np.exp(-tt * 16)
                start = int(i * 0.08 * sr)
                y[start:start + len(sig)] += sig[: len(y) - start] * 0.5
            return normalize(y, -9.0)
        if name == "sfx_portal_activate":
            dur = 1.8
            t = t_axis(dur)
            f = 110 + 220 * (t / dur) ** 1.5
            y = np.sin(2 * math.pi * np.cumsum(f) / sr) + 0.5 * np.sin(2 * math.pi * np.cumsum(f * 1.5) / sr)
            shimmer = highpass(noise(dur), 3000) * (t / dur) * 0.35
            whoosh = bandpass(noise(dur), 200, 1800) * np.sin(math.pi * t / dur) * 0.5
            e = np.sin(math.pi * np.clip(t / dur, 0, 1)) ** 0.8
            return normalize(reverb_oneshot((y * 0.6 + shimmer + whoosh) * e, 1.2, 0.4), -5.0)
        if name == "sfx_ui_click":
            dur = 0.06
            t = t_axis(dur)
            y = np.sin(2 * math.pi * 1800 * t) * np.exp(-t * 90) + 0.3 * bandpass(noise(dur), 2000, 6000) * np.exp(-t * 120)
            return normalize(y, -14.0)
        raise KeyError(name)

    def fade_edges(x, fade_in_s: float, fade_out_s: float):
        y = np.array(x, dtype=float, copy=True)
        a = min(int(fade_in_s * sr), len(y) // 4)
        r = min(int(fade_out_s * sr), len(y) // 2)
        if a > 1:
            y[:a] *= np.linspace(0.0, 1.0, a)
        if r > 1:
            y[-r:] *= np.linspace(1.0, 0.0, r) ** 1.5
        return y

    out = {}
    for name in MUSIC_AMBIENT:
        out[name] = music(name) if name.startswith("music") else ambient(name)
    # Preserve the original random stream for all remaining synthesized SFX.
    # The retired v1 footsteps consumed these samples before the other SFX.
    noise(0.13)
    noise(0.16)
    for name in SFX:
        # Guarantee click-free starts/ends on every one-shot.
        out[name] = fade_edges(sfx(name), 0.002, 0.025)
    return out


def write_wav(path: pathlib.Path, samples) -> None:
    import numpy as np

    pcm = np.clip(np.round(samples * 32767.0), -32768, 32767).astype("<i2")
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SAMPLE_RATE)
        w.writeframes(pcm.tobytes())


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def load_footstep_manifest() -> dict:
    """Read and verify the committed CC0 footstep recordings (stdlib only)."""
    manifest_path = FOOTSTEP_DIR / "AUDIO_MANIFEST.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    entries = manifest.get("files", [])
    expected = [f"{name}.wav" for name in FOOTSTEPS]
    if [entry.get("name") for entry in entries] != expected:
        raise ValueError(f"{manifest_path}: unexpected footstep file list")
    license_text = (FOOTSTEP_DIR / "LICENSE-AUDIO.txt").read_text(encoding="utf-8")
    if "CC0" not in license_text or "Kenney" not in license_text:
        raise ValueError(f"{FOOTSTEP_DIR}: missing Kenney CC0 license")
    for entry in entries:
        path = FOOTSTEP_DIR / entry["name"]
        if entry.get("license") != "CC0-1.0":
            raise ValueError(f"{path}: expected CC0-1.0")
        if sha256_file(path) != entry.get("sha256") or path.stat().st_size != entry.get("bytes"):
            raise ValueError(f"{path}: does not match {manifest_path}")
        with wave.open(str(path), "rb") as w:
            if (w.getframerate(), w.getnchannels(), w.getsampwidth(), w.getcomptype()) != (SAMPLE_RATE, 1, 2, "NONE") or w.getnframes() <= 0:
                raise ValueError(f"{path}: expected non-empty 44.1 kHz 16-bit mono PCM WAV")
    return manifest


def run_dry_run() -> int:
    names = MUSIC_AMBIENT + SFX + FOOTSTEPS
    errors = []
    try:
        load_footstep_manifest()
    except (OSError, ValueError, KeyError, wave.Error, EOFError) as exc:
        errors.append(f"footstep recordings: {exc}")
    if len(set(names)) != len(names):
        errors.append("duplicate clip names")
    for n in names:
        if not (n.startswith("music_") or n.startswith("ambient_") or n.startswith("sfx_")):
            errors.append(f"bad clip name {n}")
    repo = pathlib.Path(__file__).resolve().parents[2]
    core = repo / "client-ue" / "Source" / "AethervaleCore" / "Private" / "AudioModel.cpp"
    if core.exists():
        text = core.read_text(encoding="utf-8")
        # Music/ambient ids are composed at runtime from "music_zone"/"ambient_zone" + zone + "_day"/"_night".
        for n in names:
            if n.startswith("sfx_"):
                if f'"{n}"' not in text:
                    errors.append(f"{n} is not referenced by AudioModel.cpp")
        for piece in ('"music_zone"', '"ambient_zone"', '"_night"', '"_day"'):
            if piece not in text:
                errors.append(f"AudioModel.cpp missing track-id fragment {piece}")
    if errors:
        for e in errors:
            print(f"[ERROR] {e}", file=sys.stderr)
        return 1
    print(f"[OK] Audio pack catalog validated: {len(MUSIC_AMBIENT)} music/ambient loops + {len(SFX) + len(FOOTSTEPS)} SFX.")
    return 0


def build_archive(src_dir: pathlib.Path, archive: pathlib.Path) -> None:
    files = sorted(p for p in src_dir.iterdir() if p.is_file())
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.PAX_FORMAT) as tar:
        for p in files:
            info = tar.gettarinfo(str(p), arcname=p.name)
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            info.mtime = 0
            info.mode = 0o644
            with p.open("rb") as f:
                tar.addfile(info, f)
    archive.parent.mkdir(parents=True, exist_ok=True)
    with archive.open("wb") as out:
        with gzip.GzipFile(filename="", mode="wb", fileobj=out, mtime=0, compresslevel=9) as gz:
            gz.write(raw.getvalue())


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Generate the Aethervale procedural audio pack")
    ap.add_argument("--out", type=pathlib.Path, help="directory to write WAV files into")
    ap.add_argument("--archive", type=pathlib.Path, help="optional tar.gz archive path")
    ap.add_argument("--dry-run", action="store_true", help="validate the clip catalog without numpy")
    args = ap.parse_args(argv)
    if args.dry_run:
        return run_dry_run()
    if not args.out:
        ap.error("--out is required unless --dry-run")
    if args.out.resolve() == FOOTSTEP_DIR.resolve():
        ap.error("--out must not overwrite the committed Content/Footsteps recordings")
    footsteps = load_footstep_manifest()
    args.out.mkdir(parents=True, exist_ok=True)
    clips = synth_all()
    for legacy in LEGACY_FOOTSTEPS:
        (args.out / f"{legacy}.wav").unlink(missing_ok=True)
    manifest = {"pack": PACK_ID, "version": PACK_VERSION, "sample_rate": SAMPLE_RATE, "license": "MIT AND CC0-1.0", "files": []}
    for name in MUSIC_AMBIENT + SFX:
        path = args.out / f"{name}.wav"
        write_wav(path, clips[name])
        manifest["files"].append({
            "name": path.name,
            "sha256": sha256_file(path),
            "bytes": path.stat().st_size,
            "seconds": round(len(clips[name]) / SAMPLE_RATE, 3),
            "loop": name in MUSIC_AMBIENT,
        })
        print(f"[OK] {path.name} ({path.stat().st_size} bytes)")
    for entry in footsteps["files"]:
        destination = args.out / entry["name"]
        shutil.copyfile(FOOTSTEP_DIR / entry["name"], destination)
        manifest["files"].append(dict(entry))
        print(f"[OK] {destination.name} ({destination.stat().st_size} bytes)")
    (args.out / "AUDIO_MANIFEST.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    (args.out / "LICENSE-AUDIO.txt").write_text(LICENSE_TEXT, encoding="utf-8")
    if args.archive:
        build_archive(args.out, args.archive)
        print(f"[OK] archive {args.archive} sha256={sha256_file(args.archive)} bytes={args.archive.stat().st_size}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
