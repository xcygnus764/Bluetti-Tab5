#!/usr/bin/env python3
"""Collect the Display Plus 1-minute records over Wi-Fi.

Copies every day's CSV from the Tab5 into a local folder laid out like the SD
card (DATA/YYYY/MM/YYYYMMDD.CSV). Each run fetches only what was added since
the last run, so it can be run as often as you like (e.g. from a scheduler).

    python collect.py                      # http://bluetti.local -> ./DATA
    python collect.py 192.168.1.23 D:\\bluetti

Needs Python 3 only (no extra packages).
"""
import json
import os
import sys
import urllib.request

host = sys.argv[1] if len(sys.argv) > 1 else "bluetti.local"
base = "http://" + host
dest = sys.argv[2] if len(sys.argv) > 2 else "."


def get(path):
    with urllib.request.urlopen(base + path, timeout=60) as r:
        return r.read(), r.headers


info = json.loads(get("/api/info")[0])
print("Tab5", info["version"], "-", ", ".join(f"{u['n']}:{u['name'] or u['model']}" for u in info["units"]))
days = json.loads(get("/api/days")[0])["days"]
for day in days:
    d, size = day["d"], day["size"]
    folder = os.path.join(dest, "DATA", d[:4], d[4:6])
    os.makedirs(folder, exist_ok=True)
    path = os.path.join(folder, d + ".CSV")
    have = os.path.getsize(path) if os.path.exists(path) else 0
    if have > size:  # the Tab5 file is shorter than ours: fetch it again
        have = 0
    if have == size:
        continue
    data, _ = get(f"/api/csv?d={d}&from={have}")
    with open(path, "ab" if have else "wb") as f:
        f.write(data)
    print(f"{d}: +{len(data)} bytes")
print("done:", len(days), "days")
