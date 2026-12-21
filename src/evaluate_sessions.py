# SPDX-License-Identifier: GPL-2.0-or-later
"""Evaluate locked, independent FSD50K recordings. No microphone or OBS session."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
import io
from pathlib import Path
import subprocess
import threading

import numpy as np
from train import load_clip, RATE


def rows(name):
    with open(name, encoding="utf-8-sig") as f:
        return list(csv.DictReader(f))


def evaluate(root, output, binary, legacy=False, jobs=4, development=False):
    recordings = rows("holdout.csv" if development else "blind.csv")
    prior = rows("clips.csv") + rows("snacks.csv")
    if not development:
        prior += rows("holdout.csv")
    assert len(recordings) == (392 if development else 320)
    for field in ("id","sha256"):
        keys = {r[field] for r in recordings}
        assert len(keys)==len(recordings) and keys.isdisjoint(r[field] for r in prior)
    assert sum(r["label"]=="typing" for r in recordings)==(20 if development else 25)
    binary = binary.resolve()
    output.mkdir(exist_ok=False)
    parts = ("first", "seventy", "full")
    fields = ["id","label","original_s","clips","eligible_s",*parts,"before_repeat"]
    def measure(r):
        source = load_clip(r,root)*.24
        audio = np.resize(source,30*RATE).astype("<f4")
        prefix = output/str(threading.get_ident())
        path = prefix.with_suffix(".f32")
        audio.tofile(path)
        if legacy:
            raw = subprocess.check_output([binary,"--samples",path,prefix.with_suffix(".out")])
            stats = np.loadtxt(io.BytesIO(raw),dtype=int)
            assert stats.shape==(3000,4)
            selected = stats[stats[:,3]>0,0]
            first = int(selected[0]) if len(selected) else 0
            seventy = full = first
            clips = int(stats[-1,2])
            elapsed = int(stats[-1,1])
        else:
            raw = subprocess.check_output([binary,"--trial",path])
            first,seventy,full,clips,elapsed = map(int,raw.split())
            assert (not first or first>=800) and (not seventy or 0<first<=seventy)
            assert (not full or 0<seventy<=full) and 0<=clips<=100
        return dict(zip(fields, [r["id"],r["label"],round(len(source)/RATE,4),clips,
                                elapsed,first/100,seventy/100,full/100,
                                int(0<first*480<=len(source))], strict=True))

    log=[]
    with ThreadPoolExecutor(max_workers=jobs) as pool, (output/"results.csv").open("x",newline="") as f:
        w=csv.DictWriter(f,fieldnames=fields)
        w.writeheader()
        for item in pool.map(measure,recordings):
            log.append(item)
            w.writerow(item)
    for label in sorted({r["label"] for r in log})+["all_negative"]:
        subset=[r for r in log if (r["label"]!="typing" if label=="all_negative" else r["label"]==label)]
        n=len(subset)
        print(label,n,"clips>0",sum(r["clips"]>0 for r in subset),
              "ready/70/100",*[sum(r[k]>0 for r in subset) for k in parts],
              "before-repeat",sum(r["before_repeat"] for r in subset))
        if label=="typing":
            times=[r["first"] for r in subset if r["first"]]
            print("median among ready", np.median(times) if times else None,
                  "original >= 8 seconds",sum(r["original_s"]>=8 for r in subset))


if __name__=="__main__":
    p=argparse.ArgumentParser()
    p.add_argument("data",type=Path)
    p.add_argument("output",type=Path)
    p.add_argument("--binary",type=Path,default=Path("test.exe"))
    p.add_argument("--legacy",action="store_true",help="use unmodified 0.5.0 test.exe")
    p.add_argument("--development", action="store_true",help="use the earlier 392 development files")
    p.add_argument("--jobs",type=int,default=4)
    args=p.parse_args()
    evaluate(args.data,args.output,args.binary,args.legacy,args.jobs,args.development)
