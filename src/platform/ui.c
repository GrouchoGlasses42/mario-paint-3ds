// 3DS interface around the game picture, see ui.h.
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "font5x7.h"

// --- game knowledge (found with memory dumps, see docs/PLAN.md) -------------
#define G_SCREEN 0x00AA   // word: 0 = canvas with the main tool bar, 1 = shapes bar
#define G_TOOL 0x04D0     // byte: 0-2 pencil/brushes, 3 Mario brush, 4 spray, 5 fill, 6 stamp, 7 eraser, 8 shapes
#define G_COLOUR 0x04D1   // byte: palette index 0-14 (red ... white)
#define G_ERASER 0x1992   // word: eraser selected
#define G_PLAYING 0x0EB2  // byte: music composer is playing (cleared at the end of the song)
#define SCREEN_COMPOSER 11
#define PLAY_X 59         // composer buttons
#define STOP_X 29
#define PLAYBAR_Y 176
#define SONG_TAIL 60      // frames recorded after the song ends (notes ring out)
#define SONG_MAX (60 * 60 * 5)
// Gnat Attack's pause menu (screen 7 with $0112 = $0127 = 2) has its own
// pointer, moved only by mouse motion: touches also place it.
#define G_GNAT_STATE1 0x0112
#define G_GNAT_STATE2 0x0127
#define G_PAUSE_PTR_X 0x1000C  // $7F:000C, word
#define G_PAUSE_PTR_Y 0x1000E

static const char* toolNames[9] = { "PENCIL", "BRUSH M", "BRUSH L", "MARIO", "SPRAY", "FILL", "STAMP", "ERASER", "SHAPES" };

// the colour bar's 15 colours (fixed in the game), RGB565
#define RGB(r, g, b) ((uint16_t) ((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
static const uint16_t barColours[15] = {
  RGB(255, 0, 0), RGB(255, 132, 0), RGB(255, 255, 0), RGB(0, 255, 0), RGB(0, 132, 66),
  RGB(0, 255, 255), RGB(0, 0, 255), RGB(198, 66, 33), RGB(132, 99, 0), RGB(255, 198, 132),
  RGB(198, 0, 198), RGB(0, 0, 0), RGB(132, 132, 132), RGB(198, 198, 198), RGB(255, 255, 255),
};

static int gameScreen(Runtime* rt) { return rt->snes->ram[G_SCREEN] | (rt->snes->ram[G_SCREEN + 1] << 8); }
static int gameTool(Runtime* rt) { return rt->snes->ram[G_TOOL]; }
static bool gameEraser(Runtime* rt) { return rt->snes->ram[G_ERASER] != 0; }

static uint16_t frameAt(const uint16_t* frame, int x, int y) {
  return frame[x * 240 + (231 - y)];  // render.h RENDER_3DS_BOTTOM layout
}

// --- input ------------------------------------------------------------------
#define STRIP_W 32
#define SAVE_X (UI_BOT_W - STRIP_W)
#define SAVE_Y 84
#define SAVE_H 72
#define DOTS_Y 40
#define ZOOM_Y 128
#define LEFT_H 72
enum { R_NONE, R_GAME, R_SAVE, R_DOTS, R_ZOOM };

static int buttonAt(int x, int y) {
  if(x >= SAVE_X && y >= SAVE_Y && y < SAVE_Y + SAVE_H) return R_SAVE;
  if(x < STRIP_W && y >= DOTS_Y && y < DOTS_Y + LEFT_H) return R_DOTS;
  if(x < STRIP_W && y >= ZOOM_Y && y < ZOOM_Y + LEFT_H) return R_ZOOM;
  return R_GAME;
}

static bool gnatPaused(Runtime* rt) {
  const uint8_t* r = rt->snes->ram;
  return r[G_SCREEN] == 7 && r[G_SCREEN + 1] == 0 && r[G_GNAT_STATE1] == 2 && r[G_GNAT_STATE2] == 2;
}

static bool inComposer(Runtime* rt) { return gameScreen(rt) == SCREEN_COMPOSER; }
static bool songPlaying(Runtime* rt) { return rt->snes->ram[G_PLAYING] != 0; }

