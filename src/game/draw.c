// Canvas drawing: freehand stroke enhancements (see rt_setStrokeMode).
//
// The game has an unused connected-stroke mode ($09D4): each frame it draws
// a line from the previous cursor position with the line tool's routine
// instead of a single brush stamp. On the SNES this is too slow (each stamp
// costs about 0.4 frames, so a long segment takes many frames and the game
// drops strokes), and every stroke starts with an 8-frame copy of the canvas
// to the undo buffer. Both only compute in WRAM, so with strokes enhanced they
// run with emulated time stopped: same result, but instant.
//
// Connected strokes stamp the brush along the segment with a spacing that
// suits the brush size (the line routine stamps every pixel, which for big
// brushes is mostly overdraw and costly natively). Dotted strokes (L/R) keep
// a minimum gap between stamps, so they are dotted at any speed.
#include <stdlib.h>

#include "rt.h"
#include "gen_rt.h"

#define DP16(off) RAM16((g_cpu->dp + (off)) & 0xffff)
static inline void DP16_SET(uint16_t off, uint16_t v) { RAM16_SET((g_cpu->dp + off) & 0xffff, v); }

#define G_TOOL 0x04D0    // byte: 0-2 pencil/brushes, 3 Mario brush, 4 spray, ...
#define G_ERASER 0x1992  // word: eraser selected

// Run the original routine this port replaces (the port was entered by a JSR
// whose return address is on the stack), optionally with time stopped.
static void runOriginal(uint32_t adr, bool frozen) {
  Cpu* c = g_cpu;
  uint16_t ret = RAM16((c->sp + 1) & 0xffff);  // JSR return address - 1
  PUSH16(c, ret);  // the original's RTS pops this; the port's RTS the real one
  if(frozen) rt_callFrozen(adr);
  else rt_callOriginal(adr);
  c->k = adr >> 16;
}

static uint16_t returnAddress(void) { return RAM16((g_cpu->sp + 1) & 0xffff); }

// Last freehand dot (each dotted frame stamps at the cursor via $00:B051,
// called from $00:AAF7), where lines resume after a switch from dots.
static int lastDotX, lastDotY;

// Brush stamp size in pixels (measured: pencil 2, medium 8, large 14, Mario
// brush 16, spray 14).
static int brushSize(void) {
  if(RAM16(G_ERASER)) return 8;
  switch(RAM8(G_TOOL)) {
    case 0: return 2;
    case 1: return 8;
    case 2: return 14;
    case 3: return 16;
    case 4: return 14;
    default: return 2;
  }
}

// One brush stamp at (x, y): the game's stamp routine $00:B051, time stopped.
static void stamp(int x, int y) {
  Cpu* c = g_cpu;
  DP16_SET(0x86, (uint16_t) x);
  DP16_SET(0x88, (uint16_t) y);
  PUSH16(c, 0xAFB4);  // a return address inside the line routine (not the freehand one)
  rt_callFrozen(0x00B051);
  c->k = 0;
}

// $00:AF5A (JSR; 16-bit A/X): line of brush stamps from ($3E, $40) to
// ($42, $44). For a connected freehand stroke (called from the line tool body
// at $00:AB1F with $09D4 set): stamps every `spacing` pixels plus the end
// point, time stopped; the start point is the previous segment's end, already
// stamped. The line tool and shapes run the original with its timing.
void mp_00AF5A(void) {
  if(!(RAM16(STROKE_FLAG_ADR) != 0 && returnAddress() == 0xAB21)) {
    runOriginal(0x00AF5A, false);
    return;
  }
  rt_noteEnhanced();
  int x0 = (int16_t) DP16(0x3E), y0 = (int16_t) DP16(0x40);
  int x1 = (int16_t) DP16(0x42), y1 = (int16_t) DP16(0x44);
  if(rt_takeStrokeResync()) {
    // lines again after dots, mid-stroke: the game's start point is where
    // the dots began; continue from the last dot instead
    x0 = lastDotX;
    y0 = lastDotY;
  }
  int dx = x1 - x0, dy = y1 - y0;
  int n = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
  // close enough for smooth edges; on very fast segments (more than ~24
  // stamps) a bit wider, up to about half the brush, to bound the work
  int size = brushSize();
  int base = size <= 2 ? 1 : size <= 8 ? 2 : size <= 14 ? 3 : 4;
  int widest = size <= 2 ? 2 : size / 2 - 1;  // pencil: 2-pixel stamps 2 apart still touch
  int spacing = (n + 23) / 24;
  if(spacing < base) spacing = base;
  if(spacing > widest) spacing = widest;
  if(n == 0) {
    stamp(x0, y0);  // stroke start
  } else {
    for(int i = spacing; i < n; i += spacing) {
      // nearest pixel on the segment (rounded)
      int x = x0 + (2 * dx * i + (dx < 0 ? -n : n)) / (2 * n);
      int y = y0 + (2 * dy * i + (dy < 0 ? -n : n)) / (2 * n);
      stamp(x, y);
    }
    stamp(x1, y1);
  }
  // the original leaves the current point at the end
  DP16_SET(0x3E, (uint16_t) x1);
  DP16_SET(0x40, (uint16_t) y1);
}

// $00:B051 (JSR; 16-bit A/X): one brush stamp at ($86, $88). Dotted freehand
// strokes (called from $00:AAF7, the freehand handler, with strokes
// enhanced): skip the stamp while it would touch the previous dot, so strokes
// are dotted at any speed (the original only leaves gaps when the cursor moves
// faster than the brush size per frame).
void mp_00B051(void) {
  static int lastX, lastY;
  static uint32_t lastFrame;
  if(returnAddress() == 0xAAF9) {
    lastDotX = (int16_t) DP16(0x86);
    lastDotY = (int16_t) DP16(0x88);
  }
  if(returnAddress() == 0xAAF9 && rt_strokesEnhanced() && RAM16(STROKE_FLAG_ADR) == 0) {
    int x = (int16_t) DP16(0x86), y = (int16_t) DP16(0x88);
    uint32_t frame = g_snes->frames;
    int gap = brushSize() * 3 / 2 + 3;
    bool sameStroke = frame - lastFrame <= 2;
    lastFrame = frame;
    rt_noteEnhanced();
    if(sameStroke && abs(x - lastX) < gap && abs(y - lastY) < gap) return;  // too close to the last dot
    lastX = x;
    lastY = y;
  }
  runOriginal(0x00B051, false);
}

// $00:8B03 (JSR): copy the canvas to the undo buffer ($7F:A000, 24 KB).
void mp_008B03(void) {
  if(rt_strokesEnhanced()) rt_noteEnhanced();  // same result, but no time passes
  runOriginal(0x008B03, rt_strokesEnhanced());
}
