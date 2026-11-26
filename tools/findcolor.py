#!/usr/bin/env python3
"""Bounding box of pixels near a colour in PNG screenshots written by `mp`.

  findcolor.py R G B TOL file.png...
"""
import struct
import sys
import zlib


def load(path):
    d = open(path, 'rb').read()
    w, h = struct.unpack('>II', d[16:24])
    idat = b''
    i = 8
    while i < len(d):
        n = struct.unpack('>I', d[i:i + 4])[0]
        if d[i + 4:i + 8] == b'IDAT':
            idat += d[i + 8:i + 8 + n]
        i += 12 + n
    raw = zlib.decompress(idat)
    return w, h, [raw[y * (w * 3 + 1) + 1:(y + 1) * (w * 3 + 1)] for y in range(h)]


def main():
    r, g, b, tol = map(int, sys.argv[1:5])
    for path in sys.argv[5:]:
        w, h, rows = load(path)
        xs, ys = [], []
        for y in range(h):
            row = rows[y]
            for x in range(w):
                p = row[x * 3:x * 3 + 3]
                if abs(p[0] - r) <= tol and abs(p[1] - g) <= tol and abs(p[2] - b) <= tol:
                    xs.append(x)
                    ys.append(y)
        if xs:
            print(f"{path}: {len(xs)} px, x {min(xs)}-{max(xs)}, y {min(ys)}-{max(ys)}")
        else:
            print(f"{path}: none")


if __name__ == '__main__':
    sys.exit(main())
