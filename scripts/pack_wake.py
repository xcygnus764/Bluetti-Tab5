#!/usr/bin/env python3
"""Pack an ESP-SR WakeNet10 model (ESP32-P4 build, *_p2) for main/bluetti_wake.cpp:
  pack_wake.py <model dir, e.g. .../wakenet_model/wn10_ja_airisu> <words shown> <out.bin>
64 bytes "DPW1", size, crc32, name, words; then the pack that srmodel_load() reads, the
network at a multiple of 16."""
import os, struct, sys, zlib
d, words, out = sys.argv[1:]
name = os.path.basename(d.rstrip('/')).encode()
rd = lambda f: open(os.path.join(d, f), 'rb').read()
files = [(b'wn10_data', rd('wn10_data_p2')), (b'_MODEL_INFO_', rd('_MODEL_INFO_p2'))]
pos = (4 + 36 + 40 * len(files) + 15) // 16 * 16
head, body = struct.pack('<I32sI', 1, name, len(files)), b''
for f, b in files:
    head += struct.pack('<32sII', f, pos + len(body), len(b))
    body += b + b'\0' * (-len(b) % 16)
p = head.ljust(pos, b'\0') + body
w = words.encode()
assert len(name) < 24 and len(w) < 28
open(out, 'wb').write(struct.pack('<4sII24s28s', b'DPW1', len(p), zlib.crc32(p), name, w) + p)
print(name.decode(), words, len(p) + 64)
