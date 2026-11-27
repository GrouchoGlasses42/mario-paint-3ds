// Threaded rendering, see render.h.
//
// The log is a single-producer/single-consumer ring of 32-bit entries
// (ppu.h, PPU_LOG_*). The producer publishes its write index at each line and
// frame event; the consumer sleeps on an event when the ring is empty. If the
// render thread falls more than a frame behind, it replays the next frame
// without drawing it (state stays exact, only the picture is skipped).
// Finished frames go through a triple buffer, so neither side ever waits for
// the other to finish with a frame.
#include <stdlib.h>
#include <string.h>

#include "render.h"
#include "ppu.h"

#define LOG_SIZE (1u << 18)  // entries (1 MB); a busy frame logs a few thousand
#define FRESH 4              // flag in `ready`: a new frame is waiting

#ifdef __3DS__
#include <3ds.h>
typedef LightEvent Event;
static void eventInit(Event* e) { LightEvent_Init(e, RESET_ONESHOT); }
static void eventSignal(Event* e) { LightEvent_Signal(e); }
static void eventWait(Event* e) { LightEvent_Wait(e); }
static void yieldCpu(void) { svcSleepThread(100000); }
#else
#include <pthread.h>
#include <sched.h>
typedef struct { pthread_mutex_t mu; pthread_cond_t cv; bool set; } Event;
static void eventInit(Event* e) {
  pthread_mutex_init(&e->mu, NULL);
  pthread_cond_init(&e->cv, NULL);
  e->set = false;
}
static void eventSignal(Event* e) {
  pthread_mutex_lock(&e->mu);
  e->set = true;
  pthread_cond_signal(&e->cv);
  pthread_mutex_unlock(&e->mu);
}
static void eventWait(Event* e) {
  pthread_mutex_lock(&e->mu);
  while(!e->set) pthread_cond_wait(&e->cv, &e->mu);
  e->set = false;
  pthread_mutex_unlock(&e->mu);
}
static void yieldCpu(void) { sched_yield(); }
#endif

struct Render {
  Ppu* src;  // the emulated PPU (logs)
  Ppu* ppu;  // the replaying copy (draws)
  uint32_t* log;
  // producer side
  uint32_t w;           // next write index (local)
  uint32_t tailSeen;    // last tail value read
  uint32_t head;        // published write index (atomic)
  uint32_t framesLogged;  // vblanks logged (atomic)
  // consumer side
  uint32_t tail;        // read index (atomic)
  uint32_t framesDone;  // vblanks replayed (atomic)
  int sleeping;         // consumer waiting for entries (atomic)
  bool drawing;         // drawing the current frame
  int writeIdx;         // buffer being drawn
  int ready;            // completed buffer index | FRESH (atomic)
  int displayIdx;       // buffer held by the frontend
  uint16_t* bufs[3];     // published frames, in `layout`
  uint16_t* work;        // the frame being drawn (row-major)
  int layout;
  uint32_t drawn, skipped;
  bool quit;
  Event wake, drained;
  int drainWanted;      // atomic
#ifdef __3DS__
  Thread thread;
#else
  pthread_t thread;
#endif
};

bool render_noSkip;

static void publish(Render* r) {
  __atomic_store_n(&r->head, r->w, __ATOMIC_SEQ_CST);
  if(__atomic_load_n(&r->sleeping, __ATOMIC_SEQ_CST)) eventSignal(&r->wake);
}

static void logEntry(void* ctx, uint32_t e) {
  Render* r = ctx;
  if(r->w - r->tailSeen >= LOG_SIZE) {
    publish(r);
    for(;;) {
      r->tailSeen = __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);
      if(r->w - r->tailSeen < LOG_SIZE) break;
      yieldCpu();
    }
  }
  r->log[r->w & (LOG_SIZE - 1)] = e;
  r->w++;
  uint32_t type = e >> 24;
  if(type == PPU_LOG_VBLANK) __atomic_add_fetch(&r->framesLogged, 1, __ATOMIC_SEQ_CST);
  if(type == PPU_LOG_LINE || type == PPU_LOG_VBLANK || (r->w & 1023) == 0) publish(r);
}

static int bufPixels(int layout) {
  return layout == RENDER_3DS_BOTTOM ? RENDER_W * RENDER_3DS_COLUMN : RENDER_W * RENDER_H;
}

// Finished row-major frame -> published buffer in the output layout (the 3DS
// rotation is done here, on the render core, in 8x8 blocks).
static void convertFrame(Render* r, uint16_t* dst) {
  const uint16_t* src = r->work;
  if(r->layout != RENDER_3DS_BOTTOM) {
    memcpy(dst, src, RENDER_W * RENDER_H * sizeof(uint16_t));
    return;
  }
  const int top = 8;  // picture rows 0..223 -> framebuffer rows 8..231
  for(int by = 0; by < RENDER_H; by += 8) {
    for(int bx = 0; bx < RENDER_W; bx += 8) {
      for(int y = by; y < by + 8; y++) {
        const uint16_t* s = src + y * RENDER_W + bx;
        uint16_t* d = dst + bx * RENDER_3DS_COLUMN + (RENDER_3DS_COLUMN - 1 - (y + top));
        for(int x = 0; x < 8; x++) d[x * RENDER_3DS_COLUMN] = s[x];
      }
    }
  }
}

