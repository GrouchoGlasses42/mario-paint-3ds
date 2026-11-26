// Runtime for native game code.
//
// Ported routines operate on a LakeSnes `Snes` instance: WRAM, ROM and the
// hardware registers. While the port is incomplete, the emulated 65816 runs
// everything that is not ported yet. When it reaches the entry point of a
// ported routine, the hook dispatcher runs the C version instead and then
// performs the routine's RTS/RTL.
//
// ROM data (tables, graphics, music) is always read from the user's ROM at
// runtime and never copied into this repository.
#ifndef RT_H
#define RT_H

#include <stdbool.h>
#include <stdint.h>

#include "snes.h"

// ---------------------------------------------------------------------------
// Current instance. Native code always operates on g_snes; the dispatcher
// switches it when several instances exist (validation, lockstep).
extern Snes* g_snes;

#define g_cpu (g_snes->cpu)

// WRAM ($7E0000-$7FFFFF; banks $00-$3F also mirror $0000-$1FFF).
#define RAM8(a) (g_snes->ram[(a) & 0x1ffff])
static inline uint16_t RAM16(uint32_t a) { return RAM8(a) | (RAM8(a + 1) << 8); }
static inline void RAM16_SET(uint32_t a, uint16_t v) { RAM8(a) = v & 0xff; RAM8(a + 1) = v >> 8; }

// ROM, by SNES LoROM address (e.g. 0x00817F).
static inline uint32_t rt_loromToPc(uint32_t a) { return ((a & 0x7f0000) >> 1) | (a & 0x7fff); }
static inline uint8_t ROM8(uint32_t a) { return g_snes->cart->rom[rt_loromToPc(a) % g_snes->cart->romSize]; }
static inline uint16_t ROM16(uint32_t a) { return ROM8(a) | (ROM8(a + 1) << 8); }
static inline uint32_t ROM24(uint32_t a) { return ROM16(a) | (ROM8(a + 2) << 16); }

// Full bus access (I/O registers, any bank). Costs no emulated time.
uint8_t rt_read8(uint32_t adr);
void rt_write8(uint32_t adr, uint8_t val); // a write to $420B performs the DMA immediately
uint16_t rt_read16(uint32_t adr);
void rt_write16(uint32_t adr, uint16_t val);

// Advance emulated hardware time (PPU, APU, HDMA) by master cycles. Native
// spin-waits (e.g. on APU ports) must call this, or the hardware never moves.
void rt_idle(int masterCycles);

// ---------------------------------------------------------------------------
// 65816 register helpers for ports called from emulated code. 8-bit writes keep
// the high byte, as on hardware.
#define CPU_A8() ((uint8_t) g_cpu->a)
#define CPU_X8() ((uint8_t) g_cpu->x)
#define CPU_Y8() ((uint8_t) g_cpu->y)
static inline void CPU_SET_A8(uint8_t v) { g_cpu->a = (g_cpu->a & 0xff00) | v; }
static inline void CPU_SET_X8(uint8_t v) { g_cpu->x = v; } // x flag set: high byte is 0
static inline void CPU_SET_Y8(uint8_t v) { g_cpu->y = v; }
static inline void CPU_SET_NZ8(uint8_t v) { g_cpu->z = v == 0; g_cpu->n = v & 0x80; }
static inline void CPU_SET_NZ16(uint16_t v) { g_cpu->z = v == 0; g_cpu->n = v & 0x8000; }

// ---------------------------------------------------------------------------
// Port registry (src/game/ports.c).
typedef void (*PortFn)(void);
enum { RET_RTS = 0, RET_RTL = 1 };

// Registers a port may leave different from the ROM routine on return, because
// no caller reads them. Validation checks every other register.
enum { IGN_A = 1, IGN_X = 2, IGN_Y = 4, IGN_NZ = 8, IGN_C = 16, IGN_V = 32 };

typedef struct Port {
  uint32_t adr;     // entry point, SNES address
  PortFn fn;
  uint8_t ret;      // RET_RTS / RET_RTL
  uint8_t ignore;   // IGN_* mask
  const char* name;
} Port;

extern const Port g_ports[];
extern const int g_numPorts;

// ---------------------------------------------------------------------------
// Runtime instance: a Snes plus its hook table and validation state.
typedef struct PortStats {
  uint32_t calls, validated, failed;
  bool disabled;
} PortStats;

typedef struct Runtime {
  Snes* snes;
  uint8_t* hookBits;   // 2 MB bitmap, one bit per 24-bit address
  PortStats* stats;    // parallel to g_ports
  bool validate;       // check every native call against the ROM routine
  int maxReports;      // detailed mismatch reports per port
  Snes* scratch;       // validation scratch instance
  uint8_t* stateBuf;
  int stateBufSize;
} Runtime;

// Create an instance from a ROM image. `hooks` = false gives a pure-ROM reference.
Runtime* rt_create(const uint8_t* rom, int romSize, bool hooks);
void rt_destroy(Runtime* rt);
// Enable or disable ports by address list ("01D9E1,00815B"); "all" / "none".
void rt_selectPorts(Runtime* rt, const char* spec, bool enable);
void rt_printStats(Runtime* rt);

// Run one frame (until the start of the next vblank), like snes_runFrame.
void rt_runFrame(Runtime* rt);

// Compare two instances' WRAM/VRAM/CGRAM/OAM. Prints up to `maxDiffs`
// differences and returns how many it found. Dead stack (below SP) is ignored.
int rt_compare(Snes* a, Snes* b, int maxDiffs, const char* label);

// Copy the full state of `src` into `dst` (same ROM).
void rt_copyState(Runtime* rt, Snes* dst, Snes* src);

#endif
