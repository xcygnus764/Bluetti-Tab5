#!/usr/bin/env python3
"""main/wake_test.bin: "アイリス" by the machine voice Mei (HTS Voice "Mei", CC BY 3.0) at three
speeds / heights, 16 kHz mu-law, 1 s of silence before each and 0.6 s after: the wake word self-test."""
import numpy as np, pyopenjtalk
from scipy.signal import resample_poly
out = []
rng = np.random.default_rng(1)
for sp, ht in ((1.0, 0), (0.85, 2), (1.1, -5)):
    x, sr = pyopenjtalk.tts('アイリス', speed=sp, half_tone=ht)
    x = resample_poly(x, 1, sr // 16000) if sr % 16000 == 0 else resample_poly(x, 160, sr // 100)
    n = np.flatnonzero(np.abs(x) > np.abs(x).max() * 0.02)
    x = x[n[0]:n[-1]]
    x = x / np.abs(x).max() * 0.5
    x = np.concatenate([np.zeros(16000), x, np.zeros(9600)]) + rng.normal(0, 0.0005, len(x) + 25600)
    out.append(x)
    print(sp, ht, len(x))
x = np.clip(np.concatenate(out), -1, 1)
y = np.sign(x) * np.log1p(255 * np.abs(x)) / np.log(256)
b = np.round(y * 127).astype(np.int8)
open('main/wake_test.bin', 'wb').write(np.array([len(o) for o in out], '<i4').tobytes() + b.tobytes())
