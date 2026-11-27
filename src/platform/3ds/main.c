// Nintendo 3DS frontend (New 3DS).
//
// Bottom screen: the SNES picture at 1:1, centred (32, 8) inside 320x240; the
// stylus places the game's cursor directly and acts as the left mouse button.
// Side strips and top screen: the interface (src/platform/ui.c). Sound: the
// game's own SPC700 driver on the emulated S-DSP, played through NDSP.
//
// Files on the SD card, in sdmc:/3ds/mariopaint/:
//   rom.sfc (or "Mario Paint (Japan, USA).sfc")  your ROM dump, if not packed
//                                                in the app (romfs:/rom.sfc)
//   mariopaint.srm                               battery save
//   slot1.state .. slot5.state, slotN.thm        save states (whole machine, thumbnails)
//   settings.ini                                 settings
//   log.txt                                      startup steps, fps, exit timings
// Photos go to sdmc:/DCIM/100NIN03, song MP3s to sdmc:/Music/Mario Paint.
//
// Controls: see ui.h; START + SELECT = save and quit.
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
#include "mp3.h"
#include "store.h"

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

static void waitForExit(void) {
  printf("\nPress START to exit.\n");
  while(aptMainLoop()) {
    hidScanInput();
    if(hidKeysDown() & KEY_START) break;
    gspWaitForVBlank();
  }
}

// ---------------------------------------------------------------------------
// Video. The bottom and top screens are composed off-screen (the picture, then
// the interface over it) and copied to the framebuffer in one go: the frames
// are not locked to the display's refresh, so drawing straight into the
// framebuffer could show a half-drawn interface (moving bands). Layout as the
// framebuffers: RGB565, column-major, 240 pixels per column.
static u16 bottomBuf[320 * 240], topBuf[400 * 240];

// Without a render thread: the PPU's line buffer, rotated.
static void blitFrame(Ppu* ppu) {
  u16* fb = bottomBuf;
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
  memcpy(bottomBuf + OFS_X * 240, f, RENDER_W * RENDER_3DS_COLUMN * sizeof(u16));
}

static void presentBottom(void) {
  memcpy(gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL), bottomBuf, sizeof(bottomBuf));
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
    printf("No sound: NDSP unavailable. Dump the DSP\nfirmware with Luma3DS: L+Down+SELECT,\nMiscellaneous options, Dump DSP firmware.\n");
    return;
  }
  ndspSetOutputMode(NDSP_OUTPUT_STEREO);
  ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
  ndspChnSetRate(0, AUDIO_RATE);
  ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
  float mix[12] = { 1.0f, 1.0f };
  ndspChnSetMix(0, mix);  // the volume setting is applied by setVolume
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

// SAVE SONG: the recording is handed to the same thread and encoded as
// sdmc:/Music/Mario Paint/SONG_####.MP3 (for the 3DS Sound app).

static uint32_t romCrc;  // states record the ROM they belong to

static struct {
  volatile int state;  // 0 idle, 1 saving, 2 saved, 3 failed
  bool song;           // a song (else a photo, or a save state)
  uint8_t* stateBuf;   // a save state (with frame: its thumbnail)
  size_t stateSize;
  int stateSlot;
  uint16_t frame[256 * 240];
  SongRec rec;
  char name[32];
  volatile float progress;  // MP3 encoding
  u64 started;
} saveJob;

