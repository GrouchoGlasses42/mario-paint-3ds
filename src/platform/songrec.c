// Song recordings, see songrec.h.
#include <stdlib.h>
#include <string.h>

#include "songrec.h"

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
