# Mario Paint — native 3DS port (work in progress)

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

Requires CMake and SDL2 (`brew install cmake sdl2`).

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

## Nintendo 3DS build

Requires devkitPro with `3ds-dev` (`/opt/devkitpro`).

```
make -f Makefile.3ds        # -> mariopaint.3dsx (includes gen/ if present)
```

Put `mariopaint.3dsx` in `sdmc:/3ds/` and your ROM at
`sdmc:/3ds/mariopaint/rom.sfc`, then launch from the Homebrew Launcher. Sound
needs `sdmc:/3ds/dspfirm.cdc` (dump it once with the DSP1 homebrew). The battery
save is kept at `sdmc:/3ds/mariopaint/mariopaint.srm`.

### CIA (installable from the HOME Menu)

The CIA runs at 804 MHz with the L2 cache and the 124 MB memory mode enabled.
It needs [makerom](https://github.com/3DSGuy/Project_CTR) and
[bannertool](https://github.com/carstene1ns/3ds-bannertool), either on `PATH` or
built in `.tools/`:

```
git clone --depth 1 https://github.com/3DSGuy/Project_CTR .tools/Project_CTR
make -C .tools/Project_CTR/makerom deps && make -C .tools/Project_CTR/makerom
git clone --depth 1 https://github.com/carstene1ns/3ds-bannertool .tools/3ds-bannertool
# clang rejects one line of it (an initialised variable-length array):
sed -i '' 's/u8 pad\[padLength\] = {0};/u8 pad[4] = {0};/' .tools/3ds-bannertool/source/3ds/lz11.cpp
cmake -S .tools/3ds-bannertool -B .tools/3ds-bannertool/build -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build .tools/3ds-bannertool/build
make -f Makefile.3ds cia    # -> mariopaint.cia
```

Install it with FBI. The ROM and save live in the same SD folder as for the
3dsx. The icon and banner are original artwork (`tools/make_3ds_art.py`). Like
the 3dsx, a CIA built with `gen/` is for personal use only.

Controls: stylus = cursor and left button, drawing connected strokes; hold L or
R = the other stroke style (dotted is how the original draws when the mouse
moves fast); hold the
D-pad or A/B/X/Y while touching = right button; START + SELECT = save and quit.

The bottom screen keeps the picture at 1:1. In the left strip, LINES/DOTS sets
the stroke style (holding L or R swaps it while held) and ZOOM sets the
top-screen magnification (3x/4x/6x). The button in the right strip:

- **SAVE PHOTO** saves the picture as a photo (`sdmc:/DCIM/100NIN03/HNI_####.JPG`,
  640x480 with the picture at 2x), for the 3DS Camera app's album.
- In the music composer it becomes **SAVE SONG**: it plays the song from the
  start (pressing the game's PLAY) and records it until it ends, plus a second
  for the last notes. It is saved twice: `sdmc:/3ds/mariopaint/songs/SONG_####.WAV`
  (32 kHz, 16-bit stereo) and `sdmc:/Music/Mario Paint/SONG_####.MP3` (160 kbps,
  for the 3DS Sound app). Press it again (REC/STOP) to stop early, e.g. with
  LOOP on.

The rest of the side strips belongs to the game, so the canvas edges are easy
to reach.

The top screen shows a magnified view around the cursor, the current tool and
colours, stroke style (it turns yellow while L/R is held) and fps. With
`sdmc:/3ds/mariopaint/debug-shots` present, both screens are saved as BMP files
every 10 seconds, and one photo and a 5-second recording are saved
automatically (emulator testing). The top screen shows fps and frame time.
Each launch writes `sdmc:/3ds/mariopaint/log.txt` (startup steps, then fps
once per second): include it when reporting a problem.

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
