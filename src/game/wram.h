// WRAM variable map. Names follow the disassembly's RAM map where it has one;
// unnamed variables keep their address. Grow this as routines are understood.
#ifndef WRAM_H
#define WRAM_H

#define W_FRAME_COUNTER        0x016C  // incremented every NMI
#define W_OAM_BUFFER           0x0226  // 128 x {x, y, tile, prop}
#define W_OAM_HIGH_BUFFER      0x0426  // 32 bytes: size/X-high bits
#define W_CLOCK_CURSOR_ACTIVE  0x09A7  // nonzero: cursor shows the busy clock
#define W_CURSOR_SHAKE_ENABLE  0x1B1F
#define W_CURSOR_SHAKE_TIMER   0x1B20  // negative: apply the next shake step
#define W_CURSOR_SHAKE_STEP    0x1B21  // byte offset into the shake table (0 or 4)

// OAM entry field offsets
#define OAM_X    0
#define OAM_Y    1
#define OAM_TILE 2
#define OAM_PROP 3

#endif
