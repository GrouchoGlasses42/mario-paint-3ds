#include "rt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "dma.h"
#include "ppu.h"
#include "apu.h"

Snes* g_snes;

// Lowest address the stack is expected to reach. Bytes in [STACK_FLOOR, SP]
// are dead stack: the ROM pushes there, native code does not.
#define STACK_FLOOR 0x1d00
// Upper bound for one validated routine call on the reference (≈ 3 frames).
#define VALIDATE_BUDGET (1364ull * 262 * 3)

// ---------------------------------------------------------------------------
// Bus access

uint8_t rt_read8(uint32_t adr) {
  return snes_read(g_snes, adr & 0xffffff);
}

void rt_write8(uint32_t adr, uint8_t val) {
  adr &= 0xffffff;
  snes_write(g_snes, adr, val);
  if((adr & 0x40ffff) == 0x420b && val) {
    // DMA starts on the next CPU cycle on hardware; native code continues
    // immediately, so run the transfer now (state 1 -> 2, then transfer).
    dma_handleDma(g_snes->dma, 8);
    dma_handleDma(g_snes->dma, 8);
  }
}

uint16_t rt_read16(uint32_t adr) {
  return rt_read8(adr) | (rt_read8(adr + 1) << 8);
}

void rt_write16(uint32_t adr, uint16_t val) {
  rt_write8(adr, val & 0xff);
  rt_write8(adr + 1, val >> 8);
}

void rt_idle(int masterCycles) {
  for(int i = 0; i < masterCycles; i += 6) snes_cpuIdle(g_snes, false);
}

// ---------------------------------------------------------------------------
// Port lookup

static int* g_portOrder; // indices into g_ports sorted by address

static int cmpPort(const void* a, const void* b) {
  uint32_t x = g_ports[*(const int*) a].adr, y = g_ports[*(const int*) b].adr;
  return (x > y) - (x < y);
}

static void buildPortIndex(void) {
  if(g_portOrder) return;
  g_portOrder = malloc(sizeof(int) * (g_numPorts ? g_numPorts : 1));
  for(int i = 0; i < g_numPorts; i++) g_portOrder[i] = i;
  qsort(g_portOrder, g_numPorts, sizeof(int), cmpPort);
  for(int i = 1; i < g_numPorts; i++) {
    if(g_ports[g_portOrder[i]].adr == g_ports[g_portOrder[i - 1]].adr) {
      fprintf(stderr, "ports: duplicate entry %06X\n", g_ports[g_portOrder[i]].adr);
      exit(1);
    }
  }
}

static int findPort(uint32_t adr) {
  int lo = 0, hi = g_numPorts - 1;
  while(lo <= hi) {
    int mid = (lo + hi) / 2;
    uint32_t a = g_ports[g_portOrder[mid]].adr;
    if(a == adr) return g_portOrder[mid];
    if(a < adr) lo = mid + 1; else hi = mid - 1;
  }
  return -1;
}

static void setHookBit(Runtime* rt, uint32_t adr, bool on) {
  // Mario Paint is SlowROM LoROM: code runs from banks $00-$1F. Hook the
  // $80+ mirror too in case anything jumps there.
  uint32_t mirrors[2] = { adr & 0x7fffff, (adr & 0x7fffff) | 0x800000 };
  for(int i = 0; i < 2; i++) {
    uint32_t a = mirrors[i];
    if(on) rt->hookBits[a >> 3] |= 1 << (a & 7);
    else rt->hookBits[a >> 3] &= ~(1 << (a & 7));
  }
}

// ---------------------------------------------------------------------------
// Return emulation

static uint8_t stackRead(Snes* s, uint16_t sp) {
  return snes_read(s, sp);
}

static void retAddress(Snes* s, int kind, uint16_t* pc, uint8_t* k, uint16_t* sp) {
  uint16_t p = s->cpu->sp;
  uint8_t lo = stackRead(s, ++p), hi = stackRead(s, ++p);
  *pc = ((hi << 8) | lo) + 1;
  *k = kind == RET_RTL ? stackRead(s, ++p) : s->cpu->k;
  *sp = p;
}