static void addClick(Ui* ui, int x, int y) {
  // as a script tap: place the cursor, press for 3 frames, release for 4;
  // then put the cursor back where it was
  static const uint8_t pattern[] = { 0, 0, 1, 1, 1, 0, 0, 0, 0 };
  int rx = ui->cursorX, ry = ui->cursorY;
  for(unsigned i = 0; i < sizeof(pattern) && ui->macroLen < 23; i++)
    ui->macro[ui->macroLen++] = (UiClick) { (uint8_t) x, (uint8_t) y, pattern[i] };
  ui->macro[ui->macroLen++] = (UiClick) { (uint8_t) rx, (uint8_t) ry, 0 };
}

static void songButton(Ui* ui, Runtime* rt) {
  if(ui->songState != UI_SONG_IDLE) {  // pressed again: stop recording now
    if(ui->songState == UI_SONG_STARTING) {
      ui->songState = UI_SONG_IDLE;
      ui->recordSong = false;
      ui_message(ui, "RECORDING CANCELLED", 120);
    } else {
      ui->songState = UI_SONG_IDLE;
      ui->recordSong = false;
      ui->songDone = true;
    }
    return;
  }
  if(ui->saving) { ui_message(ui, "STILL SAVING...", 90); return; }
  if(songPlaying(rt)) addClick(ui, STOP_X, PLAYBAR_Y);  // restart from the beginning
  addClick(ui, PLAY_X, PLAYBAR_Y);
  ui->songState = UI_SONG_STARTING;
  ui->songFrames = 0;
  ui_message(ui, "STARTING SONG...", 120);
}

// recording follows the game's play flag
static void songStep(Ui* ui, Runtime* rt) {
  if(ui->songState == UI_SONG_IDLE) return;
  ui->songFrames++;
  bool playing = songPlaying(rt);
  switch(ui->songState) {
    case UI_SONG_STARTING:
      if(playing && !ui->macroLen) {
        ui->songState = UI_SONG_RECORDING;
        ui->songFrames = 0;
        ui->recordSong = true;
      } else if(ui->songFrames > 120) {
        ui->songState = UI_SONG_IDLE;
        ui_message(ui, "SONG DID NOT START", 150);
      }
      break;
    case UI_SONG_RECORDING:
      if(!playing || !inComposer(rt)) { ui->songState = UI_SONG_TAIL; ui->songFrames = 0; }
      else if(ui->songFrames >= SONG_MAX) { ui->songState = UI_SONG_IDLE; ui->recordSong = false; ui->songDone = true; }
      break;
    case UI_SONG_TAIL:
      if(ui->songFrames >= SONG_TAIL) { ui->songState = UI_SONG_IDLE; ui->recordSong = false; ui->songDone = true; }
      break;
  }
  if(ui->songState == UI_SONG_RECORDING && ui->songFrames % 60 == 0) {
    char msg[40];
    snprintf(msg, sizeof(msg), "RECORDING SONG %dS", ui->songFrames / 60);
    ui_message(ui, msg, 70);
  }
}


void ui_init(Ui* ui) {
  memset(ui, 0, sizeof(*ui));
  ui->zoom = 4;
  ui->colour = ui->prevColour = -1;
  ui->cursorX = 128;
  ui->cursorY = 112;
}

void ui_message(Ui* ui, const char* text, int frames) {
  snprintf(ui->message, sizeof(ui->message), "%s", text);
  ui->messageFrames = frames;
}

static void followGame(Ui* ui, Runtime* rt) {
  if(gameScreen(rt) != 0 || gameEraser(rt)) return;
  int c = rt->snes->ram[G_COLOUR];
  if(c <= 14 && c != ui->colour) {
    if(ui->colour >= 0) ui->prevColour = ui->colour;
    ui->colour = c;
  }
}

