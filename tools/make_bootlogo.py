#!/usr/bin/env python3
"""Boot logo (the splash shown while a CIA starts) with the Mario Paint logo
instead of the word "homebrew".

  tools/make_bootlogo.py <banner.png> <bootlogo.bin>

It takes makerom's own Homebrew logo (an LZ11-compressed darc archive: blue
waves, floating squares and a white word, from makerom's ncch_logo.h) and
replaces the word's texture with the logo from the banner image. The layout
draws that texture as white with its brightness as opacity, so the logo shows
as white letters. The waves and squares (on both screens) are made black, so
the splash is the white logo on black. Textures are ETC1 (encoded with
devkitPro's tex3ds). Makefile.3ds passes the result to makerom with -logo.
"""
import os, re, struct, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
from make_banner import read_png, write_png  # noqa: E402

LOGO_H = os.path.join(ROOT, '.tools', 'Project_CTR', 'makerom', 'src', 'ncch_logo.h')
TEX3DS = os.path.join(os.environ.get('DEVKITPRO', '/opt/devkitpro'), 'tools', 'bin', 'tex3ds')
TEX_W, TEX_H = 256, 64   # the word's texture
AREA_W, AREA_H = 225, 40  # the part of it the layout shows


def lz11_decompress(d):
    assert d[0] == 0x11, 'not LZ11'
    size, p, out = d[1] | d[2] << 8 | d[3] << 16, 4, bytearray()
    while len(out) < size:
        flags = d[p]
        p += 1
        for b in range(8):
            if len(out) >= size:
                break
            if flags & (0x80 >> b):
                b1, ind = d[p], d[p] >> 4
                if ind == 0:
                    n, disp, p = ((b1 & 15) << 4 | d[p + 1] >> 4) + 0x11, ((d[p + 1] & 15) << 8 | d[p + 2]) + 1, p + 3
                elif ind == 1:
                    n = ((b1 & 15) << 12 | d[p + 1] << 4 | d[p + 2] >> 4) + 0x111
                    disp, p = ((d[p + 2] & 15) << 8 | d[p + 3]) + 1, p + 4
                else:
                    n, disp, p = ind + 1, ((b1 & 15) << 8 | d[p + 1]) + 1, p + 2
                for _ in range(n):
                    out.append(out[-disp])
            else:
                out.append(d[p])
                p += 1
    return bytes(out)


MAX_MATCH = 2048


def lz11_compress(src):
    """Greedy LZ11 with a 3-byte-prefix index (window 4 KB, lengths up to 0x10110).

    "VRAM safe": no match at distance 1. The HOME Menu's logo decompressor
    writes 2 bytes at a time and crashed on such matches (Nintendo's own logos
    never use them). Matches are also kept within the lengths Nintendo's logos
    use (at most 2048 bytes)."""
    out = bytearray([0x11, len(src) & 255, len(src) >> 8 & 255, len(src) >> 16 & 255])
    heads = {}
    i, n = 0, len(src)
    while i < n:
        flag_pos = len(out)
        out.append(0)
        flags = 0
        for b in range(8):
            if i >= n:
                break
            best_len, best_disp = 0, 0
            if i + 3 <= n:
                for j in reversed(heads.get(src[i:i + 3], [])[-64:]):
                    if i - j < 2:
                        continue  # VRAM safe
                    if i - j > 0x1000:
                        break
                    k = 3
                    while i + k < n and k < MAX_MATCH and src[j + k] == src[i + k]:
                        k += 1
                    if k > best_len:
                        best_len, best_disp = k, i - j
                        if k >= MAX_MATCH:
                            break
            if best_len >= 3:
                flags |= 0x80 >> b
                d = best_disp - 1
                if best_len <= 0x10:
                    out += bytes([(best_len - 1) << 4 | d >> 8, d & 255])
                elif best_len <= 0x110:
                    l = best_len - 0x11
                    out += bytes([l >> 4, (l & 15) << 4 | d >> 8, d & 255])
                else:
                    l = best_len - 0x111
                    out += bytes([0x10 | l >> 12, l >> 4 & 255, (l & 15) << 4 | d >> 8, d & 255])
                step = best_len
            else:
                out.append(src[i])
                step = 1
            for k in range(i, min(i + step, n - 2)):
                heads.setdefault(src[k:k + 3], []).append(k)
            i += step
        out[flag_pos] = flags
    while len(out) % 4:
        out.append(0)
    return bytes(out)


