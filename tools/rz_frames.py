#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""RAJZEFIBER's one bank (20 Dec 2026): a sample added over SysEx (zone 2), as its phone app adds it (app/site/rz.html).
Each sample: BEGIN {its slot}, DATA {offset, bytes} (its ADPCM from 0, then its seek table, 4-byte aligned), COMMIT
{target: 0 the bank, 1 A, 2 B, 3 both}. A host scenario's lines:
    python3 tools/rz_frames.py [--rate HZ] [--target T] FILE.wav NAME[@BARS] [START [LENGTH]] [...]"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import prep_breaks as pb  # noqa: E402
import prep_vox as pv  # noqa: E402
import cu_frames as cf  # noqa: E402

ZONE = 2 << 4
CHUNK = 512                                          # (a frame's bytes: 516 unpacked, under the FM-1's 612)


def slot_of(s, bars):
    sl = s["slices"] + [s["len"]] * (pb.BANK_SLICES + 1 - len(s["slices"]))
    bpm = round(100 * 240 * bars * s["rate"] / s["len"]) if bars else 12000
    return struct.pack(pb.SLOT_FMT, s["name"].encode("ascii", "replace"), max(4000, min(30000, bpm)), s["rate"],
                       s["len"], 0, len(s["data"]), bars or 1, 4, pv.SEEK | (pv.TEMPO if bars else 0), *sl)


def frames(src, rate, target):
    s = pv.make(src, rate)
    body = s["data"] + b"\0" * ((-len(s["data"])) % 4) + s["seek"]
    yield "begin", cf.frame(ZONE | 2, slot_of(s, src["bars"]))
    for off in range(0, len(body), CHUNK):
        yield "data", cf.frame(ZONE | 3, off.to_bytes(4, "little") + body[off:off + CHUNK])
    yield "commit", cf.frame(ZONE | 4, bytes([target]))


if __name__ == "__main__":
    a, rate, target = sys.argv[1:], 22050, 0
    while a[:1] in (["--rate"], ["--target"]):
        if a[0] == "--rate":
            rate = int(a[1])
        else:
            target = int(a[1])
        a = a[2:]
    if not a:
        raise SystemExit(__doc__)
    for src in pv.specs(a):
        print(f"# {src['name']} at {rate} Hz (tools/rz_frames.py)")
        for kind, f in frames(src, rate, target):
            print(f"sysex {cf.hexs(f)}")
            print("wait 20" if kind == "data" else "wait 200")
