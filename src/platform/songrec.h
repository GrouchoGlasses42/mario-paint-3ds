// Song recordings: 16-bit stereo samples collected frame by frame (saved as
// MP3 files, see mp3.h).
#ifndef PLATFORM_SONGREC_H
#define PLATFORM_SONGREC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct SongRec {
  int16_t* data;   // interleaved L, R
  size_t frames;   // sample frames (L+R pairs)
  size_t cap;
  bool oom;        // ran out of memory (the recording stops growing)
} SongRec;

void songrec_append(SongRec* r, const int16_t* stereo, int frames);
void songrec_free(SongRec* r);

#endif
