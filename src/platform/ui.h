// 3DS interface around the game picture (platform independent, so the desktop
// build can drive and screenshot it).
//
// Bottom screen (320x240): the SNES picture at 1:1 in the middle (32, 8), and
// touch buttons in the 32-pixel strips on each side:
//   left:  UNDO, ERASE/DRAW (eraser <-> last tool), SIZE (pencil/brush size),
//          LINES/DOTS (stroke style)
//   right: PICK (colour picker: tap the canvas), PREV (previous colour),
//          ZOOM (top-screen magnification), R-BTN (next touch = right button)
// Buttons act by clicking the game's own icons, so they behave exactly like
// the originals.
//
// Top screen (400x240): a magnified view around the cursor, and a panel with
// the current tool, colours, stroke style and status.
//
// Framebuffers use the 3DS layout: column-major, 240 pixels per column, from
// the bottom of the screen to the top (pixel (x, y) at x * 240 + 239 - y).
#ifndef PLATFORM_UI_H
#define PLATFORM_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "rt.h"

#define UI_BOT_W 320
#define UI_TOP_W 400
#define UI_H 240
#define UI_GAME_X 32
#define UI_GAME_Y 8

enum { UI_KEY_DOTTED = 1, UI_KEY_RIGHT = 2 };  // held keys (3DS: L/R, D-pad/ABXY)

typedef struct UiClick { uint8_t x, y, left; } UiClick;

typedef struct Ui {
  // stylus routing
  bool wasDown;
  int region;          // of the current touch: UI_R_*
  // injected clicks on game icons
  UiClick macro[16];
  int macroLen, macroPos;
  // options
  bool dotsSticky;     // LINES/DOTS button
  bool dotted;         // effective stroke style this frame (button, L/R)
  bool picking;        // colour picker armed
  bool barVisible;     // the game's colour bar is on screen
  bool toolBar;        // the game's main tool bar is on screen
  bool rightOnce;      // next touch is a right click
  int zoom;            // top-screen magnification
  // game state followed
  int lastTool;        // last drawing tool (for the eraser toggle)
  int colour, prevColour;  // palette indices, -1 = unknown
  int cursorX, cursorY;
  int flash[8];        // button press feedback (frames left)
} Ui;

void ui_init(Ui* ui);
// One frame: route the stylus (bottom-screen coordinates) to the buttons or
// the game, and feed the game its input for this frame (rt_setInput).
// `frame` is the newest picture (3DS bottom layout, see render.h), used by the
// colour picker; may be NULL.
void ui_frame(Ui* ui, Runtime* rt, bool touching, int x, int y, unsigned keys, const uint16_t* frame);
// Draw the side strips into a bottom framebuffer (the picture columns are not
// touched).
void ui_drawBottom(Ui* ui, Runtime* rt, uint16_t* fb);
// Draw the top screen. `status` is a short line (fps etc.), may be NULL.
void ui_drawTop(Ui* ui, Runtime* rt, uint16_t* fb, const uint16_t* frame, const char* status);

#endif