static void doReturn(Snes* s, int kind) {
  uint16_t pc, sp;
  uint8_t k;
  retAddress(s, kind, &pc, &k, &sp);
  s->cpu->pc = pc;
  s->cpu->k = k;
  s->cpu->sp = sp;
}

// ---------------------------------------------------------------------------
// Comparison

static int compareRegs(Cpu* ref, Cpu* nat, uint8_t ignore, char* out, size_t outSize) {
  int n = 0;
  size_t len = 0;
  out[0] = 0;
#define REGDIFF(cond, ...) do { if(cond) { n++; len += snprintf(out + len, len < outSize ? outSize - len : 0, __VA_ARGS__); } } while(0)
  REGDIFF(!(ignore & IGN_A) && ref->a != nat->a, " A:%04X/%04X", ref->a, nat->a);
  REGDIFF(!(ignore & IGN_X) && ref->x != nat->x, " X:%04X/%04X", ref->x, nat->x);
  REGDIFF(!(ignore & IGN_Y) && ref->y != nat->y, " Y:%04X/%04X", ref->y, nat->y);
  REGDIFF(ref->sp != nat->sp, " SP:%04X/%04X", ref->sp, nat->sp);
  REGDIFF(ref->dp != nat->dp, " D:%04X/%04X", ref->dp, nat->dp);
  REGDIFF(ref->db != nat->db, " DB:%02X/%02X", ref->db, nat->db);
  REGDIFF(ref->mf != nat->mf || ref->xf != nat->xf, " mx:%d%d/%d%d", ref->mf, ref->xf, nat->mf, nat->xf);
  REGDIFF(!(ignore & IGN_NZ) && (ref->n != nat->n || ref->z != nat->z), " nz:%d%d/%d%d", ref->n, ref->z, nat->n, nat->z);
  REGDIFF(!(ignore & IGN_C) && ref->c != nat->c, " c:%d/%d", ref->c, nat->c);
  REGDIFF(!(ignore & IGN_V) && ref->v != nat->v, " v:%d/%d", ref->v, nat->v);
  REGDIFF(ref->d != nat->d || ref->i != nat->i, " di:%d%d/%d%d", ref->d, ref->i, nat->d, nat->i);
#undef REGDIFF
  return n;
}

int rt_compare(Snes* a, Snes* b, int maxDiffs, const char* label) {
  int n = 0;
  uint16_t sp = a->cpu->sp < b->cpu->sp ? a->cpu->sp : b->cpu->sp;
#define DIFF(...) do { if(n < maxDiffs) { printf("  %s: ", label); printf(__VA_ARGS__); printf("\n"); } n++; } while(0)
  for(uint32_t i = 0; i < 0x20000; i++) {
    if(i >= STACK_FLOOR && i <= sp) continue;
    if(a->ram[i] != b->ram[i]) DIFF("WRAM $%05X ref=%02X got=%02X", 0x7e0000 + i, a->ram[i], b->ram[i]);
  }
  for(int i = 0; i < 0x8000; i++)
    if(a->ppu->vram[i] != b->ppu->vram[i]) DIFF("VRAM word $%04X ref=%04X got=%04X", i, a->ppu->vram[i], b->ppu->vram[i]);
  for(int i = 0; i < 0x100; i++)
    if(a->ppu->cgram[i] != b->ppu->cgram[i]) DIFF("CGRAM %02X ref=%04X got=%04X", i, a->ppu->cgram[i], b->ppu->cgram[i]);
  for(int i = 0; i < 0x100; i++)
    if(a->ppu->oam[i] != b->ppu->oam[i]) DIFF("OAM word %02X ref=%04X got=%04X", i, a->ppu->oam[i], b->ppu->oam[i]);
  for(int i = 0; i < 0x20; i++)
    if(a->ppu->highOam[i] != b->ppu->highOam[i]) DIFF("high OAM %02X ref=%02X got=%02X", i, a->ppu->highOam[i], b->ppu->highOam[i]);
  if(a->ppu->vramPointer != b->ppu->vramPointer) DIFF("VRAM address ref=%04X got=%04X", a->ppu->vramPointer, b->ppu->vramPointer);
  for(int i = 0; i < 4; i++)
    if(a->apu->inPorts[i] != b->apu->inPorts[i]) DIFF("APU port %d ref=%02X got=%02X", i, a->apu->inPorts[i], b->apu->inPorts[i]);
  for(int i = 0; i < 8; i++) {
    DmaChannel* x = &a->dma->channel[i];
    DmaChannel* y = &b->dma->channel[i];
    if(x->bAdr != y->bAdr || x->aAdr != y->aAdr || x->aBank != y->aBank || x->size != y->size ||
       x->mode != y->mode || x->fixed != y->fixed || x->decrement != y->decrement || x->fromB != y->fromB ||
       x->indirect != y->indirect || x->indBank != y->indBank || x->hdmaActive != y->hdmaActive)
      DIFF("DMA channel %d registers differ", i);
  }
#undef DIFF
  if(n > maxDiffs) printf("  %s: ... %d differences in total\n", label, n);
  return n;
}

