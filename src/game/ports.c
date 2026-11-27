// Registry of native ports. Add one line per ported routine.
#include "rt.h"

void mp_00815B(void);
void mp_008187(void);
void mp_00AF5A(void);
void mp_008B03(void);
void mp_00B051(void);

const Port g_ports[] = {
  { 0x00815B, mp_00815B, RET_RTS, 0, "nmi_clock_cursor_anim" },
  { 0x008187, mp_008187, RET_RTS, 0, "nmi_cursor_shake" },
  { 0x008B03, mp_008B03, RET_RTS, IGN_A | IGN_X | IGN_Y | IGN_NZ | IGN_C | IGN_V, "canvas_to_undo" },
  { 0x00B051, mp_00B051, RET_RTS, IGN_A | IGN_X | IGN_Y | IGN_NZ | IGN_C | IGN_V, "draw_stamp" },
  { 0x00AF5A, mp_00AF5A, RET_RTS, IGN_A | IGN_X | IGN_Y | IGN_NZ | IGN_C | IGN_V, "draw_line" },
};

const int g_numPorts = sizeof(g_ports) / sizeof(g_ports[0]);
