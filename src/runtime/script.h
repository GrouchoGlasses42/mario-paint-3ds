// Scripted input for headless exploration and test recordings.
//
// A script drives the mouse in closed loop: it reads the game's cursor
// position from WRAM each frame and emits SNES Mouse motion toward a target.
// The produced frames can be recorded (--record) and replayed anywhere.
//
// Commands, one per line ('#' starts a comment):
//   wait N            idle N frames
//   until F           idle until absolute frame F
//   move X Y          steer the cursor to (X, Y) in screen pixels
//   movesprite I X Y  steer to OAM sprite I's position + (X, Y), tracking it
//   press / release   hold / release the left button (rpress / rrelease: right)
//   click / rclick    press for 2 frames, release for 4
//   drag X Y          press, move, release
//   touch X Y         touch mode: place the cursor at (X, Y) directly (stays in touch mode)
//   tap X Y           touch, press, release
//   uitap X Y         tap at 3DS bottom-screen coordinates (desktop --ui: side buttons)
//   stroke X1 Y1 X2 Y2 N   touch at P1, press, move to P2 over N frames, release
//   pad BUTTONS N     hold port-2 joypad buttons (e.g. "start", "a+b") N frames
//   hold BUTTONS      keep buttons held while other commands run ("hold none" releases;
//                     desktop --ui: l/r = the 3DS L/R keys)
//   shot NAME         save a screenshot (handled by the frontend)
//   log TEXT          print TEXT with the frame number and cursor position
#ifndef SCRIPT_H
#define SCRIPT_H

#include <stdbool.h>

#include "movie.h"
#include "snes.h"

typedef struct Script Script;

Script* script_load(const char* path);
void script_free(Script* s);
// Produce this frame's input. Returns false when the script has finished.
// If a 'shot' command fires, *shotName is set (else NULL).
bool script_step(Script* s, Snes* snes, MovieFrame* out, const char** shotName);

#endif
