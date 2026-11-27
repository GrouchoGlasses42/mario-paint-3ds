// Minimal baseline JPEG encoder (see jpeg.c).
#ifndef PLATFORM_JPEG_H
#define PLATFORM_JPEG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// rgb: w*h*3 bytes. datetime: "YYYY:MM:DD HH:MM:SS" for the Exif block (Make
// "Nintendo", Model "Nintendo 3DS"), or NULL for no Exif. On success *out is
// a malloc'd buffer the caller frees.
bool jpeg_encode(const uint8_t* rgb, int w, int h, int quality, const char* datetime, uint8_t** out, size_t* outLen);

#endif