def darc_file(raw, name):
    """(offset, size) of a file in a darc archive."""
    toff = struct.unpack('<I', raw[16:20])[0]  # header: magic, BOM, size, version, file size, table offset
    count = struct.unpack('<I', raw[toff + 8:toff + 12])[0]
    names = toff + count * 12
    for i in range(count):
        w0, off, size = struct.unpack('<III', raw[toff + i * 12:toff + i * 12 + 12])
        if w0 >> 24:
            continue  # directory
        p, s = names + (w0 & 0xffffff), b''
        while raw[p:p + 2] != b'\0\0':
            s += raw[p:p + 2]
            p += 2
        if s.decode('utf-16le') == name:
            return off, size
    sys.exit(f'{name} not found in the logo archive')


def logo_texture(banner, path):
    w, h, px = read_png(banner)
    vis = [(x, y) for y in range(h) for x in range(w) if px[y * w + x][3] > 16]
    if not vis:
        sys.exit('the banner image is empty')
    x0, y0 = min(v[0] for v in vis), min(v[1] for v in vis)
    cw, ch = max(v[0] for v in vis) - x0 + 1, max(v[1] for v in vis) - y0 + 1
    tex = [(0, 0, 0, 255)] * (TEX_W * TEX_H)
    s = min(AREA_W / cw, AREA_H / ch)
    tw, th = int(cw * s), int(ch * s)
    ox, oy = (AREA_W - tw) // 2, (AREA_H - th) // 2
    for y in range(th):
        for x in range(tw):
            p = px[(y0 + int(y / s)) * w + x0 + int(x / s)]
            lum = (p[0] * 30 + p[1] * 59 + p[2] * 11) // 100 * p[3] // 255
            v = max(0, min(255, (lum - 50) * 255 // 90))  # silver faces -> solid white, outlines -> clear
            tex[(oy + y) * TEX_W + ox + x] = (v, v, v, 255)
    write_png(path, TEX_W, TEX_H, tex)


def etc1(png, tmp):
    out = os.path.join(tmp, 'tex.etc1')
    subprocess.run([TEX3DS, '-f', 'etc1', '-q', 'high', '-r', '-z', 'none', '-o', out, png], check=True,
                   capture_output=True)
    return open(out, 'rb').read()[4:]  # after tex3ds's 4-byte header


def replace(darc, name, data):
    off, size = darc_file(darc, name)
    if len(data) != size - 0x28:
        sys.exit(f'{name}: unexpected texture size {len(data)} (want {size - 0x28})')
    darc[off:off + len(data)] = data  # the CLIM footer (size, format) stays


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    if not os.path.exists(LOGO_H):
        sys.exit(f'{LOGO_H} not found (makerom source, cloned by tools/build_cia.sh)')
    m = re.search(r'Homebrew_LZ\[0x2000\]\s*=\s*\{(.*?)\};', open(LOGO_H).read(), re.S)
    darc = bytearray(lz11_decompress(bytes(int(x, 16) for x in re.findall(r'0x([0-9A-Fa-f]{2})', m.group(1)))))
    with tempfile.TemporaryDirectory() as tmp:
        png = os.path.join(tmp, 'tex.png')
        logo_texture(sys.argv[1], png)
        replace(darc, 'logo.bclim', etc1(png, tmp))
        # black background: the waves (256x64) and the floating squares (256x256)
        for name, (w, h) in (('waves.bclim', (256, 64)), ('bubbles.bclim', (256, 256))):
            write_png(png, w, h, [(0, 0, 0, 255)] * (w * h))
            replace(darc, name, etc1(png, tmp))
    lz = lz11_compress(bytes(darc))
    if lz11_decompress(lz) != bytes(darc):
        sys.exit('LZ11 round trip failed')
    # exactly 0x2000 bytes, like every built-in logo: the system reads a fixed
    # 8 KB (a shorter logo section made it fail to start, "the SD card was removed")
    if len(lz) > 0x2000:
        sys.exit(f'the compressed logo is {len(lz)} bytes, more than 0x2000')
    lz += b'\0' * (0x2000 - len(lz))
    open(sys.argv[2], 'wb').write(lz)
    print(f'bootlogo.bin: {len(lz)} bytes')


if __name__ == '__main__':
    main()
