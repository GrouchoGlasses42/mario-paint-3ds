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

static const uint8_t toolIconX[9] = { 47, 63, 79, 94, 111, 160, 174, 191, 135 };  // bottom bar, y = 210
#define ICON_Y 210
#define ERASER_ICON_X 191
#define UNDO_X_MAIN 216
#define UNDO_X_SHAPES 231
static inline int colourIconX(int i) { return 30 + 14 * i; }  // top bar, y = 13
#define COLOUR_ICON_Y 13
// the colour bar's 15 colours (fixed in the game), RGB565
#define C565(r, g, b) ((uint16_t) ((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
static const uint16_t barColours[15] = {
  C565(255, 0, 0), C565(255, 132, 0), C565(255, 255, 0), C565(0, 255, 0), C565(0, 132, 66),
  C565(0, 255, 255), C565(0, 0, 255), C565(198, 66, 33), C565(132, 99, 0), C565(255, 198, 132),
  C565(198, 0, 198), C565(0, 0, 0), C565(132, 132, 132), C565(198, 198, 198), C565(255, 255, 255),
};
static const char* toolNames[9] = { "PENCIL", "BRUSH M", "BRUSH L", "MARIO", "SPRAY", "FILL", "STAMP", "ERASER", "SHAPES" };

static int gameScreen(Runtime* rt) { return rt->snes->ram[G_SCREEN] | (rt->snes->ram[G_SCREEN + 1] << 8); }
static int gameTool(Runtime* rt) { return rt->snes->ram[G_TOOL]; }
static int gameColour(Runtime* rt) { return rt->snes->ram[G_COLOUR]; }
static bool gameEraser(Runtime* rt) { return rt->snes->ram[G_ERASER] != 0; }
static bool onCanvas(Runtime* rt) { return gameScreen(rt) == 0; }

// --- buttons ----------------------------------------------------------------
enum { B_UNDO, B_ERASE, B_SIZE, B_DOTS, B_PICK, B_PREV, B_ZOOM, B_RIGHT, B_COUNT };
enum { UI_R_NONE, UI_R_GAME, UI_R_BUTTON, UI_R_IGNORE };
#define STRIP_W 32
#define BUTTON_H 60

static int buttonAt(int x, int y) {
  if(y < 0 || y >= UI_H) return -1;
  int row = y / BUTTON_H;
  if(x >= 0 && x < STRIP_W) return row;                         // left strip: 0-3
  if(x >= UI_BOT_W - STRIP_W && x < UI_BOT_W) return 4 + row;   // right strip: 4-7
  return -1;
}

static bool buttonEnabled(Ui* ui, Runtime* rt, int b) {
  int screen = gameScreen(rt);
  bool tools = screen == 0 && ui->toolBar;
  switch(b) {
    case B_UNDO: return tools || screen == 1;
    case B_DOTS: case B_ZOOM: case B_RIGHT: return true;
    case B_PICK: return tools && ui->barVisible;
    case B_PREV: return tools && ui->barVisible && ui->prevColour >= 0;
    default: return tools;
  }
}

static void addClick(Ui* ui, int x, int y) {
  // as a script tap: place the cursor, press for 3 frames, release for 4;
  // then put the cursor back where it was
  static const uint8_t pattern[] = { 0, 0, 1, 1, 1, 0, 0, 0, 0 };
  int rx = ui->cursorX, ry = ui->cursorY;
  for(unsigned i = 0; i < sizeof(pattern) && ui->macroLen < 15; i++) {
    ui->macro[ui->macroLen++] = (UiClick) { (uint8_t) x, (uint8_t) y, pattern[i] };
  }
  ui->macro[ui->macroLen++] = (UiClick) { (uint8_t) rx, (uint8_t) ry, 0 };
}

static uint16_t frameAt(const uint16_t* frame, int x, int y) {
  return frame[x * 240 + (231 - y)];  // render.h RENDER_3DS_BOTTOM layout
}

