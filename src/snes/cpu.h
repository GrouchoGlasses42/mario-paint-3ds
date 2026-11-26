
#ifndef CPU_H
#define CPU_H

#include <stdint.h>
#include <stdbool.h>

#include "statehandler.h"

typedef uint8_t (*CpuReadHandler)(void* mem, uint32_t adr);
typedef void (*CpuWriteHandler)(void* mem, uint32_t adr, uint8_t val);
typedef void (*CpuIdleHandler)(void* mem, bool waiting);
// Native-code hook: called before an opcode fetch at an address whose bit is set
// in hookBits (one bit per 24-bit address). Returns true if it handled the
// routine (ran native code and performed the return), false to execute normally.
typedef bool (*CpuHookHandler)(void* ctx, uint32_t adr);
// Execution tracer: called before every opcode fetch (not for interrupts).
struct Cpu;
typedef void (*CpuTraceHandler)(void* ctx, struct Cpu* cpu);

typedef struct Cpu Cpu;

struct Cpu {
  // reference to memory handler, pointers to read/write/idle handlers
  void* mem;
  CpuReadHandler read;
  CpuWriteHandler write;
  CpuIdleHandler idle;
  // registers
  uint16_t a;
  uint16_t x;
  uint16_t y;
  uint16_t sp;
  uint16_t pc;
  uint16_t dp; // direct page (D)
  uint8_t k; // program bank (PB)
  uint8_t db; // data bank (B)
  // flags
  bool c;
  bool z;
  bool v;
  bool n;
  bool i;
  bool d;
  bool xf;
  bool mf;
  bool e;
  // power state (WAI/STP)
  bool waiting;
  bool stopped;
  // interrupts
  bool irqWanted;
  bool nmiWanted;
  bool intWanted;
  bool resetWanted;
  uint32_t intCount; // interrupts taken (for validation)
  // native hooks (optional)
  const uint8_t* hookBits;
  CpuHookHandler hook;
  void* hookCtx;
  // execution tracer (optional)
  CpuTraceHandler trace;
  void* traceCtx;
};

Cpu* cpu_init(void* mem, CpuReadHandler read, CpuWriteHandler write, CpuIdleHandler idle);
void cpu_free(Cpu* cpu);
void cpu_reset(Cpu* cpu, bool hard);
void cpu_handleState(Cpu* cpu, StateHandler* sh);
void cpu_runOpcode(Cpu* cpu);
void cpu_nmi(Cpu* cpu);
void cpu_setIrq(Cpu* cpu, bool state);

#endif
