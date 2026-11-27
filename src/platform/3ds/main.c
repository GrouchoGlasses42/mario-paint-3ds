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
// Controls: stylus = cursor + left button; L or R held while touching = right
// button; START + SELECT = save and quit.
#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "rt.h"
#include "gen_rt.h"
#include "ppu.h"

#define DIR_PATH "sdmc:/3ds/mariopaint"
#define SRAM_PATH DIR_PATH "/mariopaint.srm"
#define SCREEN_W 256
#define SCREEN_H 224
#define OFS_X 32
#define OFS_Y 8

#define AUDIO_RATE 32000
#define AUDIO_BUFS 4
#define AUDIO_FRAME 536  // max samples per 3DS frame (32000 / 59.83 = 534.9 on average)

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
    for(int x = 0; x < SCREEN_W; x++) {
      const uint8_t* p = src + x * 8;  // BGRX, even pixel of the doubled line
      dst[x * 240] = ((p[2] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[0] >> 3);
    }
  }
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
  int n = queued >= 3 ? 533 : queued <= 1 ? 536 : 535;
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
  clearBottom();
  printf("Generated routines: %d\n", g_numGenFuncs);
  printf("Stylus: cursor + left button\nL/R + stylus: right button\nSTART+SELECT: save and quit\n\n");

  u64 lastReport = svcGetSystemTick();
  u64 busyTicks = 0;
  int frames = 0, drawn = 0, cx = 128, cy = 112;
  // Adaptive frame skip: if emulating a frame takes longer than a 3DS frame,
  // skip drawing the next one (at most 2 in a row) so the game and the sound
  // keep full speed.
  const u64 frameBudget = SYSCLOCK_ARM11 / 60;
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
    bool right = touching && (held & (KEY_L | KEY_R));
    // Place the cursor only while the stylus is down; otherwise the game keeps
    // control of it (some screens move or reuse the cursor variables).
    rt_setInput(rt, touching ? cx : 0, touching ? cy : 0, touching, touching && !right, right, 0);

    if(frames == 0 && drawn == 0 && busyTicks == 0) logf_("frame\n");
    u64 t0 = svcGetSystemTick();
    ppu_skipRender = skipNext;
    rt_runFrame(rt);
    if(!skipNext) blitFrame(rt->snes->ppu);
    audioFrame(rt->snes);
    u64 spent = svcGetSystemTick() - t0;
    busyTicks += spent;

    if(!skipNext) {
      drawn++;
      gfxFlushBuffers();
      gfxSwapBuffers();
    }
    bool slow = spent > frameBudget;
    skipNext = slow && skipRun < 2;
    skipRun = skipNext ? skipRun + 1 : 0;
    if(!slow) gspWaitForVBlank();  // pace to the display when we have time

    frames++;
    u64 now = svcGetSystemTick();
    if(now - lastReport >= SYSCLOCK_ARM11) {
      double secs = (double) (now - lastReport) / SYSCLOCK_ARM11;
      double ms = (double) busyTicks / frames * 1000.0 / SYSCLOCK_ARM11;
      printf("\x1b[12;0H%5.1f game fps, %5.1f drawn, %5.1f ms/frame   \n", frames / secs, drawn / secs, ms);
      logf_("%.1f fps, %.1f drawn, %.1f ms\n", frames / secs, drawn / secs, ms);
      frames = 0;
      drawn = 0;
      busyTicks = 0;
      lastReport = now;
      uint32_t h = sramHash(rt->snes);
      if(h != savedHash) { saveSram(rt->snes); savedHash = h; }
    }
  }

  logf_("exit\n");
  saveSram(rt->snes);
  audioExit();
  rt_destroy(rt);
  free(rom);
  gfxExit();
  return 0;
}
