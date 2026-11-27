#!/usr/bin/env python3
"""Crop and scale a screenshot (nearest neighbour), for inspecting UI details.

  crop.py IN.png OUT.png X Y W H SCALE
"""
import sys

sys.path.insert(0, __file__.rsplit('/', 1)[0])
from findcolor import load  # noqa: E402
from contact import save  # noqa: E402


def main():
    src, out = sys.argv[1], sys.argv[2]
    x0, y0, w, h, s = map(int, sys.argv[3:8])
    _, _, rows = load(src)
    res = []
    for y in range(h * s):
        row = rows[y0 + y // s]
        line = bytearray()
        for x in range(w * s):
            p = (x0 + x // s) * 3
            line += row[p:p + 3]
        res.append(line)
    save(out, w * s, h * s, res)


if __name__ == '__main__':
    main()
