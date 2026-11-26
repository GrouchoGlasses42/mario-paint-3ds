// Minimal PNG writer (RGB8, uncompressed deflate blocks). Used for headless
// screenshots; no external dependencies.
#include "png.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t crcTable[256];

static void initCrc(void) {
  if(crcTable[1]) return;
  for(uint32_t n = 0; n < 256; n++) {
    uint32_t c = n;
    for(int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
    crcTable[n] = c;
  }
}

static uint32_t crc(uint32_t c, const uint8_t* buf, size_t len) {
  c ^= 0xffffffffu;
  for(size_t i = 0; i < len; i++) c = crcTable[(c ^ buf[i]) & 0xff] ^ (c >> 8);
  return c ^ 0xffffffffu;
}

static void put32(uint8_t* p, uint32_t v) {
  p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static void chunk(FILE* f, const char* type, const uint8_t* data, uint32_t len) {
  uint8_t hdr[8];
  put32(hdr, len);
  memcpy(hdr + 4, type, 4);
  fwrite(hdr, 1, 8, f);
  if(len) fwrite(data, 1, len, f);
  uint32_t c = crc(0, hdr + 4, 4);
  c = crc(c, data, len);
  uint8_t tail[4];
  put32(tail, c);
  fwrite(tail, 1, 4, f);
}

bool png_writeRgb(const char* path, const uint8_t* rgb, int w, int h) {
  initCrc();
  FILE* f = fopen(path, "wb");
  if(!f) return false;
  static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
  fwrite(sig, 1, 8, f);
  uint8_t ihdr[13];
  put32(ihdr, w);
  put32(ihdr + 4, h);
  ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
  chunk(f, "IHDR", ihdr, 13);

  // Raw scanlines with filter byte 0, wrapped in zlib stored blocks.
  size_t rawLen = (size_t) h * (w * 3 + 1);
  uint8_t* raw = malloc(rawLen);
  for(int y = 0; y < h; y++) {
    raw[y * (w * 3 + 1)] = 0;
    memcpy(raw + y * (w * 3 + 1) + 1, rgb + (size_t) y * w * 3, w * 3);
  }
  size_t blocks = (rawLen + 65534) / 65535;
  size_t zLen = 2 + rawLen + blocks * 5 + 4;
  uint8_t* z = malloc(zLen);
  size_t o = 0;
  z[o++] = 0x78; z[o++] = 0x01;
  uint32_t a = 1, b = 0;
  for(size_t pos = 0; pos < rawLen;) {
    size_t n = rawLen - pos > 65535 ? 65535 : rawLen - pos;
    z[o++] = pos + n == rawLen;
    z[o++] = n & 0xff; z[o++] = n >> 8;
    z[o++] = ~n & 0xff; z[o++] = (~n >> 8) & 0xff;
    memcpy(z + o, raw + pos, n);
    for(size_t i = 0; i < n; i++) { a = (a + raw[pos + i]) % 65521; b = (b + a) % 65521; }
    o += n;
    pos += n;
  }
  put32(z + o, (b << 16) | a);
  o += 4;
  chunk(f, "IDAT", z, (uint32_t) o);
  chunk(f, "IEND", NULL, 0);
  free(raw);
  free(z);
  fclose(f);
  return true;
}