static void frameDone(Render* r) {
  if(r->drawing) {
    convertFrame(r, r->bufs[r->writeIdx]);
    int prev = __atomic_exchange_n(&r->ready, r->writeIdx | FRESH, __ATOMIC_ACQ_REL);
    r->writeIdx = prev & 3;
    r->drawn++;
  } else {
    r->skipped++;
  }
  __atomic_add_fetch(&r->framesDone, 1, __ATOMIC_SEQ_CST);
}

static void renderLoop(Render* r) {
  uint32_t t = 0;
  for(;;) {
    uint32_t h = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
    if(t == h) {
      __atomic_store_n(&r->tail, t, __ATOMIC_RELEASE);
      if(__atomic_load_n(&r->drainWanted, __ATOMIC_SEQ_CST)) {
        __atomic_store_n(&r->drainWanted, 0, __ATOMIC_SEQ_CST);
        eventSignal(&r->drained);
      }
      if(__atomic_load_n(&r->quit, __ATOMIC_SEQ_CST)) return;
      __atomic_store_n(&r->sleeping, 1, __ATOMIC_SEQ_CST);
      if(__atomic_load_n(&r->head, __ATOMIC_SEQ_CST) == t && !__atomic_load_n(&r->quit, __ATOMIC_SEQ_CST) &&
         !__atomic_load_n(&r->drainWanted, __ATOMIC_SEQ_CST)) {
        eventWait(&r->wake);
      }
      __atomic_store_n(&r->sleeping, 0, __ATOMIC_SEQ_CST);
      continue;
    }
    while(t != h) {
      uint32_t e = r->log[t & (LOG_SIZE - 1)];
      t++;
      switch(e >> 24) {
        case PPU_LOG_LINE:
          if(r->drawing) ppu_replay(r->ppu, e, true);
          __atomic_store_n(&r->tail, t, __ATOMIC_RELEASE);
          break;
        case PPU_LOG_FRAMESTART: {
          ppu_replay(r->ppu, e, false);
          // more than one further frame already logged: we are behind, skip drawing this one
          uint32_t behind = __atomic_load_n(&r->framesLogged, __ATOMIC_SEQ_CST) - r->framesDone;
          r->drawing = behind < 2 || render_noSkip;
          break;
        }
        case PPU_LOG_VBLANK:
          ppu_replay(r->ppu, e, false);
          frameDone(r);
          break;
        default:
          ppu_replay(r->ppu, e, false);
          break;
      }
    }
  }
}

#ifdef __3DS__
static void threadEntry(void* arg) { renderLoop(arg); }
#else
static void* threadEntry(void* arg) {
  renderLoop(arg);
  return NULL;
}
#endif

Render* render_start(Snes* snes, int core, int layout) {
  Render* r = calloc(1, sizeof(Render));
  r->src = snes->ppu;
  r->log = malloc(LOG_SIZE * sizeof(uint32_t));
  r->layout = layout;
  for(int i = 0; i < 3; i++) r->bufs[i] = calloc(bufPixels(layout), sizeof(uint16_t));  // margins stay black
  r->work = calloc(RENDER_W * RENDER_H, sizeof(uint16_t));
  r->ppu = malloc(sizeof(Ppu));
  memcpy(r->ppu, snes->ppu, sizeof(Ppu));
  r->ppu->logFn = NULL;
  r->ppu->logCtx = NULL;
  r->ppu->palDirty = true;
  r->writeIdx = 0;
  r->ready = 1;
  r->displayIdx = 2;
  r->ppu->out565 = r->work;
  r->drawing = true;
  eventInit(&r->wake);
  eventInit(&r->drained);
  bool ok;
#ifdef __3DS__
  s32 prio = 0x30;
  svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
  r->thread = threadCreate(threadEntry, r, 64 * 1024, prio, core, false);
  ok = r->thread != NULL;
#else
  (void) core;
  ok = pthread_create(&r->thread, NULL, threadEntry, r) == 0;
#endif
  if(!ok) {
    free(r->ppu);
    for(int i = 0; i < 3; i++) free(r->bufs[i]);
    free(r->work);
    free(r->log);
    free(r);
    return NULL;
  }
  snes->ppu->logCtx = r;
  snes->ppu->logFn = logEntry;
  return r;
}

void render_stop(Render* r) {
  if(!r) return;
  r->src->logFn = NULL;
  r->src->logCtx = NULL;
  __atomic_store_n(&r->quit, true, __ATOMIC_SEQ_CST);
  publish(r);
  eventSignal(&r->wake);
#ifdef __3DS__
  threadJoin(r->thread, U64_MAX);
  threadFree(r->thread);
#else
  pthread_join(r->thread, NULL);
#endif
  free(r->ppu);
  for(int i = 0; i < 3; i++) free(r->bufs[i]);
  free(r->work);
  free(r->log);
  free(r);
}

const uint16_t* render_latest(Render* r) {
  if(!(__atomic_load_n(&r->ready, __ATOMIC_ACQUIRE) & FRESH)) return NULL;
  int prev = __atomic_exchange_n(&r->ready, r->displayIdx, __ATOMIC_ACQ_REL);
  r->displayIdx = prev & 3;
  return r->bufs[r->displayIdx];
}

const uint16_t* render_frame(Render* r) {
  const uint16_t* f = render_latest(r);
  return f ? f : r->bufs[r->displayIdx];
}

void render_drain(Render* r) {
  publish(r);
  __atomic_store_n(&r->drainWanted, 1, __ATOMIC_SEQ_CST);
  eventSignal(&r->wake);
  eventWait(&r->drained);
}

void render_stats(Render* r, uint32_t* drawn, uint32_t* skipped) {
  *drawn = r->drawn;
  *skipped = r->skipped;
}