void ui_frame(Ui* ui, Runtime* rt, bool touching, int x, int y, unsigned keys, const uint16_t* frame) {
  followGame(ui, rt);
  if(ui->pressFlash) ui->pressFlash--;
  if(ui->messageFrames) ui->messageFrames--;
  ui->dotted = ((keys & UI_KEY_DOTTED) != 0) != ui->dotsSticky;
  rt_setStrokeMode(rt, ui->dotted ? STROKE_DOTTED : STROKE_CONNECTED);

  bool down = touching && !ui->wasDown;
  ui->wasDown = touching;
  songStep(ui, rt);
  if(!touching) ui->region = R_NONE;
  else if(down) {
    ui->region = buttonAt(x, y);
    if(ui->region != R_GAME) {
      ui->pressFlash = 8;
      ui->flashButton = ui->region;
    }
    if(ui->region == R_DOTS) ui->dotsSticky = !ui->dotsSticky;
    else if(ui->region == R_ZOOM) ui->zoom = ui->zoom == 3 ? 4 : ui->zoom == 4 ? 6 : 3;
    else if(ui->region == R_SAVE) {
      if(inComposer(rt) || ui->songState != UI_SONG_IDLE) songButton(ui, rt);
      else if(ui->saving) ui_message(ui, "STILL SAVING...", 90);
      else if(!frame) ui_message(ui, "NOTHING TO SAVE YET", 90);
      else if(ui->save) ui->save(ui->saveCtx, frame);
    }
  }

  if(ui->macroLen) {  // an injected click on a game button
    UiClick k = ui->macro[ui->macroPos++];
    if(ui->macroPos >= ui->macroLen) ui->macroLen = ui->macroPos = 0;
    rt_setInput(rt, k.x, k.y, true, k.left, false, 0);
    return;
  }
  if(ui->region == R_GAME) {
    bool right = keys & UI_KEY_RIGHT;
    int gx = x - UI_GAME_X, gy = y - UI_GAME_Y;
    gx = gx < 0 ? 0 : gx > 255 ? 255 : gx;
    gy = gy < 0 ? 0 : gy > 223 ? 223 : gy;
    if(gnatPaused(rt)) {
      uint8_t* r = rt->snes->ram;
      r[G_PAUSE_PTR_X] = gx; r[G_PAUSE_PTR_X + 1] = 0;
      r[G_PAUSE_PTR_Y] = gy; r[G_PAUSE_PTR_Y + 1] = 0;
    }
    rt_setInput(rt, gx, gy, true, !right, right, 0);
    ui->cursorX = gx;
    ui->cursorY = gy;
    return;
  }
  rt_setInput(rt, 0, 0, false, false, false, 0);  // stylus up: the game keeps its cursor
}

// --- drawing ----------------------------------------------------------------
#define C_BG RGB(24, 24, 32)
#define C_BUTTON RGB(56, 56, 72)
#define C_ACTIVE RGB(248, 200, 40)
#define C_FLASH RGB(120, 160, 248)
#define C_TEXT RGB(240, 240, 240)
#define C_TEXT_OFF RGB(100, 100, 110)
#define C_DARK RGB(16, 16, 16)

static void fillRect(uint16_t* fb, int w, int x, int y, int rw, int rh, uint16_t c) {
  for(int i = x; i < x + rw; i++) {
    if(i < 0 || i >= w) continue;
    for(int j = y; j < y + rh; j++) if(j >= 0 && j < UI_H) fb[i * 240 + (239 - j)] = c;
  }
}

static void frameRect(uint16_t* fb, int w, int x, int y, int rw, int rh, uint16_t c) {
  fillRect(fb, w, x, y, rw, 1, c);
  fillRect(fb, w, x, y + rh - 1, rw, 1, c);
  fillRect(fb, w, x, y, 1, rh, c);
  fillRect(fb, w, x + rw - 1, y, 1, rh, c);
}

static void drawChar(uint16_t* fb, int w, int x, int y, char ch, uint16_t c, int s) {
  if(ch >= 'a' && ch <= 'z') ch -= 32;
  if(ch < 32 || ch > 95) return;
  const uint8_t* g = font5x7[ch - 32];
  for(int r = 0; r < 7; r++)
    for(int b = 0; b < 5; b++)
      if(g[r] & (0x10 >> b)) fillRect(fb, w, x + b * s, y + r * s, s, s, c);
}

static int textWidth(const char* t, int s) { return (int) strlen(t) * 6 * s - s; }

static void drawText(uint16_t* fb, int w, int x, int y, const char* t, uint16_t c, int s) {
  for(; *t; t++, x += 6 * s) drawChar(fb, w, x, y, *t, c, s);
}

static void drawTextCentred(uint16_t* fb, int w, int cx, int y, const char* t, uint16_t c, int s) {
  drawText(fb, w, cx - textWidth(t, s) / 2, y, t, c, s);
}

#define C_REC RGB(224, 48, 48)

