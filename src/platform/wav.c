// Song recordings as WAV files, see wav.h.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "wav.h"

void songrec_append(SongRec* r, const int16_t* stereo, int frames) {
  if(r->oom || frames <= 0) return;
  if(r->frames + frames > r->cap) {
    size_t cap = r->cap ? r->cap + r->cap / 2 : 32000 * 30;  // start with 30 s
    while(cap < r->frames + frames) cap += 32000 * 10;
    int16_t* nd = realloc(r->data, cap * 2 * sizeof(int16_t));
    if(!nd) { r->oom = true; return; }
    r->data = nd;
    r->cap = cap;
  }
  memcpy(r->data + r->frames * 2, stereo, (size_t) frames * 2 * sizeof(int16_t));
  r->frames += frames;
}

void songrec_free(SongRec* r) {
  free(r->data);
  memset(r, 0, sizeof(*r));
}

static int nextNumber(const char* dir) {
  int best = 0;
  DIR* d = opendir(dir);
  if(!d) return 1;
  struct dirent* e;
  while((e = readdir(d))) {
    int n;
    char ext[8];
    if(sscanf(e->d_name, "SONG_%4d.%3s", &n, ext) == 2 && n > best) best = n;
  }
  closedir(d);
  return best + 1;
}

static void le32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void le16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }

bool wav_saveSong(const char* dir, const SongRec* r, int rate, char* name, int nameLen) {
  if(!r->frames) return false;
  mkdir(dir, 0777);
  int n = nextNumber(dir);
  if(n > 9999) return false;
  char path[300];
  snprintf(path, sizeof(path), "%s/SONG_%04d.WAV", dir, n);
  FILE* f = fopen(path, "wb");
  if(!f) return false;
  uint32_t bytes = (uint32_t) (r->frames * 4);
  uint8_t h[44];
  memcpy(h, "RIFF", 4); le32(h + 4, 36 + bytes); memcpy(h + 8, "WAVEfmt ", 8);
  le32(h + 16, 16); le16(h + 20, 1); le16(h + 22, 2); le32(h + 24, rate); le32(h + 28, rate * 4);
  le16(h + 32, 4); le16(h + 34, 16); memcpy(h + 36, "data", 4); le32(h + 40, bytes);
  bool ok = fwrite(h, 1, 44, f) == 44;
  // samples are little endian on both the 3DS and the desktop
  ok = ok && fwrite(r->data, 4, r->frames, f) == r->frames;
  ok = (fclose(f) == 0) && ok;
  if(ok && name) snprintf(name, nameLen, "SONG_%04d.WAV", n);
  return ok;
}
