// Input recordings: one entry per frame, replayed identically into every
// instance (reference, hybrid, 3DS) so runs can be compared.
//
// Mouse input is stored as SNES Mouse motion plus buttons, i.e. what the
// hardware mouse reports. (Absolute stylus input arrives once the game's
// cursor routine is ported.)
#ifndef MOVIE_H
#define MOVIE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct MovieFrame {
  int16_t dx, dy;      // SNES Mouse motion this frame
  uint8_t buttons;     // bit0 = left, bit1 = right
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
