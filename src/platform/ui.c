// 3DS interface around the game picture, see ui.h.
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "font.h"

// --- game knowledge (found with memory dumps, see docs/PLAN.md) -------------
#define G_SCREEN 0x00AA   // word: 0 canvas with the main tool bar, 1 shapes bar, 7 Gnat Attack, 11 composer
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
// bottom tool bar: undo icons (y = 210)
#ifndef TOUCH_SETTLE
#define TOUCH_SETTLE 1  // frames a new touch waits, cursor placed, before pressing
#endif
#define ICON_Y 210
#define UNDO_X_MAIN 216
#define UNDO_X_SHAPES 231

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
static bool inComposer(Runtime* rt) { return gameScreen(rt) == SCREEN_COMPOSER; }
static bool songPlaying(Runtime* rt) { return rt->snes->ram[G_PLAYING] != 0; }

static bool gnatPaused(Runtime* rt) {
  const uint8_t* r = rt->snes->ram;
  return gameScreen(rt) == 7 && r[G_GNAT_STATE1] == 2 && r[G_GNAT_STATE2] == 2;
}

static uint16_t frameAt(const uint16_t* frame, int x, int y) {
  return frame[x * 240 + (231 - y)];  // render.h RENDER_3DS_BOTTOM layout
}

// The main tool bar is on screen: its pink background at points spread along
// the bar, in every tool state (the title screen is also screen 0). A
// majority is enough: the cursor may cover a point.
static bool toolBarVisible(const uint16_t* frame) {
  static const uint8_t pts[8][2] = { { 8, 202 }, { 8, 221 }, { 56, 221 }, { 120, 202 },
                                     { 136, 221 }, { 200, 202 }, { 232, 220 }, { 248, 203 } };
  if(!frame) return false;
  int hits = 0;
  for(int i = 0; i < 8; i++) hits += frameAt(frame, pts[i][0], pts[i][1]) == RGB(255, 181, 255);
  return hits >= 6;
}

// --- layout -----------------------------------------------------------------
#define STRIP_W 32
#define BTN_Y0 40
#define BTN_Y1 128
#define BTN_H 72
enum { R_NONE, R_GAME, R_DOTS, R_ZOOM, R_SAVE, R_SLOT, R_MENU };

static int toolStripX(const Ui* ui) { return ui->settings->leftHanded ? UI_BOT_W - STRIP_W : 0; }
static int fileStripX(const Ui* ui) { return ui->settings->leftHanded ? 0 : UI_BOT_W - STRIP_W; }

static int buttonAt(const Ui* ui, int x, int y) {
  bool b0 = y >= BTN_Y0 && y < BTN_Y0 + BTN_H, b1 = y >= BTN_Y1 && y < BTN_Y1 + BTN_H;
  if(x >= toolStripX(ui) && x < toolStripX(ui) + STRIP_W) return b0 ? R_DOTS : b1 ? R_ZOOM : R_GAME;
  if(x >= fileStripX(ui) && x < fileStripX(ui) + STRIP_W) return b0 ? R_SAVE : b1 ? R_SLOT : R_GAME;
  return R_GAME;
}

void ui_init(Ui* ui, Settings* settings) {
  memset(ui, 0, sizeof(*ui));
  ui->settings = settings;
  ui->zoom = settings->zoom;
  ui->dotsSticky = settings->dotsDefault;
  ui->colour = ui->prevColour = -1;
  ui->cursorX = 128;
  ui->cursorY = 112;
  ui->liftFrames = 2;
}

void ui_message(Ui* ui, const char* text, int frames) {
  snprintf(ui->message, sizeof(ui->message), "%s", text);
  ui->messageFrames = frames;
}

static void addClick(Ui* ui, int x, int y) {
  // as a script tap: place the cursor, press for 3 frames, release for 4;
  // then put the cursor back where it was
  static const uint8_t pattern[] = { 0, 0, 1, 1, 1, 0, 0, 0, 0 };
  if(ui->macroLen > 13) return;
  int rx = ui->cursorX, ry = ui->cursorY;
  for(unsigned i = 0; i < sizeof(pattern); i++) ui->macro[ui->macroLen++] = (UiClick) { (uint8_t) x, (uint8_t) y, pattern[i] };
  ui->macro[ui->macroLen++] = (UiClick) { (uint8_t) rx, (uint8_t) ry, 0 };
}

