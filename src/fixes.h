#ifndef NED_FIXES_H
#define NED_FIXES_H

#include <stdarg.h>
#include "native32.h"

extern native32_shim_t g_shims[];
extern const int g_nshims;

/* gamedir: the folder holding NITENED.EXE and ned.ini, with a trailing '\'. */
void fixes_init(const char* gamedir);

/* To stderr and to nedrecomp.log in the game folder. */
void fixes_log(const char* fmt, ...);

#endif
