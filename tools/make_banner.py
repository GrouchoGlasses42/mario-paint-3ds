#!/usr/bin/env python3
"""Home-menu banner (256x128) from a logo image you provide (it is Nintendo's
art: keep it in res/3ds/local/, which is gitignored).

  tools/make_banner.py <logo.png> <banner.png> [--erase x0,y0,x1,y1 ...]

Regions to erase are fractions of the logo's width/height. The defaults
remove the Japanese characters from the Japanese Mario Paint logo (the 1000x166
image from Logopedia): the katakana are the only blue in the logo, so bluish
pixels are erased in the lower right, plus a rectangle for the small TM after
them. The logo is then trimmed to its visible pixels, scaled to fit
(smoothly, it is not pixel art) and centred on a transparent banner.

An image without an alpha channel has white as its background: the white
regions that touch the border, or are large (the holes of A, O, P, R), become
transparent; pixels next to them get "colour to alpha" (partly transparent,
with the white taken out, so there is no light halo). The light silver letter
faces stay opaque.
"""
import struct, sys, zlib

# Japanese Mario Paint logo: the katakana area (fractions of the image)
DEFAULT_ERASE = [(0.65, 0.70, 0.965, 1.0),   # below the letters (they end at 68%): katakana and their edges
                 (0.922, 0.681, 0.962, 0.82)]  # the small TM after them
# and where bluish pixels (the katakana) are erased
DEFAULT_ERASE_BLUE = (0.60, 0.66, 1.0, 1.0)


def bluish(p):
    return p[2] - (p[0] + p[1]) // 2 > 12


def read_png(path):
    data = open(path, 'rb').read()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        sys.exit(f'{path}: not a PNG file (save the image itself, not the web page)')
    pos, idat, plte, trns = 8, b'', None, None
    while pos < len(data):
        n, t = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if t == b'IHDR':
            w, h, depth, ctype, _, _, interlace = struct.unpack('>IIBBBBB', body)
        elif t == b'PLTE':
            plte = body
        elif t == b'tRNS':
            trns = body
        elif t == b'IDAT':
            idat += body
        pos += 12 + n
    if depth != 8 or interlace:
        sys.exit(f'{path}: only 8-bit non-interlaced PNGs are supported')
    bpp = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    raw, stride = zlib.decompress(idat), w * bpp
    prev, px = bytearray(stride), []
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b, c = prev[i], prev[i - bpp] if i >= bpp else 0
            if f == 1: line[i] = (line[i] + a) & 255
            elif f == 2: line[i] = (line[i] + b) & 255
            elif f == 3: line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        for x in range(w):
            q = line[x * bpp:(x + 1) * bpp]
            if ctype == 6: px.append(tuple(q))
            elif ctype == 2: px.append((q[0], q[1], q[2], 255))
            elif ctype == 0: px.append((q[0], q[0], q[0], 255))
            elif ctype == 4: px.append((q[0], q[0], q[0], q[1]))
            else:
                i = q[0]
                alpha = trns[i] if trns and i < len(trns) else 255
                px.append((plte[i * 3], plte[i * 3 + 1], plte[i * 3 + 2], alpha))
        prev = line
    return w, h, px


