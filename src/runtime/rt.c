#include "rt.h"
#include "gen_rt.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpu.h"
#include "dma.h"
#include "ppu.h"
#include "apu.h"

Snes* g_snes;
Runtime* g_rt;
int g_cyc;
uint64_t g_nativeOps, g_interpOps;
uint32_t* g_interpProfile;  // optional: interpreted instructions per code address (banks 00-1F)

uint64_t g_interpOutside;  // interpreted instructions outside ROM banks 00-1F (e.g. code in RAM)

extern bool g_dbgWatch;
void rt_dumpRecent(void);

static inline void countInterp(Cpu* c) {
  g_interpOps++;
  if(g_dbgWatch && !c->resetWanted && c->pc < 0x8000 && !(c->k & 0x40)) {
    printf("[watch] execution left ROM: pc %02X:%04X sp %04X\n", c->k, c->pc, c->sp);
    rt_dumpRecent();
    g_dbgWatch = false;
  }
  if(!g_interpProfile) return;
  if(c->pc >= 0x8000 && (c->k & 0x7f) < 0x20) g_interpProfile[((c->k & 0x1f) << 15) | (c->pc & 0x7fff)]++;
  else {
    g_interpOutside++;
    static uint32_t last;
    uint32_t a = ((uint32_t) c->k << 16) | c->pc;
    if((g_interpOutside & 0xfffff) == 0 && a != last) { printf("interp outside ROM at %06X\n", (unsigned) a); last = a; }
  }
}
uint8_t* g_genDirect;

// Lowest address the stack is expected to reach. Bytes in [STACK_FLOOR, SP]
// are dead stack: the ROM pushes there, native code may not.
#define STACK_FLOOR 0x1d00
// Upper bound for one validated routine call on the reference (≈ 3 frames).
#define VALIDATE_BUDGET (1364ull * 262 * 3)

// ---------------------------------------------------------------------------
// Bus access

uint8_t rt_read8(uint32_t adr) {
  return R8(adr & 0xffffff);
}

void rt_write8(uint32_t adr, uint8_t val) {
  W8(adr & 0xffffff, val);
}

uint16_t rt_read16(uint32_t adr) {
  return rt_read8(adr) | (rt_read8(adr + 1) << 8);
}

void rt_write16(uint32_t adr, uint16_t val) {
  rt_write8(adr, val & 0xff);
  rt_write8(adr + 1, val >> 8);
}

void rt_idle(int masterCycles) {
  g_cyc += masterCycles;
  rt_flush();
}

int g_timeFrozen;

void rt_flush(void) {
  Snes* s = g_snes;
  if(g_timeFrozen) g_cyc = 0;  // see rt_callFrozen
  if(g_cyc <= 0) return;
  bool hdma = false;
  for(int i = 0; i < 8; i++) hdma |= s->dma->channel[i].hdmaActive;
  if(!hdma) {
    // No HDMA channel: the pending HDMA requests only clear their flags, so
    // the cycles can be run in large steps (the bulk path steps over line
    // events). snes_runCycles adds the DRAM refresh when a call reaches hPos
    // 536, so each step ends at or before the next 536 (lines are at least
    // 1360 cycles).
    dma_handleDma(s->dma, g_cyc);
    while(g_cyc > 0) {
      int h = s->hPos;
      int toRefresh = h < 536 ? 536 - h : 1360 - h + 536;
      int n = g_cyc < toRefresh ? g_cyc : toRefresh;
      snes_runCycles(s, n);
      g_cyc -= n;
    }
    g_cyc = 0;
    return;
  }
  // Chunks of up to 32 master cycles keep HDMA (requested at hPos 1104 and
  // run by dma_handleDma) inside the horizontal blank.
  while(g_cyc > 0) {
    int n = g_cyc > 32 ? 32 : g_cyc;
    dma_handleDma(s->dma, n);
    snes_runCycles(s, n);
    g_cyc -= n;
  }
  g_cyc = 0;
}

uint8_t rt_busRead(uint32_t ea) {
  rt_flush();
  return snes_read(g_snes, ea);
}

void rt_busWrite(uint32_t ea, uint8_t v) {
  rt_flush();
  snes_write(g_snes, ea, v);
  if((ea & 0x40ffff) == 0x420b && v) {
    // DMA starts on the next CPU cycle on hardware; native code continues
    // immediately, so run the transfer now (state 1 -> 2, then transfer).
    dma_handleDma(g_snes->dma, 8);
    dma_handleDma(g_snes->dma, 8);
  }
}

// ---------------------------------------------------------------------------
// Game thread: an instance running native code cannot stop at an arbitrary
// point, so it runs on its own thread and hands control back to the frontend
// at every vblank start (the same point snes_runFrame stops at).

