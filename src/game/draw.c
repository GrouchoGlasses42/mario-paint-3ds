// Canvas drawing: freehand stroke enhancements (see rt_setStrokeMode).
//
// The game has an unused connected-stroke mode ($09D4): each frame it draws
// a line from the previous cursor position with the line tool's routine
// instead of a single brush stamp. On the SNES this is too slow (each stamp
// costs about 0.4 frames, so a long segment takes many frames and the game
// drops strokes), and every stroke starts with an 8-frame copy of the canvas
// to the undo buffer. Both only compute in WRAM, so with strokes enhanced they
// run with emulated time stopped: same result, but instant.
#include "rt.h"
#include "gen_rt.h"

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

// $00:AF5A (JSR; 16-bit A/X): line of brush stamps from ($3E, $40) to
// ($42, $44). Frozen only when called for a connected freehand stroke (from
// the line tool body at $00:AB1F, with $09D4 set); the line tool and shapes
// keep their original timing.
void mp_00AF5A(void) {
  runOriginal(0x00AF5A, RAM16(STROKE_FLAG_ADR) != 0 && returnAddress() == 0xAB21);
}

// $00:8B03 (JSR): copy the canvas to the undo buffer ($7F:A000, 24 KB).
void mp_008B03(void) {
  runOriginal(0x008B03, rt_strokesEnhanced());
}
