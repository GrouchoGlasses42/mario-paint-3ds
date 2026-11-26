#include "trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Per-address flag bits.
enum {
  T_M0 = 1, T_M1 = 2, T_X0 = 4, T_X1 = 8, T_E = 16,
  T_CALL = 32,      // entered by JSR/JSL (a subroutine entry)
  T_INDIRECT = 64,  // target of an indirect jump/call
  T_EXEC = 128,
};

typedef struct Edge { uint32_t from, to; } Edge;

#define EDGE_HASH_SIZE (1 << 20)  // open addressing, keys = from<<24|to (+1 so 0 = empty)

// Code region covered by cycle measurements: banks $00-$1F, $8000-$FFFF.
#define CYC_INDEX(a) ((((a) >> 16) & 0x1f) << 15 | ((a) & 0x7fff))
#define CYC_SIZE (32 << 15)

struct Trace {
  char* path;
  uint8_t* flags;     // 16 MB, indexed by 24-bit address
  uint32_t* cycSum;   // master cycles per instruction: sum and count of samples
  uint32_t* cycCount; // (samples over 200 are DMA or other overheads, dropped)
  uint64_t prevCycles;
  uint32_t prevInts;
  Edge* edges;        // indirect jump sites -> targets (deduplicated)
  int numEdges, capEdges;
  uint64_t* edgeHash;
  uint32_t prevPc;
  uint8_t prevOp;
  bool havePrev;
};

static void addEdge(Trace* t, uint32_t from, uint32_t to) {
  uint64_t key = (((uint64_t) from << 24) | to) + 1;
  uint32_t h = (uint32_t) ((key * 0x9e3779b97f4a7c15ull) >> 44) & (EDGE_HASH_SIZE - 1);
  while(t->edgeHash[h]) {
    if(t->edgeHash[h] == key) return;
    h = (h + 1) & (EDGE_HASH_SIZE - 1);
  }
  if(t->numEdges >= EDGE_HASH_SIZE / 2) return;  // full; plenty for one game
  t->edgeHash[h] = key;
  if(t->numEdges == t->capEdges) {
    t->capEdges = t->capEdges ? t->capEdges * 2 : 256;
    t->edges = realloc(t->edges, sizeof(Edge) * t->capEdges);
  }
  t->edges[t->numEdges++] = (Edge) { from, to };
}

static bool inCodeRegion(uint32_t a) {
  return ((a >> 16) & 0x7f) < 0x20 && (a & 0xffff) >= 0x8000;
}

static void onTrace(void* ctx, Cpu* cpu) {
  Trace* t = ctx;
  Snes* snes = (Snes*) cpu->mem;
  uint32_t pc = (cpu->k << 16) | cpu->pc;
  // Cost of the previous instruction, unless an interrupt intervened. No
  // single instruction takes more than ~100 master cycles; longer samples
  // include DMA or other one-off overheads and are dropped.
  if(t->havePrev && cpu->intCount == t->prevInts && inCodeRegion(t->prevPc)) {
    uint64_t d = snes->cycles - t->prevCycles;
    if(d > 0 && d <= 200 && t->cycCount[CYC_INDEX(t->prevPc)] < 0x7fffffff) {
      t->cycSum[CYC_INDEX(t->prevPc)] += (uint32_t) d;
      t->cycCount[CYC_INDEX(t->prevPc)]++;
      if(t->cycSum[CYC_INDEX(t->prevPc)] > 0x7fff0000) {  // keep the average, avoid overflow
        t->cycSum[CYC_INDEX(t->prevPc)] /= 2;
        t->cycCount[CYC_INDEX(t->prevPc)] /= 2;
      }
    }
  }
  t->prevCycles = snes->cycles;
  t->prevInts = cpu->intCount;
  uint8_t f = T_EXEC | (cpu->mf ? T_M1 : T_M0) | (cpu->xf ? T_X1 : T_X0) | (cpu->e ? T_E : 0);
  if(t->havePrev) {
    switch(t->prevOp) {
      case 0x20: case 0x22: f |= T_CALL; break;                 // JSR abs, JSL long
      case 0xfc: f |= T_CALL | T_INDIRECT; addEdge(t, t->prevPc, pc); break;  // JSR (abs,X)
      case 0x6c: case 0x7c: case 0xdc:                          // JMP (abs), JMP (abs,X), JML [abs]
        f |= T_INDIRECT;
        addEdge(t, t->prevPc, pc);
        break;
      case 0x60: case 0x6b: case 0x40:                          // RTS, RTL, RTI: record return targets
        addEdge(t, t->prevPc, pc);
        break;
    }
  }
  t->flags[pc] |= f;
  t->prevPc = pc;
  // Read the opcode without the CPU's timed access path, so tracing does not
  // change emulated timing.
  t->prevOp = snes_read((Snes*) cpu->mem, pc);
  t->havePrev = true;
}

Trace* trace_create(const char* path) {
  Trace* t = calloc(1, sizeof(Trace));
  t->path = strdup(path);
  t->flags = calloc(1, 0x1000000);
  t->edgeHash = calloc(EDGE_HASH_SIZE, sizeof(uint64_t));
  t->cycSum = calloc(CYC_SIZE, sizeof(uint32_t));
  t->cycCount = calloc(CYC_SIZE, sizeof(uint32_t));
  FILE* f = fopen(path, "r");
  if(f) {
    char line[128];
    while(fgets(line, sizeof(line), f)) {
      unsigned a, b, cy;
      int n;
      if(sscanf(line, "E %x %x", &a, &b) == 2) addEdge(t, a, b);
      else if((n = sscanf(line, "%x %x %u", &a, &b, &cy)) >= 2) {
        t->flags[a & 0xffffff] |= b;
        if(n == 3 && cy && inCodeRegion(a)) {
          // Seed with the stored average (weight 16 samples).
          t->cycSum[CYC_INDEX(a)] += cy * 16;
          t->cycCount[CYC_INDEX(a)] += 16;
        }
      }
    }
    fclose(f);
  }
  return t;
}

void trace_attach(Trace* t, Snes* snes) {
  snes->cpu->trace = onTrace;
  snes->cpu->traceCtx = t;
}

bool trace_save(Trace* t) {
  FILE* f = fopen(t->path, "w");
  if(!f) return false;
  fprintf(f, "# Mario Paint execution trace: <addr> <flags> <avg master cycles>, E <from> <to>\n");
  fprintf(f, "# flags: 1 m0, 2 m1, 4 x0, 8 x1, 16 e, 32 call target, 64 indirect target, 128 executed\n");
  int n = 0;
  for(uint32_t a = 0; a < 0x1000000; a++) {
    if(t->flags[a]) {
      unsigned cy = 0;
      if(inCodeRegion(a) && t->cycCount[CYC_INDEX(a)])
        cy = (t->cycSum[CYC_INDEX(a)] + t->cycCount[CYC_INDEX(a)] / 2) / t->cycCount[CYC_INDEX(a)];
      fprintf(f, "%06X %02X %u\n", a, t->flags[a], cy);
      n++;
    }
  }
  for(int i = 0; i < t->numEdges; i++) fprintf(f, "E %06X %06X\n", t->edges[i].from, t->edges[i].to);
  fclose(f);
  printf("trace: %d addresses, %d edges -> %s\n", n, t->numEdges, t->path);
  return true;
}

void trace_free(Trace* t) {
  free(t->path);
  free(t->flags);
  free(t->edges);
  free(t->edgeHash);
  free(t->cycSum);
  free(t->cycCount);
  free(t);
}