// The main tool bar is on screen: its pink background at points spread along
// the bar, in every tool state (not on the title screen, for example, which
// is also screen 0). A majority is enough: the cursor may cover a point.
static bool toolBarVisible(const uint16_t* frame) {
  static const uint8_t pts[8][2] = { { 8, 202 }, { 8, 221 }, { 56, 221 }, { 120, 202 },
                                     { 136, 221 }, { 200, 202 }, { 232, 220 }, { 248, 203 } };
  if(!frame) return false;
  int hits = 0;
  for(int i = 0; i < 8; i++) hits += frameAt(frame, pts[i][0], pts[i][1]) == C565(255, 181, 255);
  return hits >= 6;
}

// The colour bar is on screen (some tools, e.g. the eraser, replace it with
// their own options, where clicking a "colour" would pick something else).
static bool colourBarVisible(const uint16_t* frame) {
  if(!frame) return false;
  for(int i = 0; i < 15; i++) if(frameAt(frame, 30 + 14 * i + 2, 15) != barColours[i]) return false;
  return true;
}

static void pickColour(Ui* ui, Runtime* rt, const uint16_t* frame, int gx, int gy) {
  if(!onCanvas(rt) || !colourBarVisible(frame)) return;
  uint16_t c = frameAt(frame, gx, gy);
  for(int i = 0; i < 15; i++) {
    if(barColours[i] == c) {
      if(i != gameColour(rt) || gameEraser(rt)) addClick(ui, colourIconX(i), COLOUR_ICON_Y);
      return;
    }
  }
}

static void pressButton(Ui* ui, Runtime* rt, int b) {
  if(b == B_PICK && ui->picking) { ui->picking = false; return; }  // disarm always works
  if(!buttonEnabled(ui, rt, b) || ui->macroLen) return;
  ui->flash[b] = 8;
  int tool = gameTool(rt);
  switch(b) {
    case B_UNDO:
      addClick(ui, gameScreen(rt) == 1 ? UNDO_X_SHAPES : UNDO_X_MAIN, ICON_Y);
      break;
    case B_ERASE:
      if(gameEraser(rt)) addClick(ui, toolIconX[ui->lastTool], ICON_Y);
      else addClick(ui, ERASER_ICON_X, ICON_Y);
      break;
    case B_SIZE:
      if(gameEraser(rt)) break;
      addClick(ui, toolIconX[tool <= 2 ? (tool + 1) % 3 : 0], ICON_Y);
      break;
    case B_DOTS: ui->dotsSticky = !ui->dotsSticky; break;
    case B_PICK: ui->picking = !ui->picking; break;
    case B_PREV:
      if(ui->prevColour >= 0) addClick(ui, colourIconX(ui->prevColour), COLOUR_ICON_Y);
      break;
    case B_ZOOM: ui->zoom = ui->zoom == 3 ? 4 : ui->zoom == 4 ? 6 : 3; break;
    case B_RIGHT: ui->rightOnce = !ui->rightOnce; break;
  }
}

void ui_init(Ui* ui) {
  memset(ui, 0, sizeof(*ui));
  ui->zoom = 4;
  ui->colour = ui->prevColour = -1;
  ui->cursorX = 128;
  ui->cursorY = 112;
}

static bool toolBarVisible(const uint16_t* frame);
static void followGame(Ui* ui, Runtime* rt, const uint16_t* frame) {
  ui->barVisible = onCanvas(rt) && colourBarVisible(frame);
  ui->toolBar = onCanvas(rt) && toolBarVisible(frame);
  if(!ui->barVisible) ui->picking = false;
  if(!onCanvas(rt) || gameEraser(rt)) return;
  int tool = gameTool(rt);
  if(tool <= 6) ui->lastTool = tool;
  int c = gameColour(rt);
  if(c <= 14 && c != ui->colour) {
    if(ui->colour >= 0) ui->prevColour = ui->colour;
    ui->colour = c;
  }
}

