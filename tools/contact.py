#!/usr/bin/env python3
"""Tile 256x224 PNG screenshots into one contact sheet.

  contact.py OUT.png COLS file.png...
"""
import struct
import sys
import zlib

sys.path.insert(0, __file__.rsplit('/', 1)[0])
from findcolor import load  # noqa: E402


def save(path, w, h, rows):
    raw = b''.join(b'\x00' + bytes(r) for r in rows)

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))


def main():
    out, cols, files = sys.argv[1], int(sys.argv[2]), sys.argv[3:]
    tw, th, gap = 256, 224, 4
    nrows = (len(files) + cols - 1) // cols
    W, H = cols * (tw + gap) - gap, nrows * (th + gap) - gap
    canvas = [bytearray(b'\x40\x40\x40' * W) for _ in range(H)]
    for i, path in enumerate(files):
        w, h, rows = load(path)
        ox, oy = (i % cols) * (tw + gap), (i // cols) * (th + gap)
        for y in range(min(h, th)):
            canvas[oy + y][ox * 3:(ox + min(w, tw)) * 3] = rows[y][:min(w, tw) * 3]
    save(out, W, H, canvas)


if __name__ == '__main__':
    main()
