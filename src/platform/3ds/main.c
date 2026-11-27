// Nintendo 3DS frontend (New 3DS).
//
// Bottom screen: the SNES picture at 1:1, centred (32, 8) inside 320x240; the
// stylus places the game's cursor directly and acts as the left mouse button.
// Top screen: status text. Sound: the game's own SPC700 driver on the
// emulated S-DSP, played through NDSP.
//
// Files on the SD card, in sdmc:/3ds/mariopaint/:
//   rom.sfc (or "Mario Paint (Japan, USA).sfc")  your ROM dump, required
//   mariopaint.srm                               battery save (created)
//
// Controls: stylus = cursor + left button (connected strokes); L or R held =
// dotted strokes (the original's look); D-pad or A/B/X/Y held while touching =
// right button; START + SELECT = save and quit.
#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "rt.h"
#include "gen_rt.h"
#include "ppu.h"
#include "prof.h"
#include "render.h"

#define DIR_PATH "sdmc:/3ds/mariopaint"
#define SRAM_PATH DIR_PATH "/mariopaint.srm"
#define SCREEN_W 256
#define SCREEN_H 224
#define OFS_X 32
#define OFS_Y 8

#define AUDIO_RATE 32000
#define AUDIO_BUFS 4
#define AUDIO_FRAME 536  // max samples per frame (532.5 on average at 60.1 frames/s)

