#!/usr/bin/env python3
"""Generate the Lyra Opus test fixture (protocol v10 NpcVoice, codec "opus").

Writes, next to this script's output directory:
  lyra_opus_fixture.bin  a few real libopus 20 ms frames, 24 kHz mono, packed as
                         [u16 little-endian length N][N bytes Opus packet] records.
  lyra_opus_fixture.pcm  the encoder input, signed 16-bit little-endian mono 24 kHz,
                         for a tolerance comparison (correlation), never a byte match.

Needs the opus-tools `opusenc` binary only when regenerating. CI only reads the
committed files. Usage: python3 scripts/gen_lyra_opus_fixture.py [outdir]
"""
import math
import os
import struct
import subprocess
import sys
import tempfile
import wave

RATE = 24000
FRAMES = 6  # 6 x 20 ms = 120 ms
SAMPLES = FRAMES * RATE * 20 // 1000


def synth():
    out = []
    for i in range(SAMPLES):
        t = i / RATE
        # voiced tone with a slow pitch glide plus a quieter harmonic
        f = 180.0 + 40.0 * t
        v = 0.45 * math.sin(2 * math.pi * f * t) + 0.2 * math.sin(2 * math.pi * 2 * f * t)
        out.append(int(max(-1.0, min(1.0, v)) * 32767))
    return out


def ogg_packets(data):
    packets, cur, pos = [], b"", 0
    while pos < len(data):
        assert data[pos:pos + 4] == b"OggS", "not an Ogg page"
        nseg = data[pos + 26]
        segs = data[pos + 27:pos + 27 + nseg]
        body = pos + 27 + nseg
        for s in segs:
            cur += data[body:body + s]
            body += s
            if s < 255:
                packets.append(cur)
                cur = b""
        pos = body
    return packets


def main():
    outdir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures")
    os.makedirs(outdir, exist_ok=True)
    pcm = synth()
    with tempfile.TemporaryDirectory() as td:
        wav = os.path.join(td, "in.wav")
        ogg = os.path.join(td, "out.opus")
        with wave.open(wav, "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(RATE)
            w.writeframes(struct.pack("<%dh" % len(pcm), *pcm))
        subprocess.run(["opusenc", "--quiet", "--raw-rate", str(RATE), "--raw-chan", "1", "--bitrate", "24",
                        "--framesize", "20", "--hard-cbr", wav, ogg], check=True)
        packets = ogg_packets(open(ogg, "rb").read())
    audio = [p for p in packets if not p.startswith(b"OpusHead") and not p.startswith(b"OpusTags")]
    audio = audio[:FRAMES]
    assert len(audio) == FRAMES, len(audio)
    blob = b"".join(struct.pack("<H", len(p)) + p for p in audio)
    open(os.path.join(outdir, "lyra_opus_fixture.bin"), "wb").write(blob)
    open(os.path.join(outdir, "lyra_opus_fixture.pcm"), "wb").write(struct.pack("<%dh" % len(pcm), *pcm))
    print("records", len(audio), "bytes", len(blob), "pcm samples", len(pcm))


if __name__ == "__main__":
    main()
