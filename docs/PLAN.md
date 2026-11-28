# Mario Paint 3DS: native port plan and status

A native port of SNES *Mario Paint* to the **New 3DS / New 2DS XL** (Old 3DS is
out of scope for now), with the stylus replacing the SNES Mouse. The repository
holds no ROM data: the user's ROM (Japan/USA, CRC32 `38C9626C`) supplies
assets at runtime and code at build time.

## Architecture

```
src/snes/       LakeSnes hardware (MIT): PPU, APU (SPC700 + S-DSP), DMA, 65816 interpreter
src/runtime/    rt.c: dispatch, validation, interrupts, game thread; gen_rt.h: support for generated code
src/game/       hand-written ports (readable C), registered in ports.c
gen/            generated C for the game's routines (from the ROM, gitignored)
src/platform/   sdl/ (desktop development and verification), 3ds/ (libctru)
tools/gen/      tracer-driven code generator (recomp.py) and gen.sh
```

**Execution model.** The 65816 register file and memory are emulated, so
native code and the interpreter can be mixed at any instruction boundary:

- When the CPU reaches a routine with a native version, it runs: a hand port
  first, otherwise a generated variant for the current M/X register widths.
- Generated routines perform their own RTS/RTL/RTI. When unsure (an unknown
  jump target, a stack trick, an unexpected M/X state, an interrupt handler that
  never returns) they *bail*: unwind with the PC set, and the interpreter
  continues from exactly that state.
- Native code accumulates estimated cycles (measured per instruction by the
  tracer). They are flushed to the hardware before I/O and at loop back-edges
  and calls, where interrupts are serviced and frames are handed to the frontend.
- The game runs on its own thread, which hands each frame to the frontend at
  vblank start.

**Sound.** The game's SPC700 driver runs on LakeSnes's cycle-accurate
SPC700/S-DSP, so the original music plays exactly.

**Graphics.** LakeSnes PPU, with a scanline renderer for modes 0/1 (what the
game uses) that is checked pixel-exact against the per-pixel renderer. On the
3DS, drawing runs on another core (`src/runtime/render.c`): the emulated PPU
logs every access that changes rendering state plus line/frame events, and a
render thread on core 2 replays the log on its own PPU copy, producing RGB565
frames. Desktop `--render-thread` screenshots are identical to inline ones
(`tools/pngdiff.py`). The game reads the sprite overflow flags ($213E), so the
emulation side evaluates those lazily when read.

**ROM.** `tools/build_cia.sh` packs the ROM into the RomFS of the CIA and the
3dsx (`make ROM=...`), so it always matches the generated code.

**Input (touch).** At each frame boundary the stylus position is written to the
game's cursor variables ($04DC/$04DE) and touch maps to the left button. The
bottom screen shows the SNES picture 1:1 at (32, 8).

**3DS interface** (`src/platform/ui.c`, platform independent; desktop `--ui`).
Bottom screen: the picture at 1:1, LINES/DOTS and ZOOM buttons on the left,
SAVE STATE (five slots, LakeSnes `snes_saveState`, files tagged "MPST" with the
ROM's CRC32) and SAVE PHOTO on the right (swapped in left-handed mode). SAVE
PHOTO: the JPEG encoder in
`src/platform/jpeg.c` writes `DCIM/100NIN03/HNI_####.JPG` with Exif
Make/Model. In the music composer
(screen 11) it is SAVE SONG: it clicks the composer's PLAY (and STOP first if
a song is playing), records the sound output while $0EB2 (playing) is set plus
one second, and encodes `sdmc:/Music/Mario Paint/SONG_####.MP3` (shine, LGPL,
`src/third_party/shine`) on the same thread.
Saves run on the system core (core 1, 50% allowance) when the renderer is on
core 2, else at low priority on the main core. Top screen: magnified view
around the cursor and a panel (tool, colours, stroke style, status). Game
state used: $00AA screen (0 canvas, 1 shapes bar), $04D0 tool (0-2
pencil/brushes, 3 Mario, 4 spray, 5 fill, 6 stamp, 7 eraser, 8 shapes), $04D1
colour index, $1992 eraser. Gnat Attack (screen 7) pauses with $0112 = $0127
= 2; its pause menu has its own pointer at $7F:000C/$7F:000E, moved only by
mouse motion, so touches also write it there (otherwise EXIT was unreachable). (An earlier version had more side buttons that
clicked the game's icons; removed at the user's request.)

**Right-click mode.** The game has a hidden mode ($099F, switched on by
clicking both buttons at a certain line of the title-screen credits) in which
the right button is a shortcut: undo on the canvas ($00:9760 copies the undo
buffer back), remove the last note in the music composer ($00:F0A4), and the
equivalents on other screens (not in Gnat Attack). The "Right Click Patch"
ROM hack (romhacking.net 6509) sets the flag at power-on; the port sets it
before every frame instead (`rt_setRightClickMode`), so the ROM, its CRC32
and the generated code stay the same, and watching the credits (which clear
the flag) does not switch it off. On by default on the 3DS and in desktop
`--ui` (`MP_RIGHT_CLICK=0` turns it off there).

**Connected strokes.** The original stamps the brush once per frame, so a fast
stroke leaves dots. The game has an unused connected-stroke mode (flag $09D4,
read at $00:9C2F, only ever cleared): each frame it draws a line from the
previous position with the line tool's routine. On the SNES that is too slow
(about 0.4 frames per stamp; the game falls behind and drops strokes), and each
stroke also starts with an 8-frame canvas copy to the undo buffer. The runtime
sets the flag (`rt_setStrokeMode`), and hand ports (`src/game/draw.c`) take
over the slow parts:

