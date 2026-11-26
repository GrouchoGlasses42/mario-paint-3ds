#include "movie.h"

#include <string.h>

static const char kMagic[4] = { 'M', 'P', 'M', '1' };

static void putFrame(FILE* f, const MovieFrame* fr) {
  uint8_t b[8] = {
    fr->dx & 0xff, (fr->dx >> 8) & 0xff, fr->dy & 0xff, (fr->dy >> 8) & 0xff,
    fr->buttons, 0, fr->pad & 0xff, fr->pad >> 8,
  };
  fwrite(b, 1, 8, f);
}

static bool getFrame(FILE* f, MovieFrame* fr) {
  uint8_t b[8];
  if(fread(b, 1, 8, f) != 8) return false;
  fr->dx = (int16_t) (b[0] | (b[1] << 8));
  fr->dy = (int16_t) (b[2] | (b[3] << 8));
  fr->buttons = b[4];
  fr->reserved = 0;
  fr->pad = b[6] | (b[7] << 8);
  return true;
}

bool movie_openWrite(Movie* m, const char* path) {
  memset(m, 0, sizeof(*m));
  m->f = fopen(path, "wb");
  if(!m->f) return false;
  m->writing = true;
  fwrite(kMagic, 1, 4, m->f);
  return true;
}

bool movie_openRead(Movie* m, const char* path) {
  memset(m, 0, sizeof(*m));
  m->f = fopen(path, "rb");
  if(!m->f) return false;
  char magic[4];
  if(fread(magic, 1, 4, m->f) != 4 || memcmp(magic, kMagic, 4)) {
    fclose(m->f);
    m->f = NULL;
    return false;
  }
  return true;
}

bool movie_next(Movie* m, MovieFrame* fr) {
  if(!m->f || m->writing) return false;
  if(!getFrame(m->f, fr)) return false;
  m->frames++;
  return true;
}

void movie_write(Movie* m, const MovieFrame* fr) {
  if(!m->f || !m->writing) return;
  putFrame(m->f, fr);
  m->frames++;
}

void movie_close(Movie* m) {
  if(m->f) fclose(m->f);
  m->f = NULL;
}
