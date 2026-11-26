// Execution tracer for the code generator (desktop only).
//
// Records, for every executed instruction address, which M/X/E flag states it
// ran with, which addresses were entered by JSR/JSL or interrupts, and the
// targets of every indirect jump/call. The database is merged into a text file
// across runs, so coverage accumulates over many recordings. It is derived from
// the ROM and stays out of the repository.
#ifndef TRACE_H
#define TRACE_H

#include <stdbool.h>

#include "snes.h"

typedef struct Trace Trace;

Trace* trace_create(const char* path);  // loads existing data from path if present
void trace_attach(Trace* t, Snes* snes);
bool trace_save(Trace* t);
void trace_free(Trace* t);

#endif
