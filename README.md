# Mario Paint for the New 3DS

<p align="center"><img src="docs/images/title.png" width="400" alt="The title screen on the two 3DS screens: a magnified view and the tool panel on the top screen, the game picture between the side buttons on the bottom screen"></p>

This is a native port of the SNES game *Mario Paint* to the New 3DS and the
New 2DS XL. You use the stylus in place of the SNES Mouse. For the
architecture and the status, refer to [docs/PLAN.md](docs/PLAN.md).

## The ROM

This repository does not contain the ROM. You must supply your own ROM
dump:

- Title: *Mario Paint (Japan, USA)*
- CRC32: `38C9626C` (without a header; a 512-byte copier header is also
  permitted)

The software reads the graphics, the samples, the music and the code from the
ROM. It reads some of this data when it runs. It reads the code when you build
it (`gen/`). The build puts your ROM into the app, thus you do not copy the
ROM to the SD card.

## How the port operates

- [LakeSnes](https://github.com/angelo-wf/LakeSnes) supplies the SNES
  hardware: the PPU, the APU and the DMA.
- The 65816 code of the game runs as native C code. A generator
  (`tools/gen`) makes most of this code. It changes each routine of the game
  into C code that operates on the emulated registers.
- A small number of routines are ports that a person wrote by hand
  (`src/game`).
- The 65816 interpreter runs all the code that has no native version. Native
  code can stop at each instruction, and the interpreter then continues.
- Thus the game is always complete and correct. The quantity of native code
  changes only the speed. At this time, more than 99% of the instructions
  that the game executes are native.
- The sound driver of the game runs on the accurate SPC700 and S-DSP of
  LakeSnes.

## Build the 3DS version (one step)

### Necessary tools

You must have these tools on your computer:

- git, cmake, python3, make and a C/C++ compiler
- [devkitPro](https://devkitpro.org/wiki/Getting_Started) with the `3ds-dev`
  package

SDL2 is not necessary for the 3DS version.

### Procedure

1. Do this command:

   ```
   tools/build_cia.sh "Mario Paint (Japan, USA).sfc"
   ```

2. Wait approximately 90 seconds. The script makes `mariopaint.cia` and
   `mariopaint.3dsx`. The two files contain your ROM.
3. Install `mariopaint.cia` with FBI. As an alternative, copy
   `mariopaint.3dsx` to `sdmc:/3ds/` and start it from the Homebrew Launcher.
4. Make sure that the DSP firmware is in `sdmc:/3ds/dspfirm.cdc`. Without
   this file, there is no sound. To dump the file with Luma3DS, do these
   steps one time:
   1. Push L, Down and SELECT at the same time. The Rosalina menu opens.
   2. Select **Miscellaneous options**.
   3. Select **Dump DSP firmware**.

The script does these steps:

1. It examines the ROM.
2. It builds the desktop tool.
3. It makes the native code from your ROM.
4. It makes the HOME Menu icon and the jingle from your ROM. The jingle is
   the start of the title music.
5. It builds makerom and bannertool, if necessary.
6. It makes `mariopaint.cia` and `mariopaint.3dsx`, with your ROM in their
   RomFS.

The default icon is the undo dog. To use a different icon, set `ICON`, for
example `ICON=heart tools/build_cia.sh ...`. The icons are: `undodog`,
`heart`, `star`, `mushroom`, `flower`, `gameboy`, `dog`, `cat`, `plane`,
`car`, `paintball` and `glove`.

The CIA runs at 804 MHz, with the L2 cache and the 124 MB memory mode.

### Banner logo

The HOME Menu banner uses `res/3ds/logo.png`. This is the Japanese
*Mario Paint* logo from [Logopedia](https://logos.fandom.com/wiki/Mario_Paint).
`tools/make_banner.py` removes the Japanese characters and makes the white
background transparent.

To use a different logo, save it as `res/3ds/local/logo.png`. On macOS, a
`.webp` file is also possible: the script changes it to PNG with `sips`. Git
ignores the `res/3ds/local/` folder.

### Build by hand

```
tools/gen/gen.sh "Mario Paint (Japan, USA).sfc"                 # native code (the desktop build is necessary)
python3 tools/make_rom_assets.py "Mario Paint (Japan, USA).sfc" # icon, jingle and banner, into res/3ds/local
make -f Makefile.3ds ROM="Mario Paint (Japan, USA).sfc"         # makes mariopaint.3dsx, with the ROM in it
make -f Makefile.3ds cia ROM="Mario Paint (Japan, USA).sfc"     # makes mariopaint.cia (makerom and bannertool on PATH or in .tools/)
```

## Use the 3DS version

### Controls

| Control | Function |
|---|---|
| Stylus | Moves the cursor and pushes the left button. Draws connected strokes. |
| L or R (hold) | Changes to the other stroke style while you hold it. The dotted style keeps a gap between the dots at all speeds. |
| D-pad, A, B, X or Y (hold), with the stylus | Pushes the right button. On the canvas, the right button is undo. In the music composer, it removes the last note. |
| ZL or ZR | Undo (the dog). |
| C-stick or Circle Pad | Moves the magnified view on the top screen. When you touch the canvas, the view goes back to the cursor. |
| START | Opens the menu: resume, save states, settings, about, save and quit. |
| B | Goes back, in the menus. |
| START and SELECT | Saves and quits. |

### Bottom screen

The bottom screen shows the game picture at 1:1. There is a strip on each
side. In left-handed mode, the strips change sides. The strips have these
buttons:

- **LINES / DOTS**: Sets the stroke style.
- **ZOOM**: Sets the magnification of the top screen: 3x, 4x or 6x.
- **SAVE PHOTO**: Saves the picture as a photo (640 x 480, the picture at 2x)
  in `sdmc:/DCIM/100NIN03/HNI_####.JPG`. You can see the photo in the album
  of the 3DS Camera application.
- **SAVE SONG**: In the music composer, this button replaces SAVE PHOTO. It
  pushes the PLAY button of the game and records the song from the start. The
  recording stops 1 second after the end of the song. The button saves the
  song as an MP3 file (160 kbps, stereo) in
  `sdmc:/Music/Mario Paint/SONG_####.MP3`. You can play the song in the 3DS
  Sound application.

  To stop the recording before the end, push the button again (REC/STOP).
  With LOOP on, you must do this.
- **SAVE STATE**: Opens five save-state slots, as in an emulator. SAVE keeps
  the full game at that time, with a thumbnail. LOAD puts the game back to
  that time. Before LOAD, you must confirm. The battery save of the game
  stays in one file.

The remaining area of the strips is part of the game. Thus, you can easily
touch the edges of the canvas.

### Top screen

The top screen shows a magnified view around the cursor. It also shows the
tool, the colours, the stroke style, the zoom and the fps. The stroke style
is yellow while you hold L or R.

### Settings

To open the settings, push START and select Settings. The settings are:

- the default stroke style
- the zoom
- the volume
- left-handed or right-handed mode
- the fps line

The software keeps the settings in `settings.ini`.

### Files on the SD card

All the files are in `sdmc:/3ds/mariopaint/`.

| File | Content |
|---|---|
| `mariopaint.srm` | The battery save. |
| `slot1.state` to `slot5.state` | The save states. |
| `slot1.thm` to `slot5.thm` | The thumbnails of the save states. |
| `settings.ini` | The settings. |
| `log.txt` | The startup steps, the fps (one time each second) and the exit times. |

The software writes the battery save only when it changes. It also writes it
when the 3DS goes to sleep or to the HOME Menu, and when the software stops.
It writes a temporary file first. Thus, a power loss does not cause damage to
the save.

Each save state contains the CRC32 of the ROM. The software does not load a
state from a different ROM or a different state format.

When you report a problem, include `log.txt`.

### Test mode

This mode is for tests in an emulator. To start it, put a file with the name
`debug-shots` in `sdmc:/3ds/mariopaint/`. The software then saves the two
screens as BMP files each 10 seconds. It also does these steps
automatically:

1. It saves a photo.
2. It records 5 seconds of sound.
3. It saves a state in slot 5.
4. It loads that state.
5. It quits.

## Desktop build (development)

### Build and run

You must have CMake and SDL2 (`brew install cmake sdl2`). Without SDL2, the
build makes only the headless tool.

```
cmake -S . -B build && cmake --build build -j
tools/gen/gen.sh "Mario Paint (Japan, USA).sfc"   # optional: makes the native code (approximately 40 s)
cmake -S . -B build && cmake --build build -j     # adds gen/ to the build
./build/mp "Mario Paint (Japan, USA).sfc"         # SNES Mouse (the window captures the mouse)
./build/mp --touch "Mario Paint (Japan, USA).sfc" # stylus emulation: the cursor follows the pointer, connected strokes
```

Push Esc to release the mouse. Push Esc again to quit. Push F12 to save a
screenshot in `scratch/`.

### Correctness checks

| Command | Function |
|---|---|
| `mp --validate rom` | Compares each call of a native routine with the ROM routine. It keeps a copy of the state, runs the two versions, and compares the memory and the registers. It reports each difference and puts the state back. |
| `mp --verify rom` | Runs a second instance with only ROM code and compares the frames. The native timing is approximate, thus this check shows mostly differences of ±1 frame near loading. |
| `mp --ppu=2 rom` | Draws each line with the fast PPU renderer and with the reference PPU renderer, and compares the two lines. |
| `mp --cycles-check rom` | Compares bulk cycle steps with single cycle steps. The result must be bit-exact. |
| `mp --headless --render-thread rom` | Draws on a render thread from the PPU log, as on the 3DS. Use `tools/pngdiff.py` to compare the screenshots. |
| `mp --headless --ui --script=F rom` | Runs the 3DS interface. In the script, `uitap 304 120` pushes SAVE and `hold l` holds L. The screenshots show the two 3DS screens. The photos go to `<out>/DCIM`. |
| `mp --headless --audio-hash rom` | Shows a hash of the sound output. Use it to make sure that changes to the APU or the DSP are bit-exact. |
| `mp --reference rom` | Runs only ROM code, without native code. |
| `--gen-disable=ADDR,..`, `--gen-only=..`, `--disable=..`, `--only=..` | Select the generated routines and the hand ports that run natively. |
| `MP_WATCH=1 mp ...` | Reports when the execution goes out of the ROM, with the last native calls. |
| `MP_INTERP_PROFILE=1 mp ...` | Shows the addresses that the interpreter runs most. These addresses have no native code. |

### Headless runs, scripts and recordings

```
mp --headless --frames=3000 --shot=600,2999 rom          # screenshots in scratch/
mp --headless --script=tests/scripts/canvas_tour.txt rom # scripted input (refer to src/runtime/script.h)
mp --record=run.mpm rom / mp --replay=run.mpm rom        # records the input / plays it again
mp --headless --dump=1000 rom                            # memory dump (examine it with tools/memdump.py)
```

## Port a routine by hand

1. Read the routine in the disassembly (`refs/mp-disasm`, refer to the next
   section).
2. Write `mp_XXXXXX()` in `src/game/bankNN.c`:
   - Read ROM tables with `ROM8` and `ROM16`. Do not copy ROM data into the
     source code.
   - Read WRAM with `RAM8` and `RAM16`.
   - Read and write the hardware with `rt_read8` and `rt_write8`.
   - Make the registers that the callers use equal to the registers of the
     original. Put the registers that the callers do not use in the `ignore`
     mask of the port.
3. Add the port to `src/game/ports.c`. Hand ports have priority over
   generated routines.
4. Run `--validate` with the scripts and the demos that use the routine.

## Reference disassembly

You must use asar 1.81. Versions 1.71 and 1.9x do not make the same ROM.

```
git clone https://github.com/Yoshifanatic1/Mario-Paint-Disassembly refs/mp-disasm
git clone --depth 1 --branch v1.81 https://github.com/RPGHacker/asar .tools/asar-1.81
cmake -S .tools/asar-1.81/src -B .tools/asar-1.81/build -DASAR_GEN_LIB=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build .tools/asar-1.81/build --target asar-standalone
tools/build_disasm.sh "Mario Paint (Japan, USA).sfc"   # the result must be OK (byte-identical)
```

## Credits

- **Hardware layer:** [LakeSnes](https://github.com/angelo-wf/LakeSnes) by
  angelo_wf (MIT), in `src/snes`. Additions: the SNES Mouse, native-code
  hooks, a tracer hook, a scanline renderer for modes 0 and 1, and bulk cycle
  steps.
- **MP3 encoder:** [shine](https://github.com/toots/shine) (GNU LGPL v2), in
  `src/third_party/shine` without changes, with its license. The 3DS build
  links it statically. The source code of shine and of this port is in this
  repository. Thus, you can build the port again with a changed shine.
- **Font:** [monogram](https://datagoblin.itch.io/monogram) by datagoblin
  (CC0), in `src/platform/font.h`, made with `tools/make_font.py`.
- **Right click:** the idea of the "Mario Paint - Right Click Patch" from
  romhacking.net (hack 6509). It switches on the game's hidden right-click
  mode. The port does not change the ROM: the runtime switches the mode on
  (`rt_setRightClickMode`).
- **Logo:** `res/3ds/logo.png`, the Japanese *Mario Paint* logo, from
  [Logopedia](https://logos.fandom.com/wiki/Mario_Paint)
  ([image](https://static.wikia.nocookie.net/logopedia/images/3/30/MarioPaintJapan.png)).
- **Reference:** [Mario Paint Disassembly](https://github.com/Yoshifanatic1/Mario-Paint-Disassembly)
  by Yoshifanatic1 (GPL-3.0, not in this repository).

This is an unofficial fan project. It is not affiliated with Nintendo, and
Nintendo does not endorse it.

## License

The code and the art of this port are under the
[BSD Zero Clause License](LICENSE) (0BSD). You can use, copy, change and
distribute them for all purposes. You do not have to keep a notice.

These files have their own licenses. The 0BSD license does not apply to them:

| Files | License |
|---|---|
| `src/snes/` (LakeSnes) | MIT, refer to `src/snes/LICENSE-LakeSnes.txt`. Keep this notice with these files and with builds that contain them. |
| `src/third_party/shine/` (shine) | GNU LGPL v2, refer to `src/third_party/shine/COPYING`. If you distribute a build, also supply the shine source code (or a link to it), and let users link the build again with a changed shine. |
| `src/platform/font.h` (monogram) | CC0 (public domain), refer to `src/platform/LICENSE-monogram.txt`. |
| `res/3ds/logo.png`, `docs/images/title.png` | *Mario Paint* artwork. Not covered by a license from this project. |

The 0BSD license also does not apply to the ROM, or to files that you make
from it: `gen/`, `res/3ds/local/`, `mariopaint.cia` and `mariopaint.3dsx`.