// ---------------------------------------------------------------------------
// Hook dispatch and validation

static int saveState(Runtime* rt, Snes* s) {
  int size = snes_saveState(s, NULL);
  if(size > rt->stateBufSize) {
    rt->stateBuf = realloc(rt->stateBuf, size);
    rt->stateBufSize = size;
  }
  snes_saveState(s, rt->stateBuf);
  return size;
}

void rt_copyState(Runtime* rt, Snes* dst, Snes* src) {
  int size = saveState(rt, src);
  if(!snes_loadState(dst, rt->stateBuf, size)) {
    fprintf(stderr, "rt: state copy failed\n");
    exit(1);
  }
}

// Run the ROM routine on the scratch instance until it returns to the caller.
static bool runReference(Runtime* rt, const Port* p) {
  Snes* r = rt->scratch;
  uint16_t pc, sp;
  uint8_t k;
  retAddress(r, p->ret, &pc, &k, &sp);
  uint64_t start = r->cycles;
  while(r->cycles - start < VALIDATE_BUDGET) {
    cpu_runOpcode(r->cpu);
    if(r->cpu->sp == sp && r->cpu->pc == pc && r->cpu->k == k) return true;
  }
  return false;
}

static bool onHook(void* ctx, uint32_t adr) {
  Runtime* rt = ctx;
  int idx = findPort(adr & 0x7fffff);
  if(idx < 0 || rt->stats[idx].disabled) return false;
  const Port* p = &g_ports[idx];
  PortStats* st = &rt->stats[idx];
  Snes* s = rt->snes;
  Snes* prev = g_snes;
  st->calls++;

  if(!rt->validate) {
    g_snes = s;
    p->fn();
    doReturn(s, p->ret);
    g_snes = prev;
    return true;
  }

  // Validation: snapshot, run native, run the ROM routine on the snapshot,
  // compare. On mismatch, roll back and let the emulated CPU run the ROM
  // routine, so the session continues on the correct path.
  int size = saveState(rt, s);
  if(!snes_loadState(rt->scratch, rt->stateBuf, size)) {
    fprintf(stderr, "rt: scratch load failed\n");
    exit(1);
  }
  g_snes = s;
  p->fn();
  doReturn(s, p->ret);
  g_snes = prev;

  bool returned = runReference(rt, p);
  char label[64];
  snprintf(label, sizeof(label), "%06X %s", p->adr, p->name);
  bool report = (int) st->failed < rt->maxReports;
  int diffs;
  char regs[256];
  if(!returned) {
    if(report) printf("[validate] %s: ROM routine did not return within budget\n", label);
    diffs = 1;
  } else {
    diffs = rt_compare(rt->scratch, s, report ? 16 : 0, label);
    int rd = compareRegs(rt->scratch->cpu, s->cpu, p->ignore, regs, sizeof(regs));
    if(rd && report) printf("  %s: registers (ref/got):%s\n", label, regs);
    diffs += rd;
  }
  if(diffs == 0) {
    st->validated++;
    return true;
  }
  if(report) printf("[validate] %s: MISMATCH on call %u (frame %u)\n", label, st->calls, s->frames);
  st->failed++;
  // Roll back to the pre-call snapshot (still in stateBuf).
  if(!snes_loadState(s, rt->stateBuf, size)) {
    fprintf(stderr, "rt: rollback failed\n");
    exit(1);
  }
  return false;
}

