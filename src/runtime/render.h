// Threaded rendering: the emulated PPU logs every access that changes
// rendering state, plus line and frame events, and a render thread replays the
// log on its own PPU copy, drawing RGB565 frames. Replaying the same accesses
// in the same order produces the same picture as drawing inline. On the New
// 3DS the render thread runs on core 2, so drawing costs the emulation core
// nothing.
#ifndef RENDER_THREAD_H
#define RENDER_THREAD_H

#include <stdbool.h>
#include <stdint.h>

#include "snes.h"

#define RENDER_W 256
#define RENDER_H 224

// Frame layouts
enum {
  RENDER_ROWS = 0,        // RENDER_W x RENDER_H, row-major
  RENDER_3DS_BOTTOM = 1,  // 3DS bottom framebuffer columns 32..287: 256 columns
                          // of 240 pixels (bottom to top), picture at y offset 8
};
#define RENDER_3DS_COLUMN 240

typedef struct Render Render;

// Start rendering snes's PPU on a thread (core: 3DS core id, ignored on
// desktop). Call while the emulation is not running. Returns NULL if no
// thread could be created (the PPU then keeps drawing inline).
Render* render_start(Snes* snes, int core, int layout);
void render_stop(Render* r);
// The newest completed frame (RGB565, in the chosen layout), or NULL
// if none was completed since the last call. Valid until the next call.
const uint16_t* render_latest(Render* r);
// The newest completed frame, even if already returned (tests, screenshots).
const uint16_t* render_frame(Render* r);
// Wait until everything logged so far has been replayed (tests).
void render_drain(Render* r);
// Never skip drawing a frame (tests: every frame is drawn, however late).
extern bool render_noSkip;
// Frames drawn / skipped because the render thread was behind.
void render_stats(Render* r, uint32_t* drawn, uint32_t* skipped);

#endif
