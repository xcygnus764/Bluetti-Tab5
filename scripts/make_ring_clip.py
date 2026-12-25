#!/usr/bin/env python3
"""main/siri_ring8.bin: what Siri is told so that a lost iPhone rings: a 15 s timer, by the machine
voice Mei (HTS Voice "Mei", CC BY 3.0), 8 kHz mu-law, as loud as siri_off8.bin."""
import numpy as np, pyopenjtalk
from scipy.signal import resample_poly
def dec(d):
    u = ~d; s = (((u & 15).astype(int) << 3) + 132) << ((u >> 4) & 7)
    return np.where(u & 128, 132 - s, s - 132)
ref = dec(np.frombuffer(open('main/siri_off8.bin', 'rb').read(), np.uint8)).astype(float)
x, sr = pyopenjtalk.tts('じゅうごびょうの、タイマーをセットして', speed=0.95)
x = resample_poly(x, 8000, sr)
n = np.flatnonzero(np.abs(x) > np.abs(x).max() * 0.02); x = x[n[0]:n[-1]]
x = x / np.sqrt((x ** 2).mean()) * np.sqrt((ref ** 2).mean())
x = np.clip(x, -30000, 30000).astype(int)
m = np.minimum(np.abs(x), 32635) + 132
e = np.floor(np.log2(m)).astype(int) - 7
b = ~(((x < 0) << 7) | (e << 4) | ((m >> (e + 3)) & 15)) & 255
y = dec(b.astype(np.uint8)); print(len(b) / 8000, 's, worst error', np.abs(y - x).max(), 'rms', np.sqrt((y.astype(float) ** 2).mean()))
open('main/siri_ring8.bin', 'wb').write(b.astype(np.uint8).tobytes())
