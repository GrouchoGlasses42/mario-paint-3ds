// Files the frontends keep on the SD card / disk: safe writes, settings, save
// slots (battery saves plus thumbnails), ROM identification.
#ifndef PLATFORM_STORE_H
#define PLATFORM_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MP_VERSION "1.0"
#define MP_ROM_CRC 0x38C9626Cu  // Mario Paint (Japan, USA), headerless

uint32_t store_crc32(const uint8_t* data, size_t len);
// Read a whole file (malloc'd). Falls back to "<path>.tmp" left by an
// interrupted safe write.
uint8_t* store_read(const char* path, size_t* size);
// Write via "<path>.tmp" then rename, so a power loss never leaves a
// half-written file in place of the old one.
bool store_writeSafe(const char* path, const void* data, size_t len);
// Strip a 512-byte copier header if present; returns the ROM start.
const uint8_t* store_romStart(const uint8_t* rom, size_t* size);

typedef struct Settings {
  bool dotsDefault;  // stroke style at start
  int zoom;          // 3, 4 or 6
  int volume;        // 0-100
  bool leftHanded;   // swap the side strips
  bool showFps;      // status line on the top screen
  int slot;          // (unused since save states; kept for old settings files)
} Settings;

void settings_default(Settings* s);
void settings_load(Settings* s, const char* path);  // defaults for anything missing
bool settings_save(const Settings* s, const char* path);

#define STORE_SLOTS 5
#define THUMB_W 40
#define THUMB_H 35

// Save states: <dir>/slotN.state (the whole machine, see state_save) and
// <dir>/slotN.thm (THUMB_W x THUMB_H RGB565 picture at save time).
void slot_path(char* out, size_t n, const char* dir, int slot, const char* ext);
typedef struct SlotInfo {
  bool used;
  char date[20];     // "2026-11-27 10:30", from the save's time stamp
  bool hasThumb;
  uint16_t thumb[THUMB_W * THUMB_H];  // row-major
} SlotInfo;
void slot_info(const char* dir, int slot, SlotInfo* info);
// Thumbnail from a picture in the 3DS bottom layout (render.h RENDER_3DS_BOTTOM).
bool slot_saveThumb(const char* dir, int slot, const uint16_t* frame);
// First run with slots: an old single battery save becomes slot 1.
void slot_migrate(const char* dir, const char* oldSave);
// Back to one battery save (save states replaced battery-save slots): if
// `battery` does not exist, copy slot `slot`'s .srm there (the slot files stay).
void slot_unmigrate(const char* dir, int slot, const char* battery);

// State files: "MPST", format version, CRC32 of the ROM, size, then the
// emulator state. A state from another ROM or format is refused.
bool state_save(const char* dir, int slot, const uint8_t* state, size_t size, uint32_t romCrc);
uint8_t* state_load(const char* dir, int slot, size_t* size, uint32_t romCrc);  // malloc'd, NULL if missing/invalid

#endif
