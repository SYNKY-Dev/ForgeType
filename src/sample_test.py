# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline checks only. Run in a build directory with CC0 WAVs from fetch.py."""
import csv
import io
from pathlib import Path
import subprocess
import sys
import wave

import numpy as np
from train import load_clip, RATE

root = Path(sys.argv[1])
rows = list(csv.DictReader(Path("clips.csv").open(encoding="utf-8-sig")))


def run(x):
    x = x[:len(x)//480*480]
    x.astype("<f4").tofile("sample-in.f32")
    raw = subprocess.check_output(["./test.exe", "--samples", "sample-in.f32", "sample-out.f32"])
    stats = np.loadtxt(io.BytesIO(raw), dtype=int)
    y = np.fromfile("sample-out.f32", dtype="<f4")
    assert len(x) == len(y) and len(stats) == len(x)//480 and np.isfinite(y).all()
    assert stats[:, 2].max() <= 100
    assert np.all(stats[stats[:, 3] == 1, 1] == 8)
    assert np.all(stats[stats[:, 3] == 1, 2] >= 8)
    return stats, y


def ready(stats):
    active = stats[stats[:, 3] == 1]
    return active[0, 0]/100 if len(active) else 0.


def save(name, x):
    with wave.open(name, "wb") as w:
        w.setparams((1, 2, RATE, 0, "NONE", "NONE"))
        w.writeframes(np.rint(np.clip(x, -1, 1)*32767).astype("<i2").tobytes())


def preview():
    # A continuous 24-second test stream using a repeated CC0 MX Blue clip.
    row = next(r for r in rows if r["id"] == "269713")
    x = np.resize(load_clip(row, root)*.24, 24*RATE)
    stats, y = run(x)
    switched = ready(stats)
    assert 8 <= switched < 17
    print("MX Blue ready at", switched, "seconds, samples at 24 s", stats[-1, 2])
    subprocess.run(["./test.exe", "sample-in.f32", "sample-dry.f32", "0", "1", "1", "2"], check=True)
    decoy = y - np.fromfile("sample-dry.f32", "<f4")
    assert np.max(np.abs(decoy)) <= .031624
    # Only the listening comparison is loudness matched. The other two
    # files preserve the original level, including residual microphone audio.
    tail = slice(18*RATE, 23*RATE)
    def match(z):
        return z * min(.022/np.sqrt(np.mean(z*z)), .9/max(abs(z)))
    save("05-keyboard.wav", x)
    save("06-automatic.wav", y)
    save("07-comparison.wav", np.concatenate((match(x[tail]), np.zeros(RATE//2), match(decoy[tail]))))
    with wave.open("heami.wav") as w:
        raw = np.frombuffer(w.readframes(w.getnframes()), "<i2").astype(float)
        v = np.interp(np.arange(0, len(raw), w.getframerate()/RATE), np.arange(len(raw)), raw)
        v = np.resize(.52*v/max(abs(v)), len(x))
    alone, _ = run(v)
    assert not alone[:, 2].any()
    mixed, _ = run(x+v)
    captures = np.flatnonzero(np.diff(mixed[:, 2], prepend=0))
    # A decision is made 120 ms after its candidate block. Check a wider
    # window around each possible 60 ms tap, including both edges.
    with_voice = sum(max(abs(v[(i-13)*480:(i-5)*480])) > .001 for i in captures)
    assert len(captures) and not with_voice
    print("TTS only 0 taps. Mixed captures", len(captures), "with TTS peak > .001", with_voice)


def evaluate():
    # Each file starts a fresh session. Loop short recordings for the same
    # 24 s exposure. This measures availability, not attack resistance.
    for label in ("typing", "Speech", "Clapping"):
        results = []
        for row in rows:
            if row["split"] != "test" or row["label"] != label:
                continue
            x = np.resize(load_clip(row, root)*.24, 24*RATE)
            stats, _ = run(x)
            results.append((ready(stats), stats[-1, 2]))
            print(row["id"], *results[-1], flush=True)
        print(label, "files", len(results), "any accepted", sum(n>0 for _, n in results),
              "ready", sum(t>0 for t, _ in results), flush=True)


preview()
if "--evaluate" in sys.argv:
    evaluate()