- $00:AF5A (the line routine; freehand calls only, return address $AB21)
  stamps the brush along the segment with emulated time stopped
  (`rt_callFrozen`). Stamps are spaced to suit the brush (1 pixel for the
  pencil up to 4 for the Mario brush, wider on very fast segments, at most
  half the brush). Stamping every pixel, as the original does, is mostly
  overdraw, and with the large brush it dropped frames on hardware. The line
  tool and shapes still run the original with its timing.
- $00:8B03 (the undo copy) runs with time stopped: the same WRAM result,
  instantly.
- $00:B051 (one stamp; freehand calls, return address $AAF9): in dotted mode
  (L/R held, or DOTS) it skips stamps that would touch the previous dot, so
  strokes are dotted at any speed. The original leaves gaps only when the
  cursor moves faster than the brush size per frame.
- Switching style mid-stroke: in dotted mode the game does not update the
  connected stroke's previous point ($26/$28), so when lines come back while
  the button is held (or as it is released), $00:AF5A starts the next line
  at the last dot instead (`strokeResync`). Otherwise the game drew a line
  from where the dots began.
- The game reads the mouse button a frame late, so a lift of one frame is not
  seen and the next touch would be joined to the last stroke: the interface
  holds back a touch that comes one frame after a lift.

- A new touch places the cursor with the button up for one frame
  (`TOUCH_SETTLE`), then presses. Pressing on the frame the cursor jumps
  (for example from the tool bar straight onto the canvas) skips the game's
  per-frame cursor bookkeeping: the fill tool then ran without its animation
  (the border went black and the fill appeared at once about 15 seconds
  later). With the SNES Mouse the cursor always travels there first.

Regression script: `tests/scripts/ui_stroke_switch.txt`, `ui_fill.txt` (desktop `--ui`).
Validation does not compare calls in which a stroke enhancement ran
(`rt_noteEnhanced`): they differ from the ROM routine on purpose.
Desktop: `--strokes=`.

## Correctness

- `--validate` (authoritative): each native call is snapshotted, the ROM routine
  is run on a copy, and memory plus registers are compared. Calls whose timing
  legitimately differs (interrupts, frame handoffs, bails) are counted as
  unchecked.
- `--verify`: a ROM-only instance runs in lockstep and frames are compared when
  both CPUs are at the same instruction with the same registers. Native timing
  is approximate (about 0.2% drift during boot), so the remaining differences are
  ±1-frame skews around loading. One consequence: the title-screen demos, which
  are NMI-synchronised, drift relative to the original.

Status (desktop, 2026-11-27): 15 test scripts (every mode-bar screen, touch
drawing, music composer and minigame with touch) plus 40,000 frames of
title-screen demos validate with no failures. Generated code covers 20,501 of
about 24,000 code instructions; 99.7% of executed instructions are native, with
3 bails in 40,000 frames. The fast PPU shows 0 differences over 700k lines, and
bulk cycle stepping is bit-exact.

## Milestones

1. ~~Desktop skeleton, validation, lockstep~~
2. ~~Code generator, hybrid runtime, tracer, scripted input~~
3. ~~3DS frontend: bottom-screen video, touch, NDSP audio, SD save~~
4. ~~Performance: scanline PPU, bulk cycle stepping~~ (desktop: about 1,700 fps on the canvas tour)
5. ~~On-device testing~~: boots on New 3DS (CIA and 3dsx). First result: 22 ms
   per frame, distorted sound, yellow tint (wrong byte order, fixed). Then:
   render thread on core 2, faster scanline renderer, lazy APU timers, DSP
   without divisions, fixed-point APU catch-up, large cycle flushes when HDMA
   is off, deadline pacing at 60.0988 Hz. ~~Done~~: on a New 3DS, 60.1 fps at
   about 8.4 ms per frame; quitting takes about 80 ms (only changed files are
   written). Confirmed on hardware: no tearing or moving bands on the
   interface (both screens are composed off-screen and copied in one go),
   Circle Pad look-around, save states, the HOME Menu details, and switching
  stroke style mid-stroke.
6. ~~Coverage: scripts for every mode~~, static jump tables, resume entries,
   PHP/PLP tracking. Remaining: hand ports for key routines (input, cursor,
   brush) replacing generated ones over time, for readability and touch-specific
   behaviour.
7. ~~3DS polish~~: top screen, connected and dotted strokes, photo export
   (JPEG for the Camera album), song export (MP3), save states, START
   menu with settings and about, ZL/ZR undo, C-stick and Circle Pad
   look-around, left-handed mode, safe saves and APT hooks, ROM check, icon
   and jingle from the ROM, banner from the Logopedia logo, HOME Menu details
   (title and description "Mario Paint", no publisher).
8. ~~One-step build kit~~ (`tools/build_cia.sh`): ROM in, CIA out; tested
   from a fresh clone.

## Known differences from the original

- Native code timing is approximate: events near loading transitions can shift
  by a frame, and the title demos drift.
- Touch input bypasses mouse acceleration.
- Freehand strokes are connected by default (the game's unused $09D4 mode, run
  with time stopped), where the original leaves dots on fast strokes. The
  dotted mode keeps gaps at any speed.
- The boot splash is makerom's homebrew splash: the HOME Menu checks an HMAC
  over the splash file, keyed with a secret in its own code.