static void drawSongButton(Ui* ui, uint16_t* fb, int w) {
  bool rec = ui->songState != UI_SONG_IDLE;
  uint16_t bg = ui->pressFlash && ui->flashButton == R_SAVE ? C_FLASH : rec ? C_REC : ui->saving ? C_ACTIVE : C_BUTTON;
  uint16_t fg = ui->saving && !rec ? C_DARK : C_TEXT;
  fillRect(fb, w, SAVE_X + 2, SAVE_Y + 2, STRIP_W - 4, SAVE_H - 4, bg);
  int cx = SAVE_X + STRIP_W / 2;
  if(rec) {
    fillRect(fb, w, cx - 4, SAVE_Y + 14, 9, 9, fg);  // stop square
    drawTextCentred(fb, w, cx, SAVE_Y + 36, "REC", fg, 1);
    drawTextCentred(fb, w, cx, SAVE_Y + 48, "STOP", fg, 1);
    return;
  }
  // a note: head and stem
  fillRect(fb, w, cx - 5, SAVE_Y + 20, 6, 5, fg);
  fillRect(fb, w, cx, SAVE_Y + 10, 2, 13, fg);
  fillRect(fb, w, cx + 2, SAVE_Y + 10, 4, 2, fg);
  drawTextCentred(fb, w, cx, SAVE_Y + 36, "SAVE", fg, 1);
  drawTextCentred(fb, w, cx, SAVE_Y + 48, ui->saving ? "..." : "SONG", fg, 1);
}

static void drawLeftButtons(Ui* ui, uint16_t* fb, int w) {
  const int cx = STRIP_W / 2;
  // LINES/DOTS: lit while dotted is the sticky style
  uint16_t bg = ui->pressFlash && ui->flashButton == R_DOTS ? C_FLASH : ui->dotsSticky ? C_ACTIVE : C_BUTTON;
  uint16_t fg = ui->dotsSticky ? C_DARK : C_TEXT;
  fillRect(fb, w, 2, DOTS_Y + 2, STRIP_W - 4, LEFT_H - 4, bg);
  if(ui->dotsSticky) for(int i = 0; i < 4; i++) fillRect(fb, w, cx - 9 + i * 5, DOTS_Y + 18, 3, 3, fg);
  else fillRect(fb, w, cx - 9, DOTS_Y + 18, 18, 3, fg);
  drawTextCentred(fb, w, cx, DOTS_Y + 34, ui->dotsSticky ? "DOTS" : "LINES", fg, 1);
  drawTextCentred(fb, w, cx, DOTS_Y + 48, "L/R", ui->dotsSticky ? C_DARK : C_TEXT_OFF, 1);
  // ZOOM
  bg = ui->pressFlash && ui->flashButton == R_ZOOM ? C_FLASH : C_BUTTON;
  fillRect(fb, w, 2, ZOOM_Y + 2, STRIP_W - 4, LEFT_H - 4, bg);
  frameRect(fb, w, cx - 6, ZOOM_Y + 12, 10, 10, C_TEXT);  // magnifier
  fillRect(fb, w, cx + 3, ZOOM_Y + 21, 2, 2, C_TEXT);
  fillRect(fb, w, cx + 5, ZOOM_Y + 23, 2, 2, C_TEXT);
  drawTextCentred(fb, w, cx, ZOOM_Y + 34, "ZOOM", C_TEXT, 1);
  char z[8];
  snprintf(z, sizeof(z), "%dX", ui->zoom);
  drawTextCentred(fb, w, cx, ZOOM_Y + 48, z, C_TEXT, 1);
}

void ui_drawBottom(Ui* ui, Runtime* rt, uint16_t* fb) {
  const int w = UI_BOT_W;
  fillRect(fb, w, 0, 0, STRIP_W, UI_H, C_BG);
  fillRect(fb, w, SAVE_X, 0, STRIP_W, UI_H, C_BG);
  drawLeftButtons(ui, fb, w);
  if(inComposer(rt) || ui->songState != UI_SONG_IDLE) { drawSongButton(ui, fb, w); return; }
  uint16_t bg = ui->pressFlash && ui->flashButton == R_SAVE ? C_FLASH : ui->saving ? C_ACTIVE : C_BUTTON;
  uint16_t fg = ui->saving ? C_DARK : C_TEXT;
  fillRect(fb, w, SAVE_X + 2, SAVE_Y + 2, STRIP_W - 4, SAVE_H - 4, bg);
  int cx = SAVE_X + STRIP_W / 2;
  // a small photo icon: a frame with a sun and two hills
  frameRect(fb, w, cx - 9, SAVE_Y + 12, 18, 14, fg);
  fillRect(fb, w, cx + 3, SAVE_Y + 15, 3, 3, fg);
  for(int i = 0; i < 7; i++) fillRect(fb, w, cx - 8 + i, SAVE_Y + 24 - (i < 4 ? i : 6 - i), 1, 1 + (i < 4 ? i : 6 - i), fg);
  for(int i = 0; i < 9; i++) fillRect(fb, w, cx - 2 + i, SAVE_Y + 24 - (i < 5 ? i / 2 : (8 - i) / 2), 1, 1 + (i < 5 ? i / 2 : (8 - i) / 2), fg);
  drawTextCentred(fb, w, cx, SAVE_Y + 36, "SAVE", fg, 1);
  drawTextCentred(fb, w, cx, SAVE_Y + 48, ui->saving ? "..." : "PHOTO", fg, 1);
}

