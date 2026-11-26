#!/usr/bin/env python3
"""Inspect memory dumps written by `mp --dump=N`.

  memdump.py oam DUMP           visible sprites (from PPU OAM)
  memdump.py ram DUMP ADDR [N]  hex bytes of WRAM (ADDR in hex, e.g. 04DC)
  memdump.py diff A B [LIMIT]   WRAM bytes that differ between two dumps
"""
import sys

WRAM, VRAM, CGRAM, OAM, HIOAM = 0x00000, 0x20000, 0x30000, 0x30200, 0x30400


def oam(d):
    for i in range(128):
        lo = d[OAM + i * 4: OAM + i * 4 + 4]
        hi = (d[HIOAM + i // 4] >> ((i % 4) * 2)) & 3
        x = lo[0] | ((hi & 1) << 8)
        if x >= 256:
            x -= 512
        y, tile, attr = lo[1], lo[2], lo[3]
        if y >= 224:
            continue
        print(f"#{i:3d} x={x:4d} y={y:3d} tile={tile | ((attr & 1) << 8):03X} pal={(attr >> 1) & 7} "
              f"prio={(attr >> 4) & 3} flip={'h' if attr & 0x40 else '-'}{'v' if attr & 0x80 else '-'} "
              f"{'large' if hi & 2 else 'small'}")


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    cmd = sys.argv[1]
    d = open(sys.argv[2], 'rb').read()
    if cmd == 'oam':
        oam(d)
    elif cmd == 'ram':
        a = int(sys.argv[3], 16) & 0x1FFFF
        n = int(sys.argv[4], 0) if len(sys.argv) > 4 else 16
        for off in range(0, n, 16):
            row = d[WRAM + a + off: WRAM + a + min(off + 16, n)]
            print(f"{0x7E0000 + a + off:06X}: " + ' '.join(f"{b:02X}" for b in row))
    elif cmd == 'diff':
        e = open(sys.argv[3], 'rb').read()
        limit = int(sys.argv[4]) if len(sys.argv) > 4 else 64
        n = 0
        for i in range(0x20000):
            if d[i] != e[i]:
                if n < limit:
                    print(f"{0x7E0000 + i:06X}: {d[i]:02X} -> {e[i]:02X}")
                n += 1
        print(f"{n} bytes differ")
    return 0


if __name__ == '__main__':
    sys.exit(main())
