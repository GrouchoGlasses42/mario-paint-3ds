// Input recordings: one entry per frame, replayed identically into every
// instance (reference, hybrid, 3DS) so runs can be compared.
//
// Mouse input is stored either as SNES Mouse motion plus buttons (what the
// hardware mouse reports) or, for touch input, as an absolute cursor position
// written to the game's cursor variables at the frame boundary.
#ifndef MOVIE_H
#define MOVIE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

enum {
  MOVIE_ABSOLUTE = 0x80,  // buttons flag: dx/dy hold an absolute cursor position
  MOVIE_UIRAW = 0x40,     // with MOVIE_ABSOLUTE: dx/dy are 3DS bottom-screen coordinates (UI tests)
};

typedef struct MovieFrame {
  int16_t dx, dy;      // SNES Mouse motion this frame, or absolute position (MOVIE_ABSOLUTE)
  uint8_t buttons;     // bit0 = left, bit1 = right, bit7 = MOVIE_ABSOLUTE
  uint8_t reserved;
  uint16_t pad;        // port 2 joypad, LakeSnes button order (bit n = button n)
} MovieFrame;

typedef struct Movie {
  FILE* f;
  bool writing;
  uint32_t frames;
} Movie;

bool movie_openWrite(Movie* m, const char* path);
bool movie_openRead(Movie* m, const char* path);
bool movie_next(Movie* m, MovieFrame* fr); // false at end of file
void movie_write(Movie* m, const MovieFrame* fr);
void movie_close(Movie* m);

#endif
