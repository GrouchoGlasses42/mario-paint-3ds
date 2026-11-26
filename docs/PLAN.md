# Mario Paint 3DS — native port plan

A native C reimplementation of the SNES game logic for Nintendo 3DS, with the
stylus replacing the SNES Mouse. **Target: New 3DS / New 2DS XL only** (804 MHz,
extra cores). Old 3DS is out of scope for now. Graphics, samples and music are loaded at
runtime from the user's own ROM (Japan/USA, CRC32 `38C9626C`). The repo holds no
Nintendo data.

## Reference

- `refs/mp-disasm`: Yoshifanatic1's disassembly (GPL-3.0, not committed).
  `tools/build_disasm.sh <rom>` extracts the assets and reassembles it with
  asar 1.81, then checks the result is byte-identical to the ROM. Routines we
  understand get named in a local branch of it as we go.
- `sp00nznet/mariopaint` (MIT): secondary reference for mouse and toolbar
  routines.

## Architecture (the approach snesrev/zelda3 proved out)

```
src/game/      native C ports of the 65816 routines, operating on a SNES-layout
               WRAM/SRAM image with named variables (RAM map from the disasm)
src/snes/      hardware layer from LakeSnes (MIT): PPU, DMA, and APU (SPC700 + S-DSP)
src/platform/  sdl/ (desktop dev + verification), 3ds/ (libctru + citro3d)
tools/         asset extraction, disasm build, verification scripts
```

- **Sound:** the game's own SPC700 driver and samples run on LakeSnes's
  cycle-accurate SPC700/S-DSP. This avoids the Snes9x-3DS sound problems, and it
  plays the original music exactly without rewriting the sound engine. On 3DS it
  runs on its own thread on one of the New 3DS's extra cores.
- **Graphics:** a software PPU renders into a 256×224 buffer that is uploaded
  as a texture. The renderer reads a per-frame snapshot (VRAM, CGRAM, OAM, plus a
  per-scanline log of register changes such as windows and BG2 scroll), so a
  citro3d backend can be added later and checked pixel-for-pixel against the
  software one on the device itself. It is only needed if profiling says so.
- **Input:** the stylus position is written directly as the cursor position
  (WRAM `$04DC/$04DE`), and touch down/up maps to the left button. The game's
  delta-integrating mouse code is bypassed. The bottom screen (320×240) shows the
  SNES frame 1:1 at offset (32, 8), so the stylus maps pixel-for-pixel.
- **Saving:** 32 KB battery SRAM is kept as a file on the SD card.

## Correctness: lockstep verification (desktop only)

The desktop build can run the original ROM on LakeSnes's 65816 core next to the
native code and compare WRAM, VRAM, CGRAM, OAM, DMA registers and the APU ports,
reporting the exact differing addresses. Scripted input recordings
(title → canvas → each tool → music composer → fly-swatting minigame → animation)
are replayed through both. A routine counts as ported when every recording stays
in sync.

Two checks run on the desktop:

- `--validate` (primary): every call to a native routine is snapshotted. The
  ROM routine then runs on a copy, and memory plus CPU registers are compared on
  return. On a mismatch the call is rolled back and the ROM routine runs instead,
  so the session continues correctly. The report names the exact address.
- `--verify`: a pure-ROM instance runs alongside, and the two are compared every
  frame. Native code costs no emulated cycles, so multi-frame work can land a
  frame early; only divergences that last 4 frames, or recur more than 3 times
  within 120 frames, count as failures.

While the port is incomplete, the desktop build runs hybrid. Routines not yet
ported execute on the emulated CPU, so the game is playable from day one and
coverage grows routine by routine. The 3DS build drops the CPU core once
coverage reaches 100%.

## Milestones

1. ~~Desktop skeleton~~ (done): load the ROM, LakeSnes hardware layer, SDL frontend, hybrid
   CPU fallback, lockstep checker, input recording and replay.
2. Port the frame loop, NMI/IRQ handlers, DMA queue, OAM and mouse/input
   routines; add stylus-style absolute cursor input.
3. Port the paint mode: canvas, tools, palette, stamps, undo, save/load.
4. Port the music composer, animation mode, fly-swatting minigame, and the
   title screen with its demos.
5. 3DS frontend: render the frame on the bottom screen, touch input, audio
   thread, SD save.
6. 3DS-specific polish: top-screen use, a better UI for touch, and profiling.