static void saveThread(void* arg) {
  (void) arg;
  bool ok;
  if(saveJob.stateBuf) {
    ok = state_save(DIR_PATH, saveJob.stateSlot, saveJob.stateBuf, saveJob.stateSize, romCrc);
    slot_saveThumb(DIR_PATH, saveJob.stateSlot, saveJob.frame);
    snprintf(saveJob.name, sizeof(saveJob.name), "STATE %d", saveJob.stateSlot);
  } else if(saveJob.song) {
    mkdir("sdmc:/Music", 0777);
    saveJob.progress = 0;
    ok = mp3_saveSong("sdmc:/Music/Mario Paint", &saveJob.rec, AUDIO_RATE, saveJob.name, sizeof(saveJob.name), &saveJob.progress);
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

// SAVE STATE: snapshot now (the game is parked between frames), write on the
// save thread (or right here if it is busy).
static void saveState(Ui* ui, Runtime* rt, int slot, const uint16_t* frame) {
  int n = rt_saveState(rt, NULL);
  uint8_t* buf = malloc(n);
  if(!buf) { ui_message(ui, "STATE NOT SAVED (MEMORY)", 180); return; }
  rt_saveState(rt, buf);
  if(saveJob.state == 0 && frame) {
    memcpy(saveJob.frame, frame, sizeof(saveJob.frame));
    saveJob.stateBuf = buf;
    saveJob.stateSize = n;
    saveJob.stateSlot = slot;
    saveJob.song = false;
    saveJob.state = 1;
    ui->saving = true;
    startSaveThread();
    return;
  }
  bool ok = state_save(DIR_PATH, slot, buf, n, romCrc);
  if(frame) slot_saveThumb(DIR_PATH, slot, frame);
  free(buf);
  char msg[40];
  snprintf(msg, sizeof(msg), ok ? "STATE %d SAVED" : "STATE %d NOT SAVED", slot);
  ui_message(ui, msg, 180);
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
  if(saveJob.stateBuf) {
    free(saveJob.stateBuf);
    saveJob.stateBuf = NULL;
    snprintf(msg, sizeof(msg), st == 2 ? "%s SAVED" : "%s NOT SAVED", saveJob.name);
  } else if(st == 2) snprintf(msg, sizeof(msg), "SAVED %s", saveJob.name);
  else snprintf(msg, sizeof(msg), "SAVE FAILED");
  logf_("%s (%.1f s)\n", msg, (double) (svcGetSystemTick() - saveJob.started) / SYSCLOCK_ARM11);
  ui_message(ui, msg, 240);
  ui->saving = pendingSong.frames != 0;
  saveJob.state = 0;
}

// ---------------------------------------------------------------------------
// Settings, save slots and the game session

#define SETTINGS_PATH DIR_PATH "/settings.ini"
#define BATTERY_PATH DIR_PATH "/mariopaint.srm"
static Settings settings;

static void setVolume(int volume) {
  if(!audioOk) return;
  float v = volume / 100.0f;
  float mix[12] = { v, v };
  ndspChnSetMix(0, mix);
}

static uint32_t sramHash(Snes* s) {
  uint32_t h = 2166136261u;
  for(uint32_t i = 0; i < s->cart->ramSize; i++) h = (h ^ s->cart->ram[i]) * 16777619u;
  return h;
}

static struct {
  const uint8_t* rom;
  size_t romSize;
  Runtime* rt;
  Render* render;
  const char* renderWhere;
  uint32_t savedHash;
} game;

// battery save -> the current slot (written safely: a power loss keeps the old
// file). Only when it changed since the last write; returns whether it wrote.
static bool saveSram(void) {
  static uint8_t buf[0x20000];
  if(!game.rt || sramHash(game.rt->snes) == game.savedHash) return false;
  int size = snes_saveBattery(game.rt->snes, buf);
  if(size <= 0) return false;
  if(store_writeSafe(BATTERY_PATH, buf, size)) {
    game.savedHash = sramHash(game.rt->snes);
    return true;
  }
  logf_("could not write " BATTERY_PATH "\n");
  return false;
}

// settings: only written when they changed
static Settings savedSettings;
static void saveSettings(void) {
  if(!memcmp(&settings, &savedSettings, sizeof(settings))) return;
  if(settings_save(&settings, SETTINGS_PATH)) savedSettings = settings;
}

// Start the game: the battery save, then optionally a save state (loaded
// before the game thread runs: native code is never mid-routine then). The
// state's battery memory is written to the battery file on the next save, as
// in an emulator.
static bool gameStart(uint8_t* state, size_t stateSize) {
  game.rt = rt_create(game.rom, (int) game.romSize, true);
  rt_applySettings(game.rt);
  size_t n;
  uint8_t* sram = store_read(BATTERY_PATH, &n);
  if(sram) { snes_loadBattery(game.rt->snes, sram, (int) n); free(sram); }
  game.savedHash = sramHash(game.rt->snes);
  bool loaded = state && rt_loadState(game.rt, state, (int) stateSize);
  // Draw on another core: core 2 (New 3DS), else core 1 (system core, needs
  // a CPU time allowance), else inline on this core.
  game.renderWhere = "core 2";
  game.render = render_start(game.rt->snes, 2, RENDER_3DS_BOTTOM);
  if(!game.render) {
    APT_SetAppCpuTimeLimit(80);
    game.render = render_start(game.rt->snes, 1, RENDER_3DS_BOTTOM);
    game.renderWhere = "core 1";
  }
  if(!game.render) game.renderWhere = "inline";
  logf_("battery %s%s, render %s\n", sram ? "loaded" : "empty", loaded ? ", state loaded" : "", game.renderWhere);
  return loaded;
}

static void gameStop(void) {
  render_stop(game.render);
  game.render = NULL;
  rt_destroy(game.rt);
  game.rt = NULL;
}

static void openSlots(void* ctx) {
  Ui* ui = ctx;
  for(int i = 0; i < STORE_SLOTS; i++) slot_info(DIR_PATH, i + 1, &ui->slots[i]);
}

// sleep / HOME / exit: save the battery file right away
static volatile bool saveNow, resumed;
static void onAptEvent(APT_HookType hook, void* param) {
  (void) param;
  if(hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP || hook == APTHOOK_ONEXIT) {
    if(threadGetCurrent() == NULL) saveSram();  // main thread: the game thread is parked
    else saveNow = true;
  } else if(hook == APTHOOK_ONRESTORE || hook == APTHOOK_ONWAKEUP) {
    resumed = true;
  }
}

// ROM check: a wrong dump with code generated from another ROM would crash
static bool checkRom(uint32_t crc) {
  bool genMismatch = g_genRomCrc && crc != g_genRomCrc;
  if(!genMismatch && crc == MP_ROM_CRC) return true;
  consoleInit(GFX_TOP, NULL);
  printf("Mario Paint - native 3DS port\n\n");
  if(genMismatch) {
    printf("This build was made from a different\nROM dump.\n\n  expected CRC32 %08lX\n  your ROM       %08lX\n\n"
           "Use the same dump the build was made\nfrom, or rebuild with yours.\n",
           (unsigned long) g_genRomCrc, (unsigned long) crc);
    waitForExit();
    return false;
  }
  printf("This is not the expected ROM:\nMario Paint (Japan, USA),\nCRC32 %08X (yours: %08lX).\n\n"
         "It may not work.\n\nA: start anyway   B: quit\n", MP_ROM_CRC, (unsigned long) crc);
  while(aptMainLoop()) {
    hidScanInput();
    u32 k = hidKeysDown();
    if(k & KEY_A) return true;
    if(k & (KEY_B | KEY_START)) return false;
    gspWaitForVBlank();
  }
  return false;
}

// ---------------------------------------------------------------------------

int main(int argc, char** argv) {
  osSetSpeedupEnable(true);
  gfxInitDefault();

  mkdir("sdmc:/3ds", 0777);
  mkdir(DIR_PATH, 0777);
  logFile = fopen(DIR_PATH "/log.txt", "w");
  logf_("start %s\n", MP_VERSION);
  // the ROM: packed in the app by tools/build_cia.sh (it matches the
  // generated code), else on the SD card
  size_t romFileSize = 0;
  uint8_t* romFile = NULL;
  if(R_SUCCEEDED(romfsInit())) {
    romFile = store_read("romfs:/rom.sfc", &romFileSize);
    romfsExit();
    if(romFile) logf_("rom from romfs\n");
  }
  if(!romFile) romFile = store_read(DIR_PATH "/rom.sfc", &romFileSize);
  if(!romFile) romFile = store_read(DIR_PATH "/Mario Paint (Japan, USA).sfc", &romFileSize);
  if(!romFile) {
    consoleInit(GFX_TOP, NULL);
    printf("Mario Paint - native 3DS port\n\nROM not found. Build the app with\ntools/build_cia.sh, or put your dump at\n" DIR_PATH "/rom.sfc\n");
    waitForExit();
    gfxExit();
    return 0;
  }
  game.romSize = romFileSize;
  game.rom = store_romStart(romFile, &game.romSize);
  uint32_t crc = store_crc32(game.rom, game.romSize);
  logf_("rom %u bytes, crc %08lX\n", (unsigned) game.romSize, (unsigned long) crc);
  if(!checkRom(crc)) {
    free(romFile);
    gfxExit();
    return 0;
  }

  romCrc = crc;
  settings_load(&settings, SETTINGS_PATH);
  savedSettings = settings;
  // one battery save again (save states replaced the battery-save slots of
  // version 1.0): the slot that was in use becomes it
  slot_unmigrate(DIR_PATH, settings.slot, BATTERY_PATH);
  // both screens: RGB565, double buffered (top: interface, bottom: picture + buttons)
  gfxSetScreenFormat(GFX_TOP, GSP_RGB565_OES);
  gfxSetScreenFormat(GFX_BOTTOM, GSP_RGB565_OES);
  gfxSetDoubleBuffering(GFX_TOP, true);
  gfxSetDoubleBuffering(GFX_BOTTOM, true);
  irrstInit();  // New 3DS: C-stick, ZL/ZR
  audioInit();
  setVolume(settings.volume);
  logf_("audio %d\n", audioOk);
  gameStart(NULL, 0);
  // Saves (JPEG/MP3 encoding) run on the system core when we may use it.
  if(game.render && strcmp(game.renderWhere, "core 1") != 0 && R_SUCCEEDED(APT_SetAppCpuTimeLimit(50))) saveCore = 1;
  logf_("saves on core %d, generated routines %d\n", saveCore, g_numGenFuncs);
  aptHookCookie hookCookie;
  aptHook(&hookCookie, onAptEvent, NULL);
  clearBottom();

  Ui ui;
  ui_init(&ui, &settings);
  ui.save = requestSave;
  ui.saveCtx = &ui;
  ui.onOpenSlots = openSlots;
  snprintf(ui.about[0], 40, "MARIO PAINT 3DS  VERSION %s", MP_VERSION);
  snprintf(ui.about[1], 40, "NATIVE PORT OF MARIO PAINT (SNES)");
  snprintf(ui.about[3], 40, "HARDWARE: LAKESNES BY ANGELO_WF (MIT)");
  snprintf(ui.about[4], 40, "MP3: SHINE ENCODER (LGPL)");
  snprintf(ui.about[5], 40, "REFERENCE: MARIO PAINT DISASSEMBLY");
  snprintf(ui.about[6], 40, "  BY YOSHIFANATIC1");
  snprintf(ui.about[8], 40, "ROM CRC32 %08lX", (unsigned long) crc);
  snprintf(ui.about[9], 40, "NATIVE ROUTINES %d", g_numGenFuncs);
  snprintf(ui.about[10], 40, "BUILT %s", __DATE__);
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
  // Adaptive frame skip (only without a render thread): if emulating a frame
  // takes longer than a 3DS frame, skip drawing the next one (at most 2 in a
  // row) so the game and the sound keep full speed.
  const u64 frameBudget = SYSCLOCK_ARM11 / 60;
  // Pace to the SNES frame rate (60.0988 Hz) with a deadline: a slow frame is
  // made up by not sleeping after the next ones, instead of losing a vblank.
  const double framePeriod = SYSCLOCK_ARM11 / 60.0988;
  double deadline = (double) svcGetSystemTick();
  int skipRun = 0;
  bool skipNext = false;
  bool quit = false;
  while(!quit && aptMainLoop()) {
    if(saveNow) { saveNow = false; saveSram(); }
    if(resumed) { resumed = false; deadline = (double) svcGetSystemTick(); }
    hidScanInput();
    irrstScanInput();
    u32 held = hidKeysHeld() | irrstKeysHeld();
    if((held & KEY_START) && (held & KEY_SELECT)) break;
    UiInput in = { 0 };
    touchPosition tp = { 0, 0 };
    in.touching = held & KEY_TOUCH;
    if(in.touching) hidTouchRead(&tp);
    in.x = tp.px;
    in.y = tp.py;
    circlePosition cs = { 0, 0 }, cp = { 0, 0 };
    irrstCstickRead(&cs);
    hidCircleRead(&cp);
    in.cstickX = cs.dx;
    in.cstickY = cs.dy;
    in.circleX = cp.dx;
    in.circleY = cp.dy;
    const u32 rightKeys = KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT | KEY_A | KEY_B | KEY_X | KEY_Y;
    in.keys = ((held & (KEY_L | KEY_R)) ? UI_KEY_DOTTED : 0) | ((held & rightKeys) ? UI_KEY_RIGHT : 0) |
              ((held & KEY_START) ? UI_KEY_START : 0) | ((held & KEY_B) ? UI_KEY_B : 0) |
              ((held & KEY_ZL) ? UI_KEY_ZL : 0) | ((held & KEY_ZR) ? UI_KEY_ZR : 0);
    pollSave(&ui);
    ui_frame(&ui, game.rt, &in, cur);
    switch(ui.action) {
      case UI_ACT_QUIT: quit = true; break;
      case UI_ACT_SETTINGS: setVolume(settings.volume); saveSettings(); break;
      case UI_ACT_SAVE_STATE:
        saveState(&ui, game.rt, ui.actionSlot, cur);
        break;
      case UI_ACT_LOAD_STATE: {
        size_t n;
        uint8_t* st = state_load(DIR_PATH, ui.actionSlot, &n, romCrc);
        if(!st) { ui_message(&ui, "STATE MISSING OR FROM ANOTHER BUILD", 240); break; }
        saveSram();  // keep the battery save as it is now
        gameStop();
        bool ok = gameStart(st, n);
        free(st);
        char msg[40];
        snprintf(msg, sizeof(msg), ok ? "STATE %d LOADED" : "STATE %d COULD NOT BE LOADED", ui.actionSlot);
        int dots = ui.dotsSticky, zoom = ui.zoom;
        ui_init(&ui, &settings);  // fresh interface state for the restarted game
        ui.dotsSticky = dots;
        ui.zoom = zoom;
        ui.save = requestSave;
        ui.saveCtx = &ui;
        ui.onOpenSlots = openSlots;
        ui_message(&ui, msg, 180);
        cur = NULL;
        deadline = (double) svcGetSystemTick();
        break;
      }
    }
    ui.action = UI_ACT_NONE;
    if(quit) break;

    u64 t0 = svcGetSystemTick();
    bool show = false, paused = ui_paused(&ui);
    if(paused) {
      show = cur != NULL;  // a menu is open: keep showing the last picture under it
      if(show) showFrame(cur);
    } else if(game.render) {
      rt_runFrame(game.rt);
      const uint16_t* f = render_latest(game.render);  // newest finished frame, if any
      show = f != NULL;
      if(show) {
        cur = f;
        showFrame(f);
      }
    } else {
      ppu_skipRender = skipNext;
      rt_runFrame(game.rt);
      show = !skipNext;
      if(show) blitFrame(game.rt->snes->ppu);
    }
    if(!paused) audioFrame(game.rt->snes, ui.recordSong);
    if(ui.songDone) {
      ui.songDone = false;
      saveSong(&ui);
    }
    u64 spent = svcGetSystemTick() - t0;
    busyTicks += spent;

    if(show) {
      drawn++;
      ui_drawBottom(&ui, game.rt, bottomBuf);
      presentBottom();
    }
    bool top = (++tick & 1) == 0;  // the top screen at 30 Hz
    if(top) {
      ui_drawTop(&ui, game.rt, topBuf, cur, status);
      memcpy(gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL), topBuf, sizeof(topBuf));
    }
    if(show || top) gfxFlushBuffers();
    if(show) gfxScreenSwapBuffers(GFX_BOTTOM, false);
    if(debugShots && tick == 1500 && cur) requestSave(&ui, cur);  // exercise SAVE PHOTO once
    if(debugShots && tick == 1800) ui.recordSong = true;            // and a 5-second recording
    if(debugShots && tick == 2100) { ui.recordSong = false; ui.songDone = true; }
    if(debugShots && tick == 2400) { ui.action = UI_ACT_SAVE_STATE; ui.actionSlot = 5; }       // and a save state
    if(debugShots && tick == 2550) { ui.action = UI_ACT_LOAD_STATE; ui.actionSlot = 5; }       // loaded back
    if(debugShots && tick == 2700) quit = true;                                                // and quit
    if(debugShots && top && tick % 600 == 0) {
      char path[64];
      snprintf(path, sizeof(path), DIR_PATH "/shot%u_top.bmp", tick / 600);
      saveBmp(path, (u16*) gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL), 400);
      snprintf(path, sizeof(path), DIR_PATH "/shot%u_bottom.bmp", tick / 600);
      saveBmp(path, (u16*) gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL), 320);
    }
    if(top) gfxScreenSwapBuffers(GFX_TOP, false);
    bool slow = spent > frameBudget;
    skipNext = !game.render && slow && skipRun < 2;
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
      if(game.render) render_stats(game.render, &rDrawn, &rSkipped);
      logf_("%.1f fps, %.1f drawn, %.1f ms (ppu %.1f, apu %.1f), render %u/%u skipped\n", frames / secs,
            drawn / secs, ms, g_prof.ppu * toMs, g_prof.apu * toMs, (unsigned) rSkipped,
            (unsigned) (rDrawn + rSkipped));
      g_prof.ppu = g_prof.apu = 0;
      frames = 0;
      drawn = 0;
      busyTicks = 0;
      lastReport = now;
      saveSram();
    }
  }

  // exit: each step is timed in the log
  u64 tq = svcGetSystemTick();
#define EXIT_STEP(name) do { u64 t_ = svcGetSystemTick(); logf_("exit: %s %.0f ms\n", name, (double) (t_ - tq) * 1000.0 / SYSCLOCK_ARM11); tq = t_; } while(0)
  // let saves finish (including a queued song)
  for(;;) {
    int st = __atomic_load_n(&saveJob.state, __ATOMIC_SEQ_CST);
    if(st == 1) { svcSleepThread(10000000); continue; }
    if(st >= 2) { pollSave(&ui); continue; }
    if(pendingSong.frames) { startPendingSong(&ui); continue; }
    break;
  }
  EXIT_STEP("pending saves");
  // (the APT exit hook usually saved already: these only write what changed)
  saveSram();
  EXIT_STEP("battery save");
  saveSettings();
  EXIT_STEP("settings");
  aptUnhook(&hookCookie);
  gameStop();
  EXIT_STEP("game threads");
  audioExit();
  EXIT_STEP("audio");
  irrstExit();
  free(romFile);
  gfxExit();
  EXIT_STEP("graphics");
  return 0;
}
