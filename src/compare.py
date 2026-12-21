# SPDX-License-Identifier: GPL-2.0-or-later
"""Run from the build folder with a mono 16-bit heami.wav and NumPy."""
import subprocess
import wave
import numpy as np

rate = 48000
with wave.open("heami.wav") as w:
    assert w.getnchannels() == 1 and w.getsampwidth() == 2
    src = np.frombuffer(w.readframes(w.getnframes()), '<i2').astype(float)
    voice = np.interp(np.arange(0, len(src), w.getframerate()/rate), np.arange(len(src)), src)
voice *= .52/max(abs(voice))
voice = np.pad(voice, (rate*2, rate*2))
# Simulate a second, unrelated keyboard with filtered noise, impact and key-up.
rng = np.random.default_rng(220)
noise = np.zeros_like(voice)
time = .20
while time < len(voice)/rate - .25:
    for delay, gain in [(0.,1.), (.056,.46)]:
        t = np.arange(3360)/rate
        h = np.zeros_like(t)
        for freq, decay, level in [(230,69,.38),(770,177,.66),(2470,360,.8),(4850,470,.35)]:
            h += level*np.sin(2*np.pi*t*freq*rng.uniform(.86,1.14))*np.exp(-t*decay)
        h += rng.normal(size=len(t)) * np.exp(-t*560)
        i = int(rate*(time+delay))
        noise[i:i+len(t)] += gain*rng.uniform(.09,.21)*h/max(abs(h))
    time += rng.uniform(.10,.215) if rng.random() < .90 else .48

AUTO, ALWAYS, SILENT = 0, 1, 2
volume = 10**(-30/20)

def run(x, mode=SILENT, gate=1, soften=1):
    np.pad(x, (0,1440)).astype('<f4').tofile('probe.f32')
    subprocess.run(['./test.exe','probe.f32','result.f32',str(volume),str(gate),str(soften),str(mode)],check=True)
    out = np.fromfile('result.f32','<f4').astype(float)
    assert np.isfinite(out).all() and len(out) == len(x)+1440
    return out[1440:]

def db(x):
    return 10*np.log10(max(np.mean(x*x),1e-15))

def save(name,x):
    with wave.open(name+'.wav','wb') as w:
        w.setparams((1,2,rate,0,'NONE','NONE'))
        w.writeframes((np.clip(x,-1,1)*32767).astype('<i2').tobytes())

mixed = voice + noise
baseline = run(mixed, soften=0)
plain = run(voice, soften=0)
clean = run(voice)
filtered = run(mixed)
replaced = run(mixed, ALWAYS)
keys = run(noise)
control = run(np.zeros_like(voice), ALWAYS)
assert max(abs(replaced-filtered-control)) < 1e-6
assert np.array_equal(run(voice, AUTO), clean)
active = slice(rate*2,len(voice)-rate*2)
r = np.fft.irfft(np.fft.rfft(clean)*np.fft.rfft(voice).conj(), n=len(voice))
lag = int(np.argmax(r))
if lag > len(r)//2: lag -= len(r)
print('residual delay(samples)', lag, 'aligned speech corr',np.corrcoef(voice,clean)[0,1])
print('speech RMS change',db(clean)-db(voice),'dB, clicks only RMS change',db(keys)-db(noise))
print('during speech input vs reference error',db(noise[active]), 'dBFS, filtered vs reference error',db((filtered-voice)[active]), 'dBFS')
print('mixed output vs filtered clean speech difference dBFS',db((filtered-clean)[active]))
print('peaks',*(round(max(abs(x)),3) for x in (voice,noise,clean,filtered,replaced)))
assert abs(lag) <= 4 and np.corrcoef(voice,clean)[0,1] > .8
assert db(keys) < db(noise)-10

def projection(y):
    x = noise[active]
    return 20*np.log10(max(abs(x @ y[active]) / (x@x),1e-8))
print('click projection relative to injected clicks dB',projection(filtered-clean))
print('speech-only diff',db((clean-voice)[active]), 'dBFS')
print('without impact filter, click projection dB',projection(baseline-plain))
print('mixed vs clean reference corr',np.corrcoef(voice,filtered)[0,1])
assert projection(filtered-clean) < projection(baseline-plain)

# Two separate runs with a short room reflection. One overlaps the TTS.
speech = np.pad(voice, (round(2.5*rate),0))
typing = np.zeros_like(speech)
intervals = [(1.5,3.5),(7.5,10.5)]
for start,stop in intervals:
    n = round((stop-start)*rate)
    typing[round(start*rate):round(start*rate)+n] = noise[:n]
typing += .24 * np.roll(typing, 389) + .15 * np.roll(typing, 571)
source = speech + typing
quiet = run(source)
auto = run(source, AUTO)
always = run(source, ALWAYS)
save("01-input", source)
save("02-auto", auto)
save("03-always", always)
save("04-silent", quiet)
diff = np.abs(auto-quiet)
allowed = np.zeros(len(diff), dtype=bool)
for start,stop in intervals:
    i,j = round(rate*start),round(rate*stop)
    allowed[i:j+rate] = True
    events = np.flatnonzero(diff[i:j+rate] > .0001)
    assert len(events) and 0 < events[0] < j-i
    print(f"auto output in {start}..{stop}s, first {start+events[0]/rate:.3f}, last {start+events[-1]/rate:.3f}")
assert np.max(diff[~allowed]) == 0
assert np.max(abs(always[:rate]-quiet[:rate])) > .01
print("PASS: speech-only, pause, typing, simultaneous speech and typing, independent synthesis")
