#!/usr/bin/env python3
# Merge bootloader + partition table + app into ONE flashable image for
# M5Burner / EasyLoader Packer (one-click installer), the Tab5 equivalent of
# the CoreS3 scripts/merge_bin.py.
#
# Usage (from an ESP-IDF terminal, after `idf.py build`):
#     python scripts/merge_bin.py
#
# Output: build/bluetti-tab5-merged.bin
# Flash it with M5Burner / EasyLoader Packer:  chip = esp32p4, offset = 0x0.
# (Offsets below match this project's flash args: bootloader @0x2000,
#  partition table @0x8000, app @0x10000 — ESP32-P4.)

import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BUILD = os.path.join(ROOT, "build")
OUT = os.path.join(BUILD, "bluetti-tab5-merged.bin")

PARTS = [
    ("0x2000", os.path.join(BUILD, "bootloader", "bootloader.bin")),
    ("0x8000", os.path.join(BUILD, "partition_table", "partition-table.bin")),
    ("0x10000", os.path.join(BUILD, "bluetti-tab5.bin")),
]

missing = [p for _, p in PARTS if not os.path.isfile(p)]
if missing:
    print("Build artifacts missing — run `idf.py build` first:")
    for m in missing:
        print("  ", m)
    sys.exit(1)

cmd = [
    sys.executable, "-m", "esptool", "--chip", "esp32p4", "merge_bin",
    "-o", OUT,
    "--flash_mode", "qio", "--flash_freq", "80m", "--flash_size", "16MB",
]
for off, path in PARTS:
    cmd += [off, path]

print("Running:", " ".join(cmd))
r = subprocess.run(cmd)
if r.returncode == 0:
    size = os.path.getsize(OUT)
    print("\nDone -> %s  (%.1f MB)" % (OUT, size / 1024 / 1024))
    print("Flash with M5Burner / EasyLoader Packer:  chip = esp32p4,  offset = 0x0")
else:
    print("\nmerge_bin failed. Make sure esptool >= 4.5 (esp32p4 support) is on PATH / in the IDF env.")
sys.exit(r.returncode)
