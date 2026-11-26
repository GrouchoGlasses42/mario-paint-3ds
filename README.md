# Mario Paint — native 3DS port (work in progress)

A native C reimplementation of SNES *Mario Paint* targeting the New 3DS, with the
stylus replacing the SNES Mouse. See [docs/PLAN.md](docs/PLAN.md) for the
architecture and milestones.

This repository contains no Nintendo data. You need your own ROM dump:
*Mario Paint (Japan, USA)*, headerless, CRC32 `38C9626C`. Graphics, samples and
music are read from it at runtime. Never commit the ROM or anything extracted
from it; `.gitignore` covers the usual paths.

## Desktop build (development)

Requires CMake and SDL2 (`brew install cmake sdl2`).

```
cmake -S . -B build && cmake --build build -j
./build/mp "Mario Paint (Japan, USA).sfc"
```

The mouse is captured while the window has focus (Esc releases it; Esc again
quits). F12 saves a screenshot to `scratch/`.

Useful modes:

| Command | What it does |
|---|---|
| `mp --reference rom.sfc` | ROM only, no native code |
| `mp --validate rom.sfc` | check every native call against the ROM routine; prints a per-port table at exit |
| `mp --verify rom.sfc` | run a pure-ROM instance alongside and compare every frame |
| `mp --only=00815B rom.sfc` / `--disable=...` | choose which ports run natively |
| `mp --record=run.mpm rom.sfc` | record input |
| `mp --headless --replay=run.mpm --validate --verify --shot=600 rom.sfc` | replay without a window and check everything |

## Porting a routine

1. Read the routine in the disassembly (`refs/mp-disasm`, see below).
2. Write `mp_XXXXXX()` in `src/game/bankNN.c`. Read ROM tables with `ROM8/ROM16`
   (never copy ROM data into source), WRAM with `RAM8/RAM16`, and hardware with
   `rt_read8/rt_write8`. Reproduce the registers callers depend on, or declare
   the ones they don't in the port's `ignore` mask.
3. Add it to `src/game/ports.c` and run `--validate` over recordings that reach it.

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

- Hardware layer: [LakeSnes](https://github.com/angelo-wf/LakeSnes) by angelo_wf (MIT), vendored in `src/snes` with an SNES Mouse device and native-code hooks added.
- Reference: [Mario Paint Disassembly](https://github.com/Yoshifanatic1/Mario-Paint-Disassembly) by Yoshifanatic1 (GPL-3.0, not included).
