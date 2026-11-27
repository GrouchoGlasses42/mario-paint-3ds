// Runtime support for generated code (gen/, produced from the user's ROM by
// tools/gen/recomp.py at build time; never committed).
//
// Generated routines operate directly on the 65816 register file (Cpu) and the
// emulated memory, so they can be mixed freely with the interpreter:
//   - every routine returns GEN_OK after performing its own RTS/RTL/RTI, or
//     GEN_BAIL with cpu->pc/k pointing at the next instruction to execute; the
//     caller then unwinds and the interpreter resumes at exactly that point.
//   - cycles are accumulated in g_cyc and flushed to the hardware before I/O
//     accesses and at sync points (loop back-edges, calls), where interrupts
//     are serviced and frame boundaries are handed to the frontend.
#ifndef GEN_RT_H
#define GEN_RT_H

#include <stdbool.h>
#include <stdint.h>

#include "rt.h"
#include "cpu.h"
#include "cart.h"

enum { GEN_OK = 0, GEN_BAIL = 1, GEN_NORESUME = 2 };  // NORESUME: no resume entry at c->pc

typedef int (*GenFn)(int resume);  // resume = 0: run from the entry; 1: re-enter at c->pc

typedef struct GenFunc {
  uint32_t adr;
  uint8_t m, x;     // entry state this variant was generated for
  GenFn fn;
} GenFunc;

extern const GenFunc g_genFuncs[];
extern const int g_numGenFuncs;
extern const uint32_t g_genRomCrc;   // CRC32 of the ROM gen/ was made from (0: no generated code)
// Resume entries: labels inside generated routines where native execution can
// be re-entered after a bail (adr/m/x = label and its state; fn = routine).
extern const GenFunc g_genResume[];
extern const int g_numGenResume;
// Per g_genFuncs index: 1 = generated code may call this variant directly,
// 0 = route the call through the dispatcher (validation, disabled variants).
extern uint8_t* g_genDirect;

extern int g_cyc;               // pending master cycles not yet run on the hardware

// Implemented in rt.c.
void rt_flush(void);                       // run pending cycles (no interrupts)
int rt_sync(void);                         // flush, then service interrupts / frame yield (c->pc = resume point);
                                           // GEN_BAIL if an interrupt handler did not return there
uint8_t rt_busRead(uint32_t ea);           // I/O and other non-fast-path reads (flushes first)
void rt_busWrite(uint32_t ea, uint8_t v);  // I/O and other non-fast-path writes (flushes first)
int rt_call(uint32_t target);              // after the return address is pushed: run target (generated or interpreted)
int rt_jump(void);                         // tail jump to c->k:c->pc in the same stack frame
int rt_callOriginal(uint32_t target);      // like rt_call, but never a hand port (for ports wrapping the original)
int rt_callFrozen(uint32_t target);        // rt_callOriginal with emulated time stopped (pure WRAM computation only)
int rt_wai(void);
int rt_genIndex(uint32_t adr, bool m, bool x);  // -1 if no generated variant

extern uint64_t g_nativeOps, g_interpOps;  // instruction counters (statistics)
#define CYC(n) (g_cyc += (n), g_nativeOps++)

// ---------------------------------------------------------------------------
// Memory. Fast paths: WRAM and LoROM ROM; everything else via the bus.

static inline uint8_t R8(uint32_t ea) {
  uint8_t bank = ea >> 16;
  uint16_t a = (uint16_t) ea;
  if(!(bank & 0x40)) {  // 00-3F, 80-BF
    if(a < 0x2000) return g_snes->ram[a];
    if(a >= 0x8000) return g_snes->cart->rom[(((bank & 0x7f) << 15) | (a & 0x7fff)) & (g_snes->cart->romSize - 1)];
  } else if(bank == 0x7e || bank == 0x7f) {
    return g_snes->ram[ea & 0x1ffff];
  }
  return rt_busRead(ea);
}