static void followGame(Ui* ui, Runtime* rt, const uint16_t* frame) {
  ui->toolBar = gameScreen(rt) == 0 && toolBarVisible(frame);
  if(gameScreen(rt) != 0 || gameEraser(rt)) return;
  int c = rt->snes->ram[G_COLOUR];
  if(c <= 14 && c != ui->colour) {
    if(ui->colour >= 0) ui->prevColour = ui->colour;
    ui->colour = c;
  }
}

// --- SAVE SONG ----------------------------------------------------------------

static void songButton(Ui* ui, Runtime* rt) {
  if(ui->songState != UI_SONG_IDLE) {  // pressed again: stop recording now
    bool started = ui->songState != UI_SONG_STARTING;
    ui->songState = UI_SONG_IDLE;
    ui->recordSong = false;
    if(started) ui->songDone = true;
    else ui_message(ui, "RECORDING CANCELLED", 120);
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

// --- menus --------------------------------------------------------------------
// Menu geometry, in bottom-screen coordinates (the picture area 32..287 x 8..231).
#define M_X 72
#define M_W 176
#define M_H 28
#define M_Y0 40
#define M_STEP 34
static const char* menuItems[5] = { "RESUME", "SAVE STATES", "SETTINGS", "ABOUT", "SAVE AND QUIT" };
#define SET_Y0 40
#define SET_STEP 28
#define SET_ROWS 5
#define SLOT_Y0 30
#define SLOT_STEP 39
#define SLOT_SAVE_X 196  // SAVE / LOAD buttons in each row
#define SLOT_LOAD_X 240
#define SLOT_BTN_W 40
#define OK_Y 196

static bool inRect(int x, int y, int rx, int ry, int rw, int rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }

static void openModal(Ui* ui, int m) {
  if(m == UI_MODAL_SLOTS && ui->onOpenSlots) ui->onOpenSlots(ui->saveCtx);
  ui->modal = m;
}

static void settingsTap(Ui* ui, int row, int x) {
  Settings* s = ui->settings;
  switch(row) {
    case 0: s->dotsDefault = !s->dotsDefault; ui->dotsSticky = s->dotsDefault; break;
    case 1: s->zoom = s->zoom == 3 ? 4 : s->zoom == 4 ? 6 : 3; ui->zoom = s->zoom; break;
    case 2:
      s->volume += x < 160 ? -10 : 10;
      if(s->volume < 0) s->volume = 0;
      if(s->volume > 100) s->volume = 100;
      break;
    case 3: s->leftHanded = !s->leftHanded; break;
    case 4: s->showFps = !s->showFps; break;
  }
  ui->action = UI_ACT_SETTINGS;
}

static void modalTouch(Ui* ui, int x, int y) {
  switch(ui->modal) {
    case UI_MODAL_MENU:
      for(int i = 0; i < 5; i++) {
        if(!inRect(x, y, M_X, M_Y0 + i * M_STEP, M_W, M_H)) continue;
        if(i == 0) ui->modal = UI_MODAL_NONE;
        else if(i == 1) openModal(ui, UI_MODAL_SLOTS);
        else if(i == 2) ui->modal = UI_MODAL_SETTINGS;
        else if(i == 3) ui->modal = UI_MODAL_ABOUT;
        else { ui->modal = UI_MODAL_NONE; ui->action = UI_ACT_QUIT; }
      }
      break;
    case UI_MODAL_SLOTS:
      if(inRect(x, y, 230, 10, 54, 16)) { ui->modal = UI_MODAL_NONE; break; }  // CLOSE
      for(int i = 0; i < STORE_SLOTS; i++) {
        int ry = SLOT_Y0 + i * SLOT_STEP + 6;
        if(inRect(x, y, SLOT_SAVE_X, ry, SLOT_BTN_W, 24)) {  // save now (overwrites)
          ui->modal = UI_MODAL_NONE;
          ui->action = UI_ACT_SAVE_STATE;
          ui->actionSlot = i + 1;
        } else if(inRect(x, y, SLOT_LOAD_X, ry, SLOT_BTN_W, 24) && ui->slots[i].used) {
          ui->confirmSlot = i + 1;
          ui->modal = UI_MODAL_CONFIRM;
        }
      }
      break;
    case UI_MODAL_CONFIRM:
      if(inRect(x, y, 64, 160, 88, 28)) { ui->modal = UI_MODAL_NONE; ui->action = UI_ACT_LOAD_STATE; ui->actionSlot = ui->confirmSlot; }
      else if(inRect(x, y, 168, 160, 88, 28)) ui->modal = UI_MODAL_SLOTS;
      break;
    case UI_MODAL_SETTINGS:
      if(inRect(x, y, M_X, OK_Y, M_W, M_H)) { ui->modal = UI_MODAL_NONE; break; }
      for(int i = 0; i < SET_ROWS; i++)
        if(inRect(x, y, 40, SET_Y0 + i * SET_STEP, 240, SET_STEP - 4)) settingsTap(ui, i, x);
      break;
    case UI_MODAL_ABOUT:
      if(inRect(x, y, M_X, OK_Y, M_W, M_H)) ui->modal = UI_MODAL_NONE;
      break;
  }
}

static void modalBack(Ui* ui) {
  ui->modal = ui->modal == UI_MODAL_CONFIRM ? UI_MODAL_SLOTS
            : ui->modal == UI_MODAL_SLOTS || ui->modal == UI_MODAL_SETTINGS || ui->modal == UI_MODAL_ABOUT ? UI_MODAL_MENU
            : UI_MODAL_NONE;
}

// --- frame ----------------------------------------------------------------------

void ui_frame(Ui* ui, Runtime* rt, const UiInput* in, const uint16_t* frame) {
  unsigned pressed = in->keys & ~ui->prevKeys;
  ui->prevKeys = in->keys;
  if(ui->pressFlash) ui->pressFlash--;
  if(ui->messageFrames) ui->messageFrames--;
  bool down = in->touching && !ui->wasDown;
  ui->wasDown = in->touching;

  // menus: the game is paused
  if(pressed & UI_KEY_START) {
    if(ui->modal == UI_MODAL_NONE && ui->songState == UI_SONG_IDLE) { ui->modal = UI_MODAL_MENU; ui->region = R_MENU; return; }
    if(ui->modal != UI_MODAL_NONE) { ui->modal = UI_MODAL_NONE; ui->region = R_MENU; return; }
  }
  if(ui->modal != UI_MODAL_NONE) {
    if(pressed & UI_KEY_B) modalBack(ui);
    else if(down) modalTouch(ui, in->x, in->y);
    ui->region = in->touching ? R_MENU : R_NONE;  // the touch that closes a menu does not reach the game
    return;
  }

  followGame(ui, rt, frame);
  ui->dotted = ((in->keys & UI_KEY_DOTTED) != 0) != ui->dotsSticky;
  rt_setStrokeMode(rt, ui->dotted ? STROKE_DOTTED : STROKE_CONNECTED);
  songStep(ui, rt);

  // shortcuts (they click the game's own icons)
  if((pressed & (UI_KEY_ZL | UI_KEY_ZR)) && !ui->macroLen) {  // either shoulder: undo
    if(ui->toolBar) addClick(ui, UNDO_X_MAIN, ICON_Y);
    else if(gameScreen(rt) == 1) addClick(ui, UNDO_X_SHAPES, ICON_Y);
  }
  // C-stick or Circle Pad: look around in the magnified view
  int dz = 24;
  int sx = in->cstickX + in->circleX, sy = in->cstickY + in->circleY;
  if(sx > 156) sx = 156;
  if(sx < -156) sx = -156;
  if(sy > 156) sy = 156;
  if(sy < -156) sy = -156;
  if(sx > dz || sx < -dz) ui->panX += sx / 32;
  if(sy > dz || sy < -dz) ui->panY -= sy / 32;
  if(ui->panX < -256) ui->panX = -256;
  if(ui->panX > 256) ui->panX = 256;
  if(ui->panY < -224) ui->panY = -224;
  if(ui->panY > 224) ui->panY = 224;

  if(!in->touching) ui->region = R_NONE;
  else if(down) {
    ui->region = buttonAt(ui, in->x, in->y);
    if(ui->region != R_GAME) {
      ui->pressFlash = 8;
      ui->flashButton = ui->region;
    }
    switch(ui->region) {
      case R_DOTS: ui->dotsSticky = !ui->dotsSticky; break;
      case R_ZOOM: ui->zoom = ui->zoom == 3 ? 4 : ui->zoom == 4 ? 6 : 3; break;
      case R_SLOT: if(ui->songState == UI_SONG_IDLE) openModal(ui, UI_MODAL_SLOTS); break;
      case R_SAVE:
        if(inComposer(rt) || ui->songState != UI_SONG_IDLE) songButton(ui, rt);
        else if(ui->saving) ui_message(ui, "STILL SAVING...", 90);
        else if(!frame) ui_message(ui, "NOTHING TO SAVE YET", 90);
        else if(ui->save) ui->save(ui->saveCtx, frame);
        break;
      case R_GAME: ui->panX = ui->panY = 0; break;
    }
  }

  if(ui->macroLen) {  // an injected click on a game button
    UiClick k = ui->macro[ui->macroPos++];
    if(ui->macroPos >= ui->macroLen) ui->macroLen = ui->macroPos = 0;
    rt_setInput(rt, k.x, k.y, true, k.left, false, 0);
    return;
  }
  if(ui->region == R_GAME && ui->liftFrames == 1) {
    // A new touch one frame after a lift: the game reads the button a frame
    // late, so it has not seen the lift yet and would join the two strokes
    // with a line. Keep the stylus up (and the cursor still) one more frame.
    ui->liftFrames++;
    rt_setInput(rt, 0, 0, false, false, false, 0);
    return;
  }
  if(ui->region == R_GAME) {
    // A new touch: the cursor jumps there with the button still up for
    // TOUCH_SETTLE frames, then presses. Pressing on the jump frame skips the
    // game's per-frame cursor bookkeeping (leaving the tool bar for the canvas
    // and so on), and e.g. the fill tool then runs without its animation.
    if(ui->liftFrames) ui->settleFrames = TOUCH_SETTLE;
    ui->liftFrames = 0;
    bool press = ui->settleFrames == 0;
    if(ui->settleFrames) ui->settleFrames--;
    bool right = in->keys & UI_KEY_RIGHT;
    int gx = in->x - UI_GAME_X, gy = in->y - UI_GAME_Y;
    gx = gx < 0 ? 0 : gx > 255 ? 255 : gx;
    gy = gy < 0 ? 0 : gy > 223 ? 223 : gy;
    if(gnatPaused(rt)) {
      uint8_t* r = rt->snes->ram;
      r[G_PAUSE_PTR_X] = gx; r[G_PAUSE_PTR_X + 1] = 0;
      r[G_PAUSE_PTR_Y] = gy; r[G_PAUSE_PTR_Y + 1] = 0;
    }
    rt_setInput(rt, gx, gy, true, press && !right, press && right, 0);
    ui->cursorX = gx;
    ui->cursorY = gy;
    return;
  }
  if(ui->liftFrames < 2) ui->liftFrames++;
  rt_setInput(rt, 0, 0, false, false, false, 0);  // stylus up: the game keeps its cursor
}

// --- drawing ------------------------------------------------------------------
#define C_BG RGB(24, 24, 32)
#define C_PANEL RGB(36, 36, 48)
#define C_BUTTON RGB(56, 56, 72)
#define C_ACTIVE RGB(248, 200, 40)
#define C_FLASH RGB(120, 160, 248)
#define C_TEXT RGB(240, 240, 240)
#define C_TEXT_OFF RGB(100, 100, 110)
#define C_DARK RGB(16, 16, 16)
#define C_REC RGB(224, 48, 48)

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

void ui_fillAbout(Ui* ui, const char* platform, uint32_t romCrc, int routines, const char* built) {
  memset(ui->about, 0, sizeof(ui->about));
  snprintf(ui->about[0], 40, "MARIO PAINT 3DS  VERSION %s%s", MP_VERSION, platform);
  snprintf(ui->about[1], 40, "NATIVE PORT OF MARIO PAINT (SNES)");
  snprintf(ui->about[3], 40, "HARDWARE: LAKESNES BY ANGELO_WF (MIT)");
  snprintf(ui->about[4], 40, "MP3: SHINE ENCODER (LGPL)");
  snprintf(ui->about[5], 40, "FONT: %s", FONT_CREDIT);
  snprintf(ui->about[6], 40, "REFERENCE: MARIO PAINT DISASSEMBLY");
  snprintf(ui->about[7], 40, "  BY YOSHIFANATIC1");
  snprintf(ui->about[9], 40, "ROM CRC32 %08lX", (unsigned long) romCrc);
  snprintf(ui->about[10], 40, "NATIVE ROUTINES %d", routines);
  snprintf(ui->about[11], 40, "BUILT %s", built);
}

// Text: a 5x7-style pixel font (font.h, tools/make_font.py), drawn at 1x
// (s = 1) or 2x (s = 2). y is the top of the capitals; the interface writes
// in capitals.
static int glyphIndex(char ch) {
  if(ch >= 'a' && ch <= 'z') ch -= 32;
  return ch < 32 || ch > 126 ? -1 : ch - 32;
}

static int drawChar(uint16_t* fb, int w, int x, int y, char ch, uint16_t c, int s) {
  int i = glyphIndex(ch);
  if(i < 0) return 0;
  int top = y - FONT_CAPTOP * s;
  for(int r = 0; r < FONT_ROWS; r++)
    for(unsigned bits = fontRows[i][r], b = 0; bits; bits >>= 1, b++)
      if(bits & 1) fillRect(fb, w, x + b * s, top + r * s, s, s, c);
  return fontAdv[i] * s;
}

static int textWidth(const char* t, int s) {
  int n = 0;
  for(; *t; t++) {
    int i = glyphIndex(*t);
    if(i >= 0) n += fontAdv[i] * s;
  }
  return n ? n - s : 0;  // no gap after the last letter
}

static void drawText(uint16_t* fb, int w, int x, int y, const char* t, uint16_t c, int s) {
  for(; *t; t++) x += drawChar(fb, w, x, y, *t, c, s);
}

static void drawTextCentred(uint16_t* fb, int w, int cx, int y, const char* t, uint16_t c, int s) {
  drawText(fb, w, cx - textWidth(t, s) / 2, y, t, c, s);
}

static void button(uint16_t* fb, int w, int x, int y, int bw, int bh, const char* label, bool lit) {
  fillRect(fb, w, x, y, bw, bh, lit ? C_ACTIVE : C_BUTTON);
  drawTextCentred(fb, w, x + bw / 2, y + (bh - 7) / 2, label, lit ? C_DARK : C_TEXT, 1);
}

static uint16_t buttonBg(const Ui* ui, int region, bool lit) {
  return ui->pressFlash && ui->flashButton == region ? C_FLASH : lit ? C_ACTIVE : C_BUTTON;
}

static void drawToolStrip(Ui* ui, uint16_t* fb, int w) {
  const int x0 = toolStripX(ui), cx = x0 + STRIP_W / 2;
  bool dots = ui->dotsSticky;
  uint16_t fg = dots ? C_DARK : C_TEXT;
  fillRect(fb, w, x0 + 2, BTN_Y0 + 2, STRIP_W - 4, BTN_H - 4, buttonBg(ui, R_DOTS, dots));
  if(dots) for(int i = 0; i < 4; i++) fillRect(fb, w, cx - 9 + i * 5, BTN_Y0 + 18, 3, 3, fg);
  else fillRect(fb, w, cx - 9, BTN_Y0 + 18, 18, 3, fg);
  drawTextCentred(fb, w, cx, BTN_Y0 + 34, dots ? "DOTS" : "LINES", fg, 1);
  drawTextCentred(fb, w, cx, BTN_Y0 + 48, "L/R", dots ? C_DARK : C_TEXT_OFF, 1);
  fillRect(fb, w, x0 + 2, BTN_Y1 + 2, STRIP_W - 4, BTN_H - 4, buttonBg(ui, R_ZOOM, false));
  frameRect(fb, w, cx - 6, BTN_Y1 + 12, 10, 10, C_TEXT);  // magnifier
  fillRect(fb, w, cx + 3, BTN_Y1 + 21, 2, 2, C_TEXT);
  fillRect(fb, w, cx + 5, BTN_Y1 + 23, 2, 2, C_TEXT);
  drawTextCentred(fb, w, cx, BTN_Y1 + 34, "ZOOM", C_TEXT, 1);
  char z[8];
  snprintf(z, sizeof(z), "%dX", ui->zoom);
  drawTextCentred(fb, w, cx, BTN_Y1 + 48, z, C_TEXT, 1);
}

static void drawFileStrip(Ui* ui, Runtime* rt, uint16_t* fb, int w) {
  const int x0 = fileStripX(ui), cx = x0 + STRIP_W / 2, y = BTN_Y0;
  bool song = inComposer(rt) || ui->songState != UI_SONG_IDLE;
  bool rec = ui->songState != UI_SONG_IDLE;
  uint16_t bg = ui->pressFlash && ui->flashButton == R_SAVE ? C_FLASH : rec ? C_REC : ui->saving ? C_ACTIVE : C_BUTTON;
  uint16_t fg = ui->saving && !rec ? C_DARK : C_TEXT;
  fillRect(fb, w, x0 + 2, y + 2, STRIP_W - 4, BTN_H - 4, bg);
  if(rec) {
    fillRect(fb, w, cx - 4, y + 14, 9, 9, fg);  // stop square
    drawTextCentred(fb, w, cx, y + 36, "REC", fg, 1);
    drawTextCentred(fb, w, cx, y + 48, "STOP", fg, 1);
  } else if(song) {
    fillRect(fb, w, cx - 5, y + 20, 6, 5, fg);  // a note
    fillRect(fb, w, cx, y + 10, 2, 13, fg);
    fillRect(fb, w, cx + 2, y + 10, 4, 2, fg);
    drawTextCentred(fb, w, cx, y + 36, "SAVE", fg, 1);
    drawTextCentred(fb, w, cx, y + 48, ui->saving ? "..." : "SONG", fg, 1);
  } else {
    // a small photo icon: a frame with a sun and two hills
    frameRect(fb, w, cx - 9, y + 12, 18, 14, fg);
    fillRect(fb, w, cx + 3, y + 15, 3, 3, fg);
    for(int i = 0; i < 7; i++) fillRect(fb, w, cx - 8 + i, y + 24 - (i < 4 ? i : 6 - i), 1, 1 + (i < 4 ? i : 6 - i), fg);
    for(int i = 0; i < 9; i++) fillRect(fb, w, cx - 2 + i, y + 24 - (i < 5 ? i / 2 : (8 - i) / 2), 1, 1 + (i < 5 ? i / 2 : (8 - i) / 2), fg);
    drawTextCentred(fb, w, cx, y + 36, "SAVE", fg, 1);
    drawTextCentred(fb, w, cx, y + 48, ui->saving ? "..." : "PHOTO", fg, 1);
  }
  // SLOT
  fillRect(fb, w, x0 + 2, BTN_Y1 + 2, STRIP_W - 4, BTN_H - 4, buttonBg(ui, R_SLOT, false));
  for(int i = 0; i < 3; i++) frameRect(fb, w, cx - 8, BTN_Y1 + 10 + i * 5, 16, 4, C_TEXT);  // stacked slots
  drawTextCentred(fb, w, cx, BTN_Y1 + 34, "SAVE", C_TEXT, 1);
  drawTextCentred(fb, w, cx, BTN_Y1 + 48, "STATE", C_TEXT, 1);
}

static void drawThumb(uint16_t* fb, int w, int x, int y, const SlotInfo* s) {
  frameRect(fb, w, x - 1, y - 1, THUMB_W + 2, THUMB_H + 2, C_TEXT_OFF);
  if(!s->hasThumb) { fillRect(fb, w, x, y, THUMB_W, THUMB_H, C_DARK); return; }
  for(int i = 0; i < THUMB_W; i++)
    for(int j = 0; j < THUMB_H; j++) fb[(x + i) * 240 + (239 - (y + j))] = s->thumb[j * THUMB_W + i];
}

static void drawModal(Ui* ui, uint16_t* fb, int w) {
  fillRect(fb, w, UI_GAME_X, UI_GAME_Y, 256, 224, C_PANEL);
  frameRect(fb, w, UI_GAME_X, UI_GAME_Y, 256, 224, C_TEXT_OFF);
  char buf[48];
  switch(ui->modal) {
    case UI_MODAL_MENU:
      drawTextCentred(fb, w, 160, 18, "MENU", C_ACTIVE, 2);
      for(int i = 0; i < 5; i++) button(fb, w, M_X, M_Y0 + i * M_STEP, M_W, M_H, menuItems[i], false);
      drawTextCentred(fb, w, 160, 214, "START: BACK TO THE GAME", C_TEXT_OFF, 1);
      break;
    case UI_MODAL_SLOTS:
      drawText(fb, w, 40, 14, "SAVE STATES", C_ACTIVE, 1);
      button(fb, w, 230, 10, 54, 16, "CLOSE", false);
      for(int i = 0; i < STORE_SLOTS; i++) {
        int y = SLOT_Y0 + i * SLOT_STEP;
        const SlotInfo* si = &ui->slots[i];
        fillRect(fb, w, 36, y, 248, SLOT_STEP - 2, RGB(44, 44, 58));
        drawThumb(fb, w, 40, y + 1, si);
        snprintf(buf, sizeof(buf), "STATE %d", i + 1);
        drawText(fb, w, 88, y + 8, buf, C_TEXT, 1);
        // date as "11-27 10:30" (fits beside the buttons)
        drawText(fb, w, 88, y + 22, si->used ? (si->date[0] ? si->date + 5 : "SAVED") : "EMPTY", C_TEXT_OFF, 1);
        button(fb, w, SLOT_SAVE_X, y + 6, SLOT_BTN_W - 4, 24, "SAVE", false);
        if(si->used) button(fb, w, SLOT_LOAD_X, y + 6, SLOT_BTN_W - 4, 24, "LOAD", true);
        else {
          fillRect(fb, w, SLOT_LOAD_X, y + 6, SLOT_BTN_W - 4, 24, C_PANEL);
          drawTextCentred(fb, w, SLOT_LOAD_X + (SLOT_BTN_W - 4) / 2, y + 15, "LOAD", C_TEXT_OFF, 1);
        }
      }
      break;
    case UI_MODAL_CONFIRM:
      snprintf(buf, sizeof(buf), "LOAD STATE %d?", ui->confirmSlot);
      drawTextCentred(fb, w, 160, 50, buf, C_ACTIVE, 2);
      drawTextCentred(fb, w, 160, 86, "THE GAME CONTINUES FROM THAT MOMENT.", C_TEXT, 1);
      drawTextCentred(fb, w, 160, 100, "WHAT YOU DID SINCE THEN", C_TEXT, 1);
      drawTextCentred(fb, w, 160, 112, "WILL BE LOST.", C_TEXT, 1);
      button(fb, w, 64, 160, 88, 28, "LOAD", true);
      button(fb, w, 168, 160, 88, 28, "CANCEL", false);
      break;
    case UI_MODAL_SETTINGS: {
      Settings* s = ui->settings;
      drawTextCentred(fb, w, 160, 16, "SETTINGS", C_ACTIVE, 2);
      const char* labels[SET_ROWS] = { "STROKES", "ZOOM", "VOLUME", "HAND", "FPS ON TOP" };
      for(int i = 0; i < SET_ROWS; i++) {
        int y = SET_Y0 + i * SET_STEP;
        fillRect(fb, w, 40, y, 240, SET_STEP - 4, C_BUTTON);
        drawText(fb, w, 48, y + 9, labels[i], C_TEXT_OFF, 1);
        switch(i) {
          case 0: snprintf(buf, sizeof(buf), "%s", s->dotsDefault ? "DOTS" : "LINES"); break;
          case 1: snprintf(buf, sizeof(buf), "%dX", s->zoom); break;
          case 2: snprintf(buf, sizeof(buf), "-  %3d%%  +", s->volume); break;
          case 3: snprintf(buf, sizeof(buf), "%s", s->leftHanded ? "LEFT" : "RIGHT"); break;
          case 4: snprintf(buf, sizeof(buf), "%s", s->showFps ? "ON" : "OFF"); break;
        }
        drawText(fb, w, 272 - textWidth(buf, 1), y + 9, buf, C_TEXT, 1);
      }
      drawTextCentred(fb, w, 160, 182, "TAP A ROW TO CHANGE IT", C_TEXT_OFF, 1);
      button(fb, w, M_X, OK_Y, M_W, M_H, "DONE", false);
      break;
    }
    case UI_MODAL_ABOUT:
      drawTextCentred(fb, w, 160, 16, "ABOUT", C_ACTIVE, 2);
      for(int i = 0; i < 12; i++) if(ui->about[i][0]) drawText(fb, w, 40, 38 + i * 12, ui->about[i], i == 0 ? C_ACTIVE : C_TEXT, 1);
      button(fb, w, M_X, OK_Y, M_W, M_H, "CLOSE", false);
      break;
  }
}

void ui_drawBottom(Ui* ui, Runtime* rt, uint16_t* fb) {
  const int w = UI_BOT_W;
  fillRect(fb, w, 0, 0, STRIP_W, UI_H, C_BG);
  fillRect(fb, w, UI_BOT_W - STRIP_W, 0, STRIP_W, UI_H, C_BG);
  drawToolStrip(ui, fb, w);
  drawFileStrip(ui, rt, fb, w);
  if(ui->modal != UI_MODAL_NONE) drawModal(ui, fb, w);
}

static void swatch(uint16_t* fb, int w, int x, int y, int size, int idx) {
  frameRect(fb, w, x - 1, y - 1, size + 2, size + 2, C_TEXT);
  fillRect(fb, w, x, y, size, size, idx >= 0 && idx <= 14 ? barColours[idx] : C_BG);
}

void ui_drawTop(Ui* ui, Runtime* rt, uint16_t* fb, const uint16_t* frame, const char* status) {
  const int w = UI_TOP_W;
  // magnified view, 240x240, centred on the cursor (plus the C-stick offset)
  int z = ui->zoom, n = 240 / z;
  int cx = ui->cursorX + ui->panX, cy = ui->cursorY + ui->panY;
  int sx0 = cx - n / 2, sy0 = cy - n / 2;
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
  if(mx >= 0 && mx < 240 && my >= 0 && my < 240) {
    frameRect(fb, w, mx - 1, my - 1, z + 2, z + 2, RGB(255, 255, 255));
    frameRect(fb, w, mx - 2, my - 2, z + 4, z + 4, C_DARK);
  }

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
  char buf[24];
  snprintf(buf, sizeof(buf), "%dX", z);
  drawText(fb, w, px + 10, y, "ZOOM", C_TEXT_OFF, 1);
  drawText(fb, w, px + 60, y, buf, C_TEXT, 1);
  y += 18;
  if(ui->messageFrames) drawText(fb, w, px + 10, y, ui->message, C_ACTIVE, 1);
  y = 158;
  drawText(fb, w, px + 10, y, "L/R: SWAP LINES/DOTS", C_TEXT_OFF, 1);
  drawText(fb, w, px + 10, y + 11, "ZL/ZR: UNDO", C_TEXT_OFF, 1);
  drawText(fb, w, px + 10, y + 22, "PAD/ABXY+TOUCH: RIGHT", C_TEXT_OFF, 1);
  drawText(fb, w, px + 10, y + 33, "STICKS: LOOK AROUND", C_TEXT_OFF, 1);
  drawText(fb, w, px + 10, y + 44, "START: MENU", C_TEXT_OFF, 1);
  if(status && ui->settings->showFps) drawText(fb, w, px + 10, 226, status, C_TEXT_OFF, 1);
}
