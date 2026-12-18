#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""RAJZEFIBER: a USB stick's image (FAT16, short names) for the host simulator's "usbdrive FILE" (tests/usb_stick.sh).
    python3 tools/make_stick.py OUT.img NAME=SRC [DIR/NAME=SRC ...]      NAME 8.3, upper case; one folder level"""
import struct
import sys

SEC, SPC, RES, NFAT, ROOTN, TOTAL = 512, 4, 1, 2, 512, 32768
CL = SEC * SPC


def main(out, items):
    nclus = (TOTAL - RES - ROOTN * 32 // SEC) // SPC
    fatsz = (2 * (nclus + 2) + SEC - 1) // SEC
    root_at = RES + NFAT * fatsz
    data_at = root_at + ROOTN * 32 // SEC
    img = bytearray(TOTAL * SEC)
    bpb = struct.pack("<3s8sHBHBHHBHHHII", b"\xEB\x3C\x90", b"RAJZEFIB", SEC, SPC, RES, NFAT, ROOTN, TOTAL, 0xF8,
                      fatsz, 32, 64, 0, 0)
    bpb += struct.pack("<BBBI11s8s", 0x80, 0, 0x29, 0x12345678, b"RAJZEFIBER ", b"FAT16   ")
    img[:len(bpb)] = bpb
    img[510:512] = b"\x55\xAA"
    fat = [0xFFF8, 0xFFFF]
    nxt = [2]

    def alloc(nbytes):
        n = max(1, (nbytes + CL - 1) // CL)
        first = nxt[0]
        for i in range(n):
            fat.append(first + i + 1 if i < n - 1 else 0xFFFF)
        nxt[0] += n
        return first

    def at(c):
        return (data_at + (c - 2) * SPC) * SEC

    def ent(name, attr, clus, size):
        base, _, ext = name.partition(".")
        return struct.pack("<8s3sB10xHHHI", base.ljust(8).encode(), ext.ljust(3).encode(), attr, 0, 0x5A21, clus, size)

    root, dirs = [], {}
    for it in items:
        path, src = it.split("=", 1)
        data = open(src, "rb").read()
        c = alloc(len(data))
        img[at(c):at(c) + len(data)] = data
        if "/" in path:
            d, n = path.split("/", 1)
            dirs.setdefault(d, []).append(ent(n, 0x20, c, len(data)))
        else:
            root.append(ent(path, 0x20, c, len(data)))
    for d, es in dirs.items():
        c = alloc(32 * (len(es) + 2))
        body = ent(".", 0x10, c, 0)[:0] + struct.pack("<8s3sB10xHHHI", b".       ", b"   ", 0x10, 0, 0x5A21, c, 0)
        body += struct.pack("<8s3sB10xHHHI", b"..      ", b"   ", 0x10, 0, 0x5A21, 0, 0)
        body += b"".join(es)
        img[at(c):at(c) + len(body)] = body
        root.append(ent(d, 0x10, c, 0))
    r = b"".join(root)
    img[root_at * SEC:root_at * SEC + len(r)] = r
    f = b"".join(struct.pack("<H", v) for v in fat)
    for k in range(NFAT):
        o = (RES + k * fatsz) * SEC
        img[o:o + len(f)] = f
    open(out, "wb").write(img)


if __name__ == "__main__":
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    main(sys.argv[1], sys.argv[2:])