static inline void W8(uint32_t ea, uint8_t v) {
  uint8_t bank = ea >> 16;
  uint16_t a = (uint16_t) ea;
  if(!(bank & 0x40)) {
    if(a < 0x2000) { g_snes->ram[a] = v; return; }
  } else if(bank == 0x7e || bank == 0x7f) {
    g_snes->ram[ea & 0x1ffff] = v;
    return;
  }
  rt_busWrite(ea, v);
}

// 16-bit accesses: "L" increments the 24-bit address, "D" wraps within bank 0
// (direct page and stack relative modes).
static inline uint16_t R16L(uint32_t ea) { return R8(ea) | (R8((ea + 1) & 0xffffff) << 8); }
static inline uint16_t R16D(uint32_t ea) { return R8(ea) | (R8((ea + 1) & 0xffff) << 8); }
static inline void W16L(uint32_t ea, uint16_t v) { W8(ea, v & 0xff); W8((ea + 1) & 0xffffff, v >> 8); }
static inline void W16D(uint32_t ea, uint16_t v) { W8(ea, v & 0xff); W8((ea + 1) & 0xffff, v >> 8); }

// Effective addresses (c = g_cpu).
#define EA_DP(c, o)    (((c)->dp + (o)) & 0xffff)
#define EA_DPX(c, o)   (((c)->dp + (o) + (c)->x) & 0xffff)
#define EA_DPY(c, o)   (((c)->dp + (o) + (c)->y) & 0xffff)
#define EA_ABS(c, a)   (((uint32_t) (c)->db << 16) | (a))
#define EA_ABSX(c, a)  ((((uint32_t) (c)->db << 16) + (a) + (c)->x) & 0xffffff)
#define EA_ABSY(c, a)  ((((uint32_t) (c)->db << 16) + (a) + (c)->y) & 0xffffff)
#define EA_LONGX(c, a) (((a) + (c)->x) & 0xffffff)
#define EA_SR(c, o)    (((c)->sp + (o)) & 0xffff)
static inline uint32_t EA_IDP(Cpu* c, uint8_t o) { return ((uint32_t) c->db << 16) + R16D(EA_DP(c, o)); }
static inline uint32_t EA_IDPX(Cpu* c, uint8_t o) { return ((uint32_t) c->db << 16) + R16D(EA_DPX(c, o)); }
static inline uint32_t EA_IDPY(Cpu* c, uint8_t o) { return ((((uint32_t) c->db << 16) + R16D(EA_DP(c, o))) + c->y) & 0xffffff; }
static inline uint32_t EA_IDPL(Cpu* c, uint8_t o) { uint32_t a = EA_DP(c, o); return R16D(a) | ((uint32_t) R8((a + 2) & 0xffff) << 16); }
static inline uint32_t EA_IDPLY(Cpu* c, uint8_t o) { return (EA_IDPL(c, o) + c->y) & 0xffffff; }
static inline uint32_t EA_ISRY(Cpu* c, uint8_t o) { return ((((uint32_t) c->db << 16) + R16D(EA_SR(c, o))) + c->y) & 0xffffff; }

// ---------------------------------------------------------------------------
// Stack (native mode).
static inline void PUSH8(Cpu* c, uint8_t v) { W8(c->sp, v); c->sp--; }
static inline uint8_t PULL8(Cpu* c) { c->sp++; return R8(c->sp); }
static inline void PUSH16(Cpu* c, uint16_t v) { PUSH8(c, v >> 8); PUSH8(c, v & 0xff); }
static inline uint16_t PULL16(Cpu* c) { uint8_t lo = PULL8(c); return lo | (PULL8(c) << 8); }

// ---------------------------------------------------------------------------
// Flags and registers.
static inline void NZ8(Cpu* c, uint8_t v) { c->z = v == 0; c->n = v & 0x80; }
static inline void NZ16(Cpu* c, uint16_t v) { c->z = v == 0; c->n = v & 0x8000; }
static inline void SETA8(Cpu* c, uint8_t v) { c->a = (c->a & 0xff00) | v; }

