#!/usr/bin/env python3
"""Home-menu art made from YOUR ROM at build time, into res/3ds/local/
(gitignored: it is Nintendo's art and must not be committed):

  icon.png    a sprite from the game on white (48x48), --icon NAME (default:
              the undo dog; also glove, paintball, mushroom, star, flower,
              gameboy, dog, cat, plane, car, heart)
  banner.wav  the opening of the title music (2.9 s, faded out)
  banner.png  only if res/3ds/local/logo.png (or .webp/.jpg, converted with
              sips on macOS) exists (see make_banner.py)
  bootlogo.bin  the CIA boot splash with that logo (see make_bootlogo.py)

Makefile.3ds uses these when present, else the original art in res/3ds.

  tools/make_rom_assets.py [--icon NAME] <rom.sfc>   (needs build/mp, the desktop build)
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


# Icons: a sprite from the game, cut from a screenshot, scaled by the largest
# whole factor that fits (sharp and centred) onto white. Choose with
# --icon NAME (default: the undo dog).
SCENES = {
    # title screen, cursor parked over an empty area
    'title': 'wait 760\nmove 200 40\nwait 20\nshot scene\n',
    # drawing screen
    'canvas': 'wait 760\nmove 92 158\nuntil 880\nclick\nuntil 1750\nmove 120 120\nwait 10\nshot scene\n',
    # music composer (its note stamps along the top)
    'composer': ('wait 760\nmove 92 158\nuntil 880\nclick\nuntil 1750\nmove 236 210\nclick\nwait 60\n'
                 'move 103 210\nclick\nwait 180\nmove 128 120\nwait 10\nshot scene\n'),
}
NEAR_WHITE = lambda c: min(c) >= 240
PINK = (255, 181, 255)
def _stamp(i):  # composer note stamp i: 13-pixel frames every 14 pixels from x=24; inside y 9..20
    x = 24 + 14 * i
    return ('composer', (x + 1, 9, x + 12, 21), NEAR_WHITE)
ICONS = {
    'undodog': ('canvas', (205, 201, 226, 220), lambda c: c == PINK or c == (206, 82, 198)),
    'glove': ('title', (186, 24, 236, 62), NEAR_WHITE),
    'paintball': ('canvas', (25, 5, 37, 20), lambda c: c == (198, 198, 198) or NEAR_WHITE(c)),
    'mushroom': _stamp(1), 'star': _stamp(3), 'flower': _stamp(4), 'gameboy': _stamp(5),
    'dog': _stamp(6), 'cat': _stamp(7), 'plane': _stamp(11), 'car': _stamp(13), 'heart': _stamp(14),
}


def make_icon(rom, tmp, name):
    scene, (x0, y0, x1, y1), background = ICONS[name]
    script = os.path.join(tmp, scene + '.txt')
    open(script, 'w').write(SCENES[scene])
    out = os.path.join(tmp, scene)
    os.makedirs(out, exist_ok=True)
    run(['--script=' + script, '--out=' + out, rom])
    w, h, rows = load(os.path.join(out, os.listdir(out)[0]))
    px = lambda x, y: tuple(rows[y][x * 3:x * 3 + 3])
    pts = [(x, y) for y in range(y0, y1) for x in range(x0, x1) if not background(px(x, y))]
    if not pts:
        sys.exit(f'icon {name}: sprite not found')
    bx0, by0 = min(p[0] for p in pts), min(p[1] for p in pts)
    cw, ch = max(p[0] for p in pts) - bx0 + 1, max(p[1] for p in pts) - by0 + 1
    s = max(1, min(46 // cw, 46 // ch))
    icon = [(255, 255, 255, 255)] * (48 * 48)
    ox, oy = (48 - cw * s) // 2, (48 - ch * s) // 2
    for y in range(ch):
        for x in range(cw):
            c = px(bx0 + x, by0 + y)
            if background(c):
                continue
            for dy in range(s):
                for dx in range(s):
                    icon[(oy + y * s + dy) * 48 + ox + x * s + dx] = c + (255,)
    png_rgba(os.path.join(OUT, 'icon.png'), 48, 48, icon)
    print(f'icon.png: {name}, {cw}x{ch} at {s}x')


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
    args = sys.argv[1:]
    icon = 'undodog'
    if '--icon' in args:
        k = args.index('--icon')
        icon = args[k + 1]
        del args[k:k + 2]
    if len(args) != 1 or icon not in ICONS:
        sys.exit(__doc__ + '\nicons: ' + ', '.join(ICONS))
    rom = args[0]
    if not os.access(MP, os.X_OK):
        sys.exit('build the desktop tool first (cmake -S . -B build && cmake --build build)')
    os.makedirs(OUT, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        make_icon(rom, tmp, icon)
        make_jingle(rom, tmp)
    logo = os.path.join(OUT, 'logo.png')
    if not os.path.exists(logo):
        # a .webp/.jpg logo (as the image downloads): convert it with sips (macOS)
        for ext in ('webp', 'jpg', 'jpeg'):
            other = os.path.join(OUT, 'logo.' + ext)
            if os.path.exists(other):
                subprocess.run(['sips', '-s', 'format', 'png', other, '--out', logo], check=True, capture_output=True)
                break
    if os.path.exists(logo):
        banner = os.path.join(OUT, 'banner.png')
        subprocess.run([sys.executable, '-I', os.path.join(ROOT, 'tools', 'make_banner.py'), logo, banner], check=True)
        # the CIA's boot splash: the same logo instead of "homebrew" (needs makerom's source in .tools)
        r = subprocess.run([sys.executable, '-I', os.path.join(ROOT, 'tools', 'make_bootlogo.py'), banner,
                            os.path.join(OUT, 'bootlogo.bin')])
        if r.returncode:
            print('(no boot logo: the CIA keeps the homebrew splash)')


if __name__ == '__main__':
    main()
