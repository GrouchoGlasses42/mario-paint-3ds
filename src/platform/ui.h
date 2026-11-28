// 3DS interface around the game picture (platform independent, so the desktop
// build can drive and screenshot it).
//
// Bottom screen (320x240): the SNES picture at 1:1 in the middle (32, 8).
// Tool strip (left; right when left-handed): LINES/DOTS (stroke style; L/R
// swaps it while held) and ZOOM (top-screen magnification). File strip:
// SAVE PHOTO (SAVE SONG in the music composer: plays the song from the start
// and records it) and STATES (save states: the whole game saved to one of
// five slots and loaded back exactly, like an emulator's). The rest of the strips belongs to
// the game: touches there reach the picture edge.
//
// Keys: ZL or ZR = undo (also the right button: the game's hidden
// right-click mode is on, see rt_setRightClickMode), C-stick or Circle Pad = look
// around in the magnified view, START = menu (save slots, settings, about,
// quit), B = back in menus.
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
#include "store.h"

#define UI_BOT_W 320
#define UI_TOP_W 400
#define UI_H 240
#define UI_GAME_X 32
#define UI_GAME_Y 8

// held keys
enum {
  UI_KEY_DOTTED = 1,   // L/R
  UI_KEY_RIGHT = 2,    // D-pad/ABXY: touches are right clicks
  UI_KEY_START = 4,
  UI_KEY_B = 8,
  UI_KEY_ZL = 16,
  UI_KEY_ZR = 32,
};

typedef struct UiInput {
  bool touching;
  int x, y;            // bottom-screen coordinates
  unsigned keys;       // UI_KEY_*
  int cstickX, cstickY;  // -156..156 (0 = centre)
  int circleX, circleY;  // Circle Pad, same range
} UiInput;

typedef struct UiClick { uint8_t x, y, left; } UiClick;
enum { UI_SONG_IDLE, UI_SONG_STARTING, UI_SONG_RECORDING, UI_SONG_TAIL };
enum { UI_MODAL_NONE, UI_MODAL_MENU, UI_MODAL_SLOTS, UI_MODAL_CONFIRM, UI_MODAL_SETTINGS, UI_MODAL_ABOUT };
// what the frontend has to do (ui->action, reset by the frontend; actionSlot
// for the states)
enum { UI_ACT_NONE, UI_ACT_QUIT, UI_ACT_LOAD_STATE, UI_ACT_SETTINGS, UI_ACT_SAVE_STATE };

typedef struct Ui {
  Settings* settings;  // owned by the frontend
  bool wasDown;
  int region;          // of the current touch
  unsigned prevKeys;
  bool dotsSticky;     // LINES/DOTS button
  bool dotted;         // stroke style this frame (button, L/R)
  int colour, prevColour;  // palette indices, -1 = unknown
  bool toolBar;        // the game's main tool bar is on screen
  int cursorX, cursorY;
  int liftFrames;      // frames the stylus has been off the game since the last touch there
  int settleFrames;    // a new touch: frames left before the button is pressed
  int panX, panY;      // C-stick offset of the magnified view
  int zoom;
  // SAVE: called with the newest picture (3DS bottom layout); the frontend
  // reports the outcome with ui_message
  void (*save)(void* ctx, const uint16_t* frame);
  void* saveCtx;
  bool saving;         // set by the frontend while a save is in progress
  // SAVE SONG: while `recordSong` is set, the frontend appends each frame's
  // sound output to the recording; when `songDone` is set it writes the file
  // (and clears the flag)
  int songState, songFrames;
  bool recordSong, songDone;
  // clicks injected on game buttons
  UiClick macro[24];
  int macroLen, macroPos;
  // menus
  int modal;
  int confirmSlot;
  SlotInfo slots[STORE_SLOTS];  // filled by onOpenSlots
  void (*onOpenSlots)(void* ctx);
  char about[12][40];  // About screen lines, filled by the frontend
  int action, actionSlot;
  int pressFlash, flashButton;
  char message[40];
  int messageFrames;
} Ui;

void ui_init(Ui* ui, Settings* settings);
// The About screen's lines (`platform` is appended to the title line).
void ui_fillAbout(Ui* ui, const char* platform, uint32_t romCrc, int routines, const char* built);
// One frame: route the stylus and keys to the buttons, menus or the game, and
// feed the game its input for this frame (rt_setInput). `frame` is the newest
// picture (3DS bottom layout, see render.h); may be NULL.
void ui_frame(Ui* ui, Runtime* rt, const UiInput* in, const uint16_t* frame);
// A menu is open: the game is paused (the frontend does not run frames).
static inline bool ui_paused(const Ui* ui) { return ui->modal != UI_MODAL_NONE; }
// Show a short message on the top screen for `frames` frames.
void ui_message(Ui* ui, const char* text, int frames);
// Draw the side strips (and an open menu, over the picture) into a bottom
// framebuffer.
void ui_drawBottom(Ui* ui, Runtime* rt, uint16_t* fb);
// Draw the top screen. `status` is a short line (fps etc.), may be NULL.
void ui_drawTop(Ui* ui, Runtime* rt, uint16_t* fb, const uint16_t* frame, const char* status);

#endif