static inline uint8_t GETP(Cpu* c) {
  return (c->n << 7) | (c->v << 6) | (c->mf << 5) | (c->xf << 4) | (c->d << 3) | (c->i << 2) | (c->z << 1) | c->c;
}
static inline void SETP(Cpu* c, uint8_t v) {
  c->n = v & 0x80; c->v = v & 0x40; c->mf = v & 0x20; c->xf = v & 0x10;
  c->d = v & 8; c->i = v & 4; c->z = v & 2; c->c = v & 1;
  if(c->xf) { c->x &= 0xff; c->y &= 0xff; }
}

// ALU (semantics identical to LakeSnes, including decimal mode).
static inline void ADC8(Cpu* c, uint8_t value) {
  int result;
  if(c->d) {
    result = (c->a & 0xf) + (value & 0xf) + c->c;
    if(result > 0x9) result = ((result + 0x6) & 0xf) + 0x10;
    result = (c->a & 0xf0) + (value & 0xf0) + result;
  } else {
    result = (c->a & 0xff) + value + c->c;
  }
  c->v = (c->a & 0x80) == (value & 0x80) && (value & 0x80) != (result & 0x80);
  if(c->d && result > 0x9f) result += 0x60;
  c->c = result > 0xff;
  SETA8(c, result & 0xff);
  NZ8(c, result & 0xff);
}
static inline void ADC16(Cpu* c, uint16_t value) {
  int result;
  if(c->d) {
    result = (c->a & 0xf) + (value & 0xf) + c->c;
    if(result > 0x9) result = ((result + 0x6) & 0xf) + 0x10;
    result = (c->a & 0xf0) + (value & 0xf0) + result;
    if(result > 0x9f) result = ((result + 0x60) & 0xff) + 0x100;
    result = (c->a & 0xf00) + (value & 0xf00) + result;
    if(result > 0x9ff) result = ((result + 0x600) & 0xfff) + 0x1000;
    result = (c->a & 0xf000) + (value & 0xf000) + result;
  } else {
    result = c->a + value + c->c;
  }
  c->v = (c->a & 0x8000) == (value & 0x8000) && (value & 0x8000) != (result & 0x8000);
  if(c->d && result > 0x9fff) result += 0x6000;
  c->c = result > 0xffff;
  c->a = result;
  NZ16(c, c->a);
}
static inline void SBC8(Cpu* c, uint8_t value) {
  value ^= 0xff;
  int result;
  if(c->d) {
    result = (c->a & 0xf) + (value & 0xf) + c->c;
    if(result < 0x10) result = (result - 0x6) & ((result - 0x6 < 0) ? 0xf : 0x1f);
    result = (c->a & 0xf0) + (value & 0xf0) + result;
  } else {
    result = (c->a & 0xff) + value + c->c;
  }
  c->v = (c->a & 0x80) == (value & 0x80) && (value & 0x80) != (result & 0x80);
  if(c->d && result < 0x100) result -= 0x60;
  c->c = result > 0xff;
  SETA8(c, result & 0xff);
  NZ8(c, result & 0xff);
}
static inline void SBC16(Cpu* c, uint16_t value) {
  value ^= 0xffff;
  int result;
  if(c->d) {
    result = (c->a & 0xf) + (value & 0xf) + c->c;
    if(result < 0x10) result = (result - 0x6) & ((result - 0x6 < 0) ? 0xf : 0x1f);
    result = (c->a & 0xf0) + (value & 0xf0) + result;
    if(result < 0x100) result = (result - 0x60) & ((result - 0x60 < 0) ? 0xff : 0x1ff);
    result = (c->a & 0xf00) + (value & 0xf00) + result;
    if(result < 0x1000) result = (result - 0x600) & ((result - 0x600 < 0) ? 0xfff : 0x1fff);
    result = (c->a & 0xf000) + (value & 0xf000) + result;
  } else {
    result = c->a + value + c->c;
  }
  c->v = (c->a & 0x8000) == (value & 0x8000) && (value & 0x8000) != (result & 0x8000);
  if(c->d && result < 0x10000) result -= 0x6000;
  c->c = result > 0xffff;
  c->a = result;
  NZ16(c, c->a);
}
static inline void CMP8(Cpu* c, uint8_t r, uint8_t v) { int res = r - v; c->c = res >= 0; NZ8(c, res & 0xff); }
static inline void CMP16(Cpu* c, uint16_t r, uint16_t v) { int res = r - v; c->c = res >= 0; NZ16(c, res & 0xffff); }
static inline void BIT8(Cpu* c, uint8_t v) { c->z = (c->a & v & 0xff) == 0; c->n = v & 0x80; c->v = v & 0x40; }
static inline void BIT16(Cpu* c, uint16_t v) { c->z = (c->a & v) == 0; c->n = v & 0x8000; c->v = v & 0x4000; }

