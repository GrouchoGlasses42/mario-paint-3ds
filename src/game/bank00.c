// Native ports of bank $00 routines.
//
// Each port names its ROM routine by address; data tables are read from the
// ROM at runtime with ROM8/ROM16.
#include "rt.h"
#include "cpu_ops.h"
#include "wram.h"

// $00:815B (JSR from the NMI handler; 8-bit A/X)
// While the busy clock is up, animate the cursor sprite through its four
// frames, one step every 32 frames, and set its large-size bit.
void mp_00815B(void) {
  uint8_t active = RAM8(W_CLOCK_CURSOR_ACTIVE);
  CPU_SET_A8(active);
  CPU_SET_NZ8(active);
  if(!active) return;

  uint8_t t = RAM8(W_FRAME_COUNTER);
  g_cpu->c = (t >> 3) & 1;            // last bit shifted out by LSR x4
  uint8_t x = (t >> 4) & 0x06;        // frame index * 2
  CPU_SET_X8(x);
  RAM8(W_OAM_BUFFER + OAM_TILE) = ROM8(0x00817F + x);
  RAM8(W_OAM_BUFFER + OAM_PROP) = ROM8(0x008180 + x);
  uint8_t hi = RAM8(W_OAM_HIGH_BUFFER) | 0x02;
  RAM8(W_OAM_HIGH_BUFFER) = hi;
  CPU_SET_A8(hi);
  CPU_SET_NZ8(hi);
}

// $00:8187 (JSR from the NMI handler; 8-bit A/X)
// Cursor shake: when enabled and the timer has gone negative, alternate the
// cursor sprite between two offsets/tiles from a 2-entry table. Each entry is
// {dx, dy, tile, next timer}.
void mp_008187(void) {
  uint8_t enabled = RAM8(W_CURSOR_SHAKE_ENABLE);
  CPU_SET_A8(enabled);
  CPU_SET_NZ8(enabled);
  if(!enabled) return;

  uint8_t timer = RAM8(W_CURSOR_SHAKE_TIMER);
  CPU_SET_A8(timer);
  CPU_SET_NZ8(timer);
  if(!(timer & 0x80)) return;

  g_cpu->c = 0;
  uint8_t step = op_adc8(RAM8(W_CURSOR_SHAKE_STEP), 4);
  op_cmp8(step, 8);
  if(step >= 8) {
    step = 0;
    CPU_SET_NZ8(step);
  }
  RAM8(W_CURSOR_SHAKE_STEP) = step;
  CPU_SET_X8(step);

  uint32_t entry = 0x0081C2 + step;
  g_cpu->c = 0;
  RAM8(W_OAM_BUFFER + OAM_X) = op_adc8(ROM8(entry + 0), RAM8(W_OAM_BUFFER + OAM_X));
  g_cpu->c = 0;
  RAM8(W_OAM_BUFFER + OAM_Y) = op_adc8(ROM8(entry + 1), RAM8(W_OAM_BUFFER + OAM_Y));
  RAM8(W_OAM_BUFFER + OAM_TILE) = ROM8(entry + 2);
  uint8_t next = ROM8(entry + 3);
  RAM8(W_CURSOR_SHAKE_TIMER) = next;
  CPU_SET_A8(next);
  CPU_SET_NZ8(next);
}
