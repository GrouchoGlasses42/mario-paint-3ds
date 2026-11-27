// Song recordings as MP3 files (shine encoder, src/third_party/shine), for the
// 3DS Sound app.
#ifndef PLATFORM_MP3_H
#define PLATFORM_MP3_H

#include <stdbool.h>

#include "wav.h"

// Write dir/SONG_<number>.MP3 (creating dir; its parent must exist), 160 kbps
// stereo, with an ID3 tag (title "Song <number>", album "Mario Paint").
// `progress`, if set, receives the fraction encoded (0-1) as it goes.
bool mp3_saveSong(const char* dir, const SongRec* r, int rate, int number, volatile float* progress);

#endif
