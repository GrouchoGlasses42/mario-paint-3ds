// Desktop frontend: development, validation and lockstep verification.
//
//   mp [options] <rom.sfc>
//
// Modes
//   (default)          hybrid: native ports + emulated CPU for the rest
//   --reference        ROM only, no native code
//   --validate         check native calls against the ROM routine (sampled after 64 calls)
//   --validate-all     check every call
//   --verify           also run a pure-ROM instance and compare every frame
//   --disable=LIST     disable ports (hex addresses, comma separated, or "all")
//   --only=LIST        enable only these ports
//   --gen-disable=LIST / --gen-only=LIST   the same for generated routines (gen/)
// Input
//   --touch            touch-screen emulation: the cursor follows the pointer, left button = stylus
//   --record=FILE      record input        --replay=FILE  replay input
//   --trace=FILE       record an execution trace (merged into FILE) for tools/gen
//   --script=FILE      scripted input (see src/runtime/script.h); ends the run when done
//   --ui               (headless) run the 3DS interface: input goes through the side
//                      buttons (script: uitap), screenshots show both 3DS screens
//   --wav=FILE,A,B     (headless) write the sound of frames A..B to a WAV file
//   --strokes=MODE     freehand strokes: connected, dotted (the original's look) or
//                      original (game untouched; default except with --touch)
// Headless
//   --headless         no window/audio, run as fast as possible
//   --frames=N         stop after N frames (default: end of replay, or forever)
//   --shot=N,N,...     save screenshots at these frames  --out=DIR (default scratch)
//   --dump=N,N,...     dump WRAM+VRAM+CGRAM+OAM to DIR/mem_<frame>.bin at these frames
//   --cycles-check     ROM only: compare bulk cycle stepping against per-cycle stepping
//   --ppu=N            renderer: 0 per-pixel, 1 scanline (default), 2 both, compared
//   --sram=FILE        battery save file (default: <rom>.srm)
//
// Keys: Esc quit, F12 screenshot, Z/X/A/S/Enter/RShift/arrows/D/C = port-2 pad.
// The mouse is captured while the window has focus; Esc releases it first.
#ifndef MP_NO_SDL  // built without SDL2: --headless only (the build kit's generator runs)
#include <SDL.h>
#endif
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "rt.h"
#include "gen_rt.h"
#include "movie.h"
#include "png.h"
#include "render.h"
#include "ui.h"
#include "photo.h"
#include "mp3.h"
#include "script.h"
#include "trace.h"
#include "ppu.h"

#define SCREEN_W 256
#define SCREEN_H 224
#define SCALE 3
#define AUDIO_RATE 48000

typedef struct Options {
  const char* rom;
  bool reference, validate, validateAll, verify, headless, touch, cyclesCheck, renderThread, audioHash, ui;
  const char* wavOut;
  long wavFrom, wavTo;
  const char* disable;
  const char* only;
  const char* genDisable;
  const char* genOnly;
  const char* record;
  const char* replay;
  const char* script;
  const char* strokes;
  const char* trace;
  const char* out;
  const char* sram;
  long frames;
  int ppu;
  long shots[64];
  int numShots;
  long dumps[64];
  int numDumps;
} Options;

static uint8_t* readFile(const char* path, int* size) {
  FILE* f = fopen(path, "rb");
  if(!f) return NULL;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t* buf = malloc(n);
  if(fread(buf, 1, n, f) != (size_t) n) { free(buf); fclose(f); return NULL; }
  fclose(f);
  *size = (int) n;
  return buf;
}

static void usage(void) {
  fprintf(stderr, "usage: mp [--reference|--validate|--verify] [--disable=..|--only=..] [--record=F|--replay=F]\n"
                  "          [--headless] [--frames=N] [--shot=N,..] [--out=DIR] [--sram=F] <rom.sfc>\n");
  exit(2);
}

