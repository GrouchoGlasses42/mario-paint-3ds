#!/usr/bin/env python3
"""Draws the home-menu art for the CIA (original artwork, no game assets):
res/3ds/icon.png (48x48), res/3ds/banner.png (256x128), res/3ds/banner.wav.
Standard library only. Run from the repository root."""
import math, os, struct, wave, zlib

OUT = "res/3ds"

def png(path, w, h, px):
    raw = b"".join(b"\0" + bytes(c for p in px[y * w:(y + 1) * w] for c in p) for y in range(h))
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
    data += chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    open(path, "wb").write(data)

class Canvas:
    def __init__(self, w, h, ss=4):
        self.w, self.h, self.ss = w, h, ss
        self.W, self.H = w * ss, h * ss
        self.p = [(0, 0, 0, 0)] * (self.W * self.H)

    def shape(self, inside, col):
        # inside(x, y) in output-pixel units; drawn supersampled
        s = self.ss
        for Y in range(self.H):
            y = (Y + 0.5) / s
            for X in range(self.W):
                if inside((X + 0.5) / s, y):
                    self.p[Y * self.W + X] = col

    def rrect(self, x0, y0, x1, y1, r, col):
        def f(x, y):
            if not (x0 <= x <= x1 and y0 <= y <= y1): return False
            cx = min(max(x, x0 + r), x1 - r); cy = min(max(y, y0 + r), y1 - r)
            return (x - cx) ** 2 + (y - cy) ** 2 <= r * r
        self.shape(f, col)

    def disc(self, cx, cy, r, col):
        self.shape(lambda x, y: (x - cx) ** 2 + (y - cy) ** 2 <= r * r, col)

    def stroke(self, pts, r, col):
        segs = list(zip(pts, pts[1:]))
        def f(x, y):
            for (ax, ay), (bx, by) in segs:
                dx, dy = bx - ax, by - ay
                t = max(0, min(1, ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy)))
                if (x - ax - t * dx) ** 2 + (y - ay - t * dy) ** 2 <= r * r: return True
            return False
        self.shape(f, col)

    def wave(self, x0, x1, yc, amp, period, r, col):
        pts = [(x, yc + amp * math.sin((x - x0) / period * 2 * math.pi)) for x in
               [x0 + (x1 - x0) * i / 40 for i in range(41)]]
        self.stroke(pts, r, col)

    def resolve(self):
        s, out = self.ss, []
        for y in range(self.h):
            for x in range(self.w):
                acc = [0, 0, 0, 0]
                for j in range(s):
                    for i in range(s):
                        r, g, b, a = self.p[(y * s + j) * self.W + x * s + i]
                        acc[0] += r * a; acc[1] += g * a; acc[2] += b * a; acc[3] += a
                a = acc[3]
                out.append((0, 0, 0, 0) if a == 0 else
                           (acc[0] // a, acc[1] // a, acc[2] // a, a // (s * s)))
        return out

RED, YEL, BLU, GRN, INK = (232, 56, 48, 255), (250, 200, 40, 255), (48, 112, 224, 255), (56, 176, 72, 255), (40, 40, 48, 255)
PAPER, FRAME = (255, 252, 244, 255), (255, 140, 40, 255)

def icon():
    c = Canvas(48, 48)
    c.rrect(1, 1, 47, 47, 8, FRAME)
    c.rrect(4, 4, 44, 44, 5, PAPER)
    c.wave(9, 39, 15, 3, 15, 2.6, RED)
    c.wave(9, 39, 25, 3, 15, 2.6, BLU)
    for i, col in enumerate((RED, YEL, BLU, GRN)):
        c.disc(12 + i * 8, 36, 3.4, col)
    png(f"{OUT}/icon.png", 48, 48, c.resolve())

def banner():
    c = Canvas(256, 128, 2)
    c.rrect(8, 4, 248, 124, 14, FRAME)
    c.rrect(16, 12, 240, 116, 9, PAPER)
    c.wave(34, 222, 36, 9, 47, 6, RED)
    c.wave(34, 222, 62, 9, 47, 6, BLU)
    c.wave(34, 150, 86, 5, 29, 4, GRN)
    for i, col in enumerate((RED, YEL, BLU, GRN, INK)):
        c.disc(166 + i * 13, 98, 5.5, col)
    png(f"{OUT}/banner.png", 256, 128, c.resolve())

def chime():
    rate, notes = 32000, [(0.0, 784.0), (0.16, 988.0), (0.32, 1175.0), (0.48, 1568.0)]
    n = int(rate * 1.4)
    buf = bytearray()
    for i in range(n):
        t, v = i / rate, 0.0
        for st, f in notes:
            if t >= st:
                d = t - st
                v += math.sin(2 * math.pi * f * d) * math.exp(-d * 5.0) * 0.22
        buf += struct.pack("<h", int(max(-1, min(1, v)) * 32000))
    with wave.open(f"{OUT}/banner.wav", "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(rate); w.writeframes(bytes(buf))

if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    icon(); banner(); chime()
    print("wrote", OUT)
