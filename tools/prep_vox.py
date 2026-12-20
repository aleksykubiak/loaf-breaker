#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""RAJZEFIBER: the VOX's samples, as the site's VOX page makes them (app/site/vox.html): each WAV whole (or from START
for LENGTH seconds), mono, at -14 LUFS, cut in four equal PARTS, IMA ADPCM with a seek table (the decoder's state
every 512 samples) after each one's data, at the best rate that fits them all in the zone (22.05, 16, 14, 12, 11.025
or 8 kHz); a bank as the breaks' (brk_bank.h, slot.rsv bit 1), and the SysEx frames that write it into the VOX's zone
(zone 2: ui/main.c vx_sysex; vloop.c VX_ZB).
    python3 tools/prep_vox.py FILE.wav NAME[@BARS] [START [LENGTH]] [...] -o OUT.bin      the bank image
    python3 tools/prep_vox.py --frames FILE.wav NAME [START [LENGTH]] [...]       a host scenario that uploads it"""
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import prep_breaks as pb  # noqa: E402
import cu_frames as cf  # noqa: E402

RATES = (22050, 16000, 14000, 12000, 11025, 8000)
CHUNK = 512                                          # dsp/vox.h VOX_CHUNK
ZONE = 2
VX_ZB = 0x93000                                      # vloop.c: the VOX's zone
VX_CAP = 57 * 4096
SEEK = 2                                             # slot.rsv: a seek table follows the ADPCM
TEMPO = 4                                            # slot.rsv (17 Dec): break-like, at the tempo, its bars slot.bars
BARS = 0                                             # --bars N: every sample a loop of N bars (1, 2, 4); 0 samples


def encode(x):
    """IMA ADPCM (prep_breaks.py's) and its seek points: the state before every CHUNK-th sample, 4 bytes each"""
    pred, idx = 0, 0
    out = bytearray((len(x) + 1) // 2)
    seek = bytearray()
    for i, v in enumerate(x):
        if i % CHUNK == 0:
            seek += struct.pack("<hBB", pred, idx, 0)
        s = max(-32768, min(32767, int(round(v * 32767.0))))
        d, step, code = s - pred, pb.STEP[idx], 0
        diff = step >> 3
        if d < 0:
            code, d = 8, -d
        if d >= step:
            code |= 4; d -= step; diff += step
        if d >= step >> 1:
            code |= 2; d -= step >> 1; diff += step >> 1
        if d >= step >> 2:
            code |= 1; diff += step >> 2
        pred = max(-32768, min(32767, pred - diff if code & 8 else pred + diff))
        idx = max(0, min(88, idx + pb.ADJ[code & 7]))
        out[i >> 1] |= code << (4 * (i & 1))
    return bytes(out), bytes(seek)


def size_of(n):
    return ((n + 1) // 2 + 3) // 4 * 4 + 4 * ((n + CHUNK - 1) // CHUNK) + 4


def read(path, name, start=0.0, length=0.0):
    x, rate = pb.read_wav(path)
    a = int(round(start * rate))
    b = len(x) if length <= 0 else min(len(x), a + int(round(length * rate)))
    bars = None
    if "@" in name:                      # (20 Dec: NAME@BARS, that sample's own bars, 1 2 4; 0 a sample)
        name, bars = name.split("@", 1)
        bars = int(bars)
    return {"name": name.upper()[:12], "x": list(x[a:b]), "rate": rate, "bars": bars}


def pick_rate(srcs):
    for r in RATES:
        if 16 + 168 * len(srcs) + sum(size_of(int(len(s["x"]) * r / s["rate"])) for s in srcs) <= VX_CAP:
            return r
    raise SystemExit("too long for the VOX's zone even at 8 kHz")


def make(s, rate, loud=-14.0):
    y = pb.resample(s["x"], s["rate"], rate) if s["rate"] != rate else list(s["x"])
    n = len(y)
    fade = min(64, n // 8)
    for i in range(fade):
        y[i] *= i / fade
        y[n - 1 - i] *= i / fade
    if max(abs(v) for v in y) > 1e-4:
        y, _, _ = pb.level(y, rate, loud)
    data, seek = encode(y)
    return {"name": s["name"], "rate": rate, "len": n, "data": data, "seek": seek, "slices": [n * k // 4 for k in range(4)]}


def build(srcs):
    if not 1 <= len(srcs) <= 8:
        raise SystemExit("one to eight samples")
    rate = pick_rate(srcs)
    loops = [make(s, rate) for s in srcs]
    table, data = bytearray(), bytearray()
    off = 16 + 168 * len(loops)
    for k, s in enumerate(loops):
        data += b"\0" * ((-len(data)) % 4)
        sl = s["slices"] + [s["len"]] * (pb.BANK_SLICES + 1 - len(s["slices"]))
        nb = srcs[k]["bars"] if srcs[k].get("bars") is not None else BARS
        bpm = round(100 * 240 * nb * rate / s["len"]) if nb else 12000
        table += struct.pack(pb.SLOT_FMT, s["name"].encode("ascii", "replace"), max(4000, min(30000, bpm)), rate,
                             s["len"], off + len(data), len(s["data"]), nb or 1, 4, SEEK | (TEMPO if nb else 0), *sl)
        data += s["data"]
        data += b"\0" * ((-len(data)) % 4)
        data += s["seek"]
    body = bytes(table + data)
    img = struct.pack(pb.HDR_FMT, pb.BANK_MAGIC, pb.BANK_VERSION, len(loops), len(body), zlib.crc32(body)) + body
    b = bytearray(img)                               # (no "AT" at an XDATA sector's 0xF06: cu_frames.at_fix's way)
    for s in range(VX_ZB, VX_ZB + len(b), 4096):
        o = s + 0xF06 - VX_ZB
        if (s < cf.DATA_LO or s >= cf.DATA_HI) and b[o:o + 2] == b"AT":
            b[o] = 0x40
    struct.pack_into("<I", b, 12, zlib.crc32(b[16:]))
    print(f"prep_vox: {len(loops)} at {rate} Hz, {len(b)} of {VX_CAP} B", file=sys.stderr)
    return bytes(b)


def specs(a):
    out, i = [], 0
    while i < len(a):
        w, name = a[i], a[i + 1]
        i += 2
        nums = []
        while i < len(a) and len(nums) < 2 and not a[i].lower().endswith(".wav"):
            nums.append(float(a[i]))
            i += 1
        out.append(read(w, name, *nums))
    return out


if __name__ == "__main__":
    a = sys.argv[1:]
    if a[:1] == ["--bars"]:
        BARS = int(a[1])
        if BARS not in (1, 2, 4):
            raise SystemExit("--bars: 1, 2 or 4")
        a = a[2:]
    if a[:1] == ["--frames"] and a[1:2] == ["--bars"]:
        a = ["--bars", a[2], "--frames"] + a[3:]
        BARS = int(a[1])
        a = a[2:]
    if a[:1] == ["--frames"]:
        img = build(specs(a[1:]))
        print(f"# generated by tools/prep_vox.py ({len(img)} B) into the VOX's zone")
        for kind, f in cf.frames(img, ZONE):
            print(f"sysex {cf.hexs(f)}")
            print("wait 20" if kind == "data" else "wait 200")
        raise SystemExit
    if "-o" not in a:
        raise SystemExit(__doc__)
    o = a.index("-o")
    Path(a[o + 1]).write_bytes(build(specs(a[:o] + a[o + 2:])))
