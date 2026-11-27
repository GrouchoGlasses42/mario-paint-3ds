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
#include "ui.h"
#include "photo.h"
#include "wav.h"
#include "mp3.h"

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

static SongRec songRec;  // SAVE SONG recording

// One frame of sound: to NDSP, and to the song recording while one runs
// (also without NDSP, or when this frame's audio has to be dropped).
static void audioFrame(Snes* snes, bool record) {
  static int16_t spare[AUDIO_FRAME * 2];
  static unsigned odd;
  int queued = 0, freeBuf = -1;
  if(audioOk) {
    for(int i = 0; i < AUDIO_BUFS; i++) {
      if(waveBufs[i].status == NDSP_WBUF_DONE) { if(freeBuf < 0) freeBuf = i; }
      else queued++;
    }
  }
  if(freeBuf < 0 && !record) return;  // no sound out (fully queued, or no NDSP)
  // Keep about two buffers queued: produce slightly fewer samples when the
  // queue fills up and slightly more when it drains (the SNES and the 3DS
  // display run at slightly different rates). 32000 Hz at 60.0988 frames/s
  // = 532.5 samples per frame.
  int n = !audioOk ? ((++odd & 1) ? 533 : 532) : queued >= 3 ? 529 : queued <= 1 ? 536 : 532;
  int16_t* buf = freeBuf >= 0 ? (int16_t*) waveBufs[freeBuf].data_vaddr : spare;
  snes_setSamples(snes, buf, n);
  if(record) songrec_append(&songRec, buf, n);
  if(freeBuf < 0) return;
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
// Debug screenshots: with DIR_PATH/debug-shots present, both screens are saved
// as BMP files every 10 seconds (for checking the interface in an emulator).

static void saveBmp(const char* path, const u16* fb, int w) {
  FILE* f = fopen(path, "wb");
  if(!f) return;
  int rowBytes = w * 3, size = 54 + rowBytes * 240;
  uint8_t hdr[54] = { 'B', 'M' };
  *(uint32_t*) (hdr + 2) = size;
  hdr[10] = 54; hdr[14] = 40;
  *(int32_t*) (hdr + 18) = w;
  *(int32_t*) (hdr + 22) = 240;
  hdr[26] = 1; hdr[28] = 24;
  fwrite(hdr, 1, 54, f);
  static uint8_t row[400 * 3];
  for(int y = 239; y >= 0; y--) {  // BMP rows bottom up
    for(int x = 0; x < w; x++) {
      u16 c = fb[x * 240 + (239 - y)];
      row[x * 3] = (c & 31) << 3;
      row[x * 3 + 1] = ((c >> 5) & 63) << 2;
      row[x * 3 + 2] = (c >> 11) << 3;
    }
    fwrite(row, 1, rowBytes, f);
  }
  fclose(f);
}

// ---------------------------------------------------------------------------
// SAVE PHOTO: the JPEG is encoded on a low-priority thread (it uses the main
// core's idle time between frames), so the game keeps running.

// SAVE SONG: the recording is handed to the same thread and written as
// sdmc:/3ds/mariopaint/songs/SONG_####.WAV.

static struct {
  volatile int state;  // 0 idle, 1 saving, 2 saved, 3 failed
  bool song;           // a song (else a photo)
  uint16_t frame[256 * 240];
  SongRec rec;
  char name[32];
  bool mp3ok;
  volatile float progress;  // MP3 encoding
  u64 started;
} saveJob;

static void saveThread(void* arg) {
  (void) arg;
  bool ok;
  if(saveJob.song) {
    // WAV in the app folder, MP3 in sdmc:/Music for the 3DS Sound app
    ok = wav_saveSong(DIR_PATH "/songs", &saveJob.rec, AUDIO_RATE, saveJob.name, sizeof(saveJob.name));
    int number = 0;
    if(ok) sscanf(saveJob.name, "SONG_%d", &number);
    mkdir("sdmc:/Music", 0777);
    saveJob.progress = 0;
    saveJob.mp3ok = ok && mp3_saveSong("sdmc:/Music/Mario Paint", &saveJob.rec, AUDIO_RATE, number, &saveJob.progress);
    songrec_free(&saveJob.rec);
  } else {
    ok = photo_save("sdmc:", saveJob.frame, saveJob.name, sizeof(saveJob.name));
  }
  __atomic_store_n(&saveJob.state, ok ? 2 : 3, __ATOMIC_SEQ_CST);
}

static int saveCore = -2;  // core 1 (system core) when the app has time there, else the main core

static void startSaveThread(void) {
  saveJob.started = svcGetSystemTick();
  s32 prio = 0x30;
  svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
  Thread t = threadCreate(saveThread, NULL, 64 * 1024, prio + 8 > 0x3F ? 0x3F : prio + 8, saveCore, true);
  if(!t && saveCore != -2) {
    saveCore = -2;
    t = threadCreate(saveThread, NULL, 64 * 1024, prio + 8 > 0x3F ? 0x3F : prio + 8, -2, true);
  }
  if(!t) {
    if(saveJob.song) songrec_free(&saveJob.rec);
    saveJob.state = 3;
  }
}

static void requestSave(void* ctx, const uint16_t* frame) {
  Ui* ui = ctx;
  if(saveJob.state != 0) return;
  memcpy(saveJob.frame, frame, sizeof(saveJob.frame));
  saveJob.song = false;
  saveJob.state = 1;
  ui->saving = true;
  startSaveThread();
}

static SongRec pendingSong;  // a finished recording waiting for the save thread

static void startPendingSong(Ui* ui) {
  if(!pendingSong.frames || saveJob.state != 0) return;
  saveJob.rec = pendingSong;  // hand the recording over
  memset(&pendingSong, 0, sizeof(pendingSong));
  saveJob.song = true;
  saveJob.state = 1;
  ui->saving = true;
  startSaveThread();
}

static void saveSong(Ui* ui) {
  logf_("song recorded: %u samples%s\n", (unsigned) songRec.frames, songRec.oom ? " (out of memory)" : "");
  if(!songRec.frames || pendingSong.frames) {
    ui_message(ui, songRec.frames ? "STILL SAVING..." : "NOTHING RECORDED", 150);
    songrec_free(&songRec);
    return;
  }
  pendingSong = songRec;
  memset(&songRec, 0, sizeof(songRec));
  ui->saving = true;
  startPendingSong(ui);  // now, or when the current save finishes
}

static void startPendingSong(Ui* ui);

static void pollSave(Ui* ui) {
  int st = __atomic_load_n(&saveJob.state, __ATOMIC_SEQ_CST);
  if(st == 0) startPendingSong(ui);
  if(st == 1 && saveJob.song) {
    char msg[40];
    snprintf(msg, sizeof(msg), "SAVING SONG %d%%", (int) (saveJob.progress * 100));
    ui_message(ui, msg, 30);
  }
  if(st < 2) return;
  char msg[48];
  if(st == 2 && saveJob.song) snprintf(msg, sizeof(msg), "SAVED %.9s %s", saveJob.name, saveJob.mp3ok ? "WAV+MP3" : "(NO MP3)");
  else if(st == 2) snprintf(msg, sizeof(msg), "SAVED %s", saveJob.name);
  else snprintf(msg, sizeof(msg), "SAVE FAILED");
  logf_("%s (%.1f s)\n", msg, (double) (svcGetSystemTick() - saveJob.started) / SYSCLOCK_ARM11);
  ui_message(ui, msg, 240);
  ui->saving = pendingSong.frames != 0;
  saveJob.state = 0;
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

  mkdir("sdmc:/3ds", 0777);
  mkdir(DIR_PATH, 0777);
  logFile = fopen(DIR_PATH "/log.txt", "w");
  logf_("start\n");
  int romSize = 0;
  uint8_t* rom = readFile(DIR_PATH "/rom.sfc", &romSize);
  if(!rom) rom = readFile(DIR_PATH "/Mario Paint (Japan, USA).sfc", &romSize);
  if(!rom) {
    consoleInit(GFX_TOP, NULL);
    printf("Mario Paint - native 3DS port\n\nROM not found. Put your dump at\n" DIR_PATH "/rom.sfc\n");
    waitForExit();
    gfxExit();
    return 0;
  }

  logf_("rom %d bytes\n", romSize);
  // both screens: RGB565, double buffered (top: interface, bottom: picture + buttons)
  gfxSetScreenFormat(GFX_TOP, GSP_RGB565_OES);
  gfxSetScreenFormat(GFX_BOTTOM, GSP_RGB565_OES);
  gfxSetDoubleBuffering(GFX_TOP, true);
  gfxSetDoubleBuffering(GFX_BOTTOM, true);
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
  // Saves (JPEG/MP3 encoding) run on the system core when we may use it.
  if(render && strcmp(renderWhere, "core 1") != 0 && R_SUCCEEDED(APT_SetAppCpuTimeLimit(50))) saveCore = 1;
  logf_("saves on core %d\n", saveCore);
  clearBottom();
  logf_("generated routines %d\n", g_numGenFuncs);
  Ui ui;
  ui_init(&ui);
  ui.save = requestSave;
  ui.saveCtx = &ui;
  const uint16_t* cur = NULL;  // newest picture (render thread layout), for the interface
  char status[48];
  snprintf(status, sizeof(status), audioOk ? "STARTING" : "NO SOUND: NEED DSPFIRM.CDC");

  prof_ticks = ticks;
  u64 lastReport = svcGetSystemTick();
  u64 busyTicks = 0;
  int frames = 0, drawn = 0;
  unsigned tick = 0;
  struct stat st;
  bool debugShots = stat(DIR_PATH "/debug-shots", &st) == 0;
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
    touchPosition tp = { 0, 0 };
    bool touching = held & KEY_TOUCH;
    if(touching) hidTouchRead(&tp);
    const u32 rightKeys = KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT | KEY_A | KEY_B | KEY_X | KEY_Y;
    unsigned keys = ((held & (KEY_L | KEY_R)) ? UI_KEY_DOTTED : 0) | ((held & rightKeys) ? UI_KEY_RIGHT : 0);
    // side buttons, or the game (the cursor is placed only while the stylus
    // is down; otherwise the game keeps control of it)
    pollSave(&ui);
    ui_frame(&ui, rt, touching, tp.px, tp.py, keys, cur);

    u64 t0 = svcGetSystemTick();
    bool show;
    if(render) {
      rt_runFrame(rt);
      const uint16_t* f = render_latest(render);  // newest finished frame, if any
      show = f != NULL;
      if(show) {
        cur = f;
        showFrame(f);
      }
    } else {
      ppu_skipRender = skipNext;
      rt_runFrame(rt);
      show = !skipNext;
      if(show) blitFrame(rt->snes->ppu);
    }
    audioFrame(rt->snes, ui.recordSong);
    if(ui.songDone) {
      ui.songDone = false;
      saveSong(&ui);
    }
    u64 spent = svcGetSystemTick() - t0;
    busyTicks += spent;

    if(show) {
      drawn++;
      ui_drawBottom(&ui, rt, (uint16_t*) gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL));
    }
    bool top = (++tick & 1) == 0;  // the top screen at 30 Hz
    if(top) ui_drawTop(&ui, rt, (uint16_t*) gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL), cur, status);
    if(show || top) gfxFlushBuffers();
    if(show) gfxScreenSwapBuffers(GFX_BOTTOM, false);
    if(debugShots && tick == 1500 && cur) requestSave(&ui, cur);  // exercise SAVE PHOTO once
    if(debugShots && tick == 1800) ui.recordSong = true;            // and a 5-second recording
    if(debugShots && tick == 2100) { ui.recordSong = false; ui.songDone = true; }
    if(debugShots && top && tick % 600 == 0) {
      char path[64];
      snprintf(path, sizeof(path), DIR_PATH "/shot%u_top.bmp", tick / 600);
      saveBmp(path, (u16*) gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL), 400);
      snprintf(path, sizeof(path), DIR_PATH "/shot%u_bottom.bmp", tick / 600);
      saveBmp(path, (u16*) gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL), 320);
    }
    if(top) gfxScreenSwapBuffers(GFX_TOP, false);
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
      snprintf(status, sizeof(status), "%.0f FPS  %.1f MS%s", frames / secs, ms, audioOk ? "" : "  NO SOUND");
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

  // let saves finish (including a queued song)
  for(;;) {
    int st = __atomic_load_n(&saveJob.state, __ATOMIC_SEQ_CST);
    if(st == 1) { svcSleepThread(10000000); continue; }
    if(st >= 2) { pollSave(&ui); continue; }
    if(pendingSong.frames) { startPendingSong(&ui); continue; }
    break;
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