static inline uint8_t ASL8(Cpu* c, uint8_t v) { c->c = v & 0x80; v <<= 1; NZ8(c, v); return v; }
static inline uint16_t ASL16(Cpu* c, uint16_t v) { c->c = v & 0x8000; v <<= 1; NZ16(c, v); return v; }
static inline uint8_t LSR8(Cpu* c, uint8_t v) { c->c = v & 1; v >>= 1; NZ8(c, v); return v; }
static inline uint16_t LSR16(Cpu* c, uint16_t v) { c->c = v & 1; v >>= 1; NZ16(c, v); return v; }
static inline uint8_t ROL8(Cpu* c, uint8_t v) { int r = (v << 1) | c->c; c->c = r & 0x100; NZ8(c, r & 0xff); return r & 0xff; }
static inline uint16_t ROL16(Cpu* c, uint16_t v) { int r = (v << 1) | c->c; c->c = r & 0x10000; NZ16(c, r & 0xffff); return r & 0xffff; }
static inline uint8_t ROR8(Cpu* c, uint8_t v) { bool cr = v & 1; v = (v >> 1) | (c->c << 7); c->c = cr; NZ8(c, v); return v; }
static inline uint16_t ROR16(Cpu* c, uint16_t v) { bool cr = v & 1; v = (v >> 1) | (c->c << 15); c->c = cr; NZ16(c, v); return v; }
static inline uint8_t INC8(Cpu* c, uint8_t v) { v++; NZ8(c, v); return v; }
static inline uint16_t INC16(Cpu* c, uint16_t v) { v++; NZ16(c, v); return v; }
static inline uint8_t DEC8(Cpu* c, uint8_t v) { v--; NZ8(c, v); return v; }
static inline uint16_t DEC16(Cpu* c, uint16_t v) { v--; NZ16(c, v); return v; }
static inline uint8_t TSB8(Cpu* c, uint8_t v) { c->z = (c->a & v & 0xff) == 0; return v | (c->a & 0xff); }
static inline uint16_t TSB16(Cpu* c, uint16_t v) { c->z = (c->a & v) == 0; return v | c->a; }
static inline uint8_t TRB8(Cpu* c, uint8_t v) { c->z = (c->a & v & 0xff) == 0; return v & ~(c->a & 0xff); }
static inline uint16_t TRB16(Cpu* c, uint16_t v) { c->z = (c->a & v) == 0; return v & ~c->a; }

// ---------------------------------------------------------------------------
// Returns.
static inline int DO_RTS(Cpu* c) { c->pc = PULL16(c) + 1; return GEN_OK; }
static inline int DO_RTL(Cpu* c) { uint16_t p = PULL16(c) + 1; c->k = PULL8(c); c->pc = p; return GEN_OK; }
static inline int DO_RTI(Cpu* c) { SETP(c, PULL8(c)); uint16_t p = PULL16(c); c->k = PULL8(c); c->pc = p; return GEN_OK; }

// Resume in the interpreter at bank:pc.
void rt_noteBail(uint32_t adr);  // statistics (MP_BAIL_PROFILE)
#define BAIL(c, k_, pc_) do { (c)->k = (k_); (c)->pc = (pc_); rt_noteBail(((uint32_t) (k_) << 16) | (pc_)); return GEN_BAIL; } while(0)

#endif
