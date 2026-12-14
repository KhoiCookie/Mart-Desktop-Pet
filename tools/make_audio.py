#!/usr/bin/env python3
"""Decode the game's MP3s into one embeddable PCM blob: assets/audio.bin

Mart.exe mixes these itself (WASAPI), which is what lets the tray menu send sound to any
output device. Needs:  pip install miniaudio

Layout (little endian):
    "MAUD"  u32 version(=1)  u32 sampleRate(=44100)  u32 clipCount(=4)
    u32 frames[clipCount]           stereo frames per clip
    int16 pcm[...]                  clips back to back, interleaved L/R
Clip order: 0 MartLoop (idle loop), 1 MartKill (cursor hit), 2 Mart_Merge, 3 Mart_Slide_Loop
"""
import struct, sys, os
import miniaudio

RATE = 44100
CLIPS = ["MartLoop.mp3", "MartKill.mp3", "Mart_Merge.mp3", "Mart_Slide_Loop.mp3"]
here = os.path.dirname(os.path.abspath(__file__))
assets = os.path.join(here, "..", "assets")

pcm = []
for name in CLIPS:
    d = miniaudio.decode_file(os.path.join(assets, name), output_format=miniaudio.SampleFormat.SIGNED16,
                              nchannels=2, sample_rate=RATE)
    pcm.append(bytes(d.samples))  # array('h') -> raw bytes
    print(f"{name}: {len(d.samples) // 2} frames ({len(d.samples) / 2 / RATE:.2f}s)")

out = bytearray(b"MAUD")
out += struct.pack("<III", 1, RATE, len(CLIPS))
out += struct.pack("<" + "I" * len(CLIPS), *[len(p) // 4 for p in pcm])
for p in pcm:
    out += p
dst = os.path.join(assets, "audio.bin")
open(dst, "wb").write(out)
print(f"wrote {dst} ({len(out) / 1e6:.1f} MB)")
