# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare matching binaries on identical clips without saving input labels in OBS."""
import argparse
import csv
from pathlib import Path
import subprocess
import wave
from train import np, RATE, normalize, load_clip

def read_wav(filename):
    with wave.open(str(filename)) as w:
        assert w.getsampwidth() == 2 and w.getnchannels() == 1
        x = np.frombuffer(w.readframes(w.getnframes()), '<i2') / 32768.
        return np.interp(np.arange(round(len(x)*RATE/w.getframerate())) *
                         w.getframerate()/RATE, np.arange(len(x)), x)

def recordings(args):
    if args.esc:
        with (args.esc/'esc50.csv').open(encoding='utf8') as f:
            for row in csv.DictReader(f):
                if (int(row['fold']) >= 4) != (args.split == "test"): continue
                labels = {"keyboard_typing":"typing","clapping":"Clapping",
                          "mouse_click":"mouse","coughing":"Cough"}
                if row['category'] in labels:
                    yield labels[row['category']],read_wav(args.esc/Path(row['filename']).name)
    else:
        with open("clips.csv",encoding="utf8") as f:
            for row in csv.DictReader(f):
                if row["split"] == args.split:
                    yield row["label"],load_clip(row)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--split",choices=("valid","test"),default="valid")
    ap.add_argument("--esc",type=Path)
    ap.add_argument("binaries",type=Path,nargs="+")
    args=ap.parse_args()
    labels=[]
    n=5*RATE
    voice=normalize(read_wav('heami.wav'))[:n]*.52
    with open('evaluation.f32','wb') as f:
        def add(label,a):
            labels.append(label)
            a.astype('<f4').tofile(f)
        for label,x in recordings(args):
            x=normalize(x)*.24
            x=np.pad(x[:n],(0,max(0,n-len(x))))
            add(label,x)
            if label=="typing":
                add("typing+TTS",x+voice)
                add("quiet+TTS",x*.25+voice)
        add("TTS",voice)
    for exe in args.binaries:
        report=subprocess.check_output([str(exe.resolve()),"--detect","evaluation.f32"],text=True)
        data=np.array([list(map(int,row.split())) for row in report.splitlines()])
        assert data.shape==(len(labels),5)
        print(exe, "clips triggered at sensitivity 1..5 and mean active time at 3")
        for label in dict.fromkeys(labels):
            part=data[np.array(labels)==label]
            print(f"{label:17} n={len(part):2d}",(part>0).sum(axis=0),round(part[:,2].mean()/500,3))

if __name__=="__main__":
    main()
