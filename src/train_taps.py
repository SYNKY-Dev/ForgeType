# SPDX-License-Identifier: GPL-2.0-or-later
"""Train the binary fragment model. Run tap_extract.cmd first. CPU, NumPy."""
import csv
import ctypes as ct
from pathlib import Path
import sys
import train
import numpy as np

rng = np.random.default_rng(608)
extract = ct.CDLL(str(Path("tap_extract.dll").resolve())).extract_taps
matrix = np.ctypeslib.ndpointer(dtype=np.float32, flags="C_CONTIGUOUS")
extract.argtypes = [matrix, ct.c_int, matrix]
extract.restype = ct.c_int


def dataset(split, root):
    with open("clips.csv", encoding="utf-8-sig") as f:
        rows = [r for r in csv.DictReader(f) if r["split"] == split]
    # Exclude foley, error sounds and mixed clicks from positive labels.
    rows = [r for r in rows if r["id"] not in ("91263", "91264", "379076")]
    with open("snacks.csv", encoding="utf-8-sig") as f:
        snack = list(csv.DictReader(f))
    rows += snack[:32] if split == "train" else snack[32:]
    vectors, labels = [], []

    def add(y, positive, limit):
        ms = len(y)//48
        output = np.empty((ms,32), np.float32)
        n = extract(y.astype(np.float32), ms, output)
        if not n:
            return
        f = output[:n]
        # Weak clip labels. Ignore flat noise between actual attacks.
        f = f[(f[:, 1] < f[:, 9] + .25) & (f[:, 5] < f[:, 9] + .35)]
        if not len(f):
            return
        chosen = rng.choice(len(f), min(len(f), limit), replace=False)
        vectors.append(f[chosen])
        labels.extend([int(positive)]*len(chosen))

    for row in rows:
        x = train.load_clip(row, root)
        positive = row["label"] == "typing"
        add(.24*x, positive, 70)
        if split == "train":
            for _ in range(4 if positive or row["label"] == "mouse" else 1):
                # Varied mic response, level, room reflection and broadband noise.
                y = x * rng.uniform(.03,.55)
                y = y + np.roll(y, 1)*rng.uniform(-.25,.8)
                y = y + np.roll(y, rng.integers(100,690))*rng.uniform(.02,.23)
                add(y + rng.normal(0,10**rng.uniform(-5,-3),len(y)), positive, 48)
    if split == "train":
        for i in range(180):
            add(train.simulate(i%2 == 0)*.24, i%2 != 0, 15)
        t = np.arange(1440)/48000
        for _ in range(18):
            hits = [np.sin(2*np.pi*rng.uniform(2000,5600)*t)*np.exp(-rng.uniform(180,380)*t)
                    for _ in range(12)]
            add(np.concatenate([np.pad(h,(1700,1900)) for h in hits])*.18, True, 12)
    print(split,len(rows),"real files",len(labels),"fragments",sum(labels),"positive",flush=True)
    return np.vstack(vectors).astype(float), np.array(labels,dtype=float)


if __name__ == "__main__":
    root = Path(sys.argv[1]) if len(sys.argv)>1 else Path("data")
    train.train(*dataset("train",root), *dataset("valid",root), Path("tap_weights.hpp"), tap=True)
