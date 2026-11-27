// Optional timing counters (set prof_ticks to enable): time spent rendering
// PPU lines and running the APU. Used by the 3DS frontend's status log.
#ifndef PROF_H
#define PROF_H
#include <stdint.h>

typedef struct { uint64_t ppu, apu; } ProfCounters;
extern ProfCounters g_prof;
extern uint64_t (*prof_ticks)(void);

#define PROF_BEGIN(v) uint64_t v = prof_ticks ? prof_ticks() : 0
#define PROF_END(v, field) do { if(prof_ticks) g_prof.field += prof_ticks() - (v); } while(0)
#endif
