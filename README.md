# Mario Paint — native 3DS port

A native port of SNES *Mario Paint* to the New 3DS. The stylus replaces the
SNES Mouse. See [docs/PLAN.md](docs/PLAN.md) for the architecture and status.

This repository contains no Nintendo data. You need your own ROM dump:
*Mario Paint (Japan, USA)*, headerless, CRC32 `38C9626C`. Graphics, samples,
music and code are read from it, at runtime or at build time (`gen/`). Never
commit or distribute the ROM, or anything generated from it: `gen/`, a
`mariopaint.3dsx` built with `gen/`, traces, screenshots or recordings.
`.gitignore` covers these.

## How it works, in one paragraph

The SNES hardware (PPU, APU, DMA) comes from [LakeSnes](https://github.com/angelo-wf/LakeSnes).
The game's own 65816 code runs as native C. Most of it comes from a generator
(`tools/gen`) that turns each routine into C operating on the emulated register
file. A few routines are hand-written ports (`src/game`). Anything without a
native version runs on the 65816 interpreter, and native code can hand back to
it at any instruction boundary. So the game is always complete and correct,
and coverage only affects speed (currently about 98% of executed
instructions are native). The game's sound driver runs on LakeSnes's accurate
SPC700/S-DSP.

## Desktop build (development)

Requires CMake and SDL2 (`brew install cmake sdl2`; without SDL2 the tool is
built headless only).

```
cmake -S . -B build && cmake --build build -j
tools/gen/gen.sh "Mario Paint (Japan, USA).sfc"   # optional: generate native code (~40 s)
cmake -S . -B build && cmake --build build -j     # pick up gen/
./build/mp "Mario Paint (Japan, USA).sfc"         # SNES Mouse (captured)
./build/mp --touch "Mario Paint (Japan, USA).sfc" # stylus emulation: cursor follows the pointer, connected strokes
```

Esc releases the mouse, and Esc again quits. F12 saves a screenshot to `scratch/`.

### Checking correctness

| Command | What it does |
|---|---|
| `mp --validate rom` | every native routine call is checked against the ROM routine (snapshot, run both, compare memory and registers); mismatches are rolled back and reported |
| `mp --verify rom` | a ROM-only instance runs alongside and frames are compared. Native timing is approximate, so this mostly shows ±1 frame skews around loading |
| `mp --ppu=2 rom` | renders every line with both the fast and the reference PPU renderer and compares them |
| `mp --cycles-check rom` | compares bulk cycle stepping against per-cycle stepping (bit-exact) |
| `mp --headless --render-thread rom` | draws on a render thread replaying the PPU log, as on the 3DS (screenshots compare equal with `tools/pngdiff.py`) |
| `mp --headless --ui --script=F rom` | runs the 3DS interface (SAVE via `uitap 304 120`, L/R via `hold l`); screenshots show both 3DS screens, photos go to `<out>/DCIM` |
| `mp --headless --audio-hash rom` | prints a hash of the sound output, to check that APU/DSP changes are bit-exact |
| `mp --reference rom` | ROM only, no native code |
| `--gen-disable=ADDR,..` / `--gen-only=..` / `--disable=..` / `--only=..` | choose which generated routines or hand ports run natively |
| `MP_WATCH=1 mp ...` | report if execution ever leaves ROM, with the recent native dispatches |
| `MP_INTERP_PROFILE=1 mp ...` | list the most interpreted addresses (coverage gaps) |

### Headless runs, scripts and recordings

```
mp --headless --frames=3000 --shot=600,2999 rom          # screenshots to scratch/
mp --headless --script=tests/scripts/canvas_tour.txt rom # scripted input (see src/runtime/script.h)
mp --record=run.mpm rom / mp --replay=run.mpm rom        # record / replay input
mp --headless --dump=1000 rom                            # memory dump; inspect with tools/memdump.py
```

## Nintendo 3DS: one-step build

You need your own ROM dump and, on your computer: git, cmake, python3, a C/C++
compiler, make, and [devkitPro](https://devkitpro.org/wiki/Getting_Started)
with the `3ds-dev` package. Then:

```
tools/build_cia.sh "Mario Paint (Japan, USA).sfc"
```

It checks the ROM (a 512-byte copier header is fine), builds the desktop tool,
generates the native code from your ROM, makes the home-menu icon (the undo
dog; `ICON=heart tools/build_cia.sh ...` for another: heart, star, mushroom,
flower, gameboy, dog, cat, plane, car, paintball, glove) and jingle (the
opening of the title music) from your ROM, builds
makerom and bannertool if needed, and produces `mariopaint.cia` (install with
FBI) and `mariopaint.3dsx` (Homebrew Launcher). About a minute and a half. The
files contain code and art made from your ROM: keep them for yourself.

**Banner logo (optional).** Save the Japanese *Mario Paint* logo (the 1000x166
image from Logopedia) as
`res/3ds/local/logo.png` (or `.webp`, converted with sips on macOS) before
building, and the banner uses it, with the
Japanese characters removed (`tools/make_banner.py`), and so does the CIA's
boot splash: white letters over the blue waves instead of the word "homebrew"
(`tools/make_bootlogo.py`, from makerom's own splash). That folder is
gitignored. Without it the banner is the original artwork in `res/3ds` and the
splash says "homebrew".

On the SD card: your ROM at `sdmc:/3ds/mariopaint/rom.sfc`, and
`sdmc:/3ds/dspfirm.cdc` for sound (dump it once with the DSP1 homebrew). The
CIA runs at 804 MHz with the L2 cache and the 124 MB memory mode.

### Controls

| | |
|---|---|
| Stylus | cursor and left button; draws connected strokes |
| L / R (hold) | the other stroke style: dotted (spaced dots at any speed, like the original with a fast mouse) |
| D-pad / A / B / X / Y (hold) + stylus | right button |
| ZL / ZR | undo (the dog) |
| C-stick | look around in the top-screen magnifier (touching the canvas recentres it) |
| START | menu: resume, save states, settings, about, save and quit |
| B | back, in menus |
| START + SELECT | save and quit |

The bottom screen keeps the picture at 1:1. The side strips (swapped in
left-handed mode):

- **LINES / DOTS**: stroke style (L/R swaps it while held).
- **ZOOM**: top-screen magnification, 3x/4x/6x.
- **SAVE PHOTO**: the picture as a photo, `sdmc:/DCIM/100NIN03/HNI_####.JPG`
  (640x480, the picture at 2x), for the 3DS Camera app's album. In the music
  composer it is **SAVE SONG**: it plays the song from the start (pressing the
  game's PLAY) and records it until it ends, plus a second for the last notes,
  as `sdmc:/3ds/mariopaint/songs/SONG_####.WAV` (32 kHz, 16-bit stereo) and
  `sdmc:/Music/Mario Paint/SONG_####.MP3` (160 kbps, for the 3DS Sound app).
  Press it again (REC/STOP) to stop early, e.g. with LOOP on.
- **SAVE STATE**: five save-state slots, like an emulator's: SAVE stores the
  whole game at that moment (with a thumbnail), LOAD puts you back exactly
  there (after a confirmation). The game's own battery save stays one file.

The rest of the strips belongs to the game, so the canvas edges are easy to
reach. The top screen shows a magnified view around the cursor, the tool,
colours, stroke style (yellow while L/R is held), zoom and fps.

**Settings** (START > Settings, kept in `settings.ini`): default stroke style,
zoom, volume, left/right-handed, fps line.

### Files

In `sdmc:/3ds/mariopaint/`: `rom.sfc`, `mariopaint.srm` (the battery save,
written via a temporary file so a power loss never corrupts it, only when it
changed, and on sleep/HOME/exit), `slot1.state` ... `slot5.state` and
`slotN.thm` (save states and their thumbnails; a state records the ROM's
CRC32, so one from another ROM or build format is refused), `settings.ini`,
`songs/`, and `log.txt` (startup steps, fps once per second, exit timings:
include it when reporting a problem). Version 1.0's battery-save slots
(`slotN.srm`): the one in use becomes `mariopaint.srm`; the files are left
in place.

A build with generated code only starts with the ROM it was generated from
(its CRC32 is recorded in `gen/`). With `debug-shots` present in that folder,
both screens are saved as BMP files every 10 seconds, and a photo, a 5-second
recording, a save state (slot 5) and its loading, and a quit are done
automatically (emulator testing).

### Building by hand

```
tools/gen/gen.sh rom.sfc            # native code (needs the desktop build)
python3 tools/make_rom_assets.py rom.sfc   # icon, jingle (and banner) into res/3ds/local
make -f Makefile.3ds                # -> mariopaint.3dsx
make -f Makefile.3ds cia            # -> mariopaint.cia (makerom and bannertool on PATH or in .tools/)
```

## Porting a routine by hand

1. Read the routine in the disassembly (`refs/mp-disasm`, see below).
2. Write `mp_XXXXXX()` in `src/game/bankNN.c`. Read ROM tables with `ROM8/ROM16`
   (never copy ROM data into source), WRAM with `RAM8/RAM16`, and hardware with
   `rt_read8/rt_write8`. Reproduce the registers callers depend on, or declare
   the ones they don't in the port's `ignore` mask.
3. Add it to `src/game/ports.c`. Hand ports take precedence over generated
   routines. Run `--validate` over the scripts and demos that reach it.

## Reference disassembly

```
git clone https://github.com/Yoshifanatic1/Mario-Paint-Disassembly refs/mp-disasm
# asar 1.81 is required (1.71 and 1.9x do not reproduce the ROM):
git clone --depth 1 --branch v1.81 https://github.com/RPGHacker/asar .tools/asar-1.81
cmake -S .tools/asar-1.81/src -B .tools/asar-1.81/build -DASAR_GEN_LIB=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build .tools/asar-1.81/build --target asar-standalone
tools/build_disasm.sh "Mario Paint (Japan, USA).sfc"   # must print OK: byte-identical
```

## Credits

- Hardware layer: [LakeSnes](https://github.com/angelo-wf/LakeSnes) by angelo_wf (MIT), vendored in `src/snes`. Added: SNES Mouse, native-code hooks, a tracer hook, a scanline renderer for modes 0/1, and bulk cycle stepping.
- MP3 encoder: [shine](https://github.com/toots/shine) (GNU LGPL v2, vendored unmodified in `src/third_party/shine` with its license). The 3DS build links it statically; its source, and the source of the rest of this port, are in this repository, so it can be rebuilt with a modified shine.
- Reference: [Mario Paint Disassembly](https://github.com/Yoshifanatic1/Mario-Paint-Disassembly) by Yoshifanatic1 (GPL-3.0, not included).
