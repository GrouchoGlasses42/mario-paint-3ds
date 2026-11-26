// Registry of native ports. Add one line per ported routine.
#include "rt.h"

void mp_00815B(void);
void mp_008187(void);

const Port g_ports[] = {
  { 0x00815B, mp_00815B, RET_RTS, 0, "nmi_clock_cursor_anim" },
  { 0x008187, mp_008187, RET_RTS, 0, "nmi_cursor_shake" },
};

const int g_numPorts = sizeof(g_ports) / sizeof(g_ports[0]);