// The handoff is a ping-pong between two latched events, so neither side can
// miss a wakeup. On the 3DS it uses libctru's own primitives and keeps the
// game thread on the main thread's core and priority.
#ifdef __3DS__
#include <3ds.h>
typedef struct GameThread {
  Thread thread;
  LightEvent toGame, toFront;
  bool quit;
  Runtime* rt;
} GameThread;

static void handoffInit(GameThread* t) {
  LightEvent_Init(&t->toGame, RESET_ONESHOT);
  LightEvent_Init(&t->toFront, RESET_ONESHOT);
}
static void handoffWaitGame(GameThread* t) { LightEvent_Wait(&t->toGame); }
static void handoffToGame(GameThread* t) {  // frontend: run the game until it yields
  LightEvent_Signal(&t->toGame);
  LightEvent_Wait(&t->toFront);
}
static void handoffToFront(GameThread* t) {  // game: hand the frame back, wait for the next
  LightEvent_Signal(&t->toFront);
  LightEvent_Wait(&t->toGame);
}
static void gameThreadEntry(void* arg);
static void handoffStart(GameThread* t) {
  s32 prio = 0x30;
  svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
  // generated code nests deeply: 1 MB of stack
  t->thread = threadCreate(gameThreadEntry, t, 1024 * 1024, prio, -2, false);
}
static void handoffExitThread(void) { threadExit(0); }
static void handoffQuit(GameThread* t) {
  t->quit = true;
  LightEvent_Signal(&t->toGame);
  threadJoin(t->thread, U64_MAX);
  threadFree(t->thread);
}
#else
typedef struct GameThread {
  pthread_t thread;
  pthread_mutex_t mu;
  pthread_cond_t cv;
  bool toGame, toFront;  // latched events, consumed by the waiter
  bool quit;
  Runtime* rt;
} GameThread;

static void handoffInit(GameThread* t) {
  pthread_mutex_init(&t->mu, NULL);
  pthread_cond_init(&t->cv, NULL);
}
static void waitEvent(GameThread* t, bool* ev) {
  while(!*ev) pthread_cond_wait(&t->cv, &t->mu);
  *ev = false;
}
static void handoffWaitGame(GameThread* t) {
  pthread_mutex_lock(&t->mu);
  waitEvent(t, &t->toGame);
  pthread_mutex_unlock(&t->mu);
}
static void signalAndWait(GameThread* t, bool* signal, bool* wait) {
  pthread_mutex_lock(&t->mu);
  *signal = true;
  pthread_cond_broadcast(&t->cv);
  waitEvent(t, wait);
  pthread_mutex_unlock(&t->mu);
}
static void handoffToGame(GameThread* t) { signalAndWait(t, &t->toGame, &t->toFront); }
static void handoffToFront(GameThread* t) { signalAndWait(t, &t->toFront, &t->toGame); }
static void* gameThreadMain(void* arg);
static void handoffStart(GameThread* t) {
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 1024 * 1024);  // generated code nests deeply
  pthread_create(&t->thread, &attr, gameThreadMain, t);
  pthread_attr_destroy(&attr);
}
static void handoffExitThread(void) { pthread_exit(NULL); }
static void handoffQuit(GameThread* t) {
  pthread_mutex_lock(&t->mu);
  t->quit = true;
  t->toGame = true;
  pthread_cond_broadcast(&t->cv);
  pthread_mutex_unlock(&t->mu);
  pthread_join(t->thread, NULL);
}
#endif

static void yieldToFrontend(Runtime* rt) {
  GameThread* t = rt->thread;
  rt->yields++;
  rt_flush();
  snes_catchup(rt->snes);
  handoffToFront(t);
  if(t->quit) handoffExitThread();
  g_rt = rt;
  g_snes = rt->snes;
}

void rt_frameCheck(void) {
  Runtime* rt = g_rt;
  if(!rt || !rt->thread) return;
  if(rt->snes->inVblank) {
    if(!rt->vblankSeen) {
      rt->vblankSeen = true;
      yieldToFrontend(rt);
    }
  } else {
    rt->vblankSeen = false;
  }
}

static void gameThreadRun(GameThread* t) {
  handoffWaitGame(t);
  if(t->quit) return;
  g_rt = t->rt;
  g_snes = t->rt->snes;
  for(;;) {
    rt_frameCheck();
    countInterp(g_snes->cpu);
    cpu_runOpcode(g_snes->cpu);
  }
}

#ifdef __3DS__
static void gameThreadEntry(void* arg) { gameThreadRun(arg); }
#else
static void* gameThreadMain(void* arg) {
  gameThreadRun(arg);
  return NULL;
}
#endif

