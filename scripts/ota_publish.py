#!/usr/bin/env python3
"""Publish an OTA build into the repo's ota/ tree.

beta channel  : keeps the most recent 3 builds under ota/beta/builds/<version>.bin
                plus ota/beta/versions.txt (newest first) for the on-device
                downgrade picker. Also refreshes bluetti-tab5.bin + latest.txt.
release channel: single latest only (ota/release/bluetti-tab5.bin + latest.txt);
                no builds/ or versions.txt.

Usage:
  python3 scripts/ota_publish.py --channel beta    --version 2026-12-15.101500 --bin build/bluetti-tab5.bin
  python3 scripts/ota_publish.py --channel release --version 2026-12-15.5      --bin build/bluetti-tab5.bin

Run from the repo root. Does NOT git add/commit/push - review, secret-scan, then push by hand.
"""
import argparse, os, shutil, sys

KEEP = 3  # recent builds retained on beta

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--channel", required=True, choices=["beta", "release"])
    ap.add_argument("--version", required=True, help='e.g. 2026-12-15.101500')
    ap.add_argument("--bin", required=True, help="path to the built bluetti-tab5.bin")
    a = ap.parse_args()

    if not os.path.isfile(a.bin):
        sys.exit(f"bin not found: {a.bin}")
    cdir = os.path.join("ota", a.channel)
    os.makedirs(cdir, exist_ok=True)

    # latest copy + latest.txt (both channels)
    shutil.copy2(a.bin, os.path.join(cdir, "bluetti-tab5.bin"))
    with open(os.path.join(cdir, "latest.txt"), "w") as f:
        f.write(a.version + "\n")

    if a.channel == "release":
        print(f"[release] published {a.version}  (latest-only)")
        return

    # --- beta: maintain builds/ + versions.txt, newest first, keep KEEP ---
    bdir = os.path.join(cdir, "builds")
    os.makedirs(bdir, exist_ok=True)
    shutil.copy2(a.bin, os.path.join(bdir, a.version + ".bin"))

    vfile = os.path.join(cdir, "versions.txt")
    vers = []
    if os.path.isfile(vfile):
        with open(vfile) as f:
            vers = [x.strip() for x in f if x.strip()]
    vers = [v for v in vers if v != a.version]
    vers.insert(0, a.version)          # newest first
    keep = vers[:KEEP]
    keepset = {v + ".bin" for v in keep}

    # Prune by scanning the directory, not just versions.txt. Earlier publishes left
    # orphaned bins behind (versions.txt only ever listed the recent KEEP, so the drop
    # list was empty and nothing got removed); that let builds/ grow to 1.3 GB. Deleting
    # every bin not in the keep set is self-healing: builds/ stays at KEEP no matter how
    # many strays exist.
    for n in sorted(os.listdir(bdir)):
        if n.endswith(".bin") and n not in keepset:
            os.remove(os.path.join(bdir, n))
            print(f"[beta] pruned {n[:-4]}")

    with open(vfile, "w") as f:
        f.write("\n".join(keep) + "\n")

    print(f"[beta] published {a.version}")
    print(f"[beta] builds/ + versions.txt now hold: {', '.join(keep)}")

if __name__ == "__main__":
    main()
