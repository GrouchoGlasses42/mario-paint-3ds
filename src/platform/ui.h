// 3DS interface around the game picture (platform independent, so the desktop
// build can drive and screenshot it).
//
// Bottom screen (320x240): the SNES picture at 1:1 in the middle (32, 8).
// Left strip: LINES/DOTS (stroke style; L/R inverts it while held) and ZOOM
// (top-screen magnification). Right strip: SAVE PHOTO saves the picture as a
// photo; in the music composer it is SAVE SONG, which plays the song from the
// start (with the game's PLAY button) and records it as a WAV file. The rest
// of the strips belongs to the game: touches there reach the picture edge.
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
enum { UI_SONG_IDLE, UI_SONG_STARTING, UI_SONG_RECORDING, UI_SONG_TAIL };

typedef struct Ui {
  bool wasDown;
  int region;          // of the current touch: game, save button
  bool dotsSticky;     // LINES/DOTS button
  bool dotted;         // stroke style this frame (button, L/R)
  int colour, prevColour;  // palette indices, -1 = unknown
  int cursorX, cursorY;
  int zoom;
  // SAVE: called with the newest picture (3DS bottom layout); the frontend
  // reports the outcome with ui_message
  void (*save)(void* ctx, const uint16_t* frame);
  void* saveCtx;
  bool saving;         // set by the frontend while a save is in progress
  // SAVE SONG: while `recordSong` is set, the frontend appends each frame's
  // sound output to the recording; when `songDone` is set it writes the WAV
  // file (and clears the flag)
  int songState, songFrames;
  bool recordSong, songDone;
  // clicks injected on game buttons (PLAY/STOP)
  UiClick macro[24];
  int macroLen, macroPos;
  int pressFlash, flashButton;
  char message[40];
  int messageFrames;
} Ui;

void ui_init(Ui* ui);
// One frame: route the stylus (bottom-screen coordinates) to the SAVE button
// or the game, and feed the game its input for this frame (rt_setInput).
// `frame` is the newest picture (3DS bottom layout, see render.h); may be NULL.
void ui_frame(Ui* ui, Runtime* rt, bool touching, int x, int y, unsigned keys, const uint16_t* frame);
// Show a short message on the top screen for `frames` frames.
void ui_message(Ui* ui, const char* text, int frames);
// Draw the side strips into a bottom framebuffer (the picture columns are not
// touched).
void ui_drawBottom(Ui* ui, Runtime* rt, uint16_t* fb);
// Draw the top screen. `status` is a short line (fps etc.), may be NULL.
void ui_drawTop(Ui* ui, Runtime* rt, uint16_t* fb, const uint16_t* frame, const char* status);

#endif