def write_png(path, w, h, px):
    raw = b''.join(b'\0' + bytes(c for p in px[y * w:(y + 1) * w] for c in p) for y in range(h))
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) +
                           chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def main():
    args = sys.argv[1:]
    if len(args) < 2:
        sys.exit(__doc__)
    src, dst, erase = args[0], args[1], list(DEFAULT_ERASE)
    if '--erase' in args:
        erase = [tuple(map(float, r.split(','))) for r in args[args.index('--erase') + 1:]]
    w, h, px = read_png(src)
    opaque = all(p[3] == 255 for p in px)
    bg = (255, 255, 255, 255) if opaque else (0, 0, 0, 0)  # images without alpha: white background
    for (fx0, fy0, fx1, fy1) in erase:
        for y in range(int(fy0 * h), int(fy1 * h)):
            for x in range(int(fx0 * w), int(fx1 * w)):
                px[y * w + x] = bg
    if '--erase' not in args:
        fx0, fy0, fx1, fy1 = DEFAULT_ERASE_BLUE
        for y in range(int(fy0 * h), int(fy1 * h)):
            for x in range(int(fx0 * w), int(fx1 * w)):
                if bluish(px[y * w + x]):
                    px[y * w + x] = bg
    if opaque:
        # background = white regions touching the border or of 50+ pixels
        white = lambda p: min(p[:3]) >= 245
        back = bytearray(w * h)
        seen = bytearray(w * h)
        for i in range(w * h):
            if seen[i] or not white(px[i]):
                continue
            region, stack, border = [], [i], False
            seen[i] = 1
            while stack:
                j = stack.pop()
                region.append(j)
                x, y = j % w, j // w
                border |= x in (0, w - 1) or y in (0, h - 1)
                for nx, ny in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                    k = ny * w + nx
                    if 0 <= nx < w and 0 <= ny < h and not seen[k] and white(px[k]):
                        seen[k] = 1
                        stack.append(k)
            if border or len(region) >= 50:
                for j in region:
                    back[j] = 1
        # within 2 pixels of the background: colour to alpha against white
        edge = bytearray(w * h)
        for j in range(w * h):
            if back[j]:
                x, y = j % w, j // w
                for dy in range(-2, 3):
                    for dx in range(-2, 3):
                        if 0 <= x + dx < w and 0 <= y + dy < h:
                            edge[(y + dy) * w + x + dx] = 1
        for i, (r, g, b, _) in enumerate(px):
            if back[i]:
                px[i] = (0, 0, 0, 0)
            elif edge[i]:
                a = max(255 - r, 255 - g, 255 - b)
                if a < 8:
                    px[i] = (0, 0, 0, 0)
                else:
                    f = 255 / a
                    px[i] = tuple(max(0, min(255, int(round(255 - (255 - c) * f)))) for c in (r, g, b)) + (a,)
        bg = (0, 0, 0, 0)
    # trim to visible pixels
    visible = lambda p: p[3] > 16
    vis = [(x, y) for y in range(h) for x in range(w) if visible(px[y * w + x])]
    if not vis:
        sys.exit('the logo is empty after erasing')
    x0, x1 = min(v[0] for v in vis), max(v[0] for v in vis)
    y0, y1 = min(v[1] for v in vis), max(v[1] for v in vis)
    cw, ch = x1 - x0 + 1, y1 - y0 + 1
    BW, BH, M = 256, 128, 8
    s = min((BW - 2 * M) / cw, (BH - 2 * M) / ch)
    tw, th = max(1, int(cw * s)), max(1, int(ch * s))
    out = [bg] * (BW * BH)
    ox, oy = (BW - tw) // 2, (BH - th) // 2
    for y in range(th):
        for x in range(tw):
            # box filter over the source area (alpha weighted)
            sx0, sx1 = x0 + int(x / s), x0 + max(int((x + 1) / s), int(x / s) + 1)
            sy0, sy1 = y0 + int(y / s), y0 + max(int((y + 1) / s), int(y / s) + 1)
            r = g = b = a = n = 0
            for yy in range(sy0, min(sy1, y1 + 1)):
                for xx in range(sx0, min(sx1, x1 + 1)):
                    p = px[yy * w + xx]
                    r += p[0] * p[3]; g += p[1] * p[3]; b += p[2] * p[3]; a += p[3]; n += 1
            out[(oy + y) * BW + ox + x] = (r // a, g // a, b // a, a // n) if a else (0, 0, 0, 0)
    write_png(dst, BW, BH, out)
    print(f'banner.png: logo {cw}x{ch} -> {tw}x{th}')


if __name__ == '__main__':
    main()