void ui_frame(Ui* ui, Runtime* rt, bool touching, int x, int y, unsigned keys, const uint16_t* frame) {
  followGame(ui, rt, frame);
  for(int i = 0; i < B_COUNT; i++) if(ui->flash[i]) ui->flash[i]--;
  bool dotted = ((keys & UI_KEY_DOTTED) != 0) != ui->dotsSticky;
  ui->dotted = dotted;
  rt_setStrokeMode(rt, dotted ? STROKE_DOTTED : STROKE_CONNECTED);
  int gx = x - UI_GAME_X, gy = y - UI_GAME_Y;

  bool down = touching && !ui->wasDown;
  ui->wasDown = touching;
  if(!touching) {
    if(ui->region == UI_R_GAME) ui->rightOnce = false;  // the right click was used
    ui->region = UI_R_NONE;
  }
  else if(down) {
    int b = buttonAt(x, y);
    if(b >= 0) {
      ui->region = UI_R_BUTTON;
      pressButton(ui, rt, b);
    } else if(ui->macroLen) {
      ui->region = UI_R_IGNORE;  // wait for the injected click to finish
    } else if(ui->picking) {
      ui->region = UI_R_IGNORE;
      ui->picking = false;
      pickColour(ui, rt, frame, gx < 0 ? 0 : gx > 255 ? 255 : gx, gy < 0 ? 0 : gy > 223 ? 223 : gy);
    } else {
      ui->region = UI_R_GAME;
    }
  }

  if(ui->macroLen) {
    UiClick k = ui->macro[ui->macroPos++];
    if(ui->macroPos >= ui->macroLen) ui->macroLen = ui->macroPos = 0;
    rt_setInput(rt, k.x, k.y, true, k.left, false, 0);
    ui->cursorX = k.x;
    ui->cursorY = k.y;
    return;
  }
  if(ui->region == UI_R_GAME) {
    bool right = ui->rightOnce || (keys & UI_KEY_RIGHT);
    gx = gx < 0 ? 0 : gx > 255 ? 255 : gx;
    gy = gy < 0 ? 0 : gy > 223 ? 223 : gy;
    rt_setInput(rt, gx, gy, true, !right, right, 0);
    ui->cursorX = gx;
    ui->cursorY = gy;
    return;
  }
  rt_setInput(rt, 0, 0, false, false, false, 0);
}

// --- drawing ----------------------------------------------------------------
#define RGB(r, g, b) ((uint16_t) ((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define C_BG RGB(24, 24, 32)
#define C_BUTTON RGB(56, 56, 72)
#define C_BUTTON_OFF RGB(36, 36, 44)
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

static bool paletteColour(int i, uint16_t* out) {
  if(i < 0 || i > 14) return false;
  *out = barColours[i];
  return true;
}

void ui_drawBottom(Ui* ui, Runtime* rt, uint16_t* fb) {
  const int w = UI_BOT_W;
  fillRect(fb, w, 0, 0, STRIP_W, UI_H, C_BG);
  fillRect(fb, w, UI_BOT_W - STRIP_W, 0, STRIP_W, UI_H, C_BG);
  int tool = gameTool(rt);
  for(int b = 0; b < B_COUNT; b++) {
    int x = b < 4 ? 0 : UI_BOT_W - STRIP_W, y = (b % 4) * BUTTON_H;
    bool on = buttonEnabled(ui, rt, b);
    bool active = (b == B_DOTS && ui->dotsSticky) || (b == B_PICK && ui->picking) || (b == B_RIGHT && ui->rightOnce);
    uint16_t bg = !on ? C_BUTTON_OFF : ui->flash[b] ? C_FLASH : active ? C_ACTIVE : C_BUTTON;
    uint16_t fg = !on ? C_TEXT_OFF : active ? C_DARK : C_TEXT;
    fillRect(fb, w, x + 2, y + 2, STRIP_W - 4, BUTTON_H - 4, bg);
    int cx = x + STRIP_W / 2;
    char sub[8] = "";
    const char* label = "";
    switch(b) {
      case B_UNDO: label = "UNDO"; break;
      case B_ERASE: label = gameEraser(rt) ? "DRAW" : "ERASE"; break;
      case B_SIZE: {
        label = "SIZE";
        // three dots, the current size filled
        for(int i = 0; i < 3; i++) {
          int r = i + 1, dx = cx - 10 + i * 9, dy = y + 40;
          uint16_t dc = (tool == i && !gameEraser(rt)) ? fg : (on ? C_TEXT_OFF : C_BUTTON_OFF);
          fillRect(fb, w, dx - r, dy - r, 2 * r + 1, 2 * r + 1, dc);
        }
        break;
      }
      case B_DOTS: label = ui->dotsSticky ? "DOTS" : "LINES"; break;
      case B_PICK: label = "PICK"; break;
      case B_PREV: label = "PREV"; break;
      case B_ZOOM: label = "ZOOM"; snprintf(sub, sizeof(sub), "%dX", ui->zoom); break;
      case B_RIGHT: label = "R-BTN"; break;
    }
    drawTextCentred(fb, w, cx, y + 18, label, fg, 1);
    if(sub[0]) drawTextCentred(fb, w, cx, y + 34, sub, fg, 1);
  }
}