static void parseArgs(int argc, char** argv, Options* o) {
  memset(o, 0, sizeof(*o));
  o->out = "scratch";
  o->frames = -1;
  o->ppu = 1;
  for(int i = 1; i < argc; i++) {
    const char* a = argv[i];
#define OPT(name) (!strncmp(a, name "=", strlen(name) + 1) ? a + strlen(name) + 1 : NULL)
    const char* v;
    if(!strcmp(a, "--reference")) o->reference = true;
    else if(!strcmp(a, "--validate")) o->validate = true;
    else if(!strcmp(a, "--validate-all")) o->validate = o->validateAll = true;
    else if(!strcmp(a, "--verify")) o->verify = true;
    else if(!strcmp(a, "--headless")) o->headless = true;
    else if(!strcmp(a, "--render-thread")) o->renderThread = true;
    else if(!strcmp(a, "--audio-hash")) o->audioHash = true;
    else if(!strcmp(a, "--ui")) o->ui = true;
    else if(!strcmp(a, "--touch")) o->touch = true;
    else if(!strcmp(a, "--cycles-check")) o->cyclesCheck = o->reference = true;
    else if((v = OPT("--disable"))) o->disable = v;
    else if((v = OPT("--only"))) o->only = v;
    else if((v = OPT("--gen-disable"))) o->genDisable = v;
    else if((v = OPT("--gen-only"))) o->genOnly = v;
    else if((v = OPT("--record"))) o->record = v;
    else if((v = OPT("--replay"))) o->replay = v;
    else if((v = OPT("--script"))) o->script = v;
    else if((v = OPT("--strokes"))) o->strokes = v;
    else if((v = OPT("--wav"))) {  // --wav=FILE,FROM,TO: record the sound of frames FROM..TO
      static char path[512];
      long a = 0, b = 0;
      if(sscanf(v, "%511[^,],%ld,%ld", path, &a, &b) == 3) { o->wavOut = path; o->wavFrom = a; o->wavTo = b; }
    }
    else if((v = OPT("--trace"))) o->trace = v;
    else if((v = OPT("--out"))) o->out = v;
    else if((v = OPT("--sram"))) o->sram = v;
    else if((v = OPT("--frames"))) o->frames = strtol(v, NULL, 10);
    else if((v = OPT("--ppu"))) o->ppu = atoi(v);
    else if((v = OPT("--dump"))) {
      while(*v && o->numDumps < 64) {
        char* end;
        o->dumps[o->numDumps++] = strtol(v, &end, 10);
        v = *end ? end + 1 : end;
      }
    }
    else if((v = OPT("--shot"))) {
      while(*v && o->numShots < 64) {
        char* end;
        o->shots[o->numShots++] = strtol(v, &end, 10);
        v = *end ? end + 1 : end;
      }
    }
    else if(a[0] == '-') usage();
    else o->rom = a;
#undef OPT
  }
  if(!o->rom) usage();
}

// 512x480 BGRX frame from LakeSnes -> 256x224 RGB.
static void frameToRgb(const uint8_t* px, uint8_t* rgb) {
  for(int y = 0; y < SCREEN_H; y++) {
    const uint8_t* row = px + (16 + y * 2) * 2048;
    for(int x = 0; x < SCREEN_W; x++) {
      const uint8_t* p = row + x * 8;
      uint8_t* d = rgb + (y * SCREEN_W + x) * 3;
      d[0] = p[2]; d[1] = p[1]; d[2] = p[0];
    }
  }
}

static Render* g_render;  // --render-thread

// --ui: the 3DS interface, with 3DS-layout buffers
static Ui g_ui;
static Settings g_settings;
static bool g_rightClick;  // the game's right-click mode (--ui)
static uint16_t g_uiFrame[256 * 240], g_uiTop[UI_TOP_W * UI_H], g_uiBottom[UI_BOT_W * UI_H];

