// Minimal baseline JPEG encoder (4:4:4, standard tables) with an Exif block,
// for saving photos the 3DS Camera app can show. The DCT is the AAN
// factorisation (as in the public-domain jo_jpeg).
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "jpeg.h"

// natural (row-major) index -> zigzag position
static const uint8_t zigzag[64] = {
  0, 1, 5, 6, 14, 15, 27, 28, 2, 4, 7, 13, 16, 26, 29, 42, 3, 8, 12, 17, 25, 30, 41, 43, 9, 11, 18, 24, 31, 40, 44, 53,
  10, 19, 23, 32, 39, 45, 52, 54, 20, 22, 33, 38, 46, 51, 55, 60, 21, 34, 37, 47, 50, 56, 59, 61, 35, 36, 48, 49, 57, 58, 62, 63,
};
// quantisation tables, natural order (JPEG Annex K)
static const uint8_t qLuma[64] = {
  16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51, 87, 80, 62,
  18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99,
};
static const uint8_t qChroma[64] = {
  17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
  99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
};
// Huffman tables (Annex K): code counts per length 1-16, then symbols
static const uint8_t dcLumaBits[16] = { 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 };
static const uint8_t dcChromaBits[16] = { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 };
static const uint8_t dcVals[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static const uint8_t acLumaBits[16] = { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d };
static const uint8_t acLumaVals[162] = {
  0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81,
  0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18,
  0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
  0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75,
  0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
  0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
  0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5,
  0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
};
static const uint8_t acChromaBits[16] = { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 };
static const uint8_t acChromaVals[162] = {
  0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08,
  0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25,
  0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47,
  0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74,
  0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
  0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba,
  0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4,
  0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
};

typedef struct { uint16_t code[256]; uint8_t len[256]; } Huff;

// canonical codes from counts + symbols; false if a symbol the encoder may
// need is missing
static bool buildHuff(Huff* h, const uint8_t* bits, const uint8_t* vals, bool ac) {
  memset(h, 0, sizeof(*h));
  int k = 0, code = 0;
  for(int l = 1; l <= 16; l++) {
    for(int i = 0; i < bits[l - 1]; i++, k++) {
      h->code[vals[k]] = code++;
      h->len[vals[k]] = l;
    }
    code <<= 1;
  }
  if(!ac) {
    for(int s = 0; s <= 11; s++) if(!h->len[s]) return false;
    return true;
  }
  if(!h->len[0x00] || !h->len[0xf0]) return false;
  for(int run = 0; run < 16; run++)
    for(int size = 1; size <= 10; size++)
      if(!h->len[(run << 4) | size]) return false;
  return true;
}

typedef struct {
  uint8_t* buf;
  size_t len, cap;
  uint32_t bits;
  int nbits;
  bool oom;
} Out;

static void put(Out* o, uint8_t b) {
  if(o->len == o->cap) {
    size_t cap = o->cap ? o->cap * 2 : 65536;
    uint8_t* nb = realloc(o->buf, cap);
    if(!nb) { o->oom = true; return; }
    o->buf = nb;
    o->cap = cap;
  }
  o->buf[o->len++] = b;
}

static void put16(Out* o, int v) { put(o, v >> 8); put(o, v & 0xff); }

static void putBits(Out* o, uint32_t v, int n) {
  o->bits = (o->bits << n) | (v & ((1u << n) - 1));
  o->nbits += n;
  while(o->nbits >= 8) {
    uint8_t b = (o->bits >> (o->nbits - 8)) & 0xff;
    put(o, b);
    if(b == 0xff) put(o, 0);  // byte stuffing
    o->nbits -= 8;
  }
}

static void dct8(float* d, int s) {  // in place, stride s
  float tmp0 = d[0] + d[7 * s], tmp7 = d[0] - d[7 * s];
  float tmp1 = d[s] + d[6 * s], tmp6 = d[s] - d[6 * s];
  float tmp2 = d[2 * s] + d[5 * s], tmp5 = d[2 * s] - d[5 * s];
  float tmp3 = d[3 * s] + d[4 * s], tmp4 = d[3 * s] - d[4 * s];
  float tmp10 = tmp0 + tmp3, tmp13 = tmp0 - tmp3, tmp11 = tmp1 + tmp2, tmp12 = tmp1 - tmp2;
  d[0] = tmp10 + tmp11;
  d[4 * s] = tmp10 - tmp11;
  float z1 = (tmp12 + tmp13) * 0.707106781f;
  d[2 * s] = tmp13 + z1;
  d[6 * s] = tmp13 - z1;
  tmp10 = tmp4 + tmp5;
  tmp11 = tmp5 + tmp6;
  tmp12 = tmp6 + tmp7;
  float z5 = (tmp10 - tmp12) * 0.382683433f;
  float z2 = tmp10 * 0.541196100f + z5;
  float z4 = tmp12 * 1.306562965f + z5;
  float z3 = tmp11 * 0.707106781f;
  float z11 = tmp7 + z3, z13 = tmp7 - z3;
  d[5 * s] = z13 + z2;
  d[3 * s] = z13 - z2;
  d[s] = z11 + z4;
  d[7 * s] = z11 - z4;
}

static void putValue(Out* o, const Huff* h, int sym, int v, int size) {
  putBits(o, h->code[sym], h->len[sym]);
  if(size) putBits(o, v < 0 ? v - 1 : v, size);
}

static int bitSize(int v) {
  int a = v < 0 ? -v : v, n = 0;
  while(a) { n++; a >>= 1; }
  return n;
}

static int encodeBlock(Out* o, float* blk, const float* fdtbl, int dcPrev, const Huff* dc, const Huff* ac) {
  for(int r = 0; r < 8; r++) dct8(blk + r * 8, 1);
  for(int c = 0; c < 8; c++) dct8(blk + c, 8);
  int q[64];
  for(int i = 0; i < 64; i++) {
    float v = blk[i] * fdtbl[i];
    q[zigzag[i]] = (int) (v < 0 ? v - 0.5f : v + 0.5f);
  }
  int diff = q[0] - dcPrev, size = bitSize(diff);
  putValue(o, dc, size, diff, size);
  int last = 63;
  while(last > 0 && q[last] == 0) last--;
  for(int i = 1; i <= last; i++) {
    int run = 0;
    while(q[i] == 0) { run++; i++; }
    while(run >= 16) { putBits(o, ac->code[0xf0], ac->len[0xf0]); run -= 16; }
    size = bitSize(q[i]);
    putValue(o, ac, (run << 4) | size, q[i], size);
  }
  if(last != 63) putBits(o, ac->code[0x00], ac->len[0x00]);
  return q[0];
}

static void putExif(Out* o, const char* datetime) {
  // APP1: Exif header + little-endian TIFF with IFD0 = Make, Model,
  // Orientation, DateTime
  static const char make[] = "Nintendo", model[] = "Nintendo 3DS";
  uint8_t t[160];
  int n = 0;
  memcpy(t, "II*\0\x08\0\0\0", 8);
  n = 8;
  const int entries = 4, dataStart = 8 + 2 + entries * 12 + 4;
  int data = dataStart;
  t[n++] = entries; t[n++] = 0;
#define ENTRY(tag, type, count, value) do { \
    t[n++] = (tag) & 0xff; t[n++] = (tag) >> 8; t[n++] = (type); t[n++] = 0; \
    t[n++] = (count) & 0xff; t[n++] = 0; t[n++] = 0; t[n++] = 0; \
    uint32_t v_ = (value); t[n++] = v_ & 0xff; t[n++] = (v_ >> 8) & 0xff; t[n++] = (v_ >> 16) & 0xff; t[n++] = v_ >> 24; \
  } while(0)
  int makeOff = data; data += sizeof(make);
  int modelOff = data; data += sizeof(model);
  int dateOff = data; data += 20;
  ENTRY(0x010F, 2, sizeof(make), makeOff);
  ENTRY(0x0110, 2, sizeof(model), modelOff);
  ENTRY(0x0112, 3, 1, 1);
  ENTRY(0x0132, 2, 20, dateOff);
#undef ENTRY
  t[n++] = 0; t[n++] = 0; t[n++] = 0; t[n++] = 0;  // no next IFD
  memcpy(t + n, make, sizeof(make)); n += sizeof(make);
  memcpy(t + n, model, sizeof(model)); n += sizeof(model);
  memset(t + n, 0, 20);
  memcpy(t + n, datetime, strlen(datetime) < 19 ? strlen(datetime) : 19); n += 20;
  put16(o, 0xFFE1);
  put16(o, 2 + 6 + n);
  const char hdr[6] = { 'E', 'x', 'i', 'f', 0, 0 };
  for(int i = 0; i < 6; i++) put(o, hdr[i]);
  for(int i = 0; i < n; i++) put(o, t[i]);
}

