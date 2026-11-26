// Flag-exact helpers for ports whose register results must match the ROM
// routine (see Port.ignore in rt.h). Decimal mode is never used by the game.
#ifndef CPU_OPS_H
#define CPU_OPS_H

#include "rt.h"

// ADC, 8-bit, using and updating the carry flag. Sets N, V, Z, C.
static inline uint8_t op_adc8(uint8_t a, uint8_t b) {
  int r = a + b + g_cpu->c;
  g_cpu->v = (~(a ^ b) & (a ^ r) & 0x80) != 0;
  g_cpu->c = r > 0xff;
  CPU_SET_NZ8((uint8_t) r);
  return (uint8_t) r;
}

// CMP, 8-bit. Sets N, Z, C.
static inline void op_cmp8(uint8_t a, uint8_t b) {
  g_cpu->c = a >= b;
  CPU_SET_NZ8((uint8_t) (a - b));
}

#endif
