// Song recordings as MP3 files, see mp3.h.
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "mp3.h"
#include "layer3.h"

// ID3v2.3 tag with text frames (ISO-8859-1)
static void id3Frame(uint8_t* t, int* n, const char* id, const char* text) {
  int len = (int) strlen(text) + 1;  // encoding byte + text
  memcpy(t + *n, id, 4);
  t[*n + 4] = len >> 24; t[*n + 5] = len >> 16; t[*n + 6] = len >> 8; t[*n + 7] = len;
  t[*n + 8] = t[*n + 9] = 0;
  t[*n + 10] = 0;  // ISO-8859-1
  memcpy(t + *n + 11, text, len - 1);
  *n += 10 + len;
}

static void writeId3(FILE* f, int number) {
  uint8_t t[256];
  char title[32];
  snprintf(title, sizeof(title), "Song %04d", number);
  int n = 10;
  id3Frame(t, &n, "TIT2", title);
  id3Frame(t, &n, "TALB", "Mario Paint");
  int size = n - 10;  // syncsafe
  memcpy(t, "ID3\x03\x00\x00", 6);
  t[6] = (size >> 21) & 0x7f; t[7] = (size >> 14) & 0x7f; t[8] = (size >> 7) & 0x7f; t[9] = size & 0x7f;
  fwrite(t, 1, n, f);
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

bool mp3_saveSong(const char* dir, const SongRec* r, int rate, char* name, int nameLen, volatile float* progress) {
  if(!r->frames || shine_check_config(rate, 160) < 0) return false;
  mkdir(dir, 0777);
  int number = nextNumber(dir);
  if(number > 9999) return false;
  char path[300];
  snprintf(path, sizeof(path), "%s/SONG_%04d.MP3", dir, number);
  shine_config_t cfg;
  memset(&cfg, 0, sizeof(cfg));
  shine_set_config_mpeg_defaults(&cfg.mpeg);
  cfg.wave.channels = 2;
  cfg.wave.samplerate = rate;
  cfg.mpeg.mode = SHINE_STEREO;
  cfg.mpeg.bitrate = 160;
  shine_t enc = shine_initialise(&cfg);
  if(!enc) return false;
  FILE* f = fopen(path, "wb");
  if(!f) { shine_close(enc); return false; }
  writeId3(f, number);
  int per = shine_samples_per_pass(enc);
  static int16_t chunk[SHINE_MAX_SAMPLES * 2];
  bool ok = true;
  for(size_t pos = 0; pos < r->frames && ok; pos += per) {
    size_t n = r->frames - pos < (size_t) per ? r->frames - pos : (size_t) per;
    memcpy(chunk, r->data + pos * 2, n * 2 * sizeof(int16_t));
    if(n < (size_t) per) memset(chunk + n * 2, 0, (per - n) * 2 * sizeof(int16_t));  // last pass: pad with silence
    int written = 0;
    unsigned char* out = shine_encode_buffer_interleaved(enc, chunk, &written);
    if(written > 0) ok = fwrite(out, 1, written, f) == (size_t) written;
    if(progress) *progress = (float) (pos + n) / r->frames;
  }
  int written = 0;
  unsigned char* out = shine_flush(enc, &written);
  if(ok && written > 0) ok = fwrite(out, 1, written, f) == (size_t) written;
  shine_close(enc);
  ok = (fclose(f) == 0) && ok;
  if(!ok) remove(path);  // no half-written song
  if(ok && name) snprintf(name, nameLen, "SONG_%04d.MP3", number);
  return ok;
}
