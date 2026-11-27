// Save the game picture as a photo, see photo.h.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "photo.h"
#include "jpeg.h"

#define OUT_W 640
#define OUT_H 480
#define SCALE 2
#define OFS_X ((OUT_W - 256 * SCALE) / 2)
#define OFS_Y ((OUT_H - 224 * SCALE) / 2)

// next free HNI_####.JPG number in dir (1 if none)
static int nextNumber(const char* dir) {
  int best = 0;
  DIR* d = opendir(dir);
  if(!d) return 1;
  struct dirent* e;
  while((e = readdir(d))) {
    int n;
    char ext[8];
    if(sscanf(e->d_name, "HNI_%4d.%3s", &n, ext) == 2 && n > best) best = n;
  }
  closedir(d);
  return best + 1;
}

bool photo_save(const char* root, const uint16_t* frame, char* name, int nameLen) {
  char dir[256], path[300];
  snprintf(dir, sizeof(dir), "%s/DCIM", root);
  mkdir(dir, 0777);
  snprintf(dir, sizeof(dir), "%s/DCIM/100NIN03", root);
  mkdir(dir, 0777);
  int n = nextNumber(dir);
  if(n > 9999) return false;

  uint8_t* rgb = calloc(OUT_W * OUT_H, 3);  // black borders
  if(!rgb) return false;
  for(int y = 0; y < 224; y++) {
    for(int x = 0; x < 256; x++) {
      uint16_t c = frame[x * 240 + (231 - y)];  // render.h RENDER_3DS_BOTTOM layout
      uint8_t r = (c >> 11) << 3, g = ((c >> 5) & 63) << 2, b = (c & 31) << 3;
      r |= r >> 5; g |= g >> 6; b |= b >> 5;
      for(int dy = 0; dy < SCALE; dy++) {
        uint8_t* p = rgb + ((OFS_Y + y * SCALE + dy) * OUT_W + OFS_X + x * SCALE) * 3;
        for(int dx = 0; dx < SCALE; dx++, p += 3) { p[0] = r; p[1] = g; p[2] = b; }
      }
    }
  }
  char date[20];
  time_t t = time(NULL);
  struct tm* tm = localtime(&t);
  if(tm) strftime(date, sizeof(date), "%Y:%m:%d %H:%M:%S", tm);
  else snprintf(date, sizeof(date), "2000:01:01 00:00:00");
  uint8_t* jpg = NULL;
  size_t len = 0;
  bool ok = jpeg_encode(rgb, OUT_W, OUT_H, 95, date, &jpg, &len);
  free(rgb);
  if(!ok) return false;
  snprintf(path, sizeof(path), "%s/HNI_%04d.JPG", dir, n);
  FILE* f = fopen(path, "wb");
  ok = f && fwrite(jpg, 1, len, f) == len;
  if(f) ok = (fclose(f) == 0) && ok;
  free(jpg);
  if(ok && name) snprintf(name, nameLen, "HNI_%04d.JPG", n);
  return ok;
}