void rt_runFrame(Runtime* rt) {
  if(!rt->thread) {
    Snes* prev = g_snes;
    Runtime* prevRt = g_rt;
    g_snes = rt->snes;
    g_rt = rt;
    snes_runFrame(rt->snes);
    g_snes = prev;
    g_rt = prevRt;
    return;
  }
  handoffToGame(rt->thread);
}

// ---------------------------------------------------------------------------
// Lookup tables

static int* g_portOrder;  // indices into g_ports sorted by address
static int* g_genOrder;   // indices into g_genFuncs sorted by (adr, m, x)
static int* g_resOrder;   // indices into g_genResume sorted by (adr, m, x)

static int cmpPort(const void* a, const void* b) {
  uint32_t x = g_ports[*(const int*) a].adr, y = g_ports[*(const int*) b].adr;
  return (x > y) - (x < y);
}

static uint32_t genKey(int i) {
  return (g_genFuncs[i].adr << 2) | (g_genFuncs[i].m << 1) | g_genFuncs[i].x;
}

static int cmpGen(const void* a, const void* b) {
  uint32_t x = genKey(*(const int*) a), y = genKey(*(const int*) b);
  return (x > y) - (x < y);
}

static uint32_t resKey(int i) {
  return (g_genResume[i].adr << 2) | (g_genResume[i].m << 1) | g_genResume[i].x;
}

static int cmpRes(const void* a, const void* b) {
  uint32_t x = resKey(*(const int*) a), y = resKey(*(const int*) b);
  return (x > y) - (x < y);
}

static int findResume(uint32_t adr, bool m, bool x) {
  uint32_t key = (adr << 2) | (m << 1) | x;
  int lo = 0, hi = g_numGenResume - 1;
  while(lo <= hi) {
    int mid = (lo + hi) / 2;
    uint32_t k = resKey(g_resOrder[mid]);
    if(k == key) return g_resOrder[mid];
    if(k < key) lo = mid + 1; else hi = mid - 1;
  }
  return -1;
}

// Bail statistics (MP_BAIL_PROFILE): count per bail address.
uint32_t* g_bailProfile;
void rt_noteBail(uint32_t adr) {
  if(g_bailProfile && (adr & 0xffff) >= 0x8000 && ((adr >> 16) & 0x7f) < 0x20)
    g_bailProfile[(((adr >> 16) & 0x1f) << 15) | (adr & 0x7fff)]++;
}

