# SPDX-License-Identifier: GPL-2.0-or-later
"""Train a binary activity detector on CC0 audio. Run beside extract.dll."""
import csv
import ctypes as ct
import hashlib
import os
from pathlib import Path
import wave
os.environ["OPENBLAS_NUM_THREADS"] = "1"
import numpy as np

RATE = 48000
N = RATE*3
RNG = np.random.default_rng(3029)

def load_clip(row, root=Path("data")):
    path = root / (row["id"]+".wav")
    if hashlib.sha256(path.read_bytes()).hexdigest() != row["sha256"]:
        raise ValueError(f"Recording digest mismatch: {path}")
    with wave.open(str(path)) as w:
        assert w.getnchannels() == 1 and w.getsampwidth() == 2
        raw = np.frombuffer(w.readframes(w.getnframes()), "<i2").astype(float)
        scale = w.getframerate()/RATE
        y = np.interp(np.arange(round(len(raw)/scale))*scale, np.arange(len(raw)), raw)
    return normalize(y)

def normalize(x):
    return x/max(1e-8, np.max(abs(x)))

def sample(x):
    # Short non-typing events are repeated to simulate bursts, not padded
    # with a long constant silence that would trivially identify their label.
    if len(x) < N:
        x = np.tile(np.pad(x,(0,int(RNG.uniform(.03,.20)*RATE))), N//len(x)+2)
    i = RNG.integers(0,len(x)-N+1)
    return normalize(x[i:i+N])

def simulate(mouse):
    # Independent synthetic devices: hard, thin mouse clicks vs. longer
    # switch resonances. No physical-key labels or input events.
    t = np.arange(1440)/RATE
    if mouse:
        freq, decay = RNG.uniform(4800,13000), RNG.uniform(650,2000)
    else:
        freq, decay = RNG.uniform(2100,5700), RNG.uniform(180,430)
    x = np.zeros(N)
    p = RNG.uniform(.02,.17)
    tone = RNG.uniform(.05,.95)
    while p < 2.85:
        for offset,gain in [(0,1), (RNG.uniform(.035,.105),RNG.uniform(.1,.75))]:
            i = int((p+offset)*RATE)
            h = np.sin(2*np.pi*freq*RNG.uniform(.9,1.1)*t)*np.exp(-decay*t)
            h += tone*RNG.normal(size=len(t))*np.exp(-t*RNG.uniform(700,1300))
            if not mouse:
                h += .45*np.sin(2*np.pi*RNG.uniform(220,1300)*t)*np.exp(-160*t)
            x[i:i+len(t)] += gain*RNG.uniform(.5,1)*h
        p += RNG.uniform(.10,.42 if mouse else .23)
    return normalize(x)

def applause(claps):
    # Single claps are common in the source data. Mix several people and
    # vary the striking rate to represent a noisy live audience.
    x = np.zeros(N)
    for _ in range(RNG.integers(1,6)):
        src = claps[RNG.integers(len(claps))]
        peak = np.argmax(abs(src))
        h = src[max(peak-480,0):peak+5500]
        speed = RNG.uniform(.13,.38)
        pos = RNG.uniform(.02,.38)
        while pos<2.8:
            i = int(RATE*pos)
            x[i:i+len(h)] += h*RNG.uniform(.2,1)
            pos += speed*RNG.uniform(.7,1.3)
    return normalize(x)

def make_examples(split):
    with open("clips.csv", encoding="utf8") as f:
        rows = [r for r in csv.DictReader(f) if r["split"] == split]
    clips = [(r["label"], load_clip(r)) for r in rows]
    speech = [x for kind,x in clips if kind == "Speech"]
    claps = [x for kind,x in clips if kind=="Clapping"]
    def augment(x, with_voice):
        y = x*10**RNG.uniform(-1.48,-.36)
        if with_voice:
            y = y + sample(speech[RNG.integers(len(speech))])*RNG.uniform(.16,.65)
        if RNG.random()<.6:
            y = y + RNG.uniform(.03,.25)*np.roll(y,RNG.integers(100,700))
        if RNG.random()<.4:
            y = .7*y + .3*np.roll(y,1)
        return y + RNG.normal(size=len(y))*10**RNG.uniform(-5,-3)
    for kind,x in clips:
        reps = 12 if kind=="typing" else 18 if kind=="mouse" else 5
        for i in range(reps if split=="train" else 3):
            source = sample(x)
            yield augment(source, i%2!=0 and kind!="Speech"), kind=="typing", source
    if split == "train":
        for i in range(360):
            mouse = i%3 != 0
            source = simulate(mouse)
            yield augment(source, i%2==0), not mouse, source
        for i in range(180):
            source = applause(claps)
            yield augment(source, i%3==0), False, source

def dataset(split):
    dll = ct.CDLL(str(Path("extract.dll").resolve()))
    matrix = np.ctypeslib.ndpointer(dtype=np.float32, flags="C_CONTIGUOUS")
    dll.extract.argtypes = [matrix, ct.c_int, matrix]
    dll.extract.restype = ct.c_int
    rows, labels = [], []
    clips = 0
    for audio, flag, source in make_examples(split):
        blocks = len(audio)//480
        buf = np.empty((blocks,24),np.float32)
        n = dll.extract(audio.astype(np.float32),blocks,buf)
        clips += 1
        if flag and split == "train" and n:
            # Ignore weakly labelled positives during pauses. Confirm at
            # least one nearby candidate in the isolated typing track.
            ref = np.empty_like(buf)
            count = dll.extract((source*.24).astype(np.float32),blocks,ref)
            if not count:
                continue
            buf = buf[:n][np.min(abs(buf[:n,0,None]-ref[:count,0]),axis=1) <= 12]
            n = len(buf)
        if n:
            # Cap the influence of dense recordings.
            rows.append(buf[np.linspace(0,n-1,min(n,18),dtype=int),1:])
            labels.extend([flag]*len(rows[-1]))
    x,y = np.vstack(rows).astype(float),np.array(labels,dtype=float)
    print(split, clips, "clips", len(y), "candidate groups", int(sum(y)), "positive",flush=True)
    return x,y

def header(path, mean, scale, parameters, tap=False):
    def array(name,a):
        values = ", ".join(f"{x:.8e}f" for x in a.flatten())
        return f"inline constexpr float {name}[] = {{\n    " + values.replace(", ", ",\n    ") + "\n};\n"
    w,b,v,c = parameters
    code = "// SPDX-License-Identifier: GPL-2.0-or-later\n// Generated by train.py from clips.csv and synthetic audio.\n"
    code += "#pragma once\nnamespace typing::model {\n"
    for name,tensor in zip(("center","scale","hidden","bias","output","intercept"),(mean,scale,w.T,b,v,c)):
        code += array(name,tensor)
    code += "} // namespace typing::model\n"
    if tap:
        code = code.replace("typing::model", "typing::tap_model").replace("train.py from clips.csv",
                            "train_taps.py from clips.csv, snacks.csv")
    path.write_text(code,encoding="ascii",newline="\n")

def train(x,y,val,target,path,tap=False):
    mean = x.mean(axis=0)
    scale = 1/np.maximum(x.std(axis=0),1e-4)
    x = np.clip((x-mean)*scale,-4,4)
    val = np.clip((val-mean)*scale,-4,4)
    rng = np.random.default_rng(901)
    p = [rng.normal(0,.20,(x.shape[1],16)),np.zeros(16),rng.normal(0,.20,16),np.zeros(1)]
    m,v = [[np.zeros_like(w) for w in p] for _ in range(2)]
    best,step = np.inf,0
    def balance(a):
        return np.where(a>0,.5/a.mean(),.5/(1-a.mean()))
    weights = balance(y)
    for epoch in range(1,61):
        for ids in np.array_split(rng.permutation(len(y)),max(1,len(y)//128)):
            step += 1
            w,b,u,c = p
            h = np.tanh(x[ids] @ w + b)
            residual = (1/(1+np.exp(-(h@u+c)))-y[ids])*weights[ids]/len(ids)
            dh = np.outer(residual,u)*(1-h*h)
            grads = [x[ids].T@dh+.001*w, dh.sum(axis=0), h.T@residual+.001*u, residual.sum()]
            for k,g in enumerate(grads):
                m[k] = .9*m[k]+.1*g
                v[k] = .999*v[k]+.001*g*g
                p[k] -= .004*(m[k]/(1-.9**step))/(np.sqrt(v[k]/(1-.999**step))+1e-8)
        score = np.tanh(val@p[0]+p[1])@p[2]+p[3]
        loss = (balance(target)*np.logaddexp(0,(1-2*target)*score)).mean()
        if loss<best:
            best,chosen=loss,epoch
            saved=[z.copy() for z in p]
        if epoch%10==0:
            print("epoch",epoch,"validation loss",round(loss,5))
    score = np.tanh(val@saved[0]+saved[1])@saved[2]+saved[3]
    print("selected epoch",chosen,"loss",best)
    for threshold in (-1,0,.5,1,1.5,2):
        print("threshold",threshold,"TPR/FPR",*[round(np.mean(score[target==a]>=threshold),4) for a in (1,0)])
    header(path,mean,scale,saved,tap)

if __name__=="__main__":
    import sys
    train(*dataset("train"), *dataset("valid"), Path(sys.argv[1]))
