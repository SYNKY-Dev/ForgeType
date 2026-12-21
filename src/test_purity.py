# SPDX-License-Identifier: GPL-2.0-or-later
"""Measure overlap with a known, separate speech track. Run in a build folder."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
import io
from pathlib import Path
import subprocess
import threading
import wave

import numpy as np
from train import RATE, load_clip


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("holdout", type=Path)
    cli.add_argument("blind", type=Path)
    cli.add_argument("output", type=Path, help="New directory for public test audio and results")
    cli.add_argument("--speech", type=Path, default=Path("heami.wav"))
    cli.add_argument("--binary", type=Path, default=Path("test.exe"))
    cli.add_argument("--jobs", type=int, default=4)
    args = cli.parse_args()
    binary = args.binary.resolve()
    with wave.open(str(args.speech), "rb") as w:
        if (w.getnchannels(), w.getsampwidth()) != (1, 2):
            cli.error("Use a mono PCM16 speech reference")
        raw = np.frombuffer(w.readframes(w.getnframes()), "<i2").astype(float)
        scale = w.getframerate() / RATE
    v = np.interp(np.arange(0, len(raw), scale), np.arange(len(raw)), raw)
    if not len(v) or not np.max(abs(v)):
        cli.error("No speech signal")
    voice = np.resize(v / np.max(abs(v)), 30 * RATE)
    files = []
    for name in ("holdout", "blind"):
        with open(name + ".csv", encoding="utf-8-sig") as f:
            files.extend((row, getattr(args, name)) for row in csv.DictReader(f)
                         if row["label"] == "typing")
    assert len(files) == len(set(row["sha256"] for row, _ in files)) == 45
    args.output.mkdir(exist_ok=False, parents=True)

    def measure(item):
        row, root = item
        x = np.resize(load_clip(row, root) * .24, len(voice))
        shifted = np.roll(voice, int(row["id"]) % 2400 * 48)
        stem = args.output / str(threading.get_ident())
        src, dst = stem.with_suffix(".f32"), stem.with_suffix(".out")
        for_test = []
        for gain in (.025, .10, .40):
            speech = shifted * gain
            (x + speech).astype("<f4").tofile(src)
            stats = subprocess.check_output([binary, "--samples", src, dst])
            data = np.loadtxt(io.BytesIO(stats), dtype=int)
            assert data.shape == (3000, 4)
            # Under 100 profiles the count increments identify every capture.
            count = data[:, 2]
            assert count.max() < 100 and np.all(np.diff(count) >= 0)
            accepted = np.flatnonzero(np.diff(count, prepend=0))
            assert len(accepted) == count[-1]
            overlap = 0
            for i in accepted:
                # A decision at i covers a transient in block i-12.
                # Same 50 ms proxy for both versions, not a voice classifier.
                window = speech[(i-13)*480:(i-8)*480]
                overlap += int(np.max(abs(window)) > .001)
            for_test.append((row["id"], gain, len(accepted), overlap, int(data[-1, 3])))
        return for_test

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        results = [r for group in pool.map(measure, files) for r in group]
    with (args.output / "overlap.csv").open("x", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(["id", "speech_peak", "accepted", "overlapping", "ready"])
        writer.writerows(results)
    for gain in (.025, .10, .40, None):
        subset = [r[2:] for r in results if gain is None or gain == r[1]]
        print("peak", gain or "all", "sessions", len(subset), "accepted / overlap / ready",
              np.sum(subset, axis=0))


if __name__ == "__main__":
    main()