static void buildIndexes(void) {
  if(g_portOrder) return;
  g_portOrder = malloc(sizeof(int) * (g_numPorts + 1));
  for(int i = 0; i < g_numPorts; i++) g_portOrder[i] = i;
  qsort(g_portOrder, g_numPorts, sizeof(int), cmpPort);
  for(int i = 1; i < g_numPorts; i++) {
    if(g_ports[g_portOrder[i]].adr == g_ports[g_portOrder[i - 1]].adr) {
      fprintf(stderr, "ports: duplicate entry %06X\n", (unsigned) g_ports[g_portOrder[i]].adr);
      exit(1);
    }
  }
  g_genOrder = malloc(sizeof(int) * (g_numGenFuncs + 1));
  for(int i = 0; i < g_numGenFuncs; i++) g_genOrder[i] = i;
  qsort(g_genOrder, g_numGenFuncs, sizeof(int), cmpGen);
  g_resOrder = malloc(sizeof(int) * (g_numGenResume + 1));
  for(int i = 0; i < g_numGenResume; i++) g_resOrder[i] = i;
  qsort(g_resOrder, g_numGenResume, sizeof(int), cmpRes);
  g_genDirect = malloc(g_numGenFuncs + 1);
  memset(g_genDirect, 1, g_numGenFuncs + 1);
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

int rt_genIndex(uint32_t adr, bool m, bool x) {
  uint32_t key = (adr << 2) | (m << 1) | x;
  int lo = 0, hi = g_numGenFuncs - 1;
  while(lo <= hi) {
    int mid = (lo + hi) / 2;
    uint32_t k = genKey(g_genOrder[mid]);
    if(k == key) return g_genOrder[mid];
    if(k < key) lo = mid + 1; else hi = mid - 1;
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
// Returns and comparison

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
  REGDIFF(ref->k != nat->k || ref->pc != nat->pc, " PC:%02X%04X/%02X%04X", ref->k, ref->pc, nat->k, nat->pc);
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
    if(a->ram[i] != b->ram[i]) DIFF("WRAM $%05X ref=%02X got=%02X", (unsigned) (0x7e0000 + i), a->ram[i], b->ram[i]);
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
  if(a->cart->ramSize && a->cart->ramSize == b->cart->ramSize) {
    for(uint32_t i = 0; i < a->cart->ramSize; i++)
      if(a->cart->ram[i] != b->cart->ram[i]) DIFF("SRAM $%04X ref=%02X got=%02X", (unsigned) i, a->cart->ram[i], b->cart->ram[i]);
  }
  for(int i = 0; i < 8; i++) {
    DmaChannel* x = &a->dma->channel[i];
    DmaChannel* y = &b->dma->channel[i];
    if(x->bAdr != y->bAdr || x->aAdr != y->aAdr || x->aBank != y->aBank || x->size != y->size ||
       x->mode != y->mode || x->fixed != y->fixed || x->decrement != y->decrement || x->fromB != y->fromB ||
       x->indirect != y->indirect || x->indBank != y->indBank || x->hdmaActive != y->hdmaActive)
      DIFF("DMA channel %d registers differ", i);
  }
#undef DIFF
  if(n > maxDiffs && maxDiffs > 0) printf("  %s: ... %d differences in total\n", label, n);
  return n;
}

// ---------------------------------------------------------------------------
// State snapshots (nestable: each validation level has its own buffer)

typedef struct Snapshot { uint8_t* data; int size; } Snapshot;

static void snapTake(Snapshot* sn, Snes* s) {
  sn->size = snes_saveState(s, NULL);
  sn->data = malloc(sn->size);
  snes_saveState(s, sn->data);
}

static void snapLoad(Snapshot* sn, Snes* s) {
  if(!snes_loadState(s, sn->data, sn->size)) {
    fprintf(stderr, "rt: state load failed\n");
    exit(1);
  }
}

static void snapFree(Snapshot* sn) {
  free(sn->data);
  sn->data = NULL;
}

void rt_copyState(Runtime* rt, Snes* dst, Snes* src) {
  Snapshot sn;
  snapTake(&sn, src);
  snapLoad(&sn, dst);
  snapFree(&sn);
}

static bool isReturnOp(uint8_t op) {
  return op == 0x60 || op == 0x6b || op == 0x40;  // RTS, RTL, RTI
}

// Run the interpreter on `s` until the current routine returns: a return
// instruction leaves SP above `sp`. (Checking SP alone is not enough: some
// routines drop their callers' arguments with TCS before the RTS.)
static bool runUntilReturn(Snes* s, uint16_t sp, uint64_t budget, bool frameChecks) {
  Cpu* c = s->cpu;
  uint64_t start = s->cycles;
  while(budget == 0 || s->cycles - start < budget) {
    if(frameChecks) rt_frameCheck();
    uint8_t op = snes_read(s, ((uint32_t) c->k << 16) | c->pc);
    bool interrupt = c->intWanted;
    if(frameChecks) countInterp(c);
    cpu_runOpcode(c);
    if(!interrupt && isReturnOp(op) && c->sp > sp) return true;
  }
  return false;
}

static bool runReference(Runtime* rt, uint16_t sp) {
  return runUntilReturn(rt->scratch, sp, VALIDATE_BUDGET, false);
}

// ---------------------------------------------------------------------------
// Dispatch: run the native version of the routine at `adr` (hand port first,
// then a generated variant for the current M/X state), with validation if
// enabled. Returns false if there is no native version (or validation rolled
// back), in which case the caller must execute it some other way.

typedef struct Target {
  const char* name;
  PortStats* st;
  const Port* port;   // hand port, or
  GenFn gen;          // generated routine
  int resume;         // 1: re-enter the generated routine at c->pc
  uint8_t ignore;
} Target;

static int runTarget(Snes* s, const Target* t) {
  if(t->port) {
    t->port->fn();
    doReturn(s, t->port->ret);
    return GEN_OK;
  }
  return t->gen(t->resume);
}

// Debug: recent dispatches (address, SP, status) to diagnose control-flow bugs.
#define DBG_RING 64
static struct { uint32_t adr; uint16_t sp, spAfter; uint32_t pcAfter; int st; uint32_t frame; } g_dbgRing[DBG_RING];
static int g_dbgPos;
bool g_dbgWatch;  // report when execution leaves ROM

void rt_dumpRecent(void) {
  for(int i = 0; i < DBG_RING; i++) {
    int k = (g_dbgPos + i) % DBG_RING;
    if(!g_dbgRing[k].adr) continue;
    printf("  dispatch %06X sp %04X -> pc %06X sp %04X status %d (frame %u)\n", (unsigned) g_dbgRing[k].adr,
           g_dbgRing[k].sp, (unsigned) g_dbgRing[k].pcAfter, g_dbgRing[k].spAfter, g_dbgRing[k].st,
           (unsigned) g_dbgRing[k].frame);
  }
}

static bool dispatchInner(Runtime* rt, uint32_t adr, int* status);

static bool dispatch(Runtime* rt, uint32_t adr, int* status) {
  uint16_t sp = rt->snes->cpu->sp;
  bool h = dispatchInner(rt, adr, status);
  if(h && g_dbgWatch) {
    Cpu* c = rt->snes->cpu;
    g_dbgRing[g_dbgPos].adr = adr;
    g_dbgRing[g_dbgPos].sp = sp;
    g_dbgRing[g_dbgPos].spAfter = c->sp;
    g_dbgRing[g_dbgPos].pcAfter = ((uint32_t) c->k << 16) | c->pc;
    g_dbgRing[g_dbgPos].st = *status;
    g_dbgRing[g_dbgPos].frame = rt->snes->frames;
    g_dbgPos = (g_dbgPos + 1) % DBG_RING;
  }
  return h;
}

static bool dispatchInner(Runtime* rt, uint32_t adr, int* status) {
  Snes* s = rt->snes;
  Cpu* c = s->cpu;
  Target t = {0};
  char nameBuf[64];
  int idx = findPort(adr & 0x7fffff);
  if(idx >= 0 && !rt->stats[idx].disabled) {
    t.port = &g_ports[idx];
    t.st = &rt->stats[idx];
    t.name = t.port->name;
    t.ignore = t.port->ignore;
  } else {
    int gi = rt_genIndex(adr & 0x7fffff, c->mf, c->xf);
    if(gi >= 0 && !rt->genStats[gi].disabled) {
      t.gen = g_genFuncs[gi].fn;
      t.st = &rt->genStats[gi];
      snprintf(nameBuf, sizeof(nameBuf), "gen m%dx%d", g_genFuncs[gi].m, g_genFuncs[gi].x);
    } else {
      // Not a routine entry: maybe a resume label inside a generated routine.
      int ri = findResume(adr & 0x7fffff, c->mf, c->xf);
      if(ri < 0 || rt->resumeDisabled) return false;
      t.gen = g_genResume[ri].fn;
      t.resume = 1;
      t.st = &rt->resumeStats;
      snprintf(nameBuf, sizeof(nameBuf), "resume m%dx%d", g_genResume[ri].m, g_genResume[ri].x);
    }
    t.name = nameBuf;
  }
  t.st->calls++;

  Snes* prevSnes = g_snes;
  Runtime* prevRt = g_rt;
  g_snes = s;
  g_rt = rt;

  bool check = rt->validate && (rt->validateAll || t.st->calls <= 64 || (t.st->calls & 15) == 0);
  if(!check) {
    *status = runTarget(s, &t);
    rt_flush();
    g_snes = prevSnes;
    g_rt = prevRt;
    return *status != GEN_NORESUME;
  }

  // Validation: snapshot, run native, run the ROM routine on the snapshot,
  // compare. On mismatch roll back and let the caller run the ROM routine.
  rt_flush();
  if(!rt->scratch) {  // created on first use (saves memory when not validating)
    rt->scratch = snes_init();
    snes_loadRom(rt->scratch, rt->rom, rt->romSize);
    input_setType(rt->scratch->input1, INPUT_MOUSE);
    input_setType(rt->scratch->input2, INPUT_JOYPAD);
  }
  Snapshot sn;
  snapTake(&sn, s);
  uint16_t sp0 = c->sp;
  uint32_t frame0 = s->frames;
  uint32_t ints0 = c->intCount;
  uint32_t yields0 = rt->yields;
  uint32_t enhanced0 = rt->enhancedRuns;
  rt->validateDepth++;
  *status = runTarget(s, &t);
  rt_flush();
  rt->validateDepth--;
  g_snes = prevSnes;
  g_rt = prevRt;

  if(*status == GEN_NORESUME) {  // nothing ran
    snapFree(&sn);
    return false;
  }
  if(rt->enhancedRuns != enhanced0) {
    // A stroke enhancement ran (spaced stamps, dotted gaps, time stopped):
    // different from the ROM routine on purpose.
    t.st->unchecked++;
    snapFree(&sn);
    return true;
  }
  if(*status == GEN_BAIL || s->frames != frame0 || c->intCount != ints0 || rt->yields != yields0) {
    // Bailed mid-routine (the interpreter continues from a consistent state),
    // reached a frame boundary or took an interrupt: cannot compare against
    // a reference whose timing differs.
    t.st->unchecked++;
    snapFree(&sn);
    return true;
  }
  snapLoad(&sn, rt->scratch);
  uint32_t refInts0 = rt->scratch->cpu->intCount;
  bool returned = runReference(rt, sp0);
  if(rt->scratch->cpu->intCount != refInts0) {
    // The ROM routine took an interrupt (it is slower than native code; a
    // routine run with time stopped can even outlast the budget).
    t.st->unchecked++;
    snapFree(&sn);
    return true;
  }
  if(returned && memcmp(rt->scratch->apu->inPorts, s->apu->inPorts, 4) != 0) {
    // The routine talks to the sound CPU, which runs on its own clock: what it
    // reads back (and so what it writes) depends on timing that native code
    // does not reproduce cycle for cycle.
    t.st->unchecked++;
    snapFree(&sn);
    return true;
  }
  char label[96];
  snprintf(label, sizeof(label), "%06X %s", (unsigned) (adr & 0x7fffff), t.name);
  bool report = (int) t.st->failed < rt->maxReports;
  int diffs;
  char regs[256];
  if(!returned) {
    if(report) printf("[validate] %s: ROM routine did not return within budget\n", label);
    diffs = 1;
  } else {
    diffs = rt_compare(rt->scratch, s, report ? 16 : 0, label);
    int rd = compareRegs(rt->scratch->cpu, s->cpu, t.ignore, regs, sizeof(regs));
    if(rd && report) printf("  %s: registers (ref/got):%s\n", label, regs);
    diffs += rd;
  }
  if(diffs == 0) {
    t.st->validated++;
    snapFree(&sn);
    return true;
  }
  if(report) printf("[validate] %s: MISMATCH on call %u (frame %u; native ints %u, ref ints %u, ref cycles %llu)\n",
                    label, t.st->calls, (unsigned) s->frames, (unsigned) (c->intCount - ints0),
                    (unsigned) (rt->scratch->cpu->intCount - refInts0),
                    (unsigned long long) (rt->scratch->cycles));
  t.st->failed++;
  snapLoad(&sn, s);
  snapFree(&sn);
  return false;
}

static bool onHook(void* ctx, uint32_t adr) {
  int status;
  return dispatch(ctx, adr, &status);
}

// Interpret until the current routine returns.
static void interpretUntilReturn(uint16_t sp) {
  runUntilReturn(g_snes, sp, 0, true);
}

int rt_jump(void) {
  Cpu* c = g_cpu;
  uint32_t adr = ((uint32_t) c->k << 16) | c->pc;
  uint16_t sp = c->sp;
  int status;
  if(dispatch(g_rt, adr, &status)) return status;
  interpretUntilReturn(sp);
  return GEN_OK;
}

// Run the ROM routine at `target` (return address already pushed) as the
// original code: the generated variant if there is one, else the
// interpreter, never a hand port (ports use this to wrap the original).
int rt_callOriginal(uint32_t target) {
  Cpu* c = g_cpu;
  c->k = target >> 16;
  c->pc = target & 0xffff;
  uint16_t sp = c->sp;
  int gi = rt_genIndex(target, c->mf, c->xf);
  if(gi >= 0 && !g_rt->genStats[gi].disabled && g_genFuncs[gi].fn(0) == GEN_OK) return GEN_OK;
  interpretUntilReturn(sp);  // no variant, or it bailed: finish in the interpreter
  return GEN_OK;
}

// The same with emulated time stopped: native code's cycles are discarded and
// no interrupt or frame handoff happens until it returns. Only for routines
// that compute in WRAM without waiting on hardware.
int rt_callFrozen(uint32_t target) {
  rt_flush();
  g_timeFrozen++;
  int st = rt_callOriginal(target);
  g_timeFrozen--;
  return st;
}

int rt_call(uint32_t target) {
  Cpu* c = g_cpu;
  c->k = target >> 16;
  c->pc = target & 0xffff;
  return rt_jump();
}

// Service a pending interrupt at an instruction boundary (c->pc = resume
// point). Returns GEN_BAIL if the handler did not return to that point (some
// handlers never return, e.g. jumping into a reset sequence); the native code
// must then unwind and let the interpreter continue from the current state.
static int serviceInterrupt(void) {
  Cpu* c = g_cpu;
  uint16_t resumePc = c->pc, resumeSp = c->sp;
  uint8_t resumeK = c->k;
  PUSH8(c, c->k);
  PUSH16(c, c->pc);
  PUSH8(c, GETP(c));
  c->i = true;
  c->d = false;
  c->k = 0;
  c->intWanted = false;
  c->intCount++;
  if(c->nmiWanted) {
    c->nmiWanted = false;
    c->pc = R16L(0x00ffea);
  } else {
    c->pc = R16L(0x00ffee);
  }
  int status = rt_jump();  // the handler's RTI restores P, PC and the bank
  if(status == GEN_BAIL || c->pc != resumePc || c->k != resumeK || c->sp != resumeSp) return GEN_BAIL;
  return GEN_OK;
}

static bool interruptPending(Cpu* c) {
  return c->nmiWanted || (c->irqWanted && !c->i);
}

int rt_sync(void) {
  rt_flush();
  if(g_timeFrozen) return GEN_OK;
  rt_frameCheck();
  if(interruptPending(g_cpu)) return serviceInterrupt();
  return GEN_OK;
}

int rt_wai(void) {
  Cpu* c = g_cpu;
  while(!c->nmiWanted && !c->irqWanted) {
    g_cyc += 48;
    rt_flush();
    rt_frameCheck();
  }
  if(interruptPending(c)) return serviceInterrupt();
  return GEN_OK;
}

// ---------------------------------------------------------------------------
// Input

void rt_setInput(Runtime* rt, int dx, int dy, bool absolute, bool left, bool right, uint16_t pad) {
  Snes* s = rt->snes;
  if(absolute) {
    if(dx < 0) dx = 0;
    if(dx > 255) dx = 255;
    if(dy < 0) dy = 0;
    if(dy > 223) dy = 223;
    s->ram[CURSOR_X_ADR] = dx; s->ram[CURSOR_X_ADR + 1] = 0;
    s->ram[CURSOR_Y_ADR] = dy; s->ram[CURSOR_Y_ADR + 1] = 0;
  } else {
    input_mouseMove(s->input1, dx, dy);
  }
  input_mouseButtons(s->input1, left, right);
  s->input2->currentState = pad;
  if(rt->rightClickMode) {
    s->ram[RIGHT_CLICK_FLAG_ADR] = 1;
    s->ram[RIGHT_CLICK_FLAG_ADR + 1] = 0;
  }
  if(rt->strokeMode != STROKE_ORIGINAL) {
    // The mode follows the request, also mid-stroke. In dotted mode the game
    // does not update the previous point of a connected stroke ($26/$28), so
    // when lines come back while the button was held, the next line must
    // start from the last dot instead (mp_00AF5A, via strokeResync).
    bool want = rt->strokeMode == STROKE_CONNECTED;
    rt->strokeResync = want && !rt->strokeConnected && rt->strokeLeft;
    rt->strokeConnected = want;
    rt->strokeLeft = left;
    s->ram[STROKE_FLAG_ADR] = rt->strokeConnected;
    s->ram[STROKE_FLAG_ADR + 1] = 0;
  }
}

void rt_setStrokeMode(Runtime* rt, int mode) { rt->strokeMode = mode; }
void rt_setRightClickMode(Runtime* rt, bool on) { rt->rightClickMode = on; }

int rt_saveState(Runtime* rt, uint8_t* buf) { return snes_saveState(rt->snes, buf); }

bool rt_loadState(Runtime* rt, uint8_t* buf, int size) {
  if(!snes_loadState(rt->snes, buf, size)) return false;
  rt->vblankSeen = rt->snes->inVblank;  // the state was saved at a frame boundary
  return true;
}
bool rt_strokesEnhanced(void) { return g_rt && g_rt->strokeMode != STROKE_ORIGINAL; }
void rt_noteEnhanced(void) { if(g_rt) g_rt->enhancedRuns++; }
bool rt_takeStrokeResync(void) {
  if(!g_rt || !g_rt->strokeResync) return false;
  g_rt->strokeResync = false;
  return true;
}

// ---------------------------------------------------------------------------
// Lifecycle

Runtime* rt_create(const uint8_t* rom, int romSize, bool hooks) {
  buildIndexes();
  Runtime* rt = calloc(1, sizeof(Runtime));
  rt->snes = snes_init();
  // B, G, R, X bytes (= XRGB8888 little endian), what the frontends expect
  snes_setPixelFormat(rt->snes, pixelFormatXRGB);
  if(!snes_loadRom(rt->snes, rom, romSize)) {
    fprintf(stderr, "rt: could not load ROM\n");
    exit(1);
  }
  input_setType(rt->snes->input1, INPUT_MOUSE);  // Mario Paint: mouse in port 1
  input_setType(rt->snes->input2, INPUT_JOYPAD);
  rt->stats = calloc(g_numPorts + 1, sizeof(PortStats));
  rt->genStats = calloc(g_numGenFuncs + 1, sizeof(PortStats));
  rt->maxReports = 3;
  if(hooks) {
    rt->hookBits = calloc(1, 0x1000000 / 8);
    for(int i = 0; i < g_numPorts; i++) setHookBit(rt, g_ports[i].adr, true);
    for(int i = 0; i < g_numGenFuncs; i++) setHookBit(rt, g_genFuncs[i].adr, true);
    for(int i = 0; i < g_numGenResume; i++) setHookBit(rt, g_genResume[i].adr, true);
    rt->snes->cpu->hookBits = rt->hookBits;
    rt->snes->cpu->hook = onHook;
    rt->snes->cpu->hookCtx = rt;
    rt->rom = rom;
    rt->romSize = romSize;
    GameThread* t = calloc(1, sizeof(GameThread));
    t->rt = rt;
    handoffInit(t);
    rt->thread = t;
    handoffStart(t);
  }
  return rt;
}

void rt_destroy(Runtime* rt) {
  if(rt->thread) {
    GameThread* t = rt->thread;
    handoffQuit(t);
    free(t);
  }
  snes_free(rt->snes);
  if(rt->scratch) snes_free(rt->scratch);
  free(rt->hookBits);
  free(rt->stats);
  free(rt->genStats);
  free(rt);
}

static void selectList(const char* spec, bool enable, int count, PortStats* stats, uint32_t (*adrOf)(int)) {
  if(!strcmp(spec, "all") || !strcmp(spec, "none")) {
    bool on = !strcmp(spec, "all") ? enable : !enable;
    for(int i = 0; i < count; i++) stats[i].disabled = !on;
    return;
  }
  const char* s = spec;
  while(*s) {
    char* end;
    uint32_t adr = strtoul(s, &end, 16);
    if(end == s) break;
    bool found = false;
    for(int i = 0; i < count; i++) {
      if(adrOf(i) == adr) { stats[i].disabled = !enable; found = true; }
    }
    if(!found) fprintf(stderr, "no routine at %06X\n", (unsigned) adr);
    s = *end ? end + 1 : end;
  }
}

static uint32_t portAdr(int i) { return g_ports[i].adr; }
static uint32_t genAdr(int i) { return g_genFuncs[i].adr; }

void rt_selectPorts(Runtime* rt, const char* spec, bool enable) {
  if(rt->hookBits) selectList(spec, enable, g_numPorts, rt->stats, portAdr);
}

void rt_selectGen(Runtime* rt, const char* spec, bool enable) {
  if(!rt->hookBits) return;
  selectList(spec, enable, g_numGenFuncs, rt->genStats, genAdr);
  rt_applySettings(rt);
}

void rt_applySettings(Runtime* rt) {
  // Generated code calls other generated routines directly unless they are
  // disabled or each call must be validated individually.
  // Direct calls between generated routines skip the dispatcher, so not for
  // routines that have an enabled hand port (ports take precedence).
  for(int i = 0; i < g_numGenFuncs; i++) {
    int p = findPort(g_genFuncs[i].adr);
    bool ported = p >= 0 && !rt->stats[p].disabled;
    g_genDirect[i] = !rt->genStats[i].disabled && !rt->validate && !ported;
  }
}

void rt_printStats(Runtime* rt) {
  if(!rt->hookBits) return;
  int reached = 0, ok = 0;
  printf("%-8s %-40s %10s %10s %8s %9s\n", "addr", "port", "calls", "validated", "failed", "unchecked");
  for(int i = 0; i < g_numPorts; i++) {
    PortStats* st = &rt->stats[i];
    if(st->calls) reached++;
    if(st->calls && !st->failed) ok++;
    printf("%06X   %-40s %10u %10u %8u %9u%s\n", (unsigned) g_ports[i].adr, g_ports[i].name, st->calls, st->validated,
           st->failed, st->unchecked, st->disabled ? "  (disabled)" : "");
  }
  printf("hand ports: %d, %d reached, %d reached without failures\n", g_numPorts, reached, ok);
  int greached = 0, gok = 0, gfail = 0;
  uint64_t calls = 0, validated = 0, unchecked = 0;
  for(int i = 0; i < g_numGenFuncs; i++) {
    PortStats* st = &rt->genStats[i];
    calls += st->calls;
    validated += st->validated;
    unchecked += st->unchecked;
    if(st->calls) greached++;
    if(st->calls && !st->failed) gok++;
    if(st->failed) {
      gfail++;
      printf("gen %06X m%dx%d: %u calls, %u validated, %u FAILED, %u unchecked\n", (unsigned) g_genFuncs[i].adr,
             g_genFuncs[i].m, g_genFuncs[i].x, st->calls, st->validated, st->failed, st->unchecked);
    }
  }
  printf("resume entries: %u re-entries, %u validated, %u failed, %u unchecked\n", rt->resumeStats.calls,
         rt->resumeStats.validated, rt->resumeStats.failed, rt->resumeStats.unchecked);
  printf("generated: %d variants, %d reached, %d without failures, %d with failures; "
         "%llu calls, %llu validated, %llu unchecked\n",
         g_numGenFuncs, greached, gok, gfail, (unsigned long long) calls, (unsigned long long) validated,
         (unsigned long long) unchecked);
}