static void swatch(uint16_t* fb, int w, int x, int y, int size, int idx) {
  frameRect(fb, w, x - 1, y - 1, size + 2, size + 2, C_TEXT);
  fillRect(fb, w, x, y, size, size, idx >= 0 && idx <= 14 ? barColours[idx] : C_BG);
}

void ui_drawTop(Ui* ui, Runtime* rt, uint16_t* fb, const uint16_t* frame, const char* status) {
  const int w = UI_TOP_W;
  // magnified view, 240x240, centred on the cursor
  int z = ui->zoom, n = 240 / z;
  int sx0 = ui->cursorX - n / 2, sy0 = ui->cursorY - n / 2;
  for(int i = 0; i < n; i++) {
    int sx = sx0 + i;
    for(int j = 0; j < n; j++) {
      int sy = sy0 + j;
      uint16_t c = (frame && sx >= 0 && sx < 256 && sy >= 0 && sy < 224) ? frameAt(frame, sx, sy) : C_DARK;
      for(int a = 0; a < z; a++) {  // z x z block; framebuffer columns run bottom to top
        uint16_t* col = fb + (i * z + a) * 240 + (239 - (j * z + z - 1));
        for(int b = 0; b < z; b++) col[b] = c;
      }
    }
  }
  int mx = (ui->cursorX - sx0) * z, my = (ui->cursorY - sy0) * z;
  frameRect(fb, w, mx - 1, my - 1, z + 2, z + 2, RGB(255, 255, 255));
  frameRect(fb, w, mx - 2, my - 2, z + 4, z + 4, C_DARK);

  // panel
  const int px = 240, pw = UI_TOP_W - 240;
  fillRect(fb, w, px, 0, pw, UI_H, C_BG);
  drawTextCentred(fb, w, px + pw / 2, 8, "MARIO PAINT", C_ACTIVE, 2);
  int y = 36;
  int screen = gameScreen(rt), tool = gameTool(rt);
  drawText(fb, w, px + 10, y, "TOOL", C_TEXT_OFF, 1);
  drawText(fb, w, px + 52, y - 4, screen <= 1 ? toolNames[tool <= 8 ? tool : 0] : "-", C_TEXT, 2);
  y += 28;
  drawText(fb, w, px + 10, y + 6, "COLOUR", C_TEXT_OFF, 1);
  swatch(fb, w, px + 60, y, 20, ui->colour);
  drawText(fb, w, px + 90, y + 6, "PREV", C_TEXT_OFF, 1);
  swatch(fb, w, px + 120, y, 20, ui->prevColour);
  y += 34;
  drawText(fb, w, px + 10, y, "STROKES", C_TEXT_OFF, 1);
  drawText(fb, w, px + 60, y, ui->dotted ? "DOTS" : "LINES", ui->dotted ? C_ACTIVE : C_TEXT, 1);
  y += 14;
  char zbuf[8];
  snprintf(zbuf, sizeof(zbuf), "%dX", z);
  drawText(fb, w, px + 10, y, "ZOOM", C_TEXT_OFF, 1);
  drawText(fb, w, px + 60, y, zbuf, C_TEXT, 1);
  y += 18;
  if(ui->messageFrames) drawText(fb, w, px + 10, y, ui->message, C_ACTIVE, 1);
  y = 168;
  drawText(fb, w, px + 10, y, "HOLD L/R: SWAP", C_TEXT_OFF, 1);
  drawText(fb, w, px + 10, y - 11, "LINES/DOTS", C_TEXT_OFF, 1);
  drawText(fb, w, px + 10, y + 11, "HOLD PAD/ABXY:", C_TEXT_OFF, 1);
  drawText(fb, w, px + 10, y + 22, "  RIGHT BUTTON", C_TEXT_OFF, 1);
  drawText(fb, w, px + 10, y + 33, "START+SELECT: QUIT", C_TEXT_OFF, 1);
  if(status) drawText(fb, w, px + 10, 226, status, C_TEXT_OFF, 1);
}