// ---------------------------------------------------------------------------
// Lifecycle

Runtime* rt_create(const uint8_t* rom, int romSize, bool hooks) {
  buildPortIndex();
  Runtime* rt = calloc(1, sizeof(Runtime));
  rt->snes = snes_init();
  if(!snes_loadRom(rt->snes, rom, romSize)) {
    fprintf(stderr, "rt: could not load ROM\n");
    exit(1);
  }
  input_setType(rt->snes->input1, INPUT_MOUSE);  // Mario Paint: mouse in port 1
  input_setType(rt->snes->input2, INPUT_JOYPAD);
  rt->stats = calloc(g_numPorts ? g_numPorts : 1, sizeof(PortStats));
  rt->maxReports = 3;
  if(hooks) {
    rt->hookBits = calloc(1, 0x1000000 / 8);
    for(int i = 0; i < g_numPorts; i++) setHookBit(rt, g_ports[i].adr, true);
    rt->snes->cpu->hookBits = rt->hookBits;
    rt->snes->cpu->hook = onHook;
    rt->snes->cpu->hookCtx = rt;
    rt->scratch = snes_init();
    snes_loadRom(rt->scratch, rom, romSize);
  }
  return rt;
}

void rt_destroy(Runtime* rt) {
  snes_free(rt->snes);
  if(rt->scratch) snes_free(rt->scratch);
  free(rt->hookBits);
  free(rt->stats);
  free(rt->stateBuf);
  free(rt);
}

void rt_selectPorts(Runtime* rt, const char* spec, bool enable) {
  if(!rt->hookBits) return;
  if(!strcmp(spec, "all") || !strcmp(spec, "none")) {
    bool on = !strcmp(spec, "all") ? enable : !enable;
    for(int i = 0; i < g_numPorts; i++) rt->stats[i].disabled = !on;
    return;
  }
  const char* s = spec;
  while(*s) {
    char* end;
    uint32_t adr = strtoul(s, &end, 16);
    if(end == s) break;
    int idx = findPort(adr);
    if(idx < 0) fprintf(stderr, "ports: no port at %06X\n", adr);
    else rt->stats[idx].disabled = !enable;
    s = *end ? end + 1 : end;
  }
}

void rt_printStats(Runtime* rt) {
  if(!rt->hookBits) return;
  int reached = 0, ok = 0;
  printf("%-8s %-40s %10s %10s %8s\n", "addr", "port", "calls", "validated", "failed");
  for(int i = 0; i < g_numPorts; i++) {
    PortStats* st = &rt->stats[i];
    if(st->calls) reached++;
    if(st->calls && !st->failed) ok++;
    printf("%06X   %-40s %10u %10u %8u%s\n", g_ports[i].adr, g_ports[i].name, st->calls, st->validated, st->failed,
           st->disabled ? "  (disabled)" : "");
  }
  printf("%d ports, %d reached, %d reached without failures\n", g_numPorts, reached, ok);
}

void rt_runFrame(Runtime* rt) {
  Snes* prev = g_snes;
  g_snes = rt->snes;
  snes_runFrame(rt->snes);
  g_snes = prev;
}