static void uiPicture(Snes* s) {
  static uint8_t px[512 * 480 * 4];
  snes_setPixels(s, px);
  for(int y = 0; y < 224; y++) {
    const uint8_t* row = px + (16 + y * 2) * 2048;
    for(int x = 0; x < 256; x++) {
      const uint8_t* p = row + x * 8;  // B, G, R, X
      g_uiFrame[x * 240 + 231 - y] = ((p[2] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[0] >> 3);
    }
  }
}

static void uiScreenshot(const Options* o, Runtime* rt, const char* tag, uint32_t frame) {
  static uint8_t rgb[400 * 480 * 3];
  memset(rgb, 0, sizeof(rgb));
  // MP_UI_STATUS: the top screen's status line (default: a placeholder; empty: none)
  const char* status = getenv("MP_UI_STATUS");
  ui_drawTop(&g_ui, rt, g_uiTop, g_uiFrame, !status ? "STATUS LINE" : *status ? status : NULL);
  memset(g_uiBottom, 0, sizeof(g_uiBottom));
  memcpy(g_uiBottom + UI_GAME_X * 240, g_uiFrame, sizeof(g_uiFrame));
  ui_drawBottom(&g_ui, rt, g_uiBottom);
  for(int x = 0; x < 400; x++)
    for(int y = 0; y < 240; y++) {
      uint16_t c = g_uiTop[x * 240 + 239 - y];
      uint8_t* d = rgb + (y * 400 + x) * 3;
      d[0] = (c >> 11) << 3; d[1] = ((c >> 5) & 63) << 2; d[2] = (c & 31) << 3;
    }
  for(int x = 0; x < 320; x++)
    for(int y = 0; y < 240; y++) {
      uint16_t c = g_uiBottom[x * 240 + 239 - y];
      uint8_t* d = rgb + ((240 + y) * 400 + 40 + x) * 3;
      d[0] = (c >> 11) << 3; d[1] = ((c >> 5) & 63) << 2; d[2] = (c & 31) << 3;
    }
  mkdir(o->out, 0755);
  char path[512];
  snprintf(path, sizeof(path), "%s/%s_%06u.png", o->out, tag, frame);
  if(png_writeRgb(path, rgb, 400, 480)) printf("screenshot: %s\n", path);
}
static uint64_t audioHashVal = 14695981039346656037ull;  // --audio-hash

static Runtime* g_uiRt;

static void uiOpenSlots(void* ctx) {
  const Options* o = ctx;
  for(int i = 0; i < STORE_SLOTS; i++) slot_info(o->out, i + 1, &g_ui.slots[i]);
}

// --ui SAVE: the photo goes to <out>/DCIM/100NIN03
static void uiSave(void* ctx, const uint16_t* frame) {
  const Options* o = ctx;
  char name[32], msg[48];
  mkdir(o->out, 0755);
  bool ok = photo_save(o->out, frame, name, sizeof(name));
  snprintf(msg, sizeof(msg), ok ? "SAVED %s" : "SAVE FAILED", name);
  printf("[ui] %s\n", msg);
  ui_message(&g_ui, msg, 180);
}

static void screenshot(const Options* o, Snes* s, const char* tag, uint32_t frame) {
  if(o->ui) { uiScreenshot(o, g_uiRt, tag, frame); return; }
  static uint8_t px[512 * 480 * 4];
  static uint8_t rgb[SCREEN_W * SCREEN_H * 3];
  if(g_render) {
    // threaded renderer: RGB565 frame
    render_drain(g_render);
    const uint16_t* f = render_frame(g_render);
    for(int i = 0; i < SCREEN_W * SCREEN_H; i++) {
      rgb[i * 3] = (f[i] >> 11) << 3;
      rgb[i * 3 + 1] = ((f[i] >> 5) & 0x3f) << 2;
      rgb[i * 3 + 2] = (f[i] & 0x1f) << 3;
    }
  } else {
    snes_setPixels(s, px);
    frameToRgb(px, rgb);
  }
  mkdir(o->out, 0755);
  char path[512];
  snprintf(path, sizeof(path), "%s/%s_%06u.png", o->out, tag, frame);
  if(png_writeRgb(path, rgb, SCREEN_W, SCREEN_H)) printf("screenshot: %s\n", path);
}

static void dumpMemory(const Options* o, Snes* s, uint32_t frame) {
  mkdir(o->out, 0755);
  char path[512];
  snprintf(path, sizeof(path), "%s/mem_%06u.bin", o->out, frame);
  FILE* f = fopen(path, "wb");
  if(!f) return;
  fwrite(s->ram, 1, 0x20000, f);                 // 0x00000: WRAM
  fwrite(s->ppu->vram, 2, 0x8000, f);            // 0x20000: VRAM (words, little endian)
  fwrite(s->ppu->cgram, 2, 0x100, f);            // 0x30000: CGRAM
  fwrite(s->ppu->oam, 2, 0x100, f);              // 0x30200: OAM
  fwrite(s->ppu->highOam, 1, 0x20, f);           // 0x30400: high OAM
  fclose(f);
  printf("dump: %s\n", path);
}

static void applyInput(Runtime* rt, const MovieFrame* fr) {
  rt_setInput(rt, fr->dx, fr->dy, fr->buttons & MOVIE_ABSOLUTE, fr->buttons & 1, fr->buttons & 2, fr->pad);
}

#ifndef MP_NO_SDL
static int padBit(SDL_Keycode k) {
  switch(k) {
    case SDLK_z: return 0;       // B
    case SDLK_a: return 1;       // Y
    case SDLK_RSHIFT: return 2;  // Select
    case SDLK_RETURN: return 3;  // Start
    case SDLK_UP: return 4;
    case SDLK_DOWN: return 5;
    case SDLK_LEFT: return 6;
    case SDLK_RIGHT: return 7;
    case SDLK_x: return 8;       // A
    case SDLK_s: return 9;       // X
    case SDLK_d: return 10;      // L
    case SDLK_c: return 11;      // R
    default: return -1;
  }
}
#endif

static void loadSram(Snes* s, const char* path) {
  int size;
  uint8_t* d = readFile(path, &size);
  if(d) {
    snes_loadBattery(s, d, size);
    free(d);
  }
}

static void saveSram(Snes* s, const char* path) {
  static uint8_t buf[0x20000];
  int size = snes_saveBattery(s, buf);
  if(size <= 0) return;
  FILE* f = fopen(path, "wb");
  if(f) { fwrite(buf, 1, size, f); fclose(f); }
}

int main(int argc, char** argv) {
  Options o;
  parseArgs(argc, argv, &o);

  int romSize;
  uint8_t* rom = readFile(o.rom, &romSize);
  if(!rom) { fprintf(stderr, "cannot read %s\n", o.rom); return 1; }

  char sramPath[1024];
  snprintf(sramPath, sizeof(sramPath), "%s", o.sram ? o.sram : o.rom);
  if(!o.sram) {
    char* dot = strrchr(sramPath, '.');
    if(dot) *dot = 0;
    strncat(sramPath, ".srm", sizeof(sramPath) - strlen(sramPath) - 1);
  }

  ppu_fastMode = o.ppu;
  Runtime* main_ = rt_create(rom, romSize, !o.reference);
  Runtime* ref = o.verify && !o.reference ? rt_create(rom, romSize, false) : NULL;
  Runtime* slow = NULL;
  long cyclesMismatch = 0;
  if(o.cyclesCheck) {
    slow = rt_create(rom, romSize, false);
    slow->snes->fastCycles = false;
  }
  main_->validate = o.validate;
  main_->validateAll = o.validateAll;
  if(o.only) { rt_selectPorts(main_, "all", false); rt_selectPorts(main_, o.only, true); }
  if(o.disable) rt_selectPorts(main_, o.disable, false);
  if(o.genOnly) { rt_selectGen(main_, "all", false); rt_selectGen(main_, o.genOnly, true); }
  if(o.genDisable) rt_selectGen(main_, o.genDisable, false);
  rt_applySettings(main_);
  if(o.ui) {
    if(!o.headless) { fprintf(stderr, "--ui needs --headless\n"); return 1; }
    settings_default(&g_settings);
    ui_init(&g_ui, &g_settings);
    g_ui.save = uiSave;
    g_ui.saveCtx = &o;
    g_ui.onOpenSlots = uiOpenSlots;
    ui_fillAbout(&g_ui, " (DESKTOP)", store_crc32(rom, romSize), g_numGenFuncs, __DATE__);
    g_uiRt = main_;
    // the game's right-click mode, as on the 3DS (MP_RIGHT_CLICK=0: off)
    g_rightClick = !getenv("MP_RIGHT_CLICK") || atoi(getenv("MP_RIGHT_CLICK"));
    rt_setRightClickMode(main_, g_rightClick);
  }
  const char* strokes = o.strokes ? o.strokes : o.touch ? "connected" : "original";
  rt_setStrokeMode(main_, !strcmp(strokes, "connected") ? STROKE_CONNECTED
                          : !strcmp(strokes, "dotted") ? STROKE_DOTTED : STROKE_ORIGINAL);
  if(o.renderThread) {
    if(!o.headless) { fprintf(stderr, "--render-thread needs --headless\n"); return 1; }
    render_noSkip = true;
    g_render = render_start(main_->snes, 2, RENDER_ROWS);
  }
  // Only the live session uses the battery file; replays start clean so they
  // stay reproducible.
  if(!o.replay && !o.script) {
    loadSram(main_->snes, sramPath);
    if(ref) loadSram(ref->snes, sramPath);
  }
  extern uint32_t* g_interpProfile;
  extern bool g_dbgWatch;
  if(getenv("MP_WATCH")) g_dbgWatch = true;
  if(getenv("MP_NODRAW")) ppu_skipRender = true;  // profiling the emulation alone
  extern uint32_t* g_bailProfile;
  if(getenv("MP_BAIL_PROFILE")) g_bailProfile = calloc(32 << 15, sizeof(uint32_t));
  if(getenv("MP_NO_RESUME")) main_->resumeDisabled = true;
  if(getenv("MP_INTERP_PROFILE")) g_interpProfile = calloc(32 << 15, sizeof(uint32_t));
  printf("Mario Paint: %s, %d hand ports, %d generated variants%s%s\n", o.reference ? "reference (ROM only)" : "hybrid",
         g_numPorts, g_numGenFuncs,
         o.validate ? ", validating" : "", ref ? ", lockstep verify" : "");

  Movie rec = {0}, play = {0};
  if(o.record && !movie_openWrite(&rec, o.record)) { fprintf(stderr, "cannot write %s\n", o.record); return 1; }
  if(o.replay && !movie_openRead(&play, o.replay)) { fprintf(stderr, "cannot read %s\n", o.replay); return 1; }
  Trace* trace = NULL;
  if(o.trace) { trace = trace_create(o.trace); trace_attach(trace, main_->snes); }
  Script* script = NULL;
  if(o.script && !(script = script_load(o.script))) { fprintf(stderr, "cannot load script %s\n", o.script); return 1; }

#ifdef MP_NO_SDL
  if(!o.headless) { fprintf(stderr, "this build has no SDL2: use --headless\n"); return 1; }
#else
  SDL_Window* win = NULL;
  SDL_Renderer* ren = NULL;
  SDL_Texture* tex = NULL;
  SDL_AudioDeviceID audio = 0;
  static uint8_t pixels[512 * 480 * 4];
  static int16_t samples[AUDIO_RATE / 50 * 2];
  if(!o.headless) {
    if(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    win = SDL_CreateWindow("Mario Paint (native port)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                           SCREEN_W * SCALE, SCREEN_H * SCALE, SDL_WINDOW_RESIZABLE);
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    SDL_RenderSetLogicalSize(ren, SCREEN_W * SCALE, SCREEN_H * SCALE);
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_STREAMING, 512, 480);
    SDL_AudioSpec want = {0}, have;
    want.freq = AUDIO_RATE;
    want.format = AUDIO_S16;
    want.channels = 2;
    want.samples = 1024;
    audio = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if(audio) SDL_PauseAudioDevice(audio, 0);
    if(!o.touch) SDL_SetRelativeMouseMode(SDL_TRUE);
  }

#endif
  bool running = true;
#ifndef MP_NO_SDL
  bool captured = !o.headless && !o.touch;
  int accDx = 0, accDy = 0;  // host mouse motion, in window pixels
  uint8_t buttons = 0;
  uint16_t pad = 0;
  uint64_t perfFreq = SDL_GetPerformanceFrequency(), next = SDL_GetPerformanceCounter();
#endif
  long frame = 0;
  int verifyFailures = 0;
  // Native code costs no emulated cycles, so at a frame boundary the main
  // thread may be at a different point than on the ROM. Frames are compared
  // only when both instances stopped at the same instruction with the same
  // stack pointer and registers ("aligned"); then any difference is a real divergence.
  long alignedFrames = 0, unalignedRun = 0, maxUnalignedRun = 0;

  while(running) {
    if(o.frames >= 0 && frame >= o.frames) break;
    MovieFrame fr = {0};
#ifndef MP_NO_SDL
    if(!o.headless) {
      SDL_Event e;
      bool shot = false;
      while(SDL_PollEvent(&e)) {
        switch(e.type) {
          case SDL_QUIT: running = false; break;
          case SDL_KEYDOWN:
            if(e.key.keysym.sym == SDLK_ESCAPE) {
              if(captured) { captured = false; SDL_SetRelativeMouseMode(SDL_FALSE); }
              else running = false;
            } else if(e.key.keysym.sym == SDLK_F12) shot = true;
            else if(padBit(e.key.keysym.sym) >= 0) pad |= 1 << padBit(e.key.keysym.sym);
            break;
          case SDL_KEYUP:
            if(padBit(e.key.keysym.sym) >= 0) pad &= ~(1 << padBit(e.key.keysym.sym));
            break;
          case SDL_MOUSEMOTION:
            if(captured) { accDx += e.motion.xrel; accDy += e.motion.yrel; }
            break;
          case SDL_MOUSEBUTTONDOWN:
            if(!captured && !o.touch) { captured = true; SDL_SetRelativeMouseMode(SDL_TRUE); break; }
            if(e.button.button == SDL_BUTTON_LEFT) buttons |= 1;
            if(e.button.button == SDL_BUTTON_RIGHT) buttons |= 2;
            break;
          case SDL_MOUSEBUTTONUP:
            if(e.button.button == SDL_BUTTON_LEFT) buttons &= ~1;
            if(e.button.button == SDL_BUTTON_RIGHT) buttons &= ~2;
            break;
        }
      }
      if(shot) screenshot(&o, main_->snes, "shot", main_->snes->frames);
      // One SNES pixel per SCALE window pixels; keep the remainder.
      fr.dx = accDx / SCALE; accDx -= fr.dx * SCALE;
      fr.dy = accDy / SCALE; accDy -= fr.dy * SCALE;
      fr.buttons = buttons;
      fr.pad = pad;
      if(o.touch) {
        // Window pixel -> SNES pixel (the renderer keeps a logical size).
        int mx, my, ww, wh;
        SDL_GetMouseState(&mx, &my);
        SDL_GetWindowSize(win, &ww, &wh);
        fr.dx = mx * SCREEN_W / (ww ? ww : 1);
        fr.dy = my * SCREEN_H / (wh ? wh : 1);
        fr.buttons |= MOVIE_ABSOLUTE;
      }
    }
#endif
    if(script) {
      const char* shotName;
      if(!script_step(script, main_->snes, &fr, &shotName) && o.frames < 0) break;
      if(shotName) screenshot(&o, main_->snes, shotName, (uint32_t) frame);
    }
    if(o.replay) {
      if(!movie_next(&play, &fr)) {
        if(o.frames < 0) break;
        memset(&fr, 0, sizeof(fr));
      }
    }
    movie_write(&rec, &fr);

    if(o.ui) uiPicture(main_->snes);  // the newest picture, also for frames without input
    if(o.ui && ((fr.buttons & MOVIE_ABSOLUTE) || fr.pad || ui_paused(&g_ui))) {
      // the 3DS interface: stylus = touch with the left button (relative
      // mouse frames, e.g. a script's title-screen click, go to the game)
      bool raw = fr.buttons & MOVIE_UIRAW;
      UiInput in = { 0 };
      in.touching = (fr.buttons & MOVIE_ABSOLUTE) && (fr.buttons & 1);
      in.x = raw ? fr.dx : fr.dx + UI_GAME_X;
      in.y = raw ? fr.dy : fr.dy + UI_GAME_Y;
      // script "hold" (LakeSnes bit order b y select start up down left right a x l r):
      // l/r = L/R, start = START, select = ZL, y = ZR, b = B; pad/a/b/x/y = right button
      in.keys = ((fr.pad & 0xc00) ? UI_KEY_DOTTED : 0) | ((fr.pad & 0x3f3) ? UI_KEY_RIGHT : 0) |
                ((fr.pad & 8) ? UI_KEY_START : 0) | ((fr.pad & 4) ? UI_KEY_ZL : 0) | ((fr.pad & 2) ? UI_KEY_ZR : 0) |
                ((fr.pad & 1) ? UI_KEY_B : 0);
      ui_frame(&g_ui, main_, &in, g_uiFrame);
      if(g_ui.action) {
        printf("[ui] action %d slot %d (settings: dots %d zoom %d volume %d left %d fps %d)\n", g_ui.action,
               g_ui.actionSlot, g_settings.dotsDefault, g_settings.zoom, g_settings.volume, g_settings.leftHanded,
               g_settings.showFps);
        uint32_t crc = store_crc32(rom, romSize);
        if(g_ui.action == UI_ACT_SAVE_STATE) {
          int n = rt_saveState(main_, NULL);
          uint8_t* st = malloc(n);
          rt_saveState(main_, st);
          mkdir(o.out, 0755);
          bool ok = state_save(o.out, g_ui.actionSlot, st, n, crc) && slot_saveThumb(o.out, g_ui.actionSlot, g_uiFrame);
          printf("[ui] state %d %s (%d bytes)\n", g_ui.actionSlot, ok ? "saved" : "NOT saved", n);
          free(st);
        } else if(g_ui.action == UI_ACT_LOAD_STATE) {
          size_t n;
          uint8_t* st = state_load(o.out, g_ui.actionSlot, &n, crc);
          if(st) {
            // a fresh runtime, as on the 3DS (native code is never mid-routine when a state is loaded)
            rt_destroy(main_);
            main_ = rt_create(rom, romSize, true);
            rt_applySettings(main_);
            g_uiRt = main_;
            rt_setRightClickMode(main_, g_rightClick);
            printf("[ui] state %d %s\n", g_ui.actionSlot, rt_loadState(main_, st, (int) n) ? "loaded" : "NOT loaded");
            free(st);
          } else {
            printf("[ui] state %d missing or invalid\n", g_ui.actionSlot);
          }
        }
        g_ui.action = UI_ACT_NONE;
      }
    } else {
      applyInput(main_, &fr);
    }
    if(!(o.ui && ui_paused(&g_ui))) rt_runFrame(main_);
    if(o.ui) {
      // SAVE SONG: collect the sound output (32000 Hz: 532.5 samples a frame)
      static SongRec rec;
      static int16_t samples[540 * 2];
      if(g_ui.recordSong) {
        int n = (frame & 1) ? 533 : 532;
        snes_setSamples(main_->snes, samples, n);
        songrec_append(&rec, samples, n);
      }
      if(g_ui.songDone) {
        g_ui.songDone = false;
        char dir[512], name[32], msg[48];
        mkdir(o.out, 0755);
        snprintf(dir, sizeof(dir), "%s/Music", o.out);
        mkdir(dir, 0755);
        snprintf(dir, sizeof(dir), "%s/Music/Mario Paint", o.out);
        clock_t t0 = clock();
        bool ok = mp3_saveSong(dir, &rec, 32000, name, sizeof(name), NULL);
        double secs = (double) (clock() - t0) / CLOCKS_PER_SEC;
        snprintf(msg, sizeof(msg), ok ? "SAVED %s" : "SONG SAVE FAILED", name);
        printf("[ui] %s (%.1f s of audio, MP3 encoded in %.2f s)\n", msg, rec.frames / 32000.0, secs);
        ui_message(&g_ui, msg, 180);
        songrec_free(&rec);
      }
    }
    if(ref) {
      applyInput(ref, &fr);
      rt_runFrame(ref);
      Cpu* rc = ref->snes->cpu;
      Cpu* mc = main_->snes->cpu;
      if(getenv("MP_INTS") && rc->intCount != mc->intCount) {
        printf("[ints] frame %ld: ref %u interrupts, hybrid %u (nmiEnabled ref %d hyb %d, inNmi %d/%d)\n", frame,
               (unsigned) rc->intCount, (unsigned) mc->intCount, ref->snes->nmiEnabled, main_->snes->nmiEnabled,
               ref->snes->inNmi, main_->snes->inNmi);
        mc->intCount = rc->intCount;
      }
      // Same instruction, stack and registers (a loop at the same PC can be
      // at a different iteration).
      bool aligned = rc->k == mc->k && rc->pc == mc->pc && rc->sp == mc->sp && rc->a == mc->a &&
                     rc->x == mc->x && rc->y == mc->y && rc->db == mc->db && rc->dp == mc->dp;
      if(!aligned) {
        if(++unalignedRun > maxUnalignedRun) maxUnalignedRun = unalignedRun;
      } else {
        unalignedRun = 0;
        alignedFrames++;
        char label[32];
        snprintf(label, sizeof(label), "frame %ld", frame);
        if(rt_compare(ref->snes, main_->snes, 0, label)) {
          verifyFailures++;
          printf("[verify] frame %ld diverged from the ROM (both at %02X:%04X):\n", frame, rc->k, rc->pc);
          rt_compare(ref->snes, main_->snes, 16, label);
          printf("[verify] resyncing to the reference\n");
          rt_copyState(main_, main_->snes, ref->snes);
        }
      }
    }
    if(slow) {
      applyInput(slow, &fr);
      rt_runFrame(slow);
      int na = snes_saveState(main_->snes, NULL), nb = snes_saveState(slow->snes, NULL);
      uint8_t* a = malloc(na);
      uint8_t* b = malloc(nb);
      snes_saveState(main_->snes, a);
      snes_saveState(slow->snes, b);
      if(na != nb || memcmp(a, b, na)) {
        if(cyclesMismatch++ < 3) printf("[cycles-check] frame %ld: states differ\n", frame);
        rt_copyState(slow, slow->snes, main_->snes);
      }
      free(a);
      free(b);
    }
    if(o.wavOut && o.headless && frame >= o.wavFrom && frame <= o.wavTo) {
      static SongRec wrec;
      static int16_t ws[540 * 2];
      int n = (frame & 1) ? 533 : 532;
      snes_setSamples(main_->snes, ws, n);
      songrec_append(&wrec, ws, n);
      if(frame == o.wavTo) {
        FILE* f = fopen(o.wavOut, "wb");
        if(f) {
          uint32_t bytes = (uint32_t) wrec.frames * 4, rate = 32000, br = rate * 4, sz = 36 + bytes, fmt = 16;
          uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
          fwrite("RIFF", 1, 4, f); fwrite(&sz, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmt, 4, 1, f);
          fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f); fwrite(&br, 4, 1, f);
          fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&bytes, 4, 1, f);
          fwrite(wrec.data, 4, wrec.frames, f);
          fclose(f);
          printf("wav: %s (%.2f s)\n", o.wavOut, wrec.frames / 32000.0);
        }
      }
    }
    if(o.audioHash && o.headless) {
      // hash of the sound output (checks that APU changes keep it bit-exact)
      static int16_t samples[534 * 2];
      snes_setSamples(main_->snes, samples, 534);
      for(int i = 0; i < 534 * 2; i++) audioHashVal = (audioHashVal ^ (uint16_t) samples[i]) * 1099511628211ull;
    }
    for(int i = 0; i < o.numDumps; i++)
      if(o.dumps[i] == frame) dumpMemory(&o, main_->snes, (uint32_t) frame);
    for(int i = 0; i < o.numShots; i++)
      if(o.shots[i] == frame) screenshot(&o, main_->snes, o.reference ? "ref" : "hyb", (uint32_t) frame);
    frame++;

#ifndef MP_NO_SDL
    if(!o.headless) {
      snes_setPixels(main_->snes, pixels);
      SDL_UpdateTexture(tex, NULL, pixels, 2048);
      SDL_RenderClear(ren);
      // Crop to the 256x224 visible area (rows 16..463 of the 480-line buffer).
      SDL_Rect src = { 0, 16, 512, 448 };
      SDL_RenderCopy(ren, tex, &src, NULL);
      SDL_RenderPresent(ren);
      if(audio) {
        int n = AUDIO_RATE / 60;
        snes_setSamples(main_->snes, samples, n);
        if(SDL_GetQueuedAudioSize(audio) <= (Uint32) (n * 4 * 6)) SDL_QueueAudio(audio, samples, n * 4);
      }
      // Pace at the SNES NTSC rate (60.0988 Hz).
      next += (uint64_t) (perfFreq / 60.0988);
      uint64_t now = SDL_GetPerformanceCounter();
      if(now < next) SDL_Delay((Uint32) ((next - now) * 1000 / perfFreq));
      else if(now - next > perfFreq / 10) next = now;
    }
#endif
  }

  printf("ran %ld frames\n", frame);
  if(g_interpProfile) {
    extern uint64_t g_interpOutside;
    printf("interpreted outside ROM: %llu\n", (unsigned long long) g_interpOutside);
    // Top interpreted addresses, to find code the generator misses.
    for(int n = 0; n < 25; n++) {
      int best = -1;
      for(int i = 0; i < (32 << 15); i++) if(g_interpProfile[i] && (best < 0 || g_interpProfile[i] > g_interpProfile[best])) best = i;
      if(best < 0) break;
      printf("interp %02X:%04X %u\n", best >> 15, 0x8000 | (best & 0x7fff), g_interpProfile[best]);
      g_interpProfile[best] = 0;
    }
  }
  if(g_bailProfile) {
    for(int n = 0; n < 15; n++) {
      int best = -1;
      for(int i = 0; i < (32 << 15); i++) if(g_bailProfile[i] && (best < 0 || g_bailProfile[i] > g_bailProfile[best])) best = i;
      if(best < 0) break;
      printf("bail %02X:%04X %u\n", best >> 15, 0x8000 | (best & 0x7fff), g_bailProfile[best]);
      g_bailProfile[best] = 0;
    }
  }
  if(g_nativeOps + g_interpOps)
    printf("instructions: %.1f%% native (%llu native, %llu interpreted)\n",
           100.0 * g_nativeOps / (g_nativeOps + g_interpOps), (unsigned long long) g_nativeOps,
           (unsigned long long) g_interpOps);
  if(ppu_fastMode == 2)
    printf("ppu check: %llu lines compared, %llu differ\n", (unsigned long long) ppu_checkedLines,
           (unsigned long long) ppu_mismatchedLines);
  if(trace) { trace_save(trace); trace_free(trace); }
  if(o.validate) rt_printStats(main_);
  if(slow) printf("[cycles-check] %ld frames, %ld with differing state\n", frame, cyclesMismatch);
  if(ref) printf("[verify] %ld aligned frames compared, %d diverging; longest unaligned run %ld frames\n",
                 alignedFrames, verifyFailures, maxUnalignedRun);
  if(!o.replay && !o.script) saveSram(main_->snes, sramPath);
  movie_close(&rec);
  movie_close(&play);
  script_free(script);
#ifndef MP_NO_SDL
  if(!o.headless) SDL_Quit();
#endif
  if(o.audioHash) printf("audio hash: %016llx\n", (unsigned long long) audioHashVal);
  render_stop(g_render);
  rt_destroy(main_);
  if(ref) rt_destroy(ref);
  free(rom);
  return verifyFailures ? 3 : 0;
}
