#!/usr/bin/env python3
"""Home-menu art made from YOUR ROM at build time, into res/3ds/local/
(gitignored: it is Nintendo's art and must not be committed):

  icon.png    the game's glove cursor on white (48x48)
  banner.wav  the opening of the title music (2.9 s, faded out)
  banner.png  only if res/3ds/local/logo.png (or .webp/.jpg, converted with
              sips on macOS) exists (see make_banner.py)

Makefile.3ds uses these when present, else the original art in res/3ds.

  tools/make_rom_assets.py <rom.sfc>      (needs build/mp, the desktop build)
"""
import os, struct, subprocess, sys, tempfile, wave

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
from findcolor import load  # noqa: E402  (PNG reader for the screenshots)

OUT = os.path.join(ROOT, 'res', '3ds', 'local')
MP = os.path.join(ROOT, 'build', 'mp')


def png_rgba(path, w, h, px):
    import zlib
    raw = b''.join(b'\0' + bytes(c for p in px[y * w:(y + 1) * w] for c in p) for y in range(h))
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    data = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
    data += chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')
    open(path, 'wb').write(data)


def run(args):
    r = subprocess.run([MP, '--headless'] + args, capture_output=True, text=True)
    if r.returncode:
        sys.exit('mp failed: ' + r.stderr)
    return r.stdout


def make_icon(rom, tmp):
    # title screen with the cursor parked over an empty white area
    script = os.path.join(tmp, 'cursor.txt')
    open(script, 'w').write('wait 760\nmove 200 40\nwait 20\nshot cursor\n')
    run(['--script=' + script, '--out=' + tmp, rom])
    shot = [f for f in os.listdir(tmp) if f.startswith('cursor_')][0]
    w, h, rows = load(os.path.join(tmp, shot))
    px = lambda x, y: tuple(rows[y][x * 3:x * 3 + 3])
    white = px(230, 20)
    x0, y0, x1, y1 = 999, 999, -1, -1
    for y in range(24, 62):        # the glove only (the logo starts below y = 64)
        for x in range(186, 236):
            if px(x, y) != white:
                x0, y0, x1, y1 = min(x0, x), min(y0, y), max(x1, x), max(y1, y)
    if x1 < 0:
        sys.exit('cursor not found on the title screen')
    cw, ch = x1 - x0 + 1, y1 - y0 + 1
    # largest size that fits 46x46 (nearest neighbour; not an integer scale, but
    # at 1x the cursor is small on the home menu)
    s = min(46 / cw, 46 / ch)
    tw, th = int(cw * s), int(ch * s)
    icon = [(255, 255, 255, 255)] * (48 * 48)
    ox, oy = (48 - tw) // 2, (48 - th) // 2
    for y in range(th):
        for x in range(tw):
            r, g, b = px(x0 + int(x / s), y0 + int(y / s))
            icon[(oy + y) * 48 + ox + x] = (r, g, b, 255)
    png_rgba(os.path.join(OUT, 'icon.png'), 48, 48, icon)
    print(f'icon.png: cursor {cw}x{ch} at {s:.2f}x')


def make_jingle(rom, tmp):
    raw = os.path.join(tmp, 'title.wav')
    run(['--frames=260', f'--wav={raw},70,250', rom])
    w = wave.open(raw)
    n = w.getnframes()
    s = list(struct.unpack('<%dh' % (n * 2), w.readframes(n)))
    rate = 32000
    keep = int(rate * 2.9)
    s = s[:keep * 2]
    fade = int(rate * 0.5)
    for i in range(fade):
        g = 1 - i / fade
        k = keep - fade + i
        s[k * 2] = int(s[k * 2] * g)
        s[k * 2 + 1] = int(s[k * 2 + 1] * g)
    out = wave.open(os.path.join(OUT, 'banner.wav'), 'wb')
    out.setnchannels(2)
    out.setsampwidth(2)
    out.setframerate(rate)
    out.writeframes(struct.pack('<%dh' % len(s), *s))
    out.close()
    print('banner.wav: title music, 2.9 s')


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    if not os.access(MP, os.X_OK):
        sys.exit('build the desktop tool first (cmake -S . -B build && cmake --build build)')
    os.makedirs(OUT, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        make_icon(sys.argv[1], tmp)
        make_jingle(sys.argv[1], tmp)
    logo = os.path.join(OUT, 'logo.png')
    if not os.path.exists(logo):
        # a .webp/.jpg logo (as the image downloads): convert it with sips (macOS)
        for ext in ('webp', 'jpg', 'jpeg'):
            other = os.path.join(OUT, 'logo.' + ext)
            if os.path.exists(other):
                subprocess.run(['sips', '-s', 'format', 'png', other, '--out', logo], check=True, capture_output=True)
                break
    if os.path.exists(logo):
        subprocess.run([sys.executable, '-I', os.path.join(ROOT, 'tools', 'make_banner.py'), logo,
                        os.path.join(OUT, 'banner.png')], check=True)


if __name__ == '__main__':
    main()
