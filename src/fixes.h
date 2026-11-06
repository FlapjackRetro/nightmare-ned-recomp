#ifndef NED_FIXES_H
#define NED_FIXES_H

#include <stdarg.h>
#include "native32.h"

extern native32_shim_t g_shims[];
extern const int g_nshims;

/* gamedir: the folder holding NITENED.EXE and ned.ini, with a trailing '\'. */
void fixes_init(const char* gamedir);

/* Hook dmix.dll's own imports (registry, display). Call after native32_bind,
 * which loads it, and before the game runs. */
void fixes_patch_rdx(void);

/* src/trace.c: F9 frame trace to nedtrace.log. */
extern native32_shim_t g_trace_shims[];
extern const int g_ntrace_shims;
void trace_init(const char* gamedir);
void trace_frame(void);
void trace_note(const char* fmt, ...);

/* src/interp.c: opt-in motion interpolation (Interpolate=1). */
extern int g_interp_on;
void interp_init(int enabled);
void interp_set_pos(uint32_t obj, int32_t x, int32_t y);
void interp_adj_pos(uint32_t obj, int32_t dx, int32_t dy);
void interp_view(uint32_t obj, const int32_t d[4]);
void interp_img(uint32_t obj, uint32_t img);
void interp_visibility(uint32_t obj, uint32_t visible);
void interp_forget(uint32_t obj);
int interp_present(uint32_t (__stdcall *draw)(uint32_t), uint32_t srf,
                   LONGLONG tick_start, LONGLONG due, double qpc_ms);
void interp_end_frame(void);
void interp_structural(void);
int interp_settled(void);
void interp_report(void);
void interp_trace_movers(void);
const char* rdx_last_call(void);
void rdx_note(const char* name);

/* src/rdx_serial.c: one lock for all RDX calls when interpolating. Read a
 * shim's arguments before RDX_CALL: it hands the machine to other threads. */
extern native32_shim_t g_rdx_shims[];
extern const int g_nrdx_shims;
void rdx_serial_init(int on);
void rdx_begin(void);
uint32_t rdx_end_ret(uint32_t v);
#define RDX_CALL(c) (rdx_begin(), rdx_end_ret((uint32_t)(c)))
void rdx_hold(void);
void rdx_release(void);
void rdx_serial_report(int bound);
int fixes_serial_wanted(void);

/* To stderr and to nedrecomp.log in the game folder. */
void fixes_log(const char* fmt, ...);

#endif