// colour swatch from the picture (palette index), framed
static void swatch(uint16_t* fb, int w, int x, int y, int size, const uint16_t* frame, int idx) {
  uint16_t c;
  frameRect(fb, w, x - 1, y - 1, size + 2, size + 2, C_TEXT);
  (void) frame;
  if(paletteColour(idx, &c)) fillRect(fb, w, x, y, size, size, c);
  else fillRect(fb, w, x, y, size, size, C_BG);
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
      // z x z block; framebuffer columns run bottom to top
      for(int a = 0; a < z; a++) {
        uint16_t* col = fb + (i * z + a) * 240 + (239 - (j * z + z - 1));
        for(int b = 0; b < z; b++) col[b] = c;
      }
    }
  }
  // cursor pixel marker
  int mx = (ui->cursorX - sx0) * z, my = (ui->cursorY - sy0) * z;
  frameRect(fb, w, mx - 1, my - 1, z + 2, z + 2, RGB(255, 255, 255));
  frameRect(fb, w, mx - 2, my - 2, z + 4, z + 4, C_DARK);

  // panel
  const int px = 240, pw = UI_TOP_W - 240;
  fillRect(fb, w, px, 0, pw, UI_H, C_BG);
  drawTextCentred(fb, w, px + pw / 2, 8, "MARIO PAINT", C_ACTIVE, 2);
  int y = 36;
  bool canvas = onCanvas(rt);
  int tool = gameTool(rt);
  drawText(fb, w, px + 10, y, "TOOL", C_TEXT_OFF, 1);
  drawText(fb, w, px + 52, y - 4, canvas || gameScreen(rt) == 1 ? toolNames[tool <= 8 ? tool : 0] : "-", C_TEXT, 2);
  y += 28;
  drawText(fb, w, px + 10, y + 6, "COLOUR", C_TEXT_OFF, 1);
  swatch(fb, w, px + 60, y, 20, frame, ui->colour);
  drawText(fb, w, px + 90, y + 6, "PREV", C_TEXT_OFF, 1);
  swatch(fb, w, px + 120, y, 20, frame, ui->prevColour);
  y += 34;
  bool dotted = ui->dotted;
  drawText(fb, w, px + 10, y, "STROKES", C_TEXT_OFF, 1);
  drawText(fb, w, px + 60, y, dotted ? "DOTS" : "LINES", C_TEXT, 1);
  y += 14;
  char buf[48];
  snprintf(buf, sizeof(buf), "%dX", z);
  drawText(fb, w, px + 10, y, "ZOOM", C_TEXT_OFF, 1);
  drawText(fb, w, px + 60, y, buf, C_TEXT, 1);
  y += 14;
  if(ui->picking) drawText(fb, w, px + 10, y, "TAP A COLOUR", C_ACTIVE, 1);
  else if(ui->rightOnce) drawText(fb, w, px + 10, y, "NEXT TOUCH: RIGHT", C_ACTIVE, 1);
  // help
  y = 168;
  drawText(fb, w, px + 10, y, "HOLD L/R: DOTS", C_TEXT_OFF, 1);
  drawText(fb, w, px + 10, y + 11, "HOLD PAD/ABXY:", C_TEXT_OFF, 1);
  drawText(fb, w, px + 10, y + 22, "  RIGHT BUTTON", C_TEXT_OFF, 1);
  drawText(fb, w, px + 10, y + 33, "START+SELECT: QUIT", C_TEXT_OFF, 1);
  if(status) drawText(fb, w, px + 10, 226, status, C_TEXT_OFF, 1);
}
