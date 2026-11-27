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
// Runtime instance: a Snes plus its hook table, validation state and (for
// instances that run native code) the game thread.
typedef struct PortStats {
  unsigned calls, validated, failed, unchecked;
  bool disabled;
} PortStats;

typedef struct Runtime Runtime;

struct Runtime {
  Snes* snes;
  uint8_t* hookBits;   // 2 MB bitmap, one bit per 24-bit address
  PortStats* stats;    // parallel to g_ports
  PortStats* genStats; // parallel to g_genFuncs
  PortStats resumeStats;  // re-entries into generated routines at resume labels
  bool resumeDisabled;
  bool validate;       // check native calls against the ROM routine
  bool validateAll;    // every call (default: first 64 per routine, then 1 in 16)
  int maxReports;      // detailed mismatch reports per routine
  Snes* scratch;       // validation scratch instance (created on first use)
  const uint8_t* rom;  // kept for creating the scratch instance
  int romSize;
  int validateDepth;
  // game thread (instances with hooks)
  void* thread;
  bool vblankSeen;
  int strokeMode;          // STROKE_*
  bool strokeConnected;    // mode of the current stroke
  bool strokeLeft;         // left button at the last input (a stroke in progress)
  bool strokeResync;       // dots -> lines mid-stroke this frame (see mp_00AF5A)
  bool rightClickMode;     // keep the game's hidden right-click mode on (rt_setRightClickMode)
  uint32_t enhancedRuns;   // stroke enhancements that did not run the original (rt_noteEnhanced)
  uint32_t yields;     // frames handed to the frontend
};

// The instance native code is currently running on.
extern Runtime* g_rt;

// Create an instance from a ROM image (kept by reference; must outlive the
// instance). `hooks` = false gives a pure-ROM reference.
Runtime* rt_create(const uint8_t* rom, int romSize, bool hooks);
void rt_destroy(Runtime* rt);
// Enable or disable hand ports by address list ("01D9E1,00815B"); "all" / "none".
void rt_selectPorts(Runtime* rt, const char* spec, bool enable);
// The same for generated routines (all variants at each address).
void rt_selectGen(Runtime* rt, const char* spec, bool enable);
// Call after changing rt->validate or selections.
void rt_applySettings(Runtime* rt);
void rt_printStats(Runtime* rt);

// Run one frame (until the start of the next vblank), like snes_runFrame.
void rt_runFrame(Runtime* rt);

// Compare two instances' WRAM/VRAM/CGRAM/OAM. Prints up to `maxDiffs`
// differences and returns how many it found. Dead stack (below SP) is ignored.
int rt_compare(Snes* a, Snes* b, int maxDiffs, const char* label);

// Copy the full state of `src` into `dst` (same ROM).
void rt_copyState(Runtime* rt, Snes* dst, Snes* src);

// Input at a frame boundary. Absolute mode (touch): the cursor is placed at
// (x, y) directly, and the mouse reports no motion.
#define CURSOR_X_ADR 0x04DC
#define CURSOR_Y_ADR 0x04DE
#define STROKE_FLAG_ADR 0x09D4  // connected freehand strokes (see rt_setStrokeMode)
void rt_setInput(Runtime* rt, int dx, int dy, bool absolute, bool left, bool right, uint16_t pad);
// Freehand strokes. The game has an unused connected-stroke mode (flag $09D4,
// read at $00:9C2F, never set): each frame it draws a line from the previous
// cursor position with its own line routine, instead of one brush stamp
// (which leaves dots when the cursor moves fast). STROKE_ORIGINAL leaves the
// flag alone (validation, tests).
enum { STROKE_ORIGINAL = 0, STROKE_CONNECTED, STROKE_DOTTED };
// Save states (whole machine). Call while the game is parked (between
// frames). Load only into a runtime whose game has not run yet (just
// created): native code on the game thread cannot have the state changed
// under it mid-routine.
int rt_saveState(Runtime* rt, uint8_t* buf);   // buf NULL: size needed
bool rt_loadState(Runtime* rt, uint8_t* buf, int size);
void rt_setStrokeMode(Runtime* rt, int mode);
// The game's hidden right-click mode ($099F, normally switched on by clicking
// both buttons during the title-screen credits; the "Right Click Patch" ROM
// hack sets it at power-on). While on, the flag is set before every frame.
#define RIGHT_CLICK_FLAG_ADR 0x099F
void rt_setRightClickMode(Runtime* rt, bool on);
bool rt_strokesEnhanced(void);  // current runtime's mode is not STROKE_ORIGINAL
// The stroke switched from dots back to lines this frame, mid-stroke (or as
// it ends): the game's previous point for the line is stale. Clears the flag.
bool rt_takeStrokeResync(void);
// A hand port did something other than the original on purpose (stroke
// enhancements): validation does not compare the enclosing call.
void rt_noteEnhanced(void);

// Native code helpers (also used by hand ports).
void rt_frameCheck(void);  // at instruction boundaries: hand the frame to the frontend at vblank

#endif
