// Save the game picture as a photo the 3DS Camera app can show:
// <root>/DCIM/100NIN03/HNI_####.JPG (next free number), 640x480 JPEG with the
// picture at 2x (512x448, centred on black) and Exif Make/Model/DateTime.
#ifndef PLATFORM_PHOTO_H
#define PLATFORM_PHOTO_H

#include <stdbool.h>
#include <stdint.h>

// frame: 3DS bottom layout (render.h RENDER_3DS_BOTTOM). root: "sdmc:" on the
// 3DS. On success the file name (e.g. "HNI_0003.JPG") is written to name.
bool photo_save(const char* root, const uint16_t* frame, char* name, int nameLen);

#endif
