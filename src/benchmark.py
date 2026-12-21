# SPDX-License-Identifier: GPL-2.0-or-later
"""Evaluate the session detector with a local subset of ESC-50. No downloads."""
import csv
import subprocess
import sys
import wave
from pathlib import Path
import numpy as np

root = Path(sys.argv[1])
folds = set(sys.argv[2:])
categories = ["keyboard_typing", "mouse_click", "clapping", "coughing"]
with (root/"esc50.csv").open(encoding="utf-8") as f:
    rows = [r for r in csv.DictReader(f) if r["category"] in categories
            and (not folds or r["fold"] in folds)]

def read(file):
    with wave.open(str(file)) as w:
        assert w.getsampwidth() == 2 and w.getnchannels() == 1
        x = np.frombuffer(w.readframes(w.getnframes()), '<i2') / 32768.
        return np.interp(np.arange(round(len(x)*48000/w.getframerate())) *
                         w.getframerate()/48000, np.arange(len(x)), x)

speech = read('heami.wav')[:240000]
speech *= .52 / np.max(abs(speech))
labels = []
# Measure suppression before mixing in any synthetic sound.
def suppress(x):
    np.pad(x,(0,1440)).astype('<f4').tofile("probe.f32")
    subprocess.run(["./test.exe", "probe.f32", "result.f32", "0", "1", "1", "2"],
                   stdout=subprocess.DEVNULL, check=True)
    out = np.fromfile("result.f32", "<f4")[1440:].astype(float)
    assert len(x) == len(out) and np.isfinite(out).all()
    return out

attenuation = []
correlation = []
with open("benchmark.f32", "wb") as f:
    def emit(label,x):
        assert len(x) == 240000 and np.isfinite(x).all()
        labels.append(label)
        x.astype('<f4').tofile(f)
    for r in rows:
        filename = Path(r["filename"]).name
        x = read(root/filename)
        x *= .24 / np.max(abs(x))
        emit(r["category"], x)
        if r["category"] == categories[0]:
            y = suppress(x)
            attenuation.append(10*np.log10(max(1e-12, np.mean(y*y)/np.mean(x*x))))
            correlation.append(np.corrcoef(speech, suppress(x+speech))[0,1])
            emit("keyboard+TTS", x + speech)
            emit("quiet keyboard+TTS", x*.25 + speech)
    emit("TTS",speech)
report = subprocess.check_output(["./test.exe", "--detect", "benchmark.f32"], text=True)
data = np.array([list(map(int,row.split())) for row in report.splitlines()])
assert data.shape == (len(labels),5)
if attenuation:
    print("Keyboard only RMS change dB (min, median, max)",np.percentile(attenuation,[0,50,100]))
    print("TTS+keyboard after suppression vs original TTS corr (min, median, max)",
          np.percentile(correlation,[0,50,100]))
print("Clips activated at least once at sensitivity 1..5, mean active fraction at 3")
for name in dict.fromkeys(labels):
    part = data[np.array(labels)==name]
    print(f"{name:20s} n={len(part):2d}",(part>0).sum(axis=0),round(part[:,2].mean()/500,3))
