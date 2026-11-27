// Song recordings: 16-bit stereo samples collected frame by frame, saved as
// WAV files (next free SONG_####.WAV in a folder).
#ifndef PLATFORM_WAV_H
#define PLATFORM_WAV_H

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
// Write dir/SONG_####.WAV (creating dir). On success the file name is
// written to name.
bool wav_saveSong(const char* dir, const SongRec* r, int rate, char* name, int nameLen);

#endif
