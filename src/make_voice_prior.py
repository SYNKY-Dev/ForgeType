# SPDX-License-Identifier: GPL-2.0-or-later
"""Prepare shuffled short speech-power examples, using synthetic training speech only.
No keyboard recording or benchmark sentence is used. The generated header ships
with the source, so Python and the speech synthesizer aren't needed to build.
"""
import argparse, subprocess
from pathlib import Path
import numpy as np
p=argparse.ArgumentParser()
p.add_argument('voice',type=Path)
p.add_argument('--ffmpeg',default='ffmpeg')
args=p.parse_args()
b=subprocess.check_output([args.ffmpeg,'-nostdin','-v','error','-i',str(args.voice),'-ac','1','-ar','48000','-f','f32le','-'])
x=np.frombuffer(b,'<f4')
x=x*(.063/np.sqrt(np.mean(x*x)))
frames=np.lib.stride_tricks.sliding_window_view(x,960)[::480]
z=np.fft.rfft(frames*np.sin(np.pi*np.arange(960)/960),n=1024)
edges=np.rint((np.geomspace(1,28,49)-1)*512/27).astype(int)
edges[-1]=513
bands=np.add.reduceat(abs(z)**2,edges[:-1],axis=1)/np.diff(edges)
eligible=np.flatnonzero((np.mean(frames**2,axis=1)>.00008))[2:-2]
ids=np.random.default_rng(126).choice(eligible,512,replace=False)
power=bands[ids[:,None]+np.array([-1,0,1])]
quantized=np.rint(16*np.log10(power+1.e-10)+160).clip(0,255).astype('u1')
with Path(__file__).with_name('voice_prior.hpp').open('w',encoding='utf8',newline='\n') as f:
 f.write('// SPDX-License-Identifier: GPL-2.0-or-later\n// Quantized short spectral power examples from synthetic training speech.\n#pragma once\nnamespace typing::local {\n')
 f.write('inline constexpr int edges[]={'+','.join(map(str,edges))+'};\n')
 f.write('inline constexpr unsigned char examples[512][144]={\n')
 for row in quantized.reshape(512,144):f.write('{'+','.join(map(str,row))+'},\n')
 f.write('};\n}\n')
