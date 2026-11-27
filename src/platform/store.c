// Files the frontends keep, see store.h.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "store.h"

uint32_t store_crc32(const uint8_t* data, size_t len) {
  static uint32_t table[256];
  if(!table[1]) {
    for(uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for(int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
  }
  uint32_t c = 0xFFFFFFFFu;
  for(size_t i = 0; i < len; i++) c = table[(c ^ data[i]) & 0xff] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

static uint8_t* readOne(const char* path, size_t* size) {
  FILE* f = fopen(path, "rb");
  if(!f) return NULL;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t* buf = n > 0 ? malloc(n) : NULL;
  if(!buf || fread(buf, 1, n, f) != (size_t) n) { free(buf); fclose(f); return NULL; }
  fclose(f);
  *size = (size_t) n;
  return buf;
}

uint8_t* store_read(const char* path, size_t* size) {
  uint8_t* d = readOne(path, size);
  if(d) return d;
  char tmp[320];
  snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  return readOne(tmp, size);
}

bool store_writeSafe(const char* path, const void* data, size_t len) {
  char tmp[320];
  snprintf(tmp, sizeof(tmp), "%s.tmp", path);
  FILE* f = fopen(tmp, "wb");
  if(!f) return false;
  bool ok = fwrite(data, 1, len, f) == len;
  ok = (fclose(f) == 0) && ok;
  if(!ok) { remove(tmp); return false; }
  remove(path);  // the 3DS SD card driver does not rename over an existing file
  return rename(tmp, path) == 0;
}

const uint8_t* store_romStart(const uint8_t* rom, size_t* size) {
  if(*size % 0x8000 == 512) {  // copier header
    *size -= 512;
    return rom + 512;
  }
  return rom;
}

// --- settings ---------------------------------------------------------------

void settings_default(Settings* s) {
  s->dotsDefault = false;
  s->zoom = 4;
  s->volume = 100;
  s->leftHanded = false;
  s->showFps = true;
  s->slot = 1;
}

void settings_load(Settings* s, const char* path) {
  settings_default(s);
  size_t n;
  char* d = (char*) store_read(path, &n);
  if(!d) return;
  char* text = realloc(d, n + 1);
  if(!text) { free(d); return; }
  text[n] = 0;
  for(char* line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n")) {
    char key[32];
    int v;
    if(sscanf(line, "%31[^=]=%d", key, &v) != 2) continue;
    if(!strcmp(key, "dots")) s->dotsDefault = v != 0;
    else if(!strcmp(key, "zoom") && (v == 3 || v == 4 || v == 6)) s->zoom = v;
    else if(!strcmp(key, "volume") && v >= 0 && v <= 100) s->volume = v;
    else if(!strcmp(key, "lefthanded")) s->leftHanded = v != 0;
    else if(!strcmp(key, "fps")) s->showFps = v != 0;
    else if(!strcmp(key, "slot") && v >= 1 && v <= STORE_SLOTS) s->slot = v;
  }
  free(text);
}

bool settings_save(const Settings* s, const char* path) {
  char buf[256];
  int n = snprintf(buf, sizeof(buf), "dots=%d\nzoom=%d\nvolume=%d\nlefthanded=%d\nfps=%d\nslot=%d\n", s->dotsDefault,
                   s->zoom, s->volume, s->leftHanded, s->showFps, s->slot);
  return store_writeSafe(path, buf, n);
}

// --- slots ------------------------------------------------------------------

void slot_path(char* out, size_t n, const char* dir, int slot, const char* ext) {
  snprintf(out, n, "%s/slot%d.%s", dir, slot, ext);
}

void slot_info(const char* dir, int slot, SlotInfo* info) {
  memset(info, 0, sizeof(*info));
  char path[300];
  slot_path(path, sizeof(path), dir, slot, "state");
  struct stat st;
  if(stat(path, &st) == 0) {
    info->used = true;
    struct tm* tm = localtime(&st.st_mtime);
    if(tm && st.st_mtime > 0) strftime(info->date, sizeof(info->date), "%Y-%m-%d %H:%M", tm);
  }
  slot_path(path, sizeof(path), dir, slot, "thm");
  size_t n;
  uint8_t* d = store_read(path, &n);
  if(d && n == sizeof(info->thumb)) {
    memcpy(info->thumb, d, n);
    info->hasThumb = true;
  }
  free(d);
}

bool slot_saveThumb(const char* dir, int slot, const uint16_t* frame) {
  uint16_t t[THUMB_W * THUMB_H];
  for(int y = 0; y < THUMB_H; y++) {
    for(int x = 0; x < THUMB_W; x++) {
      // average a block of the 256x224 picture
      int x0 = x * 256 / THUMB_W, x1 = (x + 1) * 256 / THUMB_W, y0 = y * 224 / THUMB_H, y1 = (y + 1) * 224 / THUMB_H;
      int r = 0, g = 0, b = 0, n = 0;
      for(int sy = y0; sy < y1; sy++)
        for(int sx = x0; sx < x1; sx++, n++) {
          uint16_t c = frame[sx * 240 + (231 - sy)];
          r += c >> 11; g += (c >> 5) & 63; b += c & 31;
        }
      t[y * THUMB_W + x] = (uint16_t) (((r / n) << 11) | ((g / n) << 5) | (b / n));
    }
  }
  char path[300];
  slot_path(path, sizeof(path), dir, slot, "thm");
  return store_writeSafe(path, t, sizeof(t));
}

void slot_migrate(const char* dir, const char* oldSave) {
  char path[300];
  slot_path(path, sizeof(path), dir, 1, "srm");
  struct stat st;
  if(stat(path, &st) == 0 || stat(oldSave, &st) != 0) return;
  rename(oldSave, path);
}

void slot_unmigrate(const char* dir, int slot, const char* battery) {
  struct stat st;
  if(stat(battery, &st) == 0) return;
  char path[300];
  slot_path(path, sizeof(path), dir, slot, "srm");
  size_t n;
  uint8_t* d = store_read(path, &n);
  if(!d) return;
  store_writeSafe(battery, d, n);
  free(d);
}

#define STATE_MAGIC "MPST"
#define STATE_VERSION 1u

bool state_save(const char* dir, int slot, const uint8_t* state, size_t size, uint32_t romCrc) {
  uint8_t* buf = malloc(size + 16);
  if(!buf) return false;
  uint32_t hdr[3] = { STATE_VERSION, romCrc, (uint32_t) size };
  memcpy(buf, STATE_MAGIC, 4);
  memcpy(buf + 4, hdr, sizeof(hdr));
  memcpy(buf + 16, state, size);
  char path[300];
  slot_path(path, sizeof(path), dir, slot, "state");
  bool ok = store_writeSafe(path, buf, size + 16);
  free(buf);
  return ok;
}

uint8_t* state_load(const char* dir, int slot, size_t* size, uint32_t romCrc) {
  char path[300];
  slot_path(path, sizeof(path), dir, slot, "state");
  size_t n;
  uint8_t* d = store_read(path, &n);
  if(!d) return NULL;
  uint32_t hdr[3];
  if(n < 16 || memcmp(d, STATE_MAGIC, 4)) { free(d); return NULL; }
  memcpy(hdr, d + 4, sizeof(hdr));
  if(hdr[0] != STATE_VERSION || hdr[1] != romCrc || hdr[2] != n - 16) { free(d); return NULL; }
  memmove(d, d + 16, n - 16);
  *size = n - 16;
  return d;
}