// Log file (overwritten each launch): startup steps and a status line per
// second, so problems can be reported even when the screen is unreadable.
static FILE* logFile;
static void logf_(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf_(const char* fmt, ...) {
  if(!logFile) return;
  va_list ap;
  va_start(ap, fmt);
  vfprintf(logFile, fmt, ap);
  va_end(ap);
  fflush(logFile);
}

static uint64_t ticks(void) { return svcGetSystemTick(); }

static uint8_t* readFile(const char* path, int* size) {
  FILE* f = fopen(path, "rb");
  if(!f) return NULL;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t* buf = malloc(n);
  if(!buf || fread(buf, 1, n, f) != (size_t) n) { free(buf); fclose(f); return NULL; }
  fclose(f);
  *size = (int) n;
  return buf;
}

static void waitForExit(void) {
  printf("\nPress START to exit.\n");
  while(aptMainLoop()) {
    hidScanInput();
    if(hidKeysDown() & KEY_START) break;
    gspWaitForVBlank();
  }
}

// ---------------------------------------------------------------------------
// Video: copy the PPU's line buffer into the bottom framebuffer (RGB565,
// rotated: the framebuffer is 240 pixels tall per column, column-major).

static void blitFrame(Ppu* ppu) {
  u16* fb = (u16*) gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
  for(int y = 0; y < SCREEN_H; y++) {
    int line = ppu->frameInterlace ? y : y + (ppu->evenFrame ? 0 : 239);
    const uint8_t* src = &ppu->pixelBuffer[line * 2048];
    int col = 239 - (y + OFS_Y);
    u16* dst = fb + OFS_X * 240 + col;
    src += ppu->pixelOutputFormat;  // BGRX: blue at byte 1 (XBGR: byte 0)
    for(int x = 0; x < SCREEN_W; x++) {
      const uint8_t* p = src + x * 8;  // B, G, R of the even pixel of the doubled line
      dst[x * 240] = ((p[2] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[0] >> 3);
    }
  }
}

// Frame from the render thread, already in framebuffer layout: columns
// 32..287 of the bottom screen are one contiguous block.
static void showFrame(const uint16_t* f) {
  u16* fb = (u16*) gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
  memcpy(fb + OFS_X * 240, f, RENDER_W * RENDER_3DS_COLUMN * sizeof(u16));
}

static void clearBottom(void) {
  for(int i = 0; i < 2; i++) {
    u16* fb = (u16*) gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    memset(fb, 0, 320 * 240 * 2);
    gfxSwapBuffers();
  }
}

// ---------------------------------------------------------------------------
// Audio

static ndspWaveBuf waveBufs[AUDIO_BUFS];
static int16_t* audioMem;
static bool audioOk;

static void audioInit(void) {
  if(R_FAILED(ndspInit())) {
    printf("No sound: NDSP unavailable (dump dspfirm.cdc\nwith DSP1 to enable audio).\n");
    return;
  }
  ndspSetOutputMode(NDSP_OUTPUT_STEREO);
  ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
  ndspChnSetRate(0, AUDIO_RATE);
  ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
  float mix[12] = { 1.0f, 1.0f };
  ndspChnSetMix(0, mix);
  audioMem = linearAlloc(AUDIO_BUFS * AUDIO_FRAME * 4);
  memset(audioMem, 0, AUDIO_BUFS * AUDIO_FRAME * 4);
  memset(waveBufs, 0, sizeof(waveBufs));
  for(int i = 0; i < AUDIO_BUFS; i++) {
    waveBufs[i].data_vaddr = audioMem + i * AUDIO_FRAME * 2;
    waveBufs[i].nsamples = AUDIO_FRAME;
    waveBufs[i].status = NDSP_WBUF_DONE;
  }
  audioOk = true;
}

static void audioFrame(Snes* snes) {
  if(!audioOk) return;
  // Keep about two buffers queued: produce slightly fewer samples when the
  // queue fills up and slightly more when it drains (the SNES and the 3DS
  // display run at slightly different rates).
  int queued = 0, freeBuf = -1;
  for(int i = 0; i < AUDIO_BUFS; i++) {
    if(waveBufs[i].status == NDSP_WBUF_DONE) { if(freeBuf < 0) freeBuf = i; }
    else queued++;
  }
  if(freeBuf < 0) return;  // fully queued: drop this frame's audio
  // 32000 Hz at 60.0988 frames/s = 532.5 samples per frame
  int n = queued >= 3 ? 529 : queued <= 1 ? 536 : 532;
  int16_t* buf = (int16_t*) waveBufs[freeBuf].data_vaddr;
  snes_setSamples(snes, buf, n);
  waveBufs[freeBuf].nsamples = n;
  DSP_FlushDataCache(buf, n * 4);
  ndspChnWaveBufAdd(0, &waveBufs[freeBuf]);
}

static void audioExit(void) {
  if(!audioOk) return;
  ndspChnWaveBufClear(0);
  ndspExit();
  linearFree(audioMem);
}

// ---------------------------------------------------------------------------
// Battery save

static uint32_t sramHash(Snes* s) {
  uint32_t h = 2166136261u;
  for(uint32_t i = 0; i < s->cart->ramSize; i++) h = (h ^ s->cart->ram[i]) * 16777619u;
  return h;
}

static void saveSram(Snes* s) {
  static uint8_t buf[0x20000];
  int size = snes_saveBattery(s, buf);
  if(size <= 0) return;
  FILE* f = fopen(SRAM_PATH, "wb");
  if(f) { fwrite(buf, 1, size, f); fclose(f); }
}

// ---------------------------------------------------------------------------

int main(int argc, char** argv) {
  osSetSpeedupEnable(true);
  gfxInitDefault();
  gfxSetScreenFormat(GFX_BOTTOM, GSP_RGB565_OES);
  gfxSetDoubleBuffering(GFX_BOTTOM, true);
  consoleInit(GFX_TOP, NULL);
  printf("Mario Paint - native 3DS port (WIP)\n\n");

  mkdir("sdmc:/3ds", 0777);
  mkdir(DIR_PATH, 0777);
  logFile = fopen(DIR_PATH "/log.txt", "w");
  logf_("start\n");
  int romSize = 0;
  uint8_t* rom = readFile(DIR_PATH "/rom.sfc", &romSize);
  if(!rom) rom = readFile(DIR_PATH "/Mario Paint (Japan, USA).sfc", &romSize);
  if(!rom) {
    printf("ROM not found. Put your dump at\n" DIR_PATH "/rom.sfc\n");
    waitForExit();
    gfxExit();
    return 0;
  }

  logf_("rom %d bytes\n", romSize);
  Runtime* rt = rt_create(rom, romSize, true);
  logf_("runtime %p\n", (void*) rt);
  rt_applySettings(rt);
  int sramSize;
  uint8_t* sram = readFile(SRAM_PATH, &sramSize);
  if(sram) { snes_loadBattery(rt->snes, sram, sramSize); free(sram); }
  uint32_t savedHash = sramHash(rt->snes);

  audioInit();
  logf_("audio %d\n", audioOk);
  // Draw on another core: core 2 (New 3DS), else core 1 (system core, needs
  // a CPU time allowance), else inline on this core.
  const char* renderWhere = "core 2";
  Render* render = render_start(rt->snes, 2, RENDER_3DS_BOTTOM);
  if(!render) {
    APT_SetAppCpuTimeLimit(80);
    render = render_start(rt->snes, 1, RENDER_3DS_BOTTOM);
    renderWhere = "core 1";
  }
  if(!render) renderWhere = "inline";
  logf_("render %s\n", renderWhere);
  clearBottom();
  printf("Generated routines: %d\nRendering: %s\n", g_numGenFuncs, renderWhere);
  printf("Stylus: draw (connected strokes)\nHold L/R: dotted strokes\nHold D-pad/ABXY + stylus: right button\nSTART+SELECT: save and quit\n\n");

  prof_ticks = ticks;
  u64 lastReport = svcGetSystemTick();
  u64 busyTicks = 0;
  int frames = 0, drawn = 0, cx = 128, cy = 112;
  // Adaptive frame skip: if emulating a frame takes longer than a 3DS frame,
  // skip drawing the next one (at most 2 in a row) so the game and the sound
  // keep full speed.
  const u64 frameBudget = SYSCLOCK_ARM11 / 60;
  // Pace to the SNES frame rate (60.0988 Hz) with a deadline: a slow frame is
  // made up by not sleeping after the next ones, instead of losing a vblank.
  const double framePeriod = SYSCLOCK_ARM11 / 60.0988;
  double deadline = (double) svcGetSystemTick();
  int skipRun = 0;
  bool skipNext = false;
  while(aptMainLoop()) {
    hidScanInput();
    u32 held = hidKeysHeld();
    if((held & KEY_START) && (held & KEY_SELECT)) break;
    touchPosition tp;
    bool touching = held & KEY_TOUCH;
    if(touching) {
      hidTouchRead(&tp);
      cx = tp.px - OFS_X;
      cy = tp.py - OFS_Y;
    }
    const u32 rightKeys = KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT | KEY_A | KEY_B | KEY_X | KEY_Y;
    bool right = touching && (held & rightKeys);
    rt_setStrokeMode(rt, (held & (KEY_L | KEY_R)) ? STROKE_DOTTED : STROKE_CONNECTED);
    // Place the cursor only while the stylus is down; otherwise the game keeps
    // control of it (some screens move or reuse the cursor variables).
    rt_setInput(rt, touching ? cx : 0, touching ? cy : 0, touching, touching && !right, right, 0);

    u64 t0 = svcGetSystemTick();
    bool show;
    if(render) {
      rt_runFrame(rt);
      const uint16_t* f = render_latest(render);  // newest finished frame, if any
      show = f != NULL;
      if(show) showFrame(f);
    } else {
      ppu_skipRender = skipNext;
      rt_runFrame(rt);
      show = !skipNext;
      if(show) blitFrame(rt->snes->ppu);
    }
    audioFrame(rt->snes);
    u64 spent = svcGetSystemTick() - t0;
    busyTicks += spent;

    if(show) {
      drawn++;
      gfxFlushBuffers();
      gfxSwapBuffers();
    }
    bool slow = spent > frameBudget;
    skipNext = !render && slow && skipRun < 2;
    skipRun = skipNext ? skipRun + 1 : 0;
    deadline += framePeriod;
    double now0 = (double) svcGetSystemTick();
    if(now0 < deadline) {
      svcSleepThread((s64) ((deadline - now0) * 1e9 / SYSCLOCK_ARM11));
    } else if(now0 - deadline > 4 * framePeriod) {
      deadline = now0;  // far behind (e.g. after the HOME menu): don't race to catch up
    }

    frames++;
    u64 now = svcGetSystemTick();
    if(now - lastReport >= SYSCLOCK_ARM11) {
      double secs = (double) (now - lastReport) / SYSCLOCK_ARM11;
      double ms = (double) busyTicks / frames * 1000.0 / SYSCLOCK_ARM11;
      printf("\x1b[14;0H%5.1f game fps, %5.1f drawn, %5.1f ms/frame   \n", frames / secs, drawn / secs, ms);
      double toMs = 1000.0 / SYSCLOCK_ARM11 / frames;
      uint32_t rDrawn = 0, rSkipped = 0;
      if(render) render_stats(render, &rDrawn, &rSkipped);
      logf_("%.1f fps, %.1f drawn, %.1f ms (ppu %.1f, apu %.1f), render %u/%u skipped\n", frames / secs,
            drawn / secs, ms, g_prof.ppu * toMs, g_prof.apu * toMs, (unsigned) rSkipped,
            (unsigned) (rDrawn + rSkipped));
      g_prof.ppu = g_prof.apu = 0;
      frames = 0;
      drawn = 0;
      busyTicks = 0;
      lastReport = now;
      uint32_t h = sramHash(rt->snes);
      if(h != savedHash) { saveSram(rt->snes); savedHash = h; }
    }
  }

  logf_("exit\n");
  render_stop(render);
  saveSram(rt->snes);
  audioExit();
  rt_destroy(rt);
  free(rom);
  gfxExit();
  return 0;
}