bool jpeg_encode(const uint8_t* rgb, int w, int h, int quality, const char* datetime, uint8_t** outBuf, size_t* outLen) {
  static Huff dcL, dcC, acL, acC;
  if(!buildHuff(&dcL, dcLumaBits, dcVals, false) || !buildHuff(&dcC, dcChromaBits, dcVals, false) ||
     !buildHuff(&acL, acLumaBits, acLumaVals, true) || !buildHuff(&acC, acChromaBits, acChromaVals, true)) return false;
  if(quality < 1) quality = 1;
  if(quality > 100) quality = 100;
  int scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
  uint8_t qtL[64], qtC[64];  // zigzag order, as written
  for(int i = 0; i < 64; i++) {
    int l = (qLuma[i] * scale + 50) / 100, c = (qChroma[i] * scale + 50) / 100;
    qtL[zigzag[i]] = l < 1 ? 1 : l > 255 ? 255 : l;
    qtC[zigzag[i]] = c < 1 ? 1 : c > 255 ? 255 : c;
  }
  static const float aasf[8] = { 1.0f * 2.828427125f, 1.387039845f * 2.828427125f, 1.306562965f * 2.828427125f,
                                 1.175875602f * 2.828427125f, 1.0f * 2.828427125f, 0.785694958f * 2.828427125f,
                                 0.541196100f * 2.828427125f, 0.275899379f * 2.828427125f };
  float fdL[64], fdC[64];
  for(int r = 0, k = 0; r < 8; r++)
    for(int c = 0; c < 8; c++, k++) {
      fdL[k] = 1.0f / (qtL[zigzag[k]] * aasf[r] * aasf[c]);
      fdC[k] = 1.0f / (qtC[zigzag[k]] * aasf[r] * aasf[c]);
    }

  Out o = { 0 };
  put16(&o, 0xFFD8);
  if(datetime) putExif(&o, datetime);
  put16(&o, 0xFFDB); put16(&o, 2 + 2 * 65);
  put(&o, 0); for(int i = 0; i < 64; i++) put(&o, qtL[i]);
  put(&o, 1); for(int i = 0; i < 64; i++) put(&o, qtC[i]);
  put16(&o, 0xFFC0); put16(&o, 17); put(&o, 8); put16(&o, h); put16(&o, w); put(&o, 3);
  put(&o, 1); put(&o, 0x11); put(&o, 0);
  put(&o, 2); put(&o, 0x11); put(&o, 1);
  put(&o, 3); put(&o, 0x11); put(&o, 1);
  const struct { int cls; const uint8_t* bits; const uint8_t* vals; int n; } tables[4] = {
    { 0x00, dcLumaBits, dcVals, 12 }, { 0x10, acLumaBits, acLumaVals, 162 },
    { 0x01, dcChromaBits, dcVals, 12 }, { 0x11, acChromaBits, acChromaVals, 162 },
  };
  for(int t = 0; t < 4; t++) {
    put16(&o, 0xFFC4); put16(&o, 2 + 1 + 16 + tables[t].n); put(&o, tables[t].cls);
    for(int i = 0; i < 16; i++) put(&o, tables[t].bits[i]);
    for(int i = 0; i < tables[t].n; i++) put(&o, tables[t].vals[i]);
  }
  put16(&o, 0xFFDA); put16(&o, 12); put(&o, 3);
  put(&o, 1); put(&o, 0x00); put(&o, 2); put(&o, 0x11); put(&o, 3); put(&o, 0x11);
  put(&o, 0); put(&o, 63); put(&o, 0);

  int dcY = 0, dcU = 0, dcV = 0;
  float Y[64], U[64], V[64];
  for(int by = 0; by < h; by += 8) {
    for(int bx = 0; bx < w; bx += 8) {
      for(int y = 0, k = 0; y < 8; y++) {
        for(int x = 0; x < 8; x++, k++) {
          int px = bx + x < w ? bx + x : w - 1, py = by + y < h ? by + y : h - 1;
          const uint8_t* p = rgb + (py * w + px) * 3;
          float r = p[0], g = p[1], b = p[2];
          Y[k] = 0.299f * r + 0.587f * g + 0.114f * b - 128;
          U[k] = -0.168736f * r - 0.331264f * g + 0.5f * b;
          V[k] = 0.5f * r - 0.418688f * g - 0.081312f * b;
        }
      }
      dcY = encodeBlock(&o, Y, fdL, dcY, &dcL, &acL);
      dcU = encodeBlock(&o, U, fdC, dcU, &dcC, &acC);
      dcV = encodeBlock(&o, V, fdC, dcV, &dcC, &acC);
    }
  }
  if(o.nbits) putBits(&o, 0x7f, 8 - o.nbits);  // pad with ones
  put16(&o, 0xFFD9);
  if(o.oom) { free(o.buf); return false; }
  *outBuf = o.buf;
  *outLen = o.len;
  return true;
}
